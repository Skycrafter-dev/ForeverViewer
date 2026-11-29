#pragma once

#include "app/viewer/native_height_gpu.h"
#include "app/viewer/native_tga_texture.h"

namespace foreverviewer {

inline std::string NativeHeightNormalKey(const NativeBitmapMips::Policy &policy, float scale, float mipScale) {
    std::uint32_t first, second;
    std::memcpy(&first, &scale, sizeof first); std::memcpy(&second, &mipScale, sizeof second);
    return "#height-normal" + NativeTgaBitmapKey(policy) + ":" + std::to_string(first) + ":" + std::to_string(second);
}

inline bool UploadNativeHeightNormal(vk::Gpu &gpu, const std::vector<unsigned char> &bytes,
                                    const NativeBitmapMips::Policy &policy, float scale, float mipScale,
                                    bool mipmapped, std::uint32_t requestedSkip, vk::TextureId *nameOut) {
    if (!nameOut || !NativeHeightNormal::Usage(policy.flags4c & 255u) || !std::isfinite(scale) || !std::isfinite(mipScale)) return false;
    TextureLoadScope profile(TextureProducer::HeightNormal, bytes.size());
    return UploadNativeHeightNormalGpu(gpu, bytes, policy, scale, mipScale, mipmapped, requestedSkip, nameOut);
}

} // namespace foreverviewer
