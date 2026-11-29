#pragma once

#include "engine/core/engine_types.h"

struct CGameCtnReplayStaticSolidArchiveChunkDispatchContext;

struct RaceCameraArchiveReader {
    static bool IsCameraClass(u32 classId);
    static u32 FeedbackClassId(u32 classId);
    static u32 ChunkInfo(u32 classId, u32 chunkId);
    static int ParseChunk(
            const CGameCtnReplayStaticSolidArchiveChunkDispatchContext &context,
            u32 classId, u32 chunkId);
};
