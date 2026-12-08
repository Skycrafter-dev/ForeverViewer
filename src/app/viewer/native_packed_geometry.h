#pragma once

#include "app/viewer/native_render_geometry.h"
#include "app/viewer/standalone_lightmap_baker.h"

#include <array>
#include <cstddef>
#include <limits>
#include <vector>

namespace foreverviewer {

struct NativePackedVisualPositions {
    static constexpr std::size_t Missing = std::numeric_limits<std::size_t>::max();
    std::vector<std::array<float, 3u>> positions;
    // Each packed position's normal, rotated as the position (the packed
    // visual and position paths only; the sprite centers have none).
    std::vector<std::array<float, 3u>> normals;
    // The tangent frame (tangent, binormal), rotated as the normals.
    std::vector<std::array<float, 3u>> tangents, binormals;
    std::vector<std::size_t> instanceOffsets;
    std::vector<std::optional<NativeVisualTransform::Pose>> instanceFrames;
};

using NativePackedWorldPositions = NativePackedVisualPositions;

inline bool NativePackedPrelightGroupComplete(
        const forevervalidator::experimental::PhysicsSandboxRenderScene &scene,
        const NativeVpackerPackedPrelightGroup &group) {
    if (group.packingMode != 0u || group.sourceInstanceIndices.empty()) return false;
    std::size_t vertexCount = 0u;
    for (const auto index : group.sourceInstanceIndices) {
        if (index >= scene.instances.size()) return false;
        const auto mesh = scene.instances[index].meshIndex;
        if (mesh >= scene.meshes.size()) return false;
        vertexCount += scene.meshes[mesh].vertices.size();
    }
    // A retained packed visual can have one transported source. Native
    // PrecalcLighting visits TreePacked without imposing a source-count gate.
    return vertexCount == group.vertexCount;
}

// SetMerge's classic sprite branch (00892039) transforms centers and copies
// size, atlas selector, aspect and packed color unchanged. VPacker counts
// source points, not the four vertices generated later by PrepareSprite.
inline NativePackedVisualPositions BuildNativePackedSpriteCenters(
        const forevervalidator::experimental::PhysicsSandboxRenderScene &scene,
        const std::vector<NativeVpackerPackedPrelightGroup> &groups) {
    NativePackedVisualPositions result;
    result.instanceOffsets.assign(scene.instances.size(), NativePackedVisualPositions::Missing);
    for (const auto &group : groups) {
        if (group.packingMode != 0u || group.sourceInstanceIndices.empty()) continue;
        std::size_t count = 0u;
        bool complete = true;
        for (const auto index : group.sourceInstanceIndices) {
            if (index >= scene.instances.size()) { complete = false; break; }
            const auto &instance = scene.instances[index];
            if (instance.dynamicVehicle || instance.dynamicCloud || instance.funcTreeAnimation || instance.meshIndex >= scene.meshes.size() ||
                result.instanceOffsets[index] != NativePackedVisualPositions::Missing) { complete = false; break; }
            const auto &mesh = scene.meshes[instance.meshIndex];
            if (!mesh.sprite || mesh.spriteRecordStride != 28u || mesh.vertices.size() % 4u != 0u) {
                complete = false; break;
            }
            count += mesh.vertices.size() / 4u;
        }
        if (!complete || count != group.vertexCount) continue;
        for (const auto index : group.sourceInstanceIndices) {
            const auto &instance = scene.instances[index];
            const auto &world = instance.worldTransform;
            const std::array<float, 12> pose{{
                    world.basisX.x, world.basisY.x, world.basisZ.x,
                    world.basisX.y, world.basisY.y, world.basisZ.y,
                    world.basisX.z, world.basisY.z, world.basisZ.z,
                    world.translation.x, world.translation.y, world.translation.z}};
            result.instanceOffsets[index] = result.positions.size();
            const auto &vertices = scene.meshes[instance.meshIndex].vertices;
            for (std::size_t first = 0u; first < vertices.size(); first += 4u) {
                const auto &point = vertices[first].position;
                result.positions.push_back(NativeRenderTransformPoint({point.x, point.y, point.z}, pose));
            }
        }
    }
    return result;
}

// A direction through a pose's basis (no translation).
inline std::array<float, 3u> NativePackedRotate(const std::array<float, 3u> &direction,
                                                const std::array<float, 12u> &matrix) {
    std::array<float, 12u> rotation = matrix;
    rotation[9] = rotation[10] = rotation[11] = 0.0f;
    return NativeRenderTransformPoint(direction, rotation);
}

// Mode zero creates an identity TreePacked after SetMultAt has transformed
// each source's positions on the CPU. Do not repeat that transform in the VS.
inline NativePackedWorldPositions BuildNativePackedWorldPositions(
        const forevervalidator::experimental::PhysicsSandboxRenderScene &scene,
        const std::vector<NativeVpackerPackedPrelightGroup> &groups) {
    NativePackedWorldPositions result;
    result.instanceOffsets.assign(scene.instances.size(), NativePackedWorldPositions::Missing);
    for (const auto &group : groups) {
        if (group.packingMode != 0u || group.sourceInstanceIndices.empty()) continue;
        std::uint64_t count = 0u;
        bool complete = true;
        for (const auto index : group.sourceInstanceIndices) {
            if (index >= scene.instances.size() ||
                scene.instances[index].meshIndex >= scene.meshes.size()) {
                complete = false;
                break;
            }
            count += scene.meshes[scene.instances[index].meshIndex].vertices.size();
        }
        if (!complete || count != group.vertexCount) continue;
        for (const auto index : group.sourceInstanceIndices) {
            const auto &instance = scene.instances[index];
            if (instance.dynamicVehicle || instance.dynamicCloud || instance.funcTreeAnimation ||
                result.instanceOffsets[index] != NativePackedWorldPositions::Missing) continue;
            const auto &mesh = scene.meshes[instance.meshIndex];
            const auto &world = instance.worldTransform;
            const std::array<float, 12u> matrix{{
                    world.basisX.x, world.basisY.x, world.basisZ.x,
                    world.basisX.y, world.basisY.y, world.basisZ.y,
                    world.basisX.z, world.basisY.z, world.basisZ.z,
                    world.translation.x, world.translation.y, world.translation.z}};
            result.instanceOffsets[index] = result.positions.size();
            for (const auto &vertex : mesh.vertices) {
                result.positions.push_back(NativeRenderTransformPoint(
                        {{vertex.position.x, vertex.position.y, vertex.position.z}}, matrix));
                result.normals.push_back(NativePackedRotate(
                        {{vertex.normal.x, vertex.normal.y, vertex.normal.z}}, matrix));
                result.tangents.push_back(NativePackedRotate(
                        {{vertex.tangent.x, vertex.tangent.y, vertex.tangent.z}}, matrix));
                result.binormals.push_back(NativePackedRotate(
                        {{vertex.binormal.x, vertex.binormal.y, vertex.binormal.z}}, matrix));
            }
        }
    }
    return result;
}

// Mode two retains a located TreePacked. Its CPU vertices are local to that
// frame, not world positions; only the projection path consumes this stream.
inline NativePackedVisualPositions BuildNativePackedVisualPositions(
        const forevervalidator::experimental::PhysicsSandboxRenderScene &scene,
        const std::vector<NativeVpackerPackedPrelightGroup> &groups) {
    auto result = BuildNativePackedWorldPositions(scene, groups);
    result.instanceFrames.resize(scene.instances.size());
    for (const auto &group : groups) {
        if (group.packingMode != 2u || !group.frame || group.sourceInstanceIndices.empty() ||
            group.frame->sourceTransforms.size() != group.sourceInstanceIndices.size()) continue;
        std::uint64_t count = 0u;
        bool complete = true;
        for (const auto index : group.sourceInstanceIndices) {
            if (index >= scene.instances.size()) { complete = false; break; }
            const auto &instance = scene.instances[index];
            if (instance.meshIndex >= scene.meshes.size() || instance.dynamicVehicle || instance.dynamicCloud || instance.funcTreeAnimation ||
                result.instanceOffsets[index] != NativePackedVisualPositions::Missing) { complete = false; break; }
            const auto &mesh = scene.meshes[instance.meshIndex];
            if (mesh.sprite || mesh.hasPosition1) { complete = false; break; }
            count += mesh.vertices.size();
        }
        if (!complete || count != group.vertexCount) continue;
        for (std::size_t member = 0; member < group.sourceInstanceIndices.size(); ++member) {
            const auto index = group.sourceInstanceIndices[member];
            result.instanceOffsets[index] = result.positions.size();
            result.instanceFrames[index] = group.frame->location;
            for (const auto &vertex : scene.meshes[scene.instances[index].meshIndex].vertices) {
                result.positions.push_back(NativeRenderTransformPoint(
                        {{vertex.position.x, vertex.position.y, vertex.position.z}},
                        group.frame->sourceTransforms[member]));
                result.normals.push_back(NativePackedRotate(
                        {{vertex.normal.x, vertex.normal.y, vertex.normal.z}},
                        group.frame->sourceTransforms[member]));
                result.tangents.push_back(NativePackedRotate(
                        {{vertex.tangent.x, vertex.tangent.y, vertex.tangent.z}},
                        group.frame->sourceTransforms[member]));
                result.binormals.push_back(NativePackedRotate(
                        {{vertex.binormal.x, vertex.binormal.y, vertex.binormal.z}},
                        group.frame->sourceTransforms[member]));
            }
        }
    }
    return result;
}

// These existing VS paths change positions before model multiplication.
// They need their own native prepared-stream transport, not a static override.
inline bool NativePackedWorldPositionCanReplaceModelTransform(
        bool sprite, int materialMode) {
    return !sprite && materialMode != 22 && materialMode != 37;
}

} // namespace foreverviewer
