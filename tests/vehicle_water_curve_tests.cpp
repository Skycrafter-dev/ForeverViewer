#include "format/vehicle_tuning/curve_definition.h"
#include "format/vehicle_tuning/curve_catalog.inc"
#include "engine/scene/vehicle_water_source.h"

#include <iostream>
#include <cstring>

int main() {
    GmIso4 asyncLocation;
    asyncLocation.SetIdentity();
    asyncLocation.rotation.SetRow(GmAxis::X, {0.0f, 0.0f, -1.0f});
    asyncLocation.rotation.SetRow(GmAxis::Y, {0.0f, 1.0f, 0.0f});
    asyncLocation.rotation.SetRow(GmAxis::Z, {1.0f, 0.0f, 0.0f});
    asyncLocation.translation = {100.0f, 12.0f, 200.0f};
    const auto origin = VehicleWaterSourceOrigin({1.0f, 2.0f, 3.0f}, asyncLocation, 8.0f);
    if (origin.x != 97.0f || origin.y != 8.1f || origin.z != 201.0f) {
        std::cerr << "water source did not transform the physical COM through its async frame\n";
        return 1;
    }
    // PC3 source-owner-v3: native COM/async frame and emitted origin at 8980.
    const auto real = [](std::uint32_t word) {
        float value;
        std::memcpy(&value, &word, sizeof(value));
        return value;
    };
    asyncLocation.rotation.SetRow(GmAxis::X,
            {real(0x3b7223b9), real(0xbc8dfe51), real(0xbf7ff5b6)});
    asyncLocation.rotation.SetRow(GmAxis::Y,
            {real(0xbb1c1557), real(0x3f7ff5f6), real(0xbc8e10e9)});
    asyncLocation.rotation.SetRow(GmAxis::Z,
            {real(0x3f7fff5e), real(0x3b20421a), real(0x3b6f65fe)});
    asyncLocation.translation = {real(0x43b693d9), real(0x40faa34b), real(0x440c1aef)};
    const auto nativeOrigin = VehicleWaterSourceOrigin(
            {real(0x35880000), real(0x3ee08355), real(0x3e939b34)}, asyncLocation, 8.0f);
    if (nativeOrigin.x != real(0x43b66dfb) ||
        nativeOrigin.y != real(0x4101999a) ||
        nativeOrigin.z != real(0x440c1b12)) {
        std::cerr << "water source differs from the native PC3 emitter words\n";
        return 1;
    }
    std::vector<VehicleTuningCurveRecord> records;
    for (const auto &binding : VehicleTuningCurveBindings) {
        records.push_back({VehicleTuningChunkWord::FromArchiveWord(
                ArchiveChunkIdValue(binding.chunkId)), binding.nodRefIndex,
                0u, {{0.0f, 16.0f}}});
    }
    ReplayVehicleTuningDefinition definition;
    if (ApplyVehicleTuningCurves(records, definition) != 0) return 1;
    const auto &curve = definition.curves.waterSplashIntensityFromSpeed;
    if (!curve || curve->keys.size() != 3u ||
            curve->interpolation != ReplayTuningCurveInterpolation::Linear ||
            curve->keys[0].position != 0.0f || curve->keys[0].value != 0.0f ||
            curve->keys[1].position != 30.0f || curve->keys[1].value != 0.0f ||
            curve->keys[2].position != 100.0f || curve->keys[2].value != 1.0f) {
        std::cerr << "water intensity borrowed the acceleration curve\n";
        return 1;
    }
    records.push_back({VehicleTuningChunkWord::FromArchiveWord(
            ArchiveChunkIdValue(VehicleTuningChunkId::WaterResponseAuxCurveRef)),
            0u, 0u, {{0.0f, 0.25f}, {120.0f, 0.75f}}});
    if (ApplyVehicleTuningCurves(records, definition) != 0 ||
            definition.curves.waterSplashIntensityFromSpeed->keys.size() != 2u ||
            definition.curves.waterSplashIntensityFromSpeed->keys[1].value != 0.75f) {
        std::cerr << "legacy water curve did not replace the native default\n";
        return 1;
    }
    return 0;
}
