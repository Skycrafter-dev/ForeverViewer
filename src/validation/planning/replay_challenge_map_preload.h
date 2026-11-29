#ifndef TMNF_REPLAY_CHALLENGE_MAP_PRELOAD_H
#define TMNF_REPLAY_CHALLENGE_MAP_PRELOAD_H

#include <optional>

#include "scene/map_scene_preload.h"
#include "simulation/runtime/replay_environment_definition.h"
class ReplayAssetRepository;
class ReplaySimulationSession;

// The map scene preload with the water definitions the simulation needs.
class CGameCtnReplayChallengeMapPreload : private MapScenePreloadStages {
public:
    CGameCtnReplayChallengeMapPreload() = default;
    CGameCtnReplayChallengeMapPreload(
            const CGameCtnReplayChallengeMapPreload &) = delete;
    CGameCtnReplayChallengeMapPreload &operator=(
            const CGameCtnReplayChallengeMapPreload &) = delete;

    ReplayChallengePreloadResult Preload(
            const CGameCtnReplayMapInput &input,
            ReplayAssetRepository &assets,
            ReplaySimulationSession &simulationSession);
    ReplayChallengePreloadResult Preload(
            const CGameCtnReplayMapInput &input,
            ReplayAssetRepository &mapAssets,
            ReplayAssetRepository &decorationAssets,
            ReplaySimulationSession &simulationSession);
    ReplayChallengePreloadResult Preload(
            const CGameCtnReplayMapInput &input,
            ReplayAssetRepository &mapAssets,
            ReplayAssetRepository &decorationAssets,
            ReplaySimulationSession &simulationSession,
            const StaticSceneBuildOptions &options);
    const std::optional<ReplayWaterDefinition> &WaterDefinition(void) const;
    const std::optional<CatalogDecorationSizeDefinition> &
    DecorationDefinition(void) const;

private:
    MapScenePreload scene;
    std::optional<ReplayWaterDefinition> waterDefinition;

    ReplayChallengePreloadResult ChallengeBuilt(
            CGameCtnChallenge &challenge,
            const ReplaySceneDefinition &sceneDefinition) override;
    ReplayChallengePreloadResult StaticSceneBuilt(
            CGameCtnChallenge &challenge,
            const ReplaySceneDefinition &sceneDefinition,
            const ReplaySceneBlockPlacements &placements,
            const StaticSceneModelCollection &models) override;
};

#endif
