// Plays a TMUF replay through the race layer (include/foreverviewer/
// render_race.hpp): the replay's controls drive TMUF's physics tick by tick,
// frames show the race as the game does (race camera, countdown, HUD), and
// the finish the simulation reaches is checked against the one the replay
// recorded.
//
//   foreverviewer-example-replay --packs DIR [--game-data DIR] [--cache DIR]
//       [--size WxH] [--out DIR] [--every-ms N]
//       RUN.Replay.Gbx [MAP.Challenge.Gbx]
//
// Without MAP, the map is RUN.Challenge.Gbx next to the replay. With --out,
// a frame every N ms of race time (default 1000) is saved there as PPM.
// Exits with 0 when the run finishes at the replay's time.

#include <foreverviewer/render_race.hpp>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace {

bool ReadFile(const std::string &path, std::vector<unsigned char> *bytes) {
    std::ifstream file(path, std::ios::binary);
    if (!file) return false;
    bytes->assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    return !bytes->empty();
}

bool WritePpm(const std::string &path, const std::vector<unsigned char> &rgb, std::uint32_t width,
              std::uint32_t height) {
    std::ofstream file(path, std::ios::binary);
    file << "P6\n" << width << ' ' << height << "\n255\n";
    file.write(reinterpret_cast<const char *>(rgb.data()), static_cast<std::streamsize>(rgb.size()));
    return static_cast<bool>(file);
}

int Fail(const char *what) {
    std::fprintf(stderr, "%s: %s\n", what, fvr_last_error());
    return 1;
}

std::string FormatTime(std::uint32_t ms) {
    char text[32];
    std::snprintf(text, sizeof text, "%u:%02u.%03u", ms / 60000u, ms / 1000u % 60u, ms % 1000u);
    return text;
}

double MsSince(std::chrono::steady_clock::time_point start) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
}

// The race starts once the presentation clock passes TMUF's countdown.
constexpr double CountdownMs = 2600.0;

}  // namespace

int main(int argc, char **argv) {
    std::string packs, gameData, cache, out, replayPath, mapPath;
    unsigned width = 1280u, height = 720u;
    std::uint32_t everyMs = 1000u;
    for (int i = 1; i < argc; ++i) {
        const std::string argument = argv[i];
        const bool hasValue = i + 1 < argc;
        if (argument == "--packs" && hasValue) packs = argv[++i];
        else if (argument == "--game-data" && hasValue) gameData = argv[++i];
        else if (argument == "--cache" && hasValue) cache = argv[++i];
        else if (argument == "--out" && hasValue) out = argv[++i];
        else if (argument == "--every-ms" && hasValue)
            everyMs = static_cast<std::uint32_t>(std::strtoul(argv[++i], nullptr, 10));
        else if (argument == "--size" && hasValue) {
            if (std::sscanf(argv[++i], "%ux%u", &width, &height) != 2) width = height = 0u;
        } else if (replayPath.empty()) replayPath = argument;
        else mapPath = argument;
    }
    if (packs.empty() || replayPath.empty() || width == 0u || height == 0u || everyMs < 10u) {
        std::fprintf(stderr,
                     "usage: %s --packs DIR [--game-data DIR] [--cache DIR] [--size WxH] [--out DIR] "
                     "[--every-ms N] RUN.Replay.Gbx [MAP.Challenge.Gbx]\n",
                     argv[0]);
        return 2;
    }
    const std::string suffix = ".Replay.Gbx";
    if (mapPath.empty() && replayPath.size() > suffix.size() &&
        replayPath.compare(replayPath.size() - suffix.size(), suffix.size(), suffix) == 0) {
        mapPath = replayPath.substr(0, replayPath.size() - suffix.size()) + ".Challenge.Gbx";
    }

    fvr_context_desc desc = FVR_INIT(fvr_context_desc);
    desc.packs_directory = packs.c_str();
    desc.game_data_directory = gameData.empty() ? nullptr : gameData.c_str();
    desc.cache_directory = cache.empty() ? nullptr : cache.c_str();
    fvr::Context context = fvr::Context::Create(desc);
    if (!context) return Fail("context");

    // The replay: who drove which track, its finish, and its controls on
    // the race timeline.
    std::vector<unsigned char> replayBytes;
    if (!ReadFile(replayPath, &replayBytes)) {
        std::fprintf(stderr, "cannot read %s\n", replayPath.c_str());
        return 1;
    }
    fvr::Replay replay = fvr::Replay::Read(context, replayBytes.data(), replayBytes.size());
    if (!replay) return Fail("replay");
    const fvr_replay_info run = replay.Info();
    std::printf("replay: %s on \"%s\", %s, %u control events\n", run.player, run.track_name,
                run.finished ? FormatTime(run.finish_ms).c_str() : "no finish", run.control_count);

    // The race: the map loaded to drive, standing at race time 0.
    auto start = std::chrono::steady_clock::now();
    fvr::Race race = fvr::Race::Create(context, mapPath.c_str());
    if (!race) return Fail("race");
    std::printf("race loaded in %.0f ms\n", MsSince(start));
    if (!race.SetControls(std::vector<fvr_control_event>(run.controls, run.controls + run.control_count))) {
        return Fail("controls");
    }

    fvr::Target target = fvr::Target::Create(context, width, height);
    if (!target) return Fail("target");

    // Until a second past the recorded finish (or the last input).
    std::uint32_t endMs = run.finished ? run.finish_ms : 0u;
    for (std::uint32_t index = 0u; index < run.control_count; ++index) {
        if (!run.finished && run.controls[index].time_ms > 0) {
            endMs = std::max(endMs, static_cast<std::uint32_t>(run.controls[index].time_ms));
        }
    }
    endMs += 1000u;

    std::uint32_t finishMs = 0u;
    std::uint32_t savedFrames = 0u;
    std::vector<unsigned char> rgb;
    start = std::chrono::steady_clock::now();
    for (std::uint32_t timeMs = 0u;; timeMs += 10u) {
        const fvr_race_state state = race.State();
        if (state.finished && finishMs == 0u) finishMs = state.finish_time_ms;

        if (timeMs % everyMs == 0u) {
            fvr_race_view view = FVR_INIT(fvr_race_view);
            view.flags = FVR_RACE_VIEW_HUD | FVR_RACE_VIEW_INTERFACE_TIME;
            view.camera = 1u;  // TMUF's camera 1 (key 1)
            view.clock_ms = CountdownMs + timeMs;
            view.interface_time_ms = static_cast<std::int64_t>(view.clock_ms);
            if (!race.Render(target, view)) return Fail("render");
            if (!out.empty()) {
                char name[64];
                std::snprintf(name, sizeof name, "/frame-%06u.ppm", timeMs);
                if (!target.ReadPixels(&rgb, width, height, FVR_FORMAT_RGB8)) return Fail("read pixels");
                if (!WritePpm(out + name, rgb, width, height)) {
                    std::fprintf(stderr, "cannot write %s%s\n", out.c_str(), name);
                    return 1;
                }
                ++savedFrames;
            }
            std::printf("%s  %5.1f km/h  checkpoints %u of %u\n", FormatTime(timeMs).c_str(),
                        static_cast<double>(state.forward_speed) * 3.6, state.checkpoints,
                        state.checkpoints_total);
        }
        if (timeMs >= endMs) break;
        if (!race.Step(1u)) return Fail("step");
    }
    context.WaitIdle();
    std::printf("played in %.0f ms\n", MsSince(start));
    if (!out.empty()) std::printf("%u frames saved in %s\n", savedFrames, out.c_str());

    if (!run.finished) {
        std::printf("the replay records no finish; the run %s\n",
                    finishMs ? ("finished in " + FormatTime(finishMs)).c_str() : "did not finish");
        return 0;
    }
    // The race gives TMUF's precise finish time; replays record it rounded
    // down to 10 ms.
    if (finishMs / 10u * 10u == run.finish_ms) {
        std::printf("finished in %s, as the replay\n", FormatTime(finishMs).c_str());
        return 0;
    }
    std::printf("finished in %s, the replay in %s\n", finishMs ? FormatTime(finishMs).c_str() : "(none)",
                FormatTime(run.finish_ms).c_str());
    return 1;
}
