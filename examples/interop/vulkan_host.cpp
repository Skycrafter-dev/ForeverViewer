// A Vulkan host that shares its device with ForeverViewer: the host makes the
// instance, device and queue (enabling what vk::Requirements lists), the
// renderer draws a replay into an image the host made, and the host blits
// it to its window's swapchain upside down (the renderer keeps GL's
// bottom-up rows). Both submit to the same queue, so ordering needs no
// semaphores: the host's barrier waits for the renderer's frame.
//
//   foreverviewer-example-vulkan-host --packs DIR [--game-data DIR] [--cache DIR]
//       [--frames N] [--headless OUT.ppm] REPLAY[::CHALLENGE]
//
// --headless renders without a window and writes the last frame, as the
// host's own image holds it after the flip, to OUT.ppm.

#define GLFW_INCLUDE_VULKAN
#include <GLFW/glfw3.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include <foreverviewer/embed.h>

#include "app/viewer/renderer.h"
#include "app/vk/gpu.h"

namespace fe = foreverviewer::embed;
namespace vk = foreverviewer::vk;

namespace {

void Check(VkResult result, const char *what) {
    if (result != VK_SUCCESS) throw std::runtime_error(std::string(what) + " failed: " + std::to_string(result));
}

bool ReadFile(const std::filesystem::path &path, std::vector<std::uint8_t> *bytes) {
    std::ifstream file(path, std::ios::binary);
    if (!file) return false;
    bytes->assign(std::istreambuf_iterator<char>(file), {});
    return true;
}

// The host's own device: any Vulkan app's setup, plus the renderer's needs.
struct HostVulkan {
    VkInstance instance = VK_NULL_HANDLE;
    VkPhysicalDevice physical = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    std::uint32_t family = 0u;
    std::uint32_t apiVersion = VK_API_VERSION_1_3;
    VkSurfaceKHR surface = VK_NULL_HANDLE;

    void Create(GLFWwindow *window) {
        std::vector<const char *> extensions;
        if (window != nullptr) {
            std::uint32_t count = 0u;
            const char **names = glfwGetRequiredInstanceExtensions(&count);
            extensions.assign(names, names + count);
        }
        std::uint32_t loader = VK_API_VERSION_1_0;
        vkEnumerateInstanceVersion(&loader);
        apiVersion = loader >= VK_API_VERSION_1_3 ? VK_API_VERSION_1_3 : VK_API_VERSION_1_2;
        VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
        app.pApplicationName = "ForeverViewer Vulkan host example";
        app.apiVersion = apiVersion;
        VkInstanceCreateInfo info{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
        info.pApplicationInfo = &app;
        info.enabledExtensionCount = static_cast<std::uint32_t>(extensions.size());
        info.ppEnabledExtensionNames = extensions.data();
        Check(vkCreateInstance(&info, nullptr, &instance), "vkCreateInstance");
        if (window != nullptr) Check(glfwCreateWindowSurface(instance, window, nullptr, &surface), "surface");

        std::uint32_t count = 0u;
        vkEnumeratePhysicalDevices(instance, &count, nullptr);
        std::vector<VkPhysicalDevice> devices(count);
        vkEnumeratePhysicalDevices(instance, &count, devices.data());
        for (VkPhysicalDevice candidate : devices) {
            VkPhysicalDeviceProperties properties{};
            vkGetPhysicalDeviceProperties(candidate, &properties);
            if (properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU && physical != VK_NULL_HANDLE) continue;
            physical = candidate;
            if (properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) break;
        }
        std::uint32_t familyCount = 0u;
        vkGetPhysicalDeviceQueueFamilyProperties(physical, &familyCount, nullptr);
        std::vector<VkQueueFamilyProperties> families(familyCount);
        vkGetPhysicalDeviceQueueFamilyProperties(physical, &familyCount, families.data());
        for (family = 0u; family < familyCount; ++family) {
            VkBool32 presents = VK_TRUE;
            if (surface != VK_NULL_HANDLE) vkGetPhysicalDeviceSurfaceSupportKHR(physical, family, surface, &presents);
            if ((families[family].queueFlags & VK_QUEUE_GRAPHICS_BIT) && presents) break;
        }

        // What the renderer needs, merged with the host's own (here: only
        // the swapchain, which the requirements add when asked).
        const std::unique_ptr<vk::DeviceRequirements> required =
                vk::Requirements(physical, apiVersion, surface != VK_NULL_HANDLE);
        const float priority = 1.0f;
        VkDeviceQueueCreateInfo queueInfo{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
        queueInfo.queueFamilyIndex = family;
        queueInfo.queueCount = 1u;
        queueInfo.pQueuePriorities = &priority;
        VkDeviceCreateInfo deviceInfo{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
        deviceInfo.pNext = &required->features2;
        deviceInfo.queueCreateInfoCount = 1u;
        deviceInfo.pQueueCreateInfos = &queueInfo;
        deviceInfo.enabledExtensionCount = static_cast<std::uint32_t>(required->deviceExtensions.size());
        deviceInfo.ppEnabledExtensionNames = required->deviceExtensions.data();
        Check(vkCreateDevice(physical, &deviceInfo, nullptr, &device), "vkCreateDevice");
        vkGetDeviceQueue(device, family, 0u, &queue);
    }

    std::uint32_t MemoryType(std::uint32_t bits, VkMemoryPropertyFlags flags) const {
        VkPhysicalDeviceMemoryProperties memory{};
        vkGetPhysicalDeviceMemoryProperties(physical, &memory);
        for (std::uint32_t index = 0u; index < memory.memoryTypeCount; ++index) {
            if ((bits & (1u << index)) && (memory.memoryTypes[index].propertyFlags & flags) == flags) return index;
        }
        throw std::runtime_error("no memory type");
    }
};

// An image the host makes and owns, with its memory.
struct HostImage {
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;

    void Create(HostVulkan &host, std::uint32_t width, std::uint32_t height, VkImageUsageFlags usage) {
        VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        info.imageType = VK_IMAGE_TYPE_2D;
        info.format = VK_FORMAT_R8G8B8A8_UNORM;
        info.extent = {width, height, 1u};
        info.mipLevels = info.arrayLayers = 1u;
        info.samples = VK_SAMPLE_COUNT_1_BIT;
        info.tiling = VK_IMAGE_TILING_OPTIMAL;
        info.usage = usage;
        Check(vkCreateImage(host.device, &info, nullptr, &image), "vkCreateImage");
        VkMemoryRequirements requirements{};
        vkGetImageMemoryRequirements(host.device, image, &requirements);
        VkMemoryAllocateInfo allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        allocate.allocationSize = requirements.size;
        allocate.memoryTypeIndex = host.MemoryType(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        Check(vkAllocateMemory(host.device, &allocate, nullptr, &memory), "vkAllocateMemory");
        Check(vkBindImageMemory(host.device, image, memory, 0u), "vkBindImageMemory");
    }
    void Destroy(HostVulkan &host) {
        vkDestroyImage(host.device, image, nullptr);
        vkFreeMemory(host.device, memory, nullptr);
    }
};

void Barrier(VkCommandBuffer commands, VkImage image, VkImageLayout from, VkImageLayout to,
             VkPipelineStageFlags sourceStage, VkAccessFlags sourceAccess, VkPipelineStageFlags destinationStage,
             VkAccessFlags destinationAccess) {
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.image = image;
    barrier.oldLayout = from;
    barrier.newLayout = to;
    barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.srcAccessMask = sourceAccess;
    barrier.dstAccessMask = destinationAccess;
    barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u};
    vkCmdPipelineBarrier(commands, sourceStage, destinationStage, 0u, 0u, nullptr, 0u, nullptr, 1u, &barrier);
}

}  // namespace

int main(int argc, char **argv) {
    fe::Options options;
    std::string replayArgument, headless;
    int frames = 0;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--packs" && i + 1 < argc) options.packDirectory = argv[++i];
        else if (arg == "--game-data" && i + 1 < argc) options.gameDataDirectory = argv[++i];
        else if (arg == "--cache" && i + 1 < argc) options.cacheDirectory = argv[++i];
        else if (arg == "--frames" && i + 1 < argc) frames = std::atoi(argv[++i]);
        else if (arg == "--headless" && i + 1 < argc) headless = argv[++i];
        else replayArgument = arg;
    }
    if (options.packDirectory.empty() || replayArgument.empty()) {
        std::fprintf(stderr, "usage: %s --packs DIR [--frames N] [--headless OUT.ppm] REPLAY\n", argv[0]);
        return 2;
    }
    std::uint32_t width = 1280u, height = 720u;
    GLFWwindow *window = nullptr;
    if (headless.empty()) {
        if (glfwInit() != GLFW_TRUE) return 1;
        glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
        glfwWindowHint(GLFW_RESIZABLE, GLFW_FALSE);
        window = glfwCreateWindow(static_cast<int>(width), static_cast<int>(height), "ForeverViewer in Vulkan",
                                  nullptr, nullptr);
        if (window == nullptr) return 1;
    } else if (frames == 0) {
        frames = 120;
    }

    try {
        HostVulkan host;
        host.Create(window);
        HostImage target, output;
        // The renderer's objects live in this scope, ended before the host
        // destroys its images and device.
        {
            // The renderer on the host's device.
            vk::DeviceOptions deviceOptions;
            vk::HostDevice shared;
            shared.instance = host.instance;
            shared.physical = host.physical;
            shared.device = host.device;
            shared.apiVersion = host.apiVersion;
            shared.queueFamily = host.family;
            shared.queueIndex = 0u;
            deviceOptions.host = shared;
            vk::Device device(deviceOptions);
            vk::Context context(device, foreverviewer::Renderer::RecordingThreads());
            vk::Gpu gpu(context);
            options.gpu = &gpu;

            // The host's image the renderer draws into, wrapped for the renderer.
            target.Create(host, width, height,
                          VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                                  VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
            vk::ImageDesc desc;
            desc.width = width;
            desc.height = height;
            desc.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                    VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
            vk::Image wrapped(device, target.image, desc, VK_IMAGE_LAYOUT_UNDEFINED, "host target");

            // The host's presentation: a swapchain, or an image read back at the end.
            VkSwapchainKHR swapchain = VK_NULL_HANDLE;
            std::vector<VkImage> swapImages;
            if (window != nullptr) {
                VkSurfaceCapabilitiesKHR caps{};
                vkGetPhysicalDeviceSurfaceCapabilitiesKHR(host.physical, host.surface, &caps);
                VkSwapchainCreateInfoKHR info{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
                info.surface = host.surface;
                info.minImageCount = std::max(2u, caps.minImageCount);
                info.imageFormat = VK_FORMAT_B8G8R8A8_UNORM;
                info.imageColorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
                info.imageExtent = {width, height};
                info.imageArrayLayers = 1u;
                info.imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT;
                info.preTransform = caps.currentTransform;
                info.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
                info.presentMode = VK_PRESENT_MODE_FIFO_KHR;
                info.clipped = VK_TRUE;
                Check(vkCreateSwapchainKHR(host.device, &info, nullptr, &swapchain), "swapchain");
                std::uint32_t count = 0u;
                vkGetSwapchainImagesKHR(host.device, swapchain, &count, nullptr);
                swapImages.resize(count);
                vkGetSwapchainImagesKHR(host.device, swapchain, &count, swapImages.data());
            } else {
                output.Create(host, width, height, VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
            }

            // The host's own commands and sync, as any Vulkan app has them.
            VkCommandPool pool = VK_NULL_HANDLE;
            VkCommandPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
            poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
            poolInfo.queueFamilyIndex = host.family;
            Check(vkCreateCommandPool(host.device, &poolInfo, nullptr, &pool), "pool");
            VkCommandBuffer commands = VK_NULL_HANDLE;
            VkCommandBufferAllocateInfo allocate{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
            allocate.commandPool = pool;
            allocate.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
            allocate.commandBufferCount = 1u;
            Check(vkAllocateCommandBuffers(host.device, &allocate, &commands), "commands");
            VkFence done = VK_NULL_HANDLE;
            VkFenceCreateInfo fenceInfo{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
            fenceInfo.flags = VK_FENCE_CREATE_SIGNALED_BIT;
            Check(vkCreateFence(host.device, &fenceInfo, nullptr, &done), "fence");
            VkSemaphore acquired = VK_NULL_HANDLE, presentable = VK_NULL_HANDLE;
            VkSemaphoreCreateInfo semaphoreInfo{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
            Check(vkCreateSemaphore(host.device, &semaphoreInfo, nullptr, &acquired), "semaphore");
            Check(vkCreateSemaphore(host.device, &semaphoreInfo, nullptr, &presentable), "semaphore");

            // The track.
            const std::size_t separator = replayArgument.find("::");
            const std::filesystem::path replayFile = std::filesystem::u8path(replayArgument.substr(0, separator));
            std::string stem = replayFile.filename().u8string();
            stem = stem.substr(0, stem.find('.'));
            const std::filesystem::path challengeFile = separator != std::string::npos
                    ? std::filesystem::u8path(replayArgument.substr(separator + 2u))
                    : replayFile.parent_path() / std::filesystem::u8path(stem + ".Challenge.Gbx");
            std::vector<std::uint8_t> replay, challenge;
            if (!ReadFile(replayFile, &replay) || !ReadFile(challengeFile, &challenge)) {
                std::fprintf(stderr, "replay or challenge unreadable\n");
                return 1;
            }
            std::string error;
            fe::ReplayRun run;
            if (!fe::ReadReplay(options, replay, &run, &error)) run.controls = {{0, fe::Control::Accelerate, 1}};
            auto race = fe::Race::Create(options, challenge, &error);
            auto renderer = race ? fe::Renderer::Create(options, &error) : nullptr;
            if (!race || !race->SetControls(run.controls, &error) || !renderer || !renderer->LoadRace(*race, &error)) {
                std::fprintf(stderr, "load: %s\n", error.c_str());
                return 1;
            }

            const auto start = std::chrono::steady_clock::now();
            for (int frame = 0; frames == 0 || frame < frames; ++frame) {
                if (window != nullptr) {
                    glfwPollEvents();
                    if (glfwWindowShouldClose(window)) break;
                }
                const double clockMs = headless.empty()
                        ? std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count()
                        : frame * (1000.0 / 60.0);
                const double raceMs = std::max(0.0, clockMs - 2600.0);
                const auto tick = static_cast<std::uint32_t>(raceMs / 10.0);
                if (race->State().timeMs / 10u < tick) race->Step(tick - race->State().timeMs / 10u, &error);
                fe::RaceFrame view;
                view.clockMs = clockMs;
                view.tickBlend = static_cast<float>((raceMs - tick * 10.0) / 10.0);

                // The renderer's frame, on the shared queue.
                gpu.BeginFrame();
                renderer->RenderRace(view, {&wrapped, static_cast<int>(width), static_cast<int>(height)});
                gpu.EndFrame();
                const VkImageLayout rendered = wrapped.Layout();

                // The host's frame after it, on the same queue.
                Check(vkWaitForFences(host.device, 1u, &done, VK_TRUE, UINT64_MAX), "wait");
                std::uint32_t index = 0u;
                if (swapchain != VK_NULL_HANDLE) {
                    Check(vkAcquireNextImageKHR(host.device, swapchain, UINT64_MAX, acquired, VK_NULL_HANDLE, &index),
                          "acquire");
                }
                Check(vkResetFences(host.device, 1u, &done), "reset");
                VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
                begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
                Check(vkBeginCommandBuffer(commands, &begin), "begin");
                const VkImage destination = swapchain != VK_NULL_HANDLE ? swapImages[index] : output.image;
                // Waits for the renderer's writes, whatever pass or copy made them.
                Barrier(commands, target.image, rendered, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                        VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_ACCESS_MEMORY_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                        VK_ACCESS_TRANSFER_READ_BIT);
                Barrier(commands, destination, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                        VK_PIPELINE_STAGE_TRANSFER_BIT, 0u, VK_PIPELINE_STAGE_TRANSFER_BIT,
                        VK_ACCESS_TRANSFER_WRITE_BIT);
                VkImageBlit region{};
                region.srcSubresource = region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u};
                region.srcOffsets[0] = {0, static_cast<std::int32_t>(height), 0};  // bottom-up rows: flip
                region.srcOffsets[1] = {static_cast<std::int32_t>(width), 0, 1};
                region.dstOffsets[1] = {static_cast<std::int32_t>(width), static_cast<std::int32_t>(height), 1};
                vkCmdBlitImage(commands, target.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, destination,
                               VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1u, &region, VK_FILTER_NEAREST);
                Barrier(commands, destination, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                        swapchain != VK_NULL_HANDLE ? VK_IMAGE_LAYOUT_PRESENT_SRC_KHR
                                                    : VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                        VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
                        VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0u);
                Check(vkEndCommandBuffer(commands), "end");
                // The renderer tracks the layout its next frame starts from.
                wrapped.AssumeLayout(VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
                VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
                const VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
                if (swapchain != VK_NULL_HANDLE) {
                    submit.waitSemaphoreCount = 1u;
                    submit.pWaitSemaphores = &acquired;
                    submit.pWaitDstStageMask = &waitStage;
                    submit.signalSemaphoreCount = 1u;
                    submit.pSignalSemaphores = &presentable;
                }
                submit.commandBufferCount = 1u;
                submit.pCommandBuffers = &commands;
                // One thread drives both here; a host submitting from other
                // threads gives HostDevice::lockQueue/unlockQueue instead.
                Check(vkQueueSubmit(host.queue, 1u, &submit, done), "submit");
                if (swapchain != VK_NULL_HANDLE) {
                    VkPresentInfoKHR present{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
                    present.waitSemaphoreCount = 1u;
                    present.pWaitSemaphores = &presentable;
                    present.swapchainCount = 1u;
                    present.pSwapchains = &swapchain;
                    present.pImageIndices = &index;
                    vkQueuePresentKHR(host.queue, &present);
                }
            }
            vkQueueWaitIdle(host.queue);

            if (!headless.empty()) {
                // The host's image after the flip, top row first, as a PPM.
                vk::ImageDesc outDesc = desc;
                outDesc.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
                vk::Image outWrapped(device, output.image, outDesc, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
                const std::vector<std::byte> texels = gpu.Read(outWrapped, 0u, 0u, 0, 0, width, height);
                std::ofstream out(headless, std::ios::binary);
                out << "P6\n" << width << ' ' << height << "\n255\n";
                for (std::size_t texel = 0u; texel < static_cast<std::size_t>(width) * height; ++texel) {
                    out.write(reinterpret_cast<const char *>(texels.data()) + texel * 4u, 3);
                }
                std::printf("wrote %s (%d frames, validation errors %u)\n", headless.c_str(), frames,
                            device.ValidationErrors());
            }
            renderer.reset();
            race.reset();
            gpu.Vulkan().Drain();
            vkDestroySemaphore(host.device, acquired, nullptr);
            vkDestroySemaphore(host.device, presentable, nullptr);
            vkDestroyFence(host.device, done, nullptr);
            vkDestroyCommandPool(host.device, pool, nullptr);
            if (swapchain != VK_NULL_HANDLE) vkDestroySwapchainKHR(host.device, swapchain, nullptr);
        }
        if (output.image != VK_NULL_HANDLE) output.Destroy(host);
        target.Destroy(host);
        vkDestroyDevice(host.device, nullptr);
        if (host.surface != VK_NULL_HANDLE) vkDestroySurfaceKHR(host.instance, host.surface, nullptr);
        vkDestroyInstance(host.instance, nullptr);
    } catch (const std::exception &failure) {
        std::fprintf(stderr, "%s\n", failure.what());
        return 1;
    }
    if (window != nullptr) {
        glfwDestroyWindow(window);
        glfwTerminate();
    }
    return 0;
}
