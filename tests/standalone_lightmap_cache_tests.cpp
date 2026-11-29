#include "app/viewer/standalone_lightmap_cache.h"
#include "app/viewer/native_lightmap_layout.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>

namespace {

std::filesystem::path TemporaryDirectory() {
    const auto nonce = std::chrono::steady_clock::now()
                               .time_since_epoch()
                               .count();
    return std::filesystem::temp_directory_path() /
           ("foreverviewer-lightmap-cache-" + std::to_string(nonce));
}

bool Fail(const char *message) {
    std::cerr << message << '\n';
    return false;
}

bool TestRoundTrip(const std::filesystem::path &root) {
    foreverviewer::StandaloneLightMapCacheEntry entry;
    entry.atlasSize = 64u;
    entry.packedAmbientDirectional = true;
    entry.inputHash = 0x0123456789abcdefull;
    entry.backend = "vk-1-10de:2d05";
    entry.instanceMappings = {{0.0f, 0.25f, 0.5f, 1.0f},
                              {-1.0f, 2.0f, 3.5f, 0.125f}};
    entry.levels = {std::vector<std::uint8_t>(2048u, 0x5au),
                    std::vector<std::uint8_t>(512u, 0xa5u)};
    // Missing parent directories are created.
    const std::filesystem::path path = root / "nested" / "entry.fvlm";
    if (!foreverviewer::WriteStandaloneLightMapCache(path, entry)) {
        return Fail("cache entry could not be written");
    }
    foreverviewer::StandaloneLightMapCacheEntry read;
    if (!foreverviewer::ReadStandaloneLightMapCache(path, &read) ||
        read.atlasSize != entry.atlasSize ||
        read.packedAmbientDirectional != entry.packedAmbientDirectional ||
        read.inputHash != entry.inputHash || read.backend != entry.backend ||
        read.instanceMappings != entry.instanceMappings ||
        read.levels != entry.levels) {
        return Fail("cache entry did not round-trip");
    }
    for (const auto &file : std::filesystem::directory_iterator(path.parent_path())) {
        if (file.path() != path) return Fail("cache write left its temporary file");
    }
    // An entry written before the identity existed reads as hash 0, "".
    std::filesystem::resize_file(path, std::filesystem::file_size(path) - 4u - 8u - 4u -
                                               entry.backend.size());
    if (!foreverviewer::ReadStandaloneLightMapCache(path, &read) || read.inputHash != 0u ||
        !read.backend.empty() || read.levels != entry.levels) {
        return Fail("entry without identity was not read");
    }
    entry.atlasSize = 8192u;
    entry.levels.push_back(std::vector<std::uint8_t>(128u, 0x11u));
    entry.levels.push_back(std::vector<std::uint8_t>(32u, 0x22u));
    if (!foreverviewer::WriteStandaloneLightMapCache(path, entry) ||
        !foreverviewer::ReadStandaloneLightMapCache(path, &read) || read.levels != entry.levels) {
        return Fail("four-level PC3 cache did not round-trip");
    }
    entry.levels.pop_back();
    if (foreverviewer::WriteStandaloneLightMapCache(path, entry)) {
        return Fail("incomplete PC3 mip chain was persisted");
    }
    return true;
}

bool TestRejectsDamagedEntries(const std::filesystem::path &root) {
    foreverviewer::StandaloneLightMapCacheEntry entry;
    entry.atlasSize = 32u;
    entry.levels = {std::vector<std::uint8_t>(512u, 1u),
                    std::vector<std::uint8_t>(128u, 2u)};
    const std::filesystem::path path = root / "damaged.fvlm";
    if (!foreverviewer::WriteStandaloneLightMapCache(path, entry)) {
        return Fail("damaged-entry fixture could not be written");
    }
    foreverviewer::StandaloneLightMapCacheEntry read;
    // Versions 1/2 persisted wrong partitions / only two mip levels;
    // Version 3 renormalized ambient vectors; version 4 used the wrong cone disk.
    // Version 5 still used fixed 2048 shadow render targets.
    // Version 6 discarded spot-light MIP levels before projection selection.
    for (const std::uint32_t oldVersion : {1u, 2u, 3u, 4u, 5u, 6u}) {
        std::fstream file(path, std::ios::binary | std::ios::in | std::ios::out);
        file.seekp(4);
        file.write(reinterpret_cast<const char *>(&oldVersion), sizeof oldVersion);
        file.close();
        if (foreverviewer::ReadStandaloneLightMapCache(path, &read)) {
            return Fail("obsolete atlas mapping version was accepted");
        }
    }
    if (!foreverviewer::WriteStandaloneLightMapCache(path, entry)) {
        return Fail("damaged-entry fixture could not be restored");
    }
    // Truncated: the level data is cut short.
    std::filesystem::resize_file(path, std::filesystem::file_size(path) - 40u);
    if (foreverviewer::ReadStandaloneLightMapCache(path, &read)) {
        return Fail("truncated cache entry was accepted");
    }
    // Wrong magic.
    std::ofstream(path, std::ios::binary) << "NOPE";
    if (foreverviewer::ReadStandaloneLightMapCache(path, &read)) {
        return Fail("foreign file was accepted as a cache entry");
    }
    if (foreverviewer::ReadStandaloneLightMapCache(root / "missing.fvlm",
                                                   &read)) {
        return Fail("missing cache entry was reported as read");
    }
    return true;
}

}  // namespace

int main() {
    const std::filesystem::path root = TemporaryDirectory();
    using foreverviewer::NativeLightMapMipLevelCount;
    const bool counts = NativeLightMapMipLevelCount(2048u) == 2u &&
            NativeLightMapMipLevelCount(4095u) == 2u &&
            NativeLightMapMipLevelCount(4096u) == 3u &&
            NativeLightMapMipLevelCount(8191u) == 3u &&
            NativeLightMapMipLevelCount(8192u) == 4u &&
            NativeLightMapMipLevelCount(16384u) == 5u;
    const bool passed = (counts || Fail("native mip count boundaries changed")) &&
            TestRoundTrip(root) && TestRejectsDamagedEntries(root);
    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
    return passed ? 0 : 1;
}
