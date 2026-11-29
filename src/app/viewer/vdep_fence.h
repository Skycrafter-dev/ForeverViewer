#pragma once

#include "engine/rendering/native_frustum.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>

namespace foreverviewer {

inline bool NativeVDepInstanceVisible(
        const std::array<std::uint16_t, 4u> &filters,
        std::uint32_t itemVisibleId, std::uint32_t shaderVisibleId) {
    // TexRender_RenderTexture supplies the two authored filter pairs to
    // RenderZone; RenderVisual tests the tree shader before wrapping it.
    return (itemVisibleId & filters[0]) == (filters[0] & filters[1]) &&
            (shaderVisibleId & filters[2]) == (filters[2] & filters[3]);
}

inline std::array<float, 2u> NativeVDepViewportOriginScale() {
    // The camera render target reverses clip Y before D3D's inverted viewport.
    // Its captured (+0.5,+0.5) target origin therefore needs positive GL Y,
    // unlike the main view. The shared vertex shader negates this Y scale.
    return {1.0f, -1.0f};
}

inline unsigned int NativeVDepGutterPassCount(unsigned int postFlags) {
    // TexRender_RenderTexture reads the low byte at +24; TexRender_Gutter
    // caps it using CPlugBitmapRender::s_GutterTexelCountMax (2).
    return std::min(postFlags & 0xffu, 2u);
}

inline float NativeVDepAspect(unsigned int cameraFlags, float viewportAspect) {
    // TransformStackCameraPush inherits the main frustum unless the render
    // camera requests its constructor-default forced aspect (1.0).
    return (cameraFlags & 8u) != 0u ? 1.0f : viewportAspect;
}

inline NativeFrustumMath::Values NativeVDepPerspectiveFrustum(
        unsigned int cameraFlags, const NativeFrustumMath::Values &cameraFrustum,
        bool horizontalFov = false, float forcedAspect = 1.0f) {
    // TransformStackCameraPush, 0098e8f0: inherit the render frustum unless
    // forced aspect is requested. CPlugBitmapRenderCamera::Chunk does not
    // archive the ratio at +112, whose constructor default is 1.0
    // (00855fa0/00856150).
    if ((cameraFlags & 8u) == 0u) return cameraFrustum;
    const float fov = NativeFrustumMath::FieldOfView(cameraFrustum, horizontalFov);
    return horizontalFov
            ? NativeFrustumMath::PerspectiveHorizontal(fov, forcedAspect,
                    cameraFrustum[2], cameraFrustum[5])
            : NativeFrustumMath::Perspective(fov, forcedAspect,
                    cameraFrustum[2], cameraFrustum[5]);
}

inline float NativeVDepMipMaximum(float authoredMaximum,
                                  float frustumHalfHeight) {
    // CDx9ShaderKeeper's constant 172 converts the selected TreeMip range
    // from projected depth back to camera distance. Geometry quality only
    // selects the level; it is not another multiplier on this shader value.
    return authoredMaximum > 0.0f
            ? authoredMaximum / frustumHalfHeight
            : std::numeric_limits<float>::max();
}

} // namespace foreverviewer
