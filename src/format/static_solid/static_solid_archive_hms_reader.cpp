#include "format/static_solid/static_solid_archive_hms_reader.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "format/static_solid/static_solid_archive_byte_stream.h"
#include "format/static_solid/static_solid_archive_hms_chunk_ids.h"
#include "format/static_solid/static_solid_archive_node_graph.h"
#include "format/static_solid/static_scene_archive_models.h"
namespace {

int ReadZoneFogDiagnostic(
        CGameCtnReplayStaticSolidArchiveByteStream *byteStream,
        CGameCtnReplayArchiveStaticModelCollection *archiveModels) {
    if (byteStream == nullptr) {
        return 0;
    }
    constexpr u32 kWordCount = 7u;
    u32 words[kWordCount]{};
    const u32 startOffset = byteStream->Offset();
    for (u32 index = 0u; index < kWordCount; ++index) {
        if (!byteStream->ReadU32(&words[index])) {
            return 0;
        }
    }
    StaticSceneFog fog;
    for (u32 index = 0u; index < 3u; ++index) {
        std::memcpy(&fog.color[index], &words[index], sizeof(float));
    }
    std::memcpy(&fog.start, &words[3], sizeof(float));
    std::memcpy(&fog.end, &words[4], sizeof(float));
    std::memcpy(&fog.density, &words[5], sizeof(float));
    fog.flags = words[6];
    if (archiveModels != nullptr) {
        archiveModels->SetFog(fog);
    }
    if (std::getenv("FOREVERVIEWER_FOG_DIAGNOSTICS") != nullptr) {
        const StaticSolidArchivePayload *payload = byteStream->PayloadAsset();
        std::fprintf(stderr,
                     "[fog] CHmsZone source=%s offset=%u",
                     payload != nullptr ? payload->SelectedDescriptorPath() : "<none>",
                     startOffset);
        for (u32 index = 0u; index < kWordCount; ++index) {
            float value = 0.0f;
            std::memcpy(&value, &words[index], sizeof(value));
            std::fprintf(stderr, " word%u=0x%08x/%g", index, words[index], value);
        }
        std::fputc('\n', stderr);
    }
    return 1;
}

int ReadHmsItemArchiveState(
        CGameCtnReplayStaticSolidArchiveByteStream *byteStream,
        CGameCtnReplayStaticSolidArchiveNodeGraph *archiveNodeGraph,
        u32 hmsNodeIndex) {
    HmsItemArchiveWords state;
    u32 visibility = 0u;
    if (!byteStream->ReadU32(&state.physics) ||
        !byteStream->ReadU32(&state.rendering) ||
        !byteStream->ReadU16(&visibility)) {
        return 0;
    }
    state.visibility = visibility;
    if (std::getenv("FOREVERVIEWER_HMS_ITEM_DIAGNOSTICS") != nullptr) {
        const StaticSolidArchivePayload *payload = byteStream->PayloadAsset();
        std::fprintf(
                stderr,
                "[hms-item] source=%s node=%u physics=0x%08x "
                "shadowCount=%u shadowEnabled=%u visionStatic=%u "
                "rendering=0x%08x visibility=0x%04x\n",
                payload != nullptr ? payload->SelectedDescriptorPath() : "<none>",
                hmsNodeIndex, state.physics,
                state.physics & 0xffu,
                (state.physics >> 23u) & 1u,
                (state.physics >> 8u) & 1u,
                state.rendering, state.visibility & 0xffffu);
    }
    return archiveNodeGraph == nullptr ||
           archiveNodeGraph->RememberHmsItemState(
                   ArchiveNodeReference::FromIndex(hmsNodeIndex), state);
}

}  // namespace

int CHmsArchiveDiscardedRefsPayload::ReadSingle(
        CGameCtnReplayStaticSolidArchiveNodeRefReader *nodeRefs) {
    return nodeRefs != nullptr && nodeRefs->ReadNodPtr(nullptr);
}

int CHmsArchiveDiscardedRefsPayload::ReadFastBuffer(
        CGameCtnReplayStaticSolidArchiveByteStream *byteStream,
        CGameCtnReplayStaticSolidArchiveNodeRefReader *nodeRefs) {
    if (byteStream == nullptr || nodeRefs == nullptr) {
        return 0;
    }
    constexpr u32 kMaxArchivedRefCount = 0x100000u;
    u32 reservedWord = 0u;
    u32 count = 0u;
    if (!byteStream->ReadU32(&reservedWord) ||
        !byteStream->ReadU32(&count) ||
        count > kMaxArchivedRefCount) {
        return 0;
    }
    for (u32 i = 0u; i < count; i++) {
        if (!ReadSingle(nodeRefs)) {
            return 0;
        }
    }
    return 1;
}

int CHmsReflectGroundArchivePayload::Read(
        CGameCtnReplayStaticSolidArchiveByteStream *byteStream) {
    if (byteStream == nullptr) {
        return 0;
    }
    StaticSceneWater decoded = water;
    if (!byteStream->ReadBool(&decoded.enabled)) {
        return 0;
    }
    if (decoded.enabled != 0u) {
        for (auto &value : decoded.position)
            if (!byteStream->ReadF32(&value)) return 0;
        for (auto &value : decoded.normal)
            if (!byteStream->ReadF32(&value)) return 0;
    }
    water = decoded;
    return 1;
}

CHmsItemSolidArchivePayload::CHmsItemSolidArchivePayload(u32 hmsNodeIndex)
        : hmsNode_(ArchiveNodeReference::FromIndex(hmsNodeIndex)),
          solidNode_(
                  ArchiveNodeReference::Invalid()) {}

int CHmsItemSolidArchivePayload::Read(
        CGameCtnReplayStaticSolidArchiveNodeGraph *archiveNodeGraph,
        CGameCtnReplayStaticSolidArchiveNodeRefReader *nodeRefs) {
    if (nodeRefs == nullptr || !nodeRefs->ReadNodeRef(&solidNode_)) {
        return 0;
    }
    return archiveNodeGraph == nullptr ||
           archiveNodeGraph->RememberMobilSolidLink(
                   hmsNode_,
                   solidNode_);
}

int CHmsSoundSourceArchivePayload::ReadSoundRef(
        CGameCtnReplayStaticSolidArchiveNodeRefReader *nodeRefs) {
    return CHmsArchiveDiscardedRefsPayload::ReadSingle(nodeRefs);
}

int CHmsSoundSourceArchivePayload::ReadSoundRefRealBool(
        CGameCtnReplayStaticSolidArchiveByteStream *byteStream,
        CGameCtnReplayStaticSolidArchiveNodeRefReader *nodeRefs) {
    return ReadSoundRef(nodeRefs) &&
           byteStream != nullptr &&
           byteStream->Skip(8u);
}

int CHmsLightArchivePayload::Read(
        CGameCtnReplayStaticSolidArchiveByteStream *byteStream,
        CGameCtnReplayStaticSolidArchiveNodeGraph *archiveNodeGraph,
        ArchiveNodeReference hmsLightNode,
        u32 chunkId,
        CGameCtnReplayStaticSolidArchiveNodeRefReader *nodeRefs) {
    if (byteStream == nullptr || nodeRefs == nullptr) {
        return 0;
    }
    CGameCtnReplayStaticSolidArchiveNodeGraph::CHmsLightArchiveDefinition
            definition;
    if (!byteStream->ReadU32(&definition.kind) ||
        !nodeRefs->ReadNodeRef(&definition.gxLight)) {
        return 0;
    }
    if (chunkId != ArchiveChunkIdValue(CHmsLightArchiveChunkId::Root) &&
        definition.kind == 4u &&
        !nodeRefs->ReadNodeRef(&definition.projectorBitmap)) {
        return 0;
    }
    if ((chunkId == ArchiveChunkIdValue(CHmsLightArchiveChunkId::AmbientCube) ||
         chunkId == ArchiveChunkIdValue(CHmsLightArchiveChunkId::Gradient)) &&
        !nodeRefs->ReadNodeRef(&definition.cubeBitmap)) {
        return 0;
    }
    if (chunkId == ArchiveChunkIdValue(CHmsLightArchiveChunkId::Gradient) &&
        !nodeRefs->ReadNodeRef(&definition.gradientBitmap)) {
        return 0;
    }
    switch (chunkId) {
        case ArchiveChunkIdValue(CHmsLightArchiveChunkId::Root):
        case ArchiveChunkIdValue(CHmsLightArchiveChunkId::GxLight):
        case ArchiveChunkIdValue(CHmsLightArchiveChunkId::AmbientCube):
        case ArchiveChunkIdValue(CHmsLightArchiveChunkId::Gradient):
            return archiveNodeGraph == nullptr ||
                   archiveNodeGraph->RememberCHmsLight(
                           hmsLightNode, definition);
        default:
            return 0;
    }
}

int CGameCtnReplayStaticSolidArchiveHmsReader::ParseCHmsZoneChunk(
        CGameCtnReplayStaticSolidArchiveByteStream *byteStream,
        CGameCtnReplayArchiveStaticModelCollection *archiveModels,
        CGameCtnReplayStaticSolidArchiveNodeGraph *archiveNodeGraph,
        ArchiveNodeReference hmsNode,
        u32 chunkId,
        CGameCtnReplayStaticSolidArchiveNodeRefReader *nodeRefs) {
    if (byteStream == nullptr || nodeRefs == nullptr) {
        return 0;
    }
    switch (chunkId) {
        case ArchiveChunkIdValue(CHmsZoneArchiveChunkId::Root):
            return byteStream->Skip(4u);
        case ArchiveChunkIdValue(CHmsZoneArchiveChunkId::EmptyOld):
            return 1;
        case ArchiveChunkIdValue(CHmsZoneArchiveChunkId::MaterialsAndFog):
            return CHmsArchiveDiscardedRefsPayload::ReadFastBuffer(byteStream,
                                                                   nodeRefs) &&
                   ReadZoneFogDiagnostic(byteStream, archiveModels);
        case ArchiveChunkIdValue(CHmsZoneArchiveChunkId::ReflectGround): {
            CHmsReflectGroundArchivePayload ground;
            const auto *node = archiveNodeGraph ? archiveNodeGraph->FindNode(hmsNode) : nullptr;
            if (node && node->ZoneWater()) ground.water = *node->ZoneWater();
            return ground.Read(byteStream) &&
                   (archiveNodeGraph == nullptr ||
                    archiveNodeGraph->RememberZoneWater(hmsNode, ground.water));
        }
        case ArchiveChunkIdValue(CHmsZoneArchiveChunkId::NodRef):
            return CHmsArchiveDiscardedRefsPayload::ReadSingle(nodeRefs);
        case ArchiveChunkIdValue(CHmsZoneArchiveChunkId::MaterialBuffer):
            return CHmsArchiveDiscardedRefsPayload::ReadFastBuffer(byteStream,
                                                                   nodeRefs);
        case ArchiveChunkIdValue(CHmsZoneArchiveChunkId::RefBuffer):
            return CHmsArchiveDiscardedRefsPayload::ReadSingle(nodeRefs);
        default:
            return 0;
    }
}

int CGameCtnReplayStaticSolidArchiveHmsReader::ParseCHmsItemChunk(
        CGameCtnReplayStaticSolidArchiveByteStream *byteStream,
        CGameCtnReplayStaticSolidArchiveNodeGraph *archiveNodeGraph,
        u32 hmsNodeIndex,
        u32 chunkId,
        CGameCtnReplayStaticSolidArchiveNodeRefReader *nodeRefs) {
    if (byteStream == nullptr || nodeRefs == nullptr) {
        return 0;
    }
    switch (chunkId) {
        case ArchiveChunkIdValue(CHmsItemArchiveChunkId::Root):
            return byteStream->Skip(16u);
        case ArchiveChunkIdValue(CHmsItemArchiveChunkId::Solid): {
            CHmsItemSolidArchivePayload solidPayload(hmsNodeIndex);
            return solidPayload.Read(archiveNodeGraph, nodeRefs);
        }
        case ArchiveChunkIdValue(CHmsItemArchiveChunkId::CorpusArray):
            return CHmsArchiveDiscardedRefsPayload::ReadFastBuffer(byteStream,
                                                                   nodeRefs);
        case ArchiveChunkIdValue(CHmsItemArchiveChunkId::PhysicsFlags20):
            return byteStream->Skip(20u);
        case ArchiveChunkIdValue(CHmsItemArchiveChunkId::PhysicsFlags17):
            return byteStream->Skip(17u);
        case ArchiveChunkIdValue(CHmsItemArchiveChunkId::PhysicsFlags21):
            return byteStream->Skip(21u);
        case ArchiveChunkIdValue(CHmsItemArchiveChunkId::PhysicsFlags25A):
        case ArchiveChunkIdValue(CHmsItemArchiveChunkId::PhysicsFlags25B):
            return byteStream->Skip(25u);
        case ArchiveChunkIdValue(CHmsItemArchiveChunkId::Flags12):
            return byteStream->Skip(12u);
        case ArchiveChunkIdValue(CHmsItemArchiveChunkId::Flags4):
            return byteStream->Skip(4u);
        case ArchiveChunkIdValue(CHmsItemArchiveChunkId::PhysicsFlagsLegacy):
            return byteStream->Skip(8u);
        case ArchiveChunkIdValue(CHmsItemArchiveChunkId::PhysicsFlagsAndNat16A):
        case ArchiveChunkIdValue(CHmsItemArchiveChunkId::PhysicsFlagsAndNat16B):
        case ArchiveChunkIdValue(CHmsItemArchiveChunkId::PhysicsFlagsAndNat16C):
        case ArchiveChunkIdValue(CHmsItemArchiveChunkId::PhysicsFlagsAndNat16D):
        case ArchiveChunkIdValue(CHmsItemArchiveChunkId::PhysicsFlagsAndNat16E):
        case ArchiveChunkIdValue(CHmsItemArchiveChunkId::PhysicsFlagsAndNat16F):
        case ArchiveChunkIdValue(CHmsItemArchiveChunkId::PhysicsFlagsAndNat16G):
            return ReadHmsItemArchiveState(
                    byteStream, archiveNodeGraph, hmsNodeIndex);
        default:
            return 0;
    }
}

int CGameCtnReplayStaticSolidArchiveHmsReader::ParseCHmsSoundSourceChunk(
        CGameCtnReplayStaticSolidArchiveByteStream *byteStream,
        u32 chunkId,
        CGameCtnReplayStaticSolidArchiveNodeRefReader *nodeRefs) {
    if (byteStream == nullptr || nodeRefs == nullptr) {
        return 0;
    }
    switch (chunkId) {
        case ArchiveChunkIdValue(CHmsSoundSourceArchiveChunkId::Root):
            return 1;
        case ArchiveChunkIdValue(CHmsSoundSourceArchiveChunkId::SoundRef):
            return CHmsSoundSourceArchivePayload::ReadSoundRef(nodeRefs);
        case ArchiveChunkIdValue(CHmsSoundSourceArchiveChunkId::VolumeAndPitch):
            return byteStream->Skip(8u);
        case ArchiveChunkIdValue(CHmsSoundSourceArchiveChunkId::VolumePitchAndPan):
        case ArchiveChunkIdValue(CHmsSoundSourceArchiveChunkId::SoundRefIntegerBool):
            return byteStream->Skip(12u);
        case ArchiveChunkIdValue(CHmsSoundSourceArchiveChunkId::SoundRefRealBool):
            return CHmsSoundSourceArchivePayload::ReadSoundRefRealBool(
                    byteStream,
                    nodeRefs);
        case ArchiveChunkIdValue(CHmsSoundSourceArchiveChunkId::PocEmitter):
            return byteStream->Skip(4u);
        default:
            return 0;
    }
}

int CGameCtnReplayStaticSolidArchiveHmsReader::ParseHmsChunk(
        CGameCtnReplayStaticSolidArchiveByteStream *byteStream,
        CGameCtnReplayArchiveStaticModelCollection *archiveModels,
        CGameCtnReplayStaticSolidArchiveNodeGraph *archiveNodeGraph,
        ArchiveNodeReference hmsNode,
        u32 classId,
        u32 chunkId,
        CGameCtnReplayStaticSolidArchiveNodeRefReader *nodeRefs) {
    if (classId == TMNF_CLASS_CHmsZone ||
        classId == TMNF_CLASS_CHmsZoneDynamic) {
        return ParseCHmsZoneChunk(byteStream,
                                  archiveModels,
                                  archiveNodeGraph,
                                  hmsNode,
                                  chunkId,
                                  nodeRefs);
    }
    if (classId == TMNF_CLASS_CHmsItem) {
        return ParseCHmsItemChunk(byteStream,
                                  archiveNodeGraph,
                                  hmsNode.Index(),
                                  chunkId,
                                  nodeRefs);
    }
    if (classId == TMNF_CLASS_CHmsSoundSource) {
        return ParseCHmsSoundSourceChunk(byteStream,
                                         chunkId,
                                         nodeRefs);
    }
    if (classId == TMNF_CLASS_CHmsLight) {
        CHmsLightArchivePayload lightPayload;
        return lightPayload.Read(byteStream, archiveNodeGraph, hmsNode,
                                 chunkId, nodeRefs);
    }
    return 0;
}
