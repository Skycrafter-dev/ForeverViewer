#pragma once

#include "app/viewer/native_image_mip_skip.h"
#include "app/viewer/native_bitmap_upload.h"
#include "app/viewer/native_tga_gpu.h"
#include "app/viewer/texture_load_profile.h"
#include "engine/rendering/native_bitmap_mips.h"
#include "engine/rendering/native_height_normal.h"
#include "engine/rendering/native_height_effects.h"
#include "engine/rendering/plug_bitmap.h"


#include <cstring>
#include <string>

namespace foreverviewer {

inline std::string NativeTgaBitmapKey(const NativeBitmapMips::Policy &policy) {
    std::string key = "#tga-bitmap";
    const auto word = [&](std::uint32_t value) { key += ":" + std::to_string(value); };
    const auto real = [&](float value) {
        std::uint32_t bits; std::memcpy(&bits, &value, sizeof bits); word(bits);
    };
    word(policy.flags4c); word(policy.flags50); word(policy.flags54); word(policy.borderColor);
    real(policy.lowerAlpha);
    for (float factor : policy.alphaFactors) real(factor);
    return key;
}

inline bool UploadNativeTga(vk::Gpu &gpu,
        const std::vector<unsigned char> &bytes, const NativeBitmapMips::Policy &policy,
        bool mipmapped, std::uint32_t requestedSkip, vk::TextureId *textureOut) {
    if (!textureOut) return false;
    TextureLoadScope profile(TextureProducer::Tga, bytes.size());
    return UploadNativeTgaGpu(gpu, bytes, policy, mipmapped, requestedSkip, textureOut);
}

} // namespace foreverviewer
