#pragma once

#include "format/static_solid/static_solid_archive_chunk_dispatcher.h"

int ParseWeatherArchiveChunk(
        const CGameCtnReplayStaticSolidArchiveChunkDispatchContext &context,
        u32 classId, u32 chunkId);
