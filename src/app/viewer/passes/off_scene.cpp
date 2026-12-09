#include "app/viewer/passes/off_scene.h"

#include "app/viewer/draw/render_targets.h"
#include "app/viewer/draw_profile.h"
#include "app/viewer/frame/instance_poses.h"
#include "app/viewer/frame/instance_visibility.h"
#include "app/viewer/renderer_internals.h"
#include "app/viewer/renderer_mesh.h"
#include "app/viewer/renderer_vehicle_shadows.h"
#include "app/viewer/renderer_water_capture.h"
#include "app/viewer/side_thread.h"
#include "app/viewer/vehicle/vehicle_frame.h"
#include "app/viewer/vehicle_light_from_map.h"

#include <chrono>
#include <cstdint>

namespace foreverviewer {

namespace sandbox = forevervalidator::experimental;

OffSceneRun::~OffSceneRun() {
    if (thread == nullptr) return;
    try {
        thread->Wait();
    } catch (...) {
    }
}

// The passes before the main view that leave main's draw state as they found
// it: the vehicle's light from map, the particle presentations, the shadow
// cascades and the vehicle shadow maps. `ds` starts as main's state did
// where they begin; `profile` is null on the side thread, where stages are
// marked for the GPU profile only.
void Renderer::RecordOffScene(vk::DrawState &ds, DrawProfile *const profile, const OffSceneFrame &frame) {
    const auto markOffScene = [&](const char *stage) {
        if (profile != nullptr) profile->Mark(stage);
        else if (vk::GpuProfile *gpuProfile = vk::GpuProfile::Get()) gpuProfile->Stage(stage);
    };
    RenderLightFromMap(ds, profile, frame, frame.vehicle.worldToLocal, true);
    markOffScene("lightfrommap-render");
    RecordParticlePresentations(ds, profile, frame);
    markOffScene("particle-presentations");
    RecordShadowCascades(ds, profile, frame);
    markOffScene("shadow-cascades");
    // The live vehicle shadow maps depend on the vehicle only: drawn here,
    // they do not split the scene's pass after the opaque world.
    DrawVehicleShadowMaps(frame);
    markOffScene("vehicle-shadow-maps");
}

// Starts the off-scene passes: inline (recorded here, in order), deferred
// (recorded on the frame thread before their first reader, in a slot of the
// frame's commands opened here: on the GPU they run here all the same) or
// threaded (recorded meanwhile on a thread of their own, in that slot). The
// state audit records them deferred: its stages are the frame thread's.
void Renderer::StartOffScene(OffSceneRun &run, vk::DrawState &ds, DrawProfile *profile, const OffSceneFrame &frame,
                             OffSceneMode mode) {
    run.frame = &frame;
    EnsureGameShadowPrograms();
    if (!offScene_.start) offScene_.start = std::make_unique<vk::DrawState>(*gpu_);
    offScene_.start->KeepValuesOf(ds);
    const bool threaded = mode == OffSceneMode::Threaded && !vk::StateAudit::On();
    if (threaded) {
        // The textures they may make, made here: textures are made and
        // dropped on the frame thread only.
        if (frame.hasLightFromMap && lightFromMap_.backupTexture == 0u) {
            lightFromMap_.backupTexture = CreateRenderTexture(
                    *gpu_, VK_FORMAT_R8G8B8A8_UNORM, VehicleLightFromMapAtlasSize, VehicleLightFromMapAtlasSize,
                    VK_FILTER_LINEAR, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, "light from map backup",
                    VehicleLightFromMapMipCount);
        }
        const auto baseSize = static_cast<std::int32_t>(baseWorldShadowMapSize_);
        if (frame.shadows.active[0] && (shadow_.staticTexture == 0u || shadow_.staticSize != baseSize)) {
            if (shadow_.staticTexture != 0u) gpu_->DestroyTexture(shadow_.staticTexture);
            shadow_.staticTexture = CreateRenderTexture(
                    *gpu_, VK_FORMAT_D16_UNORM, baseWorldShadowMapSize_, baseWorldShadowMapSize_, VK_FILTER_NEAREST,
                    VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, "static shadow casters");
            shadow_.staticSize = baseSize;
            shadow_.staticKey.clear();
        }
    }
    if (frame.deferred) {
        gpu_->EndPass();
        // What comes before goes to the GPU now: nothing after the slot
        // goes before the slot is recorded.
        gpu_->Vulkan().Kick();
        run.slot = &gpu_->CurrentFrame()->OpenSlot();
    }
    run.target = gpu_->CurrentTarget();
    if (!frame.deferred) RecordOffScene(ds, profile, frame);
    if (run.slot != nullptr && threaded) {
        if (!offScene_.thread) offScene_.thread = std::make_unique<SideThread>();
        run.started = std::chrono::steady_clock::now();
        offScene_.thread->Start([this, &run] {
            RecordOffSceneInSlot(run, nullptr);
            run.recordUs = static_cast<long>(std::chrono::duration_cast<std::chrono::microseconds>(
                    std::chrono::steady_clock::now() - run.started).count());
        });
        run.thread = offScene_.thread.get();
    }
}

// Records the deferred passes in their slot, with a state that starts as
// main's did there, in their lane.
void Renderer::RecordOffSceneInSlot(OffSceneRun &run, DrawProfile *const regionProfile) {
    if (!offScene_.state) {
        offScene_.state = std::make_unique<vk::DrawState>(*gpu_);
        offScene_.state->Derive(&noDiscardFlag_);
    }
    vk::DrawState &state = *offScene_.state;
    state.CopyStateFrom(*offScene_.start);
    state.Restore(run.frame->saved);
    offScene_.lane = {};
    offScene_.lane.target = run.target;
    offScene_.lane.state = &state;
    vk::Frame &frame = *gpu_->CurrentFrame();
    gpu_->EnterLane(&offScene_.lane, run.slot);
    RecordingOffScene() = true;
    try {
        RecordOffScene(state, regionProfile, *run.frame);
        gpu_->EndPass();
        state.RecordInto(nullptr);
        frame.CloseSlot(*run.slot);
    } catch (...) {
        RecordingOffScene() = false;
        gpu_->EnterLane(nullptr, nullptr);
        throw;
    }
    RecordingOffScene() = false;
    gpu_->EnterLane(nullptr, nullptr);
}

// Their results are needed from here: recorded now (the stage in progress,
// `stage`, set aside) or waited for, and put in their place.
void Renderer::FinishOffScene(OffSceneRun &run, DrawProfile *profile, const char *stage) {
    if (run.slot == nullptr) return;
    if (run.thread != nullptr) {
        const auto waitStart = std::chrono::steady_clock::now();
        run.thread = nullptr;
        offScene_.thread->Wait();
        if (profile != nullptr) {
            const auto now = std::chrono::steady_clock::now();
            profile->Count("offscene us", static_cast<long>(
                    std::chrono::duration_cast<std::chrono::microseconds>(now - run.started).count()));
            profile->Count("offscene recorded at us", run.recordUs);
            profile->Count("offscene wait us", static_cast<long>(
                    std::chrono::duration_cast<std::chrono::microseconds>(now - waitStart).count()));
        }
    } else {
        if (profile != nullptr) profile->Mark(stage);
        RecordOffSceneInSlot(run, profile);
        if (profile != nullptr) profile->Mark(stage);
    }
    gpu_->CurrentFrame()->JoinSlot(*run.slot);
    run.slot = nullptr;
}

}  // namespace foreverviewer
