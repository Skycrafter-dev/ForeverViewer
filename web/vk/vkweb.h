#pragma once

// Vulkan on WebGPU: the subset of Vulkan ForeverViewer's GPU layer
// (src/app/vk) and renderer use, implemented over the browser's WebGPU, so
// that the layer and the renderer compile and run unchanged on the web.
//
// Vulkan objects are plain C++ objects here (handles are pointers to the
// structs below). Recording is CPU work on any thread; WebGPU objects live on
// the browser's main thread (the "GPU thread"), where submissions are
// encoded and sent (vkQueueSubmit proxies there). Memory the CPU maps is a
// host copy, uploaded where the GPU reads it and read back where it writes.

#include <vulkan/vulkan.h>
#include <webgpu/webgpu_cpp.h>

#include "vk/spirv_web.h"

#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace vkweb {

// Runs `work` on the GPU thread and waits for it (directly when called there).
void OnGpuThread(const std::function<void()> &work);
// Runs `work` on the GPU thread without waiting (in order with other work).
void OnGpuThreadLater(std::function<void()> work);
bool IsGpuThread();
// The device made by Start (web/vk/vkweb_gpu.cpp).
wgpu::Device &GpuDevice();
wgpu::Instance &GpuInstance();
const wgpu::Limits &GpuLimits();
bool GpuHasFeature(wgpu::FeatureName feature);
// Defers releasing WebGPU objects to the GPU thread (destructors run there).
void ReleaseOnGpuThread(std::function<void()> release);
void RunPendingReleases();

std::uint64_t NextSerial();

// How an image's Vulkan format lives on WebGPU: the texture format, and how
// uploaded bytes become it (Convert) when WebGPU has no such format.
struct FormatInfo {
    wgpu::TextureFormat format = wgpu::TextureFormat::Undefined;
    std::uint32_t blockBytes = 0u;  // per texel, or per 4x4 block
    std::uint32_t blockSize = 1u;   // 1, or 4 for block-compressed
    // Bytes per texel of the Vulkan format when converted on upload (0: as is).
    std::uint32_t sourceBytes = 0u;
    enum class Convert : std::uint8_t { None, R5G6B5, A1R5G5B5, B4G4R4A4, R16Unorm, R16G16Unorm, R16G16Snorm,
                                        A2B10G10R10Snorm, R8G8B8A8Uscaled } convert = Convert::None;
    bool depth = false, stencil = false;
    bool filterable = true;
    bool srgb = false;
};
FormatInfo Format(VkFormat format);
wgpu::VertexFormat VertexFormat(VkFormat format);

}  // namespace vkweb

// --- Vulkan objects ---------------------------------------------------------

struct VkInstance_T {};
struct VkPhysicalDevice_T {};
struct VkDevice_T {};
struct VkQueue_T {};

struct VkBuffer_T;
struct VkDeviceMemory_T {
    VkDeviceSize size = 0u;
    std::uint32_t type = 0u;
    // Host copy of host-visible memory.
    std::unique_ptr<std::byte[]> host;
    // Non-coherent upload memory: what vkFlushMappedMemoryRanges named is
    // what changed. Once flushed, its buffers upload those ranges alone
    // (no page hashes); never flushed, they compare pages as coherent
    // memory does.
    std::mutex mutex;
    std::vector<VkBuffer_T *> buffers;
    std::atomic<bool> flushed{false};
};

struct VkBuffer_T {
    std::uint64_t serial = vkweb::NextSerial();
    VkDeviceSize size = 0u;
    VkBufferUsageFlags usage = 0u;
    VkDeviceMemory_T *memory = nullptr;
    VkDeviceSize offset = 0u;
    wgpu::Buffer gpu;  // made on first use (GPU thread)
    // Host-written memory: a hash of each 16 KB page as last uploaded (0:
    // not uploaded), so uploads send only pages that changed.
    std::vector<std::uint64_t> pageHashes;
    // Ranges flushed since last uploaded (buffer offsets), under the memory's mutex.
    std::vector<std::pair<VkDeviceSize, VkDeviceSize>> dirty;
    std::byte *Host() const { return memory != nullptr && memory->host ? memory->host.get() + offset : nullptr; }
    // CPU-written memory (uploaded where the GPU reads it) or GPU-written
    // memory the CPU reads (read back after submissions that write it).
    bool Upload() const { return memory != nullptr && memory->host && (memory->type == 1u || memory->type == 2u); }
    bool Readback() const { return memory != nullptr && memory->host && memory->type == 3u; }
    wgpu::Buffer &Gpu();
};

struct VkImage_T {
    std::uint64_t serial = vkweb::NextSerial();
    VkImageCreateInfo info{};
    vkweb::FormatInfo format;
    std::vector<wgpu::TextureFormat> viewFormats;
    bool cube = false;
    wgpu::Texture gpu;
    wgpu::Texture &Gpu();
    std::uint32_t Width(std::uint32_t level) const { return std::max(1u, info.extent.width >> level); }
    std::uint32_t Height(std::uint32_t level) const { return std::max(1u, info.extent.height >> level); }
    std::uint32_t Depth(std::uint32_t level) const { return std::max(1u, info.extent.depth >> level); }
};

struct VkImageView_T {
    std::uint64_t serial = vkweb::NextSerial();
    VkImage_T *image = nullptr;
    VkImageViewType type = VK_IMAGE_VIEW_TYPE_2D;
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkComponentMapping components{};
    VkImageSubresourceRange range{};
    wgpu::TextureView gpu;
    wgpu::TextureView &Gpu();
    // The view as WebGPU sees it for sampling in `dimension`.
    wgpu::TextureView Sampled(vkweb::WebBinding::Dim dimension, bool depthAspect);
    std::map<int, wgpu::TextureView> sampledViews;
};

struct VkSampler_T {
    std::uint64_t serial = vkweb::NextSerial();
    VkSamplerCreateInfo info{};
    wgpu::Sampler gpu, nearest, compare;
    wgpu::Sampler &Gpu(bool filtering, bool comparison);
};

struct VkShaderModule_T {
    std::vector<std::uint32_t> words;
};

struct VkDescriptorSetLayout_T {
    std::vector<VkDescriptorSetLayoutBinding> bindings;
    bool push = false;
    const VkDescriptorSetLayoutBinding *Find(std::uint32_t binding) const {
        for (const auto &entry : bindings) {
            if (entry.binding == binding) return &entry;
        }
        return nullptr;
    }
};

struct VkPipelineLayout_T {
    std::vector<VkDescriptorSetLayout_T *> sets;
    std::uint32_t pushBytes = 0u;
};

struct VkPipelineCache_T {};

// One descriptor as written.
struct Descriptor {
    VkDescriptorType type = VK_DESCRIPTOR_TYPE_MAX_ENUM;
    VkBuffer_T *buffer = nullptr;
    VkDeviceSize offset = 0u, range = 0u;
    VkImageView_T *view = nullptr;
    VkSampler_T *sampler = nullptr;
};

struct VkDescriptorSet_T {
    VkDescriptorSetLayout_T *layout = nullptr;
    std::map<std::uint32_t, std::vector<Descriptor>> bindings;
    mutable std::mutex mutex;  // tables are written while frames record
    Descriptor Get(std::uint32_t binding, std::uint32_t element) const {
        std::lock_guard<std::mutex> lock(mutex);
        const auto found = bindings.find(binding);
        if (found == bindings.end() || element >= found->second.size()) return {};
        return found->second[element];
    }
};

struct VkDescriptorPool_T {
    std::vector<VkDescriptorSet_T *> sets;
};

struct VkPipeline_T;
struct VkFence_T {
    std::mutex mutex;
    std::condition_variable done;
    bool signaled = false;
    std::uint32_t pending = 0u;  // submissions not finished
};
struct VkSemaphore_T {
    std::atomic<std::uint64_t> value{0u};
};
struct VkEvent_T {};

struct VkQueryPool_T {
    VkQueryType type = VK_QUERY_TYPE_OCCLUSION;
    std::uint32_t count = 0u;
    std::mutex mutex;
    std::vector<std::uint64_t> results;
    std::vector<std::uint8_t> available;
    wgpu::QuerySet gpu;
};

struct VkCommandPool_T;
struct VkCommandBuffer_T;

struct VkSurfaceKHR_T {};
struct VkSwapchainKHR_T {};
struct VkDebugUtilsMessengerEXT_T {};
