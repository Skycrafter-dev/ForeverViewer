// The C API's targets: offscreen readback, a host's VkImage, a host's
// device, the shared ring and game files from a provider only.

#include "module_test.h"

#include <vulkan/vulkan.h>

#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>
#include <fstream>
#include <iterator>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace fvt {
namespace {

constexpr std::uint32_t Width = 320u, Height = 180u;

// The showroom's frame through an owned target.
int ShowroomFrame(const fvr::Context &context, const fvr::Scene &scene, int frame, Image *image) {
    fvr::Target target = fvr::Target::Create(context, Width, Height);
    if (!FVT_CHECK(target)) return Fail;
    const fvr_vehicle car = ShowroomCarPose();
    const fvr_view view = ShowroomView(frame, &car);
    if (!FVT_CHECK(fvr_render(scene.Get(), target.Get(), &view, nullptr) == FVR_OK)) return Fail;
    return ReadFrame(target.Get(), Width, Height, image) ? Pass : Fail;
}

// Calls that must fail cleanly, with a message, and leave no handle.
int ApiErrors(const Options &options) {
    bool ok = FVT_CHECK(fvr_version() == FVR_VERSION);
    auto refused = [&](fvr_result result, fvr_result expected, const char *what) {
        const bool good = result == expected && fvr_last_error()[0] != '\0';
        if (!good) std::printf("check failed: %s: %d (want %d): \"%s\"\n", what, result, expected, fvr_last_error());
        ok = ok && good;
    };
    fvr_context context = nullptr;
    refused(fvr_context_create(nullptr, &context), FVR_ERROR_INVALID_ARGUMENT, "create(NULL)");
    fvr_context_desc desc = FVR_INIT(fvr_context_desc);
    refused(fvr_context_create(&desc, &context), FVR_ERROR_INVALID_ARGUMENT, "create without packs");
    desc.size = 0u;
    desc.packs_directory = "/nonexistent";
    refused(fvr_context_create(&desc, &context), FVR_ERROR_INVALID_ARGUMENT, "create unsized");
    desc = FVR_INIT(fvr_context_desc);
    desc.packs_directory = "/nonexistent/Packs";
    refused(fvr_context_create(&desc, &context), FVR_ERROR_INSTALLATION, "create on a missing install");
    ok = ok && FVT_CHECK(context == nullptr);
    fvr_view view = FVR_INIT(fvr_view);
    refused(fvr_render(nullptr, nullptr, &view, nullptr), FVR_ERROR_INVALID_ARGUMENT, "render(NULL)");
    fvr_scene_info info = FVR_INIT(fvr_scene_info);
    refused(fvr_scene_get_info(nullptr, &info), FVR_ERROR_INVALID_ARGUMENT, "scene_get_info(NULL)");
    unsigned char pixel[4];
    refused(fvr_target_read_pixels(nullptr, FVR_FORMAT_RGBA8, pixel, sizeof pixel, 0u), FVR_ERROR_INVALID_ARGUMENT,
            "read_pixels(NULL)");
    refused(fvr_context_wait_idle(nullptr), FVR_ERROR_INVALID_ARGUMENT, "wait_idle(NULL)");
    fvr_vulkan_requirements requirements{};
    refused(fvr_vulkan_requirements_get(nullptr, &requirements), FVR_ERROR_INVALID_ARGUMENT, "requirements unsized");
    requirements = FVR_INIT(fvr_vulkan_requirements);
    ok = FVT_CHECK(fvr_vulkan_requirements_get(nullptr, &requirements) == FVR_OK) && ok;
    ok = FVT_CHECK(fvr_last_error()[0] == '\0') && ok;
    // Destroying nothing is allowed.
    fvr_scene_destroy(nullptr);
    fvr_target_destroy(nullptr);
    fvr_context_destroy(nullptr);
    if (!ok) return Failed("argument checks");

    // With a device: bad descs, unreadable maps, small buffers.
    fvr::Context owned;
    const int opened = OpenContext(options, 0u, &owned);
    if (opened == Skip) {
        std::printf("argument checks passed; device checks skipped\n");
        return Pass;
    }
    if (opened != Pass) return opened;
    fvr_target target = nullptr;
    fvr_target_desc targetDesc = FVR_INIT(fvr_target_desc);
    refused(fvr_target_create(owned.Get(), &targetDesc, &target), FVR_ERROR_INVALID_ARGUMENT, "target 0x0");
    targetDesc.width = 64u;
    targetDesc.height = 32u;
    targetDesc.format = 7u;
    refused(fvr_target_create(owned.Get(), &targetDesc, &target), FVR_ERROR_INVALID_ARGUMENT, "target format 7");
    fvr_scene scene = nullptr;
    fvr_map_desc map = FVR_INIT(fvr_map_desc);
    refused(fvr_scene_load_map(owned.Get(), &map, &scene), FVR_ERROR_INVALID_ARGUMENT, "load_map without a map");
    map.path = "/nonexistent.Challenge.Gbx";
    refused(fvr_scene_load_map(owned.Get(), &map, &scene), FVR_ERROR_LOAD, "load_map missing file");
    const char garbage[] = "GBX this is not a challenge";
    map.path = nullptr;
    map.bytes = garbage;
    map.byte_count = sizeof garbage;
    refused(fvr_scene_load_map(owned.Get(), &map, &scene), FVR_ERROR_LOAD, "load_map garbage");
    fvr_blocks_desc blocks = ShowroomDesc();
    blocks.environment = 99u;
    refused(fvr_scene_load_blocks(owned.Get(), &blocks, &scene), FVR_ERROR_INVALID_ARGUMENT, "blocks environment 99");
    ok = ok && FVT_CHECK(scene == nullptr && target == nullptr);
    targetDesc.format = FVR_FORMAT_RGBA8;
    ok = FVT_CHECK(fvr_target_create(owned.Get(), &targetDesc, &target) == FVR_OK) && ok;
    if (target != nullptr) {
        std::vector<unsigned char> small(64u * 32u * 4u - 1u);
        refused(fvr_target_read_pixels(target, FVR_FORMAT_RGBA8, small.data(), small.size(), 0u), FVR_ERROR_TOO_SMALL,
                "read_pixels short buffer");
        refused(fvr_target_read_pixels(target, 9u, small.data(), small.size(), 0u), FVR_ERROR_INVALID_ARGUMENT,
                "read_pixels format 9");
        refused(fvr_target_last_slot(target, nullptr), FVR_ERROR_INVALID_ARGUMENT, "last_slot of an owned target");
        fvr_target_destroy(target);
    }
    return ok ? Pass : Failed("device argument checks");
}
FVT_CASE("api-errors", ApiErrors, "argument and failure checks of the C API");

// Owned targets: formats, readback layouts, repeatability.
int ApiOffscreen(const Options &options) {
    fvr::Context context;
    if (const int opened = OpenContext(options, 0u, &context); opened != Pass) return opened;
    fvr::Scene scene = LoadShowroom(context);
    if (!FVT_CHECK(scene)) return Fail;
    const fvr_scene_info info = scene.Info();
    bool ok = FVT_CHECK(info.environment == FVR_ENVIRONMENT_STADIUM && info.vehicle == FVR_VEHICLE_STADIUM_CAR);
    ok = FVT_CHECK(info.mood != nullptr && std::strcmp(info.mood, "Sunset") == 0) && ok;

    const fvr_vehicle car = ShowroomCarPose();
    std::vector<Image> frames;
    for (const std::uint32_t format : {FVR_FORMAT_RGBA8, FVR_FORMAT_BGRA8}) {
        fvr::Target target = fvr::Target::Create(context, Width, Height, format);
        if (!FVT_CHECK(target)) return Fail;
        for (int frame = 0; frame < 2; ++frame) {
            const fvr_view view = ShowroomView(frame, &car);
            if (!FVT_CHECK(fvr_render(scene.Get(), target.Get(), &view, nullptr) == FVR_OK)) return Fail;
            Image rgb;
            if (!ReadFrame(target.Get(), Width, Height, &rgb)) return Fail;
            // RGBA, BGRA and padded rows hold the same pixels.
            std::vector<unsigned char> rgba(Width * Height * 4u), bgra(Width * Height * 4u);
            const std::size_t stride = Width * 4u + 12u;
            std::vector<unsigned char> padded(stride * Height);
            if (!FVT_CHECK(fvr_target_read_pixels(target.Get(), FVR_FORMAT_RGBA8, rgba.data(), rgba.size(), 0u) ==
                           FVR_OK) ||
                !FVT_CHECK(fvr_target_read_pixels(target.Get(), FVR_FORMAT_BGRA8, bgra.data(), bgra.size(), 0u) ==
                           FVR_OK) ||
                !FVT_CHECK(fvr_target_read_pixels(target.Get(), FVR_FORMAT_RGBA8, padded.data(), padded.size(),
                                                  stride) == FVR_OK)) {
                return Fail;
            }
            std::size_t mismatched = 0u;
            for (std::size_t y = 0u; y < Height; ++y) {
                for (std::size_t x = 0u; x < Width; ++x) {
                    const std::size_t pixel = y * Width + x;
                    const unsigned char *a = &rgba[pixel * 4u], *b = &bgra[pixel * 4u], *c = &rgb.rgb[pixel * 3u];
                    const unsigned char *p = &padded[y * stride + x * 4u];
                    mismatched += (a[0] != c[0] || a[1] != c[1] || a[2] != c[2] || b[2] != c[0] || b[1] != c[1] ||
                                   b[0] != c[2] || std::memcmp(a, p, 4u) != 0)
                                          ? 1u
                                          : 0u;
                }
            }
            if (mismatched != 0u) {
                std::printf("format %u frame %d: %zu pixels differ between readback formats\n", format, frame,
                            mismatched);
                ok = false;
            }
            frames.push_back(std::move(rgb));
        }
    }
    // Same view, same pixels, whatever the target's format; views differ.
    const Difference sameView = Compare(frames[0], frames[2]);
    const Difference otherView = Compare(frames[0], frames[1]);
    std::printf("RGBA vs BGRA target, same view: %zu bytes differ; next view: %zu bytes differ; lit %.0f%%\n",
                sameView.differing, otherView.differing, 100.0 * Lit(frames[0]));
    ok = FVT_CHECK(sameView.Identical()) && ok;
    ok = FVT_CHECK(!otherView.Identical()) && ok;
    ok = FVT_CHECK(Lit(frames[0]) > 0.2) && ok;
    // A second render of the same view into a fresh target.
    Image again;
    if (ShowroomFrame(context, scene, 0, &again) != Pass) return Fail;
    ok = FVT_CHECK(Compare(frames[0], again).Identical()) && ok;
    Dump(options, "api-offscreen", frames[0]);
    return ok ? Pass : Failed("offscreen targets");
}
FVT_CASE("api-offscreen", ApiOffscreen, "owned targets: formats, readback layouts, repeatable frames");

// --- a host's Vulkan objects --------------------------------------------------

std::uint32_t MemoryType(VkPhysicalDevice physical, std::uint32_t allowed, VkMemoryPropertyFlags flags) {
    VkPhysicalDeviceMemoryProperties properties;
    vkGetPhysicalDeviceMemoryProperties(physical, &properties);
    for (std::uint32_t index = 0u; index < properties.memoryTypeCount; ++index) {
        if ((allowed & (1u << index)) != 0u && (properties.memoryTypes[index].propertyFlags & flags) == flags) {
            return index;
        }
    }
    return ~0u;
}

struct HostImage {
    VkDevice device = VK_NULL_HANDLE;
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    ~HostImage() {
        if (image != VK_NULL_HANDLE) vkDestroyImage(device, image, nullptr);
        if (memory != VK_NULL_HANDLE) vkFreeMemory(device, memory, nullptr);
    }
};

constexpr VkImageUsageFlags HostUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                                        VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;

bool MakeHostImage(const fvr_vulkan_handles &handles, VkFormat format, HostImage *out) {
    out->device = static_cast<VkDevice>(handles.device);
    VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    info.imageType = VK_IMAGE_TYPE_2D;
    info.format = format;
    info.extent = {Width, Height, 1u};
    info.mipLevels = 1u;
    info.arrayLayers = 1u;
    info.samples = VK_SAMPLE_COUNT_1_BIT;
    info.tiling = VK_IMAGE_TILING_OPTIMAL;
    info.usage = HostUsage;
    if (vkCreateImage(out->device, &info, nullptr, &out->image) != VK_SUCCESS) return false;
    VkMemoryRequirements requirements;
    vkGetImageMemoryRequirements(out->device, out->image, &requirements);
    VkMemoryAllocateInfo allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    allocate.allocationSize = requirements.size;
    allocate.memoryTypeIndex = MemoryType(static_cast<VkPhysicalDevice>(handles.physical_device),
                                          requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    return vkAllocateMemory(out->device, &allocate, nullptr, &out->memory) == VK_SUCCESS &&
           vkBindImageMemory(out->device, out->image, out->memory, 0u) == VK_SUCCESS;
}

// One-time commands on the context's queue, waited for.
bool Submit(const fvr_vulkan_handles &handles, const std::function<void(VkCommandBuffer)> &record,
            const VkSubmitInfo *extra = nullptr) {
    const VkDevice device = static_cast<VkDevice>(handles.device);
    VkCommandPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    poolInfo.queueFamilyIndex = handles.queue_family;
    VkCommandPool pool = VK_NULL_HANDLE;
    if (vkCreateCommandPool(device, &poolInfo, nullptr, &pool) != VK_SUCCESS) return false;
    VkCommandBufferAllocateInfo commandInfo{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    commandInfo.commandPool = pool;
    commandInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    commandInfo.commandBufferCount = 1u;
    VkCommandBuffer commands = VK_NULL_HANDLE;
    vkAllocateCommandBuffers(device, &commandInfo, &commands);
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(commands, &begin);
    record(commands);
    vkEndCommandBuffer(commands);
    VkSubmitInfo submit = extra != nullptr ? *extra : VkSubmitInfo{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = 1u;
    submit.pCommandBuffers = &commands;
    const VkQueue queue = static_cast<VkQueue>(handles.queue);
    const bool ok = vkQueueSubmit(queue, 1u, &submit, VK_NULL_HANDLE) == VK_SUCCESS &&
                    vkQueueWaitIdle(queue) == VK_SUCCESS;
    vkDestroyCommandPool(device, pool, nullptr);
    return ok;
}

// The host image's bytes (4 per pixel, its own row order), copied on the
// host's side.
bool ReadHostImage(const fvr_vulkan_handles &handles, const HostImage &host, VkImageLayout layout,
                   std::vector<unsigned char> *bytes) {
    const VkDevice device = host.device;
    const VkDeviceSize size = static_cast<VkDeviceSize>(Width) * Height * 4u;
    VkBufferCreateInfo bufferInfo{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bufferInfo.size = size;
    bufferInfo.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    VkBuffer buffer = VK_NULL_HANDLE;
    vkCreateBuffer(device, &bufferInfo, nullptr, &buffer);
    VkMemoryRequirements requirements;
    vkGetBufferMemoryRequirements(device, buffer, &requirements);
    VkMemoryAllocateInfo allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    allocate.allocationSize = requirements.size;
    allocate.memoryTypeIndex =
            MemoryType(static_cast<VkPhysicalDevice>(handles.physical_device), requirements.memoryTypeBits,
                       VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    VkDeviceMemory memory = VK_NULL_HANDLE;
    vkAllocateMemory(device, &allocate, nullptr, &memory);
    vkBindBufferMemory(device, buffer, memory, 0u);
    const bool ok = Submit(handles, [&](VkCommandBuffer commands) {
        VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        barrier.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        barrier.oldLayout = layout;
        barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.image = host.image;
        barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u};
        vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0u, 0u,
                             nullptr, 0u, nullptr, 1u, &barrier);
        VkBufferImageCopy copy{};
        copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u};
        copy.imageExtent = {Width, Height, 1u};
        vkCmdCopyImageToBuffer(commands, host.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer, 1u, &copy);
    });
    void *mapped = nullptr;
    if (ok && vkMapMemory(device, memory, 0u, size, 0u, &mapped) == VK_SUCCESS) {
        const auto *data = static_cast<const unsigned char *>(mapped);
        bytes->assign(data, data + size);
        vkUnmapMemory(device, memory);
    }
    vkDestroyBuffer(device, buffer, nullptr);
    vkFreeMemory(device, memory, nullptr);
    return ok && mapped != nullptr;
}

// Frames drawn straight into the host's images (RGBA and BGRA) are the
// owned target's, in the host's image, rows bottom-up.
int ApiHostImage(const Options &options) {
    fvr::Context context;
    if (const int opened = OpenContext(options, 0u, &context); opened != Pass) return opened;
    fvr::Scene scene = LoadShowroom(context);
    if (!FVT_CHECK(scene)) return Fail;
    Image expected;
    if (ShowroomFrame(context, scene, 1, &expected) != Pass) return Fail;
    const fvr_vulkan_handles handles = context.Vulkan();
    bool ok = true;
    for (const VkFormat format : {VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_B8G8R8A8_UNORM}) {
        HostImage host;
        if (!FVT_CHECK(MakeHostImage(handles, format, &host))) return Fail;
        fvr_vulkan_image_desc desc = FVR_INIT(fvr_vulkan_image_desc);
        desc.image = static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(host.image));
        desc.format = format;
        desc.width = Width;
        desc.height = Height;
        desc.usage = HostUsage;
        desc.layout_before = VK_IMAGE_LAYOUT_UNDEFINED;
        desc.layout_after = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        fvr::Target wrapped = fvr::Target::WrapVulkan(context, desc);
        if (!FVT_CHECK(wrapped)) return Fail;
        ok = FVT_CHECK(wrapped.VulkanImage() == desc.image) && ok;
        const fvr_vehicle car = ShowroomCarPose();
        const fvr_view view = ShowroomView(1, &car);
        Image readback;
        std::vector<unsigned char> bytes;
        if (!FVT_CHECK(fvr_render(scene.Get(), wrapped.Get(), &view, nullptr) == FVR_OK) ||
            !ReadFrame(wrapped.Get(), Width, Height, &readback) || !FVT_CHECK(context.WaitIdle()) ||
            !FVT_CHECK(ReadHostImage(handles, host, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, &bytes))) {
            return Fail;
        }
        wrapped = fvr::Target();
        // The host's bytes, flipped to top-down RGB.
        Image held{Width, Height, std::vector<std::uint8_t>(Width * Height * 3u)};
        const bool bgra = format == VK_FORMAT_B8G8R8A8_UNORM;
        for (std::uint32_t y = 0u; y < Height; ++y) {
            for (std::uint32_t x = 0u; x < Width; ++x) {
                const unsigned char *in = &bytes[((Height - 1u - y) * Width + x) * 4u];
                std::uint8_t *out = &held.rgb[(y * Width + x) * 3u];
                out[0] = in[bgra ? 2 : 0];
                out[1] = in[1];
                out[2] = in[bgra ? 0 : 2];
            }
        }
        const Difference inHost = Compare(held, expected), read = Compare(readback, expected);
        std::printf("host image %s: host's copy %zu bytes differ, readback %zu bytes differ\n",
                    bgra ? "BGRA" : "RGBA", inHost.differing, read.differing);
        ok = FVT_CHECK(inHost.Identical()) && FVT_CHECK(read.Identical()) && ok;
    }
    return ok ? Pass : Failed("host images");
}
FVT_CASE("api-host-image", ApiHostImage, "frames drawn into a host's VkImage (RGBA, BGRA)");

// A device the host makes as fvr_vulkan_requirements_get says.
struct HostDevice {
    VkInstance instance = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    fvr_host_vulkan host = FVR_INIT(fvr_host_vulkan);
    std::mutex queue;
    std::atomic<int> locks{0};
    ~HostDevice() {
        if (device != VK_NULL_HANDLE) vkDestroyDevice(device, nullptr);
        if (instance != VK_NULL_HANDLE) vkDestroyInstance(instance, nullptr);
    }
};

int MakeHostDevice(const std::string &wantedName, HostDevice *out) {
    std::uint32_t version = VK_API_VERSION_1_2;
    vkEnumerateInstanceVersion(&version);
    version = version >= VK_API_VERSION_1_3 ? VK_API_VERSION_1_3 : VK_API_VERSION_1_2;
    fvr_vulkan_requirements instanceNeeds = FVR_INIT(fvr_vulkan_requirements);
    instanceNeeds.api_version = version;
    if (!FVT_CHECK(fvr_vulkan_requirements_get(nullptr, &instanceNeeds) == FVR_OK)) return Fail;
    VkApplicationInfo application{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    application.pApplicationName = "module-tests host";
    application.apiVersion = version;
    VkInstanceCreateInfo instanceInfo{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    instanceInfo.pApplicationInfo = &application;
    instanceInfo.enabledExtensionCount = instanceNeeds.instance_extension_count;
    instanceInfo.ppEnabledExtensionNames = instanceNeeds.instance_extensions;
    if (vkCreateInstance(&instanceInfo, nullptr, &out->instance) != VK_SUCCESS) return Skipped("no Vulkan instance");
    std::uint32_t count = 0u;
    vkEnumeratePhysicalDevices(out->instance, &count, nullptr);
    std::vector<VkPhysicalDevice> physicals(count);
    vkEnumeratePhysicalDevices(out->instance, &count, physicals.data());
    // The device the library picked on its own, so frames compare.
    VkPhysicalDevice physical = VK_NULL_HANDLE;
    for (const VkPhysicalDevice candidate : physicals) {
        VkPhysicalDeviceProperties properties;
        vkGetPhysicalDeviceProperties(candidate, &properties);
        if (wantedName == properties.deviceName) {
            physical = candidate;
            break;
        }
    }
    if (physical == VK_NULL_HANDLE) return Failed("host device: no %s", wantedName.c_str());
    fvr_vulkan_requirements needs = FVR_INIT(fvr_vulkan_requirements);
    needs.api_version = version;
    if (!FVT_CHECK(fvr_vulkan_requirements_get(physical, &needs) == FVR_OK)) return Fail;
    vkGetPhysicalDeviceQueueFamilyProperties(physical, &count, nullptr);
    std::vector<VkQueueFamilyProperties> families(count);
    vkGetPhysicalDeviceQueueFamilyProperties(physical, &count, families.data());
    std::uint32_t family = 0u;
    while (family < count && (families[family].queueFlags & VK_QUEUE_GRAPHICS_BIT) == 0u) ++family;
    const float priority = 1.0f;
    VkDeviceQueueCreateInfo queue{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    queue.queueFamilyIndex = family;
    queue.queueCount = 1u;
    queue.pQueuePriorities = &priority;
    VkDeviceCreateInfo deviceInfo{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    deviceInfo.pNext = needs.features_chain;
    deviceInfo.queueCreateInfoCount = 1u;
    deviceInfo.pQueueCreateInfos = &queue;
    deviceInfo.enabledExtensionCount = needs.device_extension_count;
    deviceInfo.ppEnabledExtensionNames = needs.device_extensions;
    if (vkCreateDevice(physical, &deviceInfo, nullptr, &out->device) != VK_SUCCESS) return Failed("vkCreateDevice");
    out->host.instance = out->instance;
    out->host.physical_device = physical;
    out->host.device = out->device;
    out->host.queue_family = family;
    out->host.api_version = version;
    out->host.queue_user = out;
    out->host.lock_queue = [](void *user) {
        auto *self = static_cast<HostDevice *>(user);
        self->queue.lock();
        ++self->locks;
    };
    out->host.unlock_queue = [](void *user) { static_cast<HostDevice *>(user)->queue.unlock(); };
    return Pass;
}

// The library on the host's device draws the frames it draws on its own.
int ApiHostDevice(const Options &options) {
    Image expected;
    std::string deviceName;
    {
        fvr::Context own;
        if (const int opened = OpenContext(options, 0u, &own); opened != Pass) return opened;
        deviceName = own.Vulkan().device_name;
        fvr::Scene scene = LoadShowroom(own);
        if (!FVT_CHECK(scene) || ShowroomFrame(own, scene, 2, &expected) != Pass) return Fail;
    }
    HostDevice host;
    if (const int made = MakeHostDevice(deviceName, &host); made != Pass) return made;
    fvr::Context context;
    if (const int opened = OpenContext(options, 0u, &context, &host.host); opened != Pass) return opened;
    const fvr_vulkan_handles handles = context.Vulkan();
    bool ok = FVT_CHECK(handles.device == static_cast<void *>(host.device));
    fvr::Scene scene = LoadShowroom(context);
    Image frame;
    if (!FVT_CHECK(scene) || ShowroomFrame(context, scene, 2, &frame) != Pass) return Fail;
    const Difference difference = Compare(frame, expected);
    std::printf("host device: %zu bytes differ from the library's own device; queue locked %d times\n",
                difference.differing, host.locks.load());
    ok = FVT_CHECK(difference.Identical()) && FVT_CHECK(host.locks.load() > 0) && ok;
    scene = fvr::Scene();
    context = fvr::Context();
    // The host's device outlives the context and still works.
    ok = FVT_CHECK(vkDeviceWaitIdle(host.device) == VK_SUCCESS) && ok;
    return ok ? Pass : Failed("host device");
}
FVT_CASE("api-host-device", ApiHostDevice, "the library on a device the host made");

// The shared ring, driven as a host would: wait on ready, signal released,
// release the slot; a slot the host holds is refused.
int ApiShared(const Options &options) {
    fvr::Context context;
    if (const int opened = OpenContext(options, 0u, &context); opened != Pass) return opened;
    fvr::Scene scene = LoadShowroom(context);
    if (!FVT_CHECK(scene)) return Fail;
    fvr_shared_target_desc desc = FVR_INIT(fvr_shared_target_desc);
    desc.width = Width;
    desc.height = Height;
    desc.slot_count = 3u;
    fvr::Target target = fvr::Target::CreateShared(context, desc);
    if (!target && std::strstr(fvr_last_error(), "cannot export") != nullptr) {
        return Skipped("the device cannot export images: %s", fvr_last_error());
    }
    if (!FVT_CHECK(target) || !FVT_CHECK(target.SlotCount() == 3u)) return Fail;
    const fvr_vulkan_handles handles = context.Vulkan();
    const VkDevice device = static_cast<VkDevice>(handles.device);
    const auto importFd = reinterpret_cast<PFN_vkImportSemaphoreFdKHR>(
            vkGetDeviceProcAddr(device, "vkImportSemaphoreFdKHR"));
    if (!FVT_CHECK(importFd != nullptr)) return Fail;
    // The host's side of each slot: its two semaphores.
    std::vector<VkSemaphore> ready(3u, VK_NULL_HANDLE), released(3u, VK_NULL_HANDLE);
    bool ok = true;
    auto import = [&](int fd, VkSemaphore *semaphore) {
        VkSemaphoreCreateInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        vkCreateSemaphore(device, &info, nullptr, semaphore);
        VkImportSemaphoreFdInfoKHR import{VK_STRUCTURE_TYPE_IMPORT_SEMAPHORE_FD_INFO_KHR};
        import.semaphore = *semaphore;
        import.handleType = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_FD_BIT;
        import.fd = fd;
        return importFd(device, &import) == VK_SUCCESS;
    };
    for (std::uint32_t slot = 0u; slot < 3u; ++slot) {
        fvr_shared_slot_handles exported = FVR_INIT(fvr_shared_slot_handles);
        if (!FVT_CHECK(fvr_target_export_shared(target.Get(), slot, &exported) == FVR_OK)) return Fail;
        ok = FVT_CHECK(exported.memory_fd >= 0 && exported.memory_size > 0u && exported.dedicated == 1u) && ok;
        if (exported.memory_fd >= 0) close(exported.memory_fd);
        ok = FVT_CHECK(import(exported.ready_fd, &ready[slot])) && FVT_CHECK(import(exported.released_fd, &released[slot])) &&
             ok;
    }
    const fvr_vehicle car = ShowroomCarPose();
    std::vector<std::uint32_t> order;
    for (int frame = 0; ok && frame < 6; ++frame) {
        const fvr_view view = ShowroomView(frame, &car);
        std::uint32_t slot = ~0u;
        if (!FVT_CHECK(fvr_render(scene.Get(), target.Get(), &view, nullptr) == FVR_OK) ||
            !FVT_CHECK(target.LastSlot(&slot)) || !FVT_CHECK(slot < 3u)) {
            ok = false;
            break;
        }
        order.push_back(slot);
        if (frame == 2) {
            // Every slot is the host's: the next frame must wait.
            ok = FVT_CHECK(fvr_render(scene.Get(), target.Get(), &view, nullptr) == FVR_ERROR_NOT_READY) && ok;
        }
        if (frame < 2) continue;
        // The host uses the oldest frame and gives its slot back.
        const std::uint32_t used = order[order.size() - 3u];
        const VkPipelineStageFlags stage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        submit.waitSemaphoreCount = 1u;
        submit.pWaitSemaphores = &ready[used];
        submit.pWaitDstStageMask = &stage;
        submit.signalSemaphoreCount = 1u;
        submit.pSignalSemaphores = &released[used];
        ok = FVT_CHECK(Submit(handles, [](VkCommandBuffer) {}, &submit)) && FVT_CHECK(target.ReleaseSlot(used)) && ok;
    }
    std::printf("shared: slots");
    for (const std::uint32_t slot : order) std::printf(" %u", slot);
    std::printf("\n");
    ok = ok && FVT_CHECK(order.size() == 6u);
    for (std::size_t frame = 0u; ok && frame < order.size(); ++frame) {
        ok = FVT_CHECK(order[frame] == frame % 3u);
    }
    context.WaitIdle();
    target = fvr::Target();
    for (std::uint32_t slot = 0u; slot < 3u; ++slot) {
        vkDestroySemaphore(device, ready[slot], nullptr);
        vkDestroySemaphore(device, released[slot], nullptr);
    }
    return ok ? Pass : Failed("shared ring");
}
FVT_CASE("api-shared", ApiShared, "the shared ring: export, ready/released semaphores, held slots");

// --- game files from a provider only -------------------------------------------

std::string Lower(std::string text) {
    for (char &c : text) c = c == '\\' ? '/' : static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    while (!text.empty() && text.front() == '/') text.erase(text.begin());
    return text;
}

// An installation served from disk through the provider callbacks, looked
// up ignoring case as the game does.
struct DiskFiles {
    std::filesystem::path roots[2]; // packs, game data
    std::mutex mutex;
    std::unordered_map<std::string, std::filesystem::path> index[2];
    bool indexed[2] = {false, false};
    std::atomic<std::uint64_t> reads{0u};
    std::atomic<bool> released{false};

    const std::unordered_map<std::string, std::filesystem::path> *Index(std::uint32_t area) {
        if (area > FVR_AREA_GAMEDATA || roots[area].empty()) return nullptr;
        std::lock_guard<std::mutex> lock(mutex);
        if (!indexed[area]) {
            std::error_code error;
            for (std::filesystem::recursive_directory_iterator it(
                         roots[area], std::filesystem::directory_options::follow_directory_symlink, error),
                 end;
                 it != end; it.increment(error)) {
                if (it->is_regular_file(error)) {
                    index[area][Lower(std::filesystem::relative(it->path(), roots[area]).generic_string())] =
                            it->path();
                }
            }
            indexed[area] = true;
        }
        return &index[area];
    }
    const std::filesystem::path *Find(std::uint32_t area, const char *path) {
        const auto *files = Index(area);
        if (files == nullptr || path == nullptr) return nullptr;
        const auto found = files->find(Lower(path));
        return found == files->end() ? nullptr : &found->second;
    }
};

std::uint64_t Stamp(const std::filesystem::path &path) {
    std::error_code error;
    return static_cast<std::uint64_t>(std::filesystem::last_write_time(path, error).time_since_epoch().count());
}

fvr_file_provider DiskProvider(DiskFiles *files) {
    fvr_file_provider provider = FVR_INIT(fvr_file_provider);
    provider.user = files;
    provider.read = [](void *user, std::uint32_t area, const char *path, void *sink,
                       void (*write)(void *, const void *, std::size_t)) -> std::int32_t {
        auto &self = *static_cast<DiskFiles *>(user);
        const auto *found = self.Find(area, path);
        if (found == nullptr) return 0;
        std::ifstream in(*found, std::ios::binary);
        char buffer[1 << 16];
        while (in.read(buffer, sizeof buffer) || in.gcount() > 0) {
            write(sink, buffer, static_cast<std::size_t>(in.gcount()));
        }
        ++self.reads;
        return 1;
    };
    provider.list = [](void *user, std::uint32_t area, const char *directory, void *sink,
                       void (*add)(void *, const fvr_file_info *)) {
        auto &self = *static_cast<DiskFiles *>(user);
        const auto *files = self.Index(area);
        if (files == nullptr) return;
        std::string prefix = Lower(directory != nullptr ? directory : "");
        if (!prefix.empty() && prefix.back() != '/') prefix += '/';
        for (const auto &[key, path] : *files) {
            if (key.compare(0u, prefix.size(), prefix) != 0) continue;
            const std::string relative = std::filesystem::relative(path, self.roots[area]).generic_string();
            std::error_code error;
            const fvr_file_info info{sizeof(fvr_file_info), relative.c_str(), std::filesystem::file_size(path, error), Stamp(path)};
            add(sink, &info);
        }
    };
    provider.stat = [](void *user, std::uint32_t area, const char *path, fvr_file_info *info) -> std::int32_t {
        auto &self = *static_cast<DiskFiles *>(user);
        const auto *found = self.Find(area, path);
        if (found == nullptr) return 0;
        std::error_code error;
        info->size = std::filesystem::file_size(*found, error);
        info->stamp = Stamp(*found);
        return 1;
    };
    provider.release = [](void *user) { static_cast<DiskFiles *>(user)->released = true; };
    return provider;
}

// The library reading only through the host's callbacks (no packs
// directory) draws what it draws from the installation.
int ApiFiles(const Options &options) {
    if (options.packs.empty()) return Skipped("no installation (--packs)");
    Image expected;
    std::string packs;
    {
        fvr::Context own;
        if (const int opened = OpenContext(options, 0u, &own); opened != Pass) return opened;
        fvr::Scene scene = LoadShowroom(own);
        if (!FVT_CHECK(scene) || ShowroomFrame(own, scene, 0, &expected) != Pass) return Fail;
    }
    // The Packs folder: given, or the install's.
    std::filesystem::path root = options.packs;
    if (!std::filesystem::exists(root / "packlist.dat") && std::filesystem::exists(root / "Packs")) root /= "Packs";
    DiskFiles files;
    files.roots[0] = root;
    files.roots[1] = options.gameData.empty() ? root.parent_path() / "GameData" : std::filesystem::path(options.gameData);
    const fvr_file_provider provider = DiskProvider(&files);
    fvr_context_desc desc = ContextDesc(options);
    desc.packs_directory = nullptr;
    desc.game_data_directory = nullptr;
    desc.files = &provider;
    fvr_context handle = nullptr;
    if (!FVT_CHECK(fvr_context_create(&desc, &handle) == FVR_OK)) return Fail;
    bool ok = true;
    {
        fvr::Context context(handle);
        fvr::Scene scene = LoadShowroom(context);
        Image frame;
        if (!FVT_CHECK(scene) || ShowroomFrame(context, scene, 0, &frame) != Pass) return Fail;
        const Difference difference = Compare(frame, expected);
        std::printf("provider only: %llu files read, %zu bytes differ from the installation's frame\n",
                    static_cast<unsigned long long>(files.reads.load()), difference.differing);
        ok = FVT_CHECK(difference.Identical()) && FVT_CHECK(files.reads.load() > 0u);
    }
    ok = FVT_CHECK(files.released.load()) && ok;
    return ok ? Pass : Failed("provider-only files");
}
FVT_CASE("api-files", ApiFiles, "game files through the provider callbacks only (no packs directory)");

} // namespace
} // namespace fvt
