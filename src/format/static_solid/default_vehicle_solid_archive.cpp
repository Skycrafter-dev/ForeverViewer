#include "format/static_solid/default_vehicle_solid_archive.h"
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <new>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "engine/rendering/plug_tree.h"
#include "format/archive/tmnf_gbx_body_reader.h"
#include "format/pack/installed/plug_file_pack.h"
#include "format/pack/installed_vehicle_asset_graph.h"
#include "format/static_solid/static_solid_archive_assembler.h"
#include "format/static_solid/static_scene_archive_loader.h"
#include "format/archive/tmnf_archive_ids.h"

namespace {

struct VehicleSkinMaterials {
    CPlugMaterial *skin = nullptr;
    CPlugMaterial *details = nullptr;
    CPlugMaterial *glass = nullptr;
    CPlugMaterial *projector = nullptr;
};

void CollectVehicleSkinMaterials(
        CPlugTree *tree,
        CPlugMaterial *inherited,
        VehicleSkinMaterials *materials) {
    if (tree == nullptr || materials == nullptr) {
        return;
    }
    CPlugMaterial *material = tree->Material() != nullptr
            ? tree->Material() : inherited;
    if (material != nullptr) {
        const MaterialRenderDefinition &render =
                material->ReplayRenderDefinition();
        const std::string path = !render.MaterialPlainPath().empty()
                ? render.MaterialPlainPath()
                : render.MaterialSelectedPath();
        if (path.find("CarSkin.Material") != std::string::npos) {
            materials->skin = material;
        } else if (path.find("CarDetails.Material") != std::string::npos) {
            materials->details = material;
        } else if (path.find("CarGlass.Material") != std::string::npos) {
            materials->glass = material;
        } else if (path.find("CarShadow") != std::string::npos ||
                   path.find("ShadProj") != std::string::npos) {
            materials->projector = material;
        }
    }
    for (u32 index = 0u; index < tree->GetChildCount(); ++index) {
        CollectVehicleSkinMaterials(
                tree->GetChild(index), material, materials);
    }
}

std::string RemapVehicleSkinTreeName(std::string_view source) {
    static const std::unordered_map<std::string_view, std::string_view>
            Remaps{
                    {"WheelRRs", "sRRWheel"},
                    {"WheelRRd", "dRRWheel"},
                    {"WheelRLs", "sRLWheel"},
                    {"WheelRLd", "dRLWheel"},
                    {"WheelFRs", "sFRWheel"},
                    {"WheelFRd", "dFRWheel"},
                    {"WheelFLs", "sFLWheel"},
                    {"WheelFLd", "dFLWheel"},
                    {"Skin", "sBody"},
                    {"Details", "dBody"},
                    {"Glass", "gBody"},
                    {"LightRR", "RRLight"},
                    {"LightRL", "RLLight"},
                    {"LightFR1", "FRLight1"},
                    {"LightFR2", "FRLight2"},
                    {"LightFR3", "FRLight3"},
                    {"LightFL1", "FLLight1"},
                    {"LightFL2", "FLLight2"},
                    {"LightFL3", "FLLight3"},
                    {"LightFProj", "LightFProj"},
            };
    const auto remapped = Remaps.find(source);
    return remapped != Remaps.end()
            ? std::string(remapped->second) : std::string(source);
}

CPlugMaterial *VehicleSkinMaterialForPrefix(
        char prefix,
        const VehicleSkinMaterials &materials) {
    switch (prefix) {
    case 's':
        return materials.skin;
    case 'd':
        return materials.details;
    case 'g':
        return materials.glass;
    case 'p':
        return materials.projector;
    default:
        return nullptr;
    }
}

std::unique_ptr<CPlugTree> BuildVehicleSkinQualityTree(
        CPlugTree &sourceRoot,
        const VehicleSkinMaterials &materials) {
    auto qualityRoot = std::make_unique<CPlugTree>();
    qualityRoot->SetPlugId(CMwId::CreateFromLocalName("1"));
    qualityRoot->SetUseLocation(1);
    GmIso4 identity;
    identity.SetIdentity();
    qualityRoot->SetLocation(identity);

    for (u32 index = 0u; index < sourceRoot.GetChildCount(); ++index) {
        CPlugTree *source = sourceRoot.GetChild(index);
        if (source == nullptr || source->Visual() == nullptr) {
            continue;
        }
        const char *sourceId = source->PlugId().GetString();
        if (sourceId == nullptr) {
            continue;
        }
        const std::string remapped = RemapVehicleSkinTreeName(sourceId);
        if (remapped == "ProjShad" || remapped.size() < 2u) {
            continue;
        }
        const char materialPrefix = remapped.front();
        CPlugMaterial *material = VehicleSkinMaterialForPrefix(
                materialPrefix, materials);
        if (material == nullptr) {
            return nullptr;
        }

        const std::string targetName = "1" + remapped.substr(1u);
        const CMwId targetId = CMwId::CreateFromLocalName(
                targetName.c_str());
        CPlugTree *target = qualityRoot->GetChildFromId(targetId);
        auto geometry = std::make_unique<CPlugTree>();
        geometry->SetUseLocation(1);
        if (target == nullptr) {
            geometry->SetPlugId(targetId);
            geometry->SetLocation(source->LocalIso());
            geometry->SetVisual(
                    source->Visual(), nullptr, material, 0);
            qualityRoot->AddOwnedChild(std::move(geometry));
            continue;
        }

        const std::string childName = targetName + materialPrefix;
        geometry->SetPlugId(CMwId::CreateFromLocalName(
                childName.c_str()));
        GmIso4 relative = source->LocalIso();
        relative.MultInverse(target->LocalIso());
        geometry->SetLocation(relative);
        geometry->SetVisual(source->Visual(), nullptr, material, 0);
        target->AddOwnedChild(std::move(geometry));
    }
    return qualityRoot;
}

struct DefaultVehicleWheelSurface {
    std::size_t wheelIndex;
    VehicleWheelSurfaceId surfaceId;
    VehicleCollisionRole collisionRole;
};

std::optional<DefaultVehicleWheelSurface> WheelSurfaceForTreeName(
        const char *name) {
    if (name == nullptr) {
        return std::nullopt;
    }

    struct NamedWheelRole {
        std::string_view name;
        VehicleCollisionRole role;
    };
    static constexpr std::array<NamedWheelRole,
                                OfficialVehicleWheelCount> SurfaceRoles{
            NamedWheelRole{"FLSurf", VehicleCollisionRole::FrontLeftWheel},
            NamedWheelRole{"FRSurf", VehicleCollisionRole::FrontRightWheel},
            NamedWheelRole{"RRSurf", VehicleCollisionRole::RearRightWheel},
            NamedWheelRole{"RLSurf", VehicleCollisionRole::RearLeftWheel},
    };
    for (std::size_t wheelIndex = 0u;
         wheelIndex < SurfaceRoles.size();
         ++wheelIndex) {
        if (name == SurfaceRoles[wheelIndex].name) {
            return DefaultVehicleWheelSurface{
                    wheelIndex,
                    VehicleWheelSurfaceIdForIndex(wheelIndex),
                    SurfaceRoles[wheelIndex].role,
            };
        }
    }
    return std::nullopt;
}

std::optional<VehicleCollisionRole> CollisionRoleForTreeName(
        const char *name) {
    if (name == nullptr) {
        return std::nullopt;
    }
    const std::optional<DefaultVehicleWheelSurface> wheel =
            WheelSurfaceForTreeName(name);
    return wheel.has_value()
            ? std::optional<VehicleCollisionRole>(wheel->collisionRole)
            : std::nullopt;
}

bool IsBodyCollisionTreeName(const char *name) {
    if (name == nullptr) {
        return false;
    }
    const std::string_view value(name);
    return value.rfind("BodySurf", 0u) == 0u ||
           value.rfind("Sphere", 0u) == 0u;
}

bool IsVehicleCollisionTreeName(const char *name) {
    return CollisionRoleForTreeName(name).has_value() ||
           IsBodyCollisionTreeName(name);
}

std::optional<std::size_t> SelectedParentIndex(
        const CPlugTree &tree,
        const std::vector<CPlugTree *> &selectedTrees) {
    for (CPlugTree *parent = tree.ParentTree();
         parent != nullptr;
         parent = parent->ParentTree()) {
        for (std::size_t index = 0u; index < selectedTrees.size(); index++) {
            if (selectedTrees[index] == parent) {
                return index;
            }
        }
    }
    return std::nullopt;
}

bool AddTreeDefinition(
        const CGameCtnReplayStaticSolidArchiveNamedTree &namedTree,
        CPlugTree *collisionRoot,
        const std::vector<CPlugTree *> &selectedTrees,
        ReplayVehicleSolidDefinition &definitions) {
    const std::optional<DefaultVehicleWheelSurface> wheelSurface =
            WheelSurfaceForTreeName(namedTree.Name());
    const std::optional<VehicleCollisionRole> collisionRole =
            CollisionRoleForTreeName(namedTree.Name());
    const bool isBody = IsBodyCollisionTreeName(namedTree.Name());
    if (!collisionRole.has_value() && !isBody) {
        return true;
    }
    if (!namedTree.HasSurfaceGeometry()) {
        return false;
    }

    const CGameCtnReplayStaticSolidArchiveSurfaceGeometryDefinition *geom =
            namedTree.SurfaceGeom();
    if (collisionRoot == nullptr || namedTree.Name() == nullptr ||
        geom == nullptr) {
        return false;
    }

    const std::uint16_t materialId = geom->MaterialId();
    if (materialId >= EPlugSurfaceMaterialId_Count) {
        return false;
    }

    const CMwId id = CMwId::CreateFromLocalName(namedTree.Name());
    CPlugTree *assembled = collisionRoot->GetPlugFromId(id);
    if (assembled == nullptr) {
        return false;
    }
    const std::optional<std::size_t> parentShapeIndex =
            SelectedParentIndex(*assembled, selectedTrees);
    CPlugTree *shapeParent = parentShapeIndex.has_value()
            ? selectedTrees[*parentShapeIndex]
            : nullptr;
    GmIso4 collisionPose;
    assembled->GetThisToRootTransfo(collisionPose, 1, shapeParent);
    GmIso4 rootPose;
    assembled->GetThisToRootTransfo(rootPose, 1, nullptr);

    VehicleCollisionShapeDefinition shape{
            geom->SurfType(),
            collisionPose,
            geom->BoundingBox(),
            GmLocalMaterialIndex::FromIndex(materialId),
            static_cast<EPlugSurfaceMaterialId>(materialId),
    };
    if ((isBody && !definitions.collisionModel.AddBodyShape(
                           shape, parentShapeIndex)) ||
        (collisionRole.has_value() &&
         !definitions.collisionModel.SetWheelShape(
                 *collisionRole,
                 std::move(shape),
                 parentShapeIndex))) {
        return false;
    }

    if (!wheelSurface.has_value()) {
        return true;
    }
    if (wheelSurface->wheelIndex >= definitions.wheels.size() ||
        definitions.wheels[wheelSurface->wheelIndex].has_value()) {
        return false;
    }

    VehicleWheelDefinition wheel;
    wheel.surfaceId = wheelSurface->surfaceId;
    wheel.rollingRadius = geom->BoundingBox().halfExtents.y;
    wheel.restSurfacePose = rootPose;
    wheel.forceApplicationPoint = wheel.restSurfacePose.Translation();
    wheel.initialSurfacePoint = wheel.forceApplicationPoint;
    wheel.collisionRole = wheelSurface->collisionRole;
    definitions.wheels[wheelSurface->wheelIndex] = std::move(wheel);
    return true;
}

bool ExtractWheelDefinitions(
        const StaticSolidArchiveLoadSession &archive,
        CPlugTree *collisionRoot,
        ReplayVehicleSolidDefinition &definitions) {
    const StaticSolidArchiveId payload =
            StaticSolidArchiveId::FromIndex(0u);
    const CGameCtnReplayStaticSolidArchiveGraph &graph =
            archive.ArchiveGraph();
    std::vector<CPlugTree *> selectedTrees;
    try {
        if (!graph.ForEachNamedTree(
                    payload,
                    [&](const CGameCtnReplayStaticSolidArchiveNamedTree
                                &namedTree) {
                        if (!IsVehicleCollisionTreeName(namedTree.Name())) {
                            return true;
                        }
                        const CMwId id =
                                CMwId::CreateFromLocalName(namedTree.Name());
                        CPlugTree *tree = collisionRoot != nullptr
                                ? collisionRoot->GetPlugFromId(id)
                                : nullptr;
                        if (tree == nullptr) {
                            return false;
                        }
                        selectedTrees.push_back(tree);
                        return true;
                    })) {
            return false;
        }
    } catch (const std::bad_alloc &) {
        return false;
    }
    if (!graph.ForEachNamedTree(
                payload,
                [&](const CGameCtnReplayStaticSolidArchiveNamedTree
                            &namedTree) {
                    return AddTreeDefinition(
                            namedTree,
                            collisionRoot,
                            selectedTrees,
                            definitions);
                })) {
        return false;
    }
    return definitions.IsComplete();
}

void CountVehicleTree(const CPlugTree *tree,
                      std::size_t *trees,
                      std::size_t *visuals) {
    if (tree == nullptr) {
        return;
    }
    ++*trees;
    *visuals += tree->Visual() != nullptr ? 1u : 0u;
    for (u32 index = 0u; index < tree->GetChildCount(); ++index) {
        CountVehicleTree(tree->GetChild(index), trees, visuals);
    }
}

void DiagnoseVehicleTree(const CPlugTree *tree, std::size_t *printed) {
    if (tree == nullptr || printed == nullptr || *printed >= 12u) {
        return;
    }
    if (CPlugVisual *visual = tree->Visual()) {
        const auto *visual3d = dynamic_cast<const CPlugVisual3D *>(visual);
        const auto *indexed = dynamic_cast<const CPlugVisualIndexed *>(visual);
        std::fprintf(stderr,
                     "vehicle visual[%zu] vertices=%lu streams=%u indices=%lu "
                     "visual3d=%d texcoords=%u tangents=%u normals=%d\n",
                     *printed,
                     visual->GetTotalVertexCount(),
                     visual->VertexStreamCount(),
                     indexed != nullptr ? indexed->GetVertexIndexCount() : 0u,
                     visual3d != nullptr,
                     visual->TexCoordSetCount(),
                     visual3d != nullptr ? visual3d->TangentCount() : 0u,
                     visual->HasVertexNormal());
        ++*printed;
    }
    for (u32 index = 0u;
         index < tree->GetChildCount() && *printed < 12u;
         ++index) {
        DiagnoseVehicleTree(tree->GetChild(index), printed);
    }
}

}  // namespace

std::optional<ReplayVehicleSolidDefinition>
DefaultVehicleSolidArchive::LoadFromPack(
        CPlugFilePack &pack) {
    std::optional<InstalledVehicleAssetGraph> assets =
            InstalledVehicleAssetGraph::ResolveFromPack(pack);
    return assets.has_value()
            ? LoadFromPack(pack, *assets)
            : std::nullopt;
}

std::optional<ReplayVehicleSolidDefinition>
DefaultVehicleSolidArchive::LoadFromPack(
        CPlugFilePack &pack,
        const InstalledVehicleAssetGraph &assets,
        MaterialAssetRepository *materialAssets) {
    if (!assets.IsComplete()) {
        return std::nullopt;
    }
    const CPlugFileFidContainer_SFileDesc *file =
            pack.FindFileDescByPath(assets.solid.selectedPath.c_str());
    if (file == nullptr) {
        return std::nullopt;
    }

    StaticSolidArchiveLoadSession archive;
    if (!archive.InstallPackSource(pack)) {
        return std::nullopt;
    }
    if (materialAssets != nullptr) {
        archive.InstallMaterialAssets(*materialAssets);
    }
    if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
        std::fprintf(stderr,
                     "vehicle solid path logical=%s selected=%s\n",
                     assets.solid.logicalPath.c_str(),
                     assets.solid.selectedPath.c_str());
        for (const auto &candidate : pack.files) {
            char plainPath[1024]{};
            if (pack.FileDescPlainPath(&candidate,
                                       plainPath,
                                       sizeof(plainPath)) &&
                std::string_view(plainPath).find("StadiumCar") !=
                        std::string_view::npos) {
                std::fprintf(stderr, "vehicle pack asset: %s\n", plainPath);
            }
        }
    }

    CGameCtnReplayStaticSolidDecodedPayload decodedPayload;
    CGameCtnReplayStaticSolidArchiveDecodeStats stats;
    if (!archive.DecodePackFilePayloadWithStreamFeedback(
            pack,
            *file,
            0u,
            1u,
            assets.solid.logicalPath.c_str(),
            assets.solid.selectedPath.c_str(),
            &decodedPayload,
            &stats) ||
        !decodedPayload.IsReady() ||
        decodedPayload.ByteCount() != file->uncompressedSize) {
        return std::nullopt;
    }

    if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
        const auto &surfaceGraph = archive.ArchiveGraph().SurfaceGraph();
        std::fprintf(stderr, "vehicle visual definitions=%u\n",
                     surfaceGraph.VisualProviderDefinitionCount());
        std::size_t printed = 0u;
        surfaceGraph.ForEachVisualProviderDefinition(
                [&](const CGameCtnReplayStaticSolidArchiveVisualGeometryDefinition
                            &definition) {
                    if (printed < 12u) {
                        const auto vertices = definition.VertexRecords();
                        const auto indices = definition.Indices();
                        std::fprintf(
                                stderr,
                                "vehicle geometry[%zu] flags=0x%08x vertices=%u "
                                "vertex_records=%d/%u/%u texcoords=%zu "
                                "indices=%u/%d/%u\n",
                                printed,
                                definition.SerializedFlags(),
                                definition.VertexCount(),
                                vertices.HasRecords(), vertices.RecordCount(),
                                vertices.RecordStride(),
                                definition.TexCoordStreams().size(),
                                definition.IndexCount(), indices.HasRecords(),
                                indices.RecordStride());
                    }
                    ++printed;
                    return 1;
                });
        std::fprintf(stderr, "vehicle tree source links=%u\n",
                     archive.ArchiveGraph().TreeGraph().TreeSourceLinkCount());
        printed = 0u;
        archive.ArchiveGraph().TreeGraph().ForEachTreeSourceLink(
                [&](const CGameCtnReplayStaticSolidArchiveTreeSourceLink &link) {
                    if (printed < 20u && link.HasVisual()) {
                        u32 visualClass = 0u;
                        u32 shaderClass = 0u;
                        u32 materialClass = 0u;
                        archive.ArchiveGraph().FindNodeClassId(
                                link.Visual(), &visualClass);
                        archive.ArchiveGraph().FindNodeClassId(
                                link.Shader(), &shaderClass);
                        archive.ArchiveGraph().FindNodeClassId(
                                link.Material(), &materialClass);
                        std::fprintf(stderr,
                                     "vehicle tree link[%zu] visual=%u/0x%08x "
                                     "shader=%d/0x%08x material=%d/0x%08x "
                                     "chunk=0x%08x\n",
                                     printed,
                                     link.Visual().ArchiveIndex(), visualClass,
                                     link.HasShaderNode(), shaderClass,
                                     link.HasMaterialNode(), materialClass,
                                     link.ChunkId());
                        ++printed;
                    }
                    return 1;
                });
    }

    StaticSolidArchiveAssembler assembler;
    if (!assembler.Assemble(archive.ArchiveGraph(), archive)) {
        return std::nullopt;
    }
    CPlugTree *collisionRoot =
            assembler.CollisionRoot(StaticSolidArchiveId::FromIndex(0u));
    CPlugTree *modelRoot = assembler.ModelRoot(
            StaticSolidArchiveId::FromIndex(0u), std::nullopt);
    if (collisionRoot == nullptr || modelRoot == nullptr) {
        return std::nullopt;
    }
    if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
        std::size_t collisionTrees = 0u;
        std::size_t collisionVisuals = 0u;
        std::size_t modelTrees = 0u;
        std::size_t modelVisuals = 0u;
        CountVehicleTree(collisionRoot, &collisionTrees, &collisionVisuals);
        CountVehicleTree(modelRoot, &modelTrees, &modelVisuals);
        std::fprintf(stderr,
                     "vehicle trees collision=%zu/%zu model=%zu/%zu same=%d\n",
                     collisionVisuals, collisionTrees,
                     modelVisuals, modelTrees,
                     collisionRoot == modelRoot);
        std::size_t printed = 0u;
        DiagnoseVehicleTree(modelRoot, &printed);
    }

    ReplayVehicleSolidDefinition definitions;
    {
        std::unique_ptr<CPlugTree> visual(
                modelRoot->InternalCreateSolidModelInstance());
        if (!visual) {
            return std::nullopt;
        }
        if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
            std::size_t trees = 0u;
            std::size_t visuals = 0u;
            CountVehicleTree(visual.get(), &trees, &visuals);
            std::fprintf(stderr, "vehicle visual instance trees=%zu/%zu\n",
                         visuals, trees);
        }
        CMwNodRef<CPlugSolid> solid = MakeMwNod<CPlugSolid>();
        solid->SetOwnedTree(std::move(visual), 0);
        definitions.visualPrototype = StaticSolidPrototype(solid.Get());
    }
    if (!ExtractWheelDefinitions(archive, collisionRoot, definitions)) {
        return std::nullopt;
    }
    return std::optional<ReplayVehicleSolidDefinition>(
            std::move(definitions));
}

std::optional<StaticSolidPrototype>
DefaultVehicleSolidArchive::LoadVisualFromBytes(
        const unsigned char *bytes,
        std::size_t byteCount,
        const char *sourceName,
        MaterialAssetRepository *materialAssets) {
    if (bytes == nullptr || byteCount == 0u || byteCount > UINT32_MAX ||
        sourceName == nullptr || sourceName[0] == '\0') {
        return std::nullopt;
    }
    u32 classId = 0u;
    u32 bodyOffset = 0u;
    if (!GbxBodyOffsetReader::TryParse(
                bytes, static_cast<u32>(byteCount), &classId, &bodyOffset) ||
        classId != TMNF_CLASS_CPlugSolid) {
        if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
            std::fprintf(stderr,
                         "custom vehicle visual header failed class=0x%08x "
                         "bytes=%zu\n", classId, byteCount);
        }
        return std::nullopt;
    }
    StaticSolidArchiveLoadSession archive;
    if (materialAssets != nullptr) {
        archive.InstallMaterialAssets(*materialAssets);
    }
    CGameCtnReplayStaticSolidArchiveDecodeStats stats;
    if (!archive.DecodePlainFilePayload(
                bytes, static_cast<u32>(byteCount), classId, sourceName,
                &stats)) {
        if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
            std::fprintf(stderr, "custom vehicle visual payload failed\n");
        }
        return std::nullopt;
    }
    StaticSolidArchiveAssembler assembler;
    if (!assembler.Assemble(archive.ArchiveGraph(), archive)) {
        if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
            std::fprintf(stderr, "custom vehicle visual assembly failed\n");
        }
        return std::nullopt;
    }
    CPlugTree *modelRoot = assembler.ModelRoot(
            StaticSolidArchiveId::FromIndex(0u), std::nullopt);
    if (modelRoot == nullptr) {
        if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
            std::fprintf(stderr, "custom vehicle visual root failed\n");
        }
        return std::nullopt;
    }
    std::unique_ptr<CPlugTree> visual(
            modelRoot->InternalCreateSolidModelInstance());
    if (!visual) {
        return std::nullopt;
    }
    CMwNodRef<CPlugSolid> solid = MakeMwNod<CPlugSolid>();
    solid->SetOwnedTree(std::move(visual), 0);
    return StaticSolidPrototype(solid.Get());
}

std::optional<StaticSolidPrototype>
DefaultVehicleSolidArchive::ApplyVisualOverride(
        const StaticSolidPrototype &vehicleVisual,
        const StaticSolidPrototype &skinVisual) {
    CPlugSolid *vehicleSolid = vehicleVisual.SourceSolid();
    CPlugSolid *skinSolid = skinVisual.SourceSolid();
    CPlugTree *vehicleRoot = vehicleSolid != nullptr
            ? vehicleSolid->CollisionTree() : nullptr;
    CPlugTree *skinRoot = skinSolid != nullptr
            ? skinSolid->CollisionTree() : nullptr;
    if (vehicleRoot == nullptr || skinRoot == nullptr) {
        return std::nullopt;
    }

    VehicleSkinMaterials materials;
    CollectVehicleSkinMaterials(vehicleRoot, nullptr, &materials);
    if (materials.skin == nullptr || materials.details == nullptr ||
        materials.glass == nullptr) {
        if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
            std::fprintf(stderr,
                         "custom vehicle stock material binding failed "
                         "skin=%d details=%d glass=%d projector=%d\n",
                         materials.skin != nullptr,
                         materials.details != nullptr,
                         materials.glass != nullptr,
                         materials.projector != nullptr);
        }
        return std::nullopt;
    }

    std::unique_ptr<CPlugTree> quality =
            BuildVehicleSkinQualityTree(*skinRoot, materials);
    if (!quality || quality->GetChildCount() == 0u) {
        return std::nullopt;
    }
    auto root = std::make_unique<CPlugTree>();
    root->SetPlugId(skinRoot->PlugId());
    root->SetUseLocation(1);
    GmIso4 identity;
    identity.SetIdentity();
    root->SetLocation(identity);
    root->AddOwnedChild(std::move(quality));

    CMwNodRef<CPlugSolid> output = MakeMwNod<CPlugSolid>();
    output->SetOwnedTree(std::move(root), 0);
    return StaticSolidPrototype(output.Get());
}
