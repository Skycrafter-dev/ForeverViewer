#pragma once

#include "app/viewer/native_generated_l8_mips.h"
#include "app/viewer/native_mip_kernels.h"

#include "app/vk/gpu.h"

#include <cmath>
#include <cstring>
#include <string>

namespace foreverviewer {

inline bool NativeGeneratedSpecularSamplerSupported(
        std::uint32_t size, std::uint32_t bitmapFlags4c,
        std::uint32_t bitmapFlags50, std::uint32_t samplerFlags) {
    // RecordNewStageBegin (0096b820) resolves explicit and bitmap-default
    // samplers alike. Tree-LOD bias still needs its per-draw producer.
    return (samplerFlags & 0x80u) == 0u &&
            NativeGeneratedL8MipmapsSupported(size, bitmapFlags4c, bitmapFlags50);
}

inline std::string NativeGeneratedSpecularLutKey(
        std::uint32_t size, float exponent, std::uint32_t bitmapFlags4c,
        std::uint32_t bitmapFlags50) {
    std::uint32_t exponentBits = 0u;
    std::memcpy(&exponentBits, &exponent, sizeof(exponentBits));
    return "#filegen-specular-lut:" + std::to_string(size) + ":" +
            std::to_string(exponentBits) + ":" + std::to_string(bitmapFlags4c) +
            ":" + std::to_string(bitmapFlags50);
}

inline bool UploadNativeSpecularLut(vk::Gpu &gpu,
        std::uint32_t size, float exponent, std::uint32_t bitmapFlags4c,
        std::uint32_t bitmapFlags50, vk::TextureId *nameOut) {
    if (nameOut == nullptr || size < 2u || size > (1u << 20u) ||
        !std::isfinite(exponent) || exponent < 0.0f) {
        return false;
    }
    std::vector<std::uint8_t> pixels(size);
    for (std::uint32_t index = 0u; index < size; ++index) {
        const float coordinate = static_cast<float>(index) / static_cast<float>(size - 1u);
        pixels[index] = static_cast<std::uint8_t>(std::pow(coordinate, exponent) * 255.0f);
    }
    // The generated L8 producer's chain (NativeGeneratedL8MipLevels) on the GPU.
    const vk::Gpu::Bytes base = gpu.StageBytes(pixels.data(), pixels.size());
    GpuMipChain chain;
    if (NativeGeneratedL8MipmapsSupported(pixels.size(), bitmapFlags4c, bitmapFlags50)) {
        NativeBitmapMips::Policy policy;
        policy.flags4c = bitmapFlags4c & ~255u;
        policy.flags50 = bitmapFlags50;
        if (!GenerateNativeMipsGpu(gpu, base, pixels.size(), size, 1u, 1u, 1u, 0u, false, policy, &chain)) {
            chain = {};
        }
    }
    vk::ImageDesc desc;
    desc.format = VK_FORMAT_R8_UNORM;
    // D3DFMT_L8: luminance in every colour channel, opaque alpha.
    desc.swizzle = {VK_COMPONENT_SWIZZLE_R, VK_COMPONENT_SWIZZLE_R, VK_COMPONENT_SWIZZLE_R,
                    VK_COMPONENT_SWIZZLE_ONE};
    desc.width = size;
    desc.height = 1u;
    desc.mipLevels = static_cast<std::uint32_t>(chain.offsets.size()) + 1u;
    const vk::TextureId texture = gpu.CreateTexture(desc, "specular lut");
    gpu.Record([&](VkCommandBuffer commands) {
        gpu.CopyToTexture(commands, texture, 0u, 0u, base.Handle(), base.offset, size, 1u);
        for (std::size_t level = 0u; level < chain.offsets.size(); ++level) {
            gpu.CopyToTexture(commands, texture, static_cast<std::uint32_t>(level + 1u), 0u, chain.levels.Handle(),
                              chain.offsets[level], static_cast<std::uint32_t>(chain.sizes[level]), 1u);
        }
    }, {base.buffer, chain.levels.buffer});
    vk::SamplerDesc &sampling = gpu.Sampling(texture);
    sampling.addressU = sampling.addressV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    // Effective material samplers select mip filtering independently of storage.
    sampling.minFilter = sampling.magFilter = VK_FILTER_LINEAR;
    sampling.mipmaps = false;
    *nameOut = texture;
    return true;
}
} // namespace foreverviewer
