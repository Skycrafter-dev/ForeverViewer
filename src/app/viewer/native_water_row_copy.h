#pragma once

#include "app/vk/gpu.h"

namespace foreverviewer {

// Native projective rows address the D3D surface from its top row. Publish
// an exact row-reversed copy instead of rounding 1 - v in every fragment.
// Single-sample captures publish the native copy; top-origin multisample
// captures publish the legacy positional-coordinate copy after resolving.
inline void CopyNativeWaterTextureRows(vk::Gpu &gpu, vk::Image &source, vk::Image &destination,
                                       std::int32_t width, std::int32_t height) {
    gpu.Blit(source, 0, 0, width, height, destination, 0, height, width, 0, VK_FILTER_NEAREST);
}

}  // namespace foreverviewer
