#include "app/vk/presenter.h"

#include <algorithm>

namespace foreverviewer::vk {

Presenter::Presenter(Gpu &gpu, std::uint32_t width, std::uint32_t height, bool vsync)
    : gpu_(gpu), device_(gpu.GetDevice()), requested_{width, height}, vsync_(vsync) {
    if (device_.Surface() == VK_NULL_HANDLE) throw std::runtime_error("Presenting needs a window surface");
    VkSemaphoreCreateInfo semaphore{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    for (auto &acquired : acquired_) {
        Check(vkCreateSemaphore(device_.Handle(), &semaphore, nullptr, &acquired), "Create acquire semaphore");
    }
    Create();
}

Presenter::~Presenter() {
    device_.WaitIdle();
    Destroy();
    for (VkSemaphore acquired : acquired_) vkDestroySemaphore(device_.Handle(), acquired, nullptr);
}

void Presenter::Create() {
    VkPhysicalDevice physical = device_.Physical();
    VkSurfaceKHR surface = device_.Surface();
    VkSurfaceCapabilitiesKHR capabilities{};
    Check(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physical, surface, &capabilities), "Query surface");
    std::uint32_t count = 0u;
    vkGetPhysicalDeviceSurfaceFormatsKHR(physical, surface, &count, nullptr);
    std::vector<VkSurfaceFormatKHR> formats(count);
    vkGetPhysicalDeviceSurfaceFormatsKHR(physical, surface, &count, formats.data());
    // Unconverted 8-bit color, as GL's default framebuffer without sRGB.
    format_ = formats.empty() ? VK_FORMAT_B8G8R8A8_UNORM : formats.front().format;
    VkColorSpaceKHR colorSpace = formats.empty() ? VK_COLOR_SPACE_SRGB_NONLINEAR_KHR : formats.front().colorSpace;
    for (const auto &candidate : formats) {
        if (candidate.format == VK_FORMAT_B8G8R8A8_UNORM || candidate.format == VK_FORMAT_R8G8B8A8_UNORM) {
            format_ = candidate.format;
            colorSpace = candidate.colorSpace;
            break;
        }
    }
    vkGetPhysicalDeviceSurfacePresentModesKHR(physical, surface, &count, nullptr);
    std::vector<VkPresentModeKHR> modes(count);
    vkGetPhysicalDeviceSurfacePresentModesKHR(physical, surface, &count, modes.data());
    VkPresentModeKHR mode = VK_PRESENT_MODE_FIFO_KHR;
    if (!vsync_) {
        for (VkPresentModeKHR candidate : {VK_PRESENT_MODE_IMMEDIATE_KHR, VK_PRESENT_MODE_MAILBOX_KHR}) {
            if (std::find(modes.begin(), modes.end(), candidate) != modes.end()) {
                mode = candidate;
                break;
            }
        }
    }
    extent_ = capabilities.currentExtent.width != UINT32_MAX ? capabilities.currentExtent : requested_;
    extent_.width = std::clamp(extent_.width, capabilities.minImageExtent.width, capabilities.maxImageExtent.width);
    extent_.height = std::clamp(extent_.height, capabilities.minImageExtent.height, capabilities.maxImageExtent.height);
    std::uint32_t images = std::max(capabilities.minImageCount + 1u, 3u);
    if (capabilities.maxImageCount != 0u) images = std::min(images, capabilities.maxImageCount);
    VkSwapchainCreateInfoKHR info{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
    info.surface = surface;
    info.minImageCount = images;
    info.imageFormat = format_;
    info.imageColorSpace = colorSpace;
    info.imageExtent = extent_;
    info.imageArrayLayers = 1u;
    info.imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    info.preTransform = capabilities.currentTransform;
    info.compositeAlpha = (capabilities.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR)
            ? VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR
            : static_cast<VkCompositeAlphaFlagBitsKHR>(capabilities.supportedCompositeAlpha &
                                                       -capabilities.supportedCompositeAlpha);
    info.presentMode = mode;
    info.clipped = VK_TRUE;
    Check(vkCreateSwapchainKHR(device_.Handle(), &info, nullptr, &swapchain_), "Create swapchain");
    vkGetSwapchainImagesKHR(device_.Handle(), swapchain_, &count, nullptr);
    images_.resize(count);
    vkGetSwapchainImagesKHR(device_.Handle(), swapchain_, &count, images_.data());
    layouts_.assign(count, VK_IMAGE_LAYOUT_UNDEFINED);
    finished_.resize(count);
    VkSemaphoreCreateInfo semaphore{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    for (auto &finished : finished_) {
        Check(vkCreateSemaphore(device_.Handle(), &semaphore, nullptr, &finished), "Create present semaphore");
    }
    stale_ = false;
}

void Presenter::Destroy() {
    for (VkSemaphore finished : finished_) vkDestroySemaphore(device_.Handle(), finished, nullptr);
    finished_.clear();
    images_.clear();
    layouts_.clear();
    if (swapchain_ != VK_NULL_HANDLE) vkDestroySwapchainKHR(device_.Handle(), swapchain_, nullptr);
    swapchain_ = VK_NULL_HANDLE;
}

void Presenter::Resize(std::uint32_t width, std::uint32_t height) {
    if (width == requested_.width && height == requested_.height && !stale_) return;
    requested_ = {width, height};
    stale_ = true;
}

void Presenter::SetVsync(bool vsync) {
    if (vsync == vsync_) return;
    vsync_ = vsync;
    stale_ = true;
}

bool Presenter::Present(Image &image) {
    if (stale_) {
        gpu_.EndFrame();
        // Presents still waiting on the semaphores and images about to be
        // destroyed are queue work no fence covers.
        device_.WaitIdle();
        Destroy();
        Create();
        return false;
    }
    const VkSemaphore acquired = acquired_[frame_++ % FramesInFlight];
    std::uint32_t index = 0u;
    const bool timed = SubmitStats::Interval() != 0u;
    const double acquireStart = timed ? SubmitStats::NowMs() : 0.0;
    const VkResult acquire = vkAcquireNextImageKHR(device_.Handle(), swapchain_, UINT64_MAX, acquired,
                                                   VK_NULL_HANDLE, &index);
    if (timed) gpu_.Vulkan().Stats().Wait(GpuWait::Acquire, SubmitStats::NowMs() - acquireStart);
    if (acquire == VK_ERROR_OUT_OF_DATE_KHR) {
        stale_ = true;
        gpu_.EndFrame();
        return false;
    }
    if (acquire != VK_SUBOPTIMAL_KHR) Check(acquire, "Acquire swapchain image");
    VkCommandBuffer commands = gpu_.Outside();
    image.Transition(commands, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = images_[index];
    barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u};
    vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0u, 0u, nullptr,
                         0u, nullptr, 1u, &barrier);
    // GL's bottom row is row 0 of the image and the top of the window.
    VkImageBlit blit{};
    blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u};
    blit.srcOffsets[0] = {0, 0, 0};
    blit.srcOffsets[1] = {static_cast<std::int32_t>(image.Width()), static_cast<std::int32_t>(image.Height()), 1};
    blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u};
    blit.dstOffsets[0] = {0, static_cast<std::int32_t>(extent_.height), 0};
    blit.dstOffsets[1] = {static_cast<std::int32_t>(extent_.width), 0, 1};
    const bool sameSize = image.Width() == extent_.width && image.Height() == extent_.height;
    vkCmdBlitImage(commands, image.Handle(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, images_[index],
                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1u, &blit, sameSize ? VK_FILTER_NEAREST : VK_FILTER_LINEAR);
    barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = 0u;
    vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0u, 0u,
                         nullptr, 0u, nullptr, 1u, &barrier);
    image.Transition(commands, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    gpu_.EndFrame(acquired, VK_PIPELINE_STAGE_TRANSFER_BIT, finished_[index]);
    VkPresentInfoKHR present{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
    present.waitSemaphoreCount = 1u;
    present.pWaitSemaphores = &finished_[index];
    present.swapchainCount = 1u;
    present.pSwapchains = &swapchain_;
    present.pImageIndices = &index;
    const double presentStart = timed ? SubmitStats::NowMs() : 0.0;
    const VkResult result = device_.Present(present);
    if (timed) gpu_.Vulkan().Stats().Wait(GpuWait::Present, SubmitStats::NowMs() - presentStart);
    if (result == VK_ERROR_OUT_OF_DATE_KHR || result == VK_SUBOPTIMAL_KHR) {
        stale_ = true;
    } else {
        Check(result, "Present");
    }
    return true;
}

}  // namespace foreverviewer::vk
