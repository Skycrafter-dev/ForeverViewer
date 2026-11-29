#pragma once

#include "native_shadow_caster_scene.h"
#include "native_world_shadow_projection.h"

namespace foreverviewer {

struct NativeDirectionalShadowCasterPass {
    NativeVisualTransform::Pose view{};
    NativeWorldShadowProjection::State projection{};
    std::array<float, 3> lightDirection{};
    NativeDirectionalShadowBiasSettings group{};
};

struct NativeShadowCasterSceneConstants {
    std::array<std::array<float, 4>, 5> vertex{};
    float slopeCoordinateScale = 0.0f;
};

// Directional floating Shadow_RenderCaster -> LoadContext -> GPU_LoadCstFloats.
// Keep the retained tree pushes, the active clipping projection and the
// separate RedAsZ plane. A receiver texture matrix is not a caster projection.
inline std::optional<NativeShadowCasterSceneConstants> BuildNativeShadowCasterSceneConstants(
        const NativeWorldObjectVisual &visual, std::uint32_t sourceShaderFlags,
        const NativeDirectionalShadowCasterPass &pass) {
    if ((pass.projection.flags & 3u) != 2u || !pass.projection.orthographic) return std::nullopt;
    const NativeShadowCasterLight light{pass.projection.flags, false, pass.lightDirection, pass.group.extra};
    const auto location = BuildNativeShadowCasterSceneLocation(visual, pass.view, sourceShaderFlags, light);
    if (!location) return std::nullopt;
    return NativeShadowCasterSceneConstants{
        BuildNativeShadowCasterVertexConstants(location->modelView, pass.projection.activeProjection,
                                               pass.projection.cameraDepthPlane),
        BuildNativeShadowCasterPixelConstants(&pass.group)[1]};
}

} // namespace foreverviewer
