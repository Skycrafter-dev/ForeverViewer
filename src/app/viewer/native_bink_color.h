#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

namespace foreverviewer {

// Original Bink RGB24/RGB32 converter (DLL RVA 8000). PMULHW truncates
// before chroma terms are combined; a generic YUV matrix is not equivalent.
inline std::array<std::uint8_t, 3> NativeBinkRgb(
        std::uint8_t y, std::uint8_t cr, std::uint8_t cb) {
    const int luma = (static_cast<int>(y) * 64 * 0x4a89) >> 16;
    const int red = (static_cast<int>(cr) * 32 * 0x6810) >> 16;
    const int blue = (static_cast<int>(cb) * 16 * 0x6810) >> 16;
    // PADDSW, PSUBUSW(0x7000), PSRLW(4), with the native 24/32-bit
    // output biases at DLL +22540/+22550/+22560.
    const auto channel = [](int value) {
        return static_cast<std::uint8_t>(std::clamp(value, 0, 4095) >> 4);
    };
    return {{channel(luma + 2 * red - 3632),
             channel(luma - red - blue + 2215),
             channel(luma + 5 * blue - 4467)}};
}

inline void NativeBinkYuv420ToRgba(
        const std::uint8_t *y, std::ptrdiff_t yStride,
        const std::uint8_t *cb, std::ptrdiff_t cbStride,
        const std::uint8_t *cr, std::ptrdiff_t crStride,
        std::uint32_t width, std::uint32_t height,
        std::uint8_t *rgba, std::ptrdiff_t rgbaStride) {
    for (std::uint32_t row = 0; row < height; ++row) {
        auto *output = rgba + static_cast<std::ptrdiff_t>(row) * rgbaStride;
        const auto *luma = y + static_cast<std::ptrdiff_t>(row) * yStride;
        const auto *red = cr + static_cast<std::ptrdiff_t>(row / 2u) * crStride;
        const auto *blue = cb + static_cast<std::ptrdiff_t>(row / 2u) * cbStride;
        for (std::uint32_t x = 0; x < width; ++x) {
            const auto rgb = NativeBinkRgb(luma[x], red[x / 2u], blue[x / 2u]);
            output[4u * x] = rgb[0];
            output[4u * x + 1u] = rgb[1];
            output[4u * x + 2u] = rgb[2];
            output[4u * x + 3u] = 255u;
        }
    }
}

// AutoInitBitmap forces RGB565 for GPU video. DLL RVA 1b10 initializes
// a 2x2 bias pattern; RVA 6000 saturates before reducing each channel.
inline std::uint16_t NativeBinkRgb565(
        std::uint8_t y, std::uint8_t cr, std::uint8_t cb,
        std::uint32_t x, std::uint32_t row) {
    const int luma = (static_cast<int>(y) * 64 * 0x4a89) >> 16;
    const int red = (static_cast<int>(cr) * 32 * 0x6810) >> 16;
    const int blue = (static_cast<int>(cb) * 16 * 0x6810) >> 16;
    const int phase = static_cast<int>(2u * (x & 1u) + (row & 1u));
    const auto r = std::clamp(luma + 2 * red - 3632 + phase * 32, 0, 4095) >> 7;
    const auto g = std::clamp(luma - red - blue + 2215 + phase * 16, 0, 4095) >> 6;
    const auto b = std::clamp(luma + 5 * blue - 4467 + phase * 32, 0, 4095) >> 7;
    return static_cast<std::uint16_t>((r << 11) | (g << 5) | b);
}

inline void NativeBinkYuv420ToRgb565(
        const std::uint8_t *y, std::ptrdiff_t yStride,
        const std::uint8_t *cb, std::ptrdiff_t cbStride,
        const std::uint8_t *cr, std::ptrdiff_t crStride,
        std::uint32_t width, std::uint32_t height,
        std::uint16_t *pixels, std::ptrdiff_t pixelStride) {
    for (std::uint32_t row = 0; row < height; ++row) {
        auto *output = pixels + static_cast<std::ptrdiff_t>(row) * pixelStride;
        const auto *luma = y + static_cast<std::ptrdiff_t>(row) * yStride;
        const auto *red = cr + static_cast<std::ptrdiff_t>(row / 2u) * crStride;
        const auto *blue = cb + static_cast<std::ptrdiff_t>(row / 2u) * cbStride;
        for (std::uint32_t x = 0; x < width; ++x)
            output[x] = NativeBinkRgb565(luma[x], red[x / 2u], blue[x / 2u], x, row);
    }
}

} // namespace foreverviewer
