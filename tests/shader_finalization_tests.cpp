#include "engine/core/classic_buffer.h"
#include "engine/core/func_shader.h"
#include "engine/game/material_render_definition.h"
#include "engine/rendering/plug_bitmap.h"
#include "engine/rendering/plug_material_custom_parameters.h"
#include "engine/resources/plug_file_gpu.h"
#include "engine/resources/system_fid_file.h"
#include "format/archive/system_archive_nod.h"
#include "format/materials/function_shader_archive_codec.h"
#include "format/materials/shader_node_archive_codec.h"
#include "format/materials/shader_pass_archive_codec.h"
#include "format/materials/shader_requirement_archive_codec.h"

#include <fstream>
#include <functional>
#include <iostream>
#include <sstream>
#include <stdexcept>

namespace {
using Codec = TmnfFormat::ShaderNodeArchiveCodec;
using PassCodec = TmnfFormat::ShaderPassArchiveCodec;
using Params = CSystemFidParameters;
using Skip = SPlugGpuParamSkipSampler;
unsigned records = 0, checks = 0, mismatches = 0;
void Check(bool okay, const char *message) {
    ++checks;
    if (!okay) { if (mismatches < 15) std::cerr << "record " << records << ": " << message << '\n'; ++mismatches; }
}
struct Row {
    std::vector<std::string> fields;
    std::size_t at = 2;
    explicit Row(const std::string &line) {
        std::istringstream input(line); std::string field;
        while (std::getline(input, field, '\t')) fields.push_back(field);
    }
    u32 Next() { return static_cast<u32>(std::stoul(fields.at(at++), nullptr, 16)); }
    std::string Text() {
        const auto hex = fields.at(at++); std::string value;
        if (hex != "-") for (std::size_t i = 0; i < hex.size(); i += 2)
            value.push_back(static_cast<char>(std::stoul(hex.substr(i, 2), nullptr, 16)));
        return value;
    }
    void Eq(u32 actual, const char *message) {
        const auto expected = Next();
        if (actual != expected && mismatches < 15)
            std::cerr << "field " << at - 1 << ": " << std::hex << actual << " != " << expected << std::dec << '\n';
        Check(actual == expected, message);
    }
};
constexpr const char *Names[]{"Road", "Clouds", "clouds", "Missing", "PreLightGen", "PreLightGenTx", "PreLightGenTy", "PreLightGenTz"};
CMwId Id(u32 value) { return value == UINT32_MAX ? CMwId{} : CMwId::CreateFromLocalName(Names[value]); }
u32 Number(const CMwId &id) {
    if (id.IsInvalid()) return UINT32_MAX;
    for (u32 i = 0; i < 8; ++i) if (id == Id(i)) return i;
    throw std::logic_error("Unknown fixture identifier");
}
u32 Refs(CMwNod &node) { const auto refs = node.MwAddRef() - 1; node.MwRelease(); return refs; }
void Word(CClassicBufferMemory &buffer, u32 value) {
    const unsigned char bytes[]{static_cast<unsigned char>(value), static_cast<unsigned char>(value >> 8),
        static_cast<unsigned char>(value >> 16), static_cast<unsigned char>(value >> 24)};
    buffer.WriteAll(bytes, 4);
}
void Chunk(CPlugShaderApply &shader, u32 chunk, const std::vector<u32> &words, const u32 *visible = nullptr) {
    CClassicBufferMemory buffer;
    for (auto word : words) Word(buffer, word);
    if (visible) {
        const unsigned char bytes[]{static_cast<unsigned char>(*visible), static_cast<unsigned char>(*visible >> 8)};
        buffer.WriteAll(bytes, 2);
    }
    buffer.Reset(); CSystemArchiveNod archive; archive.SetArchiveBuffer(&buffer);
    Check(Codec::ReadChunk(archive, shader, chunk), "Fixture state comes from proven archive chunks");
}
void Seed(CPlugShaderApply &shader, const Codec::State &words) {
    Chunk(shader, 0x09002016u, {words[0], words[1], 0x3f800000u, UINT32_MAX}, &words[3]);
    Chunk(shader, 0x09004003u, {words.begin() + 4, words.begin() + 26});
    Chunk(shader, 0x09026008u, {words[26], words[27]});
    Chunk(shader, 0x09026004u, {words[28]});
    shader.Requirement().SetGeometryDeclarations(words[2]);
    Check(Codec::StateWords(shader) == words, "Exact native finalization input state");
}
void Legacy(CFuncShaderLayerUV &function, u32 index) {
    CClassicBufferMemory buffer;
    for (u32 word : {index, 0x3f800000u, 0u}) Word(buffer, word);
    buffer.Reset(); CSystemArchiveNod archive; archive.SetArchiveBuffer(&buffer);
    Check(TmnfFormat::FunctionShaderArchiveCodec::ReadChunk(archive, function, 0x05015002u), "Native legacy binding input");
}
struct Gpu : CPlugFileGPU {
    bool Compile(int, std::string *) override { throw std::logic_error("Unexpected compilation of ready native GPU"); }
    void State(u32 version, u32 inputs, u32 alpha, std::vector<CMwId> names) {
        PlugGpuGeometry geometry; geometry.inputs = inputs;
        Publish(version, {}, geometry, std::move(names)); outputAlphaTextureApplyIndex_ = alpha;
    }
};
std::function<int(CMwNod *&, CSystemFid *)> load;
struct Context {
    std::array<std::unique_ptr<Gpu>, 6> gpus;
    std::array<std::unique_ptr<CPlugBitmap>, 6> bitmaps;
    std::array<std::unique_ptr<CFuncShaderLayerUV>, 6> functions;
    std::unique_ptr<CFuncShaders> group = std::make_unique<CFuncShaders>();
    std::array<std::unique_ptr<CPlugShaderPass>, 3> passes;
    std::array<CSystemFidFile, 6> fids;
    std::unique_ptr<CPlugShaderApply> shader = std::make_unique<CPlugShaderApply>();
    std::array<CPlugBitmapApply *, 6> layers{};
    Context() {
        group->MwForceRef(100);
        for (unsigned i = 0; i < 6; ++i) {
            gpus[i] = std::make_unique<Gpu>(); gpus[i]->MwForceRef(100);
            bitmaps[i] = std::make_unique<CPlugBitmap>(); bitmaps[i]->MwForceRef(100);
            functions[i] = std::make_unique<CFuncShaderLayerUV>(); functions[i]->MwForceRef(100);
            functions[i]->SetLayerName(Names[i]); group->AddFuncShader(functions[i].get());
        }
        for (auto &pass : passes) { pass = std::make_unique<CPlugShaderPass>(); pass->MwForceRef(100); }
    }
    ~Context() {
        load = {}; shader.reset();
        for (auto &pass : passes) { Check(Refs(*pass) == 100, "Balanced portable pass ownership"); pass.reset(); }
        Check(Refs(*group) == 100, "Balanced root ownership"); group.reset();
        for (unsigned i = 0; i < 6; ++i)
            Check(Refs(*gpus[i]) == 100 && Refs(*bitmaps[i]) == 100 && Refs(*functions[i]) == 100,
                  "Balanced native GPU, bitmap and function ownership");
    }
    CFuncShader *Function(u32 id) const {
        if (!id) return nullptr;
        if (id == 7) return group.get();
        return functions.at(id - 1).get();
    }
    u32 Identity(const CFuncShader *node) const {
        for (u32 i = 0; i <= 7; ++i) if (Function(i) == node) return i;
        throw std::logic_error("Unknown function identity");
    }
};
void Finalize(Row &row) {
    const u32 np = row.Next(), nl = row.Next(), variant = row.Next(), present = row.Next();
    Context c; auto &shader = *c.shader;
    Codec::State state; for (auto &word : state) word = row.Next();
    for (u32 p = 0; p < np; ++p) {
        for (u32 stage = 0; stage < 2; ++stage) {
            const u32 i = p * 2 + stage, fid = row.Next(), version = row.Next(), inputs = row.Next(), alpha = row.Next(), count = row.Next();
            std::vector<CMwId> names;
            for (u32 j = 0; j < count; ++j) { names.push_back(Id(row.Next())); row.Next(); }
            c.gpus[i]->State(version, inputs, alpha, std::move(names));
            if (fid) c.passes[p]->SetSourceFid(stage, &c.fids.at(fid - 1));
            else if (present & (1u << i)) Check(c.passes[p]->SetFileGpu(stage, c.gpus[i].get()), "Initial native GPU binding");
        }
        shader.AddPass(c.passes[p].get()); c.passes[p]->AttachShader(nullptr, 0);
    }
    for (u32 i = 0; i < nl; ++i) {
        const u32 id = row.Next(), uv = row.Next(), owner = row.Next(), bitmapPresent = row.Next();
        MaterialRenderBitmapDefinition definition;
        definition.archivedFlags4c = row.Next(); definition.archivedFlags54 = row.Next();
        const u32 generated = row.Next(), imageFlags = row.Next(), kind = row.Next();
        if (generated) { definition.fileGen.emplace(); definition.fileGen->kind = kind; }
        auto image = std::make_shared<MaterialRenderImageDefinition>();
        image->nativeBlendFromOpacityEligible = (imageFlags & 0x1cu) >= 0x10u; definition.image = std::move(image);
        c.bitmaps[i]->SetReplayRenderDefinition(definition);
        c.layers[i] = shader.AddTextureApply(bitmapPresent ? c.bitmaps[i].get() : nullptr, 1, i % 3);
        c.layers[i]->SetSamplerName(Id(id));
        if (!owner) c.layers[i]->CreateBitmapAddress(nullptr, c.layers[i]->Bitmap(), i % 3);
        Check(c.layers[i]->UvState() == uv, "Native initial layer UV state");
    }
    for (auto &function : c.functions) Legacy(*function, row.Next());
    shader.SetFuncShader(c.Function(row.Next())); Seed(shader, state);
    std::vector<std::array<u32, 7>> loads;
    load = [&](CMwNod *&output, CSystemFid *fid) {
        u32 i = 0; while (i < c.fids.size() && fid != &c.fids[i]) ++i;
        if (i == c.fids.size()) throw std::logic_error("Unexpected FID");
        u32 skips = 0;
        for (u32 j = 0; j < 9; ++j) {
            Skip query(Id(j == 8 ? UINT32_MAX : j), Skip::EKind::ShaderPass, {});
            Params::GetCurrentParameters().GetParamValue(query); if (query.skip) skips |= 1u << j;
        }
        const auto &pass = *c.passes[i / 2];
        loads.push_back({i + 1, skips, static_cast<u32>(Params::ActiveScopeCount()),
            (PassCodec::RenderState(pass) >> 10) & 255u, pass.Shader() == &shader,
            shader.GetBitmapAdrToRenderCount(), shader.VisibleId()});
        output = (present & (1u << i)) ? c.gpus[i].get() : nullptr;
        return static_cast<int>(variant & 1u);
    };
    CSystemArchiveNod archive;
    Check(Codec::OnNodLoaded(archive, shader), "Qualified complete material finalization");
    for (auto word : Codec::StateWords(shader)) row.Eq(word, "Native finalized shader state");
    const u32 loadCount = row.Next(); Check(loads.size() == loadCount, "Native load count");
    for (u32 i = 0; i < loadCount; ++i) for (u32 j = 0; j < 7; ++j)
        row.Eq(i < loads.size() ? loads[i][j] : UINT32_MAX, "Native load order, sampler scope, attachment or pre-pruning state");
    const u32 count = row.Next(); Check(shader.GetBitmapAdrToRenderCount() == count, "Native surviving layer count");
    for (u32 i = 0; i < count; ++i) {
        const auto *layer = shader.GetLayer(i); const u32 identity = row.Next();
        Check(layer == c.layers.at(identity), "Native surviving layer identity and order");
        row.Eq(layer ? Number(layer->SamplerName()) : 99, "Native sampler reassignment");
        row.Eq(layer ? layer->UvState() : 99, "Native finalized layer UV");
        row.Eq(layer && layer->Shader() == &shader, "Native finalized layer owner");
    }
    row.Eq(c.Identity(shader.GetFuncShader()), "Native function-root pruning");
    const u32 children = row.Next(); Check(c.group->Count() == children, "Native surviving function count");
    for (u32 i = 0; i < children; ++i) row.Eq(i < c.group->Count() ? c.Identity(c.group->At(i)) : 99, "Native surviving function identity");
    for (u32 i = 0; i < 6; ++i) {
        Check(c.functions[i]->LayerName() == row.Text(), "Native post-pruning legacy name conversion");
        row.Eq(c.functions[i]->LegacyLayerIndex(), "Native retained legacy index");
        row.Eq(Refs(*c.functions[i]), "Native function ownership"); row.Eq(Refs(*c.bitmaps[i]), "Native bitmap ownership");
        row.Eq(Refs(*c.gpus[i]), "Native GPU ownership");
    }
    for (u32 p = 0; p < np; ++p) {
        row.Eq(c.passes[p]->Shader() == &shader, "Native final pass owner");
        row.Eq(PassCodec::RenderState(*c.passes[p]), "Native final pass state");
    }
    Check(Params::ActiveScopeCount() == 0, "Sampler load scopes unwound");
    Check(row.at == row.fields.size(), "Complete original finalization record consumed");
}
void Guards() {
    struct AlphaShader : CPlugShader {
        mutable unsigned queries = 0;
        std::array<u32, 2> Blending() const override { ++queries; return {4u, 5u}; }
    } alpha;
    alpha.Requirement() = TmnfFormat::ShaderRequirementArchiveCodec::Decode({0x6000u, 0u});
    alpha.ComputeRequireAlphaBlending();
    Check(alpha.queries == 0, "Base alpha requirement skips the virtual query when blending is disabled");
    alpha.Requirement() = TmnfFormat::ShaderRequirementArchiveCodec::Decode({0x6100u, 0u});
    alpha.ComputeRequireAlphaBlending();
    Check(alpha.queries == 1 && TmnfFormat::ShaderRequirementArchiveCodec::Encode(alpha.Requirement())[0] == 0x6100u,
          "Base alpha requirement uses the shader's virtual blend factors");
    CPlugShaderApply shader; auto bitmap = MakeMwNod<CPlugBitmap>(); auto pass = MakeMwNod<CPlugShaderPass>();
    shader.AddTextureApply(bitmap.Get(), 1, 0); shader.AddPass(pass.Get());
    bool rejected = false;
    try { shader.OnNodLoaded(); } catch (const std::logic_error &) { rejected = true; }
    Check(rejected, "Missing source metadata is not replaced with guessed defaults");
}
} // namespace

extern "C" int __wrap__ZN17CSystemArchiveNod11LoadFromFidERP6CMwNodP10CSystemFidNS_8EArchiveE(
        CMwNod *&output, CSystemFid *fid, CSystemArchiveNod::EArchive mode) {
    Check(mode == CSystemArchiveNod::Archive_Default && output == nullptr && bool(load), "Native load boundary");
    return load(output, fid);
}
int main(int argc, char **argv) {
    try {
        if (argc != 2) return 2;
        std::ifstream input(argv[1]); if (!input) return 2;
        std::string line;
        while (std::getline(input, line)) {
            if (line.empty() || line[0] == '#') continue;
            Row row(line); ++records; Check(row.fields.at(0) == "F", "Known native fixture row"); Finalize(row);
        }
        Check(records == 6144, "Complete native corpus"); Guards();
        std::cout << records << " native finalization records, " << checks << " checks, " << mismatches << " mismatches\n";
        return mismatches ? 1 : 0;
    } catch (const std::exception &error) { std::cerr << "record " << records << ": " << error.what() << '\n'; return 1; }
}
