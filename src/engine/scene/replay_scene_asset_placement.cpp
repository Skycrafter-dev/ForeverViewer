#include "engine/scene/replay_scene_placements.h"
#include <algorithm>
#include <array>
#include <utility>

#include "engine/game/game_ctn_block.h"
#include "engine/game/game_ctn_block_info.h"
#include "engine/scene/scene_mobil.h"
namespace {

std::optional<CHmsItem::Properties> PreparedShadowProperties(
        const std::optional<CHmsItem::Properties> &source,
        bool shadowEnabled) {
    CHmsItem::Properties properties = source.value_or(
            CHmsItem::Properties{});
    properties.shadowCasterGroupMask = 2u;
    properties.shadowTexCastedCount = shadowEnabled ? 1u : 0u;
    properties.shadowTexCastedEnabled = true;
    return properties;
}

StaticSolidAssetHandle Asset(CSceneMobil *mobil) {
    return mobil != nullptr
            ? mobil->StaticSolidAsset().Asset()
            : StaticSolidAssetHandle{};
}

StaticSolidAssetHandle DedicatedCollisionAsset(CSceneMobil *mobil) {
    return mobil != nullptr && mobil->DoesMotionChangeLocations() &&
                    mobil->ReplayCollisionUsesInitialTransform() &&
                    mobil->InitialItemProperties().has_value()
            ? mobil->StaticSolidAsset().Asset()
            : StaticSolidAssetHandle{};
}

std::optional<CHmsItem::Properties> MobilProperties(CSceneMobil *mobil) {
    if (mobil == nullptr) {
        return std::nullopt;
    }
    return mobil->InitialItemProperties().value_or(
            mobil->HmsItem()->GetProperties());
}

CHmsItem::Properties PreparedClipProperties(
        CSceneMobil *mobil,
        bool shadowEnabled) {
    CHmsItem::Properties properties = MobilProperties(mobil).value_or(
            CHmsItem::Properties{});
    properties.collisionGroup = CHmsItem::ECollisionGroup_Static;
    properties.visionStatic = true;
    return *PreparedShadowProperties(properties, shadowEnabled);
}

CSceneMobil *FamilyHelper(const CGameCtnBlock &block) {
    CGameCtnBlockInfo *blockInfo = block.BlockInfoRef();
    if (blockInfo == nullptr) {
        return nullptr;
    }
    return blockInfo->FamilyHelperMobilSource(block.UsesGroundMobilSize());
}

CSceneMobil *CommonHelper(const CGameCtnBlock &block) {
    CGameCtnBlockInfo *blockInfo = block.BlockInfoRef();
    return blockInfo != nullptr
            ? blockInfo->CommonHelperMobilSource()
            : nullptr;
}

StaticSolidMaterialVariant BlockMaterialVariant(
        const CGameCtnBlock &block) {
    if (block.UsesReplacementMaterialRemap()) {
        return StaticSolidMaterialVariant::Replacement;
    }
    if (block.UsesDecorationSkinMaterialRemap()) {
        return StaticSolidMaterialVariant::DecorationSkin;
    }
    return StaticSolidMaterialVariant::BlockMobil;
}

CGameCtnReplayCheckpointTrigger::RaceCheckpointIdentity
CheckpointIdentityForBlock(const CGameCtnBlock &block) {
    const CGameCtnBlockInfo *blockInfo = block.BlockInfoRef();
    if (blockInfo == nullptr) {
        return {};
    }
    const u32 blockId = block.BlockInstanceId()
            ? block.BlockInstanceId()->Value() + 1u
            : 0u;
    return CGameCtnReplayCheckpointTrigger::RaceCheckpointIdentity::
            FromRaceBlock(blockInfo->RaceRole(),
                          blockId,
                          blockInfo->RespawnUsesCurrentTransform());
}

std::optional<GmIso4> ClipSideTransform(u32 side, float squareSize) {
    if (side >= 4u) {
        return std::nullopt;
    }

    GmIso4 transform{};
    transform.translation.y = 0.0f;
    switch (side) {
    case 0u:
        transform.translation.x = 0.0f;
        transform.translation.z = 0.0f;
        transform.rotation.SetRotateQuarterY(0u);
        break;
    case 1u:
        transform.translation.x = squareSize;
        transform.translation.z = 0.0f;
        transform.rotation.SetRotateQuarterY(3u);
        break;
    case 2u:
        transform.translation.x = squareSize;
        transform.translation.z = squareSize;
        transform.rotation.SetRotateQuarterY(2u);
        break;
    case 3u:
        transform.translation.x = 0.0f;
        transform.translation.z = squareSize;
        transform.rotation.SetRotateQuarterY(1u);
        break;
    }
    return transform;
}

}  // namespace

ReplaySceneAssetPlacement::ReplaySceneAssetPlacement(
        StaticSolidAssetHandle asset,
        StaticSolidMaterialVariant materialVariant,
        std::optional<GmIso4> relativeTransform,
        std::optional<CHmsItem::Properties> itemProperties,
        const CSceneMobil *sourceMobil)
        : asset_(std::move(asset)),
          materialVariant_(materialVariant),
          relativeTransform_(std::move(relativeTransform)),
          itemProperties_(std::move(itemProperties)),
          sourceMobil_(sourceMobil) {}

const CSceneMobil *ReplaySceneAssetPlacement::SourceMobil() const {
    return sourceMobil_;
}

const StaticSolidAssetHandle &ReplaySceneAssetPlacement::Asset() const {
    return asset_;
}

StaticSolidMaterialVariant
ReplaySceneAssetPlacement::MaterialVariant() const {
    return materialVariant_;
}

const std::optional<GmIso4> &
ReplaySceneAssetPlacement::RelativeTransform() const {
    return relativeTransform_;
}

const std::optional<CHmsItem::Properties> &
ReplaySceneAssetPlacement::ItemProperties() const {
    return itemProperties_;
}

StaticSolidPrototype ReplaySceneAssetPlacement::Prototype() const {
    return asset_ != nullptr
            ? asset_->Prototype(materialVariant_)
            : StaticSolidPrototype{};
}

ReplaySceneBlockPlacement::ReplaySceneBlockPlacement(
        const CGameCtnBlock &block,
        const GmIso4 &worldIso,
        ReplaySceneInstallationOrdinal installationOrdinal,
        bool shadowEnabled)
        : block_(&block),
          worldIso_(worldIso),
          installationOrdinal_(installationOrdinal),
          mainMobil_(block.MainMobil()),
          helperMobil_(block.HelperMobil()),
          triggerMobil_(block.TriggerMobil()),
          subMobils_(block.SubMobils()),
          familyHelperMobilSource_(FamilyHelper(block)),
          commonHelperMobilSource_(CommonHelper(block)),
          clipSourceMobils_(block.ClipSourceMobils()),
          clipUsesSeparateMobils_(block.ClipUsesSeparateMobils()),
          clipHelperSourceMobils_(block.ClipHelperSourceMobils()),
          materialVariant_(BlockMaterialVariant(block)),
          suppressed_(block.IsSuppressed()),
          clip_(block.GetType() == EBlockType::Clip),
          startLine_(block.BlockInfoRef() != nullptr &&
                     ::IsStartLine(block.BlockInfoRef()->RaceRole())),
          collectionSquareSize_(block.CollectionSquareSize()),
          shadowEnabled_(shadowEnabled),
          checkpointIdentity_(CheckpointIdentityForBlock(block)),
          blockSpawnIso_(block.SpawnLocation(0u, 0u)) {
    const auto idName = [](const CMwId &id) {
        const char *name = id.GetString();
        return name != nullptr ? name : "";
    };
    provenance_.blockName = idName(block.Identifier().id);
    provenance_.collection = idName(block.Identifier().collection);
    if (block.Skin() != nullptr) {
        provenance_.blockSkinPath = block.Skin()->path;
        provenance_.blockSkinPackDescriptors = block.Skin()->packDescriptors;
        if (block.BlockInfoRef() != nullptr) {
            provenance_.blockSkinImageRemaps =
                    block.BlockInfoRef()->SkinImageRemaps();
            if (!block.Skin()->packDescriptors[1].name.empty())
                provenance_.blockSkinParentImageRemaps =
                        block.BlockInfoRef()->ParentSkinImageRemaps();
        }
    }
    provenance_.placementIdentity = installationOrdinal;
    if (block.BlockInstanceId().has_value()) {
        provenance_.blockInstanceId = block.BlockInstanceId()->Value();
    }
    provenance_.variant = block.VariantIndex();
    provenance_.authored =
            block.Origin() == CGameCtnBlock::PlacementOrigin::Authored;
    terrain_ = block.Origin() == CGameCtnBlock::PlacementOrigin::TerrainModifier ||
            block.Origin() == CGameCtnBlock::PlacementOrigin::
                                      AutomaticBaseTerrainModifier;
}

const StaticSceneProvenance &ReplaySceneBlockPlacement::Provenance() const {
    return provenance_;
}

bool ReplaySceneBlockPlacement::IsTerrain() const {
    return terrain_;
}

CSceneMobil *ReplaySceneBlockPlacement::MainMobil() const {
    return mainMobil_.Get();
}

CSceneMobil *ReplaySceneBlockPlacement::HelperMobil() const {
    return helperMobil_.Get();
}

CSceneMobil *ReplaySceneBlockPlacement::TriggerMobil() const {
    return triggerMobil_.Get();
}

std::uint32_t ReplaySceneBlockPlacement::MobilRegistrationOrder(
        const CSceneMobil *mobil) const {
    if (mobil == mainMobil_.Get()) return 0u;
    if (mobil == triggerMobil_.Get()) return 1u;
    for (std::uint32_t i = 0u; i < subMobils_.size(); ++i) {
        if (mobil == subMobils_[i].Get()) return i + 2u;
    }
    return static_cast<std::uint32_t>(subMobils_.size()) + 2u;
}

std::vector<CSceneMobil *> ReplaySceneBlockPlacement::AssetSourceMobils() const {
    std::vector<CSceneMobil *> sources{
            mainMobil_.Get(), helperMobil_.Get(), triggerMobil_.Get(),
            familyHelperMobilSource_.Get(), commonHelperMobilSource_.Get()};
    for (const auto &mobil : subMobils_) sources.push_back(mobil.Get());
    for (const auto &mobil : clipSourceMobils_) sources.push_back(mobil.Get());
    for (const auto &mobil : clipHelperSourceMobils_) sources.push_back(mobil.Get());
    return sources;
}

ReplayScenePylonPlacement::ReplayScenePylonPlacement(
        CSceneMobil &mobil,
        const GmIso4 &worldIso,
        ReplaySceneInstallationOrdinal installationOrdinal,
        bool shadowEnabled)
        : mobil_(&mobil),
          worldIso_(worldIso),
          installationOrdinal_(installationOrdinal),
          shadowEnabled_(shadowEnabled) {}

CSceneMobil &ReplayScenePylonPlacement::Mobil() const {
    return *mobil_;
}

const GmIso4 &ReplayScenePylonPlacement::WorldIso() const {
    return worldIso_;
}

ReplaySceneInstallationOrdinal
ReplayScenePylonPlacement::InstallationOrdinal() const {
    return installationOrdinal_;
}

bool ReplayScenePylonPlacement::ContainsMobil(
        const CSceneMobil *mobil) const {
    return mobil != nullptr && mobil_.Get() == mobil;
}

std::optional<ReplaySceneAssetPlacement>
ReplayScenePylonPlacement::AssetPlacement() const {
    StaticSolidAssetHandle asset = Asset(mobil_.Get());
    if (asset == nullptr) {
        return std::nullopt;
    }
    return ReplaySceneAssetPlacement(
            std::move(asset), StaticSolidMaterialVariant::BlockMobil);
}

CHmsItem::Properties ReplayScenePylonPlacement::ItemProperties() const {
    return *PreparedShadowProperties(
            mobil_->InitialItemProperties(), shadowEnabled_);
}

const CGameCtnBlock &ReplaySceneBlockPlacement::Block() const {
    return *block_;
}

const GmIso4 &ReplaySceneBlockPlacement::WorldIso() const {
    return worldIso_;
}

ReplaySceneInstallationOrdinal
ReplaySceneBlockPlacement::InstallationOrdinal() const {
    return installationOrdinal_;
}

bool ReplaySceneBlockPlacement::ContainsMobilGeneration(
        const CSceneMobil *mobil) const {
    if (mobil == nullptr) {
        return false;
    }
    if (mainMobil_.Get() == mobil || helperMobil_.Get() == mobil ||
        triggerMobil_.Get() == mobil) {
        return true;
    }
    return std::any_of(
            subMobils_.begin(),
            subMobils_.end(),
            [mobil](const CMwNodRef<CSceneMobil> &candidate) {
                return candidate.Get() == mobil;
            });
}

bool ReplaySceneBlockPlacement::RemoveMobilFromGeneration(
        const CSceneMobil *mobil) {
    if (mobil == nullptr) {
        return false;
    }
    bool removed = false;
    if (mainMobil_.Get() == mobil) {
        mainMobil_ = nullptr;
        removed = true;
    }
    if (helperMobil_.Get() == mobil) {
        helperMobil_ = nullptr;
        familyHelperMobilSource_ = nullptr;
        commonHelperMobilSource_ = nullptr;
        removed = true;
    }
    if (triggerMobil_.Get() == mobil) {
        triggerMobil_ = nullptr;
        removed = true;
    }
    const auto oldSize = subMobils_.size();
    subMobils_.erase(
            std::remove_if(
                    subMobils_.begin(),
                    subMobils_.end(),
                    [mobil](const CMwNodRef<CSceneMobil> &candidate) {
                        return candidate.Get() == mobil;
                    }),
            subMobils_.end());
    return removed || subMobils_.size() != oldSize;
}

bool ReplaySceneBlockPlacement::HasSceneProducingMobils() const {
    if (mainMobil_ != nullptr || triggerMobil_ != nullptr) {
        return true;
    }
    return std::any_of(
            subMobils_.begin(),
            subMobils_.end(),
            [](const CMwNodRef<CSceneMobil> &mobil) {
                return mobil.Get() != nullptr;
            });
}

bool ReplaySceneBlockPlacement::HasPublicSceneRepresentation() const {
    const bool mainStatic = mainMobil_ != nullptr &&
            mainMobil_->StaticSolidAsset().IsSpecified();
    const bool helperStatic = helperMobil_ != nullptr &&
            ((familyHelperMobilSource_ != nullptr &&
              familyHelperMobilSource_->StaticSolidAsset().IsSpecified()) ||
             (commonHelperMobilSource_ != nullptr &&
              commonHelperMobilSource_->StaticSolidAsset().IsSpecified()));
    const bool clipStatic = std::any_of(
            clipSourceMobils_.begin(),
            clipSourceMobils_.end(),
            [](const CMwNodRef<CSceneMobil> &mobil) {
                return mobil != nullptr &&
                       mobil->StaticSolidAsset().IsSpecified();
            });
    const bool subMobilStatic = std::any_of(
            subMobils_.begin(),
            subMobils_.end(),
            [](const CMwNodRef<CSceneMobil> &mobil) {
                return mobil != nullptr &&
                       mobil->StaticSolidAsset().IsSpecified();
            });
    return mainStatic || subMobilStatic || helperStatic || clipStatic ||
           startLine_;
}

bool ReplaySceneBlockPlacement::HasDedicatedCollisionRepresentation() const {
    return mainMobil_ != nullptr && mainMobil_->DoesMotionChangeLocations() &&
           mainMobil_->ReplayCollisionUsesInitialTransform() &&
           mainMobil_->StaticSolidAsset().IsSpecified() &&
           mainMobil_->InitialItemProperties().has_value();
}

bool ReplaySceneBlockPlacement::IsSuppressed() const {
    return suppressed_;
}

bool ReplaySceneBlockPlacement::IsClip() const {
    return clip_;
}

bool ReplaySceneBlockPlacement::IsStartLine() const {
    return startLine_;
}

StaticSolidMaterialVariant ReplaySceneBlockPlacement::MaterialVariant() const {
    return materialVariant_;
}

std::optional<ReplaySceneAssetPlacement>
ReplaySceneBlockPlacement::MainAssetPlacement() const {
    CSceneMobil *mobil = mainMobil_.Get();
    StaticSolidAssetHandle asset = Asset(mobil);
    if (asset == nullptr) {
        return std::nullopt;
    }
    return ReplaySceneAssetPlacement(
            std::move(asset), MaterialVariant(), std::nullopt,
            PreparedShadowProperties(
                    mobil->InitialItemProperties(), shadowEnabled_));
}

std::vector<ReplaySceneAssetPlacement>
ReplaySceneBlockPlacement::SubMobilAssetPlacements() const {
    std::vector<ReplaySceneAssetPlacement> placements;
    placements.reserve(subMobils_.size());
    for (const CMwNodRef<CSceneMobil> &mobil : subMobils_) {
        StaticSolidAssetHandle asset = Asset(mobil.Get());
        if (asset != nullptr) {
            placements.emplace_back(
                    std::move(asset), MaterialVariant(), std::nullopt,
                    PreparedShadowProperties(
                            mobil->InitialItemProperties(), shadowEnabled_),
                    mobil.Get());
        }
    }
    return placements;
}

std::optional<ReplaySceneAssetPlacement>
ReplaySceneBlockPlacement::DedicatedCollisionAssetPlacement() const {
    CSceneMobil *mobil = mainMobil_.Get();
    StaticSolidAssetHandle asset = DedicatedCollisionAsset(mobil);
    if (asset == nullptr) {
        return std::nullopt;
    }
    return ReplaySceneAssetPlacement(
            std::move(asset), MaterialVariant(), std::nullopt,
            mobil->InitialItemProperties());
}

std::optional<CHmsItem::Properties>
ReplaySceneBlockPlacement::DedicatedCollisionProperties() const {
    CSceneMobil *mobil = mainMobil_.Get();
    if (mobil == nullptr || !mobil->DoesMotionChangeLocations() ||
        !mobil->ReplayCollisionUsesInitialTransform()) {
        return std::nullopt;
    }
    return mobil->InitialItemProperties();
}

std::vector<ReplaySceneAssetPlacement>
ReplaySceneBlockPlacement::HelperAssetPlacements() const {
    std::vector<ReplaySceneAssetPlacement> placements;
    if (helperMobil_ == nullptr) {
        return placements;
    }
    placements.reserve(2u);
    const StaticSolidMaterialVariant variant = materialVariant_ !=
                    StaticSolidMaterialVariant::BlockMobil
            ? materialVariant_
            : StaticSolidMaterialVariant::Base;
    for (CSceneMobil *source : std::array<CSceneMobil *, 2>{
                 familyHelperMobilSource_.Get(),
                 commonHelperMobilSource_.Get()}) {
        StaticSolidAssetHandle asset = Asset(source);
        if (asset != nullptr) {
            placements.emplace_back(
                    std::move(asset), variant, std::nullopt,
                    source->InitialItemProperties());
        }
    }
    return placements;
}

std::vector<ReplaySceneAssetPlacement>
ReplaySceneBlockPlacement::ClipAssetPlacements() const {
    std::vector<ReplaySceneAssetPlacement> placements;
    const auto &sources = clipSourceMobils_;
    placements.reserve(sources.size());
    const StaticSolidMaterialVariant variant = materialVariant_ !=
                    StaticSolidMaterialVariant::BlockMobil
            ? materialVariant_
            : StaticSolidMaterialVariant::Base;
    std::array<u32, 4> sideOrder{};
    std::size_t sideCount = 0u;
    for (u32 side = 0u; side < sources.size(); ++side) {
        if (sources[side] != nullptr) {
            sideOrder[sideCount++] = side;
        }
    }
    if (clipUsesSeparateMobils_ && sideCount > 2u) {
        // CreateMobilForClip takes the first mobil, then ReplaceByLastAt(0).
        // Its composite representation must retain that main/submobil order.
        std::rotate(sideOrder.begin() + 1u,
                    sideOrder.begin() + sideCount - 1u,
                    sideOrder.begin() + sideCount);
    }
    for (std::size_t index = 0u; index < sideCount; ++index) {
        const u32 side = sideOrder[index];
        StaticSolidAssetHandle asset = Asset(sources[side].Get());
        if (asset != nullptr) {
            CSceneMobil *source = sources[side].Get();
            placements.emplace_back(
                    std::move(asset),
                    variant,
                    ClipSideTransform(side, collectionSquareSize_),
                    source != nullptr
                            ? PreparedShadowProperties(
                                      source->InitialItemProperties(),
                                      shadowEnabled_)
                            : std::nullopt);
        }
    }
    return placements;
}

bool ReplaySceneBlockPlacement::ClipUsesSeparateMobils() const {
    return clipUsesSeparateMobils_;
}

std::vector<ReplaySceneAssetPlacement>
ReplaySceneBlockPlacement::ClipHelperAssetPlacements() const {
    std::vector<ReplaySceneAssetPlacement> placements;
    const auto &sources = clipHelperSourceMobils_;
    placements.reserve(sources.size());
    const StaticSolidMaterialVariant variant = materialVariant_ !=
                    StaticSolidMaterialVariant::BlockMobil
            ? materialVariant_
            : StaticSolidMaterialVariant::Base;
    for (u32 side = 0u; side < sources.size(); ++side) {
        CSceneMobil *source = sources[side].Get();
        StaticSolidAssetHandle asset = Asset(source);
        if (asset != nullptr) {
            placements.emplace_back(
                    std::move(asset),
                    variant,
                    ClipSideTransform(side, collectionSquareSize_),
                    source->InitialItemProperties());
        }
    }
    return placements;
}

CHmsItem::Properties ReplaySceneBlockPlacement::HelperProperties() const {
    // AddBlockMobilToScene (005ef291..005ef2c5) adds the separate helper
    // directly, without the main mobil's RecursivePrepareMobil call.
    return MobilProperties(helperMobil_.Get()).value_or(CHmsItem::Properties{});
}

CHmsItem::Properties ReplaySceneBlockPlacement::ClipProperties() const {
    return PreparedClipProperties(mainMobil_.Get(), shadowEnabled_);
}

CHmsItem::Properties ReplaySceneBlockPlacement::ClipHelperProperties() const {
    // CreateMobilForClip promotes only its primary mobils to the static
    // collision/vision groups. Its separate helper retains its own properties.
    return HelperProperties();
}

std::vector<std::pair<ReplaySceneAssetPlacement, GmIso4>>
ReplaySceneBlockPlacement::LinkedRenderAssetPlacements() const {
    std::vector<std::pair<ReplaySceneAssetPlacement, GmIso4>> placements;
    CSceneMobil *main = mainMobil_.Get();
    if (main == nullptr) return placements;
    for (const CMwNodRef<CSceneObjectLink> &link : main->Links()) {
        if (link == nullptr) continue;
        auto *child = dynamic_cast<CSceneMobil *>(link->Object());
        if (child == nullptr || child == triggerMobil_.Get()) continue;
        StaticSolidAssetHandle asset = Asset(child);
        if (asset == nullptr) continue;
        GmIso4 worldIso = link->RelativeLocation();
        worldIso.Mult(worldIso_);
        placements.emplace_back(ReplaySceneAssetPlacement(std::move(asset), MaterialVariant(), std::nullopt,
                                                          MobilProperties(child)),
                                worldIso);
    }
    return placements;
}

std::optional<ReplaySceneAssetPlacement>
ReplaySceneBlockPlacement::CheckpointTriggerAssetPlacement() const {
    CSceneMobil *trigger = triggerMobil_.Get();
    StaticSolidAssetHandle asset = Asset(trigger);
    if (trigger == nullptr || asset == nullptr ||
        !trigger->InitialItemProperties().has_value()) {
        return std::nullopt;
    }
    return ReplaySceneAssetPlacement(
            std::move(asset), MaterialVariant(), std::nullopt,
            trigger->InitialItemProperties());
}

CHmsItem::Properties
ReplaySceneBlockPlacement::CheckpointTriggerProperties() const {
    CSceneMobil *trigger = triggerMobil_.Get();
    return *PreparedShadowProperties(
            MobilProperties(trigger), shadowEnabled_);
}

CGameCtnReplayCheckpointTrigger::RaceCheckpointIdentity
ReplaySceneBlockPlacement::CheckpointIdentity() const {
    return checkpointIdentity_;
}

GmIso4 ReplaySceneBlockPlacement::BlockSpawnIso() const {
    return blockSpawnIso_;
}

std::optional<GmIso4>
ReplaySceneBlockPlacement::CheckpointTriggerWorldIso() const {
    CSceneMobil *main = mainMobil_.Get();
    CSceneMobil *trigger = triggerMobil_.Get();
    if (main == nullptr || trigger == nullptr) {
        return std::nullopt;
    }
    for (const CMwNodRef<CSceneObjectLink> &link : main->Links()) {
        if (link != nullptr && link->Object() == trigger) {
            GmIso4 worldIso = link->RelativeLocation();
            worldIso.Mult(worldIso_);
            return worldIso;
        }
    }
    return worldIso_;
}

ReplaySceneInstallation::ReplaySceneInstallation(
        ReplaySceneBlockPlacement placement,
        std::uint64_t added)
        : tag_(ReplaySceneInstallationTag::Block),
          installationOrdinal_(placement.InstallationOrdinal()),
          payload_(placement), original_(std::move(placement)), added_(added) {}

ReplaySceneInstallation::ReplaySceneInstallation(
        ReplayScenePylonPlacement placement,
        std::uint64_t added)
        : tag_(ReplaySceneInstallationTag::Pylon),
          installationOrdinal_(placement.InstallationOrdinal()),
          payload_(placement), original_(std::move(placement)), added_(added) {}

const ReplaySceneBlockPlacement *
ReplaySceneInstallation::OriginalBlockPlacement() const {
    return std::get_if<ReplaySceneBlockPlacement>(&original_);
}

const ReplayScenePylonPlacement *
ReplaySceneInstallation::OriginalPylonPlacement() const {
    return std::get_if<ReplayScenePylonPlacement>(&original_);
}

void ReplaySceneInstallation::RecordMobilRemoval(
        const CSceneMobil *mobil, std::uint64_t sequence) {
    const auto *block = OriginalBlockPlacement();
    const auto *pylon = OriginalPylonPlacement();
    if ((block != nullptr && block->ContainsMobilGeneration(mobil)) ||
        (pylon != nullptr && pylon->ContainsMobil(mobil))) {
        if (!Lifetime(mobil).removed) removals_.emplace_back(mobil, sequence);
    }
}

StaticSceneLifetime ReplaySceneInstallation::Lifetime(
        const CSceneMobil *mobil) const {
    StaticSceneLifetime result{added_, std::nullopt};
    if (const auto *block = OriginalBlockPlacement()) {
        result.componentOrder = block->MobilRegistrationOrder(mobil);
    }
    for (const auto &[removedMobil, sequence] : removals_) {
        if (removedMobil == mobil) result.removed = sequence;
    }
    return result;
}

bool ReplaySceneInstallation::HasRemovals() const {
    return !removals_.empty();
}

ReplaySceneInstallationTag ReplaySceneInstallation::Tag() const {
    return tag_;
}

ReplaySceneInstallationOrdinal
ReplaySceneInstallation::InstallationOrdinal() const {
    return installationOrdinal_;
}

bool ReplaySceneInstallation::IsActive() const {
    return !std::holds_alternative<std::monostate>(payload_);
}

bool ReplaySceneInstallation::ContainsMobil(
        const CSceneMobil *mobil) const {
    if (const auto *block = std::get_if<ReplaySceneBlockPlacement>(&payload_)) {
        return block->ContainsMobilGeneration(mobil);
    }
    if (const auto *pylon = std::get_if<ReplayScenePylonPlacement>(&payload_)) {
        return pylon->ContainsMobil(mobil);
    }
    return false;
}

bool ReplaySceneInstallation::RemoveMobil(const CSceneMobil *mobil) {
    if (auto *block = std::get_if<ReplaySceneBlockPlacement>(&payload_)) {
        if (!block->RemoveMobilFromGeneration(mobil)) {
            return false;
        }
        if (!block->HasSceneProducingMobils()) {
            payload_ = std::monostate{};
        }
        return true;
    }
    if (const auto *pylon =
            std::get_if<ReplayScenePylonPlacement>(&payload_)) {
        if (!pylon->ContainsMobil(mobil)) {
            return false;
        }
        payload_ = std::monostate{};
        return true;
    }
    return false;
}

const ReplaySceneBlockPlacement *
ReplaySceneInstallation::BlockPlacement() const {
    return std::get_if<ReplaySceneBlockPlacement>(&payload_);
}

const ReplayScenePylonPlacement *
ReplaySceneInstallation::PylonPlacement() const {
    return std::get_if<ReplayScenePylonPlacement>(&payload_);
}
