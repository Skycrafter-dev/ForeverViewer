// The replay viewer in the browser: ForeverViewer's race API on a render
// thread, driven by the page (web/viewer/viewer.js) through the functions
// below, drawing into the page's canvas.
//
// The page calls fvw_* on the main thread; they queue work for the render
// thread, which owns every fvr object. Frames are asked for on the page's
// animation frames and copied into the canvas on the GPU thread (the main
// thread) once submitted. The render thread reports to the page through
// Module.onViewer(json).
#include <foreverviewer/render.h>
#include <foreverviewer/render_race.h>

#include "format/replay/replay_file.h"
#include "viewer/web_files.h"
#include "vk/vkweb.h"
#include "vk/vkweb_commands.h"
#include "vk/vkweb_gpu.h"
#include "app/vk/load_profile.h"
#include "vk/vkweb_pipeline.h"

#include <emscripten/emscripten.h>
#include <malloc.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

double Now() {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// --- reports to the page

void Report(const std::string &json) {
    char *copy = strdup(json.c_str());
    MAIN_THREAD_ASYNC_EM_ASM({
        const text = UTF8ToString($0);
        _free($0);
        if (Module.onViewer) Module.onViewer(JSON.parse(text));
    }, copy);
}

std::string Quote(const std::string &text) {
    std::string out = "\"";
    for (const char c : text) {
        if (c == '"' || c == '\\') out += '\\';
        if (static_cast<unsigned char>(c) < 0x20) continue;
        out += c;
    }
    return out + "\"";
}

// --- the canvas (GPU thread)

struct Canvas {
    wgpu::Surface surface;
    wgpu::RenderPipeline pipeline;
    std::uint32_t width = 0u, height = 0u;
    std::string selector;
};
Canvas &TheCanvas() {
    static Canvas canvas;
    return canvas;
}

void Present(VkImage_T *image, std::uint32_t width, std::uint32_t height) {
    Canvas &canvas = TheCanvas();
    if (!canvas.surface) {
        wgpu::EmscriptenSurfaceSourceCanvasHTMLSelector source;
        source.selector = canvas.selector.c_str();
        wgpu::SurfaceDescriptor desc;
        desc.nextInChain = &source;
        canvas.surface = vkweb::GpuInstance().CreateSurface(&desc);
    }
    if (canvas.width != width || canvas.height != height) {
        wgpu::SurfaceConfiguration config;
        config.device = vkweb::GpuDevice();
        config.format = wgpu::TextureFormat::BGRA8Unorm;
        config.usage = wgpu::TextureUsage::RenderAttachment | wgpu::TextureUsage::CopyDst;
        config.width = width;
        config.height = height;
        config.alphaMode = wgpu::CompositeAlphaMode::Opaque;
        canvas.surface.Configure(&config);
        canvas.width = width;
        canvas.height = height;
    }
    wgpu::SurfaceTexture current;
    canvas.surface.GetCurrentTexture(&current);
    if (!current.texture) return;
    // The target's rows are bottom-up (as GL's): drawn flipped into the canvas.
    if (!canvas.pipeline) {
        const char *code = R"(
@group(0) @binding(0) var frame : texture_2d<f32>;
@vertex fn vs(@builtin(vertex_index) i : u32) -> @builtin(position) vec4f {
    let p = vec2f(f32((i << 1u) & 2u), f32(i & 2u));
    return vec4f(p * 2.0 - 1.0, 0.0, 1.0);
}
@fragment fn fs(@builtin(position) at : vec4f) -> @location(0) vec4f {
    let size = textureDimensions(frame);
    let texel = vec2i(i32(at.x), i32(size.y) - 1 - i32(at.y));
    return vec4f(textureLoad(frame, texel, 0).rgb, 1.0);
}
)";
        wgpu::ShaderSourceWGSL wgsl;
        wgsl.code = code;
        wgpu::ShaderModuleDescriptor moduleDesc;
        moduleDesc.nextInChain = &wgsl;
        wgpu::ShaderModule module = vkweb::GpuDevice().CreateShaderModule(&moduleDesc);
        wgpu::ColorTargetState target;
        target.format = wgpu::TextureFormat::BGRA8Unorm;
        wgpu::FragmentState fragment;
        fragment.module = module;
        fragment.entryPoint = "fs";
        fragment.targetCount = 1u;
        fragment.targets = &target;
        wgpu::RenderPipelineDescriptor desc;
        desc.vertex.module = module;
        desc.vertex.entryPoint = "vs";
        desc.fragment = &fragment;
        canvas.pipeline = vkweb::GpuDevice().CreateRenderPipeline(&desc);
    }
    wgpu::BindGroupEntry entry;
    entry.binding = 0u;
    entry.textureView = image->Gpu().CreateView();
    wgpu::BindGroupDescriptor groupDesc;
    groupDesc.layout = canvas.pipeline.GetBindGroupLayout(0u);
    groupDesc.entryCount = 1u;
    groupDesc.entries = &entry;
    wgpu::BindGroup group = vkweb::GpuDevice().CreateBindGroup(&groupDesc);
    wgpu::CommandEncoder encoder = vkweb::GpuDevice().CreateCommandEncoder();
    wgpu::RenderPassColorAttachment color;
    color.view = current.texture.CreateView();
    color.loadOp = wgpu::LoadOp::Clear;
    color.storeOp = wgpu::StoreOp::Store;
    wgpu::RenderPassDescriptor pass;
    pass.colorAttachmentCount = 1u;
    pass.colorAttachments = &color;
    wgpu::RenderPassEncoder draw = encoder.BeginRenderPass(&pass);
    draw.SetPipeline(canvas.pipeline);
    draw.SetBindGroup(0u, group);
    draw.Draw(3u);
    draw.End();
    wgpu::CommandBuffer commands = encoder.Finish();
    vkweb::GpuDevice().GetQueue().Submit(1u, &commands);
}

// --- the viewer (render thread)

enum class CameraMode { Game1 = 1, Game2 = 2, Game3 = 3, Free = 4, Orbit = 5 };

class Viewer {
public:
    void Post(std::function<void()> work) {
        std::lock_guard<std::mutex> lock(mutex_);
        queue_.push_back(std::move(work));
        wake_.notify_all();
    }
    void AskFrame(double now) {
        std::lock_guard<std::mutex> lock(mutex_);
        frameAsked_ = true;
        frameTime_ = now;
        wake_.notify_all();
    }

    void Run() {
        for (;;) {
            std::function<void()> work;
            bool frame = false;
            double now = 0.0;
            {
                std::unique_lock<std::mutex> lock(mutex_);
                // Frames slower than the display's refresh follow one another
                // (timed now): waiting for the page's next request left the
                // thread idle while the page sent the last one to the GPU.
                if (queue_.empty() && !frameAsked_ && lastRenderMs_ > 12.0 && race_ != nullptr) {
                    frameAsked_ = true;
                    frameTime_ = emscripten_get_now();
                }
                wake_.wait(lock, [&] { return !queue_.empty() || frameAsked_; });
                if (!queue_.empty()) {
                    work = std::move(queue_.front());
                    queue_.pop_front();
                } else {
                    frame = true;
                    frameAsked_ = false;
                    now = frameTime_;
                }
            }
            try {
                if (work) work();
                else if (frame) Frame(now);
            } catch (const std::exception &error) {
                Report(std::string("{\"type\":\"error\",\"message\":") + Quote(error.what()) + "}");
            }
        }
    }

    // Files the map and the replay's car link by URL (custom signs, the
    // map's mod, the car's skin): game path and address, each once.
    static std::vector<std::pair<std::string, std::string>> LinkedFiles(const std::vector<std::uint8_t> &bytes,
                                                                        bool replay, std::string *vehicleSkin) {
        ReplayFile file;
        const ReplayFileReadError read = replay ? ReadReplayBytes(bytes.data(), bytes.size(), &file)
                                                : ReadChallengeBytes(bytes.data(), bytes.size(), &file);
        std::vector<std::pair<std::string, std::string>> out;
        if (read != ReplayFileReadError::Success) return out;
        const auto add = [&](const std::string &path, const std::string &url) {
            if (path.empty() || url.empty()) return;
            for (const auto &[known, address] : out) {
                if (known == path) return;
            }
            out.emplace_back(path, url);
        };
        add(file.ChallengeMetadata().modPackPath, file.ChallengeMetadata().modPackUrl);
        if (replay) {
            *vehicleSkin = file.GhostArchiveMetadata().vehicleSkinPath;
            add(*vehicleSkin, file.GhostArchiveMetadata().vehicleSkinUrl);
        }
        for (const CGameCtnReplayMapInputBlock &block : file.MapInput().Blocks()) {
            if (!block.Skin()) continue;
            for (const GameSkinPackDescriptor &pack : block.Skin()->packDescriptors) add(pack.name, pack.url);
        }
        return out;
    }

    // --- page requests (on the render thread)

    void Open(std::vector<std::uint8_t> bytes, bool replay, std::vector<std::vector<std::uint8_t>> ghosts) {
        Report("{\"type\":\"status\",\"message\":\"Starting the renderer\"}");
        openedAt_ = Now();
        {
            const double contextStart = Now();
            if (!EnsureContext()) return;
            foreverviewer::LoadProfile::Add("web/context", Now() - contextStart);
        }
        CloseRace();
        const void *mapBytes = bytes.data();
        std::size_t mapSize = bytes.size();
        controls_.clear();
        finishMs_ = 0u;
        mapUid_.clear();
        std::string player, mapName;
        if (replay) {
            if (fvr_replay_read(context_, bytes.data(), bytes.size(), &replay_) != FVR_OK) {
                return Error("This replay could not be read", fvr_last_error());
            }
            if (fvr_replay_get_challenge(replay_, &mapBytes, &mapSize) != FVR_OK) {
                return Error("This replay carries no map", fvr_last_error());
            }
            fvr_replay_info info{};
            info.size = sizeof info;
            fvr_replay_get_info(replay_, &info);
            controls_.assign(info.controls, info.controls + info.control_count);
            finishMs_ = info.finished ? info.finish_ms : 0u;
            player = info.player != nullptr ? info.player : "";
            mapUid_ = info.track_uid != nullptr ? info.track_uid : "";
            mapName = info.track_name != nullptr ? info.track_name : "";
        }
        mapCopy_.assign(static_cast<const std::uint8_t *>(mapBytes), static_cast<const std::uint8_t *>(mapBytes) + mapSize);
        vehicleSkin_.clear();
        foreverviewer::LoadProfile::Add("web/replay read", Now() - openedAt_);
        const double linkedStart = Now();
        const auto linked = LinkedFiles(bytes, replay, &vehicleSkin_);
        foreverviewer::LoadProfile::Add("web/linked files", Now() - linkedStart);
        if (!linked.empty()) {
            Report("{\"type\":\"status\",\"message\":\"Fetching the map's custom files\"}");
            for (const auto &[path, url] : linked) fvweb::LinkFile(path, url);
        }
        Report("{\"type\":\"status\",\"message\":\"Loading the map\"}");
        const double started = Now();
        fvr_map_desc map{};
        map.size = sizeof map;
        map.bytes = mapCopy_.data();
        map.byte_count = mapCopy_.size();
        if (!vehicleSkin_.empty()) map.vehicle_skin = vehicleSkin_.c_str();
        // FVW_LIGHTING_BACKGROUND: a light map the game never cached bakes
        // while the map shows (a neutral light first, then a coarse and the
        // full bake). Off for now: its peak memory nears the page's 4 GB.
        if (std::getenv("FVW_LIGHTING_BACKGROUND") != nullptr) map.flags |= FVR_SCENE_LIGHTING_IN_BACKGROUND;
        if (fvr_race_create(context_, &map, &race_) != FVR_OK) {
            return Error("This map could not be loaded", fvr_last_error());
        }
        foreverviewer::LoadProfile::Add("web/race create", Now() - started);
        fvr_race_set_controls(race_, controls_.data(), static_cast<std::uint32_t>(controls_.size()));
        // A snapshot at the start, then every half second as playback goes.
        const double saveStart = Now();
        fvr_snapshot start = nullptr;
        if (fvr_race_save(race_, &start) == FVR_OK) snapshots_[0u] = start;
        foreverviewer::LoadProfile::Add("web/snapshot", Now() - saveStart);
        raceMs_ = 0u;
        playMs_ = 0.0;
        reset_ = true;
        frames_ = 0u;
        keepAt_ = 2u;
        lightingPending_ = false;
        // Other replays: the first as the ghost car, every one as its line.
        const double ghostsStart = Now();
        Ghosts(ghosts);
        foreverviewer::LoadProfile::Add("web/ghosts", Now() - ghostsStart);
        loadedAt_ = Now();
        fvr_scene_info sceneInfo{};
        (void)sceneInfo;
        if (mapName.empty()) mapName = "";
        const std::uint32_t duration = finishMs_ != 0u ? finishMs_ : (controls_.empty() ? 0u : static_cast<std::uint32_t>(
                std::max<std::int32_t>(0, controls_.back().time_ms)));
        Report("{\"type\":\"loaded\",\"ms\":" + std::to_string(Now() - started) + ",\"duration\":" +
               std::to_string(duration) + ",\"finish\":" + std::to_string(finishMs_) + ",\"player\":" + Quote(player) +
               ",\"map\":" + Quote(mapName) + ",\"replay\":" + (replay ? "true" : "false") + "}");
    }

    void SetPlaying(bool playing) { playing_ = playing; }
    void SetSpeed(double speed) { speed_ = std::clamp(speed, 0.0, 16.0); }
    void Seek(double ms) {
        playMs_ = std::max(0.0, ms);
        reset_ = true;
    }
    void SetCamera(int mode) {
        camera_ = static_cast<CameraMode>(std::clamp(mode, 1, 5));
        reset_ = true;
    }
    void SetFreeCamera(const float *values) {
        std::copy(values, values + 7, free_);
    }
    void SetOrbit(float yaw, float pitch, float distance) {
        orbit_[0] = yaw;
        orbit_[1] = pitch;
        orbit_[2] = distance;
    }
    void SetHud(bool hud) { hud_ = hud; }
    void Resize(std::uint32_t width, std::uint32_t height) {
        width_ = std::clamp(width, 16u, 4096u);
        height_ = std::clamp(height, 16u, 4096u);
    }

private:
    bool EnsureContext() {
        if (context_ != nullptr) return true;
        fvr_context_desc desc{};
        desc.size = sizeof desc;
        desc.files = &fvweb::WebFiles();
        // Compiled programs, shader translations, the pipelines made, light
        // maps: kept by the page between visits (viewer.js).
        desc.cache_directory = "/fvw-cache";
        // A bake's CPU setup: a few threads (each holds its own buffers in
        // the page's 4 GB of memory).
        desc.lighting_threads = std::getenv("FVW_LIGHTING_THREADS") ? std::atoi(std::getenv("FVW_LIGHTING_THREADS")) : 4;
        if (fvr_context_create(&desc, &context_) != FVR_OK) {
            Error("The renderer could not start", fvr_last_error());
            context_ = nullptr;
            return false;
        }
        return true;
    }
    void Error(const char *message, const char *detail) {
        Report(std::string("{\"type\":\"error\",\"message\":") + Quote(message) + ",\"detail\":" +
               Quote(detail != nullptr ? detail : "") + "}");
    }
    void CloseRace() {
        for (auto &[ms, snapshot] : snapshots_) fvr_snapshot_destroy(snapshot);
        snapshots_.clear();
        if (race_ != nullptr) fvr_race_destroy(race_);
        race_ = nullptr;
        if (replay_ != nullptr) fvr_replay_destroy(replay_);
        replay_ = nullptr;
    }

    // Other replays of the map, each simulated in a race of its own: the
    // first is the ghost car, and each draws the line it drove.
    void Ghosts(const std::vector<std::vector<std::uint8_t>> &replays) {
        static constexpr float kColors[][3] = {{1.0f, 0.35f, 0.05f}, {0.05f, 0.55f, 1.0f}, {0.9f, 0.05f, 0.6f},
                                               {0.1f, 0.8f, 0.2f},   {0.95f, 0.8f, 0.05f}, {0.5f, 0.2f, 1.0f}};
        std::vector<std::vector<fvr_route_point>> lines;
        std::uint32_t otherMaps = 0u;
        for (const auto &replay : replays) {
            std::vector<fvr_route_point> line;
            if (!Ghost(replay, lines.empty(), &line)) ++otherMaps;
            if (!line.empty()) lines.push_back(std::move(line));
        }
        if (otherMaps != 0u) Report("{\"type\":\"skipped\",\"count\":" + std::to_string(otherMaps) + "}");
        std::vector<fvr_route> routes;
        for (std::size_t index = 0; index < lines.size(); ++index) {
            fvr_route route{};
            route.size = sizeof route;
            route.points = lines[index].data();
            route.point_count = static_cast<std::uint32_t>(lines[index].size());
            route.style = FVR_ROUTE_THIN;
            std::copy(kColors[index % 6u], kColors[index % 6u] + 3, route.color);
            routes.push_back(route);
        }
        fvr_race_set_routes(race_, routes.data(), static_cast<std::uint32_t>(routes.size()));
    }

    // False when the replay is of another map (or unreadable).
    bool Ghost(const std::vector<std::uint8_t> &bytes, bool car, std::vector<fvr_route_point> *line) {
        fvr_replay other = nullptr;
        if (fvr_replay_read(context_, bytes.data(), bytes.size(), &other) != FVR_OK) return false;
        fvr_replay_info info{};
        info.size = sizeof info;
        fvr_replay_get_info(other, &info);
        if (!mapUid_.empty() && (info.track_uid == nullptr || mapUid_ != info.track_uid)) {
            fvr_replay_destroy(other);
            return false;
        }
        fvr_map_desc map{};
        map.size = sizeof map;
        map.bytes = mapCopy_.data();
        map.byte_count = mapCopy_.size();
        fvr_race ghostRace = nullptr;
        if (fvr_race_create(context_, &map, &ghostRace) == FVR_OK) {
            fvr_race_set_controls(ghostRace, info.controls, info.control_count);
            std::vector<fvr_ghost_pose> poses;
            const std::uint32_t end = (info.finished ? info.finish_ms : 120000u) + 1000u;
            std::uint32_t checkpoints = 0u;
            for (std::uint32_t ms = 0; ms <= end; ms += 10u) {
                fvr_race_state state{};
                state.size = sizeof state;
                fvr_race_get_state(ghostRace, &state);
                if (ms <= (info.finished ? info.finish_ms : end)) {
                    fvr_route_point point{};
                    point.size = sizeof point;
                    std::copy(state.position, state.position + 3, point.position);
                    std::copy(state.rotation, state.rotation + 4, point.rotation);
                    point.motion = FVR_MOTION_GROUND;
                    point.flags = state.checkpoints != checkpoints ? FVR_ROUTE_POINT_GATE : 0u;
                    checkpoints = state.checkpoints;
                    line->push_back(point);
                }
                fvr_ghost_pose pose{};
                pose.size = sizeof pose;
                std::copy(state.position, state.position + 3, pose.position);
                std::copy(state.rotation, state.rotation + 4, pose.rotation);
                pose.brake = state.brake;
                poses.push_back(pose);
                fvr_race_step(ghostRace, 1u);
            }
            if (car) fvr_race_set_ghost(race_, poses.data(), static_cast<std::uint32_t>(poses.size()));
            fvr_race_destroy(ghostRace);
        }
        fvr_replay_destroy(other);
        return true;
    }

    // Steps the race to `ms` (a multiple of 10), from a snapshot when going back.
    void StepTo(std::uint32_t ms) {
        if (ms < raceMs_) {
            auto at = snapshots_.upper_bound(ms);
            --at;
            fvr_race_restore(race_, at->second);
            raceMs_ = at->first;
        }
        while (raceMs_ < ms) {
            const std::uint32_t next = std::min(ms, (raceMs_ / 500u + 1u) * 500u);
            fvr_race_step(race_, (next - raceMs_) / 10u);
            raceMs_ = next;
            if (raceMs_ % 500u == 0u && !snapshots_.count(raceMs_)) {
                fvr_snapshot snapshot = nullptr;
                if (fvr_race_save(race_, &snapshot) == FVR_OK) snapshots_[raceMs_] = snapshot;
            }
        }
    }

    void Frame(double now) {
        // What the GPU caches gained goes to the cache directory soon after
        // a load, then every 600 frames; the page keeps the directory.
        if (++frames_ >= keepAt_ && context_ != nullptr) {
            keepAt_ = std::min(keepAt_ * 10u, keepAt_ + 600u);
            if (std::getenv("FVW_CACHES_LOG")) std::fprintf(stderr, "caches: saving at frame %llu\n", (unsigned long long)frames_);
            const fvr_result saved = fvr_context_save_caches(context_);
            if (std::getenv("FVW_CACHES_LOG")) std::fprintf(stderr, "caches: saved %d\n", static_cast<int>(saved));
            if (saved == FVR_OK) {
                Report("{\"type\":\"caches\"}");
            } else {
                std::fprintf(stderr, "caches: %s\n", fvr_last_error());
            }
        }
        if (race_ == nullptr) return;
        // The background bake: the page says so while it runs; its light map
        // is kept as soon as it is done.
        const bool lightingPending = fvr_race_lighting_pending(race_) != 0;
        if (lightingPending != lightingPending_) {
            lightingPending_ = lightingPending;
            Report(std::string("{\"type\":\"lighting\",\"pending\":") + (lightingPending ? "true" : "false") + "}");
            if (!lightingPending && fvr_context_save_caches(context_) == FVR_OK) Report("{\"type\":\"caches\"}");
        }
        if (loadedAt_ > 0.0) {
            foreverviewer::LoadProfile::Add("web/loaded to first Frame", Now() - loadedAt_);
            loadedAt_ = 0.0;
        }
        const double frameStart = Now();
        if (target_ == nullptr || targetWidth_ != width_ || targetHeight_ != height_) {
            if (target_ != nullptr) fvr_target_destroy(target_);
            fvr_target_desc desc{};
            desc.size = sizeof desc;
            desc.width = width_;
            desc.height = height_;
            desc.format = FVR_FORMAT_BGRA8;
            if (fvr_target_create(context_, &desc, &target_) != FVR_OK) return Error("No drawing target", fvr_last_error());
            targetWidth_ = width_;
            targetHeight_ = height_;
        }
        const double elapsed = lastFrame_ > 0.0 ? std::clamp(now - lastFrame_, 0.0, 100.0) : 0.0;
        lastFrame_ = now;
        if (playing_) playMs_ += elapsed * speed_;
        const double end = (finishMs_ != 0u ? finishMs_ : (controls_.empty() ? 0.0 : controls_.back().time_ms)) + 3000.0;
        if (playMs_ > end) {
            playMs_ = end;
            if (playing_) {
                playing_ = false;
                Report("{\"type\":\"ended\"}");
            }
        }
        const std::uint32_t tick = static_cast<std::uint32_t>(playMs_ / 10.0) * 10u;
        const bool back = tick < raceMs_;
        StepTo(tick);
        fvr_race_state state{};
        state.size = sizeof state;
        fvr_race_get_state(race_, &state);

        fvr_race_view view{};
        view.size = sizeof view;
        view.flags = (hud_ ? FVR_RACE_VIEW_HUD : 0u) | (reset_ || back ? FVR_RACE_VIEW_RESET : 0u);
        view.camera = camera_ <= CameraMode::Game3 ? static_cast<std::uint32_t>(camera_) : 1u;
        view.clock_ms = 2600.0 + playMs_;
        view.tick_blend = static_cast<float>((playMs_ - tick) / 10.0);
        fvr_camera camera{};
        camera.size = sizeof camera;
        if (camera_ == CameraMode::Free) {
            std::copy(free_, free_ + 3, camera.position);
            std::copy(free_ + 3, free_ + 6, camera.target);
            camera.vertical_fov_degrees = free_[6];
            view.view_camera = &camera;
        } else if (camera_ == CameraMode::Orbit) {
            const float yaw = orbit_[0], pitch = orbit_[1], distance = orbit_[2];
            std::copy(state.position, state.position + 3, camera.target);
            camera.target[1] += 1.0f;
            camera.position[0] = camera.target[0] + distance * std::cos(pitch) * std::sin(yaw);
            camera.position[1] = camera.target[1] + distance * std::sin(pitch);
            camera.position[2] = camera.target[2] + distance * std::cos(pitch) * std::cos(yaw);
            camera.vertical_fov_degrees = 60.0f;
            view.view_camera = &camera;
        }
        reset_ = false;
        const double renderStart = Now();
        if (openedAt_ > 0.0) foreverviewer::LoadProfile::Add("web/frame before render", renderStart - frameStart);
        if (fvr_race_render(race_, target_, &view, nullptr) != FVR_OK) return Error("A frame failed", fvr_last_error());
        lastRenderMs_ = Now() - frameStart;
        FrameStats(Now() - renderStart, now);
        if (openedAt_ > 0.0) {
            const double done = Now();
            foreverviewer::LoadProfile::Add("web/first render call", done - renderStart);
            foreverviewer::LoadProfile::Add("web/open to first frame", done - openedAt_);
            foreverviewer::LoadProfile::Print(stdout, "first frame");
            if (foreverviewer::LoadProfile::Enabled()) {
                const vkweb::ExecuteStats &st = vkweb::Stats();
                std::printf("  web/gpu-thread execute %.1f ms (prepare %.1f flush %.1f), submit wait %.1f ms, submits %llu, "
                            "fence waits %llu = %.1f ms, gpu %.1f ms, uploads %llu = %.1f MB, readbacks %llu, draws %llu, "
                            "index scans %llu (%llu indices) = %.1f ms, texture writes %llu = %.1f MB, converted %.1f MB "
                            "in %.1f ms\n",
                            st.executeMs, st.prepareMs, st.flushMs, st.waitMs, (unsigned long long)st.submits,
                            (unsigned long long)st.fenceWaits, st.fenceWaitMs, st.gpuMs, (unsigned long long)st.uploads,
                            st.uploadBytes / 1e6, (unsigned long long)st.readbacks, (unsigned long long)st.draws,
                            (unsigned long long)st.indexScans, (unsigned long long)st.indexScanned, st.indexScanMs,
                            (unsigned long long)st.textureWrites, st.textureBytes / 1e6, st.convertedBytes / 1e6,
                            st.convertMs);
            }
            openedAt_ = 0.0;
        }
        auto *image = reinterpret_cast<VkImage_T *>(static_cast<std::uintptr_t>(fvr_target_vulkan_image(target_)));
        const std::uint32_t width = targetWidth_, height = targetHeight_;
        vkweb::OnGpuThreadLater([image, width, height] { Present(image, width, height); });
        // The page's overlay: time, inputs, progress.
        char text[512];
        std::snprintf(text, sizeof text,
                      "{\"type\":\"frame\",\"ms\":%.1f,\"race\":%u,\"steer\":%.4f,\"gas\":%.3f,\"brake\":%.3f,"
                      "\"speed\":%.2f,\"cp\":%u,\"cps\":%u,\"finished\":%u,\"x\":%.2f,\"y\":%.2f,\"z\":%.2f,"
                      "\"playing\":%s}",
                      playMs_, state.time_ms, state.steer, state.gas, state.brake,
                      std::sqrt(state.velocity[0] * state.velocity[0] + state.velocity[1] * state.velocity[1] +
                                state.velocity[2] * state.velocity[2]) * 3.6,
                      state.checkpoints, state.checkpoints_total, state.finished, state.position[0], state.position[1],
                      state.position[2], playing_ ? "true" : "false");
        Report(text);
    }

    // FVW_FRAME_STATS: every 60 frames, per-frame means of the render call
    // (render thread) and of the driver's work on the page's main thread.
    void FrameStats(double renderMs, double now) {
        static const bool on = std::getenv("FVW_FRAME_STATS") != nullptr;
        if (!on) return;
        static vkweb::ExecuteStats last;
        static double renderSum = 0.0, firstNow = 0.0, lastStart = 0.0;
        static int count = 0;
        static std::vector<double> intervals, renders;
        const double started = Now();
        if (lastStart > 0.0) {
            const double interval = started - lastStart;
            intervals.push_back(interval);
            if (interval > 40.0) std::printf("SLOW frame: %.1f ms since the previous (render call %.1f ms)\n", interval, renderMs);
        }
        lastStart = started;
        renders.push_back(renderMs);
        if (count == 0) firstNow = now;
        renderSum += renderMs;
        if (++count < 60) return;
        const auto percentile = [](std::vector<double> values, double at) {
            if (values.empty()) return 0.0;
            std::sort(values.begin(), values.end());
            return values[std::min(values.size() - 1u, static_cast<std::size_t>(at * values.size()))];
        };
        std::printf("FRAMES spread: interval p50 %.1f p95 %.1f max %.1f ms | render p50 %.1f p95 %.1f max %.1f ms\n",
                    percentile(intervals, 0.5), percentile(intervals, 0.95), percentile(intervals, 1.0),
                    percentile(renders, 0.5), percentile(renders, 0.95), percentile(renders, 1.0));
        intervals.clear();
        renders.clear();
        const vkweb::ExecuteStats &st = vkweb::Stats();
        const double n = count;
        std::printf("FRAMES %.1f fps | render call %.1f ms | main thread: execute %.1f prepare %.1f flush %.1f ms | "
                    "draws %.0f pipelines %.0f set groups %.0f new groups %.0f other %.0f | submits %.1f fence waits %.1f "
                    "= %.1f ms | gpu %.1f ms | uploads %.2f MB, hashed %.2f MB in %.1f ms | unflushed pages %.1f | translations %.0f\n",
                    1000.0 * (n - 1.0) / std::max(1.0, now - firstNow), renderSum / n,
                    (st.executeMs - last.executeMs) / n, (st.prepareMs - last.prepareMs) / n, (st.flushMs - last.flushMs) / n,
                    (st.draws - last.draws) / n, (st.setPipelines - last.setPipelines) / n,
                    (st.setBindGroups - last.setBindGroups) / n, (st.createBindGroups - last.createBindGroups) / n,
                    (st.otherCalls - last.otherCalls) / n, (st.submits - last.submits) / n,
                    (st.fenceWaits - last.fenceWaits) / n, (st.fenceWaitMs - last.fenceWaitMs) / n,
                    (st.gpuMs - last.gpuMs) / n, (st.uploadBytes - last.uploadBytes) / n / 1e6,
                    (st.hashedBytes - last.hashedBytes) / n / 1e6, (st.hashMs - last.hashMs) / n,
                    (st.unflushedPages - last.unflushedPages) / n, double(st.translations - last.translations));
        std::vector<std::pair<std::uint64_t, std::array<std::uint64_t, 3>>> top(st.uploadsByBuffer.begin(), st.uploadsByBuffer.end());
        std::sort(top.begin(), top.end(), [](const auto &a, const auto &b) { return a.second[0] > b.second[0]; });
        for (std::size_t i = 0; i < top.size() && i < 6u; ++i) {
            std::printf("FRAMES  buffer %llu: %.2f MB a frame (size %.2f MB, usage 0x%llx)\n", (unsigned long long)top[i].first,
                        top[i].second[0] / n / 1e6, top[i].second[1] / 1e6, (unsigned long long)top[i].second[2]);
        }
        vkweb::Stats().uploadsByBuffer.clear();
        last = vkweb::Stats();
        renderSum = 0.0;
        count = 0;
    }

    std::mutex mutex_;
    std::condition_variable wake_;
    std::deque<std::function<void()>> queue_;
    bool frameAsked_ = false;
    double frameTime_ = 0.0;

    fvr_context context_ = nullptr;
    fvr_replay replay_ = nullptr;
    std::string vehicleSkin_;
    std::string mapUid_;
    std::uint64_t frames_ = 0u, keepAt_ = 2u;
    double openedAt_ = 0.0, loadedAt_ = 0.0;
    double lastRenderMs_ = 0.0;  // the last frame's time on this thread
    bool lightingPending_ = false;
    fvr_race race_ = nullptr;
    fvr_target target_ = nullptr;
    std::uint32_t width_ = 1280u, height_ = 720u, targetWidth_ = 0u, targetHeight_ = 0u;
    std::vector<std::uint8_t> mapCopy_;
    std::vector<fvr_control_event> controls_;
    std::uint32_t finishMs_ = 0u;
    std::map<std::uint32_t, fvr_snapshot> snapshots_;
    std::uint32_t raceMs_ = 0u;
    double playMs_ = 0.0, speed_ = 1.0, lastFrame_ = 0.0;
    bool playing_ = false, reset_ = true, hud_ = true;
    CameraMode camera_ = CameraMode::Game1;
    float free_[7]{0.0f, 20.0f, 0.0f, 0.0f, 0.0f, 10.0f, 60.0f};
    float orbit_[3]{0.0f, 0.3f, 8.0f};
};

Viewer &TheViewer() {
    static Viewer viewer;
    return viewer;
}

std::vector<std::uint8_t> Copy(const void *bytes, int size) {
    const auto *at = static_cast<const std::uint8_t *>(bytes);
    return std::vector<std::uint8_t>(at, at + std::max(size, 0));
}

}  // namespace

extern "C" {

// Starts the GPU and the render thread; drawing goes to the canvas `selector`.
EMSCRIPTEN_KEEPALIVE void fvw_start(const char *selector) {
    // FVW_MEMORY_LOG: the heap's peaks in use, with the load mark passed last.
    if (std::getenv("FVW_MEMORY_LOG") != nullptr) {
        std::thread([] {
            double peak = 0.0;
            for (;;) {
                const double now = static_cast<double>(mallinfo().uordblks) / 1048576.0;
                if (now > peak + 16.0) {
                    peak = now;
                    std::printf("PEAK %.0f MB after %s\n", now, foreverviewer::LastLoadMark().load());
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
        }).detach();
    }
    // The renderer's paths that WebGPU has no form for stay off.
    // Resident windows and draw packets: the renderer's batching (3400
    // draws a frame -> 800 on a heavy map; recordings are kept, and the
    // driver uploads only the pages that changed).
    setenv("FOREVERVIEWER_RESIDENT", "1", 0);
    setenv("FOREVERVIEWER_PACKETS", "1", 0);
    // (A frame uploads a few MB: the ring grows if it must.)
    setenv("FOREVERVIEWER_RING_MB", "16", 0);
    // (Loads stage a batch at a time; staging lives in the heap.)
    setenv("FOREVERVIEWER_BATCH_FLUSH_MB", "32", 0);
    setenv("FOREVERVIEWER_DRAW_THREADS", "0", 0);
    setenv("FOREVERVIEWER_VK_KICK_US", "0", 0);
    setenv("FOREVERVIEWER_LIGHTMAP_GPU_NO_INTERLOCK", "1", 0);
    // Bake chunks timed by the wall clock (no queue timestamps here), where
    // each submission's round trip is tens of milliseconds: larger chunks.
    setenv("FOREVERVIEWER_LIGHTMAP_GPU_MAX_CHUNK_MS", "1000", 0);
    // The vehicle's light-from-map colors from two frames before: done by
    // then (a frame here waits ~25 ms for its previous one otherwise).
    setenv("FOREVERVIEWER_LIGHT_FROM_MAP_LAG", "2", 0);
    TheCanvas().selector = selector;
    vkweb::Start([](bool ok, const std::string &message) {
        if (!ok) {
            Report(std::string("{\"type\":\"error\",\"message\":\"WebGPU is not available\",\"detail\":") +
                   Quote(message) + "}");
            return;
        }
        std::thread([] { TheViewer().Run(); }).detach();
        Report("{\"type\":\"ready\"}");
    });
}

// A replay (or a map alone, replay 0), and replays shown as its ghost.
// `others`: the other replays shown with it, each as a 32-bit length
// (little-endian) and its bytes.
EMSCRIPTEN_KEEPALIVE void fvw_open(const void *bytes, int size, int replay, const void *others, int othersSize) {
    std::vector<std::uint8_t> main = Copy(bytes, size);
    std::vector<std::vector<std::uint8_t>> ghosts;
    const auto *at = static_cast<const std::uint8_t *>(others);
    const auto *end = at + (others != nullptr && othersSize > 0 ? othersSize : 0);
    while (end - at >= 4) {
        std::uint32_t length = 0u;
        std::memcpy(&length, at, 4u);
        at += 4;
        if (length > static_cast<std::size_t>(end - at)) break;
        ghosts.push_back(Copy(at, static_cast<int>(length)));
        at += length;
    }
    TheViewer().Post([main = std::move(main), replay, ghosts = std::move(ghosts)]() mutable {
        TheViewer().Open(std::move(main), replay != 0, std::move(ghosts));
    });
}

namespace vkweb {
extern std::atomic<std::uint64_t> hostMemoryBytes, hostMemoryPeak;
}
// Host-visible GPU memory the driver keeps a copy of (MB): now, and the peak.
EMSCRIPTEN_KEEPALIVE double fvw_host_memory(int peak) {
    return static_cast<double>(peak ? vkweb::hostMemoryPeak.load() : vkweb::hostMemoryBytes.load()) / 1048576.0;
}
// Heap bytes malloc has handed out (MB); the heap itself never shrinks.
EMSCRIPTEN_KEEPALIVE double fvw_heap_in_use() { return static_cast<double>(mallinfo().uordblks) / 1048576.0; }
EMSCRIPTEN_KEEPALIVE void fvw_play(int playing) {
    TheViewer().Post([playing] { TheViewer().SetPlaying(playing != 0); });
}
EMSCRIPTEN_KEEPALIVE void fvw_seek(double ms) {
    TheViewer().Post([ms] { TheViewer().Seek(ms); });
}
EMSCRIPTEN_KEEPALIVE void fvw_speed(double speed) {
    TheViewer().Post([speed] { TheViewer().SetSpeed(speed); });
}
EMSCRIPTEN_KEEPALIVE void fvw_camera(int mode) {
    TheViewer().Post([mode] { TheViewer().SetCamera(mode); });
}
// Free camera: position, a point it looks at, vertical field of view.
EMSCRIPTEN_KEEPALIVE void fvw_free_camera(float px, float py, float pz, float tx, float ty, float tz, float fov) {
    const float values[7] = {px, py, pz, tx, ty, tz, fov};
    std::array<float, 7> copy{};
    std::copy(values, values + 7, copy.begin());
    TheViewer().Post([copy] { TheViewer().SetFreeCamera(copy.data()); });
}
EMSCRIPTEN_KEEPALIVE void fvw_orbit(float yaw, float pitch, float distance) {
    TheViewer().Post([=] { TheViewer().SetOrbit(yaw, pitch, distance); });
}
EMSCRIPTEN_KEEPALIVE void fvw_hud(int hud) {
    TheViewer().Post([hud] { TheViewer().SetHud(hud != 0); });
}
EMSCRIPTEN_KEEPALIVE void fvw_resize(int width, int height) {
    TheViewer().Post([=] { TheViewer().Resize(static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height)); });
}
// From the page's animation frames.
EMSCRIPTEN_KEEPALIVE void fvw_frame(double now) { TheViewer().AskFrame(now); }

}  // extern "C"

int main() { return 0; }
