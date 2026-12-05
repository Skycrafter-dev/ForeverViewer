#pragma once

#include <array>
#include <cstdint>

namespace foreverviewer {

// The texture the game binds for an image file that fails to load: 8x8
// X8R8G8B8, black on even cells, the odd cells (x + y odd) yellow when
// (x + y) % 6 == 1 and red otherwise (read back from the game's device).
inline constexpr std::uint32_t NativeImageLoadFailureSize = 8u;

inline constexpr std::array<std::uint8_t, 4u> NativeImageLoadFailureTexel(
        std::uint32_t x, std::uint32_t y) {
    const std::uint32_t sum = x + y;
    if ((sum & 1u) == 0u) return {0u, 0u, 0u, 255u};
    return sum % 6u == 1u ? std::array<std::uint8_t, 4u>{255u, 255u, 0u, 255u}
                          : std::array<std::uint8_t, 4u>{255u, 0u, 0u, 255u};
}

// RGBA8 rows, top first.
inline std::array<std::uint8_t, 4u * NativeImageLoadFailureSize * NativeImageLoadFailureSize>
NativeImageLoadFailurePixels() {
    std::array<std::uint8_t, 4u * NativeImageLoadFailureSize * NativeImageLoadFailureSize> pixels{};
    for (std::uint32_t y = 0u; y < NativeImageLoadFailureSize; ++y) {
        for (std::uint32_t x = 0u; x < NativeImageLoadFailureSize; ++x) {
            const auto texel = NativeImageLoadFailureTexel(x, y);
            for (std::uint32_t channel = 0u; channel < 4u; ++channel)
                pixels[(y * NativeImageLoadFailureSize + x) * 4u + channel] = texel[channel];
        }
    }
    return pixels;
}

}  // namespace foreverviewer
