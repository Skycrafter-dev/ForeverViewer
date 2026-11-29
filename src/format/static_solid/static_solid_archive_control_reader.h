#ifndef TMNF_STATIC_SOLID_ARCHIVE_CONTROL_READER_H
#define TMNF_STATIC_SOLID_ARCHIVE_CONTROL_READER_H

#include "engine/core/engine_types.h"

struct CGameCtnReplayStaticSolidArchiveChunkDispatchContext;

class CGameCtnReplayStaticSolidArchiveControlReader {
public:
    static int ParseControlChunk(
            const CGameCtnReplayStaticSolidArchiveChunkDispatchContext &context,
            u32 classId,
            u32 chunkId);
};

#endif
