#pragma once

// What a resident window (Renderer::DrawResidentWindow) needs of the frame
// Renderer::Draw draws: its values and the helpers Draw defines.

#include "app/viewer/frame/frame_context.h"
#include "app/viewer/frame/instance_visibility.h"
#include "app/viewer/draw_profile.h"
#include "app/viewer/function_ref.h"
#include "app/viewer/renderer.h"
#include "app/viewer/world_packets.h"
#include "app/vk/resident.h"

#include <glm/glm.hpp>

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace foreverviewer {

struct Renderer::ResidentWindowFrame {
    // The frame the windows draw in (its pass state changes while Draw draws).
    const FrameContext &context;
    // Poses and high-MIP tests on the GPU (with binary64).
    bool residentGpuPoses;
    bool residentGpuItems;
};

// One resident window drawn this frame (Renderer::DrawResidentWindow): what
// it draws and how it tests it, and what its steps share.
struct Renderer::ResidentWindowRun {
    ResidentWindowFrame &frame;
    const FrameContext &context;
    ResidentMain &resident;
    vk::DrawState &main;
    // The master list (the instances the window may draw) and its version.
    std::uint64_t masterVersion;
    // The GPU's writer of the window's commands (null: the CPU writes them).
    vk::ResidentCommands *commands;
    bool testsOnGpu;
    const std::vector<const forevervalidator::experimental::PhysicsSandboxRenderInstance *> &master;
    InstanceTest visible, visibleButBox, boxed;
    bool fencesCulled;
    // The main pass's tests (null for the captures').
    const std::array<glm::vec4, 6u> *planes;
    const std::vector<std::uint8_t> *planeVisibility;
    const std::vector<std::uint8_t> *branchRejected;
    // The window's draw order (null: the master's).
    const std::vector<std::uint32_t> *order;
    // The visibility test by master index (null: `visible`), and its data
    // fetched ahead (null: none).
    const IndexTest *visibleAt;
    const IndexHint *ahead;
    // Visible (1) and eligible (2) instances, tested in slices. With
    // GPU-written commands: eligible and visible but for their box (2),
    // their bits for the GPU; the exact result of an instance on demand.
    std::vector<std::uint8_t> &kept;
    // (As evaluateInstanceDynamics: the water and VDep captures' own
    // projection, view and eye.)
    const NativeFrustumMath::Matrix &windowProjection;
    const glm::mat4 &windowView;
    const glm::vec3 &windowEye;

    // Set as the window starts drawing.
    // The GPU counts its draws (drawIndexedIndirectCount).
    bool residentCounted = false;
    std::vector<WorldPacket> *packets = nullptr;
    // GPU-written commands (commands set).
    bool gpuCommands = false;
    // The window's recordings and tables in the GPU's memory alone
    // (Arena): what the CPU writes later is uploaded before the
    // commands. Mapped where its verification reads them back.
    bool deviceArenas = false;
    // The main pass's tests (else only drawability at the window's level
    // of detail, and boxes).
    bool mainTests = false;
    // The GPU tests visibility (branches not tested by the CPU: the GPU's
    // items must test them).
    bool gpuTests = false;
    // The resource generation, and the pipelines' link generation the
    // recordings were made for.
    std::uint64_t generation = 0u;
    std::uint64_t linked = 0u;
    // The values the GPU writes per draw record (RecordValues, and the
    // specular and terrain uv values where the GPU poses).
    std::uint32_t gpuRecordValues = 0u;
    std::uint64_t frameNumber = 0u;

    // The draw state the window starts with, taken back after anything
    // drew through main, and whether it was taken.
    vk::DrawState::Saved windowSaved{};
    bool stateTaken = false;
    // The pass the window's draw-state work began.
    vk::Pass *windowPass = nullptr;
    // Something drew through main since the state was taken.
    bool mainMoved = false;
    // Packets no longer fitting the frame (captured and recorded again).
    std::atomic<bool> unfit{false};
    // Instances captured this frame.
    std::uint64_t capturesNow = 0u;

    // The frame's values block the recorded ranges read (0: none).
    VkDeviceAddress frameValues = 0u;
    // The window is verified against the CPU's draws this frame.
    bool verifyNow = false;
    // The window's ranges, those recorded this frame, and those drawn
    // from their recordings.
    std::size_t ranges = 0u;
    std::size_t recordedNow = 0u;
    std::size_t rangesDrawn = 0u;
    // Stands for "the range before's" instance (see lastRecorded).
    const forevervalidator::experimental::PhysicsSandboxRenderInstance *fromBefore = nullptr;
    // The last recorded instance drawn (whose state the window's last draw
    // left), and the boundaries the frame thread drew and their time.
    const forevervalidator::experimental::PhysicsSandboxRenderInstance *lastRecorded = nullptr;
    long boundariesDrawn = 0;
    std::chrono::steady_clock::duration boundaryTime{};
    // When each step began (for the profile).
    std::chrono::steady_clock::time_point dt0{}, dt1{}, dt2{}, dt3{}, dt4{}, dt5{}, dt6{};
};

}  // namespace foreverviewer
