// The race layer is deterministic: the same controls give the same states
// and the same frames, and a restored snapshot replays exactly.

#include "module_test.h"

#include <foreverviewer/render_race.h>

#include <cmath>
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

// This view has road grids covering a large part of the track. Freeze
// car, clock and lighting, then compare the direct draws with both slots
// of the game's cached window. A short race never reaches its first rebuild.
int GameWindow(const Options &options) {
    const std::string stem = options.arguments.empty() ? "tmnf-67906" : options.arguments[0];
    const std::string path = CorpusMap(options, stem);
    if (path.empty()) return Skipped("no corpus map %s (--corpus)", stem.c_str());
    fvr::Context context;
    if (const int opened = OpenContext(options, 0u, &context); opened != Pass) return opened;
    fvr::Target target = fvr::Target::Create(context, Width, Height);
    if (!FVT_CHECK(target)) return Fail;
    fvr_map_desc map = FVR_INIT(fvr_map_desc);
    map.path = path.c_str();
    fvr_race race = nullptr;
    if (!FVT_CHECK(fvr_race_create(context.Get(), &map, &race) == FVR_OK)) return Fail;
    fvr_race_view view = FVR_INIT(fvr_race_view);
    view.flags = FVR_RACE_VIEW_NO_CAR | FVR_RACE_VIEW_INTERFACE_TIME;
    view.clock_ms = 2600.0;
    view.interface_time_ms = 2600;
    Image before;
    bool ok = true;
    for (unsigned index = 0u; index < 24u; ++index) {
        if (!FVT_CHECK(fvr_race_render(race, target.Get(), &view, nullptr) == FVR_OK)) {
            ok = false;
            break;
        }
        if (index != 3u && index < 20u) continue;
        Image frame;
        if (!ReadFrame(target.Get(), Width, Height, &frame)) {
            ok = false;
            break;
        }
        Dump(options, "game-window-" + std::to_string(index), frame);
        if (index == 3u) {
            before = std::move(frame);
            ok = FVT_CHECK(Lit(before) > 0.1);
        } else {
            const Difference diff = Compare(before, frame);
            std::printf("game-window frame %u: %zu bytes differ, max %d, mean %.6f\n",
                        index, diff.differing, diff.largest, diff.mean);
            ok = FVT_CHECK(diff.Identical()) && ok;
        }
    }
    fvr_race_destroy(race);
    return ok ? Pass : Failed("game window on %s", stem.c_str());
}
FVT_CASE("game-window", GameWindow, "MAP: alpha-tested road grids before and after the game window is cached");


// Editor-style camera navigation and an anchored picture, without a GUI
// launch or video export. All calls go through the public host API.
int TrackerView(const Options &options) {
    static_assert(FVR_RACE_VIEW_EXACT_BLEND == 0x20u);
    static_assert(FVR_RACE_VIEW_CAMERA_ONLY == 0x40u);
    const std::string stem = options.arguments.empty() ? "tmnf-67906" : options.arguments[0];
    const std::string path = CorpusMap(options, stem);
    if (path.empty()) return Skipped("no corpus map %s (--corpus)", stem.c_str());
    fvr::Context context;
    if (const int opened = OpenContext(options, 0u, &context); opened != Pass) return opened;
    fvr::Target target = fvr::Target::Create(context, Width, Height);
    if (!FVT_CHECK(target)) return Fail;
    fvr_map_desc map = FVR_INIT(fvr_map_desc);
    map.path = path.c_str();
    fvr_race race = nullptr;
    if (!FVT_CHECK(fvr_race_create(context.Get(), &map, &race) == FVR_OK)) return Fail;
    fvr_race_view view = FVR_INIT(fvr_race_view);
    view.flags = FVR_RACE_VIEW_INTERFACE_TIME | FVR_RACE_VIEW_EXACT_BLEND;
    view.clock_ms = 2600.125;
    view.interface_time_ms = 2600;
    view.tick_blend = 0.125f;
    bool ok = FVT_CHECK(fvr_race_render(race, target.Get(), &view, nullptr) == FVR_OK);
    fvr_camera camera = FVR_INIT(fvr_camera);
    ok = FVT_CHECK(fvr_race_last_camera(race, &camera) == FVR_OK) && ok;
    view.view_camera = &camera;
    Image before, withImage, after;
    ok = FVT_CHECK(fvr_race_render(race, target.Get(), &view, nullptr) == FVR_OK) &&
         ReadFrame(target.Get(), Width, Height, &before) && ok;

    float point[2] = {}, eye[3] = {}, size[2] = {}, matrix[16] = {};
    float square = 0.0f, height = 0.0f;
    ok = FVT_CHECK(fvr_race_project(race, camera.target, point) == FVR_OK &&
                   std::abs(point[0] - Width * 0.5f) < 2.0f && std::abs(point[1] - Height * 0.5f) < 2.0f) && ok;
    ok = FVT_CHECK(fvr_race_last_frame_view(race, matrix, eye, size) == FVR_OK &&
                   size[0] == Width && size[1] == Height) && ok;
    ok = FVT_CHECK(fvr_race_get_grid(race, &square, &height) == FVR_OK && square > 0.0f && height > 0.0f) && ok;

    fvr_cameras saved = nullptr;
    ok = FVT_CHECK(fvr_race_save_cameras(race, &saved) == FVR_OK && saved != nullptr) && ok;
    fvr_race_view cameraOnly = view;
    cameraOnly.flags |= FVR_RACE_VIEW_CAMERA_ONLY;
    cameraOnly.view_camera = nullptr;  // Exercise the underlying race camera.
    ok = FVT_CHECK(fvr_race_render(race, nullptr, &cameraOnly, nullptr) == FVR_OK) && ok;
    ok = FVT_CHECK(fvr_race_restore_cameras(race, saved) == FVR_OK) && ok;
    fvr_cameras_destroy(saved);
    ok = ReadFrame(target.Get(), Width, Height, &after) && ok;
    if (ok) ok = FVT_CHECK(Compare(before, after).Identical());

    const std::uint8_t picture[] = {
        238, 35, 217, 255, 238, 35, 217, 255,
        238, 35, 217, 255, 238, 35, 217, 255};
    fvr_overlay overlay = FVR_INIT(fvr_overlay);
    overlay.centered = 1u;
    overlay.scale_x = overlay.scale_y = 0.25f;
    overlay.color[0] = overlay.color[1] = overlay.color[2] = overlay.color[3] = 1.0f;
    overlay.anchor = FVR_OVERLAY_ANCHOR_WORLD;
    std::memcpy(overlay.world, camera.target, sizeof overlay.world);
    ok = FVT_CHECK(fvr_race_add_image(race, picture, 2u, 2u, &overlay.image) == FVR_OK && overlay.image != 0u) && ok;
    ok = FVT_CHECK(fvr_race_set_overlays(race, &overlay, 1u) == FVR_OK) && ok;
    ok = FVT_CHECK(fvr_race_render(race, target.Get(), &view, nullptr) == FVR_OK) &&
         ReadFrame(target.Get(), Width, Height, &withImage) && ok;
    ok = FVT_CHECK(fvr_race_set_overlays(race, nullptr, 0u) == FVR_OK) && ok;
    ok = FVT_CHECK(fvr_race_remove_image(race, overlay.image) == FVR_OK) && ok;
    ok = FVT_CHECK(fvr_race_render(race, target.Get(), &view, nullptr) == FVR_OK) &&
         ReadFrame(target.Get(), Width, Height, &after) && ok;
    if (ok) {
        const Difference visible = Compare(before, withImage);
        const Difference removed = Compare(before, after);
        std::printf("Tracker view: anchored picture changed %zu bytes; removal left %zu differences\n",
                    visible.differing, removed.differing);
        Dump(options, "tracker-overlay-absent", before);
        Dump(options, "tracker-overlay-present", withImage);
        Dump(options, "tracker-overlay-removed", after);
        ok = FVT_CHECK(visible.differing > 32u && removed.Identical());
    }
    fvr_race_destroy(race);
    return ok ? Pass : Failed("Tracker view on %s", stem.c_str());
}
FVT_CASE("tracker-view", TrackerView, "MAP: camera-only navigation, projection and anchored overlay");

} // namespace
} // namespace fvt
