#pragma once

// Textures the passes draw into, and the depth format they use.

#include "app/vk/gpu.h"

#include <cstdint>

namespace foreverviewer {

// A texture a pass draws into: color (or depth when the format is),
// sampled with `filter` and `address`, levels without mips by default.
inline vk::TextureId CreateRenderTexture(vk::Gpu &gpu, VkFormat format, std::uint32_t width, std::uint32_t height,
                                  VkFilter filter, VkSamplerAddressMode address, const char *name,
                                  std::uint32_t levels = 1u) {
    vk::ImageDesc desc;
    desc.format = format;
    desc.width = std::max(width, 1u);
    desc.height = std::max(height, 1u);
    desc.mipLevels = levels;
    desc.usage = vk::FormatAspect(format) & VK_IMAGE_ASPECT_COLOR_BIT
            ? VkImageUsageFlags(VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT)
            : VkImageUsageFlags(VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT);
    if (format == VK_FORMAT_R8_UNORM || format == VK_FORMAT_R16_SFLOAT || format == VK_FORMAT_R32_SFLOAT) {
        desc.swizzle = {VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_ZERO, VK_COMPONENT_SWIZZLE_ZERO,
                        VK_COMPONENT_SWIZZLE_ONE};
    }
    const vk::TextureId texture = gpu.CreateTexture(desc, name);
    vk::SamplerDesc &sampling = gpu.Sampling(texture);
    sampling.minFilter = sampling.magFilter = filter;
    sampling.addressU = sampling.addressV = sampling.addressW = address;
    sampling.mipmaps = levels > 1u;
    sampling.mipmap = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    return texture;
}

// GL's DEPTH_COMPONENT24: 24-bit depth where the device has it.
inline VkFormat Depth24Format(vk::Device &device) {
    return device.FormatSupports(VK_FORMAT_X8_D24_UNORM_PACK32,
                                 VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT)
            ? VK_FORMAT_X8_D24_UNORM_PACK32 : VK_FORMAT_D32_SFLOAT;
}

}  // namespace foreverviewer
