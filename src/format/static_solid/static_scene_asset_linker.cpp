#include "format/static_solid/static_scene_asset_linker.h"
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <algorithm>
#include <cctype>
#include <string>
#include <utility>
#include <vector>

#include "engine/game/game_ctn_block.h"
#include "engine/game/fixed_advertising.h"
#include "engine/rendering/plug_tree_pack_shader.h"
#include "engine/scene/static_scene_build_options.h"
#include "format/static_solid/static_scene_archive_loader.h"
#include "engine/scene/replay_scene_placements.h"
#include "engine/scene/replay_static_scene_corpuses.h"
#include "engine/scene/scene_mobil.h"
#include "engine/resources/static_solid_asset.h"
#include "format/static_solid/static_solid_archive_assembler.h"
#include "format/static_solid/static_solid_archive_reference.h"
#include <new>
namespace {

struct LinkedAsset {
    std::string archivePath;
    StaticSolidArchiveId payload =
            StaticSolidArchiveId::Invalid();
    std::shared_ptr<StaticSolidAsset> asset;
    bool includeSiblingShaders = false;
};

u32 CountTreeLights(const CPlugTree *tree) {
    if (tree == nullptr) {
        return 0u;
    }
    u32 count = tree->LightDefinition() != nullptr ? 1u : 0u;
    for (u32 childIndex = 0u; childIndex < tree->GetChildCount();
         ++childIndex) {
        count += CountTreeLights(tree->GetChild(childIndex));
    }
    return count;
}

void RootDecodedStaticTree(CPlugTree *tree) {
    if (tree == nullptr) {
        return;
    }
    tree->SetIsRooted(1);
    // Serialized roots can contain rooted parents with unrooted source children.
    const u32 childCount = static_cast<u32>(tree->GetChildCount());
    for (u32 childIndex = 0u; childIndex < childCount; childIndex++) {
        RootDecodedStaticTree(tree->GetChild(childIndex));
    }
}

template <typename Prepare>
CMwNodRef<CPlugSolid> BuildPrototypeSolid(
        CPlugTree *sourceRoot,
        const CGameCtnReplayStaticSolidArchiveSolidPhysicsDefinition *physical,
        u32 lightMapBlockCount,
        bool includeSiblingShaders,
        const StaticSceneBuildOptions &options,
        Prepare &&prepare) {
    if (sourceRoot == nullptr) {
        return {};
    }
    std::unique_ptr<CPlugTree> root(
            sourceRoot->InternalCreateSolidModelInstance());
    if (root == nullptr) {
        return {};
    }
    if (includeSiblingShaders) {
        ApplyNativePackBrotherShaders(
                root.get(), options.treeAlwaysHighQuality);
    }
    prepare(root.get());
    if (options.fixedAdvertising) {
        ApplyNativeFixedAdvertising(root.get(), *options.fixedAdvertising,
                options.advertisingOcclusionQueriesSupported, options.materialMoodIsNight);
    }
    CMwNodRef<CPlugSolid> solid = MakeMwNod<CPlugSolid>();
    if (physical != nullptr) {
        physical->ApplyToSolid(solid.Get());
    }
    solid->SetLightMapBlockCount(lightMapBlockCount);
    solid->SetOwnedTree(std::move(root), 0);
    return solid;
}

const LinkedAsset *FindAsset(const std::vector<LinkedAsset> &assets,
                             const std::string &archivePath,
                             bool includeSiblingShaders) {
    for (const LinkedAsset &entry : assets) {
        if (entry.archivePath == archivePath &&
            entry.includeSiblingShaders == includeSiblingShaders) {
            return &entry;
        }
    }
    return nullptr;
}

bool BuildAssets(
        StaticSolidArchiveLoadSession &payloads,
        StaticSolidArchiveAssembler &archive,
        std::vector<LinkedAsset> &assets,
        const CGameCtnReplayArchiveStaticModelCollection &archiveModels,
        const StaticSolidArchiveReferenceCatalog &references,
        const StaticSceneBuildOptions &options) {
    assets.clear();
    bool ok = true;
    payloads.ForEachPayload(
            [&](StaticSolidArchiveId payload,
                const StaticSolidArchivePayload &payloadAsset) {
        CPlugTree *sourceRoot = archive.CollisionRoot(payload);
        const auto *physical = archive.Physics(payload);
        const u32 lightMapBlockCount = archive.LightMapBlockCount(payload);
        // Decoded descendants are source geometry, not volatile model children.
        RootDecodedStaticTree(sourceRoot);

        for (bool includeSiblingShaders : {false, true}) {
            if (!references.HasSelectedDescriptorIdentity(
                        payloadAsset.SelectedDescriptorPath(),
                        includeSiblingShaders) &&
                !archiveModels.HasDescriptor(
                        payloadAsset.SelectedDescriptorPath(),
                        includeSiblingShaders)) {
                continue;
            }
            auto asset = std::make_shared<StaticSolidAsset>();
            CMwNodRef<CPlugSolid> base = BuildPrototypeSolid(
                    sourceRoot,
                    physical,
                    lightMapBlockCount,
                    includeSiblingShaders,
                    options,
                    [](CPlugTree *) {});
            if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
                std::fprintf(stderr,
                             "asset tree lights payload=%u path=%s decoded=%u "
                             "source=%u base=%u lightmapBlocks=%u class=0x%08x\n",
                             payload.Index(), payloadAsset.PlainPackPath(),
                             payloadAsset.IsDecoded() ? 1u : 0u,
                             CountTreeLights(sourceRoot),
                             CountTreeLights(base.Get() != nullptr
                                     ? base->CollisionTree() : nullptr),
                             lightMapBlockCount,
                             payloadAsset.DescriptorClassId());
            }
            CMwNodRef<CPlugSolid> blockMobil = BuildPrototypeSolid(
                    sourceRoot,
                    physical,
                    lightMapBlockCount,
                    includeSiblingShaders,
                    options,
                    [](CPlugTree *root) { root->SetModelInstance(true); });
            CMwNodRef<CPlugSolid> replacement = BuildPrototypeSolid(
                    sourceRoot,
                    physical,
                    lightMapBlockCount,
                    includeSiblingShaders,
                    options,
                    [&](CPlugTree *root) {
                        root->SetModelInstance(true);
                        archive.ApplyReplacementMaterials(root, payload);
                    });
            CMwNodRef<CPlugSolid> decorationSkin = BuildPrototypeSolid(
                    sourceRoot,
                    physical,
                    lightMapBlockCount,
                    includeSiblingShaders,
                    options,
                    [&](CPlugTree *root) {
                        root->SetModelInstance(true);
                        archive.ApplyDecorationSkinMaterials(root, payload);
                    });
            CMwNodRef<CPlugSolid> warp = BuildPrototypeSolid(
                    sourceRoot,
                    physical,
                    lightMapBlockCount,
                    includeSiblingShaders,
                    options,
                    [&](CPlugTree *root) {
                        archive.ApplyWarpDecoration(root);
                    });
            asset->SetPrototype(
                    StaticSolidMaterialVariant::Base, base.Get());
            asset->SetPrototype(
                    StaticSolidMaterialVariant::BlockMobil,
                    blockMobil.Get());
            asset->SetPrototype(
                    StaticSolidMaterialVariant::Replacement,
                    replacement.Get());
            asset->SetPrototype(
                    StaticSolidMaterialVariant::DecorationSkin,
                    decorationSkin.Get());
            asset->SetPrototype(
                    StaticSolidMaterialVariant::Warp, warp.Get());

            try {
                assets.push_back({payloadAsset.SelectedDescriptorPath(),
                                  payload,
                                  std::move(asset),
                                  includeSiblingShaders});
            } catch (const std::bad_alloc &) {
                ok = false;
                return 0;
            }
        }
        return 1;
    });
    return ok;
}

void BindMobil(CSceneMobil *mobil,
               const std::vector<LinkedAsset> &assets,
               const StaticSolidArchiveReferenceCatalog &references) {
    if (mobil == nullptr) {
        return;
    }
    if (mobil->StaticSolidAsset().IsSpecified()) {
        const LinkedAsset *entry = FindAsset(
                assets,
                references.SelectedDescriptorPath(
                        mobil->StaticSolidAsset()),
                references.IncludeSiblingShaders(
                        mobil->StaticSolidAsset()));
        if (entry != nullptr) {
            if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr &&
                !entry->asset->Prototype().IsValid()) {
                std::fprintf(stderr,
                             "binding unresolved static solid path=%s "
                             "model=%s\n",
                             entry->archivePath.c_str(),
                             references.ModelName(
                                     mobil->StaticSolidAsset()).c_str());
            }
            references.Bind(mobil->StaticSolidAsset(), entry->asset);
        }
    }
    for (const CMwNodRef<CSceneObjectLink> &link : mobil->Links()) {
        BindMobil(dynamic_cast<CSceneMobil *>(
                          link.Get() != nullptr ? link->Object() : nullptr),
                  assets,
                  references);
    }
}

void BindBlock(const CGameCtnBlock *block,
               const std::vector<LinkedAsset> &assets,
               const StaticSolidArchiveReferenceCatalog &references) {
    if (block == nullptr) {
        return;
    }
    BindMobil(block->MainMobil(), assets, references);
    BindMobil(block->TriggerMobil(), assets, references);
    BindMobil(block->HelperMobil(), assets, references);
    for (const CMwNodRef<CSceneMobil> &mobil : block->SubMobils()) {
        BindMobil(mobil.Get(), assets, references);
    }
    for (const CMwNodRef<CSceneMobil> &mobil : block->ClipSourceMobils()) {
        BindMobil(mobil.Get(), assets, references);
    }
    for (const CMwNodRef<CSceneMobil> &mobil :
         block->ClipHelperSourceMobils()) {
        BindMobil(mobil.Get(), assets, references);
    }
    CGameCtnBlockInfo *blockInfo = block->BlockInfoRef();
    if (blockInfo != nullptr) {
        BindMobil(blockInfo->FamilyHelperMobilSource(true), assets, references);
        BindMobil(blockInfo->FamilyHelperMobilSource(false), assets, references);
        BindMobil(blockInfo->CommonHelperMobilSource(), assets, references);
    }
}

bool BindArchiveModels(
        CGameCtnReplayArchiveStaticModelCollection &models,
        const std::vector<LinkedAsset> &assets,
        StaticSolidArchiveAssembler &archive,
        const StaticSceneBuildOptions &options) {
    return models.ForEachMutableRecord(
            [&](StaticSceneArchiveModelRecord &record) {
        CGameCtnReplayArchiveStaticModel &model = record.model;
        const LinkedAsset *entry = FindAsset(
                assets, record.source.selectedDescriptorPath,
                record.source.includeSiblingShaders);
        if (entry == nullptr) {
            model.BindPrototype({});
            return 1;
        }
        if (!record.source.treeNodeIndex.has_value()) {
            model.BindPrototype(entry->asset->Prototype(
                    record.source.IsWarp()
                            ? StaticSolidMaterialVariant::Warp
                            : StaticSolidMaterialVariant::Base));
            return 1;
        }

        CPlugTree *root = archive.ModelRoot(
                entry->payload, record.source.treeNodeIndex);
        const auto *physical = archive.Physics(entry->payload);
        const u32 lightMapBlockCount =
                archive.LightMapBlockCount(entry->payload);
        CMwNodRef<CPlugSolid> prototype =
                (BuildPrototypeSolid(
            (root),
            (physical),
            (lightMapBlockCount),
            (record.source.includeSiblingShaders),
            options,
            [](CPlugTree *) {}));
        model.BindPrototype(StaticSolidPrototype(prototype.Get()));
        return 1;
    });
}

bool AddArchiveSceneModels(
        const CGameCtnReplayArchiveStaticModelCollection &archiveModels,
        StaticSceneModelCollection &models) {
    bool ok = models.Reserve(archiveModels.Count());
    if (archiveModels.Fog().has_value()) {
        models.SetFog(*archiveModels.Fog());
    }
    if (archiveModels.Ambient().has_value()) {
        models.SetAmbient(*archiveModels.Ambient());
    }
    if (archiveModels.DirectionalLight().has_value()) {
        models.SetDirectionalLight(*archiveModels.DirectionalLight());
    }
    if (archiveModels.Water().has_value()) {
        models.SetWater(*archiveModels.Water());
    }
    archiveModels.ForEachRecord(
            [&](const StaticSceneArchiveModelRecord &record) {
        if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
            CPlugSolid *recordSolid = record.model.Prototype().SourceSolid();
            const u32 recordBlocks = recordSolid != nullptr
                    ? recordSolid->LightMapBlockCount() : 0u;
            const auto &item = record.model.ItemProperties();
            std::fprintf(stderr,
                         "archive scene model path=%s object=%s tree=%u "
                         "dependency=%u valid=%u blocks=%u "
                         "position=%g,%g,%g item=%u active=%u "
                         "collisionStatic=%u visionStatic=%u background=%u "
                         "shadow=%u fakeShadow=%u lensFlare=%u\n",
                         record.source.selectedDescriptorPath.c_str(),
                         record.source.sceneObjectId.c_str(),
                         record.source.treeNodeIndex.value_or(UINT32_MAX),
                         record.dependencyOnly ? 1u : 0u,
                         record.model.Prototype().IsValid() ? 1u : 0u,
                         recordBlocks,
                         record.model.WorldIso().translation.x,
                         record.model.WorldIso().translation.y,
                         record.model.WorldIso().translation.z,
                         item.has_value() ? 1u : 0u,
                         item.has_value() && item->active ? 1u : 0u,
                         item.has_value() && item->collisionStatic ? 1u : 0u,
                         item.has_value() && item->visionStatic ? 1u : 0u,
                         item.has_value() && item->background ? 1u : 0u,
                         item.has_value() && item->shadowTexCastedEnabled
                                 ? 1u : 0u,
                         item.has_value() && item->shadowFakeEnabled ? 1u : 0u,
                         item.has_value() && item->lightLensFlareEnabled
                                 ? 1u : 0u);
        }
        if (record.dependencyOnly) {
            return 1;
        }
        const CGameCtnReplayArchiveStaticModel &source = record.model;
        if (!source.Prototype().IsValid()) {
            models.MarkIncomplete();
            return 1;
        }
        std::string lowerPath = record.source.selectedDescriptorPath;
        std::transform(
                lowerPath.begin(), lowerPath.end(), lowerPath.begin(),
                [](unsigned char value) {
                    return static_cast<char>(std::tolower(value));
                });
        StaticScenePurpose purpose = StaticScenePurpose::Environment;
        if (!record.source.sceneObjectId.empty()) {
            purpose = StaticScenePurpose::Generated;
        }
        if (lowerPath.find("terrain") != std::string::npos ||
            lowerPath.find("ground") != std::string::npos ||
            lowerPath.find("land") != std::string::npos) {
            purpose = StaticScenePurpose::Terrain;
        } else if (lowerPath.find("decoration") != std::string::npos ||
                   lowerPath.find("sky") != std::string::npos) {
            purpose = StaticScenePurpose::Decoration;
        }
        StaticSceneModel model(source.Prototype(),
                               source.WorldIso(),
                               purpose);
        StaticSceneProvenance provenance;
        provenance.descriptorPath =
                record.source.selectedDescriptorPath;
        provenance.sceneObjectId = record.source.sceneObjectId;
        provenance.componentIndex =
                record.source.treeNodeIndex.value_or(0u);
        provenance.authored = false;
        model.SetProvenance(std::move(provenance));
        if (source.ItemProperties().has_value()) {
            model.SetItemProperties(*source.ItemProperties());
        }
        if (!models.Add(std::move(model))) {
            ok = false;
            return 0;
        }
        return 1;
    });
    return ok;
}

}  // namespace

bool LinkStaticSceneAssets(
        StaticSolidArchiveLoadSession &payloads,
        StaticSolidArchiveAssembler &archive,
        CGameCtnReplayArchiveStaticModelCollection &archiveModels,
        const ReplaySceneBlockPlacements &placements,
        const StaticSolidArchiveReferenceCatalog &references,
        const StaticSceneBuildOptions &options) {
    std::vector<LinkedAsset> assets;
    if (!BuildAssets(
                payloads, archive, assets, archiveModels, references,
                options)) {
        return false;
    }
    for (const ReplaySceneBlockPlacement &placement :
         placements.CollisionPlacements()) {
        BindBlock(&placement.Block(), assets, references);
    }
    for (const ReplayScenePylonPlacement &placement :
         placements.PylonPlacements()) {
        BindMobil(&placement.Mobil(), assets, references);
    }
    for (const auto &installation : placements.InstallationStream()) {
        if (!installation.HasRemovals()) continue;
        if (const auto *block = installation.OriginalBlockPlacement()) {
            for (CSceneMobil *mobil : block->AssetSourceMobils()) {
                BindMobil(mobil, assets, references);
            }
        } else if (const auto *pylon = installation.OriginalPylonPlacement()) {
            BindMobil(&pylon->Mobil(), assets, references);
        }
    }
    return BindArchiveModels(archiveModels, assets, archive, options);
}

bool BuildStaticSceneFromArchive(
        StaticSolidArchiveLoadSession &payloads,
        CGameCtnReplayArchiveStaticModelCollection &archiveModels,
        const ReplaySceneBlockPlacements &placements,
        StaticSceneModelCollection &models) {
    return BuildStaticSceneFromArchive(
            payloads, archiveModels, placements, models, {});
}

bool BuildStaticSceneFromArchive(
        StaticSolidArchiveLoadSession &payloads,
        CGameCtnReplayArchiveStaticModelCollection &archiveModels,
        const ReplaySceneBlockPlacements &placements,
        StaticSceneModelCollection &models,
        const StaticSceneBuildOptions &options) {
    StaticSolidArchiveAssembler archive;
    models.Clear();
    StaticSolidArchiveReferenceCatalog *references =
            payloads.SolidReferences();
    if (references == nullptr ||
        !archive.Assemble(payloads.ArchiveGraph(), payloads) ||
        !LinkStaticSceneAssets(
                payloads,
                archive,
                archiveModels,
                placements,
                *references,
                options) ||
        !AddArchiveSceneModels(archiveModels, models) ||
        !AppendBlockPlacementModels(placements, models)) {
        models.Clear();
        return false;
    }
    return true;
}
