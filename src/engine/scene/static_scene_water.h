#pragma once

#include <array>
#include <cstdint>

// CHmsZone::Chunk 06004003 preserves the raw enable word and authored vectors.
struct StaticSceneWater {
    std::uint32_t enabled = 0u;
    std::array<float, 3> position{};
    std::array<float, 3> normal{0.0f, 1.0f, 0.0f};
};
