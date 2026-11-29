#pragma once

// What the lens flares need of the frame Renderer::Draw draws: their
// occlusion queries and intensities (Renderer::UpdateFlares, after the
// transparent lists) and their sprites (Renderer::DrawFlares, into the
// scene's color or the fogged one).

#include "app/viewer/function_ref.h"
#include "app/viewer/renderer.h"

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <cstdint>
#include <vector>

namespace foreverviewer {

struct Renderer::FlareFrame {
    using MipBindings = std::vector<forevervalidator::experimental::PhysicsSandboxRenderInstance::MipBinding>;

    // The frame's values.
    const glm::mat4 &view;
    const glm::mat4 &vehicleView;
    const glm::mat4 &projection;
    const glm::mat4 &vehicleProjection;
    const glm::mat4 &viewProjection;
    const glm::mat4 &vehicleViewProjection;
    const glm::vec3 &position;
    const glm::vec3 &cameraRight;
    const glm::vec3 &cameraUp;
    const glm::vec3 &vehicleCameraPosition;
    const glm::vec3 &vehicleCameraRight;
    const glm::vec3 &vehicleCameraUp;
    const forevervalidator::camera::RaceCameraOutput *vehicleCamera;
    float farDistance;
    float vehicleFarDistance;
    float requestedFarDistance;
    int width;
    int height;
    const forevervalidator::experimental::PhysicsSandboxStateView &state;
    bool hasGhostPose;
    const glm::vec3 &flareGhostPosition;
    const glm::quat &flareGhostRotation;
    float flareGhostBrakeInput;
    const glm::mat4 &flareVehicleToWorld;
    std::uint32_t activeVehicleLod;
    bool advanceFlareQueries;
    bool synchronizeInitialFlareQuery;
    bool animationClockOverride;
    bool cloudLightOccReady;
    // Draw's helpers.
    FunctionRef<bool(const MipBindings &)> mipBindingsActive;
    // What UpdateFlares finds for DrawFlares.
    struct Values {
        bool flaresActive = false;
        VehicleFlareColorTarget flareColorTarget{};
        glm::mat4 flareViewProjection{1.0f};
        glm::vec3 flareCameraPosition{0.0f}, flareCameraRight{0.0f}, flareCameraUp{0.0f};
        float directionalDistance = 0.0f;
        glm::vec3 directionalSourcePosition{0.0f};
    } values;
};

}  // namespace foreverviewer
