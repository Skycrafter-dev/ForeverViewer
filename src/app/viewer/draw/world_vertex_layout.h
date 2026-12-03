#pragma once

// The world geometry's vertex layout: the GpuVertex stream every mesh
// uploads, the vertex bindings of world draws (prepared sprites' streams,
// packed unit vectors, per-instance prelight, positions and tunnel normals)
// and the attribute locations the race program reads them at.

#include "app/vk/gpu.h"
#include "engine/rendering/native_classic_vertex_color.h"
#include "engine/rendering/native_sprite_geometry.h"

#include <forevervalidator/experimental/physics_sandbox_types.h>

#include <glm/glm.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace foreverviewer {

// Whether this thread's draw state has the per-instance streams' storage
// blocks bound (see Renderer::Draw's bindStreams).
inline thread_local bool streamBlocksBound = false;

struct GpuVertex {
    float position[3];
    float normal[3];
    float color[4];
    float uv[2];
    float tangent[4];
    float uv1[2];
    float binormal[3];
    float uv2[2];
    float position1[3]{};
    float normal1[3]{};
};

// Locations 0-9 read GpuVertex fields from `binding`; COLOR0 is BGRA8 when
// packed.
inline void SetGpuVertexAttributes(vk::VertexInputState &input, std::uint32_t binding, bool packedColor) {
    input.Attribute(0u, binding, VK_FORMAT_R32G32B32_SFLOAT, offsetof(GpuVertex, position));
    input.Attribute(1u, binding, VK_FORMAT_R32G32B32_SFLOAT, offsetof(GpuVertex, normal));
    input.Attribute(2u, binding, packedColor ? VK_FORMAT_B8G8R8A8_UNORM : VK_FORMAT_R32G32B32A32_SFLOAT,
                    offsetof(GpuVertex, color));
    input.Attribute(3u, binding, VK_FORMAT_R32G32_SFLOAT, offsetof(GpuVertex, uv));
    input.Attribute(4u, binding, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(GpuVertex, tangent));
    input.Attribute(5u, binding, VK_FORMAT_R32G32_SFLOAT, offsetof(GpuVertex, uv1));
    input.Attribute(6u, binding, VK_FORMAT_R32G32B32_SFLOAT, offsetof(GpuVertex, binormal));
    input.Attribute(7u, binding, VK_FORMAT_R32G32_SFLOAT, offsetof(GpuVertex, uv2));
    input.Attribute(8u, binding, VK_FORMAT_R32G32B32_SFLOAT, offsetof(GpuVertex, position1));
    input.Attribute(9u, binding, VK_FORMAT_R32G32B32_SFLOAT, offsetof(GpuVertex, normal1));
}

// Vertex bindings of world geometry: the GpuVertex stream, a prepared
// sprite's positions and colors (streamed per frame), packed unit vectors.
inline constexpr std::uint32_t VertexBinding = 0u;
inline constexpr std::uint32_t SpritePositionBinding = 1u;
inline constexpr std::uint32_t SpriteColorBinding = 2u;
inline constexpr std::uint32_t UnitVectorBinding = 3u;
// A world draw's per-instance streams: generated prelight colors, packed
// world positions and tunnel normals.
inline constexpr std::uint32_t PrelightBinding = 4u;
inline constexpr std::uint32_t PackedPositionBinding = 5u;
inline constexpr std::uint32_t TunnelNormalBinding = 6u;

// A prepared sprite's per-frame position (12) and color (15) streams.
inline void SetSpriteStreamAttributes(vk::VertexInputState &input, bool colors) {
    input.Binding(SpritePositionBinding, VK_NULL_HANDLE, 0u, sizeof(NativeSpriteGeometry::Vector));
    input.Attribute(12u, SpritePositionBinding, VK_FORMAT_R32G32B32_SFLOAT, 0u);
    if (colors) {
        input.Binding(SpriteColorBinding, VK_NULL_HANDLE, 0u, sizeof(std::uint32_t));
        input.Attribute(15u, SpriteColorBinding, VK_FORMAT_B8G8R8A8_UNORM, 0u);
    }
}

inline GpuVertex MakeGpuVertex(const forevervalidator::experimental::PhysicsSandboxRenderVertex &vertex,
                       const glm::vec4 &color, bool classic, bool dynamic) {
    GpuVertex result{
            {vertex.position.x, vertex.position.y, vertex.position.z},
            {vertex.normal.x, vertex.normal.y, vertex.normal.z},
            {color.x, color.y, color.z, color.w},
            {vertex.uv0.x, vertex.uv0.y},
            {vertex.tangent.x, vertex.tangent.y, vertex.tangent.z, vertex.tangent.w},
            {vertex.uv1.x, vertex.uv1.y},
            {vertex.binormal.x, vertex.binormal.y, vertex.binormal.z},
            {vertex.uv2.x, vertex.uv2.y},
            {vertex.position1.x, vertex.position1.y, vertex.position1.z},
            {vertex.normal1.x, vertex.normal1.y, vertex.normal1.z}};
    if (classic) {
        const auto packed = NativeClassicVertexColor::Pack(
                {color.x, color.y, color.z, color.w}, dynamic);
        std::memcpy(result.color, &packed, sizeof packed);
    }
    return result;
}

struct GpuNativeUnitVectors {
    std::array<std::uint32_t, 4> packed;
    float tangentSign;
};

// Locations 1, 4, 6, 9 (normal, tangent, binormal, normal1) and the
// tangent sign (14) from packed unit vectors at UnitVectorBinding.
inline void SetUnitVectorAttributes(vk::VertexInputState &input, VkBuffer buffer) {
    input.Binding(UnitVectorBinding, buffer, 0u, sizeof(GpuNativeUnitVectors));
    constexpr std::array<std::uint32_t, 4> attributes{1u, 4u, 6u, 9u};
    for (std::size_t component = 0; component < attributes.size(); ++component) {
        input.Attribute(attributes[component], UnitVectorBinding, VK_FORMAT_A2B10G10R10_SNORM_PACK32,
                        static_cast<std::uint32_t>(component * sizeof(std::uint32_t)));
    }
    input.Attribute(14u, UnitVectorBinding, VK_FORMAT_R32_SFLOAT, offsetof(GpuNativeUnitVectors, tangentSign));
}

}  // namespace foreverviewer
