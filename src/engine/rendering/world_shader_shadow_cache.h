#pragma once

#include "engine/rendering/plug_shader.h"
#include "engine/rendering/plug_bitmap.h"

#include <unordered_map>

// Viewport-local shader contexts (009b81a0, 009b81f0, 009b6730). The FID
// loader owns specialization; neither the shader graph nor its GPU is cloned.
// CDx9ShaderKeeper::Undirty (00970a5e) keeper flag 0x400000: the shader may
// take the shared deferred shadow mask. Read from the archived word at
// +0x28 (the visible id) and the requirement words.
inline u32 NativeKeeperSharedShadowFlag(const CPlugShader &shader) {
    const u32 word = shader.VisibleId() & 0xffffu;
    const u32 render0 = shader.Requirement().RenderStateWord(0u), render1 = shader.Requirement().RenderStateWord(1u);
    const bool excluded = ((word & 4u) != 0u && (word & 0x20u) != 0u) || (word & 0x18u) != 0u ||
            (word & 0xa00u) != 0u || (render0 & 0x40100u) != 0u || (render1 & 0x200000u) != 0u;
    return excluded ? 0u : 0x400000u;
}

class CWorldShaderShadowCache {
public:
    struct SVolume {
        // Original 32-bit volume identity, not a pointer to dereference. Its
        // high bits are part of the native FID parameter and cannot be dropped.
        u32 nativeIdentity = 0u;
        u32 flags = 0u;
        CPlugBitmap *bitmap = nullptr;
        CPlugBitmap *alternateBitmap = nullptr;
    };
    struct SGlobals {
        u32 shadowQuality = 0u;
        u32 shadowDichotomyCount = 0u;
    };
    struct SViewport {
        std::int32_t shadowQuality = 0;
        u32 deviceCaps = 0u;
        CPlugBitmap *shadowSlope = nullptr;
        std::function<CPlugBitmap *()> sharedRenderTarget;
        std::function<void(CPlugBitmap &)> ensureImage;
        // Called with the original merged parameter scope active. The owner
        // supplies these globals to GPU creation, not a guessed compile preset.
        std::function<CMwNodRef<CPlugShaderApply>(CSystemFid *, const SGlobals &)> reload;
    };
    struct SKeeper {
        u32 flags = 0u;
        u32 context = 0u;
        u32 pendingContexts = 0u;
        // Borrowed submission volumes: retain through the draw, then Bind({})
        // or Clear() before their storage is reused.
        std::array<const SVolume *, 8> shadows{};
        // Device binding overrides are separate from archived sampler state.
        std::unordered_map<u32, CMwNodRef<CPlugBitmap>> boundBitmaps;
    private:
        friend class CWorldShaderShadowCache;
        CMwNodRef<CPlugShader> source;
        struct SContext { u32 word; CMwNodRef<CPlugShaderApply> shader; };
        std::vector<SContext> contexts;
    };

    SGlobals globals;
    SKeeper &Keeper(CPlugShader &shader);
    CPlugShaderApply *Get(CPlugShader &owner, u32 context) const;
    bool Create(CPlugShader &owner, u32 context, CPlugShader &source,
                const SVolume &volume, const SViewport &viewport);
    CPlugShaderApply *Bind(CPlugShader &owner, u32 context,
                          const std::vector<const SVolume *> &volumes,
                          const SViewport &viewport,
                          const std::function<void(u32, CPlugBitmap *)> &setBitmapNoDirty = {});
    std::size_t ContextCount(CPlugShader &owner) const;
    void Clear() { keepers_.clear(); }

private:
    std::unordered_map<CPlugShader *, std::unique_ptr<SKeeper>> keepers_;
};
