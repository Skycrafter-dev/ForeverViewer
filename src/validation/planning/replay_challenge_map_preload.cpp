#include "validation/planning/replay_challenge_map_preload.h"

#include "simulation/runtime/replay_map_environment.h"
#include "simulation/runtime/replay_simulation_session.h"

ReplayChallengePreloadResult
CGameCtnReplayChallengeMapPreload::ChallengeBuilt(
        CGameCtnChallenge &challenge,
        const ReplaySceneDefinition &sceneDefinition) {
    const auto &collection = sceneDefinition.Collection();
    const auto &decoration = sceneDefinition.DecorationSize();
    if (!collection.has_value() || !decoration.has_value() ||
        BuildReplayWaterDefinition(
                challenge,
                *collection,
                *decoration,
                &waterDefinition) != 0) {
        return ReplayChallengePreloadResult::WaterDefinitionFailed;
    }
    return ReplayChallengePreloadResult::Success;
}

ReplayChallengePreloadResult
CGameCtnReplayChallengeMapPreload::StaticSceneBuilt(
        CGameCtnChallenge &challenge,
        const ReplaySceneDefinition &sceneDefinition,
        const ReplaySceneBlockPlacements &placements,
        const StaticSceneModelCollection &models) {
    const auto &collection = sceneDefinition.Collection();
    const auto &decoration = sceneDefinition.DecorationSize();
    if (collection.has_value() && decoration.has_value() &&
        collection->water.has_value() &&
        collection->water->geometryWaterPlanes &&
        BuildReplayGeometryWaterDefinition(
                challenge,
                *collection,
                *decoration,
                placements,
                models,
                &waterDefinition) != 0) {
        return ReplayChallengePreloadResult::WaterDefinitionFailed;
    }
    return ReplayChallengePreloadResult::Success;
}

const std::optional<ReplayWaterDefinition> &
CGameCtnReplayChallengeMapPreload::WaterDefinition(void) const {
    return waterDefinition;
}

const std::optional<CatalogDecorationSizeDefinition> &
CGameCtnReplayChallengeMapPreload::DecorationDefinition(void) const {
    return scene.DecorationDefinition();
}

ReplayChallengePreloadResult CGameCtnReplayChallengeMapPreload::Preload(
        const CGameCtnReplayMapInput &input,
        ReplayAssetRepository &assetRepository,
        ReplaySimulationSession &session) {
    return Preload(input,
                   assetRepository,
                   assetRepository,
                   session);
}

ReplayChallengePreloadResult CGameCtnReplayChallengeMapPreload::Preload(
        const CGameCtnReplayMapInput &input,
        ReplayAssetRepository &mapAssetRepository,
        ReplayAssetRepository &decorationAssetRepository,
        ReplaySimulationSession &session) {
    return Preload(input, mapAssetRepository, decorationAssetRepository,
                   session, {});
}

ReplayChallengePreloadResult CGameCtnReplayChallengeMapPreload::Preload(
        const CGameCtnReplayMapInput &input,
        ReplayAssetRepository &mapAssetRepository,
        ReplayAssetRepository &decorationAssetRepository,
        ReplaySimulationSession &session,
        const StaticSceneBuildOptions &options) {
    return scene.Preload(input, mapAssetRepository,
                         decorationAssetRepository, session, options, this);
}
