#pragma once

#include "engine/core/native_float.h"

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace NativeImageFilter {

inline std::optional<std::array<std::uint8_t, 4>> WrappedBilinearRgba(
        const std::vector<std::uint8_t> &pixels, std::uint32_t width,
        std::uint32_t height, float u, float v) {
    using namespace NativeFloat;
    if (width == 0u || height == 0u || pixels.size() % 4u != 0u ||
            pixels.size() / 4u / width != height || pixels.size() / 4u % width != 0u)
        return std::nullopt;
    const float x = static_cast<float>(Multiply(width, u));
    const float y = static_cast<float>(Multiply(height, v));
    // FilterWrappedPixel (00850110): two stored half-pixel subtractions,
    // then nearest-even FISTP, not floor or a pre-wrapped UV coordinate.
    const auto index = [](float value) {
        return std::nearbyint(static_cast<float>(Add(
                static_cast<float>(Add(value, -0.5)), -0.5)));
    };
    const double roundedX = index(x), roundedY = index(y);
    if (!std::isfinite(roundedX) || !std::isfinite(roundedY) ||
            roundedX < -0x1p31 || roundedX >= 0x1p31 ||
            roundedY < -0x1p31 || roundedY >= 0x1p31) return std::nullopt;
    const auto ix = static_cast<std::int32_t>(roundedX);
    const auto iy = static_cast<std::int32_t>(roundedY);
    const float tx = static_cast<float>(Add(x, -Add(ix, 0.5)));
    const float ty = static_cast<float>(Add(y, -Add(iy, 0.5)));
    const float rx = static_cast<float>(Add(1.0, -tx));
    const float ry = static_cast<float>(Add(1.0, -ty));
    const std::array<float, 4> weights{
            static_cast<float>(Multiply(ry, rx)), static_cast<float>(Multiply(ry, tx)),
            static_cast<float>(Multiply(rx, ty)), static_cast<float>(Multiply(tx, ty))};
    const float reciprocal = static_cast<float>(Divide(1.0,
            Add(Add(Add(weights[1], weights[0]), weights[2]), weights[3])));
    std::array<std::size_t, 4> offsets;
    for (std::uint32_t i = 0; i < 4u; ++i) {
        const auto px = ((width << 7u) + static_cast<std::uint32_t>(ix) + (i & 1u)) % width;
        const auto py = ((height << 7u) + static_cast<std::uint32_t>(iy) + (i >> 1u)) % height;
        offsets[i] = (static_cast<std::size_t>(py) * width + px) * 4u;
    }
    std::array<std::uint8_t, 4> result;
    for (std::size_t channel = 0; channel < result.size(); ++channel) {
        const double sum = Add(Add(Add(Multiply(pixels[offsets[1] + channel], weights[1]),
                Multiply(pixels[offsets[0] + channel], weights[0])),
                Multiply(pixels[offsets[2] + channel], weights[2])),
                Multiply(pixels[offsets[3] + channel], weights[3]));
        const double value = Multiply(sum, reciprocal);
        if (!std::isfinite(value) || value < -0x1p31 || value >= 0x1p31) return std::nullopt;
        result[channel] = static_cast<std::uint8_t>(static_cast<std::int32_t>(value));
    }
    return result;
}

} // namespace NativeImageFilter
