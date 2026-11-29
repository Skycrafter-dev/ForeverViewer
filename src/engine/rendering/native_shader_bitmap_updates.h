#pragma once

#include "engine/rendering/plug_bitmap.h"
#include "engine/rendering/plug_bitmap_render.h"
#include "engine/rendering/plug_shader.h"

namespace NativeShaderBitmapUpdates {

// CDx9ShaderKeeper::ParseBitmapPixelUpdates (0096bb70), after BitmapGetKeeper.
inline bool IncludesPrepared(const CPlugBitmap &bitmap) {
    const auto kind = bitmap.PixelUpdateKind();
    switch (kind) {
    case CPlugBitmap::PixelUpdate_Copy:
    case CPlugBitmap::PixelUpdate_Dirty:
    case CPlugBitmap::PixelUpdate_Specular:
        return true;
    case CPlugBitmap::PixelUpdate_Blend:
    case CPlugBitmap::PixelUpdate_Render:
    case CPlugBitmap::PixelUpdate_Shader:
        break;
    default:
        return false;
    }
    const auto usage = bitmap.Usage();
    if (usage != CPlugBitmap::EUsage_RenderTarget && usage != CPlugBitmap::EUsage_Generated &&
            usage != CPlugBitmap::EUsage_GeneratedAlpha && usage != CPlugBitmap::EUsage_GeneratedAuxiliary)
        return false;
    if (kind != CPlugBitmap::PixelUpdate_Render) return true;
    const auto *render = bitmap.RenderPayload();
    return render != nullptr && (render->NativeFlags()[1] & 0x200u) == 0u;
}

// The viewport owns preparation, including its keeper-existence check. It must
// complete before classification. Preserve address order and repeated bitmaps.
template <typename PrepareIfNeeded>
std::vector<CPlugBitmap *> Collect(CPlugShader &shader, PrepareIfNeeded prepareIfNeeded) {
    std::vector<CPlugBitmap *> result;
    const auto count = shader.GetBitmapAdrToRenderCount();
    for (u32 i = 0; i < count; ++i) {
        auto *address = shader.GetBitmapAdrToRenderFromId(i);
        auto *bitmap = address != nullptr ? address->Bitmap() : nullptr;
        if (bitmap == nullptr) continue;
        prepareIfNeeded(*bitmap);
        if (IncludesPrepared(*bitmap)) result.push_back(bitmap);
    }
    return result;
}

// Membership for an already prepared, active capture target. Other bitmaps
// cannot affect the identity comparison in InRenderWrapShaderInternal.
inline bool ContainsPreparedTarget(CPlugShader &shader, const CPlugBitmap *target) {
    if (target == nullptr || !IncludesPrepared(*target)) return false;
    const auto count = shader.GetBitmapAdrToRenderCount();
    for (u32 i = 0; i < count; ++i) {
        const auto *address = shader.GetBitmapAdrToRenderFromId(i);
        if (address != nullptr && address->Bitmap() == target) return true;
    }
    return false;
}

} // namespace NativeShaderBitmapUpdates
