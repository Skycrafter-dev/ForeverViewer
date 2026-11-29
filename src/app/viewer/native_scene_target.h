#pragma once

#include "native_target_stack.h"
#include "app/vk/gpu.h"

#include <array>

namespace foreverviewer {

// RenderTargetSet retains the native scene's D24S8 surface across camera,
// deferred-depth and light-mask targets. Its background copy must retain
// the same storage format even when a consumer samples only depth.
inline VkFormat NativeSceneDepthFormat(vk::Device &device) {
    return device.FormatSupports(VK_FORMAT_D24_UNORM_S8_UINT,
                                 VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT)
            ? VK_FORMAT_D24_UNORM_S8_UINT : VK_FORMAT_D32_SFLOAT_S8_UINT;
}

inline vk::TextureId CreateNativeSceneDepthTexture(vk::Gpu &gpu, std::uint32_t width, std::uint32_t height,
                                                   const char *name = "scene depth") {
    vk::ImageDesc desc;
    desc.format = NativeSceneDepthFormat(gpu.GetDevice());
    desc.width = width;
    desc.height = height;
    desc.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    const vk::TextureId texture = gpu.CreateTexture(desc, name);
    vk::SamplerDesc &sampling = gpu.Sampling(texture);
    sampling.minFilter = sampling.magFilter = VK_FILTER_NEAREST;
    sampling.addressU = sampling.addressV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    return texture;
}

// Scene targets use bottom-up rows, unlike the native image-space stack.
// Color and depth attachments here have the same extent; shared, differently
// sized surfaces must go through NativeTargetStack::Clear instead.
inline void ClearNativeSceneBuffers(vk::DrawState &state, std::uint32_t width, std::uint32_t height,
        std::uint32_t flags, std::uint32_t argb = 0u) {
    if (flags == 0u) return;
    const auto viewport = state.CurrentViewport();
    const NativeTargetClearState clearState(state);
    if (!clearState.Region({static_cast<std::uint32_t>(viewport.x), static_cast<std::uint32_t>(viewport.y),
            static_cast<std::uint32_t>(viewport.width), static_cast<std::uint32_t>(viewport.height), 0.0f, 1.0f},
            width, height, false, true)) return;
    // RenderTargetClear (009b4690) forwards D3DCLEAR flags, depth=1 and stencil=0.
    if (flags & 6u) state.ClearDepthStencil((flags & 2u) != 0u, 1.0f, (flags & 4u) != 0u, 0u);
    if (flags & 1u) {
        state.ClearColor(((argb >> 16u) & 255u) / 255.0f, ((argb >> 8u) & 255u) / 255.0f,
                         (argb & 255u) / 255.0f, (argb >> 24u) / 255.0f);
    }
}

inline void ClearNativeSceneDepthStencil(vk::DrawState &state, std::uint32_t width, std::uint32_t height) {
    ClearNativeSceneBuffers(state, width, height, 6u);
}

inline void ClearNativeSceneTarget(vk::DrawState &state, std::uint32_t width, std::uint32_t height) {
    // TexRender_RenderTexture (00996f10) clears the ordinary RACE scene-FX
    // target to transparent black. The window's opaque clear is separate.
    ClearNativeSceneBuffers(state, width, height, 7u);
}

}  // namespace foreverviewer
