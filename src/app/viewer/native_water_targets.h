#pragma once

#include "app/viewer/native_water_multisample_target.h"

#include <array>
#include <cstdint>
#include <memory>
#include <unordered_map>
#include <vector>

namespace foreverviewer {

struct NativeWaterTarget {
    // The capture (color + D24S8) and the native row-reversed copy.
    vk::TextureId color = 0, depth = 0, nativeColor = 0;
    int width = 0, height = 0;
    NativeWaterMultisampleTarget multisample;
    // The frame whose capture the textures hold (0: none), with the
    // coordinates it was drawn with and its inputs other than the camera
    // (see the renderer's capture amortization).
    std::uint64_t capturedFrame = 0u;
    std::array<float, 12> capturedCoordinates{};
    std::vector<std::uint32_t> capturedInputs;

    explicit NativeWaterTarget(vk::Gpu &gpu) : gpu_(gpu) {}
    NativeWaterTarget(const NativeWaterTarget &) = delete;
    NativeWaterTarget &operator=(const NativeWaterTarget &) = delete;
    ~NativeWaterTarget() {
        ReleaseNativeWaterMultisampleTarget(gpu_, multisample);
        Release();
    }
    // The capture's pass target (color and depth/stencil).
    vk::PassTarget Capture() {
        vk::PassTarget target;
        target.colors[0] = &gpu_.ImageOf(color);
        target.colorCount = 1u;
        target.depth = &gpu_.ImageOf(depth);
        return target;
    }
    vk::PassTarget Native() {
        vk::PassTarget target;
        target.colors[0] = &gpu_.ImageOf(nativeColor);
        target.colorCount = 1u;
        return target;
    }
    bool Ensure(int requestedWidth, int requestedHeight) {
        if (requestedWidth <= 0 || requestedHeight <= 0) return false;
        if (width == requestedWidth && height == requestedHeight) return true;
        Release();
        std::uint32_t levels = 1u;
        for (int axis = std::max(requestedWidth, requestedHeight); axis > 1; axis /= 2) ++levels;
        vk::ImageDesc desc;
        desc.format = VK_FORMAT_R8G8B8A8_UNORM;
        desc.width = static_cast<std::uint32_t>(requestedWidth);
        desc.height = static_cast<std::uint32_t>(requestedHeight);
        desc.mipLevels = levels;
        desc.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_STORAGE_BIT;
        for (vk::TextureId *texture : {&color, &nativeColor}) {
            *texture = gpu_.CreateTexture(desc, "water capture");
            vk::SamplerDesc &sampling = gpu_.Sampling(*texture);
            sampling.minFilter = sampling.magFilter = VK_FILTER_LINEAR;
            sampling.mipmap = VK_SAMPLER_MIPMAP_MODE_LINEAR;
            sampling.addressU = sampling.addressV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        }
        depth = CreateNativeSceneDepthTexture(gpu_, desc.width, desc.height, "water capture depth");
        width = requestedWidth;
        height = requestedHeight;
        capturedFrame = 0u;
        return true;
    }

private:
    void Release() {
        for (vk::TextureId *texture : {&color, &nativeColor, &depth}) {
            if (*texture) gpu_.DestroyTexture(*texture);
            *texture = 0;
        }
        width = height = 0;
    }
    vk::Gpu &gpu_;
};

// 00996f10 renders the keeper of the requested bitmap; 0096e2b0 binds
// that bitmap's keeper. Sampler names and equal asset contents are not keys.
class NativeWaterTargets {
public:
    explicit NativeWaterTargets(vk::Gpu &gpu) : gpu_(gpu) {}
    NativeWaterTargets(const NativeWaterTargets &) = delete;
    NativeWaterTargets &operator=(const NativeWaterTargets &) = delete;
    NativeWaterTarget &Get(const void *bitmap, unsigned fallbackSlot = 0u) {
        const void *identity = bitmap ? bitmap : &fallbackIdentities_.at(fallbackSlot);
        auto &target = targets_[identity];
        if (!target) target = std::make_unique<NativeWaterTarget>(gpu_);
        return *target;
    }
    std::size_t Size() const { return targets_.size(); }
    template <typename Visit> void ForEach(Visit &&visit) const {
        for (const auto &[identity, target] : targets_) if (target) visit(*target);
    }

private:
    vk::Gpu &gpu_;
    // Preserve the legacy pair when no retained graph is available. These
    // slots do not establish a native identity or multiply per material.
    std::array<unsigned char, 2> fallbackIdentities_{};
    std::unordered_map<const void *, std::unique_ptr<NativeWaterTarget>> targets_;
};

}  // namespace foreverviewer
