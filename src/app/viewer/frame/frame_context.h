#pragma once

// What the frame's passes and draws read of the frame being drawn, made
// once per frame by Renderer::Draw: its size and clocks, its cameras, where
// its instances are and which draw, the player's car, the lighting and the
// state of the pass being drawn.

#include "app/viewer/draw_profile.h"
#include "app/viewer/frame/frame_camera.h"
#include "app/viewer/frame/frame_clock.h"
#include "app/viewer/frame/frame_scheduler.h"
#include "app/viewer/frame/instance_poses.h"
#include "app/viewer/frame/instance_visibility.h"
#include "app/viewer/frame/mip_selection.h"
#include "app/viewer/frame/pass_state.h"
#include "app/viewer/lighting/local_lights.h"
#include "app/viewer/render_diagnostics.h"
#include "app/viewer/vehicle/vehicle_frame.h"
#include "app/viewer/water/water_pass.h"
#include "engine/rendering/native_frustum.h"
#include "engine/rendering/native_visual_transform.h"

#include <forevervalidator/camera.h>
#include <forevervalidator/experimental/physics_sandbox_types.h>

#include <glm/glm.hpp>

#include <array>
#include <atomic>
#include <cstdint>
#include <optional>
#include <vector>

namespace foreverviewer {

struct InstanceRecording;

struct FrameContext {
    const RenderDiagnostics &diagnostics;
    // The frame's profile (FOREVERVIEWER_DRAW_PROFILE), else null.
    DrawProfile *profile;
    // The target's size in pixels.
    int width;
    int height;
    // The frame's stamp for sorted sprite indices (SortedSpriteIndices).
    std::uint64_t spriteFrame;
    // The simulation state the frame draws.
    const forevervalidator::experimental::PhysicsSandboxStateView &state;
    // The state the vehicle effects follow, the one particles emit at when
    // not `state`'s, and the race camera's vehicle view when there is one.
    const forevervalidator::experimental::PhysicsSandboxStateView &effectsState;
    const forevervalidator::experimental::PhysicsSandboxStateView *particleEmitterState;
    const forevervalidator::camera::RaceCameraOutput *raceVehicleCamera;
    const FrameTimes &times;
    const FrameCamera &camera;
    const VehicleCameraView &vehicleCamera;
    const InstancePoses &poses;
    MipSelection &mips;
    const InstanceVisibility &visibility;
    const VehicleFrame &vehicle;
    const VehicleLights &vehicleLights;
    // The ghost car's (around its own light box).
    const VehicleLights *ghostLights;  // Null when own ghost lighting is off.
    // The pass being drawn and its fog, which the passes set as they go.
    PassState &pass;
    FogState &fog;

    // The sun's direction, and the rotation into its specular space.
    glm::vec3 sunDirection;
    glm::mat3 specularLightRotation;
    // The clouds' shadow texture phase.
    float cloudPhase;
    // Whether the car reads its LightFromMap render this frame, and that
    // render's atlas grid.
    bool hasLightFromMap;
    std::uint32_t lightFromMapAtlasGrid;

    // The VDep depth capture's projection.
    const NativeFrustumMath::Matrix &nativeVdepProjection;
    const glm::mat4 &vdepProjection;
    const glm::mat4 &vdepViewProjection;
    // The clouds' light-occlusion projection, set when that pass draws.
    std::optional<NativeVisualTransform::Matrix> &cloudLightOccWorldProjection;
    glm::mat4 &legacyCloudLightOccProjection;

    // The scene's water zone and, per material, its water captures
    // (reflection, refraction) this frame.
    const forevervalidator::experimental::PhysicsSandboxRenderWater &waterZone;
    std::vector<std::array<WaterCapture *, 2>> &materialWaterCaptures;

    // Sampling limits of the device.
    bool anisotropicFilteringSupported;
    float maximumAnisotropy;
    // Whether batched world draws carry bounds for the GPU's cull
    // (FOREVERVIEWER_GPU_CULL), and the counts of its reasons (profile).
    bool worldGpuCulling;
    std::array<std::atomic<long>, 6> *worldCullReasons;
    // The frame's scheduler, and its recording of instance windows.
    const FrameScheduler &scheduler;
    InstanceRecording &recording;
    // The vehicle level of detail drawn (the car's visual).
    std::uint32_t activeVehicleLod;
};

}  // namespace foreverviewer
