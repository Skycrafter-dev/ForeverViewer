#pragma once

#include "engine/rendering/native_bitmap_surface.h"
#include "app/vk/gpu.h"
#include "app/viewer/native_texture_kernels.h"

#include <glm/gtc/packing.hpp>

#include <vector>

namespace foreverviewer {

// How a native bitmap surface format is stored and sampled: the Vulkan
// format holding NativeBitmapSurface::Convert's bytes (BGR rows widened to
// BGRA), and the swizzle that makes shaders see D3D9's channels.
struct NativeBitmapImage {
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkComponentMapping swizzle{VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY,
                               VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY};
    bool widenBgr = false;
};

inline NativeBitmapImage NativeImageFormat(NativeBitmapSurface::Format format) {
    using F = NativeBitmapSurface::Format;
    constexpr auto I = VK_COMPONENT_SWIZZLE_IDENTITY;
    constexpr auto R = VK_COMPONENT_SWIZZLE_R, G = VK_COMPONENT_SWIZZLE_G, B = VK_COMPONENT_SWIZZLE_B,
                   A = VK_COMPONENT_SWIZZLE_A, One = VK_COMPONENT_SWIZZLE_ONE;
    switch (format) {
    case F::Rgb8: return {VK_FORMAT_B8G8R8A8_UNORM, {I, I, I, One}, true};
    // X8R8G8B8 and X1R5G5B5: the unused native byte/bit is not alpha.
    case F::Xrgb8: return {VK_FORMAT_B8G8R8A8_UNORM, {I, I, I, One}};
    case F::Argb8: return {VK_FORMAT_B8G8R8A8_UNORM};
    case F::Rgb565: return {VK_FORMAT_R5G6B5_UNORM_PACK16};
    case F::Xrgb1555: return {VK_FORMAT_A1R5G5B5_UNORM_PACK16, {I, I, I, One}};
    case F::Argb1555: return {VK_FORMAT_A1R5G5B5_UNORM_PACK16};
    // A4R4G4B4 words in B4G4R4A4 storage (the mandatory 4444 format): its
    // B field holds alpha, G red, R green, A blue.
    case F::Argb4444: return {VK_FORMAT_B4G4R4A4_UNORM_PACK16, {G, R, A, B}};
    case F::L8: return {VK_FORMAT_R8_UNORM, {R, R, R, One}};
    case F::Qwvu8888: return {VK_FORMAT_R8G8B8A8_SNORM};
    case F::Abgr2101010: return {VK_FORMAT_A2B10G10R10_UNORM_PACK32};
    case F::Gr1616: return {VK_FORMAT_R16G16_UNORM, {R, G, One, One}};
    case F::Vu88: return {VK_FORMAT_R8G8_SNORM, {R, G, One, One}};
    case F::Vu1616: return {VK_FORMAT_R16G16_SNORM, {R, G, One, One}};
    case F::Awvu2101010: return {VK_FORMAT_R16G16B16A16_SFLOAT};
    default: return {};
    }
}

inline bool NativeFormatSupported(NativeBitmapSurface::Format format) {
    return NativeImageFormat(format).format != VK_FORMAT_UNDEFINED;
}

inline NativeBitmapSurface::Format NativeStaticFormat(
        const PlugImageLayout &image, std::uint32_t flags4c, std::uint32_t flags50) {
    return NativeBitmapSurface::Select(image, flags4c, flags50, 32u, [](auto format) {
        // DX9's XRGB keeper and RGB8 have the same sampled channels.
        return format != NativeBitmapSurface::Format::Rgb8 && NativeFormatSupported(format);
    });
}

// A 2D texture for a native bitmap with `levels` levels, sampled as the
// static keepers sample (repeat, trilinear when mipmapped).
inline vk::TextureId CreateNativeBitmapTexture(vk::Gpu &gpu, NativeBitmapSurface::Format format,
                                               std::uint32_t width, std::uint32_t height,
                                               std::uint32_t levels, bool mipmapped) {
    const NativeBitmapImage image = NativeImageFormat(format);
    if (image.format == VK_FORMAT_UNDEFINED) return 0u;
    vk::ImageDesc desc;
    desc.format = image.format;
    desc.swizzle = image.swizzle;
    desc.width = width;
    desc.height = height;
    desc.mipLevels = std::max(levels, 1u);
    const vk::TextureId texture = gpu.CreateTexture(desc, "native bitmap");
    vk::SamplerDesc &sampling = gpu.Sampling(texture);
    sampling.addressU = sampling.addressV = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    sampling.minFilter = sampling.magFilter = VK_FILTER_LINEAR;
    sampling.mipmaps = mipmapped;
    sampling.mipmap = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    return texture;
}

// Converts one level of a native bitmap into its texture's format and
// writes it to `level`: the bytes go to the GPU as they are and a kernel
// converts them (NativeTextureKernels::SurfaceBody). `sourceMode` as
// ConvertNativeBitmapLevel's (1: 3-component normals repacked, 2: zeros).
inline bool UploadNativeBitmapLevel(vk::Gpu &gpu, vk::TextureId texture, NativeBitmapSurface::Format format,
                                    std::uint32_t usage, const PlugImageLayout &image,
                                    const unsigned char *source, std::size_t sourceSize, std::uint32_t level,
                                    std::uint32_t sourceMode = 0u) {
    if (!NativeFormatSupported(format) || !image.width || !image.height) return false;
    const std::size_t stride = sourceMode == 1u ? 3u : sourceMode == 2u ? 0u
            : std::size_t(image.Components()) * image.ComponentByteCount();
    const std::size_t bytes = std::size_t(image.width) * image.height * stride;
    if (sourceMode != 2u && (source == nullptr || stride == 0u || sourceSize < bytes)) return false;
    const vk::Gpu::Bytes staged = sourceMode == 2u ? gpu.Scratch(4u) : gpu.StageBytes(source, bytes);
    return ConvertNativeBitmapLevel(gpu, texture, format, usage, image, staged, level, sourceMode);
}

}  // namespace foreverviewer
