#pragma once

#include "native_deferred_prepass_draw.h"
#include "native_visual_draw_range.h"

#include <forevervalidator/experimental/physics_sandbox_types.h>

#include <cstddef>
#include <limits>
#include <vector>

namespace foreverviewer {

// Immutable authored triangle geometry for the forced depth/face-normal
// shaders. LoadStaticGeometry (00978320) copies POSITION0/TEXCOORD0 words;
// RenderVisualGeometry (0097c660, kind 2) submits indices in source order.
// These shaders do not consume normals, colors, secondary streams or vertex
// IDs. This owns only geometry, not packing, visibility or subset selection.
// Sprites require their native billboard producer and are not accepted here.
// The renderer's GPU must outlive this object and its borrowed draws.
class NativeDeferredMesh {
public:
    NativeDeferredMesh(vk::Gpu &gpu,
            const forevervalidator::experimental::PhysicsSandboxRenderMesh &mesh)
        : gpu_(gpu), vertexCount_(mesh.vertices.size()), hasUv_(mesh.hasUv0), indices_(mesh.indices) {
        if (mesh.sprite || mesh.vertices.empty() || mesh.indices.empty() || mesh.indices.size() % 3u ||
                mesh.vertices.size() > std::size_t(INT32_MAX) || mesh.indices.size() > std::size_t(INT32_MAX))
            throw std::invalid_argument("Unsupported native deferred mesh");
        for (auto index : indices_) if (index >= vertexCount_)
            throw std::invalid_argument("Native deferred mesh index out of bounds");
        std::vector<Vertex> vertices;
        vertices.reserve(vertexCount_);
        for (const auto &v : mesh.vertices)
            vertices.push_back({{v.position.x, v.position.y, v.position.z}, {v.uv0.x, v.uv0.y}});
        vertexBuffer_ = gpu_.CreateBuffer(vertices.size() * sizeof(Vertex), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                                          vk::MemoryUse::Device, vertices.data());
        indexBuffer_ = gpu_.CreateBuffer(indices_.size() * sizeof(std::uint32_t), VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
                                         vk::MemoryUse::Device, indices_.data());
        input_.Binding(0u, gpu_.Handle(vertexBuffer_), 0u, sizeof(Vertex));
        input_.Attribute(0u, 0u, VK_FORMAT_R32G32B32_SFLOAT, offsetof(Vertex, position));
        if (hasUv_) input_.Attribute(1u, 0u, VK_FORMAT_R32G32_SFLOAT, offsetof(Vertex, uv));
        input_.indexBuffer = gpu_.Handle(indexBuffer_);
        input_.indexType = VK_INDEX_TYPE_UINT32;
    }
    NativeDeferredMesh(const NativeDeferredMesh &) = delete;
    NativeDeferredMesh &operator=(const NativeDeferredMesh &) = delete;
    ~NativeDeferredMesh() {
        gpu_.DestroyBuffer(vertexBuffer_);
        gpu_.DestroyBuffer(indexBuffer_);
    }

    NativePrepassGeometry Geometry(std::size_t firstIndex, std::size_t indexCount,
            std::int32_t baseVertex = 0, bool outputAlpha = false) const {
        if (firstIndex > indices_.size() || indexCount > indices_.size() - firstIndex ||
                firstIndex % 3u || indexCount % 3u || (outputAlpha && !hasUv_))
            throw std::invalid_argument("Unsupported native deferred mesh range");
        for (std::size_t i = firstIndex; i < firstIndex + indexCount; ++i) {
            const auto vertex = std::int64_t(indices_[i]) + baseVertex;
            if (vertex < 0 || std::uint64_t(vertex) >= vertexCount_)
                throw std::invalid_argument("Native deferred base vertex out of bounds");
        }
        return {&input_, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, static_cast<std::uint32_t>(indexCount), true,
                static_cast<std::uint32_t>(firstIndex), baseVertex};
    }

    NativePrepassGeometry Geometry(const NativeVisualDrawRange &range, bool outputAlpha = false) const {
        if (range.vertexMin > vertexCount_ || range.vertexCount > vertexCount_ - range.vertexMin)
            throw std::invalid_argument("Native deferred vertex range out of bounds");
        const auto geometry = Geometry(range.indexStart, range.indexCount, 0, outputAlpha);
        for (std::size_t i = range.indexStart; i < std::size_t(range.indexStart) + range.indexCount; ++i)
            if (indices_[i] < range.vertexMin || indices_[i] - range.vertexMin >= range.vertexCount)
                throw std::invalid_argument("Native deferred index outside selected vertex range");
        return geometry;
    }

private:
    struct Vertex { std::array<float, 3> position; std::array<float, 2> uv; };
    vk::Gpu &gpu_;
    vk::BufferId vertexBuffer_ = 0u, indexBuffer_ = 0u;
    vk::VertexInputState input_;
    std::size_t vertexCount_;
    bool hasUv_;
    std::vector<std::uint32_t> indices_;
};

}  // namespace foreverviewer
