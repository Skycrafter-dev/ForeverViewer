#pragma once

// World draw packets: an instance's draws captured once (DrawState::Capture)
// and drawn again in later frames with the values that follow the camera and
// the time evaluated anew (see Renderer::Draw's drawInstancesAfter).

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

#include <glm/glm.hpp>

#include "app/viewer/native_world_specular.h"
#include "app/viewer/world_cull.h"
#include "app/vk/gpu.h"

#include <forevervalidator/experimental/physics_sandbox_types.h>

namespace foreverviewer {

struct GameSlotEntry;

// The values an instance's draws take from the camera, the time and the
// pass, by kind (set).
struct WorldDynamicValues {
    enum : std::uint32_t {
        ViewProjection = 1u << 0, VisualProjection = 1u << 1, FogPlane = 1u << 2, CameraPosition = 1u << 3,
        VDepViewProjection = 1u << 4, CloudPhase = 1u << 5, MaterialAnimation = 1u << 6, SlotEye = 1u << 7,
        VDepTreeMipMaxZ = 1u << 8, CloudUvRows = 1u << 9, TerrainUvRows = 1u << 10, BayEye = 1u << 11,
        WaterEye = 1u << 12, TunnelEye = 1u << 13, Specular = 1u << 14, CloudLightOccProjection = 1u << 15,
        WaterReflectionProjection = 1u << 16, WaterRefractionProjection = 1u << 17,
        WaterScreenProjection = 1u << 18, SubVisual = 1u << 19, TreeMipAlpha = 1u << 20,
        // The game's programs' built-ins that follow the camera and the time
        // (InstanceDynamics::game): gameWords, each draw's in turn.
        GameRegisters = 1u << 21,
    };
    std::uint32_t set = 0u;
    std::array<float, 16> viewProjection{}, visualProjection{}, vdepViewProjection{}, cloudLightOccProjection{};
    bool cloudLightOccTransposed = false;
    std::array<float, 4> fogPlane{};
    std::array<float, 3> cameraPosition{}, slotEye{}, bayEye{}, waterEye{}, tunnelEye{};
    std::array<float, 3> specularEye{}, specularLightDirection{};
    std::array<float, 9> specularVisualToLight{};
    float cloudPhase = 0.0f, vdepTreeMipMaxZ = 0.0f;
    std::array<float, 2> materialAnimation{};
    std::array<float, 8> cloudUvRows{};
    std::array<float, 32> terrainUvRows{};
    std::array<float, 12> waterReflectionProjection{}, waterRefractionProjection{}, waterScreenProjection{};
    // An animated sub-visual's blend weight, and its draws' vertex offset
    // change since the capture (frames times vertices per frame).
    float subVisualWeight = 0.0f;
    std::int32_t subVisualOffset = 0;
    // A tree's alpha from its mip selector's depth this frame.
    float treeMipAlpha = 1.0f;
    std::vector<std::uint32_t> gameWords;
};

// The inputs of those values, noted while an instance's draws are captured.
// An instance whose draws depend on more (animation, mip-dependent lights,
// prepared sprites, vehicles, clouds) is uncacheable.
struct InstanceDynamics {
    std::uint32_t set = 0u;
    bool uncacheable = false;
    std::uint32_t instanceIndex = 0u;
    // TreeMipAlpha: the mip selector, whether the alpha came from the
    // main pass's refreshed depths (else from the packed alphas), and
    // whether it was fresh (else the draws shade without it).
    std::uint32_t treeMipSelector = 0u;
    bool treeMipMain = false;
    bool treeMipFresh = false;
    glm::mat4 model{1.0f};
    int materialMode = 0;
    int visualCoordinates = 0;
    bool preparedSprite = false;
    bool packedLowQualitySprite = false;
    std::uint32_t requirements = 0u;
    std::array<float, 12> cloudWorld{};
    std::array<float, 12> terrainWorld{};
    std::size_t terrainLayerCount = 0u;
    std::array<const forevervalidator::experimental::PhysicsSandboxMaterialBitmap *, 4> terrainBitmaps{};
    std::array<float, 12> bayWorld{};
    std::array<float, 12> waterWorld{};
    bool worldSpaceSpecular = false;
    bool coastRoadCloudPhase = false;
    bool nativeCloudLightOcc = false;
    std::array<float, 12> cloudLightOccWorld{};
    const forevervalidator::experimental::PhysicsSandboxMaterialBitmap *screenBitmap = nullptr;
    // Draws of the game's programs (GameRegisters): their per-frame
    // built-ins and what the instance's poses are made from.
    std::shared_ptr<const GameSlotEntry> game;
    // GPU culling: the draws' bounds at capture, whether their clip is the
    // visual projection, else the view projection and model it composes.
    WorldCullBounds cull;
    bool cullVisual = false;
    glm::mat4 cullViewProjection{1.0f};
    glm::mat4 cullModel{1.0f};
    // Derived once: the sign animation's period and the inverse model.
    float signPeriod = 0.0f;
    glm::mat4 inverseModel{1.0f};
    glm::mat3 specularLight{1.0f};
    NativeWorldSpecularFrame specularFrame{};
    // Animated sub-visuals (SubVisual): every draw of the instance at the
    // frame of the time (see Renderer's subVisualAt), captured at
    // capturedFrame.
    struct SubVisual {
        float initialPhase = 0.0f, period = 1.0f;
        std::uint32_t frames = 0u, vertices = 0u, capturedFrame = 0u, draws = 0u;
    } subVisual;
};

// The inputs the thread capturing an instance notes, if any.
inline thread_local InstanceDynamics *dynamicsCapture = nullptr;
// While set, the thread captures an instance's draws as they are when its
// level of detail is the active one, active or not (draws recorded ahead
// of the frames that draw them).
inline thread_local bool captureAnyLevel = false;

// What every replay reads of an instance's inputs, kept in the packet;
// the rest (InstanceDynamics) is read only for some kinds of values.
struct InstanceReplayInputs {
    glm::mat4 model{1.0f};
    std::uint32_t set = 0u;
    std::uint32_t instanceIndex = 0u;
    std::uint32_t requirements = 0u;
    std::uint32_t cullFlags = 0u;  // the captured bounds' (WorldCullBounds::flags)
    int materialMode = 0;
    int visualCoordinates = 0;
    float signPeriod = 0.0f;
    bool preparedSprite = false;
    bool packedLowQualitySprite = false;
    void From(const InstanceDynamics &in) {
        model = in.model;
        set = in.set;
        instanceIndex = in.instanceIndex;
        requirements = in.requirements;
        cullFlags = in.cull.flags;
        materialMode = in.materialMode;
        visualCoordinates = in.visualCoordinates;
        signPeriod = in.signPeriod;
        preparedSprite = in.preparedSprite;
        packedLowQualitySprite = in.packedLowQualitySprite;
    }
};

// An instance's draws in one kind of pass.
struct WorldPacket {
    bool valid = false;
    // Failed captures wait this many frames before trying again.
    std::uint32_t retry = 0u;
    InstanceReplayInputs hot;
    std::vector<vk::DrawState::CapturedDraw> draws;
    std::shared_ptr<const InstanceDynamics> inputs;
    // Counts captures: draws recorded from this packet stay valid while
    // it holds the same value.
    std::uint32_t captures = 0u;
    // The last capture drew nothing (the instance's code drew no draw), and
    // it was made at a level of detail the instance draws at (not left out
    // for its level): then the instance draws nothing at any.
    bool drewNothing = false;
    bool drewNothingEligible = false;
    // Its values can no longer be made (the frame differs from the one it
    // was captured in): captured again before it draws.
    bool stale = false;
};

}  // namespace foreverviewer
