#pragma once

#include <array>
#include <cstdint>

namespace foreverviewer {

struct NativeProjectorColor {
    std::array<float, 3> base;
    std::array<float, 3> diffuse;
};

// ComputeColorFromBitmapProjector (0089ad80) and SetBaseRGB (00834ec0).
// The native setter does not update specular, shadow or flare state.
inline NativeProjectorColor NativeProjectorColorFromRgb(
        const std::array<std::uint8_t, 3> &rgb,
        float intensity, float diffuseMultiplier) {
    NativeProjectorColor result{};
    volatile float scale = diffuseMultiplier * intensity;
    for (unsigned c = 0; c < 3; ++c) {
        volatile float base = static_cast<float>(rgb[c]) * 0.003921568859368563f;
        volatile float diffuse = base * scale;
        result.base[c] = base;
        result.diffuse[c] = diffuse;
    }
    return result;
}

} // namespace foreverviewer
