// The C render interface (include/foreverviewer/render.h) over the
// renderer. It draws only: scenes are built from installed assets, and
// cars are posed by the host each frame; no race is simulated.

#include <foreverviewer/render.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <exception>
#include <stdexcept>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <memory>
#include <new>
#include <optional>
#include <string>
#include <vector>

#include "app/embed/embed_internal.h"
#include "app/render_api/render_api_internal.h"
#include "app/render_api/render_api_window.h"
#include "app/viewer/renderer.h"
#include "app/viewer/standalone_lightmap_cache.h"
#include "app/vk/gpu.h"
#include "format/replay/replay_file.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace fe = foreverviewer::embed;
namespace fd = foreverviewer::embed::detail;
namespace fvk = foreverviewer::vk;
namespace fv = forevervalidator;
namespace sandbox = forevervalidator::experimental;

using namespace foreverviewer::render_api;

namespace {

thread_local std::string lastError;
// fvr_vulkan_requirements_get's answer, kept for the caller until its next
// call on this thread (a function-local thread_local cannot sit in an
// exported function on Windows).
thread_local std::unique_ptr<fvk::DeviceRequirements> requirementsOfThread;

std::optional<fe::Environment> ToEnvironment(std::uint32_t value) {
    if (value > FVR_ENVIRONMENT_STADIUM) return std::nullopt;
    return static_cast<fe::Environment>(value);
}

std::optional<fe::Vehicle> ToVehicle(std::uint32_t value) {
    if (value > FVR_VEHICLE_STADIUM_CAR) return std::nullopt;
    return static_cast<fe::Vehicle>(value);
}

VkFormat ToVkFormat(std::uint32_t format) {
    switch (format) {
    case FVR_FORMAT_RGBA8: return VK_FORMAT_R8G8B8A8_UNORM;
    case FVR_FORMAT_BGRA8: return VK_FORMAT_B8G8R8A8_UNORM;
    default: return VK_FORMAT_UNDEFINED;
    }
}

namespace fa = foreverviewer::assets;

// A host's fvr_file_provider as the renderer's assets::Provider.
class HostFiles final : public fa::Provider {
public:
    explicit HostFiles(const fvr_file_provider &provider) : provider_(provider) {}
    ~HostFiles() override {
        if (provider_.release != nullptr) provider_.release(provider_.user);
    }

    // The sinks never throw into the host's code: a failure is noted and
    // the call's result dropped.
    bool Read(fa::Area area, std::string_view path, std::vector<std::uint8_t> *bytes) const override {
        if (provider_.read == nullptr) return false;
        bytes->clear();
        struct Sink {
            std::vector<std::uint8_t> *bytes;
            bool failed = false;
        } sink{bytes};
        const std::string name(path);
        // The file's size first: its bytes then go in one allocation, even
        // when the host hands them over in pieces.
        if (provider_.stat != nullptr) {
            fvr_file_info info{};
            info.size = sizeof info;
            if (provider_.stat(provider_.user, static_cast<std::uint32_t>(area), name.c_str(), &info) != 0) {
                try {
                    bytes->reserve(static_cast<std::size_t>(info.byte_count));
                } catch (...) {
                }
            }
        }
        const bool found = provider_.read(provider_.user, static_cast<std::uint32_t>(area), name.c_str(), &sink,
                                          [](void *user, const void *data, std::size_t count) {
                                              auto &out = *static_cast<Sink *>(user);
                                              if (out.failed || (data == nullptr && count > 0u)) {
                                                  out.failed = true;
                                                  return;
                                              }
                                              try {
                                                  const auto *begin = static_cast<const std::uint8_t *>(data);
                                                  out.bytes->insert(out.bytes->end(), begin, begin + count);
                                              } catch (...) {
                                                  out.failed = true;
                                              }
                                          }) != 0;
        if (sink.failed) bytes->clear();
        return found && !sink.failed;
    }

    void List(fa::Area area, std::string_view directory, std::vector<fa::FileInfo> *files) const override {
        if (provider_.list == nullptr) return;
        struct Sink {
            std::vector<fa::FileInfo> *files;
            bool failed = false;
        } sink{files};
        const std::size_t before = files->size();
        const std::string name(directory);
        provider_.list(provider_.user, static_cast<std::uint32_t>(area), name.c_str(), &sink,
                       [](void *user, const fvr_file_info *in) {
                           auto &out = *static_cast<Sink *>(user);
                           fvr_file_info info;
                           if (out.failed || !ReadDesc(in, &info) || info.path == nullptr) return;
                           try {
                               out.files->push_back({info.path, info.byte_count, info.stamp});
                           } catch (...) {
                               out.failed = true;
                           }
                       });
        if (sink.failed) files->resize(before);
    }

    std::optional<fa::FileInfo> Stat(fa::Area area, std::string_view path) const override {
        if (provider_.stat == nullptr) return std::nullopt;
        const std::string name(path);
        fvr_file_info info{};
        info.size = sizeof info;
        if (provider_.stat(provider_.user, static_cast<std::uint32_t>(area), name.c_str(), &info) == 0) {
            return std::nullopt;
        }
        return fa::FileInfo{name, info.byte_count, info.stamp};
    }

    std::filesystem::path LocalPath(fa::Area area, std::string_view path) const override {
        if (provider_.local_path == nullptr) return {};
        const std::string name(path);
        char buffer[4096] = {};
        if (provider_.local_path(provider_.user, static_cast<std::uint32_t>(area), name.c_str(), buffer,
                                 sizeof buffer) == 0) {
            return {};
        }
        buffer[sizeof buffer - 1u] = '\0';
        return std::filesystem::u8path(buffer);
    }

private:
    fvr_file_provider provider_;
};

}  // namespace

namespace foreverviewer::render_api {

void SetError(std::string message) { lastError = std::move(message); }

fvr_result ReadSubmit(const fvr_submit *in, fvr_submit *out) {
    *out = {};
    out->size = sizeof *out;
    if (in == nullptr) return FVR_OK;
    if (!ReadDesc(in, out)) return Fail(FVR_ERROR_INVALID_ARGUMENT, "unsized fvr_submit");
    return FVR_OK;
}

namespace {

VkSemaphore Semaphore(std::uint64_t handle) {
    return reinterpret_cast<VkSemaphore>(static_cast<std::uintptr_t>(handle));
}

}  // namespace

fvr_result CheckReady(fvr_target_t &target, const fvr_submit &submit) {
    if (target.context->vulkan->CommandsLost()) {
        return Fail(FVR_ERROR_DEVICE,
                    "a failed frame's commands were lost and image layouts are unknown: recreate the context");
    }
    if (target.timeline) {
        if (submit.signal_value == 0u || submit.wait_semaphore != 0u || submit.signal_semaphore != 0u) {
            return Fail(FVR_ERROR_INVALID_ARGUMENT,
                        "a D3D target needs fvr_submit.signal_value and no semaphores (the fence orders it)");
        }
        // One fence carries both sides' values, so a signal must exceed what
        // was signalled before, ours and (what we wait for) the host's.
        if (submit.signal_value <= *target.timelineSignal || submit.signal_value <= submit.wait_value) {
            return Fail(FVR_ERROR_INVALID_ARGUMENT,
                        "a D3D target's signal_value must exceed its wait_value and the last signal_value");
        }
    }
    if (!target.shared) return FVR_OK;
    const fvk::SharedFrames::Slot &slot = target.shared->At(target.nextSlot);
    if (slot.drawn && !slot.releasePending) {
        return Fail(FVR_ERROR_NOT_READY, "the shared target's next slot was not released");
    }
    return FVR_OK;
}

void BeginFrame(fvr_target_t &target, const fvr_submit &submit) {
    fvk::Gpu &gpu = *target.context->gpu;
    gpu.BeginFrame();
    try {
        if (target.timeline) {
            // The fence is the timeline: wait_value is the host's release.
            target.sharedImage = &target.timeline->Begin(target.timelineSlot, submit.wait_value);
            target.slotBegun = true;
            return;
        }
        const VkPipelineStageFlags waitStage =
                submit.wait_stage != 0u ? submit.wait_stage : VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
        if (submit.wait_semaphore != 0u) {
            gpu.Vulkan().WaitOnNextSubmit(Semaphore(submit.wait_semaphore), waitStage, submit.wait_value);
        }
        if (target.shared) {
            target.sharedImage = &target.shared->Begin();
            target.slotBegun = true;
        }
        if (target.host) {
            // Acquired in the frame's first submission, the one that waits
            // on the host's semaphore, from the wait's stage: whatever later
            // writes the image (in this or a later submission) is ordered
            // after the host's use of it.
            VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            barrier.srcAccessMask = 0u;
            barrier.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
            barrier.oldLayout = target.layoutBefore;
            barrier.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barrier.image = target.host->Handle();
            barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u};
            vkCmdPipelineBarrier(gpu.Outside(), waitStage, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0u, 0u, nullptr, 0u,
                                 nullptr, 1u, &barrier);
            target.host->AssumeLayout(VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        }
    } catch (...) {
        AbortFrame(target, submit);
        throw;
    }
}

void EndFrame(fvr_target_t &target, const fvr_submit &submit, bool present) {
    fvk::Gpu &gpu = *target.context->gpu;
    if (target.host) target.host->Transition(gpu.Outside(), target.layoutAfter);
    if (target.shared && target.slotBegun) {
        target.lastSlot = target.shared->End();
        target.nextSlot = (target.lastSlot + 1u) % target.shared->Count();
    }
    if (target.timeline) {
        if (target.slotBegun) {
            target.timeline->End(submit.signal_value);
            *target.timelineSignal = submit.signal_value;
        }
    } else if (submit.signal_semaphore != 0u) {
        gpu.Vulkan().SignalAtFrameEnd(Semaphore(submit.signal_semaphore), submit.signal_value);
    }
    target.slotBegun = false;
    // Presenting ends the frame (a frame dropped while the swapchain is
    // remade after a resize shows on the next one).
    if (target.presenter && present) {
        target.presenter->Present(gpu.ImageOf(target.color));
        return;
    }
    gpu.EndFrame();
}

void AbortFrame(fvr_target_t &target, const fvr_submit &submit) noexcept {
    fvk::Gpu &gpu = *target.context->gpu;
    if (gpu.CurrentFrame() == nullptr) {
        target.slotBegun = false;
        return;
    }
    // Recording can go on outside a pass; the target is handed back as a
    // finished frame would, with the semaphores the host waits for.
    gpu.AbandonPass();
    try {
        if (target.host) target.host->Transition(gpu.Outside(), target.layoutAfter);
        if (target.shared && target.slotBegun) {
            target.lastSlot = target.shared->End();
            target.nextSlot = (target.lastSlot + 1u) % target.shared->Count();
        }
        if (target.timeline && target.slotBegun) {
            target.timeline->End(submit.signal_value);
            *target.timelineSignal = submit.signal_value;
        } else if (!target.timeline && submit.signal_semaphore != 0u) {
            gpu.Vulkan().SignalAtFrameEnd(Semaphore(submit.signal_semaphore), submit.signal_value);
        }
    } catch (...) {
        // The frame goes out without these; AbandonFrame still submits.
    }
    target.slotBegun = false;
    gpu.AbandonFrame();
}

}  // namespace foreverviewer::render_api

extern "C" {

FVR_API std::uint32_t fvr_version(void) { return FVR_VERSION; }

FVR_API std::int32_t fvr_version_compatible(std::uint32_t headerVersion) {
    const std::uint32_t major = headerVersion >> 22, minor = (headerVersion >> 12) & 0x3ffu;
    if (major != FVR_VERSION_MAJOR) return 0;
    if (major == 0u) return minor == FVR_VERSION_MINOR ? 1 : 0;
    return minor <= FVR_VERSION_MINOR ? 1 : 0;
}

FVR_API const char *fvr_last_error(void) { return lastError.c_str(); }

// --- context -----------------------------------------------------------

FVR_API fvr_result fvr_vulkan_requirements_get(void *physicalDevice, fvr_vulkan_requirements *out) {
    return Guard([&]() -> fvr_result {
        if (out == nullptr || out->size < sizeof(std::uint32_t)) {
            return Fail(FVR_ERROR_INVALID_ARGUMENT, "requirements: null or unsized output");
        }
        fvr_vulkan_requirements value{};
        value.size = sizeof value;
        const std::uint32_t instanceVersion =
                out->size >= offsetof(fvr_vulkan_requirements, api_version) + sizeof(std::uint32_t) &&
                                out->api_version != 0u
                        ? out->api_version
                        : VK_API_VERSION_1_2;
        std::unique_ptr<fvk::DeviceRequirements> &requirements = requirementsOfThread;
        if (physicalDevice == nullptr) {
            requirements.reset();
            value.api_version = VK_API_VERSION_1_2;
        } else {
            try {
                requirements = fvk::Requirements(static_cast<VkPhysicalDevice>(physicalDevice), instanceVersion);
            } catch (const std::exception &failure) {
                return Fail(FVR_ERROR_UNSUPPORTED, failure.what());
            }
            value.api_version = requirements->apiVersion;
            value.instance_extensions = requirements->instanceExtensions.data();
            value.instance_extension_count = static_cast<std::uint32_t>(requirements->instanceExtensions.size());
            value.device_extensions = requirements->deviceExtensions.data();
            value.device_extension_count = static_cast<std::uint32_t>(requirements->deviceExtensions.size());
            value.features_chain = &requirements->features2;
        }
        WriteInfo(value, out);
        return Ok();
    });
}

FVR_API fvr_result fvr_context_create(const fvr_context_desc *in, fvr_context *out) {
    return Guard([&]() -> fvr_result {
        fvr_context_desc desc;
        if (!ReadDesc(in, &desc) || out == nullptr) {
            return Fail(FVR_ERROR_INVALID_ARGUMENT, "context: null or unsized desc");
        }
        *out = nullptr;
        const bool hasInstall = desc.packs_directory != nullptr && *desc.packs_directory != '\0';
        fvr_file_provider hostFiles{};
        if (desc.files != nullptr && !ReadDesc(desc.files, &hostFiles)) {
            return Fail(FVR_ERROR_INVALID_ARGUMENT, "context: unsized files provider");
        }
        fvr_window_desc window{};
        if (desc.window != nullptr) {
            if (!ReadDesc(desc.window, &window) || desc.host_vulkan != nullptr) {
                return Fail(FVR_ERROR_INVALID_ARGUMENT, "context: unsized window, or a window with host_vulkan");
            }
            if (foreverviewer::render_api::WindowExtension(window.platform) == nullptr) {
                return Fail(FVR_ERROR_UNSUPPORTED, "context: this build cannot present to that window platform");
            }
        }
        if (!hasInstall && desc.files == nullptr) {
            return Fail(FVR_ERROR_INVALID_ARGUMENT, "context: packs_directory or files is required");
        }
        fvr_host_vulkan host{};
        if (desc.host_vulkan != nullptr) {
            if (!ReadDesc(desc.host_vulkan, &host) || host.instance == nullptr ||
                host.physical_device == nullptr || host.device == nullptr) {
                return Fail(FVR_ERROR_INVALID_ARGUMENT, "context: incomplete host_vulkan");
            }
        }
        auto context = std::make_unique<fvr_context_t>();
        context->options.packDirectory = Text(desc.packs_directory);
        context->options.gameDataDirectory = Text(desc.game_data_directory);
        context->options.cacheDirectory = Text(desc.cache_directory);
        context->options.lightingThreads = desc.lighting_threads;
        // Every file comes through one stack of providers: the host's added
        // files, its provider, downloads, then the installed game.
        std::vector<std::shared_ptr<const fa::Provider>> layers;
        context->memoryFiles = std::make_shared<fa::MemoryProvider>();
        layers.push_back(context->memoryFiles);
        if (desc.files != nullptr) layers.push_back(std::make_shared<HostFiles>(hostFiles));
        if (desc.downloads_directory != nullptr && *desc.downloads_directory != '\0') {
            fa::Install downloads;
            downloads.downloads = std::filesystem::u8path(desc.downloads_directory);
            layers.push_back(fa::OpenInstall(downloads));
        }
        if (hasInstall) {
            fa::Install overrides;
            overrides.gameData = std::filesystem::u8path(context->options.gameDataDirectory);
            std::string findError;
            const std::optional<fa::Install> install =
                    fa::FindInstall(std::filesystem::u8path(desc.packs_directory), &findError, &overrides);
            if (!install) return Fail(FVR_ERROR_INSTALLATION, findError);
            context->options.gameDataDirectory = install->gameData.u8string();
            layers.push_back(fa::OpenInstall(*install));
        }
        context->options.assets = fa::Layer(std::move(layers));
        // The installation is checked now, so that a bad path fails here.
        fd::Installation installation;
        std::string error;
        if (!fd::OpenInstallation(context->options, &installation, &error)) {
            return Fail(FVR_ERROR_INSTALLATION, error);
        }
        try {
            fvk::DeviceOptions options;
            options.validation = (desc.flags & FVR_CONTEXT_VALIDATION) != 0u;
            options.videoEncode = (desc.flags & FVR_CONTEXT_VIDEO_ENCODE) != 0u && desc.host_vulkan == nullptr;
            options.noFloat64 = (desc.flags & FVR_CONTEXT_NO_FLOAT64) != 0u;
            context->fullQuality = (desc.flags & FVR_CONTEXT_FULL_QUALITY) != 0u;
            if (desc.physical_device != 0u) options.physicalDeviceIndex = desc.physical_device - 1u;
            if (desc.window != nullptr) {
                options.instanceExtensions = {VK_KHR_SURFACE_EXTENSION_NAME, foreverviewer::render_api::WindowExtension(window.platform)};
                options.createSurface = [window](VkInstance instance) { return foreverviewer::render_api::CreateSurface(instance, window); };
            }
            if (desc.host_vulkan != nullptr) {
                fvk::HostDevice device;
                device.instance = static_cast<VkInstance>(host.instance);
                device.physical = static_cast<VkPhysicalDevice>(host.physical_device);
                device.device = static_cast<VkDevice>(host.device);
                if (host.api_version != 0u) device.apiVersion = host.api_version;
                device.queueFamily = host.queue_family;
                device.queueIndex = host.queue_index;
                if (host.lock_queue != nullptr && host.unlock_queue != nullptr) {
                    device.lockQueue = [lock = host.lock_queue, user = host.queue_user]() { lock(user); };
                    device.unlockQueue = [unlock = host.unlock_queue, user = host.queue_user]() { unlock(user); };
                }
                options.host = std::move(device);
            }
            context->device = std::make_unique<fvk::Device>(options);
            context->vulkan = std::make_unique<fvk::Context>(
                    *context->device, foreverviewer::Renderer::RecordingThreads());
            context->gpu = std::make_unique<fvk::Gpu>(*context->vulkan);
        } catch (const std::exception &failure) {
            return Fail(FVR_ERROR_DEVICE, std::string("no usable Vulkan device: ") + failure.what());
        }
        context->deviceName = context->device->Name();
        context->options.gpu = context->gpu.get();
        *out = context.release();
        return Ok();
    });
}

FVR_API void fvr_scene_destroy(fvr_scene scene);
FVR_API void fvr_target_destroy(fvr_target target);

FVR_API void fvr_context_destroy(fvr_context context) {
    if (context == nullptr) return;
    try {
        context->vulkan->Drain();
        while (!context->extras.empty()) {
            auto destroy = std::move(context->extras.begin()->second);
            context->extras.erase(context->extras.begin());
            destroy();
        }
        while (!context->scenes.empty()) fvr_scene_destroy(context->scenes.back());
        while (!context->targets.empty()) fvr_target_destroy(context->targets.back());
        context->vulkan->Drain();
        context->gpu.reset();
        context->vulkan.reset();
        context->device.reset();
    } catch (...) {
    }
    delete context;
}

FVR_API fvr_result fvr_context_get_vulkan(fvr_context context, fvr_vulkan_handles *handles) {
    if (context == nullptr || handles == nullptr) {
        return Fail(FVR_ERROR_INVALID_ARGUMENT, "get_vulkan: null argument");
    }
    fvr_vulkan_handles value{};
    value.size = sizeof value;
    value.instance = context->device->Instance();
    value.physical_device = context->device->Physical();
    value.device = context->device->Handle();
    value.queue = context->device->Queue();
    value.queue_family = context->device->QueueFamily();
    value.api_version = context->device->ApiVersion();
    value.device_name = context->deviceName.c_str();
    VkPhysicalDeviceIDProperties id{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES};
    VkPhysicalDeviceProperties2 properties{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
    properties.pNext = &id;
    vkGetPhysicalDeviceProperties2(context->device->Physical(), &properties);
    std::memcpy(value.device_uuid, id.deviceUUID, sizeof value.device_uuid);
    std::memcpy(value.driver_uuid, id.driverUUID, sizeof value.driver_uuid);
    std::memcpy(value.device_luid, id.deviceLUID, sizeof value.device_luid);
    value.device_luid_valid = id.deviceLUIDValid;
    value.software = context->device->Software() ? 1u : 0u;
    if (!WriteInfo(value, handles)) return Fail(FVR_ERROR_INVALID_ARGUMENT, "get_vulkan: unsized output");
    return Ok();
}

FVR_API fvr_result fvr_context_wait_idle(fvr_context context) {
    if (context == nullptr) return Fail(FVR_ERROR_INVALID_ARGUMENT, "wait_idle: null context");
    return Guard([&]() -> fvr_result {
        context->vulkan->Drain();
        return Ok();
    });
}

FVR_API fvr_result fvr_context_save_caches(fvr_context context) {
    if (context == nullptr) return Fail(FVR_ERROR_INVALID_ARGUMENT, "save_caches: null context");
    return Guard([&]() -> fvr_result {
        context->vulkan->SaveCaches();
        return Ok();
    });
}

FVR_API fvr_result fvr_context_add_file(fvr_context context, std::uint32_t area, const char *path,
                                        const void *bytes, std::size_t byteCount, std::uint64_t stamp) {
    return Guard([&]() -> fvr_result {
        if (context == nullptr || path == nullptr || (bytes == nullptr && byteCount > 0u) ||
            area > FVR_AREA_DOWNLOADS) {
            return Fail(FVR_ERROR_INVALID_ARGUMENT, "add_file: null argument or unknown area");
        }
        const auto *begin = static_cast<const std::uint8_t *>(bytes);
        context->memoryFiles->Add(static_cast<fa::Area>(area), path,
                                  std::vector<std::uint8_t>(begin, begin + byteCount), stamp);
        return Ok();
    });
}

// --- scenes ------------------------------------------------------------

namespace {

// Light-map cache keys match the embed API's, so both share bakes.
std::filesystem::path MapCachePath(const fe::Options &options, const fd::Installation &installation,
                                   const std::vector<std::uint8_t> &challenge) {
    if (options.cacheDirectory.empty()) return {};
    fd::CacheKey challengeKey;
    challengeKey.Bytes(challenge.data(), challenge.size());
    fd::CacheKey key;
    key.U64(foreverviewer::StandaloneLightMapCacheVersion);
    key.Text("race");
    key.U64(challengeKey.Value());
    key.Bytes(installation.displayConfig.data(), installation.displayConfig.size());
    key.Text("parity-pc3-high-no-aa-no-motion-blur-v1");
    fd::AddPackIdentity(key, *installation.files);
    return std::filesystem::path(options.cacheDirectory) / key.FileName();
}

std::filesystem::path BlocksCachePath(const fe::Options &options, const fd::Installation &installation,
                                      const fe::Scene &scene) {
    if (options.cacheDirectory.empty()) return {};
    fd::CacheKey key;
    key.U64(foreverviewer::StandaloneLightMapCacheVersion);
    key.Text(scene.name);
    key.U64(static_cast<std::uint64_t>(scene.environment));
    key.U64(static_cast<std::uint64_t>(scene.vehicle));
    key.Text(scene.mood);
    key.U64(scene.decoration ? 1u : 0u);
    for (const std::uint32_t extent : scene.size) key.U64(extent);
    for (const fe::Block &block : scene.blocks) {
        key.Text(block.name);
        key.U64(block.x);
        key.U64(block.y);
        key.U64(block.z);
        key.U64(block.direction);
        key.U64(block.variant);
        key.U64(block.ground ? 1u : 0u);
    }
    key.U64(scene.lightMapAtlasLimit);
    key.Bytes(&scene.lightMapShadowScale, sizeof scene.lightMapShadowScale);
    key.Bytes(installation.displayConfig.data(), installation.displayConfig.size());
    key.Text("parity-pc3-high-no-aa-no-motion-blur-v1");
    fd::AddPackIdentity(key, *installation.files);
    return std::filesystem::path(options.cacheDirectory) / key.FileName();
}

struct SceneUpload {
    std::filesystem::path cachePath;
    std::string vehicleSkin, ghostSkin;
    std::uint32_t atlasLimit = 0u;
    float shadowScale = 1.0f;
    bool lightingInBackground = false;
    sandbox::PhysicsSandboxRenderSceneHandle renderScene;
    // The track's custom music (its information panel).
    std::string customMusicPath;
};

// Opens a renderer on the context's device and uploads the scene to it.
fvr_result Upload(fvr_context context, fvr_scene_t &scene, const fd::Installation &installation,
                  SceneUpload upload) {
    auto renderer = std::make_unique<foreverviewer::Renderer>();
    renderer->SetParityDisplayTarget();
    renderer->SetFullQuality(context->fullQuality);
    renderer->SetHudEnabled(false);
    renderer->SetLocalVehicleVisible(true);
    renderer->SetScenePrestartDurationMs(0u);
    renderer->SetLightMapCachePath(std::move(upload.cachePath));
    renderer->SetLightMapBakeThreadCount(context->options.lightingThreads);
    renderer->SetLightMapAtlasLimit(upload.atlasLimit);
    renderer->SetLightMapShadowExtentScale(upload.shadowScale);
    renderer->SetLightMapBakeInBackground(upload.lightingInBackground);
    std::string error;
    fd::UseGpuCaches(context->options.gpu, context->options.cacheDirectory);
    if (!renderer->OpenExternal(*context->gpu, &error)) return Fail(FVR_ERROR_DEVICE, error);
    if (!renderer->UploadScene(std::move(upload.renderScene), *installation.files,
                               fd::EnvironmentPackName(scene.environment),
                               fd::VehiclePackName(scene.vehicle), scene.state.mapMood,
                               scene.name, scene.author, scene.uid, upload.vehicleSkin, upload.ghostSkin,
                               std::string(), &error)) {
        return Fail(FVR_ERROR_LOAD, error);
    }
    renderer->SetTrackMusic(*installation.files, upload.customMusicPath);
    context->options.gpu->Vulkan().SaveCaches();
    scene.renderer = std::move(renderer);
    scene.files = installation.files;
    return Ok();
}

// The context's scene builder, made on first use from the installation's
// packs (which it then keeps).
fvr_result SceneLoader(fvr_context context, fd::Installation &installation, bool ghost,
                       sandbox::MapSceneLoader **loader) {
    std::unique_ptr<sandbox::MapSceneLoader> &kept = context->sceneLoaders[ghost ? 1 : 0];
    if (!kept) {
        sandbox::PhysicsSandboxOptions options = installation.sandboxOptions;
        options.enableGhostVehicleVisual = ghost;
        auto created = sandbox::MapSceneLoader::Create(std::move(*installation.assets), options);
        if (!created) {
            return Fail(FVR_ERROR_INSTALLATION, "scene builder: " + fd::SandboxErrorText(created.Error()));
        }
        kept = std::make_unique<sandbox::MapSceneLoader>(std::move(created).Value());
    }
    *loader = kept.get();
    return FVR_OK;
}

void Register(fvr_context context, std::unique_ptr<fvr_scene_t> scene, fvr_scene *out) {
    scene->context = context;
    scene->resting = scene->state;
    context->scenes.push_back(scene.get());
    *out = scene.release();
}

}  // namespace

FVR_API fvr_result fvr_scene_load_map(fvr_context context, const fvr_map_desc *in,
                                      fvr_scene *out) {
    return Guard([&]() -> fvr_result {
        fvr_map_desc desc;
        if (context == nullptr || out == nullptr || !ReadDesc(in, &desc)) {
            return Fail(FVR_ERROR_INVALID_ARGUMENT, "load_map: null argument or unsized desc");
        }
        *out = nullptr;
        std::vector<std::uint8_t> challenge;
        if (desc.bytes != nullptr && desc.byte_count > 0u) {
            const auto *bytes = static_cast<const std::uint8_t *>(desc.bytes);
            challenge.assign(bytes, bytes + desc.byte_count);
        } else if (desc.path != nullptr) {
            if (!fd::ReadFileBytes(std::filesystem::u8path(desc.path), &challenge)) {
                return Fail(FVR_ERROR_LOAD, std::string("load_map: cannot read ") + desc.path);
            }
        } else {
            return Fail(FVR_ERROR_INVALID_ARGUMENT, "load_map: no path or bytes");
        }
        ReplayFile file;
        const ReplayFileReadError read =
                ReadChallengeBytes(challenge.data(), challenge.size(), &file);
        if (read != ReplayFileReadError::Success) {
            return Fail(FVR_ERROR_LOAD, std::string("not a readable Challenge.Gbx (") +
                                                ReplayFileReadErrorName(read) + ")");
        }
        const ReplayChallengeMetadata &metadata = file.ChallengeMetadata();

        fd::Installation installation;
        std::string error;
        if (!fd::OpenInstallation(context->options, &installation, &error)) {
            return Fail(FVR_ERROR_INSTALLATION, error);
        }
        const CPlugMaterial::DeviceScope deviceScope(installation.renderDevice);
        sandbox::MapSceneLoader *loader = nullptr;
        if (const fvr_result result =
                    // Maps always carry the ghost car (hidden until posed), as a
                    // race builds them: the same scene keys the same light-map
                    // cache entry, which races may have baked already.
                    SceneLoader(context, installation, true, &loader);
            result != FVR_OK) {
            return result;
        }
        auto scene = std::make_unique<fvr_scene_t>();
        auto loaded = loader->LoadMap(
                {reinterpret_cast<const std::byte *>(challenge.data()), challenge.size()},
                fv::ReplayIdentity{metadata.mapIdentifier.id + ".Challenge.Gbx"});
        if (!loaded) return Fail(FVR_ERROR_LOAD, "map: " + fd::SandboxErrorText(loaded.Error()));
        sandbox::MapSceneView view = std::move(loaded).Value();
        scene->state = sandbox::RestingStateView(view);
        const auto environment = fd::FromMapEnvironment(scene->state.mapEnvironment);
        const auto vehicle = fd::FromVehicleModel(scene->state.vehicleModel);
        if (!environment || !vehicle) {
            return Fail(FVR_ERROR_LOAD, "the map's environment or car is not TMUF's");
        }
        scene->environment = *environment;
        scene->vehicle = *vehicle;
        scene->mood = scene->state.mapMood;
        scene->name = scene->state.mapName;
        scene->author = scene->state.mapAuthor;
        scene->uid = metadata.mapIdentifier.id;
        const auto &car = scene->state.car;
        scene->startPosition[0] = car.position.x;
        scene->startPosition[1] = car.position.y;
        scene->startPosition[2] = car.position.z;
        scene->startRotation[0] = car.rotationX;
        scene->startRotation[1] = car.rotationY;
        scene->startRotation[2] = car.rotationZ;
        scene->startRotation[3] = car.rotationW;
        SceneUpload upload;
        upload.cachePath = MapCachePath(context->options, installation, challenge);
        upload.vehicleSkin = Text(desc.vehicle_skin);
        upload.ghostSkin = Text(desc.ghost_skin);
        upload.lightingInBackground = (desc.flags & FVR_SCENE_LIGHTING_IN_BACKGROUND) != 0u;
        // A map with a mod shows its textures, as the game does.
        installation.files = fa::WithTrackMod(std::move(installation.files),
                                              fd::EnvironmentPackName(scene->environment), metadata.modPackPath);
        upload.renderScene = std::move(view.renderScene);
        upload.customMusicPath = metadata.customMusicPath;
        if (const fvr_result result = Upload(context, *scene, installation, std::move(upload));
            result != FVR_OK) {
            return result;
        }
        Register(context, std::move(scene), out);
        return Ok();
    });
}

FVR_API fvr_result fvr_scene_load_blocks(fvr_context context, const fvr_blocks_desc *in,
                                         fvr_scene *out) {
    return Guard([&]() -> fvr_result {
        fvr_blocks_desc desc;
        if (context == nullptr || out == nullptr || !ReadDesc(in, &desc)) {
            return Fail(FVR_ERROR_INVALID_ARGUMENT, "load_blocks: null argument or unsized desc");
        }
        *out = nullptr;
        const auto environment = ToEnvironment(desc.environment);
        const auto vehicle = ToVehicle(desc.vehicle);
        if (!environment || !vehicle) {
            return Fail(FVR_ERROR_INVALID_ARGUMENT, "load_blocks: unknown environment or vehicle");
        }
        if (desc.block_count > 0u && desc.blocks == nullptr) {
            return Fail(FVR_ERROR_INVALID_ARGUMENT, "load_blocks: null blocks");
        }
        fe::Scene request;
        request.name = Text(desc.name);
        request.environment = *environment;
        request.vehicle = *vehicle;
        if (desc.mood != nullptr && *desc.mood != '\0') request.mood = desc.mood;
        if (desc.grid[0] != 0u) request.size = {{desc.grid[0], desc.grid[1], desc.grid[2]}};
        request.decoration = (desc.flags & FVR_SCENE_NO_DECORATION) == 0u;
        request.lightMapAtlasLimit = desc.light_map_atlas_limit;
        request.lightMapShadowScale =
                desc.light_map_shadow_scale > 0.0f ? desc.light_map_shadow_scale : 1.0f;
        request.blocks.reserve(desc.block_count);
        for (std::uint32_t index = 0u; index < desc.block_count; ++index) {
            fvr_block block;
            if (!ReadElement(desc.blocks, index, &block)) {
                return Fail(FVR_ERROR_INVALID_ARGUMENT, "load_blocks: unsized block");
            }
            request.blocks.push_back({Text(block.name), block.x, block.y, block.z,
                                      block.direction, block.variant,
                                      (block.flags & FVR_BLOCK_GROUND) != 0u});
        }

        fd::Installation installation;
        std::string error;
        if (!fd::OpenInstallation(context->options, &installation, &error)) {
            return Fail(FVR_ERROR_INSTALLATION, error);
        }
        const CPlugMaterial::DeviceScope deviceScope(installation.renderDevice);
        sandbox::MapSceneLoader *loader = nullptr;
        if (const fvr_result result =
                    SceneLoader(context, installation, (desc.flags & FVR_SCENE_GHOST_CAR) != 0u, &loader);
            result != FVR_OK) {
            return result;
        }
        auto scene = std::make_unique<fvr_scene_t>();
        sandbox::PhysicsSandboxAuthoredScene authored;
        authored.name = request.name;
        authored.environment = fd::ToMapEnvironment(request.environment);
        authored.vehicle = fd::ToVehicleModel(request.vehicle);
        authored.mood = request.mood;
        authored.size = request.size;
        authored.decoration = request.decoration;
        for (const fe::Block &block : request.blocks) {
            authored.blocks.push_back({block.name, block.x, block.y, block.z, block.direction,
                                       block.variant, block.ground});
        }
        auto loaded = loader->LoadAuthored(authored);
        if (!loaded) return Fail(FVR_ERROR_LOAD, fd::SandboxErrorText(loaded.Error()));
        sandbox::MapSceneView view = std::move(loaded).Value();
        scene->state = sandbox::RestingStateView(view);
        scene->environment = request.environment;
        scene->vehicle = request.vehicle;
        scene->mood = scene->state.mapMood;
        scene->name = request.name;
        SceneUpload upload;
        upload.cachePath = BlocksCachePath(context->options, installation, request);
        upload.vehicleSkin = Text(desc.vehicle_skin);
        upload.ghostSkin = Text(desc.ghost_skin);
        upload.lightingInBackground = (desc.flags & FVR_SCENE_LIGHTING_IN_BACKGROUND) != 0u;
        upload.atlasLimit = request.lightMapAtlasLimit;
        upload.shadowScale = request.lightMapShadowScale;
        upload.renderScene = std::move(view.renderScene);
        if (const fvr_result result = Upload(context, *scene, installation, std::move(upload));
            result != FVR_OK) {
            return result;
        }
        Register(context, std::move(scene), out);
        return Ok();
    });
}

FVR_API void fvr_scene_destroy(fvr_scene scene) {
    if (scene == nullptr) return;
    fvr_context context = scene->context;
    try {
        context->vulkan->Drain();
        scene->renderer.reset();
    } catch (...) {
    }
    auto &scenes = context->scenes;
    scenes.erase(std::remove(scenes.begin(), scenes.end(), scene), scenes.end());
    delete scene;
}

FVR_API std::int32_t fvr_scene_lighting_pending(fvr_scene scene) {
    return scene != nullptr && scene->renderer && scene->renderer->LightMapBakePending() ? 1 : 0;
}

FVR_API fvr_result fvr_scene_get_info(fvr_scene scene, fvr_scene_info *info) {
    if (scene == nullptr || info == nullptr) {
        return Fail(FVR_ERROR_INVALID_ARGUMENT, "scene_get_info: null argument");
    }
    fvr_scene_info value{};
    value.size = sizeof value;
    value.environment = static_cast<std::uint32_t>(scene->environment);
    value.vehicle = static_cast<std::uint32_t>(scene->vehicle);
    value.mood = scene->mood.c_str();
    value.name = scene->name.c_str();
    value.author = scene->author.c_str();
    value.uid = scene->uid.c_str();
    std::copy_n(scene->startPosition, 3, value.start_position);
    std::copy_n(scene->startRotation, 4, value.start_rotation);
    if (!WriteInfo(value, info)) return Fail(FVR_ERROR_INVALID_ARGUMENT, "scene_get_info: unsized output");
    return Ok();
}

// --- car skins -----------------------------------------------------------

FVR_API fvr_result fvr_scene_set_vehicle_skin_bytes(fvr_scene scene, const void *zip, size_t byte_count) {
    return Guard([&]() -> fvr_result {
        if (scene == nullptr || !scene->renderer || (zip == nullptr && byte_count != 0u))
            return Fail(FVR_ERROR_INVALID_ARGUMENT, "scene_set_vehicle_skin: no scene or no bytes");
        const auto *begin = static_cast<const std::uint8_t *>(zip);
        const std::vector<std::uint8_t> bytes(begin, begin + byte_count);
        if (!scene->renderer->SetVehicleSkin(bytes))
            return Fail(FVR_ERROR_LOAD, "scene_set_vehicle_skin: the skin has no car image (Diffuse.dds)");
        return Ok();
    });
}

FVR_API fvr_result fvr_scene_set_vehicle_skin(fvr_scene scene, const char *skin) {
    return Guard([&]() -> fvr_result {
        if (scene == nullptr || !scene->renderer) return Fail(FVR_ERROR_INVALID_ARGUMENT, "scene_set_vehicle_skin: no scene");
        std::vector<std::uint8_t> bytes;
        if (skin != nullptr && *skin != '\0') {
            const fa::GameFile file = scene->files ? fa::FindUserContent(*scene->files, skin) : fa::GameFile{};
            if (file.empty() || !file.Read(&bytes)) {
                std::ifstream local(std::filesystem::u8path(skin), std::ios::binary);
                if (!local) return Fail(FVR_ERROR_LOAD, std::string("scene_set_vehicle_skin: no skin ") + skin);
                bytes.assign(std::istreambuf_iterator<char>(local), std::istreambuf_iterator<char>());
            }
        }
        return fvr_scene_set_vehicle_skin_bytes(scene, bytes.data(), bytes.size());
    });
}

FVR_API fvr_result fvr_context_profile_vehicle_skin(fvr_context context, uint32_t vehicle, char *buffer,
                                                    size_t buffer_size, size_t *length) {
    return Guard([&]() -> fvr_result {
        const auto model = ToVehicle(vehicle);
        if (context == nullptr || !model || (buffer == nullptr && buffer_size != 0u))
            return Fail(FVR_ERROR_INVALID_ARGUMENT, "context_profile_vehicle_skin: bad argument");
        std::string skin, error;
        if (!foreverviewer::embed::ProfileVehicleSkin(context->options, *model, &skin, &error)) return Fail(FVR_ERROR_LOAD, error);
        if (length != nullptr) *length = skin.size();
        if (buffer_size <= skin.size())
            return Fail(FVR_ERROR_TOO_SMALL, "context_profile_vehicle_skin: buffer too small");
        std::copy(skin.begin(), skin.end(), buffer);
        buffer[skin.size()] = '\0';
        return Ok();
    });
}

FVR_API fvr_result fvr_context_vehicle_skins(fvr_context context, uint32_t vehicle,
                                             void (*each)(void *user, const char *skin), void *user,
                                             uint32_t *count) {
    return Guard([&]() -> fvr_result {
        const auto model = ToVehicle(vehicle);
        if (context == nullptr || !model) return Fail(FVR_ERROR_INVALID_ARGUMENT, "context_vehicle_skins: bad argument");
        std::vector<std::string> skins;
        std::string error;
        if (!foreverviewer::embed::InstalledVehicleSkins(context->options, *model, &skins, &error)) return Fail(FVR_ERROR_LOAD, error);
        if (count != nullptr) *count = static_cast<std::uint32_t>(skins.size());
        if (each != nullptr)
            for (const std::string &skin : skins) each(user, skin.c_str());
        return Ok();
    });
}

// --- targets -------------------------------------------------------------

namespace {

fvr_result MakeTarget(fvr_context context, std::uint32_t width, std::uint32_t height, VkFormat format,
                      std::unique_ptr<fvr_target_t> *made) {
    if (width == 0u || height == 0u || width > 16384u || height > 16384u) {
        return Fail(FVR_ERROR_INVALID_ARGUMENT, "target: size out of range");
    }
    if (format == VK_FORMAT_UNDEFINED) return Fail(FVR_ERROR_INVALID_ARGUMENT, "target: unsupported format");
    auto target = std::make_unique<fvr_target_t>();
    fvk::ImageDesc desc;
    desc.format = format;
    desc.width = width;
    desc.height = height;
    desc.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    target->color = context->gpu->CreateTexture(desc, "fvr target");
    target->context = context;
    target->width = width;
    target->height = height;
    *made = std::move(target);
    return FVR_OK;
}

}  // namespace

FVR_API fvr_result fvr_target_create(fvr_context context, const fvr_target_desc *in, fvr_target *out) {
    return Guard([&]() -> fvr_result {
        fvr_target_desc desc;
        if (context == nullptr || out == nullptr || !ReadDesc(in, &desc)) {
            return Fail(FVR_ERROR_INVALID_ARGUMENT, "target_create: null argument or unsized desc");
        }
        *out = nullptr;
        std::unique_ptr<fvr_target_t> target;
        if (const fvr_result result =
                    MakeTarget(context, desc.width, desc.height, ToVkFormat(desc.format), &target);
            result != FVR_OK) {
            return result;
        }
        context->targets.push_back(target.get());
        *out = target.release();
        return Ok();
    });
}

FVR_API fvr_result fvr_target_wrap_vulkan(fvr_context context, const fvr_vulkan_image_desc *in,
                                          fvr_target *out) {
    return Guard([&]() -> fvr_result {
        fvr_vulkan_image_desc desc;
        if (context == nullptr || out == nullptr || !ReadDesc(in, &desc) || desc.image == 0u) {
            return Fail(FVR_ERROR_INVALID_ARGUMENT, "wrap_vulkan: null argument or unsized desc");
        }
        *out = nullptr;
        const auto format = static_cast<VkFormat>(desc.format);
        if (format != VK_FORMAT_R8G8B8A8_UNORM && format != VK_FORMAT_B8G8R8A8_UNORM) {
            return Fail(FVR_ERROR_UNSUPPORTED, "wrap_vulkan: format must be R8G8B8A8 or B8G8R8A8 UNORM");
        }
        constexpr VkImageUsageFlags Needed = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        if ((desc.usage & Needed) != Needed) {
            return Fail(FVR_ERROR_INVALID_ARGUMENT,
                        "wrap_vulkan: the image needs COLOR_ATTACHMENT, SAMPLED, TRANSFER_SRC and TRANSFER_DST usage");
        }
        if (desc.width == 0u || desc.height == 0u) {
            return Fail(FVR_ERROR_INVALID_ARGUMENT, "wrap_vulkan: empty image");
        }
        auto target = std::make_unique<fvr_target_t>();
        target->context = context;
        target->width = desc.width;
        target->height = desc.height;
        target->layoutBefore = static_cast<VkImageLayout>(desc.layout_before);
        target->layoutAfter = desc.layout_after != 0u ? static_cast<VkImageLayout>(desc.layout_after)
                                                      : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        fvk::ImageDesc imageDesc;
        imageDesc.format = format;
        imageDesc.width = desc.width;
        imageDesc.height = desc.height;
        imageDesc.usage = desc.usage;
        target->host = std::make_unique<fvk::Image>(
                context->gpu->GetDevice(), reinterpret_cast<VkImage>(static_cast<std::uintptr_t>(desc.image)),
                imageDesc, target->layoutBefore, "fvr host target");
        context->targets.push_back(target.get());
        *out = target.release();
        return Ok();
    });
}

FVR_API fvr_result fvr_target_create_window(fvr_context context, const fvr_window_target_desc *in,
                                            fvr_target *out) {
    return Guard([&]() -> fvr_result {
        fvr_window_target_desc desc;
        if (context == nullptr || out == nullptr || !ReadDesc(in, &desc)) {
            return Fail(FVR_ERROR_INVALID_ARGUMENT, "create_window: null argument or unsized desc");
        }
        *out = nullptr;
        if (context->gpu->GetDevice().Surface() == VK_NULL_HANDLE) {
            return Fail(FVR_ERROR_INVALID_ARGUMENT, "create_window: the context has no window");
        }
        for (const fvr_target other : context->targets) {
            if (other->presenter) return Fail(FVR_ERROR_INVALID_ARGUMENT, "create_window: the window has a target");
        }
        std::unique_ptr<fvr_target_t> target;
        if (const fvr_result result =
                    MakeTarget(context, desc.width, desc.height, VK_FORMAT_R8G8B8A8_UNORM, &target);
            result != FVR_OK) {
            return result;
        }
        try {
            target->presenter = std::make_unique<fvk::Presenter>(*context->gpu, desc.width, desc.height,
                                                                 (desc.flags & FVR_PRESENT_NO_VSYNC) == 0u);
        } catch (...) {
            context->gpu->DestroyTexture(target->color);
            throw;
        }
        context->targets.push_back(target.get());
        *out = target.release();
        return Ok();
    });
}

FVR_API fvr_result fvr_target_resize(fvr_target target, std::uint32_t width, std::uint32_t height) {
    return Guard([&]() -> fvr_result {
        if (target == nullptr || !target->presenter) {
            return Fail(FVR_ERROR_INVALID_ARGUMENT, "resize: not a window target");
        }
        if (width == 0u || height == 0u || width > 16384u || height > 16384u) {
            return Fail(FVR_ERROR_INVALID_ARGUMENT, "resize: size out of range");
        }
        fvr_context context = target->context;
        context->vulkan->Drain();
        context->gpu->DestroyTexture(target->color);
        fvk::ImageDesc desc;
        desc.format = VK_FORMAT_R8G8B8A8_UNORM;
        desc.width = width;
        desc.height = height;
        desc.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        target->color = context->gpu->CreateTexture(desc, "fvr target");
        target->width = width;
        target->height = height;
        target->presenter->Resize(width, height);
        return Ok();
    });
}

FVR_API fvr_result fvr_target_import_d3d(fvr_context context, const fvr_d3d_import_desc *in,
                                         fvr_target *out) {
    return Guard([&]() -> fvr_result {
        fvr_d3d_import_desc desc;
        if (context == nullptr || out == nullptr || !ReadDesc(in, &desc) || desc.textures == nullptr ||
            desc.texture_count == 0u || desc.fence == nullptr) {
            return Fail(FVR_ERROR_INVALID_ARGUMENT, "import_d3d: null argument, no textures or no fence");
        }
        const VkFormat format = ToVkFormat(desc.format);
        if (format == VK_FORMAT_UNDEFINED || desc.width == 0u || desc.height == 0u) {
            return Fail(FVR_ERROR_INVALID_ARGUMENT, "import_d3d: bad size or format");
        }
        fvk::ExternalHandle type;
        if (desc.handle_type == FVR_HANDLE_D3D11_TEXTURE) type = fvk::ExternalHandle::D3D11Texture;
        else if (desc.handle_type == FVR_HANDLE_D3D12_RESOURCE) type = fvk::ExternalHandle::D3D12Resource;
        else return Fail(FVR_ERROR_INVALID_ARGUMENT, "import_d3d: unknown handle type");
        fvk::Device &device = context->gpu->GetDevice();
        if (!fvk::SupportsSharedImage(device, format, type, true) ||
            !fvk::SupportsSharedSemaphore(device, fvk::ExternalHandle::D3D12Fence)) {
            return Fail(FVR_ERROR_UNSUPPORTED, "import_d3d: the device cannot import D3D textures or fences");
        }
        auto timeline = std::make_shared<fvk::TimelineFrames>(
                *context->gpu,
                std::make_unique<fvk::SharedSemaphore>(device, fvk::ExternalHandle::D3D12Fence, desc.fence, -1));
        auto signalled = std::make_shared<std::uint64_t>(0u);
        std::vector<std::unique_ptr<fvr_target_t>> made;
        for (std::uint32_t index = 0u; index < desc.texture_count; ++index) {
            const VkDeviceSize size = desc.allocation_sizes != nullptr ? desc.allocation_sizes[index] : 0u;
            auto target = std::make_unique<fvr_target_t>();
            target->context = context;
            target->width = desc.width;
            target->height = desc.height;
            target->timeline = timeline;
            target->timelineSignal = signalled;
            target->timelineSlot = timeline->Add(std::make_unique<fvk::SharedImage>(
                    device, desc.width, desc.height, format, type, desc.textures[index], -1, size));
            made.push_back(std::move(target));
        }
        for (std::uint32_t index = 0u; index < desc.texture_count; ++index) {
            context->targets.push_back(made[index].get());
            out[index] = made[index].release();
        }
        return Ok();
    });
}

FVR_API fvr_result fvr_target_create_shared(fvr_context context, const fvr_shared_target_desc *in,
                                            fvr_target *out) {
    return Guard([&]() -> fvr_result {
        fvr_shared_target_desc desc;
        if (context == nullptr || out == nullptr || !ReadDesc(in, &desc)) {
            return Fail(FVR_ERROR_INVALID_ARGUMENT, "create_shared: null argument or unsized desc");
        }
        *out = nullptr;
        const VkFormat format = ToVkFormat(desc.format);
        if (format == VK_FORMAT_UNDEFINED || desc.width == 0u || desc.height == 0u || desc.width > 16384u ||
            desc.height > 16384u || desc.slot_count > 8u) {
            return Fail(FVR_ERROR_INVALID_ARGUMENT, "create_shared: bad size, format or slot count");
        }
        fvk::ExternalHandle type = fvk::NativeExportHandle;
        if (desc.handle_type == FVR_HANDLE_OPAQUE_FD) type = fvk::ExternalHandle::OpaqueFd;
        else if (desc.handle_type == FVR_HANDLE_OPAQUE_WIN32) type = fvk::ExternalHandle::OpaqueWin32;
        else if (desc.handle_type == FVR_HANDLE_OPAQUE_WIN32_KMT) type = fvk::ExternalHandle::OpaqueWin32Kmt;
        else if (desc.handle_type != 0u) return Fail(FVR_ERROR_INVALID_ARGUMENT, "create_shared: unknown handle type");
        fvk::Device &device = context->gpu->GetDevice();
        if (!fvk::SupportsSharedImage(device, format, type, false) || !fvk::SupportsSharedSemaphore(device, type)) {
            return Fail(FVR_ERROR_UNSUPPORTED, "create_shared: the device cannot export these images or semaphores");
        }
        auto target = std::make_unique<fvr_target_t>();
        target->context = context;
        target->width = desc.width;
        target->height = desc.height;
        target->shared = std::make_unique<fvk::SharedFrames>(
                *context->gpu, desc.slot_count != 0u ? desc.slot_count : 2u, desc.width, desc.height, format, type,
                desc.host_layout != 0u ? static_cast<VkImageLayout>(desc.host_layout)
                                       : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        context->targets.push_back(target.get());
        *out = target.release();
        return Ok();
    });
}

FVR_API std::uint32_t fvr_target_slot_count(fvr_target target) {
    return target != nullptr && target->shared ? target->shared->Count() : 0u;
}

FVR_API fvr_result fvr_target_export_shared(fvr_target target, std::uint32_t slot,
                                            fvr_shared_slot_handles *handles) {
    return Guard([&]() -> fvr_result {
        if (target == nullptr || !target->shared || handles == nullptr || slot >= target->shared->Count()) {
            return Fail(FVR_ERROR_INVALID_ARGUMENT, "export_shared: not a shared target, or no such slot");
        }
        fvk::SharedFrames::Slot &shared = target->shared->At(slot);
        fvr_shared_slot_handles value{};
        value.size = sizeof value;
        value.memory_fd = value.ready_fd = value.released_fd = -1;
        value.memory_size = shared.image->Size();
        value.dedicated = shared.image->Dedicated() ? 1u : 0u;
        value.tiling_optimal = 1u;
        // Handles made before a failing export are closed again.
        try {
#ifdef _WIN32
            value.memory_win32 = shared.image->ExportWin32();
            value.ready_win32 = shared.ready->ExportWin32();
            value.released_win32 = shared.released->ExportWin32();
#else
            value.memory_fd = shared.image->ExportFd();
            value.ready_fd = shared.ready->ExportFd();
            value.released_fd = shared.released->ExportFd();
#endif
        } catch (...) {
#ifdef _WIN32
            for (void *handle : {value.memory_win32, value.ready_win32, value.released_win32}) {
                if (handle != nullptr) CloseHandle(handle);
            }
#else
            for (const int fd : {value.memory_fd, value.ready_fd, value.released_fd}) {
                if (fd >= 0) close(fd);
            }
#endif
            throw;
        }
        if (!WriteInfo(value, handles)) return Fail(FVR_ERROR_INVALID_ARGUMENT, "export_shared: unsized output");
        return Ok();
    });
}

FVR_API fvr_result fvr_target_last_slot(fvr_target target, std::uint32_t *slot) {
    if (target == nullptr || !target->shared || slot == nullptr) {
        return Fail(FVR_ERROR_INVALID_ARGUMENT, "last_slot: not a shared target");
    }
    if (target->lastSlot == ~0u) return Fail(FVR_ERROR_NOT_READY, "last_slot: nothing drawn yet");
    *slot = target->lastSlot;
    return Ok();
}

FVR_API fvr_result fvr_target_release_slot(fvr_target target, std::uint32_t slot) {
    if (target == nullptr || !target->shared || slot >= target->shared->Count()) {
        return Fail(FVR_ERROR_INVALID_ARGUMENT, "release_slot: not a shared target, or no such slot");
    }
    // Only a slot the host holds: releasing one twice, or one never drawn,
    // would make its next frame wait for a signal that never comes.
    const fvk::SharedFrames::Slot &held = target->shared->At(slot);
    if (!held.drawn || held.releasePending) {
        return Fail(FVR_ERROR_INVALID_ARGUMENT, "release_slot: the slot is not the host's (never drawn, or released)");
    }
    target->shared->Released(slot);
    return Ok();
}

FVR_API void fvr_target_destroy(fvr_target target) {
    if (target == nullptr) return;
    fvr_context context = target->context;
    try {
        context->vulkan->Drain();
        if (target->color != 0u) context->gpu->DestroyTexture(target->color);
        target->host.reset();
        target->shared.reset();
        target->presenter.reset();
        target->timeline.reset();
    } catch (...) {
    }
    auto &targets = context->targets;
    targets.erase(std::remove(targets.begin(), targets.end(), target), targets.end());
    delete target;
}

FVR_API std::uint64_t fvr_target_vulkan_image(fvr_target target) {
    if (target == nullptr || target->shared || target->timeline) return 0u;
    const VkImage image = target->Image().Handle();
    return static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(image));
}

FVR_API fvr_result fvr_target_read_pixels(fvr_target target, std::uint32_t format, void *pixels,
                                          std::size_t pixelsSize, std::size_t rowBytes) {
    return Guard([&]() -> fvr_result {
        if (target == nullptr || pixels == nullptr) {
            return Fail(FVR_ERROR_INVALID_ARGUMENT, "read_pixels: null argument");
        }
        if (format != FVR_FORMAT_RGBA8 && format != FVR_FORMAT_BGRA8 && format != FVR_FORMAT_RGB8) {
            return Fail(FVR_ERROR_INVALID_ARGUMENT, "read_pixels: unknown format");
        }
        const std::size_t pixelBytes = format == FVR_FORMAT_RGB8 ? 3u : 4u;
        const std::size_t width = target->width, height = target->height;
        if (rowBytes == 0u) rowBytes = width * pixelBytes;
        if (rowBytes < width * pixelBytes || pixelsSize < rowBytes * (height - 1u) + width * pixelBytes) {
            return Fail(FVR_ERROR_TOO_SMALL, "read_pixels: buffer too small");
        }
        fvk::Gpu &gpu = *target->context->gpu;
        if (target->shared || target->timeline) {
            return Fail(FVR_ERROR_UNSUPPORTED, "read_pixels: the host reads shared targets");
        }
        fvk::Image &image = target->Image();
        target->context->vulkan->Drain();
        const std::vector<std::byte> texels =
                gpu.Read(image, 0u, 0u, 0, 0, target->width, target->height);
        // A host's image goes back to the layout its frames leave it in.
        if (target->host) {
            gpu.Immediate([&](VkCommandBuffer commands) { image.Transition(commands, target->layoutAfter); });
        }
        const bool storedBgra = image.Desc().format == VK_FORMAT_B8G8R8A8_UNORM;
        const bool wantBgra = format == FVR_FORMAT_BGRA8;
        auto *out = static_cast<unsigned char *>(pixels);
        for (std::size_t y = 0u; y < height; ++y) {
            // Stored rows run bottom-up.
            const auto *source = reinterpret_cast<const unsigned char *>(texels.data()) +
                                 (height - 1u - y) * width * 4u;
            unsigned char *row = out + y * rowBytes;
            for (std::size_t x = 0u; x < width; ++x, source += 4) {
                const unsigned char r = source[storedBgra ? 2 : 0];
                const unsigned char g = source[1];
                const unsigned char b = source[storedBgra ? 0 : 2];
                unsigned char *texel = row + x * pixelBytes;
                texel[0] = wantBgra ? b : r;
                texel[1] = g;
                texel[2] = wantBgra ? r : b;
                if (pixelBytes == 4u) texel[3] = source[3];
            }
        }
        return Ok();
    });
}

// --- frames --------------------------------------------------------------

namespace {

void ApplyVehicle(const fvr_vehicle &vehicle, sandbox::PhysicsSandboxStateView *state) {
    auto &car = state->car;
    car.position = {vehicle.position[0], vehicle.position[1], vehicle.position[2]};
    const float *q = vehicle.rotation;
    const bool identity = q[0] == 0.0f && q[1] == 0.0f && q[2] == 0.0f && q[3] == 0.0f;
    car.rotationX = identity ? 0.0f : q[0];
    car.rotationY = identity ? 0.0f : q[1];
    car.rotationZ = identity ? 0.0f : q[2];
    car.rotationW = identity ? 1.0f : q[3];
    car.corpusRotation.reset();
    car.linearSpeed = {vehicle.velocity[0], vehicle.velocity[1], vehicle.velocity[2]};
    state->steering = vehicle.steer;
    state->accelerate = vehicle.gas;
    state->brake = vehicle.brake;
    car.turbo = vehicle.turbo;
    car.dirtIntensity = vehicle.dirt;
    if (vehicle.forward_speed != 0.0f || vehicle.side_speed != 0.0f) {
        car.signedSpeed = vehicle.forward_speed;
        car.sideSpeed = vehicle.side_speed;
    } else {
        // The velocity in the car's frame: x across, z along its heading.
        const glm::quat rotation(car.rotationW, car.rotationX, car.rotationY, car.rotationZ);
        const glm::vec3 local = glm::inverse(rotation) *
                glm::vec3(vehicle.velocity[0], vehicle.velocity[1], vehicle.velocity[2]);
        car.signedSpeed = local.z;
        car.sideSpeed = local.x;
    }
    if ((vehicle.flags & FVR_VEHICLE_WHEEL_STATE) == 0u) return;
    for (int wheel = 0; wheel < 4; ++wheel) {
        auto &visual = car.wheelVisuals[wheel];
        visual.spinAngle = vehicle.wheel_spin[wheel];
        visual.suspensionOffsetY = vehicle.wheel_suspension[wheel];
        visual.sliding = ((vehicle.wheel_sliding >> wheel) & 1u) != 0u;
        const float angle = vehicle.wheel_steer[wheel];
        const float c = std::cos(angle), s = std::sin(angle);
        visual.surfaceRotation = {};
        // As the simulation turns the wheel's frame (GmMat3::RotateY).
        visual.surfaceRotation.basisX = {c, 0.0f, s};
        visual.surfaceRotation.basisZ = {-s, 0.0f, c};
        const float *point = vehicle.wheel_ground_point[wheel];
        visual.groundContactPosition = {point[0], point[1], point[2]};
        visual.contactMaterialId = static_cast<std::uint16_t>(
                std::min<std::uint32_t>(vehicle.wheel_surface[wheel], 0xffffu));
        const bool contact = ((vehicle.wheel_contact >> wheel) & 1u) != 0u;
        car.wheelContact[wheel] = contact;
        car.wheelHasSurface[wheel] = contact && vehicle.wheel_surface[wheel] < 0xffffu;
    }
}

}  // namespace

FVR_API fvr_result fvr_render(fvr_scene scene, fvr_target target, const fvr_view *in,
                              const fvr_submit *submitIn) {
    return Guard([&]() -> fvr_result {
        // Everything is read and checked before anything changes.
        fvr_view view;
        if (scene == nullptr || target == nullptr || !ReadDesc(in, &view)) {
            return Fail(FVR_ERROR_INVALID_ARGUMENT, "render: null argument or unsized view");
        }
        if (scene->context != target->context) {
            return Fail(FVR_ERROR_INVALID_ARGUMENT, "render: scene and target of different contexts");
        }
        fvr_submit submit;
        if (const fvr_result result = ReadSubmit(submitIn, &submit); result != FVR_OK) return result;
        fvr_camera c;
        if (!ReadDesc(view.camera, &c)) return Fail(FVR_ERROR_INVALID_ARGUMENT, "render: null or unsized camera");
        if (view.vehicle_count > 0u && view.vehicles == nullptr) {
            return Fail(FVR_ERROR_INVALID_ARGUMENT, "render: null vehicles");
        }
        fvr_vehicle vehicle{};
        fvr_vehicle second{};
        if (view.vehicle_count > 0u && !ReadElement(view.vehicles, 0u, &vehicle)) {
            return Fail(FVR_ERROR_INVALID_ARGUMENT, "render: unsized vehicle");
        }
        if (view.vehicle_count > 1u && !ReadElement(view.vehicles, 1u, &second)) {
            return Fail(FVR_ERROR_INVALID_ARGUMENT, "render: unsized vehicle");
        }
        if (const fvr_result ready = CheckReady(*target, submit); ready != FVR_OK) return ready;

        foreverviewer::Renderer &renderer = *scene->renderer;
        fe::Camera camera;
        camera.position = {c.position[0], c.position[1], c.position[2]};
        camera.target = {c.target[0], c.target[1], c.target[2]};
        if (c.up[0] != 0.0f || c.up[1] != 0.0f || c.up[2] != 0.0f) camera.up = {c.up[0], c.up[1], c.up[2]};
        if (c.vertical_fov_degrees > 0.0f) camera.verticalFovDegrees = c.vertical_fov_degrees;
        if (c.near_clip > 0.0f) camera.nearClip = c.near_clip;
        if (c.far_clip > 0.0f) camera.farClip = c.far_clip;

        sandbox::PhysicsSandboxStateView &state = scene->state;
        // The next frame poses the car afresh, however this one ends.
        struct Rest {
            fvr_scene_t &scene;
            ~Rest() {
                scene.state.car = scene.resting.car;
                scene.state.steering = scene.resting.steering;
                scene.state.accelerate = scene.resting.accelerate;
                scene.state.brake = scene.resting.brake;
            }
        } rest{*scene};
        const bool vehicleShown = view.vehicle_count > 0u && (vehicle.flags & FVR_VEHICLE_HIDDEN) == 0u;
        if (vehicleShown) ApplyVehicle(vehicle, &state);
        renderer.SetLocalVehicleVisible(vehicleShown);
        // The second vehicle is the ghost car, on scenes built with one.
        std::optional<foreverviewer::Renderer::GhostPose> ghost;
        if (view.vehicle_count > 1u && (second.flags & FVR_VEHICLE_HIDDEN) == 0u) {
            const float *q = second.rotation;
            const bool identity = q[0] == 0.0f && q[1] == 0.0f && q[2] == 0.0f && q[3] == 0.0f;
            ghost.emplace();
            ghost->position = {second.position[0], second.position[1], second.position[2]};
            ghost->rotation = identity ? glm::quat(1.0f, 0.0f, 0.0f, 0.0f) : glm::quat(q[3], q[0], q[1], q[2]);
            ghost->brake = second.brake;
        }
        renderer.HoldGhost(ghost);
        if ((view.flags & FVR_VIEW_RESET_EFFECTS) != 0u) renderer.ResetRacePresentation();

        // As the embed API's Renderer::Render draws a scene.
        const double clampedTime = std::max(0.0, view.time_seconds);
        const auto timeMs = static_cast<std::uint64_t>(std::min(
                clampedTime * 1000.0, static_cast<double>(std::numeric_limits<std::int32_t>::max())));
        state.timeMs = timeMs;
        state.racePresentationTimeMs = static_cast<std::int32_t>(timeMs);
        const float frameDelta = scene->previousTimeSeconds
                ? static_cast<float>(std::max(0.0, clampedTime - *scene->previousTimeSeconds))
                : 0.0f;
        scene->previousTimeSeconds = clampedTime;
        const foreverviewer::RenderCameraOutput renderCamera = fd::ToRenderCamera(camera);

        BeginFrame(*target, submit);
        try {
            fvk::Image &color = target->Image();
            renderer.SetExternalTarget(&color, static_cast<int>(target->width), static_cast<int>(target->height));
            renderer.SetAnimationClock(clampedTime);
            renderer.SetPresentationFrameDeltaSeconds(frameDelta);
            renderer.SetRaceHudPresentationTimeMs(static_cast<std::uint32_t>(timeMs));
            renderer.ObserveState(state);
            renderer.PublishFlarePresentation(renderCamera, state, static_cast<double>(timeMs));
            renderer.UpdateShaderFunctions(static_cast<std::uint32_t>(timeMs));
            renderer.Draw(renderCamera, state, nullptr, &state, true, true, &state);
            EndFrame(*target, submit);
        } catch (...) {
            AbortFrame(*target, submit);
            throw;
        }
        return Ok();
    });
}

}  // extern "C"
