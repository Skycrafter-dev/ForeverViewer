#ifndef TMNF_STATIC_SOLID_ARCHIVE_SHADER_READER_H
#define TMNF_STATIC_SOLID_ARCHIVE_SHADER_READER_H

#include "engine/core/engine_types.h"
#include "format/archive/archive_node_reference.h"
#include "format/static_solid/static_solid_archive_id.h"

class CGameCtnReplayStaticSolidArchiveByteStream;
struct CGameCtnReplayStaticSolidArchiveCMwIdState;
class CGameCtnReplayStaticSolidArchiveNodeRefReader;
class StaticSolidArchiveLoadSession;

struct CGameCtnReplayStaticSolidArchiveShaderReader {
    static int ParseCPlugShaderChunk(
            CGameCtnReplayStaticSolidArchiveByteStream *byteStream,
            CGameCtnReplayStaticSolidArchiveCMwIdState *cmwIdState,
            u32 classId,
            u32 chunkId,
            StaticSolidArchiveId payload,
            ArchiveNodeReference node,
            StaticSolidArchiveLoadSession *store,
            CGameCtnReplayStaticSolidArchiveNodeRefReader *nodeRefs);
};

#endif
