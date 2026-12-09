#include "engine/rendering/world_shader_shadow_cache.h"
#include "engine/resources/plug_file_gpu.h"
#include "engine/resources/system_fid.h"
#include "engine/resources/system_fid_parameter_types.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>

namespace {
CMwId ShadowLayer(u32 context, u32 index) {
    return CMwId::CreateFromLocalName(
            ((context & 1u ? "GbxShadow" : "GbxShadowMask") + std::to_string(index)).c_str());
}
CPlugBitmap *VolumeBitmap(const CWorldShaderShadowCache::SVolume &volume, u32 keeperFlags,
                         const CWorldShaderShadowCache::SViewport &viewport) {
    if ((volume.flags & 0x4000u) != 0u && (keeperFlags & 0x400000u) != 0u) {
        if (!viewport.sharedRenderTarget) throw std::logic_error("Missing shared shadow render target provider");
        return viewport.sharedRenderTarget();
    }
    return (volume.flags & 3u) == 1u ? volume.alternateBitmap : volume.bitmap;
}
}

CWorldShaderShadowCache::SKeeper &CWorldShaderShadowCache::Keeper(CPlugShader &shader) {
    auto &entry = keepers_[&shader];
    if (!entry) {
        entry = std::make_unique<SKeeper>();
        entry->source = &shader;
    }
    return *entry;
}

CPlugShaderApply *CWorldShaderShadowCache::Get(CPlugShader &owner, u32 context) const {
    const auto keeper = keepers_.find(&owner);
    if (keeper == keepers_.end()) return nullptr;
    for (const auto &entry : keeper->second->contexts)
        if (entry.word == context) return entry.shader;
    return nullptr;
}

std::size_t CWorldShaderShadowCache::ContextCount(CPlugShader &owner) const {
    const auto keeper = keepers_.find(&owner);
    return keeper == keepers_.end() ? 0u : keeper->second->contexts.size();
}

bool CWorldShaderShadowCache::Create(CPlugShader &owner, u32 context, CPlugShader &source,
                                    const SVolume &volume, const SViewport &viewport) {
    auto &keeper = Keeper(owner);
    auto entry = std::find_if(keeper.contexts.begin(), keeper.contexts.end(),
                             [context](const auto &candidate) { return candidate.word == context; });
    if (entry == keeper.contexts.end()) {
        keeper.contexts.push_back({context, {}});
        entry = keeper.contexts.end() - 1;
    }
    keeper.pendingContexts &= ~(1u << ((context - 1u) & 31u));
    auto *loadSource = source.fid ? &source : &owner;
    if (!loadSource->fid) return bool(entry->shader);
    const u32 flags = Keeper(*loadSource).flags;
    const u32 count = (context >> 1u) & 7u;
    const bool shared = (volume.flags & 0x4000u) != 0u && (flags & 0x400000u) != 0u;
    // 009b825f retains the volume address's upper bits; 009b829d replaces bit 8.
    const u32 value = (volume.nativeIdentity & 0xfffffe00u) | count | (shared ? 0x100u : 0u);
    globals.shadowDichotomyCount = 3u;
    globals.shadowQuality = viewport.shadowQuality >= 1 && (viewport.deviceCaps & 0x1000u) == 0u;
    CSystemFidParameters parameters(loadSource->fid->Parameters());
    const bool shadow = (context & 1u) != 0u;
    if (!(shadow ? loadSource->ParamId_CanShadow() : loadSource->ParamId_CanShadowMask()))
        return bool(entry->shader);
    parameters.AddParam(CSystemFidParameters::SParam_Id(
            CMwId::CreateFromLocalName(shadow ? "Shadow" : "ShadowMask"), value,
            AssetAudience({AssetType::PlugShader, AssetType::PlugShaderPass,
                           AssetType::PlugFileVHlsl, AssetType::PlugFileGPUP}), 0));
    if (!viewport.reload) throw std::logic_error("Missing shadow shader FID loader");
    {
        CSystemFidParameters::Scope scope(parameters, 1);
        entry->shader = viewport.reload(loadSource->fid, globals);
    }
    static const bool trace = std::getenv("FOREVERVIEWER_TRACE_SHADOW_CACHE") != nullptr;
    if (entry->shader == loadSource) {
        if (trace) std::fprintf(stderr, "shadow-cache context=%u reload returned its source\n", context);
        entry->shader = nullptr;
        return false;
    }
    if (!entry->shader) throw std::runtime_error("Native shadow shader FID reload returned no shader");
    if (!shadow)
        if (auto *layer = entry->shader->GetLayer(entry->shader->FindLayerIndexByName(CMwId::CreateFromLocalName("GbxShadowSlopeZ"))))
            layer->SetBitmap(viewport.shadowSlope);
    const bool alternate = (volume.flags & 3u) == 1u;
    auto *bitmap = alternate ? volume.alternateBitmap : volume.bitmap;
    if (shared) {
        if (!viewport.sharedRenderTarget) throw std::logic_error("Missing shared shadow render target provider");
        bitmap = viewport.sharedRenderTarget();
    }
    if (!bitmap) throw std::logic_error("Missing native shadow bitmap");
    if (!bitmap->Image()) {
        if (!viewport.ensureImage) throw std::logic_error("Missing shadow image allocation provider");
        viewport.ensureImage(*bitmap);
    }
    const bool filtering = alternate &&
            (globals.shadowQuality == 1u || globals.shadowQuality == 2u);
    for (u32 index = 0u; index < count; ++index) {
        auto *layer = entry->shader->GetLayer(entry->shader->FindLayerIndexByName(ShadowLayer(context, index)));
        if (!layer) {
            if (trace) {
                std::fprintf(stderr, "shadow-cache context=%u no layer %u: passes %u layers %u samplers", context, index,
                             entry->shader->GetPassToRenderCount(), entry->shader->GetBitmapAdrToRenderCount());
                for (u32 p = 0; p < entry->shader->GetPassToRenderCount(); ++p)
                    if (const auto *gpu = entry->shader->GetPassToRender(p)->FileGpu(1u))
                        for (const auto &name : gpu->SamplerNames()) std::fprintf(stderr, " %u:%s", p, name.GetString());
                for (u32 l = 0; l < entry->shader->GetBitmapAdrToRenderCount(); ++l)
                    if (const auto *layer = entry->shader->GetLayer(l))
                        std::fprintf(stderr, " L%u=%s", l, layer->SamplerName().GetString());
                for (u32 stage = 0; stage < 2u; ++stage)
                    if (const auto *gpu = entry->shader->GetPassToRender(0u)->FileGpu(stage)) {
                        bool can = false;
                        try { can = gpu->CanFidParameterize(CMwId::CreateFromLocalName("Shadow")); } catch (...) {}
                        std::fprintf(stderr, " stage%u can=%d same=%d", stage, can ? 1 : 0,
                                     gpu == loadSource->GetPassToRender(0u)->FileGpu(stage) ? 1 : 0);
                    }
                std::fputc('\n', stderr);
            }
            entry->shader = nullptr;
            return false;
        }
        layer->SetBitmap(bitmap);
        layer->SetFiltering(filtering);
    }
    Keeper(*entry->shader).context = context;
    return true;
}

CPlugShaderApply *CWorldShaderShadowCache::Bind(CPlugShader &owner, u32 context,
        const std::vector<const SVolume *> &volumes, const SViewport &viewport,
        const std::function<void(u32, CPlugBitmap *)> &setBitmapNoDirty) {
    if (volumes.size() > 7u) throw std::out_of_range("Native shadow layer table has seven entries");
    auto *shader = Get(owner, context);
    if (!shader) throw std::logic_error("Missing specialized native shadow context");
    auto &keeper = Keeper(*shader);
    keeper.shadows.fill(nullptr);
    for (u32 index = 0u; index < volumes.size(); ++index) {
        const auto *volume = volumes[index];
        if (!volume) throw std::invalid_argument("Null native shadow volume");
        auto *bitmap = VolumeBitmap(*volume, keeper.flags, viewport);
        const auto layer = shader->FindLayerIndexByName(ShadowLayer(context, index));
        if (layer == UINT32_MAX) continue;
        keeper.boundBitmaps[layer] = bitmap;
        if (setBitmapNoDirty) setBitmapNoDirty(layer, bitmap);
        keeper.shadows[index] = volume;
    }
    return shader;
}
