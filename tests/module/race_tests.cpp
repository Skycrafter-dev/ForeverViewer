// The race layer is deterministic: the same controls give the same states
// and the same frames, and a restored snapshot replays exactly.

#include "module_test.h"

#include <foreverviewer/render_race.h>

#include <cstdio>
#include <cstring>
#include <iterator>
#include <string>
#include <vector>

namespace fvt {
namespace {

constexpr std::uint32_t Width = 320u, Height = 180u;
// Presentation clock of each frame (the race starts at 2600 ms).
constexpr double ClockMs[] = {0.0, 2600.0, 3300.0, 4100.0, 4800.0, 5600.0};

std::vector<fvr_control_event> Controls() {
    return {{sizeof(fvr_control_event), 0, FVR_CONTROL_ACCELERATE, 1},
            {sizeof(fvr_control_event), 600, FVR_CONTROL_STEER, -40000},
            {sizeof(fvr_control_event), 1300, FVR_CONTROL_STEER, 30000},
            {sizeof(fvr_control_event), 1700, FVR_CONTROL_BRAKE, 1},
            {sizeof(fvr_control_event), 1900, FVR_CONTROL_BRAKE, 0},
            {sizeof(fvr_control_event), 2000, FVR_CONTROL_STEER, 0}};
}

std::uint32_t Ticks(double clockMs) { return clockMs <= 2600.0 ? 0u : static_cast<std::uint32_t>((clockMs - 2600.0) / 10.0); }

struct Run {
    std::vector<fvr_race_state> states;
    std::vector<Image> frames;
};

bool SameState(const fvr_race_state &a, const fvr_race_state &b) { return std::memcmp(&a, &b, sizeof a) == 0; }

void PrintState(const char *what, const fvr_race_state &state) {
    std::printf("%s: %u ms at %.4f %.4f %.4f, %.3f m/s, steer %.2f, contact %x\n", what, state.time_ms,
                state.position[0], state.position[1], state.position[2], state.forward_speed, state.steer,
                state.wheel_contact);
}

// One race from the start through the clock list, a frame at each.
bool Drive(const fvr::Context &context, const fvr_map_desc &map, fvr_target target, Run *run) {
    fvr_race race = nullptr;
    if (!FVT_CHECK(fvr_race_create(context.Get(), &map, &race) == FVR_OK)) return false;
    const std::vector<fvr_control_event> controls = Controls();
    bool ok = FVT_CHECK(fvr_race_set_controls(race, controls.data(), static_cast<std::uint32_t>(controls.size())) ==
                        FVR_OK);
    for (const double clockMs : ClockMs) {
        if (!ok) break;
        fvr_race_state state = FVR_INIT(fvr_race_state);
        fvr_race_get_state(race, &state);
        const std::uint32_t ticks = Ticks(clockMs);
        if (ticks > state.time_ms / 10u) ok = FVT_CHECK(fvr_race_step(race, ticks - state.time_ms / 10u) == FVR_OK);
        fvr_race_view view = FVR_INIT(fvr_race_view);
        view.flags = FVR_RACE_VIEW_HUD | FVR_RACE_VIEW_INTERFACE_TIME;
        view.clock_ms = clockMs;
        view.interface_time_ms = static_cast<std::int64_t>(clockMs);
        Image frame;
        ok = ok && FVT_CHECK(fvr_race_render(race, target, &view, nullptr) == FVR_OK) &&
             ReadFrame(target, Width, Height, &frame);
        state = FVR_INIT(fvr_race_state);
        ok = ok && FVT_CHECK(fvr_race_get_state(race, &state) == FVR_OK);
        run->states.push_back(state);
        run->frames.push_back(std::move(frame));
    }
    fvr_race_destroy(race);
    return ok;
}

int RaceDeterminism(const Options &options) {
    const std::string stem = options.arguments.empty() ? "tmuf-2787" : options.arguments[0];
    const std::string path = CorpusMap(options, stem);
    if (path.empty()) return Skipped("no corpus map %s (--corpus)", stem.c_str());
    fvr::Context context;
    if (const int opened = OpenContext(options, 0u, &context); opened != Pass) return opened;
    fvr::Target target = fvr::Target::Create(context, Width, Height);
    if (!FVT_CHECK(target)) return Fail;
    fvr_map_desc map = FVR_INIT(fvr_map_desc);
    map.path = path.c_str();

    Run first, second;
    if (!Drive(context, map, target.Get(), &first) || !Drive(context, map, target.Get(), &second)) return Fail;
    bool ok = true;
    for (std::size_t frame = 0u; frame < first.frames.size(); ++frame) {
        const bool sameState = SameState(first.states[frame], second.states[frame]);
        const Difference difference = Compare(first.frames[frame], second.frames[frame]);
        std::printf("clock %5.0f ms: state %s, frame %s (%zu bytes differ, max %d), lit %.0f%%\n", ClockMs[frame],
                    sameState ? "same" : "DIFFERENT", difference.Identical() ? "same" : "DIFFERENT",
                    difference.differing, difference.largest, 100.0 * Lit(first.frames[frame]));
        if (!sameState) {
            PrintState("  first", first.states[frame]);
            PrintState("  second", second.states[frame]);
        }
        ok = ok && sameState && difference.Identical();
        Dump(options, "race-" + std::to_string(frame), first.frames[frame]);
    }
    const fvr_race_state &last = first.states.back();
    PrintState("end", last);
    // The controls moved the car.
    ok = FVT_CHECK(last.time_ms == Ticks(ClockMs[std::size(ClockMs) - 1u]) * 10u) &&
         FVT_CHECK(last.forward_speed > 5.0f) && ok;

    // Snapshots: save mid-race, drive on, restore and drive the same ticks.
    fvr_race race = nullptr;
    if (!FVT_CHECK(fvr_race_create(context.Get(), &map, &race) == FVR_OK)) return Fail;
    const std::vector<fvr_control_event> controls = Controls();
    fvr_race_set_controls(race, controls.data(), static_cast<std::uint32_t>(controls.size()));
    fvr_snapshot snapshot = nullptr;
    fvr_race_state ahead = FVR_INIT(fvr_race_state), replayed = FVR_INIT(fvr_race_state);
    const bool stepped = FVT_CHECK(fvr_race_step(race, 70u) == FVR_OK) &&
                         FVT_CHECK(fvr_race_save(race, &snapshot) == FVR_OK) &&
                         FVT_CHECK(fvr_snapshot_time_ms(snapshot) == 700u) &&
                         FVT_CHECK(fvr_race_step(race, 150u) == FVR_OK) &&
                         FVT_CHECK(fvr_race_get_state(race, &ahead) == FVR_OK) &&
                         FVT_CHECK(fvr_race_restore(race, snapshot) == FVR_OK) &&
                         FVT_CHECK(fvr_race_step(race, 150u) == FVR_OK) &&
                         FVT_CHECK(fvr_race_get_state(race, &replayed) == FVR_OK);
    if (snapshot != nullptr) fvr_snapshot_destroy(snapshot);
    fvr_race_destroy(race);
    const bool sameReplay = stepped && SameState(ahead, replayed);
    std::printf("snapshot at 700 ms, replayed to 2200 ms: %s\n", sameReplay ? "same state" : "DIFFERENT");
    if (stepped && !sameReplay) {
        PrintState("  ahead", ahead);
        PrintState("  replayed", replayed);
    }
    ok = ok && sameReplay;
    // The uninterrupted race reached the same state at that tick.
    ok = FVT_CHECK(first.states[4].time_ms == 2200u && SameState(ahead, first.states[4])) && ok;
    return ok ? Pass : Failed("race determinism on %s", stem.c_str());
}
FVT_CASE("race-determinism", RaceDeterminism,
         "MAP: the same controls give the same race states and frames; snapshots replay exactly");

} // namespace
} // namespace fvt
