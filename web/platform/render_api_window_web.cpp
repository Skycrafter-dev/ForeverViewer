// The render API's window surfaces on the web: none. The page shows frames by
// copying the target into its canvas (web/viewer), not through a surface.
#include "app/render_api/render_api_window.h"

#include <stdexcept>

namespace foreverviewer::render_api {

const char *WindowExtension(std::uint32_t) { return nullptr; }

VkSurfaceKHR CreateSurface(VkInstance, const fvr_window_desc &) {
    throw std::runtime_error("Windows are not available in the browser");
}

}  // namespace foreverviewer::render_api
