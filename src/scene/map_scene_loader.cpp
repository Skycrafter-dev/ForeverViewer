#include "scene/map_scene_loader.h"

#include <new>
#include <utility>

#include "engine/game/game_ctn_challenge.h"
#include "engine/rendering/plug_tree.h"
#include "format/replay/replay_file.h"
#include "scene/map_scene_preload.h"
#include "scene/map_scene_visuals.h"
#include "scene/replay_asset_route.h"
#include "scene/replay_vehicle_collision_model.h"
#include "scene/scene_assets.h"
#include "scene/static_render_scene.h"

namespace forevervalidator::experimental {

namespace {

PhysicsSandboxError LoaderError(PhysicsSandboxErrorCode code,
                                const char *diagnostic,
                                ValidationError validationError = {}) {
    PhysicsSandboxError error;
    error.code = code;
    error.validationError = std::move(validationError);
    error.diagnostic = diagnostic == nullptr ? "" : diagnostic;
    return error;
}

Vector3 ToPublicVector(const GmVec3 &value) {
    return {value.x, value.y, value.z};
}

// Receives the map scene as the simulation session does, keeping only what
// rendering needs.
class RenderSceneSink final : public MapSceneSink {
public:
    explicit RenderSceneSink(GameDataReader readGameData)
        : readGameData_(std::move(readGameData)) {}

    bool PreloadChallenge(
            CGameCtnChallengeConstruction &construction) override {
        if (!construction.Ready() ||
            !construction.HasPreparedBlockPlacements()) {
            return false;
        }
        return construction.MovePreparedSceneTo(challenge_, placements_) &&
               challenge_ != nullptr;
    }
    void ConfigureMaterialMood(bool isNight) override {
        materialMoodIsNight_ = isNight;
    }
    bool InstallStaticScene(StaticSceneModelCollection models) override {
        if (challenge_ == nullptr) return false;
        renderScene_ = BuildStaticRenderScene(
                models, readGameData_, challenge_->MapSize(),
                challenge_->CollectionSquareSize(),
                challenge_->CollectionSquareHeight(),
                challenge_->CollectionGeometryWaterPlanes(),
                challenge_->CollectionPrelightMode(),
                challenge_->CollectionShadowReceiverMode(),
                challenge_->CollectionPrelightRange(),
                materialMoodIsNight_);
        return renderScene_ &&
               BuildStaticCollisionTriangles(models, triangles_) &&
               BuildCheckpointTriggers(models, triggers_);
    }
    bool InstallUndergroundProbe(
            forevervalidator::experimental::PhysicsSandboxUndergroundProbe probe) override {
        renderScene_ = AttachUndergroundProbe(std::move(renderScene_), std::move(probe));
        return renderScene_ != nullptr;
    }
    bool InstallCloudVisuals(
            const std::vector<StaticSolidPrototype> &prototypes) override {
        if (prototypes.empty()) return true;
        renderScene_ = AppendCloudRenderScene(std::move(renderScene_),
                                              prototypes, readGameData_,
                                              materialMoodIsNight_);
        return renderScene_ != nullptr;
    }
    bool InstallVehicleVisual(
            const ReplayVehicleSolidDefinition &definition,
            const ReplayVehicleSourceDefinition &source) override {
        ReplayVehicleCollisionModel collisionModel;
        if (!collisionModel.Build(definition.collisionModel)) return false;
        const auto corpusShapes =
                BuildVehicleCorpusShapes(definition.collisionModel);
        std::unique_ptr<CPlugTree> collisionTree =
                collisionModel.ReleaseTree();
        if (collisionTree == nullptr) return false;
        renderScene_ = AppendVehicleRenderScene(
                std::move(renderScene_), definition.visualPrototype,
                collisionTree->Box(), corpusShapes, source.visualVehicles,
                source.particleMaterialGroups, source.particleEmitters,
                source.particleModels, readGameData_,
                vehicleVisualCount_, materialMoodIsNight_,
                source.environmentMaterialPaths[0], source.undergroundMaterials);
        if (!renderScene_) return false;
        ++vehicleVisualCount_;
        return true;
    }

    PhysicsSandboxRenderSceneHandle TakeRenderScene() {
        return std::move(renderScene_);
    }
    const std::vector<ReplayStaticCollisionTriangle> &Triangles() const {
        return triangles_;
    }
    const std::vector<ReplayCheckpointTrigger> &Triggers() const {
        return triggers_;
    }
    // As ReplayMapScene::FirstStartLineSpawnLocation.
    std::optional<GmIso4> StartSpawn() const {
        std::optional<GmIso4> spawn =
                placements_.FirstSurvivingStartLineSpawn();
        if (!spawn) spawn = placements_.FirstRetainedLogicalStartLineSpawn();
        return spawn;
    }

private:
    GameDataReader readGameData_;
    std::unique_ptr<CGameCtnChallenge> challenge_;
    ReplaySceneBlockPlacements placements_;
    bool materialMoodIsNight_ = false;
    PhysicsSandboxRenderSceneHandle renderScene_;
    std::vector<ReplayStaticCollisionTriangle> triangles_;
    std::vector<ReplayCheckpointTrigger> triggers_;
    std::uint32_t vehicleVisualCount_ = 0u;
};

}  // namespace

struct MapSceneLoader::Impl {
    Impl(AssetProvider provider, PhysicsSandboxOptions value)
        : state(std::move(provider)), options(std::move(value)) {}

    ValidationState state;
    PhysicsSandboxOptions options;

    // The shared tail of both loads: preload into a render sink, vehicle
    // visuals, then the view.
    PhysicsSandboxResult<MapSceneView> Build(
            const CGameCtnReplayMapInput &mapInput,
            const ReplayAssetRoute &route,
            const ReplayIdentity &identity,
            bool authoredBlocksOnly,
            const std::string &fallbackMood,
            std::string mapName,
            std::string mapAuthor);
};

PhysicsSandboxResult<MapSceneView> MapSceneLoader::Impl::Build(
        const CGameCtnReplayMapInput &mapInput,
        const ReplayAssetRoute &route,
        const ReplayIdentity &identity,
        bool authoredBlocksOnly,
        const std::string &fallbackMood,
        std::string mapName,
        std::string mapAuthor) {
    using Out = PhysicsSandboxResult<MapSceneView>;
    Result<PreparedAssets> prepared = PrepareAssets(state, route, identity);
    if (!prepared) {
        return Out::Failure(LoaderError(
                PhysicsSandboxErrorCode::MapLoadingFailed,
                "map scene assets could not be prepared",
                std::move(prepared).Error()));
    }
    StaticSceneBuildOptions sceneOptions;
    if (std::optional<PhysicsSandboxError> optionsError =
                PrepareSandboxSceneOptions(state, options, identity,
                                           sceneOptions)) {
        return Out::Failure(std::move(*optionsError));
    }
    sceneOptions.authoredBlocksOnly = authoredBlocksOnly;
    RenderSceneSink sink(options.readGameData
                                 ? GameDataReader(options.readGameData)
                                 : GameDataFolderReader(options.gameDataDirectory));
    MapScenePreload preload;
    const ReplayChallengePreloadResult preloadResult = preload.Preload(
            mapInput, *prepared.Value().mapAssets,
            *prepared.Value().decorationAssets, sink, sceneOptions);
    if (preloadResult != ReplayChallengePreloadResult::Success) {
        return Out::Failure(LoaderError(
                PhysicsSandboxErrorCode::MapLoadingFailed,
                "map scene could not be built",
                PreloadError(preloadResult, identity)));
    }
    if (std::optional<PhysicsSandboxError> vehicleError =
                InstallSandboxVehicleVisuals(options, prepared.Value(),
                                             sink)) {
        return Out::Failure(std::move(*vehicleError));
    }
    MapSceneView view;
    view.renderScene = sink.TakeRenderScene();
    if (!view.renderScene) {
        return Out::Failure(LoaderError(
                PhysicsSandboxErrorCode::MapLoadingFailed,
                "map visual scene could not be built"));
    }
    std::const_pointer_cast<PhysicsSandboxRenderScene>(view.renderScene)
            ->decorationPackName = route.decorationPackName;
    const auto &decoration = preload.DecorationDefinition();
    view.mapMood = decoration.has_value() &&
                           !decoration->resolvedMoodIdentifier.empty()
            ? decoration->resolvedMoodIdentifier
            : fallbackMood;
    view.mapName = std::move(mapName);
    view.mapAuthor = std::move(mapAuthor);
    if (const std::optional<GmIso4> spawn = sink.StartSpawn()) {
        // As CHmsDyna::SetLocation.
        GmQuat rotation;
        rotation.Set(spawn->RotationMatrix());
        view.hasStart = true;
        view.startPosition = ToPublicVector(spawn->translation);
        view.startRotation = {rotation.x, rotation.y, rotation.z, rotation.w};
    }
    view.environment = ToPublicMapEnvironment(route.mapEnvironment);
    view.vehicle = ToPublicVehicleModel(route.vehicleModel);
    view.wheelRestOffsetY = -prepared.Value().vehicleSources->tuning
                                     .suspension.wheelRestDamperAbsorb;
    view.collisionTriangles.reserve(sink.Triangles().size());
    for (const ReplayStaticCollisionTriangle &triangle : sink.Triangles()) {
        view.collisionTriangles.push_back({ToPublicVector(triangle.a),
                                           ToPublicVector(triangle.b),
                                           ToPublicVector(triangle.c)});
    }
    for (const ReplayCheckpointTrigger &trigger : sink.Triggers()) {
        view.checkpointTriggers.push_back({ToPublicVector(trigger.min),
                                           ToPublicVector(trigger.max),
                                           trigger.blockName});
    }
    return Out::Success(std::move(view));
}

PhysicsSandboxStateView RestingStateView(const MapSceneView &scene) {
    PhysicsSandboxStateView view;
    view.mapEnvironment = scene.environment;
    view.mapMood = scene.mapMood;
    view.mapName = scene.mapName;
    view.vehicleModel = scene.vehicle;
    view.mapAuthor = scene.mapAuthor;
    view.playMode = PlayMode::Race;
    if (scene.hasStart) {
        view.car.position = scene.startPosition;
        view.car.rotationX = scene.startRotation[0];
        view.car.rotationY = scene.startRotation[1];
        view.car.rotationZ = scene.startRotation[2];
        view.car.rotationW = scene.startRotation[3];
    }
    for (std::size_t wheelIndex = 0u;
         wheelIndex < view.car.wheelVisuals.size(); ++wheelIndex) {
        view.car.wheelVisuals[wheelIndex].suspensionOffsetY =
                scene.wheelRestOffsetY;
        view.car.wheelCorpusOffsetY[wheelIndex] = scene.wheelRestOffsetY;
    }
    return view;
}

MapSceneLoader::MapSceneLoader(std::unique_ptr<Impl> impl)
    : impl_(std::move(impl)) {}
MapSceneLoader::MapSceneLoader(MapSceneLoader &&) noexcept = default;
MapSceneLoader &MapSceneLoader::operator=(MapSceneLoader &&) noexcept =
        default;
MapSceneLoader::~MapSceneLoader() = default;

PhysicsSandboxResult<MapSceneLoader> MapSceneLoader::Create(
        AssetSource source, const PhysicsSandboxOptions &options) noexcept {
    try {
        AssetProvider provider =
                detail::PhysicsSandboxAssetSourceAccess::Take(source);
        if (!provider) {
            return PhysicsSandboxResult<MapSceneLoader>::Failure(LoaderError(
                    PhysicsSandboxErrorCode::InvalidRequest,
                    "map scene loader needs an asset source"));
        }
        return PhysicsSandboxResult<MapSceneLoader>::Success(MapSceneLoader(
                std::make_unique<Impl>(std::move(provider), options)));
    } catch (const std::bad_alloc &) {
        return PhysicsSandboxResult<MapSceneLoader>::Failure(LoaderError(
                PhysicsSandboxErrorCode::AllocationFailed,
                "allocation failed while creating the map scene loader"));
    }
}

PhysicsSandboxResult<MapSceneView> MapSceneLoader::LoadMap(
        ByteView bytes, const ReplayIdentity &identity) noexcept {
    using Out = PhysicsSandboxResult<MapSceneView>;
    try {
        if (!impl_ || !bytes.IsValid() || bytes.size == 0u ||
            identity.name.empty()) {
            return Out::Failure(LoaderError(
                    PhysicsSandboxErrorCode::InvalidRequest,
                    "invalid map scene request"));
        }
        const auto *data = reinterpret_cast<const std::uint8_t *>(bytes.data);
        ReplayFile replay;
        ReplayFileReadError readError =
                ReadReplayBytes(data, bytes.size, &replay);
        if (readError == ReplayFileReadError::InvalidContainer) {
            readError = ReadChallengeBytes(data, bytes.size, &replay);
        }
        if (readError != ReplayFileReadError::Success) {
            return Out::Failure(LoaderError(
                    PhysicsSandboxErrorCode::ReplayLoadingFailed,
                    "map could not be decoded",
                    ReplayDecodeError(readError, identity)));
        }
        ReplayAssetRoute route;
        const ReplayAssetRouteResult routeResult =
                BuildReplayAssetRoute(replay, &route);
        if (routeResult != ReplayAssetRouteResult::Success) {
            return Out::Failure(LoaderError(
                    PhysicsSandboxErrorCode::ReplayLoadingFailed,
                    "map route is unsupported",
                    ReplayRouteError(routeResult, identity, replay)));
        }
        return impl_->Build(replay.MapInput(), route, identity, false,
                            replay.MapInput().DecorationMood().Name(),
                            replay.ChallengeMetadata().mapName,
                            replay.ChallengeMetadata().mapAuthor);
    } catch (const std::bad_alloc &) {
        return Out::Failure(LoaderError(
                PhysicsSandboxErrorCode::AllocationFailed,
                "allocation failed while loading a map scene"));
    } catch (...) {
        return Out::Failure(LoaderError(
                PhysicsSandboxErrorCode::UnexpectedFailure,
                "unexpected map scene loading failure"));
    }
}

PhysicsSandboxResult<MapSceneView> MapSceneLoader::LoadAuthored(
        const PhysicsSandboxAuthoredScene &authored) noexcept {
    using Out = PhysicsSandboxResult<MapSceneView>;
    try {
        if (!impl_ || authored.mood.empty()) {
            return Out::Failure(LoaderError(
                    PhysicsSandboxErrorCode::InvalidRequest,
                    "invalid authored scene request"));
        }
        const ReplayIdentity identity{
                authored.name.empty() ? "authored scene" : authored.name};
        ReplayAssetRoute route;
        if (BuildReplayAssetRoute(
                    FromPublicMapEnvironment(authored.environment),
                    FromPublicVehicleModel(authored.vehicle),
                    EChallengePlayMode::Race,
                    &route) != ReplayAssetRouteResult::Success) {
            return Out::Failure(LoaderError(
                    PhysicsSandboxErrorCode::InvalidRequest,
                    "authored scene environment or vehicle is unsupported"));
        }
        CGameCtnReplayMapInput mapInput;
        if (std::optional<PhysicsSandboxError> inputError =
                    BuildAuthoredMapInput(authored, route, &mapInput)) {
            return Out::Failure(std::move(*inputError));
        }
        Out built = impl_->Build(mapInput, route, identity,
                                 !authored.decoration, authored.mood,
                                 authored.name, std::string());
        // Authored scenes keep the car at the origin, as in the sandbox.
        if (built) built.Value().hasStart = false;
        return built;
    } catch (const std::bad_alloc &) {
        return Out::Failure(LoaderError(
                PhysicsSandboxErrorCode::AllocationFailed,
                "allocation failed while loading an authored scene"));
    } catch (...) {
        return Out::Failure(LoaderError(
                PhysicsSandboxErrorCode::UnexpectedFailure,
                "unexpected authored scene loading failure"));
    }
}

}  // namespace forevervalidator::experimental
