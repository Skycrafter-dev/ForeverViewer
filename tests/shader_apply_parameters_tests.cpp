#include "engine/core/classic_buffer.h"
#include "engine/game/material_render_definition.h"
#include "engine/rendering/plug_bitmap.h"
#include "engine/rendering/plug_material_custom_parameters.h"
#include "engine/resources/plug_file_gpu.h"
#include "format/archive/system_archive_nod.h"
#include "format/materials/material_custom_shader_parameter_archive_codec.h"
#include "format/materials/shader_node_archive_codec.h"

#include <cstring>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <sstream>
#include <stdexcept>

namespace {
using Codec = TmnfFormat::ShaderNodeArchiveCodec;
using FlagCodec = TmnfFormat::MaterialCustomShaderParameterArchiveCodec;
using Params = CSystemFidParameters;
unsigned records = 0, checks = 0, mismatches = 0;
bool genericOnly = false;
void Check(bool okay, const char *message) {
    ++checks;
    if (!okay) { if (mismatches < 16) std::cerr << "record " << records << ": " << message << '\n'; ++mismatches; }
}
u32 Bits(float value) { u32 word; std::memcpy(&word, &value, 4); return word; }
float Float(u32 word) { float value; std::memcpy(&value, &word, 4); return value; }
u32 Refs(CMwNod &node) { const auto refs = node.MwAddRef() - 1u; node.MwRelease(); return refs; }
struct Row {
    std::vector<std::string> fields;
    std::size_t at = 2;
    explicit Row(const std::string &line) {
        std::istringstream input(line); std::string field;
        while (std::getline(input, field, '\t')) fields.push_back(field);
    }
    u32 Next() { return static_cast<u32>(std::stoul(fields.at(at++), nullptr, 16)); }
    void Eq(u32 actual) {
        const auto expected = Next();
        if (actual != expected && mismatches < 16)
            std::cerr << "field " << at - 1u << ": " << std::hex << actual << " != " << expected << std::dec << '\n';
        Check(actual == expected, "exact native trace word");
    }
    template <std::size_t N> std::array<u32, N> Words() {
        std::array<u32, N> result; for (auto &word : result) word = Next(); return result;
    }
};
std::map<u32, std::string> names;
std::map<u32, CMwId> ids;
CMwId Id(u32 number) { return number == UINT32_MAX ? CMwId{} : ids.at(number); }
u32 Number(const CMwId &id) {
    if (id.IsInvalid()) return UINT32_MAX;
    for (const auto &[number, known] : ids) if (known == id) return number;
    throw std::logic_error("Unknown fixture identifier");
}
constexpr const char *Parameters[]{"FillValue", "PreLightV", "Shadow", "ShadowMask", "Projector", "Opacity", "SpecIntens", "LightFromMap", "LightOcc"};
AssetAudience Audience() { return AssetAudience({AssetType::PlugShader, AssetType::PlugShaderPass, AssetType::PlugFileVHlsl, AssetType::PlugFileGPUP}); }
void Word(CClassicBufferMemory &buffer, u32 value) {
    const unsigned char bytes[]{static_cast<unsigned char>(value), static_cast<unsigned char>(value >> 8),
        static_cast<unsigned char>(value >> 16), static_cast<unsigned char>(value >> 24)};
    buffer.WriteAll(bytes, 4);
}
void Chunk(CPlugShaderApply &shader, u32 chunk, const std::vector<u32> &words, const u32 *visible = nullptr) {
    CClassicBufferMemory buffer; for (auto word : words) Word(buffer, word);
    if (visible) {
        const unsigned char bytes[]{static_cast<unsigned char>(*visible), static_cast<unsigned char>(*visible >> 8)};
        buffer.WriteAll(bytes, 2);
    }
    buffer.Reset(); CSystemArchiveNod archive; archive.SetArchiveBuffer(&buffer);
    Check(Codec::ReadChunk(archive, shader, chunk), "proven shader state input");
}
void Seed(CPlugShaderApply &shader, const Codec::State &words) {
    Chunk(shader, 0x09002016u, {words[0], words[1], 0x3f800000u, UINT32_MAX}, &words[3]);
    Chunk(shader, 0x09004003u, {words.begin() + 4, words.begin() + 26});
    Chunk(shader, 0x09026008u, {words[26], words[27]});
    Chunk(shader, 0x09026004u, {words[28]});
    shader.Requirement().SetGeometryDeclarations(words[2]);
    Check(Codec::StateWords(shader) == words, "exact original input state");
}
struct Device : CPlugMaterial {
    static void Set(u32 device) { s_SupportedDevice.device = static_cast<EPlugRenderDevice>(device); }
};
struct Gpu : CPlugFileGPU {
    u32 capabilities = 0;
    std::function<void(u32, bool)> observe;
    bool Compile(int, std::string *) override { throw std::logic_error("Unexpected GPU compilation"); }
    bool CanFidParameterize(const CMwId &id) const override {
        for (u32 i = 0; i < 9; ++i) if (id == CMwId::CreateFromLocalName(Parameters[i])) {
            const bool result = (capabilities & (1u << i)) != 0;
            if (observe) observe(i, result);
            return result;
        }
        throw std::logic_error("Unexpected capability query");
    }
    void State(u32 alpha, std::vector<CMwId> reflected) {
        PlugGpuGeometry geometry; geometry.inputs = 1u;
        Publish(0x200u, {}, geometry, std::move(reflected)); outputAlphaTextureApplyIndex_ = alpha;
    }
};
CPlugBitmap *DefaultBitmap(CPlugShaderApply &shader) {
    Gpu gpu; gpu.MwForceRef(100); gpu.State(0, {CMwId::CreateFromLocalName("Road")});
    CPlugShaderPass pass; pass.MwForceRef(100); pass.SetFileGpu(1, &gpu); shader.AddPass(&pass);
    Params incoming, collected; collected.SetInclusiveDefaultsOnly(); CFastBuffer<CMwNod::SManuallyLoadedFid> manual;
    shader.ApplyFidParameters(&incoming, &collected, manual);
    if (shader.GetLayer(0) == nullptr) throw std::logic_error("No native fallback bitmap");
    auto *bitmap = shader.GetLayer(0)->Bitmap(); shader.RemoveLayers(); shader.RemovePasses();
    return bitmap;
}
struct Layer : CPlugBitmapApply {
    void Seed(const std::array<u32, 11> &words, CPlugShaderApply &shader, CPlugBitmap *bitmap) {
        shader_ = words[1] ? &shader : nullptr; bitmap_ = bitmap;
        samplerName_ = Id(words[3]); samplerFlags_ = words[4]; borderColor_.value = words[5];
        mipMapLodBias_ = Float(words[6]); bumpEnvironmentScale_ = Float(words[7]); uvState_ = words[8];
        Check(words[2] == 1 && words[9] == 0, "native checker and null transform inputs");
        textureOperation_ = words[10];
    }
};
struct LayerArchive : CSystemArchiveNod {
    void DoNodPtr(CMwNod *&node) override { unsigned long dummy; ReadNatural(&dummy, 1, 0); node = new Layer; }
};
struct Context : CMwNod {
    struct Watched { CPlugBitmapApply *node; std::array<u32, 11> words; bool alive = true; };
    std::array<Gpu, 6> gpus;
    std::array<CPlugShaderPass, 3> passes;
    std::unique_ptr<CPlugShaderApply> shader = std::make_unique<CPlugShaderApply>();
    CPlugBitmap *checker = DefaultBitmap(*shader);
    std::vector<Watched> watched;
    std::vector<std::array<u32, 7>> trace;
    std::vector<std::array<u32, 14>> deleted;
    bool recording = false;
    Context() {
        for (auto &pass : passes) pass.MwForceRef(100);
        for (u32 i = 0; i < 6; ++i) {
            gpus[i].MwForceRef(100);
            gpus[i].observe = [&, i](u32 parameter, bool result) {
                if (!recording) return;
                const auto state = Codec::StateWords(*shader);
                trace.push_back({i, parameter, result, state[0], state[26], state[27], shader->GetBitmapAdrToRenderCount()});
                Register();
            };
        }
    }
    ~Context() {
        recording = false;
        for (auto &entry : watched) if (entry.alive) entry.node->MwSubDependant(this);
        shader.reset();
        for (auto &pass : passes) { pass.SetFileGpu(0, nullptr); pass.SetFileGpu(1, nullptr); Check(Refs(pass) == 100, "balanced pass references"); }
        for (auto &gpu : gpus) Check(Refs(gpu) == 100, "balanced GPU references");
    }
    u32 Token(CPlugBitmapApply *node) {
        for (u32 i = 0; i < watched.size(); ++i) if (watched[i].node == node && watched[i].alive) return i + 1;
        watched.push_back({node, {}}); node->MwAddDependant(this); return static_cast<u32>(watched.size());
    }
    std::array<u32, 11> State(CPlugBitmapApply *layer) {
        return {Token(layer), layer->Shader() == shader.get(), layer->Bitmap() == checker, Number(layer->SamplerName()),
            layer->SamplerFlags(), layer->BorderColor().value, Bits(layer->MipMapLodBias()), Bits(layer->BumpEnvironmentScale()),
            layer->UvState(), layer->TexCoordTransfo().has_value(), layer->TextureOperation()};
    }
    void Register() {
        for (u32 i = 0; i < shader->GetBitmapAdrToRenderCount(); ++i) {
            const auto words = State(shader->GetLayer(i)); watched[words[0] - 1].words = words;
        }
    }
    void MwIsKilled(CMwNod *node) override {
        for (auto &entry : watched) if (entry.node == node && entry.alive) {
            entry.alive = false;
            if (recording) {
                // Capability callbacks snapshot live layer fields immediately before pruning.
                std::array<u32, 14> event; std::copy(entry.words.begin(), entry.words.end(), event.begin());
                const auto state = Codec::StateWords(*shader);
                event[11] = shader->GetBitmapAdrToRenderCount(); event[12] = state[0]; event[13] = state[26];
                deleted.push_back(event);
            }
            return;
        }
        throw std::logic_error("Unknown deleted layer");
    }
};
void Apply(Row &row) {
    const u32 np = row.Next(), nl = row.Next(), variant = row.Next(), present = row.Next();
    const u32 device = row.Next(), quality = row.Next();
    const auto flags = row.Words<5>(); const auto values = row.Words<9>(); const auto input = row.Words<30>();
    Context c; auto &shader = *c.shader; Device::Set(device); CPlugShaderApply::s_ShadowQuality = quality;
    Check(row.Next() == nl, "initial layer count");
    std::vector<std::array<u32, 11>> initial;
    for (u32 i = 0; i < nl; ++i) initial.push_back(row.Words<11>());
    CClassicBufferMemory buffer; Word(buffer, nl); for (u32 i = 0; i < nl; ++i) Word(buffer, i);
    buffer.Reset(); LayerArchive archive; archive.SetArchiveBuffer(&buffer);
    Check(Codec::ReadChunk(archive, shader, 0x09026002u), "exclusive test layer adoption");
    for (u32 i = 0; i < nl; ++i) {
        static_cast<Layer *>(shader.GetLayer(i))->Seed(initial[i], shader, c.checker);
        Check(c.State(shader.GetLayer(i)) == initial[i], "exact original layer input");
    }
    for (u32 p = 0; p < np; ++p) {
        for (u32 stage = 0; stage < 2; ++stage) {
            const u32 index = p * 2 + stage;
            c.gpus[index].capabilities = row.Next(); const u32 alpha = row.Next(), count = row.Next();
            std::vector<CMwId> reflected; for (u32 i = 0; i < count; ++i) reflected.push_back(Id(row.Next()));
            c.gpus[index].State(alpha, std::move(reflected));
            if (present & (1u << index)) Check(c.passes[p].SetFileGpu(stage, &c.gpus[index]), "native GPU binding");
        }
        shader.AddPass(&c.passes[p]);
    }
    Seed(shader, input); c.Register();
    Params incoming, collected; collected.SetInclusiveDefaultsOnly();
    if (variant >= 16) incoming.AddParam(FlagCodec::Decode(flags));
    for (u32 i = 0; i < 9; ++i) if (values[i] != UINT32_MAX)
        incoming.AddParam(Params::SParam_Id(CMwId::CreateFromLocalName(Parameters[i]), values[i], Audience(), 0));
    CFastBuffer<CMwNod::SManuallyLoadedFid> manual; c.recording = true;
    if (genericOnly) shader.CPlugShaderGeneric::ApplyFidParameters(&incoming, &collected, manual);
    else shader.ApplyFidParameters(&incoming, &collected, manual);
    c.recording = false;
    for (auto word : Codec::StateWords(shader)) row.Eq(word);
    const u32 expectedLayers = row.Next(); Check(shader.GetBitmapAdrToRenderCount() == expectedLayers, "final native layer count");
    for (u32 i = 0; i < expectedLayers; ++i) {
        const auto expected = row.Words<11>();
        if (auto *layer = shader.GetLayer(i)) {
            const auto actual = c.State(layer);
            for (u32 j = 0; j < actual.size(); ++j) Check(actual[j] == expected[j], "native final layer state");
        }
    }
    row.Eq(Refs(*c.checker));
    const u32 traceCount = row.Next(); Check(c.trace.size() == traceCount, "exact capability call count");
    for (u32 i = 0; i < traceCount; ++i) {
        const auto expected = row.Words<7>();
        if (i < c.trace.size()) for (u32 j = 0; j < 7; ++j) Check(c.trace[i][j] == expected[j], "native capability call order and state");
    }
    const u32 deletedCount = row.Next(); Check(c.deleted.size() == deletedCount, "native layer deletion count");
    for (u32 i = 0; i < deletedCount; ++i) {
        const auto expected = row.Words<14>();
        if (i < c.deleted.size()) for (u32 j = 0; j < 14; ++j) Check(c.deleted[i][j] == expected[j], "native deletion order and pre-compaction state");
    }
    std::vector<u32> collectedWords;
    u32 count = 0;
    collected.VisitParameters([&](const Params::SParam &parameter) {
        ++count; collectedWords.push_back(static_cast<u32>(parameter.Category()));
        if (const auto *id = dynamic_cast<const Params::SParam_Id *>(&parameter)) {
            collectedWords.push_back(Number(id->id)); collectedWords.push_back(id->value);
            Check(!id->IsOptional() && id->MatchesAudience(Audience()), "native collected ID audience");
        } else if (const auto *value = dynamic_cast<const CPlugMaterialCustom::SParamShaderFlags *>(&parameter)) {
            const auto words = FlagCodec::Encode(*value); collectedWords.insert(collectedWords.end(), words.begin(), words.end());
        } else {
            const auto *functions = dynamic_cast<const CPlugMaterialCustom::SParamFuncShader *>(&parameter);
            Check(functions && functions->Fids().empty(), "native empty function parameter");
        }
    });
    row.Eq(count);
    if (!genericOnly) for (auto word : collectedWords) row.Eq(word);
    else row.at = row.fields.size();
    Check(manual.empty(), "no synthetic FID reports");
}
void Checker(Row &row) {
    row.Eq(CPlugShaderApply::s_ShadowQuality);
    auto first = std::make_unique<CPlugShaderApply>(); auto *bitmap = DefaultBitmap(*first);
    const auto *definition = bitmap->ReplayRenderDefinition();
    Check(definition != nullptr, "resolved fallback bitmap metadata");
    row.Eq(definition->archivedFlags4c); row.Eq(definition->archivedFlags50); row.Eq(*definition->archivedFlags54);
    const auto *image = bitmap->Image(); row.Eq(image->Width()); row.Eq(image->Height()); row.Eq(image->Depth());
    Check(row.Next() == 0x800du && image->Format() == CPlugFileImg::EFormat_RGB8, "original RGB8 format");
    row.Eq(definition->fileGen->kind); row.Eq(definition->fileGen->integerParameters.size()); row.Eq(definition->fileGen->integerParameters[0]);
    for (auto byte : image->PixelBytes()) row.Eq(byte);
    Check(image->PixelBytes().size() == 12 && definition->image->rgbaPixels.size() == 16, "native checker dimensions");
    Check(definition->image->nativeBlendFromOpacityEligible == false, "RGB8 opacity metadata");
    row.Eq(Refs(*bitmap)); auto second = std::make_unique<CPlugShaderApply>(); row.Eq(Refs(*bitmap));
    second->AddTextureApply(bitmap, 1, 0); row.Eq(Refs(*bitmap)); first.reset(); row.Eq(Refs(*bitmap));
    second->RemoveLayers(); row.Eq(Refs(*bitmap)); second.reset();
    // The final release removes dependants before destruction. Exercise a fresh
    // constructor instead of treating MwIsKilled as a reference-release signal.
    CPlugShaderApply fresh; row.Eq(Refs(*DefaultBitmap(fresh)) == 1u);
}
void Blending(Row &row) {
    const bool enabled = row.Next(); Context c; c.shader->AddTextureApply(c.checker, 1, 0);
    Seed(*c.shader, row.Words<30>()); c.shader->SetBlendFromOpacityMap(enabled);
    for (auto word : Codec::StateWords(*c.shader)) row.Eq(word);
}
void DefensiveCases() {
    for (u32 parameter : {5u, 8u}) for (u32 layers : {0u, 1u}) {
        Context c; c.gpus[1].State(0, layers ? std::vector<CMwId>{} : std::vector<CMwId>{Id(0)});
        c.gpus[1].capabilities = 1u << parameter;
        c.passes[0].SetFileGpu(1, &c.gpus[1]); c.shader->AddPass(&c.passes[0]);
        if (layers) c.shader->AddTextureApply(c.checker, 1, 0);
        Params incoming, collected; collected.SetInclusiveDefaultsOnly();
        incoming.AddParam(Params::SParam_Id(CMwId::CreateFromLocalName(Parameters[parameter]), 1, Audience(), 0));
        CFastBuffer<CMwNod::SManuallyLoadedFid> manual; bool rejected = false;
        try { c.shader->ApplyFidParameters(&incoming, &collected, manual); }
        catch (const std::logic_error &) { rejected = true; }
        Check(rejected, "reject native unsigned pruning underflow");
    }
}
}
int main(int argc, char **argv) {
    try {
        if (argc < 2 || argc > 3) throw std::runtime_error("Expected native fixture path and optional --generic-only");
        genericOnly = argc == 3 && std::string(argv[2]) == "--generic-only";
        std::ifstream input(argv[1]); if (!input) throw std::runtime_error("Cannot open fixture");
        std::vector<std::string> rows; std::string line;
        while (std::getline(input, line)) {
            if (line.empty() || line[0] == '#') continue;
            if (line[0] != 'N') { rows.push_back(line); continue; }
            Row row(line); const u32 number = std::stoul(row.fields[1], nullptr, 16); std::string value;
            for (std::size_t i = 0; i < row.fields[2].size(); i += 2)
                value.push_back(static_cast<char>(std::stoul(row.fields[2].substr(i, 2), nullptr, 16)));
            names[number] = value; ids[number] = CMwId::CreateFromLocalName(value.c_str());
        }
        for (const auto &entry : rows) {
            ++records; Row row(entry);
            if (entry[0] == 'A') Apply(row); else if (entry[0] == 'B') Checker(row); else if (entry[0] == 'S') Blending(row);
            else throw std::runtime_error("Unknown fixture record");
            Check(row.at == row.fields.size(), "complete fixture consumption");
        }
        if (!genericOnly) DefensiveCases();
        std::cout << records << " native Apply records, " << checks << " checks, " << mismatches << " mismatches.\n";
        return mismatches ? 1 : 0;
    } catch (const std::exception &error) { std::cerr << "record " << records << ": " << error.what() << '\n'; return 2; }
}
