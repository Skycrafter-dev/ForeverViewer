#pragma once

// What the vehicle shadow stages need of the frame Renderer::Draw draws:
// the live shadow maps (Renderer::DrawVehicleShadowMaps), drawn among the
// off-scene passes, and the shadows they cast (Renderer::DrawVehicleShadows).

#include "app/viewer/function_ref.h"
#include "app/viewer/renderer.h"
#include "app/viewer/renderer_mesh.h"

#include <glm/glm.hpp>

#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace foreverviewer {

class DrawProfile;

// A live vehicle shadow map: where it projects and how it fades.
struct LiveVehicleShadow {
    glm::mat4 projector{1.0f};
    glm::vec3 factor{1.0f};
    glm::vec3 boundsMinimum{0.0f};
    glm::vec3 boundsMaximum{0.0f};
    glm::vec3 lightDirection{0.0f, -1.0f, 0.0f};
    glm::vec4 distanceFadePlane{0.0f};
    float distanceSquared = 0.0f;
    bool clipVolume = true;
    bool surfaceAttenuation = false;
};

struct Renderer::VehicleShadowMapsFrame {
    using Instance = forevervalidator::experimental::PhysicsSandboxRenderInstance;
    using StateView = forevervalidator::experimental::PhysicsSandboxStateView;

    // What they draw.
    std::vector<LiveVehicleShadow> &liveVehicleShadows;
    // The frame's values.
    const StateView &state;
    const StateView &effectsState;
    std::uint32_t activeVehicleLod;
    const vk::DrawState::Saved &offSceneSaved;
    bool offSceneDeferred;
    // The vehicle's boxes.
    const glm::mat4 &effectVehicleToWorld;
    bool hasVehicleBounds;
    const glm::vec3 &effectLocalBoundsMin, &effectLocalBoundsMax;
    const glm::vec3 &effectWorldBoundsMin, &effectWorldBoundsMax;
    bool hasVehicleCollisionBounds;
    const glm::vec3 &vehicleCollisionBoundsMin, &vehicleCollisionBoundsMax;
    bool hasVehicleDirectionalShadowBounds;
    const glm::vec3 &vehicleDirectionalShadowBoundsMin, &vehicleDirectionalShadowBoundsMax;

    // Draw's helpers.
    FunctionRef<glm::mat4(const Instance &, const StateView &)> instanceModelForState;
    FunctionRef<bool(const Instance &, std::uint32_t)> instanceLodActive;
    FunctionRef<void(ModelDraws &, const Instance &, const glm::mat4 &)> drawWithModel;
};

struct Renderer::VehicleShadowsFrame {
    using Instance = forevervalidator::experimental::PhysicsSandboxRenderInstance;
    using Instances = std::vector<const Instance *>;

    // The live vehicle shadow maps (DrawVehicleShadowMaps).
    const std::vector<LiveVehicleShadow> &liveVehicleShadows;
    // The frame's values.
    DrawProfile *profile;
    int width, height;
    const glm::mat4 &viewProjection, &vehicleViewProjection;
    const forevervalidator::camera::RaceCameraOutput *vehicleCamera;
    const Instances &worldOpaque, &water;
    // The +415 output-alpha draws: they precede ShadowRender and receive
    // the projected shadows (not the contact projector).
    const Instances &outputAlphaReceivers;
    const glm::mat4 &effectVehicleToWorld, &vehicleToWorld;
    std::uint32_t activeVehicleLod;

    // Draw's helpers.
    FunctionRef<void(std::size_t, std::size_t, FunctionRef<void(std::size_t, std::size_t, std::size_t)>)>
            parallelChunks;
    FunctionRef<bool(const Instance &)> visibleMipsActive;
    FunctionRef<glm::mat4(const Instance &)> instanceModel;
    FunctionRef<void(vk::DrawState &, const Mesh &)> useMeshInput;
    FunctionRef<std::pair<std::int32_t, float>(const Mesh &, std::uint32_t, bool)> meshDrawFrame;
    FunctionRef<void(ModelDraws &, const Instance &, const glm::mat4 &)> drawWithModel;
    FunctionRef<void(const Instances &)> drawInstances;
};

}  // namespace foreverviewer
