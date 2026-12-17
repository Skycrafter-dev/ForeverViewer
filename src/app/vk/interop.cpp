#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#define VK_USE_PLATFORM_WIN32_KHR
#include <vulkan/vulkan.h>
#endif

#include "app/vk/interop.h"

#include <stdexcept>

namespace foreverviewer::vk {

namespace {

VkExternalMemoryHandleTypeFlagBits MemoryHandleType(ExternalHandle type) {
    switch (type) {
    case ExternalHandle::OpaqueFd: return VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT;
    case ExternalHandle::OpaqueWin32: return VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT;
    case ExternalHandle::D3D11Texture: return VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT;
    case ExternalHandle::D3D12Resource: return VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D12_RESOURCE_BIT;
    case ExternalHandle::OpaqueWin32Kmt: return VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_KMT_BIT;
    case ExternalHandle::D3D12Fence: break;
    }
    throw std::invalid_argument("Not a memory handle type");
}

VkExternalSemaphoreHandleTypeFlagBits SemaphoreHandleType(ExternalHandle type) {
    switch (type) {
    case ExternalHandle::OpaqueFd: return VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_FD_BIT;
    case ExternalHandle::OpaqueWin32: return VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_WIN32_BIT;
    case ExternalHandle::D3D12Fence: return VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_D3D12_FENCE_BIT;
    case ExternalHandle::OpaqueWin32Kmt: return VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_WIN32_KMT_BIT;
    default: break;
    }
    throw std::invalid_argument("Not a semaphore handle type");
}

constexpr VkImageUsageFlags SharedUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
        VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;

template <typename Function>
Function DeviceFunction(Device &device, const char *name) {
    const auto function = reinterpret_cast<Function>(vkGetDeviceProcAddr(device.Handle(), name));
    if (function == nullptr) throw std::runtime_error(std::string(name) + " is unavailable");
    return function;
}

VkImageCreateInfo SharedImageInfo(std::uint32_t width, std::uint32_t height, VkFormat format) {
    VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    info.imageType = VK_IMAGE_TYPE_2D;
    info.format = format;
    info.extent = {width, height, 1u};
    info.mipLevels = 1u;
    info.arrayLayers = 1u;
    info.samples = VK_SAMPLE_COUNT_1_BIT;
    info.tiling = VK_IMAGE_TILING_OPTIMAL;
    info.usage = SharedUsage;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    return info;
}

}  // namespace

bool SupportsSharedImage(Device &device, VkFormat format, ExternalHandle type, bool import) {
    VkPhysicalDeviceExternalImageFormatInfo external{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_IMAGE_FORMAT_INFO};
    try {
        external.handleType = MemoryHandleType(type);
    } catch (const std::exception &) {
        return false;
    }
    VkPhysicalDeviceImageFormatInfo2 info{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2};
    info.pNext = &external;
    info.format = format;
    info.type = VK_IMAGE_TYPE_2D;
    info.tiling = VK_IMAGE_TILING_OPTIMAL;
    info.usage = SharedUsage;
    VkExternalImageFormatProperties externalProperties{VK_STRUCTURE_TYPE_EXTERNAL_IMAGE_FORMAT_PROPERTIES};
    VkImageFormatProperties2 properties{VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2};
    properties.pNext = &externalProperties;
    if (vkGetPhysicalDeviceImageFormatProperties2(device.Physical(), &info, &properties) != VK_SUCCESS) return false;
    const VkExternalMemoryFeatureFlags features =
            externalProperties.externalMemoryProperties.externalMemoryFeatures;
    return (features & (import ? VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT
                               : VK_EXTERNAL_MEMORY_FEATURE_EXPORTABLE_BIT)) != 0u;
}

bool SupportsSharedSemaphore(Device &device, ExternalHandle type) {
    VkPhysicalDeviceExternalSemaphoreInfo info{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_SEMAPHORE_INFO};
    VkSemaphoreTypeCreateInfo timeline{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};
    try {
        info.handleType = SemaphoreHandleType(type);
    } catch (const std::exception &) {
        return false;
    }
    if (type == ExternalHandle::D3D12Fence) {
        timeline.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
        info.pNext = &timeline;
    }
    VkExternalSemaphoreProperties properties{VK_STRUCTURE_TYPE_EXTERNAL_SEMAPHORE_PROPERTIES};
    vkGetPhysicalDeviceExternalSemaphoreProperties(device.Physical(), &info, &properties);
    return (properties.externalSemaphoreFeatures & (VK_EXTERNAL_SEMAPHORE_FEATURE_EXPORTABLE_BIT |
                                                    VK_EXTERNAL_SEMAPHORE_FEATURE_IMPORTABLE_BIT)) != 0u;
}

SharedImage::SharedImage(Device &device, std::uint32_t width, std::uint32_t height, VkFormat format,
                         ExternalHandle type)
    : device_(device), type_(type) {
    VkExternalMemoryImageCreateInfo external{VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO};
    external.handleTypes = MemoryHandleType(type);
    VkImageCreateInfo info = SharedImageInfo(width, height, format);
    info.pNext = &external;
    Check(vkCreateImage(device.Handle(), &info, nullptr, &handle_), "Create shared image");
    VkMemoryRequirements requirements{};
    vkGetImageMemoryRequirements(device.Handle(), handle_, &requirements);
    size_ = requirements.size;
    VkMemoryDedicatedAllocateInfo dedicated{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
    dedicated.image = handle_;
    VkExportMemoryAllocateInfo exported{VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO};
    exported.pNext = &dedicated;
    exported.handleTypes = external.handleTypes;
#ifdef _WIN32
    VkExportMemoryWin32HandleInfoKHR access{VK_STRUCTURE_TYPE_EXPORT_MEMORY_WIN32_HANDLE_INFO_KHR};
    access.dwAccess = GENERIC_ALL;
    if (type == ExternalHandle::OpaqueWin32) {
        access.pNext = exported.pNext;
        exported.pNext = &access;
    }
#endif
    VkMemoryAllocateInfo allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    allocate.pNext = &exported;
    allocate.allocationSize = requirements.size;
    allocate.memoryTypeIndex = device.MemoryType(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    Check(vkAllocateMemory(device.Handle(), &allocate, nullptr, &memory_), "Allocate shared image memory");
    Check(vkBindImageMemory(device.Handle(), handle_, memory_, 0u), "Bind shared image memory");
    ImageDesc desc;
    desc.format = format;
    desc.width = width;
    desc.height = height;
    desc.usage = SharedUsage;
    image_ = std::make_unique<Image>(device, handle_, desc, VK_IMAGE_LAYOUT_UNDEFINED, "shared frame");
}

SharedImage::SharedImage(Device &device, std::uint32_t width, std::uint32_t height, VkFormat format,
                         ExternalHandle type, void *handle, int fd, VkDeviceSize size)
    : device_(device), type_(type) {
    VkExternalMemoryImageCreateInfo external{VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO};
    external.handleTypes = MemoryHandleType(type);
    VkImageCreateInfo info = SharedImageInfo(width, height, format);
    info.pNext = &external;
    Check(vkCreateImage(device.Handle(), &info, nullptr, &handle_), "Create shared image");
    VkMemoryRequirements requirements{};
    vkGetImageMemoryRequirements(device.Handle(), handle_, &requirements);
    size_ = size != 0u ? size : requirements.size;
    std::uint32_t memoryBits = requirements.memoryTypeBits;
    VkMemoryDedicatedAllocateInfo dedicated{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
    dedicated.image = handle_;
    VkMemoryAllocateInfo allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
#ifdef _WIN32
    (void)fd;
    VkImportMemoryWin32HandleInfoKHR import{VK_STRUCTURE_TYPE_IMPORT_MEMORY_WIN32_HANDLE_INFO_KHR};
    import.handleType = MemoryHandleType(type);
    import.handle = static_cast<HANDLE>(handle);
    import.pNext = &dedicated;
    const auto properties = DeviceFunction<PFN_vkGetMemoryWin32HandlePropertiesKHR>(
            device, "vkGetMemoryWin32HandlePropertiesKHR");
    VkMemoryWin32HandlePropertiesKHR handleProperties{VK_STRUCTURE_TYPE_MEMORY_WIN32_HANDLE_PROPERTIES_KHR};
    if (type != ExternalHandle::OpaqueWin32 &&
        properties(device.Handle(), import.handleType, import.handle, &handleProperties) == VK_SUCCESS) {
        memoryBits &= handleProperties.memoryTypeBits;
    }
    allocate.pNext = &import;
#else
    (void)handle;
    if (type != ExternalHandle::OpaqueFd) throw std::invalid_argument("Only fds import on this platform");
    VkImportMemoryFdInfoKHR import{VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR};
    import.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT;
    import.fd = fd;
    import.pNext = &dedicated;
    allocate.pNext = &import;
#endif
    allocate.allocationSize = size_;
    allocate.memoryTypeIndex = device.MemoryType(memoryBits, 0u, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    Check(vkAllocateMemory(device.Handle(), &allocate, nullptr, &memory_), "Import shared image memory");
    Check(vkBindImageMemory(device.Handle(), handle_, memory_, 0u), "Bind shared image memory");
    ImageDesc desc;
    desc.format = format;
    desc.width = width;
    desc.height = height;
    desc.usage = SharedUsage;
    image_ = std::make_unique<Image>(device, handle_, desc, VK_IMAGE_LAYOUT_UNDEFINED, "imported frame");
}

SharedImage::~SharedImage() {
    image_.reset();
    if (handle_ != VK_NULL_HANDLE) vkDestroyImage(device_.Handle(), handle_, nullptr);
    if (memory_ != VK_NULL_HANDLE) vkFreeMemory(device_.Handle(), memory_, nullptr);
}

int SharedImage::ExportFd() const {
#ifdef _WIN32
    throw std::runtime_error("No fds on Windows");
#else
    const auto get = DeviceFunction<PFN_vkGetMemoryFdKHR>(device_, "vkGetMemoryFdKHR");
    VkMemoryGetFdInfoKHR info{VK_STRUCTURE_TYPE_MEMORY_GET_FD_INFO_KHR};
    info.memory = memory_;
    info.handleType = MemoryHandleType(type_);
    int fd = -1;
    Check(get(device_.Handle(), &info, &fd), "Export shared image memory");
    return fd;
#endif
}

void *SharedImage::ExportWin32() const {
#ifdef _WIN32
    const auto get = DeviceFunction<PFN_vkGetMemoryWin32HandleKHR>(device_, "vkGetMemoryWin32HandleKHR");
    VkMemoryGetWin32HandleInfoKHR info{VK_STRUCTURE_TYPE_MEMORY_GET_WIN32_HANDLE_INFO_KHR};
    info.memory = memory_;
    info.handleType = MemoryHandleType(type_);
    HANDLE handle = nullptr;
    Check(get(device_.Handle(), &info, &handle), "Export shared image memory");
    return handle;
#else
    throw std::runtime_error("No NT handles off Windows");
#endif
}

void SharedImage::Acquire(VkCommandBuffer commands, VkImageLayout hostLayout) {
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.image = handle_;
    barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u};
    barrier.oldLayout = hostLayout;
    barrier.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    // Discarded contents need no ownership transfer.
    if (external_ && hostLayout != VK_IMAGE_LAYOUT_UNDEFINED) {
        barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_EXTERNAL;
        barrier.dstQueueFamilyIndex = device_.QueueFamily();
    }
    barrier.srcAccessMask = 0u;
    barrier.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    // The host's release semaphore is waited at this stage (SharedFrames).
    vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                         VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0u, 0u, nullptr, 0u, nullptr, 1u, &barrier);
    image_->AssumeLayout(VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    external_ = false;
}

void SharedImage::Release(VkCommandBuffer commands, VkImageLayout hostLayout) {
    VkPipelineStageFlags stages = 0u;
    VkAccessFlags access = 0u;
    LayoutUse(image_->Layout(), &stages, &access);
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.image = handle_;
    barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u};
    barrier.oldLayout = image_->Layout();
    barrier.newLayout = hostLayout;
    barrier.srcQueueFamilyIndex = device_.QueueFamily();
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_EXTERNAL;
    barrier.srcAccessMask = access;
    barrier.dstAccessMask = 0u;
    vkCmdPipelineBarrier(commands, stages != 0u ? stages : VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                         VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0u, 0u, nullptr, 0u, nullptr, 1u, &barrier);
    image_->AssumeLayout(hostLayout);
    external_ = true;
}

SharedSemaphore::SharedSemaphore(Device &device, ExternalHandle type, bool timeline)
    : device_(device), type_(type), timeline_(timeline) {
    VkExportSemaphoreCreateInfo exported{VK_STRUCTURE_TYPE_EXPORT_SEMAPHORE_CREATE_INFO};
    exported.handleTypes = SemaphoreHandleType(type);
    VkSemaphoreTypeCreateInfo kind{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};
    kind.semaphoreType = timeline ? VK_SEMAPHORE_TYPE_TIMELINE : VK_SEMAPHORE_TYPE_BINARY;
    exported.pNext = &kind;
    VkSemaphoreCreateInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    info.pNext = &exported;
    Check(vkCreateSemaphore(device.Handle(), &info, nullptr, &semaphore_), "Create shared semaphore");
}

SharedSemaphore::SharedSemaphore(Device &device, ExternalHandle type, void *handle, int fd)
    : device_(device), type_(type), timeline_(type == ExternalHandle::D3D12Fence) {
    VkSemaphoreTypeCreateInfo kind{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};
    kind.semaphoreType = timeline_ ? VK_SEMAPHORE_TYPE_TIMELINE : VK_SEMAPHORE_TYPE_BINARY;
    VkSemaphoreCreateInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    info.pNext = &kind;
    Check(vkCreateSemaphore(device.Handle(), &info, nullptr, &semaphore_), "Create shared semaphore");
#ifdef _WIN32
    (void)fd;
    const auto import = DeviceFunction<PFN_vkImportSemaphoreWin32HandleKHR>(device, "vkImportSemaphoreWin32HandleKHR");
    VkImportSemaphoreWin32HandleInfoKHR importInfo{VK_STRUCTURE_TYPE_IMPORT_SEMAPHORE_WIN32_HANDLE_INFO_KHR};
    importInfo.semaphore = semaphore_;
    importInfo.handleType = SemaphoreHandleType(type);
    importInfo.handle = static_cast<HANDLE>(handle);
    Check(import(device.Handle(), &importInfo), "Import shared semaphore");
#else
    (void)handle;
    const auto import = DeviceFunction<PFN_vkImportSemaphoreFdKHR>(device, "vkImportSemaphoreFdKHR");
    VkImportSemaphoreFdInfoKHR importInfo{VK_STRUCTURE_TYPE_IMPORT_SEMAPHORE_FD_INFO_KHR};
    importInfo.semaphore = semaphore_;
    importInfo.handleType = SemaphoreHandleType(type);
    importInfo.fd = fd;
    Check(import(device.Handle(), &importInfo), "Import shared semaphore");
#endif
}

SharedSemaphore::~SharedSemaphore() {
    if (semaphore_ != VK_NULL_HANDLE) vkDestroySemaphore(device_.Handle(), semaphore_, nullptr);
}

int SharedSemaphore::ExportFd() const {
#ifdef _WIN32
    throw std::runtime_error("No fds on Windows");
#else
    const auto get = DeviceFunction<PFN_vkGetSemaphoreFdKHR>(device_, "vkGetSemaphoreFdKHR");
    VkSemaphoreGetFdInfoKHR info{VK_STRUCTURE_TYPE_SEMAPHORE_GET_FD_INFO_KHR};
    info.semaphore = semaphore_;
    info.handleType = SemaphoreHandleType(type_);
    int fd = -1;
    Check(get(device_.Handle(), &info, &fd), "Export shared semaphore");
    return fd;
#endif
}

void *SharedSemaphore::ExportWin32() const {
#ifdef _WIN32
    const auto get = DeviceFunction<PFN_vkGetSemaphoreWin32HandleKHR>(device_, "vkGetSemaphoreWin32HandleKHR");
    VkSemaphoreGetWin32HandleInfoKHR info{VK_STRUCTURE_TYPE_SEMAPHORE_GET_WIN32_HANDLE_INFO_KHR};
    info.semaphore = semaphore_;
    info.handleType = SemaphoreHandleType(type_);
    HANDLE handle = nullptr;
    Check(get(device_.Handle(), &info, &handle), "Export shared semaphore");
    return handle;
#else
    throw std::runtime_error("No NT handles off Windows");
#endif
}

SharedFrames::SharedFrames(Gpu &gpu, std::uint32_t count, std::uint32_t width, std::uint32_t height,
                           VkFormat format, ExternalHandle type, VkImageLayout hostLayout)
    : gpu_(gpu), hostLayout_(hostLayout) {
    Device &device = gpu.GetDevice();
    slots_.resize(count);
    for (Slot &slot : slots_) {
        slot.image = std::make_unique<SharedImage>(device, width, height, format, type);
        slot.ready = std::make_unique<SharedSemaphore>(device, type);
        slot.released = std::make_unique<SharedSemaphore>(device, type);
    }
}

Image &SharedFrames::Begin() {
    current_ = next_;
    next_ = (next_ + 1u) % Count();
    Slot &slot = slots_[current_];
    if (slot.drawn && !slot.releasePending) {
        throw std::logic_error("A shared frame is drawn again before the host released it");
    }
    if (slot.releasePending) {
        gpu_.Vulkan().WaitOnNextSubmit(slot.released->Handle(), VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
        slot.releasePending = false;
    }
    slot.image->Acquire(gpu_.Outside(), slot.drawn ? hostLayout_ : VK_IMAGE_LAYOUT_UNDEFINED);
    return slot.image->Get();
}

std::uint32_t SharedFrames::End() {
    Slot &slot = slots_[current_];
    slot.image->Release(gpu_.Outside(), hostLayout_);
    gpu_.Vulkan().SignalAtFrameEnd(slot.ready->Handle());
    slot.drawn = true;
    return current_;
}

void SharedFrames::Released(std::uint32_t slot) {
    slots_[slot].releasePending = true;
}

TimelineFrames::TimelineFrames(Gpu &gpu, std::unique_ptr<SharedSemaphore> timeline, VkImageLayout hostLayout)
    : gpu_(gpu), timeline_(std::move(timeline)), hostLayout_(hostLayout) {
    if (!timeline_->Timeline()) throw std::invalid_argument("TimelineFrames needs a timeline semaphore");
}

std::uint32_t TimelineFrames::Add(std::unique_ptr<SharedImage> image) {
    slots_.push_back(std::move(image));
    used_.push_back(false);
    return static_cast<std::uint32_t>(slots_.size() - 1u);
}

Image &TimelineFrames::Begin(std::uint32_t slot, std::uint64_t waitValue) {
    current_ = slot;
    if (waitValue != 0u) {
        gpu_.Vulkan().WaitOnNextSubmit(timeline_->Handle(), VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, waitValue);
    }
    slots_[slot]->Acquire(gpu_.Outside(), used_[slot] ? hostLayout_ : VK_IMAGE_LAYOUT_UNDEFINED);
    return slots_[slot]->Get();
}

void TimelineFrames::End(std::uint64_t signalValue) {
    slots_[current_]->Release(gpu_.Outside(), hostLayout_);
    used_[current_] = true;
    gpu_.Vulkan().SignalAtFrameEnd(timeline_->Handle(), signalValue);
}

}  // namespace foreverviewer::vk
