#include "app/render_api/render_api_window.h"

#include <stdexcept>

#if defined(_WIN32)
#include <windows.h>
#include <vulkan/vulkan_win32.h>
#define FVR_HAS_WIN32 1
#else
#if __has_include(<X11/Xlib.h>)
#include <X11/Xlib.h>
#include <vulkan/vulkan_xlib.h>
#define FVR_HAS_XLIB 1
#endif
#if __has_include(<xcb/xcb.h>)
#include <xcb/xcb.h>
#include <vulkan/vulkan_xcb.h>
#define FVR_HAS_XCB 1
#endif
#if __has_include(<wayland-client.h>)
#include <wayland-client.h>
#include <vulkan/vulkan_wayland.h>
#define FVR_HAS_WAYLAND 1
#endif
#endif

namespace foreverviewer::render_api {

const char *WindowExtension(std::uint32_t platform) {
    switch (platform) {
#ifdef FVR_HAS_XLIB
    case FVR_WINDOW_XLIB: return VK_KHR_XLIB_SURFACE_EXTENSION_NAME;
#endif
#ifdef FVR_HAS_XCB
    case FVR_WINDOW_XCB: return VK_KHR_XCB_SURFACE_EXTENSION_NAME;
#endif
#ifdef FVR_HAS_WAYLAND
    case FVR_WINDOW_WAYLAND: return VK_KHR_WAYLAND_SURFACE_EXTENSION_NAME;
#endif
#ifdef FVR_HAS_WIN32
    case FVR_WINDOW_WIN32: return VK_KHR_WIN32_SURFACE_EXTENSION_NAME;
#endif
    default: return nullptr;
    }
}

VkSurfaceKHR CreateSurface(VkInstance instance, const fvr_window_desc &window) {
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    VkResult result = VK_ERROR_EXTENSION_NOT_PRESENT;
    switch (window.platform) {
#ifdef FVR_HAS_XLIB
    case FVR_WINDOW_XLIB: {
        VkXlibSurfaceCreateInfoKHR info{VK_STRUCTURE_TYPE_XLIB_SURFACE_CREATE_INFO_KHR};
        info.dpy = static_cast<Display *>(window.display);
        info.window = static_cast<Window>(window.window);
        const auto create = reinterpret_cast<PFN_vkCreateXlibSurfaceKHR>(vkGetInstanceProcAddr(instance, "vkCreateXlibSurfaceKHR"));
        if (create != nullptr) result = create(instance, &info, nullptr, &surface);
        break;
    }
#endif
#ifdef FVR_HAS_XCB
    case FVR_WINDOW_XCB: {
        VkXcbSurfaceCreateInfoKHR info{VK_STRUCTURE_TYPE_XCB_SURFACE_CREATE_INFO_KHR};
        info.connection = static_cast<xcb_connection_t *>(window.display);
        info.window = static_cast<xcb_window_t>(window.window);
        const auto create = reinterpret_cast<PFN_vkCreateXcbSurfaceKHR>(vkGetInstanceProcAddr(instance, "vkCreateXcbSurfaceKHR"));
        if (create != nullptr) result = create(instance, &info, nullptr, &surface);
        break;
    }
#endif
#ifdef FVR_HAS_WAYLAND
    case FVR_WINDOW_WAYLAND: {
        VkWaylandSurfaceCreateInfoKHR info{VK_STRUCTURE_TYPE_WAYLAND_SURFACE_CREATE_INFO_KHR};
        info.display = static_cast<wl_display *>(window.display);
        info.surface = reinterpret_cast<wl_surface *>(static_cast<std::uintptr_t>(window.window));
        const auto create = reinterpret_cast<PFN_vkCreateWaylandSurfaceKHR>(vkGetInstanceProcAddr(instance, "vkCreateWaylandSurfaceKHR"));
        if (create != nullptr) result = create(instance, &info, nullptr, &surface);
        break;
    }
#endif
#ifdef FVR_HAS_WIN32
    case FVR_WINDOW_WIN32: {
        VkWin32SurfaceCreateInfoKHR info{VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR};
        info.hinstance = static_cast<HINSTANCE>(window.display);
        info.hwnd = reinterpret_cast<HWND>(static_cast<std::uintptr_t>(window.window));
        const auto create = reinterpret_cast<PFN_vkCreateWin32SurfaceKHR>(vkGetInstanceProcAddr(instance, "vkCreateWin32SurfaceKHR"));
        if (create != nullptr) result = create(instance, &info, nullptr, &surface);
        break;
    }
#endif
    default: break;
    }
    if (result != VK_SUCCESS) throw std::runtime_error("the window's surface could not be made");
    return surface;
}

}  // namespace foreverviewer::render_api
