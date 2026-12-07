#pragma once

// Vulkan on WebGPU: recorded commands, pipelines, and the submission side.

#include "vk/vkweb.h"

#include <cstring>
#include <mutex>
#include <map>
#include <array>
#include <unordered_set>

namespace vkweb {

enum class Cmd : std::uint8_t {
    BindPipeline, BindSets, PushSet, PushConstants, VertexBuffers, IndexBuffer,
    Viewport, Scissor, DepthBias, StencilReference, StencilCompareMask, StencilWriteMask, BlendConstants,
    Draw, DrawIndexed, DrawIndirect, DrawIndexedIndirect,
    BeginRendering, EndRendering, Execute, ClearAttachments,
    BeginQuery, EndQuery, ResetQueries, Timestamp,
    CopyBuffer, CopyBufferToImage, CopyImageToBuffer, CopyImage, Blit, Resolve, FillBuffer, UpdateBuffer,
    Dispatch, DispatchIndirect,
};

// One recorded command: small arguments inline, arrays in the buffer's
// payload bytes (`data`, `count` items).
struct Command {
    Cmd kind{};
    std::uint32_t u[6]{};
    std::int32_t i = 0;
    float f[4]{};
    void *p[3]{};
    std::uint64_t d[3]{};
    std::uint32_t data = 0u, count = 0u;
};

// A rendering attachment as recorded.
struct Attachment {
    VkImageView_T *view = nullptr;
    VkImageView_T *resolve = nullptr;
    VkAttachmentLoadOp load = VK_ATTACHMENT_LOAD_OP_LOAD;
    VkAttachmentStoreOp store = VK_ATTACHMENT_STORE_OP_STORE;
    VkClearValue clear{};
};

struct Rendering {
    VkRect2D area{};
    std::uint32_t colorCount = 0u;
    Attachment colors[8];
    Attachment depth, stencil;
};

// A push descriptor write as recorded.
struct PushedDescriptor {
    std::uint32_t binding = 0u, element = 0u;
    Descriptor descriptor;
};

}  // namespace vkweb

struct VkCommandPool_T {
    std::vector<VkCommandBuffer_T *> buffers;
};

struct VkCommandBuffer_T {
    VkCommandPool_T *pool = nullptr;
    VkCommandBufferLevel level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    std::vector<vkweb::Command> commands;
    std::vector<std::byte> payload;

    void Reset() {
        commands.clear();
        payload.clear();
    }
    vkweb::Command &Add(vkweb::Cmd kind) {
        commands.emplace_back();
        commands.back().kind = kind;
        return commands.back();
    }
    template <typename T> void Attach(vkweb::Command &command, const T *items, std::size_t count) {
        static_assert(std::is_trivially_copyable_v<T>);
        const std::size_t at = (payload.size() + alignof(T) - 1u) / alignof(T) * alignof(T);
        payload.resize(at + sizeof(T) * count);
        if (count != 0u) std::memcpy(payload.data() + at, items, sizeof(T) * count);
        command.data = static_cast<std::uint32_t>(at);
        command.count = static_cast<std::uint32_t>(count);
    }
    template <typename T> const T *Items(const vkweb::Command &command) const {
        return reinterpret_cast<const T *>(payload.data() + command.data);
    }
};

// A pipeline: its translated shaders and the fixed state WebGPU pipelines
// are made from (per variant of what draws decide: see PipelineKey).
struct VkPipeline_T {
    bool compute = false;
    VkPipelineLayout_T *layout = nullptr;
    vkweb::PipelineShaders shaders;
    std::uint64_t serial = vkweb::NextSerial();
    // The translation and the fixed state: what the WebGPU variants a draw
    // made of it are recorded under, to be made ahead the next time.
    std::string identity;

    // Graphics state.
    VkPrimitiveTopology topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    bool primitiveRestart = false;
    VkCullModeFlags cull = VK_CULL_MODE_NONE;
    VkFrontFace frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    bool depthClamp = false;
    bool depthBiasEnable = false;
    float depthBias[3]{};  // constant, clamp, slope (when not dynamic)
    std::uint32_t samples = 1u;
    bool alphaToCoverage = false;
    std::uint32_t sampleMask = 0xffffffffu;
    bool depthTest = false, depthWrite = false;
    VkCompareOp depthCompare = VK_COMPARE_OP_ALWAYS;
    bool stencilTest = false;
    VkStencilOpState front{}, back{};
    std::uint32_t colorCount = 0u;
    VkPipelineColorBlendAttachmentState blend[8]{};
    VkFormat colorFormats[8]{};
    VkFormat depthFormat = VK_FORMAT_UNDEFINED, stencilFormat = VK_FORMAT_UNDEFINED;
    std::vector<VkVertexInputBindingDescription> vertexBindings;
    std::vector<VkVertexInputAttributeDescription> vertexAttributes;
    bool dynamicDepthBias = false, dynamicStencilMasks = false, dynamicStencilReference = false,
         dynamicBlendConstants = false;
    float blendConstants[4]{};
    bool negativeOneToOne = false;
    // The Vulkan bindings fed to WebGPU vertex slots (VertexSlots).
    std::vector<std::uint32_t> slots;
    bool slotsMade = false;
    // The driver's plan of the bindings (vkweb_execute.cpp).
    std::shared_ptr<void> bindingPlan;

    // WebGPU objects (GPU thread).
    wgpu::ShaderModule vertex, fragment, computeModule;
    std::unordered_map<std::string, wgpu::RenderPipeline> variants;
    std::unordered_set<std::string> ahead;  // variants being made in the background
    // Buffer bindings given dynamic offsets by the driver (vkweb_pipeline.cpp).
    mutable std::mutex promotedMutex;
    mutable std::vector<std::uint8_t> promoted;
    mutable bool promotedMade = false;
    std::unordered_map<std::string, std::vector<wgpu::BindGroupLayout>> layouts;
    std::unordered_map<std::string, wgpu::ComputePipeline> computeVariants;
    bool failed = false;
};

namespace vkweb {

Descriptor ToDescriptor(const VkWriteDescriptorSet &write, std::uint32_t element);

// Submission side (vkweb_execute.cpp).
struct ExecuteStats {
    double executeMs = 0.0;  // encoding and sending on the GPU thread
    double waitMs = 0.0;     // waiting for the GPU thread to take a submission
    std::uint64_t submits = 0u, draws = 0u;
    std::uint64_t setBindGroups = 0u, createBindGroups = 0u, setPipelines = 0u, otherCalls = 0u;
    double prepareMs = 0.0, flushMs = 0.0, gpuMs = 0.0, fenceWaitMs = 0.0, indexScanMs = 0.0, groupMs = 0.0;
    std::uint64_t indexScans = 0u, indexScanned = 0u;
    double convertMs = 0.0, hashMs = 0.0;
    std::uint64_t unflushedPages = 0u;
    std::uint64_t translations = 0u;
    std::uint64_t hashedBytes = 0u;
    // Bytes uploaded per buffer (serial -> {bytes, buffer size, usage}), for FVW_FRAME_STATS.
    std::map<std::uint64_t, std::array<std::uint64_t, 3>> uploadsByBuffer;
    std::uint64_t textureWrites = 0u, textureBytes = 0u, convertedBytes = 0u;
    std::uint64_t fenceWaits = 0u;
    std::uint64_t uploads = 0u, uploadBytes = 0u, readbacks = 0u, readbackBytes = 0u;
};
ExecuteStats &Stats();
void ForgetObject(std::uint64_t serial);
bool WaitFence(VkFence_T *fence, std::uint64_t timeout);
void WaitQueueIdle();

}  // namespace vkweb
