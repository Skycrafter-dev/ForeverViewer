#pragma once

// The cameras a frame draws from.
//
// FrameCamera is the scene camera every pass of the frame starts from: its
// pose, lens and the matrices made of them. VehicleCameraView is the camera
// the player's car is drawn from: the scene camera, unless a diagnostic
// override gives the car its own.

#include "app/viewer/native_world_clipping.h"
#include "app/viewer/render_camera.h"
#include "engine/rendering/native_frustum.h"

#include <glm/glm.hpp>

#include <array>

namespace foreverviewer {

// The race frustum's far distance (Challenge setup's 0.2/50000).
inline constexpr float NativeRaceCameraFarDistance = 50000.0f;

struct FrameCamera {
    glm::vec3 position{0.0f};
    // The camera's native (TMUF) pose, and the world planes of its frustum
    // (near, left, right, bottom, top, far) that culling tests.
    NativeCameraView::Pose nativePose{};
    std::array<NativeWorldCullPlane, 6> worldPlanes{};
    // The lens. Challenge setup replaces CHmsCamera's constructor frustum
    // with the 0.2/50000 race frustum; SetCamVal keeps either value where
    // the GmLensVal holds -1, as the race camera's does.
    float nearDistance = 0.2f;
    float farDistance = 50000.0f;
    float fieldOfViewDegrees = 60.0f;
    NativeFrustumMath::Values frustum{};
    // The clouds keep the race frustum's 50 km reach whatever shorter far
    // distance a host gives (the sky stays whole): the far distance their
    // layer and culling take, that frustum and its view-projection.
    float cloudFarDistance = 50000.0f;
    NativeFrustumMath::Values cloudFrustum{};
    glm::mat4 cloudViewProjection{1.0f};
    // TMUF's D3D projection, whose negative horizontal scale keeps the
    // game's screen-space winding and back-face culling.
    NativeFrustumMath::Matrix nativeProjection{};
    glm::mat4 view{1.0f};
    glm::mat4 projection{1.0f};
    glm::mat4 viewProjection{1.0f};
    // The view-projection's clip planes, normalized (left, right, bottom,
    // top, near, far: inside where dot(plane, (p, 1)) >= 0).
    std::array<glm::vec4, 6> scenePlanes{};
    glm::mat4 cameraToWorld{1.0f};
    // The camera's axes in the world.
    glm::vec3 right{0.0f};
    glm::vec3 up{0.0f};
    glm::vec3 forward{0.0f};
};

struct VehicleCameraView {
    // Whether the car has a camera of its own (the diagnostic override).
    bool separate = false;
    glm::vec3 position{0.0f};
    float farDistance = 50000.0f;
    NativeFrustumMath::Matrix nativeProjection{};
    glm::mat4 view{1.0f};
    glm::mat4 projection{1.0f};
    glm::mat4 viewProjection{1.0f};
    glm::vec3 right{0.0f};
    glm::vec3 up{0.0f};
};

// The scene camera for a target of width x height pixels.
FrameCamera MakeFrameCamera(const RenderCameraOutput &camera, int width, int height);

// The camera the car draws from: `vehicleCamera` when given, else the scene
// camera's.
VehicleCameraView MakeVehicleCameraView(
        const FrameCamera &scene, const forevervalidator::camera::RaceCameraOutput *vehicleCamera,
        int width, int height);

}  // namespace foreverviewer
