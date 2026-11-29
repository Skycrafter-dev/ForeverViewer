#include "format/static_solid/static_solid_archive_vehicle_struct_reader.h"

#include "format/archive/archive_class_ids.h"
#include "format/static_solid/static_solid_archive_byte_stream.h"
#include "format/static_solid/static_solid_archive_chunk_dispatcher.h"
#include "format/static_solid/static_solid_archive_cmwid_state.h"
#include "format/static_solid/static_solid_archive_primitive_reader.h"
#include "format/static_solid/static_solid_archive_scene_payloads.h"
#include "format/vehicle_tuning/default_vehicle_archive_schema.h"
#include <new>

namespace {

constexpr u32 VehicleStructArrayCountLimit = 0x100000u;

int ReadCount(CGameCtnReplayStaticSolidArchiveByteStream *byteStream,
              u32 *countOut) {
    return byteStream != nullptr && countOut != nullptr &&
           byteStream->ReadU32(countOut) &&
           *countOut <= VehicleStructArrayCountLimit;
}

int ReadNodeRefBuffer(
        CGameCtnReplayStaticSolidArchiveByteStream *byteStream,
        CGameCtnReplayStaticSolidArchiveNodeRefReader *nodeRefs,
        std::vector<ArchiveNodeReference> *refsOut) {
    u32 reservedWord = 0u;
    u32 count = 0u;
    if (byteStream == nullptr || !byteStream->ReadU32(&reservedWord) ||
        !ReadCount(byteStream, &count) || nodeRefs == nullptr ||
        refsOut == nullptr) {
        return 0;
    }
    try {
        refsOut->clear();
        refsOut->reserve(count);
        for (u32 i = 0u; i < count; ++i) {
            ArchiveNodeReference ref = ArchiveNodeReference::Invalid();
            if (!nodeRefs->ReadNodeRef(&ref) || ref.IsDeferred()) {
                return 0;
            }
            refsOut->push_back(ref);
        }
    } catch (const std::bad_alloc &) {
        refsOut->clear();
        return 0;
    }
    return 1;
}

int ReadVisualId(
        CGameCtnReplayStaticSolidArchiveByteStream *byteStream,
        CGameCtnReplayStaticSolidArchiveCMwIdState *cmwIdState) {
    u32 flag = 0u;
    return byteStream != nullptr && cmwIdState != nullptr &&
           cmwIdState->ReadSkip(*byteStream) &&
           byteStream->ReadBool(&flag);
}

int ReadVisualArms(
        CGameCtnReplayStaticSolidArchiveByteStream *byteStream,
        CGameCtnReplayStaticSolidArchiveCMwIdState *cmwIdState,
        u32 visualVehicleCount) {
    for (u32 vehicleIndex = 0u;
         vehicleIndex < visualVehicleCount;
         ++vehicleIndex) {
        u32 armCount = 0u;
        if (!ReadCount(byteStream, &armCount)) {
            return 0;
        }
        for (u32 armIndex = 0u; armIndex < armCount; ++armIndex) {
            if (!ReadVisualId(byteStream, cmwIdState) ||
                !ReadVisualId(byteStream, cmwIdState) ||
                !ReadVisualId(byteStream, cmwIdState) ||
                !byteStream->Skip(3u * sizeof(u32))) {
                return 0;
            }
        }
    }
    return 1;
}

int ReadVisualLights(
        CGameCtnReplayStaticSolidArchiveByteStream *byteStream,
        CGameCtnReplayStaticSolidArchiveCMwIdState *cmwIdState,
        u32 visualVehicleCount) {
    for (u32 vehicleIndex = 0u;
         vehicleIndex < visualVehicleCount;
         ++vehicleIndex) {
        u32 lightCount = 0u;
        if (!ReadCount(byteStream, &lightCount)) {
            return 0;
        }
        for (u32 lightIndex = 0u; lightIndex < lightCount; ++lightIndex) {
            if (!ReadVisualId(byteStream, cmwIdState) ||
                !byteStream->Skip(sizeof(u32))) {
                return 0;
            }
        }
    }
    return 1;
}

int ReadVisualWheels(
        CGameCtnReplayStaticSolidArchiveByteStream *byteStream,
        CGameCtnReplayStaticSolidArchiveCMwIdState *cmwIdState,
        u32 visualVehicleCount) {
    for (u32 vehicleIndex = 0u;
         vehicleIndex < visualVehicleCount;
         ++vehicleIndex) {
        u32 wheelCount = 0u;
        if (!ReadCount(byteStream, &wheelCount)) {
            return 0;
        }
        for (u32 wheelIndex = 0u; wheelIndex < wheelCount; ++wheelIndex) {
            for (u32 visualIdIndex = 0u;
                 visualIdIndex < 4u;
                 ++visualIdIndex) {
                if (!ReadVisualId(byteStream, cmwIdState)) {
                    return 0;
                }
            }
            if (!byteStream->Skip(2u * sizeof(u32))) {
                return 0;
            }
        }
    }
    return 1;
}

int ReadVisualVehicleIds(
        CGameCtnReplayStaticSolidArchiveByteStream *byteStream,
        CGameCtnReplayStaticSolidArchiveCMwIdState *cmwIdState,
        u32 visualVehicleCount) {
    for (u32 vehicleIndex = 0u;
         vehicleIndex < visualVehicleCount;
         ++vehicleIndex) {
        for (u32 visualIdIndex = 0u;
             visualIdIndex < 4u;
             ++visualIdIndex) {
            if (!ReadVisualId(byteStream, cmwIdState)) {
                return 0;
            }
        }
        if (!byteStream->Skip(sizeof(u32))) {
            return 0;
        }
    }
    return 1;
}

int ReadCSceneVehicleStructArchiveChunk(
        const CGameCtnReplayStaticSolidArchiveChunkDispatchContext &context,
        u32 chunkId) {
    if (context.byteStream == nullptr || context.cmwIdState == nullptr ||
        context.nodeRefs == nullptr || context.vehicleStructState == nullptr) {
        return 0;
    }
    CSceneVehicleStructArchiveState &state = *context.vehicleStructState;
    switch (chunkId) {
        case ArchiveChunkIdValue(
                CSceneVehicleStructArchiveChunkId::SimulationWheelBuffer): {
            u32 wheelCount = 0u;
            if (!ReadCount(context.byteStream, &wheelCount)) {
                return 0;
            }
            for (u32 wheelIndex = 0u;
                 wheelIndex < wheelCount;
                 ++wheelIndex) {
                u32 firstFlag = 0u;
                u32 secondFlag = 0u;
                if (!context.byteStream->ReadBool(&firstFlag) ||
                    !context.byteStream->ReadBool(&secondFlag) ||
                    !context.cmwIdState->ReadSkip(*context.byteStream)) {
                    return 0;
                }
            }
            return 1;
        }
        case ArchiveChunkIdValue(
                CSceneVehicleStructArchiveChunkId::VisualVehicleCount):
            state.hasVisualVehicleCount =
                    ReadCount(context.byteStream, &state.visualVehicleCount);
            return state.hasVisualVehicleCount;
        case ArchiveChunkIdValue(
                CSceneVehicleStructArchiveChunkId::VisualArms):
            return state.hasVisualVehicleCount &&
                   ReadVisualArms(context.byteStream,
                                  context.cmwIdState,
                                  state.visualVehicleCount);
        case ArchiveChunkIdValue(
                CSceneVehicleStructArchiveChunkId::VisualLights):
            return state.hasVisualVehicleCount &&
                   ReadVisualLights(context.byteStream,
                                    context.cmwIdState,
                                    state.visualVehicleCount);
        case ArchiveChunkIdValue(
                CSceneVehicleStructArchiveChunkId::VisualWheels):
            return state.hasVisualVehicleCount &&
                   ReadVisualWheels(context.byteStream,
                                    context.cmwIdState,
                                    state.visualVehicleCount);
        case ArchiveChunkIdValue(
                CSceneVehicleStructArchiveChunkId::VisualIds):
            return state.hasVisualVehicleCount &&
                   ReadVisualVehicleIds(context.byteStream,
                                        context.cmwIdState,
                                        state.visualVehicleCount);
        case ArchiveChunkIdValue(
                CSceneVehicleStructArchiveChunkId::VehicleMaterialGroups):
            return ReadNodeRefBuffer(context.byteStream,
                                     context.nodeRefs,
                                     &state.materialGroups);
        case ArchiveChunkIdValue(
                CSceneVehicleStructArchiveChunkId::VehicleEmitters):
            return ReadNodeRefBuffer(context.byteStream,
                                     context.nodeRefs,
                                     &state.emitters);
        case ArchiveChunkIdValue(
                CSceneVehicleStructArchiveChunkId::FeedbackCurves):
            return context.nodeRefs->ReadNodPtr(nullptr) &&
                   context.nodeRefs->ReadNodPtr(nullptr) &&
                   context.nodeRefs->ReadNodPtr(nullptr);
        default:
            return 0;
    }
}

int ReadCSceneVehicleMaterialGroupArchiveChunk(
        const CGameCtnReplayStaticSolidArchiveChunkDispatchContext &context,
        u32 chunkId) {
    if (context.byteStream == nullptr ||
        context.vehicleStructState == nullptr ||
        !context.currentArchiveNode.IsValid() ||
        chunkId != ArchiveChunkIdValue(
                           CSceneVehicleMaterialGroupArchiveChunkId::Root)) {
        return 0;
    }
    u32 count = 0u;
    CSceneVehicleMaterialGroupArchiveDefinition definition;
    if (!ReadCount(context.byteStream, &count)) {
        return 0;
    }
    try {
        definition.materialIds.resize(count);
    } catch (const std::bad_alloc &) {
        return 0;
    }
    for (u32 &materialId : definition.materialIds) {
        if (!context.byteStream->ReadU32(&materialId)) {
            return 0;
        }
    }
    return context.vehicleStructState->RememberMaterialGroup(
            context.currentArchiveNode, std::move(definition));
}

int ReadCSceneVehicleEmitterArchiveChunk(
        const CGameCtnReplayStaticSolidArchiveChunkDispatchContext &context,
        u32 chunkId) {
    if (context.byteStream == nullptr || context.nodeRefs == nullptr ||
        context.vehicleStructState == nullptr ||
        !context.currentArchiveNode.IsValid()) {
        return 0;
    }
    CSceneVehicleEmitterArchiveDefinition definition;
    const auto existing = context.vehicleStructState->emitterDefinitions.find(
            context.currentArchiveNode.Index());
    if (existing != context.vehicleStructState->emitterDefinitions.end()) {
        definition = existing->second;
    }
    u32 flag = 0u;
    switch (chunkId) {
        case ArchiveChunkIdValue(
                CSceneVehicleEmitterArchiveChunkId::Chunk002):
            if (!context.byteStream->ReadBool(&flag)) {
                return 0;
            }
            definition.orientFromHorizontalVelocity = flag;
            break;
        case ArchiveChunkIdValue(
                CSceneVehicleEmitterArchiveChunkId::Chunk005):
            if (!context.byteStream->ReadBool(&flag)) {
                return 0;
            }
            definition.requiresAllWheelsSliding = flag;
            break;
        case ArchiveChunkIdValue(
                CSceneVehicleEmitterArchiveChunkId::Chunk003):
            for (float &value : definition.localFreeValues) {
                if (!context.byteStream->ReadF32(&value)) {
                    return 0;
                }
            }
            break;
        case ArchiveChunkIdValue(
                CSceneVehicleEmitterArchiveChunkId::Chunk004): {
            u32 materialGroupIndex = 0u;
            u32 simulationWheelIndex = 0u;
            u32 visualTargetIndex = 0u;
            if (!context.byteStream->ReadU32(&definition.kind)) {
                return 0;
            }
            for (ArchiveNodeReference &model : definition.particleModels) {
                if (!context.nodeRefs->ReadNodeRef(&model) ||
                    model.IsDeferred()) {
                    return 0;
                }
            }
            if (!context.byteStream->ReadU32(&simulationWheelIndex) ||
                !context.byteStream->ReadU32(&visualTargetIndex) ||
                !context.byteStream->ReadU32(&materialGroupIndex) ||
                !context.byteStream->ReadBool(
                        &definition.requiresWheelSliding) ||
                !context.byteStream->ReadBool(&definition.sourceValue) ||
                !context.byteStream->ReadBool(&definition.eventMode) ||
                !CGameCtnReplayStaticSolidArchivePrimitiveReader::ReadIso4(
                        context.byteStream, definition.frame.data())) {
                return 0;
            }
            definition.materialGroupIndex =
                    static_cast<std::int32_t>(materialGroupIndex);
            definition.simulationWheelIndex =
                    static_cast<std::int32_t>(simulationWheelIndex);
            definition.visualTargetIndex =
                    static_cast<std::int32_t>(visualTargetIndex);
            if (!context.byteStream->ReadF32(&definition.baseRate)) {
                return 0;
            }
            for (float &value : definition.absoluteVelocityRate) {
                if (!context.byteStream->ReadF32(&value)) return 0;
            }
            if (!context.byteStream->ReadF32(&definition.groundedRate)) {
                return 0;
            }
            for (float &value : definition.baseDirection) {
                if (!context.byteStream->ReadF32(&value)) return 0;
            }
            for (float &value : definition.velocityDirectionScale) {
                if (!context.byteStream->ReadF32(&value)) return 0;
            }
            for (float &value : definition.groundedVelocityDirectionScale) {
                if (!context.byteStream->ReadF32(&value)) return 0;
            }
            break;
        }
        default:
            return 0;
    }
    return context.vehicleStructState->RememberEmitter(
            context.currentArchiveNode, definition);
}

}  // namespace

void CSceneVehicleStructArchiveState::Reset() {
    *this = CSceneVehicleStructArchiveState{};
}

int CSceneVehicleStructArchiveState::RememberMaterialGroup(
        ArchiveNodeReference node,
        CSceneVehicleMaterialGroupArchiveDefinition definition) {
    if (!node.IsValid()) return 0;
    try {
        materialGroupDefinitions.insert_or_assign(node.Index(),
                                                  std::move(definition));
        return 1;
    } catch (const std::bad_alloc &) {
        return 0;
    }
}

int CSceneVehicleStructArchiveState::RememberEmitter(
        ArchiveNodeReference node,
        const CSceneVehicleEmitterArchiveDefinition &definition) {
    if (!node.IsValid()) return 0;
    try {
        emitterDefinitions.insert_or_assign(node.Index(), definition);
        return 1;
    } catch (const std::bad_alloc &) {
        return 0;
    }
}

int CGameCtnReplayStaticSolidArchiveVehicleStructReader::ParseChunk(
        const CGameCtnReplayStaticSolidArchiveChunkDispatchContext &context,
        u32 classId,
        u32 chunkId) {
    switch (classId) {
        case TMNF_CLASS_CSceneVehicleStruct:
            return ReadCSceneVehicleStructArchiveChunk(context, chunkId);
        case TMNF_CLASS_CSceneVehicleMaterialGroup:
            return ReadCSceneVehicleMaterialGroupArchiveChunk(context, chunkId);
        case TMNF_CLASS_CSceneVehicleEmitter:
            return ReadCSceneVehicleEmitterArchiveChunk(context, chunkId);
        default:
            return 0;
    }
}
