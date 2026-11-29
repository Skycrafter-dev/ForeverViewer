#include <foreverviewer/embed.h>
#if defined(FOREVERVIEWER_LONG_RUN_PENDING_TEST)
#include "app/embed/embed_internal.h"
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <new>
#include <vector>
#if defined(__linux__)
#include <unistd.h>
#endif

namespace fe = foreverviewer::embed;
#if defined(FOREVERVIEWER_LONG_RUN_PENDING_TEST)
namespace foreverviewer::embed {
struct RaceTestAccess {
    static std::uint32_t PendingTicks(const Race &race) {
        return race.impl_->unobservedTicks;
    }
    static bool Observe(Race &race, const std::function<void(const RaceState &)> &observe,
                        bool recentOnly = false) {
        const auto saved = race.impl_->state;
        const auto pending = race.impl_->unobserved;
        const auto start = race.impl_->unobservedStart;
        const auto ticks = race.impl_->unobservedTicks;
        const auto recent = race.impl_->presentationStart;
        const auto next = race.impl_->presentationNextStart;
        const auto recentTick = race.impl_->presentationStartTick;
        const auto nextTick = race.impl_->presentationNextTick;
        const bool okay = race.impl_->ObservePending([&](const auto &view) {
            race.impl_->Publish(view);
            observe(race.State());
        }, recentOnly);
        race.impl_->state = saved;
        if (recentOnly) {
            race.impl_->unobserved = pending;
            race.impl_->unobservedStart = start;
            race.impl_->unobservedTicks = ticks;
            race.impl_->presentationStart = recent;
            race.impl_->presentationNextStart = next;
            race.impl_->presentationStartTick = recentTick;
            race.impl_->presentationNextTick = nextTick;
        }
        return okay;
    }
};
}
#endif
namespace {
std::atomic<std::size_t> liveBytes{0u};
struct alignas(std::max_align_t) Allocation { std::size_t size; };
using Clock = std::chrono::steady_clock;
std::vector<std::uint8_t> Read(const char *path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

// Hash members individually: neither struct padding nor optional padding is state.
std::uint64_t Hash(const fe::RaceState &s, std::ostream *stateTrace = nullptr) {
    static_assert(sizeof(fe::Vec3) == 3u * sizeof(float), "Vec3 padding");
    static_assert(sizeof(fe::Quat) == 4u * sizeof(float), "Quat padding");
    std::uint64_t hash = 1469598103934665603ull;
    const auto add = [&](const auto &value) {
        const auto *bytes = reinterpret_cast<const unsigned char *>(&value);
        if (stateTrace) stateTrace->write(reinterpret_cast<const char *>(bytes), sizeof(value));
        for (std::size_t i = 0; i < sizeof(value); ++i) {
            hash = (hash ^ bytes[i]) * 1099511628211ull;
        }
    };
#define FIELD(name) add(s.name)
    FIELD(timeMs); FIELD(position); FIELD(rotation); FIELD(velocity);
    FIELD(forwardSpeed); FIELD(sideSpeed); FIELD(steer); FIELD(gas); FIELD(brake);
    FIELD(wheelContact); FIELD(wheelSliding); FIELD(wallContact); FIELD(groundPoint);
    FIELD(turbo); FIELD(checkpoints); FIELD(checkpointsTotal); FIELD(lapsCompleted);
    FIELD(laps); FIELD(respawns); FIELD(finished); FIELD(finishTimeMs);
    FIELD(localVelocity); FIELD(angularVelocity); FIELD(freeWheeling); FIELD(sliding);
    FIELD(gear); FIELD(rpm); FIELD(turningRate); FIELD(turboType); FIELD(turboBoostFactor);
    FIELD(wheelGrounded); FIELD(wheelSlipping); FIELD(wheelSurface);
    FIELD(finishLowerNs); FIELD(finishUpperNs); FIELD(stunts); FIELD(wheelOffsetY);
#undef FIELD
    add(s.lastCheckpointTimeMs.has_value());
    add(s.lastCheckpointTimeMs.value_or(0u));
    return hash;
}
void Require(bool okay, const std::string &error) {
    if (!okay) { std::cerr << error << '\n'; std::exit(1); }
}
std::size_t RssBytes() {
#if defined(__linux__)
    std::size_t size = 0u, resident = 0u;
    std::ifstream("/proc/self/statm") >> size >> resident;
    return resident * static_cast<std::size_t>(sysconf(_SC_PAGESIZE));
#else
    return 0u;
#endif
}
}

void *operator new(std::size_t size) {
    auto *allocation = static_cast<Allocation *>(std::malloc(sizeof(Allocation) + size));
    if (!allocation) throw std::bad_alloc();
    allocation->size = size;
    liveBytes += size;
    return allocation + 1;
}
void operator delete(void *pointer) noexcept {
    if (!pointer) return;
    auto *allocation = static_cast<Allocation *>(pointer) - 1;
    liveBytes -= allocation->size;
    std::free(allocation);
}
void *operator new[](std::size_t size) { return ::operator new(size); }
void operator delete[](void *pointer) noexcept { ::operator delete(pointer); }
void operator delete(void *pointer, std::size_t) noexcept { ::operator delete(pointer); }
void operator delete[](void *pointer, std::size_t) noexcept { ::operator delete(pointer); }

int main(int argc, char **argv) {
    if (argc < 7) {
        std::cerr << "usage: long-run-race PACKS CHALLENGE MODE TICKS TRACE GUARD [REPLAY]\n"
                     "MODE: unfinished, finish (A04), replay, respawn, stunt; GUARD: 0 baseline, 1 bounded, 2 retain all\n";
        return 2;
    }
    fe::Options options;
    options.packDirectory = argv[1];
    const auto challenge = Read(argv[2]);
    const std::string mode = argv[3];
    const unsigned ticks = std::stoul(argv[4]);
    const int guard = std::stoi(argv[6]);
    std::ofstream trace(argv[5], std::ios::binary);
    std::ofstream states(std::string(argv[5]) + ".states", std::ios::binary);
    std::string error;
    auto race = fe::Race::Create(options, challenge, &error);
    Require(bool(race), error);
    std::cout << "track_mode=" << static_cast<unsigned>(race->Info().mode)
              << " track_laps=" << race->Info().laps << std::endl;
    std::vector<fe::ControlEvent> controls{{140, fe::Control::Accelerate, 1}};
    if (mode == "stunt") controls.push_back({60000, fe::Control::Steer, 0});
    if (mode == "finish") {
        const int times[] = {2590,2820,3200,3210,3530,4200,4360,4440,5110,5190,5670,5880,6240,6270};
        const int values[] = {37047,62495,15209,-25813,65536,21070,44747,54711,-58163,-8125,65536,56337,4725,65536};
        for (unsigned i = 0; i < 14; ++i) controls.push_back({times[i], fe::Control::Steer, values[i]});
        controls.push_back({5680, fe::Control::Accelerate, 0});
    } else if (mode == "replay" || mode == "respawn") {
        Require(argc >= 8, "replay path required");
        fe::ReplayRun run;
        Require(fe::ReadReplay(options, Read(argv[7]), &run, &error), error);
        controls = run.controls;
        Require(!controls.empty(), "replay contains no controls");
        if (mode == "respawn") {
            controls.push_back({3000, fe::Control::Respawn, 1});
            controls.push_back({3010, fe::Control::Respawn, 0});
            controls.push_back({8000, fe::Control::Respawn, 1});
            controls.push_back({8010, fe::Control::Respawn, 0});
        }
    }
    Require(race->SetControls(controls, &error), error);
    const auto initial = race->Save();
    auto simulation = fe::RaceSimulation::Create(*race, &error);
    auto predictor = fe::RacePredictor::Create(*race, &error);
    Require(bool(simulation) && bool(predictor), error);
    std::vector<fe::Race::Snapshot> retained;
    if (guard == 2) retained.reserve(ticks / 10u + 1u);
    std::size_t minuteLive = 0, minuteSnapshot = 0;
    double minuteRestore = 0;
    double minuteSimulationRestore = 0, minutePredictionRestore = 0;
    const auto started = Clock::now();
    for (unsigned i = 1; i <= ticks; ++i) {
        Require(race->Step(1u, &error), error);
        const auto hash = Hash(race->State(), &states);
        trace.write(reinterpret_cast<const char *>(&hash), sizeof(hash));
        if (guard == 2 && i % 10u == 0u) retained.push_back(race->Save());
        if (i != 6000u && i != ticks) continue;
        const auto before = liveBytes.load();
        auto current = race->Save();
        auto bytes = liveBytes.load() - before;
        Require(current.Valid(), "snapshot invalid");
        if (guard == 0) {
            simulation = fe::RaceSimulation::Create(*race, &error);
            predictor = fe::RacePredictor::Create(*race, &error);
            Require(bool(simulation) && bool(predictor), error);
        }
        {
            auto sampling = simulation->Clone(&error);
            Require(bool(sampling) && sampling->Restore(current, &error), error);
            Require(sampling->SetControls(controls, &error), error);
            std::vector<fe::Race::Snapshot> samples;
            samples.reserve(16u);
            const auto startBytes = liveBytes.load();
            for (unsigned sample = 0; sample < 16u; ++sample) {
                for (unsigned tick = 0; tick < 10u; ++tick) Require(sampling->Step(&error), error);
                samples.push_back(sampling->Save());
            }
            // Include allocations made between Saves which each snapshot pins.
            bytes = std::max(bytes, (liveBytes.load() - startBytes) / 16u);
        }
        const auto snapshotHash = hash;
#if defined(FOREVERVIEWER_LONG_RUN_PENDING_TEST)
        trace.flush();
        std::ifstream recorded(argv[5], std::ios::binary);
        const auto checkObserved = [&](const fe::RaceState &state) {
            recorded.seekg(static_cast<std::streamoff>((state.timeMs / 10u - 1u) * sizeof(hash)));
            std::uint64_t expected = 0u;
            recorded.read(reinterpret_cast<char *>(&expected), sizeof(expected));
            Require(bool(recorded) && expected == Hash(state), "lazy presentation replay changed a tick");
        };
        unsigned recentCount = 0u;
        const auto pendingTicks = fe::RaceTestAccess::PendingTicks(*race);
        Require(fe::RaceTestAccess::Observe(*race, [&](const fe::RaceState &state) {
            checkObserved(state);
            ++recentCount;
        }, true), "recent presentation replay failed");
        Require(recentCount >= std::min(3000u, pendingTicks) && recentCount < 6000u,
                "recent presentation did not retain 30-60 seconds");
        Require(fe::RaceTestAccess::Observe(*race, checkObserved), "lazy presentation replay failed");
#endif
        std::vector<double> durations;
        for (unsigned repeat = 0; repeat < 21u; ++repeat) {
            const auto begin = Clock::now();
            Require(race->Restore(initial, &error), error);
            Require(race->Restore(current, &error), error);
            durations.push_back(std::chrono::duration<double, std::micro>(Clock::now() - begin).count() / 2.0);
            Require(Hash(race->State()) == snapshotHash, "restore changed state");
        }
        std::sort(durations.begin(), durations.end());
        const auto simulationBegin = Clock::now();
        for (unsigned repeat = 0; repeat < 21u; ++repeat) {
            Require(simulation->Restore(initial, &error), error);
            Require(simulation->Restore(current, &error), error);
        }
        const auto simulationRestore = std::chrono::duration<double, std::micro>(
                Clock::now() - simulationBegin).count() / 42.0;
        const auto predictionBegin = Clock::now();
        for (unsigned repeat = 0; repeat < 21u; ++repeat) {
            Require(predictor->Predict(current, controls, 0u,
                    [](const fe::RaceState &) { return false; }, &error), error);
        }
        const auto predictionRestore = std::chrono::duration<double, std::micro>(
                Clock::now() - predictionBegin).count() / 21.0;
        Require(simulation->Restore(current, &error), error);
        Require(simulation->SetControls(controls, &error), error);
        Require(simulation->Step(&error), error);
        std::uint64_t predicted = 0;
        Require(predictor->Predict(current, controls, 1u, [&](const fe::RaceState &state) {
            predicted = Hash(state); return true;
        }, &error), error);
        Require(Hash(simulation->State()) == predicted, "simulation and predictor disagree");
        Require(race->Step(1u, &error), error);
        Require(Hash(race->State()) == predicted, "race and simulation disagree");
        Require(race->Restore(current, &error), error);
        auto clone = simulation->Clone(&error);
        Require(bool(clone), error);
        Require(Hash(clone->State()) == predicted, "simulation clone changed state");
        const auto allocated = liveBytes.load();
        std::cout << "time_ms=" << i * 10u << " snapshot_bytes=" << bytes
                  << " restore_us=" << durations[10] << " live_bytes=" << allocated
                  << " simulation_restore_us=" << simulationRestore
                  << " predictor_restore_us=" << predictionRestore
                  << " rss_bytes=" << RssBytes()
                  << " finished=" << race->State().finished
                  << " finish_ms=" << race->State().finishTimeMs
                  << " checkpoints=" << race->State().checkpoints
                  << " laps=" << race->State().lapsCompleted
                  << " respawns=" << race->State().respawns
                  << " stunts=" << race->State().stunts << std::endl;
        if (i == 6000u) {
            minuteLive = allocated; minuteSnapshot = bytes; minuteRestore = durations[10];
            minuteSimulationRestore = simulationRestore;
            minutePredictionRestore = predictionRestore;
        } else if (guard && i >= 240000u) {
            Require(bytes <= minuteSnapshot + 4096u, "snapshot grew with race time");
            Require(durations[10] < std::max(100.0, minuteRestore * 5.0), "restore grew with race time");
            Require(simulationRestore < std::max(100.0, minuteSimulationRestore * 5.0),
                    "simulation restore grew with race time");
            Require(predictionRestore < std::max(100.0, minutePredictionRestore * 5.0),
                    "predictor restore grew with race time");
            if (guard == 1) Require(allocated <= minuteLive + 256u * 1024u, "stepping retained race history");
            if (guard == 2) {
                const auto additional = (i - 6000u) / 10u;
                Require(allocated <= minuteLive + additional * (minuteSnapshot + 4096u) +
                        256u * 1024u, "retained snapshots grew faster than linearly");
            }
        }
    }
    if (race->State().finished) {
        std::vector<std::uint8_t> replay;
        Require(simulation->RecordReplay(initial, challenge, controls,
                {"Long Run Test", "fv-long-run-test"}, &replay, &error), error);
        std::ofstream output(std::string(argv[5]) + ".Replay.Gbx", std::ios::binary);
        output.write(reinterpret_cast<const char *>(replay.data()), replay.size());
    }
    std::cout << "elapsed_s=" << std::chrono::duration<double>(Clock::now() - started).count() << '\n';
}
