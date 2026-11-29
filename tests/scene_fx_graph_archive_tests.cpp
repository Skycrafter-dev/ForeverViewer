#include "format/effects/scene_fx_graph_archive_reader.h"

#include <cstdint>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

#include "format/archive/archive_class_ids.h"
#include "format/pack/installed/plug_file_pack.h"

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

void Reference(Bytes *bytes, const std::string &name,
               std::uint32_t nodeIndex) {
    Word(bytes, 1u);
    Text(bytes, name);
    Word(bytes, nodeIndex);
    Word(bytes, 1u);
    Word(bytes, 1u);
}

Bytes Graph(bool resourceEffect = false) {
    Bytes bytes{'G', 'B', 'X', 6, 0, 'B', 'U', 'U', 'R'};
    Word(&bytes, TMNF_CLASS_CSceneFxNod);
    Word(&bytes, 0u);
    Word(&bytes, 4u);
    Word(&bytes, 2u);
    Word(&bytes, 1u);
    Word(&bytes, 1u);
    Text(&bytes, "SceneFx");
    Word(&bytes, 0u);
    if (resourceEffect) {
        Word(&bytes, 4u);
        Word(&bytes, 17u);
        Word(&bytes, 1u);
        Word(&bytes, 1u);
    } else {
        Reference(&bytes, "Colors.SceneFx.Gbx", 1u);
    }
    Reference(&bytes, "Bloom.SceneFx.Gbx", 3u);

    Word(&bytes, 0x0a03a000u);
    Word(&bytes, 1u);
    Word(&bytes, 0x0a03a001u);
    Word(&bytes, 10u);
    Word(&bytes, 1u);
    Word(&bytes, 2u);
    Word(&bytes, 0x0a03a000u);
    Word(&bytes, 0x0a03a000u);
    Word(&bytes, 3u);
    Word(&bytes, 0x0a03a001u);
    Word(&bytes, 10u);
    Word(&bytes, 0u);
    Word(&bytes, 0u);
    Word(&bytes, 0xfacade01u);
    Word(&bytes, 0u);
    Word(&bytes, 0xfacade01u);
    return bytes;
}

void AddFile(CPlugFilePack *pack, std::uint32_t folderIndex,
             const std::string &name, const Bytes &bytes,
             std::uint32_t classId) {
    CPlugFileFidContainer_SFileDesc file;
    file.folderIndex = folderIndex;
    file.name = name;
    file.uncompressedSize = static_cast<std::uint32_t>(bytes.size());
    file.compressedSize = static_cast<std::uint32_t>(bytes.size());
    file.offsetRel = static_cast<std::uint32_t>(pack->bytes.Size());
    file.classId = classId;
    file.flags = CPlugFileFidContainer_SFileDesc::ForceNoCryptFlag;
    if (!bytes.empty()) {
        pack->bytes.Append(bytes.data(), bytes.size());
    }
    pack->files.push_back(file);
}

std::unique_ptr<CPlugFilePack> Pack(bool includeBloom = true,
                                    bool malformed = false,
                                    bool resourceEffect = false) {
    auto pack = std::make_unique<CPlugFilePack>();
    pack->folders.push_back({Null, "Effects\\"});
    pack->folders.push_back({0u, "Graphs\\"});
    pack->folders.push_back({0u, "SceneFx\\"});
    Bytes graph = Graph(resourceEffect);
    if (malformed) {
        graph.pop_back();
    }
    AddFile(pack.get(), 1u, "Active.SceneFx.Gbx", graph,
            TMNF_CLASS_CSceneFxNod);
    // Names deliberately disagree with these descriptor classes. The archive
    // reader must preserve descriptor metadata without filename inference.
    AddFile(pack.get(), 2u, "Colors.SceneFx.Gbx", {}, 0x0a03b000u);
    if (includeBloom) {
        AddFile(pack.get(), 2u, "Bloom.SceneFx.Gbx", {}, 0x0a034000u);
    }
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
    using forevervalidator::effects::DecodeSceneFxGraphArchive;
    using forevervalidator::effects::SceneFxGraphArchive;

    std::string error;
    SceneFxGraphArchive archive;
    auto pack = Pack();
    if (!DecodeSceneFxGraphArchive(
                *pack, "Effects\\Graphs\\Active.SceneFx.Gbx",
                &archive, &error)) {
        std::cerr << "installed SceneFx graph archive was rejected: "
                  << error << '\n';
        return 1;
    }
    bool okay = true;
    okay &= Check(
            archive.graphPlainPath ==
                            "Effects\\Graphs\\Active.SceneFx.Gbx" &&
                    archive.graphSelectedPath == archive.graphPlainPath &&
                    archive.graph.nodes.size() == 2u &&
                    archive.effectReferences.size() == 2u,
            "installed SceneFx graph archive identity differs");
    okay &= Check(
            archive.effectReferences[0].archiveNodeIndex == 1u &&
                    archive.effectReferences[0].declaredPath ==
                            "SceneFx\\Colors.SceneFx.Gbx" &&
                    archive.effectReferences[0].resolvedPlainPath ==
                            "Effects\\SceneFx\\Colors.SceneFx.Gbx" &&
                    archive.effectReferences[0].selectedPath ==
                            "Effects\\SceneFx\\Colors.SceneFx.Gbx" &&
                    archive.effectReferences[0].classId == 0x0a03b000u &&
                    archive.graph.nodes[0].effectClassId == 0x0a03b000u &&
                    archive.graph.nodes[1].effectClassId == 0x0a034000u,
            "relative SceneFx path or descriptor class metadata differs");

    SceneFxGraphArchive unchanged = archive;
    pack = Pack(false);
    SceneFxGraphArchive output = unchanged;
    okay &= Check(
            !DecodeSceneFxGraphArchive(
                    *pack, "Effects\\Graphs\\Active.SceneFx.Gbx",
                    &output, &error) &&
                    output.graphPlainPath == unchanged.graphPlainPath,
            "missing effect descriptor was accepted or changed output");

    pack = Pack(true, true);
    output = unchanged;
    okay &= Check(
            !DecodeSceneFxGraphArchive(
                    *pack, "Effects\\Graphs\\Active.SceneFx.Gbx",
                    &output, &error) &&
                    output.graph.nodes.size() == unchanged.graph.nodes.size(),
            "malformed graph was accepted or changed output");

    pack = Pack(true, false, true);
    output = unchanged;
    okay &= Check(
            !DecodeSceneFxGraphArchive(
                    *pack, "Effects\\Graphs\\Active.SceneFx.Gbx",
                    &output, &error),
            "resource reference was classified as an effect FID");
    okay &= Check(
            !DecodeSceneFxGraphArchive(
                    *Pack(), "Active.SceneFx.Gbx", &output, &error),
            "unresolvable graph logical path was accepted");

    return okay ? 0 : 1;
}
