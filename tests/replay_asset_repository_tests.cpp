#include "format/assets/replay_asset_repository.h"

#include <iostream>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "engine/game/replay_challenge_map_input.h"
#include "engine/scene/replay_scene_placements.h"

namespace {

bool Check(bool condition, const char *message) {
    if (!condition) {
        std::cerr << message << '\n';
    }
    return condition;
}

class RepositoryStub : public ReplayAssetRepository {
public:
    const BlockInfoCatalog *Catalog() override {
        return nullptr;
    }

    CGameCtnBlockInfo *BlockInfo(BlockInfoAssetHandle) override {
        return nullptr;
    }

    CSceneMobil *Mobil(BlockInfoAssetHandle, bool, u32) override {
        return nullptr;
    }

    std::optional<std::string> FirstGroundSurface(
            BlockInfoAssetHandle) override {
        return std::nullopt;
    }

    std::optional<CatalogCollectionDefinition> Collection(
            std::string_view) override {
        return std::nullopt;
    }

    std::optional<CatalogDecorationSizeDefinition> DecorationSize(
            const CGameCtnReplayMapInput &) override {
        return std::nullopt;
    }

    bool HasSurfaceReplacement(
            std::string_view,
            std::string_view,
            std::string_view) override {
        return false;
    }

    std::optional<ResolvedMaterialDefinition> ResolveMaterial(
            std::string_view) override {
        return std::nullopt;
    }

    std::optional<ResolvedMaterialDefinition> ResolveMaterialPath(
            std::string_view) override {
        return std::nullopt;
    }
};

class LegacyRepository final : public RepositoryStub {
public:
    bool BuildStaticScene(
            const CGameCtnReplayMapInput &,
            const ReplaySceneBlockPlacements &,
            StaticSceneModelCollection *) override {
        legacyCalls++;
        return true;
    }

    u32 legacyCalls = 0u;
};

class OptionsAwareRepository final : public RepositoryStub {
public:
    bool BuildStaticScene(
            const CGameCtnReplayMapInput &,
            const ReplaySceneBlockPlacements &,
            StaticSceneModelCollection *) override {
        legacyCalls++;
        return true;
    }

    bool BuildStaticScene(
            const CGameCtnReplayMapInput &,
            const ReplaySceneBlockPlacements &,
            StaticSceneModelCollection *,
            const StaticSceneBuildOptions &options) override {
        sceneOptions.push_back(options.treeAlwaysHighQuality);
        return true;
    }

    bool BuildStaticSceneWithDecorationAssets(
            ReplayAssetRepository &decorationAssets,
            const CGameCtnReplayMapInput &,
            const ReplaySceneBlockPlacements &,
            StaticSceneModelCollection *,
            const StaticSceneBuildOptions &options) override {
        decorationRepositories.push_back(&decorationAssets);
        decorationOptions.push_back(options.treeAlwaysHighQuality);
        return true;
    }

    u32 legacyCalls = 0u;
    std::vector<bool> sceneOptions;
    std::vector<bool> decorationOptions;
    std::vector<ReplayAssetRepository *> decorationRepositories;
};

bool TestLegacyOptionDispatch() {
    LegacyRepository repository;
    LegacyRepository decoration;
    CGameCtnReplayMapInput mapInput;
    ReplaySceneBlockPlacements placements;
    StaticSceneModelCollection scene;

    ReplayAssetRepository &base = repository;
    bool okay = Check(
            base.BuildStaticScene(mapInput, placements, &scene, {}),
            "default options did not reach the legacy scene builder");
    okay &= Check(repository.legacyCalls == 1u,
                  "default options dispatched the legacy scene builder more than once");

    StaticSceneBuildOptions reflected;
    reflected.treeAlwaysHighQuality = true;
    okay &= Check(
            !base.BuildStaticScene(mapInput, placements, &scene, reflected),
            "legacy repository silently discarded the water-reflection gate");
    okay &= Check(repository.legacyCalls == 1u,
                  "reflected build called an options-unaware scene builder");

    okay &= Check(
            base.BuildStaticSceneWithDecorationAssets(
                    repository, mapInput, placements, &scene, {}),
            "default same-repository decoration dispatch failed");
    okay &= Check(repository.legacyCalls == 2u,
                  "same-repository decoration dispatch bypassed the legacy builder");
    okay &= Check(
            !base.BuildStaticSceneWithDecorationAssets(
                    decoration, mapInput, placements, &scene, {}),
            "legacy repository accepted unsupported separate decoration assets");
    okay &= Check(repository.legacyCalls == 2u &&
                          decoration.legacyCalls == 0u,
                  "separate decoration failure invoked a legacy scene builder");
    okay &= Check(
            !base.BuildStaticSceneWithDecorationAssets(
                    repository, mapInput, placements, &scene, reflected),
            "legacy decoration dispatch silently discarded the display gate");
    okay &= Check(repository.legacyCalls == 2u,
                  "reflected decoration build called an options-unaware builder");
    return okay;
}

bool TestOptionsAwareDispatch() {
    OptionsAwareRepository repository;
    OptionsAwareRepository decoration;
    CGameCtnReplayMapInput mapInput;
    ReplaySceneBlockPlacements placements;
    StaticSceneModelCollection scene;
    ReplayAssetRepository &base = repository;

    StaticSceneBuildOptions reflected;
    reflected.treeAlwaysHighQuality = true;
    bool okay = Check(
            base.BuildStaticScene(mapInput, placements, &scene, {}) &&
                    base.BuildStaticScene(
                            mapInput, placements, &scene, reflected) &&
                    base.BuildStaticScene(mapInput, placements, &scene, {}),
            "options-aware scene dispatch failed");
    okay &= Check(
            repository.sceneOptions ==
                    std::vector<bool>({false, true, false}),
            "scene build options leaked across calls");
    okay &= Check(repository.legacyCalls == 0u,
                  "options-aware dispatch fell back to the legacy overload");

    okay &= Check(
            base.BuildStaticSceneWithDecorationAssets(
                    decoration, mapInput, placements, &scene, reflected) &&
                    base.BuildStaticSceneWithDecorationAssets(
                            decoration, mapInput, placements, &scene, {}),
            "options-aware decoration dispatch failed");
    okay &= Check(
            repository.decorationOptions ==
                    std::vector<bool>({true, false}),
            "decoration build options leaked across calls");
    okay &= Check(
            repository.decorationRepositories ==
                    std::vector<ReplayAssetRepository *>({&decoration,
                                                          &decoration}),
            "decoration repository identity was not preserved");
    return okay;
}

}  // namespace

int main() {
    return TestLegacyOptionDispatch() && TestOptionsAwareDispatch() ? 0 : 1;
}
