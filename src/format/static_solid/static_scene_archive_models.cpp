#include "format/static_solid/static_scene_archive_models.h"
#include <algorithm>
#include <utility>

#include "engine/resources/block_info_catalog.h"
#include "engine/game/game_ctn_block_info.h"
#include "format/pack/block_info_catalog/installed_pack_asset_repository.h"
#include "format/pack/block_info_catalog/installed_pack_asset_repository_internal.h"
#include "format/pack/installed/plug_file_pack.h"
#include "format/pack/installed/scene_descriptor_folder_paths.h"
#include "format/static_solid/static_solid_archive_reference.h"
#include "format/static_solid/static_solid_descriptor_dependency_queue.h"
#include "format/archive/gm_wire_conversion.h"
#include <new>
const GmIso4 &CGameCtnReplayArchiveStaticModel::WorldIso() const {
    return worldIso_;
}

const std::optional<CHmsItem::Properties> &
CGameCtnReplayArchiveStaticModel::ItemProperties() const {
    return itemProperties_;
}

void CGameCtnReplayArchiveStaticModel::BindPrototype(
        StaticSolidPrototype prototype) {
    prototype_ = std::move(prototype);
}

const StaticSolidPrototype &
CGameCtnReplayArchiveStaticModel::Prototype() const {
    return prototype_;
}

bool StaticSceneArchiveModelSource::IsWarp() const {
    return sceneObjectId == "Warp";
}

int StaticSceneArchiveModelRecord::ConfigureFromBlockInfoMobil(
        const char *blockName,
        CGameCtnBlockInfo *blockInfo,
        CSceneMobil *mobil,
        const StaticSolidArchiveReferenceCatalog &references) {
    if (blockInfo == nullptr || mobil == nullptr ||
        !mobil->StaticSolidAsset().IsSpecified()) {
        return 0;
    }
    source.selectedDescriptorPath =
            references.SelectedDescriptorPath(
                    mobil->StaticSolidAsset());
    source.includeSiblingShaders = references.IncludeSiblingShaders(
            mobil->StaticSolidAsset());
    model.worldIso_.SetIdentity();
    model.itemProperties_ = mobil->InitialItemProperties();

    const std::string &modelName =
            references.ModelName(mobil->StaticSolidAsset());
    if (blockName != nullptr &&
        std::string(blockName) == "StadiumCircuitBase") {
        const std::optional<GmIso4> &groundSpawn =
                blockInfo->SpawnLocationForMobilFamily(true);
        if (modelName == "BaseGround.Solid.Gbx" &&
            groundSpawn.has_value()) {
            model.worldIso_.translation.y = groundSpawn->translation.y;
        }
    }
    return !source.selectedDescriptorPath.empty();
}

int StaticSceneArchiveModelRecord::ConfigureFromSceneObject(
        const float sceneIso[12],
        u32 treeNodeIndex,
        const char *sceneObjectId,
        const char *selectedDescriptorPath,
        const CHmsItem::Properties *itemProperties) {
    if (sceneIso == nullptr || selectedDescriptorPath == nullptr ||
        selectedDescriptorPath[0] == '\0') {
        return 0;
    }
    model.worldIso_ = GmWire::DecodeIso4(sceneIso);
    source.selectedDescriptorPath = selectedDescriptorPath;
    source.sceneObjectId = sceneObjectId != nullptr ? sceneObjectId : "";
    if (itemProperties != nullptr) {
        model.itemProperties_ = *itemProperties;
    } else {
        model.itemProperties_.reset();
    }
    if (treeNodeIndex != UINT32_MAX) {
        source.treeNodeIndex = treeNodeIndex;
    }
    return 1;
}

void CGameCtnReplayArchiveStaticModelCollection::Free() {
    records.clear();
    decodedSceneObjectTemplates.clear();
    fog.reset();
    ambient.reset();
    directionalLight.reset();
    water.reset();
}

void CGameCtnReplayArchiveStaticModelCollection::SetFog(
        const StaticSceneFog &value) {
    fog = value;
}

void CGameCtnReplayArchiveStaticModelCollection::RestoreFog(
        const std::optional<StaticSceneFog> &value) {
    fog = value;
}

const std::optional<StaticSceneFog> &
CGameCtnReplayArchiveStaticModelCollection::Fog() const {
    return fog;
}

void CGameCtnReplayArchiveStaticModelCollection::SetAmbient(
        const StaticSceneAmbient &value) {
    ambient = value;
}

void CGameCtnReplayArchiveStaticModelCollection::RestoreAmbient(
        const std::optional<StaticSceneAmbient> &value) {
    ambient = value;
}

const std::optional<StaticSceneAmbient> &
CGameCtnReplayArchiveStaticModelCollection::Ambient() const {
    return ambient;
}

void CGameCtnReplayArchiveStaticModelCollection::SetDirectionalLight(
        const StaticSceneDirectionalLight &value) {
    directionalLight = value;
}

void CGameCtnReplayArchiveStaticModelCollection::RestoreDirectionalLight(
        const std::optional<StaticSceneDirectionalLight> &value) {
    directionalLight = value;
}

const std::optional<StaticSceneDirectionalLight> &
CGameCtnReplayArchiveStaticModelCollection::DirectionalLight() const {
    return directionalLight;
}

void CGameCtnReplayArchiveStaticModelCollection::SetWater(const StaticSceneWater &value) {
    water = value;
}

void CGameCtnReplayArchiveStaticModelCollection::RestoreWater(const std::optional<StaticSceneWater> &value) {
    water = value;
}

const std::optional<StaticSceneWater> &CGameCtnReplayArchiveStaticModelCollection::Water() const {
    return water;
}

u32 CGameCtnReplayArchiveStaticModelCollection::Count() const {
    return records.size() <= UINT32_MAX
            ? static_cast<u32>(records.size())
            : UINT32_MAX;
}

int CGameCtnReplayArchiveStaticModelCollection::ResizePrefix(u32 count) {
    if (count > records.size()) {
        return 0;
    }
    records.resize(count);
    for (DecodedSceneObjectTemplate &decoded : decodedSceneObjectTemplates) {
        for (u32 include = 0u; include < 2u; ++include) {
            if (decoded.publishedRecordIndex[include] >= count) {
                decoded.publishedRecordIndex[include] = UINT32_MAX;
            }
        }
    }
    decodedSceneObjectTemplates.erase(
            std::remove_if(
                    decodedSceneObjectTemplates.begin(),
                    decodedSceneObjectTemplates.end(),
                    [count](const DecodedSceneObjectTemplate &decoded) {
                        return decoded.creationRecordCount >= count;
                    }),
            decodedSceneObjectTemplates.end());
    return 1;
}

int CGameCtnReplayArchiveStaticModelCollection::
ContributeStaticSolidDescriptorDependencies(
        CGameCtnReplayStaticSolidDescriptorDependencyQueue &queue) const {
    for (const StaticSceneArchiveModelRecord &record : records) {
        if (!queue.RequireDescriptor(
                    record.source.selectedDescriptorPath.c_str(),
                    record.source.includeSiblingShaders)) {
            return 0;
        }
    }
    return 1;
}

int CGameCtnReplayArchiveStaticModelCollection::Append(
        const StaticSceneArchiveModelRecord &record) {
    try {
        records.push_back(record);
        return 1;
    } catch (const std::bad_alloc &) {
        return 0;
    }
}

int CGameCtnReplayArchiveStaticModelCollection::AppendDecodedSceneObject(
        const StaticSceneArchiveModelRecord &record,
        const char *parentDescriptorPath,
        bool includeSiblingShaders) {
    DecodedSceneObjectTemplate decoded;
    decoded.record = record;
    if (parentDescriptorPath != nullptr) {
        decoded.parentDescriptorPath = parentDescriptorPath;
    }
    decoded.creationRecordCount = Count();
    const u32 templateIndex = static_cast<u32>(
            decodedSceneObjectTemplates.size());
    try {
        decodedSceneObjectTemplates.push_back(std::move(decoded));
    } catch (const std::bad_alloc &) {
        return 0;
    }
    return PublishDecodedSceneObject(templateIndex, includeSiblingShaders);
}

int CGameCtnReplayArchiveStaticModelCollection::AppendDecodedSceneObject(
        const StaticSceneArchiveModelRecord &record) {
    return AppendDecodedSceneObject(record, nullptr, false);
}

int CGameCtnReplayArchiveStaticModelCollection::PublishDecodedSceneObject(
        u32 templateIndex,
        bool includeSiblingShaders) {
    if (templateIndex >= decodedSceneObjectTemplates.size()) {
        return 0;
    }
    DecodedSceneObjectTemplate &decoded =
            decodedSceneObjectTemplates[templateIndex];
    u32 &publishedRecordIndex = decoded.publishedRecordIndex[
            includeSiblingShaders ? 1u : 0u];
    if (publishedRecordIndex != UINT32_MAX) {
        return 1;
    }
    publishedRecordIndex = Count();
    StaticSceneArchiveModelRecord inherited = decoded.record;
    inherited.source.includeSiblingShaders = includeSiblingShaders;
    if (!Append(inherited) ||
        !PublishDecodedSceneObjectsForParent(
                inherited.source.selectedDescriptorPath.c_str(),
                includeSiblingShaders)) {
        publishedRecordIndex = UINT32_MAX;
        return 0;
    }
    return 1;
}

int CGameCtnReplayArchiveStaticModelCollection::
PublishDecodedSceneObjectsForParent(
        const char *parentDescriptorPath,
        bool includeSiblingShaders) {
    if (parentDescriptorPath == nullptr) {
        return 1;
    }
    const u32 templateCount = static_cast<u32>(
            decodedSceneObjectTemplates.size());
    for (u32 index = 0u; index < templateCount; ++index) {
        if (decodedSceneObjectTemplates[index].parentDescriptorPath ==
                    parentDescriptorPath &&
            !PublishDecodedSceneObject(index, includeSiblingShaders)) {
            return 0;
        }
    }
    return 1;
}

int CGameCtnReplayArchiveStaticModelCollection::AppendIfDescriptorMissing(
        const StaticSceneArchiveModelRecord &record) {
    return !record.source.selectedDescriptorPath.empty() &&
           (HasDescriptor(record.source.selectedDescriptorPath.c_str(),
                          record.source.includeSiblingShaders) ||
            Append(record));
}

bool CGameCtnReplayArchiveStaticModelCollection::HasDescriptor(
        const char *selectedDescriptorPath) const {
    if (selectedDescriptorPath == nullptr ||
        selectedDescriptorPath[0] == '\0') {
        return false;
    }
    for (const StaticSceneArchiveModelRecord &record : records) {
        if (record.source.selectedDescriptorPath == selectedDescriptorPath) {
            return true;
        }
    }
    return false;
}

bool CGameCtnReplayArchiveStaticModelCollection::HasDescriptor(
        const char *selectedDescriptorPath,
        bool includeSiblingShaders) const {
    if (selectedDescriptorPath == nullptr ||
        selectedDescriptorPath[0] == '\0') {
        return false;
    }
    for (const StaticSceneArchiveModelRecord &record : records) {
        if (record.source.selectedDescriptorPath == selectedDescriptorPath &&
            record.source.includeSiblingShaders == includeSiblingShaders) {
            return true;
        }
    }
    return false;
}

bool LoadCatalogArchiveStaticModels(
        InstalledPackAssetRepository &assets,
        CGameCtnReplayArchiveStaticModelCollection &archiveModels,
        CatalogArchiveStaticModelUsage usage) {
    static constexpr const char *BlockName = "StadiumCircuitBase";
    static constexpr const char *CollectionName = "Stadium";

    archiveModels.Free();
    const CPlugFilePack *pack =
            InstalledPackAssetRepositoryAccess::Pack(assets);
    if (pack == nullptr) {
        return false;
    }
    if (pack->PackName() != CollectionName) {
        return true;
    }
    const BlockInfoCatalog *catalog = assets.Catalog();
    const BlockInfoCatalogEntry *entry = catalog != nullptr
            ? catalog->FindForIdentifierAndCollection(BlockName,
                                                      CollectionName)
            : nullptr;
    CGameCtnBlockInfo *blockInfo = entry != nullptr
            ? assets.ArchiveBlockInfo(entry->asset)
            : nullptr;
    if (blockInfo == nullptr) {
        return false;
    }
    const StaticSolidArchiveReferenceCatalog &references =
            InstalledPackAssetRepositoryAccess::StaticSolidReferences(assets);
    for (const CMwNodRef<CSceneMobil> &mobil : blockInfo->SourceMobils()) {
        if (mobil.Get() == nullptr ||
            !references.IsLoadable(
                    mobil->StaticSolidAsset()) ||
            !SceneDescriptorFolderPaths::IsMediaSolidPath(
                    references.PlainPackPath(
                            mobil->StaticSolidAsset()).c_str())) {
            continue;
        }
        StaticSceneArchiveModelRecord record;
        record.dependencyOnly =
                usage == CatalogArchiveStaticModelUsage::DependencyOnly;
        if (!record.ConfigureFromBlockInfoMobil(
                    BlockName, blockInfo, mobil.Get(), references) ||
            !archiveModels.AppendIfDescriptorMissing(record)) {
            archiveModels.Free();
            return false;
        }
    }
    return true;
}
