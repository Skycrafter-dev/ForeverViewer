#include "scene/scene_assets.h"

#include <new>
#include <optional>
#include <utility>

#include "format/pack/default_vehicle_pack_archive.h"
#include "format/replay/replay_file.h"
#include "format/pack/installed/plug_file_pack.h"
#include "format/static_solid/default_vehicle_solid_archive.h"

namespace forevervalidator {

ValidationError MakeError(
        ValidationErrorCategory category,
        ValidationErrorCode code,
        ValidationStage stage,
        ValidationFailureReason reason,
        const ReplayIdentity &identity,
        const char *diagnostic) {
    ValidationError error;
    error.category = category;
    error.code = code;
    error.stage = stage;
    error.reason = reason;
    error.replay = identity;
    error.diagnostic = diagnostic == nullptr ? "" : diagnostic;
    return error;
}

ValidationError AllocationError(
        ValidationStage stage,
        const ReplayIdentity &identity,
        const char *diagnostic) {
    return MakeError(
            ValidationErrorCategory::Allocation,
            ValidationErrorCode::AllocationFailed,
            stage,
            ValidationFailureReason::AllocationFailed,
            identity,
            diagnostic);
}

namespace {

Result<AssetBytes> LoadRequiredAsset(
        ValidationState &context,
        const char *identifier,
        ValidationFailureReason missingReason,
        const ReplayIdentity &identity,
        SharedAssetBytes *shared = nullptr) {
    const AssetRequest request{identifier, shared};
    Result<AssetBytes> loaded = [&]() -> Result<AssetBytes> {
        try {
            return context.provider(request);
        } catch (const std::bad_alloc &) {
            ValidationError error = AllocationError(
                    ValidationStage::AssetLoading,
                    identity,
                    "allocation failed in asset provider");
            error.relatedAsset = identifier;
            return Result<AssetBytes>::Failure(std::move(error));
        } catch (...) {
            ValidationError error = MakeError(
                    ValidationErrorCategory::Asset,
                    ValidationErrorCode::AssetLoadingFailed,
                    ValidationStage::AssetLoading,
                    ValidationFailureReason::AssetProviderFailed,
                    identity,
                    "asset provider threw an unexpected exception");
            error.relatedAsset = identifier;
            return Result<AssetBytes>::Failure(std::move(error));
        }
    }();
    if (!loaded) {
        ValidationError error = std::move(loaded).Error();
        error.stage = ValidationStage::AssetLoading;
        error.replay = identity;
        if (error.category == ValidationErrorCategory::Internal &&
            error.code == ValidationErrorCode::UnexpectedFailure &&
            error.reason == ValidationFailureReason::UnexpectedFailure) {
            error.category = ValidationErrorCategory::Asset;
            error.code = ValidationErrorCode::AssetLoadingFailed;
            error.reason = ValidationFailureReason::AssetProviderFailed;
        }
        if (error.relatedAsset.empty()) {
            error.relatedAsset = identifier;
        }
        return Result<AssetBytes>::Failure(std::move(error));
    }
    AssetBytes bytes = std::move(loaded).Value();
    if (shared != nullptr && shared->owner != nullptr && shared->size != 0u) {
        return Result<AssetBytes>::Success(std::move(bytes));
    }
    if (shared != nullptr) *shared = {};
    if (bytes.empty()) {
        ValidationError error = MakeError(
                ValidationErrorCategory::Asset,
                ValidationErrorCode::AssetLoadingFailed,
                ValidationStage::AssetLoading,
                missingReason,
                identity,
                "required installed-pack asset is empty or unavailable");
        error.relatedAsset = identifier;
        return Result<AssetBytes>::Failure(std::move(error));
    }
    return Result<AssetBytes>::Success(std::move(bytes));
}

}  // namespace

namespace {

ValidationFailureReason MissingPackReason(std::string_view packName) noexcept {
    return packName == "Stadium"
            ? ValidationFailureReason::StadiumPackMissing
            : ValidationFailureReason::InstalledPackMissing;
}

}  // namespace

namespace {

ValidationFailureReason InvalidPackReason(std::string_view packName) noexcept {
    return packName == "Stadium"
            ? ValidationFailureReason::StadiumPackInvalid
            : ValidationFailureReason::InstalledPackInvalid;
}

}  // namespace

namespace {

Result<InstalledPackKeyCatalog *> PreparePackKeys(
        ValidationState &context,
        const ReplayIdentity &identity) {
    if (context.packKeys != nullptr) {
        return Result<InstalledPackKeyCatalog *>::Success(
                context.packKeys.get());
    }
    Result<AssetBytes> packlist = LoadRequiredAsset(
            context,
            "packlist.dat",
            ValidationFailureReason::PacklistMissing,
            identity);
    if (!packlist) {
        return Result<InstalledPackKeyCatalog *>::Failure(
                std::move(packlist).Error());
    }
    auto keys = std::make_unique<InstalledPackKeyCatalog>();
    context.packlistBytes = std::move(packlist).Value();
    if (!keys->LoadFromMemory(
                context.packlistBytes.data(),
                context.packlistBytes.size())) {
        context.packlistBytes.clear();
        ValidationError error = MakeError(
                ValidationErrorCategory::Asset,
                ValidationErrorCode::AssetLoadingFailed,
                ValidationStage::AssetLoading,
                ValidationFailureReason::InstalledPackInvalid,
                identity,
                "could not authenticate or decode packlist.dat");
        error.relatedAsset = "packlist.dat";
        return Result<InstalledPackKeyCatalog *>::Failure(std::move(error));
    }
    context.packKeys = std::move(keys);
    return Result<InstalledPackKeyCatalog *>::Success(context.packKeys.get());
}

}  // namespace

Result<CachedInstalledPack *> PrepareInstalledPack(
        ValidationState &context,
        std::string_view packName,
        const ReplayIdentity &identity) {
    for (const auto &cached : context.installedPacks) {
        if (cached->packName == packName) {
            return Result<CachedInstalledPack *>::Success(cached.get());
        }
    }

    Result<InstalledPackKeyCatalog *> keyResult =
            PreparePackKeys(context, identity);
    if (!keyResult) {
        return Result<CachedInstalledPack *>::Failure(
                std::move(keyResult).Error());
    }
    try {
        const std::string packNameText(packName);
        const std::string identifier = packNameText + ".pak";
        SharedAssetBytes shared;
        Result<AssetBytes> loaded = LoadRequiredAsset(
                context,
                identifier.c_str(),
                MissingPackReason(packName),
                identity,
                &shared);
        if (!loaded) {
            return Result<CachedInstalledPack *>::Failure(
                    std::move(loaded).Error());
        }
        auto cached = std::make_unique<CachedInstalledPack>();
        cached->packName = packNameText;
        if (shared.owner != nullptr) {
            cached->bytes = std::move(shared);
        } else {
            auto own = std::make_shared<AssetBytes>(std::move(loaded).Value());
            cached->bytes = {own, own->data(), own->size()};
        }
        CPlugFilePack probe;
        if (!probe.OpenShared(
                    cached->bytes.owner,
                    cached->bytes.data,
                    cached->bytes.size,
                    *keyResult.Value(),
                    cached->packName.c_str())) {
            ValidationError error = MakeError(
                    ValidationErrorCategory::Asset,
                    ValidationErrorCode::AssetLoadingFailed,
                    ValidationStage::AssetLoading,
                    InvalidPackReason(packName),
                    identity,
                    "could not decode the selected installed pack");
            error.relatedAsset = identifier;
            return Result<CachedInstalledPack *>::Failure(std::move(error));
        }
        CachedInstalledPack *result = cached.get();
        context.installedPacks.push_back(std::move(cached));
        return Result<CachedInstalledPack *>::Success(result);
    } catch (const std::bad_alloc &) {
        return Result<CachedInstalledPack *>::Failure(AllocationError(
                ValidationStage::AssetLoading,
                identity,
                "allocation failed while caching an installed pack"));
    }
}

namespace {

Result<CachedPackAssets *> PreparePackAssets(
        ValidationState &context,
        std::string_view packName,
        const ReplayIdentity &identity) {
    for (const auto &cached : context.assetRepositories) {
        if (cached->packName == packName) {
            return Result<CachedPackAssets *>::Success(cached.get());
        }
    }
    Result<CachedInstalledPack *> packResult =
            PrepareInstalledPack(context, packName, identity);
    if (!packResult) {
        return Result<CachedPackAssets *>::Failure(
                std::move(packResult).Error());
    }
    try {
        CachedInstalledPack &pack = *packResult.Value();
        auto cached = std::make_unique<CachedPackAssets>();
        cached->packName = pack.packName;
        cached->repository = OpenReplayAssetRepository(
                pack.bytes.owner,
                pack.bytes.data,
                pack.bytes.size,
                *context.packKeys,
                pack.packName.c_str());
        if (!cached->repository) {
            ValidationError error = MakeError(
                    ValidationErrorCategory::Asset,
                    ValidationErrorCode::AssetLoadingFailed,
                    ValidationStage::AssetLoading,
                    ValidationFailureReason::AssetRepositoryUnavailable,
                    identity,
                    "could not create the routed pack asset repository");
            error.relatedAsset = pack.packName + ".pak";
            return Result<CachedPackAssets *>::Failure(std::move(error));
        }
        CachedPackAssets *result = cached.get();
        context.assetRepositories.push_back(std::move(cached));
        return Result<CachedPackAssets *>::Success(result);
    } catch (const std::bad_alloc &) {
        return Result<CachedPackAssets *>::Failure(AllocationError(
                ValidationStage::AssetLoading,
                identity,
                "allocation failed while caching routed pack assets"));
    }
}

}  // namespace

namespace {

Result<CachedVehicleAssets *> PrepareVehicleAssets(
        ValidationState &context,
        ::ReplayVehicleModel vehicleModel,
        std::string_view packName,
        const ReplayIdentity &identity) {
    for (const auto &cached : context.vehicleAssets) {
        if (cached->vehicleModel == vehicleModel &&
            cached->packName == packName) {
            return Result<CachedVehicleAssets *>::Success(cached.get());
        }
    }
    Result<CachedInstalledPack *> packResult =
            PrepareInstalledPack(context, packName, identity);
    if (!packResult) {
        return Result<CachedVehicleAssets *>::Failure(
                std::move(packResult).Error());
    }
    try {
        CachedInstalledPack &installed = *packResult.Value();
        CPlugFilePack pack;
        if (!pack.OpenShared(
                    installed.bytes.owner,
                    installed.bytes.data,
                    installed.bytes.size,
                    *context.packKeys,
                    installed.packName.c_str())) {
            ValidationError error = MakeError(
                    ValidationErrorCategory::Asset,
                    ValidationErrorCode::AssetLoadingFailed,
                    ValidationStage::AssetLoading,
                    InvalidPackReason(packName),
                    identity,
                    "could not reopen the routed vehicle pack");
            error.relatedAsset = installed.packName + ".pak";
            return Result<CachedVehicleAssets *>::Failure(std::move(error));
        }
        std::optional<InstalledVehicleAssetGraph> assetGraph =
                InstalledVehicleAssetGraph::ResolveFromPack(pack);
        if (!assetGraph.has_value()) {
            ValidationError error = MakeError(
                    ValidationErrorCategory::Asset,
                    ValidationErrorCode::AssetLoadingFailed,
                    ValidationStage::AssetLoading,
                    ValidationFailureReason::DefaultVehicleUnavailable,
                    identity,
                    "could not resolve the routed vehicle asset graph");
            error.relatedAsset = installed.packName + ".pak";
            return Result<CachedVehicleAssets *>::Failure(std::move(error));
        }
        std::optional<DefaultVehiclePackData> vehicle =
                DefaultVehiclePackArchive::LoadFromPack(pack, *assetGraph);
        Result<CachedPackAssets *> vehiclePackAssets =
                PreparePackAssets(context, packName, identity);
        if (!vehiclePackAssets) {
            return Result<CachedVehicleAssets *>::Failure(
                    std::move(vehiclePackAssets).Error());
        }
        std::optional<ReplayVehicleSolidDefinition> solid =
                DefaultVehicleSolidArchive::LoadFromPack(
                        pack,
                        *assetGraph,
                        vehiclePackAssets.Value()->repository.get());
        if (!vehicle.has_value() || !solid.has_value()) {
            ValidationError error = MakeError(
                    ValidationErrorCategory::Asset,
                    ValidationErrorCode::AssetLoadingFailed,
                    ValidationStage::AssetLoading,
                    ValidationFailureReason::DefaultVehicleUnavailable,
                    identity,
                    "could not load the routed vehicle definitions");
            error.relatedAsset = installed.packName + ".pak";
            return Result<CachedVehicleAssets *>::Failure(std::move(error));
        }
        auto cached = std::make_unique<CachedVehicleAssets>();
        cached->packName = installed.packName;
        cached->vehicleModel = vehicleModel;
        cached->assetGraph = std::move(*assetGraph);
        cached->vehicleSources = ReplayVehicleSourceBundle{
                std::move(*solid),
                std::move(vehicle->tuning),
                std::move(vehicle->vehicle)};
        cached->materialAssets =
                vehiclePackAssets.Value()->repository.get();
        if (!cached->vehicleSources.IsComplete()) {
            ValidationError error = MakeError(
                    ValidationErrorCategory::Asset,
                    ValidationErrorCode::AssetLoadingFailed,
                    ValidationStage::AssetLoading,
                    ValidationFailureReason::DefaultVehicleUnavailable,
                    identity,
                    "routed vehicle definitions are incomplete");
            error.relatedAsset = installed.packName + ".pak";
            return Result<CachedVehicleAssets *>::Failure(std::move(error));
        }
        CachedVehicleAssets *result = cached.get();
        context.vehicleAssets.push_back(std::move(cached));
        return Result<CachedVehicleAssets *>::Success(result);
    } catch (const std::bad_alloc &) {
        return Result<CachedVehicleAssets *>::Failure(AllocationError(
                ValidationStage::AssetLoading,
                identity,
                "allocation failed while caching routed vehicle assets"));
    }
}

}  // namespace

Result<PreparedAssets> PrepareAssets(
        ValidationState &context,
        const ReplayAssetRoute &route,
        const ReplayIdentity &identity) {
    Result<CachedPackAssets *> mapResult =
            PreparePackAssets(context, route.mapPackName, identity);
    if (!mapResult) {
        return Result<PreparedAssets>::Failure(std::move(mapResult).Error());
    }
    Result<CachedPackAssets *> decorationResult = PreparePackAssets(
            context, route.decorationPackName, identity);
    if (!decorationResult) {
        return Result<PreparedAssets>::Failure(
                std::move(decorationResult).Error());
    }
    Result<CachedVehicleAssets *> vehicleResult = PrepareVehicleAssets(
            context,
            route.vehicleModel,
            route.vehiclePackName,
            identity);
    if (!vehicleResult) {
        return Result<PreparedAssets>::Failure(
                std::move(vehicleResult).Error());
    }
    return Result<PreparedAssets>::Success(PreparedAssets{
            mapResult.Value()->repository.get(),
            decorationResult.Value()->repository.get(),
            &vehicleResult.Value()->vehicleSources,
            vehicleResult.Value()->materialAssets,
    });
}
bool IsNormalizedAssetIdentifier(std::string_view identifier) noexcept {
    if (identifier.empty() || identifier.front() == '/' ||
        identifier.back() == '/' ||
        identifier.find('\\') != std::string_view::npos ||
        identifier.find('\0') != std::string_view::npos) {
        return false;
    }
    const bool asciiDrivePrefix = identifier.size() >= 2u &&
            ((identifier[0] >= 'A' && identifier[0] <= 'Z') ||
             (identifier[0] >= 'a' && identifier[0] <= 'z')) &&
            identifier[1] == ':';
    if (asciiDrivePrefix) {
        return false;
    }
    std::size_t start = 0u;
    while (start < identifier.size()) {
        const std::size_t end = identifier.find('/', start);
        const std::size_t count =
                (end == std::string_view::npos ? identifier.size() : end) - start;
        if (count == 0u ||
            (count == 1u && identifier[start] == '.') ||
            (count == 2u && identifier[start] == '.' &&
             identifier[start + 1u] == '.')) {
            return false;
        }
        if (end == std::string_view::npos) {
            break;
        }
        start = end + 1u;
    }
    return true;
}

AssetSource::AssetSource(std::unique_ptr<Impl> impl) noexcept
    : impl_(std::move(impl)) {}
AssetSource::AssetSource(AssetSource &&) noexcept = default;
AssetSource &AssetSource::operator=(AssetSource &&) noexcept = default;
AssetSource::~AssetSource() = default;

Result<AssetSource> CreateAssetSource(AssetProvider provider) noexcept {
    try {
        if (!provider) {
            return Result<AssetSource>::Failure(MakeError(
                    ValidationErrorCategory::InvalidInput,
                    ValidationErrorCode::InvalidArgument,
                    ValidationStage::ContextCreation,
                    ValidationFailureReason::InvalidAssetProvider,
                    {},
                    "asset provider is empty"));
        }
        return Result<AssetSource>::Success(AssetSource(
                std::make_unique<AssetSource::Impl>(std::move(provider))));
    } catch (const std::bad_alloc &) {
        return Result<AssetSource>::Failure(AllocationError(
                ValidationStage::ContextCreation, {},
                "allocation failed while creating asset source"));
    } catch (...) {
        return Result<AssetSource>::Failure(MakeError(
                ValidationErrorCategory::Internal,
                ValidationErrorCode::UnexpectedFailure,
                ValidationStage::ContextCreation,
                ValidationFailureReason::UnexpectedFailure,
                {},
                "unexpected asset source creation failure"));
    }
}

MapEnvironment ToPublicMapEnvironment(
        ::ReplayMapEnvironment environment) noexcept {
    switch (environment) {
    case ::ReplayMapEnvironment::Alpine: return MapEnvironment::Alpine;
    case ::ReplayMapEnvironment::Speed: return MapEnvironment::Speed;
    case ::ReplayMapEnvironment::Rally: return MapEnvironment::Rally;
    case ::ReplayMapEnvironment::Island: return MapEnvironment::Island;
    case ::ReplayMapEnvironment::Coast: return MapEnvironment::Coast;
    case ::ReplayMapEnvironment::Bay: return MapEnvironment::Bay;
    case ::ReplayMapEnvironment::Stadium: return MapEnvironment::Stadium;
    case ::ReplayMapEnvironment::Unknown: return MapEnvironment::Unknown;
    }
    return MapEnvironment::Unknown;
}

VehicleModel ToPublicVehicleModel(::ReplayVehicleModel vehicle) noexcept {
    switch (vehicle) {
    case ::ReplayVehicleModel::SnowCar: return VehicleModel::SnowCar;
    case ::ReplayVehicleModel::DesertCar: return VehicleModel::DesertCar;
    case ::ReplayVehicleModel::RallyCar: return VehicleModel::RallyCar;
    case ::ReplayVehicleModel::IslandCar: return VehicleModel::IslandCar;
    case ::ReplayVehicleModel::CoastCar: return VehicleModel::CoastCar;
    case ::ReplayVehicleModel::BayCar: return VehicleModel::BayCar;
    case ::ReplayVehicleModel::StadiumCar: return VehicleModel::StadiumCar;
    case ::ReplayVehicleModel::Unknown: return VehicleModel::Unknown;
    }
    return VehicleModel::Unknown;
}

::ReplayMapEnvironment FromPublicMapEnvironment(
        MapEnvironment environment) noexcept {
    switch (environment) {
    case MapEnvironment::Alpine: return ::ReplayMapEnvironment::Alpine;
    case MapEnvironment::Speed: return ::ReplayMapEnvironment::Speed;
    case MapEnvironment::Rally: return ::ReplayMapEnvironment::Rally;
    case MapEnvironment::Island: return ::ReplayMapEnvironment::Island;
    case MapEnvironment::Coast: return ::ReplayMapEnvironment::Coast;
    case MapEnvironment::Bay: return ::ReplayMapEnvironment::Bay;
    case MapEnvironment::Stadium: return ::ReplayMapEnvironment::Stadium;
    case MapEnvironment::Unknown: return ::ReplayMapEnvironment::Unknown;
    }
    return ::ReplayMapEnvironment::Unknown;
}

::ReplayVehicleModel FromPublicVehicleModel(VehicleModel vehicle) noexcept {
    switch (vehicle) {
    case VehicleModel::SnowCar: return ::ReplayVehicleModel::SnowCar;
    case VehicleModel::DesertCar: return ::ReplayVehicleModel::DesertCar;
    case VehicleModel::RallyCar: return ::ReplayVehicleModel::RallyCar;
    case VehicleModel::IslandCar: return ::ReplayVehicleModel::IslandCar;
    case VehicleModel::CoastCar: return ::ReplayVehicleModel::CoastCar;
    case VehicleModel::BayCar: return ::ReplayVehicleModel::BayCar;
    case VehicleModel::StadiumCar: return ::ReplayVehicleModel::StadiumCar;
    case VehicleModel::Unknown: return ::ReplayVehicleModel::Unknown;
    }
    return ::ReplayVehicleModel::Unknown;
}

ValidationError ReplayRouteError(
        ReplayAssetRouteResult routeResult,
        const ReplayIdentity &identity,
        const ReplayFile &replay) {
    ValidationFailureReason reason = ValidationFailureReason::UnsupportedPlayMode;
    std::string relatedIdentifier;
    switch (routeResult) {
    case ReplayAssetRouteResult::UnsupportedMapEnvironment:
        reason = ValidationFailureReason::UnsupportedMapEnvironmentIdentifier;
        relatedIdentifier = replay.MapInput().DefaultCollectionName();
        break;
    case ReplayAssetRouteResult::UnsupportedDecorationEnvironment:
        reason = ValidationFailureReason::UnsupportedMapEnvironmentIdentifier;
        relatedIdentifier =
                replay.MapInput().DecorationCollection().Name();
        break;
    case ReplayAssetRouteResult::UnsupportedVehicleIdentifier:
        reason = ValidationFailureReason::UnsupportedVehicleIdentifier;
        relatedIdentifier = replay.VehicleIdentifier().id;
        break;
    case ReplayAssetRouteResult::MissingPlayMode:
    case ReplayAssetRouteResult::UnsupportedPlayMode:
        reason = ValidationFailureReason::UnsupportedPlayMode;
        if (replay.ChallengeMetadata().playMode.has_value()) {
            relatedIdentifier = EChallengePlayModeName(
                    *replay.ChallengeMetadata().playMode);
        }
        break;
    case ReplayAssetRouteResult::Success:
    case ReplayAssetRouteResult::MissingOutput:
        reason = ValidationFailureReason::UnexpectedFailure;
        break;
    }
    ValidationError error = MakeError(
            ValidationErrorCategory::Replay,
            ValidationErrorCode::ReplayDecodingFailed,
            ValidationStage::ReplayDecoding,
            reason,
            identity,
            ReplayAssetRouteResultName(routeResult));
    error.relatedAsset = std::move(relatedIdentifier);
    return error;
}

ValidationFailureReason ReplayReadReason(ReplayFileReadError error) {
    switch (error) {
    case ReplayFileReadError::Success: return ValidationFailureReason::None;
    case ReplayFileReadError::InvalidRequest:
        return ValidationFailureReason::ReplayInvalidRequest;
    case ReplayFileReadError::FileReadFailed:
        return ValidationFailureReason::ReplayFileReadFailed;
    case ReplayFileReadError::InvalidContainer:
        return ValidationFailureReason::ReplayInvalidContainer;
    case ReplayFileReadError::AllocationFailed:
        return ValidationFailureReason::AllocationFailed;
    case ReplayFileReadError::RootBodyDecompressionFailed:
        return ValidationFailureReason::ReplayRootBodyDecompressionFailed;
    case ReplayFileReadError::MissingGhostBuffer:
        return ValidationFailureReason::ReplayMissingGhostBuffer;
    case ReplayFileReadError::MissingInputStream:
        return ValidationFailureReason::ReplayMissingInputStream;
    case ReplayFileReadError::TooManyInputActions:
        return ValidationFailureReason::ReplayTooManyInputActions;
    case ReplayFileReadError::InvalidGhostMetadata:
        return ValidationFailureReason::ReplayInvalidGhostMetadata;
    case ReplayFileReadError::InvalidInputHeader:
        return ValidationFailureReason::ReplayInvalidInputHeader;
    case ReplayFileReadError::InvalidInputActions:
        return ValidationFailureReason::ReplayInvalidInputActions;
    case ReplayFileReadError::InvalidInputEventHeader:
        return ValidationFailureReason::ReplayInvalidInputEventHeader;
    case ReplayFileReadError::InvalidInputEvents:
        return ValidationFailureReason::ReplayInvalidInputEvents;
    case ReplayFileReadError::InvalidInputTimeline:
        return ValidationFailureReason::ReplayInvalidInputTimeline;
    case ReplayFileReadError::MissingGhostState:
        return ValidationFailureReason::ReplayMissingGhostState;
    case ReplayFileReadError::GhostStateDecompressionFailed:
        return ValidationFailureReason::ReplayGhostStateDecompressionFailed;
    case ReplayFileReadError::InvalidGhostState:
        return ValidationFailureReason::ReplayInvalidGhostState;
    case ReplayFileReadError::GhostTrajectoryAllocationFailed:
        return ValidationFailureReason::ReplayGhostTrajectoryAllocationFailed;
    case ReplayFileReadError::MissingEmbeddedChallenge:
        return ValidationFailureReason::ReplayMissingEmbeddedChallenge;
    case ReplayFileReadError::InvalidEmbeddedChallenge:
        return ValidationFailureReason::ReplayInvalidEmbeddedChallenge;
    case ReplayFileReadError::InvalidMap:
        return ValidationFailureReason::ReplayInvalidMap;
    }
    return ValidationFailureReason::UnexpectedFailure;
}

ValidationError ReplayDecodeError(
        ReplayFileReadError readError,
        const ReplayIdentity &identity) {
    const bool allocation =
            readError == ReplayFileReadError::AllocationFailed ||
            readError == ReplayFileReadError::GhostTrajectoryAllocationFailed;
    ValidationError error = MakeError(
            allocation ? ValidationErrorCategory::Allocation
                       : ValidationErrorCategory::Replay,
            allocation ? ValidationErrorCode::AllocationFailed
                       : ValidationErrorCode::ReplayDecodingFailed,
            ValidationStage::ReplayDecoding,
            ReplayReadReason(readError),
            identity,
            ReplayFileReadErrorName(readError));
    return error;
}

ValidationFailureReason PreloadReason(ReplayChallengePreloadResult result) {
    switch (result) {
    case ReplayChallengePreloadResult::Success:
        return ValidationFailureReason::None;
    case ReplayChallengePreloadResult::InvalidRequest:
        return ValidationFailureReason::ChallengeInvalidRequest;
    case ReplayChallengePreloadResult::AllocationFailed:
        return ValidationFailureReason::AllocationFailed;
    case ReplayChallengePreloadResult::WaterDefinitionFailed:
        return ValidationFailureReason::ChallengeWaterDefinitionFailed;
    case ReplayChallengePreloadResult::SceneDefinitionFailed:
        return ValidationFailureReason::ChallengeSceneDefinitionFailed;
    case ReplayChallengePreloadResult::ChallengeConstructionFailed:
        return ValidationFailureReason::ChallengeConstructionFailed;
    case ReplayChallengePreloadResult::StaticSceneFailed:
        return ValidationFailureReason::ChallengeStaticSceneFailed;
    }
    return ValidationFailureReason::UnexpectedFailure;
}

ValidationError PreloadError(
        ReplayChallengePreloadResult result,
        const ReplayIdentity &identity) {
    const bool allocation =
            result == ReplayChallengePreloadResult::AllocationFailed;
    return MakeError(
            allocation ? ValidationErrorCategory::Allocation
                       : ValidationErrorCategory::Simulation,
            allocation ? ValidationErrorCode::AllocationFailed
                       : ValidationErrorCode::ChallengePreloadFailed,
            result == ReplayChallengePreloadResult::ChallengeConstructionFailed
                    ? ValidationStage::MapConstruction
                    : ValidationStage::ChallengePreload,
            PreloadReason(result),
            identity,
            "replay challenge preload failed");
}

}  // namespace forevervalidator
