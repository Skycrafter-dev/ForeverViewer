// fvr_gpu_count, fvr_gpu_get_info, fvr_share_test_*: the GPUs, and one
// exported frame of one colour for a host to check its import with.
#include <foreverviewer/render.h>

#include <cstring>
#include <memory>
#include <vector>

#include "app/render_api/render_api_internal.h"
#include "app/vk/device.h"
#include "app/vk/interop.h"
#include "app/vk/resources.h"

#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace fvk = foreverviewer::vk;
using namespace foreverviewer::render_api;

struct fvr_share_test_t {
    std::unique_ptr<fvk::Device> device;
    std::unique_ptr<fvk::SharedImage> image;
    std::unique_ptr<fvk::SharedSemaphore> ready;
    std::unique_ptr<fvk::SharedSemaphore> released;
    VkCommandPool pool = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;

    ~fvr_share_test_t() {
        if (device) {
            vkDeviceWaitIdle(device->Handle());
            if (fence != VK_NULL_HANDLE) vkDestroyFence(device->Handle(), fence, nullptr);
            if (pool != VK_NULL_HANDLE) vkDestroyCommandPool(device->Handle(), pool, nullptr);
        }
        released.reset();
        ready.reset();
        image.reset();
        device.reset();
    }
};

namespace {

// An instance only to list the physical devices (in the order a context's
// device enumerates them).
struct ListingInstance {
    VkInstance instance = VK_NULL_HANDLE;
    std::vector<VkPhysicalDevice> devices;

    ListingInstance() {
        VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
        app.pApplicationName = "ForeverViewer";
        app.apiVersion = VK_API_VERSION_1_2;
        VkInstanceCreateInfo info{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
        info.pApplicationInfo = &app;
        if (vkCreateInstance(&info, nullptr, &instance) != VK_SUCCESS) {
            instance = VK_NULL_HANDLE;
            return;
        }
        std::uint32_t count = 0u;
        vkEnumeratePhysicalDevices(instance, &count, nullptr);
        devices.resize(count);
        vkEnumeratePhysicalDevices(instance, &count, devices.data());
        devices.resize(count);
    }
    ~ListingInstance() {
        if (instance != VK_NULL_HANDLE) vkDestroyInstance(instance, nullptr);
    }
};

}  // namespace

FVR_API uint32_t fvr_gpu_count(void) {
    try {
        return static_cast<uint32_t>(ListingInstance().devices.size());
    } catch (...) {
        return 0u;
    }
}

FVR_API fvr_result fvr_gpu_get_info(uint32_t physical_device, fvr_gpu_info *info) {
    return Guard([&]() -> fvr_result {
        if (info == nullptr) return Fail(FVR_ERROR_INVALID_ARGUMENT, "gpu_get_info: null argument");
        const ListingInstance listing;
        if (physical_device == 0u || physical_device > listing.devices.size()) {
            return Fail(FVR_ERROR_INVALID_ARGUMENT, "gpu_get_info: no such GPU");
        }
        VkPhysicalDeviceIDProperties id{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES};
        VkPhysicalDeviceProperties2 properties{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
        properties.pNext = &id;
        vkGetPhysicalDeviceProperties2(listing.devices[physical_device - 1u], &properties);
        fvr_gpu_info value{};
        value.size = sizeof value;
        std::strncpy(value.name, properties.properties.deviceName, sizeof value.name - 1u);
        std::memcpy(value.device_uuid, id.deviceUUID, sizeof value.device_uuid);
        std::memcpy(value.driver_uuid, id.driverUUID, sizeof value.driver_uuid);
        std::memcpy(value.device_luid, id.deviceLUID, sizeof value.device_luid);
        value.device_luid_valid = id.deviceLUIDValid;
        value.device_node_mask = id.deviceNodeMask;
        value.vendor_id = properties.properties.vendorID;
        value.device_id = properties.properties.deviceID;
        value.driver_version = properties.properties.driverVersion;
        value.software = properties.properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU ? 1u : 0u;
        if (!WriteInfo(value, info)) return Fail(FVR_ERROR_INVALID_ARGUMENT, "gpu_get_info: unsized output");
        return Ok();
    });
}

FVR_API fvr_result fvr_share_test_create(const fvr_share_test_desc *desc, fvr_share_test *out,
                                         fvr_shared_slot_handles *handles) {
    return Guard([&]() -> fvr_result {
        if (desc == nullptr || out == nullptr || handles == nullptr || desc->physical_device == 0u ||
            desc->width == 0u || desc->height == 0u) {
            return Fail(FVR_ERROR_INVALID_ARGUMENT, "share_test_create: invalid description");
        }
        *out = nullptr;
        auto test = std::make_unique<fvr_share_test_t>();
        fvk::DeviceOptions options;
        options.physicalDeviceIndex = desc->physical_device - 1u;
        test->device = std::make_unique<fvk::Device>(options);
        fvk::Device &device = *test->device;
        constexpr VkFormat format = VK_FORMAT_R8G8B8A8_UNORM;
        fvk::ExternalHandle type = fvk::NativeExportHandle;
        if (desc->handle_type == FVR_HANDLE_OPAQUE_FD) type = fvk::ExternalHandle::OpaqueFd;
        else if (desc->handle_type == FVR_HANDLE_OPAQUE_WIN32) type = fvk::ExternalHandle::OpaqueWin32;
        else if (desc->handle_type == FVR_HANDLE_OPAQUE_WIN32_KMT) type = fvk::ExternalHandle::OpaqueWin32Kmt;
        else if (desc->handle_type != 0u) return Fail(FVR_ERROR_INVALID_ARGUMENT, "share_test_create: unknown handle type");
        if (!fvk::SupportsSharedImage(device, format, type, false) || !fvk::SupportsSharedSemaphore(device, type)) {
            return Fail(FVR_ERROR_UNSUPPORTED, "share_test_create: the GPU cannot export these images or semaphores");
        }
        test->image = std::make_unique<fvk::SharedImage>(device, desc->width, desc->height, format, type);
        test->ready = std::make_unique<fvk::SharedSemaphore>(device, type);
        test->released = std::make_unique<fvk::SharedSemaphore>(device, type);

        VkCommandPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        poolInfo.queueFamilyIndex = device.QueueFamily();
        if (vkCreateCommandPool(device.Handle(), &poolInfo, nullptr, &test->pool) != VK_SUCCESS) {
            return Fail(FVR_ERROR_DEVICE, "share_test_create: no command pool");
        }
        VkCommandBufferAllocateInfo allocate{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        allocate.commandPool = test->pool;
        allocate.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        allocate.commandBufferCount = 1u;
        VkCommandBuffer commands = VK_NULL_HANDLE;
        if (vkAllocateCommandBuffers(device.Handle(), &allocate, &commands) != VK_SUCCESS) {
            return Fail(FVR_ERROR_DEVICE, "share_test_create: no command buffer");
        }
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        vkBeginCommandBuffer(commands, &begin);
        // As a frame: taken from the host (contents discarded), drawn as a
        // colour attachment, handed back in shader-read layout.
        test->image->Acquire(commands, VK_IMAGE_LAYOUT_UNDEFINED);
        VkRenderingAttachmentInfoKHR color{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO_KHR};
        color.imageView = test->image->Get().View();
        color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        color.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        for (int c = 0; c < 4; ++c) color.clearValue.color.float32[c] = desc->rgba[c] / 255.0f;
        VkRenderingInfoKHR rendering{VK_STRUCTURE_TYPE_RENDERING_INFO_KHR};
        rendering.renderArea = {{0, 0}, {desc->width, desc->height}};
        rendering.layerCount = 1u;
        rendering.colorAttachmentCount = 1u;
        rendering.pColorAttachments = &color;
        device.cmdBeginRendering(commands, &rendering);
        device.cmdEndRendering(commands);
        test->image->Release(commands, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        vkEndCommandBuffer(commands);

        VkFenceCreateInfo fenceInfo{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        if (vkCreateFence(device.Handle(), &fenceInfo, nullptr, &test->fence) != VK_SUCCESS) {
            return Fail(FVR_ERROR_DEVICE, "share_test_create: no fence");
        }
        const VkSemaphore ready = test->ready->Handle();
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        submit.commandBufferCount = 1u;
        submit.pCommandBuffers = &commands;
        submit.signalSemaphoreCount = 1u;
        submit.pSignalSemaphores = &ready;
        if (vkQueueSubmit(device.Queue(), 1u, &submit, test->fence) != VK_SUCCESS ||
            vkWaitForFences(device.Handle(), 1u, &test->fence, VK_TRUE, 5'000'000'000ull) != VK_SUCCESS) {
            return Fail(FVR_ERROR_DEVICE, "share_test_create: the frame was not drawn");
        }

        fvr_shared_slot_handles value{};
        value.size = sizeof value;
        value.memory_fd = value.ready_fd = value.released_fd = -1;
        value.memory_size = test->image->Size();
        value.dedicated = 1u;
        value.tiling_optimal = 1u;
#ifdef _WIN32
        value.memory_win32 = test->image->ExportWin32();
        value.ready_win32 = test->ready->ExportWin32();
        value.released_win32 = test->released->ExportWin32();
#else
        value.memory_fd = test->image->ExportFd();
        value.ready_fd = test->ready->ExportFd();
        value.released_fd = test->released->ExportFd();
#endif
        if (!WriteInfo(value, handles)) {
#ifdef _WIN32
            if (type == fvk::ExternalHandle::OpaqueWin32)
                for (void *handle : {value.memory_win32, value.ready_win32, value.released_win32}) CloseHandle(handle);
#else
            for (const int fd : {value.memory_fd, value.ready_fd, value.released_fd}) close(fd);
#endif
            return Fail(FVR_ERROR_INVALID_ARGUMENT, "share_test_create: unsized output");
        }
        *out = test.release();
        return Ok();
    });
}

FVR_API void fvr_share_test_destroy(fvr_share_test test) {
    try {
        delete test;
    } catch (...) {
    }
}
