#include "format/effects/game_interface_archive_reader.h"

#include <cstdint>
#include <iostream>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "format/archive/archive_class_ids.h"
#include "format/pack/installed/plug_file_pack.h"
#include "format/static_solid/static_solid_archive_class_info.h"

namespace {

using Bytes = std::vector<std::uint8_t>;
constexpr std::uint32_t Null = 0xffffffffu;

void Word(Bytes *bytes, std::uint32_t value) {
    for (unsigned shift = 0u; shift < 32u; shift += 8u) {
        bytes->push_back(static_cast<std::uint8_t>(value >> shift));
    }
}

void Text(Bytes *bytes, const std::string &value) {
    Word(bytes, static_cast<std::uint32_t>(value.size()));
    bytes->insert(bytes->end(), value.begin(), value.end());
}

Bytes Gbx(
        std::uint32_t classId,
        std::uint32_t nodeCount,
        std::uint32_t ancestorLevel,
        const std::vector<std::pair<std::uint32_t, std::string>> &references,
        const Bytes &body) {
    Bytes bytes{'G', 'B', 'X', 6, 0, 'B', 'U', 'U', 'R'};
    Word(&bytes, classId);
    Word(&bytes, 0u);
    Word(&bytes, nodeCount);
    Word(&bytes, static_cast<std::uint32_t>(references.size()));
    if (!references.empty()) {
        Word(&bytes, ancestorLevel);
        const std::string &declaredPath = references.front().second;
        std::vector<std::string> folders;
        std::size_t start = 0u;
        for (;;) {
            const std::size_t separator = declaredPath.find('\\', start);
            if (separator == std::string::npos) {
                break;
            }
            folders.push_back(
                    declaredPath.substr(start, separator - start));
            start = separator + 1u;
        }
        Word(&bytes, folders.empty() ? 0u : 1u);
        for (std::size_t index = 0u; index < folders.size(); ++index) {
            Text(&bytes, folders[index]);
            Word(&bytes, index + 1u == folders.size() ? 0u : 1u);
        }
        for (const auto &[nodeIndex, path] : references) {
            Word(&bytes, 1u);
            Text(&bytes, path.substr(path.find_last_of('\\') + 1u));
            Word(&bytes, nodeIndex);
            Word(&bytes, 1u);
            Word(&bytes, static_cast<std::uint32_t>(folders.size()));
        }
    }
    bytes.insert(bytes.end(), body.begin(), body.end());
    return bytes;
}

Bytes Application(std::uint32_t interfaceNode = 1u,
                  bool typedField = true) {
    Bytes body;
    Word(&body, 0x03005009u);
    Word(&body, 0x534b4950u);
    Word(&body, 4u);
    Word(&body, 0x12345678u);
    Word(&body, typedField ? 0x030d3000u : 0x030d3007u);
    Word(&body, interfaceNode);
    Word(&body, 0xfacade01u);
    return Gbx(
            TMNF_CLASS_CTrackMania, 2u, 0u,
            {{1u, "Interface\\TrackManiaInterface\\InterfaceUnited.TMInterface.Gbx"}},
            body);
}

Bytes Interface(std::uint32_t graphNode = 77u,
                std::uint32_t fieldChunk = 0x0302d02du) {
    Bytes body;
    Word(&body, fieldChunk);
    Word(&body, graphNode);
    Word(&body, 0xfacade01u);
    return Gbx(
            TMNF_CLASS_CGameInterface, 78u, 2u,
            {{77u, "Effects\\SceneFxNod\\Active.SceneFxNod.Gbx"}},
            body);
}

Bytes InterfaceWithInvalidPrefixAndValidSuffix() {
    Bytes body;
    Word(&body, 0x0badc0deu);
    Word(&body, 0x12345678u);
    Word(&body, 0x0302d02du);
    Word(&body, 77u);
    Word(&body, 0xfacade01u);
    return Gbx(
            TMNF_CLASS_CGameInterface, 78u, 2u,
            {{77u, "Effects\\SceneFxNod\\Active.SceneFxNod.Gbx"}},
            body);
}

Bytes InterfaceWithNestedSceneFxFieldOnly() {
    Bytes body;
    Word(&body, 0x0302d02au);
    Word(&body, 1u);
    Word(&body, TMNF_CLASS_CGameInterface);
    Word(&body, 0x0302d02du);
    Word(&body, 77u);
    Word(&body, 0xfacade01u);
    Text(&body, "");
    Text(&body, "");
    Word(&body, 0xfacade01u);
    return Gbx(
            TMNF_CLASS_CGameInterface, 78u, 2u,
            {{77u, "Effects\\SceneFxNod\\Active.SceneFxNod.Gbx"}},
            body);
}

void GraphReference(Bytes *bytes, const std::string &name,
                    std::uint32_t nodeIndex) {
    Word(bytes, 1u);
    Text(bytes, name);
    Word(bytes, nodeIndex);
    Word(bytes, 1u);
    Word(bytes, 1u);
}

Bytes Graph() {
    Bytes bytes{'G', 'B', 'X', 6, 0, 'B', 'U', 'U', 'R'};
    Word(&bytes, TMNF_CLASS_CSceneFxNod);
    Word(&bytes, 0u);
    Word(&bytes, 4u);
    Word(&bytes, 2u);
    Word(&bytes, 1u);
    Word(&bytes, 1u);
    Text(&bytes, "SceneFx");
    Word(&bytes, 0u);
    GraphReference(&bytes, "Colors.SceneFx.Gbx", 1u);
    GraphReference(&bytes, "Bloom.SceneFx.Gbx", 3u);
    for (std::uint32_t word : {
                 0x0a03a000u, 1u, 0x0a03a001u, 10u, 1u, 2u,
                 0x0a03a000u, 0x0a03a000u, 3u, 0x0a03a001u,
                 10u, 0u, 0u, 0xfacade01u, 0u, 0xfacade01u}) {
        Word(&bytes, word);
    }
    return bytes;
}

void Add(CPlugFilePack *pack, const std::string &path, const Bytes &bytes,
         std::uint32_t classId) {
    CPlugFileFidContainer_SFileDesc file;
    file.folderIndex = Null;
    file.name = path;
    file.uncompressedSize = static_cast<std::uint32_t>(bytes.size());
    file.compressedSize = static_cast<std::uint32_t>(bytes.size());
    file.offsetRel = static_cast<std::uint32_t>(pack->bytes.Size());
    file.classId = classId;
    file.flags = CPlugFileFidContainer_SFileDesc::ForceNoCryptFlag;
    if (!bytes.empty()) {
        pack->bytes.Append(bytes.data(), bytes.size());
    }
    pack->files.push_back(std::move(file));
}

std::unique_ptr<CPlugFilePack> Pack(
        const Bytes &application = Application(),
        const Bytes &interface = Interface(),
        std::uint32_t graphClass = TMNF_CLASS_CSceneFxNod) {
    auto pack = std::make_unique<CPlugFilePack>();
    Add(pack.get(), "TrackManiaUnited.TrackMania.Gbx", application,
        TMNF_CLASS_CTrackMania);
    Add(pack.get(),
        "Interface\\TrackManiaInterface\\InterfaceUnited.TMInterface.Gbx",
        interface, TMNF_CLASS_CGameInterface);
    Add(pack.get(), "Effects\\SceneFxNod\\Active.SceneFxNod.Gbx",
        Graph(), graphClass);
    Add(pack.get(), "Effects\\SceneFx\\Colors.SceneFx.Gbx", {},
        0x0a03b000u);
    Add(pack.get(), "Effects\\SceneFx\\Bloom.SceneFx.Gbx", {},
        0x0a034000u);
    return pack;
}

bool Check(bool condition, const char *message) {
    if (!condition) {
        std::cerr << message << '\n';
    }
    return condition;
}

} // namespace

int main() {
    using forevervalidator::effects::DecodeGameInterfaceSceneFxSelection;
    using forevervalidator::effects::DecodeInstalledSceneFxGraphFromGameInterface;
    using forevervalidator::effects::GameInterfaceSceneFxArchive;
    using forevervalidator::effects::GameInterfaceSceneFxSelection;

    bool okay = true;
    okay &= Check(
            CGameCtnReplayStaticSolidArchiveClassInfo::FeedbackClassId(
                    TMNF_CLASS_CGameInterface) == TMNF_CLASS_CMwNod &&
                    CGameCtnReplayStaticSolidArchiveClassInfo::ChunkInfo(
                            TMNF_CLASS_CGameInterface, 0x0302d02du) == 3u &&
                    CGameCtnReplayStaticSolidArchiveClassInfo::ChunkInfo(
                            TMNF_CLASS_CGameInterface, 0x0302d024u) == 1u &&
                    CGameCtnReplayStaticSolidArchiveClassInfo::ChunkInfo(
                            TMNF_CLASS_CGameSkin, 0x03031004u) == 3u,
            "native interface or GameSkin archive metadata differs");

    std::string error;
    GameInterfaceSceneFxArchive archive;
    auto pack = Pack();
    const bool decodedArchive =
            DecodeInstalledSceneFxGraphFromGameInterface(
                    *pack, "TrackManiaUnited.TrackMania.Gbx",
                    &archive, &error);
    if (!decodedArchive) {
        std::cerr << "typed selection error: " << error << '\n';
    }
    okay &= Check(
            decodedArchive &&
                    archive.selection.interfaceReferenceNodeIndex == 1u &&
                    archive.selection.graphReferenceNodeIndex == 77u &&
                    archive.selection.interfacePlainPath ==
                            "Interface\\TrackManiaInterface\\InterfaceUnited.TMInterface.Gbx" &&
                    archive.selection.graphPlainPath ==
                            "Effects\\SceneFxNod\\Active.SceneFxNod.Gbx" &&
                    archive.archive.graph.nodes.size() == 2u,
            "typed application/interface Scene-FX selection was not decoded");

    GameInterfaceSceneFxSelection unchanged = archive.selection;
    GameInterfaceSceneFxSelection output = unchanged;
    pack = Pack(Application(1u, false));
    okay &= Check(
            !DecodeGameInterfaceSceneFxSelection(
                    *pack, "TrackManiaUnited.TrackMania.Gbx",
                    &output, &error) &&
                    output.graphPlainPath == unchanged.graphPlainPath,
            "unbound application reference was selected or changed output");

    pack = Pack(Application(), Interface(77u, 0x0302d02bu));
    output = unchanged;
    okay &= Check(
            !DecodeGameInterfaceSceneFxSelection(
                    *pack, "TrackManiaUnited.TrackMania.Gbx",
                    &output, &error) &&
                    output.graphReferenceNodeIndex ==
                            unchanged.graphReferenceNodeIndex,
            "unbound interface reference was selected or changed output");

    pack = Pack(Application(), InterfaceWithInvalidPrefixAndValidSuffix());
    output = unchanged;
    okay &= Check(
            !DecodeGameInterfaceSceneFxSelection(
                    *pack, "TrackManiaUnited.TrackMania.Gbx",
                    &output, &error) &&
                    output.graphReferenceNodeIndex ==
                            unchanged.graphReferenceNodeIndex,
            "valid-looking interface suffix bypassed structural parsing");

    pack = Pack(Application(), InterfaceWithNestedSceneFxFieldOnly());
    output = unchanged;
    okay &= Check(
            !DecodeGameInterfaceSceneFxSelection(
                    *pack, "TrackManiaUnited.TrackMania.Gbx",
                    &output, &error) &&
                    output.graphReferenceNodeIndex ==
                            unchanged.graphReferenceNodeIndex,
            "nested Scene-FX field was selected as the root interface field");

    Bytes truncated = Interface();
    truncated.pop_back();
    pack = Pack(Application(), truncated);
    output = unchanged;
    okay &= Check(
            !DecodeGameInterfaceSceneFxSelection(
                    *pack, "TrackManiaUnited.TrackMania.Gbx",
                    &output, &error) &&
                    output.graphReferenceNodeIndex ==
                            unchanged.graphReferenceNodeIndex,
            "truncated interface archive was accepted");

    pack = Pack(Application(), Interface(), TMNF_CLASS_CGameSkin);
    output = unchanged;
    okay &= Check(
            !DecodeGameInterfaceSceneFxSelection(
                    *pack, "TrackManiaUnited.TrackMania.Gbx",
                    &output, &error) &&
                    output.graphSelectedPath == unchanged.graphSelectedPath,
            "wrong graph descriptor class was accepted or changed output");

    return okay ? 0 : 1;
}
