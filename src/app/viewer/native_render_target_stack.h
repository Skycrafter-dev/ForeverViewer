#pragma once

#include <array>
#include <cassert>
#include <cstdint>
#include <vector>

namespace foreverviewer {

struct NativeRenderSurfaceDescription {
    std::uint32_t width = 0, height = 0, format = 0, samples = 0, bytesPerPixel = 0;
};

struct NativeRenderTargetViewport {
    std::uint32_t x = 0, y = 0, width = 0, height = 0;
    float minimumDepth = 0.0f, maximumDepth = 1.0f;
};

struct NativeRenderTargetRecord {
    std::uint32_t color = 0, depthStencil = 0;
    std::array<std::uint32_t, 4> colorKeepers{};
    std::uint32_t depthKeeper = 0, depthFormat = 0;
    NativeRenderSurfaceDescription description;
    NativeRenderTargetViewport viewport;
};

// Logical D3D formats, independent of the backend's physical storage mapping.
constexpr unsigned NativeRenderTargetStencilBits(std::uint32_t format) {
    switch (format) {
    case 73: return 1; // D15S1
    case 79: return 4; // D24X4S4
    case 75: case 83: return 8; // D24S8, D24FS8
    default: return 0;
    }
}

template <class View>
struct NativeRenderTargetStack {
    std::vector<NativeRenderTargetRecord> targets;
    std::vector<View> views;
    std::uint32_t width = 0, height = 0, stencilBits = 0;
    bool depthEnabled = false;
    bool allowSmallerColorTarget = true;
    bool forceDepthWithoutSurface = false;
};

// _RenderTargetSetDevice_ (009b46d0). Resource lookup/allocation, viewport
// preparation and API calls belong to the backend; selection and state do not.
template <class View, class Backend>
bool BindNativeRenderTarget(NativeRenderTargetStack<View> &state, Backend &backend,
        NativeRenderTargetRecord &target, View &view) {
    assert(!state.targets.empty());
    const auto &base = state.targets.front();
    if (!target.color) target.color = backend.ResolveColor(target.colorKeepers[0]);
    if (!target.color) return false;
    target.description = backend.DescribeSurface(target.color);
    if (target.depthStencil) {
        target.depthFormat = target.depthStencil == base.depthStencil
                ? base.depthFormat : backend.DescribeSurface(target.depthStencil).format;
    }
    const auto &size = target.description;
    const auto &baseSize = base.description;
    const bool fits = target.description.samples == base.description.samples &&
            (state.allowSmallerColorTarget
                    ? size.width <= baseSize.width && size.height <= baseSize.height
                    : size.width == baseSize.width && size.height == baseSize.height);
    if (target.color != base.color && target.depthStencil &&
            target.depthStencil == base.depthStencil && !fits) {
        constexpr std::array<std::uint32_t, 7> wide{75, 79, 71, 77, 80, 73, 70};
        constexpr std::array<std::uint32_t, 7> narrow{80, 73, 70, 75, 79, 71, 77};
        bool supported = false;
        for (const auto format : size.bytesPerPixel < 4u ? narrow : wide) {
            if (!backend.DepthFormatCompatible(size.format, format, size.samples)) continue;
            const auto depth = backend.FindDepthSurface(size.width, size.height, format, size.samples);
            if (!depth) return false;
            target.depthStencil = depth;
            target.depthFormat = format;
            supported = true;
            break;
        }
        if (!supported) return false;
    }
    backend.BindColor(target.color);
    backend.BindDepth(target.depthStencil);
    state.width = size.width;
    state.height = size.height;
    state.depthEnabled = target.depthStencil || state.forceDepthWithoutSurface;
    // Native leaves the previous stencil count intact when depth is detached.
    if (target.depthStencil) state.stencilBits = NativeRenderTargetStencilBits(target.depthFormat);
    backend.PrepareViewport(target, view);
    backend.BindViewport(target.viewport, view);
    backend.SetDepthEnabled(state.depthEnabled);
    return true;
}

// PushEmpty copies the preceding target but resets the new view. It does not
// bind a framebuffer or alter the current API viewport (009b4c00).
template <class View, class Backend>
bool PushNativeRenderTarget(NativeRenderTargetStack<View> &state, Backend &backend) {
    if (state.targets.empty() || state.views.empty()) return false;
    state.targets.push_back(state.targets.back());
    state.views.emplace_back();
    backend.ResetView(state.views.back());
    return true;
}

// RenderTargetSet (009b4d50) compares requested identities before resolving a
// keeper and compares actual depth identities when producing clear feedback.
template <class View, class Backend>
bool SetNativeRenderTarget(NativeRenderTargetStack<View> &state, Backend &backend,
        std::uint32_t color, std::uint32_t depth, std::uint32_t colorKeeper = 0,
        std::uint32_t depthKeeper = 0, std::uint32_t *clearFlags = nullptr) {
    assert(!state.targets.empty() && !state.views.empty());
    auto &current = state.targets.back();
    if (current.color == color && current.depthStencil == depth) return true;
    NativeRenderTargetRecord target;
    target.color = color; target.depthStencil = depth;
    target.colorKeepers[0] = colorKeeper; target.depthKeeper = depthKeeper;
    View view{};
    backend.ResetView(view);
    if (!BindNativeRenderTarget(state, backend, target, view)) return false;
    if (clearFlags && current.depthStencil != target.depthStencil) {
        *clearFlags |= 2u;
        if (state.stencilBits) *clearFlags |= 4u;
    }
    current = target;
    state.views.back() = view;
    return true;
}

template <class View, class Backend>
void PopNativeRenderTarget(NativeRenderTargetStack<View> &state, Backend &backend) {
    assert(state.targets.size() >= 2u && state.views.size() >= 2u);
    // RenderTargetExtraMrtRemoveAll (009b4bb0) stops at the first empty slot.
    auto &keepers = state.targets.back().colorKeepers;
    for (std::uint32_t index = 1; index < keepers.size(); ++index) {
        if (!keepers[index]) break;
        keepers[index] = 0;
        backend.UnbindExtraColor(index);
    }
    const auto &current = state.targets.back();
    auto &previous = state.targets[state.targets.size() - 2u];
    if (previous.color != current.color || previous.depthStencil != current.depthStencil)
        BindNativeRenderTarget(state, backend, previous, state.views[state.views.size() - 2u]);
    // Native discards both entries even when restoring the device fails.
    state.targets.pop_back();
    state.views.pop_back();
}

} // namespace foreverviewer
