#pragma once

// Byte kernels: small compute shaders that turn bytes in storage buffers
// into other bytes (texture decode, format conversion, mip generation).
// Each kernel is self-contained GLSL with the common header below; it sees
// three whole buffers through push descriptors and up to 128 bytes of push
// constants (byte offsets into the buffers go there, so buffers need no
// offset alignment):
//
//   binding 0: uint8_t src[]  (also srcWords: uint[], readonly)
//   binding 1: uint8_t dst[]  (also dstWords: uint[])
//   binding 2: uint8_t aux[]  (readonly; a second input, or a table)
//
// local_size is 64x1x1 (LinearId() relies on it); Run splits dispatches
// larger than the device's group count limit into rows.

#include "app/vk/device.h"

#include <cstdint>
#include <initializer_list>
#include <mutex>
#include <string>
#include <unordered_map>

namespace foreverviewer::vk {

class Kernels {
public:
    explicit Kernels(Device &device);
    ~Kernels();
    Kernels(const Kernels &) = delete;
    Kernels &operator=(const Kernels &) = delete;

    // The pipeline for `body` (compiled once per name). Throws when the
    // shader does not compile.
    VkPipeline Get(const char *name, const char *body);
    // The pipeline for a whole compute source of its own (the same bindings
    // and push constants; no header added).
    VkPipeline GetSource(const char *name, const std::string &source);
    // Records the kernel over `buffers` (bindings 0..2, VK_NULL_HANDLE for
    // none), then a barrier making its writes visible to later kernels and
    // transfers.
    void Run(VkCommandBuffer commands, VkPipeline pipeline, std::initializer_list<VkBuffer> buffers,
             const void *push, std::uint32_t pushBytes, std::uint32_t groupsX, std::uint32_t groupsY = 1u,
             std::uint32_t groupsZ = 1u);
    // As Run, with the group counts read from `arguments` at `offset`
    // (VkDispatchIndirectCommand) when the commands run.
    void RunIndirect(VkCommandBuffer commands, VkPipeline pipeline, std::initializer_list<VkBuffer> buffers,
                     const void *push, std::uint32_t pushBytes, VkBuffer arguments, VkDeviceSize offset);

    static constexpr std::uint32_t MaxPushBytes = 128u;

private:
    void Bind(VkCommandBuffer commands, VkPipeline pipeline, std::initializer_list<VkBuffer> buffers,
              const void *push, std::uint32_t pushBytes);
    void Barrier(VkCommandBuffer commands);

public:
    static constexpr std::uint32_t Bindings = 3u;

private:
    Device &device_;
    VkDescriptorSetLayout setLayout_ = VK_NULL_HANDLE;
    VkPipelineLayout layout_ = VK_NULL_HANDLE;
    std::mutex mutex_;
    std::unordered_map<std::string, VkPipeline> pipelines_;
};

}  // namespace foreverviewer::vk
