#ifndef TMNF_STATIC_SOLID_ARCHIVE_NODE_GRAPH_H
#define TMNF_STATIC_SOLID_ARCHIVE_NODE_GRAPH_H

#include "engine/core/engine_types.h"
#include "engine/scene/static_scene_directional_light.h"
#include "engine/scene/static_scene_water.h"
#include <array>
#include <optional>
#include <string>
#include <vector>

#include "format/archive/hms_item_archive_state.h"
#include "format/static_solid/static_scene_archive_loader.h"
#include "format/archive/archive_node_reference.h"
#include "format/static_solid/static_solid_external_node_paths.h"
#include "format/static_solid/static_solid_material_definition_resolver.h"
#include "format/static_solid/static_solid_archive_id.h"
struct CGameCtnReplayStaticSolidDescriptorDependencyQueue;
class StaticSolidArchiveLoadSession;
struct CPlugFilePack;
struct SceneDescriptorFolderPaths;

class CGameCtnReplayStaticSolidArchiveNodeGraph {
public:
    struct GxLightAmbientArchiveDefinition {
        float heightMin = 0.0f;
        float heightMax = 500.0f;
        std::array<float, 3> intensityRgb{1.0f, 1.0f, 1.0f};
    };

    struct CHmsLightArchiveDefinition {
        u32 kind = 0u;
        ArchiveNodeReference gxLight = ArchiveNodeReference::Invalid();
        ArchiveNodeReference projectorBitmap = ArchiveNodeReference::Invalid();
        ArchiveNodeReference cubeBitmap = ArchiveNodeReference::Invalid();
        ArchiveNodeReference gradientBitmap = ArchiveNodeReference::Invalid();
    };

    class SceneMobilInternalRefKey {
    public:
        static SceneMobilInternalRefKey FromSceneObjectRef(u32 archiveWord) {
            return SceneMobilInternalRefKey(archiveWord);
        }

        int IsStoredRef() const {
            return archiveWord !=
                           ArchiveNodeReference::
                                   InvalidIndex &&
                   archiveWord !=
                           ArchiveNodeReference::
                                   DeferredIndex;
        }

        u32 StorageIndex() const {
            return archiveWord;
        }

    private:
        explicit SceneMobilInternalRefKey(u32 archiveWord)
            : archiveWord(archiveWord) {}

        u32 archiveWord = ArchiveNodeReference::
                InvalidIndex;
    };

    class Node {
    public:
        int IsPresent() const;
        int IsExternal() const;
        int IsLoadable() const;
        u32 ClassId() const;
        u32 FolderIndex() const;
        const std::string &Name() const;
        int HasExternalName() const;
        int SetName(const std::string &name);
        void SetHmsItemState(const HmsItemArchiveWords &state);
        const std::optional<HmsItemArchiveWords> &HmsItemState() const;
        void SetGxLightAmbient(
                const GxLightAmbientArchiveDefinition &definition);
        const std::optional<GxLightAmbientArchiveDefinition> &
        GxLightAmbient() const;
        void SetGxLightDirectional(const StaticSceneDirectionalLight &definition);
        const std::optional<StaticSceneDirectionalLight> &GxLightDirectional() const;
        void SetCHmsLight(const CHmsLightArchiveDefinition &definition);
        const std::optional<CHmsLightArchiveDefinition> &CHmsLight() const;
        void SetZoneWater(const StaticSceneWater &water);
        const std::optional<StaticSceneWater> &ZoneWater() const;
        void SetSectorZone(ArchiveNodeReference zone);
        ArchiveNodeReference SectorZone() const;
        void RememberFirstSector(ArchiveNodeReference sector);
        ArchiveNodeReference FirstSector() const;
        void MarkInline(u32 classId);
        int MarkExternal(u32 loadable, u32 folderIndex, const std::string &name);
        void SetClassId(u32 classId);
        CGameCtnReplayStaticSolidExternalNodeRef ExternalNodeRef() const;

    private:
        u32 present = 0u;
        u32 classId = 0u;
        u32 external = 0u;
        u32 loadable = 0u;
        u32 folderIndex = 0xffffffffu;
        std::string name;
        std::optional<HmsItemArchiveWords> hmsItemState;
        std::optional<GxLightAmbientArchiveDefinition> gxLightAmbient;
        std::optional<StaticSceneDirectionalLight> gxLightDirectional;
        std::optional<CHmsLightArchiveDefinition> chmsLight;
        std::optional<StaticSceneWater> zoneWater;
        ArchiveNodeReference sectorZone = ArchiveNodeReference::Invalid();
        ArchiveNodeReference firstSector = ArchiveNodeReference::Invalid();
    };

    int EnsureNodeCapacity(u32 index);
    u32 NodeCount() const;
    int HasNode(ArchiveNodeReference nodeRef) const;
    const Node *FindNode(
            ArchiveNodeReference nodeRef) const;
    int SetNodeName(ArchiveNodeReference nodeRef,
                    const std::string &name);
    int RememberHmsItemState(ArchiveNodeReference nodeRef,
                             const HmsItemArchiveWords &state);
    const HmsItemArchiveWords *HmsItemStateForSceneMobil(
            ArchiveNodeReference nodeRef) const;
    int RememberGxLightAmbient(
            ArchiveNodeReference nodeRef,
            const GxLightAmbientArchiveDefinition &definition);
    int RememberGxLightIntensityRgb(
            ArchiveNodeReference nodeRef,
            const std::array<float, 3> &intensityRgb);
    int RememberCHmsLight(
            ArchiveNodeReference nodeRef,
            const CHmsLightArchiveDefinition &definition);
    int RememberZoneWater(ArchiveNodeReference nodeRef, const StaticSceneWater &water);
    int RememberSectorZone(ArchiveNodeReference sector, ArchiveNodeReference zone);
    int RememberFirstSector(ArchiveNodeReference scene, ArchiveNodeReference sector);
    const StaticSceneWater *WaterForScene(ArchiveNodeReference scene) const;
    const GxLightAmbientArchiveDefinition *GxLightAmbientForSceneLight(
            ArchiveNodeReference sceneLightNode,
            const CHmsLightArchiveDefinition **hmsLightOut = nullptr) const;
    int RememberGxLightDirectional(
            ArchiveNodeReference nodeRef,
            const StaticSceneDirectionalLight &definition);
    const StaticSceneDirectionalLight *GxLightDirectionalForSceneLight(
            ArchiveNodeReference sceneLightNode) const;
    const StaticSceneDirectionalLight *GxLightDirectionalForNode(
            ArchiveNodeReference nodeRef) const;

    void MarkInlineNode(ArchiveNodeReference nodeRef,
                        u32 classId);
    int MarkExternalNode(
            ArchiveNodeReference nodeRef,
            u32 loadable,
            u32 folderIndex,
            const std::string &name);
    void SetNodeClassId(
            ArchiveNodeReference nodeRef,
            u32 classId);

    CGameCtnReplayStaticSolidExternalNodeRef ExternalNodeRef(
            ArchiveNodeReference nodeRef) const;
    int CopyExternalNodeRefs(
            std::vector<CGameCtnReplayStaticSolidExternalNodeRef> *refsOut)
            const;

    int RememberSceneMobilRef(
            SceneMobilInternalRefKey ref,
            ArchiveNodeReference mobilNode);
    ArchiveNodeReference SceneMobilRefNode(
            SceneMobilInternalRefKey ref) const;
    int RememberMobilSolidLink(
            ArchiveNodeReference mobilNode,
            ArchiveNodeReference solidNode);
    ArchiveNodeReference SolidForSceneMobil(
            ArchiveNodeReference mobilNode) const;
    int RememberSolidModelFidLink(
            ArchiveNodeReference solidNode,
            ArchiveNodeReference modelFidNode);
    ArchiveNodeReference ModelFidForSolid(
            ArchiveNodeReference solidNode) const;
    ArchiveNodeReference TreeForSolid(
            const StaticSolidArchiveLoadSession *store,
            StaticSolidArchiveId payload,
            ArchiveNodeReference solidNode) const;

    int BuildMaterialRef(
            StaticSolidArchiveId payload,
            ArchiveNodeReference materialNode,
            StaticSolidMaterialReference *materialRefOut) const;

private:
    class MobilSolidLink {
    public:
        void Install(ArchiveNodeReference mobilNode,
                     ArchiveNodeReference solidNode);
        int MatchesMobil(
                ArchiveNodeReference mobilNode) const;
        void SetSolidNode(
                ArchiveNodeReference solidNode);
        ArchiveNodeReference SolidNode() const;

    private:
        ArchiveNodeReference mobilNode =
                ArchiveNodeReference::Invalid();
        ArchiveNodeReference solidNode =
                ArchiveNodeReference::Invalid();
    };

    class SolidModelFidLink {
    public:
        void Install(ArchiveNodeReference solidNode,
                     ArchiveNodeReference modelFidNode);
        int MatchesSolid(
                ArchiveNodeReference solidNode) const;
        void SetModelFidNode(
                ArchiveNodeReference modelFidNode);
        ArchiveNodeReference ModelFidNode() const;

    private:
        ArchiveNodeReference solidNode =
                ArchiveNodeReference::Invalid();
        ArchiveNodeReference modelFidNode =
                ArchiveNodeReference::Invalid();
    };

    class SceneMobilInternalRef {
    public:
        void Install(ArchiveNodeReference mobilNode);
        ArchiveNodeReference MobilNode() const;

    private:
        ArchiveNodeReference mobilNode =
                ArchiveNodeReference::Invalid();
    };

    std::vector<Node> nodes;
    std::vector<SceneMobilInternalRef> sceneMobilInternalRefs;
    std::vector<MobilSolidLink> mobilSolidLinks;
    std::vector<SolidModelFidLink> solidModelFidLinks;

    int EnsureSceneMobilRefCapacity(u32 index);
};

#endif
