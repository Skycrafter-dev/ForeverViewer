#include "format/static_solid/static_solid_archive_payload_decoder.h"
#include <stddef.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <vector>

#include "format/archive/tmnf_gbx_body_reader.h"
#include "format/compression/lzo1x.h"
#include "format/pack/installed/plug_file_pack.h"
#include "format/static_solid/static_solid_archive_payload_bytes.h"
#include "format/static_solid/static_solid_archive_payload_stream.h"

namespace {

int RequiredPayloadHasValidReferencePrefix(
        const SNat128 &key,
        const StaticSolidArchivePayload &payload,
        StaticSolidArchiveRawBytes rawPayload) {
    CGameCtnReplayStaticSolidDecodedPayload prefix;
    const int decoded = payload.IsEncrypted()
            ? CGameCtnReplayStaticSolidArchivePayloadReader::
                      DecodeReferenceTablePrefixWithStreamFeedback(
                              key, payload, rawPayload, &prefix)
            : CGameCtnReplayStaticSolidRawPayloadDecoder::Decode(
                      key, payload, rawPayload, &prefix);
    u32 classId = 0u;
    GbxBodyReferenceTable references;
    return decoded && prefix.IsReady() &&
           GbxBodyOffsetReader::TryParseWithReferences(
                   prefix.Bytes(),
                   prefix.ByteCount(),
                   &classId,
                   &references) &&
           classId == payload.DescriptorClassId();
}

}  // namespace

int StaticSolidArchiveLoadSession::DecodeAndAppendArchive(
        StaticSolidArchivePayload payloadAsset,
        CGameCtnReplayArchiveStaticModelCollection *archiveModels,
        CGameCtnReplayStaticSolidDescriptorDependencyQueue *dependencyQueue,
        int required) {
    if (dependencyQueue == nullptr) {
        return 0;
    }
    const SNat128 *packKey = payloadPackSource.Key();
    if (packKey == nullptr) {
        return 0;
    }
    const CGameCtnReplayStaticSolidDecoratorTreeCursor
            descriptorDecoratorTreeStart =
                    MutableArchiveGraph().DecoratorTreeEnd();
    if (!LoadRawPayloadBytesFromPack(&payloadAsset)) {
        return 0;
    }
    const StaticSolidArchiveRawBytes rawPayload =
            RawPayloadBytesForPayload(payloadAsset);
    if (!rawPayload.IsAvailable()) {
        return 0;
    }
    const StaticSolidArchiveId payload = StaticSolidArchiveId::FromIndex(
            static_cast<u32>(payloads.size()));
    if (!AddPayloadAsset(payloadAsset)) {
        return 0;
    }
    const auto discardPayload = [&]() {
        if (!payloads.empty() && payloads.size() - 1u == payload.Index()) {
            payloads.pop_back();
        }
    };

    CGameCtnReplayStaticSolidDecodedPayload decodedPayload;
    int decoded = 0;
    /*
     * Encrypted GBX bodies interleave decryption with class and body feedback.
     * Decrypting an entire payload first can expose a syntactically valid but
     * incomplete node archive, so full-payload decoding is valid only for
     * unencrypted data.
     */
    if (!payloadAsset.IsEncrypted()) {
        decoded = CGameCtnReplayStaticSolidRawPayloadDecoder::Decode(
                *packKey,
                payloadAsset,
                rawPayload,
                &decodedPayload);
    }
    if (decoded) {
        if (!CGameCtnReplayStaticSolidArchivePayloadReader::EnqueueExternalRefDependencies(
                    payloadAsset,
                    decodedPayload.Bytes(),
                    decodedPayload.ByteCount(),
                    this,
                    dependencyQueue)) {
            discardPayload();
            return 0;
        }
        CGameCtnReplayStaticSolidArchiveDecodeStats stats;
        const StaticSolidArchiveRollback checkpoint =
                MarkDecodedArchiveTail(archiveModels);
        if (!CGameCtnReplayStaticSolidArchivePayloadReader::ParseDecodedIntoStore(
                    payloadAsset,
                    decodedPayload.Bytes(),
                    decodedPayload.ByteCount(),
                    this,
                    archiveModels,
                    payload,
                    &stats)) {
            if (!RestoreDecodedArchiveTail(checkpoint, archiveModels)) {
                discardPayload();
                return 0;
            }
            decodedPayload.Clear();
            decoded = 0;
        }
    }
    if (!decoded &&
        payloadAsset.IsEncrypted()) {
        CGameCtnReplayStaticSolidArchiveDecodeStats stats;
        const StaticSolidArchiveRollback checkpoint =
                MarkDecodedArchiveTail(archiveModels);
        decoded = CGameCtnReplayStaticSolidArchivePayloadReader::DecodeWithStreamFeedback(
                *packKey,
                payloadAsset,
                rawPayload,
                this,
                archiveModels,
                payload,
            &decodedPayload,
            &stats);
        if (decoded) {
            if (!CGameCtnReplayStaticSolidArchivePayloadReader::EnqueueExternalRefDependencies(
                        payloadAsset,
                        decodedPayload.Bytes(),
                        decodedPayload.ByteCount(),
                        this,
                        dependencyQueue)) {
                discardPayload();
                return 0;
            }
        }
        if (!decoded) {
            if (!RestoreDecodedArchiveTail(checkpoint, archiveModels)) {
                discardPayload();
                return 0;
            }
        }
    }
    if (decoded) {
        if (!AppendDecodedPayload(decodedPayload.Bytes(),
                                  decodedPayload.ByteCount(),
                                  &payloads.back())) {
            discardPayload();
            return 0;
        }
    } else {
        if (required &&
            !RequiredPayloadHasValidReferencePrefix(
                    *packKey, payloadAsset, rawPayload)) {
            discardPayload();
            return 0;
        }
        payloads.back().MarkDecodeUnavailable();
    }
    decodedPayload.Clear();
    return ArchiveGraph().QueueDecoratorTreeDependencies(
            this,
            dependencyQueue,
            descriptorDecoratorTreeStart);
}

int StaticSolidArchiveLoadSession::CachedUnavailablePayloadSatisfiesRequired(
        StaticSolidArchiveId payload) const {
    const StaticSolidArchivePayload *payloadAsset = PayloadFor(payload);
    const SNat128 *packKey = payloadPackSource.Key();
    if (payloadAsset == nullptr || packKey == nullptr) {
        return 0;
    }
    const StaticSolidArchiveRawBytes rawPayload =
            RawPayloadBytesForPayload(*payloadAsset);
    return rawPayload.IsAvailable() &&
           RequiredPayloadHasValidReferencePrefix(
                   *packKey, *payloadAsset, rawPayload);
}

int StaticSolidArchiveLoadSession::
DecodePackFilePayloadWithStreamFeedback(
        const CPlugFilePack &pack,
        const CPlugFileFidContainer_SFileDesc &file,
        u32 descriptorIndex,
        u32 loaderArgument,
        const char *plainPath,
        const char *selectedDescriptorPath,
        CGameCtnReplayStaticSolidDecodedPayload *decodedOut,
        CGameCtnReplayStaticSolidArchiveDecodeStats *statsOut) {
    if (decodedOut == nullptr) {
        return 0;
    }
    StaticSolidArchivePayload payloadAsset;
    if (!payloadAsset.BuildEncryptedPackFilePayload({
                file,
                pack.dataStart,
                descriptorIndex,
                loaderArgument,
                plainPath,
                selectedDescriptorPath})) {
        return 0;
    }
    if ((size_t)payloadAsset.PackPayloadOffset() > pack.bytes.Size() ||
        payloadAsset.RawByteCount() >
                pack.bytes.Size() - (size_t)payloadAsset.PackPayloadOffset()) {
        return 0;
    }

    const StaticSolidArchiveId payload =
            StaticSolidArchiveId::FromIndex(
                    static_cast<u32>(payloads.size()));
    if (!AddPayloadAsset(payloadAsset)) {
        return 0;
    }
    const int decoded =
            CGameCtnReplayStaticSolidArchivePayloadReader::DecodeWithStreamFeedback(
            pack.key,
            payloadAsset,
            StaticSolidArchiveRawBytes::FromBytes(
                    pack.bytes.Data() + payloadAsset.PackPayloadOffset(),
                    payloadAsset.RawByteCount()),
            this,
            nullptr,
            payload,
            decodedOut,
            statsOut);
    if (!decoded || !decodedOut->IsReady() ||
        !AppendDecodedPayload(decodedOut->Bytes(),
                              decodedOut->ByteCount(),
                              &payloads.back())) {
        payloads.pop_back();
        return 0;
    }
    return 1;
}

int StaticSolidArchiveLoadSession::DecodePlainFilePayload(
        const unsigned char *bytes,
        u32 byteCount,
        u32 descriptorClassId,
        const char *path,
        CGameCtnReplayStaticSolidArchiveDecodeStats *statsOut) {
    if ((byteCount != 0u && bytes == nullptr) || descriptorClassId == 0u ||
        path == nullptr || path[0] == '\0' || statsOut == nullptr) {
        return 0;
    }
    GbxBodyReferenceTable references;
    u32 rootClassId = 0u;
    if (!GbxBodyOffsetReader::TryParseWithReferences(
                bytes, byteCount, &rootClassId, &references) ||
        rootClassId != descriptorClassId || references.bodyOffset > byteCount) {
        return 0;
    }

    const unsigned char *decodedBytes = bytes;
    u32 decodedByteCount = byteCount;
    std::vector<unsigned char> decodedFile;
    if (bytes[7] == 'C') {
        if (byteCount - references.bodyOffset < 8u) {
            return 0;
        }
        const auto readU32 = [](const unsigned char *source) {
            return static_cast<u32>(source[0]) |
                    (static_cast<u32>(source[1]) << 8u) |
                    (static_cast<u32>(source[2]) << 16u) |
                    (static_cast<u32>(source[3]) << 24u);
        };
        const u32 bodyByteCount = readU32(bytes + references.bodyOffset);
        const u32 compressedByteCount =
                readU32(bytes + references.bodyOffset + 4u);
        const size_t compressedOffset = references.bodyOffset + 8u;
        if (bodyByteCount == 0u || compressedByteCount == 0u ||
            compressedOffset > byteCount ||
            compressedByteCount > byteCount - compressedOffset ||
            references.bodyOffset > UINT32_MAX - bodyByteCount) {
            return 0;
        }
        try {
            decodedFile.resize(references.bodyOffset + bodyByteCount);
        } catch (const std::bad_alloc &) {
            return 0;
        }
        std::memcpy(decodedFile.data(), bytes, references.bodyOffset);
        decodedFile[7] = 'U';
        size_t produced = bodyByteCount;
        if (lzo1x_decompress_safe(
                    bytes + compressedOffset,
                    compressedByteCount,
                    decodedFile.data() + references.bodyOffset,
                    &produced) != LZO_E_OK || produced != bodyByteCount) {
            return 0;
        }
        decodedBytes = decodedFile.data();
        decodedByteCount = static_cast<u32>(decodedFile.size());
    } else if (bytes[7] != 'U') {
        return 0;
    }

    StaticSolidArchivePayload payloadAsset{};
    payloadAsset.descriptorIndex = static_cast<u32>(payloads.size());
    payloadAsset.loaderArgument = payloadAsset.descriptorIndex + 1u;
    payloadAsset.descriptorClassId = descriptorClassId;
    payloadAsset.payloadUncompressedSize = decodedByteCount;
    payloadAsset.sourceByteCount = decodedByteCount;
    if (!payloadAsset.descriptorRef.SetSamePath(path)) {
        return 0;
    }
    const StaticSolidArchiveId payload = StaticSolidArchiveId::FromIndex(
            static_cast<u32>(payloads.size()));
    const StaticSolidArchiveRollback checkpoint = MarkDecodedArchiveTail();
    const int added = AddPayloadAsset(payloadAsset);
    const int parsed = added &&
            CGameCtnReplayStaticSolidArchivePayloadReader::ParseDecodedIntoStore(
                    payloadAsset, decodedBytes, decodedByteCount, this, nullptr, payload,
                    statsOut);
    const int appended = parsed &&
            AppendDecodedPayload(decodedBytes, decodedByteCount, &payloads.back());
    if (!appended) {
        if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
            std::fprintf(stderr,
                         "plain solid decode failed added=%d parsed=%d "
                         "appended=%d class=0x%08x bytes=%u path=%s\n",
                         added, parsed, appended, descriptorClassId,
                         decodedByteCount, path);
        }
        RestoreDecodedArchiveTail(checkpoint);
        if (!payloads.empty() && payloads.size() - 1u == payload.Index()) {
            payloads.pop_back();
        }
        return 0;
    }
    return 1;
}
