// foreverviewer-render-api-test: renders frames through the C render API
// (include/foreverviewer/render.h) and through the embed API, and checks
// they are the same pixels. Optionally loads a map through the C API and
// writes its frames.
//
//   foreverviewer-render-api-test --packs DIR [--game-data DIR] [--cache DIR]
//       [--width W] [--height H] [--frames N] [--map MAP.Challenge.Gbx]
//       [--dump DIR] [--host-image]
//
// Exit status 0 when every compared frame is identical.

#include <foreverviewer/assets.h>
#include <foreverviewer/embed.h>
#include <foreverviewer/render.h>
#include <foreverviewer/render.hpp>
#include <foreverviewer/render_race.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <atomic>
#include <memory>
#include <string>
#include <vector>

#include "app/viewer/renderer.h"
#include "app/embed/embed_internal.h"
#include "app/render_api/render_api_internal.h"
#include "app/vk/gpu.h"

namespace fe = foreverviewer::embed;
namespace fvk = foreverviewer::vk;

namespace render_api_test {
bool OpenWindow(int width, int height, fvr_window_desc *window, void **handle);
// Closes a shared slot's exported handles (fds, or NT handles on Windows).
void CloseExported(const fvr_shared_slot_handles &handles);
void PollWindow();
void CloseWindow(void *handle);
}  // namespace render_api_test

namespace foreverviewer::embed {
// Reads what the simulation hands the renderer, to check that fvr_vehicle
// means the same.
struct RaceTestAccess {
    static const forevervalidator::experimental::PhysicsSandboxCarState &Car(const Race &race) {
        return race.impl_->current.car;
    }
};
}  // namespace foreverviewer::embed

namespace {

using Clock = std::chrono::steady_clock;

struct Arguments {
    std::string packs, gameData, cache, map, dump, race, skin;
    int width = 320, height = 180, frames = 3;
    std::uint32_t atlas = 1024u;
    float shadowScale = 8.0f;
    bool decoration = false;
    bool hostImage = false;
    bool hostDevice = false;
    bool shared = false;
    bool provider = false;
    bool window = false;
    bool background = false;
    bool abort = false;
};

bool Parse(int argc, char **argv, Arguments *arguments) {
    for (int index = 1; index < argc; ++index) {
        const std::string argument = argv[index];
        const bool hasValue = index + 1 < argc;
        if (argument == "--packs" && hasValue) arguments->packs = argv[++index];
        else if (argument == "--game-data" && hasValue) arguments->gameData = argv[++index];
        else if (argument == "--cache" && hasValue) arguments->cache = argv[++index];
        else if (argument == "--map" && hasValue) arguments->map = argv[++index];
        else if (argument == "--dump" && hasValue) arguments->dump = argv[++index];
        else if (argument == "--race" && hasValue) arguments->race = argv[++index];
        else if (argument == "--skin" && hasValue) arguments->skin = argv[++index];
        else if (argument == "--width" && hasValue) arguments->width = std::atoi(argv[++index]);
        else if (argument == "--height" && hasValue) arguments->height = std::atoi(argv[++index]);
        else if (argument == "--frames" && hasValue) arguments->frames = std::atoi(argv[++index]);
        else if (argument == "--host-image") arguments->hostImage = true;
        else if (argument == "--host-device") arguments->hostDevice = true;
        else if (argument == "--shared") arguments->shared = true;
        else if (argument == "--provider") arguments->provider = true;
        else if (argument == "--window") arguments->window = true;
        else if (argument == "--background") arguments->background = true;
        else if (argument == "--abort") arguments->abort = true;
        else if (argument == "--atlas" && hasValue) arguments->atlas = static_cast<std::uint32_t>(std::atoi(argv[++index]));
        else if (argument == "--shadow-scale" && hasValue) arguments->shadowScale = static_cast<float>(std::atof(argv[++index]));
        else if (argument == "--decoration") arguments->decoration = true;
        else return false;
    }
    return !arguments->packs.empty() && arguments->width > 0 && arguments->height > 0;
}

double Ms(Clock::time_point since) {
    return std::chrono::duration<double, std::milli>(Clock::now() - since).count();
}

void WritePpm(const std::string &path, const std::vector<unsigned char> &rgb, int width, int height) {
    std::ofstream out(path, std::ios::binary);
    out << "P6\n" << width << ' ' << height << "\n255\n";
    out.write(reinterpret_cast<const char *>(rgb.data()), static_cast<std::streamsize>(rgb.size()));
}

// A one-block showroom, quick to bake.
constexpr float CarX = 528.0f, CarY = 9.0f, CarZ = 528.0f;

fe::Camera FrameCamera(int frame) {
    fe::Camera camera;
    const float angle = 0.6f + 0.25f * static_cast<float>(frame);
    camera.position = {CarX + 9.0f * std::cos(angle), CarY + 3.5f, CarZ + 9.0f * std::sin(angle)};
    camera.target = {CarX, CarY, CarZ};
    camera.verticalFovDegrees = 55.0f;
    return camera;
}

double FrameSeconds(int frame) { return 0.5 + 0.25 * frame; }

// The frames the embed API draws.
bool EmbedFrames(const Arguments &arguments, std::vector<std::vector<unsigned char>> *frames) {
    std::unique_ptr<fvk::Device> device;
    std::unique_ptr<fvk::Context> context;
    std::unique_ptr<fvk::Gpu> gpu;
    try {
        fvk::DeviceOptions options;
        options.validation = std::getenv("FOREVERVIEWER_VK_VALIDATION") != nullptr;
        device = std::make_unique<fvk::Device>(options);
        context = std::make_unique<fvk::Context>(*device, foreverviewer::Renderer::RecordingThreads());
        gpu = std::make_unique<fvk::Gpu>(*context);
    } catch (const std::exception &failure) {
        std::fprintf(stderr, "embed: no device: %s\n", failure.what());
        return false;
    }
    std::printf("device: %s\n", device->Name().c_str());
    fvk::ImageDesc colorDesc;
    colorDesc.width = static_cast<std::uint32_t>(arguments.width);
    colorDesc.height = static_cast<std::uint32_t>(arguments.height);
    colorDesc.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    const fvk::TextureId color = gpu->CreateTexture(colorDesc, "embed target");

    fe::Options options;
    options.packDirectory = arguments.packs;
    options.gameDataDirectory = arguments.gameData;
    options.cacheDirectory = arguments.cache;
    options.gpu = gpu.get();
    std::string error;
    auto renderer = fe::Renderer::Create(options, &error);
    fe::Scene scene;
    scene.name = "render-api-test";
    scene.environment = fe::Environment::Stadium;
    scene.mood = "Sunset";
    scene.decoration = arguments.decoration;
    scene.lightMapAtlasLimit = arguments.atlas;
    scene.lightMapShadowScale = arguments.shadowScale;
    scene.blocks = {{"StadiumRoadMain", 16u, 1u, 16u, 0u, 0u, true}};
    const auto start = Clock::now();
    if (!renderer || !renderer->LoadScene(scene, &error)) {
        std::fprintf(stderr, "embed: %s\n", error.c_str());
        return false;
    }
    std::printf("embed: scene loaded in %.0f ms\n", Ms(start));
    renderer->SetVehiclePose({CarX, CarY, CarZ}, {1.0f, 0.0f, 0.0f, 0.0f});
    for (int frame = 0; frame < arguments.frames; ++frame) {
        gpu->BeginFrame();
        renderer->Render(FrameCamera(frame), {&gpu->ImageOf(color), arguments.width, arguments.height},
                         FrameSeconds(frame));
        gpu->EndFrame();
        std::vector<unsigned char> rgb;
        int width = 0, height = 0;
        if (!renderer->ReadPixels(&rgb, &width, &height, &error)) {
            std::fprintf(stderr, "embed: read: %s\n", error.c_str());
            return false;
        }
        frames->push_back(std::move(rgb));
    }
    renderer.reset();
    context->Drain();
    gpu->DestroyTexture(color);
    return true;
}

fvr_camera ToCamera(const fe::Camera &camera) {
    fvr_camera out = FVR_INIT(fvr_camera);
    const float position[3] = {camera.position.x, camera.position.y, camera.position.z};
    const float target[3] = {camera.target.x, camera.target.y, camera.target.z};
    std::copy_n(position, 3, out.position);
    std::copy_n(target, 3, out.target);
    out.vertical_fov_degrees = camera.verticalFovDegrees;
    return out;
}

// A VkImage of the host's on the context's device: frames rendered into it
// through fvr_target_wrap_vulkan must read back as the context's own.
struct HostImage {
    VkDevice device = VK_NULL_HANDLE;
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    ~HostImage() {
        if (image != VK_NULL_HANDLE) vkDestroyImage(device, image, nullptr);
        if (memory != VK_NULL_HANDLE) vkFreeMemory(device, memory, nullptr);
    }
};

std::uint32_t MemoryType(VkPhysicalDevice physical, std::uint32_t allowed, VkMemoryPropertyFlags flags) {
    VkPhysicalDeviceMemoryProperties properties;
    vkGetPhysicalDeviceMemoryProperties(physical, &properties);
    for (std::uint32_t index = 0u; index < properties.memoryTypeCount; ++index) {
        if ((allowed & (1u << index)) != 0u &&
            (properties.memoryTypes[index].propertyFlags & flags) == flags) {
            return index;
        }
    }
    return ~0u;
}

bool MakeHostImage(const fvr_vulkan_handles &handles, std::uint32_t width, std::uint32_t height,
                   HostImage *out) {
    out->device = static_cast<VkDevice>(handles.device);
    VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    info.imageType = VK_IMAGE_TYPE_2D;
    info.format = VK_FORMAT_R8G8B8A8_UNORM;
    info.extent = {width, height, 1u};
    info.mipLevels = 1u;
    info.arrayLayers = 1u;
    info.samples = VK_SAMPLE_COUNT_1_BIT;
    info.tiling = VK_IMAGE_TILING_OPTIMAL;
    info.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                 VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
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

// The host image's pixels (RGBA, bottom-up rows), copied on the host's side.
bool ReadHostImage(const fvr_vulkan_handles &handles, const HostImage &host, std::uint32_t width,
                   std::uint32_t height, VkImageLayout layout, std::vector<unsigned char> *rgba) {
    const VkDevice device = host.device;
    const VkDeviceSize size = static_cast<VkDeviceSize>(width) * height * 4u;
    VkBufferCreateInfo bufferInfo{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bufferInfo.size = size;
    bufferInfo.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    VkBuffer buffer = VK_NULL_HANDLE;
    vkCreateBuffer(device, &bufferInfo, nullptr, &buffer);
    VkMemoryRequirements requirements;
    vkGetBufferMemoryRequirements(device, buffer, &requirements);
    VkMemoryAllocateInfo allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    allocate.allocationSize = requirements.size;
    allocate.memoryTypeIndex = MemoryType(static_cast<VkPhysicalDevice>(handles.physical_device),
                                          requirements.memoryTypeBits,
                                          VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    VkDeviceMemory memory = VK_NULL_HANDLE;
    vkAllocateMemory(device, &allocate, nullptr, &memory);
    vkBindBufferMemory(device, buffer, memory, 0u);
    VkCommandPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    poolInfo.queueFamilyIndex = handles.queue_family;
    VkCommandPool pool = VK_NULL_HANDLE;
    vkCreateCommandPool(device, &poolInfo, nullptr, &pool);
    VkCommandBufferAllocateInfo commandInfo{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    commandInfo.commandPool = pool;
    commandInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    commandInfo.commandBufferCount = 1u;
    VkCommandBuffer commands = VK_NULL_HANDLE;
    vkAllocateCommandBuffers(device, &commandInfo, &commands);
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(commands, &begin);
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
    copy.imageExtent = {width, height, 1u};
    vkCmdCopyImageToBuffer(commands, host.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer, 1u, &copy);
    vkEndCommandBuffer(commands);
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = 1u;
    submit.pCommandBuffers = &commands;
    const VkQueue queue = static_cast<VkQueue>(handles.queue);
    const bool ok = vkQueueSubmit(queue, 1u, &submit, VK_NULL_HANDLE) == VK_SUCCESS &&
                    vkQueueWaitIdle(queue) == VK_SUCCESS;
    void *mapped = nullptr;
    if (ok && vkMapMemory(device, memory, 0u, size, 0u, &mapped) == VK_SUCCESS) {
        const auto *bytes = static_cast<const unsigned char *>(mapped);
        rgba->assign(bytes, bytes + size);
        vkUnmapMemory(device, memory);
    }
    vkDestroyCommandPool(device, pool, nullptr);
    vkDestroyBuffer(device, buffer, nullptr);
    vkFreeMemory(device, memory, nullptr);
    return ok && mapped != nullptr;
}

// Renders a frame into a wrapped host image and compares what the host's
// image holds with the target's readback.
bool CheckHostImage(fvr_context context, fvr_scene scene, const fvr_view &view,
                    std::uint32_t width, std::uint32_t height) {
    fvr_vulkan_handles handles = FVR_INIT(fvr_vulkan_handles);
    fvr_context_get_vulkan(context, &handles);
    HostImage host;
    if (!MakeHostImage(handles, width, height, &host)) {
        std::printf("host image: could not make one\n");
        return false;
    }
    fvr_vulkan_image_desc desc = FVR_INIT(fvr_vulkan_image_desc);
    desc.image = static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(host.image));
    desc.format = VK_FORMAT_R8G8B8A8_UNORM;
    desc.width = width;
    desc.height = height;
    desc.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                 VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    desc.layout_before = VK_IMAGE_LAYOUT_UNDEFINED;
    desc.layout_after = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    fvr_target wrapped = nullptr;
    if (fvr_target_wrap_vulkan(context, &desc, &wrapped) != FVR_OK) {
        std::printf("host image: wrap: %s\n", fvr_last_error());
        return false;
    }
    std::vector<unsigned char> expected(static_cast<std::size_t>(width) * height * 4u);
    std::vector<unsigned char> got;
    // The host's work on the image signals a semaphore the frame waits on.
    VkSemaphoreCreateInfo semaphoreInfo{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    VkSemaphore hostDone = VK_NULL_HANDLE;
    vkCreateSemaphore(host.device, &semaphoreInfo, nullptr, &hostDone);
    VkSubmitInfo signal{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    signal.signalSemaphoreCount = 1u;
    signal.pSignalSemaphores = &hostDone;
    vkQueueSubmit(static_cast<VkQueue>(handles.queue), 1u, &signal, VK_NULL_HANDLE);
    fvr_submit submit = FVR_INIT(fvr_submit);
    submit.wait_semaphore = static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(hostDone));
    submit.wait_stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    const bool rendered = fvr_render(scene, wrapped, &view, &submit) == FVR_OK &&
                          fvr_target_read_pixels(wrapped, FVR_FORMAT_RGBA8, expected.data(), expected.size(), 0u) ==
                                  FVR_OK &&
                          fvr_context_wait_idle(context) == FVR_OK &&
                          ReadHostImage(handles, host, width, height, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, &got);
    fvr_target_destroy(wrapped);
    vkDestroySemaphore(host.device, hostDone, nullptr);
    if (!rendered) {
        std::printf("host image: render or read failed: %s\n", fvr_last_error());
        return false;
    }
    // The host image keeps bottom-up rows; the readback is top-down.
    std::size_t differing = 0u;
    const std::size_t row = static_cast<std::size_t>(width) * 4u;
    for (std::uint32_t y = 0u; y < height; ++y) {
        differing += std::memcmp(got.data() + (height - 1u - y) * row, expected.data() + y * row, row) != 0 ? 1u : 0u;
    }
    std::printf("host image: %s (%zu rows differ)\n", differing == 0u ? "identical" : "DIFFERENT", differing);
    return differing == 0u;
}

// A device the host makes, as fvr_vulkan_requirements_get says, for the
// C API to draw on (fvr_context_desc.host_vulkan).
struct HostDevice {
    VkInstance instance = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    fvr_host_vulkan host = FVR_INIT(fvr_host_vulkan);
    ~HostDevice() {
        if (device != VK_NULL_HANDLE) vkDestroyDevice(device, nullptr);
        if (instance != VK_NULL_HANDLE) vkDestroyInstance(instance, nullptr);
    }
};

bool MakeHostDevice(HostDevice *out) {
    std::uint32_t version = VK_API_VERSION_1_2;
    vkEnumerateInstanceVersion(&version);
    version = version >= VK_API_VERSION_1_3 ? VK_API_VERSION_1_3 : VK_API_VERSION_1_2;
    fvr_vulkan_requirements instanceNeeds = FVR_INIT(fvr_vulkan_requirements);
    instanceNeeds.api_version = version;
    if (fvr_vulkan_requirements_get(nullptr, &instanceNeeds) != FVR_OK) return false;
    VkApplicationInfo application{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    application.pApplicationName = "render-api-test host";
    application.apiVersion = version;
    VkInstanceCreateInfo instanceInfo{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    instanceInfo.pApplicationInfo = &application;
    instanceInfo.enabledExtensionCount = instanceNeeds.instance_extension_count;
    instanceInfo.ppEnabledExtensionNames = instanceNeeds.instance_extensions;
    if (vkCreateInstance(&instanceInfo, nullptr, &out->instance) != VK_SUCCESS) return false;
    std::uint32_t count = 0u;
    vkEnumeratePhysicalDevices(out->instance, &count, nullptr);
    std::vector<VkPhysicalDevice> physicals(count);
    vkEnumeratePhysicalDevices(out->instance, &count, physicals.data());
    if (physicals.empty()) return false;
    const VkPhysicalDevice physical = physicals.front();
    fvr_vulkan_requirements needs = FVR_INIT(fvr_vulkan_requirements);
    needs.api_version = version;
    if (fvr_vulkan_requirements_get(physical, &needs) != FVR_OK) {
        std::printf("host device: %s\n", fvr_last_error());
        return false;
    }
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
    if (vkCreateDevice(physical, &deviceInfo, nullptr, &out->device) != VK_SUCCESS) return false;
    out->host.instance = out->instance;
    out->host.physical_device = physical;
    out->host.device = out->device;
    out->host.queue_family = family;
    out->host.api_version = version;
    std::printf("host device: %u device extensions\n", needs.device_extension_count);
    return true;
}

// A ring of exported frames: slots alternate, handles export, and a slot the
// host holds is refused until released.
bool CheckShared(fvr_context context, fvr_scene scene, const fvr_view &view, std::uint32_t width,
                 std::uint32_t height) {
    fvr_shared_target_desc desc = FVR_INIT(fvr_shared_target_desc);
    desc.width = width;
    desc.height = height;
    fvr_target target = nullptr;
    const fvr_result created = fvr_target_create_shared(context, &desc, &target);
    if (created == FVR_ERROR_UNSUPPORTED) {
        // A device without exportable memory (lavapipe, Wine): nothing to check.
        std::printf("shared: SKIP (%s)\n", fvr_last_error());
        return true;
    }
    if (created != FVR_OK) {
        std::printf("shared: %s\n", fvr_last_error());
        return false;
    }
    bool ok = fvr_target_slot_count(target) == 2u;
    for (std::uint32_t slot = 0u; ok && slot < 2u; ++slot) {
        fvr_shared_slot_handles handles = FVR_INIT(fvr_shared_slot_handles);
        const bool exported = fvr_target_export_shared(target, slot, &handles) == FVR_OK;
#ifdef _WIN32
        ok = exported && handles.memory_size > 0u && handles.memory_win32 != nullptr &&
             handles.ready_win32 != nullptr && handles.released_win32 != nullptr;
#else
        ok = exported && handles.memory_size > 0u && handles.memory_fd >= 0 && handles.ready_fd >= 0 &&
             handles.released_fd >= 0;
#endif
        std::printf("shared: slot %u: memory fd %d (%llu bytes), ready fd %d, released fd %d\n", slot,
                    handles.memory_fd, static_cast<unsigned long long>(handles.memory_size), handles.ready_fd,
                    handles.released_fd);
        render_api_test::CloseExported(handles);
    }
    std::uint32_t slots[3] = {9u, 9u, 9u};
    for (int frame = 0; ok && frame < 2; ++frame) {
        ok = fvr_render(scene, target, &view, nullptr) == FVR_OK &&
             fvr_target_last_slot(target, &slots[frame]) == FVR_OK;
    }
    // Both slots are the host's now.
    const bool refused = ok && fvr_render(scene, target, &view, nullptr) == FVR_ERROR_NOT_READY;
    // Releasing is for slots the host holds, once.
    const bool releaseChecked = ok && fvr_target_release_slot(target, 0u) == FVR_OK &&
                                fvr_target_release_slot(target, 0u) == FVR_ERROR_INVALID_ARGUMENT;
    std::printf("shared: double release refused: %s\n", releaseChecked ? "yes" : "no");
    ok = ok && releaseChecked;
    // A host would signal released; here nothing waits on it, so release
    // only after the device is idle (the semaphore stays unsignaled).
    ok = ok && refused;
    std::printf("shared: slots %u then %u, held slot refused: %s\n", slots[0], slots[1], refused ? "yes" : "no");
    fvr_context_wait_idle(context);
    fvr_target_destroy(target);
    return ok && slots[0] == 0u && slots[1] == 1u;
}

// Game files served through the C provider callbacks, from an installed
// game read with the assets API: the C API then runs without a
// packs_directory.
struct CallbackFiles {
    std::shared_ptr<const foreverviewer::assets::Provider> files;
    std::atomic<std::uint64_t> reads{0u};
    bool released = false;
};

fvr_file_provider MakeCallbackProvider(CallbackFiles *files) {
    namespace fa = foreverviewer::assets;
    fvr_file_provider provider = FVR_INIT(fvr_file_provider);
    provider.user = files;
    provider.read = [](void *user, std::uint32_t area, const char *path, void *sink,
                       void (*write)(void *, const void *, std::size_t)) -> std::int32_t {
        auto &self = *static_cast<CallbackFiles *>(user);
        std::vector<std::uint8_t> bytes;
        if (!self.files->Read(static_cast<fa::Area>(area), path, &bytes)) return 0;
        ++self.reads;
        // In two pieces, as a streaming host would.
        const std::size_t half = bytes.size() / 2u;
        write(sink, bytes.data(), half);
        write(sink, bytes.data() + half, bytes.size() - half);
        return 1;
    };
    provider.list = [](void *user, std::uint32_t area, const char *directory, void *sink,
                       void (*add)(void *, const fvr_file_info *)) {
        auto &self = *static_cast<CallbackFiles *>(user);
        std::vector<fa::FileInfo> found;
        self.files->List(static_cast<fa::Area>(area), directory, &found);
        for (const fa::FileInfo &file : found) {
            const fvr_file_info info{sizeof(fvr_file_info), file.path.c_str(), file.size, file.stamp};
            add(sink, &info);
        }
    };
    provider.stat = [](void *user, std::uint32_t area, const char *path, fvr_file_info *info) -> std::int32_t {
        auto &self = *static_cast<CallbackFiles *>(user);
        const auto found = self.files->Stat(static_cast<fa::Area>(area), path);
        if (!found) return 0;
        info->byte_count = found->size;
        info->stamp = found->stamp;
        return 1;
    };
    provider.local_path = [](void *user, std::uint32_t area, const char *path, char *buffer,
                             std::size_t size) -> std::int32_t {
        auto &self = *static_cast<CallbackFiles *>(user);
        const std::string local = self.files->LocalPath(static_cast<fa::Area>(area), path).u8string();
        if (local.empty() || local.size() + 1u > size) return 0;
        std::memcpy(buffer, local.c_str(), local.size() + 1u);
        return 1;
    };
    provider.release = [](void *user) { static_cast<CallbackFiles *>(user)->released = true; };
    return provider;
}

// A binary semaphore the host signals with an empty submission.
VkSemaphore SignaledSemaphore(const fvr_vulkan_handles &handles, VkSemaphore semaphore = VK_NULL_HANDLE) {
    const auto device = static_cast<VkDevice>(handles.device);
    if (semaphore == VK_NULL_HANDLE) {
        VkSemaphoreCreateInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        vkCreateSemaphore(device, &info, nullptr, &semaphore);
    }
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.signalSemaphoreCount = 1u;
    submit.pSignalSemaphores = &semaphore;
    vkQueueSubmit(static_cast<VkQueue>(handles.queue), 1u, &submit, VK_NULL_HANDLE);
    return semaphore;
}

// Frames that fail while recording: one fails inside a pass and is aborted
// as fvr_render aborts it; one is left open altogether, as an exception out
// of other code would leave it, and the next fvr_render must abandon it.
// Each waits on a host semaphore once: the host signals both again after.
bool CheckAbort(fvr_context context, fvr_scene scene, fvr_target target, const fvr_view &view) {
    namespace api = foreverviewer::render_api;
    fvr_vulkan_handles handles = FVR_INIT(fvr_vulkan_handles);
    fvr_context_get_vulkan(context, &handles);
    fvk::Gpu &gpu = *context->gpu;
    const auto passOn = [&](fvr_target_t &t) {
        fvk::PassTarget pass;
        pass.colorCount = 1u;
        pass.colors[0] = &t.Image();
        gpu.SetTarget(pass);
        gpu.EnsurePass();
    };
    const VkSemaphore first = SignaledSemaphore(handles);
    fvr_submit submit = FVR_INIT(fvr_submit);
    submit.wait_semaphore = static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(first));
    api::BeginFrame(*target, submit);
    passOn(*target);
    api::AbortFrame(*target, submit);
    const bool afterAbort = fvr_render(scene, target, &view, nullptr) == FVR_OK;

    const VkSemaphore second = SignaledSemaphore(handles);
    gpu.BeginFrame();
    gpu.Vulkan().WaitOnNextSubmit(second, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
    passOn(*target);
    const bool afterStale = fvr_render(scene, target, &view, nullptr) == FVR_OK &&
                            fvr_render(scene, target, &view, nullptr) == FVR_OK;
    fvr_context_wait_idle(context);
    // Both were waited exactly once, so signalling them again is valid.
    SignaledSemaphore(handles, first);
    SignaledSemaphore(handles, second);
    vkQueueWaitIdle(static_cast<VkQueue>(handles.queue));
    vkDestroySemaphore(static_cast<VkDevice>(handles.device), first, nullptr);
    vkDestroySemaphore(static_cast<VkDevice>(handles.device), second, nullptr);
    std::printf("abort: frame after an aborted pass %s, after a stale frame %s\n", afterAbort ? "ok" : "FAILED",
                afterStale ? "ok" : "FAILED");
    return afterAbort && afterStale;
}

// The same frames through the C API (blocks scene), and a map's if asked.
int CFrames(const Arguments &arguments, std::vector<std::vector<unsigned char>> *frames,
            const fvr_host_vulkan *host = nullptr) {
    fvr_context_desc desc = FVR_INIT(fvr_context_desc);
    desc.host_vulkan = host;
    desc.packs_directory = arguments.packs.c_str();
    CallbackFiles callbackFiles;
    fvr_file_provider provider{};
    fvr_window_desc window{};
    void *windowHandle = nullptr;
    if (arguments.window) {
        if (!render_api_test::OpenWindow(arguments.width, arguments.height, &window, &windowHandle)) {
            std::fprintf(stderr, "window: none could be opened\n");
            return 1;
        }
        desc.window = &window;
    }
    if (arguments.provider) {
        namespace fa = foreverviewer::assets;
        fa::Install overrides;
        overrides.gameData = arguments.gameData;
        std::string error;
        const auto install = fa::FindInstall(arguments.packs, &error, &overrides);
        if (!install) {
            std::fprintf(stderr, "provider: %s\n", error.c_str());
            return 1;
        }
        callbackFiles.files = fa::OpenInstall(*install);
        provider = MakeCallbackProvider(&callbackFiles);
        desc.files = &provider;
        desc.packs_directory = nullptr;
    }
    desc.game_data_directory = arguments.gameData.empty() ? nullptr : arguments.gameData.c_str();
    desc.cache_directory = arguments.cache.empty() || arguments.background ? nullptr : arguments.cache.c_str();
    if (std::getenv("FOREVERVIEWER_VK_VALIDATION") != nullptr) desc.flags |= FVR_CONTEXT_VALIDATION;
    fvr_context context = nullptr;
    if (fvr_context_create(&desc, &context) != FVR_OK) {
        std::fprintf(stderr, "c api: context: %s\n", fvr_last_error());
        return 1;
    }
    fvr_vulkan_handles handles = FVR_INIT(fvr_vulkan_handles);
    fvr_context_get_vulkan(context, &handles);
    std::printf("c api: version %u.%u, device %s\n", fvr_version() >> 22, (fvr_version() >> 12) & 0x3ffu,
                handles.device_name);

    fvr_block block{sizeof(fvr_block), "StadiumRoadMain", 16u, 1u, 16u, 0u, 0u, FVR_BLOCK_GROUND};
    fvr_blocks_desc blocks = FVR_INIT(fvr_blocks_desc);
    blocks.flags = arguments.decoration ? 0u : FVR_SCENE_NO_DECORATION;
    blocks.name = "render-api-test";
    blocks.environment = FVR_ENVIRONMENT_STADIUM;
    blocks.vehicle = FVR_VEHICLE_STADIUM_CAR;
    blocks.mood = "Sunset";
    blocks.blocks = &block;
    blocks.block_count = 1u;
    blocks.light_map_atlas_limit = arguments.atlas;
    blocks.light_map_shadow_scale = arguments.shadowScale;
    // A skin changes the car, so frames then differ from embed.h's there.
    if (!arguments.skin.empty()) blocks.vehicle_skin = arguments.skin.c_str();
    // Baked in the background, without the cache so that a bake runs.
    if (arguments.background) blocks.flags |= FVR_SCENE_LIGHTING_IN_BACKGROUND;
    fvr_scene scene = nullptr;
    auto start = Clock::now();
    if (fvr_scene_load_blocks(context, &blocks, &scene) != FVR_OK) {
        std::fprintf(stderr, "c api: blocks: %s\n", fvr_last_error());
        fvr_context_destroy(context);
        return 1;
    }
    std::printf("c api: scene loaded in %.0f ms\n", Ms(start));
    fvr_target_desc targetDesc = FVR_INIT(fvr_target_desc);
    targetDesc.width = static_cast<std::uint32_t>(arguments.width);
    targetDesc.height = static_cast<std::uint32_t>(arguments.height);
    fvr_target target = nullptr;
    fvr_window_target_desc windowTarget = FVR_INIT(fvr_window_target_desc);
    windowTarget.width = targetDesc.width;
    windowTarget.height = targetDesc.height;
    windowTarget.flags = FVR_PRESENT_NO_VSYNC;
    if ((arguments.window ? fvr_target_create_window(context, &windowTarget, &target)
                          : fvr_target_create(context, &targetDesc, &target)) != FVR_OK) {
        std::fprintf(stderr, "c api: target: %s\n", fvr_last_error());
        fvr_context_destroy(context);
        return 1;
    }
    fvr_vehicle car = FVR_INIT(fvr_vehicle);
    car.position[0] = CarX;
    car.position[1] = CarY;
    car.position[2] = CarZ;
    car.rotation[3] = 1.0f;
    const std::size_t bytes = static_cast<std::size_t>(arguments.width) * arguments.height * 3u;
    if (arguments.background) {
        // Frames draw while the bake runs; the compared ones come after.
        std::printf("background: pending after load: %d\n", fvr_scene_lighting_pending(scene));
        const auto bakeStart = Clock::now();
        int drawn = 0;
        while (fvr_scene_lighting_pending(scene) != 0 && Ms(bakeStart) < 40000.0) {
            fvr_view view = FVR_INIT(fvr_view);
            const fvr_camera viewCamera = ToCamera(FrameCamera(0));
            view.camera = &viewCamera;
            view.time_seconds = FrameSeconds(0);
            view.vehicles = &car;
            view.vehicle_count = 1u;
            fvr_render(scene, target, &view, nullptr);
            ++drawn;
        }
        std::printf("background: %d frames drawn in %.0f ms until the light map was complete (pending %d)\n", drawn,
                    Ms(bakeStart), fvr_scene_lighting_pending(scene));
        // The renderer's own presentation state moved on with those frames;
        // a fresh scene from the finished cache is what embed.h shows.
    }
    for (int frame = 0; frame < arguments.frames; ++frame) {
        fvr_view view = FVR_INIT(fvr_view);
        const fvr_camera viewCamera = ToCamera(FrameCamera(frame));
        view.camera = &viewCamera;
        view.time_seconds = FrameSeconds(frame);
        view.vehicles = &car;
        view.vehicle_count = 1u;
        std::vector<unsigned char> rgb(bytes);
        if (arguments.window) render_api_test::PollWindow();
        if (fvr_render(scene, target, &view, nullptr) != FVR_OK ||
            fvr_target_read_pixels(target, FVR_FORMAT_RGB8, rgb.data(), rgb.size(), 0u) != FVR_OK) {
            std::fprintf(stderr, "c api: frame: %s\n", fvr_last_error());
            fvr_context_destroy(context);
            return 1;
        }
        frames->push_back(std::move(rgb));
    }
    int status = 0;
    if (arguments.hostImage) {
        fvr_view view = FVR_INIT(fvr_view);
        const fvr_camera viewCamera = ToCamera(FrameCamera(arguments.frames));
        view.camera = &viewCamera;
        view.time_seconds = FrameSeconds(arguments.frames);
        view.vehicles = &car;
        view.vehicle_count = 1u;
        if (!CheckHostImage(context, scene, view, targetDesc.width, targetDesc.height)) status = 1;
    }
    if (arguments.abort) {
        fvr_view view = FVR_INIT(fvr_view);
        const fvr_camera viewCamera = ToCamera(FrameCamera(arguments.frames));
        view.camera = &viewCamera;
        view.time_seconds = FrameSeconds(arguments.frames);
        view.vehicles = &car;
        view.vehicle_count = 1u;
        if (!CheckAbort(context, scene, target, view)) status = 1;
    }
    if (arguments.shared) {
        fvr_view view = FVR_INIT(fvr_view);
        const fvr_camera viewCamera = ToCamera(FrameCamera(arguments.frames));
        view.camera = &viewCamera;
        view.time_seconds = FrameSeconds(arguments.frames);
        view.vehicles = &car;
        view.vehicle_count = 1u;
        if (!CheckShared(context, scene, view, targetDesc.width, targetDesc.height)) status = 1;
    }
    fvr_scene_destroy(scene);

    if (!arguments.map.empty()) {
        // A map, through the C++ wrapper.
        fvr::Context wrapped(context);
        fvr_map_desc map = FVR_INIT(fvr_map_desc);
        map.path = arguments.map.c_str();
        start = Clock::now();
        fvr::Scene mapScene = fvr::Scene::LoadMap(wrapped, map);
        if (!mapScene) {
            std::fprintf(stderr, "c api: map: %s\n", fvr_last_error());
            wrapped.Release();
            fvr_context_destroy(context);
            return 1;
        }
        const fvr_scene_info info = mapScene.Info();
        std::printf("c api: map \"%s\" by %s (%s, %s) loaded in %.0f ms\n", info.name, info.author,
                    info.uid, info.mood, Ms(start));
        fvr_vehicle mapCar = FVR_INIT(fvr_vehicle);
        std::copy_n(info.start_position, 3, mapCar.position);
        std::copy_n(info.start_rotation, 4, mapCar.rotation);
        // Behind and above the start, looking along the car's heading.
        const float *q = info.start_rotation;
        const float forward[3] = {2.0f * (q[0] * q[2] + q[3] * q[1]), 2.0f * (q[1] * q[2] - q[3] * q[0]),
                                  1.0f - 2.0f * (q[0] * q[0] + q[1] * q[1])};
        for (int frame = 0; frame < arguments.frames; ++frame) {
            fvr_view view = FVR_INIT(fvr_view);
            fvr_camera mapCamera = FVR_INIT(fvr_camera);
            for (int axis = 0; axis < 3; ++axis) {
                mapCamera.position[axis] = info.start_position[axis] - 7.0f * forward[axis];
                mapCamera.target[axis] = info.start_position[axis] + 4.0f * forward[axis];
            }
            mapCamera.position[1] += 2.5f;
            view.camera = &mapCamera;
            view.time_seconds = FrameSeconds(frame);
            view.vehicles = &mapCar;
            view.vehicle_count = 1u;
            std::vector<unsigned char> rgb(bytes);
            const auto frameStart = Clock::now();
            if (!mapScene.Render(target, view) ||
                fvr_target_read_pixels(target, FVR_FORMAT_RGB8, rgb.data(), rgb.size(), 0u) != FVR_OK) {
                std::fprintf(stderr, "c api: map frame: %s\n", fvr_last_error());
                status = 1;
                break;
            }
            std::size_t lit = 0u;
            for (const unsigned char value : rgb) lit += value > 8u ? 1u : 0u;
            std::printf("c api: map frame %d: %.1f ms, %.0f%% lit\n", frame, Ms(frameStart),
                        100.0 * static_cast<double>(lit) / static_cast<double>(rgb.size()));
            if (lit == 0u) status = 1;
            if (!arguments.dump.empty()) {
                WritePpm(arguments.dump + "/map-" + std::to_string(frame) + ".ppm", rgb, arguments.width,
                         arguments.height);
            }
        }
        wrapped.Release();
    }
    fvr_context_destroy(context);
    if (windowHandle != nullptr) {
        std::printf("window: %d frames presented\n", arguments.frames);
        render_api_test::CloseWindow(windowHandle);
    }
    if (arguments.provider) {
        std::printf("provider: %llu files read through callbacks, released: %s\n",
                    static_cast<unsigned long long>(callbackFiles.reads.load()),
                    callbackFiles.released ? "yes" : "no");
        if (callbackFiles.reads == 0u || !callbackFiles.released) status = 1;
    }
    return status;
}

// A race through the C race layer and through embed.h: the same controls,
// the same frames.
constexpr double RaceClockMs[] = {0.0, 2600.0, 3600.0, 4100.0, 5100.0};

std::vector<fe::ControlEvent> RaceControls() {
    return {{0, fe::Control::Accelerate, 1}, {1000, fe::Control::Steer, -40000}, {1800, fe::Control::Steer, 0}};
}

double RaceTicks(double clockMs) { return std::max(0.0, clockMs - 2600.0) / 10.0; }

bool EmbedRaceFrames(const Arguments &arguments, std::vector<std::vector<unsigned char>> *frames) {
    std::unique_ptr<fvk::Device> device;
    std::unique_ptr<fvk::Context> context;
    std::unique_ptr<fvk::Gpu> gpu;
    try {
        device = std::make_unique<fvk::Device>(fvk::DeviceOptions{});
        context = std::make_unique<fvk::Context>(*device, foreverviewer::Renderer::RecordingThreads());
        gpu = std::make_unique<fvk::Gpu>(*context);
    } catch (const std::exception &failure) {
        std::fprintf(stderr, "embed race: no device: %s\n", failure.what());
        return false;
    }
    fvk::ImageDesc colorDesc;
    colorDesc.width = static_cast<std::uint32_t>(arguments.width);
    colorDesc.height = static_cast<std::uint32_t>(arguments.height);
    colorDesc.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    const fvk::TextureId color = gpu->CreateTexture(colorDesc, "embed race target");
    fe::Options options;
    options.packDirectory = arguments.packs;
    options.gameDataDirectory = arguments.gameData;
    options.cacheDirectory = arguments.cache;
    options.gpu = gpu.get();
    std::ifstream file(arguments.race, std::ios::binary);
    const std::vector<std::uint8_t> challenge{std::istreambuf_iterator<char>(file), {}};
    std::string error;
    auto race = fe::Race::Create(options, challenge, &error);
    auto renderer = race ? fe::Renderer::Create(options, &error) : nullptr;
    if (!race || !renderer || !race->SetControls(RaceControls(), &error) || !renderer->LoadRace(*race, &error)) {
        std::fprintf(stderr, "embed race: %s\n", error.c_str());
        return false;
    }
    {
        // Overlays, built the same way through both APIs.
        const fe::RaceState &start = race->State();
        const fe::Vec3 ahead{start.position.x, start.position.y, start.position.z + 12.0f};
        renderer->HoldRaceGhost(fe::GhostPose{{start.position.x + 4.0f, start.position.y, start.position.z},
                                              start.rotation, 1.0f});
        fe::RaceRoute route;
        for (int point = 0; point < 40; ++point) {
            fe::RacePathPoint p;
            p.position = {start.position.x, start.position.y - 0.2f, start.position.z + 0.5f * point};
            p.rotation = start.rotation;
            p.motion = point < 20 ? fe::RacePathPoint::Motion::Ground : fe::RacePathPoint::Motion::Sliding;
            p.ring = point == 30;
            route.points.push_back(p);
        }
        renderer->SetRaceRoutes({route});
        fe::HologramMesh mesh;
        mesh.vertices = {{{-1.0f, 0.0f, 0.0f}}, {{1.0f, 0.0f, 0.0f}}, {{0.0f, 2.0f, 0.0f}}};
        mesh.indices = {0u, 1u, 2u};
        fe::Hologram hologram;
        hologram.mesh = renderer->CreateHologramMesh(mesh);
        hologram.position = ahead;
        hologram.color = {{0.2f, 0.8f, 1.0f, 0.8f}};
        hologram.look = fe::Hologram::Look::Panel;
        renderer->SetRaceHolograms({hologram});
    }
    for (const double clockMs : RaceClockMs) {
        const auto ticks = static_cast<std::uint32_t>(RaceTicks(clockMs));
        if (ticks > race->State().timeMs / 10u) race->Step(ticks - race->State().timeMs / 10u, &error);
        fe::RaceFrame frame;
        frame.clockMs = clockMs;
        frame.tickBlend = 0.0f;
        frame.hud = true;
        frame.interfaceTimeMs = static_cast<std::int64_t>(clockMs);
        const auto &car = fe::RaceTestAccess::Car(*race);
        std::printf("embed race: %.0f ms: steer %.2f, front left wheel X axis %.3f %.3f %.3f, surface %u\n",
                    clockMs, race->State().steer, car.wheelVisuals[0].surfaceRotation.basisX.x,
                    car.wheelVisuals[0].surfaceRotation.basisX.y, car.wheelVisuals[0].surfaceRotation.basisX.z,
                    car.wheelVisuals[0].contactMaterialId);
        gpu->BeginFrame();
        renderer->RenderRace(frame, {&gpu->ImageOf(color), arguments.width, arguments.height});
        gpu->EndFrame();
        std::vector<unsigned char> rgb;
        int width = 0, height = 0;
        if (!renderer->ReadPixels(&rgb, &width, &height, &error)) return false;
        frames->push_back(std::move(rgb));
    }
    renderer.reset();
    context->Drain();
    gpu->DestroyTexture(color);
    return true;
}

bool CRaceFrames(const Arguments &arguments, std::vector<std::vector<unsigned char>> *frames) {
    fvr_context_desc desc = FVR_INIT(fvr_context_desc);
    desc.packs_directory = arguments.packs.c_str();
    desc.game_data_directory = arguments.gameData.empty() ? nullptr : arguments.gameData.c_str();
    desc.cache_directory = arguments.cache.empty() ? nullptr : arguments.cache.c_str();
    fvr::Context context = fvr::Context::Create(desc);
    fvr_map_desc map = FVR_INIT(fvr_map_desc);
    map.path = arguments.race.c_str();
    fvr_race race = nullptr;
    if (!context || fvr_race_create(context.Get(), &map, &race) != FVR_OK) {
        std::fprintf(stderr, "c race: %s\n", fvr_last_error());
        return false;
    }
    std::vector<fvr_control_event> controls;
    for (const fe::ControlEvent &event : RaceControls()) {
        controls.push_back({sizeof(fvr_control_event), event.timeMs, static_cast<std::uint32_t>(event.control),
                            event.value});
    }
    fvr_race_set_controls(race, controls.data(), static_cast<std::uint32_t>(controls.size()));
    {
        fvr_race_state start = FVR_INIT(fvr_race_state);
        fvr_race_get_state(race, &start);
        fvr_ghost_pose ghost{sizeof(fvr_ghost_pose),
                             {start.position[0] + 4.0f, start.position[1], start.position[2]},
                             {start.rotation[0], start.rotation[1], start.rotation[2], start.rotation[3]},
                             1.0f};
        fvr_race_hold_ghost(race, &ghost);
        std::vector<fvr_route_point> points;
        for (int point = 0; point < 40; ++point) {
            fvr_route_point p = FVR_INIT(fvr_route_point);
            p.position[0] = start.position[0];
            p.position[1] = start.position[1] - 0.2f;
            p.position[2] = start.position[2] + 0.5f * point;
            std::copy_n(start.rotation, 4, p.rotation);
            p.motion = point < 20 ? FVR_MOTION_GROUND : FVR_MOTION_SLIDING;
            p.flags = point == 30 ? FVR_ROUTE_POINT_RING : 0u;
            points.push_back(p);
        }
        fvr_route route{sizeof(fvr_route), points.data(), static_cast<std::uint32_t>(points.size()), FVR_ROUTE_LIVE,
                        {1.0f, 1.0f, 1.0f}};
        fvr_race_set_routes(race, &route, 1u);
        constexpr std::uint32_t V = sizeof(fvr_hologram_vertex);
        const fvr_hologram_vertex vertices[3] = {{V, {-1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, 0.0f, 0.0f},
                                                 {V, {1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, 0.0f, 0.0f},
                                                 {V, {0.0f, 2.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, 0.0f, 0.0f}};
        const std::uint32_t indices[3] = {0u, 1u, 2u};
        fvr_hologram hologram = FVR_INIT(fvr_hologram);
        if (fvr_race_create_hologram_mesh(race, vertices, 3u, indices, 3u, &hologram.mesh) != FVR_OK) {
            std::fprintf(stderr, "c race: hologram: %s\n", fvr_last_error());
            return false;
        }
        hologram.position[0] = start.position[0];
        hologram.position[1] = start.position[1];
        hologram.position[2] = start.position[2] + 12.0f;
        const float color[4] = {0.2f, 0.8f, 1.0f, 0.8f};
        std::copy_n(color, 4, hologram.color);
        hologram.look = FVR_HOLOGRAM_PANEL;
        fvr_race_set_holograms(race, &hologram, 1u);
    }
    fvr::Target target = fvr::Target::Create(context, static_cast<std::uint32_t>(arguments.width),
                                             static_cast<std::uint32_t>(arguments.height));
    for (const double clockMs : RaceClockMs) {
        fvr_race_state state = FVR_INIT(fvr_race_state);
        fvr_race_get_state(race, &state);
        const auto ticks = static_cast<std::uint32_t>(RaceTicks(clockMs));
        if (ticks > state.time_ms / 10u) fvr_race_step(race, ticks - state.time_ms / 10u);
        fvr_race_view view = FVR_INIT(fvr_race_view);
        view.flags = FVR_RACE_VIEW_HUD | FVR_RACE_VIEW_INTERFACE_TIME;
        view.clock_ms = clockMs;
        view.interface_time_ms = static_cast<std::int64_t>(clockMs);
        std::vector<unsigned char> rgb;
        if (fvr_race_render(race, target.Get(), &view, nullptr) != FVR_OK ||
            !target.ReadPixels(&rgb, static_cast<std::uint32_t>(arguments.width),
                               static_cast<std::uint32_t>(arguments.height), FVR_FORMAT_RGB8)) {
            std::fprintf(stderr, "c race: frame: %s\n", fvr_last_error());
            return false;
        }
        fvr_race_get_state(race, &state);
        float pixel[2] = {-1.0f, -1.0f};
        fvr_race_project(race, state.position, pixel);
        std::printf("c race: %.0f ms: car at %.1f %.1f %.1f (pixel %.0f %.0f), %.1f m/s, steer %.2f\n", clockMs,
                    state.position[0], state.position[1], state.position[2], pixel[0], pixel[1],
                    state.forward_speed, state.steer);
        frames->push_back(std::move(rgb));
    }
    fvr_race_destroy(race);
    return true;
}

int Compare(const char *what, const std::vector<std::vector<unsigned char>> &a,
            const std::vector<std::vector<unsigned char>> &b, const Arguments &arguments) {
    if (a.size() != b.size()) {
        std::printf("%s: %zu vs %zu frames\n", what, a.size(), b.size());
        return 1;
    }
    int failures = 0;
    for (std::size_t frame = 0u; frame < a.size(); ++frame) {
        std::size_t differing = 0u;
        int maxDifference = 0;
        for (std::size_t index = 0u; index < std::min(a[frame].size(), b[frame].size()); ++index) {
            const int difference = std::abs(static_cast<int>(a[frame][index]) - static_cast<int>(b[frame][index]));
            differing += difference != 0 ? 1u : 0u;
            maxDifference = std::max(maxDifference, difference);
        }
        const bool same = a[frame].size() == b[frame].size() && differing == 0u;
        std::printf("%s frame %zu: %s (%zu bytes differ, max %d)\n", what, frame, same ? "identical" : "DIFFERENT",
                    differing, maxDifference);
        failures += same ? 0 : 1;
        if (!arguments.dump.empty()) {
            const std::string stem = arguments.dump + "/" + what + "-";
            WritePpm(stem + "embed-" + std::to_string(frame) + ".ppm", a[frame], arguments.width, arguments.height);
            WritePpm(stem + "c-" + std::to_string(frame) + ".ppm", b[frame], arguments.width, arguments.height);
        }
    }
    return failures;
}

}  // namespace

int main(int argc, char **argv) {
    Arguments arguments;
    if (!Parse(argc, argv, &arguments)) {
        std::fprintf(stderr,
                     "usage: %s --packs DIR [--game-data DIR] [--cache DIR] [--width W] [--height H] "
                     "[--frames N] [--map MAP] [--dump DIR]\n",
                     argv[0]);
        return 2;
    }
    if (!arguments.race.empty()) {
        std::vector<std::vector<unsigned char>> embedFrames, cFrames;
        if (!EmbedRaceFrames(arguments, &embedFrames) || !CRaceFrames(arguments, &cFrames)) return 1;
        const int failures = Compare("race", embedFrames, cFrames, arguments);
        std::printf("%s\n", failures == 0 ? "PASS" : "FAIL");
        return failures == 0 ? 0 : 1;
    }
    std::vector<std::vector<unsigned char>> embedFrames, cFrames;
    if (!EmbedFrames(arguments, &embedFrames)) return 1;
    HostDevice host;
    if (arguments.hostDevice && !MakeHostDevice(&host)) {
        std::printf("FAIL: no host device\n");
        return 1;
    }
    const int status = CFrames(arguments, &cFrames, arguments.hostDevice ? &host.host : nullptr);
    const int failures = Compare("scene", embedFrames, cFrames, arguments);
    std::printf("%s\n", failures == 0 && status == 0 ? "PASS" : "FAIL");
    return failures == 0 && status == 0 ? 0 : 1;
}
