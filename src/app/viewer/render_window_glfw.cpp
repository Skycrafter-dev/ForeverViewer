#include "app/viewer/render_window.h"

#define GLFW_INCLUDE_VULKAN
#include <GLFW/glfw3.h>

#include <cstdint>

namespace foreverviewer {

namespace {

GLFWwindow *Window(void *handle) { return static_cast<GLFWwindow *>(handle); }

int GlfwKey(RenderWindow::Key key) {
    switch (key) {
    case RenderWindow::Key::F3: return GLFW_KEY_F3;
    case RenderWindow::Key::V: return GLFW_KEY_V;
    default: return GLFW_KEY_1 + (static_cast<int>(key) - static_cast<int>(RenderWindow::Key::Digit1));
    }
}

}  // namespace

bool RenderWindow::Open(int width, int height, const char *title, std::string *error) {
    Close();
    initialized_ = glfwInit() == GLFW_TRUE;
    if (!initialized_ || glfwVulkanSupported() != GLFW_TRUE) {
        if (error != nullptr) *error = "GLFW initialization failed, or it found no Vulkan loader";
        return false;
    }
    glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
    handle_ = glfwCreateWindow(width, height, title, nullptr, nullptr);
    if (handle_ == nullptr) {
        if (error != nullptr) *error = "window creation failed";
        return false;
    }
    return true;
}

void RenderWindow::Close() {
    if (handle_ != nullptr) glfwDestroyWindow(Window(handle_));
    handle_ = nullptr;
    if (initialized_) glfwTerminate();
    initialized_ = false;
}

std::vector<const char *> RenderWindow::InstanceExtensions() const {
    std::uint32_t count = 0u;
    const char **extensions = glfwGetRequiredInstanceExtensions(&count);
    if (extensions == nullptr) return {};
    return std::vector<const char *>(extensions, extensions + count);
}

VkSurfaceKHR RenderWindow::CreateSurface(VkInstance instance) const {
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    if (handle_ == nullptr ||
        glfwCreateWindowSurface(instance, Window(handle_), nullptr, &surface) != VK_SUCCESS) {
        return VK_NULL_HANDLE;
    }
    return surface;
}

void RenderWindow::PollEvents() {
    if (handle_ != nullptr) glfwPollEvents();
}

bool RenderWindow::KeyDown(Key key) const {
    return handle_ != nullptr && glfwGetKey(Window(handle_), GlfwKey(key)) == GLFW_PRESS;
}

bool RenderWindow::ShouldClose() const {
    return handle_ == nullptr || glfwWindowShouldClose(Window(handle_)) == GLFW_TRUE;
}

void RenderWindow::SetTitle(const std::string &title) {
    if (handle_ != nullptr) glfwSetWindowTitle(Window(handle_), title.c_str());
}

void RenderWindow::FramebufferSize(int *width, int *height) const {
    *width = *height = 0;
    if (handle_ != nullptr) glfwGetFramebufferSize(Window(handle_), width, height);
}

double RenderWindow::TimeSeconds() const { return glfwGetTime(); }

}  // namespace foreverviewer
