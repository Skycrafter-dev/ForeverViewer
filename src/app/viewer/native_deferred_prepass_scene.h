#pragma once

#include "native_deferred_prepass_constants.h"
#include "native_world_visual_location.h"

namespace foreverviewer {

struct NativeDeferredPrepassScenePass {
    NativeVisualTransform::Pose view{};
    NativeVisualTransform::Matrix activeProjection{};
    NativeFrustumMath::Values frustum{};
    bool orthographic = false;
};

struct NativeDeferredPrepassSceneConstants {
    std::array<std::array<float, 4>, 8> vertex{};
    NativeDeferredPrepassPixelConstants pixel;
};

// Both forced RenderDelayeds consumers (0099f170/0099f360) restore the
// collected location before the depth/normal keeper. Source shader matrix
// depth overrides and caster bias must not be reapplied. The lifecycle
// supplies the opaque keeper for Basic queues too; unforced Basic draws
// retaining their source keeper are outside this forced-program path.
inline std::optional<NativeDeferredPrepassSceneConstants> BuildNativeDeferredPrepassSceneConstants(
        const NativeWorldObjectVisual &visual, const NativeDeferredPrepassScenePass &pass,
        bool faceNormals, bool outputAlpha, std::uint32_t alphaReference) {
    const auto location = BuildNativeWorldVisualLocation(visual, pass.view);
    if (!location) return std::nullopt;
    return NativeDeferredPrepassSceneConstants{
        BuildNativeDeferredPrepassVertexConstants(faceNormals, location->modelView, pass.activeProjection),
        BuildNativeDeferredPrepassPixelConstants(faceNormals, outputAlpha, pass.orthographic,
                                               pass.frustum, alphaReference)};
}

} // namespace foreverviewer
