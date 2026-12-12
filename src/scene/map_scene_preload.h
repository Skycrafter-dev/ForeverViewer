#ifndef FOREVERVIEWER_SCENE_MAP_SCENE_PRELOAD_H
#define FOREVERVIEWER_SCENE_MAP_SCENE_PRELOAD_H

// A map's challenge, static scene models and cloud visuals, built from its
// map input and installed assets and handed to a sink: the simulation
// session for races, a render scene for rendering alone.

#include <forevervalidator/experimental/physics_sandbox_types.h>
#include <optional>
#include <vector>

#include "engine/game/replay_challenge_map_input.h"
#include "engine/game/replay_vehicle_solid_definition.h"
#include "engine/game/replay_vehicle_source_definition.h"
#include "engine/resources/static_solid_asset.h"
#include "engine/scene/replay_scene_placements.h"
#include "engine/scene/static_scene_build_options.h"
#include "engine/scene/static_scene_model.h"
#include "scene/replay_challenge_construction.h"
#include "scene/replay_scene_definition.h"

class ReplayAssetRepository;

enum class ReplayChallengePreloadResult {
    Success,
    InvalidRequest,
    AllocationFailed,
    WaterDefinitionFailed,
    SceneDefinitionFailed,
    ChallengeConstructionFailed,
    StaticSceneFailed,
};

// Receives a map's scene in the order the preload builds it.
class MapSceneSink {
public:
    virtual ~MapSceneSink() = default;
    virtual bool PreloadChallenge(
            CGameCtnChallengeConstruction &construction) = 0;
    virtual void ConfigureMaterialMood(bool isNight) = 0;
    virtual bool InstallStaticScene(StaticSceneModelCollection models) = 0;
    virtual bool InstallCloudVisuals(
            const std::vector<StaticSolidPrototype> &prototypes) = 0;
    virtual bool InstallVehicleVisual(
            const ReplayVehicleSolidDefinition &definition,
            const ReplayVehicleSourceDefinition &source) = 0;
    // The map's underground probe (after the static scene).
    virtual bool InstallUndergroundProbe(
            forevervalidator::experimental::PhysicsSandboxUndergroundProbe probe) = 0;
};

// Work a caller adds between the preload's stages; a failure stops it.
class MapScenePreloadStages {
public:
    virtual ~MapScenePreloadStages() = default;
    // The challenge is built, before its static scene.
    virtual ReplayChallengePreloadResult ChallengeBuilt(
            CGameCtnChallenge &challenge,
            const ReplaySceneDefinition &sceneDefinition) = 0;
    // The static scene is built, before the sink receives anything.
    virtual ReplayChallengePreloadResult StaticSceneBuilt(
            CGameCtnChallenge &challenge,
            const ReplaySceneDefinition &sceneDefinition,
            const ReplaySceneBlockPlacements &placements,
            const StaticSceneModelCollection &models) = 0;
};

class MapScenePreload {
public:
    MapScenePreload() = default;
    MapScenePreload(const MapScenePreload &) = delete;
    MapScenePreload &operator=(const MapScenePreload &) = delete;

    ReplayChallengePreloadResult Preload(
            const CGameCtnReplayMapInput &input,
            ReplayAssetRepository &mapAssets,
            ReplayAssetRepository &decorationAssets,
            MapSceneSink &sink,
            const StaticSceneBuildOptions &options,
            MapScenePreloadStages *stages = nullptr);
    const ReplaySceneDefinition &SceneDefinition(void) const {
        return sceneDefinition;
    }
    const std::optional<CatalogDecorationSizeDefinition> &
    DecorationDefinition(void) const {
        return sceneDefinition.DecorationSize();
    }

private:
    ReplayAssetRepository *mapAssets = nullptr;
    ReplayAssetRepository *decorationAssets = nullptr;
    MapSceneSink *sink = nullptr;
    MapScenePreloadStages *stages = nullptr;
    StaticSceneBuildOptions buildOptions{};
    CGameCtnReplayMapInput mapInput{};
    ReplaySceneDefinition sceneDefinition{};
    bool sceneDefinitionReady = false;

    ReplayChallengePreloadResult PreloadSceneDefinition();
    ReplayChallengePreloadResult PreloadChallengeConstruction();
    ReplayChallengePreloadResult PreloadStaticSolidSources(
            CGameCtnChallengeConstruction &construction);
};

#endif
