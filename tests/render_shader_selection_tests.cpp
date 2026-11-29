#include "engine/core/classic_buffer.h"
#include "engine/rendering/plug_bitmap.h"
#include "engine/rendering/plug_shader.h"
#include "engine/rendering/plug_material_custom_parameters.h"
#include "engine/resources/plug_file_gpu.h"
#include "engine/resources/system_fid_file.h"
#include "format/archive/system_archive_nod.h"
#include "format/materials/shader_node_archive_codec.h"
#include "format/materials/shader_requirement_archive_codec.h"
#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>

namespace {
using Codec = TmnfFormat::ShaderNodeArchiveCodec;
unsigned checks = 0, records = 0;
using Params = CSystemFidParameters;
std::function<int(CMwNod *&, CSystemFid *)> load;
void Check(bool condition, const char *message) { ++checks; if (!condition) throw std::runtime_error(message); }
u32 Bits(float value) { u32 result; std::memcpy(&result, &value, 4); return result; }
float Float(u32 value) { float result; std::memcpy(&result, &value, 4); return result; }
void Word(CClassicBufferMemory &bytes, u32 value) {
    const unsigned char wire[]{static_cast<unsigned char>(value), static_cast<unsigned char>(value >> 8u),
        static_cast<unsigned char>(value >> 16u), static_cast<unsigned char>(value >> 24u)};
    Check(bytes.WriteAll(wire, 4), "archive fixture write");
}
struct Row {
    std::istringstream input;
    char tag;
    explicit Row(const std::string &line) : input(line) { input >> tag >> std::hex; }
    u32 Next() { u32 value; Check(bool(input >> value), "selection fixture field"); return value; }
    u32 field = 0;
    void Equal(u32 actual) {
        const u32 expected = Next();
        ++field;
        if (actual != expected) std::cerr << "record=" << records << " field=" << field << " actual=" << std::hex << actual << " expected=" << expected << std::dec << '\n';
        Check(actual == expected, "original shader selection state");
    }
};
struct Gpu : CPlugFileGPU {
    explicit Gpu(u32 index) : CPlugFileGPU(0x09077000u) { outputAlphaTextureApplyIndex_ = index; MwForceRef(100); }
    bool Compile(int, std::string *) override { Publish(0xffff0300u, {}); return true; }
};
struct Image : CPlugFileImg { using CPlugFileImg::SetNativeLayout; };
struct Bitmap : CPlugBitmap { using CPlugBitmap::SetNativeFlags; };
u32 References(CMwNod &node) { const auto count = node.MwAddRef(); node.MwRelease(); return count - 1u; }
CMwId ParameterId(u32 key) {
    constexpr const char *names[]{"Opacity", "SpecIntens", "LightFromMap", "PlaneDToAlpha", "TweakVInputUsage", "PreLightGen", "DifferentLayer"};
    if (key >= 100u && key <= 106u) return CMwId::CreateFromLocalName(names[key - 100u]);
    return CMwId::CreateFromLocalName(key == 150u ? "SelectionOuter" : "SelectionSource");
}
u32 ParameterKey(const CMwId &id) {
    for (u32 key : {100u,101u,102u,103u,104u,105u,106u,150u,151u}) if (id == ParameterId(key)) return key;
    throw std::runtime_error("unexpected parameter ID");
}
struct CapabilityGpu : Gpu {
    u32 index, support;
    u32 &trace;
    CapabilityGpu(u32 index, u32 support, u32 &trace) : Gpu(0), index(index), support(support), trace(trace) {}
    bool CanFidParameterize(const CMwId &id) const override {
        const u32 key = ParameterKey(id); Check(key >= 100 && key < 104, "custom path capability ID");
        trace = (trace << 4u) | ((index + 1u) * 4u + key - 100u);
        return (support & (1u << index)) != 0u;
    }
};
void Generic(CPlugShaderApply &shader, u32 flags, const u32 *color = nullptr) {
    auto words = Codec::StateWords(shader); words[25] = flags;
    if (color) std::copy_n(color, 3, words.begin() + 15);
    CClassicBufferMemory bytes; for (u32 i = 4; i < 26; ++i) Word(bytes, words[i]);
    bytes.Reset(); CSystemArchiveNod archive; archive.SetArchiveBuffer(&bytes);
    Check(Codec::ReadChunk(archive, shader, 0x09004003u), "generic fixture state");
}
struct Context {
    std::array<std::unique_ptr<CPlugShader>, 8> nodes;
    std::array<std::unique_ptr<Image>, 2> images;
    std::array<std::unique_ptr<Bitmap>, 2> bitmaps;
    std::unique_ptr<CPlugShaderPass> pass;
    Gpu gpu;
    explicit Context(const std::array<u32, 32> &in) : gpu(in[23]) {
        for (u32 i = 0; i < nodes.size(); ++i) {
            if (i || in[9]) nodes[i] = std::make_unique<CPlugShaderApply>();
            else nodes[i] = std::make_unique<CPlugShader>();
            nodes[i]->MwForceRef(100);
            nodes[i]->Requirement() = TmnfFormat::ShaderRequirementArchiveCodec::Decode({0u, 0u});
            nodes[i]->SetArchiveFlags(0u);
        }
        auto &source = *nodes[0];
        if (in[15]) {
            pass = std::make_unique<CPlugShaderPass>(); pass->MwForceRef(100);
            if (in[15] & 1u) Check(pass->SetFileGpu(0, &gpu), "vertex fixture GPU");
            if (in[15] & 2u) Check(pass->SetFileGpu(1, &gpu), "pixel fixture GPU");
            source.AddPass(pass.get());
        }
        if (auto *apply = dynamic_cast<CPlugShaderApply *>(&source)) for (u32 i = 0; i < in[16]; ++i) {
            images[i] = std::make_unique<Image>(); images[i]->MwForceRef(100);
            auto layout = images[i]->NativeLayout(); layout.flags = in[19 + i * 2]; images[i]->SetNativeLayout(layout);
            bitmaps[i] = std::make_unique<Bitmap>(); bitmaps[i]->MwForceRef(100); bitmaps[i]->SetImage(images[i].get());
            apply->AddTextureApply(bitmaps[i].get(), 0u, in[17 + i]);
            bitmaps[i]->SetNativeFlags({0u, in[20 + i * 2], 0u});
        }
        Generic(*static_cast<CPlugShaderApply *>(nodes[1].get()), in[25], in.data() + 28);
        for (u32 i = 2; i < 5; ++i) Generic(*static_cast<CPlugShaderApply *>(nodes[i].get()), in[26]);
    }
    ~Context() { nodes[0].reset(); pass.reset(); for (auto &bitmap : bitmaps) bitmap.reset(); }
    u32 Token(const CPlugShader *shader) const {
        if (!shader) return 0;
        for (u32 i = 0; i < nodes.size(); ++i) if (nodes[i].get() == shader) return i + 1;
        throw std::runtime_error("unknown selected shader");
    }
};
struct CustomArchive : CSystemArchiveNod {
    Context &context;
    explicit CustomArchive(Context &context) : context(context) {}
    void DoNodPtr(CMwNod *&node) override {
        unsigned long id = 0; ReadNatural(&id, 1, 0); Check(Good() && id <= 8, "custom fixture token");
        node = id ? context.nodes[id - 1].get() : nullptr;
    }
};
void NativeCase(Row &row) {
    row.Next(); std::array<u32, 32> in{}; for (auto &word : in) word = row.Next();
    Context context(in); auto &source = *context.nodes[0];
    if (in[10]) {
        CClassicBufferMemory bytes;
        for (u32 word : {0u, 0u, 0u, 6u}) Word(bytes, word);
        for (u32 i = 0; i < 6; ++i) Word(bytes, in[12] & (1u << i) ? 6u + i % 3u : 0u);
        bytes.Reset(); CustomArchive archive(context); archive.SetArchiveBuffer(&bytes);
        Check(Codec::ReadChunk(archive, *static_cast<CPlugShaderApply *>(&source), 0x0900200eu), "custom fixture graph");
        // The parent chunk clears passes before reading custom references.
        if (context.pass) source.AddPass(context.pass.get());
        if (in[11] != UINT32_MAX) for (u32 path = 2; path < 6; ++path) source.ShaderCustomCreate(path);
    }
    source.Requirement() = TmnfFormat::ShaderRequirementArchiveCodec::Decode({in[8], in[7]});
    source.SetArchiveFlags(in[7]);
    CPlugShader::SWorldRenderContext state;
    for (u32 i = 0; i < 4; ++i) state.overrides[i] = in[13] & (1u << i) ? context.nodes[1 + i].get() : nullptr;
    if (!in[2]) state.overrides[0] = nullptr;
    state.renderPath = static_cast<std::int32_t>(in[0]); state.requireCustom = in[14];
    state.shadowCastersOnly = in[5]; state.vertexProgramOverride = in[24] ? context.nodes[6].get() : nullptr;
    state.alphaSamplerIndex = in[31]; state.inheritEmissive = in[27]; state.callbackArgument = in[4];
    u32 calls = 0, callbackSource = 0, callbackArgument = 0;
    std::array<u32, 5> samplerTrace{};
    if (row.tag == 'T') state.tweakSampler = [&](CPlugShader *replacement, u32 index, CPlugShader *shader, u32 slot) {
        ++samplerTrace[0]; samplerTrace[1] = context.Token(replacement); samplerTrace[2] = index;
        samplerTrace[3] = context.Token(shader); samplerTrace[4] = slot;
        if (in[1] & 4u) {
            auto &initial = *static_cast<CPlugShaderApply *>(context.nodes[1].get());
            const auto &color = initial.Material().emissiveColor;
            const u32 changed[]{Bits(color.x) ^ 0x00800000u, Bits(color.y) ^ 0x00800000u, Bits(color.z) ^ 0x00800000u};
            Generic(initial, initial.MaterialFlags(), changed);
        }
        return in[1] & 1u ? context.nodes[5].get() : nullptr;
    };
    if (in[3]) state.callback = [&](CPlugShader *shader, std::uintptr_t argument) {
        ++calls; callbackSource = context.Token(shader); callbackArgument = argument;
        return in[3] == 2 ? context.nodes[7].get() : nullptr;
    };
    CPlugShader *selected = nullptr; std::string error;
    row.Equal(source.PrepareWorldShader(state, in[6], selected, &error));
    Check(error.empty(), "qualified native selection needs no unsupported producer");
    row.Equal(1u); row.Equal(context.Token(selected)); row.Equal(calls); row.Equal(callbackSource); row.Equal(callbackArgument);
    row.Equal(source.HasCustomShaders()); row.Equal(source.CustomShaderCreationMask());
    if (row.tag == 'T') for (u32 word : samplerTrace) row.Equal(word);
    for (const auto &node : context.nodes) {
        const auto flags = TmnfFormat::ShaderRequirementArchiveCodec::Encode(node->Requirement());
        row.Equal(flags[0]); row.Equal(node->ArchiveFlags());
        const auto *generic = dynamic_cast<const CPlugShaderGeneric *>(node.get());
        row.Equal(generic ? generic->MaterialFlags() : 0u);
        row.Equal(generic ? Bits(generic->Material().emissiveColor.x) : 0u);
        row.Equal(generic ? Bits(generic->Material().emissiveColor.y) : 0u);
        row.Equal(generic ? Bits(generic->Material().emissiveColor.z) : 0u);
    }
    std::string trailing; Check(!(row.input >> trailing), "complete selection fixture");
}
void EmissiveCase(Row &row) {
    row.Next(); std::array<u32, 10> in{}; for (auto &word : in) word = row.Next();
    const GmVec3 color{Float(in[7]), Float(in[8]), Float(in[9])};
    CPlugShaderApply shader; Generic(shader, in[1], in.data() + 4);
    shader.Requirement() = TmnfFormat::ShaderRequirementArchiveCodec::Decode({in[0], 0u});
    const bool equal = row.Next() != 0u;
    shader.SetEmissive(static_cast<int>(in[2]), color, static_cast<int>(in[3]));
    row.Equal(TmnfFormat::ShaderRequirementArchiveCodec::Encode(shader.Requirement())[0]);
    row.Equal(shader.MaterialFlags());
    row.Equal(Bits(shader.Material().emissiveColor.x));
    row.Equal(Bits(shader.Material().emissiveColor.y));
    row.Equal(Bits(shader.Material().emissiveColor.z));
    CPlugShaderApply probe; Generic(probe, 0x20u, in.data() + 4);
    probe.Requirement() = TmnfFormat::ShaderRequirementArchiveCodec::Decode({0u, 0u});
    probe.SetEmissive(1, color, 0);
    Check((TmnfFormat::ShaderRequirementArchiveCodec::Encode(probe.Requirement())[0] == 0u) == equal,
          "original relative emissive comparison");
    std::string trailing; Check(!(row.input >> trailing), "complete emissive fixture");
}
void CustomCreateCase(Row &row) {
    row.Next(); std::array<u32, 16> in{}; for (auto &word : in) word = row.Next();
    std::array<u32, 32> initial{}; initial[9] = 1;
    CSystemFidFile fids[3]; CSystemFid wrongClass;
    for (auto &fid : fids) fid.MwForceRef(100); wrongClass.MwForceRef(100);
    u32 capabilityTrace = 0;
    CapabilityGpu vertex(0, in[8], capabilityTrace), pixel(1, in[8], capabilityTrace);
    CPlugShaderPass passes[2]; for (auto &pass : passes) pass.MwForceRef(100);
    Bitmap bitmap; bitmap.MwForceRef(100);
    Context context(initial); auto &source = *static_cast<CPlugShaderApply *>(context.nodes[0].get());
    if (in[1]) {
        CClassicBufferMemory bytes; for (u32 word : {0u,0u,0u,6u}) Word(bytes, word);
        for (u32 i = 0; i < 6; ++i) Word(bytes, i == in[0] ? 2u : 0u);
        bytes.Reset(); CustomArchive archive(context); archive.SetArchiveBuffer(&bytes);
        Check(Codec::ReadChunk(archive, source, 0x0900200eu), "initial custom-create graph");
    }
    source.fid = in[2] ? &fids[0] : nullptr; source.SetVisibleId(in[9] ? 0x1000u : 0u);
    const AssetAudience audience({AssetType::PlugShader, AssetType::PlugShaderPass, AssetType::PlugFileVHlsl, AssetType::PlugFileGPUP});
    const auto add = [&](Params &params, u32 key, u32 value) { params.AddParam(Params::SParam_Id(ParameterId(key), value, audience, 0)); };
    if (in[13]) { add(fids[0].Parameters(), 100, 77); add(fids[0].Parameters(), 151, 51); }
    Params outer; add(outer, 100, 88); add(outer, 150, 50);
    if (in[7] & 1u) Check(passes[0].SetFileGpu(0, &vertex), "custom vertex fixture");
    if (in[7] & 2u) Check(passes[0].SetFileGpu(1, &pixel), "custom pixel fixture");
    for (u32 i = 0; i < in[6]; ++i) source.AddPass(&passes[i]);
    if (in[4]) {
        bitmap.fid = in[4] == 1u ? nullptr : in[4] == 2u ? &wrongClass : &fids[2];
        source.AddTextureApply(&bitmap, 0, in[5])->SetSamplerName(ParameterId(in[14] ? 105u : 106u));
    }
    const auto fidToken = [&](const CSystemFid *fid) -> u32 {
        if (!fid) return 0; for (u32 i = 0; i < 3; ++i) if (fid == &fids[i]) return i + 1;
        throw std::runtime_error("unexpected load FID");
    };
    u32 calls = 0, requested = 0, depth = 0; std::array<u32, 7> seen{};
    std::vector<std::array<u32, 3>> parameters;
    load = [&](CMwNod *&output, CSystemFid *fid) {
        ++calls; requested = fidToken(fid); depth = Params::ActiveScopeCount();
        seen = {source.CustomShaderCreationMask(), context.Token(source.CustomShader(in[0])),
            References(source), References(*context.nodes[1]), References(*context.nodes[2]), References(wrongClass), depth};
        Params::GetCurrentParameters().VisitParameters([&](const auto &parameter) {
            if (const auto *id = dynamic_cast<const Params::SParam_Id *>(&parameter))
                parameters.push_back({2u, ParameterKey(id->id), static_cast<u32>(id->value)});
            else if (const auto *texture = dynamic_cast<const CPlugMaterialCustom::SBitmap *>(&parameter))
                parameters.push_back({0u, ParameterKey(texture->samplerId), fidToken(texture->bitmapFid)});
            else Check(false, "unexpected custom-create parameter category");
        });
        output = in[11] < 3 ? (in[11] ? context.nodes[in[11]].get() : nullptr) : in[11] == 3 ? &source : static_cast<CMwNod *>(&wrongClass);
        return in[10];
    };
    std::optional<Params::Scope> scope; if (in[12]) scope.emplace(outer, 1);
    source.ShaderCustomCreate(in[0], in[3] ? &fids[1] : nullptr);
    row.Equal(calls); row.Equal(requested); row.Equal(depth); row.Equal(capabilityTrace);
    for (u32 word : seen) row.Equal(word);
    row.Equal(parameters.size()); for (const auto &parameter : parameters) for (u32 word : parameter) row.Equal(word);
    row.Equal(source.HasCustomShaders()); row.Equal(source.CustomShaderCreationMask());
    for (u32 i = 0; i < 6; ++i) row.Equal(context.Token(source.CustomShader(i)));
    for (u32 i = 0; i < 3; ++i) row.Equal(References(*context.nodes[i]));
    row.Equal(References(wrongClass)); row.Equal(Params::ActiveScopeCount());
    if (in[12]) Check(Params::GetCurrentParameters().GetParamIdValue(ParameterId(100)) == 88u, "outer scope restored");
    scope.reset(); source.fid = nullptr; bitmap.fid = nullptr; context.nodes[0].reset(); load = {};
    row.Equal(References(*context.nodes[1])); row.Equal(References(*context.nodes[2])); row.Equal(References(wrongClass));
    std::string trailing; Check(!(row.input >> trailing), "complete custom-create fixture");
}
void DefensiveCases() {
    CPlugShaderApply source, replacement; source.MwForceRef(100); replacement.MwForceRef(100);
    CPlugShader::SWorldRenderContext state; state.overrides.fill(&replacement);
    CPlugShader *selected = nullptr; std::string error;
    for (int path : {-2, 6, 31, 32}) {
        state.renderPath = path;
        Check(!source.PrepareWorldShader(state, true, selected, &error) && !error.empty() && selected == &replacement,
              "invalid custom path rejected without out-of-bounds access");
    }
    bool rejected = false; try { source.ShaderCustomCreate(6); } catch (const std::invalid_argument &) { rejected = true; }
    Check(rejected && !source.HasCustomShaders(), "invalid custom creation leaves graph unchanged");
    state = {}; state.overrides.fill(&replacement); state.alphaSamplerIndex = 0;
    Image image; image.MwForceRef(100); auto layout = image.NativeLayout(); layout.flags = 0x10; image.SetNativeLayout(layout);
    Bitmap bitmap; bitmap.MwForceRef(100); bitmap.SetImage(&image); source.AddTextureApply(&bitmap, 0, 0);
    source.Requirement() = TmnfFormat::ShaderRequirementArchiveCodec::Decode({0x80u, 0u});
    Check(!source.PrepareWorldShader(state, true, selected, &error) && !error.empty() && selected == &replacement,
          "missing sampler producer fails explicitly");
    source.RemoveTextureApplys();
    CSystemFidFile fid; u32 trace = 0; CapabilityGpu vertex(0, 3, trace), pixel(1, 3, trace);
    CPlugShaderPass pass; pass.MwForceRef(100);
    Check(pass.SetFileGpu(0, &vertex) && pass.SetFileGpu(1, &pixel), "throwing-load GPU setup");
    source.AddPass(&pass); source.fid = &fid;
    load = [&](CMwNod *&, CSystemFid *) -> int { Check(Params::ActiveScopeCount() == 1u, "throwing load has native scope"); throw std::runtime_error("load exception"); };
    bool threw = false; try { source.ShaderCustomCreate(2); } catch (const std::runtime_error &) { threw = true; }
    Check(threw && Params::ActiveScopeCount() == 0u && source.CustomShader(2) == nullptr &&
          source.CustomShaderCreationMask() == (UINT32_MAX & ~4u), "exception restores scope and preserves the cleared attempt bit");
    state = {}; state.overrides[0] = &replacement; state.renderPath = 2; state.requireCustom = true;
    Check(!source.PrepareWorldShader(state, true, selected, &error) && selected == nullptr && error.empty(),
          "cleared attempt bit prevents another custom load");
    source.fid = nullptr; source.RemovePasses(); load = {};
}
}
extern "C" int __wrap__ZN17CSystemArchiveNod11LoadFromFidERP6CMwNodP10CSystemFidNS_8EArchiveE(
        CMwNod *&output, CSystemFid *fid, CSystemArchiveNod::EArchive mode) {
    Check(mode == CSystemArchiveNod::Archive_Default && bool(load), "qualified raw file-load endpoint");
    return load(output, fid);
}
int main(int argc, char **argv) {
    try {
        Check(argc == 2, "selection fixture path"); std::ifstream input(argv[1]); Check(bool(input), "selection fixture open");
        std::string line;
        while (std::getline(input, line)) {
            if (line.empty() || line.front() == '#') continue;
            ++records; Row row(line);
            if (row.tag == 'S' || row.tag == 'T') NativeCase(row);
            else if (row.tag == 'E') EmissiveCase(row);
            else if (row.tag == 'C') CustomCreateCase(row);
            else Check(false, "unknown selection fixture tag");
        }
        Check(records == 43008, "selection fixture extent");
        DefensiveCases();
        std::cout << records << " original selection traces; " << checks << " exact checks\n"; return 0;
    } catch (const std::exception &error) { std::cerr << "record=" << records << ' ' << error.what() << '\n'; return 1; }
}
