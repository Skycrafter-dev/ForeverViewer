#pragma once

// GPU culling of the race program's batched world draws (app/vk/cull.h):
// each draw carries its own clip matrix and the box of its mesh's
// positions, set on the draw state just before it draws.

#include <array>
#include <cstdint>
#include <cstring>

#include <glm/glm.hpp>
#include <glm/gtc/type_ptr.hpp>

#include "app/vk/cull.h"
#include "app/vk/gpu.h"

namespace foreverviewer {

struct WorldCullBounds {
    std::array<float, 16> clip{};          // column-major
    std::array<float, 4> center{}, half{};  // local coordinates
    std::uint32_t flags = 0u;               // vk::CullFlags; 0: always drawn
};

// Draws of `program` (the race program) get the bounds; any other draw
// is never culled.
inline void ApplyWorldCullBounds(vk::DrawState &ds, const WorldCullBounds &bounds, const vk::Program *program) {
    if (bounds.flags != 0u && ds.CurrentProgram() == program) {
        ds.Bounds(bounds.clip.data(), bounds.center, bounds.half, bounds.flags);
    } else {
        ds.Bounds({}, {}, 0u);
    }
}

// A replayed draw's clip matrix: this frame's projection when the packet
// evaluates it anew, else the captured one.
inline WorldCullBounds ReplayWorldCullBounds(const WorldCullBounds &captured, bool visual, const glm::mat4 &viewProjection,
                                             const glm::mat4 &model, const float *visualProjection,
                                             const float *frameViewProjection) {
    WorldCullBounds bounds = captured;
    if (bounds.flags == 0u) return bounds;
    if (visual) {
        if (visualProjection != nullptr) std::memcpy(bounds.clip.data(), visualProjection, sizeof bounds.clip);
    } else {
        const glm::mat4 projection = frameViewProjection != nullptr ? glm::make_mat4(frameViewProjection)
                                                                    : viewProjection;
        const glm::mat4 clip = projection * model;
        std::memcpy(bounds.clip.data(), glm::value_ptr(clip), sizeof bounds.clip);
    }
    return bounds;
}

}  // namespace foreverviewer
