#pragma once

#include "app/vk/gpu.h"

namespace foreverviewer {

// Callers own the active target's integral viewport and negative-one-to-one
// clip depth. Multisample texture captures keep a top-origin parent scope.
// Native DX9/DXVK rasterization uses a fractional (0.5, 0.5) top-left origin
// and zero-to-one clip depth, not an offset added to the vertex position.
class NativeMainRasterScope {
public:
    NativeMainRasterScope(vk::DrawState &state, bool enabled, int width, int height, bool topOrigin = false)
        : state_(state), enabled_(enabled), width_(width), height_(height) {
        if (enabled_) {
            state_.TopOrigin(topOrigin);
            state_.ZeroToOneDepth(true);
            state_.Viewport(0.5f, topOrigin ? 0.5f : -0.5f, static_cast<float>(width_), static_cast<float>(height_));
        }
    }
    ~NativeMainRasterScope() {
        if (enabled_) {
            state_.ZeroToOneDepth(false);
            state_.Viewport(0.0f, 0.0f, static_cast<float>(width_), static_cast<float>(height_));
        }
    }
    NativeMainRasterScope(const NativeMainRasterScope &) = delete;
    NativeMainRasterScope &operator=(const NativeMainRasterScope &) = delete;

private:
    vk::DrawState &state_;
    bool enabled_;
    int width_;
    int height_;
};

}  // namespace foreverviewer
