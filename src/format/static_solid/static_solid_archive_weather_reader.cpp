#include "format/static_solid/static_solid_archive_weather_reader.h"

#include "format/archive/archive_class_ids.h"
#include "format/static_solid/static_solid_archive_byte_stream.h"
#include "format/static_solid/static_solid_archive_cmwid_state.h"
#include "format/static_solid/static_solid_archive_node_ref_reader.h"

namespace {
using Context = CGameCtnReplayStaticSolidArchiveChunkDispatchContext;

int References(const Context &context, u32 count, bool fids) {
    if (context.nodeRefs == nullptr || count > 1000000u) return 0;
    for (u32 i = 0; i < count; ++i) {
        if (!(fids ? context.nodeRefs->ReadFidRef(nullptr)
                   : context.nodeRefs->ReadNodeRef(nullptr))) return 0;
    }
    return 1;
}

int Clouds(const Context &context, u32 chunk) {
    auto &stream = *context.byteStream;
    const u32 index = chunk - TMNF_CLASS_CFuncClouds;
    u32 count = 0;
    switch (index) {
        case 0u:
        case 1u:
        case 4u:
            return stream.ReadU32(&count) && References(context, count, true) &&
                    stream.Skip(8u) && References(context, 2u, true) &&
                    stream.Skip(index == 0u ? 4u : 8u);
        case 2u:
            return stream.ReadU32(&count) && count <= 1000000u && stream.Skip(count * 8u);
        case 3u:
            return stream.Skip(12u);
        default: return 0;
    }
}
} // namespace

int ParseWeatherArchiveChunk(const Context &context, u32 classId, u32 chunkId) {
    if (context.byteStream == nullptr) return 0;
    auto &stream = *context.byteStream;
    if (classId == TMNF_CLASS_CMotionManagerWeathers) {
        // 00572ad0 -> ArchiveFastBufferNod: version, count, nodes; chunk 001
        // adds the timer node. Node and FID dispatch are not interchangeable.
        if (chunkId != classId && chunkId != classId + 1u) return 0;
        u32 version, count;
        return stream.ReadU32(&version) && stream.ReadU32(&count) &&
                References(context, count, false) &&
                (chunkId == classId || References(context, 1u, false));
    }
    if (classId == TMNF_CLASS_CFuncClouds) return Clouds(context, chunkId);
    if (classId != TMNF_CLASS_CFuncWeather) return 0;
    // CFuncWeather::Chunk (0058a2a0), current installed weather layout.
    switch (chunkId - classId) {
        case 6u: return stream.Skip(48u);
        case 7u: return 1;
        case 0xbu: return References(context, 6u, true);
        case 0xdu: return stream.Skip(72u);
        case 0xeu:
            return context.cmwIdState != nullptr && stream.Skip(56u) &&
                    context.cmwIdState->ReadSkip(stream) &&
                    References(context, 5u, true) && stream.Skip(24u) &&
                    References(context, 2u, true);
        case 0xfu:
        case 0x11u:
        case 0x13u:
        case 0x14u:
            return References(context, 1u, true);
        case 0x16u:
        case 0x17u:
            return References(context, 1u, false);
        default: return 0;
    }
}
