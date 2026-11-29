#pragma once

#include "engine/rendering/native_visual_transform.h"

#include <array>
#include <cstdint>
#include <optional>

namespace foreverviewer {

using NativeScreenTextureRows = std::array<std::array<float, 4>, 3>;

// CPlugBitmap::SetOrigin (00840d70) changes only the top-origin bit.
inline std::uint32_t NativeBitmapOrigin(std::uint32_t flags54, bool top) {
    return (flags54 & ~0x400u) | (top ? 0x400u : 0u);
}

// GPU_LoadCstFloats (009b8ca0), position generator 16. The caller supplies
// the active visual projection, not the water capture's camera projection.
// Width and height are the nonzero file-generator dimensions. Each vector
// operation stores binary32 before the next PC24 operation.
inline NativeScreenTextureRows NativeScreenTextureProjection(
        const NativeVisualTransform::Matrix &visualProjection,
        std::uint32_t width, std::uint32_t height,
        std::uint32_t viewportFlags, std::uint32_t bitmapFlags54,
        const std::optional<std::array<float, 6>> &xy = std::nullopt) {
    using namespace NativeFloat;
    NativeScreenTextureRows rows{};
    const float sx = static_cast<float>(Add(Divide(1.0, static_cast<double>(width)), 1.0));
    const float sy = static_cast<float>(Add(Divide(1.0, static_cast<double>(height)), 1.0));
    const bool flipY = ((viewportFlags ^ (bitmapFlags54 >> 9u)) & 2u) != 0;
    for (std::size_t column = 0; column < 4; ++column) {
        const float w = visualProjection[12 + column];
        const float x = static_cast<float>(Multiply(sx, w));
        const float y = static_cast<float>(Multiply(sy, w));
        const float bx = static_cast<float>(Add(x, visualProjection[column]));
        const float by = static_cast<float>(flipY ? Add(y, -visualProjection[4 + column])
                                                 : Add(y, visualProjection[4 + column]));
        rows[0][column] = static_cast<float>(Multiply(bx, 0.5));
        rows[1][column] = static_cast<float>(Multiply(by, 0.5));
        rows[2][column] = w;
    }
    if (xy) {
        // The optional sampler transform follows the projection through
        // GmIso4::SetXY and Mult, including its stored translation order.
        const auto &t = *xy;
        const NativeVisualTransform::Pose position{{rows[0][0], rows[0][1], rows[0][2],
                rows[1][0], rows[1][1], rows[1][2], rows[2][0], rows[2][1], rows[2][2],
                rows[0][3], rows[1][3], rows[2][3]}};
        const NativeVisualTransform::Pose transform{{
                t[0], t[1], 0, t[2], t[3], 0, 0, 0, 1, t[4], t[5], 0}};
        const auto combined = NativeVisualTransform::Compose(position, transform);
        for (std::size_t row = 0; row < 3; ++row) {
            for (std::size_t column = 0; column < 3; ++column)
                rows[row][column] = combined[row * 3 + column];
            rows[row][3] = combined[9 + row];
        }
    }
    return rows;
}

} // namespace foreverviewer
