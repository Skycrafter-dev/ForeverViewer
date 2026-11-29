#pragma once

#include "native_world_object_culling.h"
#include "engine/rendering/native_visual_transform.h"

namespace foreverviewer {

struct NativeWorldVisualLocation {
    NativeVisualTransform::Pose world{};
    NativeVisualTransform::Pose modelView{};
};

// RenderStaticGridVisual (0052c9b0) copies the camera for location zero;
// RenderStaticGridTree (00531cc0) and RenderCorpus start from a world pose.
// RenderTree (0052fe40) then pushes world and model-view independently. The
// provider must already exclude unsupported transform-replacing callbacks.
inline std::optional<NativeWorldVisualLocation> BuildNativeWorldVisualLocation(
        const NativeWorldObjectVisual &visual, const NativeVisualTransform::Pose &camera) {
    if (!visual.world && !visual.localTransforms.empty()) return std::nullopt;
    NativeWorldVisualLocation result;
    result.world = visual.world.value_or(NativeVisualTransform::Pose{{1,0,0,0,1,0,0,0,1,0,0,0}});
    result.modelView = visual.world ? NativeVisualTransform::Compose(result.world, camera) : camera;
    for (const auto &local : visual.localTransforms) {
        result.world = NativeVisualTransform::Compose(local, result.world);
        result.modelView = NativeVisualTransform::Compose(local, result.modelView);
    }
    return result;
}

} // namespace foreverviewer
