#pragma once

#include <array>
#include <atomic>
#include "format/materials/skin_material_remap_catalog.h"
#include "app/viewer/frame/frame_camera.h"
#include "app/viewer/frame/frame_clock.h"
#include "app/viewer/frame/frame_context.h"
#include "app/viewer/frame/frame_scheduler.h"
#include "app/viewer/frame/instance_table.h"
#include "app/viewer/frame/mip_selection.h"
#include "app/viewer/frame/pass_state.h"
#include "app/viewer/shadows/shadow_cascades.h"
#include "app/viewer/frame/plane_range.h"
#include "app/viewer/function_ref.h"
#include "app/viewer/native_special_shader_queue.h"
#include "app/viewer/native_world_resources.h"
#include "app/viewer/native_water_targets.h"
#include "app/viewer/native_water_camera.h"
#include "app/viewer/lightmap_bake_pipeline.h"
#include "app/viewer/standalone_lightmap_baker.h"
#include <filesystem>
#include <future>
#include <functional>
#include <map>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "app/assets/game_files.h"
#include "app/vk/gpu.h"
#include "app/vk/presenter.h"
#include "app/vk/resident.h"
#include "app/viewer/debug_overlay.h"
#include "app/viewer/render_window.h"
#include "app/viewer/render_workers.h"
#include "app/viewer/side_thread.h"
#include "app/viewer/render_camera.h"
#include "app/viewer/vehicle_flare_occlusion.h"
#include "app/viewer/vehicle_flare_composition.h"
#include "app/viewer/native_vehicle_shadow.h"
#include "app/viewer/native_directional_shadow.h"
#include "app/viewer/native_shadow_caster_scene.h"
#include "app/viewer/native_world_plane_source_lookup.h"
#include "app/viewer/shadow_caster_prefilter.h"
#include "app/viewer/native_shader_uv.h"
#include "app/viewer/native_world_render_state.h"
#include "app/viewer/native_world_frame_collection.h"
#include "app/viewer/world_light_binding.h"
#include "app/viewer/native_scene_fx_runtime.h"
#include "app/viewer/native_sprite_order.h"
#include "app/viewer/world_packets.h"
#include "app/viewer/native_water_capture_cull.h"
#include "app/viewer/native_water_multisample.h"

#include <forevervalidator/camera.h>
#include <forevervalidator/experimental/physics_sandbox_types.h>
#include "app/viewer/hud_speed_distance.h"
#include "app/viewer/race_hologram_overlay.h"
#include "app/viewer/race_path_overlay.h"
#include "app/viewer/hud_split.h"
#include "app/viewer/hud_timer.h"
#include "app/viewer/vehicle_particle_emitter_state.h"
#include "app/viewer/vehicle_particle_random.h"
#include "app/viewer/vehicle_particle_schedule.h"
#include "app/viewer/vehicle_particle_timeline.h"
#include "app/viewer/vehicle_water_presentation.h"
#include "format/static_solid/static_solid_archive_control_model.h"
#include "format/config/cloud_function_gbx_reader.h"
#include "format/config/ambient_occlusion_gbx_reader.h"
#include "format/effects/game_interface_archive_reader.h"

class CPlugShader;
class CPlugBitmap;

namespace foreverviewer {

class AuthoredPreLight;
class AuthoredTSelfI;
class AuthoredWorldPass;
class NativeTexturePost;
class NativeWaterStencil;
class NativeWaterTargets;
struct NativeWaterResolveProgram;

struct ModelDraws;
struct OffSceneFrame;
struct OffSceneRun;
enum class OffSceneMode;
struct MainQueueLists;
struct VehicleParticleVertex;
struct VehicleParticleTextureAddress;
struct ShadowCascadePass;
struct ShadowDrawState;
struct ShadowCasterMaterial;
struct ShadowCasterSet;
struct PreparedShadowCaster;
struct SceneUpload;
struct MaterialUpload;
struct HeadlightPass;
struct NativeDeferredRealProvider;
struct LightFromMapCamera;
struct VehicleFrame;
struct FrameTimes;
struct FrameCamera;
struct VehicleCameraView;
struct RenderDiagnostics;
struct MainViewCulling;
struct ParticleDeferral;
struct LiveVehicleShadow;
struct CloudCull;
class FrameScheduler;
class InstancePoses;
struct InstanceRecording;
struct WorldPacket;
struct WorldDynamicValues;
struct SceneFxOutput;
struct FrameContext;
class DrawProfile;

class Renderer {
public:
    // Threads recording world draws (FOREVERVIEWER_DRAW_THREADS), plus this one.
    static std::uint32_t RecordingThreads();
    Renderer();
    ~Renderer();
    Renderer(const Renderer &) = delete;
    Renderer &operator=(const Renderer &) = delete;

    // A window of its own (RenderWindow) presenting through a Vulkan swapchain.
    bool Open(int width, int height, const char *title, std::string *error);
    // Offline video mode: a Vulkan device with no window and no display
    // server, rendering into a private image of exactly width x height.
    // ReadFramePixels/CaptureFrame read that image.
    bool OpenHeadless(int width, int height, std::string *error);
    // Embedded mode: renders with the host's GPU interface, into the host's
    // frame. The host owns the window, the frames and presentation, and
    // names the image each frame lands in (an R8G8B8A8 color attachment it
    // later samples).
    bool OpenExternal(vk::Gpu &gpu, std::string *error);
    void SetExternalTarget(vk::Image *color, int width, int height);
    // The GPU interface the renderer draws through (for hosts that draw too).
    vk::Gpu &Gpu() { return *gpu_; }
    // Embedded hosts ignore standalone overrides, retaining installed LM size.
    void SetParityDisplayTarget() { parityDisplayTarget_ = true; }
    // What frames leave out of the game's image by default: water
    // reflections (water shades with its capture's clear colour) and the
    // shadow cascades beyond the nearest ones (the world beyond them is
    // lit). Full quality draws everything as the game does; so does
    // FOREVERVIEWER_QUALITY=full, which wins over this.
    void SetFullQuality(bool full) { fullQuality_ = full; }
    bool FullQuality() const;
    vk::TextureId WaterReflectionStandIn(std::uint32_t argb);
    // Optional file that persists the standalone light-map bake. The caller
    // derives its name from every scene and bake input; a readable entry for
    // the same atlas replaces the bake, and a new bake is written there.
    void SetLightMapCachePath(std::filesystem::path path) {
        lightMapCachePath_ = std::move(path);
    }
    // Where a device the renderer opens itself (Open, OpenHeadless) keeps
    // compiled programs and pipelines across runs; set before opening.
    void SetGpuCacheDirectory(std::string directory) {
        gpuCacheDirectory_ = std::move(directory);
    }
    // Threads for a standalone light-map bake; 0 uses every hardware thread.
    void SetLightMapBakeThreadCount(std::uint32_t count) {
        lightMapBakeThreadCount_ = count;
    }
    // Bake the light map on a background job: the scene renders at once
    // with a neutral light map, then a coarse and a full bake replace it.
    // Off: UploadScene waits for the bake (images match the full bake from
    // the first frame).
    void SetLightMapBakeInBackground(bool background) {
        lightMapBakeInBackground_ = background;
    }
    // True while a background bake has not delivered its full light map.
    bool LightMapBakePending() const { return pendingLightMapBake_ || lightMapBakeJob_ != nullptr; }
    // See StandaloneLightMapBakeOptions::shadowExtentScale; 1 is native.
    void SetLightMapShadowExtentScale(float scale) {
        lightMapShadowExtentScale_ = scale;
    }
    // Caps the light-map atlas below the display settings' size; a power
    // of two, or 0 for no cap.
    void SetLightMapAtlasLimit(std::uint32_t size) {
        lightMapAtlasLimit_ = size;
    }
    // Whether TMUF's installed light-map cache serves this scene at the
    // parity target's atlas size, so that uploading it bakes nothing.
    static bool HasInstalledLightMap(
            const forevervalidator::experimental::PhysicsSandboxRenderScene &scene,
            const assets::Provider &files, const std::string &mood,
            const std::string &mapName, const std::string &mapAuthor,
            const std::string &challengeUid);
    bool UploadScene(
            forevervalidator::experimental::PhysicsSandboxRenderSceneHandle scene,
            const assets::Provider &files,
            const std::string &environment,
            const std::string &vehicleEnvironment,
            const std::string &mood,
            const std::string &mapName,
            const std::string &mapAuthor,
            const std::string &challengeUid,
            const std::string &vehicleSkinPath,
            const std::string &ghostVehicleSkinPath,
            const std::string &avatarPath,
            std::string *error);
    // Updates a non-packed classic dynamic stream without reinstalling its
    // visual or changing its topology/all-key bounds. Scheduling is external.
    bool UpdateClassicDynamicVertices(std::uint32_t meshIndex,
            const std::vector<forevervalidator::experimental::PhysicsSandboxRenderVertex> &vertices);
    void ConfigureGhostTrajectory(
            std::vector<std::array<float, 3u>> positions,
            std::vector<std::array<float, 4u>> rotations,
            std::uint32_t fixedStepMs);
    void ConfigureGhostTrajectory(
            std::vector<std::array<float, 3u>> positions,
            std::vector<std::array<float, 4u>> rotations,
            std::uint32_t fixedStepMs,
            std::vector<float> brakeInputs);
    // Holds the ghost car at a pose instead of along its trajectory, as
    // when a host points at a moment of a route; nothing lets it follow
    // the trajectory again.
    struct GhostPose {
        glm::vec3 position{0.0f};
        glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
        float brake = 0.0f;
    };
    void HoldGhost(std::optional<GhostPose> pose) {
        heldGhostPose_ = std::move(pose);
    }
    void SetVehicleParticleRandomStateBeforeFirstBirth(std::uint32_t state);
    // Continuous water splash of the car at a frame (row-major rotation,
    // then translation) and speed; empty: no splash presentation.
    using VehicleWaterQuery =
            std::function<forevervalidator::experimental::PhysicsSandboxWaterSplashState(
                    const std::array<float, 12> &frame,
                    const forevervalidator::Vector3 &linearSpeed)>;
    void SetVehicleWaterQuery(VehicleWaterQuery query) {
        vehicleWaterQuery_ = std::move(query);
        vehicleWaterPresentation_.Reset();
    }
    void SetVehicleParticleRandomStatesBeforeBirth(
            std::vector<VehicleParticleRandomBirthState> states);
    void SetVehicleParticleRandomBirthStateOverrides(
            std::vector<std::pair<std::uint64_t, std::uint32_t>> overrides);
    void SetVehicleParticleLightFromMapColors(
            VehicleParticleLightFromMapColors colors);
    void SetStuntsTimeLimitMs(std::uint32_t timeLimitMs);
    void SetRaceComparison(std::optional<RaceHudComparison> comparison);
    void SetHudEnabled(bool enabled) { hudEnabled_ = enabled; }
    // The debug overlay (fps, frame times, GPU ms per pass); F3 cycles it
    // in the window.
    void SetDebugOverlayMode(DebugOverlay::Mode mode) { debugOverlay_.SetMode(mode); }
    DebugOverlay::Mode DebugOverlayMode() const { return debugOverlay_.CurrentMode(); }
    void SetDebugOverlayInfo(std::string info) { debugOverlay_.SetInfo(std::move(info)); }
    // Presentation synchronised to the display (FIFO) or not (immediate,
    // else mailbox); V toggles it in the window.
    void SetVsync(bool vsync);
    void SetLocalVehicleVisible(bool visible) { localVehicleVisible_ = visible; }
    std::optional<std::uint32_t>
    ConsumeCameraSelection() {
        auto selection = pendingCameraSelection_;
        pendingCameraSelection_.reset();
        return selection;
    }
    void Draw(
            const forevervalidator::camera::RaceCameraOutput &camera,
            const forevervalidator::experimental::PhysicsSandboxStateView &state,
            const forevervalidator::camera::RaceCameraOutput *vehicleCamera =
                    nullptr,
            const forevervalidator::experimental::PhysicsSandboxStateView
                    *particleEmitterState = nullptr,
            bool advanceFlareQueries = true,
            bool synchronizeInitialFlareQuery = true,
            const forevervalidator::experimental::PhysicsSandboxStateView
                    *vehicleEffectsState = nullptr);
    void Draw(
            const RenderCameraOutput &camera,
            const forevervalidator::experimental::PhysicsSandboxStateView &state,
            const forevervalidator::camera::RaceCameraOutput *vehicleCamera = nullptr,
            const forevervalidator::experimental::PhysicsSandboxStateView
                    *particleEmitterState = nullptr,
            bool advanceFlareQueries = true,
            bool synchronizeInitialFlareQuery = true,
            const forevervalidator::experimental::PhysicsSandboxStateView
                    *vehicleEffectsState = nullptr);
    void ObserveState(
            const forevervalidator::experimental::PhysicsSandboxStateView &state);
    // After the race jumps (a restored state), the next observed state
    // starts the car's effects, flares, and HUD afresh, as a rewind does.
    void ResetRacePresentation();
    // The race HUD as it stood after observing a tick: its distance count,
    // speed, split, and finish. Putting it back after observing the same
    // tick again, as a host returning to it can, keeps the HUD from counting
    // the distance from zero.
    struct RaceHudState {
        bool observedFinish = false;
        std::uint32_t observedRespawnCount = 0u;
        RaceHudDistanceAccumulator distance;
        RaceHudInputSpeedCache inputSpeed;
        float displayedDistanceSpeedTime = 0.0f;
        float displayedSpeed = 0.0f;
        std::optional<std::uint64_t> checkpointValueLatchMs;
        RaceHudSplitState split;
    };
    RaceHudState SaveRaceHudState() const;
    void RestoreRaceHudState(const RaceHudState &state);
    // Routes over the race, drawn in the world under the HUD (see
    // RacePathOverlay); a route of fewer than two points is not drawn.
    void SetRaceRoutes(std::vector<RacePathOverlay::Route> routes) {
        racePath_.SetRoutes(std::move(routes));
    }
    // Holograms standing in the race's world, drawn with its routes (see
    // RaceHologramOverlay): meshes the host makes, and copies of the car.
    std::uint32_t CreateHologramMesh(
            const std::vector<RaceHologramOverlay::Vertex> &vertices,
            const std::vector<std::uint32_t> &indices) {
        return raceHolograms_.CreateMesh(vertices, indices);
    }
    void DestroyHologramMesh(std::uint32_t mesh) {
        raceHolograms_.DestroyMesh(mesh);
    }
    // The clock routes and holograms animate on (seconds); nothing: wall time.
    void SetOverlayClock(std::optional<double> seconds) {
        racePath_.SetClock(seconds);
        raceHolograms_.SetClock(seconds);
    }
    void SetRaceHolograms(std::vector<RaceHologramOverlay::Instance> holograms) {
        raceHolograms_.SetInstances(std::move(holograms));
    }
    // Where a world point showed in the last frame drawn, in pixels from
    // its top left; nothing behind the camera or before a first frame.
    std::optional<glm::vec2> ProjectToLastFrame(const glm::vec3 &point) const;
    // The world ray through a pixel of the last frame drawn: its origin at
    // the eye and its unit direction; nothing before a first frame.
    std::optional<std::pair<glm::vec3, glm::vec3>> RayThroughLastFrame(
            const glm::vec2 &pixel) const;
    void PublishFlarePresentation(
            const forevervalidator::camera::RaceCameraOutput &camera,
            const forevervalidator::experimental::PhysicsSandboxStateView &state,
            double ghostRaceTimeMs) {
        flarePresentation_.Publish(camera, state.car, ghostRaceTimeMs);
    }
    void ObserveParticlePresentationState(
            const forevervalidator::experimental::PhysicsSandboxStateView &state,
            const forevervalidator::experimental::PhysicsSandboxStateView
                    *emitterState = nullptr,
            bool deferDistanceReactivation = false,
            std::size_t preparedDrawCount = 1u,
            std::optional<std::uint64_t> geometryTimeMs = std::nullopt);
    void SetExplicitParticlePresentationHistory(bool enabled) {
        explicitParticlePresentationHistory_ = enabled;
    }
    void ObservePresentationState(
            const forevervalidator::experimental::PhysicsSandboxStateView &state);
    void ObserveDirectionalFlarePresentationTime(
            std::uint64_t presentationTimeMs);
    void ObserveDirectionalFlareCameraPosition(
            std::uint64_t raceTimeMs,
            const forevervalidator::camera::RaceCameraOutput &camera);
    void SetDirectionalFlareCameraDelayMs(std::uint32_t delayMs) {
        directionalFlareCameraDelayMs_ = delayMs;
    }
    void ObserveRaceHudPresentation(
            std::int32_t racePresentationTimeMs,
            std::int64_t interfaceTimeMs);
    void ObserveRaceCountdownPresentation(
            std::int32_t raceAdapterTimeMs,
            std::int64_t interfaceTimeMs);
    void SetRaceHudPresentationTimeMs(std::uint32_t timeMs) {
        hudPresentationTimeMs_ = timeMs;
    }
    void PollEvents();
    bool ShouldClose() const;
    void SetTitle(const std::string &title);
    // Deterministic animation clock for offline rendering: overrides every
    // wall-clock-driven visual animation (water, clouds, sub-visual material
    // functions, vehicle flares, video textures). nullopt (the default)
    // keeps the wall-clock behavior. The value is seconds relative to race
    // start (negative during the countdown prestart).
    void SetAnimationClock(std::optional<double> secondsSinceRaceStart);
    // Native scheme 10 updates material functions; viewport draws only read
    // their retained values, including after a presentation-only resync.
    void UpdateShaderFunctions(std::uint32_t selectedAdapterTimeMs);
    // Per-presentation current is independent of the retained material cache.
    // nullopt derives the ordinary local adapter from race time and prestart.
    void SetPresentationAdapterTimeMs(std::optional<std::uint32_t> timeMs) {
        presentationAdapterTimeMs_ = timeMs;
    }
    // Host presentation delta is independent of the deterministic race clock.
    void SetPresentationFrameDeltaSeconds(std::optional<float> seconds) {
        presentationFrameDeltaSeconds_ = seconds;
    }
    void SetPresentationVehicleStateTimeMs(std::optional<double> timeMs) {
        presentationVehicleStateTimeMs_ = timeMs;
    }
    // Scene material functions begin before race zero, at countdown start.
    void SetScenePrestartDurationMs(std::uint32_t durationMs);
    bool CaptureFrame(const std::string &path, std::string *error) const;
    // Reads the current output framebuffer (window back buffer, or the
    // headless presentation framebuffer) as top-down RGB24 rows.
    // CaptureFrame is implemented on top of this.
    bool ReadFramePixels(std::vector<unsigned char> *rgbTopDown, int *width,
                         int *height, std::string *error) const;

    // A directional shadow caster as the cascades draw it
    // (shadows/shadow_caster_record.h).
    struct ShadowCasterRecord;

private:
    static constexpr std::size_t ShadowCascadeCount = NativeShadowCascadeCount;
    struct Mesh;
    struct Texture;
    struct VehicleParticle;
    struct VehicleFlareState {
        // Occlusion queries by wheel slot: frame number and query index.
        std::array<std::pair<std::uint64_t, std::uint32_t>, 4> queries{};
        VehicleFlareOcclusionQueryWheel queryWheel;
        float visibleIntensity = 0.0f;
        bool visible = false;
    };

    bool BuildProgram(std::string *error);
    bool BuildSkyProgram(std::string *error);
    bool BuildHudProgram(std::string *error);
    bool BuildHemiProgram(std::string *error);
    bool BuildLightFromMapProgram(std::string *error);
    bool BuildLampReflectionProgram(std::string *error);
    void ClearLampReflectionMask();
    void DrawLampReflections(const glm::mat4 &viewProjection, const glm::vec3 &eye, const glm::vec3 &right,
                             const glm::vec3 &up, const glm::vec3 &forward);
    bool BuildCloudLightOccProgram(std::string *error);
    bool BuildShadowProgram(std::string *error);
    bool BuildVehicleShadowProgram(std::string *error);
    bool BuildVehicleProjectorProgram(std::string *error);
    bool BuildVehicleFlareProgram(std::string *error);
    bool BuildVehicleParticleProgram(std::string *error);
    bool BuildFogProgram(std::string *error);
    bool BuildVDepGutterProgram(std::string *error);
    bool BuildDepthResetProgram(std::string *error);
    bool BuildPostProgram(std::string *error);
    bool BuildDebugOverlay(std::string *error);
    bool EnsureFrameTargets(int width, int height);
    bool EnsureVDepTarget(int width, int height);
    void DrawHud(
            const forevervalidator::experimental::PhysicsSandboxStateView &state,
            int width, int height);
public:
    // The track's custom music (ChallengeMusics\\X): the race interface
    // shows its information panel when the file is among the downloads.
    void SetTrackMusic(const assets::Provider &files, const std::string &customMusicPath);
private:
    void DrawHudQuad(float x, float y, float width, float height,
                     float u0, float v0, float u1, float v1,
                     const float *color, std::uint32_t texture,
                     float radius, int framebufferWidth, int framebufferHeight,
                     float topShear = 0.0f);
    void DrawHudText(const std::string &text, float x, float y, float height,
                     const float *color, int framebufferWidth,
                     int framebufferHeight,
                     const char *styleId = "TextRaceStaticSmall",
                     float horizontalScale = 1.0f,
                     const StaticSolidArchiveControlNode *styleOverride =
                             nullptr,
                     bool bold = false, float widthScale = 1.0f,
                     bool italic = false, bool shadowToggle = false,
                     float advanceScale = 1.0f,
                     std::optional<std::uint32_t> verticalAlignment =
                             std::nullopt);
    float MeasureHudText(const std::string &text,
                               float interfaceUnit,
                               const char *styleId =
                                       "TextRaceStaticSmall",
                               float horizontalScale = 1.0f,
                               const StaticSolidArchiveControlNode *
                                       styleOverride = nullptr,
                               bool bold = false,
                               float widthScale = 1.0f,
                               const std::string *precedingText =
                                       nullptr,
                               float advanceScale = 1.0f) const;
    float MeasureHudLedText(const std::string &text,
                            float interfaceUnit,
                            float horizontalScale = 1.0f) const;
    void DrawLedText(const std::string &text, float x, float y,
                     float interfaceUnit, std::uint32_t verticalAlignment,
                     const float *color, int framebufferWidth,
                     int framebufferHeight,
                     float horizontalScale = 1.0f);
    void DrawVehicle(
            const forevervalidator::experimental::PhysicsSandboxStateView &state,
            const float *viewProjection);
    enum class VehicleParticleRenderPass {
        All,
        BeforeDirectionalReceiver,
        AfterDirectionalReceiver,
        AfterDirectionalReceiverWithoutStandard,
        StandardOnly,
    };
    bool SimulateVehicleParticles(const forevervalidator::experimental::PhysicsSandboxStateView &state,
                                  const forevervalidator::experimental::PhysicsSandboxStateView *emitterState,
                                  const forevervalidator::experimental::PhysicsSandboxStateView &cachedEmitterState,
                                  bool deferDistanceReactivation, std::optional<std::uint64_t> geometryTimeMs);
    void DrawVehicleParticleBatches(const forevervalidator::experimental::PhysicsSandboxStateView &state,
                                    const float *viewProjectionData, const float *cameraRightData,
                                    const float *cameraUpData, const float *cameraPositionData, bool fixedFog,
                                    const float *fogColor, std::vector<std::vector<VehicleParticleVertex>> &batches,
                                    std::vector<VehicleParticleTextureAddress> &textureAddresses);
    void DrawVehicleParticles(
            const forevervalidator::experimental::PhysicsSandboxStateView &state,
            const float *viewProjection, const float *cameraRight,
            const float *cameraUp, const float *cameraPosition,
            const forevervalidator::experimental::PhysicsSandboxStateView
                    *emitterState = nullptr,
            VehicleParticleRenderPass renderPass =
                    VehicleParticleRenderPass::All,
            bool simulationAlreadyPrepared = false,
            bool fixedFog = false, const float *fogColor = nullptr,
            bool deferDistanceReactivation = false,
            std::optional<std::uint64_t> geometryTimeMs = std::nullopt);
    void ResetVehicleParticleSimulation();
    void UpdateVideoTextures();
    // The sampler object with the parameters ConfigureNativeWorldSampler
    // gives these arguments, shared by every material that samples alike:
    // binding a different sampler object costs the GPU even when its
    // parameters are the same.
    vk::SamplerDesc SharedWorldSampler(const NativeWorldSamplerState &state, bool anisotropySupported,
                                       float configuredAnisotropy, float hardwareAnisotropy);
    void ApplyInstalledTextureFiltering();
    void BuildStaticLightInteractions();
    void BuildInstanceFrustumBoxes();
    bool BuildWorldVertexPrelight(const assets::Provider &files,
                                  const assets::GameFile &moodDirectory,
                                  const std::vector<GameSkinImageRemap> &imageRemaps,
                                  std::uint32_t shaderQuality,
                                  std::string *error);
    void ApplyDefaultState();
    bool BuildAllPrograms(std::string *error);
    std::future<std::size_t> StartPipelinePrewarm();
    void FinishPipelinePrewarm(std::future<std::size_t> &early);
    bool CreatePresentationTarget(int width, int height, std::string *error);
    void DestroyGpuResources();

    RenderWindow window_;
    // The Vulkan device and the renderer's GPU interface. The device is the
    // host's in embedded mode, else the renderer's own.
    std::unique_ptr<vk::Device> ownedDevice_;
    std::unique_ptr<vk::Context> ownedContext_;
    std::unique_ptr<vk::Gpu> ownedGpu_;
    vk::Gpu *gpu_ = nullptr;
    std::unique_ptr<vk::Presenter> presenter_;
    // Whether Draw begins and ends its frame (own window or headless).
    bool OwnsFrames() const { return !external_; }
    bool CreateGpu(const vk::DeviceOptions &options, std::string *error);
    vk::DrawState &MainState() { return gpu_->Main(); }
    std::array<bool, 3u> cameraKeysDown_{};
    bool overlayKeyDown_ = false;
    bool vsyncKeyDown_ = false;
    bool vsync_ = true;
    DebugOverlay debugOverlay_;
    std::optional<std::uint32_t> pendingCameraSelection_;
    bool localVehicleVisible_ = true;
    bool headless_ = false;
    int headlessWidth_ = 0;
    int headlessHeight_ = 0;
    // Embedded state; the host's image is externalColor_.
    bool external_ = false;
    vk::Image *externalColor_ = nullptr;
    int externalWidth_ = 0;
    int externalHeight_ = 0;
    std::filesystem::path lightMapCachePath_;
    std::string gpuCacheDirectory_;
    bool parityDisplayTarget_ = false;
    std::uint32_t lightMapBakeThreadCount_ = 0u;
    float lightMapShadowExtentScale_ = 1.0f;
    bool lightMapBakeInBackground_ = false;
    std::optional<LightMapBakeRequest> pendingLightMapBake_;
    std::unique_ptr<LightMapBakeJob> lightMapBakeJob_;
    // Classic dynamic vertices kept from the scene while a bake reads it.
    std::vector<std::pair<std::uint32_t,
            std::vector<forevervalidator::experimental::PhysicsSandboxRenderVertex>>>
            deferredClassicDynamicVertices_;
    void PumpLightMapBake();
    std::uint32_t lightMapAtlasLimit_ = 0u;
    // The image frames are presented from (headless and windowed): color and
    // depth/stencil, with GL's row order.
    vk::TextureId presentationColorTexture_ = 0u;
    vk::TextureId presentationDepthTexture_ = 0u;
    // Where the frame lands: the presentation image, or the host's.
    vk::PassTarget PresentationTarget();
    // Ends a frame Draw began (windowed: shows it; headless: submits it).
    void FinishOwnFrame();
    std::unique_ptr<vk::Program> program_;
    // The race program's storage bindings: per-draw slots, prelight and
    // packed position streams, lights (-1 where it has none).
    std::array<int, 4> drawDataBindings_{-1, -1, -1, -1};
    std::unique_ptr<vk::Program> skyProgram_;
    vk::VertexInputState skyVertexInput_;
    std::uint32_t skyTexture_ = 0u;
    std::uint32_t skyCeilingTexture_ = 0u;
    std::uint32_t skyColorTexture_ = 0u;
    std::uint32_t sunFlareTexture_ = 0u;
    std::uint32_t moonFlareTexture_ = 0u;
    std::uint32_t defaultFlareTexture_ = 0u;
    std::uint32_t environmentTexture_ = 0u;
    // environmentTexture_'s levels from 3 on (see CopyCubeLevels).
    std::uint32_t environmentTextureFromLevel3_ = 0u;
    std::uint32_t softEnvironmentTexture_ = 0u;
    std::uint32_t materialEnvironmentTexture_ = 0u;
    std::uint32_t ambientCubeTexture_ = 0u;
    std::uint32_t vehicleSkinTexture_ = 0u;
    std::uint32_t ghostVehicleSkinTexture_ = 0u;
    std::unique_ptr<vk::Program> hudProgram_;
    vk::VertexInputState hudVertexInput_;
    std::vector<std::uint32_t> unitedFontTextures_;
    std::uint32_t ledFontTexture_ = 0u;
    std::uint32_t hudBottomTexture_ = 0u;
    std::uint32_t hudRaceTimerTexture_ = 0u;
    std::uint32_t hudCountdownTexture_ = 0u;
    std::uint32_t hudChallengeTexture_ = 0u;
    // FrameMusicInfo's background (Bgs1) and icon (Icons64x64_1) atlases,
    // and whether the track's custom music is among the downloads.
    std::uint32_t hudBgs1Texture_ = 0u;
    std::uint32_t hudIconsTexture_ = 0u;
    bool hudMusicInfo_ = false;
    std::uint32_t hudPlayerCardTexture_ = 0u;
    std::uint32_t hudPlayerCardSecondaryTexture_ = 0u;
    std::uint32_t silverMedalTexture_ = 0u;
    std::uint32_t goldMedalTexture_ = 0u;
    std::uint32_t authorMedalTexture_ = 0u;
    std::uint32_t avatarTexture_ = 0u;
    std::unique_ptr<vk::Program> hemiProgram_;
    vk::VertexInputState hemiVertexInput_;
    std::uint32_t hemiSpecTexture_ = 0u;
    std::int32_t hemiSpecTargetSize_ = 32;
    std::uint32_t hemiNormalTexture_ = 0u;
    std::unique_ptr<vk::Program> shadowProgram_;
    std::unique_ptr<vk::Program> shadowOpaqueProgram_;
    // The programs expanding prepared sprites' quads from their points
    // (see ShadowVertexShader), alpha-tested and opaque.
    std::unique_ptr<vk::Program> shadowSpriteProgram_;
    std::unique_ptr<vk::Program> shadowOpaqueSpriteProgram_;
    // The shadow programs' storage bindings: per-draw slots, packed
    // positions.
    std::array<int, 2> shadowBlockBindings_{-1, -1};
    std::uint32_t baseWorldShadowMapSize_ = 4096u;
    std::array<std::uint32_t, ShadowCascadeCount> shadowDepthTextures_{};
    // A map that holds its clear and nothing drew to since (an inactive
    // cascade's: see Draw).
    std::array<bool, ShadowCascadeCount> shadowCascadeCleared_{};
    // The base cascade's static casters, kept while their inputs (the key)
    // stay the same; see Draw.
    std::uint32_t shadowStaticTexture_ = 0u;
    std::int32_t shadowStaticSize_ = 0;
    std::vector<std::uint32_t> shadowStaticKey_;
    // Instances whose static tests let them cast a directional shadow, in
    // scene order; built at the first Draw of a scene.
    // What drawInstance used to derive from material strings and mesh data
    // on every draw: pure functions of the scene, built at its first Draw.
    struct MaterialDrawFacts {
        bool raceColorDrawable = false;
        bool lowQualityWorldSprite = false;
        bool grass = false;
        bool daySpecular = false;
        std::array<bool, 4> daySpecularSamplerSkips{};
        bool turboRoulette = false;
        bool defaultEnvironmentCube = false;
        bool ambientOcclusion = false;
        bool authoredLighting = false;
        bool startLogo = false;
        bool roadGrid = false;
        bool roadMain = false;
        bool warpGlass = false;
        // The color bitmap the primary LOD bias reads, or -1.
        std::int32_t primaryColorBitmap = -1;
        bool skipFakeSpec = false;
    };
    std::vector<MaterialDrawFacts> materialDrawFacts_;
    std::vector<std::uint8_t> instanceStartRoadBorder_;
    // Sprite meshes whose points all have a zero normal Y.
    std::vector<std::uint8_t> meshSpriteNormalsFlat_;
    // Static instances' world boxes from their mesh bounds: center XYZ, half
    // extents XYZ. A negative first half extent marks an instance whose
    // drawn geometry the box does not bound (moving or animated).
    std::vector<std::array<float, 6>> instanceWorldBoxes_;
    // Vehicle shadow receivers' world boxes (the receiver loop's static
    // part); receiverWorldBoxReady_ marks the ones built so far.
    std::vector<NativeShadowBox> receiverWorldBoxes_;
    std::vector<std::uint8_t> receiverWorldBoxReady_;
    std::vector<std::uint8_t> receiverEligible_;
    std::vector<std::vector<std::pair<std::uint32_t, glm::mat4>>> receiverHits_;
    // An opaque list's instances that some per-frame test takes, by world
    // cell (BuildOpaqueCells): each cell's box holds its members' boxes;
    // members are positions in the list, ascending; unbounded ones (no
    // box) are tested every frame.
    struct OpaqueCells {
        struct Cell {
            NativeShadowBox box;
            std::uint32_t first = 0u;
            std::uint32_t count = 0u;
        };
        std::vector<Cell> cells;
        std::vector<std::uint32_t> members;
        std::vector<std::uint32_t> unbounded;
        // The classification (classifiedGeneration_) whose opaque list
        // they were made for.
        std::uint64_t generation = 0u;
        const void *scene = nullptr;
    };
    // The vehicle shadows' receivers and the contact shadow projector's.
    OpaqueCells receiverCells_;
    OpaqueCells projectorCells_;
    // The light-from-map candidates' (lightFromMapCandidates_, for the key
    // they were made for).
    OpaqueCells lightFromMapCells_;
    std::array<std::uintptr_t, 5> lightFromMapCellsKey_{};
    std::vector<const forevervalidator::experimental::PhysicsSandboxRenderInstance *> lightFromMapCandidateList_;
    std::vector<std::uint32_t> lightFromMapTested_;
    // Each range of receiver candidates' hits: list (chunk and shadow),
    // receiver and model.
    struct ReceiverRangeHit {
        std::uint32_t list;
        std::uint32_t receiver;
        glm::mat4 model;
    };
    std::vector<std::vector<ReceiverRangeHit>> receiverRangeHits_;
    std::vector<std::uint32_t> opaqueCandidates_;
    // Whether an instance may receive the contact shadow projector, by scene.
    std::vector<std::uint8_t> projectorEligible_;
    const void *projectorEligibleScene_ = nullptr;
    const void *receiverWorldBoxesScene_ = nullptr;
    const void *drawFactsScene_ = nullptr;
    // Per-instance values derived from a static pose, kept while their
    // inputs hold the same bits (see InstanceDerivedValues).
    struct InstanceDerivedValues;
    std::unique_ptr<InstanceDerivedValues> instanceDerived_;
    // Threads recording world draws into the pass's segments.
    std::unique_ptr<RenderWorkers> drawWorkers_;
    // The side thread's own workers, for the computing parts of the passes
    // it records (shadow caster selection and preparation): no recording.
    std::unique_ptr<RenderWorkers> sideWorkers_;
    // The world draws whose depth the scene pass may lay down first (see
    // the occluder pre-pass): those whose fragment stage can do nothing but
    // write colour, uNoDiscard (tests/world_occluder_rule_tests.cpp).
    vk::DrawState::DepthOnlyRule occluderRule_;
    // The deferred image-space pre-pass (DeferedShadow_RenderImageSpace):
    // the opaque world draws again into the linear-depth and face-normal
    // targets, world.frag's uDeferredPrepass forced to 1.
    bool deferredImageSpace_ = false;
    vk::DrawState::DepthOnlyRule deferredDepthRule_;
    vk::Constant deferredPrepassSlot_;
    vk::TextureId deferredDepthTexture_ = 0u;      // R32F linear depth
    vk::TextureId deferredNormalTexture_ = 0u;     // A2B10G10R10 face normals
    vk::TextureId deferredDepthStencil_ = 0u;
    vk::TextureId deferredShadowTextures_[2]{0u, 0u};  // shadow RGB + AO alpha, blur scratch
    vk::TextureId deferredRandomTexture_ = 0u;      // MapRandNormal
    // Top-row copies of the pre-pass targets (the native chain's storage).
    vk::TextureId deferredDepthTopTexture_ = 0u;
    vk::TextureId deferredNormalTopTexture_ = 0u;
    std::unique_ptr<vk::Program> deferredFlipProgram_;
    vk::Constant deferredFlipSourceSlot_;
    std::unique_ptr<class NativeDeferredEffectsRenderer> deferredEffects_;
    std::uint32_t deferredQuadBuffer_ = 0u;
    vk::VertexInputState deferredQuadInput_;
    // uNoDiscard of every race-program draw, from its constants: whether
    // none of world.frag's discards can fire (DrawState::Derive).
    vk::DrawState::DerivedFlag noDiscardFlag_;
    // World draw packets by window, each by scene instance (see Draw's
    // drawInstancesAfter), for the scene they were captured in; the
    // window serial each instance was last drawn in.
    std::unordered_map<std::uint64_t, std::vector<WorldPacket>> worldPackets_;
    const void *worldPacketsScene_ = nullptr;
    std::vector<std::uint32_t> worldPacketStamps_;
    std::uint32_t worldPacketSerial_ = 0u;
    // The instances light-from-map rendering may draw (see
    // renderLightFromMap), for a scene and its lighting.
    std::vector<std::uint32_t> lightFromMapCandidates_;
    // Per candidate, whether this capture's column misses it.
    std::vector<std::uint32_t> lightFromMapInColumn_;
    std::array<std::uintptr_t, 5> lightFromMapCandidatesKey_{};
    // Per scene: its vehicle instances and low-quality world sprites (see
    // Draw), and per material whether water captures can draw it.
    std::vector<std::uint32_t> vehicleInstances_;
    // The scene's lights the vehicle hemisphere may take (by index, in
    // order), for the scene and mood they were made for.
    std::vector<std::uint32_t> hemiLights_;
    const void *hemiLightsScene_ = nullptr;
    std::size_t hemiLightsCount_ = 0u;
    bool hemiLightsNight_ = false;
    // The vehicle hemisphere's diffuse and alpha exponents, by scene.
    std::array<float, 2> hemiParameters_{1.0f, 50.0f};
    const void *hemiParametersScene_ = nullptr;
    std::size_t hemiParametersMaterials_ = 0u;
    std::vector<std::uint32_t> lowQualitySpriteInstances_;
    std::vector<std::uint8_t> captureDrawableMaterials_;
    // Per scene: the water captures' instance tests, packed (built at the
    // first capture; see native_water_capture_cull.h), with the bindings
    // they read and each material's shader-visible id.
    std::vector<NativeWaterCaptureCullEntry> captureCullEntries_;
    // The vehicle parts among them with mesh bounds: instance and local box
    // (center, half extents), placed by the frame's model before captures.
    std::vector<std::pair<std::uint32_t, std::array<float, 6>>> captureVehicleParts_;
    std::vector<NativeWaterCaptureMipBinding> captureCullMips_;
    // Per scene: the instances' packed draw and shadow test facts.
    InstanceTable instanceTable_;
    std::vector<std::uint32_t> captureCullShaderVisibleIds_;
    // Per scene: its high-MIP branches by first instance (their instance
    // ranges nest).
    std::vector<std::uint32_t> highMipBranchOrder_;
    // Per scene: each high-MIP branch's box in the world (center, then half
    // extents), made in double precision through its parent and locals.
    std::vector<std::array<double, 6>> highMipBranchWorldBoxes_;
    // Per high-MIP branch: its parent's world pose then its locals' (as
    // NativeVisualWorldPose gives them, in branchPoses_ from first) and its
    // box (center, half extents), for the per-frame tests.
    struct BranchPoses {
        std::uint32_t first = 0u, count = 0u;
        std::array<float, 6> box{};
    };
    std::vector<BranchPoses> branchPoseRanges_;
    std::vector<std::array<float, 12>> branchPoses_;
    // Per scene, when the valid branches' instance ranges nest (else
    // branchesNest_ false): each branch's innermost enclosing branch and
    // each instance's innermost branch (~0u: none). An instance is in a
    // rejected branch when one of its chain is rejected.
    bool branchesNest_ = false;
    std::vector<std::uint32_t> branchParent_;
    std::vector<std::uint32_t> instanceBranch_;
    // Per scene: its clouds, and each instance's index among them (else
    // NoCloudSlot); per frame, their local poses.
    static constexpr std::uint32_t NoCloudSlot = 0xffffffffu;
    std::vector<std::uint32_t> cloudInstances_;
    std::vector<std::uint32_t> cloudSlots_;
    std::vector<std::array<float, 12>> cloudPoses_;
    const void *sceneListsScene_ = nullptr;
    std::size_t sceneListsCount_ = 0u;
    // Per instance of a scene, its native world state but for the depth
    // bias test (see nativeWorldBinding in Draw).
    void UpdateLightFromMapParameters(bool printParameters);
    // The off-scene passes (passes/off_scene.cpp).
    // Instance windows, recorded by the draw workers through world packets
    // (draw/instance_recorder.cpp).
    void DrawInstancesAfter(const FrameContext &frame,
                            const std::vector<const forevervalidator::experimental::PhysicsSandboxRenderInstance *> &instances,
                            FunctionRef<void(vk::DrawState &,
                                             const forevervalidator::experimental::PhysicsSandboxRenderInstance &)> beforeEach,
                            std::size_t minimumChunkDraws = 0u);
    void DrawInstances(const FrameContext &frame,
                       const std::vector<const forevervalidator::experimental::PhysicsSandboxRenderInstance *> &instances);
    void DrawVisibleAfter(const FrameContext &frame, const std::vector<const forevervalidator::experimental::PhysicsSandboxRenderInstance *> &master,
                          FunctionRef<bool(const forevervalidator::experimental::PhysicsSandboxRenderInstance &)> visible,
                          FunctionRef<void(vk::DrawState &, const forevervalidator::experimental::PhysicsSandboxRenderInstance &)> beforeEach);
    bool EvaluateInstanceDynamics(const FrameContext &frame, const WorldPacket &packet, WorldDynamicValues &out);
    template <typename Target>
    void ApplyInstanceDynamics(Target &ds, const WorldDynamicValues &values) const;
    bool DrawNeedsFrameThread(const FrameContext &frame,
                              const forevervalidator::experimental::PhysicsSandboxRenderInstance &instance) const;
    std::uint32_t NextWindowOrdinal(std::uint64_t key);
    std::vector<WorldPacket> *WindowPackets(const FrameContext &frame,
                                            const vk::DrawState &main, const void *identity = nullptr);
    void BindStreams(vk::DrawState &state, bool bind);
    void CountResidentPacketChange(const WorldPacket &packet);
    void CapturePacket(const FrameContext &frame, WorldPacket &packet,
                       const forevervalidator::experimental::PhysicsSandboxRenderInstance &instance, vk::DrawState &ds);
    // What a frame prepares before drawing (frame/frame_setup.cpp): the
    // resident window's use, the scene's per-frame lists, the draw facts.
    void ChooseResidentDrawing();
    void UpdateSceneLists();
    void UpdateDrawFacts();
    // The main view's culling of world geometry (frame/main_view_culling.cpp).
    void PrepareMainViewCulling(MainViewCulling &culling, const FrameContext &frame, const FrameScheduler &scheduler,
                                bool lazyBranches);
    bool MainBranchRejected(const MainViewCulling &culling, const FrameContext &frame, std::size_t branchIndex) const;
    bool MainInRejectedBranch(MainViewCulling &culling, const FrameContext &frame, std::size_t scene) const;
    // Whether an instance's conservative world box lies wholly outside one of
    // `planes` (deformed fences' only when `cullDeformedFence`).
    bool OutsideFrustumPlanes(const FrameContext &frame,
                              const forevervalidator::experimental::PhysicsSandboxRenderInstance *instance,
                              bool cullDeformedFence, PlaneRange planes) const;
    bool OutsideSceneFrustum(const FrameContext &frame, const forevervalidator::experimental::PhysicsSandboxRenderInstance *instance, bool disabled,
                             bool cullDeformedFence) const;
    bool MainWorldGeometryTest(MainViewCulling &culling, const FrameContext &frame,
                               const forevervalidator::experimental::PhysicsSandboxRenderInstance &instance) const;
    bool MainWorldGeometryRejected(MainViewCulling &culling, const FrameContext &frame,
                                   const forevervalidator::experimental::PhysicsSandboxRenderInstance &instance) const;
    // The main pass (passes/main_pass.cpp).
    void DrawBackground(vk::DrawState &ds, const FrameContext &frame);
    // The deferred occlusion pre-passes and mask (passes/deferred_occlusion.cpp).
    void DrawDeferredOcclusion(vk::DrawState &ds, const FrameContext &frame,
                               MainViewCulling &culling, const ShadowCascades &shadows,
                               FunctionRef<bool(const forevervalidator::experimental::PhysicsSandboxRenderInstance &)> mainOpaqueVisible,
                               FunctionRef<void()> drawMainWindow);
    // FOREVERVIEWER_SHADOW_CAPTURE (shadows/shadow_dump.cpp).
    void DumpShadowMaps(const char *path);
    // The world program's frame values (draw/world_frame_uniforms.cpp).
    void SetWorldFrameUniforms(vk::DrawState &ds, const forevervalidator::experimental::PhysicsSandboxStateView &state,
                               int width, int height, const FrameTimes &frameTimes, const FrameCamera &frameCamera,
                               const VehicleFrame &vehicleFrame, const LightFromMapCamera &lightFromMapCamera,
                               bool vehicleReadsLightFromMap);
    SceneFrameValues SetSceneFrameUniforms(vk::DrawState &ds, const FrameCamera &frameCamera,
                                           const FrameTimes &frameTimes, const ShadowCascades &shadowCascades,
                                           const glm::mat3 &worldToHemi);
    // The vehicle's hemisphere specular (vehicle/vehicle_hemisphere.cpp).
    glm::mat3 RenderVehicleHemisphere(vk::DrawState &ds,
                                      const forevervalidator::experimental::PhysicsSandboxStateView &state,
                                      const forevervalidator::camera::RaceCameraOutput *vehicleCamera,
                                      const RenderDiagnostics &diagnostics, const FrameCamera &frameCamera,
                                      const VehicleCameraView &vehicleCameraView, const VehicleFrame &vehicleFrame,
                                      glm::vec3 sunDirection, int width, int height);
    // The vehicle headlight projector's pass (lighting/headlights.cpp).
    std::optional<HeadlightPass> FindHeadlightPass(const VehicleFrame &vehicle, std::uint32_t activeVehicleLod) const;
    void DrawHeadlightPass(vk::DrawState &ds, const FrameContext &frame, const HeadlightPass &pass,
                           const std::vector<const forevervalidator::experimental::PhysicsSandboxRenderInstance *> &list);
    // The ghost car's pose (vehicle/ghost_pose.cpp).
    void SampleGhostPose(double raceTimeMs, glm::vec3 &samplePosition, glm::quat &sampleRotation) const;
    // The scene's light grid (lighting/light_grid.cpp).
    void UpdateLightGrid();
    // The sun or moon body (lighting/directional_body.cpp).
    void DrawDirectionalBody(vk::DrawState &ds, const FrameContext &frame);
    // The frame's water captures and their targets (water/water_captures.cpp).
    void PrepareWaterTargets(int width, int height);
    bool CollectWaterCaptures(const FrameCamera &camera, const std::array<float, 4> &waterPlane,
                              std::deque<WaterCapture> &waterCaptures,
                              std::vector<std::array<WaterCapture *, 2>> &materialWaterCaptures);
    // Water capture publishing (water/water_captures.cpp).
    void FlushWaterMips();
    void PublishWaterCapture(WaterCapture &capture, bool topOrigin);
    void ResetUncoveredDepth(vk::DrawState &ds);
    // The main pass's queue preparation (draw/main_queue.cpp).
    void SortTransparent(const FrameContext &frame, const MainQueueLists &lists) const;
    void SortClouds(const FrameContext &frame, const MainQueueLists &lists) const;
    float CloudDistanceSquared(const FrameContext &frame, const forevervalidator::experimental::PhysicsSandboxRenderInstance *instance) const;
    bool CloudOutsideFrustum(const FrameContext &frame, const forevervalidator::experimental::PhysicsSandboxRenderInstance *instance) const;
    void CullClouds(const FrameContext &frame, const MainQueueLists &lists, const CloudCull &cloudCull) const;
    bool MainRealKey(const forevervalidator::experimental::PhysicsSandboxRenderInstance &instance) const;
    bool MainWorldPlaneRejected(MainViewCulling &culling, const FrameContext &frame, const forevervalidator::experimental::PhysicsSandboxRenderInstance &instance) const;
    void FindRealEligible(const FrameContext &frame, const MainQueueLists &lists, MainViewCulling &culling) const;
    bool AppendMainRealCorpus(const FrameContext &frame, const std::vector<const forevervalidator::experimental::PhysicsSandboxRenderInstance *> &instances, bool vehicle,
                              std::vector<NativeDeferredRealProvider> *providers) const;
    void CheckRealSupport(const FrameContext &frame, const MainQueueLists &lists);
    void BuildRealProviders(const FrameContext &frame, const MainQueueLists &lists) const;
    void BuildRealQueue(const FrameContext &frame, const MainQueueLists &lists) const;
    // Scene upload's stages (scene/scene_upload.cpp).
    bool LoadSceneConfigMoodAndSky(SceneUpload &upload);
    bool ApplySceneSystemConfig(SceneUpload &upload);
    void ConfigureScenePostEffectsAndLightMap(SceneUpload &upload);
    bool LoadMoodWeatherAndClouds(SceneUpload &upload);
    bool LoadSkyColors(SceneUpload &upload);
    void DumpHudControls();
    bool LoadLightMapMood(SceneUpload &upload);
    bool LoadDepthOfField(SceneUpload &upload);
    bool LoadColorsAndSceneFx(SceneUpload &upload);
    bool LoadDirectionalFlares(SceneUpload &upload);
    bool LoadDefaultFlareAndVehicleProjector(SceneUpload &upload);
    void LoadHeadlightProjector(SceneUpload &upload);
    void LoadVehicleFxFlare(SceneUpload &upload);
    bool LoadMoodEnvironmentCube(SceneUpload &upload);

    bool LoadSceneEnvironmentAndHud(SceneUpload &upload);
    bool UploadSceneMeshes(SceneUpload &upload);
    void PrepareSceneTextures();
    bool UploadSceneMaterials(SceneUpload &upload);
    bool UploadSceneLightMap(SceneUpload &upload);
    // The materials' upload steps (scene/material_upload.cpp).
    bool UploadMaterial(MaterialUpload &materials, std::size_t materialIndex);
    bool PrepareVehicleParticleMaterial(MaterialUpload &materials, std::size_t materialIndex, const forevervalidator::experimental::PhysicsSandboxRenderMaterial &material);
    void ReportMaterial(std::size_t materialIndex, const forevervalidator::experimental::PhysicsSandboxRenderMaterial &material);
#ifdef FOREVERVIEWER_AUTHORED_SHADERS
    void LoadAuthoredCommon(MaterialUpload &materials);
#endif
#ifdef FOREVERVIEWER_AUTHORED_SHADERS
    NativeWorldResources::Material RetainedMaterial(MaterialUpload &materials, const forevervalidator::experimental::PhysicsSandboxRenderMaterial &material, bool explain = false);
#endif
#ifdef FOREVERVIEWER_AUTHORED_SHADERS
    std::shared_ptr<AuthoredWorldPass> RetainedBasePass(MaterialUpload &materials, const forevervalidator::experimental::PhysicsSandboxRenderMaterial &material);
#endif
    void UploadSceneTexture(std::uint32_t index);
    int UploadEmbeddedTexture(MaterialUpload &materials, std::uint32_t sourceIndex, bool srgb, std::uint32_t mipSkip, bool mipmapped);
    bool ExtractMaterialTexture(MaterialUpload &materials, const std::string &logicalPath, std::vector<unsigned char> *bytes);
    int UploadBitmapResource(MaterialUpload &materials, const forevervalidator::experimental::PhysicsSandboxMaterialBitmap &bitmap, bool srgb, std::uint32_t mipSkip, bool nativeDxtRows = false);
    int UploadMaterialBitmap(MaterialUpload &materials, const forevervalidator::experimental::PhysicsSandboxMaterialBitmap &bitmap, bool srgb, std::uint32_t mipSkip, bool nativeDxtRows = false);
    int UploadCubeBitmap(MaterialUpload &materials, const forevervalidator::experimental::PhysicsSandboxMaterialBitmap &bitmap);
    int UploadGeneratedNormalizationCube(MaterialUpload &materials, const forevervalidator::experimental::PhysicsSandboxMaterialBitmap &bitmap);
    int UploadGeneratedCubeInvHemi(MaterialUpload &materials, const forevervalidator::experimental::PhysicsSandboxMaterialBitmap &bitmap);
    int UploadGeneratedSpecularCube(MaterialUpload &materials, const forevervalidator::experimental::PhysicsSandboxMaterialBitmap &bitmap);
    int UploadGeneratedSpecularLut(MaterialUpload &materials, const forevervalidator::experimental::PhysicsSandboxMaterialBitmap &bitmap);
    void UploadVehicleBox();
    // The scene's diagnostics (scene/scene_diagnostics.cpp).
    void ReportInstanceSource();
    void ReportVehicleParticleModels();
    void ReportSky();
    void ReportShaderCoverage();
    void ReportVertexSearch();
    void ReportInstanceUpload();
    void ReportStartVisual();
    void ReportMaterialUse();
    void ReportMipSelectors();
    void ReportVehicleBounds();
    // The frame's draw lists (draw/instance_classification.cpp).
    void ClassifyFrameInstances(const FrameContext &frame);
    std::uint32_t EffectiveShaderApplyFor(std::uint32_t materialIndex) const;
    // The clouds' culling and light occlusion (clouds/cloud_light_occlusion.cpp).
    CloudCull BuildCloudCull(const FrameScheduler &scheduler, const InstancePoses &instancePoses) const;
    bool CaptureCloudLightOcclusion(vk::DrawState &ds, const FrameContext &frame, const FrameScheduler &scheduler,
                                    const CloudCull &cloudCull);
    void RecordOffScene(vk::DrawState &ds, DrawProfile *profile, const OffSceneFrame &frame);
    void StartOffScene(OffSceneRun &run, vk::DrawState &ds, DrawProfile *profile, const OffSceneFrame &frame,
                       OffSceneMode mode);
    void RecordOffSceneInSlot(OffSceneRun &run, DrawProfile *regionProfile);
    void FinishOffScene(OffSceneRun &run, DrawProfile *profile, const char *stage);
    void RenderLightFromMap(vk::DrawState &ds, DrawProfile *profile, const OffSceneFrame &frame,
                            const glm::mat4 &sampleVehicleWorldToLocal, bool captureRequested);
    void RecordParticlePresentations(vk::DrawState &ds, DrawProfile *profile, const OffSceneFrame &frame);
    void RecordShadowCascades(vk::DrawState &ds, DrawProfile *profile, const OffSceneFrame &frame);
    bool ShadowSharesPssmView(ShadowCascadePass &pass, std::size_t cascade);
    bool ClearlyOutsideShadowVolume(ShadowCascadePass &pass, const std::array<double, 6> &world, std::size_t cascade);
    void PrepareShadowCaster(ShadowCascadePass &pass, const ShadowCasterRecord &caster, std::size_t cascade, std::int32_t shadowSize, bool nativePackedShadowPass, PreparedShadowCaster &prepared);
    ShadowCasterMaterial ResolveShadowCasterMaterial(const ShadowCasterRecord &caster);
    void ApplyShadowCasterState(vk::DrawState &ds, ShadowDrawState &shadowGl, const ShadowCasterRecord &caster, const ShadowCasterMaterial &casterMaterial);
    void PrepareShadowCasters(ShadowCascadePass &pass, ShadowCasterSet &set, std::size_t cascade, std::int32_t shadowSize, bool nativePackedShadowPass, const glm::mat4 &casterLightViewProjection);
    void RecordShadowCasters(ShadowCascadePass &pass, const ShadowCasterSet &set);
    void CollectShadowSources(ShadowCascadePass &pass, std::size_t cascade);
    void SelectCascadeCasters(ShadowCascadePass &pass, std::size_t cascade);
    // The SceneFx chain and the final composite (post/).
    SceneFxOutput DrawSceneFx(vk::DrawState &ds, const FrameContext &frame, const RenderCameraOutput &camera,
                              vk::TextureId foggedSceneTexture);
    void DrawFinalComposite(vk::DrawState &ds, const FrameContext &frame, const SceneFxOutput &sceneFx);
    void DumpFrameStage(const char *stage, vk::TextureId texture, std::uint64_t timeMs);
    void MarkRejectedBranches(const std::vector<std::uint8_t> &branchRejected,
                              std::vector<std::uint8_t> &instanceRejected) const;
    void UseMeshInput(vk::DrawState &state, const Mesh &mesh, std::uint64_t spriteFrame) const;
    void DrawMeshElements(const Mesh &mesh, std::uint32_t materialIndex, const vk::Constant &weightLocation,
                          float subVisualTimeSeconds, bool allowAnimation = true,
                          std::optional<float> *knownWeight = nullptr);
    void DrawWithModel(ModelDraws &queue, const forevervalidator::experimental::PhysicsSandboxRenderInstance &instance,
                       const glm::mat4 &model, std::uint64_t spriteFrame, float subVisualTimeSeconds);
    // The frame's shadow cascades (shadows/shadow_cascades.cpp).
    ShadowCascades PlanShadowCascades(const FrameCamera &camera, const InstancePoses &poses,
                                      const InstanceVisibility &visibility, std::uint32_t activeVehicleLod,
                                      const forevervalidator::experimental::PhysicsSandboxCarState &car,
                                      const GhostCarPose &ghost);
    void DrawInstance(const forevervalidator::experimental::PhysicsSandboxRenderInstance &instance,
                      vk::DrawState &ds, const FrameContext &frame);
    bool PackedWorldSpriteSupported(const forevervalidator::experimental::PhysicsSandboxRenderInstance &instance) const;
    bool CaptureOmits(const forevervalidator::experimental::PhysicsSandboxRenderInstance &instance,
                      const WaterPassState &water, bool *maskReplacement) const;
    std::pair<std::int32_t, float> MeshDrawFrame(const Mesh &mesh, std::uint32_t materialIndex,
                                                 bool allowAnimation, float subVisualTimeSeconds) const;
    // This frame's mip levels for the camera (frame/mip_selection.cpp).
    void SelectMipLevels(const FrameCamera &frameCamera, const FrameScheduler &scheduler, MipSelection &mips);
    // Per scene instance, its native world state (NativeWorldBindingOf).
    const NativeWorldRenderState *NativeWorldBindingOf(
            const forevervalidator::experimental::PhysicsSandboxRenderInstance &instance) const;
    void UpdateNativeWorldBindings();
    const NativeWorldRenderState *NativeWorldBinding(
            const forevervalidator::experimental::PhysicsSandboxRenderInstance &instance) const;
    // The D3D9 depth bias unit on the world's D24 attachment, on this device.
    float WorldDepthBiasUnitsScale() const;
    // Sets a native world state's blending, depth and bias.
    void BindNativeWorldState(const NativeWorldRenderState &state, vk::DrawState &ds) const;
    std::vector<const NativeWorldRenderState *> nativeWorldBindings_;
    const void *nativeWorldBindingsScene_ = nullptr;
    const void *nativeWorldBindingsStates_ = nullptr;
    // A scene's lights in a grid of X and Z cells (see Draw).
    std::vector<std::uint32_t> lightGridStarts_;
    std::vector<std::uint32_t> lightGridIndices_;
    glm::vec2 lightGridOrigin_{0.0f}, lightGridCellSize_{1.0f};
    glm::ivec2 lightGridDimensions_{0};
    const void *lightGridScene_ = nullptr;
    std::size_t lightGridCount_ = 0u;
    glm::ivec2 lightGridCell(const glm::vec2 &point) const {
        const glm::vec2 cell = glm::floor((point - lightGridOrigin_) / lightGridCellSize_);
        return glm::clamp(glm::ivec2(glm::clamp(cell, glm::vec2(-1.0f), glm::vec2(1.0e6f))), glm::ivec2(0),
                          lightGridDimensions_ - 1);
    }
    // The gridded lights whose cells meet the box from `minimum` to
    // `maximum` (widened slightly against rounding), sorted and unique;
    // false for a box over many cells, which a scan of every light serves
    // better.
    bool lightGridQuery(const glm::vec3 &minimum, const glm::vec3 &maximum, std::vector<std::uint32_t> &out) const {
        out.clear();
        const glm::vec2 low(minimum.x, minimum.z), high(maximum.x, maximum.z);
        const glm::vec2 margin = 1.0e-3f * (glm::abs(low) + glm::abs(high)) + 1.0e-3f;
        const glm::ivec2 first = lightGridCell(low - margin), last = lightGridCell(high + margin);
        if ((last.x - first.x + 1) * (last.y - first.y + 1) > 16) return false;
        for (int z = first.y; z <= last.y; ++z) {
            for (int x = first.x; x <= last.x; ++x) {
                const std::size_t cell = static_cast<std::size_t>(z) * lightGridDimensions_.x + x;
                out.insert(out.end(), lightGridIndices_.begin() + lightGridStarts_[cell],
                           lightGridIndices_.begin() + lightGridStarts_[cell + 1u]);
            }
        }
        std::sort(out.begin(), out.end());
        out.erase(std::unique(out.begin(), out.end()), out.end());
        return true;
    }
    // The start line's logo (1) and road border (2) instances, by scene.
    std::vector<std::uint8_t> startLineParts_;
    const void *startLineScene_ = nullptr;
    // Each instance's placed-block chain, and per chain the next position
    // while ordering a frame's opaque draws.
    std::vector<std::uint32_t> instanceChains_;
    std::vector<std::uint32_t> chainPositions_;
    // The last opaque list ordered, and its order.
    std::vector<const forevervalidator::experimental::PhysicsSandboxRenderInstance *>
            opaqueOrderInput_;
    std::vector<const forevervalidator::experimental::PhysicsSandboxRenderInstance *>
            opaqueOrderOutput_;
    // The scene's instances by the list they join in every frame (see
    // Draw), the key they were made for, and the instances classified in
    // each frame.
    struct ClassifiedLists {
        using List = std::vector<const forevervalidator::experimental::PhysicsSandboxRenderInstance *>;
        List backgroundOpaque, backgroundTransparent, backgroundAdditive, backgroundAlphaAdditive;
        List clouds, water, transparent, alphaAdditive, additive, worldOpaque;
    };
    ClassifiedLists classifiedLists_;
    // Counts classifications of the scene's lists (classifiedLists_).
    std::uint64_t classifiedGeneration_ = 0u;
    // Counts UploadScene's scenes: caches made from a scene's instances and
    // materials are keyed on it.
    std::uint64_t sceneGeneration_ = 0u;
    // The scene's LightFromMap atlas grid and object height range, and the
    // scene they were found for.
    std::uint32_t lightFromMapAtlasGrid_ = 2u;
    std::array<float, 2u> lightFromMapObjectYRange_{0.05f, 5.0f};
    std::uint64_t lightFromMapParametersScene_ = 0u;
    // A frame's instance lists (see Draw), kept to keep their storage.
    struct DrawFrameLists {
        using List = ClassifiedLists::List;
        List backgroundOpaque, backgroundTransparent, backgroundAdditive, backgroundAlphaAdditive;
        List worldOpaque, worldOutputAlpha, worldDistance, water, transparent, clouds, additive, alphaAdditive;
        List vehicleOpaque, vehicleDistance, vehicleAdditive, vehicleAlphaAdditive;
        List visibleInstances, windowInstances;
        // Per instance of a list tested in slices: kept or not.
        std::vector<std::uint8_t> visibleKept;
        // The world's special-shader (412) queue.
        std::vector<NativeSpecialShaderQueueEntry> worldSpecial412;
        // Empties the lists, their storage kept from frame to frame.
        void Clear() {
            worldOutputAlpha.reserve(128u);
            worldDistance.reserve(128u);
            transparent.reserve(128u);
            clouds.reserve(64u);
            vehicleOpaque.reserve(32u);
            vehicleDistance.reserve(32u);
            vehicleAdditive.reserve(16u);
            vehicleAlphaAdditive.reserve(16u);
            worldSpecial412.clear();
            for (List *list : {&backgroundOpaque, &backgroundTransparent, &backgroundAdditive,
                               &backgroundAlphaAdditive, &worldOpaque, &worldOutputAlpha, &worldDistance, &water,
                               &transparent, &clouds, &additive, &alphaAdditive, &vehicleOpaque, &vehicleDistance,
                               &vehicleAdditive, &vehicleAlphaAdditive, &visibleInstances, &windowInstances}) {
                list->clear();
            }
        }
    };
    DrawFrameLists drawFrameLists_;
    // The water capture textures whose mips are still to be made (FlushWaterMips).
    std::vector<vk::TextureId> pendingWaterMips_;
    // The draw packets' per-window scratch (see Draw).
    std::vector<std::uint8_t> packetDraws_;
    std::vector<std::pair<std::uint64_t, std::uint32_t>> packetWindowOrdinals_;
    std::uint64_t classifiedKey_ = 0u;
    std::vector<std::uint32_t> frameClassifiedInstances_;
    // The world instances of the opaque, additive and alpha additive lists
    // that take the real-key queue without a native binding, and their key.
    ClassifiedLists::List realKeyUnbound_;
    std::uint64_t realKeyUnboundKey_ = 0u;
    // Per instance, whether it is eligible for and selected into the frame's
    // real-key queue (kept to save the allocations).
    std::vector<std::uint8_t> mainRealEligible_, mainRealSelected_;
    // Per cloud of the frame's light occlusion capture, its sprite sort keys.
    std::vector<std::vector<float>> cloudLightOccSortKeys_;
    std::vector<std::uint32_t> shadowCasterCandidates_;
    bool shadowCasterCandidatesReady_ = false;
    // The candidates are in drawing order (see Draw).
    bool shadowCasterCandidatesSorted_ = false;
    // The casters built from the candidates for the base cascade [0] and
    // for the PSSM cascades [1], with the inputs they were built from: kept
    // while those hold the same values (see Draw's buildCaster).
    // (Pointers into shadowCasterRecords_, in their order.)
    std::array<std::vector<const ShadowCasterRecord *>, 2> shadowBuiltCasters_;
    std::array<std::vector<std::uint32_t>, 2> shadowBuiltKeys_;
    // Per variant, every candidate's record but for the mip-level tests,
    // with the inputs it was built from (the built lists keep those the mip
    // levels pass).
    std::array<std::vector<ShadowCasterRecord>, 2> shadowCasterRecords_;
    std::array<std::vector<std::uint32_t>, 2> shadowRecordKeys_;
    // Per variant, which records the mip levels keep, for the levels they
    // were tested at, and the records each mip selector's level decides:
    // only those of selectors whose level changed are tested again.
    struct ShadowRecordFilter {
        std::uint64_t records = ~std::uint64_t(0);  // shadowRecordBuilds_ when made
        std::vector<std::uint32_t> levels;
        std::vector<std::uint8_t> kept;
        std::vector<std::vector<std::uint32_t>> bySelector;
        std::vector<std::uint32_t> stamps;
        std::uint32_t stamp = 0u;
    };
    std::array<ShadowRecordFilter, 2> shadowRecordFilters_;
    std::array<std::uint64_t, 2> shadowRecordBuilds_{};
    // The PSSM records' boxes for the cascades' prefilter (see Draw), for
    // the records build and light (direction, extra bias) made from.
    ShadowCasterPrefilter shadowPrefilter_;
    // Per PSSM cascade and scene instance, the frame stamp of its native
    // plane sources found visible (see Draw).
    std::array<std::vector<std::uint32_t>, ShadowCascadeCount> shadowSourceStamps_;
    std::uint32_t shadowSourceStamp_ = 0u;
    NativeWorldPlaneSourceLookup shadowSourceLookup_;
    // Per PSSM record, whether the frame's mip levels keep it, valid where
    // the stamp is the frame's (see Draw's pssmKept).
    std::vector<std::uint32_t> shadowKeptStamps_;
    std::vector<std::uint8_t> shadowKept_;
    std::uint32_t shadowKeptStamp_ = 0u;
    std::uint64_t shadowPrefilterRecords_ = ~std::uint64_t(0);
    std::array<float, 4> shadowPrefilterLight_{};
    // The built key the base cascade's non-static list was made for.
    std::vector<std::uint32_t> shadowBaseOthersKey_;
    // The base built list split into its static casters and the others
    // (for the built key shadowBaseLists_), and the static casters the base
    // cascade shows, with the inputs that decided it.
    std::vector<std::uint32_t> shadowBaseLists_;
    std::vector<std::uint32_t> shadowBaseStaticAll_;
    std::vector<std::uint32_t> shadowBaseOthers_;
    std::vector<std::uint32_t> shadowBaseStaticShown_;
    std::vector<std::uint32_t> shadowBaseStaticKey_;
    // Per-frame results for the PSSM cascades' shared light view, valid
    // where the stamp equals the frame's.
    std::vector<NativeWorldVisualLocation> shadowSharedLocations_;
    // Per material: 1, point-filtered adverts; 2, authored shaders. Their
    // instances draw on the frame thread (see drawInstancesAfter).
    std::vector<std::uint8_t> materialDrawsOnFrameThread_;
    // NativeCloudVisibility::Box values.
    std::vector<std::array<float, 6>> shadowSharedLeafBoxes_;
    std::vector<std::uint32_t> shadowSharedLocationStamps_;
    std::vector<std::uint32_t> shadowSharedLeafStamps_;
    std::uint32_t shadowSharedStamp_ = 0u;
    // Base cascade raster matrices kept across frames while the key (light
    // view, volume, size, sun, bias) holds; valid where stamps match.
    std::vector<std::uint32_t> shadowBaseRasterKey_;
    std::vector<std::array<float, 16>> shadowBaseRasters_;
    std::vector<std::uint32_t> shadowBaseRasterStamps_;
    std::uint32_t shadowBaseRasterStamp_ = 0u;
    // The base cascade's map is kept from frame to frame over the static
    // casters' copy (see Draw): whether it holds the copy and the last
    // frame's other casters, those of them that stay put (instances) and the
    // moving ones' rectangles. Per instance, its rectangle as of
    // shadowBaseRasterStamp_ (empty: none).
    bool shadowBaseKept_ = false;
    std::vector<std::uint32_t> shadowBaseStable_;
    std::vector<std::array<std::int32_t, 4>> shadowBaseMoving_;
    std::vector<std::array<std::int32_t, 4>> shadowBaseRects_;
    std::vector<std::uint32_t> shadowBaseRectStamps_;
    // Per instance, the base frame (shadowBaseFrame_) it last stayed put in.
    std::vector<std::uint32_t> shadowBaseSeen_;
    std::uint32_t shadowBaseFrame_ = 0u;
    // Scratch: this frame's stable instances.
    std::vector<std::uint32_t> shadowBaseNextStable_;
    // The base cascade's other casters as the last full selection found
    // them, for the list generation and raster stamp it was made for: those
    // that stay put and are shown (candidate indices into shadowBaseOthers_,
    // instances and rectangles, and per cell of a grid over the map their
    // positions in that list), and the candidates selected every frame.
    struct ShadowBaseSelectionCache {
        bool valid = false;
        std::uint64_t generation = 0u;
        std::uint32_t rasterStamp = 0u;
        std::vector<std::uint32_t> everyFrame;
        std::vector<std::uint32_t> stable;
        std::vector<std::uint32_t> stableInstances;
        std::vector<std::array<std::int32_t, 4>> stableRects;
        std::int32_t cellSize = 64;
        std::int32_t columns = 0;
        std::vector<std::vector<std::uint32_t>> cells;
        std::vector<std::uint32_t> marks;
        std::uint32_t mark = 0u;
    };
    ShadowBaseSelectionCache shadowBaseSelectionCache_;
    // Counts the rebuilds of shadowBaseOthers_.
    std::uint64_t shadowBaseOthersGeneration_ = 0u;
    // Per variant, counts the changes of the built casters' list
    // (shadowBuiltCasters_), and the count shadowBaseOthers_ was made at.
    std::array<std::uint64_t, 2> shadowBuiltListGenerations_{};
    std::uint64_t shadowBaseOthersListGeneration_ = ~std::uint64_t(0);
    std::unique_ptr<vk::Program> vehicleShadowCasterProgram_;
    std::unique_ptr<vk::Program> vehicleShadowBlurProgram_;
    std::unique_ptr<vk::Program> vehicleShadowReceiverProgram_;
    // The receiver program's per-draw slots binding.
    int vehicleShadowReceiverSlotsBinding_ = -1;
    // Scratch: a vehicle shadow's receiver slots, draws and vertex inputs.
    std::vector<std::uint32_t> receiverSlotWords_;
    std::vector<VkDrawIndexedIndirectCommand> receiverCommands_;
    std::vector<std::uint32_t> receiverMeshes_;
    // The projector program reads batched draws' uModel from per-draw slots.
    bool projectorDrawData_ = false;
    // The scene's vehicle shadow casters (the first vehicle's), by scene.
    std::vector<std::uint32_t> vehicleShadowCasters_;
    const void *vehicleShadowCastersScene_ = nullptr;
    std::size_t vehicleShadowCastersCount_ = 0u;
    vk::VertexInputState vehicleShadowVertexInput_;
    // The sun and up to three positional lights per caster.
    std::array<std::uint32_t, 4u> vehicleShadowTextures_{};
    NativeVehicleShadowCenterHistory directionalVehicleShadowCenterHistory_;
    std::uint32_t vehicleShadowScratchTexture_ = 0u;
    std::uint32_t vehicleShadowDistanceRampTexture_ = 0u;
    vk::TextureId vehicleShadowDepthTexture_ = 0u;
    bool directionalVehicleShadowProjectorEnabled_ = false;
    bool worldShadowMapsEnabled_ = false;
    bool fullQuality_ = false;
    // The 1x1 clear-colour stand-ins for water reflections left out, by
    // RGBA8 colour.
    std::unordered_map<std::uint32_t, vk::TextureId> waterReflectionStandIns_;
    std::uint32_t directionalVehicleShadowLayerCount_ = 0u;
    bool positionalVehicleShadowProjectorsEnabled_ = false;
    bool vehicleContactShadowProjectorEnabled_ = false;
    std::unique_ptr<vk::Program> lightFromMapProgram_;
    // Lamps reflected on glossy receivers (DrawLampReflections): program,
    // vertex layout and falloff texture.
    std::unique_ptr<vk::Program> lampReflectionProgram_;
    vk::Constant lampReflectionViewProjectionSlot_;
    vk::Constant lampReflectionTextureSlot_;
    vk::VertexInputState lampReflectionVertexInput_;
    std::unique_ptr<vk::Program> lightFromMapMipProgram_;
    vk::VertexInputState lightFromMapMipVertexInput_;
    std::uint32_t lightFromMapMipTexture_ = 0u;
    std::uint32_t lightFromMapColorTexture_ = 0u;
    std::uint32_t lightFromMapDepthTexture_ = 0u;
    std::unique_ptr<vk::Program> cloudLightOccProgram_;
    std::unique_ptr<vk::Program> cloudLightOccCopyProgram_;
    vk::VertexInputState cloudLightOccVertexInput_;
    std::uint32_t cloudLightOccTexture_ = 0u;
    vk::SamplerDesc cloudAtlasSampler_;
    std::unique_ptr<vk::Program> vehicleProjectorProgram_;
    std::uint32_t vehicleProjectorTexture_ = 0u;
    // The headlight projector's bitmap (0: the scene has none), and whether
    // the draws now made are its pass.
    std::uint32_t headlightTexture_ = 0u;
    bool headlightPassActive_ = false;
    std::unique_ptr<vk::Program> vehicleFlareProgram_;
    vk::VertexInputState vehicleFlareVertexInput_;
    std::uint32_t vehicleFlareVertexBuffer_ = 0u;
    std::uint32_t vehicleFlareTexture_ = 0u;
    std::unique_ptr<vk::Program> vehicleFlareOcclusionProgram_;
    vk::VertexInputState vehicleFlareOcclusionVertexInput_;
    std::unique_ptr<vk::Program> vehicleParticleProgram_;
    vk::Constant vehicleParticleNativeRasterSlot_, vehicleParticleAlphaCompareSlot_,
            vehicleParticleAlphaReferenceSlot_, vehicleParticleStageOpsSlot_, vehicleParticleStageResultSlot_,
            vehicleParticleStageGeneratedSlot_, vehicleParticleStageUvRowsSlot_, vehicleParticleStageTexturesSlot_,
            vehicleParticleStageHasTextureSlot_, vehicleParticleStageD3dIsotropicLodSlot_,
            vehicleParticleStageLodBiasSlot_, vehicleParticleStageCountSlot_, vehicleParticleTextureFactorSlot_;
    vk::VertexInputState vehicleParticleVertexInput_;
    std::uint32_t vehicleParticleVertexBuffer_ = 0u;
    vk::SamplerDesc vehicleParticleClampSampler_;
    vk::SamplerDesc vehicleParticleLineSampler_;
    std::unique_ptr<vk::Program> postProgram_;
    std::unique_ptr<vk::Program> depthBlurProgram_;
    std::uint32_t depthBlurTexture_ = 0u;
    std::uint32_t depthOfFieldTexture_ = 0u;
    std::unique_ptr<vk::Program> fogProgram_;
    std::uint32_t fogTexture_ = 0u;
    std::unique_ptr<vk::Program> bloomProgram_;
    std::uint32_t bloomTextures_[2]{0u, 0u};
    std::unique_ptr<vk::Program> colorsProgram_;
    std::uint32_t colorsTexture_ = 0u;
    std::uint32_t sceneColorTexture_ = 0u;
    std::uint32_t sceneDepthTexture_ = 0u;
    std::uint32_t backgroundDepthTexture_ = 0u;
    std::unique_ptr<NativeWaterTargets> waterTargets_;
    std::vector<unsigned> waterSupportedSamples_;
    unsigned waterResolveState_ = 0u;
    std::unique_ptr<NativeWaterResolveProgram> waterResolve_;
    std::unique_ptr<NativeTexturePost> waterTexturePost_;
    std::unique_ptr<NativeWaterStencil> waterStencil_;
    std::uint32_t vdepColorTexture_ = 0u;
    std::uint32_t vdepDepthTexture_ = 0u;
    std::uint32_t vdepGutterTexture_ = 0u;
    std::unique_ptr<vk::Program> vdepGutterProgram_;
    vk::Constant vdepGutterSourceSlot_;
    // Writes the cleared depth over the whole target (where a stencil test
    // lets it): see the background lists in Draw.
    std::unique_ptr<vk::Program> depthResetProgram_;
    RacePathOverlay racePath_;
    RaceHologramOverlay raceHolograms_;
    std::optional<glm::mat4> lastFrameViewProjection_;
    glm::vec2 lastFrameSize_{0.0f};
    glm::vec3 lastFrameEye_{0.0f};
    vk::Constant viewProjectionSlot_;
    vk::Constant visualProjectionSlot_;
    vk::Constant visualProjectionCoordinatesSlot_;
    vk::Constant nativeRasterSlot_;
    vk::Constant nativeDiffuseRowsSlot_;
    vk::Constant inverseViewportSlot_;
    vk::Constant viewportOriginXScaleSlot_;
    vk::Constant viewportOriginYScaleSlot_;
    vk::Constant modelSlot_;
    vk::Constant tintSlot_;
    vk::Constant textureSlot_;
    vk::Constant hasTextureSlot_;
    vk::Constant useAlphaSlot_;
    vk::Constant alphaCompareSlot_;
    vk::Constant alphaReferenceSlot_;
    vk::Constant debugInstanceSlot_;
    vk::Constant noDiscardSlot_;
    vk::Constant debugInstanceColorSlot_;
    vk::Constant ghostOverlaySlot_;
    vk::Constant normalTextureSlot_;
    vk::Constant hasNormalTextureSlot_;
    vk::Constant specularTextureSlot_;
    vk::Constant hasSpecularTextureSlot_;
    vk::Constant selfIllumTextureSlot_;
    vk::Constant hasSelfIllumTextureSlot_;
    vk::Constant lightingTextureSlot_;
    vk::Constant hasLightingTextureSlot_;
    vk::Constant generatedLightingSlot_;
    vk::Constant preLightScaleOffsetSlot_;
    vk::Constant hasPreLightMappingSlot_;
    vk::Constant preLightUvIndexSlot_;
    vk::Constant grassUvRowsSlot_;
    vk::Constant nativeTerrainUvSlot_;
    vk::Constant terrainUvRowsSlot_;
    vk::Constant grassLightingScaleSlot_;
    vk::Constant cloudPhaseSlot_;
    vk::Constant cloudUvRowsSlot_;
    vk::Constant useNativeCloudUvSlot_;
    vk::Constant vehicleWorldToLocalSlot_;
    vk::Constant lightFromMapCenterHalfSlot_;
    vk::Constant lightFromMapTextureSlot_;
    vk::Constant hasLightFromMapSlot_;
    vk::Constant cloudTextureSlot_;
    vk::Constant skipCloudTextureSlot_;
    vk::Constant hasCloudTextureSlot_;
    vk::Constant cloudBBoxScaleSlot_;
    vk::Constant cloudBBoxOffsetSlot_;
    vk::Constant cloudLightOccProjectionSlot_;
    vk::Constant cloudLightOccLocalSlot_;
    vk::Constant cloudLightOccColorSlot_;
    vk::Constant materialModeSlot_;
    vk::Constant vertexColorIsPrelightSlot_;
    vk::Constant nativeWarpLightingSlot_;
    vk::Constant nativeWarpScreenShadowSlot_;
    vk::Constant worldTextureAnisotropicSlot_;
    vk::Constant nativeStartLogoSlot_;
    vk::Constant nativeRoadGridSlot_;
    vk::Constant nativeWarpMaterialSlot_;
    vk::Constant nativeFogEnabledSlot_;
    vk::Constant nativeWorldFogEnabledSlot_;
    vk::Constant nativeFogColorSlot_;
    vk::Constant nativeFogPlaneSlot_;
    vk::Constant backgroundDepthTextureSlot_;
    vk::Constant backgroundDepthReadySlot_;
    vk::Constant subVisualWeightSlot_;
    vk::Constant materialDebugModeSlot_;
    vk::Constant blend2TextureSlot_;
    vk::Constant blendMaskTextureSlot_;
    vk::Constant stripeTextureSlot_;
    vk::Constant occlusionTextureSlot_;
    vk::Constant preLightTextureSlot_;
    vk::Constant maskTextureSlot_;
    vk::Constant dirtTextureSlot_;
    vk::Constant hasDirtTextureSlot_;
    vk::Constant translucentTextureSlot_;
    vk::Constant hasTranslucentTextureSlot_;
    vk::Constant vehicleGlassPassSlot_;
    vk::Constant vehicleHemiPositionSlot_;
    vk::Constant vehicleDirtIntensityGlossSlot_;
    vk::Constant fresnelTextureSlot_;
    vk::Constant hasFresnelTextureSlot_;
    vk::Constant environmentTextureSlot_;
    vk::Constant paraSphereTextureSlot_;
    vk::Constant bayGridOffsetSlot_;
    vk::Constant nativeBayEyeSlot_;
    vk::Constant bayEyeInVisualSlot_;
    vk::Constant bayVisualToWorldSlot_;
    vk::Constant bayInvGridSizeSlot_;
    vk::Constant baySphereScaleSlot_;
    vk::Constant hasEnvironmentTextureSlot_;
    vk::Constant environmentStrengthSlot_;
    vk::Constant ambientCubeTextureSlot_;
    vk::Constant skyHorizonTextureSlot_;
    vk::Constant skyCloudsMinSlot_;
    vk::Constant skyCloudsMaxSlot_;
    vk::Constant skyGradientUSlot_;
    vk::Constant skyGradientVSlot_;
    vk::Constant nativeFixedSkyColorSlot_;
    vk::Constant fixedSkyColorSlot_;
    vk::Constant cameraPositionSlot_;
    vk::Constant sunDirectionSlot_;
    vk::Constant sunColorSlot_;
    vk::Constant lightGenScaleTransSlot_;
    vk::Constant packedPreLightSlot_;
    vk::Constant ambientColorSlot_;
    vk::Constant vertexPrelightScaleTransSlot_;
    vk::Constant hasGeneratedPrelightSlot_;
    vk::Constant worldSpacePrelightSlot_;
    vk::Constant hasPackedWorldPositionSlot_;
    vk::Constant streamPullSlot_;
    vk::Constant nativeVertexSpecularSlot_;
    vk::Constant nativeTunnelReflectionSlot_;
    vk::Constant skipFakeSpecTextureSlot_;
    vk::Constant worldSpecularSamplerSkipsSlot_;
    vk::Constant tunnelEyeVisualSlot_;
    vk::Constant tunnelReflectionRowsSlot_;
    vk::Constant nativePixelSpecularSlot_;
    vk::Constant specularLightDirectionVisualSlot_;
    vk::Constant nativeBaseDiffusePrelightSlot_;
    vk::Constant nativeTwoSidedDiffusePrelightSlot_;
    vk::Constant doubleSidedLightColorSlot_;
    vk::Constant worldSpaceSpecularSlot_;
    vk::Constant specularEyeVisualSlot_;
    vk::Constant specularVisualToLightSlot_;
    vk::Constant useTransTreeMipSlot_;
    vk::Constant transTreeMipAlphaSlot_;
    vk::Constant materialAmbientColorSlot_;
    vk::Constant materialEmissiveColorSlot_;
    vk::Constant turboRouletteRgbSlot_;
    vk::Constant trafficLightPhaseSlot_;
    vk::Constant selfIllumCSpecLSlot_;
    vk::Constant soilWithoutOcclusionSlot_;
    bool positionalVehicleShadowFaded_ = false;
    bool lowSunWithoutWorldShadows_ = false;
    // Which parts DrawVehicleShadows draws (see there).
    int vehicleShadowsPart_ = 0;
    vk::Constant alpineSignsPhaseSlot_;
    vk::Constant materialAnimationSlot_;
    vk::Constant vehicleRgbLightFromMapSlot_;
    vk::Constant vehicleLightFromMapAdMappingSlot_;
    vk::Constant vehicleMaterialSlot_;
    vk::Constant localLightCountSlot_;
    vk::Constant localLightColorInvRadius2Slot_;
    vk::Constant localLightPositionInvCosRangeSlot_;
    vk::Constant localLightDirectionCosOuterSlot_;
    vk::Constant localLightIsSpotSlot_;
    vk::Constant localLightFalloffSlot_;
    vk::Constant hemiLightCountSlot_;
    vk::Constant hemiLightColorAttenuationSlot_;
    vk::Constant hemiLightDirectionSlot_;
    vk::Constant hemiSpecTextureSlot_;
    vk::Constant cubeInvHemiTextureSlot_;
    vk::Constant hasNormalizationCubeSlot_;
    vk::Constant hasHemiSpecSlot_;
    vk::Constant worldToHemiSlot_;
    vk::Constant hemiNormalTextureSlot_;
    vk::Constant hemiPassColorAttenuationSlot_;
    vk::Constant hemiPassDirectionSlot_;
    vk::Constant hemiPassWorldToHemiSlot_;
    vk::Constant hemiPassDiffuseExponentSlot_;
    vk::Constant hemiPassAlphaExponentSlot_;
    vk::Constant hemiPassInverseTargetSizeSlot_;
    vk::Constant spriteSlot_;
    vk::Constant nativeUnitVectorCompressionSlot_;
    vk::Constant spritePreparedSlot_;
    vk::Constant spriteExpandSlot_;
    vk::Constant spriteAxesSlot_;
    vk::Constant spriteCornerColorsSlot_;
    vk::Constant spriteAtlasGridSlot_;
    vk::Constant spriteUseAtlasSlot_;
    vk::Constant spriteSunDirectionSlot_;
    vk::Constant cameraRightSlot_;
    vk::Constant cameraUpSlot_;
    vk::Constant skyInverseViewProjectionSlot_;
    vk::Constant skyWaterEnvironmentSlot_;
    vk::Constant skyEnvironmentTextureSlot_;
    vk::Constant skyTextureSlot_;
    vk::Constant skyColorTextureSlot_;
    vk::Constant skyHasColorTextureSlot_;
    vk::Constant skyCloudsMinFallbackSlot_;
    vk::Constant skyCloudsMaxFallbackSlot_;
    vk::Constant hudTextureSlot_;
    vk::Constant hudHasTextureSlot_;
    vk::Constant hudFontSupersampleSlot_;
    vk::Constant hudColorSlot_;
    vk::Constant hudSizeSlot_;
    vk::Constant hudRadiusSlot_;
    vk::Constant lightViewProjectionsSlot_;
    vk::Constant shadowTexturesSlot_;
    vk::Constant shadowSplitWeightsSlot_;
    vk::Constant shadowFirstSplitSlot_;
    NativeDirectionalShadowBiasSettings directionalShadowBias_ =
            NativeDefaultDirectionalShadowBias({});
    vk::Constant cameraForwardSlot_;
    vk::Constant receivesShadowsSlot_;
    vk::Constant clipPlaneSlot_;
    vk::Constant clipEnabledSlot_;
    vk::Constant ignoreUserClipPlanesSlot_;
    vk::Constant waterReflectionTextureSlot_;
    vk::Constant waterRefractionTextureSlot_;
    vk::Constant waterReflectionProjectionSlot_;
    vk::Constant waterScreenProjectionSlot_;
    vk::Constant waterRefractionProjectionSlot_;
    vk::Constant waterTimeSlot_;
    vk::Constant foamTimeSlot_;
    vk::Constant waterParametersSlot_;
    vk::Constant nativeWaterEyeSlot_;
    vk::Constant waterEyeInVisualSlot_;
    vk::Constant waterVisualToWorldSlot_;
    vk::Constant waterWorldXSlot_;
    vk::Constant waterWorldZSlot_;
    vk::Constant waterFogPassSlot_;
    vk::Constant waterFogTextureSlot_;
    vk::Constant waterFogPlaneSlot_;
    vk::Constant waterFogFractionPlaneSlot_;
    vk::Constant waterFogDepthSlot_;
    vk::Constant waterFogTiledSlot_;
    vk::Constant waterFogHasAlphaSlot_;
    vk::Constant waterFogDayTimeSlot_;
    vk::Constant vdepTextureSlot_;
    // The race program's per-draw samplers by the GL texture unit its
    // draws bind their textures to (units below the shadow maps').
    struct WorldSamplerUnit {
        vk::Constant slot;
        std::uint32_t unit = 0u;
        bool cube = false;
    };
    static constexpr std::size_t WorldTextureUnitCount = 23u;
    std::vector<WorldSamplerUnit> worldSamplerUnits_;
    vk::Constant vdepEyeVisualSlot_;
    vk::Constant vdepTreeMipMaxZSlot_;
    vk::Constant vdepViewProjectionSlot_;
    vk::Constant shadowLightViewProjectionSlot_;
    vk::Constant shadowTextureSlot_;
    vk::Constant shadowAlphaCompareSlot_;
    vk::Constant shadowAlphaReferenceSlot_;
    vk::Constant vehicleShadowCasterModelSlot_;
    vk::Constant vehicleShadowCasterViewProjectionSlot_;
    vk::Constant vehicleShadowCasterFactorSlot_;
    vk::Constant vehicleShadowCasterSubVisualWeightSlot_;
    vk::Constant vehicleShadowBlurTextureSlot_;
    vk::Constant vehicleShadowBlurDirectionSlot_;
    vk::Constant vehicleShadowReceiverViewProjectionSlot_;
    vk::Constant vehicleShadowReceiverInverseViewportSlot_;
    vk::Constant vehicleShadowReceiverProjectorSlot_;
    vk::Constant vehicleShadowReceiverLightDirectionSlot_;
    vk::Constant vehicleShadowReceiverDistanceFadePlaneSlot_;
    vk::Constant vehicleShadowReceiverSurfaceAttenuationSlot_;
    vk::Constant vehicleShadowReceiverTextureSlot_;
    vk::Constant vehicleShadowReceiverDistanceRampTextureSlot_;
    vk::Constant vehicleShadowReceiverBoundsMinimumSlot_;
    vk::Constant vehicleShadowReceiverBoundsMaximumSlot_;
    vk::Constant vehicleShadowReceiverClipVolumeSlot_;
    vk::Constant lightFromMapModelSlot_;
    vk::Constant lightFromMapWorldToLocalSlot_;
    vk::Constant lightFromMapCameraCenterHalfSlot_;
    vk::Constant lightFromMapCameraDepthCenterHalfSlot_;
    vk::Constant lightFromMapCameraToWhiteSlot_;
    vk::Constant lightFromMapRasterOffsetSlot_;
    vk::Constant lightFromMapSubVisualWeightSlot_;
    vk::Constant lightFromMapPreLightScaleOffsetSlot_;
    vk::Constant lightFromMapPreLightUvIndexSlot_;
    vk::Constant lightFromMapPreLightTextureSlot_;
    vk::Constant lightFromMapPackedPreLightSlot_;
    vk::Constant lightFromMapLightGenScaleTransSlot_;
    vk::Constant lightFromMapMipTextureSlot_;
    vk::Constant lightFromMapMipSourceLevelSlot_;
    vk::Constant cloudLightOccModelSlot_;
    vk::Constant cloudLightOccSpritePreparedSlot_;
    vk::Constant cloudLightOccSpriteExpandSlot_;
    vk::Constant cloudLightOccSpriteAxesSlot_;
    vk::Constant cloudLightOccVisualProjectionSlot_;
    vk::Constant cloudLightOccInverseViewportSlot_;
    vk::Constant cloudLightOccCameraPositionSlot_;
    vk::Constant cloudLightOccCameraRightSlot_;
    vk::Constant cloudLightOccCameraUpSlot_;
    vk::Constant cloudLightOccRightSlot_;
    vk::Constant cloudLightOccUpSlot_;
    vk::Constant cloudLightOccForwardSlot_;
    vk::Constant cloudLightOccCotHalfFovSlot_;
    vk::Constant cloudLightOccUnderBlendSlot_;
    vk::Constant cloudLightOccFadeBoundsMinimumSlot_;
    vk::Constant cloudLightOccFadeBoundsInverseExtentSlot_;
    vk::Constant cloudLightOccAtlasTextureSlot_;
    vk::Constant cloudLightOccCopyTextureSlot_;
    vk::Constant vehicleProjectorViewProjectionSlot_;
    vk::Constant vehicleProjectorViewportOffsetSlot_;
    vk::Constant vehicleProjectorModelSlot_;
    vk::Constant vehicleProjectorWorldToLocalSlot_;
    vk::Constant vehicleProjectorCenterHalfSlot_;
    vk::Constant vehicleProjectorDepthCenterHalfSlot_;
    vk::Constant vehicleProjectorDepthScaleOffsetSlot_;
    vk::Constant vehicleProjectorUvScaleOffsetSlot_;
    vk::Constant vehicleProjectorTextureSlot_;
    // The vehicle headlight projector's world pass (see DrawHeadlightProjector).
    vk::Constant headlightPassSlot_;
    vk::Constant headlightProjectionSlot_;
    vk::Constant headlightPositionSlot_;
    vk::Constant headlightColorSlot_;
    vk::Constant headlightTextureSlot_;
    vk::Constant vehicleProjectorSubVisualWeightSlot_;
    vk::Constant vehicleFlareViewProjectionSlot_;
    vk::Constant vehicleFlareCenterSizeSlot_;
    vk::Constant vehicleFlareCameraRightSlot_;
    vk::Constant vehicleFlareCameraUpSlot_;
    vk::Constant vehicleFlareInverseViewportSlot_;
    vk::Constant vehicleFlareColorSlot_;
    vk::Constant vehicleFlareTextureSlot_;
    vk::Constant vehicleFlareLightOccTextureSlot_;
    vk::Constant vehicleFlareUseLightOccSlot_;
    vk::Constant directionalBodySlot_;
    vk::Constant directionalBodyCenterHalfSlot_;
    vk::Constant directionalBodyDepthSlot_;
    vk::Constant vehicleFlareOcclusionViewProjectionSlot_;
    vk::Constant vehicleFlareOcclusionPositionSlot_;
    vk::Constant vehicleFlareOcclusionInverseViewportSlot_;
    vk::Constant vehicleParticleViewProjectionSlot_;
    vk::Constant vehicleParticleInverseViewportSlot_;
    vk::Constant vehicleParticleEyePositionSlot_;
    vk::Constant vehicleParticleCameraBackSlot_;
    vk::Constant vehicleParticleTextureSlot_;
    vk::Constant vehicleParticleHasTextureSlot_;
    vk::Constant vehicleParticleD3dIsotropicLodSlot_;
    vk::Constant vehicleParticleFixedFogSlot_;
    vk::Constant vehicleParticleFixedFogEndSlot_;
    vk::Constant vehicleParticleFogColorSlot_;
    vk::Constant postSceneTextureSlot_;
    vk::Constant postBloomTextureSlot_;
    vk::Constant postDepthTextureSlot_;
    vk::Constant postTexelSizeSlot_;
    vk::Constant postNearFarSlot_;
    vk::Constant postFocusScaleSlot_;
    vk::Constant postMaximumCocSlot_;
    vk::Constant postEffectsEnabledSlot_;
    vk::Constant depthBlurDepthTextureSlot_;
    vk::Constant depthBlurNearFarSlot_;
    vk::Constant depthBlurFocusScaleSlot_;
    vk::Constant fogSceneTextureSlot_;
    vk::Constant fogDepthTextureSlot_;
    vk::Constant fogNearFarSlot_;
    vk::Constant fogRangeDensitySlot_;
    vk::Constant fogColorSlot_;
    vk::Constant fogModeSlot_;
    vk::Constant bloomSourceTextureSlot_;
    vk::Constant bloomTexelSizeSlot_;
    vk::Constant bloomExtractSlot_;
    vk::Constant bloomHorizontalSlot_;
    vk::Constant colorsSceneTextureSlot_;
    vk::Constant colorsBloomTextureSlot_;
    vk::Constant colorsDepthTextureSlot_;
    vk::Constant colorsNearFarSlot_;
    vk::Constant colorsDepthRangeSlot_;
    vk::Constant colorsContrastSlot_;
    vk::Constant colorsContrastFarSlot_;
    vk::Constant colorsLinearRowsSlot_;
    vk::Constant colorsLinearFarRowsSlot_;
    int frameTargetWidth_ = 0;
    int frameTargetHeight_ = 0;
    int bloomTargetWidth_ = 0;
    int bloomTargetHeight_ = 0;
    bool waterGeometry_ = false;
    float waterFogDayTime_ = 0.5f;
    int waterTargetViewportWidth_ = 0;
    int waterTargetViewportHeight_ = 0;
    int requestedWaterTargetWidth_ = 0;
    int requestedWaterTargetHeight_ = 0;
    int vdepTargetWidth_ = 0;
    int vdepTargetHeight_ = 0;
    int requestedVDepTargetWidth_ = 0;
    int requestedVDepTargetHeight_ = 0;
    unsigned int vdepCameraFlags_ = 0u;
    unsigned int vdepGutterPassCount_ = 0u;
    std::array<std::uint16_t, 4u> vdepVisibleFilters_{824u, 0u, 824u, 0u};
    int cloudLightOccTargetSize_ = 256;
    float cloudLightOccColor_[3]{0.0f, 0.0f, 0.0f};
    float sunColor_[3]{1.0f, 0.82f, 0.58f};
    float doubleSidedLightColor_[3]{1.0f, 1.0f, 1.0f};
    float sunDirection_[3]{-0.32f, 0.84f, 0.43f};
    bool directionalLightCastsShadows_ = true;
    float ambientColor_[3]{0.34f, 0.36f, 0.42f};
    forevervalidator::config::DecorationMoodAmbientSettings moodAmbientSettings_;
    float lightGenScaleTrans_[4]{0.65f, 1.0f, 0.0f, 0.35f};
    float vehicleLightFromMapAdMapping_[4]{1.0f, 1.0f, 0.0f, 0.0f};
    float skyCloudsMin_[3]{0.0f, 0.0f, 0.0f};
    float skyCloudsMax_[3]{1.0f, 1.0f, 1.0f};
    float depthOfFieldFocusDistance_ = 10.0f;
    float depthOfFieldFocalBlur_ = 3.0f;
    float depthOfFieldMaximumCoc_ = 6.0f;
    std::array<float, 2> colorsTileSpatialScale_{{0.0f, 0.0f}};
    // Legacy member name: the archived pair holds time divisors in seconds.
    std::array<float, 2> colorsTileWeightRange_{{19.0f, 34.0f}};
    float colorsTileWeight_ = 1.0f;
    std::array<std::array<float, 2>, 4> colorsTileChannelRanges_{{
            {{-0.3f, 0.3f}}, {{-0.08f, 0.08f}},
            {{-0.1f, 0.4f}}, {{0.0f, 0.0f}}}};
    std::uint32_t colorsTileWidth_ = 0u;
    std::uint32_t colorsTileHeight_ = 0u;
    std::vector<std::uint8_t> colorsTilePixels_;
    forevervalidator::effects::GameInterfaceSceneFxArchive sceneFxArchive_;
    NativeSceneFxRuntime sceneFxRuntime_;
    std::optional<std::vector<std::uint32_t>> colorsMaterialDeviceWords_;
    std::uint32_t textureMipSkipCount_ = 0u;
    std::uint32_t anisotropicSampleCount_ = 1u;
    float treeMipScaleZ_ = 1.0f;
    bool postEffectsEnabled_ = false;
    bool depthOfFieldEnabled_ = false;
    bool colorsEffectsEnabled_ = false;
    bool bloomEnabled_ = false;
    bool vehicleRgbLightFromMap_ = false;
    bool lightFromMapEnabled_ = true;
    bool lightMapTexturePackedAd_ = false;
    bool moodIsNight_ = false;
    bool vehicleNightLightsEnabled_ = false;
    bool vehicleRearRunningLightEnabled_ = false;
    bool directionalBodyEnabled_ = false;
    bool directionalFlareEnabled_ = false;
    float directionalBodyHalfAngle_ = 0.0f;
    float directionalFlareHalfAngle_ = 0.0f;
    float directionalFlareParameter_ = 0.0f;
    bool hasNativeSkyMaterial_ = false;
    std::uint32_t activeVehicleVisualIndex_ = 0u;
    std::uint32_t vehicleParticleQuality_ = 0u;
    bool skyHasColorTexture_ = false;
    std::uint64_t observedRaceTick_ = 0u;
    bool racePresentationReset_ = false;
    std::uint64_t observedRaceTimeMs_ = 0u;
    std::optional<double> animationClockSeconds_;
    std::optional<float> presentationFrameDeltaSeconds_;
    // Counts frames for water capture amortization (see drawWaterCapture).
    std::uint64_t waterCaptureFrame_ = 0u;
    std::optional<double> presentationVehicleStateTimeMs_;
    std::uint32_t scenePrestartDurationMs_ = 0u;
    NativeLocalRaceCountdownCueState hudCountdownCueState_;
    bool hudCountdownHistoryObserved_ = false;
    forevervalidator::config::CloudFunction cloudFunction_;
    FrameClock frameClock_;
    bool observedFinish_ = false;
    std::uint32_t observedRespawnCount_ = 0u;
    RaceHudDistanceAccumulator hudDistance_;
    RaceHudInputSpeedCache hudInputSpeed_;
    float hudDisplayedDistanceSpeedTime_ = 0.0f;
    float hudDisplayedSpeed_ = 0.0f;
    std::optional<std::uint64_t> hudCheckpointValueLatchMs_;
    std::uint32_t hudPresentationTimeMs_ = 0u;
    RaceHudSplitState hudSplit_;
    std::optional<RaceHudComparison> hudComparison_;
    bool hudEnabled_ = true;
    std::uint32_t stuntsTimeLimitMs_ = 60000u;
    std::optional<double> lastVehicleFlareFrameTime_;
    std::optional<std::int64_t> prestartFlareFirstInterfaceTimeMs_;
    std::optional<std::int64_t> prestartFlareLastInterfaceTimeMs_;
    bool prestartFlareHistoryPending_ = false;
    std::uint32_t vehicleVisualRandomState_ = 1u;
    std::uint32_t vehicleParticleRandomState_ = 1u;
    std::uint32_t vehicleParticleInitialRandomState_ = 1u;
    std::vector<VehicleParticleRandomBirthState>
            vehicleParticleRandomStatesBeforeBirth_;
    std::vector<std::pair<std::uint64_t, std::uint32_t>>
            vehicleParticleRandomBirthStateOverrides_;
    std::optional<VehicleParticleLightFromMapColors>
            vehicleParticleLightFromMapColors_;
    // The live capture's mip 5 is copied into this buffer without waiting for
    // the GPU and converted into the colors above when they are first read.
    // The atlas's mip 5 read back without waiting for the GPU: a copy
    // recorded in frame `frame` into `buffer`, read once that frame has run.
    struct LightFromMapRead {
        std::shared_ptr<vk::Buffer> buffer;
        std::uint64_t frame = 0u;  // vk::Frame::Number; 0 when none
        std::uint64_t request = 0u;  // lightFromMapReadFrame_ it was made in
        bool rgb = false;
        std::array<float, 4> scaleTrans{};
    };
    void RecordLightFromMapRead(LightFromMapRead &read);
    std::array<std::uint8_t, 64u> FinishLightFromMapRead(const LightFromMapRead &read);
    // The live capture's mip 5 is copied without waiting for the GPU and
    // converted into the colors above when they are first read.
    LightFromMapRead lightFromMapPendingRead_;
    bool lightFromMapColorsPending_ = false;
    bool pendingLightFromMapRgb_ = false;
    std::array<float, 4> pendingLightGenScaleTrans_{};
    void ResolveLightFromMapColors();
    // In batched mode, light-from-map colors are read back without the CPU
    // waiting for the GPU: each capture of a frame (request 0 the live
    // capture, then the other poses' in order) takes the colors of the same
    // request's capture in the previous frame, two milliseconds old at five
    // hundred frames a second (waiting for this frame's only when there is
    // none). The atlas's live levels are saved and restored by GPU copies.
    std::vector<std::array<LightFromMapRead, 2>> lightFromMapReads_;
    std::uint64_t lightFromMapReadFrame_ = 0u;
    std::uint32_t lightFromMapReadRequest_ = 0u;
    std::uint32_t lightFromMapBackupTexture_ = 0u;
    bool lightFromMapAsync_ = false;
    void RequestLightFromMapColors(std::uint32_t request, bool rgb, const std::array<float, 4> &scaleTrans);
    std::optional<VehicleParticleLightFromMapColors> ReadLightFromMapColors(std::uint32_t request);
    std::optional<VehicleParticleLightFromMapColors>
            vehicleParticleCachedEmitterLightFromMapColors_;
    std::optional<VehicleParticleLightFromMapColors>
            vehicleParticlePublishedCachedEmitterLightFromMapColors_;
    bool vehicleParticleLightFromMapColorsOverridden_ = false;
    bool vehicleParticleLightingPrepared_ = false;
    std::vector<forevervalidator::experimental::PhysicsSandboxStateView>
            deferredVehicleParticlePresentations_;
    std::vector<forevervalidator::experimental::PhysicsSandboxStateView>
            deferredVehicleParticleEmitterPresentations_;
    std::vector<bool>
            deferredVehicleParticleDistanceReactivationDeferrals_;
    std::size_t deferredVehicleParticlePreparedDrawCount_ = 0u;
    VehicleParticlePresentationTimeline vehicleParticleTimeline_;
    std::vector<std::uint64_t> deferredVehicleParticleGeometryTimes_;
    bool explicitParticlePresentationHistory_ = false;
    VehicleWaterPresentation vehicleWaterPresentation_;
    VehicleWaterQuery vehicleWaterQuery_;
    void ApplyWaterPresentation(
            forevervalidator::experimental::PhysicsSandboxStateView &state);
    std::size_t vehicleParticlePreparedDrawCount_ = 0u;
    std::uint32_t vehicleParticleWaterSplashEventCounter_ = 1u;
    bool vehicleParticleWaterSplashEventInitialized_ = false;
    std::array<float, 16u> vehicleParticlePreviousGhostTransform_{};
    bool vehicleParticlePreviousGhostTransformValid_ = false;
    std::vector<Mesh> meshes_;
    std::uint32_t worldVertexPrelightBuffer_ = 0u;
    std::vector<std::size_t> worldVertexPrelightOffsets_;
    std::vector<bool> worldPackedInstances_;
    std::vector<bool> worldIdentityPackedInstances_;
    std::uint32_t worldPackedPositionBuffer_ = 0u;
    std::uint32_t tunnelPackedNormalBuffer_ = 0u;
    std::vector<std::size_t> tunnelPackedNormalOffsets_;
    std::vector<bool> materialNativeTunnelReflection_;
    std::vector<std::optional<std::array<float, 6u>>> materialTunnelReflectionXy_;
    std::vector<std::size_t> worldPackedPositionOffsets_;
    // Per instance, the box of its packed positions (center, half extent;
    // half[3] 1 when it has them), for GPU culling.
    std::vector<std::array<float, 8>> worldPackedPositionBoxes_;
    std::vector<std::optional<NativeVisualTransform::Pose>> worldPackedPositionFrames_;
    std::vector<std::array<float, 3>> worldPackedSpriteCenters_;
    std::vector<std::size_t> worldPackedSpriteOffsets_;
    std::vector<std::optional<NativeShadowPhysicalSource>> worldShadowPhysicalSources_;
    std::vector<NativeVpackerMipRefreshCell> worldMipRefreshCells_;
    // Per mip selector: in a supported refresh cell (for the scene), and
    // this frame fresh (CellAreAllMipLow refreshes it).
    std::vector<std::uint8_t> mipCellSelectors_, freshPackedMipDepths_;
    const void *mipCellSelectorsScene_ = nullptr;
    std::optional<NativeWorldPlaneCullScene> worldPlaneCullScene_;
    // Per instance of worldPlaneCullScene_, whether only outside objects
    // register it (see NativeWorldOutsideOnlySources).
    std::vector<std::uint8_t> worldOutsideOnlySources_;
    NativeWorldBaseFrameCache worldBaseFrameCache_;
    std::optional<NativeWorldMipRuntime> worldMipRuntime_;
    std::vector<bool> meshVertexColorIsPrelight_;
    std::vector<Texture> textures_;
    std::vector<std::int32_t> materialTextureIndices_;
    std::vector<std::int32_t> materialNativeDiffuseTextureIndices_;
    std::vector<std::shared_ptr<AuthoredPreLight>> materialAuthoredPreLight_;
    std::vector<std::shared_ptr<AuthoredTSelfI>> materialAuthoredTSelfI_;
    std::vector<std::shared_ptr<AuthoredWorldPass>> materialAuthoredWorld_;
    std::vector<std::vector<std::shared_ptr<AuthoredWorldPass>>> particleAuthoredPasses_;
    struct ParticleBitmapBinding {
        std::int32_t texture = -1;
        vk::SamplerDesc sampler;
        bool d3dIsotropicLod = false;
        float lodBias = 0.0f;
    };
    std::vector<std::vector<ParticleBitmapBinding>> particleBitmapBindings_;
    std::uint32_t particleViewportShadowQuality_ = 0u;
    std::vector<std::size_t> vehicleParticleSpriteSortOrder_;
    // Borrowed graph pointers remain valid through the retained resource owner.
    std::shared_ptr<NativeWorldResources> nativeWorldResources_;
    std::vector<CPlugShader *> materialNativeShaders_;
    std::vector<std::array<CPlugBitmap *, 2u>> materialNativeWaterTargets_;
    std::vector<std::array<vk::SamplerDesc, 2u>> materialAuthoredTSelfISamplers_;
    std::vector<std::int32_t> materialNormalTextureIndices_;
    std::vector<std::int32_t> materialSpecularTextureIndices_;
    std::vector<std::optional<vk::SamplerDesc>> materialGeneratedSpecularSamplers_;
    // The sampler state of a material's EnvCubic keeper (mode 42 binds it
    // with the mood cube: Bay's CSpecL FCOut blocks sample at LOD bias +4
    // with point mips).
    std::vector<std::optional<vk::SamplerDesc>> materialEnvironmentCubeSamplers_;
    // A sky dome's Clouds layer function (CFuncShaderLayerUV type 4), which
    // the game evaluates every frame instead of the archived transform.
    std::vector<std::optional<NativeShaderUvType4Parameters>> materialSkyCloudFunctions_;
    std::vector<std::array<std::optional<vk::SamplerDesc>, 2u>> materialClassicSamplers_;
    std::vector<std::array<std::optional<vk::SamplerDesc>, 4u>> materialSurfaceSamplers_;
    std::vector<std::array<std::optional<vk::SamplerDesc>, 4u>> materialWaterSamplers_;
    std::vector<std::int32_t> materialSelfIllumTextureIndices_;
    std::vector<std::int32_t> materialLightingTextureIndices_;
    std::vector<std::int32_t> materialFresnelTextureIndices_;
    std::vector<std::int32_t> materialWaterFogTextureIndices_;
    std::vector<std::int32_t> materialWaterFogAlphaTextureIndices_;
    std::vector<std::optional<vk::SamplerDesc>> materialWaterFogAlphaSamplers_;
    std::vector<std::int32_t> materialReflectionTextureIndices_;
    std::vector<std::int32_t> materialParaSphereTextureIndices_;
    std::vector<std::int32_t> materialCubeInvHemiTextureIndices_;
    std::vector<std::int32_t> materialNormalizationCubeTextureIndices_;
    std::vector<std::int32_t> materialBlend2TextureIndices_;
    std::vector<std::int32_t> materialBlendMaskTextureIndices_;
    std::vector<std::int32_t> materialStripeTextureIndices_;
    std::vector<std::int32_t> materialOcclusionTextureIndices_;
    std::vector<std::int32_t> materialPreLightTextureIndices_;
    std::vector<std::int32_t> materialPreLightUvIndices_;
    std::vector<std::int32_t> materialMaskTextureIndices_;
    std::vector<std::int32_t> materialDirtTextureIndices_;
    std::vector<std::int32_t> materialTranslucentTextureIndices_;
    std::vector<std::int32_t> materialSkyHorizonTextureIndices_;
    std::vector<std::array<float, 6u>> materialSkyGradientTransforms_;
    std::vector<std::array<float, 6u>> materialSkyCloudTransforms_;
    std::vector<std::optional<
            forevervalidator::experimental::PhysicsSandboxShaderUvFunction>>
            materialCloudUvFunctions_;
    std::vector<NativeShaderUvType4Cache> materialCloudUvCaches_;
    std::uint32_t shaderFunctionAdapterTimeMs_ = 1u;
    std::optional<std::uint32_t> presentationAdapterTimeMs_;
    std::vector<std::int32_t> materialModes_;
    std::vector<bool> materialUsesVisualProjection_;
    std::vector<std::optional<NativeWorldRenderState>> materialNativeWorldStates_;
    std::vector<std::optional<std::uint32_t>> materialEffectiveShaderApplyFields_;
    std::vector<std::optional<std::uint32_t>> materialPreparedShaderRequirements_;
    std::vector<NativeShadowShaderSelection> materialShadowShaders_;
    std::vector<std::int32_t> materialShadowTextureIndices_;
    std::vector<vk::SamplerDesc> materialShadowSamplers_;
    std::vector<float> materialReflectionStrengths_;
    std::vector<bool> materialUsesVehicleSkin_;
    std::vector<bool> materialDoubleSided_;
    std::vector<bool> materialHasPreLightGen_;
    // Mode 13 drawn by TDiffG_SelfI CSpecL: SelfIllum added, no clouds or
    // shadow, the cube unscaled by the sun, alpha 0.
    std::vector<bool> materialSelfIllumCSpecL_;
    // The material's pixel program reads the deferred occlusion
    // (GbxAmbientOccMidGray).
    std::vector<bool> materialAmbientOcclusion_;
    vk::Constant deferredMaskSlot_, deferredOcclusionSlot_, ambientOccMidGraySlot_, shadowBaseOnlySlot_;
    // The light mask holds the main view's image-space chain this frame.
    bool deferredMaskReady_ = false;
    // The deferred pre-pass draws (authored native paths stand aside).
    bool deferredPrepassActive_ = false;
    std::vector<VehicleFlareState> vehicleFlareStates_;
    VehicleFlarePresentationHistory<
            forevervalidator::camera::RaceCameraOutput,
            forevervalidator::experimental::PhysicsSandboxCarState>
            flarePresentation_;
    std::vector<VehicleFlareState> ghostVehicleFlareStates_;
    VehicleFlareState directionalFlareState_;
    std::optional<std::uint64_t> directionalFlarePresentationTimeMs_;
    std::vector<DirectionalFlareCameraPositionSample>
            directionalFlareCameraPositionHistory_;
    std::uint32_t directionalFlareCameraDelayMs_ = 0u;
    std::vector<std::vector<float>> vehicleParticleEmissionAccumulators_;
    std::vector<std::vector<std::array<float, 3u>>>
            vehicleParticleEmitterLastPositions_;
    std::vector<std::vector<std::uint64_t>>
            vehicleParticleEmitterLastEmissionTimes_;
    std::vector<std::vector<NativeVehicleParticleEmitterScheduleState>>
            vehicleParticleEmitterScheduleStates_;
    std::vector<std::vector<std::uint32_t>> vehicleParticleGroupNextSlots_;
    std::vector<std::uint64_t> vehicleParticleGroupBirthSequences_;
    std::vector<std::uint64_t> vehicleParticleEmitterBirthSequences_;
    std::vector<VehicleParticle> vehicleParticlePriorPreparedParticles_;
    std::optional<std::uint64_t>
            vehicleParticlePriorPreparedPresentationTimeMs_;
    std::vector<VehicleParticle> vehicleParticles_;
    std::uint64_t vehicleParticleBirthSequence_ = 0u;
    StaticSolidArchiveControlModel raceHudControlModel_;
    std::array<float, 2> raceHudMasterTextScale_{{1.0f, 1.0f}};
    std::vector<std::array<float, 4>> preLightMappings_;
    std::uint32_t cloudTexture_ = 0u;
    std::uint32_t nativeCloudTexture_ = 0u;
    std::uint32_t cloudFileGenKind_ = ~0u;
    std::uint32_t vehicleCloudTexture_ = 0u;
    std::uint32_t lightMapTexture_ = 0u;
    forevervalidator::experimental::PhysicsSandboxRenderSceneHandle scene_;
    std::array<float, 6> worldShadowCasterCache_{{0.0f, 0.0f, 0.0f, -1.0f, -1.0f, -1.0f}};
    struct CachedLightCandidate {
        std::uint32_t lightIndex = 0u;
        float score = 0.0f;
        float weight = 1.0f;
        bool intersects = false;
    };
    struct CachedStaticLights {
        std::vector<CachedLightCandidate> point;
        std::vector<CachedLightCandidate> spot;
        std::array<float, 3u> boundsCenter{};
        std::array<float, 3u> boundsHalfExtent{};
        std::size_t pointBroadphaseCount = 0u;
        std::size_t spotBroadphaseCount = 0u;
        bool valid = false;
        bool hasMipBindings = false;
    };
    std::vector<CachedStaticLights> staticLightInteractions_;
    // Per instance, what the CPU frustum test reads (from the above, the
    // material mode and the mesh), packed so that the test walks 28 bytes.
    struct InstanceFrustumBox {
        std::array<float, 3> center{}, half{};
        enum : std::uint8_t { Never, Box, Fence } kind = Never;
    };
    std::vector<InstanceFrustumBox> instanceFrustumBoxes_;
    // Static meshes' vertices and indices in one buffer each, read through
    // a vertex array per COLOR0 format (float, packed).
    std::uint32_t sharedVertexBuffer_ = 0u;
    std::uint32_t sharedIndexBuffer_ = 0u;
    std::array<vk::VertexInputState, 2> sharedVertexInputs_{};
    std::uint32_t sharedNativeUnitVectorBuffer_ = 0u;
    std::array<vk::VertexInputState, 2> sharedNativeUnitVectorInputs_{};
    // Batched prepared sprites: the shared vertices with the frame's
    // sorted sprite indices (see WorldBatches::SpriteIndices), per COLOR0
    // format.
    std::array<vk::VertexInputState, 2> spriteVertexInputs_{};
    // The main pass's opaque instances (see Draw), kept while the
    // classification gives the same list.
    std::vector<const forevervalidator::experimental::PhysicsSandboxRenderInstance *> mainOpaqueInput_;
    std::vector<const forevervalidator::experimental::PhysicsSandboxRenderInstance *> mainOpaqueMaster_;
    // Counts rebuilds of mainOpaqueMaster_.
    std::uint64_t mainOpaqueVersion_ = 0u;
    // The main opaque window recorded once, in ranges of its master list
    // (see vk::ResidentWindow), and what the recordings hold.
    // The per-frame values a resident run's instances share, written into
    // its constant block (one per span) once a frame.
    struct ResidentSpanValues {
        std::uint32_t set = 0u;
        std::array<float, 3> cameraPosition{}, tunnelEye{};
        std::array<float, 12> waterReflection{}, waterRefraction{};
        std::array<float, 16> viewProjection{}, vdepViewProjection{};
    };
    struct ResidentMain {
        struct Range {
            std::unique_ptr<vk::ResidentWindow> window;
            // The instances the recording leaves to the frame thread, in
            // order (drawn after the part of the same index), and their
            // master list indices.
            std::vector<std::size_t> boundaries;
            std::vector<std::uint32_t> boundaryMaster;
            // Its arena's room (0: the first size).
            std::uint64_t arenaBytes = 0u;
            // Pipelines::Generation when recorded.
            std::uint64_t linked = 0u;
            // This frame: which boundaries draw, after which recorded
            // instance, and the range's last recorded instance drawn.
            std::vector<std::uint8_t> boundaryDrawn;
            std::vector<const forevervalidator::experimental::PhysicsSandboxRenderInstance *> boundaryAfter;
            const forevervalidator::experimental::PhysicsSandboxRenderInstance *lastRecorded = nullptr;
            // Per part: its bundle's group this frame.
            std::vector<std::uint32_t> partGroup;
            // GPU-written commands: the recording's draw table (instance,
            // count, first, vertex offset per draw) in its arena, each run's
            // first draw, its instances' bounds (min, max) and whether some
            // instance of it has no box; this frame's runs that may draw.
            VkDeviceAddress drawTable = 0u;
            std::vector<std::uint32_t> runFirst;
            std::vector<std::array<float, 6>> runBounds;
            std::vector<std::uint8_t> runAlways;
            std::vector<std::uint8_t> mayDraw;
            // Per span of the current slot's recording: the frame its values
            // were written, and the values; whether an instance had others.
            std::vector<std::uint64_t> spanFrame;
            std::vector<ResidentSpanValues> spanValues;
            bool spanMismatch = false;
            // Per span (slot 0's recording): its key (~0u: none), and this
            // frame whether a run of it may draw; its written words' bits
            // (word offset in the table at writtenTable).
            std::vector<std::uint32_t> spanKey, spanWritten;
            VkDeviceAddress writtenTable = 0u;
            std::vector<std::uint8_t> spanDrawing;
            // The last coverage answer, and the packet captures and the
            // recording it holds for.
            bool coveredResult = false;
            // The range's instances the CPU poses (gpuValues 0), for the
            // recording `cpuValuedBuild`.
            std::vector<std::uint32_t> cpuValued;
            std::uint64_t cpuValuedBuild = ~std::uint64_t(0);
            std::uint64_t coveredCaptures = ~std::uint64_t(0), coveredBuild = 0u;
            // With the CPU's tests: whether the recording covers every
            // instance that may ever draw (so whatever is kept), for those
            // captures and that build.
            std::uint64_t everCapturesKey = ~std::uint64_t(0), everBuild = 0u;
            bool everCovered = false;
        };
        std::vector<Range> ranges;
        const void *packets = nullptr;
        std::uint64_t masterVersion = ~std::uint64_t(0);
        std::uint64_t generation = 0u, pipelines = 0u;
        std::uint32_t width = 0u, height = 0u;
        // Per master list entry: its first recorded draw in its range's
        // recording (~0u: none), how many, its packet's captures when
        // recorded, and its index among its range's boundaries (~0u: none).
        std::vector<std::uint32_t> firstDraw;
        std::vector<std::uint8_t> drawCount;
        std::vector<std::uint32_t> captures;
        std::vector<std::uint32_t> boundaryOf;
        // An ordered window's instances drawn from recordings this frame,
        // in the frame's order (see DrawResidentWindow's `order`).
        std::vector<std::uint32_t> orderedDrawn;
        // This frame: per range, drawn from its recording.
        std::vector<std::uint8_t> fromRecording;
        std::uint64_t builds = 0u;
        // The window's start values, taken back between its parts.
        std::unique_ptr<vk::DrawState> start;
        // Recorders for captures made ahead, and this frame's instances to
        // capture (master list indices).
        std::unique_ptr<vk::CaptureScratch> scratch;
        std::vector<std::size_t> pending;
        // GPU-written commands (vk::ResidentCommands): per master list
        // entry, its box (vec4 center and 1 when culled by it, vec4 half);
        // this frame's bits (instance may draw, but for its box), its exact
        // visibility (0 unknown, else kept + 1).
        std::unique_ptr<vk::Arena> boxes;
        // The GPU's tests that remove visible geometry (made with the
        // boxes): per master list entry, ResidentCommands' words, the mip
        // bindings; the entries whose bit the CPU makes; per entry, 2 when
        // it may draw at all (eligible at some level: the CPU's superset).
        std::unique_ptr<vk::Arena> tests;
        std::vector<std::uint32_t> cpuTested;
        // The fences' far distances by class (this frame: their maximum
        // depths), and how many fences the GPU tests.
        std::vector<float> fenceFar, fenceDepths;
        std::uint32_t fences = 0u;
        std::vector<std::uint8_t> mayEver;
        VkDeviceAddress testEntries = 0u, testMips = 0u, testItems = 0u, testItemPoses = 0u, testParents = 0u,
                        testFences = 0u, testFenceClasses = 0u;
        std::uint32_t items = 0u;  // GPU high-MIP test items (0: the CPU's branch bytes)
        std::uint64_t hotVersion = ~std::uint64_t(0);
        vk::ResidentStartValues startValues;
        std::vector<const vk::Program *> startPrograms;
        // FOREVERVIEWER_RESIDENT_VERIFY: a frame's expected GPU results,
        // compared once the frame is done (frames in flight later): per
        // master entry the CPU's tests (tested) and exact visibility; per
        // GPU-written record, its bytes as the CPU makes them.
        struct VerifyRecord {
            const vk::ResidentWindow *window = nullptr;
            std::uint64_t build = 0u;
            std::size_t offset = 0u, expected = 0u;
            std::uint32_t bytes = 0u, master = 0u;
            bool drawing = false;
        };
        struct Verify {
            std::uint64_t frame = ~std::uint64_t(0);
            std::uint32_t slot = 0u;
            std::vector<std::uint8_t> tested, exact;
            std::vector<VerifyRecord> records;
            std::vector<std::byte> expected;
        };
        Verify verify;
        std::vector<std::uint32_t> bits;
        std::vector<std::uint8_t> exact;
        std::vector<vk::ResidentCommands::Run> gpuRuns;
        // GPU-written record words: per
        // master list entry, whether the GPU writes its values; the keys
        // the GPU looks values up by (requirements, sign period and start
        // light, far distance, material for the cloud uv) and, this frame,
        // an instance (master index) whose values give each key's.
        std::vector<std::uint8_t> gpuValues;
        std::vector<std::array<std::uint32_t, 4>> valueKeys;
        // Constant blocks of instances whose values the GPU writes: their
        // key (requirements, material, values set), an instance of each key,
        // and this frame's values by key (written once into every block of
        // the key).
        std::vector<std::array<std::uint32_t, 3>> spanKeys;
        std::vector<std::uint32_t> spanKeyInstance;
        std::vector<ResidentSpanValues> spanKeyValues;
        std::vector<std::uint8_t> spanKeyValid;
        std::mutex keysMutex;
        std::vector<std::uint32_t> requirementKeys;
        std::vector<std::pair<float, int>> animationKeys;
        std::vector<float> farKeys;
        std::vector<std::uint32_t> cloudUvKeys;
        // Animated sub-visuals' timings (initial phase, period, frames,
        // vertices per frame), and the instances drawn by their code
        // because the GPU cannot write theirs.
        std::vector<std::array<float, 4>> subVisualKeys;
        std::vector<std::uint8_t> subVisualBoundary;
        std::array<std::vector<std::uint32_t>, 4> keyInstances;
        std::array<std::uint32_t, 2> phaseInstances{};
        std::vector<const vk::Program *> tablePrograms;
        // Per program: the words its blocks take from the start values.
        std::map<const vk::Program *, std::vector<std::uint32_t>> refreshWords;
        bool allCaptured = false;
        // Per master list entry: its instance was in the list before.
        std::vector<std::uint8_t> repeated;
        // This frame: the ranges recording (those recording again), and
        // whether each did.
        std::vector<std::size_t> toRecord, recording;
        // Bundles of recorded parts (in order), their parts this frame, and
        // their command buffers this frame.
        std::vector<std::unique_ptr<vk::ResidentBundle>> bundles;
        std::vector<std::vector<vk::ResidentBundle::Item>> groups;
        std::vector<VkCommandBuffer> bundleCommands;
        std::vector<std::uint8_t> recorded;
        // Without the GPU's values: this frame's values of the instances
        // that draw, made ahead (1: made, 2: failed, 0: not made).
        std::vector<WorldDynamicValues> evaluated;
        std::vector<std::uint8_t> evaluatedOk;
    } residentMain_;
    // The vdep capture's window: its master list (the opaque instances its
    // filters keep, in order), for the classification and filters it was
    // made for, and its version.
    ResidentMain residentVdep_;
    // The deferred pre-pass's window: the main opaque instances its queues
    // take, recorded under the pre-pass rule only.
    ResidentMain residentDeferred_;
    std::vector<const forevervalidator::experimental::PhysicsSandboxRenderInstance *> deferredMaster_;
    std::uint64_t deferredMasterVersion_ = 0u;
    std::uint64_t deferredMasterSource_ = ~std::uint64_t{0};
    std::vector<const forevervalidator::experimental::PhysicsSandboxRenderInstance *> vdepMaster_;
    std::array<std::uint64_t, 5> vdepMasterKey_{};
    std::uint64_t vdepMasterVersion_ = 0u;
    std::unique_ptr<vk::ResidentCommands> residentCommands_, residentVdepCommands_, residentDeferredCommands_;
    // The water captures' resident opaque windows, by capture target and
    // pass: the window, its GPU writer, its target, and its master list (the
    // instances the pass's fixed tests keep) with the key and version it was
    // made for.
    struct ResidentCapture {
        ResidentMain window;
        std::unique_ptr<vk::ResidentCommands> commands;
        const void *target = nullptr;
        std::vector<const forevervalidator::experimental::PhysicsSandboxRenderInstance *> master;
        std::uint64_t masterKey = ~std::uint64_t(0), masterVersion = 0u;
    };
    std::map<std::uint64_t, std::unique_ptr<ResidentCapture>> residentCaptures_;
    // The main pass's additive window: its window, GPU writer, master list
    // and the key and version it was made for.
    struct ResidentAdditive {
        ResidentMain window;
        std::unique_ptr<vk::ResidentCommands> commands;
        std::vector<const forevervalidator::experimental::PhysicsSandboxRenderInstance *> master;
        std::uint64_t masterKey = ~std::uint64_t(0), masterVersion = 0u;
    };
    ResidentAdditive residentAdditive_;
    // The sorted transparent list's window (the scene's classified list,
    // drawn in each frame's order): its master index of each scene
    // instance (~0u: drawn by its code), the frame's order.
    ResidentAdditive residentSorted_;
    std::vector<std::uint32_t> sortedMasterIndex_;
    std::vector<std::uint32_t> sortedOrder_;
    std::vector<std::uint8_t> sortedDrawn_;
    // Draws a water capture's passes (renderer_water_capture.cpp); `frame`
    // holds what they need of the frame Draw is drawing.
    struct WaterCaptureFrame;
    void DrawWaterCapture(WaterCaptureFrame &frame, WaterCapture &capture, std::uint32_t stencilBits);
    // The frame's water captures (water/water_captures.cpp).
    void DrawWaterCaptures(vk::DrawState &ds, const FrameContext &frame, std::deque<WaterCapture> &waterCaptures,
                           WaterCaptureFrame &waterCaptureFrame);
    void DrawVehicleShadowMaps(const OffSceneFrame &frame);
    struct VehicleShadowsFrame;
    void DrawVehicleShadows(VehicleShadowsFrame &frame);
    struct TransparentFrame;
    void DrawTransparent(TransparentFrame &frame);
    struct FlareFrame;
    void UpdateFlares(FlareFrame &frame);
    void DrawFlares(const FlareFrame &frame);
    // The particles, marks, flares and fog over the scene (passes/particles_fog.cpp).
    vk::TextureId DrawParticlesAndFog(vk::DrawState &ds, const FrameContext &frame, const FlareFrame &flareFrame,
                                      bool deferStandardParticles, bool deferVehicleMarks);
    // Draws a resident window (renderer_resident_window.cpp); `frame` holds
    // what it needs of the frame Draw is drawing.
    // `visible` is the window's whole test, `visibleButBox` the same but
    // for the frustum test of boxes the geometry lies in (instances with
    // such a box: boxed), `planes` that test's planes (null: none).
    // `resident` is the window's state and `main` the state it draws with
    // (the main window's: residentMain_, MainState()); `masterVersion`
    // changes with its master list; `commands` the window's writer of its
    // commands and values on the GPU (none: the CPU's), `testsOnGpu`
    // whether the GPU may test its instances' drawability and levels of
    // detail (else `visible` alone decides), `planeVisibility` and
    // `branchRejected` the main pass's tests (the GPU's tests are those of
    // the main pass: without plane visibility, drawability and levels).
    // `order` (null: master's): the master indices of the instances it
    // draws now, in the order they draw (with GPU-written commands: each
    // recorded draw then a run of its own, drawn alone where its instance
    // draws).

    struct ResidentWindowFrame;
    // Instances per slice of the parallel visibility tests.
    static constexpr std::size_t VisibleChunk = 2048u;
    using InstanceTest = FunctionRef<bool(const forevervalidator::experimental::PhysicsSandboxRenderInstance &)>;
    void DrawResidentWindow(ResidentWindowFrame &frame, ResidentMain &resident, vk::DrawState &main,
                            std::uint64_t masterVersion, vk::ResidentCommands *commands, bool testsOnGpu,
                            const std::vector<const forevervalidator::experimental::PhysicsSandboxRenderInstance *>
                                    &master,
                            InstanceTest visible, InstanceTest visibleButBox, InstanceTest boxed,
                            bool fencesCulled, const std::array<glm::vec4, 6u> *planes,
                            const std::vector<std::uint8_t> *planeVisibility,
                            const std::vector<std::uint8_t> *branchRejected,
                            const std::vector<std::uint32_t> *order = nullptr);
    void DrawResidentMain(ResidentWindowFrame &frame, ResidentMain &resident, vk::DrawState &main,
                          std::uint64_t masterVersion, vk::ResidentCommands *commands, bool testsOnGpu,
                          const std::vector<const forevervalidator::experimental::PhysicsSandboxRenderInstance *> &master,
                          InstanceTest visible, InstanceTest visibleButBox, InstanceTest boxed, bool fencesCulled,
                          const std::array<glm::vec4, 6u> *planes, const std::vector<std::uint8_t> *planeVisibility,
                          const std::vector<std::uint8_t> *branchRejected,
                          const std::vector<std::uint32_t> *order = nullptr);
    // The main pass's stages (passes/main_pass.cpp).
    void DrawOpaqueWorld(vk::DrawState &ds, const FrameContext &frame, ResidentWindowFrame &residentFrame,
                         MainViewCulling &mainCulling, const ShadowCascades &shadowCascades, bool fullQuality,
                         bool reorderBackground);
    ParticleDeferral DrawQueuesAndTranslucents(vk::DrawState &ds, const FrameContext &frame,
                                               ResidentWindowFrame &residentFrame, MainViewCulling &mainCulling,
                                               const CloudCull &cloudCull, FrameSideWork &sideWork, OffSceneRun &offScene,
                                               const std::vector<LiveVehicleShadow> &liveVehicleShadows);
    // The VDep capture (water/vdep_capture.cpp).
    void RecordVdepCapture(vk::DrawState &ds, const FrameContext &frame, ResidentWindowFrame &residentFrame,
                           bool disableVdepCulling);
    // Whether the resident windows draw (else every window draws its
    // instances' packets, as drawInstancesAfter does): FOREVERVIEWER_RESIDENT
    // =0/1 decides; else a trial after a scene's first frames times both
    // ways (the frame thread's time and the GPU's, the larger) and keeps the
    // faster; failures of the resident windows (draws left out, ranges not
    // drawn from their recordings, errors) turn them off after a few.
    struct ResidentChoice {
        // failed: by failures; slower: by the last trial.
        bool decided = false, failed = false, slower = false;
        int failures = 0;
        std::uint64_t frame = 0u;
        // The next trial's first frame, and the frames between trials.
        std::uint64_t trialStart = 0u, trialEvery = 0u;
        // This frame's way, and the ways of the last frames (by frame % 4).
        bool on = true;
        std::array<std::uint8_t, 4> ways{};
        std::array<std::vector<double>, 2> samples;
        std::array<double, 4> wallMs{};
    };
    ResidentChoice residentChoice_;
    // Notes a failure of a resident window (`what`); a few turn them off.
    void NoteResidentFailure(const char *what);
    // A list's instances after those a capture's resident window draws.
    std::vector<const forevervalidator::experimental::PhysicsSandboxRenderInstance *> captureTail_;
    // Counts captures and drops of the resident main window's packets.
    std::atomic<std::uint64_t> packetCaptures_{0u};
    std::future<void> residentVariant_;
    // Water captures: per list and pass, the list's indices passing the
    // pass's fixed tests.
    const void *captureCandidatesScene_ = nullptr;
    std::uint64_t captureCullVersion_ = 0u;
    std::unordered_map<std::uint64_t, std::vector<std::uint32_t>> captureCandidates_;
    // The main state's values before the occluder pre-pass, taken back after.
    std::unique_ptr<vk::DrawState> occluderStart_;
    // The main state's values before the off-scene passes (light from map,
    // shadow cascades, vehicle shadow maps), taken back after them.
    std::unique_ptr<vk::DrawState> offSceneStart_;
    // FOREVERVIEWER_OFFSCENE=deferred: the state the off-scene passes draw
    // with and the lane they record in (a slot of the frame's commands).
    std::unique_ptr<vk::DrawState> offSceneState_;
    vk::Gpu::Lane offSceneLane_;
    std::unique_ptr<SideThread> offSceneThread_;
    // The scene's packed mip records and selectors, and its instances'
    // prepared shader requirements, for mip selection (see Draw).
    const void *mipPackedScene_ = nullptr;
    std::vector<const NativeVpackerMipRefreshRecord *> mipPackedRecords_;
    std::vector<std::uint8_t> mipPackedSelectors_;
    std::vector<std::optional<std::uint32_t>> mipSourceRequirements_;
    vk::VertexInputState vehicleVertexInput_;
    std::uint32_t vehicleVertexBuffer_ = 0u;
    std::uint32_t vehicleIndexBuffer_ = 0u;
    bool hasVehicleVisual_ = false;
    std::vector<std::array<float, 3u>> ghostTrajectoryPositions_;
    std::vector<std::array<float, 4u>> ghostTrajectoryRotations_;
    std::vector<float> ghostTrajectoryBrakeInputs_;
    std::uint32_t ghostTrajectoryStepMs_ = 0u;
    std::optional<GhostPose> heldGhostPose_;
};

} // namespace foreverviewer
