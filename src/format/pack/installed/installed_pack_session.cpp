#include "format/pack/installed/installed_pack_session.h"

#include <cstdio>
#include <filesystem>
#if defined(__unix__) || defined(__APPLE__)
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif
#include <map>
#include <mutex>
#include <vector>

#include "format/pack/installed/installed_pack_key_catalog.h"

namespace {

thread_local InstalledPackSession *activeSession = nullptr;

std::mutex sharedFilesMutex;
std::map<std::string, std::weak_ptr<const SharedPackBytes>> sharedFiles;

// The file mapped read-only (null when it can't be: then it is read).
std::shared_ptr<const SharedPackBytes> MapFile(const std::filesystem::path &path) {
#if defined(__unix__) || defined(__APPLE__)
    if (path.empty()) return nullptr;
    const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return nullptr;
    struct stat info {};
    if (::fstat(fd, &info) != 0 || info.st_size <= 0) {
        ::close(fd);
        return nullptr;
    }
    const auto size = static_cast<std::size_t>(info.st_size);
    void *mapped = ::mmap(nullptr, size, PROT_READ, MAP_PRIVATE, fd, 0);
    ::close(fd);
    if (mapped == MAP_FAILED) return nullptr;
    std::shared_ptr<const void> owner(mapped, [size](const void *at) { ::munmap(const_cast<void *>(at), size); });
    return std::make_shared<const SharedPackBytes>(static_cast<const unsigned char *>(mapped), size, std::move(owner));
#else
    (void)path;
    return nullptr;
#endif
}
// Per file: held while it is read.
std::map<std::string, std::shared_ptr<std::mutex>> readingFiles;

}  // namespace

std::shared_ptr<const SharedPackBytes> SharedInstalledPackFile(
        const foreverviewer::assets::Provider &packs,
        const std::string &fileName) {
    using foreverviewer::assets::Area;
    const auto info = packs.Stat(Area::Packs, fileName);
    if (!info) return nullptr;
    char provider[2u + 2u * sizeof(void *) + 1u];
    std::snprintf(provider, sizeof provider, "%p", static_cast<const void *>(&packs));
    const std::string key = std::string(provider) + '\n' + fileName + '\n' +
            std::to_string(info->size) + '\n' + std::to_string(info->stamp);
    // Readers of the same file at once wait for one read.
    std::shared_ptr<std::mutex> reading;
    {
        const std::lock_guard<std::mutex> lock(sharedFilesMutex);
        const auto found = sharedFiles.find(key);
        if (found != sharedFiles.end()) {
            if (auto alive = found->second.lock()) return alive;
        }
        auto &slot = readingFiles[key];
        if (!slot) slot = std::make_shared<std::mutex>();
        reading = slot;
    }
    const std::lock_guard<std::mutex> readLock(*reading);
    {
        const std::lock_guard<std::mutex> lock(sharedFilesMutex);
        const auto found = sharedFiles.find(key);
        if (found != sharedFiles.end()) {
            if (auto alive = found->second.lock()) return alive;
        }
    }
    // A file on the disk is mapped (packs are large: a copy kept them all in memory); else read.
    std::shared_ptr<const SharedPackBytes> bytes = MapFile(packs.LocalPath(Area::Packs, fileName));
    if (!bytes) {
        auto read = std::make_shared<std::vector<unsigned char>>();
        if (!packs.Read(Area::Packs, fileName, read.get())) return nullptr;
        const unsigned char *data = read->data();
        const std::size_t size = read->size();
        bytes = std::make_shared<const SharedPackBytes>(data, size, std::move(read));
    }
    const std::lock_guard<std::mutex> lock(sharedFilesMutex);
    // Expired entries go; a reader that got here first wins.
    for (auto entry = sharedFiles.begin(); entry != sharedFiles.end();) {
        entry = entry->second.expired() ? sharedFiles.erase(entry) : std::next(entry);
    }
    auto &slot = sharedFiles[key];
    if (auto alive = slot.lock()) return alive;
    slot = bytes;
    return bytes;
}

std::string LiveInstalledPackFiles() {
    const std::lock_guard<std::mutex> lock(sharedFilesMutex);
    std::string out;
    for (const auto &[key, file] : sharedFiles) {
        if (const auto alive = file.lock()) {
            const std::size_t name = key.find('\n');
            const std::size_t end = key.find('\n', name + 1u);
            out += key.substr(name + 1u, end - name - 1u) + " (" + std::to_string(alive.use_count() - 1) + " users) ";
        }
    }
    return out;
}

InstalledPackSession::InstalledPackSession() : outer_(activeSession) {
    if (outer_ == nullptr) activeSession = this;
}

InstalledPackSession::~InstalledPackSession() {
    if (activeSession == this) activeSession = outer_;
}

std::shared_ptr<const CPlugFilePack> OpenInstalledPack(
        const foreverviewer::assets::Provider &packs,
        const std::string &fileStem, const std::string &packName) {
    using foreverviewer::assets::Area;
    char provider[2u + 2u * sizeof(void *) + 1u];
    std::snprintf(provider, sizeof provider, "%p",
                  static_cast<const void *>(&packs));
    const std::string key = std::string(provider) + '\n' + fileStem + '\n' +
            packName;
    if (activeSession != nullptr) {
        const auto found = activeSession->packs_.find(key);
        if (found != activeSession->packs_.end()) return found->second;
    }
    std::vector<unsigned char> packList;
    InstalledPackKeyCatalog keys;
    auto pack = std::make_shared<CPlugFilePack>();
    if (!packs.Read(Area::Packs, "packlist.dat", &packList) ||
        !keys.LoadFromMemory(packList.data(), packList.size(),
                             "TmForever")) {
        return nullptr;
    }
    const auto bytes = SharedInstalledPackFile(packs, fileStem + ".pak");
    if (bytes == nullptr ||
        !pack->OpenShared(bytes, bytes->data(), bytes->size(), keys,
                          packName.c_str())) {
        return nullptr;
    }
    if (activeSession != nullptr) activeSession->packs_.emplace(key, pack);
    return pack;
}
