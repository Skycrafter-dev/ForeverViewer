#pragma once

#include "app/viewer/native_water_multisample.h"
#include "app/viewer/native_scene_target.h"
#include "app/vk/gpu.h"

#include <algorithm>
#include <array>
#include <vector>

namespace foreverviewer {

inline std::vector<unsigned> NativeWaterSupportedSamples(vk::Device &device) {
    std::vector<unsigned> supported{0u};
    const auto &limits = device.Properties().limits;
    const VkSampleCountFlags counts = limits.framebufferColorSampleCounts & limits.framebufferDepthSampleCounts &
            limits.framebufferStencilSampleCounts & limits.sampledImageColorSampleCounts;
    // Native device setup starts with NONE and probes types 2 through 16.
    for (unsigned samples = 2u; samples <= 16u; ++samples) {
        if ((samples & (samples - 1u)) == 0u && (counts & samples)) supported.push_back(samples);
    }
    return supported;
}

inline void ReleaseNativeWaterMultisampleTarget(vk::Gpu &gpu, NativeWaterMultisampleTarget &target) {
    if (target.color) gpu.DestroyTexture(target.color);
    if (target.depth) gpu.DestroyTexture(target.depth);
    target = {};
}

inline bool EnsureNativeWaterMultisampleTarget(vk::Gpu &gpu, NativeWaterMultisampleTarget &target,
        int width, int height, unsigned samples) {
    if (samples == 0u) {
        ReleaseNativeWaterMultisampleTarget(gpu, target);
        return true;
    }
    if (width <= 0 || height <= 0) return false;
    if (target.width == width && target.height == height && target.samples == samples) return true;
    ReleaseNativeWaterMultisampleTarget(gpu, target);
    vk::ImageDesc color;
    color.format = VK_FORMAT_R8G8B8A8_UNORM;
    color.width = static_cast<std::uint32_t>(width);
    color.height = static_cast<std::uint32_t>(height);
    color.samples = static_cast<VkSampleCountFlagBits>(samples);
    color.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    vk::ImageDesc depth = color;
    depth.format = NativeSceneDepthFormat(gpu.GetDevice());
    depth.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    target.color = gpu.CreateTexture(color, "water multisample color");
    target.depth = gpu.CreateTexture(depth, "water multisample depth");
    target.width = width; target.height = height; target.samples = samples;
    return true;
}

// The resolve program (NativeWaterResolveShader), made once by the caller.
struct NativeWaterResolveProgram {
    std::unique_ptr<vk::Program> program;
    vk::Constant samples, source;
    int destination = -1;
};

inline bool ResolveNativeWaterMultisampleTarget(vk::Gpu &gpu, const NativeWaterMultisampleTarget &target,
        vk::TextureId destinationTexture, const NativeWaterResolveProgram &resolve) {
    if (!resolve.program || destinationTexture == 0u || target.color == 0u || target.samples == 0u) return false;
    vk::DrawState &state = gpu.Main();
    const vk::Program *previous = state.CurrentProgram();
    state.UseProgram(resolve.program.get());
    state.Set(resolve.samples, static_cast<int>(target.samples));
    vk::SamplerDesc fetch;
    fetch.minFilter = fetch.magFilter = VK_FILTER_NEAREST;
    fetch.mipmaps = false;
    state.SetTexture(resolve.source, target.color, fetch);
    gpu.Dispatch(*resolve.program, state, {{resolve.destination, &gpu.ImageOf(destinationTexture)}},
                 static_cast<std::uint32_t>((target.width + 7) / 8), static_cast<std::uint32_t>((target.height + 7) / 8));
    state.UseProgram(previous);
    return true;
}

// Multisample capture rasterizes top-origin with GL's -1..1 depth, without
// alpha-to-coverage, alpha-to-one, coverage or sample masks.
class NativeWaterMultisampleScope {
public:
    NativeWaterMultisampleScope(vk::DrawState &state, bool enabled) : state_(state), enabled_(enabled) {
        if (!enabled_) return;
        saved_ = state_.Save();
        state_.TopOrigin(true);
        state_.ZeroToOneDepth(false);
        state_.AlphaToCoverage(false);
    }
    ~NativeWaterMultisampleScope() {
        if (!enabled_) return;
        auto now = state_.Save();
        now.topOrigin = saved_.topOrigin;
        now.desc.zeroToOneDepth = saved_.desc.zeroToOneDepth;
        now.desc.alphaToCoverage = saved_.desc.alphaToCoverage;
        state_.Restore(now);
    }
    NativeWaterMultisampleScope(const NativeWaterMultisampleScope &) = delete;
    NativeWaterMultisampleScope &operator=(const NativeWaterMultisampleScope &) = delete;

private:
    vk::DrawState &state_;
    bool enabled_;
    vk::DrawState::Saved saved_{};
};

}  // namespace foreverviewer
