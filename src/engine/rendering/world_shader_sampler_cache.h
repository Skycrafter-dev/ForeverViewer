#pragma once

#include "engine/rendering/plug_shader.h"

// Viewport-local cache from 0099b110. Sources are borrowed, not retained;
// clear at the owning viewport's lifetime boundary before reusing addresses.
class CWorldShaderSamplerCache {
public:
    // Viewport state affects misses only; it is deliberately absent from the key.
    struct SState {
        bool overrideAlphaTest = false;
        unsigned char alphaReference = 0u;
        u32 renderFlags = 0u;
    } state;

    CPlugShaderApply *Get(CPlugShaderApply &replacement, u32 samplerIndex,
                         CPlugShaderApply &source, u32 sourceLayer);
    ~CWorldShaderSamplerCache() { Clear(); }
    void Clear() { while (!entries_.empty()) entries_.pop_back(); }
    std::size_t Size() const { return entries_.size(); }

private:
    struct SEntry {
        CMwNodRef<CPlugShaderApply> replacement;
        u32 samplerIndex = 0u;
        CPlugShaderApply *source = nullptr;
        u32 sourceLayer = 0u;
        CMwNodRef<CPlugShaderApply> specialized;
    };
    std::vector<SEntry> entries_;
};
