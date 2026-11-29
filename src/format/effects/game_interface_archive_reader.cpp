#include "format/effects/game_interface_archive_reader.h"

#include <array>
#include <limits>
#include <new>
#include <utility>

#include "format/archive/archive_binary.h"
#include "format/archive/archive_class_ids.h"
#include "format/archive/tmnf_gbx_body_reader.h"
#include "format/pack/installed/plug_file_pack.h"
#include "format/static_solid/static_scene_archive_loader.h"
#include "format/static_solid/static_solid_archive_payload_stream.h"

namespace forevervalidator::effects {
namespace {

constexpr std::uint32_t SkipBlockMarker = 0x534b4950u;
constexpr std::uint32_t ApplicationInterfaceChunk = 0x030d3000u;

void SetError(std::string *error, const char *message) {
    if (error != nullptr) {
        *error = message;
    }
}

const GbxBodyExternalReference *FindExternalReference(
        const GbxBodyReferenceTable &references,
        std::uint32_t nodeIndex) {
    for (const GbxBodyExternalReference &reference :
         references.externalReferences) {
        if (reference.nodeIndex == nodeIndex) {
            return &reference;
        }
    }
    return nullptr;
}

bool SelectAndExtract(
        const CPlugFilePack &pack,
        const std::string &plainPath,
        std::string *selectedPath,
        ByteBuffer *bytes) {
    std::array<char, 2048> selected{};
    if (selectedPath == nullptr || bytes == nullptr || plainPath.empty() ||
        !pack.SelectedPathForPlainRef(
                plainPath.c_str(), selected.data(), selected.size()) ||
        !pack.ExtractPathWithStreamFeedbackStrict(selected.data(), bytes) ||
        bytes->Empty() ||
        bytes->Size() > std::numeric_limits<std::uint32_t>::max()) {
        return false;
    }
    try {
        *selectedPath = selected.data();
    } catch (const std::bad_alloc &) {
        return false;
    }
    return true;
}

bool DecodeApplicationInterfaceReference(
        const unsigned char *bytes,
        std::uint32_t byteCount,
        const GbxBodyReferenceTable &references,
        std::uint32_t *nodeIndex) {
    if (bytes == nullptr || nodeIndex == nullptr ||
        references.bodyOffset > byteCount) {
        return false;
    }
    std::uint32_t cursor = references.bodyOffset;
    for (std::uint32_t chunkCount = 0u; chunkCount < 64u; ++chunkCount) {
        if (byteCount - cursor < 4u) {
            return false;
        }
        const std::uint32_t chunk =
                TmnfFormat::ArchiveBinary::ReadU32LE(bytes + cursor);
        cursor += 4u;
        if (chunk == ApplicationInterfaceChunk) {
            if (byteCount - cursor < 4u) {
                return false;
            }
            *nodeIndex =
                    TmnfFormat::ArchiveBinary::ReadU32LE(bytes + cursor);
            return references.IsExternalNode(*nodeIndex) != 0;
        }
        if (byteCount - cursor < 8u ||
            TmnfFormat::ArchiveBinary::ReadU32LE(bytes + cursor) !=
                    SkipBlockMarker) {
            return false;
        }
        const std::uint32_t skip =
                TmnfFormat::ArchiveBinary::ReadU32LE(bytes + cursor + 4u);
        cursor += 8u;
        if (skip > byteCount - cursor) {
            return false;
        }
        cursor += skip;
    }
    return false;
}

bool DecodeInterfaceSceneFxReference(
        const CPlugFilePack &pack,
        const CPlugFileFidContainer_SFileDesc &descriptor,
        const char *plainPath,
        const char *selectedPath,
        const unsigned char *bytes,
        std::uint32_t byteCount,
        const GbxBodyReferenceTable &references,
        std::uint32_t *nodeIndex) {
    if (bytes == nullptr || nodeIndex == nullptr || plainPath == nullptr ||
        selectedPath == nullptr || references.bodyOffset > byteCount ||
        descriptor.classId != TMNF_CLASS_CGameInterface) {
        return false;
    }

    StaticSolidArchivePayload payload;
    StaticSolidArchiveLoadSession session;
    if (!payload.BuildEncryptedPackFilePayload({
                descriptor, pack.dataStart, 0u, 0u, plainPath, selectedPath}) ||
        !session.InstallPackSource(pack) ||
        !CGameCtnReplayStaticSolidArchivePayloadReader::
                ParseDecodedGameInterfaceSceneFxReference(
                        payload, bytes, byteCount, &session, nodeIndex)) {
        return false;
    }
    return references.IsExternalNode(*nodeIndex) != 0;
}

bool ResolveReference(
        const GbxBodyReferenceTable &references,
        std::uint32_t nodeIndex,
        std::string_view sourcePath,
        std::string *resolvedPath) {
    const GbxBodyExternalReference *reference =
            FindExternalReference(references, nodeIndex);
    return reference != nullptr && !reference->IsResource() &&
           references.ResolvePlainPathForReference(
                   sourcePath, *reference, resolvedPath);
}

} // namespace

bool DecodeGameInterfaceSceneFxSelection(
        const CPlugFilePack &pack,
        std::string_view applicationPlainPath,
        GameInterfaceSceneFxSelection *selection,
        std::string *error) {
    if (selection == nullptr || applicationPlainPath.empty() ||
        applicationPlainPath.find('\0') != std::string_view::npos) {
        SetError(error, "invalid game-interface selection input");
        return false;
    }

    GameInterfaceSceneFxSelection decoded;
    try {
        decoded.applicationPlainPath.assign(
                applicationPlainPath.data(), applicationPlainPath.size());
    } catch (const std::bad_alloc &) {
        SetError(error, "game-interface selection allocation failed");
        return false;
    }

    ByteBuffer applicationBytes;
    if (!SelectAndExtract(pack, decoded.applicationPlainPath,
                          &decoded.applicationSelectedPath,
                          &applicationBytes)) {
        SetError(error, "startup application asset could not be extracted");
        return false;
    }
    std::uint32_t applicationClass = 0u;
    GbxBodyReferenceTable applicationReferences;
    if (!GbxBodyOffsetReader::TryParseWithReferences(
                applicationBytes.Data(),
                static_cast<std::uint32_t>(applicationBytes.Size()),
                &applicationClass, &applicationReferences) ||
        applicationClass != TMNF_CLASS_CTrackMania) {
        SetError(error, "startup application archive is malformed");
        return false;
    }
    if (!DecodeApplicationInterfaceReference(
                applicationBytes.Data(),
                static_cast<std::uint32_t>(applicationBytes.Size()),
                applicationReferences,
                &decoded.interfaceReferenceNodeIndex)) {
        SetError(error, "startup application interface field is malformed");
        return false;
    }
    if (!ResolveReference(applicationReferences,
                          decoded.interfaceReferenceNodeIndex,
                          decoded.applicationPlainPath,
                          &decoded.interfacePlainPath)) {
        SetError(error, "startup application interface path is unresolved");
        return false;
    }

    ByteBuffer interfaceBytes;
    if (!SelectAndExtract(pack, decoded.interfacePlainPath,
                          &decoded.interfaceSelectedPath,
                          &interfaceBytes)) {
        SetError(error, "game interface asset could not be extracted");
        return false;
    }
    const CPlugFileFidContainer_SFileDesc *interfaceDescriptor =
            pack.FindFileDescByPath(decoded.interfaceSelectedPath.c_str());
    std::uint32_t interfaceClass = 0u;
    GbxBodyReferenceTable interfaceReferences;
    if (interfaceDescriptor == nullptr ||
        interfaceDescriptor->classId != TMNF_CLASS_CGameInterface ||
        !GbxBodyOffsetReader::TryParseWithReferences(
                interfaceBytes.Data(),
                static_cast<std::uint32_t>(interfaceBytes.Size()),
                &interfaceClass, &interfaceReferences) ||
        interfaceClass != TMNF_CLASS_CGameInterface ||
        !DecodeInterfaceSceneFxReference(
                pack,
                *interfaceDescriptor,
                decoded.interfacePlainPath.c_str(),
                decoded.interfaceSelectedPath.c_str(),
                interfaceBytes.Data(),
                static_cast<std::uint32_t>(interfaceBytes.Size()),
                interfaceReferences,
                &decoded.graphReferenceNodeIndex) ||
        !ResolveReference(interfaceReferences,
                          decoded.graphReferenceNodeIndex,
                          decoded.interfacePlainPath,
                          &decoded.graphPlainPath)) {
        SetError(error, "game interface Scene-FX field is malformed");
        return false;
    }

    std::array<char, 2048> graphSelected{};
    if (!pack.SelectedPathForPlainRef(
                decoded.graphPlainPath.c_str(), graphSelected.data(),
                graphSelected.size())) {
        SetError(error, "selected Scene-FX graph is absent from the pack");
        return false;
    }
    const CPlugFileFidContainer_SFileDesc *graphDescriptor =
            pack.FindFileDescByPath(graphSelected.data());
    if (graphDescriptor == nullptr ||
        graphDescriptor->classId != TMNF_CLASS_CSceneFxNod) {
        SetError(error, "selected Scene-FX graph class is invalid");
        return false;
    }
    try {
        decoded.graphSelectedPath = graphSelected.data();
    } catch (const std::bad_alloc &) {
        SetError(error, "game-interface selection allocation failed");
        return false;
    }

    *selection = std::move(decoded);
    if (error != nullptr) {
        error->clear();
    }
    return true;
}

bool DecodeInstalledSceneFxGraphFromGameInterface(
        const CPlugFilePack &pack,
        std::string_view applicationPlainPath,
        GameInterfaceSceneFxArchive *archive,
        std::string *error) {
    if (archive == nullptr) {
        SetError(error, "invalid installed Scene-FX archive output");
        return false;
    }
    GameInterfaceSceneFxArchive decoded;
    if (!DecodeGameInterfaceSceneFxSelection(
                pack, applicationPlainPath, &decoded.selection, error) ||
        !DecodeSceneFxGraphArchive(
                pack, decoded.selection.graphPlainPath,
                &decoded.archive, error) ||
        decoded.archive.graphSelectedPath !=
                decoded.selection.graphSelectedPath) {
        if (error != nullptr && error->empty()) {
            *error = "selected Scene-FX graph identity changed during decode";
        }
        return false;
    }
    *archive = std::move(decoded);
    if (error != nullptr) {
        error->clear();
    }
    return true;
}

} // namespace forevervalidator::effects
