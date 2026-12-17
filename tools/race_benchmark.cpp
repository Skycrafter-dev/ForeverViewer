// foreverviewer-race-benchmark: plays replays through the embed race API on a
// headless Vulkan device and measures what a game sees: frames per second at a
// fixed resolution, with CPU submission and GPU time per frame. With --dump it
// also writes frames, so a renderer change can be checked pixel for pixel
// against an earlier build.
//
//   foreverviewer-race-benchmark --packs DIR [--game-data DIR]
//       [--downloads DIR] [--cache DIR]
//       [--width W] [--height H] [--camera 1|2|3] [--seconds S]
//       [--device N] [--dump DIR --dump-every N] [--frame-ms MS] (--dump: also with --gameplay)
//       [--window [--vsync]] [--load-only] [--lighting-background] [--figure-messages]
//       [--gameplay N | --start S[,S...]] [--window-seconds S] [--warmup-frames N]
//       [--crowd N --crowd-file F.fvcp [--crowd-scatter F] [--crowd-copy-ms M] [--crowd-skin S]...
//        [--crowd-no-shadows] [--crowd-shared-reflections] [--crowd-shared-light-from-map] [--crowd-no-flares]
//        [--crowd-no-glass] [--crowd-no-wheels] [--crowd-detail PIXELS] [--crowd-raster] [--crowd-shadow-rays]]
//       [--flares-hidden-by-glass]
//       [--ghost-pose X,Y,Z,W,QX,QY,QZ] [--ghost-skin S]
//       [--crowd-generate --crowd-file F.fvcp [--crowd-runs K] [--crowd-seed S] [--crowd-step MS] [--crowd-ticks T]]
//       REPLAY...
//
// --gameplay N measures N windows of --window-seconds (default 2) spread
// evenly over the whole replay, after one load; --start S one window from
// race time S (a list: one window from each). Both are ghost-driven: the car follows the replay's recorded
// ghost (Race::FollowGhost), so any moment is reached without simulating up
// to it. Each window starts with --warmup-frames (default 20) frames that
// are not counted. Prints each window's fps and frame times and the
// frame-weighted fps over all windows. --physics simulates to the windows
// instead (the race steps there; only practical near the start), to see
// what the ghost-driven mode leaves out.
//
// --crowd N adds a crowd of N ghost cars following the runs of a packed
// crowd file (see Arguments for how they are placed); --crowd-generate
// makes such a file from the replay's controls, perturbed, simulated on the
// CPU (tools/crowd_generate.cpp makes them on the GPU).
//
// --figure-messages detects the car's figures for the race HUD's figure
// messages (Options::raceFigureMessages).
//
// --lighting-background bakes a light map missing from the cache in the
// background (Options::lightingInBackground) and prints the frame times
// and busy CPU while it bakes and after it arrived.
//
// --window presents each frame in a window (uncapped: immediate or mailbox
// presentation; --vsync waits for vertical blank), as a game shows them.
// --load-only stops after the first frame (load timing).
//
// A replay's track is the Challenge.Gbx next to it with the same name, or the
// one named after it as REPLAY::CHALLENGE. A replay without inputs (a ghost
// only) holds accelerate instead, which still shows the track's start. Frames
// follow a 60 Hz presentation clock (--frame-ms sets its step), as a game at
// 60 fps would show them, but render back to back as fast as the renderer
// allows.

#include <time.h>
#if defined(_WIN32)
#include <windows.h>
#undef near
#undef far
#endif

#include <algorithm>
#include <memory>
#include <thread>
#include <random>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <type_traits>
#include <string>
#include <vector>

#include <foreverviewer/embed.h>

#include "app/embed/embed_internal.h"
#include "app/viewer/renderer.h"
#include "app/vk/gpu.h"
#include "app/vk/load_profile.h"
#include "app/vk/presenter.h"

#define GLFW_INCLUDE_VULKAN
#include <GLFW/glfw3.h>
#include "app/viewer/draw_profile.h"
#include "app/viewer/texture_load_profile.h"
#include "format/config/system_config_display_gbx_reader.h"
#include "app/viewer/parity_display.h"

namespace fe = foreverviewer::embed;
namespace sandbox = forevervalidator::experimental;

namespace {

using Clock = std::chrono::steady_clock;

constexpr double CountdownMs = 2600.0;
constexpr double DefaultFrameMs = 1000.0 / 60.0;

struct Arguments {
    std::string packs;
    std::string gameData;
    std::string downloads;
    std::string cache;
    int width = 1920;
    int height = 1080;
    int camera = 1;
    double seconds = 0.0;  // 0: the whole replay
    int device = -1;       // -1: the first device that is not software
    std::string dump;
    int dumpEvery = 60;
    double frameMs = DefaultFrameMs;
    bool window = false;
    bool vsync = false;
    bool loadOnly = false;  // stop after the first frame (load timing)
    bool lightingInBackground = false;
    bool figureMessages = false;
    int gameplay = 0;         // windows over the whole replay, ghost-driven
    std::vector<double> starts;  // --start: one ghost-driven window from each of these race times (s)
    double windowSeconds = 2.0;
    int warmupFrames = 20;
    bool physics = false;     // windows reached by simulating, not by the ghost
    // --crowd N: N ghost cars more, following the runs of --crowd-file
    // (car i run i % runs); --crowd-scatter F: that share of the runs
    // started before the race, anywhere along their first 11.7 s;
    // --crowd-copy-ms M: a run's further cars start M ms after each other
    // (else within 3 s after it, at random).
    long crowd = 0;
    std::string crowdFile;
    // --crowd-skin S (each a skin, as SetVehicleSkin takes one): car i
    // takes skin 1 + i % skins (none: the car's own).
    std::vector<std::string> crowdSkins;
    // The crowd's options (CrowdOptions): --crowd-no-shadows,
    // --crowd-shared-reflections, --crowd-shared-light-from-map,
    // --crowd-no-flares, --crowd-no-glass, --crowd-no-wheels, --crowd-detail
    // PIXELS, --crowd-raster.
    fe::CrowdOptions crowdOptions;
    // --flares-hidden-by-glass: the cars' glass hides the flares behind it.
    bool flaresHiddenByGlass = false;
    // --ghost-pose X,Y,Z,W,QX,QY,QZ: the ghost car held at that pose;
    // --ghost-skin S: its skin.
    std::optional<fe::GhostPose> ghostPose;
    std::string ghostSkin;
    double crowdScatter = 0.0;
    double crowdCopyMs = -1.0;
    // --crowd-generate: K runs (--crowd-runs) of the replay's controls,
    // perturbed (--crowd-seed), simulated for --crowd-ticks and kept every
    // --crowd-step ms, written to --crowd-file; then stop.
    bool crowdGenerateOnly = false;
    int crowdRuns = 64;
    std::uint32_t crowdSeed = 1u;
    std::uint32_t crowdStepMs = 100u;
    std::uint32_t crowdTicks = 1500u;
    std::vector<std::string> replays;
};

std::optional<Arguments> Parse(int argc, char **argv) {
    Arguments arguments;
    for (int index = 1; index < argc; ++index) {
        const std::string argument = argv[index];
        const bool hasValue = index + 1 < argc;
        if (argument == "--packs" && hasValue) {
            arguments.packs = argv[++index];
        } else if (argument == "--game-data" && hasValue) {
            arguments.gameData = argv[++index];
        } else if (argument == "--downloads" && hasValue) {
            arguments.downloads = argv[++index];
        } else if (argument == "--cache" && hasValue) {
            arguments.cache = argv[++index];
        } else if (argument == "--width" && hasValue) {
            arguments.width = std::atoi(argv[++index]);
        } else if (argument == "--height" && hasValue) {
            arguments.height = std::atoi(argv[++index]);
        } else if (argument == "--camera" && hasValue) {
            arguments.camera = std::atoi(argv[++index]);
        } else if (argument == "--seconds" && hasValue) {
            arguments.seconds = std::atof(argv[++index]);
        } else if (argument == "--device" && hasValue) {
            arguments.device = std::atoi(argv[++index]);
        } else if (argument == "--dump" && hasValue) {
            arguments.dump = argv[++index];
        } else if (argument == "--dump-every" && hasValue) {
            arguments.dumpEvery = std::max(1, std::atoi(argv[++index]));
        } else if (argument == "--load-only") {
            arguments.loadOnly = true;
        } else if (argument == "--frame-ms" && hasValue) {
            arguments.frameMs = std::max(0.1, std::atof(argv[++index]));
        } else if (argument == "--window") {
            arguments.window = true;
        } else if (argument == "--vsync") {
            arguments.vsync = true;
        } else if (argument == "--lighting-background") {
            arguments.lightingInBackground = true;
        } else if (argument == "--figure-messages") {
            arguments.figureMessages = true;
        } else if (argument == "--gameplay" && hasValue) {
            arguments.gameplay = std::max(1, std::atoi(argv[++index]));
        } else if (argument == "--start" && hasValue) {
            for (const char *at = argv[++index]; *at != '\0';) {
                char *end = nullptr;
                arguments.starts.push_back(std::max(0.0, std::strtod(at, &end)));
                if (end == at) break;
                at = *end == ',' ? end + 1 : end;
            }
        } else if (argument == "--window-seconds" && hasValue) {
            arguments.windowSeconds = std::max(0.1, std::atof(argv[++index]));
        } else if (argument == "--crowd" && hasValue) {
            arguments.crowd = std::atol(argv[++index]);
        } else if (argument == "--crowd-runs" && hasValue) {
            arguments.crowdRuns = std::atoi(argv[++index]);
        } else if (argument == "--crowd-step" && hasValue) {
            arguments.crowdStepMs = static_cast<std::uint32_t>(std::max(1, std::atoi(argv[++index]) / 10)) * 10u;
        } else if (argument == "--crowd-ticks" && hasValue) {
            arguments.crowdTicks = static_cast<std::uint32_t>(std::max(1, std::atoi(argv[++index])));
        } else if (argument == "--crowd-file" && hasValue) {
            arguments.crowdFile = argv[++index];
        } else if (argument == "--crowd-scatter" && hasValue) {
            arguments.crowdScatter = std::clamp(std::atof(argv[++index]), 0.0, 1.0);
        } else if (argument == "--crowd-no-shadows") {
            arguments.crowdOptions.shadows = false;
        } else if (argument == "--crowd-shared-reflections") {
            arguments.crowdOptions.ownReflections = false;
        } else if (argument == "--crowd-shared-light-from-map") {
            arguments.crowdOptions.ownLightFromMap = false;
        } else if (argument == "--crowd-no-flares") {
            arguments.crowdOptions.flares = false;
        } else if (argument == "--crowd-no-glass") {
            arguments.crowdOptions.glass = false;
        } else if (argument == "--crowd-no-wheels") {
            arguments.crowdOptions.wheels = false;
        } else if (argument == "--crowd-detail" && hasValue) {
            arguments.crowdOptions.detailPixels = static_cast<float>(std::atof(argv[++index]));
        } else if (argument == "--crowd-raster") {
            arguments.crowdOptions.rays = false;
        } else if (argument == "--crowd-shadow-rays") {
            arguments.crowdOptions.shadowDepthFromRays = true;
        } else if (argument == "--flares-hidden-by-glass") {
            arguments.flaresHiddenByGlass = true;
        } else if (argument == "--crowd-skin" && hasValue) {
            arguments.crowdSkins.push_back(argv[++index]);
        } else if (argument == "--ghost-skin" && hasValue) {
            arguments.ghostSkin = argv[++index];
        } else if (argument == "--crowd-copy-ms" && hasValue) {
            arguments.crowdCopyMs = std::max(0.0, std::atof(argv[++index]));
        } else if (argument == "--ghost-pose" && hasValue) {
            fe::GhostPose pose;
            if (std::sscanf(argv[++index], "%f,%f,%f,%f,%f,%f,%f", &pose.position.x, &pose.position.y, &pose.position.z,
                            &pose.rotation.w, &pose.rotation.x, &pose.rotation.y, &pose.rotation.z) != 7) {
                std::fprintf(stderr, "--ghost-pose takes X,Y,Z,W,QX,QY,QZ\n");
                return std::nullopt;
            }
            arguments.ghostPose = pose;
        } else if (argument == "--crowd-generate") {
            arguments.crowdGenerateOnly = true;
        } else if (argument == "--crowd-seed" && hasValue) {
            arguments.crowdSeed = static_cast<std::uint32_t>(std::atol(argv[++index]));
        } else if (argument == "--physics") {
            arguments.physics = true;
        } else if (argument == "--warmup-frames" && hasValue) {
            arguments.warmupFrames = std::max(0, std::atoi(argv[++index]));
        } else if (!argument.empty() && argument[0] != '-') {
            arguments.replays.push_back(argument);
        } else {
            return std::nullopt;
        }
    }
    if (arguments.packs.empty() || arguments.replays.empty() ||
        arguments.width <= 0 || arguments.height <= 0) {
        return std::nullopt;
    }
    return arguments;
}

bool ReadFile(const std::filesystem::path &path,
              std::vector<std::uint8_t> *bytes) {
    std::ifstream file(path, std::ios::binary);
    if (!file) return false;
    bytes->assign(std::istreambuf_iterator<char>(file), {});
    return true;
}

// A Vulkan device, as a game's renderer shares: headless, or with a window
// to present in.
struct Vulkan {
    GLFWwindow *window = nullptr;
    std::unique_ptr<foreverviewer::vk::Device> device;
    std::unique_ptr<foreverviewer::vk::Context> context;
    std::unique_ptr<foreverviewer::vk::Gpu> gpu;
    std::unique_ptr<foreverviewer::vk::Presenter> presenter;
};

bool CreateVulkan(int wanted, const Arguments &arguments, Vulkan *vulkan) {
    try {
        foreverviewer::vk::DeviceOptions options;
        options.validation = std::getenv("FOREVERVIEWER_VK_VALIDATION") != nullptr;
        if (wanted >= 0) options.physicalDeviceIndex = static_cast<std::uint32_t>(wanted);
        if (arguments.window) {
            if (!glfwInit()) throw std::runtime_error("no window system");
            glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
            glfwWindowHint(GLFW_RESIZABLE, GLFW_FALSE);
            vulkan->window = glfwCreateWindow(arguments.width, arguments.height, "race benchmark", nullptr, nullptr);
            if (vulkan->window == nullptr) throw std::runtime_error("window creation failed");
            std::uint32_t count = 0u;
            const char **extensions = glfwGetRequiredInstanceExtensions(&count);
            options.instanceExtensions.assign(extensions, extensions + count);
            options.createSurface = [vulkan](VkInstance instance) {
                VkSurfaceKHR surface = VK_NULL_HANDLE;
                return glfwCreateWindowSurface(instance, vulkan->window, nullptr, &surface) == VK_SUCCESS
                        ? surface : VK_NULL_HANDLE;
            };
        }
        vulkan->device = std::make_unique<foreverviewer::vk::Device>(options);
        vulkan->context = std::make_unique<foreverviewer::vk::Context>(
                *vulkan->device, foreverviewer::Renderer::RecordingThreads());
        vulkan->gpu = std::make_unique<foreverviewer::vk::Gpu>(*vulkan->context);
        if (arguments.window) {
            vulkan->presenter = std::make_unique<foreverviewer::vk::Presenter>(
                    *vulkan->gpu, static_cast<std::uint32_t>(arguments.width),
                    static_cast<std::uint32_t>(arguments.height), arguments.vsync);
        }
        std::printf("device: %s, Vulkan\n", vulkan->device->Name().c_str());
        return true;
    } catch (const std::exception &failure) {
        std::fprintf(stderr, "no usable Vulkan device: %s\n", failure.what());
        return false;
    }
}

// The replay's driving, as host controls on the race's own timeline.
bool ReplayControls(const fe::Options &options,
                    const std::vector<std::uint8_t> &replay,
                    const std::string &name,
                    std::vector<fe::ControlEvent> *controls,
                    std::uint32_t *finishMs, std::string *error) {
    namespace detail = fe::detail;
    detail::Installation installation;
    if (!detail::OpenInstallation(options, &installation, error)) return false;
    auto created = sandbox::CreatePhysicsSandbox(
            std::move(*installation.assets), installation.sandboxOptions);
    if (!created) {
        *error = detail::SandboxErrorText(created.Error());
        return false;
    }
    sandbox::PhysicsSandbox physics = std::move(created).Value();
    auto loaded = physics.LoadReplay(
            {reinterpret_cast<const std::byte *>(replay.data()),
             replay.size()},
            forevervalidator::ReplayIdentity{name});
    if (!loaded) {
        *error = detail::SandboxErrorText(loaded.Error());
        return false;
    }
    auto inputs = physics.ReadInputs();
    if (!inputs) {
        *error = detail::SandboxErrorText(inputs.Error());
        return false;
    }
    // Replay times count from the race start, which the canonical timeline
    // puts at 0. Physics takes an input at the first tick at or after it.
    std::int32_t start = 0;
    if (std::getenv("RACE_BENCHMARK_INPUTS") != nullptr) {
        for (const auto &input : inputs.Value()) {
            std::printf("input %d action %d kind %d switch %d analog %d\n",
                        input.timeMs, static_cast<int>(input.action),
                        static_cast<int>(input.value.kind),
                        static_cast<int>(input.value.switchState),
                        static_cast<int>(input.value.analog));
        }
    }
    for (const auto &input : inputs.Value()) {
        if (input.action == sandbox::PhysicsSandboxInputAction::RaceRunning) {
            start = input.timeMs;
            break;
        }
    }
    using Action = sandbox::PhysicsSandboxInputAction;
    using Switch = sandbox::PhysicsSandboxSwitchState;
    for (const auto &input : inputs.Value()) {
        fe::ControlEvent event;
        const std::int32_t timeMs = input.timeMs - start;
        if (timeMs < 0) continue;
        event.timeMs = (timeMs + 9) / 10 * 10;
        const bool pressed = input.value.switchState == Switch::Pressed;
        switch (input.action) {
        case Action::Accelerate:
            event.control = fe::Control::Accelerate;
            event.value = pressed;
            break;
        case Action::Brake:
            event.control = fe::Control::Brake;
            event.value = pressed;
            break;
        case Action::SteerLeft:
            event.control = fe::Control::SteerLeft;
            event.value = pressed;
            break;
        case Action::SteerRight:
            event.control = fe::Control::SteerRight;
            event.value = pressed;
            break;
        case Action::Steer:
            event.control = fe::Control::Steer;
            event.value = input.value.analog;
            break;
        case Action::Gas:
            event.control = fe::Control::Gas;
            event.value = input.value.analog;
            break;
        case Action::Respawn:
            event.control = fe::Control::Respawn;
            event.value = pressed;
            break;
        default:
            continue;
        }
        controls->push_back(event);
    }
    // The replay's own result, from its XML header.
    const std::string text(replay.begin(), replay.end());
    const std::size_t best = text.find("best=\"");
    *finishMs = best == std::string::npos
            ? 0u
            : static_cast<std::uint32_t>(
                      std::strtoul(text.c_str() + best + 6, nullptr, 10));
    return true;
}

void PrintDisplayProfile(const fe::Options &options) {
    fe::detail::Installation installation;
    std::string error;
    forevervalidator::config::SystemConfigDisplay display;
    if (!fe::detail::OpenInstallation(options, &installation, &error) ||
        !forevervalidator::config::DecodeSystemConfigDisplayGbx(
                installation.displayConfig.data(),
                installation.displayConfig.size(), &display, &error)) {
        std::printf("display profile unreadable: %s\n", error.c_str());
        return;
    }
    foreverviewer::ApplyParityDisplayTarget(display);
    std::printf("parity display (source profile \"%s\"): antialias %u texture %u shader %u "
                "anisotropy %u shadow %u lightmap %u/%u lightfrommap %u "
                "vehicle %u particles %u postprocess %u, tree hq %d "
                "geometry %d/%d, effects %d colors %d motion blur %d bloom %d\n",
                display.activeProfileName.c_str(), display.antiAliasQuality,
                display.textureQuality, display.shaderQuality,
                display.anisotropicFilterQuality, display.shadowQuality,
                display.lightMapQuality, display.lightMapCompute,
                display.lightFromMap, display.vehicleQuality,
                display.vehicleParticleQuality, display.postProcessQuality,
                display.treeAlwaysHighQuality, display.waterGeometry,
                display.stadiumWaterGeometry, display.postProcessEffects,
                display.colorEffects, display.motionBlur, display.bloom);
}

double ThreadCpuMs() {
#if defined(_WIN32)
    FILETIME created, exited, kernel, user;
    GetThreadTimes(GetCurrentThread(), &created, &exited, &kernel, &user);
    const auto ticks = [](const FILETIME &t) {
        return (static_cast<std::uint64_t>(t.dwHighDateTime) << 32) | t.dwLowDateTime;
    };
    return static_cast<double>(ticks(kernel) + ticks(user)) / 1.0e4;
#else
    timespec now{};
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &now);
    return static_cast<double>(now.tv_sec) * 1000.0 +
           static_cast<double>(now.tv_nsec) / 1.0e6;
#endif
}

struct Stats {
    double mean = 0.0, p50 = 0.0, p95 = 0.0, p99 = 0.0, max = 0.0;
};

Stats Summarize(std::vector<double> values) {
    Stats stats;
    if (values.empty()) return stats;
    std::sort(values.begin(), values.end());
    for (const double value : values) stats.mean += value;
    stats.mean /= static_cast<double>(values.size());
    const auto at = [&](double q) {
        return values[std::min(values.size() - 1,
                               static_cast<std::size_t>(
                                       q * static_cast<double>(values.size())))];
    };
    stats.p50 = at(0.50);
    stats.p95 = at(0.95);
    stats.p99 = at(0.99);
    stats.max = values.back();
    return stats;
}

void Print(const char *name, const Stats &stats) {
    std::printf("  %-4s ms  mean %6.2f  p50 %6.2f  p95 %6.2f  p99 %6.2f  "
                "max %7.2f\n",
                name, stats.mean, stats.p50, stats.p95, stats.p99, stats.max);
}

// Experiment: K runs made from the replay's controls, each perturbed by its
// own random steering pulses, lifts and brake taps (run 0 unchanged), and
// simulated from the start; their poses every 10 ms.
// Experiment: a run's controls: the replay's with the run's own random
// steering pulses, lifts and brake taps (run 0 unchanged).
std::vector<fe::ControlEvent> PerturbedControls(const std::vector<fe::ControlEvent> &base, int run, std::uint32_t seed,
                                                std::uint32_t ticks) {
    const auto steerAt = [&](std::int32_t timeMs) {
        std::int32_t value = 0;
        for (const auto &event : base)
            if (event.timeMs <= timeMs && event.control == fe::Control::Steer) value = event.value;
        return value;
    };
    std::mt19937 random(seed * 1000003u + static_cast<std::uint32_t>(run));
    std::vector<fe::ControlEvent> controls = base;
    const auto at = [&](std::int32_t low, std::int32_t high) {
        return std::uniform_int_distribution<std::int32_t>(low / 10, high / 10)(random) * 10;
    };
    const std::int32_t lastMs = static_cast<std::int32_t>(ticks) * 10 - 2000;
    if (run > 0) {
        const int pulses = std::uniform_int_distribution<int>(1, 6)(random);
        for (int pulse = 0; pulse < pulses; ++pulse) {
            const std::int32_t from = at(0, lastMs), width = at(20, 400);
            const float amount = std::uniform_real_distribution<float>(0.05f, 1.0f)(random) *
                    (random() & 1u ? 1.0f : -1.0f);
            controls.push_back({from, fe::Control::Steer,
                                std::clamp(steerAt(from) + static_cast<std::int32_t>(amount * 65536.0f), -65536, 65536)});
            controls.push_back({from + width, fe::Control::Steer, steerAt(from + width)});
        }
        if (std::uniform_real_distribution<float>(0.0f, 1.0f)(random) < 0.3f) {
            const std::int32_t from = at(0, lastMs);
            controls.push_back({from, fe::Control::Accelerate, 0});
            controls.push_back({from + at(100, 500), fe::Control::Accelerate, 1});
        }
        if (std::uniform_real_distribution<float>(0.0f, 1.0f)(random) < 0.2f) {
            const std::int32_t from = at(0, lastMs);
            controls.push_back({from, fe::Control::Brake, 1});
            controls.push_back({from + at(50, 300), fe::Control::Brake, 0});
        }
        std::stable_sort(controls.begin(), controls.end(), [](const auto &a, const auto &b) { return a.timeMs < b.timeMs; });
    }
    return controls;
}

std::vector<std::vector<fe::GhostPose>> GenerateCrowdRuns(const fe::Race &race, int runs, std::uint32_t ticks,
                                                         std::uint32_t seed, std::uint32_t every, std::string *error) {
    const fe::Race::Snapshot start = race.Save();
    const std::vector<fe::ControlEvent> base = race.Controls();
    auto root = fe::RaceSimulation::Create(race, error);
    if (!root) return {};
    std::vector<std::vector<fe::GhostPose>> result(static_cast<std::size_t>(std::max(0, runs)));
    const unsigned threads = std::max(1u, std::thread::hardware_concurrency());
    std::vector<std::unique_ptr<fe::RaceSimulation>> sims;
    for (unsigned t = 0; t < threads; ++t) {
        auto sim = root->Clone(error);
        if (!sim) return {};
        sims.push_back(std::move(sim));
    }
    std::atomic<int> next{0};
    std::atomic<bool> failed{false};
    const auto work = [&](unsigned thread) {
        fe::RaceSimulation &sim = *sims[thread];
        std::string localError;
        for (int run; (run = next++) < runs && !failed;) {
            const std::vector<fe::ControlEvent> controls = PerturbedControls(base, run, seed, ticks);
            if (!sim.Restore(start, &localError) || !sim.SetControls(controls, &localError)) {
                failed = true;
                break;
            }
            auto &poses = result[static_cast<std::size_t>(run)];
            const auto record = [&] {
                const fe::RaceState &state = sim.State();
                poses.push_back({state.position, state.rotation, state.brake});
            };
            poses.reserve(ticks / every + 2u);
            record();
            for (std::uint32_t tick = 1; tick <= ticks; ++tick) {
                if (!sim.Step(&localError)) { failed = true; break; }
                if (tick % every == 0u) record();
            }
        }
        if (failed && error->empty()) *error = localError;
    };
    std::vector<std::thread> pool;
    for (unsigned t = 0; t < threads; ++t) pool.emplace_back(work, t);
    for (auto &thread : pool) thread.join();
    if (failed) return {};
    return result;
}

// The crowd's cars: car i follows run i % runs. A run's first car starts
// with the race, or (--crowd-scatter, that share of the runs) up to 11.7 s
// before it; its further cars start --crowd-copy-ms after each other, or
// within 3 s after it at random.
std::vector<fe::CrowdCar> CrowdCars(const Arguments &arguments, std::uint32_t runs) {
    const auto mix = [](std::uint32_t h) {
        h ^= h >> 15; h *= 2246822519u; h ^= h >> 13; h *= 3266489917u; h ^= h >> 16;
        return h;
    };
    std::vector<fe::CrowdCar> cars(static_cast<std::size_t>(std::max(0l, arguments.crowd)));
    for (std::size_t car = 0u; car < cars.size(); ++car) {
        const std::uint32_t run = static_cast<std::uint32_t>(car % runs), copy = static_cast<std::uint32_t>(car / runs);
        const std::uint32_t h = mix(run * 2654435761u + 0x9e3779b9u);
        double start = 0.0;
        if (arguments.crowdScatter > 0.0 && (h % 10000u) < arguments.crowdScatter * 10000.0)
            start = -static_cast<double>(mix(h) % 1170u) * 10.0;
        if (copy != 0u)
            start += arguments.crowdCopyMs >= 0.0 ? static_cast<double>(copy) * arguments.crowdCopyMs
                                                  : static_cast<double>((mix(static_cast<std::uint32_t>(car)) % 300u) * 10u);
        const std::uint32_t skin = arguments.crowdSkins.empty()
                ? 0u : 1u + static_cast<std::uint32_t>(car % arguments.crowdSkins.size());
        cars[car] = {run, static_cast<std::int32_t>(std::lround(start)), skin};
    }
    return cars;
}

// --gameplay / --start: ghost-driven windows over the replay (see the top).
bool RunGameplay(const Arguments &arguments, const std::string &stem, const std::vector<std::uint8_t> &replay,
                 fe::Race &race, fe::Renderer &renderer, foreverviewer::vk::Gpu &gpu,
                 foreverviewer::vk::TextureId color, int W, int H) {
    std::string error;
    if (arguments.crowd > 0) {
        const auto readStart = Clock::now();
        fe::CrowdRuns runs;
        if (!fe::ReadCrowdRuns(arguments.crowdFile, &runs, &error)) {
            std::printf("%s: crowd: %s\n", stem.c_str(), error.c_str());
            return false;
        }
        std::printf("%s: crowd: %u runs x %u samples (%u ms), %.0f MB, read in %.1f s; %ld cars\n", stem.c_str(),
                    runs.runs, runs.samples, runs.stepMs, runs.words.size() * 4.0 / 1.0e6,
                    std::chrono::duration<double>(Clock::now() - readStart).count(), arguments.crowd);
        auto cars = CrowdCars(arguments, runs.runs);
        renderer.SetRaceCrowdOptions(arguments.crowdOptions);
        if (!renderer.SetRaceCrowd(std::move(runs), std::move(cars), arguments.crowdSkins, &error)) {
            std::printf("%s: crowd: %s\n", stem.c_str(), error.c_str());
            return false;
        }
    }
    if (arguments.ghostPose) renderer.HoldRaceGhost(*arguments.ghostPose);
    if (!arguments.ghostSkin.empty() && !renderer.SetGhostSkin(arguments.ghostSkin, &error)) {
        std::printf("%s: ghost skin: %s\n", stem.c_str(), error.c_str());
        return false;
    }
    if (!race.LoadGhost(replay, &error)) {
        std::printf("%s: gameplay: %s\n", stem.c_str(), error.c_str());
        return false;
    }
    const bool physics = arguments.physics;
    // The race at tick: the ghost's there, or simulated up to it.
    const auto reach = [&](std::uint32_t tick, bool jump) {
        if (!physics) return race.FollowGhost(tick * 10u, jump, &error);
        const std::uint32_t now = race.State().timeMs / 10u;
        if (tick > now && !race.Step(tick - now, &error)) return false;
        if (jump) renderer.ResetRacePresentation();
        return true;
    };
    const double durationMs = race.GhostDurationMs();
    const double windowMs = arguments.windowSeconds * 1000.0;
    std::vector<double> starts;
    if (!arguments.starts.empty()) {
        for (const double start : arguments.starts) starts.push_back(std::min(start * 1000.0, std::max(0.0, durationMs - windowMs)));
    } else {
        for (int window = 0; window < arguments.gameplay; ++window) {
            starts.push_back(std::max(0.0, durationMs - windowMs) * (window + 0.5) / arguments.gameplay);
        }
    }
    std::printf("%s: gameplay: %s, %zu window(s) of %.1f s over a %.0f s ghost; %d warm-up frames each%s\n",
                stem.c_str(), physics ? "physics-driven" : "ghost-driven", starts.size(), arguments.windowSeconds,
                durationMs / 1000.0, arguments.warmupFrames,
                physics ? "" : " (missing against physics: wheel surfaces and slides, turbo, water, collisions, "
                               "respawns; wheel contact assumed, angular speed zero)");
    const int counted = std::max(1, static_cast<int>(windowMs / arguments.frameMs));
    std::vector<double> allCpu, allBusy, allGpu;
    double allWallMs = 0.0;
    long allFrames = 0;
    for (std::size_t window = 0u; window < starts.size(); ++window) {
        const double startMs = std::floor(starts[window] / 10.0) * 10.0;
        if (!reach(static_cast<std::uint32_t>(startMs / 10.0), true)) {
            std::printf("%s: gameplay: %s\n", stem.c_str(), error.c_str());
            return false;
        }
        std::vector<double> cpuMs, busyMs, gpuMs;
        Clock::time_point steadyStart;
        const int frames = arguments.warmupFrames + counted;
        for (int frame = 0; frame < frames; ++frame) {
            const double raceMs = startMs + frame * arguments.frameMs;
            const auto tick = static_cast<std::uint32_t>(raceMs / 10.0);
            if (frame > 0 && !reach(tick, false)) {
                std::printf("%s: gameplay: %s\n", stem.c_str(), error.c_str());
                return false;
            }
            fe::RaceFrame view;
            view.camera = arguments.camera;
            view.clockMs = CountdownMs + raceMs;
            view.interfaceTimeMs = static_cast<std::int64_t>(view.clockMs);
            view.tickBlend = static_cast<float>((raceMs - static_cast<double>(tick) * 10.0) / 10.0);
            if (frame == arguments.warmupFrames) {
                gpu.Vulkan().Drain();
                steadyStart = Clock::now();
            }
            const auto submitStart = Clock::now();
            const double threadStart = ThreadCpuMs();
            gpu.BeginFrame();
            renderer.RenderRace(view, {&gpu.ImageOf(color), W, H});
            gpu.EndFrame();
            if (!arguments.dump.empty() && frame >= arguments.warmupFrames &&
                (frame - arguments.warmupFrames) % arguments.dumpEvery == 0) {
                // --dump: the window's frames every --dump-every, as
                // DIR/STEM/wWW-FFFFFF.ppm (top row first).
                const std::filesystem::path directory = std::filesystem::u8path(arguments.dump) / stem;
                std::filesystem::create_directories(directory);
                const std::vector<std::byte> texels = gpu.Read(gpu.ImageOf(color), 0u, 0u, 0, 0,
                                                               static_cast<std::uint32_t>(W), static_cast<std::uint32_t>(H));
                char name[32];
                std::snprintf(name, sizeof name, "w%02zu-%06d.ppm", window, frame - arguments.warmupFrames);
                std::ofstream out(directory / name, std::ios::binary);
                out << "P6\n" << W << ' ' << H << "\n255\n";
                std::vector<char> row(static_cast<std::size_t>(W) * 3u);
                for (int y = H - 1; y >= 0; --y) {
                    const std::byte *in = texels.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(W) * 4u;
                    for (int x = 0; x < W; ++x) {
                        for (int k = 0; k < 3; ++k) row[static_cast<std::size_t>(x) * 3u + k] = static_cast<char>(in[x * 4 + k]);
                    }
                    out.write(row.data(), static_cast<std::streamsize>(row.size()));
                }
            }
            if (frame >= arguments.warmupFrames) {
                cpuMs.push_back(std::chrono::duration<double, std::milli>(Clock::now() - submitStart).count());
                busyMs.push_back(ThreadCpuMs() - threadStart);
                if (frame >= arguments.warmupFrames + 2) gpuMs.push_back(gpu.Vulkan().LastFrameGpuMs());
            }
        }
        gpu.Vulkan().Drain();
        const double wallMs = std::chrono::duration<double, std::milli>(Clock::now() - steadyStart).count();
        allWallMs += wallMs;
        allFrames += counted;
        allCpu.insert(allCpu.end(), cpuMs.begin(), cpuMs.end());
        allBusy.insert(allBusy.end(), busyMs.begin(), busyMs.end());
        allGpu.insert(allGpu.end(), gpuMs.begin(), gpuMs.end());
        const Stats busy = Summarize(busyMs), gpuStats = Summarize(gpuMs);
        std::printf("  window %2zu at %8.1f s: %7.1f fps over %d frames, busy p50 %6.2f p95 %6.2f, gpu mean %5.2f\n",
                    window, startMs / 1000.0, 1000.0 * counted / wallMs, counted, busy.p50, busy.p95, gpuStats.mean);
        std::fflush(stdout);
    }
    std::printf("  gameplay %.1f fps over %ld frames (frame-weighted, %zu windows)\n",
                1000.0 * static_cast<double>(allFrames) / allWallMs, allFrames, starts.size());
    Print("cpu", Summarize(allCpu));
    Print("busy", Summarize(allBusy));
    Print("gpu", Summarize(allGpu));
    std::fflush(stdout);
    return true;
}

int Run(int argc, char **argv) {
    const std::optional<Arguments> parsed = Parse(argc, argv);
    if (!parsed) {
        std::fprintf(stderr,
                     "usage: %s --packs DIR [--game-data DIR] [--downloads DIR] [--cache DIR] "
                     "[--width W] "
                     "[--height H] [--camera 1|2|3] [--seconds S] "
                     "[--device N] [--dump DIR --dump-every N] [--frame-ms MS] "
                     "[--load-only] [--lighting-background] [--gameplay N | --start S] "
                     "[--window-seconds S] [--warmup-frames N] REPLAY...\n",
                     argv[0]);
        return 2;
    }
    const Arguments &arguments = *parsed;
    Vulkan vulkan;
    const auto deviceStart = Clock::now();
    if (!CreateVulkan(arguments.device, arguments, &vulkan)) return 1;
    const double deviceMs = foreverviewer::LoadProfile::Since(deviceStart);
    foreverviewer::vk::Gpu &gpu = *vulkan.gpu;
    const int W = arguments.width;
    const int H = arguments.height;
    foreverviewer::vk::ImageDesc colorDesc;
    colorDesc.format = VK_FORMAT_R8G8B8A8_UNORM;
    colorDesc.width = static_cast<std::uint32_t>(W);
    colorDesc.height = static_cast<std::uint32_t>(H);
    colorDesc.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    const foreverviewer::vk::TextureId color = gpu.CreateTexture(colorDesc, "benchmark target");

    fe::Options options;
    options.packDirectory = arguments.packs;
    options.gameDataDirectory = arguments.gameData;
    options.downloadDirectory = arguments.downloads;
    options.cacheDirectory = arguments.cache;
    options.gpu = &gpu;
    options.lightingInBackground = arguments.lightingInBackground;
    options.raceFigureMessages = arguments.figureMessages;
    PrintDisplayProfile(options);
    std::string error;
    int failures = 0;
    for (const std::string &argument : arguments.replays) {
        const std::size_t separator = argument.find("::");
        const std::filesystem::path replayFile =
                std::filesystem::u8path(argument.substr(0, separator));
        std::string stem = replayFile.filename().u8string();
        stem = stem.substr(0, stem.find('.'));
        const std::filesystem::path challengeFile =
                separator != std::string::npos
                ? std::filesystem::u8path(argument.substr(separator + 2u))
                : replayFile.parent_path() /
                          std::filesystem::u8path(stem + ".Challenge.Gbx");
        std::vector<std::uint8_t> replay, challenge;
        if (!ReadFile(replayFile, &replay) ||
            !ReadFile(challengeFile, &challenge)) {
            std::printf("%s: replay or challenge unreadable\n", stem.c_str());
            ++failures;
            continue;
        }
        std::vector<fe::ControlEvent> controls;
        std::uint32_t replayFinishMs = 0u;
        if (!ReplayControls(options, replay, stem, &controls, &replayFinishMs,
                            &error)) {
            if (error.find("missing input stream") == std::string::npos) {
                std::printf("%s: replay unusable: %s\n", stem.c_str(),
                            error.c_str());
                ++failures;
                continue;
            }
            std::printf("%s: a ghost without inputs; holding accelerate\n",
                        stem.c_str());
            controls = {{0, fe::Control::Accelerate, 1}};
            replayFinishMs = 0u;
        }
        foreverviewer::LoadProfile::Print(stdout, "replay inputs (not part of the load)");
        const auto raceStart = Clock::now();
        auto race = fe::Race::Create(options, challenge, &error);
        const double raceCreateMs = foreverviewer::LoadProfile::Since(raceStart);
        const double raceMs = raceCreateMs;
        if (!race || !race->SetControls(controls, &error)) {
            std::printf("%s: race: %s\n", stem.c_str(), error.c_str());
            ++failures;
            continue;
        }
        if (arguments.crowdGenerateOnly) {
            const auto generateStart = Clock::now();
            const auto runs = GenerateCrowdRuns(*race, arguments.crowdRuns, arguments.crowdTicks, arguments.crowdSeed,
                                                arguments.crowdStepMs / 10u, &error);
            const double seconds = std::chrono::duration<double>(Clock::now() - generateStart).count();
            if (runs.empty() || arguments.crowdFile.empty() ||
                !fe::WriteCrowdRuns(arguments.crowdFile, fe::PackCrowdRuns(runs, arguments.crowdStepMs), &error)) {
                std::printf("%s: crowd: %s\n", stem.c_str(), error.empty() ? "no --crowd-file" : error.c_str());
                ++failures;
                continue;
            }
            std::printf("%s: crowd: %zu runs x %u ticks simulated in %.1f s (%.0f ticks/s), every %u ms to %s\n",
                        stem.c_str(), runs.size(), arguments.crowdTicks, seconds, runs.size() * arguments.crowdTicks / seconds,
                        arguments.crowdStepMs, arguments.crowdFile.c_str());
            continue;
        }
        const auto rendererStart = Clock::now();
        auto renderer = fe::Renderer::Create(options, &error);
        const double rendererMs = foreverviewer::LoadProfile::Since(rendererStart);
        const auto loadStart = Clock::now();
        if (!renderer || !renderer->LoadRace(*race, &error)) {
            std::printf("%s: load: %s\n", stem.c_str(), error.c_str());
            ++failures;
            continue;
        }
        renderer->SetRaceFlaresHiddenByCarGlass(arguments.flaresHiddenByGlass);
        const double loadMs = std::chrono::duration<double, std::milli>(
                                      Clock::now() - loadStart)
                                      .count();
        if (foreverviewer::TextureLoadProfile::Enabled()) {
            foreverviewer::TextureLoadProfile::Get().Print(stem.c_str());
        }
        if (std::getenv("FOREVERVIEWER_VK_MEMORY") != nullptr) {
            const auto uploads = gpu.Uploads();
            const auto &device = gpu.GetDevice();
            std::printf("%s: race created in %.0f ms; load uploads %llu (%.1f MB), textures %llu, "
                        "immediate submits %llu (%.0f ms)\n%s",
                        stem.c_str(), raceMs, static_cast<unsigned long long>(uploads.uploads),
                        static_cast<double>(uploads.bytes) / (1024.0 * 1024.0),
                        static_cast<unsigned long long>(uploads.textures),
                        static_cast<unsigned long long>(device.ImmediateSubmits()), device.ImmediateMs(),
                        gpu.Vulkan().Memory().Report().c_str());
            const auto byName = gpu.TextureMemoryByName();
            std::printf("  texture memory:");
            for (std::size_t index = 0u; index < byName.size() && index < 12u; ++index) {
                std::printf(" %s %.1f MB;", byName[index].first.empty() ? "(unnamed)" : byName[index].first.c_str(),
                            static_cast<double>(byName[index].second) / (1024.0 * 1024.0));
            }
            std::printf("\n");
        }
        if (arguments.gameplay > 0 || !arguments.starts.empty()) {
            if (!RunGameplay(arguments, stem, replay, *race, *renderer, gpu, color, W, H)) ++failures;
            continue;
        }
        const double lastMs = arguments.seconds > 0.0
                ? arguments.seconds * 1000.0
                : static_cast<double>(replayFinishMs) + 1000.0;
        const int frames = arguments.loadOnly
                ? 1
                : static_cast<int>((CountdownMs + lastMs) / arguments.frameMs);

        std::filesystem::path dumpDirectory;
        if (!arguments.dump.empty()) {
            dumpDirectory = std::filesystem::u8path(arguments.dump) /
                            std::filesystem::u8path(stem);
            std::filesystem::create_directories(dumpDirectory);
        }
        std::vector<double> cpuMs, gpuMs, gpuSpanMs, threadMs;
        cpuMs.reserve(static_cast<std::size_t>(frames));
        gpuMs.reserve(static_cast<std::size_t>(frames));
        // The first frames compile shaders and fill caches; they are timed
        // apart from the steady state.
        constexpr int Warmup = 10;
        double firstFrameMs = 0.0;
        Clock::time_point steadyStart;
        // --lighting-background: frame intervals and busy time while the
        // light map bakes and after it arrived.
        std::vector<double> bakingIntervalMs, bakedIntervalMs, bakingThreadMs, bakedThreadMs;
        double lightingDoneMs = -1.0;
        Clock::time_point previousFrame = loadStart;
        for (int frame = 0; frame < frames; ++frame) {
            const double clockMs = frame * arguments.frameMs;
            const double raceMs = std::max(0.0, clockMs - CountdownMs);
            const auto tick = static_cast<std::uint32_t>(raceMs / 10.0);
            if (race->State().timeMs / 10u < tick) {
                race->Step(tick - race->State().timeMs / 10u, &error);
            }
            fe::RaceFrame view;
            view.camera = arguments.camera;
            view.clockMs = clockMs;
            // The countdown cues fade on the interface clock: the
            // presentation clock keeps frames reproducible run to run.
            view.interfaceTimeMs = static_cast<std::int64_t>(clockMs);
            view.tickBlend = clockMs < CountdownMs
                    ? 1.0f
                    : static_cast<float>(
                              (raceMs - static_cast<double>(tick) * 10.0) /
                              10.0);
            if (frame == Warmup) {
                gpu.Vulkan().Drain();
                steadyStart = Clock::now();
            }
            const auto submitStart = Clock::now();
            const double threadStart = ThreadCpuMs();
            gpu.BeginFrame();
            renderer->RenderRace(view, {&gpu.ImageOf(color), W, H});
            if (vulkan.presenter) {
                vulkan.presenter->Present(gpu.ImageOf(color));
                glfwPollEvents();
            } else {
                gpu.EndFrame();
            }
            const double submitMs = std::chrono::duration<double, std::milli>(
                                            Clock::now() - submitStart)
                                            .count();
            if (frame >= Warmup) threadMs.push_back(ThreadCpuMs() - threadStart);
            if (arguments.lightingInBackground) {
                const auto now = Clock::now();
                const bool pending = renderer->LightingPending();
                if (!pending && lightingDoneMs < 0.0) {
                    lightingDoneMs = std::chrono::duration<double, std::milli>(now - loadStart).count();
                }
                if (frame > 0) {
                    (pending ? bakingIntervalMs : bakedIntervalMs)
                            .push_back(std::chrono::duration<double, std::milli>(now - previousFrame).count());
                    (pending ? bakingThreadMs : bakedThreadMs).push_back(ThreadCpuMs() - threadStart);
                }
                previousFrame = now;
            }
            if (frame == 0) {
                gpu.Vulkan().Drain();
                firstFrameMs = std::chrono::duration<double, std::milli>(
                                       Clock::now() - submitStart)
                                       .count();
                std::printf("%s: load ms: device %.0f (once), race %.0f, renderer %.0f, "
                            "load-race %.0f, first frame %.0f; map to frame %.0f\n",
                            stem.c_str(), deviceMs, raceCreateMs, rendererMs, loadMs, firstFrameMs,
                            raceCreateMs + rendererMs + loadMs + firstFrameMs);
                foreverviewer::LoadProfile::Print(stdout, stem.c_str());
            } else if (frame >= Warmup) {
                cpuMs.push_back(submitMs);
                // The frame retired last (FramesInFlight behind this one).
                if (frame >= Warmup + 2) {
                    gpuMs.push_back(gpu.Vulkan().LastFrameGpuMs());
                    gpuSpanMs.push_back(gpu.Vulkan().LastFrameGpuSpanMs());
                }
            }
            if (!dumpDirectory.empty() && frame % arguments.dumpEvery == 0) {
                std::vector<unsigned char> rgb;
                int w = 0, h = 0;
                if (renderer->ReadPixels(&rgb, &w, &h, &error)) {
                    char name[32];
                    std::snprintf(name, sizeof name, "%06d.ppm", frame);
                    std::ofstream out(dumpDirectory / name, std::ios::binary);
                    out << "P6\n" << w << ' ' << h << "\n255\n";
                    out.write(reinterpret_cast<const char *>(rgb.data()),
                              static_cast<std::streamsize>(rgb.size()));
                }
            }
        }
        gpu.Vulkan().Drain();
        if (arguments.loadOnly) continue;
        const double steadyMs = std::chrono::duration<double, std::milli>(
                                        Clock::now() - steadyStart)
                                        .count();
        const fe::RaceState &end = race->State();
        std::printf("%s: %dx%d camera %d, %d frames, load %.0f ms, first "
                    "frame %.0f ms\n",
                    stem.c_str(), W, H, arguments.camera, frames, loadMs,
                    firstFrameMs);
        std::printf("  race %s at %u ms (replay %u ms)\n",
                    end.finished ? "finished" : "unfinished",
                    end.finished ? end.finishTimeMs : end.timeMs,
                    replayFinishMs);
        std::printf("  %.1f fps over %d frames%s\n",
                    1000.0 * (frames - Warmup) / steadyMs, frames - Warmup,
                    dumpDirectory.empty() ? "" : " (dumping, not comparable)");
        Print("cpu", Summarize(cpuMs));
        Print("busy", Summarize(threadMs));
        Print("gpu", Summarize(gpuMs));
        Print("gpuspan", Summarize(gpuSpanMs));
        if (arguments.lightingInBackground) {
            std::printf("  light map complete %.0f ms after the load started\n", lightingDoneMs);
            std::printf("  while baking: %zu frames\n", bakingIntervalMs.size());
            Print("frame", Summarize(bakingIntervalMs));
            Print("busy", Summarize(bakingThreadMs));
            std::printf("  after: %zu frames\n", bakedIntervalMs.size());
            Print("frame", Summarize(bakedIntervalMs));
            Print("busy", Summarize(bakedThreadMs));
        }
        std::fflush(stdout);
    }
    if (const std::uint32_t errors = vulkan.device->ValidationErrors()) {
        std::printf("validation errors: %u\n", errors);
    }
    return failures == 0 ? 0 : 1;
}

}  // namespace

int main(int argc, char **argv) {
    // Unwinding destroys the renderer and the device; after a device loss
    // that neither waits nor throws.
    try {
        return Run(argc, argv);
    } catch (const foreverviewer::vk::DeviceLost &lost) {
        std::fprintf(stderr, "device lost: %s\n", lost.what());
        return 4;
    } catch (const std::exception &failure) {
        std::fprintf(stderr, "error: %s\n", failure.what());
        return 3;
    }
}
