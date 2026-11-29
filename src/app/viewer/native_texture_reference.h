#pragma once

// The CPU texture producers the GPU kernels replace, kept as references for
// foreverviewer-texture-kernel-parity and the native fixture tests. Runtime
// code does not include this header.

#include "app/viewer/native_bitmap_upload.h"
#include "app/viewer/native_generated_l8_mips.h"
#include "app/viewer/native_image_mip_skip.h"
#include "app/viewer/native_tga_texture.h"
#include "engine/rendering/native_bitmap_mips.h"
#include "engine/rendering/plug_bitmap.h"

#include <cstdint>
#include <limits>
#include <vector>

namespace foreverviewer {
inline bool PrepareNativeTga(
        CPlugBitmap &bitmap, const std::vector<unsigned char> &bytes,
        const NativeBitmapMips::Policy &policy, bool mipmapped, bool heightDerived = false) {
    const auto usage = policy.flags4c & 255u;
    if (!(heightDerived ? (NativeHeightNormal::Usage(usage) || NativeHeightEffects::Usage(usage)) : NativeBitmapSurface::StaticUsage(usage)) ||
        (policy.flags4c & 0xff00u) != 0u) return false;
    CMwNodRef<CPlugFileTga> image(new CPlugFileTga());
    if (!image->ImportFromMemory(bytes.data(), bytes.size())) return false;
    const auto width = image->Width(), height = image->Height();
    const auto components = image->NativeLayout().Components();
    if (policy.flags50 & 0x180000u) {
        const unsigned border = ((policy.flags50 >> 6u) & 3u) + 1u;
        if (border > width || border > height || (components < 3u && !(policy.flags50 & 0x100000u))) return false;
    }
    // Native AddAlpha retains only the base image; a later first-alpha loop
    // on a multi-level RGB image would address outside that allocation.
    if (mipmapped && (width > 1u || height > 1u) && components < 4u &&
        (policy.flags50 & 8u) && !(policy.flags50 & 0x100000u)) return false;
    bitmap.SetImageProcessingPolicy(policy);
    bitmap.SetImage(image.Get());
    // The renderer supports full NPOT textures. Apply that local device
    // contract without mutating CPlugFileImg's process-wide capability.
    bitmap.SetIsNonPow2Conditional(0);
    bitmap.SetMipMapping(mipmapped);
    return bitmap.ReGenerate() != 0;
}

inline bool UploadPreparedNativeTga(vk::Gpu &gpu, CPlugBitmap &bitmap, bool mipmapped,
                                    std::uint32_t requestedSkip, vk::TextureId *textureOut) {
    if (!textureOut || !bitmap.Image()) return false;
    const auto &image = *bitmap.Image();
    const auto &layout = image.NativeLayout();
    const auto components = layout.Components(), levels = layout.StoredMipLevels();
    if (!levels || (components != 1u && components != 3u && components != 4u)) return false;
    const auto flags = bitmap.NativeFlags();
    const auto format = NativeStaticFormat(layout, flags[0], flags[1]);
    if (format == NativeBitmapSurface::Format::Unknown) return false;
    const bool repackNormal = (flags[0] & 255u) == 28u;
    if (repackNormal && components != 3u) return false;
    const auto skip = mipmapped ? std::min(NativeImageMipSkip(
            layout.width, layout.height, flags[1], requestedSkip), levels - 1u) : 0u;
    const vk::TextureId texture = CreateNativeBitmapTexture(
            gpu, format, std::max(layout.width >> skip, 1u), std::max(layout.height >> skip, 1u),
            levels - skip, mipmapped);
    if (texture == 0u) return false;
    auto width = layout.width, height = layout.height;
    bool uploaded = true;
    for (std::uint32_t level = 0u; level < levels; ++level) {
        if (level >= skip) {
            auto description = layout; description.width = width; description.height = height;
            std::uint32_t size = 0u;
            const auto *source = image.GetFaceLevel(0u, level, &size);
            std::uint32_t sourceMode = 0u;
            if (repackNormal) {
                // The original loop halves without clamping. Once either axis
                // becomes zero, SetPixels' zero-initialized tail is left intact.
                sourceMode = (layout.width >> level) && (layout.height >> level) ? 1u : 2u;
                description.flags = (description.flags & ~0x1cu) | (4u << 2u);
            }
            if (!UploadNativeBitmapLevel(gpu, texture, format, flags[0], description, source, size, level - skip,
                                         sourceMode)) {
                uploaded = false; break;
            }
        }
        width = std::max(width / 2u, 1u); height = std::max(height / 2u, 1u);
    }
    if (!uploaded) { gpu.DestroyTexture(texture); return false; }
    *textureOut = texture;
    return true;
}


inline bool UploadNativeDerivedBitmap(vk::Gpu &gpu, const PlugImageLayout &layout,
                                      const std::vector<unsigned char> &pixels,
                                      NativeBitmapSurface::Format format, std::uint32_t flags4c, std::uint32_t flags50,
                                      bool mipmapped, std::uint32_t requestedSkip, vk::TextureId *nameOut) {
    std::uint32_t total = 0u;
    if (!nameOut || !layout.ByteCount(true, &total) || pixels.size() < total) return false;
    const auto levels = layout.MipLevels();
    const auto skip = mipmapped ? std::min(NativeImageMipSkip(
            layout.width, layout.height, flags50, requestedSkip), levels - 1u) : 0u;
    const vk::TextureId texture = CreateNativeBitmapTexture(
            gpu, format, std::max(layout.width >> skip, 1u), std::max(layout.height >> skip, 1u),
            levels - skip, mipmapped);
    if (texture == 0u) return false;
    auto description = layout;
    std::size_t offset = 0u;
    for (unsigned level = 0u; level < levels; ++level) {
        const auto size = std::size_t(description.width) * description.height * description.Components() * description.ComponentByteCount();
        if (level >= skip && !UploadNativeBitmapLevel(gpu, texture, format, flags4c, description,
                pixels.data() + offset, size, level - skip)) {
            gpu.DestroyTexture(texture);
            return false;
        }
        offset += size;
        description.width = std::max(description.width / 2u, 1u); description.height = std::max(description.height / 2u, 1u);
    }
    *nameOut = texture;
    return true;
}


namespace NativeDdsUploadDetail {
inline bool DecodeDdsRgbLevel(const unsigned char *source,
                       std::size_t sourceByteCount,
                       std::uint32_t width, std::uint32_t height,
                       std::uint32_t pixelBytes,
                       std::uint32_t redMask, std::uint32_t greenMask,
                       std::uint32_t blueMask, std::uint32_t alphaMask,
                       std::vector<unsigned char> *rgba) {
    if (source == nullptr || rgba == nullptr ||
        (pixelBytes != 3u && pixelBytes != 4u) ||
        redMask == 0u || greenMask == 0u || blueMask == 0u) {
        return false;
    }
    const std::size_t rowBytes =
            static_cast<std::size_t>(width) * pixelBytes;
    if (height > 0u &&
        (rowBytes > sourceByteCount / height ||
         static_cast<std::uint64_t>(width) * height >
                 std::numeric_limits<std::size_t>::max() / 4u)) {
        return false;
    }
    rgba->resize(static_cast<std::size_t>(width) * height * 4u);
    const auto channel = [](std::uint32_t value, std::uint32_t mask,
                            unsigned char fallback) {
        if (mask == 0u) {
            return fallback;
        }
        std::uint32_t shift = 0u;
        while (((mask >> shift) & 1u) == 0u) {
            ++shift;
        }
        const std::uint32_t maximum = mask >> shift;
        const std::uint32_t component = (value & mask) >> shift;
        return static_cast<unsigned char>(
                (component * 255u + maximum / 2u) / maximum);
    };
    for (std::uint32_t row = 0u; row < height; ++row) {
        for (std::uint32_t column = 0u; column < width; ++column) {
            const unsigned char *pixel = source + row * rowBytes +
                    static_cast<std::size_t>(column) * pixelBytes;
            std::uint32_t value = pixel[0] |
                    (static_cast<std::uint32_t>(pixel[1]) << 8u) |
                    (static_cast<std::uint32_t>(pixel[2]) << 16u);
            if (pixelBytes == 4u) {
                value |= static_cast<std::uint32_t>(pixel[3]) << 24u;
            }
            const std::size_t output =
                    (static_cast<std::size_t>(row) * width + column) * 4u;
            (*rgba)[output] = channel(value, redMask, 0u);
            (*rgba)[output + 1u] = channel(value, greenMask, 0u);
            (*rgba)[output + 2u] = channel(value, blueMask, 0u);
            (*rgba)[output + 3u] = channel(value, alphaMask, 255u);
        }
    }
    return true;
}

}  // namespace NativeDdsUploadDetail

// CPlugBitmap::ComputeMipMapLevel (00842a60), generated power-of-two L8 row.
// Unsupported border-address/padded-source and border-fill cases retain level 0.
inline std::vector<std::vector<std::uint8_t>> NativeGeneratedL8MipLevels(
        const std::vector<std::uint8_t> &base, std::uint32_t bitmapFlags4c,
        std::uint32_t bitmapFlags50) {
    if (!NativeGeneratedL8MipmapsSupported(base.size(), bitmapFlags4c, bitmapFlags50)) return {};
    // This entry point is specifically the generated L8 producer, not a
    // normal-map encoding. Its existing guards are intentionally unchanged.
    NativeBitmapMips::Policy policy;
    policy.flags4c = bitmapFlags4c & ~255u; policy.flags50 = bitmapFlags50;
    std::vector<std::vector<std::uint8_t>> levels;
    if (!NativeBitmapMips::Generate(base, static_cast<std::uint32_t>(base.size()), 1u, 1u,
                                    1u, 0u, false, policy, levels)) return {};
    return levels;
}

// The viewer supplies no border color or alpha-fade table. Keep its existing
// supported domain while sharing the native CPU producers with CPlugBitmap.
inline std::vector<std::vector<std::uint8_t>> NativeProjectorMipLevels(
        const std::vector<std::uint8_t> &base,
        std::uint32_t width, std::uint32_t height, unsigned components,
        std::uint32_t flags4c, std::uint32_t flags50) {
    const unsigned addressU = (flags4c >> 25u) & 3u;
    const unsigned addressV = (flags4c >> 27u) & 3u;
    const bool powerOfTwo = NativeBitmapMips::PowerOfTwo(width) && NativeBitmapMips::PowerOfTwo(height);
    const unsigned usage = flags4c & 255u;
    if (!width || !height || width > (1u << 20u) || height > (1u << 20u) ||
        components == 0u || components > 4u ||
        static_cast<std::uint64_t>(width) * height * components != base.size() ||
        (flags50 & 0x180000u) != 0u || (flags4c & 0x20000000u) != 0u ||
        addressU == 3u || addressV == 3u ||
        (powerOfTwo && (usage == 10u || usage == 20u || usage == 27u || usage == 28u)) ||
        (!powerOfTwo && (addressU == 1u || addressV == 1u))) return {};
    NativeBitmapMips::Policy policy; policy.flags4c = flags4c; policy.flags50 = flags50;
    std::vector<NativeBitmapMips::Bytes> levels;
    if (!NativeBitmapMips::Generate(base, width, height, 1u, components, 0u, false, policy, levels)) return {};
    return levels;
}

}  // namespace foreverviewer
