#pragma once

// Scene textures (the sandbox's images) as RGBA8 textures: their level 0
// decoded on the GPU from the encoded file (DdsFormat / TgaFormat decodes,
// reproduced by kernels), or uploaded as given when the scene holds
// decoded texels; then GPU-generated mips, as UploadRgbaTexture made them.

#include "app/viewer/native_texture_kernels.h"
#include "app/viewer/native_tga_gpu.h"
#include "format/materials/encoded_texture.h"

#include <forevervalidator/experimental/physics_sandbox_types.h>

#include <optional>
#include <utility>
#include <vector>

namespace foreverviewer {

// Whether the texture has texels a renderer can make (decoded or encoded).
inline bool SceneTextureUsable(const forevervalidator::experimental::PhysicsSandboxRenderTexture &source) {
    return source.width != 0u && source.height != 0u &&
            (source.encoded != nullptr ||
             source.rgbaPixels.size() == static_cast<std::size_t>(source.width) * source.height * 4u);
}

// 0 when the texture has no usable texels.
inline vk::TextureId UploadSceneTextureRgba(vk::Gpu &gpu,
                                            const forevervalidator::experimental::PhysicsSandboxRenderTexture &source,
                                            bool mipmapped, const char *name) {
    if (!SceneTextureUsable(source)) return 0u;
    vk::TextureId texture = 0u;
    if (source.encoded == nullptr) {
        std::uint32_t levels = 1u;
        if (mipmapped) {
            for (std::uint32_t axis = std::max(source.width, source.height); axis > 1u; axis /= 2u) ++levels;
        }
        vk::ImageDesc desc;
        desc.width = source.width;
        desc.height = source.height;
        desc.mipLevels = levels;
        texture = gpu.CreateTexture(desc, name);
        gpu.Upload(texture, 0u, 0u, 0u, 0u, source.width, source.height, source.rgbaPixels.data(),
                   source.rgbaPixels.size());
    } else {
        const auto &bytes = *source.encoded;
        const auto kind = static_cast<EncodedTexture::Kind>(source.encodedKind);
        if (kind == EncodedTexture::Kind::Tga) {
            std::uint32_t width = 0u, height = 0u;
            if (!DecodeTgaRgbaGpu(gpu, bytes, mipmapped, name, &texture, &width, &height)) return 0u;
        } else {
            const auto layout = EncodedTexture::Detail::Dds(bytes.data(), bytes.size());
            if (!layout || layout->levels.empty()) return 0u;
            const std::uint32_t width = layout->levels[0].width, height = layout->levels[0].height;
            std::uint32_t levels = 1u;
            if (mipmapped) {
                for (std::uint32_t axis = std::max(width, height); axis > 1u; axis /= 2u) ++levels;
            }
            vk::ImageDesc desc;
            desc.width = width;
            desc.height = height;
            desc.mipLevels = levels;
            texture = gpu.CreateTexture(desc, name);
            const std::size_t levelBytes = layout->blockBytes != 0u
                    ? std::size_t((width + 3u) / 4u) * ((height + 3u) / 4u) * layout->blockBytes
                    : std::size_t(width) * height * layout->pixelBytes;
            const vk::Gpu::Bytes staged = gpu.StageBytes(bytes.data() + layout->offsets[0], levelBytes);
            const bool decoded = layout->blockBytes != 0u
                    ? DecodeDxtRgbaLevelGpu(gpu, texture, 0u, staged, width, height, layout->fourCc)
                    : DecodeDdsRgbLevelGpu(gpu, texture, 0u, staged, width, height, layout->pixelBytes,
                                           layout->masks, 0u, false);
            if (!decoded) {
                gpu.DestroyTexture(texture);
                return 0u;
            }
        }
    }
    if (mipmapped) gpu.GenerateMipmaps(texture);
    vk::SamplerDesc &sampling = gpu.Sampling(texture);
    sampling.addressU = sampling.addressV = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    sampling.minFilter = sampling.magFilter = VK_FILTER_LINEAR;
    sampling.mipmaps = mipmapped;
    sampling.mipmap = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    return texture;
}

// Every level of a scene texture as the CPU decode gives them (the DDS
// chain level by level, TGA one level, or the scene's own decoded levels),
// as RGBA8 texels in one GPU buffer: level i at levels[i].offset in
// `texels` (16-byte aligned), sizes as mipLevels[i] (the base when there
// are none). For consumers that read texels exactly (the light-map bake);
// keep `texels.buffer` while the GPU reads it. False when unusable.
struct SceneTextureLevels {
    struct Level { std::uint32_t width = 0u, height = 0u; VkDeviceSize offset = 0u; };
    vk::Gpu::Bytes texels;
    std::vector<Level> levels;
};

inline bool DecodeSceneTextureLevels(vk::Gpu &gpu,
                                     const forevervalidator::experimental::PhysicsSandboxRenderTexture &source,
                                     SceneTextureLevels *out) {
    if (!SceneTextureUsable(source) || out == nullptr) return false;
    out->levels.clear();
    const auto kind = static_cast<EncodedTexture::Kind>(source.encodedKind);
    if (source.encoded != nullptr && kind == EncodedTexture::Kind::Tga) {
        std::uint32_t width = 0u, height = 0u;
        if (!DecodeTgaRgbaBytesGpu(gpu, *source.encoded, &out->texels, &width, &height)) return false;
        out->levels.push_back({width, height, out->texels.offset});
        return true;
    }
    // Sizes and the bytes each level occupies, laid out in one allocation.
    std::vector<std::pair<std::uint32_t, std::uint32_t>> sizes;
    std::optional<EncodedTexture::Detail::DdsLayout> layout;
    if (source.encoded != nullptr) {
        layout = EncodedTexture::Detail::Dds(source.encoded->data(), source.encoded->size());
        if (!layout || layout->levels.empty()) return false;
        for (const auto &level : layout->levels) sizes.push_back({level.width, level.height});
    } else if (!source.mipLevels.empty()) {
        for (const auto &level : source.mipLevels) {
            if (level.rgbaPixels.size() != std::size_t(level.width) * level.height * 4u) return false;
            sizes.push_back({level.width, level.height});
        }
    } else {
        sizes.push_back({source.width, source.height});
    }
    VkDeviceSize total = 0u;
    for (const auto &size : sizes) {
        out->levels.push_back({size.first, size.second, total});
        total += (VkDeviceSize(size.first) * size.second * 4u + 15u) / 16u * 16u;
    }
    out->texels = gpu.Scratch(total);
    for (auto &level : out->levels) level.offset += out->texels.offset;
    if (source.encoded == nullptr) {
        // Decoded texels from the scene: copied as they are.
        for (std::size_t index = 0u; index < sizes.size(); ++index) {
            const auto &pixels = source.mipLevels.empty() ? source.rgbaPixels : source.mipLevels[index].rgbaPixels;
            const vk::Gpu::Bytes staged = gpu.StageBytes(pixels.data(), pixels.size());
            const VkBufferCopy copy{staged.offset, out->levels[index].offset, pixels.size()};
            const vk::Gpu::Bytes target = out->texels;
            gpu.Record([&](VkCommandBuffer commands) {
                vkCmdCopyBuffer(commands, staged.Handle(), target.Handle(), 1u, &copy);
            }, {staged.buffer, target.buffer});
        }
        return true;
    }
    vk::Kernels &kernels = gpu.GetKernels();
    for (std::size_t index = 0u; index < sizes.size(); ++index) {
        const std::uint32_t width = sizes[index].first, height = sizes[index].second;
        const std::size_t levelBytes = layout->blockBytes != 0u
                ? std::size_t((width + 3u) / 4u) * ((height + 3u) / 4u) * layout->blockBytes
                : std::size_t(width) * height * layout->pixelBytes;
        const vk::Gpu::Bytes staged = gpu.StageBytes(source.encoded->data() + layout->offsets[index], levelBytes);
        const std::uint32_t texels = width * height;
        const vk::Gpu::Bytes target = out->texels;
        const std::uint32_t dstOffset = static_cast<std::uint32_t>(out->levels[index].offset);
        if (layout->blockBytes != 0u) {
            struct Push { std::uint32_t srcOffset, dstOffset, width, height, fourCc; } push{
                    static_cast<std::uint32_t>(staged.offset), dstOffset, width, height, layout->fourCc};
            const VkPipeline pipeline = kernels.Get("dxt-rgba", NativeTextureKernels::DxtRgbaBody);
            gpu.Record([&](VkCommandBuffer commands) {
                kernels.Run(commands, pipeline, {staged.Handle(), target.Handle()}, &push, sizeof push,
                            (texels + 63u) / 64u);
            }, {staged.buffer, target.buffer});
        } else {
            struct Push { std::uint32_t srcOffset, dstOffset, width, height, pixelBytes, masks[4]; } push{
                    static_cast<std::uint32_t>(staged.offset), dstOffset, width, height, layout->pixelBytes,
                    {layout->masks[0], layout->masks[1], layout->masks[2], layout->masks[3]}};
            const VkPipeline pipeline = kernels.Get("dds-rgb", NativeTextureKernels::DdsRgbBody);
            gpu.Record([&](VkCommandBuffer commands) {
                kernels.Run(commands, pipeline, {staged.Handle(), target.Handle()}, &push, sizeof push,
                            (texels + 63u) / 64u);
            }, {staged.buffer, target.buffer});
        }
    }
    return true;
}

}  // namespace foreverviewer
