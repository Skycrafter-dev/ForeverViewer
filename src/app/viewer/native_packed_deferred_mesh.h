#pragma once

#include "native_packed_geometry.h"
#include "native_visual_draw_range.h"

#include <algorithm>
#include <optional>
#include <stdexcept>

namespace foreverviewer {

struct NativePackedDeferredSplit {
    std::uint32_t indexStart = 0, vertexStart = 0;
};

// Geometry only: the VPacker provider owns source ordering and visibility.
// These split starts are not culling boxes or an independently selected range.
struct NativePackedDeferredMesh {
    forevervalidator::experimental::PhysicsSandboxRenderMesh mesh;
    std::vector<NativePackedDeferredSplit> splits;

    NativeVisualDrawRange Range(NativeVisualSplitRange selected) const {
        if (splits.empty() || splits.size() > UINT16_MAX || selected.first >= splits.size())
            throw std::invalid_argument("Invalid packed deferred split selection");
        return NativePreparedVisualDrawRange(splits.data(), static_cast<std::uint16_t>(splits.size()),
            selected, {0, static_cast<std::uint32_t>(mesh.indices.size()), 0,
                static_cast<std::uint32_t>(mesh.vertices.size())});
    }
};

// SetMerge/AddMerge (008821f0/00882340) append each source's triangle indices
// with its accumulated 16-bit vertex base. Each source contributes one split,
// not its own split table. Positions reuse the original PC24 merge transport;
// UV0 words are copied. This is not a forward-material or sprite mesh builder.
inline std::optional<NativePackedDeferredMesh> BuildNativePackedDeferredMesh(
        const forevervalidator::experimental::PhysicsSandboxRenderScene &scene,
        const NativeVpackerPackedPrelightGroup &group) {
    if (group.sourceInstanceIndices.empty() || group.sourceInstanceIndices.size() > UINT16_MAX ||
            !group.vertexCount || group.vertexCount > UINT16_MAX ||
            (group.packingMode != 0u && group.packingMode != 2u)) return std::nullopt;
    auto identities = group.sourceInstanceIndices;
    std::sort(identities.begin(), identities.end());
    if (std::adjacent_find(identities.begin(), identities.end()) != identities.end()) return std::nullopt;
    const auto positions = BuildNativePackedVisualPositions(scene, {group});
    if (positions.positions.size() != group.vertexCount) return std::nullopt;
    NativePackedDeferredMesh result;
    result.mesh.hasUv0 = true;
    result.mesh.vertices.reserve(group.vertexCount);
    result.splits.reserve(group.sourceInstanceIndices.size());
    for (auto index : group.sourceInstanceIndices) {
        if (index >= scene.instances.size()) return std::nullopt;
        const auto &instance = scene.instances[index];
        if (instance.meshIndex >= scene.meshes.size() || instance.dynamicVehicle || instance.dynamicCloud || instance.funcTreeAnimation)
            return std::nullopt;
        const auto &source = scene.meshes[instance.meshIndex];
        const auto offset = positions.instanceOffsets[index];
        if (source.sprite || source.indices.size() % 3u || offset > positions.positions.size() ||
                source.vertices.size() > positions.positions.size() - offset ||
                source.indices.size() > UINT32_MAX - result.mesh.indices.size()) return std::nullopt;
        const auto base = static_cast<std::uint32_t>(result.mesh.vertices.size());
        result.splits.push_back({static_cast<std::uint32_t>(result.mesh.indices.size()), base});
        result.mesh.hasUv0 = result.mesh.hasUv0 && source.hasUv0;
        for (std::size_t i = 0; i < source.vertices.size(); ++i) {
            forevervalidator::experimental::PhysicsSandboxRenderVertex vertex;
            const auto &position = positions.positions[offset + i];
            vertex.position = {position[0], position[1], position[2]};
            vertex.uv0 = source.vertices[i].uv0;
            result.mesh.vertices.push_back(vertex);
        }
        for (auto sourceIndex : source.indices) {
            if (sourceIndex >= source.vertices.size()) return std::nullopt;
            result.mesh.indices.push_back(static_cast<std::uint16_t>(base + sourceIndex));
        }
    }
    if (result.mesh.vertices.size() != group.vertexCount || result.mesh.indices.empty()) return std::nullopt;
    return result;
}

} // namespace foreverviewer
