#ifndef TMNF_STATIC_SOLID_ARCHIVE_BITMAP_READER_H
#define TMNF_STATIC_SOLID_ARCHIVE_BITMAP_READER_H

#include "engine/core/engine_types.h"

class CGameCtnReplayStaticSolidArchiveByteStream;
class CGameCtnReplayStaticSolidArchiveNodeRefReader;
class CGameCtnReplayStaticSolidArchiveFeedbackSink;

struct CGameCtnReplayStaticSolidArchiveBitmapReader {
    static int ParseCPlugBitmapChunk(
            CGameCtnReplayStaticSolidArchiveByteStream *byteStream,
            u32 chunkId,
            CGameCtnReplayStaticSolidArchiveNodeRefReader *nodeRefs);
    static int ParseCPlugBitmapRenderWaterChunk(
            CGameCtnReplayStaticSolidArchiveByteStream *byteStream,
            u32 chunkId,
            CGameCtnReplayStaticSolidArchiveNodeRefReader *nodeRefs,
            CGameCtnReplayStaticSolidArchiveFeedbackSink *feedbackSink);
    static int ParseCPlugBitmapRenderHemisphereChunk(
            CGameCtnReplayStaticSolidArchiveByteStream *byteStream,
            u32 chunkId,
            CGameCtnReplayStaticSolidArchiveNodeRefReader *nodeRefs,
            CGameCtnReplayStaticSolidArchiveFeedbackSink *feedbackSink);
    static int ParseCPlugBitmapRenderCameraChunk(
            CGameCtnReplayStaticSolidArchiveByteStream *byteStream,
            u32 chunkId,
            CGameCtnReplayStaticSolidArchiveNodeRefReader *nodeRefs,
            CGameCtnReplayStaticSolidArchiveFeedbackSink *feedbackSink);
    static int ParseCPlugBitmapRenderSubChunk(
            CGameCtnReplayStaticSolidArchiveByteStream *byteStream,
            u32 chunkId,
            CGameCtnReplayStaticSolidArchiveNodeRefReader *nodeRefs,
            CGameCtnReplayStaticSolidArchiveFeedbackSink *feedbackSink);
    static int ParseCPlugBitmapRenderLightFromMapChunk(
            CGameCtnReplayStaticSolidArchiveByteStream *byteStream,
            u32 chunkId,
            CGameCtnReplayStaticSolidArchiveNodeRefReader *nodeRefs,
            CGameCtnReplayStaticSolidArchiveFeedbackSink *feedbackSink);
    static int ParseCPlugBitmapRenderLightOccChunk(
            CGameCtnReplayStaticSolidArchiveByteStream *byteStream,
            u32 chunkId,
            CGameCtnReplayStaticSolidArchiveNodeRefReader *nodeRefs,
            CGameCtnReplayStaticSolidArchiveFeedbackSink *feedbackSink);
    static int ParseCPlugFileGenPayload(
            CGameCtnReplayStaticSolidArchiveByteStream *byteStream,
            CGameCtnReplayStaticSolidArchiveNodeRefReader *nodeRefs);
};

#endif
