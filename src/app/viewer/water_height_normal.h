#pragma once

#include "engine/rendering/native_height_normal.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>
#include <glm/glm.hpp>

namespace foreverviewer {

constexpr bool NativeMaterialNormalTextureAllowed(int materialMode,
                                                  bool hasTangents) {
    // Sea normals are sampled in world XZ; native water vertices contain
    // position and color only, without a tangent frame. Projected surfaces
    // likewise construct their (+X, -Z, N) frame in the shader.
    return hasTangents || materialMode == 20 || materialMode == 30 ||
            materialMode == 53 || materialMode == 62;
}

inline float NativeWaterFrustumSpan(float waveStep) {
    // TexRender_Water_PlaneR adds half the wave span on each side.
    return std::max(1.0f + waveStep, 1e-4f);
}

constexpr bool NativeWaterUsesEnvironment(std::uint32_t flags,
                                          bool waterGeometry) {
    return (flags & 2u) != 0u && !waterGeometry && (flags & 0x400u) == 0u;
}

constexpr bool NativeWaterFogEnabled(std::uint32_t waterFlags) {
    // RenderVisual queues StdShader 26-31 only for fog-enabled refraction.
    return (waterFlags & 0x102u) == 0x100u;
}

inline glm::vec2 NativeWaterFogUv(const glm::vec3 &worldPosition,
                                 const glm::vec3 &eyePosition,
                                 const glm::vec4 &waterPlane,
                                 float maximumDepth, float dayTime) {
    const glm::vec3 eyeToPosition = worldPosition - eyePosition;
    const float depth = std::max(
            glm::dot(waterPlane, glm::vec4(worldPosition, 1.0f)), 0.0f);
    const float divisor = std::max(
            depth, glm::dot(glm::vec3(waterPlane), eyeToPosition));
    const float numerator = glm::length(eyeToPosition) * depth;
    // StdShader 26-29 keeps the quotient until tex2Dproj, including 0/0.
    return glm::vec2(dayTime * divisor,
            divisor - numerator * (1.0f / maximumDepth)) * (1.0f / divisor);
}

inline bool NativeWaterInstanceVisible(
        const std::array<std::uint16_t, 4u> &filters, bool reflection,
        std::uint32_t itemVisibleId, std::uint32_t shaderVisibleId) {
    // SPlugVisibleFilterOptim::IsIdRejected. Refraction additionally requires
    // shader-visible bit 2 in TexRender_Water_PlaneR.
    const std::uint32_t shaderMask = filters[2] | (reflection ? 0u : 4u);
    const std::uint32_t shaderValue = (filters[2] & filters[3]) |
            (reflection ? 0u : 4u);
    return (itemVisibleId & filters[0]) == (filters[0] & filters[1]) &&
            (shaderVisibleId & shaderMask) == shaderValue;
}

inline glm::mat4 NativeWaterEnvironmentProjection(
        const glm::mat4 &projection, const glm::mat4 &cameraToWorld) {
    // StdShader constant 18, GbxCameraProjRotWorld: affine Z unprojection,
    // not the homogeneous inverse projection used by the panorama sky.
    const float p22 = (1.0f - projection[2][2]) * 0.5f;
    const float p23 = projection[3][2] * 0.5f;
    glm::mat4 rays(0.0f);
    rays[0][0] = 1.0f / projection[0][0];
    rays[1][1] = 1.0f / projection[1][1];
    rays[2][2] = -1.0f / p22;
    rays[3][2] = p23 / p22;
    return glm::mat4(glm::mat3(cameraToWorld)) * rays;
}

// Compatibility helper for the native Y-up height-normal producer.
inline glm::vec3 WaterHeightNormal(const std::vector<std::uint8_t> &heights,
                                  std::uint32_t width, std::uint32_t height,
                                  std::uint32_t x, std::uint32_t y,
                                  float scale) {
    const auto normal = NativeHeightNormal::At(heights.data(), width, height, x, y, scale, true);
    return {normal[0], normal[1], normal[2]};
}

} // namespace foreverviewer
