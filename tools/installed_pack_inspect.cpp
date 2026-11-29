#include <filesystem>
#include <fstream>
#include <iostream>
#include <iomanip>
#include <string>
#include <vector>

#include "format/pack/installed/installed_pack_key_catalog.h"
#include "format/pack/installed/plug_file_pack.h"
#include "format/pack/installed/scene_descriptor_folder_paths.h"
#include "format/archive/tmnf_gbx_body_reader.h"
#include "format/archive/archive_class_ids.h"
#include "format/materials/material_render_archive_decoder.h"
#include "format/static_solid/static_scene_archive_loader.h"

namespace {

bool ReadFile(const std::filesystem::path &path,
              std::vector<unsigned char> *bytes) {
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    if (!input) return false;
    const std::streamsize size = input.tellg();
    if (size < 0) return false;
    bytes->resize(static_cast<std::size_t>(size));
    input.seekg(0);
    return size == 0 || input.read(
            reinterpret_cast<char *>(bytes->data()), size).good();
}

}  // namespace

int main(int argc, char **argv) {
    if (argc < 3 || argc > 5) {
        std::cerr << "usage: installed_pack_inspect PACKS PACK [FILTER]\n"
                     "       installed_pack_inspect PACKS PACK material-devices\n"
                     "       installed_pack_inspect PACKS PACK bitmap:PATH\n"
                     "       installed_pack_inspect PACKS PACK shader-batch:REQUESTS\n"
                     "       installed_pack_inspect PACKS PACK PATH OUTPUT\n";
        return 2;
    }
    const std::filesystem::path packs = argv[1];
    const std::string packName = argv[2];
    const std::string filter = argc == 4 ? argv[3] : std::string{};
    std::vector<unsigned char> packList;
    std::vector<unsigned char> packBytes;
    if (!ReadFile(packs / "packlist.dat", &packList) ||
        !ReadFile(packs / (packName + ".pak"), &packBytes)) {
        std::cerr << "failed to read installed pack\n";
        return 1;
    }
    InstalledPackKeyCatalog keys;
    CPlugFilePack pack;
    if (!keys.LoadFromMemory(
                packList.data(), packList.size(), "TmForever") ||
        !pack.OpenFromMemory(
                packBytes.data(), packBytes.size(), keys, packName.c_str())) {
        std::cerr << "failed to decode installed pack\n";
        return 1;
    }
    if (argc == 5) {
        ByteBuffer extracted;
        char selectedPath[2048]{};
        const bool selected = pack.SelectedPathForPlainRef(
                argv[3], selectedPath, sizeof(selectedPath));
        if (!pack.ExtractPath(argv[3], &extracted) &&
            !pack.ExtractPathWithStreamFeedbackStrict(argv[3], &extracted) &&
            (!selected || (!pack.ExtractPath(selectedPath, &extracted) &&
                           !pack.ExtractPathWithStreamFeedbackStrict(
                                   selectedPath, &extracted))) &&
            !pack.ExtractReferenceTablePrefix(argv[3], &extracted)) {
            std::cerr << "failed to extract pack path\n";
            return 1;
        }
        std::ofstream output(argv[4], std::ios::binary);
        if (!output || (extracted.Size() != 0u &&
            !output.write(reinterpret_cast<const char *>(extracted.Data()),
                          extracted.Size()))) {
            std::cerr << "failed to write extracted path\n";
            return 1;
        }
        return 0;
    }
    if (filter.rfind("refs:", 0u) == 0u) {
        const std::string requestedPath = filter.substr(5u);
        ByteBuffer extracted;
        char selectedPath[2048]{};
        const bool selected = pack.SelectedPathForPlainRef(
                requestedPath.c_str(), selectedPath, sizeof(selectedPath));
        if ((!selected || !pack.ExtractPath(selectedPath, &extracted)) &&
            !pack.ExtractPath(requestedPath.c_str(), &extracted) &&
            !pack.ExtractReferenceTablePrefix(
                    requestedPath.c_str(), &extracted)) {
            std::cerr << "failed to extract pack path\n";
            return 1;
        }
        u32 classId = 0u;
        GbxBodyReferenceTable references;
        if (!GbxBodyOffsetReader::TryParseWithReferences(
                    extracted.Data(), extracted.Size(), &classId,
                    &references)) {
            std::cerr << "failed to decode GBX references\n";
            return 1;
        }
        for (const GbxBodyExternalReference &reference :
             references.externalReferences) {
            std::string path;
            if (references.ResolvePlainPathForReference(
                        requestedPath, reference, &path) ||
                references.PlainPathForReference(reference, &path)) {
                std::cout << path << '\n';
            }
        }
        return 0;
    }
    if (filter.rfind("hash:", 0u) == 0u) {
        char hashedPath[2048]{};
        if (!SceneDescriptorFolderPaths::HashPackSelectedPath(
                    filter.c_str() + 5u, hashedPath, sizeof(hashedPath))) {
            std::cerr << "failed to hash pack path\n";
            return 1;
        }
        std::cout << hashedPath << '\n';
        return 0;
    }
    if (filter.rfind("info:", 0u) == 0u) {
        const std::string requestedPath = filter.substr(5u);
        char selectedPath[2048]{};
        if (!pack.SelectedPathForPlainRef(requestedPath.c_str(), selectedPath,
                                          sizeof(selectedPath))) {
            if (pack.FindFileDescByPath(requestedPath.c_str()) == nullptr ||
                requestedPath.size() >= sizeof(selectedPath)) {
                std::cerr << "pack path could not be resolved\n";
                return 1;
            }
            std::copy(requestedPath.begin(), requestedPath.end(), selectedPath);
            selectedPath[requestedPath.size()] = '\0';
        }
        const CPlugFileFidContainer_SFileDesc *file =
                pack.FindFileDescByPath(selectedPath);
        if (file == nullptr) {
            std::cerr << "pack file descriptor was not found\n";
            return 1;
        }
        std::cout << selectedPath << "\tclass=0x" << std::hex
                  << std::setw(8) << std::setfill('0') << file->classId
                  << std::dec << "\tpacked=" << file->compressedSize
                  << "\tunpacked=" << file->uncompressedSize << '\n';
        return 0;
    }
    if (filter.rfind("bitmap:", 0u) == 0u) {
        const auto path = filter.substr(7u);
        ByteBuffer bytes;
        char selected[2048]{};
        if ((!pack.SelectedPathForPlainRef(path.c_str(), selected, sizeof(selected)) ||
             !pack.ExtractPathWithStreamFeedbackStrict(selected, &bytes)) &&
            !pack.ExtractPathWithStreamFeedbackStrict(path.c_str(), &bytes)) return 1;
        const auto bitmap = DecodeBitmapRenderArchive(bytes.Data(), bytes.Size(), path.c_str());
        if (!bitmap) return 1;
        std::cout << "image=" << bitmap->imagePlainPath << " flags=" << std::hex
                  << bitmap->archivedFlags4c << ',' << bitmap->archivedFlags50 << ','
                  << bitmap->archivedFlags54.value_or(0u) << std::dec
                  << " bias=" << bitmap->archivedBitmapMipMapLodBias << '\n';
        return 0;
    }
    if (filter == "material-devices") {
        for (const auto &file : pack.files) {
            if (file.classId != TMNF_CLASS_CPlugMaterial) continue;
            char path[2048]{};
            if (!pack.FileDescPlainPath(&file, path, sizeof(path))) continue;
            const auto decoded = DecodeMaterialRenderArchive(pack, path);
            if (!decoded) {
                std::cout << "missing " << path << '\n';
                continue;
            }
            std::cout << "material " << path << " selected=" << std::hex
                      << decoded->ShaderRenderDeviceWord() << std::dec
                      << " shader=" << decoded->ShaderPlainPath() << '\n';
            for (const auto &bitmap : decoded->Bitmaps()) {
                std::cout << "bitmap " << bitmap.samplerName << " image=" << bitmap.imagePlainPath
                          << " sampler=" << std::hex << bitmap.archivedSamplerFlags
                          << " flags=" << bitmap.archivedFlags4c << ',' << bitmap.archivedFlags50
                          << ',' << bitmap.archivedFlags54.value_or(0u) << std::dec
                          << " bias=" << bitmap.archivedMipMapLodBias << ','
                          << bitmap.archivedBitmapMipMapLodBias << '\n';
            }
        }
        return 0;
    }
    if (filter.rfind("shader:", 0u) == 0u || filter.rfind("shader-batch:", 0u) == 0u) {
        std::vector<std::string> requestedPaths;
        if (filter.rfind("shader-batch:", 0u) == 0u) {
            std::ifstream requests(filter.substr(13u));
            if (!requests) return 2;
            std::string path;
            while (std::getline(requests, path)) {
                if (path == "@all") {
                    for (const auto &file : pack.files) {
                        if (file.classId != TMNF_CLASS_CPlugShaderApply &&
                            file.classId != TMNF_CLASS_CPlugShaderGeneric &&
                            file.classId != TMNF_CLASS_CPlugShaderSprite)
                            continue;
                        char selected[2048]{};
                        if (pack.FileDescPlainPath(&file, selected,
                                                   sizeof(selected)))
                            requestedPaths.emplace_back(selected);
                    }
                } else if (!path.empty())
                    requestedPaths.push_back(path);
            }
        } else {
            requestedPaths.push_back(filter.substr(7u));
        }
        for (const std::string &requestedPath : requestedPaths) {
            const auto decoded =
                DecodeShaderRenderArchive(pack, requestedPath.c_str());
            if (!decoded.has_value()) {
                if (requestedPaths.size() == 1u) {
                    std::cerr << "shader archive could not be decoded\n";
                    return 1;
                }
                std::cout << "missing " << requestedPath << '\n';
                continue;
            }
            if (requestedPaths.size() > 1u)
                std::cout << "shader " << requestedPath << '\n';
            std::cout << "flags=0x" << std::hex << decoded->ShaderFlags()
                      << " visible=0x" << decoded->ShaderVisibleId()
                      << " apply=0x" << decoded->ShaderApplyField() << ",0x"
                      << decoded->ShaderApplyField2() << std::dec << '\n';
            std::cout << std::setprecision(9);
            for (const auto &bitmap : decoded->Bitmaps()) {
                std::cout << "bitmap " << bitmap.samplerName
                          << " plain=" << bitmap.plainPath
                          << " selected=" << bitmap.selectedPath
                          << " sampler=0x" << std::hex
                          << bitmap.archivedSamplerFlags << std::dec
                          << " lod=" << bitmap.archivedMipMapLodBias << " tc=";
                if (bitmap.textureCoordinateIndex.has_value())
                    std::cout << *bitmap.textureCoordinateIndex;
                else
                    std::cout << '-';
                if (bitmap.generatedUv)
                    std::cout << " gen=0x" << std::hex << *bitmap.generatedUv
                              << std::dec;
                std::cout << " op=0x" << std::hex
                          << bitmap.archivedTextureOperation << std::dec;
                std::cout << " bitmapUv=";
                for (const float value : bitmap.archivedUvTransform)
                    std::cout << value << ',';
                if (bitmap.textureCoordinateTransform) {
                    std::cout << " transform=";
                    for (const float value : *bitmap.textureCoordinateTransform)
                        std::cout << value << ',';
                }
                if (bitmap.textureCoordinateMatrix) {
                    std::cout << " matrix=";
                    for (const float value : *bitmap.textureCoordinateMatrix)
                        std::cout << value << ',';
                }
                std::cout << '\n';
            }
            std::size_t passIndex = 0u;
            for (const auto &pass : decoded->ShaderPasses()) {
                std::cout << "pass " << passIndex++ << " state=0x" << std::hex
                          << pass.renderState << std::dec << '\n';
                for (const auto &parameter : pass.parameterIds)
                    std::cout << "  parameter " << parameter << '\n';
                const auto dumpProgram = [](const char *label,
                                            const auto &program) {
                    std::cout << label << " path=" << program.plainPath
                              << " selected=" << program.selectedPath
                              << " class=0x" << std::hex << program.classId
                              << std::dec << '\n';
                    for (const auto &load : program.loads) {
                        std::cout << "  load " << load.name;
                        for (const auto word : load.descriptorWords)
                            std::cout << " 0x" << std::hex << word << std::dec;
                        std::cout << '\n';
                    }
                    for (const auto &sampler : program.skippedSamplers)
                        std::cout << "  skip " << sampler << '\n';
                    for (const auto &value : program.values) {
                        std::cout << "  value";
                        for (const float component : value)
                            std::cout << ' ' << component;
                        std::cout << '\n';
                    }
                    if (!program.source.empty()) {
                        std::cout << "--- " << label << " source ---\n"
                                  << program.source << "\n--- end source ---\n";
                    }
                };
                dumpProgram("vertex", pass.vertexProgram);
                dumpProgram("pixel", pass.pixelProgram);
            }
        }
        return 0;
    }
    if (filter.rfind("hms:", 0u) == 0u) {
        const std::string requestedPath = filter.substr(4u);
        char selectedPath[2048]{};
        if (!pack.SelectedPathForPlainRef(requestedPath.c_str(), selectedPath,
                                          sizeof(selectedPath))) {
            if (pack.FindFileDescByPath(requestedPath.c_str()) == nullptr ||
                requestedPath.size() >= sizeof(selectedPath)) {
                std::cerr << "hms path could not be resolved\n";
                return 1;
            }
            std::copy(requestedPath.begin(), requestedPath.end(), selectedPath);
            selectedPath[requestedPath.size()] = '\0';
        }
        const CPlugFileFidContainer_SFileDesc *file =
                pack.FindFileDescByPath(selectedPath);
        if (file == nullptr) {
            std::cerr << "hms file was not found in pack\n";
            return 1;
        }
        StaticSolidArchiveLoadSession session;
        CGameCtnReplayStaticSolidDecodedPayload decoded;
        CGameCtnReplayStaticSolidArchiveDecodeStats stats;
        const u32 descriptorIndex = static_cast<u32>(file - pack.files.data());
        if (!session.DecodePackFilePayloadWithStreamFeedback(
                    pack, *file, descriptorIndex, 0u, requestedPath.c_str(),
                    selectedPath, &decoded, &stats)) {
            std::cerr << "hms file could not be decoded\n";
            return 1;
        }
        std::cout << selectedPath << "\tnodes=" << stats.archiveNodeCount
                  << "\ttrees=" << stats.archiveTreeCount << '\n';
        const auto &treeGraph = session.ArchiveGraph().TreeGraph();
        treeGraph.ForEachSolidRootLink([&](
                const CGameCtnReplayStaticSolidArchiveSolidTreeLink &link) {
            std::cout << "root\tsolid=" << link.Solid().ArchiveIndex()
                      << "\ttree=" << link.Tree().ArchiveIndex()
                      << "\tchunk=0x" << std::hex << link.ChunkId()
                      << std::dec
                      << "\tlightmapBlocks=" << link.LightMapBlockCount()
                      << '\n';
            return 1;
        });
        treeGraph.ForEachTreeState([&](
                const CGameCtnReplayStaticSolidArchiveTreeStateDefinition &definition) {
            CPlugTree probe;
            definition.ApplyTreeState(&probe);
            const CPlugTree::SFlags &state = probe.State();
            std::cout << "tree-state\ttree="
                      << definition.Tree().ArchiveIndex()
                      << "\tchunk=0x" << std::hex << definition.ChunkId()
                      << std::dec
                      << "\tvisible=" << state.visible
                      << "\tcasts=" << state.castsShadows
                      << "\trooted=" << state.rooted
                      << "\tusesLocation=" << state.usesLocation
                      << "\tgroupBoundary=" << state.groupingBoundary
                      << "\tshaderMatch=" << state.requiresMatchingShaderState
                      << "\tmaterialMatch=" << state.requiresMatchingMaterialState
                      << "\tmodel=" << state.modelInstance
                      << "\tcollision=" << state.collisionEnabled
                      << "\tpickable=" << state.pickableVisual
                      << '\n';
            return 1;
        });
        treeGraph.ForEachTreeSourceLink([&](
                const CGameCtnReplayStaticSolidArchiveTreeSourceLink &link) {
            u32 visualClass = 0u;
            u32 shaderClass = 0u;
            u32 materialClass = 0u;
            session.ArchiveGraph().FindNodeClassId(
                    link.Visual(), &visualClass);
            session.ArchiveGraph().FindNodeClassId(
                    link.Shader(), &shaderClass);
            session.ArchiveGraph().FindNodeClassId(
                    link.Material(), &materialClass);
            std::cout << "tree-source\ttree=" << link.Tree().ArchiveIndex()
                      << "\tvisual=" << link.Visual().ArchiveIndex()
                      << "/0x" << std::hex << visualClass
                      << "\tshader=" << link.Shader().ArchiveIndex()
                      << "/0x" << shaderClass
                      << "\tmaterial=" << link.Material().ArchiveIndex()
                      << "/0x" << materialClass
                      << "\tchunk=0x" << link.ChunkId() << std::dec;
            const auto *shader = session.ArchiveGraph().SurfaceGraph()
                    .FindShaderDefinition(link.Shader());
            if (shader != nullptr) {
                std::cout << "\tflags=0x" << std::hex
                          << shader->Render().ShaderFlags()
                          << "\tvisible=0x"
                          << shader->Render().ShaderVisibleId()
                          << std::dec
                          << "\tbitmaps="
                          << shader->Render().Bitmaps().size();
            }
            std::cout << '\n';
            return 1;
        });
        return 0;
    }
    if (filter == "control-styles") {
        for (const CPlugFileFidContainer_SFileDesc &file : pack.files) {
            if (file.classId != TMNF_CLASS_CControlStyle) continue;
            char selectedPath[2048]{};
            if (!pack.FileDescPlainPath(
                    &file, selectedPath, sizeof(selectedPath))) continue;
            StaticSolidArchiveLoadSession session;
            CGameCtnReplayStaticSolidDecodedPayload decoded;
            CGameCtnReplayStaticSolidArchiveDecodeStats stats;
            const u32 descriptorIndex = static_cast<u32>(
                    &file - pack.files.data());
            if (!session.DecodePackFilePayloadWithStreamFeedback(
                    pack, file, descriptorIndex, 0u, selectedPath,
                    selectedPath, &decoded, &stats)) continue;
            for (const StaticSolidArchiveControlNode &node :
                 session.ControlModel().Nodes()) {
                if (node.classId != TMNF_CLASS_CControlStyle ||
                    node.id.empty()) continue;
                std::cout << selectedPath << '\t' << node.id << '\t'
                          << node.styleTextScale[0] << ','
                          << node.styleTextScale[1] << '\t'
                          << node.styleTextColor[0][0] << ','
                          << node.styleTextColor[0][1] << ','
                          << node.styleTextColor[0][2] << ','
                          << node.styleTextColor[0][3] << '\t'
                          << node.styleTextCharacters[0] << '\t'
                          << node.styleTextCharacters[1] << '\n';
            }
        }
        return 0;
    }
    if (filter.rfind("control:", 0u) == 0u) {
        const std::string requestedPath = filter.substr(8u);
        char selectedPath[2048]{};
        if (!pack.SelectedPathForPlainRef(requestedPath.c_str(), selectedPath,
                                          sizeof(selectedPath))) {
            if (pack.FindFileDescByPath(requestedPath.c_str()) == nullptr ||
                requestedPath.size() >= sizeof(selectedPath)) {
                std::cerr << "control path could not be resolved\n";
                return 1;
            }
            std::copy(requestedPath.begin(), requestedPath.end(), selectedPath);
            selectedPath[requestedPath.size()] = '\0';
        }
        const CPlugFileFidContainer_SFileDesc *file =
                pack.FindFileDescByPath(selectedPath);
        if (file == nullptr) {
            std::cerr << "control file was not found in pack\n";
            return 1;
        }
        StaticSolidArchiveLoadSession session;
        CGameCtnReplayStaticSolidDecodedPayload decoded;
        CGameCtnReplayStaticSolidArchiveDecodeStats stats;
        const u32 descriptorIndex = static_cast<u32>(
                file - pack.files.data());
        if (!session.DecodePackFilePayloadWithStreamFeedback(
                    pack, *file, descriptorIndex, 0u, selectedPath,
                    selectedPath, &decoded, &stats)) {
            std::cerr << "control file could not be decoded\n";
            return 1;
        }
        for (const StaticSolidArchiveControlNode &node :
             session.ControlModel().Nodes()) {
            std::cout << "node " << node.key.node.Index() << ' '
                      << std::hex << node.classId << std::dec << " id=\""
                      << node.id << "\" text=\"" << node.text
                      << "\" bounds=";
            for (float value : node.bounds) std::cout << value << ',';
            std::cout << " size=" << node.size[0] << ',' << node.size[1]
                      << " align=" << node.verticalAlign << ','
                      << node.horizontalAlign << '\n';
            if (node.hasGameGridPageLayout) {
                std::cout << "  game-grid="
                          << node.gameGridPageLayout[0] << ','
                          << node.gameGridPageLayout[1] << ','
                          << node.gameGridPageLayout[2] << ','
                          << node.gameGridPageLayout[3] << '\n';
            }
            if (node.hasControlLayout) {
                std::cout << "  control-layout="
                          << node.controlLayoutModes[0] << ','
                          << node.controlLayoutModes[1] << ','
                          << node.controlLayoutPadding[0] << ','
                          << node.controlLayoutPadding[1] << ','
                          << node.controlLayoutPadding[2] << ','
                          << node.controlLayoutPadding[3] << '\n';
            }
            if (node.hasFuncEnumLayout) {
                std::cout << "  enum layout=" << node.funcEnumLayout[0]
                          << ',' << node.funcEnumLayout[1] << ','
                          << node.funcEnumLayout[2] << " values=";
                for (std::size_t index = 0u;
                     index < node.funcEnumValues.size(); ++index) {
                    std::cout << node.funcEnumValues[index].Index() << ':'
                              << (index < node.funcEnumValueOffsets.size()
                                          ? node.funcEnumValueOffsets[index]
                                          : -1)
                              << ',';
                }
                std::cout << '\n';
            }
            if (node.hasBitmapApplyTransform) {
                std::cout << "  bitmap=" << node.bitmapApplyBitmap.Index()
                          << " transform=";
                for (float value : node.bitmapApplyTransform) {
                    std::cout << value << ',';
                }
                std::cout << '\n';
            }
            if (node.hasControlIconIndex) {
                std::cout << "  icon states=";
                for (u32 value : node.controlIconStateIndices) {
                    std::cout << value << ',';
                }
                std::cout << " texture=";
                for (float value : node.controlIconTextureRect) {
                    std::cout << value << ',';
                }
                std::cout << '\n';
            }
        }
        for (const StaticSolidArchiveControlChild &child :
             session.ControlModel().Children()) {
            std::cout << "child " << child.parent.node.Index() << " -> "
                      << child.child.node.Index() << " instance=\""
                      << child.instanceId << "\" archive=";
            if (child.hasArchiveTransform) {
                for (float value : child.archiveTransform) {
                    std::cout << value << ',';
                }
            }
            std::cout << " frame=";
            if (child.hasFrameTransform) {
                for (float value : child.frameTransform) {
                    std::cout << value << ',';
                }
            }
            std::cout << '\n';
        }
        return 0;
    }
    if (filter.rfind("parents:", 0u) == 0u) {
        const std::string needle = filter.substr(8u);
        char selectedPath[2048]{};
        for (const CPlugFileFidContainer_SFileDesc &file : pack.files) {
            if (file.classId != TMNF_CLASS_CControlFrame &&
                file.classId != TMNF_CLASS_CControlContainer) continue;
            if (!pack.FileDescPlainPath(&file, selectedPath,
                                        sizeof(selectedPath))) continue;
            ByteBuffer extracted;
            if (!pack.ExtractReferenceTablePrefix(selectedPath, &extracted)) {
                continue;
            }
            u32 classId = 0u;
            GbxBodyReferenceTable references;
            if (!GbxBodyOffsetReader::TryParseWithReferences(
                        extracted.Data(), extracted.Size(), &classId,
                        &references)) continue;
            bool matched = false;
            for (const GbxBodyExternalReference &reference :
                 references.externalReferences) {
                std::string path;
                if ((references.ResolvePlainPathForReference(
                             selectedPath, reference, &path) ||
                     references.PlainPathForReference(reference, &path)) &&
                    path.find(needle) != std::string::npos) {
                    matched = true;
                    break;
                }
            }
            if (matched) std::cout << selectedPath << '\n';
        }
        return 0;
    }
    char path[2048];
    for (const CPlugFileFidContainer_SFileDesc &file : pack.files) {
        if (!pack.FileDescPlainPath(&file, path, sizeof(path))) continue;
        const bool classFilter = filter.rfind("class:", 0u) == 0u;
        const unsigned long requestedClass = classFilter
                ? std::stoul(filter.substr(6u), nullptr, 0)
                : 0u;
        if (filter.empty() ||
            (classFilter && file.classId == requestedClass) ||
            (!classFilter && std::string(path).find(filter) !=
                    std::string::npos)) {
            if (classFilter) {
                std::cout << "0x" << std::hex << std::setw(8)
                          << std::setfill('0') << file.classId << std::dec
                          << ':';
            }
            std::cout << path << '\n';
        }
    }
    return 0;
}
