#include "engine/rendering/world_shader_shadow_cache.h"
#include "engine/rendering/plug_material.h"
#include "engine/resources/plug_file_gpu.h"
#include "engine/resources/system_fid.h"
#include "engine/resources/system_fid_parameter_types.h"

#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <stdexcept>

namespace {
using Cache = CWorldShaderShadowCache;
void Check(bool condition, const char *message) { if (!condition) throw std::runtime_error(message); }
void Hex(std::ostream &out, u32 value) { out << std::hex << std::setfill('0') << std::setw(8) << value << std::dec; }
struct FixtureGpu : CPlugFileGPU {
    bool capable;
    FixtureGpu(u32 stage, bool supported) : CPlugFileGPU(stage ? 0x09077000u : 0x09074000u), capable(supported) {
        Publish(stage ? 0xffff0300u : 0xfffe0300u, {});
    }
    bool Compile(int, std::string *) override { return true; }
    bool CanFidParameterize(const CMwId &) const override { return capable; }
};
CMwNodRef<CPlugShaderApply> Source(u32 passes, bool capable, CSystemFid *fid) {
    CMwNodRef<CPlugShaderApply> shader(new CPlugShaderApply);
    shader->fid = fid;
    for (u32 index = 0; index < passes; ++index) {
        auto *pass = new CPlugShaderPass;
        shader->AddPass(pass);
        Check(pass->SetFileGpu(0, new FixtureGpu(0, capable)), "fixture vertex GPU");
        Check(pass->SetFileGpu(1, new FixtureGpu(1, capable)), "fixture pixel GPU");
    }
    return shader;
}
CMwId LayerName(u32 context, u32 index) {
    return CMwId::CreateFromLocalName(((context & 1u ? "GbxShadow" : "GbxShadowMask") + std::to_string(index)).c_str());
}
std::string Case(u32 n) {
    std::ostringstream out;
    CSystemFid ownerFid, sourceFid;
    const auto parameterId = CMwId::CreateFromLocalName(n & 1u ? "Shadow" : "ShadowMask");
    const auto keepId = CMwId::CreateFromLocalName("Keep"), outerId = CMwId::CreateFromLocalName("OuterOnly");
    const auto addParameter = [](CSystemFidParameters &params, const CMwId &id, u32 value) {
        params.AddParam(CSystemFidParameters::SParam_Id(id, value, AnyAssetAudience(), 0));
    };
    addParameter(ownerFid.Parameters(), keepId, 0xaaaa0001u);
    addParameter(sourceFid.Parameters(), keepId, 0xbbbb0002u);
    addParameter(ownerFid.Parameters(), parameterId, 5);
    addParameter(sourceFid.Parameters(), parameterId, 6);
    CSystemFidParameters outer;
    addParameter(outer, keepId, 0xcccc0003u); addParameter(outer, outerId, 0xdddd0004u);
    addParameter(outer, parameterId, 7);
    std::array<CMwNodRef<CPlugBitmap>, 5> bitmaps;
    for (auto &bitmap : bitmaps) bitmap = new CPlugBitmap;
    const u32 scenario = (n / 16) % 16, count = (n >> 1u) & 7u;
    const u32 context = (n & 15u) | (n & 0x200u ? 0x80000020u : 0u);
    const u32 passes = scenario == 5 ? 0 : scenario == 6 ? 2 : 1;
    auto owner = Source(passes, scenario != 4, scenario == 3 ? nullptr : &ownerFid);
    auto source = Source(passes, scenario != 4, scenario == 2 || scenario == 3 ? nullptr : &sourceFid);
    CMwNodRef<CPlugShaderApply> selected(new CPlugShaderApply);
    const auto add = [&](const CMwId &name) {
        auto *layer = selected->AddTextureApply(bitmaps[4], 1, 0);
        layer->SetSamplerName(name); layer->SetFiltering(2);
    };
    for (u32 index = 0; index < 7; ++index)
        if (scenario != 8 || index != count / 2) add(LayerName(context, index));
    const auto slopeName = CMwId::CreateFromLocalName("GbxShadowSlopeZ");
    if (scenario != 9) add(slopeName);
    const auto bitmapId = [&](CPlugBitmap *bitmap) {
        for (u32 index = 0; index < bitmaps.size(); ++index) if (bitmap == bitmaps[index]) return index + 1;
        Check(!bitmap, "unrecognized bitmap"); return 0u;
    };
    const auto shaderId = [&](CPlugShader *shader) {
        if (shader == owner) return 1u;
        if (shader == source) return 2u;
        if (shader == selected) return 3u;
        Check(!shader, "unrecognized shader"); return 0u;
    };
    Cache cache;
    cache.globals = {7, 9};
    auto &ownerKeeper = cache.Keeper(*owner);
    ownerKeeper.flags = cache.Keeper(*source).flags = n & 0x100u ? 0x400000u : 0u;
    ownerKeeper.pendingContexts = 0xa5a55a5au;
    auto &selectedKeeper = cache.Keeper(*selected);
    selectedKeeper.flags = n & 0x80u ? 0x400000u : 0u;
    selectedKeeper.context = 0xfeedbeefu;
    Cache::SVolume volume{0x02345000u + (n & 0x100u ? 512u : 0u),
            (n & 0x40u ? 0x4000u : 0u) | (scenario % 4u), bitmaps[0], bitmaps[1]};
    selectedKeeper.shadows.fill(&volume);
    Cache::SViewport viewport;
    viewport.shadowQuality = scenario == 10 ? 0 : scenario == 11 ? -1 : 1;
    viewport.shadowSlope = bitmaps[2]; viewport.deviceCaps = scenario == 12 ? 0x1000u : 0u;
    viewport.sharedRenderTarget = [&] { out << "\tR"; return bitmaps[3].Get(); };
    viewport.ensureImage = [&](CPlugBitmap &bitmap) {
        out << "\tI" << bitmapId(&bitmap);
        if (scenario == 15) { volume.flags = (volume.flags & ~3u) | 1u; cache.globals.shadowQuality = 2u; }
    };
    viewport.reload = [&](CSystemFid *fid, const Cache::SGlobals &globals) {
        out << "\tL" << (fid == owner->fid ? 1 : 2) << ':';
        const auto parameter = CMwId::CreateFromLocalName(context & 1u ? "Shadow" : "ShadowMask");
        Hex(out, CSystemFidParameters::GetCurrentParameters().GetParamIdValue(parameter));
        out << ':' << globals.shadowQuality << ':' << globals.shadowDichotomyCount;
        out << ':'; Hex(out, CSystemFidParameters::GetCurrentParameters().GetParamIdValue(keepId));
        out << ':'; Hex(out, CSystemFidParameters::GetCurrentParameters().GetParamIdValue(outerId));
        if (scenario == 14) volume.flags ^= 0x4001u;
        return scenario == 7 ? (fid == owner->fid ? owner : source) : selected;
    };
    CPlugMaterial::DeviceScope device({scenario == 13 ? PlugRenderDevice_PC2 : PlugRenderDevice_PC3,
                                      0xffu, PlugRenderQuality_VHigh});
    out << "C\t" << n;
    for (const auto word : {context, volume.nativeIdentity, volume.flags, ownerKeeper.flags,
                           selectedKeeper.flags, u32(viewport.shadowQuality)}) { out << '\t'; Hex(out, word); }
    {
        CSystemFidParameters::Scope scope(outer, 1);
        cache.Create(*owner, context, *source, volume, viewport);
        Check(CSystemFidParameters::GetCurrentParameters().GetParamIdValue(parameterId) == 7, "reload failed to restore outer parameters");
    }
    auto *shader = cache.Get(*owner, context);
    Check(cache.ContextCount(*owner) == 1, "context entry must survive failure");
    Check(!cache.Get(*owner, context ^ 0x40u), "full context word must be the cache key");
    Check(CSystemFidParameters::ActiveScopeCount() == 0, "reload leaked its parameter scope");
    out << "\tO" << shaderId(shader) << ':'; Hex(out, ownerKeeper.pendingContexts);
    out << ':'; Hex(out, selectedKeeper.context);
    out << ':' << cache.globals.shadowQuality << ':' << cache.globals.shadowDichotomyCount;
    for (u32 index = 0; index < 7; ++index) {
        const auto *layer = selected->GetLayer(selected->FindLayerIndexByName(LayerName(context, index)));
        out << "\tT" << index << ':' << (layer ? bitmapId(layer->Bitmap()) : 0)
            << ':' << (layer ? (layer->SamplerFlags() >> 1u) & 3u : 0);
    }
    const auto *slope = selected->GetLayer(selected->FindLayerIndexByName(slopeName));
    out << "\tS" << (slope ? bitmapId(slope->Bitmap()) : 0);
    if (shader) {
        std::array<Cache::SVolume, 7> volumes;
        std::vector<const Cache::SVolume *> pointers;
        const u32 bindCount = (n / 7) % 8;
        for (u32 index = 0; index < bindCount; ++index) {
            volumes[index] = {0u, ((index + n) & 1u ? 0x4000u : 0u) | ((index + n) % 4), bitmaps[0], bitmaps[1]};
            pointers.push_back(&volumes[index]);
        }
        out << "\tN" << bindCount;
        Check(cache.Bind(*owner, context, pointers, viewport,
                [&](u32 layer, CPlugBitmap *bitmap) {
                    out << "\tB" << layer << ':' << bitmapId(bitmap);
                    Check(selectedKeeper.boundBitmaps.at(layer) == bitmap, "device override not retained");
                }) == shader, "rebind changed context identity");
        out << "\tV";
        for (const auto *v : selectedKeeper.shadows) out << ':' << (v ? 1 + (v - volumes.data()) : 0);
    }
    // A failed retry preserves the prior cached shader but consumes its retry bit.
    owner->fid = source->fid = nullptr;
    cache.Create(*owner, context, *source, volume, viewport);
    Check(cache.Get(*owner, context) == shader && cache.ContextCount(*owner) == 1, "retry lost cache entry");
    return out.str();
}
}

int main(int argc, char **argv) {
    try {
        Check(argc == 2, "expected original-instruction fixture");
        std::ifstream fixture(argv[1]); Check(bool(fixture), "open native fixture");
        for (u32 n = 0; n < 1024; ++n) {
            std::string expected; Check(bool(std::getline(fixture, expected)), "short native fixture");
            const auto actual = Case(n);
            if (actual != expected) {
                std::cerr << "case " << n << "\nnative " << expected << "\nactual " << actual << '\n';
                throw std::runtime_error("original shadow context mismatch");
            }
        }
        std::string extra; Check(!std::getline(fixture, extra), "extra native fixture rows");
        std::cout << "1024 original shadow context creation/rebinding traces match\n";
    } catch (const std::exception &error) { std::cerr << error.what() << '\n'; return 1; }
}
