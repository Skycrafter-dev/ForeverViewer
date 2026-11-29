#include "app/viewer/standalone_lightmap_cache.h"
#include "app/viewer/native_lightmap_layout.h"

#include <cstring>
#include <fstream>
#include <functional>
#include <string>
#include <system_error>
#include <thread>

#if defined(_WIN32)
#include <process.h>
#define getpid _getpid
#else
#include <unistd.h>
#endif

namespace foreverviewer {

namespace {

constexpr char Magic[4] = {'F', 'V', 'L', 'M'};
constexpr char IdentityMagic[4] = {'F', 'V', 'L', 'I'};
// Bounds a corrupt length field before it becomes an allocation.
constexpr std::uint32_t MaximumElementCount = 64u * 1024u * 1024u;

void WriteU32(std::ofstream &output, std::uint32_t value) {
    output.write(reinterpret_cast<const char *>(&value), sizeof value);
}

bool ReadU32(std::ifstream &input, std::uint32_t *value) {
    return static_cast<bool>(
            input.read(reinterpret_cast<char *>(value), sizeof *value));
}

bool ReadBytes(std::ifstream &input, std::vector<std::uint8_t> *bytes) {
    std::uint32_t size = 0u;
    if (!ReadU32(input, &size) || size > MaximumElementCount) {
        return false;
    }
    bytes->resize(size);
    return size == 0u ||
           static_cast<bool>(input.read(
                   reinterpret_cast<char *>(bytes->data()), size));
}

}  // namespace

bool ReadStandaloneLightMapCache(const std::filesystem::path &path,
                                 StandaloneLightMapCacheEntry *entry) {
    if (entry == nullptr) return false;
    std::ifstream input(path, std::ios::binary);
    if (!input) return false;
    char magic[4]{};
    std::uint32_t version = 0u;
    std::uint32_t packed = 0u;
    std::uint32_t mappingCount = 0u;
    StandaloneLightMapCacheEntry result;
    if (!input.read(magic, sizeof magic) ||
        std::memcmp(magic, Magic, sizeof magic) != 0 ||
        !ReadU32(input, &version) ||
        version != StandaloneLightMapCacheVersion ||
        !ReadU32(input, &result.atlasSize) || !ReadU32(input, &packed) ||
        !ReadU32(input, &mappingCount) ||
        mappingCount > MaximumElementCount) {
        return false;
    }
    result.packedAmbientDirectional = packed != 0u;
    result.instanceMappings.resize(mappingCount);
    if (mappingCount != 0u &&
        !input.read(reinterpret_cast<char *>(result.instanceMappings.data()),
                    static_cast<std::streamsize>(
                            mappingCount * sizeof(std::array<float, 4u>)))) {
        return false;
    }
    std::uint32_t levelCount = 0u;
    if (!ReadU32(input, &levelCount) || result.atlasSize == 0u ||
        levelCount != NativeLightMapMipLevelCount(result.atlasSize)) {
        return false;
    }
    result.levels.resize(levelCount);
    for (auto &level : result.levels)
        if (!ReadBytes(input, &level) || level.empty()) return false;
    char identity[4]{};
    std::vector<std::uint8_t> backend;
    if (input.read(identity, sizeof identity) &&
        std::memcmp(identity, IdentityMagic, sizeof identity) == 0) {
        if (!input.read(reinterpret_cast<char *>(&result.inputHash),
                        sizeof result.inputHash) ||
            !ReadBytes(input, &backend) || backend.size() > 256u) {
            return false;
        }
        result.backend.assign(backend.begin(), backend.end());
    }
    *entry = std::move(result);
    return true;
}

bool WriteStandaloneLightMapCache(const std::filesystem::path &path,
                                  const StandaloneLightMapCacheEntry &entry) {
    if (entry.atlasSize == 0u || entry.backend.size() > 256u ||
        entry.levels.size() != NativeLightMapMipLevelCount(entry.atlasSize)) return false;
    for (const auto &level : entry.levels)
        if (level.empty()) return false;
    std::error_code ignored;
    std::filesystem::create_directories(path.parent_path(), ignored);
    // Writers of the same entry (processes sharing a cache) each use their
    // own temporary file; the last rename wins with a whole entry.
    std::filesystem::path temporary = path;
    temporary += ".tmp" + std::to_string(::getpid()) + "-" +
            std::to_string(std::hash<std::thread::id>{}(std::this_thread::get_id()));
    {
        std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
        if (!output) return false;
        output.write(Magic, sizeof Magic);
        WriteU32(output, StandaloneLightMapCacheVersion);
        WriteU32(output, entry.atlasSize);
        WriteU32(output, entry.packedAmbientDirectional ? 1u : 0u);
        WriteU32(output,
                 static_cast<std::uint32_t>(entry.instanceMappings.size()));
        output.write(
                reinterpret_cast<const char *>(entry.instanceMappings.data()),
                static_cast<std::streamsize>(
                        entry.instanceMappings.size() *
                        sizeof(std::array<float, 4u>)));
        WriteU32(output, static_cast<std::uint32_t>(entry.levels.size()));
        for (const auto &level : entry.levels) {
            WriteU32(output, static_cast<std::uint32_t>(level.size()));
            output.write(reinterpret_cast<const char *>(level.data()),
                         static_cast<std::streamsize>(level.size()));
        }
        output.write(IdentityMagic, sizeof IdentityMagic);
        output.write(reinterpret_cast<const char *>(&entry.inputHash),
                     sizeof entry.inputHash);
        WriteU32(output, static_cast<std::uint32_t>(entry.backend.size()));
        output.write(entry.backend.data(),
                     static_cast<std::streamsize>(entry.backend.size()));
        if (!output.flush()) {
            std::filesystem::remove(temporary, ignored);
            return false;
        }
    }
    std::error_code renamed;
    std::filesystem::rename(temporary, path, renamed);
    if (renamed) {
        std::filesystem::remove(temporary, ignored);
        return false;
    }
    return true;
}

}  // namespace foreverviewer
