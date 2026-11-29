// A window for the render API test's --window mode, apart from the rest so
// that the platform headers (Xlib's macros) stay out of it.

#include <foreverviewer/render.h>

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#if defined(_WIN32)
#define GLFW_EXPOSE_NATIVE_WIN32
#else
#define GLFW_EXPOSE_NATIVE_X11
#define GLFW_EXPOSE_NATIVE_WAYLAND
#endif
#include <GLFW/glfw3native.h>

#include <cstdint>
#include <initializer_list>
#include <cstdio>
#ifndef _WIN32
#include <unistd.h>
#endif

namespace render_api_test {

// Opens a window without a client API and describes it for fvr_context_desc.
bool OpenWindow(int width, int height, fvr_window_desc *window, void **handle) {
    if (glfwInit() != GLFW_TRUE) return false;
    glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
    glfwWindowHint(GLFW_RESIZABLE, GLFW_FALSE);
    GLFWwindow *made = glfwCreateWindow(width, height, "render api test", nullptr, nullptr);
    if (made == nullptr) return false;
    *window = FVR_INIT(fvr_window_desc);
#if defined(_WIN32)
    window->platform = FVR_WINDOW_WIN32;
    window->display = GetModuleHandleW(nullptr);
    window->window = reinterpret_cast<std::uintptr_t>(glfwGetWin32Window(made));
#else
    if (glfwGetPlatform() == GLFW_PLATFORM_WAYLAND) {
        window->platform = FVR_WINDOW_WAYLAND;
        window->display = glfwGetWaylandDisplay();
        window->window = reinterpret_cast<std::uintptr_t>(glfwGetWaylandWindow(made));
    } else {
        window->platform = FVR_WINDOW_XLIB;
        window->display = glfwGetX11Display();
        window->window = static_cast<std::uint64_t>(glfwGetX11Window(made));
    }
#endif
    std::printf("window: platform %u\n", window->platform);
    *handle = made;
    return true;
}

void PollWindow() { glfwPollEvents(); }

void CloseExported(const fvr_shared_slot_handles &handles) {
#ifdef _WIN32
    for (void *handle : {handles.memory_win32, handles.ready_win32, handles.released_win32}) {
        if (handle != nullptr) CloseHandle(handle);
    }
#else
    for (const int fd : {handles.memory_fd, handles.ready_fd, handles.released_fd}) {
        if (fd >= 0) close(fd);
    }
#endif
}

void CloseWindow(void *handle) {
    glfwDestroyWindow(static_cast<GLFWwindow *>(handle));
    glfwTerminate();
}

}  // namespace render_api_test
