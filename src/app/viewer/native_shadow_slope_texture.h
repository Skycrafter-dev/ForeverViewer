#pragma once

#include "native_shadow_slope.h"
#include "app/vk/gpu.h"

#include <stdexcept>
#include <vector>

namespace foreverviewer {

// The standard slope bitmap, shared by prepared floating shadow casters.
// Sampler/quality policy stays with the caller.
class NativeShadowSlopeTexture {
public:
    explicit NativeShadowSlopeTexture(vk::Gpu &gpu) : gpu_(gpu) {}
    NativeShadowSlopeTexture(const NativeShadowSlopeTexture &) = delete;
    NativeShadowSlopeTexture &operator=(const NativeShadowSlopeTexture &) = delete;
    ~NativeShadowSlopeTexture() { if (texture_) gpu_.DestroyTexture(texture_); }
    vk::TextureId Texture() {
        if (texture_) return texture_;
        vk::ImageDesc desc;
        desc.format = VK_FORMAT_R16_UNORM;
        desc.swizzle = {VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_ZERO, VK_COMPONENT_SWIZZLE_ZERO,
                        VK_COMPONENT_SWIZZLE_ONE};
        desc.width = NativeShadowSlopeWidth;
        desc.height = 1u;
        desc.mipLevels = NativeShadowSlopeLevels;
        const vk::TextureId texture = gpu_.CreateTexture(desc, "shadow slope");
        for (unsigned level = 0; level < NativeShadowSlopeLevels; ++level) {
            const std::uint16_t texel = NativeShadowSlopeMipTexel(level);
            const std::uint32_t width = std::max(NativeShadowSlopeWidth >> level, 1u);
            const std::vector<std::uint16_t> row(width, texel);
            gpu_.Upload(texture, level, 0u, 0u, 0u, width, 1u, row.data(), row.size() * sizeof(std::uint16_t));
        }
        vk::SamplerDesc &sampling = gpu_.Sampling(texture);
        sampling.minFilter = sampling.magFilter = VK_FILTER_LINEAR;
        sampling.mipmap = VK_SAMPLER_MIPMAP_MODE_LINEAR;
        sampling.addressU = sampling.addressV = VK_SAMPLER_ADDRESS_MODE_REPEAT;
        texture_ = texture;
        return texture_;
    }

private:
    vk::Gpu &gpu_;
    vk::TextureId texture_ = 0u;
};

}  // namespace foreverviewer
