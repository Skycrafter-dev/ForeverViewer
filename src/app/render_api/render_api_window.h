#ifndef FOREVERVIEWER_RENDER_API_WINDOW_H
#define FOREVERVIEWER_RENDER_API_WINDOW_H

// Window surfaces for the C render API, apart from the rest so that
// platform headers (Xlib's macros) stay out of other code.

#include <foreverviewer/render.h>

#include <cstdint>

#include <vulkan/vulkan.h>

namespace foreverviewer::render_api {

// The instance extension a window platform needs, or null when this build
// cannot present to it.
const char *WindowExtension(std::uint32_t platform);

// The window's surface; throws when it cannot be made.
VkSurfaceKHR CreateSurface(VkInstance instance, const fvr_window_desc &window);

}  // namespace foreverviewer::render_api

#endif
