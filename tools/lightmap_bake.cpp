// foreverviewer-lightmap-bake: bakes a track's light map the way the
// renderer would, times it, and compares the GPU bake with the CPU
// reference texel by texel.
//
//   foreverviewer-lightmap-bake --packs DIR [--game-data DIR] [--device N]
//       [--backend gpu|cpu] [--ref DIR] [--atlas N] [--coarse]
//       [--cpu-budget S] [--out DIR] [--max-mean X] [--max-over N:F] TRACK...
//   foreverviewer-lightmap-bake --packs DIR --cache DIR --prebake|--check TRACK...
//   foreverviewer-lightmap-bake --packs DIR [--cache DIR] --show SECONDS TRACK...
//
// TRACK is a .Challenge.Gbx (or REPLAY::CHALLENGE), or scene:MOOD:N[:deco]
// (N Stadium platform blocks, small enough for quick CPU references). The
// bake inputs are the ones the renderer builds when it loads the track (an
// installed light map is ignored). --atlas caps the atlas size (smaller is faster); --coarse
// bakes the progressive first pass instead of the full one.
//
// --backend cpu makes CPU references: run it outside the GPU lock (on
// lavapipe: VK_DRIVER_FILES=.../lvp_icd.json; the device only loads the
// scene). A reference over --cpu-budget seconds (default 5) is abandoned
// and remembered as too slow. With --ref DIR references are stored there,
// named by the bake's input hash.
// --backend gpu (the default) bakes on the GPU and, when --ref holds the
// CPU reference for the same inputs, prints parity: over texels either bake
// covers, the mean and max absolute difference per channel, the share of
// texels whose largest channel difference exceeds 1, 4 and 16, and coverage
// disagreements. The exit status is 1 when --max-mean (mean over channels)
// or --max-over N:F (share of texels over N above F) is exceeded.
// --keep-gpu (with --backend gpu and --ref) stores the GPU result as the
// reference when there is none, so later GPU runs compare with it.
// --prebake loads the track through the renderer, which bakes and writes
// the light-map cache entry in --cache; --check only says what the cache
// holds for it (hit, missing, stale...), baking nothing.
// --show loads the track twice, waiting for its bake and with the bake in
// the background, renders 640x360 frames for up to SECONDS after the light
// map is complete, and prints when the scene first showed, when the light
// map arrived, the frame times while baking and after, and whether the last
// frames of both loads are identical. --show-only waiting|background loads
// once (a process per load; compare the frames --out writes). --drop MS
// destroys the renderer MS after the load and prints how long that took.

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <future>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include <unistd.h>

#include <foreverviewer/embed.h>

#include "app/viewer/lightmap_bake_pipeline.h"
#include "app/viewer/renderer.h"
#include "app/viewer/standalone_lightmap_baker.h"
#include "app/vk/gpu.h"

namespace fe = foreverviewer::embed;
namespace fv = foreverviewer;

namespace {

using Clock = std::chrono::steady_clock;

struct Arguments {
    std::string packs;
    std::string gameData;
    std::string cache;
    std::string out;
    std::string backend = "gpu";
    std::string ref;
    int device = -1;
    std::uint32_t atlas = 0u;
    bool coarse = false;
    bool prebake = false;
    bool keepGpu = false;
    bool check = false;
    double show = 0.0;
    std::string showOnly;
    double dropMs = 0.0;
    double cpuBudget = 5.0;
    double maxMean = -1.0;
    int overThreshold = -1;
    double overFraction = 1.0;
    std::vector<std::string> tracks;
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
        } else if (argument == "--cache" && hasValue) {
            arguments.cache = argv[++index];
        } else if (argument == "--ref" && hasValue) {
            arguments.ref = argv[++index];
        } else if (argument == "--out" && hasValue) {
            arguments.out = argv[++index];
        } else if (argument == "--backend" && hasValue) {
            arguments.backend = argv[++index];
        } else if (argument == "--device" && hasValue) {
            arguments.device = std::atoi(argv[++index]);
        } else if (argument == "--atlas" && hasValue) {
            arguments.atlas = static_cast<std::uint32_t>(std::strtoul(argv[++index], nullptr, 10));
        } else if (argument == "--cpu-budget" && hasValue) {
            arguments.cpuBudget = std::atof(argv[++index]);
        } else if (argument == "--max-mean" && hasValue) {
            arguments.maxMean = std::atof(argv[++index]);
        } else if (argument == "--max-over" && hasValue) {
            if (std::sscanf(argv[++index], "%d:%lf", &arguments.overThreshold,
                            &arguments.overFraction) != 2) return std::nullopt;
        } else if (argument == "--keep-gpu") {
            arguments.keepGpu = true;
        } else if (argument == "--coarse") {
            arguments.coarse = true;
        } else if (argument == "--drop" && hasValue) {
            arguments.dropMs = std::atof(argv[++index]);
        } else if (argument == "--show-only" && hasValue) {
            arguments.showOnly = argv[++index];
        } else if (argument == "--show" && hasValue) {
            arguments.show = std::atof(argv[++index]);
        } else if (argument == "--check") {
            arguments.check = true;
        } else if (argument == "--prebake") {
            arguments.prebake = true;
        } else if (!argument.empty() && argument[0] != '-') {
            arguments.tracks.push_back(argument);
        } else {
            return std::nullopt;
        }
    }
    const bool backendKnown = arguments.backend == "gpu" || arguments.backend == "cpu";
    if (arguments.packs.empty() || arguments.tracks.empty() || !backendKnown ||
        ((arguments.prebake || arguments.check) && arguments.cache.empty())) {
        return std::nullopt;
    }
    return arguments;
}

bool ReadFile(const std::filesystem::path &path, std::vector<std::uint8_t> *bytes) {
    std::ifstream file(path, std::ios::binary);
    if (!file) return false;
    bytes->assign(std::istreambuf_iterator<char>(file), {});
    return true;
}

struct Vulkan {
    std::unique_ptr<fv::vk::Device> device;
    std::unique_ptr<fv::vk::Context> context;
    std::unique_ptr<fv::vk::Gpu> gpu;
};

bool CreateVulkan(int wanted, Vulkan *vulkan) {
    try {
        fv::vk::DeviceOptions options;
        options.validation = std::getenv("FOREVERVIEWER_VK_VALIDATION") != nullptr;
        if (wanted >= 0) options.physicalDeviceIndex = static_cast<std::uint32_t>(wanted);
        vulkan->device = std::make_unique<fv::vk::Device>(options);
        vulkan->context = std::make_unique<fv::vk::Context>(*vulkan->device,
                                                            fv::Renderer::RecordingThreads());
        vulkan->gpu = std::make_unique<fv::vk::Gpu>(*vulkan->context);
        std::printf("device: %s\n", vulkan->device->Name().c_str());
        return true;
    } catch (const std::exception &failure) {
        std::fprintf(stderr, "no usable Vulkan device: %s\n", failure.what());
        return false;
    }
}

double Seconds(Clock::time_point start) {
    return std::chrono::duration<double>(Clock::now() - start).count();
}

struct Parity {
    std::uint64_t texels = 0u;
    std::array<double, 4u> mean{};
    std::array<int, 4u> max{};
    std::array<std::uint64_t, 3u> over{};  // > 1, > 4, > 16
    std::uint64_t overCustom = 0u;
    std::uint64_t coverageOnlyA = 0u;
    std::uint64_t coverageOnlyB = 0u;
};

// Over texels either bake covers (every texel when neither has a mask).
Parity Compare(const fv::StandaloneLightMapBakeResult &a,
               const fv::StandaloneLightMapBakeResult &b, int customThreshold) {
    Parity parity;
    const std::size_t count = std::min(a.rgbaPixels.size(), b.rgbaPixels.size()) / 4u;
    const bool masks = a.coverageMask.size() == count && b.coverageMask.size() == count;
    std::array<std::uint64_t, 4u> sums{};
    // FOREVERVIEWER_LIGHTMAP_PARITY_LIST=N lists the first N texels that
    // differ by more than 1 (x,y in the atlas, then both bakes' values).
    const char *list = std::getenv("FOREVERVIEWER_LIGHTMAP_PARITY_LIST");
    const std::size_t listLimit = list != nullptr ? static_cast<std::size_t>(std::strtoul(list, nullptr, 10)) : 0u;
    std::size_t listed = 0u;
    for (std::size_t texel = 0u; texel < count; ++texel) {
        const bool inA = !masks || a.coverageMask[texel] != 0u;
        const bool inB = !masks || b.coverageMask[texel] != 0u;
        if (!inA && !inB) continue;
        if (inA != inB) (inA ? parity.coverageOnlyA : parity.coverageOnlyB) += 1u;
        ++parity.texels;
        int largest = 0;
        for (std::size_t channel = 0u; channel < 4u; ++channel) {
            const int difference = std::abs(int(a.rgbaPixels[texel * 4u + channel]) -
                                            int(b.rgbaPixels[texel * 4u + channel]));
            sums[channel] += static_cast<std::uint64_t>(difference);
            parity.max[channel] = std::max(parity.max[channel], difference);
            largest = std::max(largest, difference);
        }
        if (largest > 1 && listed < listLimit) {
            ++listed;
            const std::size_t width = static_cast<std::size_t>(std::sqrt(static_cast<double>(count)));
            std::printf("parity texel %zu,%zu a=%u,%u,%u,%u b=%u,%u,%u,%u\n", texel % width, texel / width,
                        a.rgbaPixels[texel * 4u], a.rgbaPixels[texel * 4u + 1u], a.rgbaPixels[texel * 4u + 2u],
                        a.rgbaPixels[texel * 4u + 3u], b.rgbaPixels[texel * 4u], b.rgbaPixels[texel * 4u + 1u],
                        b.rgbaPixels[texel * 4u + 2u], b.rgbaPixels[texel * 4u + 3u]);
        }
        parity.over[0] += largest > 1 ? 1u : 0u;
        parity.over[1] += largest > 4 ? 1u : 0u;
        parity.over[2] += largest > 16 ? 1u : 0u;
        parity.overCustom += customThreshold >= 0 && largest > customThreshold ? 1u : 0u;
    }
    for (std::size_t channel = 0u; channel < 4u; ++channel) {
        parity.mean[channel] = parity.texels == 0u
                ? 0.0 : static_cast<double>(sums[channel]) / static_cast<double>(parity.texels);
    }
    return parity;
}

void PrintBake(const char *name, const char *backend, const fv::StandaloneLightMapBakeResult &result,
               double seconds) {
    std::uint64_t covered = 0u;
    for (const std::uint8_t value : result.coverageMask) covered += value != 0u ? 1u : 0u;
    std::printf("%s: %s bake %.3f s (raster %.3f, trace %.3f; %s) covered=%llu receivers=%llu occluders=%llu\n",
                name, backend, seconds, result.statistics.rasterSeconds, result.statistics.traceSeconds,
                result.backend.c_str(), static_cast<unsigned long long>(covered),
                static_cast<unsigned long long>(result.statistics.receiverTriangles),
                static_cast<unsigned long long>(result.statistics.occluderTriangles));
}

constexpr char ReferenceMagic[4] = {'F', 'V', 'L', 'R'};

std::filesystem::path ReferencePath(const std::string &directory, std::uint64_t hash,
                                    const char *suffix) {
    char name[40];
    std::snprintf(name, sizeof name, "%016llx%s", static_cast<unsigned long long>(hash), suffix);
    return std::filesystem::path(directory) / name;
}

bool WriteReference(const std::filesystem::path &path, std::uint32_t atlas,
                    const fv::StandaloneLightMapBakeResult &result) {
    std::filesystem::create_directories(path.parent_path());
    std::filesystem::path temporary = path;
    temporary += ".tmp" + std::to_string(::getpid());
    {
        std::ofstream file(temporary, std::ios::binary | std::ios::trunc);
        file.write(ReferenceMagic, sizeof ReferenceMagic);
        file.write(reinterpret_cast<const char *>(&atlas), sizeof atlas);
        file.write(reinterpret_cast<const char *>(result.rgbaPixels.data()),
                   static_cast<std::streamsize>(result.rgbaPixels.size()));
        file.write(reinterpret_cast<const char *>(result.coverageMask.data()),
                   static_cast<std::streamsize>(result.coverageMask.size()));
        if (!file.flush()) return false;
    }
    std::error_code error;
    std::filesystem::rename(temporary, path, error);
    return !error;
}

std::optional<fv::StandaloneLightMapBakeResult> ReadReference(const std::filesystem::path &path,
                                                              std::uint32_t atlas) {
    std::ifstream file(path, std::ios::binary);
    char magic[4]{};
    std::uint32_t stored = 0u;
    if (!file.read(magic, sizeof magic) || std::memcmp(magic, ReferenceMagic, sizeof magic) != 0 ||
        !file.read(reinterpret_cast<char *>(&stored), sizeof stored) || stored != atlas) {
        return std::nullopt;
    }
    fv::StandaloneLightMapBakeResult result;
    const std::size_t texels = static_cast<std::size_t>(atlas) * atlas;
    result.rgbaPixels.resize(texels * 4u);
    result.coverageMask.resize(texels);
    if (!file.read(reinterpret_cast<char *>(result.rgbaPixels.data()),
                   static_cast<std::streamsize>(result.rgbaPixels.size())) ||
        !file.read(reinterpret_cast<char *>(result.coverageMask.data()),
                   static_cast<std::streamsize>(result.coverageMask.size()))) {
        return std::nullopt;
    }
    result.backend = "cpu";
    return result;
}

// scene:MOOD:N[:deco] -- N Stadium platform roads in steps (a scene small
// enough for a CPU reference in seconds), without the stadium unless deco.
std::optional<fe::Scene> SyntheticScene(const std::string &track) {
    if (track.rfind("scene:", 0u) != 0u) return std::nullopt;
    fe::Scene scene;
    const std::size_t moodEnd = track.find(':', 6u);
    scene.mood = track.substr(6u, moodEnd == std::string::npos ? std::string::npos : moodEnd - 6u);
    unsigned count = 4u;
    if (moodEnd != std::string::npos) count = static_cast<unsigned>(std::atoi(track.c_str() + moodEnd + 1u));
    scene.decoration = track.find(":deco") != std::string::npos;
    scene.name = "bake-" + scene.mood + "-" + std::to_string(count);
    for (unsigned index = 0u; index < count; ++index) {
        scene.blocks.push_back({"StadiumPlatformRoad", 14u + index % 4u, 1u + index / 2u % 3u,
                                14u + index / 4u, index % 4u, 0u, index / 2u % 3u == 0u});
    }
    return scene;
}

struct ShowRun {
    double loadMs = 0.0;
    double dropMs = -1.0;  // time to destroy the renderer (--drop)
    double lightMs = -1.0;  // load start to the full light map
    std::vector<double> bakingMs, doneMs;
    std::vector<unsigned char> lastFrame;
};

bool Show(Vulkan &vulkan, fe::Options options, bool background, const std::string &track,
          const std::vector<std::uint8_t> &challenge, double seconds, double dropAfterMs, ShowRun *run,
          std::string *error) {
    options.lightingInBackground = background;
    constexpr int W = 640, H = 360;
    fv::vk::ImageDesc desc;
    desc.format = VK_FORMAT_R8G8B8A8_UNORM;
    desc.width = W;
    desc.height = H;
    desc.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    fv::vk::Gpu &gpu = *vulkan.gpu;
    const fv::vk::TextureId color = gpu.CreateTexture(desc, "show target");
    auto renderer = fe::Renderer::Create(options, error);
    std::unique_ptr<fe::Race> race;
    const std::optional<fe::Scene> scene = SyntheticScene(track);
    const auto start = Clock::now();
    bool loaded = false;
    if (renderer && scene) {
        loaded = renderer->LoadScene(*scene, error);
    } else if (renderer) {
        race = fe::Race::Create(options, challenge, error);
        loaded = race && renderer->LoadRace(*race, error);
    }
    run->loadMs = Seconds(start) * 1000.0;
    if (!loaded) {
        gpu.DestroyTexture(color);
        return false;
    }
    // Over the steps of platform blocks (32 m cells), or the race camera.
    fe::Camera camera;
    camera.position = {16.0f * 32.0f, 60.0f, 11.0f * 32.0f};
    camera.target = {16.0f * 32.0f, 12.0f, 15.0f * 32.0f};
    double doneAt = -1.0;
    for (int frame = 0;; ++frame) {
        const auto frameStart = Clock::now();
        const bool pending = renderer->LightingPending();
        gpu.BeginFrame();
        if (scene) {
            renderer->Render(camera, {&gpu.ImageOf(color), W, H}, 1.0);
        } else {
            fe::RaceFrame view;
            renderer->RenderRace(view, {&gpu.ImageOf(color), W, H});
        }
        gpu.EndFrame();
        gpu.Vulkan().Drain();
        const double frameMs = Seconds(frameStart) * 1000.0;
        const double sinceLoad = Seconds(start);
        if (pending && frame > 0) {
            run->bakingMs.push_back(frameMs);
        } else if (frame > 0) {
            run->doneMs.push_back(frameMs);
        }
        if (!renderer->LightingPending() && doneAt < 0.0) {
            doneAt = sinceLoad;
            run->lightMs = sinceLoad * 1000.0;
        }
        if ((doneAt >= 0.0 && sinceLoad - doneAt >= seconds) || sinceLoad > 55.0) break;
        if (dropAfterMs > 0.0 && sinceLoad * 1000.0 >= dropAfterMs) {
            // A new load drops the renderer while its bake runs.
            const auto dropStart = Clock::now();
            renderer.reset();
            run->dropMs = Seconds(dropStart) * 1000.0;
            gpu.Vulkan().Drain();
            gpu.DestroyTexture(color);
            return true;
        }
    }
    int w = 0, h = 0;
    renderer->ReadPixels(&run->lastFrame, &w, &h, error);
    renderer.reset();
    gpu.Vulkan().Drain();
    gpu.DestroyTexture(color);
    return true;
}

double Median(std::vector<double> values) {
    if (values.empty()) return 0.0;
    std::sort(values.begin(), values.end());
    return values[values.size() / 2u];
}

// Takes the renderer's bake request for one track.
std::optional<fv::LightMapBakeRequest> Capture(const fe::Options &options, const std::string &track,
                                               const std::vector<std::uint8_t> &challenge,
                                               double *loadSeconds, std::string *error) {
    std::optional<fv::LightMapBakeRequest> captured;
    fv::SetLightMapBakeTap([&](const fv::LightMapBakeRequest &request) {
        captured = request;
        return false;
    });
    const auto start = Clock::now();
    if (const std::optional<fe::Scene> scene = SyntheticScene(track)) {
        auto renderer = fe::Renderer::Create(options, error);
        if (renderer) static_cast<void>(renderer->LoadScene(*scene, error));
        *loadSeconds = Seconds(start);
        fv::SetLightMapBakeTap({});
        if (!captured && error->empty()) *error = "the scene bakes no light map";
        return captured;
    }
    auto race = fe::Race::Create(options, challenge, error);
    auto renderer = race ? fe::Renderer::Create(options, error) : nullptr;
    if (renderer) static_cast<void>(renderer->LoadRace(*race, error));
    *loadSeconds = Seconds(start);
    fv::SetLightMapBakeTap({});
    if (!captured && error->empty()) *error = "the track bakes no light map";
    return captured;
}

}  // namespace

int main(int argc, char **argv) {
    const std::optional<Arguments> parsed = Parse(argc, argv);
    if (!parsed) {
        std::fprintf(stderr,
                     "usage: %s --packs DIR [--game-data DIR] [--device N] [--backend gpu|cpu] [--ref DIR]\n"
                     "       [--atlas N] [--coarse] [--cpu-budget S] [--out DIR] [--max-mean X]\n"
                     "       [--max-over N:F] TRACK...\n"
                     "       %s --packs DIR --cache DIR --prebake|--check TRACK...\n",
                     argv[0], argv[0]);
        return 2;
    }
    const Arguments &arguments = *parsed;
    // The bake inputs are wanted even where TMUF ships a light map.
    setenv("FOREVERVIEWER_FORCE_STANDALONE_LIGHTMAP", "1", 1);
    Vulkan vulkan;
    if (!CreateVulkan(arguments.device, &vulkan)) return 1;
    fe::Options options;
    options.packDirectory = arguments.packs;
    options.gameDataDirectory = arguments.gameData;
    options.cacheDirectory = arguments.cache;
    options.gpu = vulkan.gpu.get();

    int status = 0;
    bool abandonedCpu = false;
    for (const std::string &track : arguments.tracks) {
        const std::size_t separator = track.find("::");
        const std::filesystem::path challengeFile = std::filesystem::u8path(
                separator == std::string::npos ? track : track.substr(separator + 2u));
        std::string name = challengeFile.filename().u8string();
        name = name.substr(0, name.find('.'));
        std::vector<std::uint8_t> challenge;
        const bool synthetic = SyntheticScene(track).has_value();
        if (synthetic) name = track;
        if (!synthetic && !ReadFile(challengeFile, &challenge)) {
            std::printf("%s: challenge unreadable\n", name.c_str());
            status = 1;
            continue;
        }
        std::string error;
        if (arguments.prebake) {
            const auto start = Clock::now();
            auto race = fe::Race::Create(options, challenge, &error);
            auto renderer = race ? fe::Renderer::Create(options, &error) : nullptr;
            const bool loaded = renderer && renderer->LoadRace(*race, &error);
            std::printf("%s: prebake %s in %.3f s%s%s\n", name.c_str(), loaded ? "done" : "failed",
                        Seconds(start), loaded ? "" : ": ", loaded ? "" : error.c_str());
            if (!loaded) status = 1;
            continue;
        }
        if (arguments.show > 0.0) {
            ShowRun runs[2];
            for (int background = 0; background < 2; ++background) {
                if (!arguments.showOnly.empty() &&
                    arguments.showOnly != (background ? "background" : "waiting")) {
                    continue;
                }
                if (!Show(vulkan, options, background != 0, track, challenge, arguments.show, arguments.dropMs,
                          &runs[background], &error)) {
                    std::printf("%s: load failed: %s\n", name.c_str(), error.c_str());
                    status = 1;
                    break;
                }
                const ShowRun &run = runs[background];
                if (run.dropMs >= 0.0) {
                    std::printf("%s: %s: dropped %.0f ms after the load in %.1f ms\n", name.c_str(),
                                background ? "background" : "waiting", arguments.dropMs, run.dropMs);
                    continue;
                }
                std::printf("%s: %s: shown after %.0f ms, full light map at %.0f ms, frames while baking %zu "
                            "(median %.2f ms), after %zu (median %.2f ms)\n",
                            name.c_str(), background ? "background" : "waiting", run.loadMs, run.lightMs,
                            run.bakingMs.size(), Median(run.bakingMs), run.doneMs.size(), Median(run.doneMs));
            }
            if (status == 0 && !arguments.showOnly.empty()) {
                if (!arguments.out.empty()) {
                    std::filesystem::create_directories(arguments.out);
                    const ShowRun &run = runs[arguments.showOnly == "background" ? 1 : 0];
                    std::ofstream out(std::filesystem::path(arguments.out) / (arguments.showOnly + ".ppm"),
                                      std::ios::binary);
                    out << "P6\n640 360\n255\n";
                    out.write(reinterpret_cast<const char *>(run.lastFrame.data()),
                              static_cast<std::streamsize>(run.lastFrame.size()));
                }
            } else if (status == 0) {
                const bool same = runs[0].lastFrame == runs[1].lastFrame && !runs[0].lastFrame.empty();
                std::size_t differing = 0u;
                int largest = 0;
                for (std::size_t index = 0u;
                     index < std::min(runs[0].lastFrame.size(), runs[1].lastFrame.size()); ++index) {
                    const int difference = std::abs(int(runs[0].lastFrame[index]) - int(runs[1].lastFrame[index]));
                    differing += difference != 0 ? 1u : 0u;
                    largest = std::max(largest, difference);
                }
                std::printf("%s: last frames %s (%zu of %zu channel values differ, by up to %d)\n", name.c_str(),
                            same ? "identical" : "DIFFER", differing, runs[0].lastFrame.size(), largest);
                if (!arguments.out.empty()) {
                    std::filesystem::create_directories(arguments.out);
                    for (int background = 0; background < 2; ++background) {
                        std::ofstream out(std::filesystem::path(arguments.out) /
                                                  (std::string(background ? "background" : "waiting") + ".ppm"),
                                          std::ios::binary);
                        out << "P6\n640 360\n255\n";
                        out.write(reinterpret_cast<const char *>(runs[background].lastFrame.data()),
                                  static_cast<std::streamsize>(runs[background].lastFrame.size()));
                    }
                }
                if (!same) status = 1;
            }
            continue;
        }
        double loadSeconds = 0.0;
        std::optional<fv::LightMapBakeRequest> request =
                Capture(options, track, challenge, &loadSeconds, &error);
        if (!request) {
            std::printf("%s: no bake inputs: %s\n", name.c_str(), error.c_str());
            status = 1;
            continue;
        }
        if (arguments.check) {
            std::printf("%s: %s: %s\n", name.c_str(), request->cachePath.string().c_str(),
                        fv::ProbeLightMapCache(*request).c_str());
            continue;
        }
        fv::StandaloneLightMapBakeOptions bakeOptions = request->options;
        if (arguments.atlas != 0u && arguments.atlas < bakeOptions.atlasSize) {
            // The renderer bakes its shadow maps at the atlas size.
            bakeOptions.atlasSize = arguments.atlas;
            bakeOptions.shadowMapSize = arguments.atlas;
        }
        if (arguments.coarse) bakeOptions = fv::CoarseLightMapBakeOptions(bakeOptions);
        std::printf("%s: inputs in %.3f s, atlas=%u shadow=%u ambient=%zu directional=%u%s\n", name.c_str(),
                    loadSeconds, bakeOptions.atlasSize, bakeOptions.shadowMapSize,
                    bakeOptions.ambientSamples.size(), bakeOptions.directionalSampleCount,
                    bakeOptions.ambientDirectionalAsRedGreen ? " packed" : " rgb");
        const auto &scene = *request->scene;

        // The reference's name: the bake's inputs with the CPU backend.
        const auto hashStart = Clock::now();
        const std::uint64_t referenceHash =
                fv::LightMapBakeInputHash(scene, bakeOptions, "cpu", 0u);
        if (std::getenv("FV_LOAD_PROFILE") != nullptr) {
            std::printf("%s: input hash %.3f s\n", name.c_str(), Seconds(hashStart));
        }
        std::optional<fv::StandaloneLightMapBakeResult> gpuResult;
        std::optional<fv::StandaloneLightMapBakeResult> cpuResult;
        if (arguments.backend == "gpu") {
            fv::StandaloneLightMapBakeOptions gpuOptions = bakeOptions;
            gpuOptions.device = &vulkan.gpu->GetDevice();
            fv::StandaloneLightMapBakeResult result;
            std::string diagnostic;
            const auto start = Clock::now();
            if (fv::BakeStandaloneLightMapGpu(scene, gpuOptions, &result, &diagnostic)) {
                PrintBake(name.c_str(), "gpu", result, Seconds(start));
                gpuResult = std::move(result);
            } else {
                std::printf("%s: gpu bake failed after %.3f s: %s\n", name.c_str(), Seconds(start),
                            diagnostic.c_str());
                status = 1;
            }
            if (!arguments.ref.empty()) {
                cpuResult = ReadReference(ReferencePath(arguments.ref, referenceHash, ".ref"),
                                          bakeOptions.atlasSize);
                if (!cpuResult) {
                    std::error_code ignored;
                    const bool slow = std::filesystem::exists(
                            ReferencePath(arguments.ref, referenceHash, ".slow"), ignored);
                    std::printf("%s: no cpu reference (%s); gpu checked alone\n", name.c_str(),
                                slow ? "over its budget" : "not made yet: --backend cpu");
                    // A GPU baseline for later GPU runs to compare with.
                    if (arguments.keepGpu && gpuResult &&
                        WriteReference(ReferencePath(arguments.ref, referenceHash, ".ref"),
                                       bakeOptions.atlasSize, *gpuResult)) {
                        std::printf("%s: gpu result kept as the reference\n", name.c_str());
                    }
                }
            }
        } else {
            // The reference runs on its own thread; past the budget it is
            // left behind and the process ends without waiting for it.
            auto promise = std::make_shared<std::promise<std::optional<fv::StandaloneLightMapBakeResult>>>();
            auto future = promise->get_future();
            auto shared = request->scene;
            const auto start = Clock::now();
            std::thread([promise, shared, bakeOptions]() {
                fv::StandaloneLightMapBakeResult result;
                std::string diagnostic;
                promise->set_value(fv::BakeStandaloneLightMap(*shared, bakeOptions, &result, &diagnostic)
                                           ? std::optional(std::move(result)) : std::nullopt);
            }).detach();
            if (future.wait_for(std::chrono::duration<double>(arguments.cpuBudget)) !=
                std::future_status::ready) {
                std::printf("%s: cpu reference abandoned (over %.1f s)\n", name.c_str(),
                            arguments.cpuBudget);
                if (!arguments.ref.empty()) {
                    std::filesystem::create_directories(arguments.ref);
                    std::ofstream(ReferencePath(arguments.ref, referenceHash, ".slow"))
                            << arguments.cpuBudget << '\n';
                }
                abandonedCpu = true;
            } else if ((cpuResult = future.get())) {
                PrintBake(name.c_str(), "cpu", *cpuResult, Seconds(start));
                if (!arguments.ref.empty() &&
                    !WriteReference(ReferencePath(arguments.ref, referenceHash, ".ref"),
                                    bakeOptions.atlasSize, *cpuResult)) {
                    std::printf("%s: reference could not be written\n", name.c_str());
                    status = 1;
                }
            } else {
                std::printf("%s: cpu bake failed\n", name.c_str());
                status = 1;
            }
        }
        if (!arguments.out.empty()) {
            std::filesystem::create_directories(arguments.out);
            std::string ppmError;
            if (gpuResult) {
                fv::WriteStandaloneLightMapPpm(std::filesystem::path(arguments.out) / (name + ".gpu.ppm"),
                                               *gpuResult, bakeOptions.atlasSize, &ppmError);
            }
            if (cpuResult) {
                fv::WriteStandaloneLightMapPpm(std::filesystem::path(arguments.out) / (name + ".cpu.ppm"),
                                               *cpuResult, bakeOptions.atlasSize, &ppmError);
            }
        }
        if (gpuResult && cpuResult) {
            const Parity parity = Compare(*gpuResult, *cpuResult, arguments.overThreshold);
            const double texels = std::max<double>(1.0, static_cast<double>(parity.texels));
            const double meanAll = (parity.mean[0] + parity.mean[1] + parity.mean[2] + parity.mean[3]) / 4.0;
            std::printf("%s: parity texels=%llu mean=%.3f,%.3f,%.3f,%.3f max=%d,%d,%d,%d "
                        ">1=%.4f%% >4=%.4f%% >16=%.4f%% coverage gpu-only=%llu cpu-only=%llu\n",
                        name.c_str(), static_cast<unsigned long long>(parity.texels), parity.mean[0],
                        parity.mean[1], parity.mean[2], parity.mean[3], parity.max[0], parity.max[1],
                        parity.max[2], parity.max[3], 100.0 * parity.over[0] / texels,
                        100.0 * parity.over[1] / texels, 100.0 * parity.over[2] / texels,
                        static_cast<unsigned long long>(parity.coverageOnlyA),
                        static_cast<unsigned long long>(parity.coverageOnlyB));
            if (arguments.maxMean >= 0.0 && meanAll > arguments.maxMean) {
                std::printf("%s: FAIL mean %.3f > %.3f\n", name.c_str(), meanAll, arguments.maxMean);
                status = 1;
            }
            if (arguments.overThreshold >= 0 &&
                static_cast<double>(parity.overCustom) / texels > arguments.overFraction) {
                std::printf("%s: FAIL %.4f of texels differ by more than %d\n", name.c_str(),
                            static_cast<double>(parity.overCustom) / texels, arguments.overThreshold);
                status = 1;
            }
        }
    }
    std::fflush(stdout);
    // An abandoned CPU reference is still running: end without joining it.
    if (abandonedCpu) std::_Exit(status);
    return status;
}
