#pragma once

#include <array>
#include <atomic>
#include "format/materials/skin_material_remap_catalog.h"
#include "scene/underground_probe.h"
#include "app/viewer/frame/frame_camera.h"
#include "app/viewer/frame/frame_clock.h"
#include "app/viewer/frame/frame_context.h"
#include "app/viewer/frame/frame_scheduler.h"
#include "app/viewer/frame/instance_table.h"
#include "app/viewer/frame/mip_selection.h"
#include "app/viewer/frame/pass_state.h"
#include "app/viewer/shadows/shadow_cascades.h"
#include "app/viewer/frame/plane_range.h"
#include "app/viewer/draw/programs.h"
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

#include "app/viewer/lighting/headlights.h"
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
#include "app/viewer/native_capture_lighting.h"
#include "app/viewer/world_packets.h"
#include "app/viewer/native_water_capture_cull.h"
#include "app/viewer/native_water_multisample.h"

#include <forevervalidator/camera.h>
#include <forevervalidator/experimental/physics_sandbox_types.h>
#include "app/viewer/hud_speed_distance.h"
#include "app/viewer/race_hologram_overlay.h"
#include "app/viewer/media_triangles.h"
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

struct CrowdRuns;

class AuthoredPreLight;
struct LightCandidate;
class AuthoredTSelfI;
class AuthoredWorldPass;
class AuthoredStdGpuPass;
class AuthoredFixedPass;
class TextureUnitBindings;
class NativeWorldFixedState;
struct NativeWorldShaderInputs;
struct NativeAuthoredValueRequest;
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
struct CrowdPartDraw;
struct CrowdPartSource;
struct ShadowDrawState;
struct ShadowCasterMaterial;
struct ShadowCasterSet;
struct PreparedShadowCaster;
struct SceneUpload;
struct MaterialUpload;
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
struct GameSlotEntries;
struct GameSlotEntry;
struct GameSlotRecorder;
class GameValuesGpu;
struct GameWindow;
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
    void SetFullQuality(bool full) { options_.fullQuality = full; }
    bool FullQuality() const;
    vk::TextureId WaterReflectionStandIn(std::uint32_t argb);
    // Optional file that persists the standalone light-map bake. The caller
    // derives its name from every scene and bake input; a readable entry for
    // the same atlas replaces the bake, and a new bake is written there.
    void SetLightMapCachePath(std::filesystem::path path) {
        lightMap_.cachePath = std::move(path);
    }
    // Where a device the renderer opens itself (Open, OpenHeadless) keeps
    // compiled programs and pipelines across runs; set before opening.
    void SetGpuCacheDirectory(std::string directory) {
        gpuCacheDirectory_ = std::move(directory);
    }
    // Threads for a standalone light-map bake; 0 uses every hardware thread.
    void SetLightMapBakeThreadCount(std::uint32_t count) {
        lightMap_.bakeThreadCount = count;
    }
    // Bake the light map on a background job: the scene renders at once
    // with a neutral light map, then a coarse and a full bake replace it.
    // Off: UploadScene waits for the bake (images match the full bake from
    // the first frame).
    void SetLightMapBakeInBackground(bool background) {
        lightMap_.bakeInBackground = background;
    }
    // True while a background bake has not delivered its full light map.
    bool LightMapBakePending() const { return pendingLightMapBake_ || lightMap_.bakeJob != nullptr; }
    // See StandaloneLightMapBakeOptions::shadowExtentScale; 1 is native.
    void SetLightMapShadowExtentScale(float scale) {
        lightMap_.shadowExtentScale = scale;
    }
    // Caps the light-map atlas below the display settings' size; a power
    // of two, or 0 for no cap.
    void SetLightMapAtlasLimit(std::uint32_t size) {
        lightMap_.atlasLimit = size;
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
    // A crowd of ghost cars (crowd/crowd.h): its runs, per car 4 words
    // (run, start ms, skin, 0) and its skins' car images (Diffuse.dds: skin
    // k is skins[k - 1], 0 the car's own); no cars remove it. Malformed
    // runs or cars leave no crowd (and say why).
    void SetCrowd(CrowdRuns runs, std::vector<std::uint32_t> cars, std::vector<std::vector<std::uint8_t>> skins = {});
    // Live cars: a crowd set with one single-pose run per car moves to new
    // poses (one run of one sample per car, in the same order) and rolled
    // distances (its wheels' turn), without being made again. False when
    // there is no such crowd.
    bool MoveCrowd(CrowdRuns runs, const std::vector<float> &rolled);
    // A crowd's fidelity against its cost (by default each as the game
    // draws its ghosts): the cars cast shadows; each has its own
    // hemisphere specular and light from the map (else the local car's,
    // which takes neither memory nor time); its lens flares and glass draw;
    // its wheels spin and steer (else they stay at rest); a level of detail
    // stands in where its measured deviation projects below detailPixels
    // (casters: as many shadow texels); rays find the visible clusters
    // where the device has ray queries (else the raster). Changing the
    // wheels or the rays makes the crowd's car again.
    struct CrowdOptions {
        bool shadows = true;
        bool ownReflections = true;
        bool ownLightFromMap = true;
        bool flares = true;
        bool glass = true;
        bool wheels = true;
        float detailPixels = 0.5f;
        bool rays = true;
        bool shadowDepthFromRays = false;
    };
    void SetCrowdOptions(const CrowdOptions &options);
    // Whether the cars' glass hides the lens flares behind it (by default
    // it does not, as the flares' depth-tested points see through glass,
    // which writes no depth): their points then test a copy of the scene's
    // depth with every car's glass drawn in (renderer_flares.cpp).
    void SetFlaresHiddenByCarGlass(bool hidden) { flaresHiddenByCarGlass_ = hidden; }
    void SetGhostOwnLighting(bool enabled) { ghostOwnLighting_ = enabled; }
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
        vehicle_.heldGhostPose = std::move(pose);
    }
    void SetVehicleParticleRandomStateBeforeFirstBirth(std::uint32_t state);
    // Continuous water splash of the car at a frame (row-major rotation,
    // then translation) and speed; empty: no splash presentation.
    using VehicleWaterQuery =
            std::function<forevervalidator::experimental::PhysicsSandboxWaterSplashState(
                    const std::array<float, 12> &frame,
                    const forevervalidator::Vector3 &linearSpeed)>;
    void SetVehicleWaterQuery(VehicleWaterQuery query) {
        vehicle_.vehicleWaterQuery = std::move(query);
        vehicle_.vehicleWaterPresentation.Reset();
    }
    void SetVehicleParticleRandomStatesBeforeBirth(
            std::vector<VehicleParticleRandomBirthState> states);
    void SetVehicleParticleRandomBirthStateOverrides(
            std::vector<std::pair<std::uint64_t, std::uint32_t>> overrides);
    void SetVehicleParticleLightFromMapColors(
            VehicleParticleLightFromMapColors colors);
    void SetStuntsTimeLimitMs(std::uint32_t timeLimitMs);
    void SetRaceComparison(std::optional<RaceHudComparison> comparison);
    void SetHudEnabled(bool enabled) { hud_.enabled = enabled; }
    // The debug overlay (fps, frame times, GPU ms per pass); F3 cycles it
    // in the window.
    void SetDebugOverlayMode(DebugOverlay::Mode mode) { host_.debugOverlay.SetMode(mode); }
    DebugOverlay::Mode DebugOverlayMode() const { return host_.debugOverlay.CurrentMode(); }
    void SetDebugOverlayInfo(std::string info) { host_.debugOverlay.SetInfo(std::move(info)); }
    // Presentation synchronised to the display (FIFO) or not (immediate,
    // else mailbox); V toggles it in the window.
    void SetVsync(bool vsync);
    void SetLocalVehicleVisible(bool visible) { vehicle_.localVehicleVisible = visible; }
    // The local car's own shadow (kept in the in-car view, where the car isn't drawn; off when a host leaves
    // the car out of the race altogether).
    void SetLocalVehicleShadowVisible(bool visible) { vehicle_.localVehicleShadowVisible = visible; }
    std::optional<std::uint32_t>
    ConsumeCameraSelection() {
        auto selection = host_.pendingCameraSelection;
        host_.pendingCameraSelection.reset();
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
    // Host overlays over the race, in drawing order, as MediaTracker text
    // and image blocks show them. Text: TrackMania formatting codes in the
    // United font, `height` tall. Image: a host picture (AddOverlayImage)
    // whose longest side is 0.5 units. Both are placed in interface units
    // (the game's interface: x points left, y up, the frame 1.5 tall), then
    // scaled and turned.
    struct Overlay {
        std::string text;
        std::uint32_t image = 0u;  // AddOverlayImage id; 0: text
        float x = 0.0f, y = 0.0f, height = 0.1f;
        float scaleX = 1.0f, scaleY = 1.0f, rotation = 0.0f;
        float widthRatio = 0.75f;
        std::array<float, 4> color{{1.0f, 1.0f, 1.0f, 1.0f}};
        bool centered = true;
        int anchor = 0;  // 1: offset from where `world` shows this frame; 2: from the race car's drawn position + world
        glm::vec3 world{0.0f};
    };
    void SetOverlays(std::vector<Overlay> overlays) { overlays_ = std::move(overlays); }
    // Coloured triangles over the race (MediaTracker Triangles blocks): in the world or on the screen.
    void SetTriangles(std::vector<MediaTriangles::Batch> batches) { mediaTriangles_.Set(std::move(batches)); }
    // Which parts of the race HUD show (all by default): a MediaTracker UI events display shows the
    // race's event messages alone.
    struct HudParts {
        bool challengeInfo = true, music = true, countdown = true, raceTime = true, speed = true;
        bool checkpoints = true, stunts = true;
    };
    void SetHudParts(const HudParts &parts) { hudParts_ = parts; }
    // MediaTracker scene effects for the next frames (nothing: none). Each
    // turns its effect on whatever the display settings say, as the game's
    // clip player does (CGameCtnMediaBlockFx 0x73bbd0).
    struct MediaEffects {
        // FxBloom: the scene's Bloom (its single Bloom.SceneFx preset has
        // FakeHdrMin 0, so the block's intensity changes nothing further).
        bool bloom = false;
        // FxColors (0x737d90 / CSceneFxColors 0x7eab00, 0x7ebd10): near
        // parameters scaled by intensity under the map's colour tile; far
        // parameters blended in by farIntensity * intensity, from distance
        // to farDistance. Parameters: inverse, hue, saturation, brightness,
        // contrast, modulate rgb, blend rgb, blend alpha.
        bool colors = false;
        float colorsIntensity = 1.0f, colorsFarIntensity = 0.0f;
        float colorsDistance = 100.0f, colorsFarDistance = 1000.0f;
        std::array<float, 12> colorsNear{{0, 0, 0, 0, 0, 1, 1, 1, 0, 0, 0, 0}};
        std::array<float, 12> colorsFar{{0, 0, 0, 0, 0, 1, 1, 1, 0, 0, 0, 0}};
        // FxBlurDepth (0x738a00 / CSceneFxDepthOfField 0x80cbf0): the lens
        // size is the focal blur; with forceFocus, focusZ replaces the
        // camera's focus distance.
        bool depthOfField = false;
        float lensSize = 3.0f;
        bool forceFocus = false;
        float focusZ = 10.0f;
        // Trails: the race's car draws the game's light trails.
        bool lightTrails = false;
    };
    void SetMediaEffects(std::optional<MediaEffects> effects) { mediaEffects_ = std::move(effects); }
    // An RGBA8 picture (rows top first) for overlays; 0 when it is empty.
    std::uint32_t AddOverlayImage(const std::uint8_t *rgba, std::uint32_t width, std::uint32_t height);
    void RemoveOverlayImage(std::uint32_t image);
    // Where a world point showed in the last frame drawn, in pixels from
    // its top left; nothing behind the camera or before a first frame.
    // The last frame's camera as drawn: its view-projection, eye and size (none before a first frame).
    struct LastFrameView { glm::mat4 viewProjection{1.0f}; glm::vec3 eye{0.0f}; glm::vec2 size{0.0f}; };
    std::optional<LastFrameView> LastFrameCamera() const {
        if (!lastFrame_.viewProjection) return std::nullopt;
        return LastFrameView{*lastFrame_.viewProjection, lastFrame_.eye, lastFrame_.size};
    }
    std::optional<glm::vec2> ProjectToLastFrame(const glm::vec3 &point) const;
    // The world ray through a pixel of the last frame drawn: its origin at
    // the eye and its unit direction; nothing before a first frame.
    std::optional<std::pair<glm::vec3, glm::vec3>> RayThroughLastFrame(
            const glm::vec2 &pixel) const;
    void PublishFlarePresentation(
            const forevervalidator::camera::RaceCameraOutput &camera,
            const forevervalidator::experimental::PhysicsSandboxStateView &state,
            double ghostRaceTimeMs) {
        vehicle_.flarePresentation.Publish(camera, state.car, ghostRaceTimeMs);
    }
    void ObserveParticlePresentationState(
            const forevervalidator::experimental::PhysicsSandboxStateView &state,
            const forevervalidator::experimental::PhysicsSandboxStateView
                    *emitterState = nullptr,
            bool deferDistanceReactivation = false,
            std::size_t preparedDrawCount = 1u,
            std::optional<std::uint64_t> geometryTimeMs = std::nullopt);
    void SetExplicitParticlePresentationHistory(bool enabled) {
        vehicle_.explicitParticlePresentationHistory = enabled;
    }
    void ObservePresentationState(
            const forevervalidator::experimental::PhysicsSandboxStateView &state);
    void ObserveDirectionalFlarePresentationTime(
            std::uint64_t presentationTimeMs);
    void ObserveDirectionalFlareCameraPosition(
            std::uint64_t raceTimeMs,
            const forevervalidator::camera::RaceCameraOutput &camera);
    void SetDirectionalFlareCameraDelayMs(std::uint32_t delayMs) {
        directionalFlare_.cameraDelayMs = delayMs;
    }
    void ObserveRaceHudPresentation(
            std::int32_t racePresentationTimeMs,
            std::int64_t interfaceTimeMs);
    void ObserveRaceCountdownPresentation(
            std::int32_t raceAdapterTimeMs,
            std::int64_t interfaceTimeMs);
    void SetRaceHudPresentationTimeMs(std::uint32_t timeMs) {
        hud_.presentationTimeMs = timeMs;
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
        clock_.presentationFrameDeltaSeconds = seconds;
    }
    void SetPresentationVehicleStateTimeMs(std::optional<double> timeMs) {
        clock_.presentationVehicleStateTimeMs = timeMs;
    }
    // Scene material functions begin before race zero, at countdown start.
    void SetScenePrestartDurationMs(std::uint32_t durationMs);
    bool CaptureFrame(const std::string &path, std::string *error) const;
    // Reads the current output framebuffer (window back buffer, or the
    // headless presentation framebuffer) as top-down RGB24 rows.
    // CaptureFrame is implemented on top of this.
    // Diagnostic: each water capture target's colour as PREFIX-waterN.rgba
    // (rows bottom-up as the stage dumps write them).
    void DumpWaterTargets(const std::string &prefix);
    bool ReadFramePixels(std::vector<unsigned char> *rgbTopDown, int *width,
                         int *height, std::string *error) const;
    // Diagnostic: while set, every drawn frame writes its stages as raw RGBA
    // (rows top-down) to PREFIX-STAGE.rgba; empty: off.
    void SetFrameStageRawDump(std::string prefix) { stageRawDumpPrefix_ = std::move(prefix); }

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
    std::array<std::uintptr_t, 6> UpdateLightFromMapCandidates();
    bool BuildLampReflectionProgram(std::string *error);
    void DrawLampReflections(const glm::mat4 &viewProjection, const glm::vec3 &eye, const glm::vec3 &right,
                             const glm::vec3 &up, const glm::vec3 &forward);
    bool BuildCloudLightOccProgram(std::string *error);
    bool BuildShadowProgram(std::string *error);
    bool BuildShadowCasterPrograms(std::string *error);
    bool BuildShadowTargets();
    void EnsureGameShadowPrograms();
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
    // The car's skin from now on: a skin zip's bytes, or none (empty: the
    // car's own material). False when the zip has no car image.
    bool SetVehicleSkin(const std::vector<std::uint8_t> &zip);
    // As SetVehicleSkin, for the ghost car.
    bool SetGhostSkin(const std::vector<std::uint8_t> &zip);
private:
    void DrawOverlays(int framebufferWidth, int framebufferHeight);
    void DrawHudQuadCorners(const std::array<std::array<float, 2>, 4> &corners,
                            float u0, float v0, float u1, float v1,
                            const float *color, std::uint32_t texture, bool font,
                            int framebufferWidth, int framebufferHeight);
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
                             std::nullopt,
                     const float *shadowBasisColor = nullptr);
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
        // The VDep capture's particles: the materials its shader filter
        // selects (GrassMarkFenceIntens), into the VDep target.
        VDep,
    };
    bool VDepParticleMaterial(std::size_t materialIndex) const;
    // The drawn frame's leaf updates, once its count is known and its births
    // ran (or, `frameEnd`, the frame ends without births).
    void RunFallingLeafUpdates(bool frameEnd);
    void UpdateFallingLeaves(std::int64_t nowMs, const glm::vec3 &cameraRight, const glm::vec3 &cameraUp,
                             const glm::vec3 &cameraPosition);
    // Whether the frame's last leaf update left quads to draw (the game's
    // leaves visual enters the scene render's queue only then).
    bool FallingLeavesDrawn() const;
    // The main view's camera and clock, for a water capture's leaves (see
    // DrawFallingLeaves).
    struct FallingLeafCapture {
        std::int64_t nowMs = 0;
        glm::vec3 right{1.0f, 0.0f, 0.0f}, up{0.0f, 1.0f, 0.0f}, position{0.0f};
    };
    // The leaves' quads with the given camera (in the main view's +424 queue,
    // or a water capture's transparent list: `capture`), clipped by
    // `clipPlane` (world space) when given.
    void DrawFallingLeaves(const forevervalidator::experimental::PhysicsSandboxStateView &state,
                           const float *viewProjection, const float *cameraRight, const float *cameraUp,
                           const float *cameraPosition, bool fixedFog, const float *fogColor,
                           const std::array<float, 4> *clipPlane, const FallingLeafCapture *capture);
    bool SimulateVehicleParticles(const forevervalidator::experimental::PhysicsSandboxStateView &state,
                                  const forevervalidator::experimental::PhysicsSandboxStateView *emitterState,
                                  const forevervalidator::experimental::PhysicsSandboxStateView &cachedEmitterState,
                                  bool deferDistanceReactivation, std::optional<std::uint64_t> geometryTimeMs);
    void DrawVehicleParticleBatches(const forevervalidator::experimental::PhysicsSandboxStateView &state,
                                    const float *viewProjectionData, const float *cameraRightData,
                                    const float *cameraUpData, const float *cameraPositionData, bool fixedFog,
                                    const float *fogColor, std::vector<std::vector<VehicleParticleVertex>> &batches,
                                    std::vector<VehicleParticleTextureAddress> &textureAddresses, bool vdepPass,
                                    const std::array<float, 4> *clipPlane = nullptr);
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
    // rewind: also the falling leaves and the random stream start over (the
    // game's never do: its stream runs on from the frames before the race).
    void ResetVehicleParticleSimulation(bool rewind = true);
    void UpdateVideoTextures();
    // The sampler object with the parameters ConfigureNativeWorldSampler
    // gives these arguments, shared by every material that samples alike:
    // binding a different sampler object costs the GPU even when its
    // parameters are the same.
    vk::SamplerDesc SharedWorldSampler(const NativeWorldSamplerState &state, bool anisotropySupported,
                                       float configuredAnisotropy, float hardwareAnisotropy);
    void ApplyInstalledTextureFiltering();
    bool UploadVehicleSkin(const std::vector<std::uint8_t> &zip, bool ghost);
    // A skin's car image (its Diffuse.dds) in the rows the game's programs
    // read (0: it cannot be read).
    vk::TextureId UploadSkinRows(const std::vector<std::uint8_t> &diffuse);
    void BuildStaticLightInteractions();
    void BuildInstanceFrustumBoxes();
    bool BuildWorldVertexPrelight(const assets::Provider &files,
                                  const assets::GameFile &moodDirectory,
                                  const std::vector<GameSkinImageRemap> &imageRemaps,
                                  std::uint32_t shaderQuality, float moodTime,
                                  std::string *error);
    void ApplyDefaultState();
    bool BuildAllPrograms(std::string *error);
    std::future<std::size_t> StartPipelinePrewarm();
    void FinishPipelinePrewarm(std::future<std::size_t> &early);
    bool CreatePresentationTarget(int width, int height, std::string *error);
    void DestroyGpuResources();

    vk::Gpu *gpu_ = nullptr;
    // Whether Draw begins and ends its frame (own window or headless).
    bool OwnsFrames() const { return !host_.external; }
    bool CreateGpu(const vk::DeviceOptions &options, std::string *error);
    vk::DrawState &MainState() { return gpu_->Main(); }
    // The window or headless target the renderer presents to, its device and its keys.
    struct HostWindow {
        RenderWindow window;
        // The Vulkan device and the renderer's GPU interface. The device is the
        // host's in embedded mode, else the renderer's own.
        std::unique_ptr<vk::Device> ownedDevice;
        std::unique_ptr<vk::Context> ownedContext;
        std::unique_ptr<vk::Gpu> ownedGpu;
        std::unique_ptr<vk::Presenter> presenter;
        std::array<bool, 3u> cameraKeysDown{};
        bool overlayKeyDown = false;
        bool vsyncKeyDown = false;
        bool vsync = true;
        DebugOverlay debugOverlay;
        std::optional<std::uint32_t> pendingCameraSelection;
        bool headless = false;
        int headlessWidth = 0;
        int headlessHeight = 0;
        // Embedded state; the host's image is externalColor_.
        bool external = false;
        vk::Image *externalColor = nullptr;
        int externalWidth = 0;
        int externalHeight = 0;
    };
    HostWindow host_;
    std::string gpuCacheDirectory_;
    bool parityDisplayTarget_ = false;
    std::optional<LightMapBakeRequest> pendingLightMapBake_;
    void PumpLightMapBake();
    // Where the frame lands: the presentation image, or the host's.
    vk::PassTarget PresentationTarget();
    // Ends a frame Draw began (windowed: shows it; headless: submits it).
    void FinishOwnFrame();
    // WorldProgram (draw/programs.h).
    WorldProgram worldProgram_;
    // SkyProgram (draw/programs.h).
    SkyProgram skyProgram_;
    // HudProgram (draw/programs.h).
    HudProgram hudProgram_;
    // HemiProgram (draw/programs.h).
    HemiProgram hemiProgram_;
    // ShadowPrograms (draw/programs.h).
    ShadowPrograms shadowPrograms_;
    std::uint32_t baseWorldShadowMapSize_ = 4096u;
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
        bool grassLightMap = false;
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
    std::vector<std::uint8_t> instanceStartRoadBorder_;
    // Static instances' world boxes from their mesh bounds: center XYZ, half
    // extents XYZ. A negative first half extent marks an instance whose
    // drawn geometry the box does not bound (moving or animated).
    std::vector<std::array<float, 6>> instanceWorldBoxes_;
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
    // Each range of receiver candidates' hits: list (chunk and shadow),
    // receiver and model.
    struct ReceiverRangeHit {
        std::uint32_t list;
        std::uint32_t receiver;
        glm::mat4 model;
    };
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
      // R32F linear depth
     // A2B10G10R10 face normals
  // shadow RGB + AO alpha, blur scratch
      // MapRandNormal
    // uNoDiscard of every race-program draw, from its constants: whether
    // none of world.frag's discards can fire (DrawState::Derive).
    vk::DrawState::DerivedFlag noDiscardFlag_;
    // The vehicle hemisphere: its targets and the lights and parameters it takes from the scene.
    struct HemiState {
        vk::VertexInputState vertexInput;
        std::uint32_t specTexture = 0u;
        std::int32_t specTargetSize = 32;
        // The frame's GbxHemiWorldToEye basis (world to the hemisphere's eye).
        glm::mat3 worldToEye{1.0f};
        std::uint32_t normalTexture = 0u;
        // The scene's lights the vehicle hemisphere may take (by index, in
        // order), for the scene and mood they were made for.
        std::vector<std::uint32_t> lights;
        const void *lightsScene = nullptr;
        std::size_t lightsCount = 0u;
        bool lightsNight = false;
        // The vehicle hemisphere's diffuse and alpha exponents, by scene.
        std::array<float, 2> parameters{1.0f, 50.0f};
        const void *parametersScene = nullptr;
        std::size_t parametersMaterials = 0u;
    };
    HemiState hemi_;
    // Per scene: the instances' packed draw and shadow test facts.
    InstanceTable instanceTable_;
    // Per high-MIP branch: its parent's world pose then its locals' (as
    // NativeVisualWorldPose gives them, in branchPoses_ from first) and its
    // box (center, half extents), for the per-frame tests.
    struct BranchPoses {
        std::uint32_t first = 0u, count = 0u;
        std::array<float, 6> box{};
    };
    // The instance tree's branches: parents, poses and the high mip order.
    struct BranchTree {
        // Per scene: its high-MIP branches by first instance (their instance
        // ranges nest).
        std::vector<std::uint32_t> highMipBranchOrder;
        // Per scene: each high-MIP branch's box in the world (center, then half
        // extents), made in double precision through its parent and locals.
        std::vector<std::array<double, 6>> highMipBranchWorldBoxes;
        // Per instance, its high-MIP leaf's box in the world (as the
        // branches'; a negative first extent: none).
        std::vector<std::array<double, 6>> leafWorldBoxes;
        // Per instance, what MainWorldGeometryTest asks of it, packed (the
        // instances are large: their fields are far apart in memory).
        enum CullFlag : std::uint8_t { CullNever = 1u, CullCorpus = 2u, CullLeaf = 4u };
        std::vector<std::uint8_t> cullFlags;
        std::vector<BranchPoses> poseRanges;
        std::vector<std::array<float, 12>> poses;
        // Per scene, when the valid branches' instance ranges nest (else
        // nest false): each branch's innermost enclosing branch and
        // each instance's innermost branch (~0u: none). An instance is in a
        // rejected branch when one of its chain is rejected.
        bool nest = false;
        std::vector<std::uint32_t> parent;
        std::vector<std::uint32_t> instanceBranch;
    };
    BranchTree branches_;
    // Per instance, the facts the captures' tests read, packed (see
    // BranchTree::cullFlags), made with the scene lists.
    struct InstanceFacts {
        std::vector<std::uint32_t> material, visibleId;
        std::vector<std::uint8_t> layer;
    };
    InstanceFacts instanceFacts_;
    // Per instance, the static poses GameVisualModelView composes the view
    // with (a high-MIP visual's parent, then its locals; empty: none), made
    // with the scene lists.
    std::vector<std::vector<std::array<float, 12>>> visualChains_;
    // Per material, the capture shader selection CaptureOmits made last (a
    // key of the capture pass and frame, then the selection, in one word).
    mutable std::vector<std::atomic<std::uint64_t>> captureSelections_;
    // Per scene: its clouds, and each instance's index among them (else
    // NoCloudSlot); per frame, their local poses.
    static constexpr std::uint32_t NoCloudSlot = 0xffffffffu;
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
    template <typename Target>
    void ApplyGameDynamics(Target &ds, const WorldDynamicValues &values, const GameSlotEntry &game,
                           std::size_t draw) const;
    // A game program instance's per-frame built-ins (GameSlotEntry's record
    // form dynamics), each draw's in turn into `out` (false: one could not
    // be made).
    bool GameDynamicWords(const GameSlotEntry &entry,
                          const forevervalidator::experimental::PhysicsSandboxRenderInstance &instance,
                          const FrameContext &frame, std::size_t instanceIndex, const glm::mat4 &model, bool capture,
                          std::vector<std::uint32_t> &out);
    bool DrawNeedsFrameThread(const FrameContext &frame,
                              const forevervalidator::experimental::PhysicsSandboxRenderInstance &instance) const;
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
    // An instance's box against planes (OutsideFrustumPlanes' test).
    static bool OutsideBoxPlanes(const glm::vec3 &center, const glm::vec3 &half, PlaneRange planes);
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
                               FunctionRef<void(int)> drawMainWindow, bool occlusionPass);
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
    bool HeadlightReaches(const HeadlightPass &pass,
                          const forevervalidator::experimental::PhysicsSandboxRenderInstance &instance) const;
    bool HeadlightReachesDraw(const HeadlightPass &pass,
                              const forevervalidator::experimental::PhysicsSandboxRenderInstance &instance) const;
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
    // The scene renders the game's water textures make this frame: a capture
    // renders when one of its water surfaces was in the previous frame's main
    // view, once per pass (its base and each plane the camera is above).
    std::uint32_t WaterSceneRenders(const FrameContext &frame, MainViewCulling &culling,
                                    std::deque<WaterCapture> &waterCaptures);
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
    // Once the scene is uploaded and its light map made: the scene's image
    // files and decoded texels, which only uploads and bakes read.
    void ReleaseSceneTextureFiles();
    bool UploadSceneMaterials(SceneUpload &upload);
    bool UploadSceneLightMap(SceneUpload &upload);
    // Whether the scene gets a light map: the installed one, or a standalone
    // bake (UploadSceneLightMap), known before the materials load.
    bool SceneHasLightMap(const SceneUpload &upload) const;
    // The materials' upload steps (scene/material_upload.cpp).
    bool UploadMaterial(MaterialUpload &materials, std::size_t materialIndex);
    bool PrepareVehicleParticleMaterial(MaterialUpload &materials, std::size_t materialIndex, const forevervalidator::experimental::PhysicsSandboxRenderMaterial &material);
    void ReportMaterial(std::size_t materialIndex, const forevervalidator::experimental::PhysicsSandboxRenderMaterial &material);
#ifdef FOREVERVIEWER_AUTHORED_SHADERS
    void LoadAuthoredCommon(MaterialUpload &materials);
#endif
#ifdef FOREVERVIEWER_AUTHORED_SHADERS
    // A material without programs, drawn with its generated programs
    // (AuthoredFixedPass) and the layers' textures.
    void PrepareFixedFunctionPass(MaterialUpload &materials, std::size_t materialIndex);
    // A programmable material drawn with its own programs and
    // every layer bound.
    void PrepareAuthoredWorldPass(MaterialUpload &materials, std::size_t materialIndex);
    void PrepareAuthoredWorldProjector(std::size_t materialIndex, const AuthoredWorldPass &base);
    NativeWorldResources::Material RetainedMaterial(MaterialUpload &materials, const forevervalidator::experimental::PhysicsSandboxRenderMaterial &material, bool explain = false,
                                                    bool fixedFunction = false, bool prelit = false, bool lightOcc = false,
                                                    std::uint32_t projector = 0u);
#endif
#ifdef FOREVERVIEWER_AUTHORED_SHADERS
    std::shared_ptr<AuthoredWorldPass> RetainedBasePass(MaterialUpload &materials, const forevervalidator::experimental::PhysicsSandboxRenderMaterial &material,
                                                        std::string *diagnosticOut = nullptr, bool prelit = false,
                                                        bool lightOcc = false);
    void WriteAuthoredInventory(MaterialUpload &materials, std::size_t materialIndex);
#endif
    void UploadSceneTexture(std::uint32_t index);
    int UploadEmbeddedTexture(MaterialUpload &materials, std::uint32_t sourceIndex, bool srgb, std::uint32_t mipSkip, bool mipmapped);
    bool ExtractMaterialTexture(MaterialUpload &materials, const std::string &logicalPath, std::vector<unsigned char> *bytes);
    int UploadBitmapResource(MaterialUpload &materials, const forevervalidator::experimental::PhysicsSandboxMaterialBitmap &bitmap, bool srgb, std::uint32_t mipSkip, bool nativeDxtRows = false);
    int UploadMaterialBitmap(MaterialUpload &materials, const forevervalidator::experimental::PhysicsSandboxMaterialBitmap &bitmap, bool srgb, std::uint32_t mipSkip, bool nativeDxtRows = false);
    // The bitmap's texture with the game's row order (its programs sample
    // native V): DDS_InvertY reverses a DDS image's rows on import, so a
    // block-compressed DDS is uploaded flipped and another DDS copied with
    // reversed rows; other images keep their upload. -1 for cubes, videos
    // and failures.
    int NativeRowsTexture(MaterialUpload &materials, const forevervalidator::experimental::PhysicsSandboxMaterialBitmap &bitmap);
    // Whether the bitmap's image is a DDS (DDS_InvertY applies).
    static bool NativeBitmapIsDds(const forevervalidator::experimental::PhysicsSandboxMaterialBitmap &bitmap);
    // A row-reversed copy of an uncompressed 2D texture (index into textures_).
    int NativeRowsCopy(vk::TextureId texture);
    // The same as a texture of its own (0: block-compressed or not 2D).
    vk::TextureId ReversedRowsTexture(vk::TextureId texture);
    // Replaces a bitmap's description by the mood skin's remap of it (false,
    // with the reason, when the remap cannot be read).
    bool ApplyMoodBitmapRemap(MaterialUpload &materials, forevervalidator::experimental::PhysicsSandboxMaterialBitmap &bitmap,
                              std::string *error);
    int UploadCubeBitmap(MaterialUpload &materials, const forevervalidator::experimental::PhysicsSandboxMaterialBitmap &bitmap);
    int UploadGeneratedNormalizationCube(MaterialUpload &materials, const forevervalidator::experimental::PhysicsSandboxMaterialBitmap &bitmap);
    int UploadGeneratedCubeInvHemi(MaterialUpload &materials, const forevervalidator::experimental::PhysicsSandboxMaterialBitmap &bitmap);
    // GenVolumeRotate (generator 23): the signed rotation volume.
    int UploadGeneratedVolumeRotate(MaterialUpload &materials, const forevervalidator::experimental::PhysicsSandboxMaterialBitmap &bitmap);
    int UploadGeneratedSpecularCube(MaterialUpload &materials, const forevervalidator::experimental::PhysicsSandboxMaterialBitmap &bitmap);
    int UploadGeneratedSpecularLut(MaterialUpload &materials, const forevervalidator::experimental::PhysicsSandboxMaterialBitmap &bitmap);
    void UploadVehicleBox();
    // The scene's diagnostics (scene/scene_diagnostics.cpp).
    void ReportInstanceSource();
    void ReportInstanceTable();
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
#ifdef FOREVERVIEWER_AUTHORED_SHADERS
    std::vector<std::array<std::int64_t, 4>> KeeperOrderKeys() const;
#endif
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
    // A candidate as a cascade draws it, but for its visibility and the
    // cascade's level tests; false when it draws nothing whatever the view.
    bool BuildShadowCaster(const ShadowCascadePass &pass, bool nativePackedShadowPass, std::uint32_t candidate,
                           ShadowCasterRecord &caster);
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
    std::string stageRawDumpPrefix_;
    void MarkRejectedBranches(const std::vector<std::uint8_t> &branchRejected,
                              std::vector<std::uint8_t> &instanceRejected) const;
    void UseMeshInput(vk::DrawState &state, const Mesh &mesh, std::uint64_t spriteFrame) const;
    void DrawMeshElements(const Mesh &mesh, std::uint32_t materialIndex, const vk::Constant &weightLocation,
                          float subVisualTimeSeconds, bool allowAnimation = true,
                          std::optional<float> *knownWeight = nullptr);
    void DrawShadowlessReceiverPass(vk::DrawState &ds,
                                    const forevervalidator::experimental::PhysicsSandboxRenderInstance &instance,
                                    const FrameContext &frame, const std::array<float, 12> &visualWorld);
    void DrawWithModel(ModelDraws &queue, const forevervalidator::experimental::PhysicsSandboxRenderInstance &instance,
                       const glm::mat4 &model, std::uint64_t spriteFrame, float subVisualTimeSeconds);
    // The frame's shadow cascades (shadows/shadow_cascades.cpp).
    ShadowCascades PlanShadowCascades(const FrameCamera &camera, const InstancePoses &poses,
                                      const InstanceVisibility &visibility, std::uint32_t activeVehicleLod,
                                      const forevervalidator::experimental::PhysicsSandboxCarState &car,
                                      const GhostCarPose &ghost);
    void DrawInstance(const forevervalidator::experimental::PhysicsSandboxRenderInstance &instance,
                      vk::DrawState &ds, const FrameContext &frame, bool predictGame = true);
    NativeCaptureLighting SetInstanceLights(vk::DrawState &ds,
                                            const forevervalidator::experimental::PhysicsSandboxRenderInstance &instance,
                                            const FrameContext &frame, std::size_t instanceIndex, const glm::mat4 &model,
                                            InstanceDynamics *dynamics, const glm::vec3 &worldCenter,
                                            const glm::vec3 &lightReference, const glm::vec3 &localHalfExtent,
                                            std::vector<LightCandidate> *selected = nullptr);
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
    // The world lights binned on a grid over the map.
    struct LightGrid {
        // A scene's lights in a grid of X and Z cells (see Draw).
        std::vector<std::uint32_t> starts;
        std::vector<std::uint32_t> indices;
        glm::vec2 origin{0.0f}, cellSize{1.0f};
        glm::ivec2 dimensions{0};
        const void *scene = nullptr;
        std::size_t count = 0u;
    };
    LightGrid lightGrid_;
    glm::ivec2 lightGridCell(const glm::vec2 &point) const {
        const glm::vec2 cell = glm::floor((point - lightGrid_.origin) / lightGrid_.cellSize);
        return glm::clamp(glm::ivec2(glm::clamp(cell, glm::vec2(-1.0f), glm::vec2(1.0e6f))), glm::ivec2(0),
                          lightGrid_.dimensions - 1);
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
                const std::size_t cell = static_cast<std::size_t>(z) * lightGrid_.dimensions.x + x;
                out.insert(out.end(), lightGrid_.indices.begin() + lightGrid_.starts[cell],
                           lightGrid_.indices.begin() + lightGrid_.starts[cell + 1u]);
            }
        }
        std::sort(out.begin(), out.end());
        out.erase(std::unique(out.begin(), out.end()), out.end());
        return true;
    }
    // The scene's instances by the list they join in every frame (see
    // Draw), the key they were made for, and the instances classified in
    // each frame.
    struct ClassifiedLists {
        using List = std::vector<const forevervalidator::experimental::PhysicsSandboxRenderInstance *>;
        List backgroundOpaque, backgroundTransparent, backgroundAdditive, backgroundAlphaAdditive;
        List clouds, water, transparent, alphaAdditive, additive, worldOpaque;
    };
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
    // The world's draw packets, kept while the scene and its stamps match.
    struct WorldPacketCache {
        // World draw packets by window, each by scene instance (see Draw's
        // drawInstancesAfter), for the scene they were captured in; the
        // window serial each instance was last drawn in.
        std::unordered_map<std::uint64_t, std::vector<WorldPacket>> packets;
        const void *scene = nullptr;
        std::vector<std::uint32_t> stamps;
        std::uint32_t serial = 0u;
        // The draw packets' per-window scratch (see Draw).
        std::vector<std::uint8_t> packetDraws;
        std::vector<std::pair<std::uint64_t, std::uint32_t>> packetWindowOrdinals;
    };
    WorldPacketCache packetCache_;
    // The scene's classified instance lists and the orders and keys they were made for.
    struct SceneLists {
        std::vector<std::uint32_t> opaqueCandidates;
        // Per scene: its vehicle instances and low-quality world sprites (see
        // Draw), and per material whether water captures can draw it.
        std::vector<std::uint32_t> vehicleInstances;
        std::vector<std::uint32_t> lowQualitySpriteInstances;
        std::vector<std::uint32_t> cloudInstances;
        std::vector<std::uint32_t> cloudSlots;
        std::vector<std::array<float, 12>> cloudPoses;
        const void *sceneListsScene = nullptr;
        std::size_t sceneListsCount = 0u;
        // The start line's logo (1) and road border (2) instances, by scene.
        std::vector<std::uint8_t> startLineParts;
        const void *startLineScene = nullptr;
        // Each instance's placed-block chain, and per chain the next position
        // while ordering a frame's opaque draws.
        std::vector<std::uint32_t> instanceChains;
        std::vector<std::uint32_t> chainPositions;
        // The last opaque list ordered, and its order.
        std::vector<const forevervalidator::experimental::PhysicsSandboxRenderInstance *>
                opaqueOrderInput;
        std::vector<const forevervalidator::experimental::PhysicsSandboxRenderInstance *>
                opaqueOrderOutput;
        ClassifiedLists classifiedLists;
        // Counts classifications of the scene's lists (classifiedLists_).
        std::uint64_t classifiedGeneration = 0u;
        // Counts UploadScene's scenes: caches made from a scene's instances and
        // materials are keyed on it.
        std::uint64_t sceneGeneration = 0u;
        DrawFrameLists drawFrameLists;
        // The water capture textures whose mips are still to be made (FlushWaterMips).
        std::vector<vk::TextureId> pendingWaterMips;
        std::uint64_t classifiedKey = 0u;
        std::vector<std::uint32_t> frameClassifiedInstances;
        // The world instances of the opaque, additive and alpha additive lists
        // that take the real-key queue without a native binding, and their key.
        ClassifiedLists::List realKeyUnbound;
        std::uint64_t realKeyUnboundKey = 0u;
        // Per instance, whether it is eligible for and selected into the frame's
        // real-key queue (kept to save the allocations).
        std::vector<std::uint8_t> mainRealEligible, mainRealSelected;
    };
    SceneLists lists_;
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
    // The directional shadows: cascade targets, the static map, caster records and the base selection's caches.
    struct ShadowState {
        std::array<std::uint32_t, ShadowCascadeCount> depthTextures{};
        // The frame's base cascade: world to its map's [0, 1] coordinates
        // (in-shader receivers sample it).
        glm::mat4 baseTextureProjection{1.0f};
        // A map that holds its clear and nothing drew to since (an inactive
        // cascade's: see Draw).
        std::array<bool, ShadowCascadeCount> cascadeCleared{};
        // The base cascade's static casters, kept while their inputs (the key)
        // stay the same; see Draw.
        std::uint32_t staticTexture = 0u;
        std::int32_t staticSize = 0;
        std::vector<std::uint32_t> staticKey;
        std::vector<std::uint32_t> casterCandidates;
        bool casterCandidatesReady = false;
        // The candidates are in drawing order (see Draw).
        bool casterCandidatesSorted = false;
        // The casters built from the candidates for the base cascade [0] and
        // for the PSSM cascades [1], with the inputs they were built from: kept
        // while those hold the same values (see Draw's buildCaster).
        // (Pointers into shadowCasterRecords_, in their order.)
        std::array<std::vector<const ShadowCasterRecord *>, 2> builtCasters;
        std::array<std::vector<std::uint32_t>, 2> builtKeys;
        // Per variant, every candidate's record but for the mip-level tests,
        // with the inputs it was built from (the built lists keep those the mip
        // levels pass).
        std::array<std::vector<ShadowCasterRecord>, 2> casterRecords;
        std::array<std::vector<std::uint32_t>, 2> recordKeys;
        std::array<ShadowRecordFilter, 2> recordFilters;
        std::array<std::uint64_t, 2> recordBuilds{};
        // The PSSM records' boxes for the cascades' prefilter (see Draw), for
        // the records build and light (direction, extra bias) made from.
        ShadowCasterPrefilter prefilter;
        // Per PSSM cascade and scene instance, the frame stamp of its native
        // plane sources found visible (see Draw).
        std::array<std::vector<std::uint32_t>, ShadowCascadeCount> sourceStamps;
        std::uint32_t sourceStamp = 0u;
        NativeWorldPlaneSourceLookup sourceLookup;
        // Per PSSM record, whether the frame's mip levels keep it, valid where
        // the stamp is the frame's (see Draw's pssmKept).
        std::vector<std::uint32_t> keptStamps;
        std::vector<std::uint8_t> kept;
        std::uint32_t keptStamp = 0u;
        std::uint64_t prefilterRecords = ~std::uint64_t(0);
        std::array<float, 4> prefilterLight{};
        // The built key the base cascade's non-static list was made for.
        std::vector<std::uint32_t> baseOthersKey;
        // The base built list split into its static casters and the others
        // (for the built key baseLists), and the static casters the base
        // cascade shows, with the inputs that decided it.
        std::vector<std::uint32_t> baseLists;
        std::vector<std::uint32_t> baseStaticAll;
        std::vector<std::uint32_t> baseOthers;
        std::vector<std::uint32_t> baseStaticShown;
        std::vector<std::uint32_t> baseStaticKey;
        // Per-frame results for the PSSM cascades' shared light view, valid
        // where the stamp equals the frame's.
        std::vector<NativeWorldVisualLocation> sharedLocations;
        // NativeCloudVisibility::Box values.
        std::vector<std::array<float, 6>> sharedLeafBoxes;
        std::vector<std::uint32_t> sharedLocationStamps;
        std::vector<std::uint32_t> sharedLeafStamps;
        std::uint32_t sharedStamp = 0u;
        // Base cascade raster matrices kept across frames while the key (light
        // view, volume, size, sun, bias) holds; valid where stamps match.
        std::vector<std::uint32_t> baseRasterKey;
        std::vector<std::array<float, 16>> baseRasters;
        std::vector<std::uint32_t> baseRasterStamps;
        std::uint32_t baseRasterStamp = 0u;
        // The base cascade's map is kept from frame to frame over the static
        // casters' copy (see Draw): whether it holds the copy and the last
        // frame's other casters, those of them that stay put (instances) and the
        // moving ones' rectangles. Per instance, its rectangle as of
        // shadowBaseRasterStamp_ (empty: none).
        bool baseKept = false;
        std::vector<std::uint32_t> baseStable;
        std::vector<std::array<std::int32_t, 4>> baseMoving;
        std::vector<std::array<std::int32_t, 4>> baseRects;
        std::vector<std::uint32_t> baseRectStamps;
        // Per instance, the base frame (shadowBaseFrame_) it last stayed put in.
        std::vector<std::uint32_t> baseSeen;
        std::uint32_t baseFrame = 0u;
        // Scratch: this frame's stable instances.
        std::vector<std::uint32_t> baseNextStable;
        ShadowBaseSelectionCache baseSelectionCache;
        // Counts the rebuilds of shadowBaseOthers_.
        std::uint64_t baseOthersGeneration = 0u;
        // Per variant, counts the changes of the built casters' list
        // (shadowBuiltCasters_), and the count shadowBaseOthers_ was made at.
        std::array<std::uint64_t, 2> builtListGenerations{};
        std::uint64_t baseOthersListGeneration = ~std::uint64_t(0);
    };
    ShadowState shadow_;
    // VehicleShadowPrograms (draw/programs.h).
    VehicleShadowPrograms vehicleShadowPrograms_;
    // Shadow and projector receivers: world boxes, eligible instances, cells and the scratch draws.
    struct ReceiverCache {
        // Vehicle shadow receivers' world boxes (the receiver loop's static
        // part); receiverWorldBoxReady_ marks the ones built so far.
        std::vector<NativeShadowBox> worldBoxes;
        std::vector<std::uint8_t> worldBoxReady;
        std::vector<std::uint8_t> eligible;
        std::vector<std::vector<std::pair<std::uint32_t, glm::mat4>>> hits;
        // The vehicle shadows' receivers and the contact shadow projector's.
        OpaqueCells cells;
        OpaqueCells projectorCells;
        std::vector<std::vector<ReceiverRangeHit>> rangeHits;
        // Whether an instance may receive the contact shadow projector, by scene.
        std::vector<std::uint8_t> projectorEligible;
        const void *projectorEligibleScene = nullptr;
        const void *worldBoxesScene = nullptr;
        // Scratch: a vehicle shadow's receiver slots, draws and vertex inputs.
        std::vector<std::uint32_t> slotWords;
        std::vector<VkDrawIndexedIndirectCommand> commands;
        std::vector<std::uint32_t> meshes;
    };
    ReceiverCache receivers_;
    // VehicleProjectorProgram (draw/programs.h).
    VehicleProjectorProgram vehicleProjectorProgram_;
    // LightFromMapProgram (draw/programs.h).
    LightFromMapProgram lightFromMapProgram_;
    // LampReflectionProgram (draw/programs.h).
    LampReflectionProgram lampReflectionProgram_;
    // CloudLightOccProgram (draw/programs.h).
    CloudLightOccProgram cloudLightOccProgram_;
    vk::SamplerDesc cloudAtlasSampler_;
    bool headlightPassActive_ = false;
    // The frame's headlight (its receivers draw their projector programs).
    std::optional<HeadlightPass> frameHeadlight_;
    // VehicleFlareProgram (draw/programs.h).
    VehicleFlareProgram vehicleFlareProgram_;
    // VehicleParticleProgram (draw/programs.h).
    VehicleParticleProgram vehicleParticleProgram_;
    // PostProgram (draw/programs.h).
    PostProgram postProgram_;
    // FogProgram (draw/programs.h).
    FogProgram fogProgram_;
    // VDepGutterProgram (draw/programs.h).
    VDepGutterProgram vdepGutterProgram_;
    // Writes the cleared depth over the whole target (where a stencil test
    // lets it): see the background lists in Draw.
    std::unique_ptr<vk::Program> depthResetProgram_;
    RacePathOverlay racePath_;
    RaceHologramOverlay raceHolograms_;
    MediaTriangles mediaTriangles_;
    // The last frame's camera and size.
    struct LastFrame {
        std::optional<glm::mat4> viewProjection;
        glm::vec2 size{0.0f};
        glm::vec3 eye{0.0f};
    };
    LastFrame lastFrame_;
    bool lowSunWithoutWorldShadows_ = false;
    // The vehicle shadows: their casters and targets.
    struct VehicleShadowState {
        // The scene's vehicle shadow casters (the first vehicle's), by scene.
        std::vector<std::uint32_t> casters;
        const void *castersScene = nullptr;
        std::size_t castersCount = 0u;
        vk::VertexInputState vertexInput;
        // The sun and up to three positional lights per caster.
        std::array<std::uint32_t, 4u> textures{};
        std::uint32_t scratchTexture = 0u;
        std::uint32_t distanceRampTexture = 0u;
        vk::TextureId depthTexture = 0u;
        // Which parts DrawVehicleShadows draws (see there).
        int sPart = 0;
    };
    VehicleShadowState vehicleShadow_;
    NativeDirectionalShadowBiasSettings directionalShadowBias_ =
            NativeDefaultDirectionalShadowBias({});
    // The race program's per-draw samplers by the GL texture unit its
    // draws bind their textures to (units below the shadow maps').
    struct WorldSamplerUnit {
        vk::Constant slot;
        std::uint32_t unit = 0u;
        bool cube = false;
    };
    static constexpr std::size_t WorldTextureUnitCount = 23u;
    std::vector<WorldSamplerUnit> worldSamplerUnits_;
    vk::Constant postBloomTextureSlot_;
    // The frame's render targets (presentation, scene, bloom, fog, Colors, depth blur) and their sizes.
    struct FrameTargets {
        // The image frames are presented from (headless and windowed): color and
        // depth/stencil, with GL's row order.
        vk::TextureId presentationColorTexture = 0u;
        vk::TextureId presentationDepthTexture = 0u;
        std::uint32_t depthBlurTexture = 0u;
        std::uint32_t fogTexture = 0u;
        std::uint32_t bloomTextures[2]{0u, 0u};
        std::uint32_t colorsTexture = 0u;
        std::uint32_t sceneColorTexture = 0u;
        std::uint32_t sceneDepthTexture = 0u;
        std::uint32_t backgroundDepthTexture = 0u;
        // The flares' depth when the cars' glass hides them (made when it does).
        std::uint32_t flareGlassDepthTexture = 0u;
        int frameTargetWidth = 0;
        int frameTargetHeight = 0;
        int bloomTargetWidth = 0;
        int bloomTargetHeight = 0;
    };
    FrameTargets targets_;
    // The VDep targets, their sizes and the gutter pass.
    struct VDepTargets {
        std::uint32_t colorTexture = 0u;
        std::uint32_t depthTexture = 0u;
        std::uint32_t gutterTexture = 0u;
        int targetWidth = 0;
        int targetHeight = 0;
        int requestedVDepTargetWidth = 0;
        int requestedVDepTargetHeight = 0;
        unsigned int cameraFlags = 0u;
        unsigned int gutterPassCount = 0u;
        std::array<std::uint16_t, 4u> visibleFilters{824u, 0u, 824u, 0u};
    };
    VDepTargets vdep_;
    // The clouds' light occlusion target and sort keys.
    struct CloudLightOccState {
        // Per cloud of the frame's light occlusion capture, its sprite sort keys.
        std::vector<std::vector<float>> sortKeys;
        vk::VertexInputState vertexInput;
        std::uint32_t texture = 0u;
        int targetSize = 256;
        float color[3]{0.0f, 0.0f, 0.0f};
    };
    CloudLightOccState cloudLightOcc_;
    // The Colors effect's tile and its ranges.
    struct ColorsTileState {
        std::array<float, 2> spatialScale{{0.0f, 0.0f}};
        // Legacy member name: the archived pair holds time divisors in seconds.
        std::array<float, 2> weightRange{{19.0f, 34.0f}};
        float weight = 1.0f;
        std::array<std::array<float, 2>, 4> channelRanges{{
                {{-0.3f, 0.3f}}, {{-0.08f, 0.08f}},
                {{-0.1f, 0.4f}}, {{0.0f, 0.0f}}}};
        std::uint32_t width = 0u;
        std::uint32_t height = 0u;
        std::vector<std::uint8_t> pixels;
    };
    ColorsTileState colorsTile_;
    forevervalidator::effects::GameInterfaceSceneFxArchive sceneFxArchive_;
    NativeSceneFxRuntime sceneFxRuntime_;
    std::optional<std::vector<std::uint32_t>> colorsMaterialDeviceWords_;
    // The depth of field target and its parameters.
    struct DepthOfFieldState {
        std::uint32_t texture = 0u;
        float focusDistance = 10.0f;
        float focalBlur = 3.0f;
        float maximumCoc = 6.0f;
        bool enabled = false;
    };
    DepthOfFieldState depthOfField_;
    // The water reflection and refraction targets and their sizes.
    struct WaterTargets {
        // The 1x1 clear-colour stand-ins for water reflections left out, by
        // RGBA8 colour.
        std::unordered_map<std::uint32_t, vk::TextureId> reflectionStandIns;
        std::unique_ptr<NativeWaterTargets> targets;
        std::vector<unsigned> supportedSamples;
        unsigned resolveState = 0u;
        std::unique_ptr<NativeWaterResolveProgram> resolve;
        std::unique_ptr<NativeTexturePost> texturePost;
        std::unique_ptr<NativeWaterStencil> stencil;
        bool geometry = false;
        float fogDayTime = 0.5f;
        // FogRender's standard shaders through the game's programs (26..31,
        // made on first use; those with a vertex program).
        std::array<std::shared_ptr<AuthoredStdGpuPass>, 6> fogPasses;
        bool fogPassesTried = false;
        int targetViewportWidth = 0;
        int targetViewportHeight = 0;
        int requestedWaterTargetWidth = 0;
        int requestedWaterTargetHeight = 0;
        // Counts frames for water capture amortization (see drawWaterCapture).
        std::uint64_t captureFrame = 0u;
    };
    WaterTargets water_;
    // The race HUD: its textures and the values it keeps from frame to frame.
    struct HudState {
        vk::VertexInputState vertexInput;
        std::uint32_t bottomTexture = 0u;
        std::uint32_t raceTimerTexture = 0u;
        std::uint32_t countdownTexture = 0u;
        std::uint32_t challengeTexture = 0u;
        // FrameMusicInfo's background (Bgs1) and icon (Icons64x64_1) atlases,
        // and whether the track's custom music is among the downloads.
        std::uint32_t bgs1Texture = 0u;
        std::uint32_t iconsTexture = 0u;
        bool musicInfo = false;
        std::uint32_t playerCardTexture = 0u;
        std::uint32_t playerCardSecondaryTexture = 0u;
        NativeLocalRaceCountdownCueState countdownCueState;
        bool countdownHistoryObserved = false;
        RaceHudDistanceAccumulator distance;
        RaceHudInputSpeedCache inputSpeed;
        float displayedDistanceSpeedTime = 0.0f;
        float displayedSpeed = 0.0f;
        std::optional<std::uint64_t> checkpointValueLatchMs;
        std::uint32_t presentationTimeMs = 0u;
        RaceHudSplitState split;
        std::optional<RaceHudComparison> comparison;
        bool enabled = true;
    };
    HudState hud_;
    // The race and presentation clocks the frames follow.
    struct RaceClock {
        std::uint64_t observedRaceTick = 0u;
        bool racePresentationReset = false;
        std::uint64_t observedRaceTimeMs = 0u;
        std::optional<double> animationClockSeconds;
        std::optional<float> presentationFrameDeltaSeconds;
        std::optional<double> presentationVehicleStateTimeMs;
        std::uint32_t scenePrestartDurationMs = 0u;
        FrameClock frameClock;
        bool observedFinish = false;
        std::uint32_t observedRespawnCount = 0u;
        std::uint32_t stuntsTimeLimitMs = 60000u;
    };
    RaceClock clock_;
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
    // The mood's lighting: sun, ambient, light generation, sky clouds and night switches.
    struct MoodLighting {
        float sunColor[3]{1.0f, 0.82f, 0.58f};
        float doubleSidedLightColor[3]{1.0f, 1.0f, 1.0f};
        float sunDirection[3]{-0.32f, 0.84f, 0.43f};
        bool directionalLightCastsShadows = true;
        // The mood's remapped time lies in (0.25, 0.75): in daylight the car's
        // projected sun shadow group is off at high shadow quality (005fe6d0).
        bool daytimeCarSunShadowOff = false;
        float ambientColor[3]{0.34f, 0.36f, 0.42f};
        forevervalidator::config::DecorationMoodAmbientSettings ambientSettings;
        float lightGenScaleTrans[4]{0.65f, 1.0f, 0.0f, 0.35f};
        float vehicleLightFromMapAdMapping[4]{1.0f, 1.0f, 0.0f, 0.0f};
        // The night permutation's RGB scale and translation (its RGB range).
        float vehicleLightFromMapRgbScaleTrans[2]{1.0f, 0.0f};
        float skyCloudsMin[3]{0.0f, 0.0f, 0.0f};
        float skyCloudsMax[3]{1.0f, 1.0f, 1.0f};
        bool vehicleRgbLightFromMap = false;
        bool isNight = false;
        bool vehicleNightLightsEnabled = false;
        bool vehicleRearRunningLightEnabled = false;
        bool directionalBodyEnabled = false;
        float directionalBodyHalfAngle = 0.0f;
        bool hasNativeSkyMaterial = false;
        bool skyHasColorTexture = false;
        forevervalidator::config::CloudFunction cloudFunction;
        bool pendingLightFromMapRgb = false;
        std::array<float, 4> pendingLightGenScaleTrans{};
    };
    MoodLighting mood_;
    void ResolveLightFromMapColors();
    // Light from map: the opaque cells and candidates it reads, its targets and the GPU reads in flight.
    struct LightFromMapState {
        // The light-from-map candidates' (lightFromMapCandidates_, for the key
        // they were made for).
        OpaqueCells cells;
        std::array<std::uintptr_t, 6> cellsKey{};
        std::vector<const forevervalidator::experimental::PhysicsSandboxRenderInstance *> candidateList;
        std::vector<std::uint32_t> tested;
        // The instances light-from-map rendering may draw (see
        // renderLightFromMap), for a scene and its lighting.
        std::vector<std::uint32_t> candidates;
        // Per candidate, whether this capture's column misses it.
        std::vector<std::uint32_t> inColumn;
        std::array<std::uintptr_t, 6> candidatesKey{};
        // The scene's LightFromMap atlas grid and object height range, and the
        // scene they were found for.
        std::uint32_t atlasGrid = 2u;
        std::array<float, 2u> objectYRange{0.05f, 5.0f};
        // Its bitmap's visible filters: the items' (tested, selected)
        // categories, then the shaders'.
        std::array<std::uint16_t, 4u> visibleFilters{0x0338u, 0u, 0x1338u, 0x1000u};
        std::uint64_t parametersScene = 0u;
        vk::VertexInputState mipVertexInput;
        std::uint32_t mipTexture = 0u;
        std::uint32_t colorTexture = 0u;
        std::uint32_t depthTexture = 0u;
        bool enabled = true;
        // The live capture's mip 5 is copied without waiting for the GPU and
        // converted into the colors above when they are first read.
        LightFromMapRead pendingRead;
        bool colorsPending = false;
        // In batched mode, light-from-map colors are read back without the CPU
        // waiting for the GPU: each capture of a frame (request 0 the live
        // capture, then the other poses' in order) takes the colors of the same
        // request's capture in the previous frame, two milliseconds old at five
        // hundred frames a second (waiting for this frame's only when there is
        // none). The atlas's live levels are saved and restored by GPU copies.
        // (Three slots: FOREVERVIEWER_LIGHT_FROM_MAP_LAG=2 reads the capture
        // of two frames before, done by then where a submission's round trip
        // is longer than a frame: browsers.)
        std::vector<std::array<LightFromMapRead, 3>> reads;
        std::uint64_t readFrame = 0u;
        std::uint32_t readRequest = 0u;
        std::uint32_t backupTexture = 0u;
        bool async = false;
    };
    LightFromMapState lightFromMap_;
    void RequestLightFromMapColors(std::uint32_t request, bool rgb, const std::array<float, 4> &scaleTrans);
    std::optional<VehicleParticleLightFromMapColors> ReadLightFromMapColors(std::uint32_t request);
    void ApplyWaterPresentation(
            forevervalidator::experimental::PhysicsSandboxStateView &state);
    // The world's packed position streams for instances whose vertices move.
    struct WorldPackedPositions {
        std::vector<bool> instances;
        std::uint32_t positionBuffer = 0u;
        // The packed positions' normals (same offsets), when every packed
        // position has one.
        std::uint32_t normalBuffer = 0u;
        // Their tangents and binormals (same offsets), likewise.
        std::uint32_t tangentBuffer = 0u, binormalBuffer = 0u;
        std::vector<std::size_t> positionOffsets;
        // Per instance, the box of its packed positions (center, half extent;
        // half[3] 1 when it has them), for GPU culling.
        std::vector<std::array<float, 8>> positionBoxes;
        std::vector<std::optional<NativeVisualTransform::Pose>> positionFrames;
        std::vector<std::array<float, 3>> spriteCenters;
        std::vector<std::size_t> spriteOffsets;
    };
    WorldPackedPositions worldPacked_;
    // The vpacker's packed objects as single draws of the game's programs
    // (each the merged visual of its source instances, as CHmsZoneVPacker
    // draws it): the members' vertices and prelight in one buffer each, in
    // member order (the packed streams' order), their indices rebased.
    struct PackedDrawGroups {
        struct Group {
            std::vector<std::uint32_t> members;
            std::uint32_t firstVertex = 0u;
            std::uint32_t firstIndex = 0u, indexCount = 0u;
            std::size_t prelightOffset = std::numeric_limits<std::size_t>::max();
            // The light-map coordinates with each member's atlas placement
            // applied (as ConvertPreLightVertexToTexel writes them), for
            // TEXCOORD lightUvIndex; drawn with the identity placement.
            std::size_t lightUvOffset = std::numeric_limits<std::size_t>::max();
            std::uint32_t lightUvIndex = 0u;
        };
        std::vector<Group> groups;
        std::vector<std::int32_t> instanceGroup;
        // Per group, the list it last drew in (claimed by the member that
        // draws it: lists draw from several threads).
        std::unique_ptr<std::atomic<std::uint64_t>[]> drawn;
        // Per group, the list in which every member draws (the merged draw
        // stands for them only then: members of other levels of detail, or
        // outside the list, leave the members to draw alone), and the
        // count behind it.
        std::vector<std::uint64_t> whole, counted;
        // (ChoosePackedDraws: the groups whose members it tests.)
        std::vector<std::uint32_t> candidates;
        // Per group, the member that draws it in the list (its first there).
        std::vector<std::uint32_t> leader;
        std::vector<std::uint32_t> count;
        std::uint32_t vertexBuffer = 0u, indexBuffer = 0u, prelightBuffer = 0u, lightUvBuffer = 0u;
        // Bumped per drawn list: a group draws once in each.
        std::uint64_t list = 0u;
    };
    PackedDrawGroups packedDraws_;
    // The turbo roulette's current colour (GetRouletteValue01's sample).
    std::array<float, 4> turboRouletteRgb_{0.0f, 0.0f, 0.0f, 1.0f};
    // The packed object of `instanceIndex` if it has one that draws whole in
    // visual coordinates `coordinates`, claimed for this list; `skip` when
    // another member drew or draws it.
    PackedDrawGroups::Group *ClaimPackedGroup(std::size_t instanceIndex, int coordinates, bool *skip);
    void BuildPackedDrawGroups();
    void DestroyPackedDrawGroups();
    std::vector<std::optional<NativeShadowPhysicalSource>> worldShadowPhysicalSources_;
    std::optional<NativeWorldPlaneCullScene> worldPlaneCullScene_;
    // Per instance of worldPlaneCullScene_, whether only outside objects
    // register it (see NativeWorldOutsideOnlySources).
    std::vector<std::uint8_t> worldOutsideOnlySources_;
    NativeWorldBaseFrameCache worldBaseFrameCache_;
    std::vector<Texture> textures_;
    // Whether index is a loaded texture of textures_.
    bool HasTexture(std::int32_t index) const;
    struct ParticleBitmapBinding {
        std::int32_t texture = -1;
        vk::SamplerDesc sampler;
        bool d3dIsotropicLod = false;
        float lodBias = 0.0f;
    };
    // The display settings from the system config (shadows, post effects, texture and geometry detail).
    struct DisplayOptions {
        bool directionalVehicleShadowProjectorEnabled = false;
        // Quality five: the sun's car volume only beside other car shadows.
        bool directionalVehicleShadowNeedsShadowRecords = false;
        bool worldShadowMapsEnabled = false;
        // The display's Z-clip mode is on: background items besides the sky
        // dome (the decoration's far-clip ground and sea planes) are drawn.
        bool farClipBackground = true;
        bool fullQuality = false;
        std::uint32_t directionalVehicleShadowLayerCount = 0u;
        bool positionalVehicleShadowProjectorsEnabled = false;
        bool vehicleContactShadowProjectorEnabled = false;
        bool positionalVehicleShadowFaded = false;
        std::uint32_t textureMipSkipCount = 0u;
        std::uint32_t anisotropicSampleCount = 1u;
        float treeMipScaleZ = 1.0f;
        // The local car's headlight projector (TmCarProjector not None).
        bool carProjector = true;
        bool postEffectsEnabled = false;
        bool colorsEffectsEnabled = false;
        bool bloomEnabled = false;
        std::uint32_t particleViewportShadowQuality = 0u;
    };
    DisplayOptions options_;
    // Borrowed graph pointers remain valid through the retained resource owner.
    std::shared_ptr<NativeWorldResources> nativeWorldResources_;
    std::uint32_t shaderFunctionAdapterTimeMs_ = 1u;
    std::optional<std::uint32_t> presentationAdapterTimeMs_;
    // Per material of the scene, what its draws use: textures, samplers, shaders, modes and facts.
    struct MaterialTables {
        // A material's textures (indices into textures_; -1: none).
        struct TextureIndices {
        std::int32_t diffuse = -1;
        std::int32_t normal = -1;
        std::int32_t specular = -1;
        std::int32_t selfIllum = -1;
        std::int32_t lighting = -1;
        std::int32_t fresnel = -1;
        std::int32_t reflection = -1;
        std::int32_t paraSphere = -1;
        std::int32_t cubeInvHemi = -1;
        std::int32_t normalizationCube = -1;
        std::int32_t blend2 = -1;
        std::int32_t blendMask = -1;
        std::int32_t stripe = -1;
        std::int32_t occlusion = -1;
        std::int32_t preLight = -1;
        std::int32_t mask = -1;
        std::int32_t dirt = -1;
        std::int32_t translucent = -1;
        std::int32_t skyHorizon = -1;
        };
        TextureIndices TexturesOf(std::size_t material) const {
            return {
                    textureIndices[material],
                    normalTextureIndices[material],
                    specularTextureIndices[material],
                    selfIllumTextureIndices[material],
                    lightingTextureIndices[material],
                    fresnelTextureIndices[material],
                    reflectionTextureIndices[material],
                    paraSphereTextureIndices[material],
                    cubeInvHemiTextureIndices[material],
                    normalizationCubeTextureIndices[material],
                    blend2TextureIndices[material],
                    blendMaskTextureIndices[material],
                    stripeTextureIndices[material],
                    occlusionTextureIndices[material],
                    preLightTextureIndices[material],
                    maskTextureIndices[material],
                    dirtTextureIndices[material],
                    translucentTextureIndices[material],
                    skyHorizonTextureIndices[material]};
        }
        std::vector<MaterialDrawFacts> drawFacts;
        // Per material: 1, point-filtered adverts; 2, authored shaders. Their
        // instances draw on the frame thread (see drawInstancesAfter).
        std::vector<std::uint8_t> drawsOnFrameThread;
        std::vector<bool> nativeTunnelReflection;
        std::vector<std::optional<std::array<float, 6u>>> tunnelReflectionXy;
        std::vector<std::int32_t> textureIndices;
        std::vector<std::int32_t> nativeDiffuseTextureIndices;
        std::vector<std::shared_ptr<AuthoredPreLight>> authoredPreLight;
        std::vector<std::shared_ptr<AuthoredTSelfI>> authoredTSelfI;
        std::vector<std::shared_ptr<AuthoredWorldPass>> authoredWorld;
        // Fixed-function materials drawn with their generated programs: the
        // pass, and per layer its texture and sampler.
        struct FixedLayer {
            // The bound texture (none: 0) and whether its rows are flipped
            // from the game's (a DDS uploaded in file row order).
            vk::TextureId texture = 0u;
            bool flippedRows = false;
            vk::SamplerDesc sampler{};
        };
        std::vector<std::shared_ptr<AuthoredFixedPass>> authoredFixed;
        std::vector<std::vector<FixedLayer>> authoredFixedLayers;
        // The start traffic lights' glow layer (its three states side by
        // side: along U, else along V), selected by the countdown.
        struct TrafficLightGlow {
            std::uint32_t layer = 0;
            bool horizontal = true;
            // Stadium's start sign: three frames in one column, from the
            // race control clock (its CFuncShaderLayerUV type 3).
            bool startSign = false;
        };
        std::vector<std::optional<TrafficLightGlow>> trafficLightGlows;
        // Programmable materials drawn with their own programs: per layer,
        // the native-row texture and sampler (empty: the PreLight/TSelfI
        // bindings).
        std::vector<std::vector<FixedLayer>> authoredWorldLayers;
        // Whether the material's programs were loaded with PreLightV=1 (their
        // COLOR0 is the generated vertex prelight, COLOR1 the mesh colour).
        std::vector<bool> authoredWorldPrelit;
        // The shadow receiver variant (deferred shadow mask, one map), and
        // whether the shader receives through its own shadow map instead
        // (not yet bound: such receivers keep the hand-written modes).
        std::vector<std::shared_ptr<AuthoredWorldPass>> authoredWorldShadow;
        // The receiver variant on a shadow map of its own (in-shader SoftShadow).
        std::vector<std::shared_ptr<AuthoredWorldPass>> authoredWorldOwnShadowPass;
        std::vector<bool> authoredWorldOwnShadow;
        // A prelit material's programs as loaded without PreLightV (the
        // shader of an object the packer gave no prelight: outside its cells)
        // (base; the receiver variants, deferred mask and own map, unmade).
        std::vector<std::array<std::shared_ptr<AuthoredWorldPass>, 3>> authoredWorldUnlit;
        // A shader's passes after its first (drawn after it, in order).
        std::vector<std::vector<std::shared_ptr<AuthoredWorldPass>>> authoredWorldExtraPasses;
        // The passes reloaded with Projector = 1 (a headlight's receivers):
        // of the base, the deferred-mask receiver and the own-map receiver.
        std::vector<std::array<std::shared_ptr<AuthoredWorldPass>, 3>> authoredWorldProjector;
        std::vector<std::vector<std::shared_ptr<AuthoredWorldPass>>> particleAuthoredPasses;
        // Fixed-function particle materials: the engine's generated programs.
        std::vector<std::shared_ptr<AuthoredFixedPass>> particleFixedPasses;
        std::vector<std::vector<ParticleBitmapBinding>> particleBitmapBindings;
        std::vector<CPlugShader *> nativeShaders;
        std::vector<std::array<CPlugBitmap *, 2u>> nativeWaterTargets;
        std::vector<std::array<vk::SamplerDesc, 2u>> authoredTSelfISamplers;
        std::vector<std::int32_t> normalTextureIndices;
        std::vector<std::int32_t> specularTextureIndices;
        std::vector<std::optional<vk::SamplerDesc>> generatedSpecularSamplers;
        // The sampler state of a material's EnvCubic keeper (mode 42 binds it
        // with the mood cube: Bay's CSpecL FCOut blocks sample at LOD bias +4
        // with point mips).
        std::vector<std::optional<vk::SamplerDesc>> environmentCubeSamplers;
        // A sky dome's Clouds layer function (CFuncShaderLayerUV type 4), which
        // the game evaluates every frame instead of the archived transform.
        std::vector<std::optional<NativeShaderUvType4Parameters>> skyCloudFunctions;
        std::vector<std::array<std::optional<vk::SamplerDesc>, 2u>> classicSamplers;
        std::vector<std::array<std::optional<vk::SamplerDesc>, 4u>> surfaceSamplers;
        std::vector<std::array<std::optional<vk::SamplerDesc>, 4u>> waterSamplers;
        std::vector<std::int32_t> selfIllumTextureIndices;
        std::vector<std::int32_t> lightingTextureIndices;
        std::vector<std::int32_t> fresnelTextureIndices;
        std::vector<std::int32_t> waterFogTextureIndices;
        std::vector<std::int32_t> waterFogAlphaTextureIndices;
        std::vector<std::optional<vk::SamplerDesc>> waterFogAlphaSamplers;
        std::vector<std::int32_t> reflectionTextureIndices;
        std::vector<std::int32_t> paraSphereTextureIndices;
        std::vector<std::int32_t> cubeInvHemiTextureIndices;
        std::vector<std::int32_t> normalizationCubeTextureIndices;
        std::vector<std::int32_t> blend2TextureIndices;
        std::vector<std::int32_t> blendMaskTextureIndices;
        std::vector<std::int32_t> stripeTextureIndices;
        std::vector<std::int32_t> occlusionTextureIndices;
        std::vector<std::int32_t> preLightTextureIndices;
        std::vector<std::int32_t> preLightUvIndices;
        std::vector<std::int32_t> maskTextureIndices;
        std::vector<std::int32_t> dirtTextureIndices;
        std::vector<std::int32_t> translucentTextureIndices;
        std::vector<std::int32_t> skyHorizonTextureIndices;
        std::vector<std::array<float, 6u>> skyGradientTransforms;
        std::vector<std::array<float, 6u>> skyCloudTransforms;
        std::vector<std::optional<
                forevervalidator::experimental::PhysicsSandboxShaderUvFunction>>
                cloudUvFunctions;
        std::vector<NativeShaderUvType4Cache> cloudUvCaches;
        std::vector<std::int32_t> modes;
        std::vector<bool> usesVisualProjection;
        std::vector<std::optional<NativeWorldRenderState>> nativeWorldStates;
        std::vector<std::optional<std::uint32_t>> effectiveShaderApplyFields;
        std::vector<std::optional<std::uint32_t>> preparedShaderRequirements;
        std::vector<NativeShadowShaderSelection> shadowShaders;
        std::vector<std::int32_t> shadowTextureIndices;
        std::vector<vk::SamplerDesc> shadowSamplers;
        std::vector<float> reflectionStrengths;
        std::vector<bool> usesVehicleSkin;
        std::vector<bool> doubleSided;
        std::vector<bool> hasPreLightGen;
        // Mode 13 drawn by TDiffG_SelfI CSpecL: SelfIllum added, no clouds or
        // shadow, the cube unscaled by the sun, alpha 0.
        std::vector<bool> selfIllumCSpecL;
        std::vector<bool> projectedSpecular;
        std::vector<bool> sunSpaceParaSphere;
        // The material's pixel program reads the deferred occlusion
        // (GbxAmbientOccMidGray).
        std::vector<bool> ambientOcclusion;
    };
    MaterialTables materials_;
    // (A data member: outside the FOREVERVIEWER_AUTHORED_SHADERS block, so that
    // every translation unit sees one layout.)
    // Per object, the built-ins of its game-program draws that do not change
    // from frame to frame (by pass, packing, bank, definition and usage).
    struct GameStaticValues {
        struct Entry {
            std::uint64_t key = 0u;
            std::uint8_t count = 0u;
            std::array<std::array<std::uint32_t, 4>, 4> words{};
        };
        std::vector<Entry> entries;
        // Its kept batched draws, by pass (see GameSlotAdd).
        std::shared_ptr<GameSlotEntries> slots;
        std::atomic_flag busy = ATOMIC_FLAG_INIT;
        GameStaticValues() = default;
        GameStaticValues(const GameStaticValues &) {}
        GameStaticValues &operator=(const GameStaticValues &) {
            entries.clear();
            slots.reset();
            return *this;
        }
        struct Lock {
            GameStaticValues &values;
            explicit Lock(GameStaticValues &owner) : values(owner) {
                while (values.busy.test_and_set(std::memory_order_acquire)) {}
            }
            ~Lock() { values.busy.clear(std::memory_order_release); }
        };
        bool Find(std::uint64_t key, std::array<std::uint32_t, 4> *words, std::size_t count);
        void Store(std::uint64_t key, const std::array<std::uint32_t, 4> *words, std::size_t count);
        static std::uint64_t Key(const void *pass, bool packed, const NativeAuthoredValueRequest &request);
    };
    std::vector<GameStaticValues> gameStaticValues_;
    // While a game window draws its instances the usual way: the window's
    // start state, which their kept draws' keys take (see GamePassKey).
    const vk::DrawState::Saved *gameKeyState_ = nullptr;
    // A game window's build: the packed choice its keys take (-1: the list's).
    int gamePackedKey_ = -1;
    // A game window chose the list's packed draws (DrawInstancesAfter does not).
    bool packedChosen_ = false;
    void ChoosePackedDraws(const FrameContext &frame,
                           const std::vector<const forevervalidator::experimental::PhysicsSandboxRenderInstance *> &instances);
#ifdef FOREVERVIEWER_AUTHORED_SHADERS
    // What a draw through the game's programs reads of its instance, mesh,
    // material and pass (DrawInstance fills it).
    struct GameDrawSetup {
        const forevervalidator::experimental::PhysicsSandboxRenderInstance *instance = nullptr;
        std::size_t instanceIndex = 0u;
        const forevervalidator::experimental::PhysicsSandboxRenderMaterial *material = nullptr;
        const forevervalidator::experimental::PhysicsSandboxRenderMesh *sourceMesh = nullptr;
        const Mesh *mesh = nullptr;
        NativeWorldAlphaState alphaTest{};
        bool authoredSprite = false, authoredVehicle = false, debugInstance = false, colorPassCamera = false,
             nativeRaster = false, nativeUnitVectorCompression = false, instanceReceivesShadows = false,
             useVehicleSkin = false, zeroOutputAlpha = false, nativeDrawFog = false, hasPreLightMapping = false;
        int visualCoordinates = 0;
        int nativeDiffuseIndex = -1;
        const std::optional<std::array<float, 6u>> *cloudUv = nullptr;
        std::array<float, 12> cloudWorld{}, visualModelView{};
        const std::array<float, 16> *instanceNativeProjection = nullptr;
        glm::mat4 instanceView{1.0f}, modelViewProjection{1.0f};
        std::uint32_t projectionRequirements = 0u;
        MaterialTables::TextureIndices textures{};
        std::array<float, 4> preLightMapping{};
        const std::vector<LightCandidate> *corpusLights = nullptr;
        vk::RingSpan spritePositions{}, spriteColors{}, spriteUvs{};
        TextureUnitBindings *units = nullptr;
        std::uint64_t splitStart = 0u;
        // Its draws may go in the draw state's batch (the fast path's).
        bool batchable = false;
    };
    // The trace's view of what kept a draw from the game's programs.
    struct GameDrawTrace {
        bool retained = false, prelightReady = false, shadowReady = false;
    };
    NativeWorldShaderInputs GameDrawInputs(const GameDrawSetup &setup, const FrameContext &frame,
                                           bool withoutLights = false) const;
    void GameFixedState(const GameDrawSetup &setup, const FrameContext &frame, NativeWorldFixedState &fixedState) const;
    std::array<float, 4> GameClipPlane(const GameDrawSetup &setup, const FrameContext &frame) const;
    bool DrawGameWorld(const GameDrawSetup &setup, vk::DrawState &ds, const FrameContext &frame, bool drawn,
                       GameDrawTrace *trace);
    bool DrawGamePrepass(const GameDrawSetup &setup, const FrameContext &frame);
    bool GameKeptPass(const FrameContext &frame, const forevervalidator::experimental::PhysicsSandboxRenderInstance &instance) const;
    void KeepGameDraws(GameStaticValues &kept, std::uint64_t passKey, std::uint64_t generation,
                       GameSlotRecorder &recorder, const GameDrawSetup &setup,
                       const forevervalidator::experimental::PhysicsSandboxRenderInstance &instance,
                       std::size_t instanceIndex, const FrameContext &frame, const glm::mat4 &model, bool capture);
    bool DrawGameInstanceFast(const forevervalidator::experimental::PhysicsSandboxRenderInstance &instance,
                              vk::DrawState &ds, const FrameContext &frame, std::size_t instanceIndex,
                              const glm::mat4 &model);
    // The visual's pose in the view (`coordinates`: GameDrawSetup's
    // visualCoordinates).
    std::array<float, 12> GameVisualModelView(const forevervalidator::experimental::PhysicsSandboxRenderInstance &instance,
                                              std::size_t instanceIndex, const glm::mat4 &model, const glm::mat4 &view,
                                              int coordinates, const FrameContext &frame) const;
    // The static poses GameVisualModelView composes the view with, innermost
    // last (false: a visual whose poses change, see GameVisualModelView).
    bool GameVisualChain(const forevervalidator::experimental::PhysicsSandboxRenderInstance &instance,
                         std::size_t instanceIndex, const glm::mat4 &model, int coordinates,
                         std::vector<std::array<float, 12>> &chain) const;
    std::uint64_t GamePassKey(vk::DrawState &ds, const FrameContext &frame, bool prepass, std::size_t instanceIndex) const;
    std::array<std::array<float, 4>, 4> OwnShadowRows(const std::array<float, 12> &cloudWorld) const;
    std::optional<std::array<glm::vec4, 2>> VehicleLightFromMapRows(const FrameContext &frame) const;
    // The same rows in the car's own frame (any car's of the local car's model).
    std::optional<std::array<glm::vec4, 2>> VehicleLightFromMapLocalRows(const FrameContext &frame) const;
    void NoteCrowdDraw(struct CrowdCapture &capture, const NativeWorldShaderInputs &in, const GameDrawSetup &setup,
                       const FrameContext &frame, bool maskReceiver, bool ownReceiver) const;
    bool MeshTweens(const Mesh &mesh, std::uint32_t materialIndex) const;
    std::int32_t TweenShift(const struct GameSlotEntry &entry,
                            const forevervalidator::experimental::PhysicsSandboxRenderInstance &instance,
                            const FrameContext &frame) const;
    // The passes whose draws merge packed objects (see ChoosePackedDraws).
    void PackedMerges(const FrameContext &frame, bool &prepassMerges, bool &colourMerges, bool &captureMerges) const;
    int ReplayKeptGame(GameStaticValues &kept, std::uint64_t passKey,
                       const forevervalidator::experimental::PhysicsSandboxRenderInstance &instance,
                       const FrameContext &frame, std::size_t instanceIndex, const glm::mat4 &model, bool capture);
    bool DrawKeptGameInstance(const forevervalidator::experimental::PhysicsSandboxRenderInstance &instance,
                              vk::DrawState &ds, const FrameContext &frame, std::size_t instanceIndex);
    // An instance's kept draws' per-frame built-ins, each add's into the
    // words `wordsFor` gives it (false: one could not be made).
    // The values a game window's draw gives the GPU (GameValuesGpu): the
    // window's views and projections by requirement, the draw's poses and
    // its slot words' place in their arena.
    struct GameValuesEmit {
        GameValuesGpu *gpu = nullptr;
        // Per requirement (`requirements`): its view and projection.
        const std::uint32_t *requirements = nullptr, *views = nullptr, *projections = nullptr;
        // Per requirement: its GbxZBufferScale (140) entry; per requirement
        // and mask size (`maskSizes`): its mask entries.
        const std::uint32_t *constants = nullptr, *masks = nullptr;
        const std::array<std::uint32_t, 2> *maskSizes = nullptr;
        std::size_t count = 0u, maskCount = 0u;
        // The draw's cloud UV entry (~0u: none; its poses then hold its
        // generated rows after its chain).
        std::uint32_t cloud = ~0u;
        VkDeviceAddress poses = 0u;
        std::uint32_t chain = 0u;
        const std::byte *arenaData = nullptr;
        VkDeviceAddress arenaAddress = 0u;
    };
    bool ComputeKeptValues(const struct GameSlotEntry &entry,
                           const forevervalidator::experimental::PhysicsSandboxRenderInstance &instance,
                           const FrameContext &frame, std::size_t instanceIndex, const glm::mat4 &model, bool capture,
                           FunctionRef<std::uint32_t *(std::size_t)> wordsFor, const GameValuesEmit *emit = nullptr);
    // Draws an instance's kept batched draws of this pass again (false:
    // a per-frame value could not be made; nothing drew).
    bool ReplayGameSlots(const struct GameSlotEntry &entry,
                         const forevervalidator::experimental::PhysicsSandboxRenderInstance &instance,
                         const FrameContext &frame, std::size_t instanceIndex, const glm::mat4 &model, bool capture,
                         bool verify = false);
#endif
    // DrawInstance's samplers (draw/instance_draw.cpp).
    void SetInstanceSamplers(vk::DrawState &ds, const FrameContext &frame, TextureUnitBindings &units,
                             const forevervalidator::experimental::PhysicsSandboxRenderInstance &instance,
                             const forevervalidator::experimental::PhysicsSandboxRenderMaterial &instanceMaterial,
                             const MaterialTables::TextureIndices &textures, int materialMode, bool nativeWarpLighting,
                             bool nativeStartLogo, bool nativeRoadMain, bool transparent);
    // The deferred pre-pass: its targets, image space effects and quad.
    struct DeferredTargets {
        // The deferred image-space pre-pass (DeferedShadow_RenderImageSpace):
        // the opaque world draws again into the linear-depth and face-normal
        // targets, world.frag's uDeferredPrepass forced to 1.
        bool imageSpace = false;
        vk::DrawState::DepthOnlyRule depthRule;
        vk::TextureId depthTexture = 0u;        vk::TextureId normalTexture = 0u;        vk::TextureId depthStencil = 0u;
        vk::TextureId shadowTextures[2]{0u, 0u};        vk::TextureId randomTexture = 0u;        // Top-row copies of the pre-pass targets (the native chain's storage).
        vk::TextureId depthTopTexture = 0u;
        vk::TextureId normalTopTexture = 0u;
        std::unique_ptr<class NativeDeferredEffectsRenderer> effects;
        std::uint32_t quadBuffer = 0u;
        vk::VertexInputState quadInput;
        // The light mask holds the main view's image-space chain this frame.
        bool maskReady = false;
        // The deferred pre-pass draws (authored native paths stand aside).
        bool prepassActive = false;
        // The game's pre-pass programs: GeomToDepth and GeomToFaceNormalInC,
        // each plain and _Alpha01 (index = 2 * normals + alpha). While a
        // pass draws through them, its kind: 1 depth, 2 face normals.
        std::array<std::shared_ptr<AuthoredStdGpuPass>, 4> stdGpu;
        bool stdGpuTried = false;
        std::uint32_t stdGpuMode = 0u;
    };
    DeferredTargets deferred_;
    // The vehicle flares' vertex inputs, texture and states.
    struct VehicleFlareResources {
        vk::VertexInputState vertexInput;
        std::uint32_t vertexBuffer = 0u;
        std::uint32_t texture = 0u;
        vk::VertexInputState occlusionVertexInput;
        std::vector<VehicleFlareState> states;
    };
    VehicleFlareResources vehicleFlare_;
    // The lens flares' pass through the game's generated programs.
    std::shared_ptr<AuthoredStdGpuPass> flarePass_;
    bool flarePassTried_ = false;
    // The directional (sun) flare and its delayed camera positions.
    struct DirectionalFlareState {
        bool enabled = false;
        float halfAngle = 0.0f;
        float parameter = 0.0f;
        VehicleFlareState state;
        std::optional<std::uint64_t> presentationTimeMs;
        std::vector<DirectionalFlareCameraPositionSample>
                cameraPositionHistory;
        std::uint32_t cameraDelayMs = 0u;
    };
    DirectionalFlareState directionalFlare_;
    // The vehicle particles: their emitters' schedules, the live particles, their random states and lighting.
    struct VehicleParticleState {
        vk::VertexInputState vertexInput;
        std::uint32_t vertexBuffer = 0u;
        vk::SamplerDesc clampSampler;
        vk::SamplerDesc lineSampler;
        std::uint32_t quality = 0u;
        std::uint32_t randomState = 1u;
        std::uint32_t initialRandomState = 1u;
        // The falling leaves (scene_->leaves) as CSceneMobilLeaves keeps them:
        // its leaves, its emitters' leaf counts and the quads it last made.
        struct FallingLeaf {
            std::int32_t emitter = -1;
            float spinPhase = 0.0f;
            std::array<float, 3> base{};
            std::int64_t deathMs = 0;
            float size = 0.0f;
            float spinRateA = 0.0f;
            float spinRateB = 0.0f;
            float fallSpeed = 0.0f;
            float swingFrequency = 0.0f;
            float swingRadius = 0.0f;
        };
        struct FallingLeaves {
            std::vector<FallingLeaf> leaves;
            std::vector<std::uint32_t> emitterCounts;
            std::vector<std::uint32_t> visibleEmitters;
            struct Vertex {
                glm::vec3 position;
                glm::vec2 uv;
                glm::vec4 color;
                glm::vec3 normal;
            };
            std::vector<Vertex> vertices;
        };
        std::vector<FallingLeaves> fallingLeaves;
        // The game updates the leaves once per scene render of each drawn
        // frame (its own and each water texture render), after the frame's
        // births, on its millisecond clock (see RunFallingLeafUpdates).
        struct FallingLeafFrame {
            std::uint64_t frame = 0u;          // the drawn frame
            std::uint64_t birthsFrame = ~0ull; // the frame whose births ran
            std::uint64_t wantedFrame = ~0ull; // the frame whose count is known
            std::uint64_t doneFrame = ~0ull;
            std::uint32_t updates = 0u;
            std::int64_t nowMs = 0;
            glm::vec3 right{1.0f, 0.0f, 0.0f}, up{0.0f, 1.0f, 0.0f}, position{0.0f};
            // Each water texture's surfaces seen in the previous frame's main
            // view (the game renders a water texture the frame after).
            std::vector<std::pair<const void *, bool>> waterSeen;
        } fallingLeafFrame;
        // The main view's width over height (the leaves' visibility box).
        float viewAspect = 16.0f / 9.0f;
        // The frame's main camera: its GL view-projection, view and native
        // projection (a fixed-function pass drawn with that camera takes the
        // game's camera rows, as the world's draws do).
        struct MainCamera {
            glm::mat4 viewProjection{1.0f}, view{1.0f};
            std::array<float, 16> nativeProjection{};
        } mainCamera;
        std::vector<VehicleParticleRandomBirthState>
                randomStatesBeforeBirth;
        std::vector<std::pair<std::uint64_t, std::uint32_t>>
                randomBirthStateOverrides;
        std::optional<VehicleParticleLightFromMapColors>
                lightFromMapColors;
        std::optional<VehicleParticleLightFromMapColors>
                cachedEmitterLightFromMapColors;
        std::optional<VehicleParticleLightFromMapColors>
                publishedCachedEmitterLightFromMapColors;
        bool lightFromMapColorsOverridden = false;
        bool lightingPrepared = false;
        VehicleParticlePresentationTimeline timeline;
        std::size_t preparedDrawCount = 0u;
        std::uint32_t waterSplashEventCounter = 1u;
        bool waterSplashEventInitialized = false;
        std::array<float, 16u> previousGhostTransform{};
        bool previousGhostTransformValid = false;
        std::vector<std::size_t> spriteSortOrder;
        std::vector<std::vector<float>> emissionAccumulators;
        std::vector<std::vector<std::array<float, 3u>>>
                emitterLastPositions;
        std::vector<std::vector<std::uint64_t>>
                emitterLastEmissionTimes;
        std::vector<std::vector<NativeVehicleParticleEmitterScheduleState>>
                emitterScheduleStates;
        std::vector<std::vector<std::uint32_t>> groupNextSlots;
        std::vector<std::uint64_t> groupBirthSequences;
        std::vector<std::uint64_t> emitterBirthSequences;
        std::vector<VehicleParticle> priorPreparedParticles;
        std::optional<std::uint64_t>
                priorPreparedPresentationTimeMs;
        std::vector<VehicleParticle> particles;
        std::uint64_t birthSequence = 0u;
    };
    VehicleParticleState vehicleParticle_;
    StaticSolidArchiveControlModel raceHudControlModel_;
    std::array<float, 2> raceHudMasterTextScale_{{1.0f, 1.0f}};
    std::vector<Overlay> overlays_;
    std::optional<glm::vec3> overlayCar_;  // the race car as this frame draws it (anchored overlays)
    std::optional<MediaEffects> mediaEffects_;
    HudParts hudParts_;
    struct OverlayImage { std::uint32_t texture = 0u, width = 0u, height = 0u; };
    std::unordered_map<std::uint32_t, OverlayImage> overlayImages_;
    std::uint32_t nextOverlayImage_ = 1u;
    std::vector<std::array<float, 4>> preLightMappings_;
    std::uint32_t cloudFileGenKind_ = ~0u;
    // The scene's own textures: sky, flares, environment cubes, vehicle skin, HUD fonts and medals, clouds and projectors.
    struct SceneTextures {
        std::uint32_t skyTexture = 0u;
        std::uint32_t skyCeilingTexture = 0u;
        std::uint32_t skyColorTexture = 0u;
        std::uint32_t sunFlareTexture = 0u;
        std::uint32_t moonFlareTexture = 0u;
        std::uint32_t defaultFlareTexture = 0u;
        std::uint32_t environmentTexture = 0u;
        // environmentTexture_'s levels from 3 on (see CopyCubeLevels).
        std::uint32_t environmentTextureFromLevel3 = 0u;
        std::uint32_t softEnvironmentTexture = 0u;
        std::uint32_t materialEnvironmentTexture = 0u;
        std::uint32_t ambientCubeTexture = 0u;
        std::uint32_t vehicleSkinTexture = 0u;
        // The skin in the game's (DDS_InvertY) rows, for the game's programs.
        std::uint32_t vehicleSkinNativeTexture = 0u;
        std::vector<std::uint32_t> unitedFontTextures;
        std::uint32_t ledFontTexture = 0u;
        std::uint32_t silverMedalTexture = 0u;
        std::uint32_t goldMedalTexture = 0u;
        std::uint32_t authorMedalTexture = 0u;
        std::uint32_t avatarTexture = 0u;
        std::uint32_t vehicleProjectorTexture = 0u;
        // The headlight projector's bitmap (0: the scene has none), and whether
        // the draws now made are its pass.
        std::uint32_t headlightTexture = 0u;
        std::uint32_t cloudTexture = 0u;
        std::uint32_t nativeCloudTexture = 0u;
        std::uint32_t vehicleCloudTexture = 0u;
    };
    SceneTextures sceneTextures_;
    // The light map: its texture, cache, bake settings and background bake.
    struct LightMapState {
        std::filesystem::path cachePath;
        std::uint32_t bakeThreadCount = 0u;
        float shadowExtentScale = 1.0f;
        bool bakeInBackground = false;
        std::unique_ptr<LightMapBakeJob> bakeJob;
        std::uint32_t atlasLimit = 0u;
        bool texturePackedAd = false;
        std::uint32_t texture = 0u;
    };
    LightMapState lightMap_;
    // A world instance casts by its tree's caster bit, or as a member of a
    // vpacker merge (the merged TreePacked node keeps the default caster
    // flag).
    bool CastsShadows(const forevervalidator::experimental::PhysicsSandboxRenderInstance &instance) const {
        const std::size_t index = static_cast<std::size_t>(&instance - scene_->instances.data());
        return instance.castsShadows ||
                (index < worldPacked_.instances.size() && worldPacked_.instances[index]);
    }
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
    // A main opaque window's master in its order (its tests read in turn):
    // per entry its scene index and frustum box, for `version`.
    struct OpaqueTestRecords {
        struct Record {
            std::uint32_t scene = 0u;
            InstanceFrustumBox box;
        };
        std::vector<Record> records;
        const void *master = nullptr;
        std::uint64_t version = ~std::uint64_t(0);
        std::size_t size = 0u;
    };
    OpaqueTestRecords deferredTestRecords_, mainTestRecords_, alphaTestTestRecords_;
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
        // The window's game program draws recorded once (see GameWindow),
        // per start key.
        std::vector<std::pair<std::uint64_t, std::shared_ptr<GameWindow>>> games;
    };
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
        // The master's cull entries and their mip bindings, in its order
        // (read in turn by its tests; a vehicle part's: the frame's).
        std::vector<NativeWaterCaptureCullEntry> entries;
        std::vector<NativeWaterCaptureMipBinding> mips;
    };
    // The main pass's additive window: its window, GPU writer, master list
    // and the key and version it was made for.
    struct ResidentAdditive {
        ResidentMain window;
        std::unique_ptr<vk::ResidentCommands> commands;
        std::vector<const forevervalidator::experimental::PhysicsSandboxRenderInstance *> master;
        std::uint64_t masterKey = ~std::uint64_t(0), masterVersion = 0u;
    };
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
    bool DrawFlareQuad(vk::DrawState &ds, const FrameContext &context, std::uint32_t texture, const glm::vec3 &center,
                       const glm::vec3 &right, const glm::vec3 &up, float size, const glm::vec3 &color,
                       const glm::mat4 &viewProjection, const glm::vec3 &eye);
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
    struct ResidentWindowRun;
    // The packed objects' choice for a game window's visible instances (as
    // ChoosePackedDraws over them, each group on the workers).
    void ChooseWindowPackedDraws(const FrameContext &frame, ResidentWindowRun &win, GameWindow &window);
    // A resident window drawn by its game window (renderer_game_window.cpp):
    // false when it does not apply (the window then draws the usual way).
    bool DrawGameWindow(ResidentWindowRun &win);
    bool BuildGameWindow(ResidentWindowRun &win, GameWindow &window, const vk::DrawState::Saved &start, bool prepass,
                         bool unordered, bool extend);
    bool RecordGameWindowLog(ResidentWindowRun &win, GameWindow &window, std::uint32_t slot);
    // The game windows' passes whose layers move with time, brought to the
    // frame's time on a thread of their own from when it is set
    // (UpdateShaderFunctions) until the frame's end (FinishTimedUpdates).
    struct TimedUpdates;
    struct TimedUpdatesDeleter {
        void operator()(TimedUpdates *updates) const;
    };
    std::unique_ptr<TimedUpdates, TimedUpdatesDeleter> timedUpdates_;
    // The game windows' per-frame values made by the GPU (see GameValuesGpu).
    std::unique_ptr<GameValuesGpu> gameValues_;
    // The game windows' kept commands' pool (frame thread).
    VkCommandPool gameWindowPool_ = VK_NULL_HANDLE;
    std::uint64_t gameWindowPoolEpoch_ = 1u;  // (a kept command buffer's pool, by its epoch)
    void RetireGameWindowCommands(VkCommandBuffer commands, std::uint64_t epoch);
    // Counts game window draws (their least recently used is replaced).
    std::uint64_t gameWindowUses_ = 0u;
    void NoteTimedPasses(const GameWindow &window);
    void StartTimedUpdates();
    void FinishTimedUpdates();
    // (FOREVERVIEWER_TRACE_DRAW_LISTS, once a frame.)
    void ReportDrawListSites();
    void ReportGameValueCounts();
    // Before a pass that draws game windows: their values' dispatch
    // (GameValuesGpu::Reserve), when no pass is open.
    void ReserveGameValues();
    // Instances per slice of the parallel visibility tests.
    static constexpr std::size_t VisibleChunk = 2048u;
    using InstanceTest = FunctionRef<bool(const forevervalidator::experimental::PhysicsSandboxRenderInstance &)>;
    // A window's visibility test by master index (in place of its instance
    // test: data kept in the master's order).
    using IndexTest = FunctionRef<bool(std::size_t)>;
    void DrawResidentWindow(ResidentWindowRun &win);
    // DrawResidentWindow's steps.
    void StartResidentWindow(ResidentWindowRun &win);
    void ResetResidentRecordings(ResidentWindowRun &win);
    void CheckResidentVerification(ResidentWindowRun &win);
    void RecordResidentRanges(ResidentWindowRun &win);
    void VerifyResidentWindow(ResidentWindowRun &win);
    void PrepareResidentRangeCommands(ResidentWindowRun &win);
    void DrawResidentBundles(ResidentWindowRun &win);
    void DrawResidentRanges(ResidentWindowRun &win);
    void ProfileResidentWindow(ResidentWindowRun &win);
    std::uint8_t ResidentExactKept(ResidentWindowRun &win, std::size_t index);
    void TakeResidentState(ResidentWindowRun &win);
    vk::Pass & BeginResidentWork(ResidentWindowRun &win);
    void RestartResidentMain(ResidentWindowRun &win);
    void DrawResidentInOrder(ResidentWindowRun &win);
    std::size_t ResidentPacketScene(ResidentWindowRun &win, std::size_t index);
    void MakeResidentBoxes(ResidentWindowRun &win);
    std::size_t ResidentEyePoseWords(ResidentWindowRun &win, std::size_t index);
    void WriteResidentEyePoses(ResidentWindowRun &win, std::size_t index, std::uint32_t *out);
    std::array<std::uint32_t, 3> ResidentSpanKey(ResidentWindowRun &win, std::size_t index);
    bool ResidentCandidate(ResidentWindowRun &win, std::size_t index);
    void MarkResidentUnfit(ResidentWindowRun &win, std::size_t index);
    void MarkResidentKeyUnfit(ResidentWindowRun &win, std::size_t key);
    bool ResidentRecordable(ResidentWindowRun &win, const WorldPacket &packet);
    bool ResidentDrawsNothing(ResidentWindowRun &win, std::size_t index);
    bool ResidentToCapture(ResidentWindowRun &win, std::size_t index);
    bool ResidentRangeCovered(ResidentWindowRun &win, std::size_t range);
    bool RecordResidentRange(ResidentWindowRun &win, std::size_t range);
    void WriteResidentSpanValues(const vk::ResidentWindow &window, std::uint32_t slot, const vk::ResidentRecording::Span &span, const ResidentSpanValues &values);
    static void ResidentSpanValuesOf(const WorldDynamicValues &values, ResidentSpanValues &out);
    void ResidentInstanceDynamics(ResidentWindowRun &win, std::size_t index, WorldDynamicValues &values);
    const forevervalidator::experimental::PhysicsSandboxRenderInstance * ResidentLastBefore(ResidentWindowRun &win, std::size_t end);
    void DrawResidentOrdered(ResidentWindowRun &win, vk::Recorder &segment, std::uint32_t index);
    void DrawResidentMain(ResidentWindowFrame &frame, ResidentMain &resident, vk::DrawState &main,
                          std::uint64_t masterVersion, vk::ResidentCommands *commands, bool testsOnGpu,
                          const std::vector<const forevervalidator::experimental::PhysicsSandboxRenderInstance *> &master,
                          InstanceTest visible, InstanceTest visibleButBox, InstanceTest boxed, bool fencesCulled,
                          const std::array<glm::vec4, 6u> *planes, const std::vector<std::uint8_t> *planeVisibility,
                          const std::vector<std::uint8_t> *branchRejected,
                          const std::vector<std::uint32_t> *order = nullptr, const IndexTest *visibleAt = nullptr);
    // The main pass's stages (passes/main_pass.cpp).
    void DrawOpaqueWorld(vk::DrawState &ds, const FrameContext &frame, ResidentWindowFrame &residentFrame,
                         MainViewCulling &mainCulling, const ShadowCascades &shadowCascades, bool fullQuality,
                         bool reorderBackground);
    // The main view's opaque instance tests (the main windows' and the
    // deferred pre-pass's), with their memo in MainViewCulling.
    struct MainOpaqueTests;
    // The alpha-tested part of the main opaque window, drawn after the
    // vehicle marks; its pixels set this stencil bit (for marks drawn
    // after it, which avoid them).
    static constexpr std::uint32_t AlphaTestedOpaqueStencilBit = 2u;
    bool MaterialDrawsAlphaTested(std::uint32_t material) const;
    void DrawAlphaTestedOpaque(vk::DrawState &ds, const FrameContext &frame, ResidentWindowFrame &residentFrame,
                               MainViewCulling &mainCulling);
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
    // Resident drawing: the GPU-built command lists of the main view, VDep and deferred pre-pass, their masters and sorted orders.
    struct ResidentDrawing {
        // The main pass's opaque instances (see Draw), kept while the
        // classification gives the same list.
        std::vector<const forevervalidator::experimental::PhysicsSandboxRenderInstance *> mainOpaqueInput;
        std::vector<const forevervalidator::experimental::PhysicsSandboxRenderInstance *> mainOpaqueMaster;
        // Counts rebuilds of mainOpaqueMaster_.
        std::uint64_t mainOpaqueVersion = 0u;
        // mainOpaqueMaster in the game's two parts: the instances without
        // alpha test (the main window's), drawn before the vehicle marks,
        // and those with it (mainAlphaTest's), drawn after them.
        std::vector<const forevervalidator::experimental::PhysicsSandboxRenderInstance *> mainSolidMaster, mainAlphaTestMaster;
        ResidentMain main;
        ResidentMain mainAlphaTest;
        // The vdep capture's window: its master list (the opaque instances its
        // filters keep, in order), for the classification and filters it was
        // made for, and its version.
        ResidentMain vdep;
        // The deferred pre-pass's window: the main opaque instances its queues
        // take, recorded under the pre-pass rule only.
        ResidentMain deferred;
        // The game pre-pass programs' windows (depth, then face normals).
        std::array<ResidentMain, 2> deferredGame;
        std::vector<const forevervalidator::experimental::PhysicsSandboxRenderInstance *> deferredMaster;
        std::uint64_t deferredMasterVersion = 0u;
        std::uint64_t deferredMasterSource = ~std::uint64_t{0};
        std::vector<const forevervalidator::experimental::PhysicsSandboxRenderInstance *> vdepMaster;
        std::array<std::uint64_t, 5> vdepMasterKey{};
        std::uint64_t vdepMasterVersion = 0u;
        std::unique_ptr<vk::ResidentCommands> commands, vdepCommands, deferredCommands;
        std::map<std::uint64_t, std::unique_ptr<ResidentCapture>> captures;
        ResidentAdditive additive;
        // The sorted transparent list's window (the scene's classified list,
        // drawn in each frame's order): its master index of each scene
        // instance (~0u: drawn by its code), the frame's order.
        ResidentAdditive sorted;
        std::vector<std::uint32_t> sortedMasterIndex;
        std::vector<std::uint32_t> sortedOrder;
        std::vector<std::uint8_t> sortedDrawn;
        ResidentChoice choice;
    };
    ResidentDrawing resident_;
    // Notes a failure of a resident window (`what`); a few turn them off.
    void NoteResidentFailure(const char *what);
    // Culling for the off-screen captures (water, VDep): candidates, entries and packets.
    struct CaptureCull {
        std::vector<std::uint8_t> drawableMaterials;
        // Per scene: the water captures' instance tests, packed (built at the
        // first capture; see native_water_capture_cull.h), with the bindings
        // they read and each material's shader-visible id.
        std::vector<NativeWaterCaptureCullEntry> cullEntries;
        // The vehicle parts among them with mesh bounds: instance and local box
        // (center, half extents), placed by the frame's model before captures.
        std::vector<std::pair<std::uint32_t, std::array<float, 6>>> vehicleParts;
        std::vector<NativeWaterCaptureMipBinding> cullMips;
        std::vector<std::uint32_t> cullShaderVisibleIds;
        // A list's instances after those a capture's resident window draws.
        std::vector<const forevervalidator::experimental::PhysicsSandboxRenderInstance *> tail;
        // Counts captures and drops of the resident main window's packets.
        std::atomic<std::uint64_t> packetCaptures{0u};
        // Water captures: per list and pass, the list's indices passing the
        // pass's fixed tests.
        const void *candidatesScene = nullptr;
        std::uint64_t cullVersion = 0u;
        std::unordered_map<std::uint64_t, std::vector<std::uint32_t>> candidates;
    };
    CaptureCull capture_;
    // The main state's values before the occluder pre-pass, taken back after.
    std::unique_ptr<vk::DrawState> occluderStart_;
    // The thread recording the off-scene passes and its draw states.
    struct OffSceneThread {
        // The main state's values before the off-scene passes (light from map,
        // shadow cascades, vehicle shadow maps), taken back after them.
        std::unique_ptr<vk::DrawState> start;
        // FOREVERVIEWER_OFFSCENE=deferred: the state the off-scene passes draw
        // with and the lane they record in (a slot of the frame's commands).
        std::unique_ptr<vk::DrawState> state;
        vk::Gpu::Lane lane;
        std::unique_ptr<SideThread> thread;
    };
    OffSceneThread offScene_;
    // Packed mip records and the cells whose mips are refreshed.
    struct MipPacking {
        std::vector<NativeVpackerMipRefreshCell> worldMipRefreshCells;
        // Per mip selector: in a supported refresh cell (for the scene), and
        // this frame fresh (CellAreAllMipLow refreshes it).
        std::vector<std::uint8_t> mipCellSelectors, freshPackedMipDepths;
        const void *mipCellSelectorsScene = nullptr;
        std::optional<NativeWorldMipRuntime> worldMipRuntime;
        // The scene's packed mip records and selectors, and its instances'
        // prepared shader requirements, for mip selection (see Draw).
        const void *scene = nullptr;
        std::vector<const NativeVpackerMipRefreshRecord *> records;
        std::vector<std::uint8_t> selectors;
        std::vector<std::optional<std::uint32_t>> mipSourceRequirements;
    };
    MipPacking mipPacked_;
    // The scene's meshes and shared vertex streams and buffers.
    struct SceneGeometry {
        // Classic dynamic vertices kept from the scene while a bake reads it.
        std::vector<std::pair<std::uint32_t,
                std::vector<forevervalidator::experimental::PhysicsSandboxRenderVertex>>>
                deferredClassicDynamicVertices;
        vk::VertexInputState skyVertexInput;
        // Sprite meshes whose points all have a zero normal Y.
        std::vector<std::uint8_t> meshSpriteNormalsFlat;
        vk::VertexInputState lampReflectionVertexInput;
        std::vector<Mesh> meshes;
        std::uint32_t worldVertexPrelightBuffer = 0u;
        std::vector<std::size_t> worldVertexPrelightOffsets;
        std::vector<bool> worldIdentityPackedInstances;
        std::uint32_t tunnelPackedNormalBuffer = 0u;
        std::vector<std::size_t> tunnelPackedNormalOffsets;
        std::vector<bool> meshVertexColorIsPrelight;
        // Static meshes' vertices and indices in one buffer each, read through
        // a vertex array per COLOR0 format (float, packed).
        std::uint32_t sharedVertexBuffer = 0u;
        std::uint32_t sharedIndexBuffer = 0u;
        std::array<vk::VertexInputState, 2> sharedVertexInputs{};
        std::uint32_t sharedNativeUnitVectorBuffer = 0u;
        std::array<vk::VertexInputState, 2> sharedNativeUnitVectorInputs{};
        // Batched prepared sprites: the shared vertices with the frame's
        // sorted sprite indices (see WorldBatches::SpriteIndices), per COLOR0
        // format.
        std::array<vk::VertexInputState, 2> spriteVertexInputs{};
        vk::VertexInputState vehicleVertexInput;
        std::uint32_t vehicleVertexBuffer = 0u;
        std::uint32_t vehicleIndexBuffer = 0u;
    };
    SceneGeometry geometry_;
    // The ghost vehicle: its skin, flares and trajectory.
    struct GhostVehicleState {
        std::uint32_t vehicleSkinTexture = 0u;
        std::uint32_t vehicleSkinNativeTexture = 0u;
        std::vector<VehicleFlareState> vehicleFlareStates;
        std::vector<std::array<float, 3u>> trajectoryPositions;
        std::vector<std::array<float, 4u>> trajectoryRotations;
        std::vector<float> trajectoryBrakeInputs;
        std::uint32_t trajectoryStepMs = 0u;
    };
    GhostVehicleState ghost_;
    // The crowd (crowd/): its state and steps.
public:
    struct Crowd;
private:
    std::shared_ptr<Crowd> crowd_;
    // The last crowd car made (its levels take seconds): a new crowd of the same scene's car takes it again.
    struct CrowdCarMade;
    std::shared_ptr<CrowdCarMade> crowdCarMade_;
    CrowdOptions crowdOptions_;
    bool flaresHiddenByCarGlass_ = false;
    bool ghostOwnLighting_ = false;
    // While the cars' glass draws into the flares' depth: depth only.
    bool glassDepthOnly_ = false;
    void FlareGlassDepth(vk::DrawState &ds, const FrameContext &frame);
    // This frame's crowd glass draws, again (depth only: the flares').
    void CrowdGlassDraws(vk::DrawState &ds, bool depthOnly);
    bool CrowdPrepare();
    bool CrowdMakeCar();
    void CrowdMakeLists();
    void CrowdRelease();
    // The crowd's animated parts and the runs' rolled distances (crowd_wheels.cpp).
    void CrowdMakeWheels(std::vector<CrowdPartSource> &parts);
    void CrowdWheelBoxes();
    std::vector<std::uint32_t> CrowdRolledDistances(std::uint32_t firstWord);
    // The crowd's cars as shadow casters in a cascade (crowd_shadows.cpp).
    bool CrowdCasterParts();
    void CrowdCasterPrograms();
    void CrowdShadows(ShadowCascadePass &pass, std::size_t cascade, std::int32_t shadowSize,
                      const glm::mat4 &lightViewProjection);
    // The crowd's skins' textures (to filter as the car's skin).
    std::vector<vk::TextureId> CrowdSkinTextures() const;
    // (With `state`: the kernels' values in that draw state, not the
    // crowd's: for a stage recorded while the off-scene passes, which use
    // the crowd's, may record on their thread.)
    void CrowdValues(vk::Program &program, std::uint32_t phase, vk::DrawState *state = nullptr);
    void CrowdDispatch(vk::Program &program, std::uint32_t threads, std::uint32_t phase = 0u, bool valuesSet = false,
                       vk::DrawState *state = nullptr);
    void CrowdDispatchIndirect(vk::Program &program, std::uint32_t argumentsWord, std::uint32_t phase = 0u,
                               bool valuesSet = false);
    void CrowdCull(const glm::mat4 &viewProjection, const glm::vec3 &eye, double raceTimeMs, float pixelScale);
    void CrowdShadeLists();
    void CrowdOverflowBack();
    void CrowdVisibility(vk::DrawState &ds, const FrameContext &frame, vk::TextureId depth);
    bool CrowdKeepPart(vk::DrawState &ds, const FrameContext &frame, std::uint32_t instanceIndex, const glm::mat4 &rest,
                       std::uint8_t environment, std::optional<bool> cull, bool glass, std::vector<CrowdPartDraw> &draws,
                       std::uint32_t part = UINT32_MAX);
    bool CrowdCaptureParts(vk::DrawState &ds, const FrameContext &frame);
    // A pass's values table and the draws' slots (crowd_shading.cpp).
    struct CrowdTable {
        std::uint32_t parts = 0u, words = 0u, slotWords = 0u, skinWord = 0u, activeWord = 0u, valueUnits = 0u;
        std::vector<std::uint32_t> slotBases;
        vk::RingSpan table{}, slots{};
    };
    CrowdTable CrowdPassTable(vk::DrawState &ds, const std::vector<std::vector<CrowdPartDraw>> &parts);
    // This frame's crowd glass table and draw order (CrowdGlass).
    struct CrowdGlassFrame {
        bool made = false;
        CrowdTable table;
        std::vector<std::size_t> leaders;
        std::vector<std::uint32_t> firstSlot;
    } crowdGlassFrame_;
    bool CrowdBlockValues(const CrowdTable &table, vk::BufferId owners, std::uint32_t ownerWord, std::uint32_t blocks,
                          std::uint32_t countWord, std::uint32_t firstUnit, std::uint32_t stride);
    void CrowdShade(vk::DrawState &ds);
    void CrowdSubmit();
    // The crowd's glass (crowd_glass.cpp): its entries listed and sorted,
    // then drawn where the vehicles' glass draws.
    void CrowdGlassLists(vk::DrawState &ds, vk::TextureId backgroundDepth);
    void CrowdGlass(vk::DrawState &ds, const FrameContext &frame);
    // The crowd's lens flares (crowd_flares.cpp): updated where UpdateFlares
    // queries, painted where DrawFlares paints.
    void CrowdFlares(vk::DrawState &ds, const FlareFrame &frame, float delta, bool first);
    void CrowdPaintFlares(vk::DrawState &ds);
    // The cars' light from the map (crowd_light.cpp): each listed car's own
    // capture, made before the off-scene passes start; the texture index its
    // draws sample it by.
    bool CrowdLightPrepare(const OffSceneFrame &frame);
    void CrowdLight(vk::DrawState &ds, const OffSceneFrame &frame);
    void CrowdLightLater(vk::DrawState &ds, const OffSceneFrame &frame);
    void CrowdHemiLater(const OffSceneFrame &frame, const glm::vec3 &cameraPosition, const glm::vec3 &cameraUp,
                        const glm::vec3 &sunDirection);
    bool CrowdSunLatePlanned();
    bool CrowdShadowsRead() const;
    void CrowdShadowsLate(vk::DrawState &ds);
    std::uint32_t CrowdLightIndex(vk::DrawState &ds) const;
    void CrowdLightRelease();
    bool CrowdLightRoom();
    // The scene's local lights as each car selects its own
    // (crowd_local_lights.cpp): made before the off-scene passes; this
    // frame's active ones, as the pass's draws find them.
    void CrowdLocalLights(const OffSceneFrame &frame);
    // The cars' hemisphere specular (crowd_hemi.cpp): each listed car's own,
    // drawn before the off-scene passes; the texture index its draws
    // sample it by.
    void CrowdHemi(vk::DrawState &ds, const OffSceneFrame &frame, const glm::vec3 &cameraPosition,
                   const glm::vec3 &cameraUp, const glm::vec3 &sunDirection);
    std::uint32_t CrowdHemiIndex(vk::DrawState &ds) const;
    void CrowdHemiRelease();
    // The scene's lights a car's hemisphere may take, and its exponents
    // (vehicle_hemisphere.cpp).
    const std::vector<std::uint32_t> &HemisphereLights();
    const std::array<float, 2> &HemisphereParameters();
    void CrowdLocalLightsActive(const FrameContext &frame);
    void CrowdDraw(vk::DrawState &ds, const FrameContext &frame);
    bool CrowdRaysPrepare();
    void CrowdRaysRelease();
    void CrowdRaysListValues();
    void CrowdRaysCounts(const std::uint32_t *counts);
    void CrowdRaysMemory(std::vector<std::pair<std::string, VkDeviceSize>> *out);
    // The crowd's casters a cascade's light meets first (crowd_rays.cpp),
    // marked in casterDeferred (1 + record); false: the rays cannot tell.
    // Once a frame, before the off-scene passes: the light's top level of
    // every car the cascades the rays take hold; whether they take one.
    void CrowdRaysLightFrame(const ShadowCascades &cascades);
    bool CrowdRaysLightTakes(std::size_t cascade, const glm::mat4 &lightViewProjection) const;
    // (`marksBuffer`: per car a word set (1 + car), or with `wordsPerCar`
    // its finest clusters met and the groups met.)
    // (`depth`: each texel's depth with the casters' bias written to
    // CrowdRaysLightDepth (a float per texel, row by row) instead.)
    void CrowdRaysLightCasters(std::size_t cascade, const glm::mat4 &lightViewProjection, const glm::vec4 &viewport,
                               bool flipRows, vk::BufferId marksBuffer, std::uint32_t wordsPerCar, bool depth = false,
                               float biasUnits = 0.0f, float biasSlope = 0.0f);
    vk::BufferId CrowdRaysLightDepth() const;
    void CrowdRaysCull();
    bool CrowdRaysNear(vk::DrawState &ds, vk::TextureId sceneDepth);
    void CrowdRaysVisibility(vk::DrawState &ds, const glm::mat4 &viewProjection, vk::TextureId sceneDepth);
    bool CrowdRasterPrepare();
    void CrowdRasterRelease();
    void CrowdRasterResize();
    void CrowdRasterCull();
    void CrowdRasterVisibility(vk::DrawState &ds, vk::TextureId sceneDepth);
    // The vehicle as presented: flare timing, deferred particle presentations, water contact, the visual drawn and the held ghost pose.
    struct VehiclePresentation {
        bool localVehicleVisible = true;
        bool localVehicleShadowVisible = true;
        // The map's underground test and each vehicle's underground state
        // (the local car's, the ghost's): GbxGameUnder's blend and whether
        // the vehicle draws its underground environment.
        UndergroundProbeQuery undergroundQuery;
        std::array<UndergroundVehicleState, 2> underground{};
        std::optional<std::uint64_t> undergroundObservedTimeMs;
        NativeVehicleShadowCenterHistory directionalVehicleShadowCenterHistory;
        // The observed states' centers alone (the spot shadows' lead).
        NativeVehicleShadowCenterHistory spotVehicleShadowCenterHistory;
        std::uint32_t activeVehicleVisualIndex = 0u;
        std::optional<double> lastVehicleFlareFrameTime;
        std::optional<std::int64_t> prestartFlareFirstInterfaceTimeMs;
        std::optional<std::int64_t> prestartFlareLastInterfaceTimeMs;
        bool prestartFlareHistoryPending = false;
        std::vector<forevervalidator::experimental::PhysicsSandboxStateView>
                deferredVehicleParticlePresentations;
        std::vector<forevervalidator::experimental::PhysicsSandboxStateView>
                deferredVehicleParticleEmitterPresentations;
        std::vector<bool>
                deferredVehicleParticleDistanceReactivationDeferrals;
        std::size_t deferredVehicleParticlePreparedDrawCount = 0u;
        std::vector<std::uint64_t> deferredVehicleParticleGeometryTimes;
        bool explicitParticlePresentationHistory = false;
        VehicleWaterPresentation vehicleWaterPresentation;
        VehicleWaterQuery vehicleWaterQuery;
        VehicleFlarePresentationHistory<
                forevervalidator::camera::RaceCameraOutput,
                forevervalidator::experimental::PhysicsSandboxCarState>
                flarePresentation;
        bool hasVehicleVisual = false;
        std::optional<GhostPose> heldGhostPose;
    };
    VehiclePresentation vehicle_;
};

} // namespace foreverviewer
