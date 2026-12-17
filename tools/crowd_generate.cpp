// foreverviewer-crowd-generate: a crowd's runs made on the GPU (a CUDA
// build) and packed (app/viewer/crowd/crowd_runs.h, a .fvcp file).
//
//   foreverviewer-crowd-generate --packs DIR --replay FILE --runs N --out FILE.fvcp
//       [--step MS (100)] [--ticks T (1200)] [--seed S (7)] [--batch B (2048)]
//
// Run 0 is the replay's inputs; every other run adds its own random
// steering pulses, lifts and brake taps (as the race benchmark's runs). All
// run from the race's start on the CUDA backend, in batches; each is packed
// from the first sample where it differs from run 0.

#include <forevervalidator/experimental/physics_sandbox.h>
#include <forevervalidator/native.h>

#include "app/viewer/crowd/crowd_runs.h"
#include "validation/api/physics_sandbox_batch_poses.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <random>
#include <string>
#include <vector>

namespace sandbox = forevervalidator::experimental;
using Event = sandbox::PhysicsSandboxInputEvent;
using Action = sandbox::PhysicsSandboxInputAction;

namespace {

Event Analog(std::int32_t timeMs, Action action, std::int32_t value) {
    Event event;
    event.timeMs = timeMs;
    event.action = action;
    event.value = {sandbox::PhysicsSandboxInputValueKind::Analog, sandbox::PhysicsSandboxSwitchState::Released,
                   static_cast<forevervalidator::AnalogInputState>(value)};
    return event;
}

Event Switch(std::int32_t timeMs, Action action, bool pressed) {
    Event event;
    event.timeMs = timeMs;
    event.action = action;
    event.value = {sandbox::PhysicsSandboxInputValueKind::Switch,
                   pressed ? sandbox::PhysicsSandboxSwitchState::Pressed : sandbox::PhysicsSandboxSwitchState::Released, 0};
    return event;
}

// As the race benchmark's PerturbedControls, on the sandbox's events.
std::vector<Event> Perturbed(const std::vector<Event> &base, int run, std::uint32_t seed, std::uint32_t ticks) {
    const auto steerAt = [&](std::int32_t timeMs) {
        std::int32_t value = 0;
        for (const Event &event : base)
            if (event.timeMs <= timeMs && event.action == Action::Steer) value = event.value.analog;
        return value;
    };
    std::mt19937 random(seed * 1000003u + static_cast<std::uint32_t>(run));
    std::vector<Event> events = base;
    const auto at = [&](std::int32_t low, std::int32_t high) {
        return std::uniform_int_distribution<std::int32_t>(low / 10, high / 10)(random) * 10;
    };
    const std::int32_t lastMs = static_cast<std::int32_t>(ticks) * 10 - 2000;
    if (run > 0) {
        const int pulses = std::uniform_int_distribution<int>(1, 6)(random);
        for (int pulse = 0; pulse < pulses; ++pulse) {
            const std::int32_t from = at(0, lastMs), width = at(20, 400);
            const float amount = std::uniform_real_distribution<float>(0.05f, 1.0f)(random) * (random() & 1u ? 1.0f : -1.0f);
            events.push_back(Analog(from, Action::Steer,
                                    std::clamp(steerAt(from) + static_cast<std::int32_t>(amount * 65536.0f), -65536, 65536)));
            events.push_back(Analog(from + width, Action::Steer, steerAt(from + width)));
        }
        if (std::uniform_real_distribution<float>(0.0f, 1.0f)(random) < 0.3f) {
            const std::int32_t from = at(0, lastMs);
            events.push_back(Switch(from, Action::Accelerate, false));
            events.push_back(Switch(from + at(100, 500), Action::Accelerate, true));
        }
        if (std::uniform_real_distribution<float>(0.0f, 1.0f)(random) < 0.2f) {
            const std::int32_t from = at(0, lastMs);
            events.push_back(Switch(from, Action::Brake, true));
            events.push_back(Switch(from + at(50, 300), Action::Brake, false));
        }
        std::stable_sort(events.begin(), events.end(), [](const Event &a, const Event &b) { return a.timeMs < b.timeMs; });
    }
    return events;
}

}  // namespace

int main(int argc, char **argv) {
    std::string packs, replayPath, out;
    int runs = 0;
    std::uint32_t step = 100u, ticks = 1200u, seed = 7u, batch = 2048u;
    for (int i = 1; i + 1 < argc; i += 2) {
        const std::string key = argv[i], value = argv[i + 1];
        if (key == "--packs") packs = value;
        else if (key == "--replay") replayPath = value;
        else if (key == "--out") out = value;
        else if (key == "--runs") runs = std::atoi(value.c_str());
        else if (key == "--step") step = static_cast<std::uint32_t>(std::max(10, std::atoi(value.c_str()) / 10 * 10));
        else if (key == "--ticks") ticks = static_cast<std::uint32_t>(std::atoi(value.c_str()));
        else if (key == "--seed") seed = static_cast<std::uint32_t>(std::atoi(value.c_str()));
        else if (key == "--batch") batch = static_cast<std::uint32_t>(std::max(1, std::atoi(value.c_str())));
    }
    if (packs.empty() || replayPath.empty() || out.empty() || runs <= 0) {
        std::fprintf(stderr, "usage: %s --packs DIR --replay FILE --runs N --out FILE.fvcp [--step MS] [--ticks T] "
                             "[--seed S] [--batch B]\n", argv[0]);
        return 64;
    }
    std::ifstream file(replayPath, std::ios::binary);
    const std::vector<char> raw((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    std::vector<std::byte> bytes(raw.size());
    std::memcpy(bytes.data(), raw.data(), raw.size());
    auto source = forevervalidator::OpenInstalledPackDirectory(packs);
    if (!source) {
        std::fprintf(stderr, "packs could not be opened\n");
        return 1;
    }
    sandbox::PhysicsSandboxOptions options;
    options.backend = forevervalidator::SimulationBackend::Cuda;
    auto created = sandbox::CreatePhysicsSandbox(std::move(source).Value(), options);
    if (!created) {
        std::fprintf(stderr, "sandbox could not be made\n");
        return 1;
    }
    sandbox::PhysicsSandbox physics = std::move(created).Value();
    auto loaded = physics.LoadReplay(forevervalidator::ByteView{bytes.data(), bytes.size()},
                                     forevervalidator::ReplayIdentity{replayPath});
    if (!loaded) {
        std::fprintf(stderr, "replay could not be loaded\n");
        return 1;
    }
    sandbox::PhysicsSandboxStateView start = std::move(loaded).Value();
    std::printf("loaded at tick %llu (%llu ms), %llu ms long\n", static_cast<unsigned long long>(start.tick),
                static_cast<unsigned long long>(start.timeMs), static_cast<unsigned long long>(start.durationMs));
    auto inputs = physics.ReadInputs();
    if (!inputs) {
        std::fprintf(stderr, "replay inputs could not be read\n");
        return 1;
    }
    const std::vector<Event> base = std::move(inputs).Value();
    const std::uint32_t every = step / 10u, observations = ticks / every;
    const glm::vec3 startPosition(start.car.position.x, start.car.position.y, start.car.position.z);
    const glm::quat startRotation(start.car.rotationW, start.car.rotationX, start.car.rotationY, start.car.rotationZ);
    std::vector<foreverviewer::CrowdRunPoses> poses(static_cast<std::size_t>(runs));
    std::vector<float> batchPoses;
    const auto begin = std::chrono::steady_clock::now();
    for (int first = 0; first < runs; first += static_cast<int>(batch)) {
        const int count = std::min(static_cast<int>(batch), runs - first);
        std::vector<std::vector<Event>> events;
        events.reserve(static_cast<std::size_t>(count));
        for (int r = first; r < first + count; ++r) events.push_back(Perturbed(base, r, seed, ticks));
        std::string error;
        if (!sandbox::batch_poses::PhysicsSandboxBatchPoses::Run(physics, events, observations * every, every, &batchPoses,
                                                                &error)) {
            std::fprintf(stderr, "batch at run %d: %s\n", first, error.c_str());
            return 1;
        }
        for (int k = 0; k < count; ++k) {
            auto &run = poses[static_cast<std::size_t>(first + k)];
            const std::vector<Event> &controls = events[static_cast<std::size_t>(k)];
            // (The brake input a tick applies: the last brake event at or before it.)
            std::size_t next = 0u;
            float brake = 0.0f;
            const auto brakeAt = [&](std::uint64_t timeMs) {
                for (; next < controls.size() && controls[next].timeMs <= static_cast<std::int64_t>(timeMs); ++next) {
                    const Event &event = controls[next];
                    if (event.action != Action::Brake) continue;
                    brake = event.value.kind == sandbox::PhysicsSandboxInputValueKind::Switch
                            ? (event.value.switchState == sandbox::PhysicsSandboxSwitchState::Pressed ? 1.0f : 0.0f)
                            : std::clamp(static_cast<float>(event.value.analog) / 65536.0f, 0.0f, 1.0f);
                }
                return brake;
            };
            run.reserve(observations + 1u);
            run.push_back({startPosition, startRotation, brakeAt(start.timeMs)});
            for (std::uint32_t i = 0u; i < observations; ++i) {
                const float *p = &batchPoses[(static_cast<std::size_t>(k) * observations + i) * 7u];
                run.push_back({glm::vec3(p[0], p[1], p[2]), glm::quat(p[3], p[4], p[5], p[6]),
                               brakeAt(start.timeMs + static_cast<std::uint64_t>(i + 1u) * every * 10u)});
            }
        }
        const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count();
        std::printf("%d / %d runs, %.0f s, %.0f ticks/s\n", first + count, runs, seconds,
                    static_cast<double>(first + count) * ticks / seconds);
        std::fflush(stdout);
    }
    const foreverviewer::CrowdRuns pack = foreverviewer::CrowdRunsPack(poses, step);
    std::string error;
    if (!foreverviewer::CrowdRunsWrite(out, pack, &error)) {
        std::fprintf(stderr, "%s\n", error.c_str());
        return 1;
    }
    std::printf("wrote %s: %u runs x %u samples (%u ms), %.0f MB, positions to %.2f mm\n", out.c_str(), pack.runs,
                pack.samples, pack.stepMs, pack.words.size() * 4.0 / 1.0e6, pack.scale * 1000.0f);
    return 0;
}
