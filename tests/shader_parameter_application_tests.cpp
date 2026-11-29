#include "engine/rendering/plug_material_custom_parameters.h"
#include "engine/resources/plug_file_gpu.h"
#include "engine/resources/system_fid_file.h"
#include "engine/core/classic_buffer.h"
#include "format/archive/system_archive_nod.h"
#include "format/materials/material_custom_shader_parameter_archive_codec.h"
#include "format/materials/shader_node_archive_codec.h"

#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>

namespace {
using Params = CSystemFidParameters;
using Codec = TmnfFormat::ShaderNodeArchiveCodec;
using FlagsCodec = TmnfFormat::MaterialCustomShaderParameterArchiveCodec;
unsigned checks = 0, records = 0, trace = 0, supported = 0;
void Check(bool value, const char *message) {
    ++checks;
    if (!value) throw std::runtime_error(message);
}
struct Row {
    std::vector<std::string> fields;
    std::size_t cursor = 1;
    explicit Row(const std::string &line) {
        std::istringstream input(line); std::string field;
        while (std::getline(input, field, '\t')) fields.push_back(field);
    }
    u32 Next(int base = 10) { return std::stoul(fields.at(cursor++), nullptr, base); }
};
CMwId Id(unsigned id) {
    static const char *names[] = {"FillValue", "PreLightV", "Shadow", "ShadowMask",
                                 "Projector", "LightFromMap", "PlaneDToAlpha", "SpecIntens"};
    return CMwId::CreateFromLocalName(names[id - 100]);
}
AssetAudience Audience() {
    return AssetAudience({AssetType::PlugShader, AssetType::PlugShaderPass,
                          AssetType::PlugFileVHlsl, AssetType::PlugFileGPUP});
}
struct Gpu : CPlugFileGPU {
    unsigned index;
    explicit Gpu(unsigned i) : index(i) { Publish(0x300u, {}); }
    ~Gpu() override { fid = nullptr; }
    bool Compile(int, std::string *) override { return true; }
    bool CanFidParameterize(const CMwId &id) const override {
        bool known = false;
        for (unsigned n = 100; n < 108; ++n) known |= id == Id(n);
        Check(known, "Unexpected GPU capability parameter");
        trace = (trace << 3) | (index + 1u);
        return (supported & (1u << index)) != 0u;
    }
};
struct Graph {
    std::array<CSystemFidFile, 9> fids;
    std::vector<CMwNodRef<Gpu>> gpus;
    CPlugShaderApply shader;
    Graph(unsigned count, unsigned presence) {
        for (unsigned i = 0; i < count; ++i) {
            auto pass = MakeMwNod<CPlugShaderPass>();
            for (unsigned stage = 0; stage < 2; ++stage) {
                const unsigned k = 2 * i + stage;
                auto gpu = MakeMwNod<Gpu>(k);
                gpu->fid = (presence & (1u << k)) != 0u ? &fids[k % 3] : nullptr;
                if ((presence & (1u << (k + 6))) != 0u) pass->SetFileGpu(stage, gpu.Get());
                pass->SetSourceFid(stage, &fids[3 + k]);
                gpus.push_back(std::move(gpu));
            }
            shader.AddPass(pass.Get());
        }
    }
};
struct MaterialContext : CPlugMaterial {
    static void SetDevice(EPlugRenderDevice device) { s_SupportedDevice.device = device; }
};
void Seed(CPlugShaderApply &shader, const std::array<u32, 26> &state) {
    CClassicBufferMemory bytes;
    bytes.WriteAll(state.data() + 4, 22 * sizeof(u32)); bytes.Reset();
    CSystemArchiveNod archive; archive.SetArchiveBuffer(&bytes);
    Check(Codec::ReadChunk(archive, shader, 0x09004003u), "Material seed chunk failed");
    shader.Requirement() = TmnfFormat::ShaderRequirementArchiveCodec::Decode({state[0], state[1]});
    shader.SetArchiveFlags(state[1]); shader.SetVisibleId(state[3]);
    shader.SetDirty((state[0] & 0x10000u) != 0u, (state[0] & 0x20000u) != 0u);
}
void Collected(Row &row, const Params &parameters) {
    std::vector<const Params::SParam *> values;
    parameters.VisitParameters([&](const auto &p) { values.push_back(&p); });
    const auto count = row.Next(); Check(count == values.size(), "Collected parameter count");
    for (const auto *p : values) {
        Check(row.Next() == static_cast<u32>(p->Category()), "Collected parameter order");
        if (const auto *id = dynamic_cast<const Params::SParam_Id *>(p)) {
            Check(id->id == Id(row.Next()), "Collected parameter ID");
            Check(id->value == row.Next(), "Collected parameter value");
            for (auto type : {AssetType::PlugShader, AssetType::PlugShaderPass, AssetType::PlugFileVHlsl,
                              AssetType::PlugFileGPUP})
                Check(id->MatchesAudience(AssetAudience(type)), "Shader ID parameter audience");
            Check(!id->MatchesAudience(AssetAudience(AssetType::PlugFileGPUV)), "Unexpected shader ID audience");
        } else if (const auto *flags = dynamic_cast<const CPlugMaterialCustom::SParamShaderFlags *>(p)) {
            for (u32 word : FlagsCodec::Encode(*flags)) Check(word == row.Next(16), "Collected shader flags");
        } else {
            const auto *functions = dynamic_cast<const CPlugMaterialCustom::SParamFuncShader *>(p);
            Check(functions != nullptr && functions->Fids().empty(), "Collected function default");
        }
    }
}
void Application(Row &row) {
    const auto n = row.Next(), count = row.Next(), presence = row.Next(); supported = row.Next();
    const auto fill = row.Next(), prelight = row.Next(); std::array<u32, 5> parameter;
    for (auto &word : parameter) word = row.Next(16);
    std::array<u32, 26> before; for (auto &word : before) word = row.Next(16);
    Graph graph(count, presence); Seed(graph.shader, before); trace = 0;
    Params incoming, collected; collected.SetInclusiveDefaultsOnly();
    CFastBuffer<CMwNod::SManuallyLoadedFid> dependencies;
    if (n % 3 != 0) incoming.AddParam(FlagsCodec::Decode(parameter));
    if (n % 7 != 0) incoming.AddParam(Params::SParam_Id(Id(100), fill, Audience(), 0));
    if (n % 11 != 0) incoming.AddParam(Params::SParam_Id(Id(101), prelight, Audience(), 0));
    if (row.fields[0] == "G") graph.shader.CPlugShaderGeneric::ApplyFidParameters(&incoming, &collected, dependencies);
    else graph.shader.CPlugShader::ApplyFidParameters(&incoming, &collected, dependencies);
    const auto after = Codec::StateWords(graph.shader);
    for (unsigned i = 0; i < 26; ++i) {
        const auto expected = row.Next(16);
        if (after[i] != expected) std::cerr << "word=" << i << " actual=" << std::hex << after[i] << " expected=" << expected << std::dec << '\n';
        Check(after[i] == expected, "Native shader/material state");
    }
    Check(graph.shader.ArchiveFlags() == after[1], "Runtime secondary word alias");
    Check(graph.shader.IsDirty() == ((after[0] & 0x10000u) != 0u), "Runtime dirty flag alias");
    Check(graph.shader.IsVisionDirty() == ((after[0] & 0x20000u) != 0u), "Runtime vision dirty flag alias");
    Check(trace == row.Next(), "Prelight GPU query order");
    Check(dependencies.size() == row.Next(), "GPU dependency count");
    for (const auto &dependency : dependencies) {
        const auto token = row.Next(16); Check(token >= 0x1000 && token <= 0x1008, "Bound FID token");
        Check(dependency.fid == &graph.fids[(token - 0x1000) / 4], "Ordered bound GPU FID report");
        Check(dependency.skipChild == row.Next(16), "GPU child collection flag");
    }
    Collected(row, collected);
}
void Capabilities(Row &row) {
    const auto count = row.Next(), device = row.Next(); supported = row.Next();
    const auto flags = row.Next(), presence = row.Next(); Graph graph(count, presence);
    graph.shader.SetVisibleId(flags != 0 ? 0x1000 : 0);
    MaterialContext::SetDevice(static_cast<EPlugRenderDevice>(device));
    for (unsigned query = 0; query < 6; ++query) {
        trace = 0;
        const bool value = query == 0 ? graph.shader.ParamId_CanShadow() :
                query == 1 ? graph.shader.ParamId_CanShadowMask() :
                query == 2 ? graph.shader.ParamId_CanProject() : graph.shader.ParamId_CanParameterize(Id(102 + query));
        Check(value == (row.Next() != 0), "Native capability result");
        Check(trace == row.Next(), "Native capability stage query trace");
    }
}
void Guards() {
    CPlugShader shader; Params incoming, collected; collected.SetInclusiveDefaultsOnly();
    CFastBuffer<CMwNod::SManuallyLoadedFid> dependencies;
    CSystemFidFile fid; CPlugMaterialCustom::SParamFuncShader functions;
    functions.SetFids({&fid}); incoming.AddParam(functions);
    bool rejected = false;
    try { shader.ApplyFidParameters(&incoming, &collected, dependencies); }
    catch (const std::logic_error &) { rejected = true; }
    Check(rejected, "Unresolved function-shader FID must not silently succeed");
    for (int dirty : {0, 1, -1}) for (int vision : {0, 1, -1}) {
        shader.SetDirty(dirty, vision);
        const auto flags = TmnfFormat::ShaderRequirementArchiveCodec::Encode(shader.Requirement())[0];
        Check(((flags >> 16) & 3u) == ((dirty != 0 ? 1u : 0u) | (vision != 0 ? 2u : 0u)), "Dirty state words");
    }
}
void Dirty(Row &row) {
    CPlugShader shader;
    if (row.fields[0] == "S") {
        shader.Requirement() = TmnfFormat::ShaderRequirementArchiveCodec::Decode({row.Next(16), 0});
        const auto dirty = row.Next(), vision = row.Next(); shader.SetDirty(dirty, vision);
    }
    const auto flags = TmnfFormat::ShaderRequirementArchiveCodec::Encode(shader.Requirement());
    Check(flags[0] == row.Next(16), "Original constructor/dirty state word");
    if (row.fields[0] == "I") Check(flags[1] == row.Next(16), "Original constructor secondary word");
    Check(shader.IsDirty() == ((flags[0] & 0x10000u) != 0u), "Original constructor/dirty getter");
    Check(shader.IsVisionDirty() == ((flags[0] & 0x20000u) != 0u), "Original constructor/vision getter");
}
}
int main(int argc, char **argv) {
    try {
        Check(argc == 2, "Expected native fixture"); std::ifstream input(argv[1]); Check(input.good(), "Missing fixture");
        std::string line;
        while (std::getline(input, line)) {
            Row row(line);
            if (row.fields[0] == "C") {
                for (u32 id : {0x09002000u, 0x09067000u, 0x09074000u, 0x09076000u}) Check(row.Next(16) == id, "Native shader audience list");
            } else {
                if (row.fields[0] == "K") Capabilities(row);
                else if (row.fields[0] == "I" || row.fields[0] == "S") Dirty(row);
                else Application(row);
                ++records;
            }
            Check(row.cursor == row.fields.size(), "Trailing native fixture data");
        }
        Guards();
        std::cout << records << " native records, " << checks << " checks; shader flags, FillValue, prelight state, ordered GPU dependencies and capability queries matched\n";
        return 0;
    } catch (const std::exception &error) {
        std::cerr << "record=" << records << ": " << error.what() << '\n'; return 1;
    }
}
