#include "format/vehicle_tuning/vehicle_tuning_archive.h"
#include "format/vehicle_tuning/archive_decoder.h"
#include "format/vehicle_tuning/curve_definition.h"
#include <cstdio>
#include <cstdlib>
#include <new>
std::optional<ReplayVehicleTuningDefinition> VehicleTuningArchive::Decode(
        const std::vector<std::uint8_t> &bytes) {
    if (bytes.empty()) {
        return std::nullopt;
    }

    try {
        VehicleTuningArchiveDocument archive;
        if (archive.Load(bytes) != 0) {
            return std::nullopt;
        }

        std::vector<VehicleTuningScalarChunk> scalarChunks;
        std::vector<TransmissionArray> transmissionArrays;
        std::vector<VehicleTuningCurveRecord> curves;
        const int scalarResult = ReadVehicleTuningScalars(archive, scalarChunks);
        const int transmissionResult =
                ReadVehicleTransmissionArrays(archive, transmissionArrays);
        const int curveResult = ReadVehicleTuningCurves(archive, curves);
        if (scalarResult != 0 || transmissionResult != 0 || curveResult != 0) {
            if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
                std::fprintf(stderr,
                             "vehicle tuning read scalar=%d transmission=%d curve=%d\n",
                             scalarResult, transmissionResult, curveResult);
            }
            return std::nullopt;
        }

        ReplayVehicleTuningDefinition definition;
        const int applyScalarResult =
                ApplyVehicleTuningScalars(scalarChunks, definition);
        const int applyTransmissionResult = ApplyVehicleTransmissionArrays(
                transmissionArrays, definition);
        const int applyCurveResult =
                ApplyVehicleTuningCurves(curves, definition);
        if (applyScalarResult != 0 || applyTransmissionResult != 0 ||
            applyCurveResult != 0) {
            if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
                std::fprintf(stderr,
                             "vehicle tuning apply scalar=%d transmission=%d curve=%d records=%zu\n",
                             applyScalarResult, applyTransmissionResult,
                             applyCurveResult, curves.size());
            }
            return std::nullopt;
        }
        return definition;
    } catch (const std::bad_alloc &) {
        return std::nullopt;
    }
}
