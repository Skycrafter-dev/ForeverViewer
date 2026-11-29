#pragma once

// The standalone renderer's own window: a platform window with a Vulkan
// surface, keyboard state and a title. render_window_glfw.cpp implements
// it with GLFW; render_window_none.cpp is the build without a window
// (embedders own theirs): Open fails, the rest does nothing.

#include <vulkan/vulkan.h>

#include <string>
#include <vector>

namespace foreverviewer {

class RenderWindow {
public:
    enum class Key {
        Digit1, Digit2, Digit3, Digit4, Digit5, Digit6, Digit7, Digit8, Digit9,
        F3,
        V,
    };

    RenderWindow() = default;
    ~RenderWindow() { Close(); }
    RenderWindow(const RenderWindow &) = delete;
    RenderWindow &operator=(const RenderWindow &) = delete;

    // A window of `width` x `height` for Vulkan presentation.
    bool Open(int width, int height, const char *title, std::string *error);
    void Close();
    bool IsOpen() const { return handle_ != nullptr; }

    // The instance extensions surfaces of this window need, and its surface.
    std::vector<const char *> InstanceExtensions() const;
    VkSurfaceKHR CreateSurface(VkInstance instance) const;

    void PollEvents();
    bool KeyDown(Key key) const;
    // True without a window.
    bool ShouldClose() const;
    void SetTitle(const std::string &title);
    // The drawable size in pixels (0 x 0 without a window).
    void FramebufferSize(int *width, int *height) const;
    // Seconds since the window system started.
    double TimeSeconds() const;

private:
    void *handle_ = nullptr;
    bool initialized_ = false;
};

}  // namespace foreverviewer
