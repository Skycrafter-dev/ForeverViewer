#pragma once

// Sprite meshes (clouds, the world's billboards) drawn in a camera's order.
//
// A sprite mesh's quads draw back to front when the mesh sorts (clouds, and
// the sprite flag 0x10). A draw that sorts streams the mesh's indices in
// that order for the recording thread's next draw of the mesh, which binds
// them in place of the mesh's index buffer (SortedSpriteIndices).

#include "app/vk/gpu.h"
#include "engine/rendering/native_visual_transform.h"

#include <forevervalidator/experimental/physics_sandbox_types.h>

#include <glm/glm.hpp>

#include <cstddef>
#include <cstdint>
#include <vector>

namespace foreverviewer {

// Sorted sprite indices streamed for the recording thread's next draw of a
// mesh (any key identifying the mesh's GPU geometry), in place of its index
// buffer.
struct SortedSpriteIndices {
    // A stamp for one Draw, unique across renderers and frames: indices a
    // thread set in another Draw (one a throw ended before they were
    // applied) are dropped, their ring reused.
    static std::uint64_t NextFrame();
    static void Set(const void *mesh, const vk::RingSpan &span, std::uint64_t frame);
    // Points the input's indices at the mesh's sorted ones, if any wait.
    static void Apply(const void *mesh, vk::VertexInputState &input, std::uint64_t frame);
};

// A sprite mesh's sort keys for the camera of `modelView`, empty when its
// sprites keep their order. BuildInstances (007d3947) adds sorting to the
// archived cloud flags.
void SpriteSortKeys(const forevervalidator::experimental::PhysicsSandboxRenderMesh &sourceMesh,
                    const NativeVisualTransform::Pose &modelView, bool dynamicCloud,
                    std::vector<float> *keys);

// Sorts a sprite mesh by its keys and streams its indices for the mesh's
// next draw on this thread. The sort keeps the previous order of ties (see
// RadixSort), so sorts run on the recording thread in drawing order.
void UploadSortedSprites(vk::DrawState &ds, const void *mesh,
                         const forevervalidator::experimental::PhysicsSandboxRenderMesh &sourceMesh,
                         const float *keys, std::size_t keyCount, std::uint64_t frame);

// SpriteSortKeys then UploadSortedSprites.
void SortSpriteMesh(vk::DrawState &ds, const void *mesh,
                    const forevervalidator::experimental::PhysicsSandboxRenderMesh &sourceMesh,
                    const NativeVisualTransform::Pose &modelView, bool dynamicCloud, std::uint64_t frame);

// The shadow and legacy order: the sprites of a sprite mesh (`sprite`) by
// decreasing depth along `forward` from `cameraPosition`, ties in mesh
// order.
void SortLegacySpriteMesh(vk::DrawState &ds, const void *mesh, bool sprite,
                          const forevervalidator::experimental::PhysicsSandboxRenderMesh &sourceMesh,
                          const glm::mat4 &model, const glm::vec3 &forward, const glm::vec3 &cameraPosition,
                          std::uint64_t frame);

}  // namespace foreverviewer
