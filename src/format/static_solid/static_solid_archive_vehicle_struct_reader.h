#ifndef TMNF_STATIC_SOLID_ARCHIVE_VEHICLE_STRUCT_READER_H
#define TMNF_STATIC_SOLID_ARCHIVE_VEHICLE_STRUCT_READER_H

#include <array>
#include <cstdint>
#include <map>
#include <vector>

#include "engine/core/engine_types.h"
#include "format/archive/archive_node_reference.h"

class CGameCtnReplayStaticSolidArchiveByteStream;
struct CGameCtnReplayStaticSolidArchiveChunkDispatchContext;

struct CSceneVehicleMaterialGroupArchiveDefinition {
    std::vector<u32> materialIds;
};

struct CSceneVehicleEmitterArchiveDefinition {
    u32 kind = 0u;
    std::array<ArchiveNodeReference, 3u> particleModels{
            ArchiveNodeReference::Invalid(),
            ArchiveNodeReference::Invalid(),
            ArchiveNodeReference::Invalid()};
    std::int32_t materialGroupIndex = -1;
    u32 requiresWheelSliding = 0u;
    u32 requiresAllWheelsSliding = 0u;
    std::int32_t simulationWheelIndex = -1;
    std::int32_t visualTargetIndex = -1;
    u32 sourceValue = 1u;
    u32 eventMode = 0u;
    std::array<float, 12u> frame{
            1.0f, 0.0f, 0.0f,
            0.0f, 1.0f, 0.0f,
            0.0f, 0.0f, 1.0f,
            0.0f, 0.0f, 0.0f};
    std::array<float, 6u> localFreeValues{};
    u32 orientFromHorizontalVelocity = 0u;
    float baseRate = 1.0f;
    std::array<float, 3u> absoluteVelocityRate{};
    float groundedRate = 0.0f;
    std::array<float, 3u> baseDirection{};
    std::array<float, 3u> velocityDirectionScale{};
    std::array<float, 3u> groundedVelocityDirectionScale{};
};

struct CSceneVehicleStructArchiveState {
    u32 visualVehicleCount = 0u;
    int hasVisualVehicleCount = 0;
    std::vector<ArchiveNodeReference> materialGroups;
    std::vector<ArchiveNodeReference> emitters;

    std::map<ArchiveNodeReference::IndexType,
             CSceneVehicleMaterialGroupArchiveDefinition>
            materialGroupDefinitions;
    std::map<ArchiveNodeReference::IndexType,
             CSceneVehicleEmitterArchiveDefinition> emitterDefinitions;

    void Reset();
    int RememberMaterialGroup(
            ArchiveNodeReference node,
            CSceneVehicleMaterialGroupArchiveDefinition definition);
    int RememberEmitter(
            ArchiveNodeReference node,
            const CSceneVehicleEmitterArchiveDefinition &definition);
};

struct CGameCtnReplayStaticSolidArchiveVehicleStructReader {
    static int ParseChunk(
            const CGameCtnReplayStaticSolidArchiveChunkDispatchContext &context,
            u32 classId,
            u32 chunkId);
};

#endif
