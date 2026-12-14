#pragma once

// The directional light's shadow cascades this frame: the base map over the
// casters' box and the PSSM splits along the view, each with its light view,
// projections and clip planes, and the split weights the receivers blend by.

#include "app/viewer/native_shadow_frame.h"
#include "app/viewer/native_world_clipping.h"
#include "engine/rendering/native_camera_view.h"
#include "engine/rendering/native_frustum.h"

#include <forevervalidator/experimental/physics_sandbox_types.h>

#include <glm/glm.hpp>

#include <array>
#include <cstddef>
#include <cstdint>

namespace foreverviewer {

// The base map and five PSSM splits.
inline constexpr std::size_t NativeShadowCascadeCount = 6u;

struct ShadowCascades {
    // The receivers' blend weights of the splits (scale, offset), and the
    // first split drawn (earlier ones are too fine for the base map's
    // texel size).
    std::array<glm::vec2, NativeShadowCascadeCount - 1u> splitWeights{};
    std::int32_t firstSplit = 0;
    // Per cascade: whether it draws; the light view-projection its casters
    // draw with and the projection its receivers sample with; its volume
    // (an orthographic frustum), native projection and light view; the
    // world planes that clip its casters.
    std::array<bool, NativeShadowCascadeCount> active{};
    std::array<glm::mat4, NativeShadowCascadeCount> lightViewProjections{};
    std::array<glm::mat4, NativeShadowCascadeCount> textureProjections{};
    std::array<NativeWorldFrustum, NativeShadowCascadeCount> frusta{};
    std::array<NativeFrustumMath::Matrix, NativeShadowCascadeCount> projections{};
    std::array<NativeCameraView::Pose, NativeShadowCascadeCount> views{};
    std::array<std::array<NativeWorldCullPlane, 6>, NativeShadowCascadeCount> planes{};
    // The light view the PSSM splits share.
    NativeShadowFrame::Pose pssmView{};
};

// Whether an instance takes part in the shadow pass as far as visibility
// goes: the decoration's "High" tree casts whatever the background quality
// shows (the Low tree only replaces it on screen), and a hidden tree with
// its own caster bit casts without being drawn (Island's pillar
// IslandShadowCaster meshes: the game draws them into every cascade that
// reaches them).
inline bool CastsWhileShown(const forevervalidator::experimental::PhysicsSandboxRenderInstance &instance) {
    return instance.visible || instance.castsShadows ||
            (instance.backgroundBranch == 1u && instance.backgroundBranchVisible);
}

}  // namespace foreverviewer
