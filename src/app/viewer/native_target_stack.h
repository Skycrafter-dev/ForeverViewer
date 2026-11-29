#pragma once

#include "native_render_target_stack.h"
#include "app/vk/gpu.h"

#include <algorithm>
#include <array>
#include <optional>
#include <stdexcept>
#include <utility>
#include <vector>

namespace foreverviewer {

struct NativeTargetView {
    bool fullTarget = true;
    NativeRenderTargetViewport viewport;
};

struct NativeDepthFormat {
    std::uint32_t nativeFormat = 0;
    VkFormat format = VK_FORMAT_UNDEFINED;
    bool stencil = false;
};

// Adapted from DXVK a6764047e587178, D3D9DeviceEx::Clear, Count=0;
// see LICENSES/DXVK.txt. Preserve its unsigned
// extent arithmetic, including disjoint scissor cases, rather than replacing
// it with a mathematically different rectangle intersection.
inline std::optional<std::array<std::int32_t, 4>> NativeTargetClearRegion(
        const NativeRenderTargetViewport &viewport, const std::array<std::int32_t, 4> &scissor,
        bool scissorEnabled, std::uint32_t width, std::uint32_t height, bool lenient) {
    auto x = static_cast<std::int32_t>(viewport.x), y = static_cast<std::int32_t>(viewport.y);
    auto w = viewport.width, h = viewport.height;
    if (scissorEnabled) {
        x = std::max(x, scissor[0]); y = std::max(y, scissor[1]);
        w = std::min(w, static_cast<std::uint32_t>(scissor[0]) +
            static_cast<std::uint32_t>(scissor[2]) - static_cast<std::uint32_t>(x));
        h = std::min(h, static_cast<std::uint32_t>(scissor[1]) +
            static_cast<std::uint32_t>(scissor[3]) - static_cast<std::uint32_t>(y));
    }
    w = std::min(w, width); h = std::min(h, height);
    if (!w || !h || static_cast<std::uint32_t>(x) >= width || static_cast<std::uint32_t>(y) >= height)
        return std::nullopt;
    if (lenient && x == 0 && y == 0 && ((w + 7u) & ~7u) == ((width + 7u) & ~7u) &&
            ((h + 7u) & ~7u) == ((height + 7u) & ~7u)) { w = width; h = height; }
    return std::array<std::int32_t, 4>{x, y, static_cast<std::int32_t>(w), static_cast<std::int32_t>(h)};
}

// D3D9 Clear retains viewport/scissor clipping but ignores draw write masks.
// While alive, clears through the state are limited to Region's rectangle;
// the draw state's scissor comes back afterwards.
class NativeTargetClearState {
public:
    explicit NativeTargetClearState(vk::DrawState &state)
        : state_(state), scissorEnabled_(state.ScissorEnabled()), scissor_(state.ScissorBox()) {}
    NativeTargetClearState(const NativeTargetClearState &) = delete;
    NativeTargetClearState &operator=(const NativeTargetClearState &) = delete;
    ~NativeTargetClearState() {
        state_.Scissor(scissorEnabled_, scissor_[0], scissor_[1], scissor_[2], scissor_[3]);
    }

    bool Region(NativeRenderTargetViewport viewport, std::uint32_t width,
            std::uint32_t height, bool lenient = false, bool bottomUp = false) const {
        auto scissor = scissor_;
        if (bottomUp) {
            viewport.y = height - viewport.y - viewport.height;
            scissor[1] = static_cast<std::int32_t>(height) - scissor[1] - scissor[3];
        }
        auto area = NativeTargetClearRegion(viewport, scissor, scissorEnabled_, width, height, lenient);
        if (!area) return false;
        if (bottomUp) (*area)[1] = static_cast<std::int32_t>(height) - (*area)[1] - (*area)[3];
        state_.Scissor(true, (*area)[0], (*area)[1], (*area)[2], (*area)[3]);
        return true;
    }

private:
    vk::DrawState &state_;
    bool scissorEnabled_;
    std::array<std::int32_t, 4> scissor_;
};

// Single-sample, single-color image-space backend. Row zero carries the
// native top row, as in the audited deferred shader helpers. Do not borrow a
// main-scene depth texture whose producer uses a different row convention.
// Physical depth formats are supplied explicitly.
class NativeTargetStack {
public:
    NativeTargetStack(vk::Gpu &gpu, std::vector<NativeDepthFormat> formats)
        : gpu_(gpu), depthFormats_(std::move(formats)) {}
    NativeTargetStack(const NativeTargetStack &) = delete;
    NativeTargetStack &operator=(const NativeTargetStack &) = delete;
    ~NativeTargetStack() { Release(); }

    // `depth` surfaces hold depth (and stencil when their format has it).
    std::uint32_t RegisterSurface(vk::TextureId texture, std::uint32_t format,
            std::uint32_t bytesPerPixel, bool depth, bool owned = false) {
        if (!gpu_.IsTexture(texture)) throw std::invalid_argument("Unallocated native target surface");
        const vk::Image &image = gpu_.ImageOf(texture);
        surfaces_.push_back({texture, {image.Width(), image.Height(), format, 0, bytesPerPixel}, depth, owned});
        // Registration assigns an identity to this storage generation. A
        // resized texture must be registered again, like a new D3D surface.
        return static_cast<std::uint32_t>(surfaces_.size() - 1u);
    }

    void Seed(std::uint32_t color, std::uint32_t depth, NativeTargetView view = {}) {
        if (!color) throw std::invalid_argument("Native base target must be texture-backed");
        if (!state_.targets.empty()) throw std::logic_error("Native base target already seeded");
        NativeRenderTargetRecord record;
        record.color = color; record.depthStencil = depth;
        record.description = DescribeSurface(color);
        record.depthFormat = depth ? DescribeSurface(depth).format : 0;
        state_.targets = {record}; state_.views = {view};
        if (!BindNativeRenderTarget(state_, *this, state_.targets.front(), state_.views.front()))
            throw std::runtime_error("Cannot bind native base target");
    }
    bool Push() { return PushNativeRenderTarget(state_, *this); }
    bool Set(std::uint32_t color, bool shareBaseDepth, std::uint32_t *clearFlags = nullptr) {
        return SetNativeRenderTarget(state_, *this, color,
            shareBaseDepth ? state_.targets.front().depthStencil : 0, 0, 0, clearFlags);
    }
    void Pop() { PopNativeRenderTarget(state_, *this); }
    void SetView(const NativeTargetView &view) {
        state_.views.back() = view;
        PrepareViewport(state_.targets.back(), state_.views.back());
        BindViewport(state_.targets.back().viewport, state_.views.back());
    }
    const NativeRenderTargetStack<NativeTargetView> &State() const { return state_; }
    vk::Gpu &Owner() const { return gpu_; }
    vk::TextureId Texture(std::uint32_t surface) const { return surfaces_.at(surface).texture; }

    void ReleaseColorSurface(std::uint32_t surface) {
        if (!surface || surface >= surfaces_.size() || surfaces_[surface].depth || !surfaces_[surface].owned)
            throw std::invalid_argument("Native color surface is not owned");
        if (std::any_of(state_.targets.begin(), state_.targets.end(),
                [&](const auto &target) { return target.color == surface; }))
            throw std::logic_error("Native color surface is still on the target stack");
        gpu_.DestroyTexture(surfaces_[surface].texture);
        surfaces_[surface] = {};
    }

    bool Clear(std::uint32_t flags, std::uint32_t argb, float depth = 1.0f,
            std::uint32_t stencil = 0, bool lenient = false) {
        if (!flags) return true;
        const auto &target = state_.targets.back();
        if ((flags & 6u) && !target.depthStencil) return false;
        vk::DrawState &state = gpu_.Main();
        const NativeTargetClearState clearState(state);
        const auto region = [&](std::uint32_t surface) {
            const auto &size = surfaces_.at(surface).description;
            return clearState.Region(target.viewport, size.width, size.height, lenient);
        };
        const vk::PassTarget bound = gpu_.CurrentTarget();
        if ((flags & 6u) && region(target.depthStencil)) {
            // Depth may be larger than color. Clear it on its own so the
            // attachments' common area cannot truncate its region.
            gpu_.SetTarget(PassFor(0u, target.depthStencil));
            const bool hasStencil = (gpu_.ImageOf(Texture(target.depthStencil)).Aspect() &
                                     VK_IMAGE_ASPECT_STENCIL_BIT) != 0u;
            state.ClearDepthStencil((flags & 2u) != 0u, depth, (flags & 4u) && hasStencil, stencil);
        }
        if ((flags & 1u) && region(target.color)) {
            gpu_.SetTarget(PassFor(target.color, 0u));
            state.ClearColor(((argb >> 16u) & 255u) / 255.0f, ((argb >> 8u) & 255u) / 255.0f,
                             (argb & 255u) / 255.0f, (argb >> 24u) / 255.0f);
        }
        gpu_.SetTarget(bound);
        return true;
    }

    // This backend accepts explicit registered surfaces, not native keepers.
    std::uint32_t ResolveColor(std::uint32_t) const { return 0; }
    NativeRenderSurfaceDescription DescribeSurface(std::uint32_t surface) const {
        return surfaces_.at(surface).description;
    }
    bool DepthFormatCompatible(std::uint32_t, std::uint32_t format, std::uint32_t samples) const {
        return samples == 0 && std::any_of(depthFormats_.begin(), depthFormats_.end(),
            [&](const auto &entry) { return entry.nativeFormat == format; });
    }
    std::uint32_t FindDepthSurface(std::uint32_t width, std::uint32_t height,
            std::uint32_t format, std::uint32_t samples) {
        if (samples) return 0;
        for (const auto surface : depthPool_) {
            const auto &d = surfaces_[surface].description;
            if (d.width == width && d.height == height && d.format == format) return surface;
        }
        const auto found = std::find_if(depthFormats_.begin(), depthFormats_.end(),
            [&](const auto &entry) { return entry.nativeFormat == format; });
        if (found == depthFormats_.end()) return 0;
        const auto &limits = gpu_.GetDevice().Properties().limits;
        if (!width || !height || width > limits.maxImageDimension2D || height > limits.maxImageDimension2D) return 0;
        vk::ImageDesc desc;
        desc.format = found->format;
        desc.width = width;
        desc.height = height;
        desc.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
        const vk::TextureId texture = gpu_.CreateTexture(desc, "native depth surface");
        vk::SamplerDesc &sampling = gpu_.Sampling(texture);
        sampling.minFilter = sampling.magFilter = VK_FILTER_NEAREST;
        sampling.addressU = sampling.addressV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        const auto surface = RegisterSurface(texture, format, 0, true, true);
        depthPool_.push_back(surface);
        return surface;
    }
    void BindColor(std::uint32_t surface) {
        pendingColor_ = surface;
        const auto &d = surfaces_.at(surface).description;
        // D3D9 SetRenderTarget(0) resets both rectangles even when color is
        // unchanged and only depth differs. The scissor enable is unchanged.
        vk::DrawState &state = gpu_.Main();
        state.Viewport(0.0f, 0.0f, static_cast<float>(d.width), static_cast<float>(d.height));
        state.DepthRange(0.0f, 1.0f);
        state.Scissor(state.ScissorEnabled(), 0, 0, static_cast<std::int32_t>(d.width),
                      static_cast<std::int32_t>(d.height));
    }
    void BindDepth(std::uint32_t surface) { gpu_.SetTarget(PassFor(pendingColor_, surface)); }
    void UnbindExtraColor(std::uint32_t) {
        // Seed rejects MRTs and this backend never creates an extra keeper.
        throw std::logic_error("Extra MRT on a single-color target stack");
    }
    void ResetView(NativeTargetView &view) { view = {}; }
    void PrepareViewport(NativeRenderTargetRecord &target, NativeTargetView &view) {
        target.viewport = view.fullTarget ? NativeRenderTargetViewport{0, 0,
            target.description.width, target.description.height, 0.0f, 1.0f} : view.viewport;
    }
    void BindViewport(const NativeRenderTargetViewport &view, NativeTargetView &) {
        vk::DrawState &state = gpu_.Main();
        state.Viewport(static_cast<float>(view.x), static_cast<float>(view.y), static_cast<float>(view.width),
                       static_cast<float>(view.height));
        state.DepthRange(view.minimumDepth, view.maximumDepth);
    }
    void SetDepthEnabled(bool enabled) { gpu_.Main().DepthTest(enabled); }

    // The pass target of a color/depth surface pair.
    vk::PassTarget PassFor(std::uint32_t color, std::uint32_t depth) {
        vk::PassTarget target;
        if (color) {
            target.colors[0] = &gpu_.ImageOf(Texture(color));
            target.colorCount = 1u;
        }
        if (depth) target.depth = &gpu_.ImageOf(Texture(depth));
        return target;
    }

    void Release() {
        for (const auto &surface : surfaces_) if (surface.owned && surface.texture) gpu_.DestroyTexture(surface.texture);
        depthPool_.clear(); surfaces_.assign(1, {});
        state_ = {}; pendingColor_ = 0;
    }

private:
    struct Surface {
        vk::TextureId texture = 0;
        NativeRenderSurfaceDescription description;
        bool depth = false;
        bool owned = false;
    };
    vk::Gpu &gpu_;
    NativeRenderTargetStack<NativeTargetView> state_;
    std::vector<NativeDepthFormat> depthFormats_;
    std::vector<Surface> surfaces_{Surface{}};
    std::vector<std::uint32_t> depthPool_;
    std::uint32_t pendingColor_ = 0;
};

}  // namespace foreverviewer
