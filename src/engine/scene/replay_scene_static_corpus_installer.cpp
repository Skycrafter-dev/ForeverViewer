#include "engine/scene/replay_static_scene_corpuses.h"
#include <cstdio>
#include <cstdlib>
#include <utility>

#include "engine/scene/replay_scene_composite_asset.h"
#include "engine/scene/replay_scene_placements.h"
#include "engine/game/game_ctn_block.h"
namespace {

void DiagnoseIncomplete(const ReplaySceneBlockPlacement &placement,
                        const char *component) {
    if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") == nullptr) {
        return;
    }
    const auto &provenance = placement.Provenance();
    std::fprintf(stderr,
                 "static scene placement incomplete block=%s collection=%s "
                 "variant=%u component=%s ordinal=%llu\n",
                 provenance.blockName.c_str(),
                 provenance.collection.c_str(),
                 provenance.variant.value_or(0u), component,
                 static_cast<unsigned long long>(placement.InstallationOrdinal()));
}

StaticSceneProvenance BlockProvenance(
        const ReplaySceneBlockPlacement &placement,
        u32 componentIndex = 0u) {
    StaticSceneProvenance provenance = placement.Provenance();
    provenance.componentIndex = componentIndex;
    return provenance;
}

StaticScenePurpose BlockPurpose(
        const ReplaySceneBlockPlacement &placement,
        StaticScenePurpose defaultPurpose) {
    return placement.IsTerrain()
            ? StaticScenePurpose::Terrain
            : defaultPurpose;
}

bool AddCompositeModel(
        ReplaySceneCompositeAsset &composite,
        const GmIso4 &worldIso,
        StaticScenePurpose purpose,
        StaticSceneProvenance provenance,
        const CHmsItem::Properties &properties,
        StaticSceneLifetime lifetime,
        StaticSceneModelCollection &models,
        bool separateRenderCorpuses = false) {
    if (composite.Empty()) {
        return true;
    }
    StaticSolidPrototype prototype = composite.TakePrototype();
    if (!prototype.IsValid()) {
        return false;
    }
    StaticSceneModel model(std::move(prototype), worldIso, purpose);
    model.SetProvenance(std::move(provenance));
    model.SetItemProperties(properties);
    model.SetLifetime(lifetime);
    model.SetRenderCorpusesUseChildSolids(separateRenderCorpuses);
    return models.Add(std::move(model));
}

bool AddHelperModel(
        const ReplaySceneBlockPlacement &placement,
        const ReplaySceneInstallation &installation,
        StaticSceneModelCollection &models,
        bool &complete) {
    const std::vector<ReplaySceneAssetPlacement> helperAssets =
            placement.HelperAssetPlacements();
    if (helperAssets.empty()) {
        return true;
    }

    ReplaySceneCompositeAsset composite =
            ReplaySceneCompositeAsset::ForHelpers(helperAssets);
    if (!composite.IsComplete()) {
        complete = false;
        DiagnoseIncomplete(placement, "helper");
    }
    return AddCompositeModel(composite,
                             placement.WorldIso(),
                             StaticScenePurpose::Helper,
                             BlockProvenance(placement),
                             placement.HelperProperties(),
                             installation.Lifetime(placement.HelperMobil()),
                             models);
}

bool AddClipModel(
        const ReplaySceneBlockPlacement &placement,
        const ReplaySceneInstallation &installation,
        StaticSceneModelCollection &models) {
    ReplaySceneCompositeAsset primary = ReplaySceneCompositeAsset::ForClip(
            placement.ClipAssetPlacements());
    if (!AddCompositeModel(primary,
                           placement.WorldIso(),
                           StaticScenePurpose::Clip,
                           BlockProvenance(placement, 0u),
                           placement.ClipProperties(),
                           installation.Lifetime(placement.MainMobil()),
                           models, placement.ClipUsesSeparateMobils())) {
        return false;
    }

    ReplaySceneCompositeAsset helper = ReplaySceneCompositeAsset::ForClip(
            placement.ClipHelperAssetPlacements());
    return AddCompositeModel(helper,
                             placement.WorldIso(),
                             StaticScenePurpose::Clip,
                             BlockProvenance(placement, 1u),
                             placement.ClipHelperProperties(),
                             installation.Lifetime(placement.HelperMobil()),
                             models);
}

bool AddCheckpointTriggerModel(
        const ReplaySceneBlockPlacement &placement,
        const ReplaySceneInstallation &installation,
        StaticSceneModelCollection &models,
        bool &complete) {
    const std::optional<ReplaySceneAssetPlacement> triggerAsset =
            placement.CheckpointTriggerAssetPlacement();
    if (!triggerAsset.has_value()) {
        return true;
    }

    const StaticSolidPrototype prototype = triggerAsset->Prototype();
    const std::optional<GmIso4> worldIso =
            placement.CheckpointTriggerWorldIso();
    if (!prototype.IsValid() || !worldIso.has_value()) {
        complete = false;
        DiagnoseIncomplete(placement, "checkpoint-trigger");
        return true;
    }

    StaticSceneModel model(prototype,
                           *worldIso,
                           StaticScenePurpose::CheckpointTrigger);
    model.SetProvenance(BlockProvenance(placement));
    model.SetItemProperties(placement.CheckpointTriggerProperties());
    model.SetLifetime(installation.Lifetime(placement.TriggerMobil()));
    model.SetCheckpoint(placement.CheckpointIdentity(),
                        placement.BlockSpawnIso());
    return models.Add(std::move(model));
}

// The main mobil's linked children (a windmill's blades): drawn at their
// link's place, no collision.
bool AddLinkedMobilModels(
        const ReplaySceneBlockPlacement &placement,
        const ReplaySceneInstallation &installation,
        StaticSceneModelCollection &models,
        bool &complete) {
    u32 componentIndex = 0x100u;
    for (const auto &[asset, worldIso] : placement.LinkedRenderAssetPlacements()) {
        const StaticSolidPrototype prototype = asset.Prototype();
        if (!prototype.IsValid()) {
            complete = false;
            DiagnoseIncomplete(placement, "linked-mobil");
            continue;
        }
        StaticSceneModel model(prototype, worldIso, BlockPurpose(placement, StaticScenePurpose::SubMobil));
        model.SetProvenance(BlockProvenance(placement, componentIndex++));
        model.SetLifetime(installation.Lifetime(placement.MainMobil()));
        if (asset.ItemProperties()) model.SetItemProperties(*asset.ItemProperties());
        if (!models.AddRenderOnlyModel(std::move(model))) return false;
    }
    return true;
}

bool AddSubMobilModels(
        const ReplaySceneBlockPlacement &placement,
        const ReplaySceneInstallation &installation,
        StaticSceneModelCollection &models,
        bool &complete) {
    u32 componentIndex = 0u;
    for (const ReplaySceneAssetPlacement &asset :
         placement.SubMobilAssetPlacements()) {
        const StaticSolidPrototype prototype = asset.Prototype();
        if (!prototype.IsValid()) {
            complete = false;
            DiagnoseIncomplete(placement, "sub-mobil");
            continue;
        }
        StaticSceneModel model(
                prototype,
                placement.WorldIso(),
                BlockPurpose(placement, StaticScenePurpose::SubMobil));
        model.SetProvenance(
                BlockProvenance(placement, componentIndex++));
        model.SetLifetime(installation.Lifetime(asset.SourceMobil()));
        if (asset.ItemProperties()) {
            model.SetItemProperties(*asset.ItemProperties());
        }
        if (!models.Add(std::move(model))) {
            return false;
        }
    }
    return true;
}

// The block's mobils' leaf emitters, placed with the block.
bool AddLeafEmitters(const ReplaySceneBlockPlacement &placement, StaticSceneModelCollection &models) {
    const auto add = [&](const CSceneMobil *mobil) {
        if (mobil == nullptr) return true;
        for (const SceneLeafEmitter &emitter : mobil->LeafEmitters()) {
            if (!emitter.model) continue;
            GmVec3 position{emitter.offset[0], emitter.offset[1], emitter.offset[2]};
            position.Mult(placement.WorldIso());
            if (!models.AddLeafEmitter({{position.x, position.y, position.z}, emitter.radii, emitter.model}))
                return false;
        }
        return true;
    };
    if (!add(placement.MainMobil())) return false;
    for (const ReplaySceneAssetPlacement &asset : placement.SubMobilAssetPlacements())
        if (!add(asset.SourceMobil())) return false;
    return true;
}

bool AddBlockPlacement(
        const ReplaySceneBlockPlacement &placement,
        const ReplaySceneInstallation &installation,
        StaticSceneModelCollection &models,
        bool &complete) {
    if (placement.IsSuppressed()) {
        return true;
    }
    if (!AddLeafEmitters(placement, models)) return false;
    if (placement.IsClip()) {
        return AddClipModel(placement, installation, models);
    }

    const std::optional<ReplaySceneAssetPlacement> mainAsset =
            placement.MainAssetPlacement();
    const std::optional<ReplaySceneAssetPlacement> dedicatedCollisionAsset =
            placement.DedicatedCollisionAssetPlacement();
    if (mainAsset.has_value() || dedicatedCollisionAsset.has_value()) {
        const bool isDedicatedCollision =
                dedicatedCollisionAsset.has_value();
        const ReplaySceneAssetPlacement &selectedAsset =
                isDedicatedCollision ? *dedicatedCollisionAsset : *mainAsset;
        const StaticSolidPrototype prototype = selectedAsset.Prototype();
        if (!prototype.IsValid()) {
            if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
                std::fprintf(
                        stderr,
                        "static scene invalid prototype block=%s variant=%u "
                        "asset=%d solid=%p tree=%p\n",
                        placement.Provenance().blockName.c_str(),
                        static_cast<unsigned>(selectedAsset.MaterialVariant()),
                        selectedAsset.Asset() != nullptr ? 1 : 0,
                        static_cast<void *>(prototype.SourceSolid()),
                        prototype.SourceSolid() != nullptr
                                ? static_cast<void *>(
                                          prototype.SourceSolid()->CollisionTree())
                                : nullptr);
            }
            complete = false;
            DiagnoseIncomplete(
                    placement,
                    isDedicatedCollision ? "dedicated-collision" : "main");
        } else {
            StaticSceneModel model(
                    prototype,
                    placement.WorldIso(),
                    isDedicatedCollision
                            ? StaticScenePurpose::DedicatedInitialCollision
                            : BlockPurpose(
                                      placement,
                                      StaticScenePurpose::PlacedBlock));
            model.SetProvenance(BlockProvenance(placement));
            model.SetLifetime(installation.Lifetime(placement.MainMobil()));
            if (mainAsset && mainAsset->ItemProperties()) {
                if (isDedicatedCollision) {
                    // Pure emitter-leaves motion keeps the owner transform
                    // static. Render the main mobil while retaining this
                    // model's dedicated initial-collision role for physics.
                    model.SetRenderRepresentation(
                            BlockPurpose(
                                    placement,
                                    StaticScenePurpose::PlacedBlock),
                            *mainAsset->ItemProperties());
                } else {
                    model.SetItemProperties(*mainAsset->ItemProperties());
                }
            }
            if (isDedicatedCollision) {
                const std::optional<CHmsItem::Properties> properties =
                        placement.DedicatedCollisionProperties();
                if (!properties.has_value()) {
                    complete = false;
                    DiagnoseIncomplete(
                            placement, "dedicated-collision-properties");
                } else {
                    model.SetItemProperties(*properties);
                }
            }
            if ((!isDedicatedCollision || model.ItemProperties().has_value()) &&
                !models.Add(std::move(model))) {
                return false;
            }
        }
    }
    return AddCheckpointTriggerModel(placement, installation, models, complete) &&
           AddLinkedMobilModels(placement, installation, models, complete) &&
           AddSubMobilModels(placement, installation, models, complete) &&
           AddHelperModel(placement, installation, models, complete);
}

bool AddPylonPlacement(
        const ReplayScenePylonPlacement &placement,
        const ReplaySceneInstallation &installation,
        StaticSceneModelCollection &models,
        bool &complete) {
    const std::optional<ReplaySceneAssetPlacement> asset =
            placement.AssetPlacement();
    if (!asset.has_value() || !asset->Prototype().IsValid()) {
        complete = false;
        return true;
    }
    StaticSceneModel model(asset->Prototype(),
                           placement.WorldIso(),
                           StaticScenePurpose::Pylon);
    StaticSceneProvenance provenance;
    provenance.placementIdentity = placement.InstallationOrdinal();
    provenance.authored = false;
    model.SetProvenance(std::move(provenance));
    model.SetItemProperties(placement.ItemProperties());
    model.SetLifetime(installation.Lifetime(&placement.Mobil()));
    return models.Add(std::move(model));
}

}  // namespace

bool AppendBlockPlacementModels(
        const ReplaySceneBlockPlacements &placements,
        StaticSceneModelCollection &models) {
    bool complete = models.IsComplete();
    const ReplaySceneModelCounts counts = placements.ModelCounts();
    if (!models.Reserve(models.Models().size() +
                        counts.placedBlocks +
                        counts.blockSubMobils +
                        counts.clipAssemblies +
                        counts.helperAssemblies +
                        counts.checkpointTriggers +
                        counts.pylons +
                        placements.DedicatedCollisionPlacements().size())) {
        return false;
    }

    for (const ReplaySceneInstallation &installation :
         placements.InstallationStream()) {
        if (const ReplaySceneBlockPlacement *block =
                    installation.BlockPlacement()) {
            if (!AddBlockPlacement(*block, installation, models, complete)) {
                return false;
            }
        } else if (const ReplayScenePylonPlacement *pylon =
                           installation.PylonPlacement()) {
            if (!AddPylonPlacement(*pylon, installation, models, complete)) {
                return false;
            }
        }
        if (installation.HasRemovals()) {
            StaticSceneModelCollection original;
            if (const auto *block = installation.OriginalBlockPlacement()) {
                if (!AddBlockPlacement(*block, installation, original, complete)) {
                    return false;
                }
            } else if (const auto *pylon = installation.OriginalPylonPlacement()) {
                if (!AddPylonPlacement(*pylon, installation, original, complete)) {
                    return false;
                }
            }
            for (const auto &model : original.Models()) {
                if (model.Lifetime()->removed &&
                    !models.AddRetiredRenderModel(model)) {
                    return false;
                }
            }
        }
    }
    if (!complete) {
        models.MarkIncomplete();
    }
    return true;
}
