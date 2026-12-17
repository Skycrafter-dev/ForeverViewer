#pragma once

// The ghost car's draws captured for the crowd (crowd_shading.cpp).
//
// While a capture is set on a thread, the game's programs' draws made there
// are kept instead of drawn: each as its batched form (GameBatchProgram:
// the program, its draw state, its slot's words) with every built-in it
// loads, and the world-space values its pose-dependent built-ins were made
// from. A draw that cannot be batched fails the capture (and is not drawn).
// A crowd car then draws each captured draw with the slot's words but for
// the pose-dependent built-ins, which its program makes from the car's pose.

#include "app/viewer/authored_shader_compiler.h"
#include "app/viewer/native_world_shader_constants.h"
#include "app/vk/gpu.h"
#include "engine/rendering/native_visual_transform.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace foreverviewer {

class GameBatchProgram;

// What a draw's pose-dependent built-ins are made from (as DrawGameWorld's
// inputs and its value provider hold them), all but the visual's pose.
struct CrowdDrawValues {
    // The projection with the program's depth requirement (row-major), the
    // camera's view pose, the eye.
    NativeVisualTransform::Matrix projection{};
    NativeVisualTransform::Pose view{};
    std::array<float, 3> eye{};
    // The mood's directional light's world pose (its rows), when it lights.
    std::optional<NativeVisualTransform::Pose> sun;
    NativeWorldShaderInputs::Fog fog;
    // The shadow the receiver reads (built-in 118, usage 0): none, the
    // deferred mask of a render target of this size, or the base cascade
    // of a receiver with a map of its own (its camera projection).
    std::optional<std::array<std::uint32_t, 2>> maskSize;
    std::optional<NativeVisualTransform::Matrix> screenProjection;
    bool ownShadow = false;
    std::optional<NativeVisualTransform::Matrix> ownShadowCamera;
    // The clouds' projected UV transform (built-in 152 of a layer that
    // projects clouds).
    std::optional<std::array<float, 6>> cloudUv;
    // The car's LightFromMap rows in world space (built-in 191), when the
    // frame has one.
    std::optional<std::array<std::array<float, 4>, 2>> lightFromMap;
    // The local lights (world space), as the draw selected them.
    std::vector<NativeWorldShaderLocalLight> balls, spots;
    // Whether they are its corpus light set (each car then gets its own).
    bool localLights = false;
    // The custom camera Z row (built-in 9); the world to the clouds
    // (texture coordinate generation 12).
    std::array<float, 4> cameraZ01Custom{};
    NativeVisualTransform::Pose worldToClouds{};
    // The fog's height scale and translation (built-in 111), when known.
    std::optional<std::array<float, 2>> fogHeight;
};

struct CrowdCapturedDraw {
    const GameBatchProgram *program = nullptr;
    const CompiledAuthoredShaderPair *shaders = nullptr;
    const vk::DrawState::Saved *state = nullptr;
    VkBuffer indices = VK_NULL_HANDLE;
    std::uint32_t count = 0u, firstIndex = 0u;
    std::int32_t vertexOffset = 0;
    std::vector<std::uint32_t> words;
    // Every built-in its program loads: its first unit in the slot, its
    // registers there, its definition and usage, its stage; and every
    // material parameter (definition ~0): its name and default's first
    // component.
    struct Load {
        std::uint32_t unit = 0u, count = 0u, definition = 0u, usage = 0u;
        std::uint8_t stage = 0u;
        std::string name;
        float programDefault = 0.0f;
    };
    std::vector<Load> loads;
    // Per usage of its pass's layers: whether it projects the clouds
    // (built-in 152 then reads the clouds' rows), its texture coordinate
    // generation (none: 0xff).
    std::vector<bool> cloudUsages;
    std::vector<std::uint8_t> uvGenerations;
    std::vector<bool> uvHalves;
    // The slot words of its car skin's texture index (its Diffuse_Gloss
    // samplers, on a part whose material takes the car's skin).
    std::vector<std::uint32_t> skinWords;
    // The slot words of its LightFromMap atlas's texture index (its
    // LightFromMap samplers).
    std::vector<std::uint32_t> lightFromMapWords;
    // The slot words of its HemiSpec texture's index (its HemiSpec
    // samplers).
    std::vector<std::uint32_t> hemiWords;
    CrowdDrawValues values;
};

struct CrowdCapture {
    std::vector<CrowdCapturedDraw> draws;
    // The values of the draw being made (DrawGameWorld sets them before its
    // program draws), and its layers' cloud usages.
    std::optional<CrowdDrawValues> pending;
    std::vector<bool> pendingClouds;
    std::vector<std::uint8_t> pendingGenerations;
    std::vector<bool> pendingHalves;
    // Whether the part's material takes the car's skin (its draws then bind
    // the material's own image: the template for skin 0).
    bool skinnable = false;
    bool failed = false;
    std::string why;
    void Fail(const std::string &reason) {
        if (!failed) why = reason;
        failed = true;
    }
};

// The capture set on this thread (null: none).
CrowdCapture *&CrowdCapturing();

}  // namespace foreverviewer
