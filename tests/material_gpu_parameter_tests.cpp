#include "engine/game/material_render_definition.h"
#include "format/archive/archive_class_ids.h"
#include "format/materials/material_render_archive_decoder.h"
#include "format/pack/installed/plug_file_pack.h"
#include "format/pack/installed/scene_descriptor_folder_paths.h"
#include "engine/core/classic_buffer.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <iostream>
#include <string>

namespace {
using Parameter = MaterialRenderGpuFxParameterDefinition;
using Program = MaterialRenderShaderProgramDefinition;
using Register = std::array<float, 4>;
using Bytes = std::vector<unsigned char>;
constexpr u32 Null = 0xffffffffu, End = 0xfacade01u;

void Word(Bytes &bytes, u32 value) {
    for (unsigned i = 0; i < 4; ++i) bytes.push_back(static_cast<unsigned char>(value >> (8*i)));
}
void Text(Bytes &bytes, const std::string &value) {
    Word(bytes, static_cast<u32>(value.size()));
    bytes.insert(bytes.end(), value.begin(), value.end());
}
Bytes Gbx(u32 classId, const std::vector<std::string> &refs, const Bytes &body) {
    Bytes bytes{'G', 'B', 'X', 6, 0, 'B', 'U', 'U', 'R'};
    for (u32 word : {classId, 0u, static_cast<u32>(refs.size()+2), static_cast<u32>(refs.size())}) Word(bytes, word);
    if (!refs.empty()) {
        Word(bytes, 0); Word(bytes, 0);
        for (u32 i = 0; i < refs.size(); ++i) {
            Word(bytes, 1); Text(bytes, refs[i]);
            for (u32 word : {i+1, 1u, 0u}) Word(bytes, word);
        }
    }
    bytes.insert(bytes.end(), body.begin(), body.end());
    return bytes;
}
void Add(CPlugFilePack &pack, const std::string &name, u32 classId, const Bytes &bytes) {
    CPlugFileFidContainer_SFileDesc file;
    file.folderIndex = Null; file.name = name; file.classId = classId;
    file.uncompressedSize = file.compressedSize = bytes.size();
    file.offsetRel = pack.bytes.Size();
    file.flags = CPlugFileFidContainer_SFileDesc::ForceNoCryptFlag;
    pack.bytes.Append(bytes.data(), bytes.size()); pack.files.push_back(file);
}
Bytes Shader(const std::vector<std::string> &passIds = {}, u32 inlineStages = 0u,
             const std::vector<std::string> &sources = {"test.VHlsl.Txt", "test.PHlsl.Txt"}) {
    Bytes bytes;
    for (u32 word : {0x0900200eu, Null, 1u, 3u, static_cast<u32>(TMNF_CLASS_CPlugShaderPass),
                     0x0906700au, static_cast<u32>(passIds.size())}) Word(bytes, word);
    if (!passIds.empty()) Word(bytes, 1u);
    for (const auto &id : passIds) { Word(bytes, 1u); Text(bytes, id); }
    for (u32 stage = 0; stage < 2; ++stage) {
        for (u32 word : {(inlineStages & (1u << stage)) == 0u ? 1u : 0u, stage+1u, 1u}) Word(bytes, word);
        if (stage == 0 && passIds.empty()) Word(bytes, 1);
        Word(bytes, 1); Text(bytes, "value");
        for (u32 word : {1u, 1u, 1u, 0u, 1u, 0x40e00000u, 0x41000000u, 0x41100000u, 0x3f800000u}) Word(bytes, word);
    }
    for (u32 word : {End, Null, 0u, 0x09002016u, 0xb0038800u, 0u, 0u, Null}) Word(bytes, word);
    bytes.push_back(1); bytes.push_back(0);
    for (u32 word : {0x09026002u, 0u, 0x09026008u, 0x06000001u, 0x007f007fu, End}) Word(bytes, word);
    return Gbx(TMNF_CLASS_CPlugShaderApply, sources, bytes);
}

bool SourceImportCase(u32 kind, bool cry, bool hashed, const Bytes &input,
                      const std::string &expected, bool success) {
    constexpr u32 classes[]{0x09074000u, 0x09077000u, 0x09045000u, 0x09042000u};
    constexpr const char *extensions[]{"VHlsl", "PHlsl", "Psh", "Vsh"};
    if (kind >= 4u) return false;
    const u32 stage = kind == 1u || kind == 2u ? 1u : 0u;
    std::vector<std::string> names{"test.VHlsl.Txt", "test.PHlsl.Txt"};
    names[stage] = std::string("Source.") + extensions[kind] + (cry ? ".cRy" : ".Txt");
    const std::string directory = "Test\\Media\\Text\\";
    const std::string plain = directory + names[stage];
    const std::string shaderPath = directory + "test.Shader.Gbx";
    char selected[512]{};
    if (hashed && !SceneDescriptorFolderPaths::HashPackSelectedPath(plain.c_str(), selected, sizeof selected)) return false;
    CPlugFilePack pack;
    Bytes bytes = input;
    if (cry) {
        CClassicBufferMemory encoded, compressed;
        encoded.WriteAll(input.data(), input.size()); compressed.AddCompressedBlock(encoded);
        bytes.assign(compressed.Data(), compressed.Data() + compressed.GetActualSize());
    }
    Add(pack, hashed ? selected : plain, classes[kind], bytes);
    Add(pack, directory + names[1u-stage], stage ? classes[0] : classes[1], {'t','e','s','t'});
    Add(pack, shaderPath, TMNF_CLASS_CPlugShaderApply, Shader({}, 0u, names));
    const auto shader = DecodeShaderRenderArchive(pack, shaderPath.c_str());
    if (!success) return !shader;
    if (!shader || !shader->ShaderPassesComplete() || shader->ShaderPasses().size() != 1u) return false;
    const auto &pass = shader->ShaderPasses()[0];
    const auto &program = stage ? pass.pixelProgram : pass.vertexProgram;
    return program.classId == classes[kind] && program.source == expected &&
            program.plainPath == plain && program.selectedPath == (hashed ? selected : plain);
}
Bytes Material(bool model, u32 bit1, u32 components = 1, u32 registers = 1,
               const std::vector<std::pair<std::string, u32>> &skips = {}) {
    Bytes bytes;
    for (u32 word : {0x09079007u, 2u, 0x0903a000u, 0x0903a00au, 1u, 1u, 1u}) Word(bytes, word);
    Text(bytes, "value");
    for (u32 word : {components, registers, bit1}) Word(bytes, word);
    if (components <= 4 && registers <= 2) {
        for (u32 i = 0; i < components*registers; ++i) Word(bytes, 0x3ca3d70au);
    }
    // Pixel-array entry replaces the vertex-array entry in the shared namespace.
    for (u32 word : {1u, 1u}) Word(bytes, word);
    Text(bytes, "value");
    for (u32 word : {1u, 1u, bit1, 0x3e19999au, 0x0903a00cu,
                     static_cast<u32>(skips.size())}) Word(bytes, word);
    for (const auto &[sampler, skip] : skips) {
        Word(bytes, 1u); Text(bytes, sampler); Word(bytes, skip);
    }
    Word(bytes, End); Word(bytes, 0x0907900du);
    if (model) {
        for (u32 word : {Null, 1u, 0x04000003u, 1u, 1u, 1u, 1u, 0u}) Word(bytes, word);
    } else Word(bytes, 1);
    Word(bytes, End);
    return Gbx(TMNF_CLASS_CPlugMaterial, {model ? "test.Shader.Gbx" : "model.Material.Gbx"}, bytes);
}

bool ArchiveCase(u32 bit1, u32 components = 1, u32 registers = 1) {
    CPlugFilePack pack;
    Add(pack, "test.VHlsl.Txt", TMNF_CLASS_CPlugFileVHlsl, {'t','e','s','t'});
    Add(pack, "test.PHlsl.Txt", 0x09077000u, {'t','e','s','t'});
    Add(pack, "test.Shader.Gbx", TMNF_CLASS_CPlugShaderApply, Shader());
    Add(pack, "model.Material.Gbx", TMNF_CLASS_CPlugMaterial, Material(true, 0));
    Add(pack, "instance.Material.Gbx", TMNF_CLASS_CPlugMaterial, Material(false, bit1, components, registers));
    const auto material = DecodeMaterialRenderArchive(pack, "instance.Material.Gbx");
    if (bit1 > 1 || components > 4 || registers > 1023) return !material;
    if (!material || material->ShaderPasses().size() != 1) return false;
    const auto &pass = material->ShaderPasses()[0];
    const Register expected{0.15f, 0, 0, 0};
    if (pass.vertexProgram.values[0] != expected || pass.pixelProgram.values[0] != expected) return false;
    const auto model = DecodeMaterialRenderArchive(pack, "model.Material.Gbx");
    return model && model->ShaderPasses().size() == 1 &&
            model->ShaderPasses()[0].vertexProgram.values[0] == Register{7,8,9,1};
}

bool SkipArchiveCase(u32 bits, bool invalid = false,
                     const std::vector<std::string> &passIds = {}, u32 inlineStages = 0u) {
    CPlugFilePack pack;
    const std::string vertex = "// DTwkVSkipMap_FakeSpec DTwkPSkipMap_Clouds";
    const std::string pixel = "#ifndef DTwkPSkipMap_FakeSpec\n#endif // DTwkPSkipMap_Clouds";
    Add(pack, "test.VHlsl.Txt", TMNF_CLASS_CPlugFileVHlsl, Bytes(vertex.begin(), vertex.end()));
    Add(pack, "test.PHlsl.Txt", 0x09077000u, Bytes(pixel.begin(), pixel.end()));
    Add(pack, "test.Shader.Gbx", TMNF_CLASS_CPlugShaderApply, Shader(passIds, inlineStages));
    Add(pack, "model.Material.Gbx", TMNF_CLASS_CPlugMaterial,
        Material(true, 0u, 1u, 1u, {{"FakeSpec", 1u}, {"Clouds", 1u}}));
    Add(pack, "instance.Material.Gbx", TMNF_CLASS_CPlugMaterial,
        Material(false, 0u, 1u, 1u, {{"FakeSpec", bits & 1u},
                 {"FakeSpec", (bits >> 1u) & 1u}, {"Clouds", invalid ? 2u : (bits >> 2u) & 1u},
                 {"Undeclared", 1u}, {"fakespec", 1u}}));
    const auto material = DecodeMaterialRenderArchive(pack, "instance.Material.Gbx");
    if (invalid) return !material;
    if (!material || material->ShaderPasses().size() != 1u) return false;
    const auto &pass = material->ShaderPasses()[0];
    if (pass.parameterIds != passIds) return false;
    const auto expected = [&](bool pixel, bool instance) {
        std::vector<std::string> names;
        if ((inlineStages & (pixel ? 2u : 1u)) != 0u) return names;
        const auto contains = [&](const char *name) {
            return std::find(passIds.begin(), passIds.end(), name) != passIds.end();
        };
        if (contains("FakeSpec") || (instance && (bits & 3u) != 0u)) names.emplace_back("FakeSpec");
        if (pixel && (contains("Clouds") || (instance && (bits & 4u) != 0u))) names.emplace_back("Clouds");
        return names;
    };
    if (pass.vertexProgram.skippedSamplers != expected(false, true) ||
        pass.pixelProgram.skippedSamplers != expected(true, true)) return false;
    const auto model = DecodeMaterialRenderArchive(pack, "model.Material.Gbx");
    return model && model->ShaderPasses().size() == 1u &&
            model->ShaderPasses()[0].vertexProgram.skippedSamplers == expected(false, false) &&
            model->ShaderPasses()[0].pixelProgram.skippedSamplers == expected(true, false);
}

Program ProgramWith(const std::string &name, u32 rows, u32 columns, u32 offset) {
    Program result;
    result.usesFileReference = true;
    result.plainPath = "test.VHlsl.Txt";
    result.loads.push_back({name, {1u, rows, columns, offset}});
    result.values.resize(32, {7.0f, 8.0f, 9.0f, 1.0f});
    return result;
}

Program Apply(Program program, std::vector<Parameter> parameters, bool pixel = false) {
    MaterialRenderDefinition definition;
    definition.SetShaderGpuFxParameters(std::move(parameters));
    MaterialRenderShaderPassDefinition pass;
    (pixel ? pass.pixelProgram : pass.vertexProgram) = std::move(program);
    definition.ReplaceShaderPasses({pass});
    return pixel ? definition.ShaderPasses()[0].pixelProgram
                 : definition.ShaderPasses()[0].vertexProgram;
}
}

int main(int argc, char **argv) {
    if (argc == 3 && std::string(argv[1]) == "--source-import") {
        std::ifstream input(argv[2], std::ios::binary);
        std::array<u32, 5u> header{};
        unsigned cases = 0u, failed = 0u;
        while (input.read(reinterpret_cast<char *>(header.data()), sizeof header)) {
            if (header[0] >= 4u || header[1] > 1u || header[2] > 1u ||
                    header[3] > 1000000u || header[4] > 1000000u) return 2;
            Bytes bytes(header[3]); std::string expected(header[4], '\0');
            if (!input.read(reinterpret_cast<char *>(bytes.data()), bytes.size()) ||
                    !input.read(expected.data(), expected.size())) return 2;
            for (bool hashed : {false, true}) {
                ++cases;
                if (!SourceImportCase(header[0], header[1], hashed, bytes, expected, header[2])) {
                    if (failed < 12u) std::cerr << "source import consumer case " << cases << '\n';
                    ++failed;
                }
            }
        }
        std::cout << "Pack source import: " << failed << " failures / " << cases << " cases\n";
        return input.eof() && input.gcount() == 0 && failed == 0u ? 0 : 1;
    }
    if (argc == 4 && std::string(argv[1]) == "--sampler-stream") {
        std::ifstream input(argv[2], std::ios::binary);
        std::ofstream output(argv[3], std::ios::binary);
        std::array<u32, 3> row{};
        while (input.read(reinterpret_cast<char *>(row.data()), sizeof row)) {
            if (row[1] > 1u || row[2] > 1000000u) return 1;
            std::string source(row[2], '\0');
            if (!input.read(source.data(), source.size())) return 1;
            const auto names = MaterialRenderShaderSamplerDeclarations(
                    row[1] ? 0x09077000u : TMNF_CLASS_CPlugFileVHlsl, source);
            const std::array<u32, 2> header{row[0], static_cast<u32>(names.size())};
            output.write(reinterpret_cast<const char *>(header.data()), sizeof header);
            for (const auto &name : names) {
                const std::array<u32, 3> record{0u, 0u, static_cast<u32>(name.size())};
                output.write(reinterpret_cast<const char *>(record.data()), sizeof record);
                output.write(name.data(), name.size());
            }
        }
        return input.eof() && input.gcount() == 0 && output ? 0 : 1;
    }
    if (argc == 4 && std::string(argv[1]) == "--stream") {
        std::ifstream input(argv[2], std::ios::binary);
        std::ofstream output(argv[3], std::ios::binary);
        std::array<u32, 170> row;
        while (input.read(reinterpret_cast<char *>(row.data()), sizeof row)) {
            Program program = ProgramWith("value", row[4], row[5], row[6]);
            if (!row[1]) program.plainPath.clear();
            std::memcpy(program.values.data(), row.data() + 10, 128 * sizeof(u32));
            Parameter parameter{row[3] ? "value" : "other", row[7], {}};
            parameter.values.resize(row[8]);
            if (row[8] != 0) std::memcpy(parameter.values.data(), row.data() + 138, row[8] * sizeof(Register));
            auto result = Apply(program, row[2] ? std::vector<Parameter>{}
                                                : std::vector<Parameter>{parameter}, row[0] != 0);
            output.write(reinterpret_cast<const char *>(result.values.data()), 128 * sizeof(u32));
        }
        return input.eof() && input.gcount() == 0 && output ? 0 : 1;
    }
    unsigned failed = 0;
    const auto check = [&](bool value, const char *name) {
        if (!value) { std::cerr << name << '\n'; ++failed; }
    };
    const Parameter scalar{"value", 1u, {{0.02f, 0.0f, 0.0f, 0.0f}}};
    auto program = ProgramWith("value", 1, 1, 3);
    auto result = Apply(program, {scalar});
    check(result.values[3] == scalar.values[0] && result.values[2] == program.values[2],
          "copy full float4, including zero padding, at the load offset");
    check(Apply(program, {scalar}, true).values == result.values,
          "the same custom namespace serves both stages");
    program.usesFileReference = false;
    check(Apply(program, {scalar}).values == program.values, "inline program is not overridden");
    program.usesFileReference = true;
    program.plainPath.clear();
    check(Apply(program, {scalar}).values == program.values, "absent program is not overridden");
    program = ProgramWith("Value", 1, 1, 3);
    check(Apply(program, {scalar}).values == program.values, "name comparison is exact");
    program = ProgramWith("value", 1, 2, 3);
    Parameter two{"value", 1, {{2, 3, 4, 5}, {6, 7, 8, 9}}};
    Parameter sameKey{"value", 2, {{10, 11, 12, 13}}};
    result = Apply(program, {two, scalar, sameKey});
    check(result.values[3] == scalar.values[0] && result.values[4] == program.values[4],
          "same scalar-count key replaces in place, different shape keys coexist");
    result = Apply(program, {scalar, two});
    check(result.values[3] == two.values[0] && result.values[4] == two.values[1],
          "custom component count does not shorten register publication");
    program.loads.push_back({"value", {1, 1, 1, 9}});
    check(Apply(program, {scalar}).values[9] == program.values[9], "first matching load wins");
    program = ProgramWith("value", 9, 1025, 8195);
    check(Apply(program, {two}).values[3] == two.values[0] &&
          Apply(program, {two}).values[4] == program.values[4], "native load bitfields");
    program = ProgramWith("value", 2, 2, 31);
    check(Apply(program, {two}).values == program.values, "invalid destination is not written");
    check(Apply(program, {{"value", 0, {}}}).values == program.values, "empty parameter");
    check(ArchiveCase(0), "archive bit 1 clear is not disabled; custom is local to requesting instance");
    check(ArchiveCase(1), "archive bit 1 set publishes the same nondefault parameter");
    check(ArchiveCase(2), "invalid archive boolean rejected");
    check(ArchiveCase(0,5), "invalid component count rejected");
    check(ArchiveCase(0,1,1024), "invalid native register count rejected");
    for (u32 kind = 0u; kind < 4u; ++kind) {
        for (bool hashed : {false, true}) {
            check(SourceImportCase(kind, false, hashed, {'A', 1u, 0x80u, '\t', 'Z', 0u, 'X'},
                                   std::string("A\x80\tZ", 4u), true),
                  "external shader text uses native filtering before material publication");
            check(SourceImportCase(kind, true, hashed, {0x21u, 0x64u, 0xa7u}, std::string("\xb7\x66\x97", 3u), true),
                  "encrypted shader import uses the logical FID extension, not its hashed pack name");
        }
    }
    for (u32 bits = 0u; bits != 8u; ++bits) {
        check(SkipArchiveCase(bits), "sampler skip publication: stage, default filtering, requesting instance");
    }
    check(SkipArchiveCase(0u, true), "invalid sampler skip boolean rejected");
    for (u32 inlineStages = 0u; inlineStages != 4u; ++inlineStages) {
        for (u32 bits = 0u; bits != 8u; ++bits) {
            check(SkipArchiveCase(bits, false,
                          {"Clouds", "FakeSpec", "FakeSpec", "Undeclared", "fakespec"}, inlineStages),
                  "pass skip IDs independently enable declared samplers on each file-backed stage");
        }
    }
    check(SkipArchiveCase(0u, false, {"fakespec", "Undeclared"}),
          "pass skip IDs require an exact declared sampler name");
    check(SkipArchiveCase(0u, false, {"Clouds"}),
          "a pass skip declaration can apply to only one stage");
    const std::string source = "// DTwkPSkipMap_FakeSpec /* DTwkPSkipMap_Clouds */ "
            "DTwkPQualityLess_HighDTwkPSkipMap_Nested DTwkPSkipMap_FakeSpec";
    check(MaterialRenderShaderSamplerDeclarations(0x09077000u, source) ==
                  std::vector<std::string>{"FakeSpec", "Clouds", "Nested"},
          "native discovery retains comments, deduplicates, and rescans invalid tokens");
    check(MaterialRenderShaderSamplerDeclarations(TMNF_CLASS_CPlugFileVHlsl,
                  "DTwkVInputUsageTc_DTwkVSkipMap_Hidden DTwkVSkipMap_Visible") ==
                  std::vector<std::string>{"Visible"}, "vertex input usage consumes its complete token");
    check(MaterialRenderShaderSamplerDeclarations(0x09045000u, source) ==
                  std::vector<std::string>{"FakeSpec", "Clouds", "Nested"},
          "legacy pixel programs run the native base sampler-tweak discovery");
    MaterialRenderDefinition definition;
    MaterialRenderShaderPassDefinition pass;
    pass.pixelProgram.usesFileReference = true;
    pass.pixelProgram.plainPath = "test.PHlsl.Txt";
    pass.pixelProgram.classId = 0x09077000u;
    pass.pixelProgram.source = source;
    definition.SetShaderSamplerSkipParameters({{"FakeSpec", true}});
    definition.ReplaceShaderPasses({pass});
    check(definition.ShaderPasses()[0].pixelProgram.skippedSamplers ==
                  std::vector<std::string>{"FakeSpec"}, "declared sampler is enabled");
    pass = definition.ShaderPasses()[0];
    definition.SetShaderSamplerSkipParameters({{"FakeSpec", false}});
    definition.ReplaceShaderPasses({pass});
    check(definition.ShaderPasses()[0].pixelProgram.skippedSamplers ==
                  std::vector<std::string>{"FakeSpec"}, "native application does not clear an enabled program");
    pass.pixelProgram.skippedSamplers.clear();
    pass.pixelProgram.usesFileReference = false;
    definition.SetShaderSamplerSkipParameters({{"FakeSpec", true}});
    definition.ReplaceShaderPasses({pass});
    check(definition.ShaderPasses()[0].pixelProgram.skippedSamplers.empty(),
          "inline program does not receive custom Fid parameters");
    pass.pixelProgram.usesFileReference = true;
    pass.parameterIds = {"FakeSpec"};
    auto secondPass = pass;
    secondPass.parameterIds = {"Clouds"};
    definition.SetShaderSamplerSkipParameters({{"FakeSpec", false}, {"Clouds", false}});
    definition.ReplaceShaderPasses({pass, secondPass});
    check(definition.ShaderPasses()[0].pixelProgram.skippedSamplers ==
                  std::vector<std::string>{"FakeSpec"} &&
          definition.ShaderPasses()[1].pixelProgram.skippedSamplers ==
                  std::vector<std::string>{"Clouds"},
          "pass skip scopes do not leak into another pass or clear material-independent skips");
    for (u32 classId : {0x09074000u, 0x09077000u, 0x09045000u, 0x09042000u}) {
        const char stage = classId == 0x09074000u || classId == 0x09042000u ? 'V' : 'P';
        const std::string prefix = std::string("DTwk") + stage + "SkipMap_";
        for (const std::string alias : {"", "Unassigned"}) {
            for (bool fromPass : {false, true}) {
                MaterialRenderDefinition material;
                MaterialRenderShaderPassDefinition scoped;
                auto &program = scoped.pixelProgram;
                program.usesFileReference = true; program.plainPath = "source.Txt";
                program.classId = classId;
                program.source = prefix + "Unassigned " + prefix + " " + prefix + "unassigned";
                if (fromPass) scoped.parameterIds = {alias};
                else material.SetShaderSamplerSkipParameters({{alias, true}});
                material.ReplaceShaderPasses({scoped});
                check(material.ShaderPasses()[0].pixelProgram.skippedSamplers == std::vector<std::string>{""},
                      "native invalid sampler ID aliases match both parameter scopes without matching lowercase names");
                program.skippedSamplers = {"Unassigned"};
                material.ReplaceShaderPasses({scoped});
                check(material.ShaderPasses()[0].pixelProgram.skippedSamplers == std::vector<std::string>{"Unassigned"},
                      "an enabled native sampler ID is not duplicated under another spelling");
            }
        }
    }
    std::cout << "GPU parameter publication: " << failed << " failures\n";
    return failed ? 1 : 0;
}
