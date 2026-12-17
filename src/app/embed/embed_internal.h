#ifndef FOREVERVIEWER_EMBED_INTERNAL_H
#define FOREVERVIEWER_EMBED_INTERNAL_H

// Shared by the scene and race halves of the embed API.

#include <foreverviewer/embed.h>

#include <forevervalidator/camera.h>
#include <forevervalidator/experimental/physics_sandbox.h>
#include <forevervalidator/native.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "app/viewer/renderer.h"
#include "app/viewer/native_render_device.h"

class ReplayFile;
#include "app/viewer/presentation_state.h"
#include "app/viewer/paged_history.h"
#include "app/viewer/render_camera.h"
#include "app/vk/gpu.h"
#include "app/vk/load_profile.h"
#include "scene/map_scene_loader.h"

// Internal to the libraries: shared libraries do not export it.
#if defined(__GNUC__)
#pragma GCC visibility push(hidden)
#define FOREVERVIEWER_EMBED_INTERNAL __attribute__((visibility("hidden")))
#else
#define FOREVERVIEWER_EMBED_INTERNAL
#endif

namespace foreverviewer::embed {

namespace detail {

namespace fv = forevervalidator;
namespace sandbox = forevervalidator::experimental;

fv::MapEnvironment ToMapEnvironment(Environment environment);
fv::VehicleModel ToVehicleModel(Vehicle vehicle);
std::optional<Environment> FromMapEnvironment(fv::MapEnvironment environment);
std::optional<Vehicle> FromVehicleModel(fv::VehicleModel vehicle);
const char *EnvironmentPackName(Environment environment);
// Each vehicle ships in its home environment's pack.
const char *VehiclePackName(Vehicle vehicle);

bool ReadFileBytes(const std::filesystem::path &path,
                   std::vector<std::uint8_t> *bytes);

// FNV-1a over every input that shapes a light-map bake.
class CacheKey {
public:
    void Bytes(const void *data, std::size_t size);
    void Text(const std::string &text);
    void U64(std::uint64_t value);
    std::uint64_t Value() const { return hash_; }
    std::string FileName() const;

private:
    std::uint64_t hash_ = 0xcbf29ce484222325ull;
};

// Installed packs are identified by name, size, and modification time.
void AddPackIdentity(CacheKey &key, const assets::Provider &files);

// What scenes and races take from the TMUF installation.
struct Installation {
    std::optional<fv::AssetSource> assets;
    // Every game file the renderer reads.
    std::shared_ptr<const assets::Provider> files;
    // GameData on disk, for the simulation's loose files; empty when the
    // files are not on disk.
    std::string gameDataDirectory;
    // Source display profile (LM size/user identity); render quality is pinned.
    std::vector<std::uint8_t> displayConfig;
    UPlugRenderDevice renderDevice;
    // Reference physics, with the parity target's scene options.
    sandbox::PhysicsSandboxOptions sandboxOptions;
};
// The game's files as Options name them (the host's provider, or the
// install found from its folders), and GameData's folder when on disk.
bool OpenGameFiles(const Options &options, std::shared_ptr<const assets::Provider> *files,
                   std::string *gameData, std::string *error);
bool OpenInstallation(const Options &options, Installation *installation,
                      std::string *error);

std::string SandboxErrorText(const sandbox::PhysicsSandboxError &error);

RenderCameraOutput ToRenderCamera(const Camera &camera);

// A ghost as TMUF records one.
struct GhostRecord {
    // The car every 100 ms from the race's start, packed as TMUF does.
    std::vector<std::uint8_t> samples;
    std::optional<std::uint32_t> finishMs;
    // Where the recording stops, for a run that does not finish.
    std::uint32_t endMs = 0u;
    // Each checkpoint crossed, the finish last: when, and the stunt score.
    std::vector<std::pair<std::uint32_t, std::uint32_t>> checkpoints;
    std::uint32_t respawns = 0u;
    std::uint32_t stunts = 0u;
};
// Packs the car as a ghost sample: the race's start, the race, or after
// the finish.
void AppendGhostSample(const sandbox::PhysicsSandboxStateView &view, bool start, bool finished,
                       std::vector<std::uint8_t> *samples);
// A whole TMUF replay around one ghost.
bool WriteReplayFile(const std::vector<std::uint8_t> &challenge, const GhostRecord &ghost,
                     const std::vector<ControlEvent> &controls, const ReplayDriver &driver,
                     std::vector<std::uint8_t> *replay, std::string *error);

// What a race looked like as it played forward: each race camera's path
// and state at each tick, and the HUD after each tick. A rewind shows it
// again backwards, and the race carries on from where the rewind stops with
// the cameras and HUD it had there. A bounded page cache archives older
// samples to automatically removed temporary files, not elapsed-time RAM.
struct RaceHistory {
    struct CameraSample {
        double clockMs = 0.0;
        RenderCameraOutput camera;
    };
    struct CameraState {
        double clockMs = 0.0;
        RaceCameraPresentation::State state;
    };
    // One camera's, by ascending presentation clock.
    struct CameraPath {
        PagedHistory<CameraSample> cameras;
        PagedHistory<CameraState> states;
    };
    // By tick.
    PagedHistory<std::optional<::foreverviewer::Renderer::RaceHudState>> hud;
};

// One of TMUF's race cameras (keys 1 to 3). All of them run as the race
// plays forward, shown or not, so that switching shows a camera where it
// would be, and a rewind retraces whichever camera is shown.
struct RaceCamera {
    // The controller refers to the session, so both stay in place.
    std::unique_ptr<fv::camera::RaceCameraSession> session;
    std::unique_ptr<RaceCameraPresentation> controller;
    bool internal = false;
    std::optional<RenderCameraOutput> finish;
    double finishClockMs = 0.0;
    // The clock it was last evaluated at, and what it gave.
    std::optional<double> evaluatedClockMs;
    RenderCameraOutput evaluated;
    RaceHistory::CameraPath path;
};

// The race a renderer shows, with TMUF's cameras for it.
struct RacePresentation {
    Race *race = nullptr;
    std::optional<fv::camera::RaceCameraEnvironment> cameraEnvironment;
    // Keys 1 to 3, and the one shown.
    std::array<RaceCamera, 3u> cameras;
    int cameraKey = 1;
    std::optional<double> previousClockMs;
    RaceHistory history;
    // Whether the last frame showed the race rewinding.
    bool rewound = false;
    // The camera of the last frame.
    std::optional<RenderCameraOutput> lastCamera;
    // Set by RestoreRaceCameras: the next frame keeps the cameras through a
    // jump or a rewind's end.
    bool camerasRestored = false;
};

// Compiled programs and the driver's pipelines persist in the cache
// directory's "vulkan" folder (or FOREVERVIEWER_GPU_CACHE when set), so
// later loads skip compiling them.
inline void UseGpuCaches(vk::Gpu *gpu, const std::string &cacheDirectory) {
    if (gpu == nullptr) return;
    if (const char *directory = std::getenv("FOREVERVIEWER_GPU_CACHE")) {
        gpu->Vulkan().SetCacheDirectory(directory);
    } else if (!cacheDirectory.empty()) {
        gpu->Vulkan().SetCacheDirectory((std::filesystem::path(cacheDirectory) / "vulkan").string());
    }
}

}  // namespace detail

struct FOREVERVIEWER_EMBED_INTERNAL Race::Impl {
    explicit Impl(detail::sandbox::PhysicsSandbox value)
        : sandbox(std::move(value)) {}

    detail::sandbox::PhysicsSandbox sandbox;
    Options options;
    std::shared_ptr<const assets::Provider> files;
    std::vector<std::uint8_t> displayConfig;
    // Identifies the track for light-map caching.
    std::uint64_t challengeHash = 0u;
    TrackInfo info;
    // The canonical timeline's own events (the race start), kept under the
    // host's controls.
    std::vector<detail::sandbox::PhysicsSandboxInputEvent> baseInputs;
    std::vector<ControlEvent> controls;
    std::uint32_t horizonMs = 0u;

    // Race time 0, and the poses TMUF shows during the countdown.
    detail::sandbox::PhysicsSandboxStateView start;
    detail::sandbox::PhysicsSandboxStateView countdown;
    detail::sandbox::PhysicsSandboxStateView startingWheelContact;
    // The last three ticks, which presentation interpolates between.
    detail::sandbox::PhysicsSandboxStateView preceding;
    detail::sandbox::PhysicsSandboxStateView previous;
    detail::sandbox::PhysicsSandboxStateView current;
    // Ticks the renderer has not observed yet, and whether the race jumped
    // since it last drew.
    std::vector<detail::sandbox::PhysicsSandboxStateView> unobserved;
    std::optional<detail::sandbox::PhysicsSandboxState> unobservedStart;
    std::uint32_t unobservedTicks = 0u;
    // Two rolling 30-second boundaries let a renderer prime only the tail.
    // The original boundary above remains available to full-state observers.
    std::optional<detail::sandbox::PhysicsSandboxState> presentationStart;
    std::optional<detail::sandbox::PhysicsSandboxState> presentationNextStart;
    std::uint32_t presentationStartTick = 0u;
    std::uint32_t presentationNextTick = 0u;
    bool jumped = false;
    // The earliest time new controls changed the race from since it last
    // drew: what a renderer recorded of it after then is stale.
    std::optional<std::uint32_t> changedFromMs;
    RaceState state;
    // Built by Create, handed to the renderer by LoadRace.
    std::optional<detail::sandbox::PhysicsSandboxRenderSceneHandle>
            renderScene;
    std::vector<CarShape> carShapes;
    std::vector<RaceGate> gates;
    // LoadGhost's replay ghost.
    std::shared_ptr<const ReplayFile> ghost;
    // FollowGhost between the recorded samples: a curve through them (SetGhostSmoothing).
    bool smoothGhost = false;

    bool ApplyControls(std::string *error);
    void Publish(const detail::sandbox::PhysicsSandboxStateView &view);
    bool ObservePending(const std::function<void(const detail::sandbox::PhysicsSandboxStateView &)> &observe,
                        bool recentOnly = false);
};

struct FOREVERVIEWER_EMBED_INTERNAL Race::Snapshot::Impl {
    detail::sandbox::PhysicsSandboxState state;
    std::uint32_t timeMs = 0u;
};

struct FOREVERVIEWER_EMBED_INTERNAL Renderer::Impl {
    Impl(detail::sandbox::MapSceneLoader value, Options hostOptions,
         std::shared_ptr<const assets::Provider> gameFiles,
         std::vector<std::uint8_t> displayConfig, UPlugRenderDevice device)
        : scenes(std::move(value)), options(std::move(hostOptions)),
          files(std::move(gameFiles)),
          displayConfigBytes(std::move(displayConfig)), renderDevice(device) {}

    // Builds scenes from installed assets; nothing is simulated.
    detail::sandbox::MapSceneLoader scenes;
    Options options;
    std::shared_ptr<const assets::Provider> files;
    std::vector<std::uint8_t> displayConfigBytes;
    UPlugRenderDevice renderDevice;
    // The light-map cache entry for a scene or a track (by its hash), or
    // empty without a cache.
    std::filesystem::path LightMapCachePath(const Scene &scene) const;
    std::filesystem::path TrackLightMapCachePath(
            std::uint64_t challengeHash) const;

    // A scene built by PrepareScene, waiting for LoadScene to upload it.
    struct Prepared {
        Scene scene;
        detail::sandbox::PhysicsSandboxStateView state;
        detail::sandbox::PhysicsSandboxRenderSceneHandle renderScene;
        std::vector<detail::sandbox::PhysicsSandboxCollisionTriangle>
                collision;
    };
    std::optional<Prepared> prepared;

    std::unique_ptr<::foreverviewer::Renderer> renderer;
    detail::sandbox::PhysicsSandboxStateView state;
    std::vector<detail::sandbox::PhysicsSandboxCollisionTriangle> collision;
    std::optional<double> previousTimeSeconds;

    std::optional<detail::RacePresentation> race;
    // The loaded race's car.
    std::optional<Vehicle> vehicle;
};

// The skin TMUF gives a car whose ghost names none (its Default.zip).
std::string DefaultSkinPath(Vehicle vehicle);
// The renderer's packed runs of a crowd's (embed_crowd.cpp).
::foreverviewer::CrowdRuns CrowdRunsToRenderer(CrowdRuns runs);
// A skin zip's bytes by game path (in the player's folder or the
// downloads) or as a zip file on the local disk (embed_skins.cpp).
bool ReadSkinZip(const assets::Provider *files, const std::string &skin, std::vector<std::uint8_t> *zip,
                 std::string *error);

}  // namespace foreverviewer::embed

#if defined(__GNUC__)
#pragma GCC visibility pop
#endif

#endif
