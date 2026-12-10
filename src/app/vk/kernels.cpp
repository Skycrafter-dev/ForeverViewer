#include "app/vk/kernels.h"

#include "app/vk/program.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>
#include <vector>

namespace foreverviewer::vk {

namespace {

constexpr const char *Header = R"(#version 460
#extension GL_EXT_shader_8bit_storage : require
#extension GL_EXT_shader_16bit_storage : require
#extension GL_EXT_shader_explicit_arithmetic_types_int8 : require
#extension GL_EXT_shader_explicit_arithmetic_types_int16 : require
layout(set = 0, binding = 0, std430) readonly buffer SrcBytes { uint8_t src[]; };
layout(set = 0, binding = 0, std430) readonly buffer SrcWords { uint srcWords[]; };
layout(set = 0, binding = 1, std430) buffer DstBytes { uint8_t dst[]; };
layout(set = 0, binding = 1, std430) buffer DstWords { uint dstWords[]; };
layout(set = 0, binding = 2, std430) readonly buffer AuxBytes { uint8_t aux[]; };
layout(set = 0, binding = 2, std430) readonly buffer AuxWords { uint auxWords[]; };
uint Src(uint at) { return uint(src[at]); }
uint Aux(uint at) { return uint(aux[at]); }
void Dst(uint at, uint value) { dst[at] = uint8_t(value); }
uint SrcWord16(uint at) { return Src(at) | (Src(at + 1u) << 8u); }
void DstStore(uint at, uint value, uint count) {
    for (uint i = 0u; i < count; ++i) Dst(at + i, value >> (8u * i));
}
// The invocation's index across a 2D grid of 64-wide groups (Run splits
// large dispatches into rows of groups).
uint LinearId() { return gl_GlobalInvocationID.x + gl_GlobalInvocationID.y * gl_NumWorkGroups.x * 64u; }
#line 1
)";

}  // namespace

Kernels::Kernels(Device &device) : device_(device) {
    std::array<VkDescriptorSetLayoutBinding, Bindings> bindings{};
    for (std::uint32_t binding = 0u; binding < Bindings; ++binding) {
        bindings[binding].binding = binding;
        bindings[binding].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        bindings[binding].descriptorCount = 1u;
        bindings[binding].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    }
    VkDescriptorSetLayoutCreateInfo set{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    set.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR;
    set.bindingCount = Bindings;
    set.pBindings = bindings.data();
    Check(vkCreateDescriptorSetLayout(device_.Handle(), &set, nullptr, &setLayout_), "Create kernel set layout");
    VkPushConstantRange push{VK_SHADER_STAGE_COMPUTE_BIT, 0u, MaxPushBytes};
    VkPipelineLayoutCreateInfo layout{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    layout.setLayoutCount = 1u;
    layout.pSetLayouts = &setLayout_;
    layout.pushConstantRangeCount = 1u;
    layout.pPushConstantRanges = &push;
    Check(vkCreatePipelineLayout(device_.Handle(), &layout, nullptr, &layout_), "Create kernel layout");
}

Kernels::~Kernels() {
    for (const auto &entry : pipelines_) vkDestroyPipeline(device_.Handle(), entry.second, nullptr);
    if (layout_ != VK_NULL_HANDLE) vkDestroyPipelineLayout(device_.Handle(), layout_, nullptr);
    if (setLayout_ != VK_NULL_HANDLE) vkDestroyDescriptorSetLayout(device_.Handle(), setLayout_, nullptr);
}

VkPipeline Kernels::Get(const char *name, const char *body) {
    if (!device_.Capabilities().byteStorage) {
        throw std::runtime_error("Texture kernels need 8-bit storage buffer access");
    }
    return GetSource(name, std::string(Header) + body);
}

VkPipeline Kernels::GetSource(const char *name, const std::string &source) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto found = pipelines_.find(name);
    if (found != pipelines_.end()) return found->second;
    const auto start = std::chrono::steady_clock::now();
    std::vector<std::uint32_t> spirv;
    std::string error;
    if (!CompileComputeGlsl(source, &spirv, &error)) {
        throw std::runtime_error(std::string("Kernel ") + name + " does not compile: " + error);
    }
    VkShaderModuleCreateInfo module{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    module.codeSize = spirv.size() * sizeof(std::uint32_t);
    module.pCode = spirv.data();
    VkShaderModule shader = VK_NULL_HANDLE;
    Check(vkCreateShaderModule(device_.Handle(), &module, nullptr, &shader), "Create kernel module");
    VkComputePipelineCreateInfo info{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    info.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
    info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    info.stage.module = shader;
    info.stage.pName = "main";
    info.layout = layout_;
    VkPipeline pipeline = VK_NULL_HANDLE;
    const VkResult result = vkCreateComputePipelines(device_.Handle(), VK_NULL_HANDLE, 1u, &info, nullptr, &pipeline);
    vkDestroyShaderModule(device_.Handle(), shader, nullptr);
    Check(result, "Create kernel pipeline");
    if (std::getenv("FOREVERVIEWER_TEXTURE_PROFILE") != nullptr) {
        std::fprintf(stderr, "kernel %s made in %.1f ms\n", name,
                     std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
    }
    pipelines_.emplace(name, pipeline);
    return pipeline;
}

void Kernels::Bind(VkCommandBuffer commands, VkPipeline pipeline, std::initializer_list<VkBuffer> buffers,
                   const void *push, std::uint32_t pushBytes) {
    vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
    std::array<VkDescriptorBufferInfo, Bindings> infos{};
    std::array<VkWriteDescriptorSet, Bindings> writes{};
    std::uint32_t count = 0u;
    std::uint32_t binding = 0u;
    for (const VkBuffer buffer : buffers) {
        if (binding == Bindings) break;
        if (buffer != VK_NULL_HANDLE) {
            infos[count] = {buffer, 0u, VK_WHOLE_SIZE};
            writes[count] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            writes[count].dstBinding = binding;
            writes[count].descriptorCount = 1u;
            writes[count].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            writes[count].pBufferInfo = &infos[count];
            ++count;
        }
        ++binding;
    }
    if (count != 0u) {
        device_.cmdPushDescriptorSet(commands, VK_PIPELINE_BIND_POINT_COMPUTE, layout_, 0u, count, writes.data());
    }
    if (pushBytes != 0u) {
        vkCmdPushConstants(commands, layout_, VK_SHADER_STAGE_COMPUTE_BIT, 0u, pushBytes, push);
    }
}

void Kernels::Barrier(VkCommandBuffer commands) {
    VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT;
    vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT, 0u, 1u, &barrier, 0u,
                         nullptr, 0u, nullptr);
}

void Kernels::RunIndirect(VkCommandBuffer commands, VkPipeline pipeline, std::initializer_list<VkBuffer> buffers,
                          const void *push, std::uint32_t pushBytes, VkBuffer arguments, VkDeviceSize offset) {
    Bind(commands, pipeline, buffers, push, pushBytes);
    vkCmdDispatchIndirect(commands, arguments, offset);
    Barrier(commands);
}

void Kernels::Run(VkCommandBuffer commands, VkPipeline pipeline, std::initializer_list<VkBuffer> buffers,
                  const void *push, std::uint32_t pushBytes, std::uint32_t groupsX, std::uint32_t groupsY,
                  std::uint32_t groupsZ) {
    Bind(commands, pipeline, buffers, push, pushBytes);
    // One row of groups holds at most the device's limit: larger counts
    // become rows (kernels index with LinearId and bound themselves).
    const std::uint32_t limit = std::max(device_.Properties().limits.maxComputeWorkGroupCount[0], 1u);
    if (groupsY == 1u && groupsZ == 1u && groupsX > limit) {
        groupsY = (groupsX + limit - 1u) / limit;
        groupsX = limit;
    }
    vkCmdDispatch(commands, groupsX, groupsY, groupsZ);
    Barrier(commands);
}

}  // namespace foreverviewer::vk
