#include "format/camera/race_camera_archive_reader.h"

#include "format/archive/archive_class_ids.h"
#include "format/static_solid/static_solid_archive_byte_stream.h"
#include "format/static_solid/static_solid_archive_chunk_dispatcher.h"
#include "format/static_solid/static_solid_archive_cmwid_state.h"
#include "format/static_solid/static_solid_archive_node_ref_reader.h"

bool RaceCameraArchiveReader::IsCameraClass(u32 classId) {
    return classId == TMNF_CLASS_CGameControlCamera ||
           classId == TMNF_CLASS_CGameControlCameraTrackManiaRace ||
           classId == TMNF_CLASS_CGameControlCameraTrackManiaRace2 ||
           classId == TMNF_CLASS_CGameControlCameraTrackManiaRace3;
}

u32 RaceCameraArchiveReader::FeedbackClassId(u32 classId) {
    return classId == TMNF_CLASS_CGameControlCamera ? 0x0a00c000u : 0x03072000u;
}

u32 RaceCameraArchiveReader::ChunkInfo(u32 classId, u32 chunkId) {
    // Native chunk flags: 005d9580, 005d8770, 0045bbb0.
    if (chunkId >= 0x0306b000u && chunkId <= 0x0306b00bu)
        return chunkId >= 0x0306b00au ? 3u : 1u;
    if (classId != TMNF_CLASS_CGameControlCamera &&
        chunkId >= 0x03072000u && chunkId <= 0x03072002u)
        return chunkId == 0x03072000u ? 1u : 3u;
    if (chunkId == classId ||
        (classId != TMNF_CLASS_CGameControlCamera &&
         classId != TMNF_CLASS_CGameControlCameraTrackManiaRace &&
         chunkId == classId + 1u))
        return 3u;
    return 0u;
}

int RaceCameraArchiveReader::ParseChunk(
        const CGameCtnReplayStaticSolidArchiveChunkDispatchContext &context,
        u32 classId, u32 chunkId) {
    auto *stream = context.byteStream;
    if (!stream || !context.nodeRefs)
        return 0;
    switch (chunkId) {
    case 0x0306b00au:
        return context.cmwIdState && context.cmwIdState->ReadSkip(*stream);
    case 0x0306b00bu:
        return stream->Skip(156u);
    case 0x03072000u:
        return stream->Skip(24u);
    case 0x03072001u:
        return stream->Skip(60u);
    case 0x03072002u:
        return stream->Skip(4u);
    case TMNF_CLASS_CGameControlCameraTrackManiaRace:
        return stream->Skip(56u);
    case TMNF_CLASS_CGameControlCameraTrackManiaRace2:
    case TMNF_CLASS_CGameControlCameraTrackManiaRace3:
        // Curves are inline nodes, not byte ranges: reading them applies
        // their CFuncKeys feedback before subsequent encrypted pages.
        return stream->Skip(classId == TMNF_CLASS_CGameControlCameraTrackManiaRace2
                                    ? 220u : 260u) &&
               context.nodeRefs->ReadNodPtr(nullptr) &&
               context.nodeRefs->ReadNodPtr(nullptr) &&
               context.nodeRefs->ReadNodPtr(nullptr) &&
               (classId != TMNF_CLASS_CGameControlCameraTrackManiaRace2 ||
                stream->Skip(16u));
    case 0x24086001u:
    case 0x24087001u:
        return stream->Skip(4u);
    default:
        return 0;
    }
}
