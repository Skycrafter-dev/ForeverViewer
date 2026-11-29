#pragma once

class CGameCtnReplayArchiveStaticModelCollection;
class ReplaySceneBlockPlacements;
class StaticSolidArchiveLoadSession;
class StaticSceneModelCollection;
struct StaticSceneBuildOptions;

bool BuildStaticSceneFromArchive(
        StaticSolidArchiveLoadSession &payloads,
        CGameCtnReplayArchiveStaticModelCollection &archiveModels,
        const ReplaySceneBlockPlacements &placements,
        StaticSceneModelCollection &models);

bool BuildStaticSceneFromArchive(
        StaticSolidArchiveLoadSession &payloads,
        CGameCtnReplayArchiveStaticModelCollection &archiveModels,
        const ReplaySceneBlockPlacements &placements,
        StaticSceneModelCollection &models,
        const StaticSceneBuildOptions &options);
