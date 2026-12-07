#include "viewer/web_files.h"

#include <emscripten/emscripten.h>
#include <emscripten/proxying.h>
#include <emscripten/threading.h>

#include <algorithm>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>

// The page's file store (web/viewer/store.js) lives on the main thread and
// answers asynchronously; the renderer's threads wait for its answers.
namespace {

struct Request {
    std::mutex mutex;
    std::condition_variable done;
    bool finished = false;
    int kind = 0;  // 0 read, 1 list, 2 stat, 3 link, 4 a read's piece, 5 a read's end
    // A read's piece: `length` bytes from `offset` of the file read by
    // `owner`, copied to `target`.
    const void *owner = nullptr;
    double offset = 0.0;
    double length = 0.0;
    void *target = nullptr;
    std::uint32_t area = 0u;
    std::string path;
    std::string url;
    void *bytes = nullptr;  // malloc'd by the store's answer
    double size = 0.0;
    int ok = 0;
};

}  // namespace

extern "C" {

// The store's answer (main thread).
EMSCRIPTEN_KEEPALIVE void fvw_store_done(Request *request, void *bytes, double size, int ok) {
    std::lock_guard<std::mutex> lock(request->mutex);
    request->bytes = bytes;
    request->size = size;
    request->ok = ok;
    request->finished = true;
    request->done.notify_all();
}

}  // extern "C"

EM_JS(void, fvw_store_ask, (Request *request, int kind, int area, const char *path, const char *url,
                            const void *owner, double offset, double length, void *target), {
    const store = globalThis.fvwStore;
    const answer = (bytes, size, ok) => _fvw_store_done(request, bytes, size, ok);
    // Reads in progress: the file's bytes, copied into the heap a piece at a
    // time (the heap never holds a second whole copy).
    const reading = globalThis.fvwReading || (globalThis.fvwReading = new Map());
    if (kind === 4) {
        const data = reading.get(owner);
        if (!data) { answer(0, 0, 0); return; }
        HEAPU8.set(data.subarray(offset, offset + length), target);
        answer(0, length, 1);
        return;
    }
    if (kind === 5) {
        reading.delete(owner);
        answer(0, 0, 1);
        return;
    }
    if (!store) { answer(0, 0, 0); return; }
    const name = UTF8ToString(path);
    const copy = (data) => {
        const at = _malloc(Math.max(1, data.length));
        HEAPU8.set(data, at);
        return at;
    };
    let work;
    if (kind === 0) {
        work = store.read(area, name).then((data) => {
            if (!data) return answer(0, 0, 0);
            reading.set(request, data);
            answer(0, data.length, 1);
        });
    } else if (kind === 1) {
        work = store.list(area, name).then((entries) => {
            const text = new TextEncoder().encode(entries.map((e) => e[0] + "\t" + e[1]).join("\n") + "\0");
            answer(copy(text), text.length, 1);
        });
    } else if (kind === 2) {
        work = store.stat(area, name).then((size) => answer(0, size >= 0 ? size : 0, size >= 0 ? 1 : 0));
    } else {
        work = (store.link ? store.link(name, UTF8ToString(url)) : Promise.resolve(false))
            .then((ok) => answer(0, 0, ok ? 1 : 0));
    }
    work.catch((error) => { console.error("store: " + error); answer(0, 0, 0); });
});

namespace fvweb {

namespace {

bool Logging() {
    static const bool logging = std::getenv("FVW_FILES_LOG") != nullptr;
    return logging;
}

void Ask(Request &request) {
    if (emscripten_is_main_runtime_thread()) {
        std::fprintf(stderr, "web files: asked on the main thread\n");
        return;
    }
    emscripten_proxy_async(emscripten_proxy_get_system_queue(), emscripten_main_runtime_thread_id(),
                           [](void *argument) {
                               auto *r = static_cast<Request *>(argument);
                               fvw_store_ask(r, r->kind, static_cast<int>(r->area), r->path.c_str(), r->url.c_str(),
                                             r->owner, r->offset, r->length, r->target);
                           },
                           &request);
    std::unique_lock<std::mutex> lock(request.mutex);
    request.done.wait(lock, [&] { return request.finished; });
}

std::int32_t Read(void *, std::uint32_t area, const char *path, void *sink,
                  void (*write)(void *sink, const void *bytes, std::size_t count)) {
    Request request;
    request.kind = 0;
    request.area = area;
    request.path = path;
    Ask(request);
    if (Logging()) std::printf("FILE read %u %s %.0f\n", area, path, request.ok ? request.size : -1.0);
    if (!request.ok) return 0;
    // The bytes stay on the page's side; they come over in pieces.
    constexpr double PieceBytes = 8.0 * 1048576.0;
    const double size = request.size;
    void *piece = size > 0.0 ? std::malloc(static_cast<std::size_t>(std::min(size, PieceBytes))) : nullptr;
    bool ok = size == 0.0 || piece != nullptr;
    for (double offset = 0.0; ok && offset < size; offset += PieceBytes) {
        Request part;
        part.kind = 4;
        part.owner = &request;
        part.offset = offset;
        part.length = std::min(PieceBytes, size - offset);
        part.target = piece;
        Ask(part);
        ok = part.ok != 0;
        if (ok) write(sink, piece, static_cast<std::size_t>(part.length));
    }
    std::free(piece);
    Request end;
    end.kind = 5;
    end.owner = &request;
    Ask(end);
    return ok ? 1 : 0;
}

void List(void *, std::uint32_t area, const char *directory, void *sink,
          void (*add)(void *sink, const fvr_file_info *info)) {
    Request request;
    request.kind = 1;
    request.area = area;
    request.path = directory;
    Ask(request);
    if (Logging()) std::printf("FILE list %u %s\n", area, directory);
    if (!request.ok) return;
    const std::string all(static_cast<const char *>(request.bytes));
    std::free(request.bytes);
    std::size_t at = 0u;
    while (at < all.size()) {
        std::size_t end = all.find('\n', at);
        if (end == std::string::npos) end = all.size();
        const std::string line = all.substr(at, end - at);
        at = end + 1u;
        const std::size_t tab = line.find('\t');
        if (tab == std::string::npos) continue;
        const std::string name = line.substr(0u, tab);
        fvr_file_info info{};
        info.size = sizeof info;
        info.path = name.c_str();
        info.byte_count = std::strtoull(line.c_str() + tab + 1u, nullptr, 10);
        add(sink, &info);
    }
}

// What stat answered, by area and path (as the store matches them: case and
// slashes aside). Game files stay as they are while the page is open; a
// linked download is new in area 3, which LinkFile forgets.
struct StatCache {
    std::mutex mutex;
    std::unordered_map<std::string, double> sizes;  // -1: missing
};
StatCache &Stats() {
    static StatCache cache;
    return cache;
}
std::string StatKey(std::uint32_t area, const char *path) {
    std::string key = std::to_string(area) + ":";
    for (const char *at = path; *at != '\0'; ++at) {
        const char c = *at == '\\' ? '/' : *at;
        key += (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
    }
    return key;
}

std::int32_t Stat(void *, std::uint32_t area, const char *path, fvr_file_info *info) {
    const std::string key = StatKey(area, path);
    {
        std::lock_guard<std::mutex> lock(Stats().mutex);
        const auto found = Stats().sizes.find(key);
        if (found != Stats().sizes.end()) {
            if (found->second < 0.0) return 0;
            info->byte_count = static_cast<std::uint64_t>(found->second);
            info->stamp = 0u;
            return 1;
        }
    }
    Request request;
    request.kind = 2;
    request.area = area;
    request.path = path;
    Ask(request);
    if (Logging()) std::printf("FILE stat %u %s %.0f\n", area, path, request.ok ? request.size : -1.0);
    {
        std::lock_guard<std::mutex> lock(Stats().mutex);
        Stats().sizes[key] = request.ok ? request.size : -1.0;
    }
    if (!request.ok) return 0;
    info->byte_count = static_cast<std::uint64_t>(request.size);
    info->stamp = 0u;
    return 1;
}

}  // namespace

bool LinkFile(const std::string &path, const std::string &url) {
    Request request;
    request.kind = 3;
    request.area = FVR_AREA_DOWNLOADS;
    request.path = path;
    request.url = url;
    Ask(request);
    if (Logging()) std::printf("FILE link %s %s %d\n", path.c_str(), url.c_str(), request.ok);
    {
        std::lock_guard<std::mutex> lock(Stats().mutex);
        Stats().sizes.erase(StatKey(FVR_AREA_DOWNLOADS, path.c_str()));
    }
    return request.ok != 0;
}

const fvr_file_provider &WebFiles() {
    static const fvr_file_provider provider = [] {
        fvr_file_provider out{};
        out.size = sizeof out;
        out.read = &Read;
        out.list = &List;
        out.stat = &Stat;
        return out;
    }();
    return provider;
}

}  // namespace fvweb
