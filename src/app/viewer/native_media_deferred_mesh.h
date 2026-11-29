#pragma once

#include "engine/game/media_triangles.h"

#include <forevervalidator/experimental/physics_sandbox_types.h>

#include <cstddef>
#include <cstdint>
#include <optional>

namespace foreverviewer {

// Install (00751890) creates an indexed classic-dynamic visual; the depth
// and face-normal passes consume its evaluated POSITION0 and triangle order
// through LoadDynaGeometry (00975500). Color/normal data is not consumed by
// those forced shaders. The player still owns clock, visibility and lifetime.
inline std::optional<forevervalidator::experimental::PhysicsSandboxRenderMesh>
BuildNativeMediaDeferredMesh(const CGameCtnMediaTriangles::Visual &visual) {
    if (!visual.visible || visual.vertices.empty() || visual.indices.empty() ||
            visual.vertices.size() > std::size_t(INT32_MAX) ||
            visual.indices.size() > std::size_t(INT32_MAX) || visual.indices.size() % 3u)
        return std::nullopt;
    for (auto index : visual.indices)
        if (index >= visual.vertices.size()) return std::nullopt;
    forevervalidator::experimental::PhysicsSandboxRenderMesh mesh;
    mesh.vertices.reserve(visual.vertices.size());
    for (const auto &source : visual.vertices) {
        forevervalidator::experimental::PhysicsSandboxRenderVertex vertex;
        vertex.position = {source.position.x, source.position.y, source.position.z};
        mesh.vertices.push_back(vertex);
    }
    mesh.indices.assign(visual.indices.begin(), visual.indices.end());
    return mesh;
}

} // namespace foreverviewer
