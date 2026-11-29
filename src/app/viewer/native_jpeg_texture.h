#pragma once

#include "app/viewer/native_jpeg_image.h"
#include "app/viewer/native_mip_kernels.h"
#include "app/viewer/native_image_mip_skip.h"
#include "app/viewer/native_bitmap_upload.h"
#include "app/viewer/texture_load_profile.h"


#include <algorithm>
#include <string>

namespace foreverviewer {

inline std::uint32_t NativeJpegMipSkip(
        std::uint32_t width, std::uint32_t height,
        std::uint32_t flags50, std::uint32_t requestedSkip) {
    return NativeImageMipSkip(width, height, flags50, requestedSkip);
}

inline std::string NativeJpegBitmapKey(std::uint32_t flags4c, std::uint32_t flags50) {
    return "#jpeg-bitmap:" + std::to_string(flags4c) + ":" + std::to_string(flags50);
}

inline bool UploadNativeJpeg(vk::Gpu &gpu,
        const std::vector<unsigned char> &bytes,
        std::uint32_t flags4c, std::uint32_t flags50,
        bool mipmapped, std::uint32_t requestedSkip, vk::TextureId *textureOut) {
    // Only ordinary RGB images, not height/normal conversion or render targets.
    if (textureOut == nullptr || (flags4c & 255u) != 0u) return false;
    TextureLoadScope profile(TextureProducer::Jpeg, bytes.size());
    const auto image = DecodeNativeJpeg(bytes.data(), bytes.size());
    if (!image) return false;
    // The decoded RGBA rows go to the GPU; the projector mip chain and the
    // RGB keeper conversion run there.
    const std::uint32_t baseWidth = image->width, baseHeight = image->height;
    const vk::Gpu::Bytes base = gpu.StageBytes(image->pixels.data(), image->pixels.size());
    GpuMipChain chain;
    if (mipmapped) {
        // NativeProjectorMipLevels' domain, then the native chain.
        const unsigned addressU = (flags4c >> 25u) & 3u, addressV = (flags4c >> 27u) & 3u;
        const bool powerOfTwo = NativeBitmapMips::PowerOfTwo(baseWidth) && NativeBitmapMips::PowerOfTwo(baseHeight);
        const bool supported = baseWidth <= (1u << 20u) && baseHeight <= (1u << 20u) &&
                (flags50 & 0x180000u) == 0u && (flags4c & 0x20000000u) == 0u && addressU != 3u && addressV != 3u &&
                !(!powerOfTwo && (addressU == 1u || addressV == 1u));
        NativeBitmapMips::Policy policy;
        policy.flags4c = flags4c;
        policy.flags50 = flags50;
        const bool generated = supported && GenerateNativeMipsGpu(gpu, base, image->pixels.size(), baseWidth,
                                                                  baseHeight, 1u, 4u, 0u, false, policy, &chain);
        if ((baseWidth > 1u || baseHeight > 1u) && (!generated || chain.offsets.empty())) return false;
    }
    const std::uint32_t levels = static_cast<std::uint32_t>(chain.offsets.size());
    const auto skip = mipmapped ? std::min<std::uint32_t>(
            NativeJpegMipSkip(baseWidth, baseHeight, flags50, requestedSkip), levels) : 0u;
    auto width = baseWidth;
    auto height = baseHeight;
    PlugImageLayout description{width, height, 1u, 0x800du};
    const auto format = NativeStaticFormat(description, flags4c, flags50);
    const vk::TextureId texture = CreateNativeBitmapTexture(
            gpu, format, std::max(width >> skip, 1u), std::max(height >> skip, 1u), levels + 1u - skip, mipmapped);
    if (texture == 0u) return false;
    // UpLoadTextureLevel (00964880) copies CPU rows without another flip.
    // RGB storage models X8R8G8B8: the unused native X byte is not alpha.
    // The RGBA levels are read as BGR texels (source mode 3).
    for (std::uint32_t level = 0u; level <= levels; ++level) {
        if (level >= skip) {
            vk::Gpu::Bytes at = level ? vk::Gpu::Bytes{chain.levels.buffer, chain.offsets[level - 1u]} : base;
            description.width = width; description.height = height;
            if (!ConvertNativeBitmapLevel(gpu, texture, format, flags4c, description, at, level - skip, 3u)) {
                gpu.DestroyTexture(texture); return false;
            }
        }
        width = std::max(width / 2u, 1u);
        height = std::max(height / 2u, 1u);
    }
    *textureOut = texture;
    return true;
}

} // namespace foreverviewer
