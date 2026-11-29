#include "format/static_solid/static_solid_archive_payload_stream.h"
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <vector>

#include "format/archive/classic_buffer_crypted.h"
#include "format/archive/classic_archive_chunk_info.h"
#include "format/archive/scene_object_archive_chunk_ids.h"
#include "format/pack/installed/scene_descriptor_folder_paths.h"
#include "format/pack/installed/plug_file_pack.h"
#include "format/materials/material_render_archive_decoder.h"
#include "format/static_solid/static_solid_archive_byte_stream.h"
#include "format/static_solid/static_solid_archive_animation_motion_reader.h"
#include "format/static_solid/static_solid_archive_bitmap_reader.h"
#include "format/static_solid/static_solid_archive_chunk_dispatcher.h"
#include "format/static_solid/static_solid_archive_class_info.h"
#include "format/static_solid/static_solid_archive_cmwid_state.h"
#include "format/static_solid/static_solid_archive_decode_progress.h"
#include "format/static_solid/static_solid_archive_feedback.h"
#include "format/static_solid/static_solid_archive_graph_writer.h"
#include "format/static_solid/static_solid_archive_node_ref_reader.h"
#include "format/static_solid/static_solid_archive_node_graph.h"
#include "format/static_solid/static_solid_archive_root_reader.h"
#include "format/static_solid/static_solid_archive_stream_roles.h"
#include "format/static_solid/static_solid_archive_visual_provider_state.h"
#include "format/static_solid/static_solid_archive_vehicle_struct_reader.h"
#include "format/static_solid/static_solid_archive_particle_reader.h"
#include "format/static_solid/static_solid_archive_scene_traffic_graph_reader.h"
#include "format/static_solid/static_solid_descriptor_dependency_queue.h"
#include "format/static_solid/static_solid_external_node_paths.h"
#include "format/archive/tmnf_archive_ids.h"
#include "engine/game/replay_vehicle_source_definition.h"
#include "engine/rendering/plug_material.h"
static constexpr size_t StaticSolidArchiveSharedNameCacheCapacity = 128u;

namespace {

int RequiresCompleteArchiveSemantics(u32 classId) {
    return classId == TMNF_CLASS_CPlugMaterial ||
           classId == TMNF_CLASS_CPlugMaterialCustom ||
           classId == TMNF_CLASS_CPlugShaderApply ||
           classId == TMNF_CLASS_CPlugShaderPass ||
           classId == TMNF_CLASS_CPlugBitmapApply ||
           classId == TMNF_CLASS_CPlugBitmap ||
           classId == TMNF_CLASS_CPlugBitmapRenderLightOcc ||
           classId == TMNF_CLASS_CPlugBitmapRenderLightFromMap ||
           classId == TMNF_CLASS_CPlugBitmapRenderCamera ||
           classId == TMNF_CLASS_CPlugBitmapRenderSub ||
           classId == TMNF_CLASS_CPlugBitmapRenderWater ||
           classId == TMNF_CLASS_CFuncEnvelope ||
           classId == TMNF_CLASS_CFuncColorGradient ||
           classId == TMNF_CLASS_CFuncWeather ||
           classId == TMNF_CLASS_CFuncClouds ||
           classId == TMNF_CLASS_CMotionManagerWeathers ||
           classId == TMNF_CLASS_CMotionParticleType ||
           classId == TMNF_CLASS_CMotionParticleEmitterModel ||
           classId == TMNF_CLASS_CGameCtnDecorationMood ||
           classId == TMNF_CLASS_CHmsAmbientOcc ||
           classId == TMNF_CLASS_CGameAdvertising ||
           classId == TMNF_CLASS_CGameInterface;
}

}  // namespace

class StaticSolidArchiveStream :
        public CGameCtnReplayStaticSolidArchiveNodeRefReader,
        public CGameCtnReplayStaticSolidArchiveFeedbackSink,
        public CGameCtnReplayStaticSolidArchiveEmbeddedNodeParser,
        public CGameCtnReplayStaticSolidArchiveNodeParser {
public:
    friend class CGameCtnReplayStaticSolidArchivePayloadReader;

    int OpenDecodedPayload(
            const StaticSolidArchivePayload *payloadAsset,
            const unsigned char *decodedBytes,
            u32 decodedByteCount,
            StaticSolidArchiveLoadSession *store,
            CGameCtnReplayArchiveStaticModelCollection *archiveModelsIn,
            StaticSolidArchiveId selectedPayload);
    int OpenEncryptedFeedbackPayload(
            const StaticSolidArchivePayload *payloadAsset,
            CClassicBufferCrypted *reader,
            unsigned char *decodedBytes,
            StaticSolidArchiveLoadSession *store,
            CGameCtnReplayArchiveStaticModelCollection *archiveModelsIn,
            StaticSolidArchiveId selectedPayload);
    int ParseDecodedExternalRefDependencies(
            u32 decodedByteCount,
            CGameCtnReplayStaticSolidDescriptorDependencyQueue *dependencyQueue);
    int ParseEncryptedPayloadToEnd(
            u32 maxPayloadByteCount,
            CGameCtnReplayStaticSolidDecodedPayload *decoded,
            CGameCtnReplayStaticSolidArchiveDecodeStats *statsOut);
    int ParseDecodedPayloadToEnd(
            u32 decodedByteCount,
            CGameCtnReplayStaticSolidArchiveDecodeStats *statsOut);
    int ParseEncryptedReferenceTableHeader(
            u32 maxPayloadByteCount,
            CGameCtnReplayStaticSolidDecodedPayload *decoded);
private:
    CGameCtnReplayStaticSolidArchiveByteStream byteStream;
    StaticSolidArchiveLoadSession *materialStore = nullptr;
    CGameCtnReplayArchiveStaticModelCollection *archiveModels = nullptr;
    StaticSolidArchiveId payload =
            StaticSolidArchiveId::Invalid();
    CGameCtnReplayStaticSolidArchiveCMwIdState cmwIdState;
    StaticSolidArchiveVisualState visualProviderState;
    CSceneVehicleStructArchiveState vehicleStructState;
    CSceneTrafficGraphArchiveState trafficGraphState;
    CGameCtnReplayStaticSolidArchiveAnimationMotionState animationMotionState;
    CGameCtnReplayStaticSolidArchiveParticleState particleState;
    u32 controlChildCount = 0u;
    ArchiveNodeReference currentArchiveNode =
            ArchiveNodeReference::Invalid();
    u32 currentArchiveClassId = 0u;
    u32 archiveNodeCountLimit = 0u;
    SceneDescriptorFolderPaths externalFolders;
    CGameCtnReplayStaticSolidArchiveNodeGraph archiveNodeGraph;
    CGameCtnReplayStaticSolidArchiveFeedback feedback;
    CGameCtnReplayStaticSolidArchiveDecodeProgress decodeProgress;

    int ApplyFeedbackValue(u32 value, int nested);
    int ApplyFeedback(u32 classId, int nested);
    int ApplyFeedbackU32(u32 value, int nested) override;
    int EmitNode(ArchiveNodeReference nodeRef,
                 u32 classId);
    int ReadNodeRef(
            ArchiveNodeReference *nodeRefOut);
    int ReadNodeRefWithInlineState(
            ArchiveNodeReference *nodeRefOut,
            int *isInternalOut) override;
    int ReadFidRef(ArchiveNodeReference *nodeRefOut) override;
    int ParseRootNodeArchive(u32 maxPayloadByteCount,
                             u32 *rootClassIdOut);
    int RequestExternalRefDescriptorDependencies(
            CGameCtnReplayStaticSolidDescriptorDependencyQueue *dependencyQueue) const;
    int SkipOrBreakUnknownChunk(u32 classId, u32 chunkId, int *breakArchiveOut);
    int ParseEmbeddedNodeArchive(u32 classId);
    int ParseNodeArchiveInternal(
            ArchiveNodeReference nodeRef,
            u32 classId,
            int nested,
            int applyFeedback);
    int ParseNodeArchive(ArchiveNodeReference nodeRef,
                         u32 classId,
                         int nested);
    int ParseNodeArchiveNoFeedback(
            ArchiveNodeReference nodeRef,
            u32 classId);
    int ParseChunkPayload(u32 classId, u32 chunkId);
    int CopyVehicleStructDefinitions(
            const CPlugFilePack *pack,
            ReplayVehicleSourceDefinition *definitionOut) const;
    int CopyParticleModelDefinitions(
            const CPlugFilePack *pack,
            VehicleParticleModelDefinition *definitionOut) const;
};

int StaticSolidArchiveStream::ApplyFeedbackValue(u32 value, int nested) {
    return byteStream.ApplyFeedbackValue(feedback, value, nested);
}

int StaticSolidArchiveStream::ApplyFeedback(u32 classId, int nested) {
    const u32 feedback =
            CGameCtnReplayStaticSolidArchiveClassInfo::FeedbackClassId(classId);
    if (feedback == 0u) {
        return 1;
    }
    if (std::getenv("FOREVERVIEWER_CONTROL_DIAGNOSTICS") != nullptr &&
        (classId & 0xff000000u) == 0x07000000u) {
        std::fprintf(stderr,
                     "control feedback class=0x%08x parent=0x%08x nested=%d "
                     "offset=%u compressed=%u\n",
                     classId, feedback, nested, byteStream.Offset(),
                     byteStream.CompressedRead());
    }
    if (std::getenv("FOREVERVIEWER_PARTICLE_DIAGNOSTICS") != nullptr &&
        (classId == TMNF_CLASS_CMotionParticleEmitterModel ||
         classId == TMNF_CLASS_CMotionParticleType ||
         classId == TMNF_CLASS_CFuncEnvelope ||
         classId == TMNF_CLASS_CFuncColorGradient)) {
        std::fprintf(stderr,
                     "particle feedback class=0x%08x owner=0x%08x nested=%d "
                     "offset=%u compressed=%u applied=%u\n",
                     classId, feedback, nested, byteStream.Offset(),
                     byteStream.CompressedRead(), this->feedback.AppliedCount());
    }
    return ApplyFeedbackValue(feedback, nested);
}

int StaticSolidArchiveStream::ApplyFeedbackU32(u32 value, int nested) {
    return ApplyFeedbackValue(value, nested);
}

int StaticSolidArchiveStream::EmitNode(
        ArchiveNodeReference nodeRef,
        u32 classId) {
    CGameCtnReplayStaticSolidArchiveGraphWriter writer(
            materialStore != nullptr ? &materialStore->MutableArchiveGraph()
                                  : nullptr,
            payload);
    return writer.AppendNode(nodeRef, classId);
}

int StaticSolidArchiveStream::ReadNodeRef(
        ArchiveNodeReference *nodeRefOut) {
    return ReadNodeRefWithInlineState(nodeRefOut, nullptr);
}

int StaticSolidArchiveStream::ReadNodeRefWithInlineState(
        ArchiveNodeReference *nodeRefOut,
        int *isInternalOut) {
    if (isInternalOut != nullptr) {
        *isInternalOut = 0;
    }
    u32 index = 0u;
    if (!byteStream.ReadU32(&index)) {
        return 0;
    }
    const ArchiveNodeReference nodeRef =
            ArchiveNodeReference::FromIndex(index);
    if (nodeRefOut != nullptr) {
        *nodeRefOut = nodeRef;
    }
    if (nodeRef.IsInvalid()) {
        return 1;
    }
    if (nodeRef.IsDeferred()) {
        return 1;
    }
    if (nodeRef.Index() > archiveNodeCountLimit) {
        return 0;
    }
    if (archiveNodeGraph.HasNode(nodeRef)) {
        const CGameCtnReplayStaticSolidArchiveNodeGraph::Node *node =
                archiveNodeGraph.FindNode(nodeRef);
        if (isInternalOut != nullptr && node != nullptr) {
            *isInternalOut = !node->IsExternal();
        }
        return 1;
    }
    if (!byteStream.Ensure(byteStream.Offset() + 4u)) {
        return 0;
    }
    u32 nextWord = 0u;
    if (!byteStream.PeekU32(&nextWord)) {
        return 0;
    }
    const u32 nextClass =
            TMNF_CPlugTreeCanonicalChunkIdFromArchiveWord(nextWord);
    if (std::getenv("FOREVERVIEWER_CONTROL_DIAGNOSTICS") != nullptr &&
        (currentArchiveClassId & 0xff000000u) == 0x07000000u) {
        std::fprintf(stderr,
                     "control inline index=%u raw=0x%08x class=0x%08x offset=%u\n",
                     index, nextWord, nextClass, byteStream.Offset());
    }
    if (!CGameCtnReplayStaticSolidArchiveClassInfo::IsKnownNodeClass(nextClass)) {
        if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
            std::fprintf(stderr,
                         "unknown inline class owner=0x%08x index=%u "
                         "raw=0x%08x class=0x%08x offset=%u\n",
                         currentArchiveClassId,
                         index, nextWord, nextClass, byteStream.Offset());
        }
        if (isInternalOut != nullptr) {
            *isInternalOut = 1;
        }
        return 1;
    }
    u32 rawClassId = 0u;
    if (!byteStream.ReadU32(&rawClassId)) {
        if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr)
            std::fprintf(stderr, "control inline class read failure index=%u\n", index);
        return 0;
    }
    if (!archiveNodeGraph.EnsureNodeCapacity(nodeRef.Index())) {
        if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr)
            std::fprintf(stderr, "control inline capacity failure index=%u\n", index);
        return 0;
    }
    const u32 classId =
            TMNF_CPlugTreeCanonicalChunkIdFromArchiveWord(rawClassId);
    archiveNodeGraph.MarkInlineNode(nodeRef, classId);
    if (isInternalOut != nullptr) {
        *isInternalOut = 1;
    }
    return ParseNodeArchive(nodeRef, classId, 1);
}

int StaticSolidArchiveStream::ReadFidRef(
        ArchiveNodeReference *nodeRefOut) {
    u32 index = 0u;
    if (!byteStream.ReadU32(&index)) {
        return 0;
    }
    const ArchiveNodeReference nodeRef =
            ArchiveNodeReference::FromIndex(index);
    if (nodeRefOut != nullptr) {
        *nodeRefOut = nodeRef;
    }
    if (nodeRef.IsInvalid()) {
        return 1;
    }
    if (!nodeRef.IsValid() || nodeRef.Index() > archiveNodeCountLimit) {
        return 0;
    }
    const CGameCtnReplayStaticSolidArchiveNodeGraph::Node *node =
            archiveNodeGraph.FindNode(nodeRef);
    return node != nullptr && node->IsExternal();
}

int StaticSolidArchiveStream::SkipOrBreakUnknownChunk(
        u32 classId,
        u32 chunkId,
        int *breakArchiveOut) {
    /*
     * An unrecognized chunk may be followed by a SKIP marker and byte count.
     * Any other following word terminates the current node archive after that
     * word has been consumed. Packed mobil archives use this form for legacy
     * control tails before facade-family records.
     */
    (void)classId;
    (void)chunkId;

    u32 magic = 0u;
    if (breakArchiveOut != nullptr) {
        *breakArchiveOut = 0;
    }
    if (!byteStream.ReadU32(&magic)) {
        if (breakArchiveOut != nullptr) {
            *breakArchiveOut = 1;
        }
        return 1;
    }
    if (magic == 0x534b4950u) {
        u32 size = 0u;
        return byteStream.ReadU32(&size) &&
               byteStream.Skip(size);
    }
    if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
        std::fprintf(stderr,
                     "archive unknown chunk class=0x%08x chunk=0x%08x "
                     "next=0x%08x offset=%u compressed=%u\n",
                     classId, chunkId, magic, byteStream.Offset(),
                     byteStream.CompressedRead());
    }
    if (breakArchiveOut != nullptr) {
        *breakArchiveOut = 1;
    }
    return 1;
}

int StaticSolidArchiveStream::ParseEmbeddedNodeArchive(u32 classId) {
    // Embedded motion commands start directly with their node body: nested
    // class feedback followed by the command's chunk-mask stream.
    if (!ApplyFeedback(classId, 1)) {
        return 0;
    }
    for (;;) {
        u32 chunkId = 0u;
        if (!byteStream.ReadU32(&chunkId)) {
            decodeProgress.MarkFailure(classId,
                                       chunkId,
                                       byteStream.Offset(),
                                       byteStream.CompressedRead());
            return 0;
        }
        if (chunkId == CMwNodArchiveFacadeSentinel) {
            return 1;
        }
        const u32 info = CGameCtnReplayStaticSolidArchiveClassInfo::ChunkInfo(classId, chunkId);
        const CClassicArchiveChunkInfo chunkInfo(info);
        if (info == 0u ||
            (((info & 1u) == 0u) &&
             chunkInfo.HasSkipPayload())) {
            int breakArchive = 0;
            if (!SkipOrBreakUnknownChunk(
                        classId,
                        chunkId,
                        &breakArchive)) {
                decodeProgress.MarkFailure(classId,
                                           chunkId,
                                           byteStream.Offset(),
                                           byteStream.CompressedRead());
                return 0;
            }
            if (breakArchive) {
                return 1;
            }
            continue;
        }
        if (info != 0xffffffffu &&
            chunkInfo.HasSkipPayload() &&
            !byteStream.Skip(8u)) {
            decodeProgress.MarkFailure(classId,
                                       chunkId,
                                       byteStream.Offset(),
                                       byteStream.CompressedRead());
            return 0;
        }
        if (!ParseChunkPayload(classId, chunkId)) {
            decodeProgress.MarkFailure(classId,
                                       chunkId,
                                       byteStream.Offset(),
                                       byteStream.CompressedRead());
            return 0;
        }
    }
}

int StaticSolidArchiveStream::ParseChunkPayload(u32 classId, u32 chunkId) {
    CGameCtnReplayStaticSolidArchiveChunkDispatchContext context{
            &byteStream,
            &cmwIdState,
            &feedback,
            &decodeProgress,
            &archiveNodeGraph,
            &visualProviderState,
            &vehicleStructState,
            &trafficGraphState,
            &animationMotionState,
            &particleState,
            &controlChildCount,
            &externalFolders,
            materialStore,
            archiveModels,
            payload,
            currentArchiveNode,
            this,
            this,
            this,
            this};
    return CGameCtnReplayStaticSolidArchiveChunkDispatcher::ParseChunk(
            context,
            classId,
            chunkId);
}

int StaticSolidArchiveStream::CopyVehicleStructDefinitions(
        const CPlugFilePack *pack,
        ReplayVehicleSourceDefinition *definitionOut) const {
    if (pack == nullptr || definitionOut == nullptr) {
        return 0;
    }
    std::vector<VehicleParticleMaterialGroupDefinition> materialGroups;
    std::vector<VehicleParticleEmitterDefinition> emitters;
    try {
        materialGroups.reserve(vehicleStructState.materialGroups.size());
        for (ArchiveNodeReference ref : vehicleStructState.materialGroups) {
            const auto found = vehicleStructState.materialGroupDefinitions.find(
                    ref.Index());
            if (!ref.IsValid() ||
                found == vehicleStructState.materialGroupDefinitions.end()) {
                return 0;
            }
            VehicleParticleMaterialGroupDefinition group;
            group.materialIds = found->second.materialIds;
            materialGroups.push_back(std::move(group));
        }

        emitters.reserve(vehicleStructState.emitters.size());
        for (ArchiveNodeReference ref : vehicleStructState.emitters) {
            const auto found = vehicleStructState.emitterDefinitions.find(
                    ref.Index());
            if (!ref.IsValid() ||
                found == vehicleStructState.emitterDefinitions.end()) {
                return 0;
            }
            const CSceneVehicleEmitterArchiveDefinition &source =
                    found->second;
            VehicleParticleEmitterDefinition emitter;
            emitter.kind = source.kind;
            emitter.materialGroupIndex = source.materialGroupIndex;
            emitter.requiresWheelSliding =
                    source.requiresWheelSliding != 0u;
            emitter.requiresAllWheelsSliding =
                    source.requiresAllWheelsSliding != 0u;
            emitter.simulationWheelIndex = source.simulationWheelIndex;
            emitter.visualTargetIndex = source.visualTargetIndex;
            emitter.sourceValue = source.sourceValue;
            emitter.eventMode = source.eventMode != 0u;
            emitter.frame = source.frame;
            emitter.localFreeValues = source.localFreeValues;
            emitter.orientFromHorizontalVelocity =
                    source.orientFromHorizontalVelocity != 0u;
            emitter.baseRate = source.baseRate;
            emitter.absoluteVelocityRate = source.absoluteVelocityRate;
            emitter.groundedRate = source.groundedRate;
            emitter.baseDirection = source.baseDirection;
            emitter.velocityDirectionScale =
                    source.velocityDirectionScale;
            emitter.groundedVelocityDirectionScale =
                    source.groundedVelocityDirectionScale;
            for (std::size_t quality = 0u;
                 quality < source.particleModels.size(); ++quality) {
                const ArchiveNodeReference modelRef =
                        source.particleModels[quality];
                if (modelRef.IsInvalid()) {
                    continue;
                }
                CGameCtnReplayStaticSolidExternalNodePathResult path;
                if (!CGameCtnReplayStaticSolidExternalNodePathResolver::
                            BuildPlainAndTrySelectedPath(
                                    &externalFolders,
                                    pack,
                                    archiveNodeGraph.ExternalNodeRef(modelRef),
                                    1,
                                    &path) ||
                    !path.HasPlainPath()) {
                    return 0;
                }
                emitter.particleModelPaths[quality] = path.PlainPath();
            }
            if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
                std::fprintf(
                        stderr,
                        "vehicle emitter kind=%u wheel=%d material-group=%d "
                        "wheel-slide=%u all-slide=%u event=%u models=%s|%s|%s\n",
                        emitter.kind,
                        emitter.simulationWheelIndex,
                        emitter.materialGroupIndex,
                        emitter.requiresWheelSliding ? 1u : 0u,
                        emitter.requiresAllWheelsSliding ? 1u : 0u,
                        emitter.eventMode ? 1u : 0u,
                        emitter.particleModelPaths[0].c_str(),
                        emitter.particleModelPaths[1].c_str(),
                        emitter.particleModelPaths[2].c_str());
            }
            emitters.push_back(std::move(emitter));
        }
    } catch (const std::bad_alloc &) {
        return 0;
    }
    definitionOut->particleMaterialGroups = std::move(materialGroups);
    definitionOut->particleEmitters = std::move(emitters);
    return 1;
}

int StaticSolidArchiveStream::CopyParticleModelDefinitions(
        const CPlugFilePack *pack,
        VehicleParticleModelDefinition *definitionOut) const {
    if (pack == nullptr || definitionOut == nullptr) return 0;
    const auto model = particleState.emitterModels.find(0u);
    if (model == particleState.emitterModels.end()) {
        if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr)
            std::fprintf(stderr,
                         "particle copy missing root models=%zu types=%zu\n",
                         particleState.emitterModels.size(),
                         particleState.particleTypes.size());
        return 0;
    }
    VehicleParticleModelDefinition result;
    try {
        result.particleTypes.reserve(model->second.size());
        for (ArchiveNodeReference typeRef : model->second) {
            const auto typeFound = particleState.particleTypes.find(
                    typeRef.Index());
            if (!typeRef.IsValid() ||
                typeFound == particleState.particleTypes.end()) {
                if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr)
                    std::fprintf(stderr,
                                 "particle copy missing type ref=%u types=%zu\n",
                                 typeRef.Index(),
                                 particleState.particleTypes.size());
                return 0;
            }
            const CMotionParticleTypeArchiveDefinition &source =
                    typeFound->second;
            VehicleParticleTypeDefinition type;
            if (!source.material.IsInvalid()) {
                CGameCtnReplayStaticSolidExternalNodePathResult path;
                if (!CGameCtnReplayStaticSolidExternalNodePathResolver::
                            BuildPlainAndTrySelectedPath(
                                    &externalFolders,
                                    pack,
                                    archiveNodeGraph.ExternalNodeRef(
                                            source.material),
                                    1,
                                    &path) ||
                    !path.HasPlainPath()) {
                    if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr)
                        std::fprintf(stderr,
                                     "particle copy material path failure ref=%u\n",
                                     source.material.Index());
                    return 0;
                }
                type.materialPath = path.PlainPath();
            }
            if (!source.shader.IsInvalid()) {
                CGameCtnReplayStaticSolidExternalNodePathResult path;
                if (!CGameCtnReplayStaticSolidExternalNodePathResolver::
                            BuildPlainAndTrySelectedPath(
                                    &externalFolders,
                                    pack,
                                    archiveNodeGraph.ExternalNodeRef(
                                            source.shader),
                                    1,
                                    &path) || !path.HasPlainPath()) {
                    if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr)
                        std::fprintf(stderr,
                                     "particle copy shader path failure ref=%u\n",
                                     source.shader.Index());
                    return 0;
                }
                type.shaderPath = path.PlainPath();
                auto shaderRender = DecodeShaderRenderArchive(
                        *pack, type.shaderPath.c_str());
                const std::size_t mediaOffset =
                        type.shaderPath.find("\\Media\\");
                if (!shaderRender && mediaOffset != std::string::npos) {
                    std::string vehicleShaderPath = "Vehicles" +
                            type.shaderPath.substr(mediaOffset);
                    shaderRender = DecodeShaderRenderArchive(
                            *pack, vehicleShaderPath.c_str());
                    if (shaderRender) {
                        type.shaderPath = std::move(vehicleShaderPath);
                    }
                }
                if (shaderRender) {
                    type.material = std::make_shared<CPlugMaterial>();
                    type.material->SetReplayRenderDefinition(*shaderRender);
                } else if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") !=
                           nullptr) {
                    std::fprintf(stderr,
                                 "particle copy shader decode failure "
                                 "path=%s\n",
                                 type.shaderPath.c_str());
                }
            }
            type.renderKind = source.ResolvedRenderKind();
            type.multiState = source.IsMultiState();
            type.simulationKind = source.simulationKind;
            type.standardRenderKind = source.standardRenderKind;
            type.multistateRenderKind = source.renderKind;
            type.linkToEmitter = source.linkToEmitter;
            type.sortSprites = source.sortSprites;
            type.atlasMode = source.atlasMode;
            type.atlasColumns = source.atlasColumns;
            type.atlasRows = source.atlasRows;
            type.atlasFixedFrame = source.atlasFixedFrame;
            type.maximumParticleCount = source.maximumParticleCount;
            type.positionKind = source.positionKind;
            type.emissionMode = source.emissionMode;
            type.colorMode = source.colorMode;
            type.splashPartCount = source.splashPartCount;
            type.textureScale = source.textureScale;
            type.positionValues = source.positionValues;
            type.angleValues = source.angleValues;
            type.emissionRate = source.emissionRate;
            type.emissionDistance = source.emissionDistance;
            type.trailTextureScale = source.trailTextureScale;
            type.lineSpeedScale = source.lineSpeedScale;
            type.trailRadialSegmentCount = source.trailRadialSegmentCount;
            type.lifetimeMean = source.lifetimeMean;
            type.lifetimeSpread = source.lifetimeSpread;
            type.sizeMean = source.sizeMean;
            type.sizeSpread = source.sizeSpread;
            type.sizeAspectRatio = source.sizeAspectRatio;
            type.sizeEmissionZoneScale = source.sizeEmissionZoneScale;
            type.speedMean = source.speedMean;
            type.speedSpread = source.speedSpread;
            type.rotationMean = source.rotationMean;
            type.rotationSpread = source.rotationSpread;
            type.weightMean = source.weightMean;
            type.weightSpread = source.weightSpread;
            type.alpha = source.alpha;
            type.alphaSpread = source.alphaSpread;
            type.timeScaleMean = source.timeScaleMean;
            type.timeScaleSpread = source.timeScaleSpread;
            type.frictionMean = source.frictionMean;
            type.frictionSpread = source.frictionSpread;
            type.splashRadiusMean = source.splashRadiusMean;
            type.splashRadiusSpread = source.splashRadiusSpread;
            type.splashAngleMean = source.splashAngleMean;
            type.splashAngleSpread = source.splashAngleSpread;
            type.splashMomentumMinimum = source.splashMomentumMinimum;
            type.splashMomentumMaximum = source.splashMomentumMaximum;
            type.splashSpeedMean = source.splashSpeedMean;
            type.splashSpeedSpread = source.splashSpeedSpread;
            type.separateSizeEnvelopeY = source.separateSizeEnvelopeY;
            type.sizeUsesEmitterScale = source.sizeUsesEmitterScale;
            type.sizeUsesEmitterIntensity = source.sizeUsesEmitterIntensity;
            type.premultiplyAlpha = source.premultiplyAlpha;
            type.colorUsesEmitterIntensity =
                    source.colorUsesEmitterIntensity;
            type.alphaUsesEmitterIntensity =
                    source.alphaUsesEmitterIntensity;
            type.frictionUsesEmitterIntensity =
                    source.frictionUsesEmitterIntensity;
            type.frictionIntensityMinimum =
                    source.frictionIntensityMinimum;
            const auto copyEnvelope = [this](
                    ArchiveNodeReference ref,
                    VehicleParticleEnvelopeDefinition *target) {
                if (ref.IsInvalid()) return true;
                const auto found = particleState.envelopes.find(ref.Index());
                if (found == particleState.envelopes.end()) return false;
                target->values = found->second.values;
                target->mode = found->second.mode;
                return true;
            };
            if (!copyEnvelope(source.alphaEnvelope, &type.alphaEnvelope) ||
                !copyEnvelope(source.sizeEnvelopeX, &type.sizeEnvelopeX) ||
                !copyEnvelope(source.sizeEnvelopeY, &type.sizeEnvelopeY) ||
                !copyEnvelope(source.intensityEnvelope,
                              &type.intensityEnvelope)) {
                if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr)
                    std::fprintf(stderr,
                                 "particle copy envelope failure refs=%u,%u,%u,%u "
                                 "available=%zu\n",
                                 source.alphaEnvelope.Index(),
                                 source.sizeEnvelopeX.Index(),
                                 source.sizeEnvelopeY.Index(),
                                 source.intensityEnvelope.Index(),
                                 particleState.envelopes.size());
                return 0;
            }
            if (!source.colorGradient.IsInvalid()) {
                const auto gradient = particleState.gradients.find(
                        source.colorGradient.Index());
                if (gradient == particleState.gradients.end()) {
                    if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr)
                        std::fprintf(stderr,
                                     "particle copy gradient failure ref=%u "
                                     "available=%zu\n",
                                     source.colorGradient.Index(),
                                     particleState.gradients.size());
                    return 0;
                }
                type.colorGradient.values = gradient->second.values;
            }
            result.particleTypes.push_back(std::move(type));
        }
    } catch (const std::bad_alloc &) {
        return 0;
    }
    *definitionOut = std::move(result);
    return 1;
}

int StaticSolidArchiveStream::ParseNodeArchiveInternal(
        ArchiveNodeReference nodeRef,
        u32 classId,
        int nested,
        int applyFeedback) {
    if (applyFeedback &&
        !ApplyFeedback(classId, nested)) {
        if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr)
            std::fprintf(stderr, "archive feedback failure class=0x%08x node=%u\n",
                         classId, nodeRef.Index());
        return 0;
    }
    if (!EmitNode(nodeRef, classId)) {
        if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr)
            std::fprintf(stderr, "archive emit failure class=0x%08x node=%u\n",
                         classId, nodeRef.Index());
        return 0;
    }
    decodeProgress.RecordArchiveNode(classId);
    const ArchiveNodeReference savedArchiveNode =
            currentArchiveNode;
    const u32 savedArchiveClassId = currentArchiveClassId;
    currentArchiveNode = nodeRef;
    currentArchiveClassId = classId;
    if (CGameCtnReplayStaticSolidArchiveClassInfo::IsTextFileClass(classId)) {
        // CPlugFileText::Archive is one raw string, with no facade or feedback.
        const int parsed = byteStream.ReadStringSkip();
        currentArchiveNode = savedArchiveNode;
        currentArchiveClassId = savedArchiveClassId;
        return parsed;
    }
    if (classId == TMNF_CLASS_CPlugFileGen) {
        const int parsed =
                CGameCtnReplayStaticSolidArchiveBitmapReader::
                        ParseCPlugFileGenPayload(&byteStream, this);
        currentArchiveNode = savedArchiveNode;
        currentArchiveClassId = savedArchiveClassId;
        return parsed;
    }
    for (;;) {
        u32 nextChunkId = 0u;
        if (!byteStream.PeekU32(&nextChunkId)) {
            if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
                std::fprintf(stderr,
                             "archive peek failure class=0x%08x node=%u offset=%u produced=%u compressed=%u failed=%d\n",
                             classId, nodeRef.Index(), byteStream.Offset(),
                             byteStream.Produced(), byteStream.CompressedRead(),
                             byteStream.Failed());
            }
            currentArchiveNode = savedArchiveNode;
            currentArchiveClassId = savedArchiveClassId;
            return 0;
        }
        const u32 ownerChunkId =
                NormalizePackedCSceneObjectOrMobilArchiveChunkId(nextChunkId);
        if (savedArchiveClassId != 0u &&
            CGameCtnReplayStaticSolidArchiveClassInfo::ChunkInfo(
                    classId, nextChunkId) == 0u) {
            if (CGameCtnReplayStaticSolidArchiveClassInfo::ChunkInfo(
                        savedArchiveClassId, ownerChunkId) != 0u) {
                currentArchiveNode = savedArchiveNode;
                currentArchiveClassId = savedArchiveClassId;
                return 1;
            }
        }
        u32 chunkId = 0u;
        if (!byteStream.ReadU32(&chunkId)) {
            currentArchiveNode = savedArchiveNode;
            currentArchiveClassId = savedArchiveClassId;
            return 0;
        }
        if (chunkId == CMwNodArchiveFacadeSentinel) {
            currentArchiveNode = savedArchiveNode;
            currentArchiveClassId = savedArchiveClassId;
            return 1;
        }
        if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr &&
            classId == TMNF_CLASS_CFuncShaderLayerUV) {
            std::fprintf(stderr,
                         "layer uv chunk=0x%08x offset=%u compressed=%u\n",
                         chunkId, byteStream.Offset(),
                         byteStream.CompressedRead());
        }
        if (std::getenv("FOREVERVIEWER_CONTROL_DIAGNOSTICS") != nullptr &&
            (classId & 0xff000000u) == 0x07000000u) {
            std::fprintf(stderr,
                         "control chunk class=0x%08x chunk=0x%08x payload-offset=%u\n",
                         classId, chunkId, byteStream.Offset());
        }
        const u32 info = CGameCtnReplayStaticSolidArchiveClassInfo::ChunkInfo(classId, chunkId);
        const CClassicArchiveChunkInfo chunkInfo(info);
        if (info == 0u ||
            (((info & 1u) == 0u) &&
             chunkInfo.HasSkipPayload())) {
            if (classId == TMNF_CLASS_CMotionEmitterLeaves ||
                RequiresCompleteArchiveSemantics(classId)) {
                decodeProgress.MarkFailure(classId,
                                           chunkId,
                                           byteStream.Offset(),
                                           byteStream.CompressedRead());
                currentArchiveNode = savedArchiveNode;
                currentArchiveClassId = savedArchiveClassId;
                return 0;
            }
            int breakArchive = 0;
            if (!SkipOrBreakUnknownChunk(
                        classId,
                        chunkId,
                        &breakArchive)) {
                decodeProgress.MarkFailure(classId,
                                           chunkId,
                                           byteStream.Offset(),
                                           byteStream.CompressedRead());
                currentArchiveNode = savedArchiveNode;
                currentArchiveClassId = savedArchiveClassId;
                return 0;
            }
            if (breakArchive) {
                currentArchiveNode = savedArchiveNode;
                currentArchiveClassId = savedArchiveClassId;
                return 1;
            }
            continue;
        }
        if (info != 0xffffffffu &&
            chunkInfo.HasSkipPayload() &&
            !byteStream.Skip(8u)) {
            decodeProgress.MarkFailure(classId,
                                       chunkId,
                                       byteStream.Offset(),
                                       byteStream.CompressedRead());
            currentArchiveNode = savedArchiveNode;
            currentArchiveClassId = savedArchiveClassId;
            return 0;
        }
        if (classId == TMNF_CLASS_CPlugSolid) {
            chunkId = TMNF_CPlugSolidCanonicalChunkIdFromArchiveWord(chunkId);
        } else if (classId == TMNF_CLASS_CPlugTree ||
                   classId == TMNF_CLASS_CPlugTreeVisualMip ||
                   classId == TMNF_CLASS_CPlugTreeLight) {
            chunkId = TMNF_CPlugTreeCanonicalChunkIdFromArchiveWord(chunkId);
        }
        if (!ParseChunkPayload(classId, chunkId)) {
            decodeProgress.MarkFailure(classId,
                                       chunkId,
                                       byteStream.Offset(),
                                       byteStream.CompressedRead());
            currentArchiveNode = savedArchiveNode;
            currentArchiveClassId = savedArchiveClassId;
            return 0;
        }
    }
}

int StaticSolidArchiveStream::ParseNodeArchive(
        ArchiveNodeReference nodeRef,
        u32 classId,
        int nested) {
    return ParseNodeArchiveInternal(nodeRef, classId, nested, 1);
}

int StaticSolidArchiveStream::ParseNodeArchiveNoFeedback(
        ArchiveNodeReference nodeRef,
        u32 classId) {
    return ParseNodeArchiveInternal(nodeRef, classId, 1, 0);
}

int StaticSolidArchiveStream::OpenDecodedPayload(
        const StaticSolidArchivePayload *payloadAsset,
        const unsigned char *decodedBytes,
        u32 decodedByteCount,
        StaticSolidArchiveLoadSession *store,
        CGameCtnReplayArchiveStaticModelCollection *archiveModelsIn,
        StaticSolidArchiveId selectedPayload) {
    if (decodedBytes == nullptr) {
        return 0;
    }
    cmwIdState.ResetSharedNameCache(
            StaticSolidArchiveSharedNameCacheCapacity);
    vehicleStructState.Reset();
    trafficGraphState.Reset();
    animationMotionState.Reset();
    particleState.Reset();
    controlChildCount = 0u;
    currentArchiveNode = ArchiveNodeReference::Invalid();
    currentArchiveClassId = 0u;
    archiveNodeCountLimit = 0u;
    materialStore = store;
    archiveModels = archiveModelsIn;
    payload = selectedPayload;
    return byteStream.OpenDecodedPayload(payloadAsset,
                                         decodedBytes,
                                         decodedByteCount);
}

int StaticSolidArchiveStream::OpenEncryptedFeedbackPayload(
        const StaticSolidArchivePayload *payloadAsset,
        CClassicBufferCrypted *reader,
        unsigned char *decodedBytes,
        StaticSolidArchiveLoadSession *store,
        CGameCtnReplayArchiveStaticModelCollection *archiveModelsIn,
        StaticSolidArchiveId selectedPayload) {
    if (reader == nullptr || decodedBytes == nullptr) {
        return 0;
    }
    cmwIdState.ResetSharedNameCache(
            StaticSolidArchiveSharedNameCacheCapacity);
    vehicleStructState.Reset();
    trafficGraphState.Reset();
    animationMotionState.Reset();
    particleState.Reset();
    controlChildCount = 0u;
    currentArchiveNode = ArchiveNodeReference::Invalid();
    currentArchiveClassId = 0u;
    archiveNodeCountLimit = 0u;
    materialStore = store;
    archiveModels = archiveModelsIn;
    payload = selectedPayload;
    return byteStream.OpenEncryptedFeedbackPayload(payloadAsset,
                                                   reader,
                                                   decodedBytes,
                                                   &feedback);
}

int StaticSolidArchiveStream::ParseRootNodeArchive(
        u32 maxPayloadByteCount,
        u32 *rootClassIdOut) {
    if (rootClassIdOut == nullptr) {
        return 0;
    }
    *rootClassIdOut = 0u;
    CGameCtnReplayStaticSolidArchiveRootHeader header;
    if (!CGameCtnReplayStaticSolidArchiveRootReader::ReadGbxRootArchive(
                &byteStream,
                &archiveNodeGraph,
                &externalFolders,
                maxPayloadByteCount,
                &header) ||
        !archiveNodeGraph.EnsureNodeCapacity(0u)) {
        return 0;
    }
    archiveNodeGraph.MarkInlineNode(
            ArchiveNodeReference::FromIndex(0u),
            header.classId);
    archiveNodeCountLimit = header.numNodes;
    *rootClassIdOut = header.classId;
    decodeProgress.MarkBodyOffsetParsed();
    if (!ParseNodeArchive(ArchiveNodeReference::FromIndex(0u), header.classId, 0)) return 0;
    if (header.classId == TMNF_CLASS_CScene3d && archiveModels != nullptr) {
        if (const auto *water = archiveNodeGraph.WaterForScene(ArchiveNodeReference::FromIndex(0u)))
            archiveModels->SetWater(*water);
    }
    return 1;
}

int StaticSolidArchiveStream::ParseDecodedExternalRefDependencies(
        u32 decodedByteCount,
        CGameCtnReplayStaticSolidDescriptorDependencyQueue *dependencyQueue) {
    CGameCtnReplayStaticSolidArchiveRootHeader header;
    if (!CGameCtnReplayStaticSolidArchiveRootReader::ReadGbxRootArchive(
                &byteStream,
                &archiveNodeGraph,
                &externalFolders,
                decodedByteCount,
                &header)) {
        return 0;
    }
    return RequestExternalRefDescriptorDependencies(dependencyQueue);
}

int StaticSolidArchiveStream::RequestExternalRefDescriptorDependencies(
        CGameCtnReplayStaticSolidDescriptorDependencyQueue *dependencyQueue) const {
    if (materialStore == nullptr || dependencyQueue == nullptr) {
        return 0;
    }
    const CPlugFilePack *pack = materialStore->ExternalPack();
    if (pack == nullptr) {
        return 0;
    }
    std::vector<CGameCtnReplayStaticSolidExternalNodeRef> nodeRefs;
    if (!archiveNodeGraph.CopyExternalNodeRefs(&nodeRefs)) {
        return 0;
    }
    return dependencyQueue->RequestExternalRefDescriptors(
            externalFolders,
            *pack,
            *materialStore,
            nodeRefs);
}

int StaticSolidArchiveStream::ParseEncryptedPayloadToEnd(
        u32 maxPayloadByteCount,
        CGameCtnReplayStaticSolidDecodedPayload *decoded,
        CGameCtnReplayStaticSolidArchiveDecodeStats *statsOut) {
    if (decoded == nullptr) {
        return 0;
    }
    int ok = 0;
    u32 rootClassId = 0u;
    if (ParseRootNodeArchive(maxPayloadByteCount, &rootClassId) &&
        byteStream.Offset() <= maxPayloadByteCount) {
        const int completeRoot =
                RequiresCompleteArchiveSemantics(rootClassId);
        ok = (!completeRoot ||
              byteStream.Offset() == maxPayloadByteCount) &&
             (completeRoot ||
              byteStream.Skip(maxPayloadByteCount - byteStream.Offset())) &&
             byteStream.Produced() == maxPayloadByteCount &&
             byteStream.FinishExactPayload() &&
             decoded->TrimToByteCount(byteStream.Produced());
    }
    decodeProgress.CaptureStats(feedback, statsOut);
    return ok;
}

int StaticSolidArchiveStream::ParseEncryptedReferenceTableHeader(
        u32 maxPayloadByteCount,
        CGameCtnReplayStaticSolidDecodedPayload *decoded) {
    if (decoded == nullptr) {
        return 0;
    }
    CGameCtnReplayStaticSolidArchiveRootHeader header;
    if (!CGameCtnReplayStaticSolidArchiveRootReader::ReadGbxRootArchive(
                &byteStream,
                &archiveNodeGraph,
                &externalFolders,
                maxPayloadByteCount,
                &header)) {
        return 0;
    }
    return decoded->TrimToByteCount(byteStream.Produced());
}

int StaticSolidArchiveStream::ParseDecodedPayloadToEnd(
        u32 decodedByteCount,
        CGameCtnReplayStaticSolidArchiveDecodeStats *statsOut) {
    int ok = 0;
    u32 rootClassId = 0u;
    if (ParseRootNodeArchive(decodedByteCount, &rootClassId) &&
        byteStream.Offset() <= decodedByteCount) {
        const int completeRoot =
                RequiresCompleteArchiveSemantics(rootClassId);
        ok = (!completeRoot || byteStream.Offset() == decodedByteCount) &&
             (completeRoot ||
              byteStream.Skip(decodedByteCount - byteStream.Offset())) &&
             byteStream.Offset() == decodedByteCount &&
             byteStream.Failed() == 0;
    }
    decodeProgress.CaptureStats(feedback, statsOut);
    return ok;
}

int CGameCtnReplayStaticSolidArchivePayloadReader::EnqueueExternalRefDependencies(
        const StaticSolidArchivePayload &payloadAsset,
        const unsigned char *decodedBytes,
        u32 decodedByteCount,
        StaticSolidArchiveLoadSession *store,
        CGameCtnReplayStaticSolidDescriptorDependencyQueue *dependencyQueue) {
    if (decodedBytes == nullptr || store == nullptr ||
        dependencyQueue == nullptr || decodedByteCount < 17u) {
        return 0;
    }
    StaticSolidArchiveStream stream{};
    if (!stream.OpenDecodedPayload(&payloadAsset,
                                   decodedBytes,
                                   decodedByteCount,
                                   store,
                                   nullptr,
                                           StaticSolidArchiveId::
                                           Invalid())) {
        return 0;
    }
    return stream.ParseDecodedExternalRefDependencies(decodedByteCount,
                                                      dependencyQueue);
}

int CGameCtnReplayStaticSolidArchivePayloadReader::
ParseVehicleStructDefinitions(
        const unsigned char *gbxBytes,
        u32 gbxByteCount,
        const CPlugFilePack *pack,
        ReplayVehicleSourceDefinition *definitionOut) {
    if (gbxBytes == nullptr || gbxByteCount == 0u || pack == nullptr ||
        definitionOut == nullptr) {
        return 0;
    }
    StaticSolidArchivePayload payloadAsset{};
    payloadAsset.payloadUncompressedSize = gbxByteCount;
    StaticSolidArchiveStream stream{};
    CGameCtnReplayStaticSolidArchiveDecodeStats stats;
    return stream.OpenDecodedPayload(
                   &payloadAsset,
                   gbxBytes,
                   gbxByteCount,
                   nullptr,
                   nullptr,
                   StaticSolidArchiveId::Invalid()) &&
           stream.ParseDecodedPayloadToEnd(gbxByteCount, &stats) &&
           stream.CopyVehicleStructDefinitions(pack, definitionOut);
}

int CGameCtnReplayStaticSolidArchivePayloadReader::
ParseParticleModelDefinitions(
        const unsigned char *gbxBytes,
        u32 gbxByteCount,
        const CPlugFilePack *pack,
        VehicleParticleModelDefinition *definitionOut) {
    if (gbxBytes == nullptr || gbxByteCount == 0u || pack == nullptr ||
        definitionOut == nullptr) return 0;
    StaticSolidArchivePayload payloadAsset{};
    payloadAsset.payloadUncompressedSize = gbxByteCount;
    StaticSolidArchiveStream stream{};
    CGameCtnReplayStaticSolidArchiveDecodeStats stats;
    const int opened = stream.OpenDecodedPayload(
            &payloadAsset, gbxBytes, gbxByteCount, nullptr, nullptr,
            StaticSolidArchiveId::Invalid());
    const int parsed = opened &&
            stream.ParseDecodedPayloadToEnd(gbxByteCount, &stats);
    const int copied = parsed &&
            stream.CopyParticleModelDefinitions(pack, definitionOut);
    if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr && !copied) {
        std::fprintf(stderr,
                     "particle archive failure opened=%d parsed=%d copied=%d "
                     "bytes=%u\n",
                     opened, parsed, copied, gbxByteCount);
    }
    return copied;
}

int CGameCtnReplayStaticSolidArchivePayloadReader::DecodeWithStreamFeedback(
        const SNat128 &key,
        const StaticSolidArchivePayload &payloadAsset,
        StaticSolidArchiveRawBytes rawPayload,
        StaticSolidArchiveLoadSession *materialStore,
        CGameCtnReplayArchiveStaticModelCollection *archiveModels,
        StaticSolidArchiveId payload,
        CGameCtnReplayStaticSolidDecodedPayload *decodedOut,
        CGameCtnReplayStaticSolidArchiveDecodeStats *statsOut) {
    if (decodedOut != nullptr) {
        decodedOut->Clear();
    }
    if (statsOut != nullptr) {
        statsOut->Clear();
    }
    if (!rawPayload.IsAvailable() || decodedOut == nullptr ||
        !payloadAsset.IsEncrypted() ||
        payloadAsset.UncompressedByteCount() == 0u ||
        rawPayload.ByteCount() < payloadAsset.RawByteCount()) {
        return 0;
    }
    CGameCtnReplayStaticSolidDecodedPayload decoded;
    if (!decoded.ResizeForDecode(payloadAsset.UncompressedByteCount())) {
        return 0;
    }

    auto reader = CClassicBufferCrypted::CreateBlowfishReaderForMemory(
            rawPayload.Bytes(),
            rawPayload.ByteCount(),
            8ul,
            key);
    if (reader == nullptr) {
        return 0;
    }

    StaticSolidArchiveStream stream{};
    if (!stream.OpenEncryptedFeedbackPayload(&payloadAsset,
                                             reader.get(),
                                             decoded.MutableBytes(),
                                             materialStore,
                                             archiveModels,
                                             payload)) {
        return 0;
    }

    if (!stream.ParseEncryptedPayloadToEnd(payloadAsset.UncompressedByteCount(),
                                           &decoded,
                                           statsOut)) {
        return 0;
    }
    decodedOut->TakeFrom(&decoded);
    return 1;
}

int CGameCtnReplayStaticSolidArchivePayloadReader::
DecodeReferenceTablePrefixWithStreamFeedback(
        const SNat128 &key,
        const StaticSolidArchivePayload &payloadAsset,
        StaticSolidArchiveRawBytes rawPayload,
        CGameCtnReplayStaticSolidDecodedPayload *decodedOut) {
    if (decodedOut != nullptr) {
        decodedOut->Clear();
    }
    if (!rawPayload.IsAvailable() || decodedOut == nullptr ||
        !payloadAsset.IsEncrypted() ||
        payloadAsset.UncompressedByteCount() == 0u ||
        rawPayload.ByteCount() < payloadAsset.RawByteCount()) {
        return 0;
    }
    CGameCtnReplayStaticSolidDecodedPayload decoded;
    if (!decoded.ResizeForDecode(payloadAsset.UncompressedByteCount())) {
        return 0;
    }
    auto reader = CClassicBufferCrypted::CreateBlowfishReaderForMemory(
            rawPayload.Bytes(), rawPayload.ByteCount(), 8ul, key);
    if (reader == nullptr) {
        return 0;
    }
    StaticSolidArchiveStream stream{};
    if (!stream.OpenEncryptedFeedbackPayload(
                &payloadAsset,
                reader.get(),
                decoded.MutableBytes(),
                nullptr,
                nullptr,
                StaticSolidArchiveId::Invalid()) ||
        !stream.ParseEncryptedReferenceTableHeader(
                payloadAsset.UncompressedByteCount(), &decoded)) {
        return 0;
    }
    decodedOut->TakeFrom(&decoded);
    return 1;
}

int CGameCtnReplayStaticSolidArchivePayloadReader::ParseDecodedIntoStore(
        const StaticSolidArchivePayload &payloadAsset,
        const unsigned char *decodedBytes,
        u32 decodedByteCount,
        StaticSolidArchiveLoadSession *materialStore,
        CGameCtnReplayArchiveStaticModelCollection *archiveModels,
        StaticSolidArchiveId payload,
        CGameCtnReplayStaticSolidArchiveDecodeStats *statsOut) {
    if (decodedBytes == nullptr || materialStore == nullptr ||
        decodedByteCount != payloadAsset.UncompressedByteCount()) {
        return 0;
    }
    if (statsOut != nullptr) {
        statsOut->Clear();
    }

    StaticSolidArchiveStream stream{};
    if (!stream.OpenDecodedPayload(&payloadAsset,
                                   decodedBytes,
                                   decodedByteCount,
                                   materialStore,
                                   archiveModels,
                                   payload)) {
        return 0;
    }

    return stream.ParseDecodedPayloadToEnd(payloadAsset.UncompressedByteCount(),
                                           statsOut);
}

int CGameCtnReplayStaticSolidArchivePayloadReader::
ParseDecodedGameInterfaceSceneFxReference(
        const StaticSolidArchivePayload &payloadAsset,
        const unsigned char *decodedBytes,
        u32 decodedByteCount,
        StaticSolidArchiveLoadSession *store,
        u32 *nodeIndexOut) {
    if (decodedBytes == nullptr || store == nullptr || nodeIndexOut == nullptr ||
        decodedByteCount != payloadAsset.UncompressedByteCount()) {
        return 0;
    }
    StaticSolidArchiveStream stream{};
    if (!stream.OpenDecodedPayload(&payloadAsset, decodedBytes,
                                   decodedByteCount, store, nullptr,
                                   StaticSolidArchiveId::Invalid()) ||
        !stream.ParseDecodedPayloadToEnd(decodedByteCount, nullptr)) {
        return 0;
    }
    return stream.decodeProgress.GameInterfaceSceneFxReference(nodeIndexOut);
}
