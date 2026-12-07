// Vulkan on WebGPU: instance, device, memory and resource objects.
#include "vk/vkweb.h"
#include "vk/vkweb_commands.h"
#include "vk/vkweb_pipeline.h"

#include <emscripten/emscripten.h>

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <cstring>

using namespace vkweb;

namespace {

VkInstance_T theInstance;
VkPhysicalDevice_T thePhysical;
VkDevice_T theDevice;
VkQueue_T theQueue;

// Memory types: 0 GPU only, 1 CPU-written (uploaded where the GPU reads it),
// 2 GPU-written (read back for the CPU).
// (The coherent upload kind before the readback one: allocations that ask
// for coherent memory alone find it first.)
constexpr std::uint32_t DeviceType = 0u, UploadType = 1u, CoherentUploadType = 2u, ReadbackType = 3u;

const char *const DeviceExtensionNames[] = {
        VK_KHR_PUSH_DESCRIPTOR_EXTENSION_NAME,
        VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME,
        VK_EXT_DEPTH_CLIP_CONTROL_EXTENSION_NAME,
};

template <typename T> T *Find(void *chain, VkStructureType type) {
    for (auto *at = static_cast<VkBaseOutStructure *>(chain); at != nullptr; at = at->pNext) {
        if (at->sType == type) return reinterpret_cast<T *>(at);
    }
    return nullptr;
}

template <typename T> const T *FindIn(const void *chain, VkStructureType type) {
    for (auto *at = static_cast<const VkBaseInStructure *>(chain); at != nullptr; at = at->pNext) {
        if (at->sType == type) return reinterpret_cast<const T *>(at);
    }
    return nullptr;
}

template <typename T> VkResult Enumerate(const std::vector<T> &items, std::uint32_t *count, T *out) {
    if (out == nullptr) {
        *count = static_cast<std::uint32_t>(items.size());
        return VK_SUCCESS;
    }
    const std::uint32_t n = std::min<std::uint32_t>(*count, static_cast<std::uint32_t>(items.size()));
    std::copy(items.begin(), items.begin() + n, out);
    *count = n;
    return n < items.size() ? VK_INCOMPLETE : VK_SUCCESS;
}

}  // namespace

std::uint64_t vkweb::NextSerial() {
    static std::atomic<std::uint64_t> next{1u};
    return next.fetch_add(1u);
}

// --- instance and physical device

extern "C" {

VKAPI_ATTR VkResult VKAPI_CALL vkEnumerateInstanceVersion(std::uint32_t *version) {
    *version = VK_API_VERSION_1_3;
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateInstance(const VkInstanceCreateInfo *, const VkAllocationCallbacks *,
                                                VkInstance *instance) {
    *instance = &theInstance;
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL vkDestroyInstance(VkInstance, const VkAllocationCallbacks *) {}

VKAPI_ATTR VkResult VKAPI_CALL vkEnumeratePhysicalDevices(VkInstance, std::uint32_t *count,
                                                          VkPhysicalDevice *devices) {
    return Enumerate(std::vector<VkPhysicalDevice>{&thePhysical}, count, devices);
}

VKAPI_ATTR VkResult VKAPI_CALL vkEnumerateDeviceExtensionProperties(VkPhysicalDevice, const char *,
                                                                    std::uint32_t *count,
                                                                    VkExtensionProperties *properties) {
    std::vector<VkExtensionProperties> list;
    for (const char *name : DeviceExtensionNames) {
        VkExtensionProperties entry{};
        std::strncpy(entry.extensionName, name, sizeof entry.extensionName - 1u);
        entry.specVersion = 1u;
        list.push_back(entry);
    }
    return Enumerate(list, count, properties);
}

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceProperties(VkPhysicalDevice, VkPhysicalDeviceProperties *out) {
    *out = {};
    const wgpu::Limits &limits = GpuLimits();
    out->apiVersion = VK_API_VERSION_1_3;
    out->driverVersion = 1u;
    out->vendorID = 0x10005u;  // no vendor's paths
    out->deviceID = 1u;
    out->deviceType = VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU;
    std::strncpy(out->deviceName, "WebGPU", sizeof out->deviceName - 1u);
    VkPhysicalDeviceLimits &l = out->limits;
    l.maxImageDimension1D = l.maxImageDimension2D = limits.maxTextureDimension2D;
    l.maxImageDimension3D = limits.maxTextureDimension3D;
    l.maxImageDimensionCube = limits.maxTextureDimension2D;
    l.maxImageArrayLayers = limits.maxTextureArrayLayers;
    l.maxTexelBufferElements = 1u << 16u;
    l.maxUniformBufferRange = static_cast<std::uint32_t>(limits.maxUniformBufferBindingSize);
    l.maxStorageBufferRange = static_cast<std::uint32_t>(std::min<std::uint64_t>(limits.maxStorageBufferBindingSize,
                                                                                 0xffffffffu));
    l.maxPushConstantsSize = 128u;
    l.maxMemoryAllocationCount = 1u << 20u;
    l.maxSamplerAllocationCount = 4000u;
    l.bufferImageGranularity = 1u;
    l.maxBoundDescriptorSets = 4u;
    l.maxPerStageDescriptorSamplers = 1u << 16u;
    l.maxPerStageDescriptorUniformBuffers = 12u;
    l.maxPerStageDescriptorStorageBuffers = limits.maxStorageBuffersPerShaderStage;
    l.maxPerStageDescriptorSampledImages = 1u << 16u;
    l.maxPerStageDescriptorStorageImages = limits.maxStorageTexturesPerShaderStage;
    l.maxPerStageResources = 1u << 16u;
    l.maxDescriptorSetSamplers = l.maxDescriptorSetSampledImages = 1u << 16u;
    l.maxDescriptorSetUniformBuffers = 72u;
    l.maxDescriptorSetUniformBuffersDynamic = 8u;
    l.maxDescriptorSetStorageBuffers = 72u;
    l.maxDescriptorSetStorageBuffersDynamic = 4u;
    l.maxDescriptorSetStorageImages = 24u;
    l.maxVertexInputAttributes = limits.maxVertexAttributes;
    l.maxVertexInputBindings = limits.maxVertexBuffers;
    l.maxVertexInputAttributeOffset = 2047u;
    l.maxVertexInputBindingStride = limits.maxVertexBufferArrayStride;
    l.maxVertexOutputComponents = 4u * limits.maxInterStageShaderVariables;
    l.maxFragmentInputComponents = 4u * limits.maxInterStageShaderVariables;
    l.maxFragmentOutputAttachments = limits.maxColorAttachments;
    l.maxFragmentCombinedOutputResources = 16u;
    l.maxComputeSharedMemorySize = limits.maxComputeWorkgroupStorageSize;
    l.maxComputeWorkGroupCount[0] = l.maxComputeWorkGroupCount[1] = l.maxComputeWorkGroupCount[2] =
            limits.maxComputeWorkgroupsPerDimension;
    l.maxComputeWorkGroupInvocations = limits.maxComputeInvocationsPerWorkgroup;
    l.maxComputeWorkGroupSize[0] = limits.maxComputeWorkgroupSizeX;
    l.maxComputeWorkGroupSize[1] = limits.maxComputeWorkgroupSizeY;
    l.maxComputeWorkGroupSize[2] = limits.maxComputeWorkgroupSizeZ;
    l.subPixelPrecisionBits = l.subTexelPrecisionBits = l.mipmapPrecisionBits = 8u;
    l.maxDrawIndexedIndexValue = 0xffffffffu;
    l.maxDrawIndirectCount = 1u << 20u;
    l.maxSamplerLodBias = 15.0f;
    l.maxSamplerAnisotropy = 16.0f;
    l.maxViewports = 1u;
    l.maxViewportDimensions[0] = l.maxViewportDimensions[1] = limits.maxTextureDimension2D;
    l.viewportBoundsRange[0] = -32768.0f;
    l.viewportBoundsRange[1] = 32767.0f;
    l.minMemoryMapAlignment = 64u;
    l.minTexelBufferOffsetAlignment = 256u;
    l.minUniformBufferOffsetAlignment = limits.minUniformBufferOffsetAlignment;
    l.minStorageBufferOffsetAlignment = limits.minStorageBufferOffsetAlignment;
    l.maxFramebufferWidth = l.maxFramebufferHeight = limits.maxTextureDimension2D;
    l.maxFramebufferLayers = 1u;
    l.framebufferColorSampleCounts = l.framebufferDepthSampleCounts = l.framebufferStencilSampleCounts =
            l.framebufferNoAttachmentsSampleCounts = VK_SAMPLE_COUNT_1_BIT | VK_SAMPLE_COUNT_4_BIT;
    l.maxColorAttachments = limits.maxColorAttachments;
    l.sampledImageColorSampleCounts = l.sampledImageIntegerSampleCounts = l.sampledImageDepthSampleCounts =
            l.sampledImageStencilSampleCounts = l.storageImageSampleCounts =
                    VK_SAMPLE_COUNT_1_BIT | VK_SAMPLE_COUNT_4_BIT;
    l.maxSampleMaskWords = 1u;
    l.timestampComputeAndGraphics = VK_FALSE;
    l.timestampPeriod = 1.0f;
    l.maxClipDistances = 8u;
    l.maxCombinedClipAndCullDistances = 8u;
    l.discreteQueuePriorities = 2u;
    l.pointSizeRange[0] = l.pointSizeRange[1] = 1.0f;
    l.lineWidthRange[0] = l.lineWidthRange[1] = 1.0f;
    l.optimalBufferCopyOffsetAlignment = 256u;
    l.optimalBufferCopyRowPitchAlignment = 256u;
    l.nonCoherentAtomSize = 64u;
}

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceProperties2(VkPhysicalDevice physical,
                                                          VkPhysicalDeviceProperties2 *out) {
    vkGetPhysicalDeviceProperties(physical, &out->properties);
    for (auto *at = static_cast<VkBaseOutStructure *>(out->pNext); at != nullptr; at = at->pNext) {
        switch (at->sType) {
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_INDEXING_PROPERTIES: {
            auto *p = reinterpret_cast<VkPhysicalDeviceDescriptorIndexingProperties *>(at);
            p->maxUpdateAfterBindDescriptorsInAllPools = 1u << 20u;
            p->maxPerStageDescriptorUpdateAfterBindSamplers = p->maxPerStageDescriptorUpdateAfterBindSampledImages =
                    p->maxDescriptorSetUpdateAfterBindSamplers = p->maxDescriptorSetUpdateAfterBindSampledImages =
                            p->maxPerStageUpdateAfterBindResources = 1u << 16u;
            p->maxPerStageDescriptorUpdateAfterBindUniformBuffers = 12u;
            p->maxPerStageDescriptorUpdateAfterBindStorageBuffers = 8u;
            p->maxDescriptorSetUpdateAfterBindUniformBuffers = p->maxDescriptorSetUpdateAfterBindStorageBuffers = 72u;
            p->maxDescriptorSetUpdateAfterBindUniformBuffersDynamic = 8u;
            p->maxDescriptorSetUpdateAfterBindStorageBuffersDynamic = 4u;
            break;
        }
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PUSH_DESCRIPTOR_PROPERTIES_KHR:
            reinterpret_cast<VkPhysicalDevicePushDescriptorPropertiesKHR *>(at)->maxPushDescriptors = 32u;
            break;
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_3_PROPERTIES: {
            auto *p = reinterpret_cast<VkPhysicalDeviceMaintenance3Properties *>(at);
            p->maxPerSetDescriptors = 1u << 20u;
            p->maxMemoryAllocationSize = VkDeviceSize(1u) << 31u;
            break;
        }
        default:
            break;  // left as the caller zeroed it (subgroups: none, ids: zero)
        }
    }
}

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceFeatures(VkPhysicalDevice, VkPhysicalDeviceFeatures *out) {
    *out = {};
    out->robustBufferAccess = VK_FALSE;
    out->independentBlend = VK_TRUE;
    out->multiDrawIndirect = VK_TRUE;
    out->drawIndirectFirstInstance = VK_TRUE;
    out->depthClamp = GpuHasFeature(wgpu::FeatureName::DepthClipControl) ? VK_TRUE : VK_FALSE;
    out->depthBiasClamp = VK_TRUE;
    out->samplerAnisotropy = VK_TRUE;
    out->textureCompressionBC = GpuHasFeature(wgpu::FeatureName::TextureCompressionBC) ? VK_TRUE : VK_FALSE;
    out->occlusionQueryPrecise = VK_TRUE;
    out->fragmentStoresAndAtomics = VK_TRUE;
    out->shaderClipDistance = GpuHasFeature(wgpu::FeatureName::ClipDistances) ? VK_TRUE : VK_FALSE;
    out->imageCubeArray = VK_TRUE;
    out->shaderImageGatherExtended = VK_TRUE;
    out->fullDrawIndexUint32 = VK_TRUE;
}

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceFeatures2(VkPhysicalDevice physical, VkPhysicalDeviceFeatures2 *out) {
    vkGetPhysicalDeviceFeatures(physical, &out->features);
    for (auto *at = static_cast<VkBaseOutStructure *>(out->pNext); at != nullptr; at = at->pNext) {
        switch (at->sType) {
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES:
            reinterpret_cast<VkPhysicalDeviceVulkan11Features *>(at)->shaderDrawParameters = VK_TRUE;
            break;
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES: {
            auto *f = reinterpret_cast<VkPhysicalDeviceVulkan12Features *>(at);
            f->descriptorIndexing = f->runtimeDescriptorArray = f->descriptorBindingPartiallyBound =
                    f->descriptorBindingSampledImageUpdateAfterBind = f->shaderSampledImageArrayNonUniformIndexing =
                            f->descriptorBindingUpdateUnusedWhilePending =
                                    f->descriptorBindingVariableDescriptorCount = VK_TRUE;
            f->timelineSemaphore = VK_TRUE;
            f->hostQueryReset = VK_TRUE;
            f->separateDepthStencilLayouts = VK_TRUE;
            // Texture kernels: 8-bit storage is rewritten to words.
            f->storageBuffer8BitAccess = f->shaderInt8 = VK_TRUE;
            break;
        }
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES:
            reinterpret_cast<VkPhysicalDeviceDynamicRenderingFeatures *>(at)->dynamicRendering = VK_TRUE;
            break;
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES:
            reinterpret_cast<VkPhysicalDeviceVulkan13Features *>(at)->dynamicRendering = VK_TRUE;
            break;
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DEPTH_CLIP_CONTROL_FEATURES_EXT:
            reinterpret_cast<VkPhysicalDeviceDepthClipControlFeaturesEXT *>(at)->depthClipControl = VK_TRUE;
            break;
        default:
            break;
        }
    }
}

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceQueueFamilyProperties(VkPhysicalDevice, std::uint32_t *count,
                                                                    VkQueueFamilyProperties *out) {
    VkQueueFamilyProperties family{};
    family.queueFlags = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT | VK_QUEUE_TRANSFER_BIT;
    family.queueCount = 1u;
    family.timestampValidBits = 0u;
    family.minImageTransferGranularity = {1u, 1u, 1u};
    Enumerate(std::vector<VkQueueFamilyProperties>{family}, count, out);
}

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceMemoryProperties(VkPhysicalDevice,
                                                               VkPhysicalDeviceMemoryProperties *out) {
    *out = {};
    out->memoryHeapCount = 2u;
    out->memoryHeaps[0] = {VkDeviceSize(4096u) << 20u, VK_MEMORY_HEAP_DEVICE_LOCAL_BIT};
    // (Above 1 GB: the allocator then makes blocks of the size it is told,
    // not an eighth of the heap; host blocks live in the wasm heap.)
    out->memoryHeaps[1] = {VkDeviceSize(2048u) << 20u, 0u};
    out->memoryTypeCount = 4u;
    out->memoryTypes[DeviceType] = {VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0u};
    // Uploads: flushed writes are uploaded as named (see VkDeviceMemory_T);
    // the coherent kind (asked for by name) compares pages instead.
    out->memoryTypes[UploadType] = {VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | (std::getenv("FVW_COHERENT") ? VK_MEMORY_PROPERTY_HOST_COHERENT_BIT : 0u), 1u};
    out->memoryTypes[CoherentUploadType] = {VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, 1u};
    out->memoryTypes[ReadbackType] = {VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT |
                                              VK_MEMORY_PROPERTY_HOST_CACHED_BIT,
                                      1u};
}

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceMemoryProperties2(VkPhysicalDevice physical,
                                                                VkPhysicalDeviceMemoryProperties2 *out) {
    vkGetPhysicalDeviceMemoryProperties(physical, &out->memoryProperties);
}

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceFormatProperties(VkPhysicalDevice, VkFormat format,
                                                               VkFormatProperties *out) {
    *out = {};
    const FormatInfo info = Format(format);
    if (VertexFormat(format) != wgpu::VertexFormat(0)) out->bufferFeatures |= VK_FORMAT_FEATURE_VERTEX_BUFFER_BIT;
    if (info.format == wgpu::TextureFormat::Undefined) return;
    VkFormatFeatureFlags features = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_TRANSFER_SRC_BIT |
            VK_FORMAT_FEATURE_TRANSFER_DST_BIT | VK_FORMAT_FEATURE_BLIT_SRC_BIT;
    if (info.filterable) features |= VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
    if (info.depth || info.stencil) {
        features |= VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT;
    } else if (info.convert == FormatInfo::Convert::None && info.blockSize == 1u) {
        switch (info.format) {
        case wgpu::TextureFormat::R8Snorm: case wgpu::TextureFormat::RG8Snorm: case wgpu::TextureFormat::RGBA8Snorm:
            break;
        default:
            features |= VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT |
                    VK_FORMAT_FEATURE_BLIT_DST_BIT;
        }
    }
    out->optimalTilingFeatures = features;
    out->linearTilingFeatures = features & (VK_FORMAT_FEATURE_TRANSFER_SRC_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT);
}

VKAPI_ATTR VkResult VKAPI_CALL vkGetPhysicalDeviceImageFormatProperties2(
        VkPhysicalDevice, const VkPhysicalDeviceImageFormatInfo2 *, VkImageFormatProperties2 *) {
    return VK_ERROR_FORMAT_NOT_SUPPORTED;  // asked for external memory only
}

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceExternalSemaphoreProperties(
        VkPhysicalDevice, const VkPhysicalDeviceExternalSemaphoreInfo *, VkExternalSemaphoreProperties *out) {
    out->exportFromImportedHandleTypes = out->compatibleHandleTypes = 0u;
    out->externalSemaphoreFeatures = 0u;
}

VKAPI_ATTR VkResult VKAPI_CALL vkGetPhysicalDeviceSurfaceSupportKHR(VkPhysicalDevice, std::uint32_t, VkSurfaceKHR,
                                                                    VkBool32 *supported) {
    *supported = VK_FALSE;
    return VK_SUCCESS;
}
VKAPI_ATTR VkResult VKAPI_CALL vkGetPhysicalDeviceSurfaceCapabilitiesKHR(VkPhysicalDevice, VkSurfaceKHR,
                                                                         VkSurfaceCapabilitiesKHR *) {
    return VK_ERROR_SURFACE_LOST_KHR;
}
VKAPI_ATTR VkResult VKAPI_CALL vkGetPhysicalDeviceSurfaceFormatsKHR(VkPhysicalDevice, VkSurfaceKHR, std::uint32_t *count,
                                                                    VkSurfaceFormatKHR *) {
    *count = 0u;
    return VK_ERROR_SURFACE_LOST_KHR;
}
VKAPI_ATTR VkResult VKAPI_CALL vkGetPhysicalDeviceSurfacePresentModesKHR(VkPhysicalDevice, VkSurfaceKHR,
                                                                         std::uint32_t *count, VkPresentModeKHR *) {
    *count = 0u;
    return VK_ERROR_SURFACE_LOST_KHR;
}
VKAPI_ATTR void VKAPI_CALL vkDestroySurfaceKHR(VkInstance, VkSurfaceKHR, const VkAllocationCallbacks *) {}
VKAPI_ATTR VkResult VKAPI_CALL vkCreateSwapchainKHR(VkDevice, const VkSwapchainCreateInfoKHR *,
                                                    const VkAllocationCallbacks *, VkSwapchainKHR *) {
    return VK_ERROR_INITIALIZATION_FAILED;
}
VKAPI_ATTR void VKAPI_CALL vkDestroySwapchainKHR(VkDevice, VkSwapchainKHR, const VkAllocationCallbacks *) {}
VKAPI_ATTR VkResult VKAPI_CALL vkGetSwapchainImagesKHR(VkDevice, VkSwapchainKHR, std::uint32_t *count, VkImage *) {
    *count = 0u;
    return VK_ERROR_SURFACE_LOST_KHR;
}
VKAPI_ATTR VkResult VKAPI_CALL vkAcquireNextImageKHR(VkDevice, VkSwapchainKHR, std::uint64_t, VkSemaphore, VkFence,
                                                     std::uint32_t *) {
    return VK_ERROR_SURFACE_LOST_KHR;
}
VKAPI_ATTR VkResult VKAPI_CALL vkQueuePresentKHR(VkQueue, const VkPresentInfoKHR *) { return VK_ERROR_SURFACE_LOST_KHR; }

// --- device

VKAPI_ATTR VkResult VKAPI_CALL vkCreateDevice(VkPhysicalDevice, const VkDeviceCreateInfo *,
                                              const VkAllocationCallbacks *, VkDevice *device) {
    *device = &theDevice;
    return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL vkDestroyDevice(VkDevice, const VkAllocationCallbacks *) {}
VKAPI_ATTR void VKAPI_CALL vkGetDeviceQueue(VkDevice, std::uint32_t, std::uint32_t, VkQueue *queue) {
    *queue = &theQueue;
}

// --- memory

namespace vkweb {
std::atomic<std::uint64_t> hostMemoryBytes{0u}, hostMemoryPeak{0u};
}

VKAPI_ATTR VkResult VKAPI_CALL vkAllocateMemory(VkDevice, const VkMemoryAllocateInfo *info,
                                                const VkAllocationCallbacks *, VkDeviceMemory *memory) {
    auto *object = new VkDeviceMemory_T;
    object->size = info->allocationSize;
    object->type = info->memoryTypeIndex;
    if (object->type != DeviceType) {
        object->host.reset(new (std::nothrow) std::byte[static_cast<std::size_t>(info->allocationSize)]);
        if (!object->host) {
            delete object;
            return VK_ERROR_OUT_OF_HOST_MEMORY;
        }
        const std::uint64_t now = vkweb::hostMemoryBytes += info->allocationSize;
        std::uint64_t peak = vkweb::hostMemoryPeak.load();
        while (now > peak && !vkweb::hostMemoryPeak.compare_exchange_weak(peak, now)) {}
        static const bool log = std::getenv("FVW_MEMORY_LOG") != nullptr;
        if (log) std::printf("MEMLOG alloc %p type %u %.2f MB host now %.1f MB\n", static_cast<void *>(object), object->type,
                             info->allocationSize / 1048576.0, now / 1048576.0);
    }
    *memory = object;
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL vkFreeMemory(VkDevice, VkDeviceMemory memory, const VkAllocationCallbacks *) {
    if (memory != nullptr && memory->host) {
        const std::uint64_t now = vkweb::hostMemoryBytes -= memory->size;
        static const bool log = std::getenv("FVW_MEMORY_LOG") != nullptr;
        if (log) std::printf("MEMLOG free %p type %u %.2f MB host now %.1f MB\n", static_cast<void *>(memory), memory->type,
                             memory->size / 1048576.0, now / 1048576.0);
    }
    delete memory;
}

VKAPI_ATTR VkResult VKAPI_CALL vkMapMemory(VkDevice, VkDeviceMemory memory, VkDeviceSize offset, VkDeviceSize,
                                           VkMemoryMapFlags, void **data) {
    if (!memory->host) return VK_ERROR_MEMORY_MAP_FAILED;
    *data = memory->host.get() + offset;
    return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL vkUnmapMemory(VkDevice, VkDeviceMemory) {}
VKAPI_ATTR VkResult VKAPI_CALL vkFlushMappedMemoryRanges(VkDevice, std::uint32_t count, const VkMappedMemoryRange *ranges) {
    for (std::uint32_t i = 0; i < count; ++i) {
        VkDeviceMemory_T *memory = ranges[i].memory;
        if (memory == nullptr || memory->type != UploadType) continue;
        const VkDeviceSize first = ranges[i].offset;
        const VkDeviceSize end = ranges[i].size == VK_WHOLE_SIZE ? memory->size : std::min(memory->size, first + ranges[i].size);
        std::lock_guard<std::mutex> lock(memory->mutex);
        memory->flushed = true;
        for (VkBuffer_T *buffer : memory->buffers) {
            const VkDeviceSize a = std::max(first, buffer->offset), b = std::min(end, buffer->offset + buffer->size);
            if (a < b) buffer->dirty.emplace_back(a - buffer->offset, b - buffer->offset);
        }
    }
    return VK_SUCCESS;
}
VKAPI_ATTR VkResult VKAPI_CALL vkInvalidateMappedMemoryRanges(VkDevice, std::uint32_t, const VkMappedMemoryRange *) {
    return VK_SUCCESS;
}

// --- buffers

VKAPI_ATTR VkResult VKAPI_CALL vkCreateBuffer(VkDevice, const VkBufferCreateInfo *info, const VkAllocationCallbacks *,
                                              VkBuffer *buffer) {
    auto *object = new VkBuffer_T;
    object->size = info->size;
    object->usage = info->usage;
    *buffer = object;
    // FVW_BIG_BUFFERS=MB (default 128): buffers from that size up, with stacks.
    static const char *traceSize = std::getenv("FVW_BIG_BUFFERS");
    static const VkDeviceSize traceBytes = VkDeviceSize(traceSize != nullptr && std::atoi(traceSize) > 1 ? std::atoi(traceSize) : 128) << 20u;
    if (traceSize != nullptr && info->size >= traceBytes) {
        char stack[3000];
        emscripten_get_callstack(EM_LOG_C_STACK | EM_LOG_NO_PATHS, stack, sizeof stack);
        std::fprintf(stderr, "BIGBUFFER %llu bytes usage 0x%x serial %llu\n%s\n", (unsigned long long)info->size, info->usage,
                     (unsigned long long)object->serial, stack);
    }
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL vkDestroyBuffer(VkDevice, VkBuffer buffer, const VkAllocationCallbacks *) {
    if (buffer == nullptr) return;
    ForgetObject(buffer->serial);
    if (buffer->memory != nullptr && buffer->memory->host) {
        std::lock_guard<std::mutex> lock(buffer->memory->mutex);
        auto &bound = buffer->memory->buffers;
        bound.erase(std::remove(bound.begin(), bound.end(), buffer), bound.end());
    }
    ReleaseOnGpuThread([gpu = std::move(buffer->gpu)]() mutable { if (gpu) gpu.Destroy(); gpu = nullptr; });
    delete buffer;
}

static VkMemoryRequirements BufferRequirements(VkDeviceSize size) {
    VkMemoryRequirements requirements{};
    requirements.size = (size + 255u) & ~VkDeviceSize(255u);
    requirements.alignment = 256u;
    requirements.memoryTypeBits = 0xfu;
    return requirements;
}

VKAPI_ATTR void VKAPI_CALL vkGetBufferMemoryRequirements(VkDevice, VkBuffer buffer, VkMemoryRequirements *out) {
    *out = BufferRequirements(buffer->size);
}
VKAPI_ATTR void VKAPI_CALL vkGetBufferMemoryRequirements2(VkDevice, const VkBufferMemoryRequirementsInfo2 *info,
                                                          VkMemoryRequirements2 *out) {
    out->memoryRequirements = BufferRequirements(info->buffer->size);
    if (auto *dedicated = Find<VkMemoryDedicatedRequirements>(out->pNext,
                                                              VK_STRUCTURE_TYPE_MEMORY_DEDICATED_REQUIREMENTS)) {
        dedicated->prefersDedicatedAllocation = dedicated->requiresDedicatedAllocation = VK_FALSE;
    }
}
VKAPI_ATTR void VKAPI_CALL vkGetDeviceBufferMemoryRequirements(VkDevice, const VkDeviceBufferMemoryRequirements *info,
                                                               VkMemoryRequirements2 *out) {
    out->memoryRequirements = BufferRequirements(info->pCreateInfo->size);
}

VKAPI_ATTR VkResult VKAPI_CALL vkBindBufferMemory(VkDevice, VkBuffer buffer, VkDeviceMemory memory,
                                                  VkDeviceSize offset) {
    buffer->memory = memory;
    buffer->offset = offset;
    if (memory != nullptr && memory->host) {
        std::lock_guard<std::mutex> lock(memory->mutex);
        memory->buffers.push_back(buffer);
    }
    return VK_SUCCESS;
}
VKAPI_ATTR VkResult VKAPI_CALL vkBindBufferMemory2(VkDevice device, std::uint32_t count,
                                                   const VkBindBufferMemoryInfo *infos) {
    for (std::uint32_t i = 0; i < count; ++i) {
        vkBindBufferMemory(device, infos[i].buffer, infos[i].memory, infos[i].memoryOffset);
    }
    return VK_SUCCESS;
}
VKAPI_ATTR VkDeviceAddress VKAPI_CALL vkGetBufferDeviceAddress(VkDevice, const VkBufferDeviceAddressInfo *) {
    return 0u;  // not offered (bufferDeviceAddress is off)
}

// --- images

static VkMemoryRequirements ImageRequirements(const VkImageCreateInfo &info) {
    const FormatInfo format = Format(info.format);
    VkDeviceSize bytes = 0u;
    for (std::uint32_t level = 0; level < info.mipLevels; ++level) {
        const std::uint32_t w = std::max(1u, info.extent.width >> level), h = std::max(1u, info.extent.height >> level),
                            d = std::max(1u, info.extent.depth >> level);
        const std::uint32_t bw = (w + format.blockSize - 1u) / format.blockSize,
                            bh = (h + format.blockSize - 1u) / format.blockSize;
        bytes += VkDeviceSize(bw) * bh * d * std::max(format.blockBytes, 1u);
    }
    bytes *= info.arrayLayers * std::max<std::uint32_t>(1u, info.samples);
    VkMemoryRequirements requirements{};
    requirements.size = std::max<VkDeviceSize>(256u, (bytes + 255u) & ~VkDeviceSize(255u));
    requirements.alignment = 256u;
    requirements.memoryTypeBits = 1u << DeviceType;
    return requirements;
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateImage(VkDevice, const VkImageCreateInfo *info, const VkAllocationCallbacks *,
                                             VkImage *image) {
    auto *object = new VkImage_T;
    object->info = *info;
    object->info.pNext = nullptr;
    object->info.pQueueFamilyIndices = nullptr;
    object->info.queueFamilyIndexCount = 0u;
    object->format = Format(info->format);
    object->cube = (info->flags & VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT) != 0u;
    if (object->format.format == wgpu::TextureFormat::Undefined) {
        delete object;
        return VK_ERROR_FORMAT_NOT_SUPPORTED;
    }
    if (const auto *list = FindIn<VkImageFormatListCreateInfo>(info->pNext,
                                                               VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO)) {
        for (std::uint32_t i = 0; i < list->viewFormatCount; ++i) {
            const wgpu::TextureFormat view = Format(list->pViewFormats[i]).format;
            if (view != object->format.format && view != wgpu::TextureFormat::Undefined) {
                object->viewFormats.push_back(view);
            }
        }
    }
    *image = object;
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL vkDestroyImage(VkDevice, VkImage image, const VkAllocationCallbacks *) {
    if (image == nullptr) return;
    ForgetObject(image->serial);
    ReleaseOnGpuThread([gpu = std::move(image->gpu)]() mutable { if (gpu) gpu.Destroy(); gpu = nullptr; });
    delete image;
}

VKAPI_ATTR void VKAPI_CALL vkGetImageMemoryRequirements(VkDevice, VkImage image, VkMemoryRequirements *out) {
    *out = ImageRequirements(image->info);
}
VKAPI_ATTR void VKAPI_CALL vkGetImageMemoryRequirements2(VkDevice, const VkImageMemoryRequirementsInfo2 *info,
                                                         VkMemoryRequirements2 *out) {
    out->memoryRequirements = ImageRequirements(info->image->info);
    if (auto *dedicated = Find<VkMemoryDedicatedRequirements>(out->pNext,
                                                              VK_STRUCTURE_TYPE_MEMORY_DEDICATED_REQUIREMENTS)) {
        dedicated->prefersDedicatedAllocation = dedicated->requiresDedicatedAllocation = VK_FALSE;
    }
}
VKAPI_ATTR void VKAPI_CALL vkGetDeviceImageMemoryRequirements(VkDevice, const VkDeviceImageMemoryRequirements *info,
                                                              VkMemoryRequirements2 *out) {
    out->memoryRequirements = ImageRequirements(*info->pCreateInfo);
}
VKAPI_ATTR VkResult VKAPI_CALL vkBindImageMemory(VkDevice, VkImage, VkDeviceMemory, VkDeviceSize) { return VK_SUCCESS; }
VKAPI_ATTR VkResult VKAPI_CALL vkBindImageMemory2(VkDevice, std::uint32_t, const VkBindImageMemoryInfo *) {
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateImageView(VkDevice, const VkImageViewCreateInfo *info,
                                                 const VkAllocationCallbacks *, VkImageView *view) {
    auto *object = new VkImageView_T;
    object->image = info->image;
    object->type = info->viewType;
    object->format = info->format;
    object->components = info->components;
    object->range = info->subresourceRange;
    if (object->range.levelCount == VK_REMAINING_MIP_LEVELS) {
        object->range.levelCount = info->image->info.mipLevels - object->range.baseMipLevel;
    }
    if (object->range.layerCount == VK_REMAINING_ARRAY_LAYERS) {
        object->range.layerCount = info->image->info.arrayLayers - object->range.baseArrayLayer;
    }
    *view = object;
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL vkDestroyImageView(VkDevice, VkImageView view, const VkAllocationCallbacks *) {
    if (view == nullptr) return;
    ForgetObject(view->serial);
    ReleaseOnGpuThread([gpu = std::move(view->gpu), sampled = std::move(view->sampledViews)]() mutable {
        gpu = nullptr;
        sampled.clear();
    });
    delete view;
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateSampler(VkDevice, const VkSamplerCreateInfo *info,
                                               const VkAllocationCallbacks *, VkSampler *sampler) {
    auto *object = new VkSampler_T;
    object->info = *info;
    object->info.pNext = nullptr;
    *sampler = object;
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL vkDestroySampler(VkDevice, VkSampler sampler, const VkAllocationCallbacks *) {
    if (sampler == nullptr) return;
    ForgetObject(sampler->serial);
    ReleaseOnGpuThread([gpu = std::move(sampler->gpu), nearest = std::move(sampler->nearest),
                        compare = std::move(sampler->compare)]() mutable {
        gpu = nullptr;
        nearest = nullptr;
        compare = nullptr;
    });
    delete sampler;
}

// --- shaders, layouts, descriptors

VKAPI_ATTR VkResult VKAPI_CALL vkCreateShaderModule(VkDevice, const VkShaderModuleCreateInfo *info,
                                                    const VkAllocationCallbacks *, VkShaderModule *module) {
    auto *object = new VkShaderModule_T;
    object->words.assign(info->pCode, info->pCode + info->codeSize / 4u);
    *module = object;
    return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL vkDestroyShaderModule(VkDevice, VkShaderModule module, const VkAllocationCallbacks *) {
    delete module;
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateDescriptorSetLayout(VkDevice, const VkDescriptorSetLayoutCreateInfo *info,
                                                           const VkAllocationCallbacks *,
                                                           VkDescriptorSetLayout *layout) {
    auto *object = new VkDescriptorSetLayout_T;
    object->bindings.assign(info->pBindings, info->pBindings + info->bindingCount);
    for (auto &binding : object->bindings) binding.pImmutableSamplers = nullptr;
    object->push = (info->flags & VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR) != 0u;
    *layout = object;
    return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL vkDestroyDescriptorSetLayout(VkDevice, VkDescriptorSetLayout layout,
                                                        const VkAllocationCallbacks *) {
    delete layout;
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreatePipelineLayout(VkDevice, const VkPipelineLayoutCreateInfo *info,
                                                      const VkAllocationCallbacks *, VkPipelineLayout *layout) {
    auto *object = new VkPipelineLayout_T;
    object->sets.assign(info->pSetLayouts, info->pSetLayouts + info->setLayoutCount);
    for (std::uint32_t i = 0; i < info->pushConstantRangeCount; ++i) {
        object->pushBytes = std::max(object->pushBytes,
                                     info->pPushConstantRanges[i].offset + info->pPushConstantRanges[i].size);
    }
    *layout = object;
    return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL vkDestroyPipelineLayout(VkDevice, VkPipelineLayout layout, const VkAllocationCallbacks *) {
    delete layout;
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateDescriptorPool(VkDevice, const VkDescriptorPoolCreateInfo *,
                                                      const VkAllocationCallbacks *, VkDescriptorPool *pool) {
    *pool = new VkDescriptorPool_T;
    return VK_SUCCESS;
}
VKAPI_ATTR VkResult VKAPI_CALL vkResetDescriptorPool(VkDevice, VkDescriptorPool pool, VkDescriptorPoolResetFlags) {
    for (VkDescriptorSet_T *set : pool->sets) delete set;
    pool->sets.clear();
    return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL vkDestroyDescriptorPool(VkDevice device, VkDescriptorPool pool,
                                                   const VkAllocationCallbacks *) {
    if (pool == nullptr) return;
    vkResetDescriptorPool(device, pool, 0u);
    delete pool;
}

VKAPI_ATTR VkResult VKAPI_CALL vkAllocateDescriptorSets(VkDevice, const VkDescriptorSetAllocateInfo *info,
                                                        VkDescriptorSet *sets) {
    for (std::uint32_t i = 0; i < info->descriptorSetCount; ++i) {
        auto *set = new VkDescriptorSet_T;
        set->layout = info->pSetLayouts[i];
        info->descriptorPool->sets.push_back(set);
        sets[i] = set;
    }
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL vkFreeDescriptorSets(VkDevice, VkDescriptorPool pool, std::uint32_t count,
                                                    const VkDescriptorSet *sets) {
    for (std::uint32_t i = 0; i < count; ++i) {
        pool->sets.erase(std::remove(pool->sets.begin(), pool->sets.end(), sets[i]), pool->sets.end());
        delete sets[i];
    }
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL vkUpdateDescriptorSets(VkDevice, std::uint32_t writeCount,
                                                  const VkWriteDescriptorSet *writes, std::uint32_t copyCount,
                                                  const VkCopyDescriptorSet *copies) {
    for (std::uint32_t i = 0; i < writeCount; ++i) {
        const VkWriteDescriptorSet &write = writes[i];
        VkDescriptorSet_T *set = write.dstSet;
        std::lock_guard<std::mutex> lock(set->mutex);
        std::vector<Descriptor> &binding = set->bindings[write.dstBinding];
        if (binding.size() < write.dstArrayElement + write.descriptorCount) {
            binding.resize(write.dstArrayElement + write.descriptorCount);
        }
        for (std::uint32_t k = 0; k < write.descriptorCount; ++k) {
            binding[write.dstArrayElement + k] = ToDescriptor(write, k);
        }
    }
    for (std::uint32_t i = 0; i < copyCount; ++i) {
        const VkCopyDescriptorSet &copy = copies[i];
        for (std::uint32_t k = 0; k < copy.descriptorCount; ++k) {
            const Descriptor source = copy.srcSet->Get(copy.srcBinding, copy.srcArrayElement + k);
            std::lock_guard<std::mutex> lock(copy.dstSet->mutex);
            std::vector<Descriptor> &binding = copy.dstSet->bindings[copy.dstBinding];
            if (binding.size() <= copy.dstArrayElement + k) binding.resize(copy.dstArrayElement + k + 1u);
            binding[copy.dstArrayElement + k] = source;
        }
    }
}

// --- synchronisation and queries

VKAPI_ATTR VkResult VKAPI_CALL vkCreateFence(VkDevice, const VkFenceCreateInfo *info, const VkAllocationCallbacks *,
                                             VkFence *fence) {
    auto *object = new VkFence_T;
    object->signaled = (info->flags & VK_FENCE_CREATE_SIGNALED_BIT) != 0u;
    *fence = object;
    return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL vkDestroyFence(VkDevice, VkFence fence, const VkAllocationCallbacks *) {
    if (fence == nullptr) return;
    // A fence of work in flight: wait for it first.
    std::unique_lock<std::mutex> lock(fence->mutex);
    fence->done.wait(lock, [&] { return fence->pending == 0u; });
    lock.unlock();
    delete fence;
}
VKAPI_ATTR VkResult VKAPI_CALL vkResetFences(VkDevice, std::uint32_t count, const VkFence *fences) {
    for (std::uint32_t i = 0; i < count; ++i) {
        std::lock_guard<std::mutex> lock(fences[i]->mutex);
        fences[i]->signaled = false;
    }
    return VK_SUCCESS;
}
VKAPI_ATTR VkResult VKAPI_CALL vkGetFenceStatus(VkDevice, VkFence fence) {
    std::lock_guard<std::mutex> lock(fence->mutex);
    return fence->signaled ? VK_SUCCESS : VK_NOT_READY;
}
VKAPI_ATTR VkResult VKAPI_CALL vkWaitForFences(VkDevice, std::uint32_t count, const VkFence *fences, VkBool32 all,
                                               std::uint64_t timeout) {
    for (std::uint32_t i = 0; i < count; ++i) {
        if (!WaitFence(fences[i], timeout)) return VK_TIMEOUT;
        if (!all) return VK_SUCCESS;
    }
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateSemaphore(VkDevice, const VkSemaphoreCreateInfo *info,
                                                 const VkAllocationCallbacks *, VkSemaphore *semaphore) {
    auto *object = new VkSemaphore_T;
    if (const auto *type = FindIn<VkSemaphoreTypeCreateInfo>(info->pNext,
                                                             VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO)) {
        object->value = type->initialValue;
    }
    *semaphore = object;
    return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL vkDestroySemaphore(VkDevice, VkSemaphore semaphore, const VkAllocationCallbacks *) {
    delete semaphore;
}
VKAPI_ATTR VkResult VKAPI_CALL vkWaitSemaphores(VkDevice, const VkSemaphoreWaitInfo *info, std::uint64_t) {
    // Submissions run in order on one queue: once a submission that signals
    // the value has been waited for, it is reached; wait for the queue.
    for (std::uint32_t i = 0; i < info->semaphoreCount; ++i) {
        if (info->pSemaphores[i]->value.load() < info->pValues[i]) {
            WaitQueueIdle();
            break;
        }
    }
    return VK_SUCCESS;
}
VKAPI_ATTR VkResult VKAPI_CALL vkGetSemaphoreCounterValue(VkDevice, VkSemaphore semaphore, std::uint64_t *value) {
    *value = semaphore->value.load();
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateQueryPool(VkDevice, const VkQueryPoolCreateInfo *info,
                                                 const VkAllocationCallbacks *, VkQueryPool *pool) {
    if (info->queryType != VK_QUERY_TYPE_OCCLUSION && info->queryType != VK_QUERY_TYPE_TIMESTAMP) {
        return VK_ERROR_FEATURE_NOT_PRESENT;
    }
    auto *object = new VkQueryPool_T;
    object->type = info->queryType;
    object->count = info->queryCount;
    object->results.assign(info->queryCount, 0u);
    object->available.assign(info->queryCount, 0u);
    *pool = object;
    return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL vkDestroyQueryPool(VkDevice, VkQueryPool pool, const VkAllocationCallbacks *) {
    if (pool == nullptr) return;
    ReleaseOnGpuThread([gpu = std::move(pool->gpu)]() mutable { if (gpu) gpu.Destroy(); gpu = nullptr; });
    delete pool;
}
VKAPI_ATTR VkResult VKAPI_CALL vkGetQueryPoolResults(VkDevice, VkQueryPool pool, std::uint32_t first,
                                                     std::uint32_t count, std::size_t size, void *data,
                                                     VkDeviceSize stride, VkQueryResultFlags flags) {
    std::lock_guard<std::mutex> lock(pool->mutex);
    VkResult result = VK_SUCCESS;
    auto *bytes = static_cast<std::byte *>(data);
    for (std::uint32_t i = 0; i < count; ++i) {
        const std::uint32_t query = first + i;
        if (static_cast<std::size_t>(i) * stride >= size) break;
        const bool available = pool->available[query] != 0u;
        if (!available) result = VK_NOT_READY;
        std::byte *at = bytes + static_cast<std::size_t>(i * stride);
        if ((flags & VK_QUERY_RESULT_64_BIT) != 0u) {
            if (available || (flags & VK_QUERY_RESULT_PARTIAL_BIT)) std::memcpy(at, &pool->results[query], 8u);
            if (flags & VK_QUERY_RESULT_WITH_AVAILABILITY_BIT) {
                const std::uint64_t value = available ? 1u : 0u;
                std::memcpy(at + 8, &value, 8u);
            }
        } else {
            const std::uint32_t value = static_cast<std::uint32_t>(pool->results[query]);
            if (available || (flags & VK_QUERY_RESULT_PARTIAL_BIT)) std::memcpy(at, &value, 4u);
            if (flags & VK_QUERY_RESULT_WITH_AVAILABILITY_BIT) {
                const std::uint32_t flag = available ? 1u : 0u;
                std::memcpy(at + 4, &flag, 4u);
            }
        }
    }
    return result;
}
VKAPI_ATTR void VKAPI_CALL vkResetQueryPool(VkDevice, VkQueryPool pool, std::uint32_t first, std::uint32_t count) {
    std::lock_guard<std::mutex> lock(pool->mutex);
    for (std::uint32_t i = first; i < first + count && i < pool->count; ++i) {
        pool->available[i] = 0u;
        pool->results[i] = 0u;
    }
}

// The cache's data are the driver's shader translations (all of them: one
// set per process, vkweb_pipeline.cpp).
VKAPI_ATTR VkResult VKAPI_CALL vkCreatePipelineCache(VkDevice, const VkPipelineCacheCreateInfo *info,
                                                     const VkAllocationCallbacks *, VkPipelineCache *cache) {
    if (info != nullptr && info->initialDataSize > 0u && info->pInitialData != nullptr) {
        vkweb::LoadTranslations(static_cast<const std::uint8_t *>(info->pInitialData), info->initialDataSize);
    }
    *cache = new VkPipelineCache_T;
    return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL vkDestroyPipelineCache(VkDevice, VkPipelineCache cache, const VkAllocationCallbacks *) {
    delete cache;
}
VKAPI_ATTR VkResult VKAPI_CALL vkGetPipelineCacheData(VkDevice, VkPipelineCache, std::size_t *size, void *data) {
    // Serialized again only when something was added (saves ask often).
    static std::mutex mutex;
    static std::uint64_t generation = 0u;
    static std::vector<std::uint8_t> serialized;
    std::lock_guard<std::mutex> lock(mutex);
    if (generation != vkweb::TranslationsGeneration()) {
        generation = vkweb::TranslationsGeneration();
        vkweb::SaveTranslations(&serialized);
    }
    const std::vector<std::uint8_t> &bytes = serialized;
    if (data == nullptr) {
        *size = bytes.size();
        return VK_SUCCESS;
    }
    const std::size_t copied = std::min(*size, bytes.size());
    std::memcpy(data, bytes.data(), copied);
    *size = copied;
    return copied < bytes.size() ? VK_INCOMPLETE : VK_SUCCESS;
}
VKAPI_ATTR VkResult VKAPI_CALL vkMergePipelineCaches(VkDevice, VkPipelineCache, std::uint32_t,
                                                     const VkPipelineCache *) {
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL vkDeviceWaitIdle(VkDevice) {
    WaitQueueIdle();
    return VK_SUCCESS;
}
VKAPI_ATTR VkResult VKAPI_CALL vkQueueWaitIdle(VkQueue) {
    WaitQueueIdle();
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL vkSetDebugUtilsObjectNameEXT(VkDevice, const VkDebugUtilsObjectNameInfoEXT *) {
    return VK_SUCCESS;
}

}  // extern "C"

Descriptor vkweb::ToDescriptor(const VkWriteDescriptorSet &write, std::uint32_t k) {
    Descriptor descriptor;
    descriptor.type = write.descriptorType;
    switch (write.descriptorType) {
    case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER: case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER:
    case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC: case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC: {
        const VkDescriptorBufferInfo &info = write.pBufferInfo[k];
        descriptor.buffer = info.buffer;
        descriptor.offset = info.offset;
        descriptor.range = info.range == VK_WHOLE_SIZE && info.buffer != nullptr ? info.buffer->size - info.offset
                                                                                  : info.range;
        break;
    }
    case VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER: case VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE:
    case VK_DESCRIPTOR_TYPE_STORAGE_IMAGE: case VK_DESCRIPTOR_TYPE_SAMPLER:
        descriptor.view = write.pImageInfo[k].imageView;
        descriptor.sampler = write.pImageInfo[k].sampler;
        break;
    default:
        break;
    }
    return descriptor;
}
