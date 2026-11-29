#pragma once

#include <cstdint>
#include <vector>

namespace foreverviewer {

// TexRender_RenderTexture (00996f10). The device's ordered list includes zero.
// A request above the entire list falls back to single-sample, not its maximum.
inline unsigned NativeWaterSampleCount(std::uint32_t bitmapFlags54,
        unsigned resolveState, const std::vector<unsigned> &supported) {
    const unsigned requested = (bitmapFlags54 >> 4u) & 15u;
    if (requested == 0u || resolveState == 2u) return 0u;
    for (std::size_t index = 0; index < supported.size(); ++index) {
        if (supported[index] < requested) continue;
        if (supported[index] > requested && index != 0u) --index;
        return supported[index];
    }
    return 0u;
}

inline bool NativeWaterNeedsResolve(std::uint32_t bitmapFlags54, unsigned samples) {
    return (bitmapFlags54 & 0xf0u) != 0u && samples != 0u;
}

struct NativeWaterMultisampleTarget {
    std::uint32_t color = 0u;  // vk::TextureId
    std::uint32_t depth = 0u;
    int width = 0;
    int height = 0;
    unsigned samples = 0u;
};

} // namespace foreverviewer
