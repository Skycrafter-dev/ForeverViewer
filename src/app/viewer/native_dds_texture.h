#pragma once

#include "app/viewer/native_dxt_texture.h"
#include "app/viewer/native_texture_kernels.h"
#include "app/viewer/texture_load_profile.h"
#include "format/materials/native_bitmap_opacity.h"

#include "app/vk/gpu.h"
#include <limits>
#include <optional>

namespace foreverviewer {
namespace NativeDdsUploadDetail {

inline std::uint32_t ReadU32Le(const std::vector<unsigned char> &bytes,
                              std::size_t offset) {
    return static_cast<std::uint32_t>(bytes[offset]) |
            (static_cast<std::uint32_t>(bytes[offset + 1u]) << 8u) |
            (static_cast<std::uint32_t>(bytes[offset + 2u]) << 16u) |
            (static_cast<std::uint32_t>(bytes[offset + 3u]) << 24u);
}

}  // namespace NativeDdsUploadDetail

// Shared by displayed materials and floating shadow resources. Keep physical
// mip rebasing separate from row conversion and sampler MAXMIPLEVEL.
inline bool UploadNativeDdsBytes(vk::Gpu &gpu, const std::vector<unsigned char> &bytes,
                    bool srgb, vk::TextureId *nameOut,
                    std::uint32_t requestedMipSkip = 0u,
                    bool allowNarrowMipSkip = false,
                    bool rebaseMipSkip = false,
                    bool flipVertical = false,
                    std::optional<bool> *opacityEligible = nullptr,
                    bool *nativeDxtRows = nullptr) {
    using NativeDdsUploadDetail::ReadU32Le;
    TextureLoadScope profile(TextureProducer::DdsBlock, bytes.size());
    if (nameOut == nullptr || bytes.size() < 128u ||
        ReadU32Le(bytes, 0u) != 0x20534444u ||
        ReadU32Le(bytes, 4u) != 124u) {
        return false;
    }
    const std::uint32_t baseWidth = ReadU32Le(bytes, 16u);
    const std::uint32_t baseHeight = ReadU32Le(bytes, 12u);
    const std::uint32_t mipCount = std::max(ReadU32Le(bytes, 28u), 1u);
    const std::uint32_t fourCc = ReadU32Le(bytes, 84u);
    VkFormat format = VK_FORMAT_UNDEFINED;
    std::uint32_t blockBytes = 0u;
    std::uint32_t pixelBytes = 0u;
    // Native A01 keeps D3DSAMP_SRGBTEXTURE disabled for every sampler. TMUF's
    // DX9 shaders therefore operate directly on the archived color values.
    (void)srgb;
    if (fourCc == 0x31545844u) {
        format = VK_FORMAT_BC1_RGBA_UNORM_BLOCK;
        blockBytes = 8u;
    } else if (fourCc == 0x33545844u) {
        format = VK_FORMAT_BC2_UNORM_BLOCK;
        blockBytes = 16u;
    } else if (fourCc == 0x35545844u) {
        format = VK_FORMAT_BC3_UNORM_BLOCK;
        blockBytes = 16u;
    } else if (fourCc == 0u && ReadU32Le(bytes, 88u) == 24u) {
        profile.Producer(TextureProducer::DdsRgb);
        pixelBytes = 3u;
        format = VK_FORMAT_R8G8B8A8_UNORM;
    } else if (fourCc == 0u && ReadU32Le(bytes, 88u) == 32u) {
        profile.Producer(TextureProducer::DdsRgb);
        pixelBytes = 4u;
        format = VK_FORMAT_R8G8B8A8_UNORM;
    } else {
        return false;
    }
    const std::uint32_t mipSkip =
            ((baseWidth > 64u && baseHeight > 64u) || allowNarrowMipSkip)
            ? std::min(requestedMipSkip, mipCount - 1u)
            : 0u;
    const auto levelBytesAt = [&](std::uint32_t width, std::uint32_t height) {
        return blockBytes != 0u
                ? static_cast<std::size_t>((width + 3u) / 4u) * ((height + 3u) / 4u) * blockBytes
                : static_cast<std::size_t>(width) * pixelBytes * height;
    };
    // Every level must be present before the texture is made.
    {
        std::size_t offset = 128u;
        std::uint32_t width = baseWidth, height = baseHeight;
        for (std::uint32_t level = 0u; level < mipCount; ++level) {
            const std::size_t levelBytes = levelBytesAt(width, height);
            if (offset > bytes.size() || levelBytes > bytes.size() - offset) return false;
            offset += levelBytes;
            width = std::max(width / 2u, 1u);
            height = std::max(height / 2u, 1u);
        }
    }
    const std::uint32_t storedLevels = rebaseMipSkip ? mipCount - mipSkip : mipCount;
    vk::ImageDesc desc;
    desc.format = format;
    desc.width = rebaseMipSkip ? std::max(baseWidth >> mipSkip, 1u) : baseWidth;
    desc.height = rebaseMipSkip ? std::max(baseHeight >> mipSkip, 1u) : baseHeight;
    desc.mipLevels = storedLevels;
    const vk::TextureId texture = gpu.CreateTexture(desc, "dds");
    // Block levels as stored: one staged span and one copy for all of them.
    std::vector<vk::Gpu::LevelCopy> blockLevels;
    std::size_t blockBegin = 0u, blockEnd = 0u;
    std::size_t offset = 128u;
    std::uint32_t width = baseWidth, height = baseHeight;
    for (std::uint32_t level = 0u; level < mipCount; ++level) {
        const std::size_t levelBytes = levelBytesAt(width, height);
        const bool uploadLevel = !rebaseMipSkip || level >= mipSkip;
        const std::uint32_t destinationLevel = rebaseMipSkip && uploadLevel ? level - mipSkip : level;
        if (uploadLevel && blockBytes != 0u) {
            const unsigned char *levelSource = bytes.data() + offset;
            if (flipVertical) {
                FlipDxtLevelGpu(gpu, texture, destinationLevel, gpu.StageBytes(levelSource, levelBytes), width,
                                height, fourCc);
            } else {
                if (blockLevels.empty()) blockBegin = offset;
                blockLevels.push_back({destinationLevel, offset - blockBegin, width, height});
                blockEnd = offset + levelBytes;
            }
        } else if (uploadLevel) {
            const std::uint32_t masks[4] = {ReadU32Le(bytes, 92u), ReadU32Le(bytes, 96u), ReadU32Le(bytes, 100u),
                                            ReadU32Le(bytes, 104u)};
            if (!DecodeDdsRgbLevelGpu(gpu, texture, destinationLevel, gpu.StageBytes(bytes.data() + offset, levelBytes),
                                      width, height, pixelBytes, masks)) {
                gpu.DestroyTexture(texture);
                return false;
            }
        }
        offset += levelBytes;
        width = std::max(width / 2u, 1u);
        height = std::max(height / 2u, 1u);
    }
    if (!blockLevels.empty()) {
        const vk::Gpu::Bytes staged = gpu.StageBytes(bytes.data() + blockBegin, blockEnd - blockBegin);
        for (auto &level : blockLevels) level.offset += staged.offset;
        gpu.Record([&](VkCommandBuffer commands) {
            gpu.CopyLevelsToTexture(commands, texture, 0u, staged.Handle(), blockLevels);
        }, {staged.buffer});
    }
    vk::Texture &made = gpu.Tex(texture);
    made.sampling.addressU = made.sampling.addressV = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    made.sampling.minFilter = made.sampling.magFilter = VK_FILTER_LINEAR;
    made.sampling.mipmaps = storedLevels > 1u;
    made.sampling.mipmap = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    made.baseLevel = rebaseMipSkip ? 0u : mipSkip;
    made.maxLevel = storedLevels - 1u;
    if (opacityEligible != nullptr) {
        *opacityEligible = NativeDdsBlendFromOpacityEligible(
                bytes.data(), bytes.size(), mipSkip);
    }
    if (nativeDxtRows != nullptr) {
        *nativeDxtRows = flipVertical && blockBytes != 0u;
    }
    *nameOut = texture;
    return true;
}

}  // namespace foreverviewer
