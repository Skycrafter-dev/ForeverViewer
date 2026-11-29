#pragma once

// The colour a light projector takes from its image (ComputeColorFromBitmap
// Projector): the first texel of the last level of the image's chain. The
// levels are decoded and generated on the GPU (the archived DDS chain's
// last level, or the native projector mip chain of decoded RGBA texels)
// and the one texel is read back.

#include "app/viewer/native_mip_kernels.h"
#include "app/viewer/native_texture_kernels.h"
#include "format/materials/encoded_texture.h"

#include <array>
#include <optional>

namespace foreverviewer {

// A DDS image: the decoded first texel of its last archived level, when it
// has more than one and no border forcing applies.
inline std::optional<std::array<std::uint8_t, 3u>> ProjectorDdsColorGpu(vk::Gpu &gpu,
                                                                        const std::vector<unsigned char> &bytes,
                                                                        std::uint32_t flags50) {
    const auto layout = EncodedTexture::Detail::Dds(bytes.data(), bytes.size());
    if (!layout || layout->levels.size() <= 1u || (flags50 & 0x180000u) != 0u) return std::nullopt;
    const std::size_t last = layout->levels.size() - 1u;
    const std::uint32_t width = layout->levels[last].width, height = layout->levels[last].height;
    const std::size_t levelBytes = layout->blockBytes != 0u
            ? std::size_t((width + 3u) / 4u) * ((height + 3u) / 4u) * layout->blockBytes
            : std::size_t(width) * height * layout->pixelBytes;
    const vk::Gpu::Bytes source = gpu.StageBytes(bytes.data() + layout->offsets[last], levelBytes);
    const vk::Gpu::Bytes output = gpu.Scratch(std::size_t(width) * height * 4u);
    vk::Kernels &kernels = gpu.GetKernels();
    const std::uint32_t texels = width * height;
    if (layout->blockBytes != 0u) {
        struct Push { std::uint32_t srcOffset, dstOffset, width, height, fourCc; } push{
                static_cast<std::uint32_t>(source.offset), static_cast<std::uint32_t>(output.offset), width, height,
                layout->fourCc};
        const VkPipeline pipeline = kernels.Get("dxt-rgba", NativeTextureKernels::DxtRgbaBody);
        gpu.Record([&](VkCommandBuffer commands) {
            kernels.Run(commands, pipeline, {source.Handle(), output.Handle()}, &push, sizeof push,
                        (texels + 63u) / 64u);
        }, {source.buffer, output.buffer});
    } else {
        struct Push { std::uint32_t srcOffset, dstOffset, width, height, pixelBytes, masks[4]; } push{
                static_cast<std::uint32_t>(source.offset), static_cast<std::uint32_t>(output.offset), width, height,
                layout->pixelBytes, {layout->masks[0], layout->masks[1], layout->masks[2], layout->masks[3]}};
        const VkPipeline pipeline = kernels.Get("dds-rgb", NativeTextureKernels::DdsRgbBody);
        gpu.Record([&](VkCommandBuffer commands) {
            kernels.Run(commands, pipeline, {source.Handle(), output.Handle()}, &push, sizeof push,
                        (texels + 63u) / 64u);
        }, {source.buffer, output.buffer});
    }
    const auto texel = gpu.ReadBytes(output, 4u);
    return std::array<std::uint8_t, 3u>{static_cast<std::uint8_t>(texel[0]), static_cast<std::uint8_t>(texel[1]),
                                        static_cast<std::uint8_t>(texel[2])};
}

// Decoded RGBA texels on the GPU: the first texel of the last level of the
// native projector chain (NativeProjectorMipLevels), when the bitmap is
// mipmapped and the chain exists.
inline std::optional<std::array<std::uint8_t, 3u>> ProjectorRgbaColorGpu(vk::Gpu &gpu, const vk::Gpu::Bytes &rgba,
                                                                         std::uint32_t width, std::uint32_t height,
                                                                         std::uint32_t flags4c,
                                                                         std::uint32_t flags50) {
    if ((flags4c & 0x100000u) == 0u) return std::nullopt;
    const unsigned addressU = (flags4c >> 25u) & 3u, addressV = (flags4c >> 27u) & 3u;
    const bool powerOfTwo = NativeBitmapMips::PowerOfTwo(width) && NativeBitmapMips::PowerOfTwo(height);
    const unsigned usage = flags4c & 255u;
    if (!width || !height || width > (1u << 20u) || height > (1u << 20u) || (flags50 & 0x180000u) != 0u ||
        (flags4c & 0x20000000u) != 0u || addressU == 3u || addressV == 3u ||
        (powerOfTwo && (usage == 10u || usage == 20u || usage == 27u || usage == 28u)) ||
        (!powerOfTwo && (addressU == 1u || addressV == 1u))) return std::nullopt;
    NativeBitmapMips::Policy policy;
    policy.flags4c = flags4c;
    policy.flags50 = flags50;
    GpuMipChain chain;
    if (!GenerateNativeMipsGpu(gpu, rgba, std::size_t(width) * height * 4u, width, height, 1u, 4u, 0u, false, policy,
                               &chain) ||
        chain.offsets.empty()) return std::nullopt;
    const auto texel = gpu.ReadBytes({chain.levels.buffer, chain.offsets.back()}, 4u);
    return std::array<std::uint8_t, 3u>{static_cast<std::uint8_t>(texel[0]), static_cast<std::uint8_t>(texel[1]),
                                        static_cast<std::uint8_t>(texel[2])};
}

}  // namespace foreverviewer
