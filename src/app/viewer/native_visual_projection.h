#pragma once

#include "engine/rendering/native_shader_projection.h"
#include "engine/rendering/native_visual_transform.h"

#include <algorithm>
#include <cstdint>
#include <glm/glm.hpp>

namespace foreverviewer {

inline constexpr bool NativeGeneratedVisualProjection(
        std::uint32_t shaderClassId, std::uint32_t shaderQuality,
        bool passesComplete, bool firstVertexProgramPresent) {
    // SetSupportedDevice enables GenerateVshFromFixedPipe at PC3. Its
    // GetFixedVHlsl requires CPlugShaderGeneric (also implemented by
    // CPlugShaderApply) and emits GbxVisualPrCamera.
    const bool generic = shaderClassId == 0x09004000u || shaderClassId == 0x09026000u;
    return shaderQuality >= 3u && generic &&
            passesComplete && !firstVertexProgramPresent;
}

template<typename Material>
inline bool NativeMaterialUsesVisualProjection(
        const Material &material, std::uint32_t shaderQuality) {
    if (std::any_of(material.shaderPasses.begin(), material.shaderPasses.end(),
            [](const auto &pass) {
                return !pass.vertexProgram.sourcePath.empty() || !pass.vertexProgram.source.empty();
            })) return true;
    bool firstVertexProgramPresent = false;
    if (!material.shaderPasses.empty()) {
        const auto &program = material.shaderPasses.front().vertexProgram;
        firstVertexProgramPresent = program.classId != 0u || program.usesFileReference ||
                !program.sourcePath.empty() || !program.selectedPath.empty() || !program.source.empty();
    }
    return NativeGeneratedVisualProjection(material.shaderClassId, shaderQuality,
            material.shaderPassesComplete, firstVertexProgramPresent);
}

// Zero retains the separate world-space path; one uses visual coordinates;
// two uses the identity TreePacked stream; three uses its retained local frame.
inline int NativeVisualProjectionCoordinates(
        bool programmable, bool sprite, bool dynamicVehicle,
        bool packed, bool hasPackedWorldPosition, bool preparedSprite = false,
        bool hasPackedFramePosition = false) {
    if (sprite) return programmable && preparedSprite && !dynamicVehicle ? 1 : 0;
    if (!programmable || dynamicVehicle ||
        (packed && !hasPackedWorldPosition && !hasPackedFramePosition)) return 0;
    if (hasPackedFramePosition) return 3;
    return hasPackedWorldPosition ? 2 : 1;
}

inline NativeVisualTransform::Pose NativeVisualWorldPose(const glm::mat4 &world) {
    return {{world[0][0], world[1][0], world[2][0],
             world[0][1], world[1][1], world[2][1],
             world[0][2], world[1][2], world[2][2],
             world[3][0], world[3][1], world[3][2]}};
}

inline NativeVisualTransform::Pose NativeVisualViewPose(const glm::mat4 &view) {
    auto result = NativeVisualWorldPose(view);
    // The existing GL camera view reflects its output Z, not its input Z.
    for (const auto index : {6u, 7u, 8u, 11u}) result[index] = -result[index];
    return result;
}

inline glm::mat4 NativeVisualClipMatrix(
        const NativeVisualTransform::Matrix &projection,
        const NativeVisualTransform::Pose &modelView,
        std::uint32_t requirements) {
    const auto native = NativeVisualTransform::Project(modelView,
            NativeShaderProjection::ApplyDepth(projection, requirements));
    glm::mat4 result(0.0f);
    for (std::size_t row = 0; row < 4; ++row) {
        for (std::size_t column = 0; column < 4; ++column) {
            result[column][row] = native[row * 4 + column];
        }
    }
    // Keep D3D clip Z until after the vertex product. Converting matrix
    // coefficients before multiplication changes the native rounding path.
    return result;
}

inline glm::mat4 NativeVisualClipMatrix(
        const NativeVisualTransform::Matrix &projection,
        const glm::mat4 &view, const glm::mat4 &model,
        std::uint32_t requirements, bool worldSpace) {
    const auto camera = NativeVisualViewPose(view);
    // RenderStaticGridVisual copies the camera for identity TreePacked.
    const auto modelView = worldSpace ? camera : NativeVisualTransform::Compose(
            NativeVisualWorldPose(model), camera);
    return NativeVisualClipMatrix(projection, modelView, requirements);
}

} // namespace foreverviewer
