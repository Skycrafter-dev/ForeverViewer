#ifndef FOREVERVIEWER_SCENE_SCENE_ASSETS_H
#define FOREVERVIEWER_SCENE_SCENE_ASSETS_H

// Installed-pack assets behind an AssetSource: pack keys, decoded packs,
// asset repositories and vehicle definitions, cached per source. Shared by
// map scene loading and validation; nothing here simulates.

#include <forevervalidator/validation.h>

#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "format/assets/replay_asset_repository.h"
#include "format/pack/installed/installed_pack_key_catalog.h"
#include "format/pack/installed_vehicle_asset_graph.h"
#include "format/pack/replay_vehicle_source_bundle.h"
#include "format/replay/replay_file.h"
#include "scene/map_scene_preload.h"
#include "scene/replay_asset_route.h"

namespace forevervalidator {

struct CachedInstalledPack {
    std::string packName;
    // The pack file, shared with the provider when it offers it.
    SharedAssetBytes bytes;
};

struct CachedPackAssets {
    std::string packName;
    std::unique_ptr<ReplayAssetRepository> repository;
};

struct CachedVehicleAssets {
    std::string packName;
    ::ReplayVehicleModel vehicleModel = ::ReplayVehicleModel::Unknown;
    InstalledVehicleAssetGraph assetGraph;
    ReplayVehicleSourceBundle vehicleSources;
    MaterialAssetRepository *materialAssets = nullptr;
};

struct PreparedAssets {
    ReplayAssetRepository *mapAssets = nullptr;
    ReplayAssetRepository *decorationAssets = nullptr;
    const ReplayVehicleSourceBundle *vehicleSources = nullptr;
    MaterialAssetRepository *vehicleMaterialAssets = nullptr;
};

struct ValidationState {
    explicit ValidationState(AssetProvider value)
        : provider(std::move(value)) {}

    AssetProvider provider;
    AssetBytes packlistBytes;
    std::unique_ptr<InstalledPackKeyCatalog> packKeys;
    std::vector<std::unique_ptr<CachedInstalledPack>> installedPacks;
    std::vector<std::unique_ptr<CachedPackAssets>> assetRepositories;
    std::vector<std::unique_ptr<CachedVehicleAssets>> vehicleAssets;
};


struct AssetSource::Impl {
    explicit Impl(AssetProvider value) : provider(std::move(value)) {}
    AssetProvider provider;
};

namespace detail {

struct PhysicsSandboxAssetSourceAccess {
    static AssetProvider Take(AssetSource &source) {
        if (source.impl_ == nullptr) {
            return {};
        }
        AssetProvider provider = std::move(source.impl_->provider);
        source.impl_.reset();
        return provider;
    }
};

}  // namespace detail

ValidationError MakeError(
        ValidationErrorCategory category,
        ValidationErrorCode code,
        ValidationStage stage,
        ValidationFailureReason reason,
        const ReplayIdentity &identity,
        const char *diagnostic);

ValidationError AllocationError(
        ValidationStage stage,
        const ReplayIdentity &identity,
        const char *diagnostic);

Result<CachedInstalledPack *> PrepareInstalledPack(
        ValidationState &context,
        std::string_view packName,
        const ReplayIdentity &identity);

MapEnvironment ToPublicMapEnvironment(
        ::ReplayMapEnvironment environment) noexcept;
VehicleModel ToPublicVehicleModel(::ReplayVehicleModel vehicle) noexcept;
::ReplayMapEnvironment FromPublicMapEnvironment(
        MapEnvironment environment) noexcept;
::ReplayVehicleModel FromPublicVehicleModel(VehicleModel vehicle) noexcept;

ValidationError ReplayRouteError(
        ReplayAssetRouteResult result,
        const ReplayIdentity &identity,
        const ReplayFile &replay);
ValidationError ReplayDecodeError(ReplayFileReadError error,
                                  const ReplayIdentity &identity);
ValidationError PreloadError(ReplayChallengePreloadResult result,
                             const ReplayIdentity &identity);

Result<PreparedAssets> PrepareAssets(
        ValidationState &context,
        const ReplayAssetRoute &route,
        const ReplayIdentity &identity);

}  // namespace forevervalidator

#endif
