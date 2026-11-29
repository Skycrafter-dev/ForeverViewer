#pragma once

#include "app/viewer/texture_load_profile.h"
#include "app/vk/gpu.h"

#include <algorithm>
#include <cstdint>
#include <vector>

namespace foreverviewer {

// Writes a decoded RGB565 frame to level 0 and, for mipmapped video, the
// rest of the chain from it.
inline void WriteNativeBinkFrame(vk::Gpu &gpu, vk::TextureId texture,
        std::uint32_t width, std::uint32_t height,
        const std::uint16_t *pixels, bool mipmapped) {
    gpu.Upload(texture, 0u, 0u, 0u, 0u, width, height, pixels, std::size_t(width) * height * 2u);
    // Keeper Create (00966c60) uses AUTOGENMIPMAP for video updates, not
    // CPlugBitmap's CPU/projector mip chain. No quality mip skip applies.
    if (mipmapped) gpu.GenerateMipmaps(texture);
}

inline bool UploadNativeBinkFrame(vk::Gpu &gpu,
        std::uint32_t width, std::uint32_t height,
        const std::vector<std::uint16_t> &pixels,
        bool mipmapped, vk::TextureId *textureOut) {
    TextureLoadScope profile(TextureProducer::Bink, pixels.size() * 2u);
    if (textureOut == nullptr || width == 0u || height == 0u ||
        static_cast<std::uint64_t>(width) * height != pixels.size()) return false;
    unsigned levels = 0u;
    if (mipmapped) {
        for (auto axis = std::max(width, height); axis > 1u; axis /= 2u) ++levels;
    }
    vk::ImageDesc desc;
    desc.format = VK_FORMAT_R5G6B5_UNORM_PACK16;
    desc.width = width;
    desc.height = height;
    desc.mipLevels = levels + 1u;
    const vk::TextureId texture = gpu.CreateTexture(desc, "bink video");
    vk::SamplerDesc &sampling = gpu.Sampling(texture);
    sampling.addressU = sampling.addressV = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    sampling.minFilter = sampling.magFilter = VK_FILTER_LINEAR;
    sampling.mipmaps = mipmapped;
    WriteNativeBinkFrame(gpu, texture, width, height, pixels.data(), mipmapped);
    *textureOut = texture;
    return true;
}

} // namespace foreverviewer
