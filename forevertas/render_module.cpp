// ForeverTAS render module: the game's look for the ForeverTAS race view.
//
// ForeverTAS loads this library at run time when a release ships it (see
// render_module_api.h). In the race view it draws the loaded map with
// ForeverViewer's Vulkan renderer from the race view's camera, and the
// selected run's car as the game shows it: an exact copy of the run is
// simulated here and kept at the race view's time. Frames are drawn on the
// module's own Vulkan device into images whose memory the race view's
// OpenGL context imports, so they reach it without copies. It also renders
// a run to an MP4 file, as a game replay.
//
// Everything goes through ForeverViewer's C interface (render.h, and
// render_race.h for the race).

#include "render_module_api.h"
#include "video_writer.h"

#include <vulkan/vulkan.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <limits>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include <foreverviewer/render.h>
#include <foreverviewer/render_race.h>

#if defined(_WIN32)
#define FTRM_EXPORT extern "C" __declspec(dllexport)
#else
#define FTRM_EXPORT extern "C" __attribute__((visibility("default")))
#endif

namespace {

constexpr std::uint32_t TickMs = 10u;
// The race starts this long after the countdown begins.
constexpr double CountdownMs = 2600.0;
// A snapshot every this many ticks makes seeking back cheap.
constexpr std::uint32_t SnapshotTicks = 10u;

void Report(char *error, int errorSize, const std::string &message) {
    if (error == nullptr || errorSize <= 0) return;
    const std::size_t count =
            std::min(message.size(), static_cast<std::size_t>(errorSize - 1));
    std::memcpy(error, message.data(), count);
    error[count] = '\0';
}

std::string PlainOpenError(std::string message) {
    if (message.find("display config") != std::string::npos) {
        return "The In-game view needs TrackMania's display settings: start "
               "TrackMania once, then try again.";
    }
    return message;
}

// What the last failed fvr_* call said.
std::string LastError(const char *fallback) {
    const char *text = fvr_last_error();
    return PlainOpenError(text != nullptr && *text != '\0' ? text : fallback);
}

bool ReadFile(const std::filesystem::path &path,
              std::vector<std::uint8_t> *bytes) {
    std::ifstream file(path, std::ios::binary);
    if (!file) return false;
    bytes->assign(std::istreambuf_iterator<char>(file), {});
    return !bytes->empty();
}

// The track of a Challenge.Gbx, or the one a Replay.Gbx carries.
bool ReadChallenge(fvr_context context, const std::string &path,
                   std::vector<std::uint8_t> *challenge, std::string *error) {
    std::vector<std::uint8_t> bytes;
    if (!ReadFile(std::filesystem::u8path(path), &bytes)) {
        *error = "the map file could not be read";
        return false;
    }
    fvr_replay replay = nullptr;
    if (fvr_replay_read(context, bytes.data(), bytes.size(), &replay) == FVR_OK) {
        const void *embedded = nullptr;
        std::size_t size = 0u;
        if (fvr_replay_get_challenge(replay, &embedded, &size) == FVR_OK) {
            const auto *begin = static_cast<const std::uint8_t *>(embedded);
            challenge->assign(begin, begin + size);
        }
        fvr_replay_destroy(replay);
        if (!challenge->empty()) return true;
    }
    *challenge = std::move(bytes);
    return true;
}

std::vector<fvr_control_event> ToControls(const FtrmControl *controls, int count) {
    std::vector<fvr_control_event> events;
    events.reserve(count > 0 ? static_cast<std::size_t>(count) : 0u);
    for (int index = 0; index < count; ++index) {
        const FtrmControl &control = controls[index];
        if (control.timeMs < 0 || control.timeMs % static_cast<int>(TickMs) != 0) {
            continue;
        }
        fvr_control_event event{};
        event.size = sizeof event;
        event.time_ms = control.timeMs;
        event.value = control.value;
        switch (control.control) {
        case FTRM_ACCELERATE: event.control = FVR_CONTROL_ACCELERATE; break;
        case FTRM_BRAKE: event.control = FVR_CONTROL_BRAKE; break;
        case FTRM_STEER_LEFT: event.control = FVR_CONTROL_STEER_LEFT; break;
        case FTRM_STEER_RIGHT: event.control = FVR_CONTROL_STEER_RIGHT; break;
        case FTRM_STEER: event.control = FVR_CONTROL_STEER; break;
        case FTRM_GAS: event.control = FVR_CONTROL_GAS; break;
        case FTRM_RESPAWN: event.control = FVR_CONTROL_RESPAWN; break;
        default: continue;
        }
        if (event.control != FVR_CONTROL_STEER && event.control != FVR_CONTROL_GAS) {
            event.value = event.value != 0 ? 1 : 0;
        } else {
            event.value = std::clamp(event.value, -65536, 65536);
        }
        events.push_back(event);
    }
    return events;
}

// The earliest race time two control timelines differ at; -1 when equal.
std::int64_t FirstDifference(const std::vector<fvr_control_event> &a,
                             const std::vector<fvr_control_event> &b) {
    const std::size_t count = std::min(a.size(), b.size());
    for (std::size_t index = 0; index < count; ++index) {
        if (a[index].time_ms != b[index].time_ms ||
            a[index].control != b[index].control ||
            a[index].value != b[index].value) {
            return std::min(a[index].time_ms, b[index].time_ms);
        }
    }
    if (a.size() == b.size()) return -1;
    return a.size() > count ? a[count].time_ms : b[count].time_ms;
}

// A race kept at whatever time the host shows: snapshots every few ticks
// make going back cheap; going forward steps the simulation.
class RaceClock {
public:
    explicit RaceClock(fvr_race race) : race_(race) {}
    ~RaceClock() { DropSnapshots(0u); }
    RaceClock(const RaceClock &) = delete;
    RaceClock &operator=(const RaceClock &) = delete;

    bool Start(std::string *error) {
        fvr_snapshot start = nullptr;
        if (fvr_race_save(race_, &start) != FVR_OK) {
            *error = LastError("the race could not be saved");
            return false;
        }
        snapshots_.push_back(start);
        return true;
    }

    // Keeps every snapshot from before the first change.
    bool SetControls(std::vector<fvr_control_event> controls, std::string *error) {
        const std::int64_t changedMs = FirstDifference(controls_, controls);
        if (changedMs < 0) return true;
        // Snapshots well before the change stay valid.
        std::size_t keep = 1u;
        while (keep < snapshots_.size() &&
               static_cast<std::int64_t>(keep) * SnapshotTicks * TickMs + TickMs <
                       changedMs) {
            ++keep;
        }
        DropSnapshots(keep);
        controls_ = std::move(controls);
        if (fvr_race_set_controls(race_, controls_.data(),
                                  static_cast<std::uint32_t>(controls_.size())) != FVR_OK) {
            *error = LastError("the run's controls were refused");
            return false;
        }
        // Only coming ticks change: carry on from here.
        if (static_cast<std::int64_t>(tick_) * TickMs + TickMs < changedMs) return true;
        if (fvr_race_restore(race_, snapshots_.back()) != FVR_OK) {
            *error = LastError("the race could not be restored");
            return false;
        }
        tick_ = static_cast<std::uint32_t>(keep - 1u) * SnapshotTicks;
        stepped_ = 0u;
        jumped_ = true;
        return true;
    }

    // Brings the race to tick; true when it moved back.
    bool SeekTo(std::uint32_t tick, std::string *error, bool *movedBack) {
        *movedBack = tick < tick_;
        // The car is drawn between the two ticks before the one shown, so
        // those must have been stepped, not just restored: a restore lands
        // at least HistoryTicks before the tick (else the car would stand
        // at the snapshot for a frame or two, then jump).
        const bool shortHistory = tick >= HistoryTicks &&
                stepped_ + (tick - std::min(tick, tick_)) < HistoryTicks;
        if (tick < tick_ || shortHistory) {
            const std::uint32_t from = tick >= HistoryTicks ? tick - HistoryTicks : 0u;
            const std::size_t index = std::min<std::size_t>(
                    from / SnapshotTicks, snapshots_.size() - 1u);
            if (fvr_race_restore(race_, snapshots_[index]) != FVR_OK) {
                *error = LastError("the race could not be restored");
                return false;
            }
            tick_ = static_cast<std::uint32_t>(index) * SnapshotTicks;
            stepped_ = 0u;
        }
        while (tick_ < tick) {
            if (fvr_race_step(race_, 1u) != FVR_OK) {
                *error = LastError("the race could not be stepped");
                return false;
            }
            ++tick_;
            if (stepped_ < HistoryTicks) ++stepped_;
            if (tick_ % SnapshotTicks == 0u &&
                snapshots_.size() == tick_ / SnapshotTicks) {
                fvr_snapshot snapshot = nullptr;
                if (fvr_race_save(race_, &snapshot) != FVR_OK) {
                    *error = LastError("the race could not be saved");
                    return false;
                }
                snapshots_.push_back(snapshot);
            }
        }
        return true;
    }

    bool TakeJumped() {
        const bool jumped = jumped_;
        jumped_ = false;
        return jumped;
    }

private:
    void DropSnapshots(std::size_t keep) {
        while (snapshots_.size() > keep) {
            fvr_snapshot_destroy(snapshots_.back());
            snapshots_.pop_back();
        }
    }

    fvr_race race_;
    std::vector<fvr_control_event> controls_;
    std::vector<fvr_snapshot> snapshots_;
    static constexpr std::uint32_t HistoryTicks = 2u;
    std::uint32_t tick_ = 0u;
    // Ticks stepped since the last restore, up to HistoryTicks.
    std::uint32_t stepped_ = 0u;
    bool jumped_ = true;
};

// The race tick to show and how far towards it, for a time in ms: the
// renderer blends from the previous tick to the current one.
void TickFor(double raceMs, std::uint32_t *tick, float *blend) {
    raceMs = std::max(0.0, raceMs);
    const double ticks = raceMs / TickMs;
    const double whole = std::floor(ticks);
    const double fraction = ticks - whole;
    if (fraction < 1e-6) {
        *tick = static_cast<std::uint32_t>(whole);
        *blend = 1.0f;
    } else {
        *tick = static_cast<std::uint32_t>(whole) + 1u;
        *blend = static_cast<float>(fraction);
    }
}

fvr_camera ToCamera(const FtrmCamera &camera) {
    fvr_camera view{};
    view.size = sizeof view;
    std::memcpy(view.position, camera.position, sizeof view.position);
    std::memcpy(view.target, camera.target, sizeof view.target);
    std::memcpy(view.up, camera.up, sizeof view.up);
    view.vertical_fov_degrees = camera.verticalFovDegrees;
    view.near_clip = camera.nearClip;
    view.far_clip = camera.farClip;
    return view;
}

// The renderer's frame threads assume they have the machine: a draw
// thread per core. Inside ForeverTAS, whose own threads want those cores
// too, two draw threads keep an even pace. Explicit settings win.
void UseHostedThreadDefaults() {
    static const bool once = [] {
        const unsigned hardware = std::thread::hardware_concurrency();
        const std::string drawThreads = hardware >= 6u ? "2" : hardware >= 4u ? "1" : "0";
#if defined(_WIN32)
        if (std::getenv("FOREVERVIEWER_DRAW_THREADS") == nullptr)
            _putenv_s("FOREVERVIEWER_DRAW_THREADS", drawThreads.c_str());
#else
        setenv("FOREVERVIEWER_DRAW_THREADS", drawThreads.c_str(), 0);
#endif
        return true;
    }();
    static_cast<void>(once);
}

bool IsZero(const unsigned char uuid[VK_UUID_SIZE]) {
    for (int index = 0; index < VK_UUID_SIZE; ++index) {
        if (uuid[index] != 0u) return false;
    }
    return true;
}

// The physical device with these UUIDs (an OpenGL context's
// GL_DEVICE_UUID_EXT and GL_DRIVER_UUID_EXT), as fvr_context_desc takes it:
// its index plus one, or 0 when none matches.
std::uint32_t DeviceWithUuids(VkInstance instance, const unsigned char deviceUuid[VK_UUID_SIZE],
                              const unsigned char driverUuid[VK_UUID_SIZE],
                              VkPhysicalDevice *physical) {
    std::uint32_t count = 0u;
    vkEnumeratePhysicalDevices(instance, &count, nullptr);
    std::vector<VkPhysicalDevice> devices(count);
    vkEnumeratePhysicalDevices(instance, &count, devices.data());
    for (std::uint32_t index = 0u; index < count; ++index) {
        VkPhysicalDeviceIDProperties ids{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES};
        VkPhysicalDeviceProperties2 properties{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
        properties.pNext = &ids;
        vkGetPhysicalDeviceProperties2(devices[index], &properties);
        if (std::memcmp(ids.deviceUUID, deviceUuid, VK_UUID_SIZE) == 0 &&
            std::memcmp(ids.driverUUID, driverUuid, VK_UUID_SIZE) == 0) {
            if (physical != nullptr) *physical = devices[index];
            return index + 1u;
        }
    }
    return 0u;
}

VkInstance CreateInstance() {
    VkApplicationInfo application{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    application.apiVersion = VK_API_VERSION_1_2;
    VkInstanceCreateInfo info{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    info.pApplicationInfo = &application;
    VkInstance instance = VK_NULL_HANDLE;
    if (vkCreateInstance(&info, nullptr, &instance) != VK_SUCCESS) return VK_NULL_HANDLE;
    return instance;
}

// The device ftrm_open_device keeps for the run: OpenGL contexts created
// after it share semaphores with Vulkan (NVIDIA's do not otherwise). Never
// freed; the process ends with it.
struct KeptDevice {
    VkInstance instance = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    // fvr_context_desc::physical_device of its GPU; 0: none kept.
    std::uint32_t physicalDevice = 0u;
};

KeptDevice &Kept() {
    static KeptDevice kept;
    return kept;
}

fvr_context CreateContext(const std::string &packs, const std::string &cache,
                          std::uint32_t physicalDevice, std::string *error) {
    fvr_context_desc desc = FVR_INIT(fvr_context_desc);
    desc.packs_directory = packs.c_str();
    desc.cache_directory = cache.empty() ? nullptr : cache.c_str();
    desc.physical_device = physicalDevice;
    if (std::getenv("FOREVERVIEWER_VK_VALIDATION") != nullptr) {
        desc.flags |= FVR_CONTEXT_VALIDATION;
    }
    fvr_context context = nullptr;
    if (fvr_context_create(&desc, &context) != FVR_OK) {
        *error = LastError("the renderer failed to start");
        return nullptr;
    }
    return context;
}

fvr_race CreateRace(fvr_context context, const std::vector<std::uint8_t> &challenge,
                    std::string *error) {
    fvr_map_desc map = FVR_INIT(fvr_map_desc);
    map.bytes = challenge.data();
    map.byte_count = challenge.size();
    fvr_race race = nullptr;
    if (fvr_race_create(context, &map, &race) != FVR_OK) {
        *error = LastError("the map failed to load");
        return nullptr;
    }
    return race;
}

}  // namespace

struct FtrmModule {
    std::string packs;
    std::string cache;
    // fvr_context_desc::physical_device; 0: the library's pick.
    std::uint32_t physicalDevice = 0u;
    fvr_context context = nullptr;
    fvr_race race = nullptr;
    std::unique_ptr<RaceClock> clock;
    // The shared frames.
    fvr_target frames = nullptr;
    // ftrm_draw_pixels' frame, read back to memory.
    fvr_target pixels = nullptr;
    std::uint32_t pixelsWidth = 0u, pixelsHeight = 0u;
    bool uploaded = false;
    std::vector<fvr_control_event> pendingControls;
    bool controlsPending = false;
    // The car's skin (ftrm_set_vehicle_skin), kept for maps prepared later.
    std::string vehicleSkin;
    // The map prepared and the controls the clock runs, to start again
    // after a lost device; when that last happened.
    std::string mapPath;
    std::vector<fvr_control_event> controls;
    std::optional<std::chrono::steady_clock::time_point> recovered;
    // The last drawn race time (NaN: none yet); countdown times are negative.
    double previousRaceMs = std::numeric_limits<double>::quiet_NaN();
    // The last frame drawn, for ftrm_car_state.
    FtrmCarState carState{};
    int controlCount = 0;

    // Frees the race, its frames and the device.
    void Release() {
        if (frames != nullptr) fvr_target_destroy(frames);
        frames = nullptr;
        if (pixels != nullptr) fvr_target_destroy(pixels);
        pixels = nullptr;
        pixelsWidth = pixelsHeight = 0u;
        clock.reset();
        if (race != nullptr) fvr_race_destroy(race);
        race = nullptr;
        if (context != nullptr) fvr_context_destroy(context);
        context = nullptr;
        uploaded = false;
    }
};

FTRM_EXPORT int ftrm_api_version(void) { return FTRM_API_VERSION; }

FTRM_EXPORT const char *ftrm_mode_label(void) { return "In-game"; }

FTRM_EXPORT FtrmModule *ftrm_create(const char *packsDirectory,
                                    const char *cacheDirectory, char *error,
                                    int errorSize) {
    UseHostedThreadDefaults();
    if (packsDirectory == nullptr || *packsDirectory == '\0') {
        Report(error, errorSize, "no Packs directory");
        return nullptr;
    }
    try {
        auto module = std::make_unique<FtrmModule>();
        module->physicalDevice = Kept().physicalDevice;
        module->packs = packsDirectory;
        module->cache = cacheDirectory ? cacheDirectory : "";
        if (!module->cache.empty()) {
            std::error_code ignored;
            std::filesystem::create_directories(
                    std::filesystem::u8path(module->cache), ignored);
        }
        return module.release();
    } catch (const std::exception &exception) {
        Report(error, errorSize, exception.what());
    }
    return nullptr;
}

FTRM_EXPORT int ftrm_open_device(const unsigned char deviceUuid[16],
                                 const unsigned char driverUuid[16]) {
    KeptDevice &kept = Kept();
    if (kept.device != VK_NULL_HANDLE) return 1;
    if (deviceUuid == nullptr || driverUuid == nullptr) return 0;
    VkInstance instance = CreateInstance();
    if (instance == VK_NULL_HANDLE) return 0;
    VkPhysicalDevice physical = VK_NULL_HANDLE;
    std::uint32_t index = 0u;
    if (!IsZero(deviceUuid)) index = DeviceWithUuids(instance, deviceUuid, driverUuid, &physical);
    if (index == 0u) {
        // The module's pick: the first GPU that is not a CPU.
        std::uint32_t count = 0u;
        vkEnumeratePhysicalDevices(instance, &count, nullptr);
        std::vector<VkPhysicalDevice> devices(count);
        vkEnumeratePhysicalDevices(instance, &count, devices.data());
        for (std::uint32_t candidate = 0u; candidate < count && index == 0u; ++candidate) {
            VkPhysicalDeviceProperties properties{};
            vkGetPhysicalDeviceProperties(devices[candidate], &properties);
            if (properties.deviceType != VK_PHYSICAL_DEVICE_TYPE_CPU) {
                physical = devices[candidate];
                index = candidate + 1u;
            }
        }
    }
    if (index == 0u) {
        vkDestroyInstance(instance, nullptr);
        return 0;
    }
    const float priority = 1.0f;
    VkDeviceQueueCreateInfo queue{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    queue.queueCount = 1u;
    queue.pQueuePriorities = &priority;
    VkDeviceCreateInfo info{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    info.queueCreateInfoCount = 1u;
    info.pQueueCreateInfos = &queue;
    VkDevice device = VK_NULL_HANDLE;
    if (vkCreateDevice(physical, &info, nullptr, &device) != VK_SUCCESS) {
        vkDestroyInstance(instance, nullptr);
        return 0;
    }
    kept.instance = instance;
    kept.device = device;
    kept.physicalDevice = index;
    return 1;
}

FTRM_EXPORT int ftrm_select_device(FtrmModule *module,
                                   const unsigned char deviceUuid[16],
                                   const unsigned char driverUuid[16]) {
    if (module == nullptr || deviceUuid == nullptr || driverUuid == nullptr) return 0;
    VkInstance instance = CreateInstance();
    if (instance == VK_NULL_HANDLE) return 0;
    module->physicalDevice = DeviceWithUuids(instance, deviceUuid, driverUuid, nullptr);
    vkDestroyInstance(instance, nullptr);
    return module->physicalDevice != 0u ? 1 : 0;
}

namespace {

// Makes the module's device and loads the map on it (its upload and
// light-map bake too). False with *message on failure, the module released.
bool Prepare(FtrmModule *module, const std::string &mapPath, std::string *message) {
    try {
        module->Release();
        module->context = CreateContext(module->packs, module->cache, module->physicalDevice, message);
        if (module->context == nullptr) return false;
        std::vector<std::uint8_t> challenge;
        if (ReadChallenge(module->context, mapPath, &challenge, message)) {
            module->race = CreateRace(module->context, challenge, message);
            if (module->race != nullptr && !module->vehicleSkin.empty() &&
                fvr_race_set_vehicle_skin(module->race, module->vehicleSkin.c_str()) != FVR_OK) {
                *message = LastError("the car's skin could not be loaded");
                fvr_race_destroy(module->race);
                module->race = nullptr;
            }
            if (module->race != nullptr) {
                module->clock = std::make_unique<RaceClock>(module->race);
                if (module->clock->Start(message)) {
                    module->uploaded = true;
                    module->previousRaceMs = std::numeric_limits<double>::quiet_NaN();
                    module->mapPath = mapPath;
                    return true;
                }
            }
        }
    } catch (const std::exception &exception) {
        *message = exception.what();
    } catch (...) {
        *message = "the map failed to load";
    }
    module->Release();
    return false;
}

// After the device was lost: the device and the map made again, the
// controls run again, the shared frames dropped (FTRM_DRAW_FRAMES_REPLACED).
// Once a few seconds at most, so that a GPU that keeps failing is reported.
int Recover(FtrmModule *module, char *error, int errorSize) {
    const auto now = std::chrono::steady_clock::now();
    if (module->recovered && now - *module->recovered < std::chrono::seconds(5)) {
        Report(error, errorSize, "the GPU stopped responding again");
        return 0;
    }
    module->recovered = now;
    std::fprintf(stderr, "forevertas-render-module: the GPU device was lost; starting it again\n");
    std::vector<fvr_control_event> controls = module->controls;
    std::string message;
    if (!Prepare(module, module->mapPath, &message)) {
        Report(error, errorSize, "the GPU stopped responding: " + message);
        return 0;
    }
    module->pendingControls = std::move(controls);
    module->controlsPending = true;
    return FTRM_DRAW_FRAMES_REPLACED;
}

}  // namespace

FTRM_EXPORT int ftrm_prepare(FtrmModule *module, const char *mapPath,
                             int useCurrentContext, char *error,
                             int errorSize) {
    static_cast<void>(useCurrentContext);
    if (module == nullptr || mapPath == nullptr) return 0;
    std::string message;
    if (!Prepare(module, mapPath, &message)) {
        Report(error, errorSize, message);
        return 0;
    }
    return 1;
}

FTRM_EXPORT const char *ftrm_device_notice(FtrmModule *module) {
    if (module == nullptr || module->context == nullptr) return nullptr;
    fvr_vulkan_handles handles = FVR_INIT(fvr_vulkan_handles);
    if (fvr_context_get_vulkan(module->context, &handles) != FVR_OK || handles.software == 0u) return nullptr;
    return "No usable GPU was found: the CPU draws the In-game view, slowly.";
}

FTRM_EXPORT int ftrm_upload(FtrmModule *module, char *error, int errorSize) {
    if (module == nullptr) return 0;
    if (!module->uploaded) {
        Report(error, errorSize, "no map is prepared");
        return 0;
    }
    return 1;
}

FTRM_EXPORT void ftrm_set_controls(FtrmModule *module,
                                   const FtrmControl *controls, int count) {
    if (module == nullptr) return;
    module->pendingControls = ToControls(controls, count);
    module->controlsPending = true;
    module->controlCount = count;
}

FTRM_EXPORT int ftrm_share_frames(FtrmModule *module, int width, int height,
                                  int count, FtrmSharedFrames *frames,
                                  char *error, int errorSize) {
    if (module == nullptr || frames == nullptr || width <= 0 || height <= 0 ||
        count < 2 || count > FTRM_MAX_SHARED_FRAMES) {
        Report(error, errorSize, "the shared frames' settings are invalid");
        return 0;
    }
    if (module->context == nullptr) {
        Report(error, errorSize, "no map is loaded");
        return 0;
    }
    // Waits for frames still drawing into the old images.
    if (module->frames != nullptr) fvr_target_destroy(module->frames);
    module->frames = nullptr;
    fvr_shared_target_desc desc = FVR_INIT(fvr_shared_target_desc);
    desc.width = static_cast<std::uint32_t>(width);
    desc.height = static_cast<std::uint32_t>(height);
    desc.format = FVR_FORMAT_RGBA8;
    desc.slot_count = static_cast<std::uint32_t>(count);
    if (fvr_target_create_shared(module->context, &desc, &module->frames) != FVR_OK) {
        Report(error, errorSize, LastError("the shared frames could not be made"));
        module->frames = nullptr;
        return 0;
    }
    *frames = FtrmSharedFrames{};
    frames->count = count;
    frames->width = width;
    frames->height = height;
#if defined(_WIN32)
    frames->handleType = FTRM_HANDLE_OPAQUE_WIN32;
#else
    frames->handleType = FTRM_HANDLE_OPAQUE_FD;
#endif
    for (int index = 0; index < count; ++index) {
        fvr_shared_slot_handles handles = FVR_INIT(fvr_shared_slot_handles);
        if (fvr_target_export_shared(module->frames, static_cast<std::uint32_t>(index),
                                     &handles) != FVR_OK) {
            Report(error, errorSize, LastError("the shared frames could not be exported"));
            fvr_target_destroy(module->frames);
            module->frames = nullptr;
            return 0;
        }
        frames->memorySize = handles.memory_size;
#if defined(_WIN32)
        const auto handle = [](void *value) {
            return static_cast<long long>(reinterpret_cast<std::intptr_t>(value));
        };
        frames->memory[index] = handle(handles.memory_win32);
        frames->ready[index] = handle(handles.ready_win32);
        frames->released[index] = handle(handles.released_win32);
#else
        frames->memory[index] = handles.memory_fd;
        frames->ready[index] = handles.ready_fd;
        frames->released[index] = handles.released_fd;
#endif
    }
    return 1;
}

namespace {

// The frame drawn into `target` (the shared frames or the pixels' target):
// 1, 0 on failure (*error), FTRM_DRAW_FRAMES_REPLACED after a lost device,
// -1 while the host still holds the next shared frame.
int DrawInto(FtrmModule *module, const FtrmFrame *frame, fvr_target target, char *error, int errorSize) {
    try {
        std::string message;
        if (module->controlsPending) {
            module->controlsPending = false;
            module->controls = module->pendingControls;
            if (!module->clock->SetControls(std::move(module->pendingControls),
                                            &message)) {
                Report(error, errorSize, message);
                return 0;
            }
            module->pendingControls.clear();
        }
        // The game draws the car a tick behind its race clock; the host's
        // time is the car's.
        const double raceMs = frame->raceTimeMs + TickMs;
        std::uint32_t tick = 0u;
        float blend = 1.0f;
        TickFor(raceMs, &tick, &blend);
        bool movedBack = false;
        if (!module->clock->SeekTo(tick, &message, &movedBack)) {
            Report(error, errorSize, message);
            return 0;
        }
        // A jump (a scrub, new controls) starts the car's effects afresh.
        const double delta = raceMs - module->previousRaceMs;
        const bool jumped = module->clock->TakeJumped() ||
                std::isnan(module->previousRaceMs) || delta < 0.0 || delta > 250.0;
        module->previousRaceMs = raceMs;

        const fvr_camera camera = ToCamera(frame->camera);
        fvr_race_view view = FVR_INIT(fvr_race_view);
        view.flags = (frame->showCar != 0 ? 0u : FVR_RACE_VIEW_NO_CAR) |
                (movedBack ? FVR_RACE_VIEW_REWINDING : 0u) |
                (jumped ? FVR_RACE_VIEW_RESET : 0u);
        const bool gameCamera = frame->gameCamera >= 1 && frame->gameCamera <= 3;
        view.view_camera = gameCamera ? nullptr : &camera;
        view.camera = gameCamera ? static_cast<std::uint32_t>(frame->gameCamera) : 0u;
        // Countdown moments (negative race times) show the countdown.
        view.clock_ms = std::max(0.0, CountdownMs + raceMs);
        view.tick_blend = blend;
        const fvr_result drawn = fvr_race_render(module->race, target, &view, nullptr);
        if (drawn == FVR_ERROR_DEVICE) return Recover(module, error, errorSize);
        if (drawn == FVR_ERROR_NOT_READY) return -1;
        if (drawn != FVR_OK) {
            Report(error, errorSize, LastError("the frame failed to render"));
            return 0;
        }
        fvr_race_state state = FVR_INIT(fvr_race_state);
        fvr_race_get_state(module->race, &state);
        FtrmCarState &car = module->carState;
        car.raceTimeMs = frame->raceTimeMs;
        car.tick = tick;
        std::memcpy(car.position, state.position, sizeof car.position);
        car.shown = frame->showCar != 0 ? 1 : 0;
        car.controlCount = module->controlCount;
        ++car.framesDrawn;
        return 1;
    } catch (const std::exception &exception) {
        Report(error, errorSize, exception.what());
    } catch (...) {
        Report(error, errorSize, "the frame failed to render");
    }
    return 0;
}

}  // namespace

FTRM_EXPORT int ftrm_draw_shared(FtrmModule *module, const FtrmFrame *frame,
                                 int *slot, char *error, int errorSize) {
    if (module == nullptr || frame == nullptr || slot == nullptr) return 0;
    if (!module->uploaded || !module->clock) {
        Report(error, errorSize, "no map is loaded");
        return 0;
    }
    if (module->frames == nullptr) {
        Report(error, errorSize, "no shared frames to draw into");
        return 0;
    }
    const int drawn = DrawInto(module, frame, module->frames, error, errorSize);
    if (drawn == -1) {
        Report(error, errorSize, "the host still holds the next shared frame");
        return 0;
    }
    if (drawn != 1) return drawn;
    std::uint32_t last = 0u;
    if (fvr_target_last_slot(module->frames, &last) != FVR_OK) {
        Report(error, errorSize, LastError("the frame failed to render"));
        return 0;
    }
    *slot = static_cast<int>(last);
    return 1;
}

FTRM_EXPORT int ftrm_draw_pixels(FtrmModule *module, const FtrmFrame *frame, int width, int height,
                                 unsigned char *rgba, int rowBytes, char *error, int errorSize) {
    if (module == nullptr || frame == nullptr || rgba == nullptr || width <= 0 || height <= 0 ||
        rowBytes < 4 * width) {
        Report(error, errorSize, "the frame's settings are invalid");
        return 0;
    }
    if (!module->uploaded || !module->clock) {
        Report(error, errorSize, "no map is loaded");
        return 0;
    }
    if (module->pixels == nullptr || module->pixelsWidth != static_cast<std::uint32_t>(width) ||
        module->pixelsHeight != static_cast<std::uint32_t>(height)) {
        if (module->pixels != nullptr) fvr_target_destroy(module->pixels);
        module->pixels = nullptr;
        fvr_target_desc desc = FVR_INIT(fvr_target_desc);
        desc.width = static_cast<std::uint32_t>(width);
        desc.height = static_cast<std::uint32_t>(height);
        desc.format = FVR_FORMAT_RGBA8;
        if (fvr_target_create(module->context, &desc, &module->pixels) != FVR_OK) {
            Report(error, errorSize, LastError("the frame's target could not be made"));
            module->pixels = nullptr;
            return 0;
        }
        module->pixelsWidth = desc.width;
        module->pixelsHeight = desc.height;
    }
    const int drawn = DrawInto(module, frame, module->pixels, error, errorSize);
    if (drawn != 1) return drawn == -1 ? 0 : drawn;
    if (fvr_target_read_pixels(module->pixels, FVR_FORMAT_RGBA8, rgba,
                               static_cast<std::size_t>(rowBytes) * static_cast<std::size_t>(height),
                               static_cast<std::size_t>(rowBytes)) != FVR_OK) {
        Report(error, errorSize, LastError("the frame could not be read"));
        return 0;
    }
    // Opaque (the frame's alpha is whatever the passes left).
    for (int row = 0; row < height; ++row) {
        unsigned char *pixel = rgba + static_cast<std::size_t>(row) * static_cast<std::size_t>(rowBytes);
        for (int column = 0; column < width; ++column, pixel += 4) pixel[3] = 255u;
    }
    return 1;
}

FTRM_EXPORT void ftrm_frame_released(FtrmModule *module, int slot) {
    if (module == nullptr || module->frames == nullptr || slot < 0) return;
    fvr_target_release_slot(module->frames, static_cast<std::uint32_t>(slot));
}

FTRM_EXPORT int ftrm_car_state(FtrmModule *module, FtrmCarState *state) {
    if (module == nullptr || state == nullptr || module->carState.framesDrawn == 0u) return 0;
    *state = module->carState;
    return 1;
}

FTRM_EXPORT void ftrm_release(FtrmModule *module) {
    if (module == nullptr) return;
    module->Release();
}

FTRM_EXPORT int ftrm_set_vehicle_skin(FtrmModule *module, const char *skin, char *error, int errorSize) {
    if (module == nullptr) return 0;
    const std::string wanted = skin != nullptr ? skin : "";
    if (module->race != nullptr && fvr_race_set_vehicle_skin(module->race, wanted.c_str()) != FVR_OK) {
        Report(error, errorSize, LastError("the car's skin could not be loaded"));
        return 0;
    }
    module->vehicleSkin = wanted;
    return 1;
}

FTRM_EXPORT int ftrm_profile_vehicle_skin(FtrmModule *module, int vehicle, char *buffer, int bufferSize) {
    if (module == nullptr || module->context == nullptr || vehicle < 0 || bufferSize < 0) return -1;
    std::size_t length = 0u;
    if (fvr_context_profile_vehicle_skin(module->context, static_cast<std::uint32_t>(vehicle), buffer,
                                         static_cast<std::size_t>(bufferSize), &length) != FVR_OK)
        return -1;
    return static_cast<int>(length);
}

FTRM_EXPORT int ftrm_vehicle_skins(FtrmModule *module, int vehicle, void (*each)(void *user, const char *skin),
                                   void *user) {
    if (module == nullptr || module->context == nullptr || vehicle < 0) return -1;
    std::uint32_t count = 0u;
    if (fvr_context_vehicle_skins(module->context, static_cast<std::uint32_t>(vehicle), each, user, &count) != FVR_OK)
        return -1;
    return static_cast<int>(count);
}

FTRM_EXPORT void ftrm_destroy(FtrmModule *module) {
    if (module == nullptr) return;
    module->Release();
    delete module;
}

FTRM_EXPORT int ftrm_export_video(const FtrmVideoSettings *settings,
                                  FtrmVideoProgress progress, void *user,
                                  const volatile int *cancel, char *error,
                                  int errorSize) {
    if (settings == nullptr || settings->mapPath == nullptr ||
        settings->outputPath == nullptr || settings->width <= 0 ||
        settings->height <= 0 || settings->framesPerSecond <= 0 ||
        settings->packsDirectory == nullptr) {
        Report(error, errorSize, "the video settings are incomplete");
        return 0;
    }
    UseHostedThreadDefaults();
    fvr_context context = nullptr;
    fvr_race race = nullptr;
    fvr_target target = nullptr;
    const auto fail = [&](const std::string &message) {
        Report(error, errorSize, message);
        if (target != nullptr) fvr_target_destroy(target);
        if (race != nullptr) fvr_race_destroy(race);
        if (context != nullptr) fvr_context_destroy(context);
        return 0;
    };
    try {
        std::string message;
        context = CreateContext(settings->packsDirectory,
                                settings->cacheDirectory ? settings->cacheDirectory : "",
                                Kept().physicalDevice, &message);
        if (context == nullptr) return fail(message);
        std::vector<std::uint8_t> challenge;
        if (!ReadChallenge(context, settings->mapPath, &challenge, &message)) return fail(message);
        race = CreateRace(context, challenge, &message);
        if (race == nullptr) return fail(message);
        const std::vector<fvr_control_event> controls =
                ToControls(settings->controls, settings->controlCount);
        if (fvr_race_set_controls(race, controls.data(),
                                  static_cast<std::uint32_t>(controls.size())) != FVR_OK) {
            return fail(LastError("the run's controls were refused"));
        }
        // Even sizes, as H.264 needs.
        const int width = settings->width & ~1;
        const int height = settings->height & ~1;
        fvr_target_desc targetDesc = FVR_INIT(fvr_target_desc);
        targetDesc.width = static_cast<std::uint32_t>(width);
        targetDesc.height = static_cast<std::uint32_t>(height);
        targetDesc.format = FVR_FORMAT_RGBA8;
        if (fvr_target_create(context, &targetDesc, &target) != FVR_OK) {
            return fail(LastError("the video frame could not be allocated"));
        }
        forevertas_module::VideoWriter writer;
        if (!writer.Open(settings->outputPath, width, height,
                         settings->framesPerSecond, settings->bitrateKbps,
                         &message)) {
            return fail(message);
        }
        // From the countdown to the run's end, then a second more.
        const double totalMs = CountdownMs + std::max(0, settings->durationMs) + 1000.0;
        const int frameCount = static_cast<int>(
                std::ceil(totalMs * settings->framesPerSecond / 1000.0));
        std::vector<unsigned char> rgba(static_cast<std::size_t>(width) * height * 4);
        std::uint32_t raceTick = 0u;
        for (int index = 0; index < frameCount; ++index) {
            if (cancel != nullptr && *cancel != 0) {
                writer.Close(&message);
                std::error_code ignored;
                std::filesystem::remove(std::filesystem::u8path(settings->outputPath), ignored);
                return fail("the export was stopped");
            }
            const double clockMs = index * 1000.0 / settings->framesPerSecond;
            fvr_race_view view = FVR_INIT(fvr_race_view);
            view.flags = FVR_RACE_VIEW_HUD | FVR_RACE_VIEW_INTERFACE_TIME;
            view.camera = static_cast<std::uint32_t>(std::clamp(settings->camera, 1, 3));
            view.clock_ms = clockMs;
            view.interface_time_ms = static_cast<std::int64_t>(clockMs);
            const double raceMs = clockMs - CountdownMs;
            if (raceMs > 0.0) {
                std::uint32_t tick = 0u;
                float blend = 1.0f;
                TickFor(raceMs, &tick, &blend);
                if (tick > raceTick) {
                    if (fvr_race_step(race, tick - raceTick) != FVR_OK) {
                        return fail(LastError("the race could not be stepped"));
                    }
                    raceTick = tick;
                }
                view.tick_blend = blend;
            }
            if (fvr_race_render(race, target, &view, nullptr) != FVR_OK ||
                fvr_target_read_pixels(target, FVR_FORMAT_RGBA8, rgba.data(), rgba.size(), 0u) !=
                        FVR_OK) {
                return fail(LastError("the frame failed to render"));
            }
            if (!writer.Write(rgba.data(), &message)) return fail(message);
            if (progress != nullptr) progress(user, index + 1, frameCount);
        }
        if (!writer.Close(&message)) return fail(message);
        fvr_target_destroy(target);
        fvr_race_destroy(race);
        fvr_context_destroy(context);
        return 1;
    } catch (const std::exception &exception) {
        return fail(exception.what());
    } catch (...) {
        return fail("the video failed to render");
    }
}
