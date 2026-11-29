#pragma once

#include <algorithm>
#include <cstdint>

namespace foreverviewer {

inline constexpr unsigned NativeShadowSlopeWidth = 2048u;
inline constexpr unsigned NativeShadowSlopeLevels = 12u;

// BitmapStdInitAll (0099b670), standard bitmap 8, SlopeInMip. These are
// L16/unsigned-normalized texels, not half floats or downsampled mip zero.
constexpr std::uint16_t NativeShadowSlopeMipTexel(unsigned level) {
    level = std::min(level, NativeShadowSlopeLevels - 1u);
    return level == 0u ? 0u : static_cast<std::uint16_t>(
            0xffffu >> (NativeShadowSlopeLevels - level - 1u));
}

inline float NativeShadowSlopeMipValue(unsigned level) {
    return static_cast<float>(NativeShadowSlopeMipTexel(level)) / 65535.0f;
}

} // namespace foreverviewer
