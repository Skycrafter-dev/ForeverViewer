#ifndef FOREVERVIEWER_RENDER_API_INTERNAL_H
#define FOREVERVIEWER_RENDER_API_INTERNAL_H

// The C render API's objects and helpers, shared by its optional layers
// (the race layer). Not installed.

#include <foreverviewer/assets.h>
#include <foreverviewer/embed.h>
#include <foreverviewer/render.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <exception>
#include <functional>
#include <memory>
#include <new>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include <forevervalidator/experimental/physics_sandbox.h>

#include "app/vk/gpu.h"
#include "scene/map_scene_loader.h"
#include "app/vk/interop.h"
#include "app/vk/presenter.h"

namespace foreverviewer {
class Renderer;
}

struct fvr_context_t {
    std::unique_ptr<foreverviewer::vk::Device> device;
    std::unique_ptr<foreverviewer::vk::Context> vulkan;
    std::unique_ptr<foreverviewer::vk::Gpu> gpu;
    // Packs, game data, cache, bake threads, and the device (gpu).
    foreverviewer::embed::Options options;
    std::string deviceName;
    bool fullQuality = false;  // FVR_CONTEXT_FULL_QUALITY
    // Scene builders (without and with a ghost car), kept so that packs
    // stay cached from one load to the next.
    std::unique_ptr<forevervalidator::experimental::MapSceneLoader> sceneLoaders[2];
    // Files the host added (fvr_context_add_file), in front of the others.
    std::shared_ptr<foreverviewer::assets::MemoryProvider> memoryFiles;
    std::vector<fvr_scene> scenes;
    std::vector<fvr_target> targets;
    // Objects of optional layers, destroyed with the context.
    std::unordered_map<void *, std::function<void()>> extras;
};

struct fvr_scene_t {
    fvr_context context = nullptr;
    std::unique_ptr<foreverviewer::Renderer> renderer;
    // The game's files it loaded from (skins set later are read there).
    std::shared_ptr<const foreverviewer::assets::Provider> files;
    forevervalidator::experimental::PhysicsSandboxStateView state;
    // The state the scene's car rests in; each frame starts from it.
    forevervalidator::experimental::PhysicsSandboxStateView resting;
    std::optional<double> previousTimeSeconds;
    foreverviewer::embed::Environment environment = foreverviewer::embed::Environment::Stadium;
    foreverviewer::embed::Vehicle vehicle = foreverviewer::embed::Vehicle::StadiumCar;
    std::string mood, name, author, uid;
    float startPosition[3] = {0.0f, 0.0f, 0.0f};
    float startRotation[4] = {0.0f, 0.0f, 0.0f, 1.0f};
};

struct fvr_target_t {
    fvr_context context = nullptr;
    std::uint32_t width = 0u, height = 0u;
    // The context's own image, or a host's wrapped (not owned): the layout
    // it is in when a frame starts and the one frames leave it in.
    foreverviewer::vk::TextureId color = 0u;
    std::unique_ptr<foreverviewer::vk::Image> host;
    VkImageLayout layoutBefore = VK_IMAGE_LAYOUT_UNDEFINED;
    VkImageLayout layoutAfter = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

    // Or a ring of exported images: the slot being drawn, and the last drawn.
    std::unique_ptr<foreverviewer::vk::SharedFrames> shared;
    foreverviewer::vk::Image *sharedImage = nullptr;
    std::uint32_t nextSlot = 0u;
    std::uint32_t lastSlot = ~0u;
    // Or one of a host's D3D textures, ordered by its shared fence.
    std::shared_ptr<foreverviewer::vk::TimelineFrames> timeline;
    std::uint32_t timelineSlot = 0u;
    // The fence value the timeline last signalled, shared by its targets.
    std::shared_ptr<std::uint64_t> timelineSignal;
    // A ring slot or D3D texture is acquired for the frame being drawn.
    bool slotBegun = false;
    // Or the context's window: frames draw into `color` and are presented.
    std::unique_ptr<foreverviewer::vk::Presenter> presenter;

    // The image frames draw into (for a shared ring, once the frame began).
    foreverviewer::vk::Image &Image() {
        if (shared || timeline) return *sharedImage;
        return host ? *host : context->gpu->ImageOf(color);
    }
};

namespace foreverviewer::render_api {

// The thread's last error (fvr_last_error).
void SetError(std::string message);

inline fvr_result Fail(fvr_result result, std::string message) {
    SetError(std::move(message));
    return result;
}

inline fvr_result Ok() {
    SetError({});
    return FVR_OK;
}

// Reads a caller's struct of `size` bytes into one of this build's,
// leaving fields the caller does not know at their defaults.
template <typename T>
bool ReadDesc(const T *in, T *out) {
    if (in == nullptr || in->size < sizeof(std::uint32_t)) return false;
    std::memset(out, 0, sizeof(T));
    std::memcpy(out, in, std::min<std::size_t>(in->size, sizeof(T)));
    out->size = sizeof(T);
    return true;
}

// Reads element `index` of a caller's array, whose stride is its first
// element's size.
template <typename T>
bool ReadElement(const T *array, std::size_t index, T *out) {
    if (array == nullptr || array->size < sizeof(std::uint32_t)) return false;
    const auto *bytes = reinterpret_cast<const unsigned char *>(array) + index * array->size;
    return ReadDesc(reinterpret_cast<const T *>(bytes), out);
}

// Writes as much of a filled struct as the caller has room for.
template <typename T>
bool WriteInfo(const T &value, T *out) {
    if (out == nullptr || out->size < sizeof(std::uint32_t)) return false;
    const std::uint32_t size = out->size;
    std::memcpy(out, &value, std::min<std::size_t>(size, sizeof(T)));
    out->size = size;
    return true;
}

inline std::string Text(const char *text) { return text != nullptr ? text : ""; }

// Runs an entry point, turning exceptions into results.
template <typename F>
fvr_result Guard(F &&body) {
    try {
        return body();
    } catch (const std::bad_alloc &) {
        return Fail(FVR_ERROR_INTERNAL, "out of memory");
    } catch (const vk::DeviceLost &failure) {
        return Fail(FVR_ERROR_DEVICE, failure.what());
    } catch (const std::exception &failure) {
        return Fail(FVR_ERROR_INTERNAL, failure.what());
    } catch (...) {
        return Fail(FVR_ERROR_INTERNAL, "unknown failure");
    }
}

// Reads an optional fvr_submit (NULL: nothing to wait on or signal).
fvr_result ReadSubmit(const fvr_submit *in, fvr_submit *out);

// Whether a frame can draw into the target now (the context's commands are
// intact, a shared ring's next slot is released); sets the error otherwise.
fvr_result CheckReady(fvr_target_t &target, const fvr_submit &submit);

// Around drawing into a target: BeginFrame begins the device's frame,
// queues the semaphore to wait on and acquires the target's image after it;
// EndFrame leaves a host image in its layout and submits, signalling the
// semaphore (and presents, for a window). AbortFrame ends a frame whose
// drawing failed so that nothing carries over to the next: the waits and
// signals are submitted, a ring slot is handed back; nothing is presented.
void BeginFrame(fvr_target_t &target, const fvr_submit &submit);
void EndFrame(fvr_target_t &target, const fvr_submit &submit, bool present = true);
void AbortFrame(fvr_target_t &target, const fvr_submit &submit) noexcept;

}  // namespace foreverviewer::render_api

#endif
