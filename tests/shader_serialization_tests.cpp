#include "engine/core/classic_buffer.h"
#include "engine/core/func_shader.h"
#include "engine/rendering/plug_bitmap.h"
#include "engine/rendering/world_shader_sampler_cache.h"
#include "engine/resources/system_fid_file.h"
#include "engine/resources/plug_file_gpu.h"
#include "format/archive/system_archive_nod.h"
#include "format/materials/bitmap_sampler_archive_codec.h"
#include "format/materials/shader_node_archive_codec.h"
#include "format/materials/shader_pass_archive_codec.h"
#include "format/materials/function_shader_archive_codec.h"
#include "format/materials/shader_requirement_archive_codec.h"
#include <algorithm>
#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>

namespace {
using Codec = TmnfFormat::ShaderNodeArchiveCodec;
unsigned checks = 0, records = 0;
void Check(bool value, const char *message) { ++checks; if (!value) throw std::runtime_error(message); }
u32 Random(u32 &seed) { return seed = seed * 1664525u + 1013904223u; }
float Float(u32 word) { float value; std::memcpy(&value, &word, sizeof value); return value; }
void Word(CClassicBufferMemory &buffer, u32 value) {
    const unsigned char bytes[]{static_cast<unsigned char>(value), static_cast<unsigned char>(value >> 8u),
        static_cast<unsigned char>(value >> 16u), static_cast<unsigned char>(value >> 24u)};
    Check(buffer.WriteAll(bytes, 4u), "fixture word");
}
struct FixtureArchive : CSystemArchiveNod {
    CMwNod *child = nullptr;
    void DoNodPtr(CMwNod *&node) override {
        unsigned long token = 0u; ReadNatural(&token, 1u, 0);
        Check(Good() && token <= 1u, "fixture node"); node = token ? child : nullptr;
    }
};
void ShaderChunk(CPlugShaderApply &shader, u32 chunk, const u32 *words, std::size_t count) {
    CClassicBufferMemory bytes;
    for (std::size_t i = 0; i < count; ++i) Word(bytes, words[i]);
    bytes.Reset(); CSystemArchiveNod archive; archive.SetArchiveBuffer(&bytes);
    Check(Codec::ReadChunk(archive, shader, chunk), "fixture shader chunk");
}
void SamplerChunk(CPlugBitmapApply &layer, u32 chunk, CClassicBufferMemory &bytes, CMwNod *child = nullptr) {
    bytes.Reset(); FixtureArchive archive; archive.SetArchiveBuffer(&bytes); archive.child = child;
    Check(TmnfFormat::BitmapSamplerArchiveCodec::ReadChunk(archive, layer, chunk), "fixture sampler chunk");
}
std::unique_ptr<CPlugShaderApply> MakeShader(u32 n) {
    auto shader = std::make_unique<CPlugShaderApply>();
    if (n & 16u) {
        auto *child = new CPlugShaderApply;
        CClassicBufferMemory bytes;
        for (u32 word : {0u,0u,0u,6u,1u,0u,1u,0u,0u,0u}) Word(bytes, word);
        bytes.Reset(); FixtureArchive archive; archive.child = child; archive.SetArchiveBuffer(&bytes);
        Check(Codec::ReadChunk(archive, *shader, 0x0900200eu), "fixture custom graph");
    }
    u32 seed = n + 128u;
    CPlugBitmap *bitmap = nullptr;
    if (n % 4u) {
        bitmap = new CPlugBitmap;
        auto *image = new CPlugFileGen; image->GenPixels(1u, 1u, 4u, 0u, 1u); bitmap->SetImage(image);
    }
    for (u32 i = 0; i < n % 4u; ++i) {
        auto *layer = shader->AddTextureApply(bitmap, 1u + i, i);
        const u32 flags = Random(seed), border = Random(seed);
        const u32 bias = 0x3e000000u | (Random(seed) & 0x80ffffffu);
        const u32 bump = 0x3f000000u | (Random(seed) & 0x807fffffu);
        const u32 uv = (Random(seed) & 0xfff00000u) | ((n % 32u) << 15u) | (n % 24u) | ((n & 1u) ? 0x2000u : 0u);
        const u32 operation = (Random(seed) & 0xfff80000u) | (1u + i);
        CClassicBufferMemory sampler;
        for (u32 word : {3u,0xffffffffu,1u,flags,bias,border}) Word(sampler, word);
        SamplerChunk(*layer, 0x0907e008u, sampler, bitmap);
        // Border is not archived unless an address mode uses it.
        layer->SetBorderColorSM3(GxBGRAColor{border});
        layer->SetSamplerName(CMwId::CreateFromLocalName(i == 1u ? "Other" : "Layer"));
        CClassicBufferMemory address; Word(address, uv); Word(address, (uv >> 15u) & 31u);
        const unsigned char mask = ((n & 4u) ? 1u : 0u) | ((n & 8u) ? 2u : 0u);
        Check(address.WriteAll(&mask, 1u), "fixture transform mask");
        for (u32 j = 0u; j < 6u && (n & 4u); ++j) Word(address, 0x3f000000u | (Random(seed) & 0x807fffffu));
        for (u32 j = 0u; j < 16u && (n & 8u); ++j) Word(address, 0x3f000000u | (Random(seed) & 0x807fffffu));
        SamplerChunk(*layer, 0x09047007u, address);
        layer->SetTexCoordIndex((uv >> 15u) & 31u);
        layer->SetBumpEnvironmentScale(Float(bump));
        CClassicBufferMemory apply; Word(apply, operation); SamplerChunk(*layer, 0x09012004u, apply);
    }
    for (u32 i = 0; i < (n / 4u) % 3u; ++i) {
        auto *pass = new CPlugShaderPass;
        CClassicBufferMemory bytes; Word(bytes, Random(seed)); bytes.Reset();
        CSystemArchiveNod archive; archive.SetArchiveBuffer(&bytes);
        Check(TmnfFormat::ShaderPassArchiveCodec::ReadChunk(archive, *pass, 0x09067007u), "fixture pass state");
        shader->AddPass(pass);
        pass->SetSamplerSkips({CMwId::CreateFromLocalName("Layer"), CMwId::CreateFromLocalName("Other"), CMwId::CreateFromLocalName("Layer")});
    }
    if (n & 32u) {
        auto *function = new CFuncShaderLayerUV;
        CClassicBufferMemory phase; Word(phase, 0x40000000u); Word(phase, 0xbf000000u); phase.Reset();
        CSystemArchiveNod archive; archive.SetArchiveBuffer(&phase);
        Check(TmnfFormat::FunctionShaderArchiveCodec::ReadChunk(archive, *function, 0x0500b002u), "fixture function phase");
        function->SetInputId(CMwId::CreateFromLocalName("Layer"));
        const u32 signal = (n / 64u) % 10u;
        function->SetSignalType(signal); function->SetSignalModifiers((n & 64u) ? 0x100u : 0u);
        auto &words = function->Parameters(); words.fill(0u);
        if (signal == 3u || signal == 5u) {
            words[0] = 2u; words[1] = 3u; words[2] = 1u; words[4] = n & 7u; words[5] = signal == 3u ? n & 1u : 0u;
        } else for (auto &word : words) word = 0x3f000000u | (Random(seed) & 0x807fffffu);
        if (n & 256u) {
            auto *group = new CFuncShaders;
            CClassicBufferMemory children;
            for (u32 word : {2u,1u,1u}) Word(children, word);
            children.Reset(); FixtureArchive graph; graph.child = function; graph.SetArchiveBuffer(&children);
            Check(TmnfFormat::FunctionShaderArchiveCodec::ReadChunk(graph, *group, 0x05014000u), "fixture shared functions");
            shader->SetFuncShader(group);
        } else shader->SetFuncShader(function);
    }
    const u32 requirements = Random(seed), archiveFlags = Random(seed), geometry = Random(seed), visible = Random(seed);
    std::array<u32,22> material{};
    for (u32 i = 0; i < 21u; ++i) material[i] = 0x3f000000u | (Random(seed) & 0x807fffffu);
    material[21] = Random(seed) & 0x7ffu;
    const u32 apply[]{Random(seed) & 0x1fffffffu, Random(seed) & 0x7fffffu};
    const u32 constant = Random(seed);
    ShaderChunk(*shader, 0x09004003u, material.data(), material.size());
    ShaderChunk(*shader, 0x09026008u, apply, 2u); ShaderChunk(*shader, 0x09026004u, &constant, 1u);
    shader->Requirement() = TmnfFormat::ShaderRequirementArchiveCodec::Decode({requirements, archiveFlags});
    shader->Requirement().SetGeometryDeclarations(geometry); shader->SetArchiveFlags(archiveFlags); shader->SetVisibleId(visible);
    return shader;
}
void State(std::istream &row, const CPlugShaderApply &shader) {
    for (auto actual : Codec::StateWords(shader)) {
        u32 expected = 0; Check(bool(row >> expected), "state field");
        if (expected != actual) std::cerr << "state actual=" << std::hex << actual << " expected=" << expected << std::dec << '\n';
        Check(actual == expected, "original shader state");
    }
}
u32 Bits(float value) { u32 word; std::memcpy(&word, &value, sizeof word); return word; }
void Equal(std::istream &row, u32 actual) {
    u32 expected = 0u; Check(bool(row >> expected), "sampler fixture field");
    if (actual != expected) std::cerr << "sampler actual=" << std::hex << actual << " expected=" << expected << std::dec << '\n';
    Check(actual == expected, "original sampler cache result");
}
void Bytes(std::istream &row, const CClassicBufferMemory &bytes) {
    std::string expected; Check(bool(row >> expected), "archive fixture");
    if (expected.size() != bytes.GetActualSize() * 2u)
        std::cerr << "archive size actual=" << bytes.GetActualSize() << " expected=" << expected.size()/2u << '\n';
    for (std::size_t i = 0u; i < std::min<std::size_t>(bytes.GetActualSize(), expected.size()/2u); ++i) {
        const auto byte = std::stoul(expected.substr(i * 2u, 2u), nullptr, 16);
        if (bytes.Data()[i] != byte) std::cerr << "byte=" << i << " actual=" << unsigned(bytes.Data()[i]) << " expected=" << byte << '\n';
        Check(bytes.Data()[i] == byte, "original archive bytes");
    }
    Check(expected.size() == bytes.GetActualSize() * 2u, "original archive size");
}
u32 References(CMwNod &node) { const auto count = node.MwForceRef(0u); node.MwForceRef(count); return count; }
void Case(std::istream &row) {
    u32 n = 0; Check(bool(row >> n), "case number");
    auto shader = MakeShader(n); State(row, *shader);
    CSystemFidFile fid;
    if (n & 128u) fid.SetNod(shader.get());
    CClassicBufferMemory before, after, cloned;
    Check(Codec::WriteMemory(before, *shader), "write shader graph"); State(row, *shader);
    CMwNod *raw = shader.get(); Check(CSystemArchiveNod::Duplicate(raw, 0) == 1, "duplicate shader graph");
    std::unique_ptr<CPlugShaderApply> copy(dynamic_cast<CPlugShaderApply *>(raw));
    Check(copy != nullptr && copy.get() != shader.get(), "distinct duplicate root");
    Check(copy->fid == nullptr && References(*copy) == 0u, "unbound duplicate root");
    Check(!(n & 128u) || (shader->fid == &fid && fid.LoadedNode() == shader.get()), "source FID preserved");
    Check(Codec::WriteMemory(after, *shader) && Codec::WriteMemory(cloned, *copy), "write source and clone");
    Bytes(row, before); Bytes(row, after); Bytes(row, cloned); State(row, *copy);
    Check(copy->GetPassToRenderCount() == 0u, "no authored GPU omits the whole pass array");
    for (u32 i = 0; i < copy->GetBitmapAdrToRenderCount(); ++i) {
        auto *layer = copy->GetLayer(i); Check(layer->Shader() == copy.get() && References(*layer) == 0u, "raw-owned layer");
        Check(layer != shader->GetLayer(i) && layer->Bitmap() != shader->GetLayer(i)->Bitmap(), "deep sampler bitmap");
        Check(layer->Bitmap() == copy->GetLayer(0u)->Bitmap(), "bitmap aliases preserved");
    }
    if (n & 16u) {
        Check(copy->CustomShader(0u) == copy->CustomShader(2u), "custom aliases preserved");
        Check(copy->CustomShader(0u) != shader->CustomShader(0u) && References(*copy->CustomShader(0u)) == 2u, "custom deep ownership");
        Check(copy->CustomShaderCreationMask() == UINT32_MAX, "custom creation mask reset");
    }
    if (n & 32u) {
        Check(copy->GetFuncShader() != shader->GetFuncShader(), "deep function graph");
        if (n & 256u) {
            auto *group = dynamic_cast<CFuncShaders *>(copy->GetFuncShader());
            Check(group != nullptr && group->Count() == 2u && group->At(0u) == group->At(1u), "function aliases");
            Check(References(*group->At(0u)) == 2u, "function child ownership");
        }
    }
    fid.SetNod(nullptr);
    row >> std::ws; Check(row.eof(), "fixture fully consumed");
}
void CacheCases(const char *path) {
    std::ifstream input(path); Check(bool(input), "open sampler fixture");
    for (u32 n = 0u; n < 512u; ++n) {
        std::array<std::unique_ptr<CPlugShaderApply>,2> replacements, sources;
        for (u32 i = 0u; i < 2u; ++i) {
            replacements[i] = MakeShader(2u + 4u * ((n + i) % 80u));
            sources[i] = MakeShader(2u + 4u * ((n + i + 20u) % 80u));
            replacements[i]->MwForceRef(1u); sources[i]->MwForceRef(1u);
        }
        u32 seed = n + 789u;
        const u32 alpha = (Random(seed) & 0x18bfffffu) | ((n % 8u) << 24u);
        u32 secondary = Random(seed);
        secondary = n & 8u ? secondary | 0x80u : secondary & ~0x80u;
        const auto apply = [](CPlugShaderApply &shader, u32 alpha, u32 secondary) {
            const u32 fields[]{alpha,secondary}; ShaderChunk(shader, 0x09026008u, fields, 2u);
            shader.SetApplyField2(secondary);
        };
        apply(*sources[0], alpha, secondary); apply(*sources[1], alpha ^ 0x01400000u, secondary ^ 0x12345678u);
        CWorldShaderSamplerCache cache;
        cache.state = {(n & 16u) != 0u, static_cast<unsigned char>(n), (n & 32u) ? 4u : 0u};
        std::array<CPlugShaderApply *,5> seen{};
        for (u32 call = 0u; call < 6u; ++call) {
            ++records;
            const u32 ri = call == 4u, si = call == 5u;
            const u32 ti = (n & 1u) ^ (call == 2u), li = ((n >> 1u) & 1u) ^ (call == 3u);
            if (call == 1u) {
                apply(*sources[0], sources[0]->ApplyFields()[0] ^ 0x07000000u, sources[0]->ApplyFields()[1]);
                cache.state.overrideAlphaTest = !cache.state.overrideAlphaTest;
                cache.state.alphaReference ^= 0xffu; cache.state.renderFlags ^= 4u;
            }
            auto *result = cache.Get(*replacements[ri], ti, *sources[si], li);
            Check(result != nullptr, "native specialization available");
            const u32 token = call == 1u ? 1u : call ? call : 1u;
            if (call == 1u) Check(result == seen[0], "cache hit identity"); else seen[token-1u] = result;
            std::string line; Check(bool(std::getline(input, line)), "sampler fixture row");
            std::istringstream row(line); char tag; row >> tag >> std::hex; Check(tag == 'T', "sampler fixture tag");
            Equal(row, n); Equal(row, call); Equal(row, token); Equal(row, static_cast<u32>(cache.Size()));
            for (u32 i = 0u; i < 2u; ++i) { Equal(row, References(*sources[i])); Equal(row, References(*replacements[i])); }
            Equal(row, References(*result)); State(row, *result);
            Equal(row, result->GetBitmapAdrToRenderCount());
            for (u32 i = 0u; i < result->GetBitmapAdrToRenderCount(); ++i) {
                auto *layer = result->GetLayer(i);
                Equal(row, layer->SamplerFlags()); Equal(row, layer->BorderColor().value);
                Equal(row, Bits(layer->MipMapLodBias())); Equal(row, Bits(layer->BumpEnvironmentScale()));
                Equal(row, layer->UvState()); Equal(row, layer->TextureOperation());
                const u32 bitmap = layer->Bitmap() == sources[0]->GetLayer(0u)->Bitmap() ? 1u :
                    layer->Bitmap() == sources[1]->GetLayer(0u)->Bitmap() ? 2u : layer->Bitmap() ? 3u : 0u;
                Equal(row, bitmap);
                Equal(row, (layer->TexCoordTransfo() ? 1u : 0u) | (layer->TexCoordMatrix() ? 2u : 0u));
                if (layer->TexCoordTransfo()) for (float value : *layer->TexCoordTransfo()) Equal(row, Bits(value));
                if (layer->TexCoordMatrix()) for (float value : *layer->TexCoordMatrix()) Equal(row, Bits(value));
            }
            row >> std::ws; Check(row.eof(), "sampler fixture fully consumed");
        }
        cache.Clear(); Check(cache.Size() == 0u, "cache cleared");
        for (u32 i = 0u; i < 2u; ++i)
            Check(References(*sources[i]) == 1u && References(*replacements[i]) == 1u, "cache releases only owned roots");
    }
    input >> std::ws; Check(input.eof(), "sampler fixture fully consumed");
}
CMwId IdValue(u32 index) {
    CMwId id;
    using Kind = TmnfFormat::ArchiveIdentifierKind;
    const TmnfFormat::ArchiveIdentifierValue value = index < 3u
        ? TmnfFormat::ArchiveIdentifierValue{index == 1u ? Kind::TranslatedName : Kind::LocalName, 0u, index == 2u ? "Other" : "Layer"}
        : TmnfFormat::ArchiveIdentifierValue{index == 3u ? Kind::Number : index == 4u ? Kind::InternalName : Kind::Invalid, index == 3u ? 17u : 27u, {}};
    Check(TmnfFormat::CMwIdArchiveCodec::Materialize(value, id), "fixture identifier");
    return id;
}
struct SaveGpu : CPlugFileGPU {
    explicit SaveGpu(u32 stage) : CPlugFileGPU(stage ? 0x09077000u : 0x09074000u) {
        SetText("float4 main() { return 1; }\r\n");
        Publish(stage ? 0xffff0300u : 0xfffe0300u, {});
        MwForceRef(1u);
    }
    bool Compile(int, std::string *) override { return true; }
};
void GpuSaveCases(const char *path) {
    std::ifstream input(path); Check(bool(input), "open GPU save fixture");
    for (u32 n = 0u; n < 256u; ++n) {
        ++records;
        u32 seed = n + 1777u;
        SaveGpu vertex(0u), pixel(1u); std::array<SaveGpu *,2> gpus{&vertex,&pixel};
        for (u32 i = 0u; i < 2u; ++i) gpus[i]->SetRuntimeGenerated(((n >> (4u+i)) & 1u) != 0u);
        CSystemFid stale;
        CPlugShaderApply shader;
        const auto initial = Codec::StateWords(shader);
        for (u32 i = 0u; i < 3u; ++i) {
            auto *pass = new CPlugShaderPass;
            CClassicBufferMemory bytes; Word(bytes, Random(seed)); bytes.Reset();
            CSystemArchiveNod archive; archive.SetArchiveBuffer(&bytes);
            Check(TmnfFormat::ShaderPassArchiveCodec::ReadChunk(archive, *pass, 0x09067007u), "GPU fixture pass state");
            shader.AddPass(pass);
            std::vector<CMwId> skips;
            for (u32 j = 0u; j < 8u; ++j) skips.push_back(IdValue(j % 6u));
            pass->SetSamplerSkips(std::move(skips));
            for (u32 j = 0u; j < 2u; ++j) {
                if (i != 1u && (n & (1u << (j + (i == 2u ? 2u : 0u)))))
                    Check(pass->SetFileGpu(j, gpus[j]), "GPU fixture stage");
                pass->SetSourceFid(j, &stale);
                auto &fx = pass->FxState(j); fx.loads.resize(3u);
                for (u32 k = 0u; k < 3u; ++k) { fx.loads[k].name = IdValue((k+i+j)%6u); fx.loads[k].fields = Random(seed); }
                fx.values.resize(2u);
                for (auto &value : fx.values) for (auto &component : value)
                    component = Float(0x3f000000u | (Random(seed) & 0x807fffffu));
            }
        }
        shader.Requirement() = TmnfFormat::ShaderRequirementArchiveCodec::Decode({initial[0],initial[1]});
        shader.Requirement().SetGeometryDeclarations(initial[2]); shader.SetArchiveFlags(initial[1]); shader.SetVisibleId(initial[3]);
        CClassicBufferMemory bytes; Check(Codec::WriteMemory(bytes, shader), "write mixed GPU graph");
        std::string line; Check(bool(std::getline(input, line)), "GPU fixture row");
        std::istringstream row(line); char tag; row >> tag >> std::hex; Check(tag == 'G', "GPU fixture tag");
        Equal(row, n); Bytes(row, bytes);
        for (u32 i = 0u; i < 3u; ++i) for (u32 j = 0u; j < 2u; ++j)
            Equal(row, shader.GetPassToRender(i)->SourceFid(j) == &stale);
        row >> std::ws; Check(row.eof(), "GPU fixture fully consumed");
    }
    input >> std::ws; Check(input.eof(), "GPU fixture fully consumed");
}
void IntegrationAndRejections() {
    auto source = MakeShader(2u), replacement = MakeShader(6u);
    source->MwForceRef(1u); replacement->MwForceRef(1u);
    for (u32 i = 0u; i < source->GetBitmapAdrToRenderCount(); ++i) {
        source->GetLayer(i)->SetGenerateUV(0u, false); source->GetLayer(i)->SetTexCoordIndex(0u);
    }
    source->Requirement() = TmnfFormat::ShaderRequirementArchiveCodec::Decode({0x80u,0u});
    CWorldShaderSamplerCache cache;
    CPlugShader::SWorldRenderContext context;
    context.overrides.fill(replacement.get()); context.alphaSamplerIndex = 0u; context.samplerCache = &cache;
    context.tweakSampler = [](CPlugShader *, u32, CPlugShader *, u32) -> CPlugShader * {
        throw std::runtime_error("real sampler cache must not use the callback fallback");
    };
    CPlugShader *selected = nullptr; std::string error;
    Check(source->PrepareWorldShader(context, true, selected, &error) && error.empty(), "real cache selection integration");
    auto *specialized = dynamic_cast<CPlugShaderApply *>(selected);
    Check(specialized && specialized != replacement.get() && specialized->GetLayer(0u)->Bitmap() == source->GetLayer(0u)->Bitmap(), "selection specialized source bitmap");
    Check(cache.Size() == 1u && source->PrepareWorldShader(context, true, selected, &error) && selected == specialized, "selection cache hit");
    Check(cache.Get(*replacement, 99u, *source, 0u) == nullptr && cache.Size() == 1u, "invalid slot is not cached");
    cache.Clear();
    auto cycle = MakeMwNod<CFuncShaders>(); cycle->AddFuncShader(cycle.Get());
    replacement->SetFuncShader(cycle.Get());
    CClassicBufferMemory bytes; Word(bytes, 0x12345678u);
    Check(!Codec::WriteMemory(bytes, *replacement) && bytes.GetActualSize() == 4u, "cycle rejected before output publication");
    Check(cache.Get(*replacement, 0u, *source, 0u) == nullptr && cache.Size() == 0u && References(*replacement) == 1u, "failed clone not cached or aliased");
    cycle->SubFuncShader(0u); replacement->SetFuncShader(nullptr);
    CMwNod *raw = replacement.get();
    Check(CSystemArchiveNod::Duplicate(raw, 1) == 0 && raw == replacement.get(), "unsupported duplicate branch unchanged");
    CPlugShaderGeneric unsupported; raw = &unsupported;
    Check(CSystemArchiveNod::Duplicate(raw, 0) == 0 && raw == &unsupported, "abstract shader clone rejected");
    replacement->SetDirty(0, 0);
    const auto fields = replacement->ApplyFields();
    replacement->SetAlphaCmpPass((fields[0] >> 24u) & 7u, static_cast<unsigned char>(fields[0] >> 14u));
    Check(replacement->ApplyFields() == fields && replacement->IsDirty() && replacement->IsVisionDirty(), "same alpha test still dirties shader");
}
}
int main(int argc, char **argv) {
    try {
        Check(argc == 4, "fixture arguments"); std::ifstream input(argv[1]); Check(bool(input), "open fixture");
        std::string line;
        while (std::getline(input, line)) {
            if (line.empty() || line[0] == '#') continue;
            ++records; std::istringstream row(line); char tag; row >> tag >> std::hex;
            Check(tag == 'P', "fixture tag"); Case(row);
        }
        Check(records == 640u, "fixture records");
        CacheCases(argv[2]);
        GpuSaveCases(argv[3]);
        IntegrationAndRejections();
        std::cout << records << " original serialization cases; " << checks << " checks\n";
    } catch (const std::exception &error) {
        std::cerr << "record=" << records << ": " << error.what() << '\n'; return 1;
    }
}
