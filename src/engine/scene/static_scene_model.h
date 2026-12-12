#pragma once

#include "engine/scene/scene_leaves.h"
#include <array>
#include <memory>
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "engine/core/gm_types.h"
#include "engine/scene/static_scene_ambient.h"
#include "engine/scene/static_scene_directional_light.h"
#include "engine/scene/static_scene_fog.h"
#include "engine/scene/static_scene_water.h"
#include "engine/physics/dynamics/hms_item.h"
#include "engine/game/replay_checkpoint_trigger.h"
#include "engine/game/game_skin_image_remap.h"
#include "engine/game/game_skin_pack_descriptor.h"
#include "engine/resources/static_solid_asset.h"
enum class StaticScenePurpose {
    Environment,
    PlacedBlock,
    SubMobil,
    Clip,
    Helper,
    CheckpointTrigger,
    DedicatedInitialCollision,
    Pylon,
    Decoration,
    Terrain,
    Generated,
};

struct StaticSceneProvenance {
    std::string blockName;
    std::string collection;
    std::string descriptorPath;
    std::string sceneObjectId;
    std::string blockSkinPath;
    std::vector<GameSkinImageRemap> blockSkinImageRemaps;
    // The parent skin's remaps, applied from the block skin's parent pack.
    std::vector<GameSkinImageRemap> blockSkinParentImageRemaps;
    std::optional<std::uint64_t> placementIdentity;
    std::optional<std::uint32_t> blockInstanceId;
    std::optional<std::uint32_t> variant;
    std::uint32_t componentIndex = 0u;
    bool authored = false;
    std::array<GameSkinPackDescriptor, 2u> blockSkinPackDescriptors;
};

struct StaticSceneLifetime {
    std::uint64_t added = 0u;
    std::optional<std::uint64_t> removed;
    std::uint32_t componentOrder = 0u;
};

class StaticSceneModel {
public:
    StaticSceneModel(StaticSolidPrototype prototype,
                     const GmIso4 &worldIso,
                     StaticScenePurpose purpose);

    const StaticSolidPrototype &Prototype() const;
    const GmIso4 &WorldIso() const;
    StaticScenePurpose Purpose() const;
    void SetProvenance(StaticSceneProvenance provenance);
    const StaticSceneProvenance &Provenance() const;
    void SetLifetime(StaticSceneLifetime lifetime);
    const std::optional<StaticSceneLifetime> &Lifetime() const;

    void SetRenderCorpusesUseChildSolids(bool enabled);
    bool RenderCorpusesUseChildSolids() const;

    void SetItemProperties(const CHmsItem::Properties &properties);
    const std::optional<CHmsItem::Properties> &ItemProperties() const;

    void SetRenderRepresentation(
            StaticScenePurpose purpose,
            const CHmsItem::Properties &properties);
    bool HasRenderRepresentationOverride() const;
    StaticScenePurpose RenderPurpose() const;
    const std::optional<CHmsItem::Properties> &RenderItemProperties() const;

    void SetCheckpoint(
            CGameCtnReplayCheckpointTrigger::RaceCheckpointIdentity identity,
            std::optional<GmIso4> spawnIso);
    const std::optional<
            CGameCtnReplayCheckpointTrigger::RaceCheckpointIdentity> &
    CheckpointIdentity() const;
    const std::optional<GmIso4> &CheckpointSpawnIso() const;

private:
    StaticSolidPrototype prototype_;
    GmIso4 worldIso_{};
    StaticScenePurpose purpose_ = StaticScenePurpose::PlacedBlock;
    StaticSceneProvenance provenance_;
    std::optional<StaticSceneLifetime> lifetime_;
    bool renderCorpusesUseChildSolids_ = false;
    std::optional<CHmsItem::Properties> itemProperties_;
    std::optional<StaticScenePurpose> renderPurpose_;
    std::optional<CHmsItem::Properties> renderItemProperties_;
    std::optional<CGameCtnReplayCheckpointTrigger::RaceCheckpointIdentity>
            checkpointIdentity_;
    std::optional<GmIso4> checkpointSpawnIso_;
};

class StaticSceneModelCollection {
public:
    void Clear();
    bool Reserve(std::size_t count);
    bool Add(StaticSceneModel model);
    const std::vector<StaticSceneModel> &Models() const;
    bool AddRetiredRenderModel(StaticSceneModel model);
    const std::vector<StaticSceneModel> &RetiredRenderModels() const;
    // Models only drawn (no collision, corpus or physics actor): a block's
    // linked child mobils. Each follows the model added before it.
    struct RenderOnlyModel {
        std::size_t afterModel = 0u;
        StaticSceneModel model;
    };
    bool AddRenderOnlyModel(StaticSceneModel model);
    bool AddRenderOnlyModel(std::size_t afterModel, StaticSceneModel model);
    const std::vector<RenderOnlyModel> &RenderOnlyModels() const;
    // Drops every model the map's author did not place: the environment
    // decoration, automatic terrain, and generated parts. Fog, ambient,
    // directional light, and water settings stay.
    void KeepAuthoredOnly();
    // The placed mobils' leaf emitters (CMotionEmitterLeaves) in world space,
    // in the order the blocks place them (the leaves' emitter order).
    struct LeafEmitter {
        std::array<float, 3> position{};
        std::array<float, 3> radii{};
        std::shared_ptr<const SceneLeavesModel> model;
    };
    bool AddLeafEmitter(LeafEmitter emitter);
    const std::vector<LeafEmitter> &LeafEmitters() const;
    bool Empty() const;
    void SetFog(const StaticSceneFog &fog);
    const std::optional<StaticSceneFog> &Fog() const;
    void SetAmbient(const StaticSceneAmbient &ambient);
    const std::optional<StaticSceneAmbient> &Ambient() const;
    void SetDirectionalLight(const StaticSceneDirectionalLight &light);
    const std::optional<StaticSceneDirectionalLight> &DirectionalLight() const;
    void SetWater(const StaticSceneWater &water);
    const std::optional<StaticSceneWater> &Water() const;
    void MarkIncomplete();
    bool IsComplete() const;

private:
    std::vector<StaticSceneModel> models_;
    std::vector<StaticSceneModel> retiredRenderModels_;
    std::vector<RenderOnlyModel> renderOnlyModels_;
    std::vector<LeafEmitter> leafEmitters_;
    std::optional<StaticSceneFog> fog_;
    std::optional<StaticSceneAmbient> ambient_;
    std::optional<StaticSceneDirectionalLight> directionalLight_;
    std::optional<StaticSceneWater> water_;
    bool complete_ = true;
};
