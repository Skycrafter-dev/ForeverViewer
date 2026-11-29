#pragma once

#include <optional>
#include <string>
#include <vector>

#include "engine/physics/dynamics/hms_item.h"
#include "engine/resources/static_solid_asset.h"
#include "engine/scene/static_scene_ambient.h"
#include "engine/scene/static_scene_directional_light.h"
#include "engine/scene/static_scene_fog.h"
#include "engine/scene/static_scene_water.h"
class CGameCtnBlockInfo;
class CSceneMobil;
class InstalledPackAssetRepository;
class StaticSolidArchiveReferenceCatalog;
struct CGameCtnReplayStaticSolidDescriptorDependencyQueue;

enum class CatalogArchiveStaticModelUsage {
    SceneModel,
    DependencyOnly,
};

class CGameCtnReplayArchiveStaticModel {
public:
    const GmIso4 &WorldIso() const;
    const std::optional<CHmsItem::Properties> &ItemProperties() const;
    void BindPrototype(StaticSolidPrototype prototype);
    const StaticSolidPrototype &Prototype() const;

private:
    friend struct StaticSceneArchiveModelRecord;

    GmIso4 worldIso_{};
    std::optional<CHmsItem::Properties> itemProperties_;
    StaticSolidPrototype prototype_;
};

struct StaticSceneArchiveModelSource {
    std::string selectedDescriptorPath;
    std::string sceneObjectId;
    std::optional<u32> treeNodeIndex;
    bool includeSiblingShaders = false;

    bool IsWarp() const;
};

struct StaticSceneArchiveModelRecord {
    StaticSceneArchiveModelSource source;
    CGameCtnReplayArchiveStaticModel model;
    bool dependencyOnly = false;

    int ConfigureFromBlockInfoMobil(const char *blockName,
                                    CGameCtnBlockInfo *blockInfo,
                                    CSceneMobil *mobil,
                                    const StaticSolidArchiveReferenceCatalog
                                            &references);
    int ConfigureFromSceneObject(const float sceneIso[12],
                                 u32 treeNodeIndex,
                                 const char *sceneObjectId,
                                 const char *selectedDescriptorPath,
                                 const CHmsItem::Properties *itemProperties);
};

class CGameCtnReplayArchiveStaticModelCollection {
public:
    u32 Count() const;

    template<typename Visitor>
    int ForEachModel(Visitor visitor) const {
        for (const StaticSceneArchiveModelRecord &record : records) {
            if (!visitor(record.model)) {
                return 0;
            }
        }
        return 1;
    }

    template<typename Visitor>
    int ForEachRecord(Visitor visitor) const {
        for (const StaticSceneArchiveModelRecord &record : records) {
            if (!visitor(record)) {
                return 0;
            }
        }
        return 1;
    }

    template<typename Visitor>
    int ForEachMutableRecord(Visitor visitor) {
        for (StaticSceneArchiveModelRecord &record : records) {
            if (!visitor(record)) {
                return 0;
            }
        }
        return 1;
    }

    int AppendDecodedSceneObject(
            const StaticSceneArchiveModelRecord &record,
            const char *parentDescriptorPath,
            bool includeSiblingShaders);
    int AppendDecodedSceneObject(const StaticSceneArchiveModelRecord &record);
    int AppendIfDescriptorMissing(const StaticSceneArchiveModelRecord &record);
    int PublishDecodedSceneObjectsForParent(
            const char *parentDescriptorPath,
            bool includeSiblingShaders);
    bool HasDescriptor(const char *selectedDescriptorPath) const;
    bool HasDescriptor(const char *selectedDescriptorPath,
                       bool includeSiblingShaders) const;
    int ContributeStaticSolidDescriptorDependencies(
            CGameCtnReplayStaticSolidDescriptorDependencyQueue &queue) const;
    int ResizePrefix(u32 count);
    void SetFog(const StaticSceneFog &fog);
    void RestoreFog(const std::optional<StaticSceneFog> &fog);
    const std::optional<StaticSceneFog> &Fog() const;
    void SetAmbient(const StaticSceneAmbient &ambient);
    void RestoreAmbient(const std::optional<StaticSceneAmbient> &ambient);
    const std::optional<StaticSceneAmbient> &Ambient() const;
    void SetDirectionalLight(const StaticSceneDirectionalLight &light);
    void RestoreDirectionalLight(const std::optional<StaticSceneDirectionalLight> &light);
    const std::optional<StaticSceneDirectionalLight> &DirectionalLight() const;
    void SetWater(const StaticSceneWater &water);
    void RestoreWater(const std::optional<StaticSceneWater> &water);
    const std::optional<StaticSceneWater> &Water() const;
    void Free();

private:
    struct DecodedSceneObjectTemplate {
        StaticSceneArchiveModelRecord record;
        std::string parentDescriptorPath;
        u32 creationRecordCount = 0u;
        u32 publishedRecordIndex[2]{UINT32_MAX, UINT32_MAX};
    };

    int Append(const StaticSceneArchiveModelRecord &record);
    int PublishDecodedSceneObject(u32 templateIndex,
                                  bool includeSiblingShaders);

    std::vector<StaticSceneArchiveModelRecord> records;
    std::vector<DecodedSceneObjectTemplate> decodedSceneObjectTemplates;
    std::optional<StaticSceneFog> fog;
    std::optional<StaticSceneAmbient> ambient;
    std::optional<StaticSceneDirectionalLight> directionalLight;
    std::optional<StaticSceneWater> water;
};

bool LoadCatalogArchiveStaticModels(
        InstalledPackAssetRepository &assets,
        CGameCtnReplayArchiveStaticModelCollection &archiveModels,
        CatalogArchiveStaticModelUsage usage);
