#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace foreverviewer {

// A finished standalone light-map bake: its per-instance atlas mappings and
// the native-count DXT1 levels the renderer uploads. Embedding hosts persist these so
// an unchanged scene does not re-bake on every launch. Whoever names the
// cache file owns its key: it must change whenever a bake input changes.
struct StandaloneLightMapCacheEntry {
    std::uint32_t atlasSize = 0u;
    bool packedAmbientDirectional = false;
    // LightMapBakeInputHash of the bake's inputs and device, and the bake's
    // backend. They follow the levels, so readers that predate them still
    // read the entry; an entry without them reads as hash 0, backend "".
    std::uint64_t inputHash = 0u;
    std::string backend;
    std::vector<std::array<float, 4u>> instanceMappings;
    std::vector<std::vector<std::uint8_t>> levels;
};

// Bump when the baker's output changes for identical inputs.
inline constexpr std::uint32_t StandaloneLightMapCacheVersion = 7u;

bool ReadStandaloneLightMapCache(const std::filesystem::path &path,
                                 StandaloneLightMapCacheEntry *entry);

// Writes through a temporary file and a rename, so readers never observe a
// partial entry.
bool WriteStandaloneLightMapCache(const std::filesystem::path &path,
                                  const StandaloneLightMapCacheEntry &entry);

}  // namespace foreverviewer
