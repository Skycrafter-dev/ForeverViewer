#pragma once

// A mesh's GPU geometry (Renderer::meshes_), for the files Renderer::Draw's
// stages are in.

#include "app/viewer/renderer.h"

#include <array>
#include <cstdint>

namespace foreverviewer {

struct Renderer::Mesh {
    // The mesh's own vertex input (vertex and index buffers bound).
    vk::VertexInputState vertexInput;
    vk::BufferId vertexBuffer = 0u;
    vk::BufferId indexBuffer = 0u;
    // Where the mesh's vertices and indices also sit in the shared world
    // geometry (see sharedVertexInputs_), if they do.
    bool shared = false;
    std::uint32_t sharedFirstVertex = 0u;
    std::uint32_t sharedFirstIndex = 0u;
    // Its packed unit vectors are in the shared ones too.
    bool sharedNativeVectors = false;
    // A prepared sprite streams its corner positions (and colors) per frame
    // at SpritePositionBinding / SpriteColorBinding.
    bool spritePositionStream = false;
    bool spriteColorStream = false;
    // Where a prepared sprite's points sit in the shared world vertices,
    // which batched draws expand on the GPU (see spriteVertexInputs_).
    bool spriteShared = false;
    std::uint32_t spriteFirstVertex = 0u;
    // A prepared sprite whose quads' corners do not all hold the point:
    // a copy whose corners do (the first vertex's position and size, each
    // corner's own other values), which the shadow programs expand.
    vk::BufferId spritePointsBuffer = 0u;
    vk::VertexInputState spritePointsInput;
    vk::BufferId nativeUnitVectorBuffer = 0u;
    // The vertex input reading packed unit vectors, when the mesh has them.
    bool hasNativeUnitVectorInput = false;
    vk::VertexInputState nativeUnitVectorInput;
    std::uint32_t indexCount = 0u;
    // The box of every position its vertices give (both morph targets),
    // for GPU culling: center, half extent (local coordinates).
    bool hasPositionBox = false;
    std::array<float, 4> positionCenter{}, positionHalf{};
    bool packedColor = false;
    bool classicDynamic = false;
    std::uint32_t subVisualVertexCount = 0u;
    std::uint32_t subVisualCount = 1u;
    bool hasTangents = false;
    bool hasUv1 = false;
    bool hasUv2 = false;
    bool sprite = false;
};

// Draws of a program that change only uModel and the sub-visual weight.
struct ModelDraws {
    vk::Constant modelLocation, weightLocation;
};

}  // namespace foreverviewer
