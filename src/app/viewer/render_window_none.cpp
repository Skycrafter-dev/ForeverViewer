#include "app/viewer/render_window.h"

#include <chrono>

namespace foreverviewer {

bool RenderWindow::Open(int, int, const char *, std::string *error) {
    if (error != nullptr) *error = "built without a window (FOREVERVIEWER_WITH_WINDOW=OFF)";
    return false;
}

void RenderWindow::Close() {}

std::vector<const char *> RenderWindow::InstanceExtensions() const { return {}; }

VkSurfaceKHR RenderWindow::CreateSurface(VkInstance) const { return VK_NULL_HANDLE; }

void RenderWindow::PollEvents() {}

bool RenderWindow::KeyDown(Key) const { return false; }

bool RenderWindow::ShouldClose() const { return true; }

void RenderWindow::SetTitle(const std::string &) {}

void RenderWindow::FramebufferSize(int *width, int *height) const { *width = *height = 0; }

double RenderWindow::TimeSeconds() const {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

}  // namespace foreverviewer
