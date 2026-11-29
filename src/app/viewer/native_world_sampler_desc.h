#pragma once

#include "app/viewer/world_light_binding.h"
#include "app/vk/resources.h"

#include <array>
#include <cstdint>
#include <cstring>

namespace foreverviewer {

// The sampling state of a native world sampler (CDx9ShaderKeeper's 2D
// stage): addresses, filters, LOD bias, minimum LOD, border and anisotropy.
inline vk::SamplerDesc NativeWorldSamplerDesc(
        const NativeWorldSamplerState &state, bool anisotropySupported,
        float configuredAnisotropy, float hardwareAnisotropy) {
    constexpr VkSamplerAddressMode addresses[]{
            VK_SAMPLER_ADDRESS_MODE_REPEAT, VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT,
            VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER};
    const bool point = state.filtering == 0u;
    vk::SamplerDesc desc;
    desc.addressU = addresses[state.address[0]];
    desc.addressV = addresses[state.address[1]];
    // The native 2D keeper does not submit ADDRESSW.
    desc.addressW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    desc.magFilter = desc.minFilter = point ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
    desc.mipmaps = state.mipFiltering != 0u;
    desc.mipmap = state.mipFiltering == 1u ? VK_SAMPLER_MIPMAP_MODE_NEAREST : VK_SAMPLER_MIPMAP_MODE_LINEAR;
    desc.lodBias = state.lodBias;
    desc.minLod = static_cast<float>(state.minimumMipLevel);
    desc.border = {static_cast<float>((state.borderColor >> 16u) & 255u) / 255.0f,
                   static_cast<float>((state.borderColor >> 8u) & 255u) / 255.0f,
                   static_cast<float>(state.borderColor & 255u) / 255.0f,
                   static_cast<float>(state.borderColor >> 24u) / 255.0f};
    desc.anisotropy = anisotropySupported
            ? NativeWorldSamplerAnisotropy(state.filtering == 3u, false, configuredAnisotropy, hardwareAnisotropy)
            : 1.0f;
    return desc;
}

}  // namespace foreverviewer
