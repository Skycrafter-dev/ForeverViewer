#pragma once

// Vulkan on WebGPU: WebGPU pipelines made from a Vulkan pipeline for what
// draws decide (GPU thread).

#include "vk/vkweb_commands.h"

#include <cmath>

namespace vkweb {

// What a draw decides beyond the Vulkan pipeline: whether clip space is
// flipped (winding), the strip index format, which textures are bound
// unfilterable, dynamic depth bias and stencil masks, and override constants
// (texture swizzles).
struct RenderKey {
    bool flipped = false;
    std::uint32_t indexType = 0u;  // 0 none, 1 uint16, 2 uint32
    std::uint64_t unfilterable = 0u;  // bit per pipeline binding index
    std::uint32_t stencilCompareMask = 0xffu, stencilWriteMask = 0xffu;
    float depthBias[3]{};
    std::vector<std::pair<std::string, double>> constants;
    std::string String() const;
    bool operator==(const RenderKey &other) const {
        return flipped == other.flipped && indexType == other.indexType && unfilterable == other.unfilterable &&
               stencilCompareMask == other.stencilCompareMask && stencilWriteMask == other.stencilWriteMask &&
               depthBias[0] == other.depthBias[0] && depthBias[1] == other.depthBias[1] &&
               depthBias[2] == other.depthBias[2] && constants == other.constants;
    }
};

bool DynamicBinding(const VkPipeline_T &pipeline, const WebBinding &binding);
// A plain buffer descriptor the driver binds with a dynamic offset (its own
// offset, so that bind groups outlive per-frame offsets).
bool PromotedBinding(const VkPipeline_T &pipeline, const WebBinding &binding);
const std::vector<wgpu::BindGroupLayout> &Layouts(VkPipeline_T &pipeline, std::uint64_t unfilterable);
// The variant of `pipeline` a draw needs, made now (and recorded for the
// next run); `ahead`: made in the background for draws to come, nothing
// returned.
wgpu::RenderPipeline RenderPipeline(VkPipeline_T &pipeline, const RenderKey &key, bool ahead = false);
wgpu::ComputePipeline ComputePipeline(VkPipeline_T &pipeline);
// The Vulkan vertex bindings of the WebGPU slots, in order.
const std::vector<std::uint32_t> &VertexSlots(VkPipeline_T &pipeline);

// Shader translations kept between runs as the pipeline cache's data:
// vkCreatePipelineCache adds what vkGetPipelineCacheData wrote (every
// translation, in key order, so that the same set gives the same bytes).
void LoadTranslations(const std::uint8_t *bytes, std::size_t size);
void SaveTranslations(std::vector<std::uint8_t> *out);
// Moves when a translation or variant record is added.
std::uint64_t TranslationsGeneration();

}  // namespace vkweb
