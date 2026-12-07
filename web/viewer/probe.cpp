// Milestone check: renders a replay's map through the C render API in the
// browser and prints a hash of the frame (and the frame as a PNG data URL),
// to compare with the same frame drawn natively.
#include <foreverviewer/render.h>
#include <foreverviewer/render_race.h>

#include "viewer/web_files.h"
#include "vk/vkweb_gpu.h"
#include "vk/vkweb_commands.h"

#include <emscripten/emscripten.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <thread>
#include <vector>

namespace {

EM_JS(int, fvw_fetch, (const char *url, void **bytes), {
    const xhr = new XMLHttpRequest();
    xhr.open("GET", UTF8ToString(url), false);
    xhr.responseType = "arraybuffer";
    xhr.send();
    if (xhr.status !== 200) return 0;
    const data = new Uint8Array(xhr.response);
    const at = _malloc(data.length);
    HEAPU8.set(data, at);
    HEAPU32[bytes >> 2] = at;
    return data.length;
});

double Now() {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

void Fail(const char *what) {
    std::printf("RESULT fail: %s: %s\n", what, fvr_last_error());
}

void Probe() {
    const double start = Now();
    fvr_context_desc desc{};
    desc.size = sizeof desc;
    desc.files = &fvweb::WebFiles();
    fvr_context context = nullptr;
    if (fvr_context_create(&desc, &context) != FVR_OK) return Fail("context");
    std::printf("context %.0f ms\n", Now() - start);

    void *replayBytes = nullptr;
    const int replaySize = fvw_fetch("replay.Replay.Gbx", &replayBytes);
    if (replaySize <= 0) return Fail("replay file");
    fvr_replay replay = nullptr;
    if (fvr_replay_read(context, replayBytes, static_cast<std::size_t>(replaySize), &replay) != FVR_OK) {
        return Fail("replay");
    }
    const void *mapBytes = nullptr;
    std::size_t mapSize = 0u;
    if (fvr_replay_get_challenge(replay, &mapBytes, &mapSize) != FVR_OK) return Fail("replay map");
    fvr_map_desc map{};
    map.size = sizeof map;
    map.bytes = mapBytes;
    map.byte_count = mapSize;
    fvr_race race = nullptr;
    const double load = Now();
    if (fvr_race_create(context, &map, &race) != FVR_OK) return Fail("race");
    std::printf("race %.0f ms\n", Now() - load);
    fvr_replay_info info{};
    info.size = sizeof info;
    fvr_replay_get_info(replay, &info);
    fvr_race_set_controls(race, info.controls, info.control_count);
    const std::uint32_t ms = std::getenv("FVW_PROBE_MS") ? std::atoi(std::getenv("FVW_PROBE_MS")) : 3000u;

    const std::uint32_t width = 1280u, height = 720u;
    fvr_target_desc targetDesc{};
    targetDesc.size = sizeof targetDesc;
    targetDesc.width = width;
    targetDesc.height = height;
    targetDesc.format = FVR_FORMAT_RGBA8;
    fvr_target target = nullptr;
    if (fvr_target_create(context, &targetDesc, &target) != FVR_OK) return Fail("target");
    std::vector<std::uint8_t> pixels(width * height * 4u);
    // Every frame from the countdown, as a player sees them (60 a second):
    // what carries from frame to frame (flares, HUD counters) settles so.
    const std::uint32_t frameMs = 1000u / 60u;
    std::uint32_t raceMs = 0u;
    double drawing = 0.0;
    int frames = 0;
    for (double clock = 0.0; clock <= 2600.0 + ms; clock += 1000.0 / 60.0) {
        const std::uint32_t wanted = clock > 2600.0 ? static_cast<std::uint32_t>(clock - 2600.0) / 10u * 10u : 0u;
        if (wanted > raceMs) {
            fvr_race_step(race, (wanted - raceMs) / 10u);
            raceMs = wanted;
        }
        fvr_race_view view{};
        view.size = sizeof view;
        view.flags = FVR_RACE_VIEW_HUD | FVR_RACE_VIEW_INTERFACE_TIME;
        view.camera = 1u;
        view.clock_ms = clock;
        view.interface_time_ms = static_cast<std::int64_t>(clock);
        const double drawn = Now();
        if (fvr_race_render(race, target, &view, nullptr) != FVR_OK) return Fail("render");
        drawing += Now() - drawn;
        ++frames;
        if (frames == 1) std::printf("first frame %.0f ms\n", Now() - drawn);
    }
    (void)frameMs;
    if (fvr_target_read_pixels(target, FVR_FORMAT_RGBA8, pixels.data(), pixels.size(), 0u) != FVR_OK) {
        return Fail("read pixels");
    }
    std::printf("frames %d, %.1f ms a frame\n", frames, drawing / frames);
    const vkweb::ExecuteStats &stats = vkweb::Stats();
    std::printf("gpu thread: %.1f ms encoding, %.1f ms waiting to start, %llu submits, %llu draws (per frame %.1f / %.1f ms, %.0f draws)\n",
                stats.executeMs, stats.waitMs, static_cast<unsigned long long>(stats.submits),
                static_cast<unsigned long long>(stats.draws), stats.executeMs / frames, stats.waitMs / frames,
                static_cast<double>(stats.draws) / frames);
    std::printf("per frame: %.0f setBindGroup, %.0f createBindGroup, %.0f setPipeline, %.0f other, %.1f ms preparing\n",
                double(stats.setBindGroups) / frames, double(stats.createBindGroups) / frames,
                double(stats.setPipelines) / frames, double(stats.otherCalls) / frames, stats.prepareMs / frames);
    std::printf("per frame: %.1f ms from submission to done (summed over submissions), %.1f ms waiting for fences (%.1f waits)\n",
                stats.gpuMs / frames, stats.fenceWaitMs / frames, double(stats.fenceWaits) / frames);
    std::printf("per frame: %.1f ms flushing, %.0f uploads (%.0f KB), %.1f readbacks (%.0f KB)\n", stats.flushMs / frames,
                double(stats.uploads) / frames, double(stats.uploadBytes) / frames / 1024.0,
                double(stats.readbacks) / frames, double(stats.readbackBytes) / frames / 1024.0);
    // The frame's alpha is the game's back buffer's (not coverage): opaque here.
    for (std::size_t i = 3; i < pixels.size(); i += 4u) pixels[i] = 255u;
    std::uint64_t hash = 1469598103934665603ull;
    std::uint32_t lit = 0u;
    for (std::size_t i = 0; i < pixels.size(); ++i) hash = (hash ^ pixels[i]) * 1099511628211ull;
    for (std::size_t i = 0; i < pixels.size(); i += 4u) lit += (pixels[i] | pixels[i + 1] | pixels[i + 2]) != 0u;
    MAIN_THREAD_EM_ASM({
        const canvas = document.createElement("canvas");
        canvas.width = $1;
        canvas.height = $2;
        const image = new ImageData(new Uint8ClampedArray(HEAPU8.slice($0, $0 + $1 * $2 * 4)), $1, $2);
        canvas.getContext("2d").putImageData(image, 0, 0);
        console.log("PNG " + canvas.toDataURL("image/png"));
    }, pixels.data(), width, height);
    std::printf("RESULT ok lit=%u hash=%016llx total=%.0f ms\n", lit, static_cast<unsigned long long>(hash),
                Now() - start);
}

}  // namespace

int main() {
    // The renderer's paths that WebGPU has no form for stay off.
    if (std::getenv("FVW_NO_BATCH") != nullptr) setenv("FOREVERVIEWER_BATCH", "0", 0);
    setenv("FVW_FOLD_LOG", "1", 0);
    setenv("FVW_FILES_LOG", "1", 0);
    setenv("FOREVERVIEWER_RESIDENT", "0", 0);
    setenv("FOREVERVIEWER_PACKETS", "0", 0);
    setenv("FOREVERVIEWER_DRAW_THREADS", "0", 0);
    setenv("FOREVERVIEWER_VK_KICK_US", "0", 0);
    setenv("FOREVERVIEWER_LIGHTMAP_GPU_NO_INTERLOCK", "1", 0);
    vkweb::Start([](bool ok, const std::string &message) {
        if (!ok) {
            std::printf("RESULT fail: %s\n", message.c_str());
            return;
        }
        std::thread(Probe).detach();
    });
    return 0;
}
