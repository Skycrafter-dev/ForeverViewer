#pragma once

#include "app/viewer/native_height_normal_texture.h"

namespace foreverviewer {

inline std::string NativeHeightEffectsKey(const NativeBitmapMips::Policy &policy, float scale, float mipScale) {
    return "#height-effects" + NativeHeightNormalKey(policy, scale, mipScale);
}

inline bool UploadNativeHeightEffects(vk::Gpu &gpu, const std::vector<unsigned char> &bytes,
                                     const NativeBitmapMips::Policy &policy, float scale, float mipScale,
                                     bool mipmapped, std::uint32_t requestedSkip, vk::TextureId *nameOut) {
    if (!nameOut || !NativeHeightEffects::Usage(policy.flags4c & 255u) || !std::isfinite(scale) || !std::isfinite(mipScale)) return false;
    TextureLoadScope profile(TextureProducer::HeightEffects, bytes.size());
    return UploadNativeHeightEffectsGpu(gpu, bytes, policy, scale, mipScale, mipmapped, requestedSkip, nameOut);
}

} // namespace foreverviewer
