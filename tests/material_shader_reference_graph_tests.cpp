#include "format/archive/archive_class_ids.h"
#include "format/materials/material_render_archive_decoder.h"
#include "format/pack/installed/plug_file_pack.h"
#include "fixtures/native_shader_reference_graph_fixtures.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string_view>
#include <vector>

namespace {

void Add(CPlugFilePack &pack, const char *name, std::string_view bytes, u32 classId) {
    CPlugFileFidContainer_SFileDesc file;
    file.folderIndex = UINT32_MAX;
    file.name = name;
    file.uncompressedSize = file.compressedSize = bytes.size();
    file.offsetRel = pack.bytes.Size();
    file.classId = classId;
    file.flags = CPlugFileFidContainer_SFileDesc::ForceNoCryptFlag;
    pack.bytes.Append(bytes.data(), bytes.size());
    pack.files.push_back(file);
}

std::optional<MaterialRenderDefinition> Decode(unsigned mode, std::string_view bytes) {
    CPlugFilePack pack;
    // The archive oracle references this file but does not compile a GPU
    // program. Source contents are independent of reference/ID decoding.
    if (!(mode & 16384u))
        Add(pack, "Graph.GpuV.gbx", "vs_2_0\nmov oPos, v0\n", TMNF_CLASS_CPlugFileGPUV);
    const bool material = (mode & 1024u) != 0u;
    const char *path = material ? "Graph.Material.Gbx" : "Graph.Shader.Gbx";
    Add(pack, path, bytes, material ? TMNF_CLASS_CPlugMaterial : TMNF_CLASS_CPlugShaderApply);
    return material ? DecodeMaterialRenderArchive(pack, path) : DecodeShaderRenderArchive(pack, path);
}

bool Check(unsigned mode, std::string_view bytes) {
    const auto decoded = Decode(mode, bytes);
    if (!decoded || decoded->ShaderClassId() != TMNF_CLASS_CPlugShaderApply ||
        !decoded->ShaderTextureApplySlotsComplete() || !decoded->ShaderPassesComplete() ||
        decoded->ShaderTextureApplyCount() != 4u || decoded->ShaderTextureApplies().size() != 4u)
        return false;
    const std::string_view name = mode & 32u ? "SharedSampler" : "";
    const u32 visible = (mode & 1024u) && !(mode & 2048u) ? 7u : 1u;
    if (decoded->ShaderVisibleId() != visible) return false;
    for (unsigned i = 0u; i < 4u; ++i) {
        const unsigned object = mode & 1u ? 0u : (mode & 512u ? i % 2u : i);
        const auto &apply = decoded->ShaderTextureApplies()[i];
        u32 lod = 0u;
        std::memcpy(&lod, &apply.mipMapLodBias, sizeof lod);
        if (apply.classId != TMNF_CLASS_CPlugBitmapApply || apply.samplerName != name ||
            apply.hasBitmapReference || apply.textureOperation != 1u ||
            lod != 0x3e800000u + (mode & 256u ? 0u : object) * 0x800000u)
            return false;
    }
    const unsigned passCount = (mode & 16u) && (mode & 64u) && !(mode & 16384u) ? 4u : 0u;
    if (decoded->ShaderPasses().size() != passCount) return false;
    for (unsigned i = 0u; i < passCount; ++i) {
        const auto &pass = decoded->ShaderPasses()[i];
        const unsigned object = mode & 2u ? 0u : (mode & 512u ? i % 2u : i);
        if (pass.renderState != 0x100u + (mode & 256u ? 0u : object) ||
            pass.parameterIds.size() != (mode & 8u ? 1u : 0u) ||
            !pass.vertexProgram.usesFileReference ||
            pass.vertexProgram.classId != TMNF_CLASS_CPlugFileGPUV ||
            pass.vertexProgram.plainPath != "Graph.GpuV.gbx" ||
            !pass.pixelProgram.plainPath.empty()) return false;
        if (mode & 8u && pass.parameterIds[0] != name) return false;
    }
    const unsigned functions = mode & 128u ? (mode & 4096u ? 2u : 1u) : 0u;
    if (decoded->ShaderUvFunctions().size() != functions) return false;
    for (const auto &function : decoded->ShaderUvFunctions()) {
        if (function.inputName != name || function.decoded != ((mode & 8192u) != 0u) ||
            function.signalFlags != (mode & 8192u ? 4u : 0u) ||
            function.base != std::array<float, 2>{0.25f, 0.5f} ||
            function.velocity != std::array<float, 2>{2.0f, 4.0f} ||
            function.scale != std::array<float, 2>{1.0f, 1.0f}) return false;
    }
    return true;
}

bool CheckInvalidAliases(std::size_t &controls) {
    // Complete native nodes followed by an index-only alias. Corrupt just
    // that index, leaving every original class/chunk byte untouched.
    for (unsigned mode : {1u, 91u}) {
        const auto &fixtures = NativeShaderReferenceGraphFixtures::Cases;
        const auto found = std::find_if(fixtures.begin(), fixtures.end(),
                                       [mode](const auto &entry) { return entry.mode == mode; });
        if (found == fixtures.end()) return false;
        const std::string_view marker("\x04\x20\x01\x09\x01\x00\x00\x00\x01\xde\xca\xfa", 12u);
        const auto end = found->bytes.find(marker);
        if (end == std::string_view::npos) return false;
        for (u32 reference : {0u, UINT32_MAX, 0x100000u, 2u}) {
            std::string damaged(found->bytes);
            for (unsigned byte = 0u; byte != 4u; ++byte)
                damaged[end + marker.size() + byte] = static_cast<char>(reference >> (byte * 8u));
            ++controls;
            if (Decode(mode, damaged)) return false;
        }
    }
    for (const auto &fixture : NativeShaderReferenceGraphFixtures::Cases) {
        if (fixture.mode != 4256u) continue;
        const std::string_view marker("\x00\x40\x01\x05\x02\x00\x00\x00\x02\x00\x00\x00", 12u);
        const auto group = fixture.bytes.find(marker);
        if (group == std::string_view::npos) return false;
        std::string cyclic(fixture.bytes);
        cyclic[group + 8u] = 1;
        ++controls;
        if (Decode(fixture.mode, cyclic)) return false;
    }
    return true;
}

} // namespace

int main(int argc, char **argv) {
    std::size_t cases = 0u, failures = 0u, truncated = 0u;
    if (argc == 2) {
        for (const auto &entry : std::filesystem::directory_iterator(argv[1])) {
            if (entry.path().extension() != ".bin") continue;
            std::ifstream input(entry.path(), std::ios::binary);
            const std::string bytes((std::istreambuf_iterator<char>(input)), {});
            const unsigned mode = std::stoul(entry.path().stem().string());
            ++cases;
            if (!Check(mode, bytes)) {
                if (failures < 12u) std::cerr << "Native graph mismatch: " << mode << '\n';
                ++failures;
            }
        }
    } else {
        for (const auto &fixture : NativeShaderReferenceGraphFixtures::Cases) {
            ++cases;
            if (!Check(fixture.mode, fixture.bytes)) {
                ++failures;
                std::cerr << "Native graph mismatch: " << fixture.mode << '\n';
            }
            for (std::size_t size = 0u; size < fixture.bytes.size(); ++size) {
                ++truncated;
                if (Decode(fixture.mode, fixture.bytes.substr(0u, size))) {
                    ++failures;
                    std::cerr << "Truncated graph accepted: " << fixture.mode << ':' << size << '\n';
                    break;
                }
            }
        }
        if (!CheckInvalidAliases(truncated)) {
            ++failures;
            std::cerr << "Invalid alias accepted\n";
        }
    }
    std::cout << cases << " native reference graphs, " << failures << " mismatches; "
              << truncated << " truncation controls\n";
    return failures != 0u;
}
