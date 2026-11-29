#pragma once

#include "native_plug_sampler.h"
#include "app/vk/resources.h"

#include <algorithm>
#include <stdexcept>

namespace foreverviewer {

// DxvkSamplerKey at a6764047 stores unsigned 4.8 LOD and signed 6.8 bias.
// Keep this device quantization after the original game's float arithmetic.
inline float NativePlugSamplerFixedLod(float value, bool bias) {
    if (value != value) return 0.0f;
    float scaled = std::clamp(value * 256.0f, bias ? -8192.0f : 0.0f, bias ? 8191.0f : 4095.0f);
    scaled += scaled < 0.0f ? -0.5f : 0.5f;
    return static_cast<float>(static_cast<std::int32_t>(scaled)) / 256.0f;
}

// Non-comparison 2D binding under the audited DXVK default sampler options.
// Texture view ownership (including sRGB) remains separate from samplers.
inline vk::SamplerDesc NativePlugSampler(const NativePlugSamplerState &state, bool textureHasMultipleMips,
        const vk::DeviceCapabilities &device) {
    if (state.magnification < 1u || state.magnification > 3u ||
            state.minification < 1u || state.minification > 3u || state.mip > 2u ||
            state.srgbTexture || state.elementIndex || state.displacementMapOffset)
        throw std::invalid_argument("Unsupported native 2D plug sampler");
    for (const auto address : state.address) if (address < 1u || address > 4u)
        throw std::invalid_argument("Unsupported native plug sampler address");
    const float anisotropy = state.mip && state.minification == 3u && textureHasMultipleMips
            ? static_cast<float>(std::clamp(state.maximumAnisotropy, 1u, 16u)) : 1.0f;
    if (device.samplerAnisotropy && anisotropy > device.maxAnisotropy)
        throw std::invalid_argument("Native plug sampler exceeds device anisotropy");
    const float bias = state.mip ? NativePlugSamplerFixedLod(state.lodBias, true) : 0.0f;
    constexpr VkSamplerAddressMode addresses[]{
            VK_SAMPLER_ADDRESS_MODE_REPEAT, VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT,
            VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER};
    vk::SamplerDesc desc;
    desc.addressU = addresses[state.address[0] - 1u];
    desc.addressV = addresses[state.address[1] - 1u];
    desc.addressW = addresses[state.address[2] - 1u];
    const bool point = state.minification == 1u;
    desc.minFilter = point ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
    desc.magFilter = state.magnification == 1u ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
    desc.mipmaps = state.mip != 0u;
    desc.mipmap = state.mip == 1u ? VK_SAMPLER_MIPMAP_MODE_NEAREST : VK_SAMPLER_MIPMAP_MODE_LINEAR;
    desc.minLod = state.mip ? NativePlugSamplerFixedLod(static_cast<float>(state.minimumMipLevel), false) : 0.0f;
    desc.maxLod = state.mip ? NativePlugSamplerFixedLod(16.0f, false) : 0.0f;
    desc.lodBias = bias;
    desc.border = {static_cast<float>((state.borderColor >> 16u) & 255u) / 255.0f,
                   static_cast<float>((state.borderColor >> 8u) & 255u) / 255.0f,
                   static_cast<float>(state.borderColor & 255u) / 255.0f,
                   static_cast<float>(state.borderColor >> 24u) / 255.0f};
    desc.anisotropy = anisotropy;
    return desc;
}

}  // namespace foreverviewer
