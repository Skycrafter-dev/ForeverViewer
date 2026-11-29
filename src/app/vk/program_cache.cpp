#include "app/vk/program_cache.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <utility>

namespace foreverviewer::vk {

void ProgramKeyHasher::Bytes(const void *data, std::size_t size) {
    const auto *bytes = static_cast<const std::uint8_t *>(data);
    for (std::size_t index = 0u; index < size; ++index) {
        a_ = (a_ ^ bytes[index]) * 0x100000001b3ull;
        b_ = (b_ + bytes[index]) * 0x9e3779b97f4a7c15ull;
        b_ ^= b_ >> 29u;
    }
}

namespace program_cache {
namespace {

constexpr char Magic[8] = {'F', 'V', 'P', 'R', 'O', 'G', '0', '1'};

struct State {
    std::mutex mutex;
    std::filesystem::path file;
    std::map<ProgramKey, std::vector<std::uint8_t>> entries;
    bool dirty = false;
};

State &Get() {
    static State state;
    return state;
}

void Read(State &state) {
    std::ifstream in(state.file, std::ios::binary);
    if (!in) return;
    std::vector<std::uint8_t> data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (data.size() < sizeof Magic || std::memcmp(data.data(), Magic, sizeof Magic) != 0) return;
    std::size_t at = sizeof Magic;
    const auto take = [&](void *out, std::size_t size) {
        if (data.size() - at < size) return false;
        std::memcpy(out, data.data() + at, size);
        at += size;
        return true;
    };
    while (at < data.size()) {
        ProgramKey key{};
        std::uint64_t size = 0u;
        if (!take(key.data(), sizeof key) || !take(&size, sizeof size) || data.size() - at < size) return;
        state.entries.emplace(key, std::vector<std::uint8_t>(data.begin() + static_cast<std::ptrdiff_t>(at),
                                                              data.begin() + static_cast<std::ptrdiff_t>(at + size)));
        at += size;
    }
}

}  // namespace

void SetDirectory(const std::string &directory, const std::string &stamp) {
    State &state = Get();
    std::lock_guard<std::mutex> lock(state.mutex);
    if (directory.empty()) {
        state.file.clear();
        return;
    }
    ProgramKeyHasher hasher;
    hasher.Text(stamp);
    const ProgramKey key = hasher.Value();
    char name[64];
    std::snprintf(name, sizeof name, "programs-%016llx.bin", static_cast<unsigned long long>(key[0]));
    const std::filesystem::path file = std::filesystem::path(directory) / name;
    if (file == state.file) return;
    state.file = file;
    Read(state);
}

std::optional<std::vector<std::uint8_t>> Find(const ProgramKey &key) {
    State &state = Get();
    std::lock_guard<std::mutex> lock(state.mutex);
    const auto found = state.entries.find(key);
    if (found == state.entries.end()) return std::nullopt;
    return found->second;
}

void Store(const ProgramKey &key, std::vector<std::uint8_t> bytes) {
    State &state = Get();
    std::lock_guard<std::mutex> lock(state.mutex);
    state.dirty = state.entries.insert_or_assign(key, std::move(bytes)).second || state.dirty;
}

void Save() {
    State &state = Get();
    std::lock_guard<std::mutex> lock(state.mutex);
    if (!state.dirty || state.file.empty()) return;
    std::error_code ignored;
    std::filesystem::create_directories(state.file.parent_path(), ignored);
    const std::filesystem::path temporary = state.file.string() + ".tmp";
    {
        std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
        if (!out) return;
        out.write(Magic, sizeof Magic);
        for (const auto &entry : state.entries) {
            const std::uint64_t size = entry.second.size();
            out.write(reinterpret_cast<const char *>(entry.first.data()), sizeof entry.first);
            out.write(reinterpret_cast<const char *>(&size), sizeof size);
            out.write(reinterpret_cast<const char *>(entry.second.data()), static_cast<std::streamsize>(size));
        }
        if (!out) return;
    }
    std::filesystem::rename(temporary, state.file, ignored);
    if (!ignored) state.dirty = false;
    // Other builds' files: the newest few stay (builds side by side), the
    // rest go.
    std::vector<std::pair<std::filesystem::file_time_type, std::filesystem::path>> others;
    for (const auto &entry : std::filesystem::directory_iterator(state.file.parent_path(), ignored)) {
        const std::string name = entry.path().filename().string();
        if (entry.path() == state.file || name.rfind("programs-", 0u) != 0u) continue;
        others.emplace_back(entry.last_write_time(ignored), entry.path());
    }
    constexpr std::size_t KeptOthers = 3u;
    if (others.size() <= KeptOthers) return;
    std::sort(others.begin(), others.end(), [](const auto &a, const auto &b) { return a.first > b.first; });
    for (std::size_t index = KeptOthers; index < others.size(); ++index) {
        std::filesystem::remove(others[index].second, ignored);
    }
}

}  // namespace program_cache

}  // namespace foreverviewer::vk
