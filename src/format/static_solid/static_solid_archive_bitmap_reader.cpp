#include "format/static_solid/static_solid_archive_bitmap_reader.h"

#include "format/archive/tmnf_archive_ids.h"
#include "format/archive/plug_file_gen_archive_codec.h"
#include "format/static_solid/static_solid_archive_byte_stream.h"
#include "format/static_solid/static_solid_archive_stream_roles.h"
#include "format/static_solid/static_solid_archive_node_ref_reader.h"

namespace {

constexpr u32 MaxArchiveArrayCount = 0x100000u;
constexpr u32 SkipBlockMarker = 0x534b4950u;

constexpr u32 CPlugBitmapChunkImage14 = 0x09011014u;
constexpr u32 CPlugBitmapChunkImage15 = 0x09011015u;
constexpr u32 CPlugBitmapChunkImage18 = 0x09011018u;
constexpr u32 CPlugBitmapChunkFloat19 = 0x09011019u;
constexpr u32 CPlugBitmapChunkFlags1b = 0x0901101bu;
constexpr u32 CPlugBitmapChunkUv1c = 0x0901101cu;
constexpr u32 CPlugBitmapChunkShorts1d = 0x0901101du;
constexpr u32 CPlugBitmapChunkVec2Array1e = 0x0901101eu;
constexpr u32 CPlugBitmapChunkFlags1f = 0x0901101fu;
constexpr u32 CPlugBitmapChunkFloatArray20 = 0x09011020u;
constexpr u32 CPlugBitmapChunkWord21 = 0x09011021u;
constexpr u32 CPlugBitmapChunkImage22 = 0x09011022u;
constexpr u32 CPlugBitmapChunkEmpty23 = 0x09011023u;
constexpr u32 CPlugBitmapChunkFlags24 = 0x09011024u;
constexpr u32 CPlugBitmapChunkUv25 = 0x09011025u;
constexpr u32 CPlugBitmapChunkInt2_28 = 0x09011028u;
constexpr u32 CPlugBitmapChunkWord2e = 0x0901102eu;
constexpr u32 CPlugBitmapChunkEmpty30 = 0x09011030u;

constexpr u32 CPlugBitmapRenderChunkShorts03 = 0x09086003u;
constexpr u32 CPlugBitmapRenderChunkSkip08 = 0x09086008u;
constexpr u32 CPlugBitmapRenderChunkFloat0a = 0x0908600au;
constexpr u32 CPlugBitmapRenderChunkClear0b = 0x0908600bu;
constexpr u32 CPlugBitmapRenderChunkSub0c = 0x0908600cu;
constexpr u32 CPlugBitmapRenderChunkWord0d = 0x0908600du;
constexpr u32 CPlugBitmapRenderChunkWord0e = 0x0908600eu;
constexpr u32 CPlugBitmapRenderWaterChunkState05 = 0x09087005u;
constexpr u32 CPlugBitmapRenderWaterChunkState06 = 0x09087006u;
constexpr u32 CPlugBitmapRenderHemisphereChunkState00 = 0x09058000u;
constexpr u32 CPlugBitmapRenderHemisphereChunkState01 = 0x09058001u;
constexpr u32 CPlugBitmapRenderCameraChunkState00 = 0x09089000u;
constexpr u32 CPlugBitmapRenderCameraChunkState01 = 0x09089001u;
constexpr u32 CPlugBitmapRenderSubChunkBitmap00 = 0x09091000u;
constexpr u32 CPlugBitmapRenderLightFromMapChunkState00 = 0x09021000u;
constexpr u32 CPlugBitmapRenderLightFromMapChunkState01 = 0x09021001u;
constexpr u32 CPlugBitmapRenderLightOccChunkState00 = 0x0909f000u;

int SkipU32Array(CGameCtnReplayStaticSolidArchiveByteStream *byteStream) {
    u32 count = 0u;
    return byteStream != nullptr && byteStream->ReadU32(&count) &&
           count <= MaxArchiveArrayCount &&
           byteStream->SkipCounted(count, 4u);
}

int SkipSizedBlock(CGameCtnReplayStaticSolidArchiveByteStream *byteStream,
                   u32 expectedByteCount) {
    u32 marker = 0u;
    u32 byteCount = 0u;
    return byteStream != nullptr && byteStream->ReadU32(&marker) &&
           marker == SkipBlockMarker && byteStream->ReadU32(&byteCount) &&
           byteCount == expectedByteCount && byteStream->Skip(byteCount);
}

}  // namespace

int CGameCtnReplayStaticSolidArchiveBitmapReader::ParseCPlugFileGenPayload(
        CGameCtnReplayStaticSolidArchiveByteStream *byteStream,
        CGameCtnReplayStaticSolidArchiveNodeRefReader *nodeRefs) {
    if (byteStream == nullptr || nodeRefs == nullptr) return 0;
    struct Reader {
        CGameCtnReplayStaticSolidArchiveByteStream &stream;
        u32 Remaining() const {
            return stream.Offset() <= stream.PayloadUncompressedSize()
                    ? stream.PayloadUncompressedSize() - stream.Offset() : 0u;
        }
        int ReadU32(u32 *value) { return stream.ReadU32(value); }
        int ReadF32(float *value) { return stream.ReadF32(value); }
        int Read(unsigned char *out, u32 size) { return stream.Read(out, size); }
        int Skip(u32 size) { return stream.Skip(size); }
    } reader{*byteStream};
    return TmnfFormat::ReadFileGenArchive(reader);
}

int CGameCtnReplayStaticSolidArchiveBitmapReader::ParseCPlugBitmapChunk(
        CGameCtnReplayStaticSolidArchiveByteStream *byteStream,
        u32 chunkId,
        CGameCtnReplayStaticSolidArchiveNodeRefReader *nodeRefs) {
    if (byteStream == nullptr || nodeRefs == nullptr) {
        return 0;
    }
    switch (chunkId) {
    case CPlugBitmapChunkFloat19:
    case CPlugBitmapChunkFlags1b:
    case CPlugBitmapChunkFlags1f:
    case CPlugBitmapChunkWord21:
    case CPlugBitmapChunkFlags24:
    case CPlugBitmapChunkWord2e:
        return byteStream->Skip(4u);
    case CPlugBitmapChunkUv1c:
        return byteStream->Skip(20u);
    case CPlugBitmapChunkShorts1d:
        return byteStream->Skip(4u);
    case CPlugBitmapChunkVec2Array1e: {
        u32 count = 0u;
        return byteStream->ReadU32(&count) &&
               count <= MaxArchiveArrayCount &&
               byteStream->SkipCounted(count, 4u);
    }
    case CPlugBitmapChunkFloatArray20:
        return SkipU32Array(byteStream);
    case CPlugBitmapChunkImage14:
    case CPlugBitmapChunkImage15:
    case CPlugBitmapChunkImage18:
    case CPlugBitmapChunkImage22: {
        u32 flags4c = 0u;
        if (!nodeRefs->ReadNodPtr(nullptr) || !byteStream->ReadU32(&flags4c) ||
            !byteStream->Skip(20u)) {
            return 0;
        }
        // ArchivePixelUpdateOld22 (00847020), also used by chunks 14/15.
        const u32 pixelUpdate = (flags4c >> 8u) & 0xffu;
        if (pixelUpdate == 4u) return nodeRefs->ReadNodPtr(nullptr);
        return pixelUpdate != 5u && pixelUpdate != 7u && pixelUpdate != 8u;
    }
    case CPlugBitmapChunkUv25:
        return byteStream->Skip(24u);
    case CPlugBitmapChunkInt2_28:
        return byteStream->Skip(8u);
    case CPlugBitmapChunkEmpty23:
    case CPlugBitmapChunkEmpty30:
        return 1;
    default:
        return 0;
    }
}

int CGameCtnReplayStaticSolidArchiveBitmapReader::
ParseCPlugBitmapRenderWaterChunk(
        CGameCtnReplayStaticSolidArchiveByteStream *byteStream,
        u32 chunkId,
        CGameCtnReplayStaticSolidArchiveNodeRefReader *nodeRefs,
        CGameCtnReplayStaticSolidArchiveFeedbackSink *feedbackSink) {
    if (byteStream == nullptr || nodeRefs == nullptr ||
        feedbackSink == nullptr) {
        return 0;
    }
    switch (chunkId) {
    case CPlugBitmapRenderChunkShorts03:
        return byteStream->Skip(8u);
    case CPlugBitmapRenderChunkSkip08:
        return SkipSizedBlock(byteStream, 8u);
    case CPlugBitmapRenderChunkFloat0a:
    case CPlugBitmapRenderChunkWord0d:
    case CPlugBitmapRenderChunkWord0e:
        return byteStream->Skip(4u);
    case CPlugBitmapRenderChunkClear0b:
        return byteStream->Skip(8u) && nodeRefs->ReadNodPtr(nullptr) &&
               byteStream->Skip(8u);
    case CPlugBitmapRenderChunkSub0c:
        return nodeRefs->ReadNodPtr(nullptr);
    case CPlugBitmapRenderWaterChunkState05:
        return SkipSizedBlock(byteStream, 92u);
    case CPlugBitmapRenderWaterChunkState06:
        return SkipSizedBlock(byteStream, 4u);
    default:
        return 0;
    }
}

int CGameCtnReplayStaticSolidArchiveBitmapReader::
ParseCPlugBitmapRenderHemisphereChunk(
        CGameCtnReplayStaticSolidArchiveByteStream *byteStream,
        u32 chunkId,
        CGameCtnReplayStaticSolidArchiveNodeRefReader *nodeRefs,
        CGameCtnReplayStaticSolidArchiveFeedbackSink *feedbackSink) {
    if (byteStream == nullptr || nodeRefs == nullptr ||
        feedbackSink == nullptr) {
        return 0;
    }
    if (chunkId == CPlugBitmapRenderHemisphereChunkState00) {
        return byteStream->Skip(8u);
    }
    if (chunkId == CPlugBitmapRenderHemisphereChunkState01) {
        return byteStream->Skip(36u);
    }
    return ParseCPlugBitmapRenderWaterChunk(
            byteStream, chunkId, nodeRefs, feedbackSink);
}

int CGameCtnReplayStaticSolidArchiveBitmapReader::
ParseCPlugBitmapRenderCameraChunk(
        CGameCtnReplayStaticSolidArchiveByteStream *byteStream,
        u32 chunkId,
        CGameCtnReplayStaticSolidArchiveNodeRefReader *nodeRefs,
        CGameCtnReplayStaticSolidArchiveFeedbackSink *feedbackSink) {
    if (byteStream == nullptr || nodeRefs == nullptr ||
        feedbackSink == nullptr) {
        return 0;
    }
    if (chunkId == CPlugBitmapRenderCameraChunkState00) {
        return byteStream->Skip(4u);
    }
    if (chunkId == CPlugBitmapRenderCameraChunkState01) {
        return byteStream->Skip(4u);
    }
    return ParseCPlugBitmapRenderWaterChunk(
            byteStream, chunkId, nodeRefs, feedbackSink);
}

int CGameCtnReplayStaticSolidArchiveBitmapReader::
ParseCPlugBitmapRenderSubChunk(
        CGameCtnReplayStaticSolidArchiveByteStream *byteStream,
        u32 chunkId,
        CGameCtnReplayStaticSolidArchiveNodeRefReader *nodeRefs,
        CGameCtnReplayStaticSolidArchiveFeedbackSink *feedbackSink) {
    if (byteStream == nullptr || nodeRefs == nullptr ||
        feedbackSink == nullptr) {
        return 0;
    }
    if (chunkId == CPlugBitmapRenderSubChunkBitmap00) {
        return nodeRefs->ReadNodPtr(nullptr);
    }
    return ParseCPlugBitmapRenderWaterChunk(
            byteStream, chunkId, nodeRefs, feedbackSink);
}

int CGameCtnReplayStaticSolidArchiveBitmapReader::
ParseCPlugBitmapRenderLightFromMapChunk(
        CGameCtnReplayStaticSolidArchiveByteStream *byteStream,
        u32 chunkId,
        CGameCtnReplayStaticSolidArchiveNodeRefReader *nodeRefs,
        CGameCtnReplayStaticSolidArchiveFeedbackSink *feedbackSink) {
    if (byteStream == nullptr || nodeRefs == nullptr ||
        feedbackSink == nullptr) {
        return 0;
    }
    // CPlugBitmapRenderLightFromMap::Chunk serializes two naturals followed
    // by four ranges in revision 0, and four additional range endpoints in
    // revision 1.
    if (chunkId == CPlugBitmapRenderLightFromMapChunkState00) {
        return byteStream->Skip(24u);
    }
    if (chunkId == CPlugBitmapRenderLightFromMapChunkState01) {
        return byteStream->Skip(40u);
    }
    return ParseCPlugBitmapRenderWaterChunk(
            byteStream, chunkId, nodeRefs, feedbackSink);
}

int CGameCtnReplayStaticSolidArchiveBitmapReader::
ParseCPlugBitmapRenderLightOccChunk(
        CGameCtnReplayStaticSolidArchiveByteStream *byteStream,
        u32 chunkId,
        CGameCtnReplayStaticSolidArchiveNodeRefReader *nodeRefs,
        CGameCtnReplayStaticSolidArchiveFeedbackSink *feedbackSink) {
    if (byteStream == nullptr || nodeRefs == nullptr ||
        feedbackSink == nullptr) {
        return 0;
    }
    // CPlugBitmapRenderLightOcc::Chunk archives its projection extent and
    // under-blend, followed by the bitmap used to build the occlusion target.
    if (chunkId == CPlugBitmapRenderLightOccChunkState00) {
        return byteStream->Skip(8u) && nodeRefs->ReadNodPtr(nullptr);
    }
    return ParseCPlugBitmapRenderWaterChunk(
            byteStream, chunkId, nodeRefs, feedbackSink);
}
