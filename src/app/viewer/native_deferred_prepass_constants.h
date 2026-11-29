#pragma once

#include "engine/rendering/native_frustum.h"
#include "engine/rendering/native_visual_transform.h"

#include <array>
#include <cstdint>

namespace foreverviewer {

// GPU_LoadCstFloats (009b8ca0), loads 0 and 7 (depth) or 0 and 4
// (face normals). Camera Z is the retained model-view's third row, not
// projected Z or the shadow caster's normalized custom depth plane.
inline std::array<std::array<float, 4>, 8> BuildNativeDeferredPrepassVertexConstants(
        bool faceNormals, const NativeVisualTransform::Pose &modelView,
        const NativeVisualTransform::Matrix &activeProjection) {
    const auto projected = NativeVisualTransform::Project(modelView, activeProjection);
    std::array<std::array<float, 4>, 8> result{};
    for (std::size_t row = 0; row < 4; ++row)
        for (std::size_t column = 0; column < 4; ++column)
            result[row][column] = projected[row * 4 + column];
    if (faceNormals) {
        for (std::size_t row = 0; row < 3; ++row)
            result[4 + row] = {modelView[row * 3], modelView[row * 3 + 1],
                    modelView[row * 3 + 2], modelView[9 + row]};
    } else result[4] = {modelView[6], modelView[7], modelView[8], modelView[11]};
    return result;
}

struct NativeDeferredPrepassPixelConstants {
    std::array<std::array<float, 4>, 2> registers{};
    unsigned count = 0u;
};

// GPU_LoadCstFloats (009b8ca0), load IDs 140 and 115. The generated
// GeomToDepth/GeomToFaceNormalInC shaders select these registers; their
// texkill compares the sampled alpha directly, before DX9 alpha-test rounding.
inline NativeDeferredPrepassPixelConstants BuildNativeDeferredPrepassPixelConstants(
        bool faceNormals, bool outputAlpha, bool orthographic,
        const NativeFrustumMath::Values &frustum, std::uint32_t alphaReference) {
    using namespace NativeFloat;
    NativeDeferredPrepassPixelConstants result;
    if (!faceNormals) {
        const float nearZ = orthographic ? static_cast<float>(Add(frustum[2],
                -static_cast<double>(frustum[5]))) : frustum[2];
        const double farZ = orthographic ? Add(frustum[2], frustum[5]) : frustum[5];
        const float inverseRange = static_cast<float>(Divide(1.0, Add(farZ, -static_cast<double>(nearZ))));
        result.registers[result.count++] = {inverseRange,
                static_cast<float>(Multiply(inverseRange, -static_cast<double>(nearZ))), 0.0f, 1.0f};
    }
    if (outputAlpha) {
        // FILD is exact; the unsigned correction FADD rounds at PC24.
        const auto convert = [](std::uint32_t value) {
            const double signedValue = value < 0x80000000u
                    ? static_cast<double>(value) : static_cast<double>(value) - 4294967296.0;
            return value < 0x80000000u ? signedValue : Add(signedValue, 4294967296.0);
        };
        result.registers[result.count++] = {static_cast<float>(Divide(convert(alphaReference), 255.0)),
                static_cast<float>(Divide(convert(alphaReference + 2u), 255.0)),
                static_cast<float>(Divide(convert(alphaReference - 2u), 255.0)), 1.0f};
    }
    return result;
}

} // namespace foreverviewer
