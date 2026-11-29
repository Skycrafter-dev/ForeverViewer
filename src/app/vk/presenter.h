#pragma once

// Presents frames on a window surface through a swapchain. The renderer's
// images keep GL's row order (row 0 at the bottom); presentation copies the
// finished image into the swapchain image upside down, once.

#include "app/vk/gpu.h"

#include <vector>

namespace foreverviewer::vk {

class Presenter {
public:
    // `surface` belongs to the device (Device::Surface).
    Presenter(Gpu &gpu, std::uint32_t width, std::uint32_t height, bool vsync);
    ~Presenter();
    Presenter(const Presenter &) = delete;
    Presenter &operator=(const Presenter &) = delete;

    // Ends the current frame by showing `image` (its whole extent, scaled to
    // the window if sizes differ). Returns false when the swapchain had to
    // be remade (the frame is dropped; draw the next one).
    bool Present(Image &image);
    void Resize(std::uint32_t width, std::uint32_t height);
    void SetVsync(bool vsync);
    std::uint32_t Width() const { return extent_.width; }
    std::uint32_t Height() const { return extent_.height; }
    VkFormat Format() const { return format_; }

private:
    void Create();
    void Destroy();

    Gpu &gpu_;
    Device &device_;
    VkSwapchainKHR swapchain_ = VK_NULL_HANDLE;
    VkFormat format_ = VK_FORMAT_B8G8R8A8_UNORM;
    VkExtent2D extent_{};
    VkExtent2D requested_{};
    bool vsync_ = true;
    std::vector<VkImage> images_;
    std::vector<VkImageLayout> layouts_;
    // Per frame in flight: acquisition; per image: render finished.
    std::array<VkSemaphore, FramesInFlight> acquired_{};
    std::vector<VkSemaphore> finished_;
    std::uint64_t frame_ = 0u;
    bool stale_ = false;
};

}  // namespace foreverviewer::vk
