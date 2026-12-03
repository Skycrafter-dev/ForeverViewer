#pragma once

// What a resident window (Renderer::DrawResidentWindow) needs of the frame
// Renderer::Draw draws: its values and the helpers Draw defines.

#include "app/viewer/frame/instance_visibility.h"
#include "app/viewer/draw_profile.h"
#include "app/viewer/function_ref.h"
#include "app/viewer/renderer.h"
#include "app/viewer/world_packets.h"
#include "app/vk/resident.h"

#include <glm/glm.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace foreverviewer {

struct Renderer::ResidentWindowFrame {
    using Instance = forevervalidator::experimental::PhysicsSandboxRenderInstance;
    using Instances = std::vector<const Instance *>;
    using Matrix = std::array<float, 16>;

    // The frame's values (references: some change while Draw draws).
    const forevervalidator::experimental::PhysicsSandboxStateView &state;
    DrawProfile *profile;
    Instances &visibleInstances;
    std::vector<std::uint8_t> &visibleKept;
    const glm::mat4 &view;
    const glm::vec3 &position;
    const std::array<float, 6> &cameraFrustum;
    float mipProjectionFactor;
    float uptimeSeconds;
    const float &cloudPhase;
    const float &nativeFogStart;
    const float &nativeFogEnd;
    const glm::mat3 &specularLightRotation;
    const Matrix &nativeProjection;
    const Matrix &nativeVdepProjection;
    const bool &mainSceneColorPass;
    const bool &useMainMipLevels;
    const bool &vdepCaptureActive;
    const std::vector<std::uint32_t> &mainMipLevels;
    const std::vector<std::uint32_t> &activeMipLevels;
    const std::optional<std::vector<std::uint32_t>> &waterCaptureMipLevels;
    // A water capture pass's (null outside one).
    const glm::mat4 *const &waterCaptureView;
    const glm::mat4 *const &waterCaptureViewProjection;
    const glm::vec3 *const &waterCaptureCameraPosition;
    // Within a water capture pass: its projection.
    FunctionRef<const Matrix &()> waterCaptureProjection;
    bool worldBatching;
    // Poses and high-MIP tests on the GPU (with binary64).
    bool residentGpuPoses;
    bool residentGpuItems;

    // Draw's helpers.
    FunctionRef<void(std::size_t, std::size_t, FunctionRef<void(std::size_t, std::size_t, std::size_t)>)>
            parallelChunks;
    FunctionRef<std::vector<WorldPacket> *(const vk::DrawState &, const void *)> windowPackets;
    FunctionRef<bool(const Instance &)> raceDrawEligible;
    FunctionRef<bool(const Instance &)> raceDrawEligibleAnyLevel;
    FunctionRef<bool(const Instance &)> drawNeedsFrameThread;
    const InstanceVisibility &visibility;
    FunctionRef<bool(const WorldPacket &, WorldDynamicValues &)> evaluateInstanceDynamics;
    FunctionRef<void(vk::DrawState &, const WorldDynamicValues &)> applyInstanceDynamics;
    FunctionRef<void(vk::RecordWriter &, const WorldDynamicValues &)> applyRecordDynamics;
    FunctionRef<void(vk::DrawState &, bool)> bindStreams;
    FunctionRef<void(const Instance &, vk::DrawState &)> drawInstanceWith;
    FunctionRef<void(const Instances &)> drawInstances;
    FunctionRef<void(const WorldPacket &)> countResidentPacketChange;
    FunctionRef<void(WorldPacket &, const Instance &, vk::DrawState &)> capturePacket;
    // The CFuncPlug clock animated sub-visuals read.
    float subVisualTimeSeconds;
};

}  // namespace foreverviewer
