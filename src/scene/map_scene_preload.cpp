#include "scene/map_scene_preload.h"

#include "scene/underground_probe.h"

#include <cctype>
#include <new>
#include <string_view>
#include <utility>

#include "format/assets/replay_asset_repository.h"
#include "scene/replay_challenge_factory.h"
#include "scene/replay_scene_definition_factory.h"

ReplayChallengePreloadResult MapScenePreload::PreloadSceneDefinition() {
    if (mapAssets == nullptr || decorationAssets == nullptr ||
        !BuildReplaySceneDefinition(
                mapInput,
                *mapAssets,
                *decorationAssets,
                sceneDefinition) ||
        !sceneDefinition.AppendAutomaticBase(mapInput,
                                             *mapAssets)) {
        return ReplayChallengePreloadResult::SceneDefinitionFailed;
    }
    sceneDefinitionReady = true;
    return ReplayChallengePreloadResult::Success;
}

ReplayChallengePreloadResult
MapScenePreload::PreloadChallengeConstruction() {
    struct ChallengeConstructionLoad {
        CGameCtnChallengeConstruction construction{};
        ReplayChallengeBuildReport report{};
    } load;

    const int challengeBuilt =
            sceneDefinitionReady &&
            BuildReplayChallenge(
                    mapInput,
                    sceneDefinition,
                    load.construction,
                    load.report);
    if (challengeBuilt && load.construction.Challenge() != nullptr &&
        sink != nullptr) {
        CGameCtnChallenge *challenge = load.construction.Challenge();
        ReplaySceneBlockPlacements placements;
        placements.PopulateFromChallenge(*challenge);
        placements.SetRetainedLogicalStartPlacements(
                load.construction.RetainedLogicalStartPlacements());
        if (stages != nullptr) {
            const ReplayChallengePreloadResult staged =
                    stages->ChallengeBuilt(*challenge, sceneDefinition);
            if (staged != ReplayChallengePreloadResult::Success) {
                return staged;
            }
        }
        load.construction.SetPreparedBlockPlacements(
                std::move(placements));
        return PreloadStaticSolidSources(load.construction);
    }
    return ReplayChallengePreloadResult::ChallengeConstructionFailed;
}

namespace {

// Archived mood identifiers may carry trailing spaces ("Night "); the game
// selects the night materials for them all the same.
bool MoodSelectsNightMaterials(const CGameCtnReplayMapIdentifier &mood) {
    std::string_view name = mood.Name();
    while (!name.empty() && std::isspace(static_cast<unsigned char>(name.back()))) name.remove_suffix(1);
    return name == "Sunset" || name == "Night";
}

}  // namespace

ReplayChallengePreloadResult MapScenePreload::Preload(
        const CGameCtnReplayMapInput &input,
        ReplayAssetRepository &mapAssetRepository,
        ReplayAssetRepository &decorationAssetRepository,
        MapSceneSink &sceneSink,
        const StaticSceneBuildOptions &options,
        MapScenePreloadStages *preloadStages) {
    try {
        mapInput = input;
    } catch (const std::bad_alloc &) {
        return ReplayChallengePreloadResult::AllocationFailed;
    }
    mapAssets = &mapAssetRepository;
    decorationAssets = &decorationAssetRepository;
    sink = &sceneSink;
    stages = preloadStages;
    buildOptions = options;
    buildOptions.materialMoodIsNight = MoodSelectsNightMaterials(mapInput.DecorationMood());
    ReplayChallengePreloadResult result = PreloadSceneDefinition();
    if (result != ReplayChallengePreloadResult::Success) {
        return result;
    }
    result = PreloadChallengeConstruction();
    return result;
}

ReplayChallengePreloadResult MapScenePreload::PreloadStaticSolidSources(
        CGameCtnChallengeConstruction &construction) {
    StaticSceneModelCollection sceneModels;
    std::vector<StaticSolidPrototype> cloudVisuals;
    CGameCtnChallenge *challenge = construction.Challenge();
    const ReplaySceneBlockPlacements *placements =
            construction.PreparedBlockPlacements();
    if (mapAssets == nullptr || decorationAssets == nullptr ||
        sink == nullptr || challenge == nullptr ||
        placements == nullptr ||
        !mapAssets->BuildStaticSceneWithDecorationAssets(
                *decorationAssets,
                mapInput,
                *placements,
                &sceneModels,
                buildOptions) ||
        (!buildOptions.authoredBlocksOnly &&
         !decorationAssets->BuildCloudVisuals(&cloudVisuals))) {
        return ReplayChallengePreloadResult::StaticSceneFailed;
    }
    // The map build still places automatic terrain under ground blocks.
    if (buildOptions.authoredBlocksOnly) sceneModels.KeepAuthoredOnly();
    if (stages != nullptr) {
        const ReplayChallengePreloadResult staged = stages->StaticSceneBuilt(
                *challenge, sceneDefinition, *placements, sceneModels);
        if (staged != ReplayChallengePreloadResult::Success) {
            return staged;
        }
    }
    forevervalidator::experimental::PhysicsSandboxUndergroundProbe undergroundProbe =
            BuildUndergroundProbe(*challenge, *placements, sceneModels);
    if (!sink->PreloadChallenge(construction)) {
        return ReplayChallengePreloadResult::ChallengeConstructionFailed;
    }
    sink->ConfigureMaterialMood(MoodSelectsNightMaterials(mapInput.DecorationMood()));
    if (sink->InstallStaticScene(std::move(sceneModels)) &&
        sink->InstallUndergroundProbe(std::move(undergroundProbe)) &&
        sink->InstallCloudVisuals(cloudVisuals)) {
        return ReplayChallengePreloadResult::Success;
    }
    return ReplayChallengePreloadResult::StaticSceneFailed;
}
