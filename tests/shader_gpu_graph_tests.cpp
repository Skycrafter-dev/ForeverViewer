#include "engine/rendering/plug_bitmap.h"
#include "engine/rendering/plug_material_custom_parameters.h"
#include "engine/rendering/plug_shader.h"
#include "engine/resources/plug_file_gpu.h"
#include "engine/resources/system_engine.h"
#include "engine/resources/system_fid_file.h"
#include "engine/resources/system_fids.h"
#include "engine/resources/system_manager_file.h"
#include "format/materials/material_custom_shader_parameter_archive_codec.h"
#include "format/materials/shader_node_archive_codec.h"
#include "format/materials/shader_pass_archive_codec.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>

namespace {
using Params = CSystemFidParameters;
constexpr const char *Names[]{"Reflect", "Refrac", "Detail", "Diffuse"};
unsigned checks = 0, failures = 0, cases = 0, admitted = 0, rejected = 0, compiles = 0;
bool admissionOnly = false;

void Check(bool okay, const char *field) {
    ++checks;
    if (!okay && ++failures <= 20u) std::cerr << "case " << cases << ": " << field << '\n';
}
u32 Word(std::istringstream &row) {
    u32 word;
    if (!(row >> std::hex >> word)) throw std::runtime_error("Truncated native graph record");
    return word;
}
void Equal(std::istringstream &row, u32 actual, const char *field) {
    const auto expected = Word(row);
    if (actual != expected && failures < 20u)
        std::cerr << std::hex << actual << " != " << expected << std::dec << ' ';
    Check(actual == expected, field);
}
u32 Bits(float value) {
    u32 result; std::memcpy(&result, &value, sizeof result); return result;
}
float Float(u32 bits) {
    float result; std::memcpy(&result, &bits, sizeof result); return result;
}
u32 References(const CMwNod &node) {
    auto &mutableNode = const_cast<CMwNod &>(node);
    const auto count = mutableNode.MwForceRef(0); mutableNode.MwForceRef(count); return count;
}
std::string Bytes(std::istringstream &row) {
    std::string hex, bytes;
    if (!(row >> hex)) throw std::runtime_error("Missing native graph bytes");
    if (hex == "-") return bytes;
    if (hex.size() % 2u) throw std::runtime_error("Invalid native graph hex");
    for (std::size_t i = 0; i < hex.size(); i += 2) {
        std::size_t used = 0;
        bytes.push_back(static_cast<char>(std::stoul(hex.substr(i, 2), &used, 16)));
        if (used != 2) throw std::runtime_error("Invalid native graph byte");
    }
    return bytes;
}
void Name(std::istringstream &row, const CMwId &id) {
    CFastString text; id.GetName(text);
    Check(Bytes(row) == text.String(), "native identifier spelling");
}
void Fx(std::istringstream &row, const PlugGpuFxState &state) {
    Equal(row, state.loads.size(), "FX descriptor count");
    for (const auto &load : state.loads) { Name(row, load.name); Equal(row, load.fields, "FX descriptor"); }
    Equal(row, state.values.size(), "FX value count");
    for (const auto &value : state.values) for (float component : value) Equal(row, Bits(component), "FX word");
}

// Same supplied reflection boundary as the original-code oracle. No resource
// or parameter service is replaced, and this is not a compiler parity test.
struct Gpu final : CPlugFileGPU {
    explicit Gpu(u32 type) : CPlugFileGPU(type, [] {
        PlugGpuParameterContext context; context.supportedDevice = 3; return context;
    }()) {}
    bool Compile(int force, std::string *) override {
        Check(force == 1 && !IsReady(), "native compiler call"); ++compiles;
        PlugGpuFxState fx;
        fx.loads.push_back({CMwId::CreateFromLocalName("Tint"), 0x20cu});
        fx.values.push_back({0.25f, 0.5f, 1.0f, 1.0f});
        PlugGpuGeometry geometry;
        std::vector<CMwId> samplers;
        if (ClassId() == 0x09074000u) geometry.inputs = 1u;
        else for (const char *name : Names) samplers.push_back(CMwId::CreateFromLocalName(name));
        Publish(0x300u, std::move(fx), geometry, std::move(samplers)); return true;
    }
};
struct Loader final : CSystemFid::CLoader {
    CClassicBufferMemory bytes;
    mutable u32 opens = 0, closes = 0;
    CClassicBuffer *OpenBuffer(const CSystemFid *, CClassicBuffer::EMode mode, int refs) const override {
        Check(mode == CClassicBuffer::EMode::Read && refs == 0, "loader mode"); ++opens;
        auto &buffer = const_cast<CClassicBufferMemory &>(bytes); buffer.Reset(); return &buffer;
    }
    void CloseBuffer(const CSystemFid *, CClassicBuffer *buffer) const override {
        Check(buffer == &bytes, "closed buffer identity"); ++closes;
    }
    void UpdateFidProps(CSystemFid *) const override {}
    CSystemFid *GetRealFileOnDisk(CSystemFid *fid) const override { return fid; }
};
struct Fixture {
    CSystemEngine engine;
    CSystemEngine::Scope scope{engine};
    CPlugFileGPU::FactoryScope factory{[](u32 type, CSystemFid *) { return std::make_unique<Gpu>(type); }};
    std::array<Loader, 5> loaders;
    std::array<CSystemFidFile *, 5> fids{};
    std::array<CMwNodRef<CPlugShaderApply>, 11> loaded;
    std::vector<const void *> tokens;
    unsigned seed, mode, passes, dataCount = 0, loadCount = 0, releaseCount = 0;

    Fixture(unsigned s, unsigned m, unsigned p) : seed(s), mode(m), passes(p) {
        compiles = 0;
        engine.SetLocationDataShortName(CFastStringInt("Data"));
        const char *paths[]{"Root0.Shader.Gbx", "Root1.Shader.Gbx",
            mode == 0 ? "Source.VHlsl.Txt" : "Source.VHlsl.Gbx",
            mode == 0 ? "Source.PHlsl.Txt" : "Source.PHlsl.Gbx", "Replacement.Texture.Gbx"};
        const AssetType types[]{AssetType::PlugShaderApply, AssetType::PlugShaderApply,
            AssetType::PlugFileVHlsl, AssetType::PlugFilePHlsl, AssetType::PlugBitmap};
        for (unsigned i = 0; i < fids.size(); ++i) {
            std::unique_ptr<CSystemFid> owned(engine.GetManagerFile().CreateFidFile());
            fids[i] = static_cast<CSystemFidFile *>(owned.get());
            fids[i]->SetFileName(CFastStringInt(paths[i])); fids[i]->SetAssetType(types[i]);
            engine.GetLocationData()->AdoptLeave(std::move(owned));
            fids[i]->SetVirtualLoader(&loaders[i], 0);
        }
    }
    ~Fixture() {
        for (auto &node : loaded) node = nullptr;
        for (auto *fid : fids) fid->SetVirtualLoader(nullptr, 0);
    }
    void Complete() {
        Check(dataCount == 5 && loadCount == 11 && releaseCount == 11, "complete graph lifetime");
        Check(Params::ActiveScopeCount() == 0, "escaped parameter frame");
        for (auto *fid : fids) Check(fid->LoadedNode() == nullptr, "expired weak graph cache");
    }
    u32 Token(const void *node) {
        if (!node) return 0;
        const auto found = std::find(tokens.begin(), tokens.end(), node);
        if (found != tokens.end()) return found - tokens.begin() + 1;
        tokens.push_back(node); return tokens.size();
    }
    u32 FidIndex(const CSystemFid *fid) {
        if (!fid) return 0;
        const auto found = std::find(fids.begin(), fids.end(), fid);
        if (found == fids.end()) throw std::runtime_error("Unknown source FID");
        return found - fids.begin() + 1;
    }
    void Data(std::istringstream &row) {
        const auto id = Word(row); Check(id == dataCount++, "native asset order");
        const auto bytes = Bytes(row); loaders.at(id).bytes.WriteAll(bytes.data(), bytes.size());
    }
    CPlugShaderApply *Load(unsigned slot) {
        Params parameters;
        if (slot == 3 || slot == 4 || slot == 7 || slot == 8) {
            SPlugGpuParamSkipSampler skip(CMwId::CreateFromLocalName(Names[seed % 4]),
                slot == 4 ? SPlugGpuParamSkipSampler::EKind::ShaderPass : SPlugGpuParamSkipSampler::EKind::Material,
                AnyAssetAudience());
            skip.skip = true; parameters.AddParam(skip);
        }
        if (slot == 5 || slot == 7 || slot == 8) {
            CPlugMaterialCustom::SGpuFx tint;
            tint.SetId(CMwId::CreateFromLocalName("Tint")); tint.SetDefault(false); tint.SetComponentCount(4);
            tint.RegisterAt(0) = {Float(0x3f000000u + seed * 1024u), Float(0x80000000u), Float(0x7fc12345u), 1.0f};
            parameters.AddParam(tint);
        }
        if (slot >= 6 && slot <= 8) parameters.AddParam(CPlugMaterialCustom::SBitmap(CMwId::CreateFromLocalName("Reflect"), fids[4]));
        if (slot == 7 || slot == 8) {
            const std::array<u32, 5> flags{0x100u | seed | (seed << 10u) | (seed << 18u),
                seed * 257u, 0x5a5affffu, 0x82402300u, 0x0004a5a0u};
            parameters.AddParam(TmnfFormat::MaterialCustomShaderParameterArchiveCodec::Decode(flags));
        }
        if (slot >= 9) parameters.AddParam(Params::SParam_Id(CMwId::CreateFromLocalName("IsNight"), 1u, AnyAssetAudience(), 0));
        Params::Scope frame(parameters, 0);
        CMwNod *raw = nullptr;
        bool okay = false;
        try { okay = fids[slot == 2 ? 1 : 0]->LoadNode(raw) != 0; }
        catch (const std::exception &) {
            if (!admissionOnly) throw;
        }
        auto *shader = dynamic_cast<CPlugShaderApply *>(raw);
        if (!okay || !shader) {
            CMwNodRef<CMwNod> cleanup(raw); ++rejected;
            if (!admissionOnly) throw std::runtime_error("Native-positive GPU graph rejected at slot " + std::to_string(slot));
            return nullptr;
        }
        ++admitted; return shader;
    }
    void Snapshot(std::istringstream &row, CPlugShaderApply &shader) {
        Equal(row, Token(&shader), "shader identity"); Equal(row, References(shader), "shader references");
        for (u32 word : TmnfFormat::ShaderNodeArchiveCodec::StateWords(shader)) Equal(row, word, "shader state");
        Equal(row, shader.GetPassToRenderCount(), "pass count");
        for (unsigned p = 0; p < shader.GetPassToRenderCount(); ++p) {
            const auto &pass = *shader.GetPassToRender(p);
            Equal(row, Token(&pass), "pass identity"); Equal(row, References(pass), "pass references");
            Equal(row, pass.Shader() == &shader, "pass owner");
            Equal(row, TmnfFormat::ShaderPassArchiveCodec::RenderState(pass), "pass state");
            for (unsigned j = 0; j < 2; ++j) {
                Equal(row, FidIndex(pass.SourceFid(j)), "GPU source identity");
                const auto *gpu = pass.FileGpu(j);
                if (!gpu) throw std::runtime_error("Missing GPU in native-positive graph");
                Equal(row, Token(gpu), "GPU identity"); Equal(row, References(*gpu), "GPU references");
                Equal(row, gpu->Version(), "GPU version"); Equal(row, gpu->IsReady(), "GPU ready");
                Equal(row, gpu->Compilation().definitions.size(), "definition count");
                for (const auto &define : gpu->Compilation().definitions) {
                    Name(row, define.id); Check(Bytes(row) == define.value, "definition bytes");
                }
                Equal(row, gpu->SourceState().skipSamplers.size(), "skip sampler count");
                for (const auto &skip : gpu->SourceState().skipSamplers) {
                    Name(row, skip.name); Equal(row, skip.enabled, "skip sampler state");
                }
                Fx(row, gpu->FxState()); Fx(row, pass.FxState(j));
            }
        }
        Equal(row, shader.GetBitmapAdrToRenderCount(), "sampler count");
        for (unsigned i = 0; i < shader.GetBitmapAdrToRenderCount(); ++i) {
            const auto *sampler = dynamic_cast<const CPlugBitmapApply *>(shader.GetBitmapAdrToRenderFromId(i));
            if (!sampler || !sampler->Bitmap()) throw std::runtime_error("Missing bitmap apply");
            Name(row, sampler->SamplerName()); Equal(row, sampler->Shader() == &shader, "sampler owner");
            Equal(row, sampler->SamplerFlags(), "sampler flags"); Equal(row, sampler->BorderColor().value, "border color");
            Equal(row, Bits(sampler->MipMapLodBias()), "sampler bias");
            Equal(row, Bits(sampler->BumpEnvironmentScale()), "sampler bump");
            Equal(row, sampler->UvState(), "sampler UV"); Equal(row, sampler->TextureOperation(), "texture operation");
            const auto *bitmap = sampler->Bitmap();
            Equal(row, Token(bitmap), "bitmap identity"); Equal(row, References(*bitmap), "bitmap references");
            Equal(row, Token(bitmap->RenderPayload()), "render payload identity");
            for (auto word : bitmap->NativeFlags()) Equal(row, word, "bitmap flags");
        }
        for (unsigned i = 0; i < fids.size(); ++i) {
            Equal(row, loaders[i].opens, "file opens"); Equal(row, loaders[i].closes, "file closes");
            Equal(row, fids[i]->LoadedNode() != nullptr, "weak file cache");
        }
        Equal(row, compiles, "compiler calls");
    }
    void Sources(std::istringstream &row, unsigned slot) {
        Equal(row, seed, "source corpus seed"); Equal(row, mode, "source corpus mode");
        Equal(row, passes, "source corpus passes"); Equal(row, slot, "source corpus slot");
        const auto source = [&](CSystemFid *fid) {
            auto *origin = fid ? fid->ParametrizedGetLoadableFid() : nullptr;
            Equal(row, FidIndex(origin), "canonical source FID");
            Equal(row, fid != origin, "parameterized FID identity");
        };
        auto &shader = *loaded.at(slot);
        source(shader.fid);
        for (u32 p = 0; p < shader.GetPassToRenderCount(); ++p)
            for (u32 stage = 0; stage < 2; ++stage) source(shader.GetPassToRender(p)->FileGpu(stage)->fid);
        std::string extra; Check(!(row >> extra), "unconsumed native source fields");
    }
};
} // namespace

int main(int argc, char **argv) {
    try {
        if (argc != 2 && argc != 3) throw std::runtime_error("Expected native graph fixture");
        admissionOnly = argc == 3 && std::string(argv[2]) == "--admission";
        std::ifstream input(argv[1]); if (!input) throw std::runtime_error("Missing native graph fixture");
        std::ifstream sources;
        if (argc == 3 && !admissionOnly) {
            sources.open(argv[2]);
            if (!sources) throw std::runtime_error("Missing native source fixture");
        }
        std::unique_ptr<Fixture> fixture; std::string line;
        while (std::getline(input, line)) {
            if (line.empty() || line[0] == '#') continue;
            std::istringstream row(line); char kind; row >> kind;
            if (kind == 'A') {
                const auto mode = Word(row), index = Word(row);
                const AssetType types[]{AssetType::PlugShader, AssetType::PlugShaderPass,
                    AssetType::PlugFileVHlsl, AssetType::PlugFilePHlsl, AssetType::PlugBitmap};
                Check(!fixture && mode < 2 && index < 5, "native audience control");
                const auto audience = mode ? AssetAudience{} : AnyAssetAudience();
                Equal(row, audience.MatchesParameterTargets(AssetAudience(types[index])), "null versus empty class list");
            } else if (kind == 'B') {
                if (fixture) fixture->Complete();
                fixture.reset();
                const auto seed = Word(row), mode = Word(row), passes = Word(row);
                Check(seed == cases / 6 && mode == (cases % 6) / 2 && passes == cases % 2 + 1, "graph corpus order");
                ++cases; fixture = std::make_unique<Fixture>(seed, mode, passes);
            } else if (kind == 'D' && fixture) fixture->Data(row);
            else if (kind == 'L' && fixture) {
                const auto slot = Word(row); Check(slot == fixture->loadCount++, "load order");
                fixture->loaded.at(slot) = fixture->Load(slot);
                if (!admissionOnly) fixture->Snapshot(row, *fixture->loaded[slot]);
                if (sources.is_open()) {
                    std::string source;
                    do {
                        if (!std::getline(sources, source)) throw std::runtime_error("Truncated native source corpus");
                    } while (source.empty() || source[0] == '#');
                    std::istringstream origin(source); fixture->Sources(origin, slot);
                }
            } else if (kind == 'F' && fixture) {
                const auto slot = Word(row); Check(slot == fixture->releaseCount++, "release order");
                fixture->loaded.at(slot) = nullptr;
                if (!admissionOnly) for (auto *fid : fixture->fids) Equal(row, fid->LoadedNode() != nullptr, "release cache state");
            } else throw std::runtime_error("Unexpected native graph record");
            if (!admissionOnly) { std::string extra; Check(!(row >> extra), "unconsumed native graph fields"); }
        }
        if (fixture) fixture->Complete();
        fixture.reset();
        if (sources.is_open()) {
            std::string extra; Check(!(sources >> extra), "unconsumed native source corpus");
        }
        Check(cases == 96, "complete native graph corpus");
        std::cout << cases << " lifetimes; " << admitted << " admitted; " << rejected << " rejected; "
                  << checks << " checks; " << failures << " failures\n";
        return failures ? 1 : 0;
    } catch (const std::exception &error) { std::cerr << error.what() << '\n'; return 1; }
}
