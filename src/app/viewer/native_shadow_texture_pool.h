#pragma once

#include "native_shadow_texture.h"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace foreverviewer {

struct NativeFloatingShadowBitmap {
    std::uint32_t width = 0, height = 0, depth = 1, usage = 15;
    NativeShadowTexturePrecision precision = NativeShadowTexturePrecision::Half;
    bool hasKeeper = false, cachedCascade = false;
    std::int32_t cascadeIndex = -1;
};

// SAlloc::IsBitmapMatch (00962230). Requested precision, not selected storage,
// identifies an allocation. Cascade indices require a keeper but are not keys.
constexpr bool NativeFloatingShadowBitmapMatches(
        const NativeFloatingShadowTextureRequest &request,
        const NativeFloatingShadowBitmap &bitmap) {
    if ((request.cachedCascade || request.cascadeIndex != -1) &&
            (!bitmap.hasKeeper || (request.cachedCascade && !bitmap.cachedCascade))) return false;
    return bitmap.width == request.width && bitmap.height == request.height &&
            bitmap.depth == 1u && bitmap.usage == 15u && bitmap.precision == request.precision;
}

struct NativeFloatingShadowTexturePool {
    std::vector<std::uint32_t> unused;
};

// AllocateShadowInternal (00962430), floating-color/nonshared branch. The
// backend owns bitmap construction, keeper validation and reference lifetime.
// A failed validation retains the newly assigned bitmap, but never stamps it.
template <class Backend>
bool AllocateNativeFloatingShadowTexture(NativeFloatingShadowTexturePool &pool,
        Backend &backend, const NativeFloatingShadowTextureRequest &request,
        std::uint32_t &bitmap, std::uint32_t &groupFlags) {
    for (std::size_t i = 0; i < pool.unused.size(); ++i) {
        const auto candidate = pool.unused[i];
        if (!NativeFloatingShadowBitmapMatches(request, backend.Describe(candidate))) continue;
        if (!backend.Describe(candidate).hasKeeper && !backend.Validate(candidate)) return false;
        if (bitmap) backend.Release(bitmap);
        bitmap = candidate;
        pool.unused[i] = pool.unused.back();
        pool.unused.pop_back();
        return true;
    }
    groupFlags |= 0x20000u;
    const auto created = backend.Create(request);
    if (created != bitmap) {
        if (created) backend.AddRef(created);
        if (bitmap) backend.Release(bitmap);
        bitmap = created;
    }
    if (!created || !backend.Validate(created)) return false;
    backend.Stamp(created, request.cachedCascade, request.cascadeIndex);
    return true;
}

// ShadowFreeBitmaps guards null slots before Free (00962700). Floating color
// maps use the nonshared free list; active cascades never share color storage.
template <class Backend>
void FreeNativeFloatingShadowTexture(NativeFloatingShadowTexturePool &pool,
        Backend &backend, std::uint32_t &bitmap) {
    if (!bitmap) return;
    backend.AddRef(bitmap);
    pool.unused.push_back(bitmap);
    backend.Release(bitmap);
    bitmap = 0;
}

// Shadow_SetRenderTarget (009ab900), RedAsZ without a depth bitmap. The
// ordinary target stack borrows/replaces base depth; clear feedback is based
// on the resulting stencil state, including a failed Set call.
template <class Targets>
bool BindNativeFloatingShadowTarget(Targets &targets, std::uint32_t color,
        std::uint32_t &clearFlags) {
    clearFlags = 0;
    if (!color) return false;
    const bool success = targets.Set(color, true);
    clearFlags = targets.State().stencilBits ? 7u : 3u;
    return success;
}

} // namespace foreverviewer
