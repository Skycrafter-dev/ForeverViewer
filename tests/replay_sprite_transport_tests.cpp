#include <forevervalidator/experimental/physics_sandbox.h>

#include "engine/rendering/plug_tree.h"
#include "engine/scene/plug_solid.h"
#include "engine/scene/static_scene_model.h"
#include "format/archive/archive_binary32.h"
#include "format/static_solid/static_scene_archive_loader.h"
#include "format/static_solid/static_solid_archive_definitions.h"
#include "format/static_solid/static_solid_geometry_decoder.h"
#include "simulation/runtime/replay_simulation_session.h"

#include <array>
#include <cstdint>
#include <iostream>
#include <memory>
#include <optional>
#include <vector>

namespace {

namespace sandbox = forevervalidator::experimental;

bool Check(bool condition, const char *message) {
    if (!condition) {
        std::cerr << message << '\n';
    }
    return condition;
}

std::optional<sandbox::PhysicsSandboxRenderMesh> RenderSprite(
        u32 flags,
        u32 recordStride,
        std::uint32_t selectorOrRotationBits,
        const std::array<float, 4u> &color) {
    StaticSolidArchiveLoadSession archive;
    StaticSolidDecodedPayloads payloads(archive);
    CGameCtnReplayStaticSolidArchiveVisualGeometryDefinition definition;
    definition.BeginGeometry(
            CGameCtnReplayStaticSolidArchiveNodeIdentity::Invalid(),
            recordStride == 28u ? 0x3f0u : 0x3b0u, 0u,
            {{2.0f, 3.0f, 4.0f}, {8.0f, 9.0f, 10.0f}});
    definition.MarkSprite();
    definition.BindSpriteParameters(
            flags, {0.25f, -0.5f, 0.75f}, {-2.0f, 3.0f});
    definition.BindSpriteAtlasGrid(4u, 8u);
    definition.BindVertexRecords(
            CGameCtnReplayStaticSolidArchivePayloadSlice::FromRecords(
                    0u, 1u, recordStride));

    auto visual = MakeMwNod<StaticSolidArchiveVisual>();
    visual->ConfigureGeometry(
            StaticSolidDecodedVisualGeometry::FromArchiveDefinition(
                    definition, payloads));
    GxVertex point;
    point.position = {11.0f, 12.0f, 13.0f};
    point.normal = {
            20.0f,
            TmnfArchiveBinary32::Decode(selectorOrRotationBits),
            0.625f};
    for (std::size_t component = 0u; component < color.size(); ++component) {
        point.color[component] = color[component];
    }
    visual->SetOwnedGeometry({point}, {});

    auto tree = std::make_unique<CPlugTree>();
    tree->SetVisual(visual.Get(), nullptr, nullptr, 0);
    auto solid = MakeMwNod<CPlugSolid>();
    solid->SetOwnedTree(std::move(tree), 0);
    GmIso4 location;
    location.SetIdentity();
    StaticSceneModelCollection models;
    if (!models.Add(StaticSceneModel(
                StaticSolidPrototype(solid.Get()), location,
                StaticScenePurpose::Environment))) {
        return std::nullopt;
    }

    ReplaySimulationSession session(
            forevervalidator::SimulationBackend::Reference);
    if (!session.InstallStaticScene(std::move(models))) {
        return std::nullopt;
    }
    const auto scene = session.StaticRenderScene();
    if (!scene || scene->meshes.size() != 1u) {
        return std::nullopt;
    }
    return scene->meshes.front();
}

bool CheckSprite(const sandbox::PhysicsSandboxRenderMesh &mesh,
                 u32 flags,
                 u32 recordStride,
                 std::uint32_t selectorOrRotationBits,
                 const std::array<float, 4u> &color) {
    bool okay = Check(
            mesh.sprite && mesh.hasVertexColors && mesh.hasUv0 &&
                    mesh.spriteRecordStride == recordStride &&
                    mesh.spriteFlags == flags &&
                    mesh.spriteGlobalDirection.x == 0.25f &&
                    mesh.spriteGlobalDirection.y == -0.5f &&
                    mesh.spriteGlobalDirection.z == 0.75f &&
                    mesh.spritePivotPoint.x == -2.0f &&
                    mesh.spritePivotPoint.y == 3.0f &&
                    mesh.spriteAtlasGridU == 4u &&
                    mesh.spriteAtlasGridV == 8u,
            "sprite parameters changed during public scene transport");
    okay &= Check(
            mesh.vertices.size() == 4u &&
                    mesh.indices ==
                            std::vector<std::uint32_t>{0u, 1u, 2u,
                                                       0u, 2u, 3u},
            "sprite transport unexpectedly changed synthetic topology");
    constexpr std::array<sandbox::PhysicsSandboxVector2, 4u> ExpectedUv{{
            {0.0f, 0.0f}, {1.0f, 0.0f},
            {1.0f, 1.0f}, {0.0f, 1.0f}}};
    if (mesh.vertices.size() != ExpectedUv.size()) {
        return false;
    }
    for (std::size_t index = 0u; index < mesh.vertices.size(); ++index) {
        const auto &vertex = mesh.vertices[index];
        okay &= Check(
                vertex.position.x == 11.0f &&
                        vertex.position.y == 12.0f &&
                        vertex.position.z == 13.0f &&
                        vertex.normal.x == 20.0f &&
                        TmnfArchiveBinary32::Encode(vertex.normal.y) ==
                                selectorOrRotationBits &&
                        vertex.normal.z == 0.625f &&
                        vertex.color.x == color[0] &&
                        vertex.color.y == color[1] &&
                        vertex.color.z == color[2] &&
                        vertex.color.w == color[3] &&
                        vertex.uv0.x == ExpectedUv[index].x &&
                        vertex.uv0.y == ExpectedUv[index].y,
                "sprite point fields changed during four-vertex transport");
    }
    return okay;
}

bool TestAtlasSelectorAndRotationUnionTransport() {
    constexpr std::array<float, 4u> color{
            0.125f, 0.25f, 0.5f, 0.75f};
    constexpr std::uint32_t selectorBits = 14u;
    const auto atlas = RenderSprite(0x41u, 28u, selectorBits, color);
    bool okay = Check(atlas.has_value(),
                      "atlas sprite did not reach the public render scene");
    if (atlas) {
        okay &= CheckSprite(*atlas, 0x41u, 28u, selectorBits, color);
    }

    const std::uint32_t rotationBits =
            TmnfArchiveBinary32::Encode(0.375f);
    const auto rotated = RenderSprite(0x01u, 24u, rotationBits, color);
    okay &= Check(rotated.has_value(),
                  "rotated sprite did not reach the public render scene");
    if (rotated) {
        okay &= CheckSprite(*rotated, 0x01u, 24u, rotationBits, color);
    }
    return okay;
}

}  // namespace

int main() {
    if (!TestAtlasSelectorAndRotationUnionTransport()) {
        return 1;
    }
    std::cout << "replay sprite transport tests passed\n";
    return 0;
}
