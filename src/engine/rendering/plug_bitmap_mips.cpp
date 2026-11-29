#include "engine/rendering/plug_bitmap.h"
#include "engine/rendering/native_bitmap_mips.h"
#include "engine/resources/plug_file_img.h"

void CPlugBitmap::SetImageProcessingPolicy(const NativeBitmapMips::Policy &policy) {
    SetNativeFlags({policy.flags4c, policy.flags50, policy.flags54});
    borderColor_.value = policy.borderColor;
    mipMapLowerAlpha_ = policy.lowerAlpha;
    mipAlphaFadeFactors_ = policy.alphaFactors;
}

int CPlugBitmap::ComputeMipMapLevels(void) {
    if (!image_) return 0;
    auto layout = image_->NativeLayout();
    if (layout.Format() != 0u && layout.Format() != 6u) return 0;
    if (!image_->IsInSystemMemory() &&
        (!image_->ReGenerateForceTexelLoading() || !image_->IsInSystemMemory())) return 0;
    layout = image_->NativeLayout();
    if (layout.StoredMipLevels() != 1u && (nativeFlags_[1] & 0x180000u) == 0u) return 1;
    const bool volume = layout.Type() == 3u;
    if (!volume && layout.width == 1u && layout.height == 1u) return 1;
    // Post-chain alpha addresses levels through the raw descriptor depth,
    // unlike this producer's one-face allocation. Do not silently substitute
    // 2D offsets for malformed non-volume descriptions.
    if (!volume && layout.depth != 1u && NativeBitmapMips::PowerOfTwo(layout.width) &&
        NativeBitmapMips::PowerOfTwo(layout.height) && layout.Components() >= 4u &&
        (nativeFlags_[2] & 0x1000000u) && (nativeFlags_[0] & 0x200000u) &&
        ((nativeFlags_[1] >> 8u) & 3u) < 2u) return 0;

    auto face = layout;
    face.flags = (face.flags & ~3u) | (volume ? 3u : 1u);
    std::uint32_t baseSize;
    if (!face.ByteCount(false, &baseSize) || baseSize > image_->PixelBytes().size()) return 0;
    const NativeBitmapMips::Bytes base(image_->PixelBytes().begin(), image_->PixelBytes().begin() + baseSize);
    NativeBitmapMips::Policy policy{nativeFlags_[0], nativeFlags_[1], nativeFlags_[2],
                                    borderColor_.value, mipMapLowerAlpha_, mipAlphaFadeFactors_};
    std::vector<NativeBitmapMips::Bytes> levels;
    if (!NativeBitmapMips::Generate(base, layout.width, layout.height, volume ? layout.depth : 1u,
                                   layout.Components(), layout.Format(), volume, policy, levels)) return 0;
    std::size_t size = base.size();
    for (const auto &level : levels) size += level.size();
    NativeBitmapMips::Bytes pixels; pixels.reserve(size);
    pixels.insert(pixels.end(), base.begin(), base.end());
    for (const auto &level : levels) pixels.insert(pixels.end(), level.begin(), level.end());
    layout.flags = (layout.flags & ~0xf8000u) | (static_cast<u32>(levels.size() + 1u) << 15u);
    // Native SetPixels retains the cached size for formats 0/6. The producer
    // allocates one face even when the retained description says cubemap.
    image_->pixels_.AssignStorage({layout.width, layout.height, layout.depth},
            layout.Components() * layout.ComponentByteCount(), std::move(pixels));
    image_->nativeLayout_ = layout;
    return 1;
}
