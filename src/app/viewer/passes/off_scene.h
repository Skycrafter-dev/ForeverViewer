#pragma once

// What the off-scene passes (light from map, particle presentations, shadow
// cascades, vehicle shadow maps) read of the frame, and the live vehicle
// shadows they hand on.

#include "app/viewer/frame/frame_scheduler.h"
#include "app/viewer/frame/instance_poses.h"
#include "app/viewer/frame/instance_visibility.h"
#include "app/viewer/frame/mip_selection.h"
#include "app/viewer/renderer_vehicle_shadows.h"
#include "app/viewer/shadows/shadow_cascades.h"
#include "app/viewer/vehicle/light_from_map_camera.h"
#include "app/viewer/vehicle/vehicle_frame.h"
#include "app/vk/gpu.h"

#include <forevervalidator/experimental/physics_sandbox_types.h>

#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace foreverviewer {

struct OffSceneFrame {
    const forevervalidator::experimental::PhysicsSandboxStateView &state;
    // The state the water and wheel particles emit at, when not `state`'s.
    const forevervalidator::experimental::PhysicsSandboxStateView *particleEmitterState;
    // The state the vehicle effects (shadows, light from map) follow.
    const forevervalidator::experimental::PhysicsSandboxStateView &effectsState;
    std::uint64_t spriteFrame;
    float subVisualTimeSeconds;
    // FOREVERVIEWER_FORCE_MIP_LEVEL, and how high-MIP branches are tested
    // (see Renderer::Draw).
    const char *forcedMipLevel;
    int branchFilter;
    const FrameScheduler &scheduler;
    const MipSelection &mips;
    const InstancePoses &poses;
    const InstanceVisibility &visibility;
    std::uint32_t activeVehicleLod;
    const VehicleFrame &vehicle;
    const LightFromMapCamera &lightFromMap;
    bool hasLightFromMap;
    std::uint32_t lightFromMapAtlasGrid;
    const ShadowCascades &shadows;
    std::uint32_t vendorId;
    // Main's draw state where they begin, restored when they end, and
    // whether they record in a slot of their own.
    const vk::DrawState::Saved &saved;
    bool deferred;
    // Out: the live vehicle shadows the receivers draw with.
    std::vector<LiveVehicleShadow> &liveVehicleShadows;
};

// How the off-scene passes are recorded (FOREVERVIEWER_OFFSCENE=inline,
// =deferred; threaded by default).
enum class OffSceneMode { Inline, Deferred, Threaded };
inline OffSceneMode OffSceneModeSetting() {
    static const OffSceneMode mode = [] {
        const char *value = std::getenv("FOREVERVIEWER_OFFSCENE");
        if (value == nullptr) return OffSceneMode::Threaded;
        return std::strcmp(value, "inline") == 0 ? OffSceneMode::Inline
                : std::strcmp(value, "deferred") == 0 ? OffSceneMode::Deferred : OffSceneMode::Threaded;
    }();
    return mode;
}

class SideThread;

// A frame's run of the off-scene passes: their slot of the frame's commands
// and their side thread, waited for when the run goes (before anything the
// thread reads).
struct OffSceneRun {
    OffSceneRun() = default;
    OffSceneRun(const OffSceneRun &) = delete;
    OffSceneRun &operator=(const OffSceneRun &) = delete;
    ~OffSceneRun();

    const OffSceneFrame *frame = nullptr;
    vk::Frame::Slot *slot = nullptr;
    vk::PassTarget target{};
    SideThread *thread = nullptr;
    std::chrono::steady_clock::time_point started{};
    long recordUs = 0;
};

}  // namespace foreverviewer
