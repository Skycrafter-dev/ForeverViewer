#define VMA_IMPLEMENTATION
#define VMA_STATIC_VULKAN_FUNCTIONS 1
#define VMA_DYNAMIC_VULKAN_FUNCTIONS 0
#include "app/vk/resources.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace foreverviewer::vk {

Allocator::Allocator(Device &device) : device_(device) {
    VmaAllocatorCreateInfo info{};
    info.physicalDevice = device.Physical();
    info.device = device.Handle();
    info.instance = device.Instance();
    info.vulkanApiVersion = device.ApiVersion();
    if (device.Capabilities().memoryBudget) info.flags |= VMA_ALLOCATOR_CREATE_EXT_MEMORY_BUDGET_BIT;
    if (device.Capabilities().bufferDeviceAddress) info.flags |= VMA_ALLOCATOR_CREATE_BUFFER_DEVICE_ADDRESS_BIT;
#ifdef __EMSCRIPTEN__
    // (The web driver keeps a copy of host-visible memory in the heap, which
    // never shrinks: small blocks waste less of it; larger buffers get
    // memory of their own.)
    info.preferredLargeHeapBlockSize = 8ull << 20u;
#endif
    Check(vmaCreateAllocator(&info, &allocator_), "Create Vulkan memory allocator");
}

std::string Allocator::Report() const {
    VmaTotalStatistics total{};
    vmaCalculateStatistics(allocator_, &total);
    VmaBudget budgets[VK_MAX_MEMORY_HEAPS]{};
    vmaGetHeapBudgets(allocator_, budgets);
    const VkPhysicalDeviceMemoryProperties *memory = nullptr;
    vmaGetMemoryProperties(allocator_, &memory);
    std::string text;
    char line[256];
    const auto mb = [](VkDeviceSize bytes) { return static_cast<double>(bytes) / (1024.0 * 1024.0); };
    for (std::uint32_t heap = 0u; heap < memory->memoryHeapCount; ++heap) {
        const VmaDetailedStatistics &stats = total.memoryHeap[heap];
        if (stats.statistics.blockCount == 0u) continue;
        std::snprintf(line, sizeof line,
                      "heap %u%s: %u blocks %.1f MB, %u allocations %.1f MB; budget %.0f MB, usage %.1f MB\n",
                      heap, (memory->memoryHeaps[heap].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) ? " (device)" : "",
                      stats.statistics.blockCount, mb(stats.statistics.blockBytes),
                      stats.statistics.allocationCount, mb(stats.statistics.allocationBytes),
                      mb(budgets[heap].budget), mb(budgets[heap].usage));
        text += line;
    }
    return text;
}

Allocator::~Allocator() {
    if (allocator_ != VK_NULL_HANDLE) vmaDestroyAllocator(allocator_);
}

Buffer::Buffer(Allocator &allocator, VkDeviceSize size, VkBufferUsageFlags usage, MemoryUse use,
               bool sharedQueues)
    : allocator_(allocator.Handle()), size_(size) {
    VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    info.size = std::max<VkDeviceSize>(size, 4u);
    info.usage = usage;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    std::array<std::uint32_t, 3> families{};
    if (sharedQueues) {
        const Device &device = allocator.Owner();
        for (const QueueKind kind : {QueueKind::Graphics, QueueKind::Compute, QueueKind::Transfer}) {
            const std::uint32_t family = device.FamilyFor(kind);
            if (std::find(families.begin(), families.begin() + info.queueFamilyIndexCount, family) ==
                families.begin() + info.queueFamilyIndexCount) {
                families[info.queueFamilyIndexCount++] = family;
            }
        }
        if (info.queueFamilyIndexCount > 1u) {
            info.sharingMode = VK_SHARING_MODE_CONCURRENT;
            info.pQueueFamilyIndices = families.data();
        } else {
            info.queueFamilyIndexCount = 0u;
        }
    }
    VmaAllocationCreateInfo allocation{};
    allocation.usage = VMA_MEMORY_USAGE_AUTO;
    if (use == MemoryUse::Upload) {
        allocation.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
                VMA_ALLOCATION_CREATE_MAPPED_BIT;
    } else if (use == MemoryUse::Staging) {
        // (Not the small device-local host-visible heap without ReBAR.)
        allocation.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST;
        allocation.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
                VMA_ALLOCATION_CREATE_MAPPED_BIT;
    } else if (use == MemoryUse::Readback) {
        allocation.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
    }
#ifdef __EMSCRIPTEN__
    // FVW_DEDICATED_HOST=1: memory of its own for every host buffer
    // (diagnostics).
    static const bool dedicated = std::getenv("FVW_DEDICATED_HOST") != nullptr;
    if (dedicated && use != MemoryUse::Device) allocation.flags |= VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT;
#endif
    VmaAllocationInfo result{};
    Check(vmaCreateBuffer(allocator_, &info, &allocation, &buffer_, &allocation_, &result), "Create buffer");
    mapped_ = static_cast<std::byte *>(result.pMappedData);
    static const bool log = std::getenv("FVW_MEMORY_LOG") != nullptr;
    if (log && size >= (1u << 20)) {
        std::printf("BUFLOG %.2f MB use %d usage 0x%x memory %p+%llu\n", static_cast<double>(size) / 1048576.0,
                    static_cast<int>(use), static_cast<unsigned>(usage), static_cast<void *>(result.deviceMemory),
                    static_cast<unsigned long long>(result.offset));
    }
}

Buffer::~Buffer() { Release(); }

Buffer &Buffer::operator=(Buffer &&other) noexcept {
    if (this != &other) {
        Release();
        allocator_ = other.allocator_;
        buffer_ = other.buffer_;
        allocation_ = other.allocation_;
        size_ = other.size_;
        mapped_ = other.mapped_;
        other.buffer_ = VK_NULL_HANDLE;
        other.allocation_ = VK_NULL_HANDLE;
        other.mapped_ = nullptr;
        other.size_ = 0u;
    }
    return *this;
}

void Buffer::Release() {
    if (buffer_ != VK_NULL_HANDLE) vmaDestroyBuffer(allocator_, buffer_, allocation_);
    buffer_ = VK_NULL_HANDLE;
    allocation_ = VK_NULL_HANDLE;
    mapped_ = nullptr;
}

void Buffer::Flush(VkDeviceSize offset, VkDeviceSize size) const {
    if (allocation_ != VK_NULL_HANDLE) vmaFlushAllocation(allocator_, allocation_, offset, size);
}

void Buffer::Invalidate(VkDeviceSize offset, VkDeviceSize size) const {
    if (allocation_ != VK_NULL_HANDLE) vmaInvalidateAllocation(allocator_, allocation_, offset, size);
}

VkImageAspectFlags FormatAspect(VkFormat format) {
    switch (format) {
    case VK_FORMAT_D16_UNORM:
    case VK_FORMAT_X8_D24_UNORM_PACK32:
    case VK_FORMAT_D32_SFLOAT:
        return VK_IMAGE_ASPECT_DEPTH_BIT;
    case VK_FORMAT_D16_UNORM_S8_UINT:
    case VK_FORMAT_D24_UNORM_S8_UINT:
    case VK_FORMAT_D32_SFLOAT_S8_UINT:
        return VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
    case VK_FORMAT_S8_UINT:
        return VK_IMAGE_ASPECT_STENCIL_BIT;
    default:
        return VK_IMAGE_ASPECT_COLOR_BIT;
    }
}

bool FormatIsBlockCompressed(VkFormat format) {
    return format >= VK_FORMAT_BC1_RGB_UNORM_BLOCK && format <= VK_FORMAT_BC7_SRGB_BLOCK;
}

std::uint32_t FormatBlockBytes(VkFormat format) {
    switch (format) {
    case VK_FORMAT_R8_UNORM: case VK_FORMAT_R8_SNORM: case VK_FORMAT_R8_UINT: case VK_FORMAT_S8_UINT:
        return 1u;
    case VK_FORMAT_R8G8_UNORM: case VK_FORMAT_R8G8_SNORM: case VK_FORMAT_R16_SFLOAT: case VK_FORMAT_R16_UNORM:
    case VK_FORMAT_D16_UNORM: case VK_FORMAT_R5G6B5_UNORM_PACK16: case VK_FORMAT_B5G6R5_UNORM_PACK16:
    case VK_FORMAT_R4G4B4A4_UNORM_PACK16: case VK_FORMAT_B4G4R4A4_UNORM_PACK16:
    case VK_FORMAT_A1R5G5B5_UNORM_PACK16: case VK_FORMAT_R5G5B5A1_UNORM_PACK16:
    case VK_FORMAT_A4R4G4B4_UNORM_PACK16_EXT:
        return 2u;
    case VK_FORMAT_D16_UNORM_S8_UINT:
        return 3u;
    case VK_FORMAT_BC1_RGB_UNORM_BLOCK: case VK_FORMAT_BC1_RGBA_UNORM_BLOCK:
    case VK_FORMAT_BC1_RGB_SRGB_BLOCK: case VK_FORMAT_BC1_RGBA_SRGB_BLOCK:
    case VK_FORMAT_BC4_UNORM_BLOCK: case VK_FORMAT_BC4_SNORM_BLOCK:
    case VK_FORMAT_R16G16B16A16_SFLOAT: case VK_FORMAT_R16G16B16A16_UNORM:
    case VK_FORMAT_R32G32_SFLOAT: case VK_FORMAT_D32_SFLOAT_S8_UINT:
        return 8u;
    case VK_FORMAT_BC2_UNORM_BLOCK: case VK_FORMAT_BC2_SRGB_BLOCK:
    case VK_FORMAT_BC3_UNORM_BLOCK: case VK_FORMAT_BC3_SRGB_BLOCK:
    case VK_FORMAT_BC5_UNORM_BLOCK: case VK_FORMAT_BC5_SNORM_BLOCK:
    case VK_FORMAT_BC7_UNORM_BLOCK: case VK_FORMAT_BC7_SRGB_BLOCK:
    case VK_FORMAT_R32G32B32A32_SFLOAT: case VK_FORMAT_R32G32B32A32_UINT:
        return 16u;
    case VK_FORMAT_R32G32B32_SFLOAT:
        return 12u;
    default:
        return 4u;
    }
}

void LayoutUse(VkImageLayout layout, VkPipelineStageFlags *stages, VkAccessFlags *access) {
    switch (layout) {
    case VK_IMAGE_LAYOUT_UNDEFINED:
        *stages = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT; *access = 0u; return;
    case VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL:
        *stages = VK_PIPELINE_STAGE_TRANSFER_BIT; *access = VK_ACCESS_TRANSFER_WRITE_BIT; return;
    case VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL:
        *stages = VK_PIPELINE_STAGE_TRANSFER_BIT; *access = VK_ACCESS_TRANSFER_READ_BIT; return;
    case VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL:
        *stages = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        *access = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        return;
    case VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL:
        *stages = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
        *access = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        return;
    case VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL:
        *stages = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT |
                VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
        *access = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_SHADER_READ_BIT;
        return;
    case VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL:
        *stages = VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
        *access = VK_ACCESS_SHADER_READ_BIT;
        return;
    case VK_IMAGE_LAYOUT_PRESENT_SRC_KHR:
        *stages = VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT; *access = 0u; return;
    default:  // GENERAL: storage images, mixed use
        *stages = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
        *access = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
        return;
    }
}

Image::Image(Allocator &allocator, const ImageDesc &desc, const char *name)
    : device_(&allocator.Owner()), allocator_(allocator.Handle()), desc_(desc), name_(name != nullptr ? name : "") {
    aspect_ = FormatAspect(desc.format);
    VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    info.imageType = desc.kind == ImageKind::Tex3D ? VK_IMAGE_TYPE_3D : VK_IMAGE_TYPE_2D;
    info.format = desc.format;
    info.extent = {desc.width, desc.height, desc.kind == ImageKind::Tex3D ? desc.depth : 1u};
    info.mipLevels = desc.mipLevels;
    info.arrayLayers = desc.kind == ImageKind::Cube ? 6u : desc.kind == ImageKind::Tex3D ? 1u : desc.layers;
    info.samples = desc.samples;
    info.tiling = VK_IMAGE_TILING_OPTIMAL;
    // Every image may be sampled, copied and read back, as GL textures.
    info.usage = desc.usage | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
            VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (desc.kind == ImageKind::Cube) info.flags |= VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;
    if (desc.srgbViewFormat != VK_FORMAT_UNDEFINED) info.flags |= VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
    VmaAllocationCreateInfo allocation{};
    allocation.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    if (desc.usage & (VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT)) {
        allocation.flags = VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT;
    }
    Check(vmaCreateImage(allocator_, &info, &allocation, &image_, &allocation_, nullptr), "Create image");
    CreateViews(info.arrayLayers, name);
}

Image::Image(Device &device, VkImage image, const ImageDesc &desc, VkImageLayout layout, const char *name)
    : device_(&device), image_(image), desc_(desc), layout_(layout) {
    aspect_ = FormatAspect(desc.format);
    // An image only copied to and from (a host's readback image) has no views.
    constexpr VkImageUsageFlags viewable = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT |
            VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT |
            VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT;
    if ((desc.usage & viewable) == 0u) return;
    CreateViews(desc.kind == ImageKind::Cube ? 6u : desc.kind == ImageKind::Tex3D ? 1u : desc.layers, name);
}

void Image::CreateViews(std::uint32_t layers, const char *name) {
    const ImageDesc &desc = desc_;
    VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    view.image = image_;
    view.viewType = desc.kind == ImageKind::Cube ? VK_IMAGE_VIEW_TYPE_CUBE
            : desc.kind == ImageKind::Tex3D ? VK_IMAGE_VIEW_TYPE_3D
            : desc.kind == ImageKind::Tex2DArray ? VK_IMAGE_VIEW_TYPE_2D_ARRAY
            : VK_IMAGE_VIEW_TYPE_2D;
    view.format = desc.format;
    view.components = desc.swizzle;
    // A sampled depth/stencil image samples its depth.
    view.subresourceRange = {aspect_ & VK_IMAGE_ASPECT_DEPTH_BIT ? VkImageAspectFlags(VK_IMAGE_ASPECT_DEPTH_BIT)
                                                                 : aspect_,
                             0u, desc.mipLevels, 0u, layers};
    Check(vkCreateImageView(device_->Handle(), &view, nullptr, &view_), "Create image view");
    if (desc.srgbViewFormat != VK_FORMAT_UNDEFINED) {
        view.format = desc.srgbViewFormat;
        Check(vkCreateImageView(device_->Handle(), &view, nullptr, &srgbView_), "Create sRGB image view");
    }
    if (name != nullptr && device_->setObjectName != nullptr) {
        VkDebugUtilsObjectNameInfoEXT label{VK_STRUCTURE_TYPE_DEBUG_UTILS_OBJECT_NAME_INFO_EXT};
        label.objectType = VK_OBJECT_TYPE_IMAGE;
        label.objectHandle = reinterpret_cast<std::uint64_t>(image_);
        label.pObjectName = name;
        device_->setObjectName(device_->Handle(), &label);
    }
}

Image::~Image() {
    if (device_ == nullptr) return;
    for (const auto &entry : subViews_) vkDestroyImageView(device_->Handle(), entry.second, nullptr);
    for (const auto &entry : levelViews_) vkDestroyImageView(device_->Handle(), entry.second, nullptr);
    if (srgbView_ != VK_NULL_HANDLE) vkDestroyImageView(device_->Handle(), srgbView_, nullptr);
    if (view_ != VK_NULL_HANDLE) vkDestroyImageView(device_->Handle(), view_, nullptr);
    if (image_ != VK_NULL_HANDLE && allocator_ != VK_NULL_HANDLE) vmaDestroyImage(allocator_, image_, allocation_);
}

VkDeviceSize Image::MemoryBytes() const {
    if (allocation_ == VK_NULL_HANDLE) return 0u;
    VmaAllocationInfo info{};
    vmaGetAllocationInfo(allocator_, allocation_, &info);
    return info.size;
}

std::uint32_t Image::Width(std::uint32_t level) const { return std::max(1u, desc_.width >> level); }
std::uint32_t Image::Height(std::uint32_t level) const { return std::max(1u, desc_.height >> level); }

VkImageView Image::SubView(std::uint32_t level, std::uint32_t layer) {
    std::lock_guard<std::mutex> lock(subViewMutex_);
    const std::uint32_t key = level << 16u | layer;
    const auto found = subViews_.find(key);
    if (found != subViews_.end()) return found->second;
    VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    view.image = image_;
    view.viewType = VK_IMAGE_VIEW_TYPE_2D;
    view.format = desc_.format;
    view.subresourceRange = {aspect_, level, 1u, layer, 1u};
    VkImageView made = VK_NULL_HANDLE;
    Check(vkCreateImageView(device_->Handle(), &view, nullptr, &made), "Create image subview");
    subViews_.emplace(key, made);
    return made;
}

VkImageView Image::LevelsView(std::uint32_t base) {
    if (base == 0u) return view_;
    std::lock_guard<std::mutex> lock(subViewMutex_);
    const auto found = levelViews_.find(base);
    if (found != levelViews_.end()) return found->second;
    VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    view.image = image_;
    view.viewType = desc_.kind == ImageKind::Cube ? VK_IMAGE_VIEW_TYPE_CUBE
            : desc_.kind == ImageKind::Tex3D ? VK_IMAGE_VIEW_TYPE_3D
            : desc_.kind == ImageKind::Tex2DArray ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D;
    view.format = desc_.format;
    view.components = desc_.swizzle;
    view.subresourceRange = {aspect_ & VK_IMAGE_ASPECT_DEPTH_BIT ? VkImageAspectFlags(VK_IMAGE_ASPECT_DEPTH_BIT)
                                                                 : aspect_,
                             std::min(base, desc_.mipLevels - 1u), VK_REMAINING_MIP_LEVELS, 0u,
                             VK_REMAINING_ARRAY_LAYERS};
    VkImageView made = VK_NULL_HANDLE;
    Check(vkCreateImageView(device_->Handle(), &view, nullptr, &made), "Create image level view");
    levelViews_.emplace(base, made);
    return made;
}

void Image::Transition(VkCommandBuffer commands, VkImageLayout layout) {
    if (layout_ == layout && layout != VK_IMAGE_LAYOUT_GENERAL) return;
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    VkPipelineStageFlags sourceStages = 0u, destinationStages = 0u;
    LayoutUse(layout_, &sourceStages, &barrier.srcAccessMask);
    LayoutUse(layout, &destinationStages, &barrier.dstAccessMask);
    // Reads need no waiting for each other; writes before reads do.
    barrier.srcAccessMask &= VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
            VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    barrier.oldLayout = layout_;
    barrier.newLayout = layout;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image_;
    barrier.subresourceRange = {aspect_, 0u, VK_REMAINING_MIP_LEVELS, 0u, VK_REMAINING_ARRAY_LAYERS};
    vkCmdPipelineBarrier(commands, sourceStages, destinationStages, 0u, 0u, nullptr, 0u, nullptr, 1u, &barrier);
    layout_ = layout;
}

bool SamplerDesc::operator==(const SamplerDesc &other) const {
    return magFilter == other.magFilter && minFilter == other.minFilter && mipmap == other.mipmap &&
           mipmaps == other.mipmaps && addressU == other.addressU && addressV == other.addressV &&
           addressW == other.addressW && lodBias == other.lodBias && minLod == other.minLod &&
           maxLod == other.maxLod && anisotropy == other.anisotropy && compare == other.compare &&
           compareOp == other.compareOp && border == other.border && seamlessCube == other.seamlessCube;
}

std::size_t SamplerDescHash::operator()(const SamplerDesc &desc) const {
    std::uint64_t hash = 0xcbf29ce484222325ull;
    const auto mix = [&](const void *data, std::size_t size) {
        const auto *bytes = static_cast<const unsigned char *>(data);
        for (std::size_t index = 0u; index < size; ++index) hash = (hash ^ bytes[index]) * 0x100000001b3ull;
    };
    const int enums[] = {desc.magFilter, desc.minFilter, desc.mipmap, desc.mipmaps, desc.addressU, desc.addressV,
                         desc.addressW, desc.compare, desc.compareOp, desc.seamlessCube};
    mix(enums, sizeof(enums));
    const float floats[] = {desc.lodBias, desc.minLod, desc.maxLod, desc.anisotropy,
                            desc.border[0], desc.border[1], desc.border[2], desc.border[3]};
    mix(floats, sizeof(floats));
    return static_cast<std::size_t>(hash);
}

SamplerCache::~SamplerCache() {
    for (const auto &entry : samplers_) vkDestroySampler(device_.Handle(), entry.second, nullptr);
}

VkSampler SamplerCache::Get(const SamplerDesc &desc) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto found = samplers_.find(desc);
    if (found != samplers_.end()) return found->second;
    const auto &capabilities = device_.Capabilities();
    VkSamplerCreateInfo info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    info.magFilter = desc.magFilter;
    info.minFilter = desc.minFilter;
    info.mipmapMode = desc.mipmap;
    info.addressModeU = desc.addressU;
    info.addressModeV = desc.addressV;
    info.addressModeW = desc.addressW;
    const float biasLimit = device_.Properties().limits.maxSamplerLodBias;
    info.mipLodBias = std::clamp(desc.lodBias, -biasLimit, biasLimit);
    info.minLod = desc.mipmaps ? std::max(desc.minLod, 0.0f) : 0.0f;
    // GL's GL_NEAREST/GL_LINEAR minification reads level 0 only.
    info.maxLod = desc.mipmaps ? std::max(desc.maxLod, info.minLod) : 0.25f;
    if (!desc.mipmaps) info.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    info.anisotropyEnable = desc.anisotropy > 1.0f && capabilities.samplerAnisotropy;
    info.maxAnisotropy = std::min(desc.anisotropy, capabilities.maxAnisotropy);
    info.compareEnable = desc.compare;
    info.compareOp = desc.compareOp;
    VkSamplerCustomBorderColorCreateInfoEXT border{VK_STRUCTURE_TYPE_SAMPLER_CUSTOM_BORDER_COLOR_CREATE_INFO_EXT};
    const auto &color = desc.border;
    if (color == std::array<float, 4>{0.0f, 0.0f, 0.0f, 0.0f}) {
        info.borderColor = VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
    } else if (color == std::array<float, 4>{0.0f, 0.0f, 0.0f, 1.0f}) {
        info.borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK;
    } else if (color == std::array<float, 4>{1.0f, 1.0f, 1.0f, 1.0f}) {
        info.borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE;
    } else if (capabilities.customBorderColors) {
        info.borderColor = VK_BORDER_COLOR_FLOAT_CUSTOM_EXT;
        std::memcpy(border.customBorderColor.float32, color.data(), sizeof(float) * 4u);
        border.format = VK_FORMAT_UNDEFINED;
        info.pNext = &border;
    } else {
        info.borderColor = VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
    }
    if (!desc.seamlessCube && capabilities.nonSeamlessCubeMaps) {
        info.flags |= VK_SAMPLER_CREATE_NON_SEAMLESS_CUBE_MAP_BIT_EXT;
    }
    VkSampler sampler = VK_NULL_HANDLE;
    Check(vkCreateSampler(device_.Handle(), &info, nullptr, &sampler), "Create sampler");
    samplers_.emplace(desc, sampler);
    return sampler;
}

TextureTable::TextureTable(Device &device, std::uint32_t capacity)
    : device_(device), capacity_(std::min(capacity, device.Capabilities().maxTextureTableSize)) {
    VkDescriptorSetLayoutBinding binding{};
    binding.binding = 0u;
    binding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    binding.descriptorCount = capacity_;
    binding.stageFlags = VK_SHADER_STAGE_ALL;
    const VkDescriptorBindingFlags flags = VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT |
            VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT;
    VkDescriptorSetLayoutBindingFlagsCreateInfo bindingFlags{
            VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO};
    bindingFlags.bindingCount = 1u;
    bindingFlags.pBindingFlags = &flags;
    VkDescriptorSetLayoutCreateInfo layout{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    layout.pNext = &bindingFlags;
    layout.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_UPDATE_AFTER_BIND_POOL_BIT;
    layout.bindingCount = 1u;
    layout.pBindings = &binding;
    Check(vkCreateDescriptorSetLayout(device_.Handle(), &layout, nullptr, &layout_), "Create texture table layout");
    VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, capacity_};
    VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pool.flags = VK_DESCRIPTOR_POOL_CREATE_UPDATE_AFTER_BIND_BIT;
    pool.maxSets = 1u;
    pool.poolSizeCount = 1u;
    pool.pPoolSizes = &size;
    Check(vkCreateDescriptorPool(device_.Handle(), &pool, nullptr, &pool_), "Create texture table pool");
    VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    allocate.descriptorPool = pool_;
    allocate.descriptorSetCount = 1u;
    allocate.pSetLayouts = &layout_;
    Check(vkAllocateDescriptorSets(device_.Handle(), &allocate, &set_), "Allocate texture table");
}

TextureTable::~TextureTable() {
    vkDestroyDescriptorPool(device_.Handle(), pool_, nullptr);
    vkDestroyDescriptorSetLayout(device_.Handle(), layout_, nullptr);
}

std::uint32_t TextureTable::Index(VkImageView view, VkSampler sampler) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto key = std::make_pair(view, sampler);
    const auto found = indices_.find(key);
    if (found != indices_.end()) return found->second;
    std::uint32_t index = 0u;
    if (!free_.empty()) {
        index = free_.back();
        free_.pop_back();
    } else {
        if (next_ >= capacity_) throw std::runtime_error("The bindless texture table is full");
        index = next_++;
    }
    VkDescriptorImageInfo image{sampler, view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    write.dstSet = set_;
    write.dstBinding = 0u;
    write.dstArrayElement = index;
    write.descriptorCount = 1u;
    write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    write.pImageInfo = &image;
    vkUpdateDescriptorSets(device_.Handle(), 1u, &write, 0u, nullptr);
    indices_.emplace(key, index);
    byView_[view].push_back(index);
    return index;
}

void TextureTable::ReleaseView(VkImageView view) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto found = byView_.find(view);
    if (found == byView_.end()) return;
    for (const std::uint32_t index : found->second) free_.push_back(index);
    for (auto entry = indices_.begin(); entry != indices_.end();) {
        entry = entry->first.first == view ? indices_.erase(entry) : std::next(entry);
    }
    byView_.erase(found);
}

}  // namespace foreverviewer::vk
