#pragma once

#include <optional>
#include <cstddef>

#include "engine/game/replay_vehicle_solid_definition.h"
struct CPlugFilePack;
struct InstalledVehicleAssetGraph;
class MaterialAssetRepository;
class DefaultVehicleSolidArchive {
public:
    static std::optional<ReplayVehicleSolidDefinition> LoadFromPack(
            CPlugFilePack &pack);
    static std::optional<ReplayVehicleSolidDefinition> LoadFromPack(
            CPlugFilePack &pack,
            const InstalledVehicleAssetGraph &assets,
            MaterialAssetRepository *materialAssets = nullptr);
    static std::optional<StaticSolidPrototype> LoadVisualFromBytes(
            const unsigned char *bytes,
            std::size_t byteCount,
            const char *sourceName,
            MaterialAssetRepository *materialAssets = nullptr);
    static std::optional<StaticSolidPrototype> ApplyVisualOverride(
            const StaticSolidPrototype &vehicleVisual,
            const StaticSolidPrototype &skinVisual);
};
