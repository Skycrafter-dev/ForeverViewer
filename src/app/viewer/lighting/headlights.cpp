#include "app/viewer/lighting/headlights.h"


#include "app/viewer/draw_profile.h"
#include "app/viewer/frame/frame_context.h"
#include "app/viewer/frame/instance_visibility.h"
#include "app/viewer/render_diagnostics.h"
#include "app/viewer/renderer_internals.h"
#include "app/viewer/renderer_shared.h"
#include "app/viewer/renderer_vehicle_shadows.h"
#include "app/viewer/renderer_water_capture.h"
#include "app/viewer/vehicle/vehicle_frame.h"

#include <glm/gtc/type_ptr.hpp>

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace foreverviewer {

namespace sandbox = forevervalidator::experimental;

namespace {

// The world material modes whose native shaders are PX2 permutations with a
// projector input added to their vertex light (world.frag's uHeadlightPass).
bool NativeHeadlightReceiverMode(int mode) {
    switch (mode) {
    case 10: case 11: case 13: case 14: case 15: case 16: case 17: case 18: case 19:
    case 24: case 25: case 29: case 32: case 38: case 46: case 48:
        return true;
    default:
        return false;
    }
}

}  // namespace

// The vehicle tree shows its headlight projector with the night lights:
// Sunset and Night moods (no projector permutation draws in Day or
// Sunrise races), unless the display's car projectors are None.
std::optional<HeadlightPass> Renderer::FindHeadlightPass(const VehicleFrame &vehicle, std::uint32_t activeVehicleLod) const {
if (sceneTextures_.headlightTexture != 0u && vehicle_.localVehicleVisible && mood_.vehicleRearRunningLightEnabled &&
    options_.carProjector &&
    CACHED_GETENV("FOREVERVIEWER_NO_HEADLIGHTS") == nullptr) {
    for (const auto &light : scene_->lights) {
        if (!light.dynamicVehicle || !light.visible || light.lodLevel != activeVehicleLod ||
            light.type != sandbox::PhysicsSandboxRenderLightType::Frustum || light.frustumOrthographic ||
            light.projectorBitmapPath.empty() || !(light.frustumHalfExtents.x > 0.0f) ||
            !(light.frustumHalfExtents.y > 0.0f) || !(light.frustumHalfExtents.z > 0.0f)) continue;
        HeadlightPass pass;
        const glm::mat4 lightWorld = vehicle.toWorld * ToMatrix(light.worldTransform);
        pass.worldToLight = glm::inverse(lightWorld);
        pass.half = glm::vec3(light.frustumHalfExtents.x, light.frustumHalfExtents.y, light.frustumHalfExtents.z);
        // u, v (times depth) and depth from the light's local frame.
        // The game's projector texture holds the image upside down (its
        // bound CarLights level is the DDS flipped vertically), so v
        // runs against the light's y.
        glm::mat4 scale(0.0f);
        scale[0][0] = 0.5f / pass.half.x;
        scale[1][1] = -0.5f / pass.half.y;
        scale[2][0] = 0.5f;
        scale[2][1] = 0.5f;
        scale[2][3] = 1.0f;
        pass.projection = scale * pass.worldToLight;
        pass.position = glm::vec4(glm::vec3(lightWorld[3]), 1.0f / (pass.half.z * pass.half.z));
        pass.color = glm::vec3(light.color.x, light.color.y, light.color.z);
        pass.baseColor = glm::vec3(light.baseColor.x, light.baseColor.y, light.baseColor.z);
        return pass;
    }
}
    return std::nullopt;
}

// Whether the headlight's frustum reaches the instance (its bounding
// sphere against the frustum's planes).
bool Renderer::HeadlightReaches(const HeadlightPass &pass, const sandbox::PhysicsSandboxRenderInstance &instance) const {
    const std::size_t index = static_cast<std::size_t>(&instance - scene_->instances.data());
    if (index >= instanceWorldBoxes_.size()) return false;
    const auto &box = instanceWorldBoxes_[index];
    if (box[3] < 0.0f) return true;
    const glm::vec3 sideX = glm::normalize(glm::vec3(1.0f, 0.0f, -pass.half.x));
    const glm::vec3 sideY = glm::normalize(glm::vec3(0.0f, 1.0f, -pass.half.y));
    const float radius = glm::length(glm::vec3(box[3], box[4], box[5]));
    const glm::vec3 center(pass.worldToLight * glm::vec4(box[0], box[1], box[2], 1.0f));
    if (center.z < -radius || glm::length(center) > pass.half.z + radius) return false;
    const glm::vec3 mirroredX(std::fabs(center.x), center.y, center.z);
    const glm::vec3 mirroredY(center.x, std::fabs(center.y), center.z);
    return glm::dot(sideX, mirroredX) <= radius && glm::dot(sideY, mirroredY) <= radius;
}

// Whether the headlight reaches what an instance's draw draws: a packed
// object's member's, any of its group's members (DrawGameWorld draws the
// projector programs for them).
bool Renderer::HeadlightReachesDraw(const HeadlightPass &pass, const sandbox::PhysicsSandboxRenderInstance &instance) const {
    const auto index = static_cast<std::size_t>(&instance - scene_->instances.data());
    if (index < packedDraws_.instanceGroup.size() && packedDraws_.instanceGroup[index] >= 0) {
        for (const auto member : packedDraws_.groups[static_cast<std::size_t>(packedDraws_.instanceGroup[index])].members)
            if (HeadlightReaches(pass, scene_->instances[member])) return true;
        return false;
    }
    return HeadlightReaches(pass, instance);
}

// Draws the receivers in `list` that the headlight's frustum reaches again,
// adding the projector's term. (Under the game's programs the receivers
// draw their projector programs in the scene pass instead: those add the
// projector to their own light.)
void Renderer::DrawHeadlightPass(vk::DrawState &ds, const FrameContext &frame, const HeadlightPass &pass,
                                 const std::vector<const sandbox::PhysicsSandboxRenderInstance *> &list) {
    // The instance-ID image has no additive terms.
    return;  // (The game's projector programs draw the headlight in the scene pass.)
    if (frame.diagnostics.instanceIds) return;
    const auto inFrustum = [&](const sandbox::PhysicsSandboxRenderInstance &instance) {
        return HeadlightReaches(pass, instance);
    };
    std::vector<const sandbox::PhysicsSandboxRenderInstance *> receivers;
    for (const auto *instance : list) {
        if (instance->dynamicVehicle || instance->dynamicCloud ||
            instance->materialIndex >= materials_.modes.size()) continue;
        if (!NativeHeadlightReceiverMode(materials_.modes[instance->materialIndex])) continue;
        if (!frame.visibility.VisibleMipsActive(*instance) || !inFrustum(*instance)) continue;
        receivers.push_back(instance);
    }
    if (receivers.empty()) return;
    const auto saved = ds.Save();
    const VkCompareOp depthCompare = ds.DepthCompareOp();
    ds.SetMatrix4(worldProgram_.headlightProjectionSlot, glm::value_ptr(pass.projection), 1, false);
    ds.SetFloats(worldProgram_.headlightPositionSlot, glm::value_ptr(pass.position), 4u, 1);
    ds.SetFloats(worldProgram_.headlightColorSlot, glm::value_ptr(pass.color), 3u, 1);
    const std::array<float, 3> black{};
    ds.SetFloats(worldProgram_.nativeFogColorSlot, black.data(), 3u, 1);
    ds.PolygonOffsetEnable(true);
    ds.PolygonOffsetValues(-1.0f, -4.0f);
    ds.DepthCompare(VK_COMPARE_OP_LESS_OR_EQUAL);
    headlightPassActive_ = true;
    // The additive receivers draw with black fog (a fogged term); the
    // redrawn glass with the scene's.
    const auto redrawn = [&](const sandbox::PhysicsSandboxRenderInstance *instance) {
        return materials_.modes[instance->materialIndex] == 32;
    };
    for (const auto *instance : receivers) if (!redrawn(instance)) DrawInstance(*instance, MainState(), frame);
    if (frame.fog.enabled) ds.SetFloats(worldProgram_.nativeFogColorSlot, frame.fog.packedColor.data(), 3u, 1);
    for (const auto *instance : receivers) if (redrawn(instance)) DrawInstance(*instance, MainState(), frame);
    headlightPassActive_ = false;
    ds.Set(worldProgram_.headlightPassSlot, false);
    if (frame.fog.enabled) ds.SetFloats(worldProgram_.nativeFogColorSlot, frame.fog.packedColor.data(), 3u, 1);
    ds.PolygonOffsetValues(saved.depthBias[2], saved.depthBias[0]);
    if (saved.desc.depthBias == 0u) ds.PolygonOffsetEnable(false);
    ds.DepthCompare(depthCompare);
    ds.DepthWrite(saved.desc.depthWrite != 0u);
    ds.BlendEnable(saved.desc.blend[0].enable != 0u);
    ds.BlendFunc(static_cast<VkBlendFactor>(saved.desc.blend[0].sourceColor),
                 static_cast<VkBlendFactor>(saved.desc.blend[0].destinationColor));
    if (frame.profile != nullptr) frame.profile->Count("headlight receivers", static_cast<long>(receivers.size()));
}

}  // namespace foreverviewer
