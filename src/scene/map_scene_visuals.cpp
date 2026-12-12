#include "scene/map_scene_visuals.h"

#include <memory>
#include <string>
#include <utility>

#include "engine/rendering/plug_material.h"
#include "format/materials/fixed_advertising_archive.h"
#include "format/pack/installed/plug_file_pack.h"
#include "format/static_solid/default_vehicle_solid_archive.h"

namespace forevervalidator::experimental {

namespace {

PhysicsSandboxError SceneError(
        PhysicsSandboxErrorCode code,
        const char *diagnostic,
        ValidationError validationError = {}) {
    PhysicsSandboxError error;
    error.code = code;
    error.validationError = std::move(validationError);
    error.diagnostic = diagnostic == nullptr ? "" : diagnostic;
    return error;
}

}  // namespace

// Static scene options shared by replay and caller-authored scenes.
std::optional<PhysicsSandboxError> PrepareSandboxSceneOptions(
        ValidationState &validationState,
        const PhysicsSandboxOptions &options,
        const ReplayIdentity &identity,
        StaticSceneBuildOptions &sceneOptions) {
    sceneOptions.treeAlwaysHighQuality = options.treeAlwaysHighQuality;
    sceneOptions.advertisingOcclusionQueriesSupported =
            options.advertisingOcclusionQueriesSupported;
    if (options.fixedAdvertisingEnabled) {
        auto installed = PrepareInstalledPack(validationState, "Game", identity);
        if (!installed) {
            return SceneError(
                    PhysicsSandboxErrorCode::MapLoadingFailed,
                    "fixed advertising pack could not be loaded",
                    std::move(installed).Error());
        }
        CPlugFilePack pack;
        ByteBuffer archive;
        constexpr char path[] = "Interface\\Advertising\\United.GameAdvertisement.Gbx";
        char selected[1024]{};
        std::optional<FixedAdvertisingDefinition> advertising;
        if (pack.OpenShared(installed.Value()->bytes.owner,
                            installed.Value()->bytes.data,
                            installed.Value()->bytes.size,
                                *validationState.packKeys, "Game") &&
            pack.SelectedPathForPlainRef(path, selected, sizeof selected) &&
            pack.ExtractPath(selected, &archive)) {
            advertising = DecodeFixedAdvertisingArchive(archive.Data(), archive.Size(), path);
        }
        if (!advertising) {
            return SceneError(
                    PhysicsSandboxErrorCode::MapLoadingFailed,
                    "United fixed advertising archive could not be decoded");
        }
        sceneOptions.fixedAdvertising =
                std::make_shared<const FixedAdvertisingDefinition>(std::move(*advertising));
    }
    return std::nullopt;
}

// Installs the presentation vehicle (and optional replay ghost) visuals.
std::optional<PhysicsSandboxError> InstallSandboxVehicleVisuals(
        const PhysicsSandboxOptions &options,
        const PreparedAssets &prepared,
        MapSceneSink &session) {
    ReplayVehicleSolidDefinition presentationSolid =
            prepared.vehicleSources->solid;
    ReplayVehicleSourceDefinition presentationVehicle =
            prepared.vehicleSources->vehicle;
    for (VehicleParticleModelAssetDefinition &model :
         presentationVehicle.particleModels) {
        for (VehicleParticleTypeDefinition &type :
             model.model.particleTypes) {
            if (type.materialPath.empty()) continue;
            std::optional<ResolvedMaterialDefinition> resolved =
                    prepared.mapAssets->ResolveMaterialPath(
                            type.materialPath);
            const std::size_t mediaOffset =
                    type.materialPath.find("\\Media\\");
            std::string vehicleMaterialPath;
            if (!resolved && mediaOffset != std::string::npos) {
                vehicleMaterialPath = "Vehicles" +
                        type.materialPath.substr(mediaOffset);
                resolved = prepared.mapAssets->
                        ResolveMaterialPath(vehicleMaterialPath);
            }
            if (!resolved && prepared.decorationAssets !=
                                     prepared.mapAssets) {
                resolved = prepared.decorationAssets->
                        ResolveMaterialPath(type.materialPath);
                if (!resolved && !vehicleMaterialPath.empty()) {
                    resolved = prepared.decorationAssets->
                            ResolveMaterialPath(vehicleMaterialPath);
                }
            }
            if (!resolved &&
                prepared.vehicleMaterialAssets != nullptr) {
                resolved = prepared.vehicleMaterialAssets->
                        ResolveMaterialPath(type.materialPath);
                if (!resolved && !vehicleMaterialPath.empty()) {
                    resolved = prepared.vehicleMaterialAssets->
                            ResolveMaterialPath(vehicleMaterialPath);
                }
            }
            if (!resolved) {
                const std::string diagnostic =
                        "installed particle material could not be "
                        "resolved: " + type.materialPath;
                return SceneError(
                        PhysicsSandboxErrorCode::MapLoadingFailed,
                        diagnostic.c_str());
            }
            type.material = std::make_shared<CPlugMaterial>();
            resolved->material.surface.ApplyTo(*type.material);
            type.material->SetReplayRenderDefinition(
                    resolved->material.render);
        }
    }
    // The underground environment's materials (resolved as the particle
    // materials are; under the vehicle media folder by file name when the
    // mobil's reference folder does not resolve).
    presentationVehicle.undergroundMaterials.clear();
    for (const std::string &path : presentationVehicle.environmentMaterialPaths[1]) {
        const std::size_t slash = path.find_last_of('\\');
        const std::string vehiclePath = "Vehicles\\Media\\Material\\" +
                (slash == std::string::npos ? path : path.substr(slash + 1u));
        std::optional<ResolvedMaterialDefinition> resolved;
        for (MaterialAssetRepository *assets : {static_cast<MaterialAssetRepository *>(prepared.mapAssets),
                                                static_cast<MaterialAssetRepository *>(prepared.decorationAssets),
                                                prepared.vehicleMaterialAssets}) {
            if (assets == nullptr) continue;
            resolved = assets->ResolveMaterialPath(path);
            if (!resolved) resolved = assets->ResolveMaterialPath(vehiclePath);
            if (resolved) break;
        }
        if (!resolved) {
            presentationVehicle.undergroundMaterials.clear();
            break;
        }
        auto material = std::make_shared<CPlugMaterial>();
        resolved->material.surface.ApplyTo(*material);
        material->SetReplayRenderDefinition(resolved->material.render);
        presentationVehicle.undergroundMaterials.push_back(std::move(material));
    }
    ReplayVehicleSolidDefinition ghostPresentationSolid =
            presentationSolid;
    if (!options.vehicleVisualOverride.empty()) {
        const std::string sourceName =
                options.vehicleVisualOverrideName.empty()
                ? "MainBodyHigh.Solid.Gbx"
                : options.vehicleVisualOverrideName;
        std::optional<StaticSolidPrototype> customVisual =
                DefaultVehicleSolidArchive::LoadVisualFromBytes(
                        options.vehicleVisualOverride.data(),
                        options.vehicleVisualOverride.size(),
                        sourceName.c_str(),
                        prepared.vehicleMaterialAssets);
        if (!customVisual) {
            return SceneError(
                    PhysicsSandboxErrorCode::MapLoadingFailed,
                    "installed vehicle skin solid could not be built");
        }
        std::optional<StaticSolidPrototype> appliedVisual =
                DefaultVehicleSolidArchive::ApplyVisualOverride(
                        presentationSolid.visualPrototype,
                        *customVisual);
        if (!appliedVisual) {
            return SceneError(
                    PhysicsSandboxErrorCode::MapLoadingFailed,
                    "installed vehicle skin geometry could not be applied");
        }
        presentationSolid.visualPrototype = std::move(*appliedVisual);
    }
    if (!session.InstallVehicleVisual(
                presentationSolid,
                presentationVehicle)) {
        return SceneError(
                PhysicsSandboxErrorCode::MapLoadingFailed,
                "sandbox vehicle visual could not be built");
    }
    if (options.enableGhostVehicleVisual) {
        if (options.ghostVehicleVisualOverride.empty()) {
            if (!session.InstallVehicleVisual(
                        ghostPresentationSolid,
                        presentationVehicle)) {
                return SceneError(
                        PhysicsSandboxErrorCode::MapLoadingFailed,
                        "sandbox replay ghost visual could not be built");
            }
        } else {
            const std::string sourceName =
                    options.ghostVehicleVisualOverrideName.empty()
                    ? "MainBodyHigh.Solid.Gbx"
                    : options.ghostVehicleVisualOverrideName;
            std::optional<StaticSolidPrototype> customVisual =
                    DefaultVehicleSolidArchive::LoadVisualFromBytes(
                            options.ghostVehicleVisualOverride.data(),
                            options.ghostVehicleVisualOverride.size(),
                            sourceName.c_str(),
                            prepared.vehicleMaterialAssets);
            if (!customVisual) {
                return SceneError(
                        PhysicsSandboxErrorCode::MapLoadingFailed,
                        "installed replay ghost solid could not be built");
            }
            std::optional<StaticSolidPrototype> appliedVisual =
                    DefaultVehicleSolidArchive::ApplyVisualOverride(
                            ghostPresentationSolid.visualPrototype,
                            *customVisual);
            if (!appliedVisual) {
                return SceneError(
                        PhysicsSandboxErrorCode::MapLoadingFailed,
                        "installed replay ghost geometry could not be applied");
            }
            ghostPresentationSolid.visualPrototype =
                    std::move(*appliedVisual);
            if (!session.InstallVehicleVisual(
                        ghostPresentationSolid,
                        presentationVehicle)) {
                return SceneError(
                        PhysicsSandboxErrorCode::MapLoadingFailed,
                        "sandbox replay ghost visual could not be built");
            }
        }
    }
    return std::nullopt;
}

std::optional<PhysicsSandboxError> BuildAuthoredMapInput(
        const PhysicsSandboxAuthoredScene &authored,
        const ReplayAssetRoute &route,
        CGameCtnReplayMapInput *mapInput) {
    const CGameCtnReplayMapIdentifier collection{
            std::string(route.mapPackName)};
    std::vector<CGameCtnReplayMapInputBlock> blocks;
    blocks.reserve(authored.blocks.size());
    for (const PhysicsSandboxAuthoredBlock &block : authored.blocks) {
        if (block.name.empty() || block.direction > 3u ||
            block.x >= authored.size[0] || block.y >= authored.size[1] ||
            block.z >= authored.size[2]) {
            const std::string diagnostic =
                    "authored block is invalid or outside the map: " +
                    block.name;
            return SceneError(PhysicsSandboxErrorCode::InvalidRequest,
                              diagnostic.c_str());
        }
        blocks.emplace_back(
                CGameCtnReplayBlockPlacementId(
                        static_cast<u32>(blocks.size())),
                CGameCtnReplayMapIdentifier(block.name),
                collection,
                static_cast<ECardinalDir>(block.direction),
                GmNat3{block.x, block.y, block.z},
                BlockPlacementState::Create(
                        block.variant, 0u,
                        block.ground ? BlockMobilFamily::Ground
                                     : BlockMobilFamily::Air,
                        false, false, BlockPlacementSource::Primary));
    }
    if (!CGameCtnReplayMapInput::Create(
                GmNat3{authored.size[0], authored.size[1],
                       authored.size[2]},
                collection,
                CGameCtnReplayMapIdentifier(authored.mood),
                collection,
                CGameCtnReplayMapIdentifier("Nadeo"),
                std::move(blocks),
                mapInput)) {
        return SceneError(PhysicsSandboxErrorCode::AllocationFailed,
                          "authored map input could not be built");
    }
    return std::nullopt;
}

}  // namespace forevervalidator::experimental
