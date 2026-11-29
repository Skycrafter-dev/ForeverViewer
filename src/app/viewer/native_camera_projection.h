#pragma once

#include "engine/rendering/native_frustum.h"
#include "engine/rendering/native_shader_projection.h"

#include <glm/glm.hpp>

namespace foreverviewer {

inline glm::mat4 NativeCameraOpenGlProjection(NativeFrustumMath::Matrix native) {
    // Start from the actual D3D projection, then change clip Z from [0,W]
    // to [-W,W]. The existing view reflects camera Z, so column 2 must also
    // be reflected. Do not recompute depth with the unused symmetric branch.
    for (std::size_t column = 0u; column < 4u; ++column) {
        native[8u + column] = static_cast<float>(NativeFloat::Add(
                NativeFloat::Multiply(native[8u + column], 2.0),
                -static_cast<double>(native[12u + column])));
    }
    glm::mat4 result(0.0f);
    for (std::size_t row = 0u; row < 4u; ++row) {
        for (std::size_t column = 0u; column < 4u; ++column) {
            const float value = native[row * 4u + column];
            result[column][row] = column == 2u ? -value : value;
        }
    }
    return result;
}

inline glm::mat4 NativeCameraOpenGlProjection(const NativeFrustumMath::Values &frustum) {
    return NativeCameraOpenGlProjection(
            NativeFrustumMath::Projection(false, frustum, true, 1u));
}

inline glm::mat4 NativeShaderOpenGlProjection(
        glm::mat4 projection, std::uint32_t requirementFlags) {
    if (!NativeShaderProjection::OverridesDepth(requirementFlags)) return projection;
    // Both overrides depend only on W. Undo the camera-Z reflection for
    // that row, apply the native operation, then transport the new Z row.
    NativeShaderProjection::Matrix native{};
    for (std::size_t column = 0u; column < 4u; ++column) {
        native[12u + column] = column == 2u
                ? -projection[column][3] : projection[column][3];
    }
    native = NativeShaderProjection::ApplyDepth(native, requirementFlags);
    for (std::size_t column = 0u; column < 4u; ++column) {
        const float depth = static_cast<float>(NativeFloat::Add(
                NativeFloat::Multiply(native[8u + column], 2.0),
                -static_cast<double>(native[12u + column])));
        projection[column][2] = column == 2u ? -depth : depth;
    }
    return projection;
}

} // namespace foreverviewer
