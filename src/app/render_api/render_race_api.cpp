// The optional race layer of the C render API (render_race.h), over the
// embed API's Race and its race presentation. Built into the race library.

#include <foreverviewer/embed.h>
#include <foreverviewer/render_race.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <algorithm>
#include <atomic>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "app/render_api/render_api_internal.h"
#include "format/replay/replay_file.h"

namespace fe = foreverviewer::embed;
using namespace foreverviewer::render_api;

struct fvr_race_t {
    fvr_context context = nullptr;
    // Unique for the process, so that a snapshot never matches another race
    // made at a reused address.
    std::uint64_t id = 0u;
    std::unique_ptr<fe::Race> race;
    std::unique_ptr<fe::Renderer> renderer;
};

struct fvr_snapshot_t {
    std::uint64_t raceId = 0u;
    fe::Race::Snapshot snapshot;
};

namespace {

bool ReadMap(const fvr_map_desc &desc, std::vector<std::uint8_t> *bytes) {
    if (desc.bytes != nullptr && desc.byte_count > 0u) {
        const auto *begin = static_cast<const std::uint8_t *>(desc.bytes);
        bytes->assign(begin, begin + desc.byte_count);
        return true;
    }
    if (desc.path == nullptr) return false;
    std::ifstream file(std::filesystem::u8path(desc.path), std::ios::binary);
    if (!file) return false;
    bytes->assign(std::istreambuf_iterator<char>(file), {});
    return true;
}

void Destroy(fvr_race race) {
    try {
        race->context->vulkan->Drain();
    } catch (...) {
    }
    race->renderer.reset();
    race->race.reset();
    delete race;
}

}  // namespace

extern "C" {

FVR_API fvr_result fvr_race_create(fvr_context context, const fvr_map_desc *in, fvr_race *out) {
    return Guard([&]() -> fvr_result {
        fvr_map_desc desc;
        if (context == nullptr || out == nullptr || !ReadDesc(in, &desc)) {
            return Fail(FVR_ERROR_INVALID_ARGUMENT, "race_create: null argument or unsized desc");
        }
        *out = nullptr;
        std::vector<std::uint8_t> challenge;
        if (!ReadMap(desc, &challenge)) {
            return Fail(FVR_ERROR_LOAD, "race_create: no readable map path or bytes");
        }
        auto race = std::make_unique<fvr_race_t>();
        race->context = context;
        static std::atomic<std::uint64_t> nextId{1u};
        race->id = nextId++;
        std::string error;
        fe::Options options = context->options;
        options.lightingInBackground = (desc.flags & FVR_SCENE_LIGHTING_IN_BACKGROUND) != 0u;
        options.raceFigureMessages = (desc.flags & FVR_SCENE_RACE_FIGURE_MESSAGES) != 0u;
        race->race = fe::Race::Create(options, challenge, &error);
        if (!race->race) return Fail(FVR_ERROR_LOAD, error);
        race->renderer = fe::Renderer::Create(options, &error);
        if (!race->renderer) return Fail(FVR_ERROR_INSTALLATION, error);
        const std::string vehicleSkin = desc.vehicle_skin != nullptr ? desc.vehicle_skin : "";
        if (!race->renderer->LoadRace(*race->race, vehicleSkin, &error)) return Fail(FVR_ERROR_LOAD, error);
        fvr_race made = race.release();
        context->extras.emplace(made, [made]() { Destroy(made); });
        *out = made;
        return Ok();
    });
}

FVR_API void fvr_race_destroy(fvr_race race) {
    if (race == nullptr) return;
    race->context->extras.erase(race);
    Destroy(race);
}

FVR_API fvr_result fvr_race_set_vehicle_skin(fvr_race race, const char *skin) {
    return Guard([&]() -> fvr_result {
        if (race == nullptr || !race->renderer) return Fail(FVR_ERROR_INVALID_ARGUMENT, "race_set_vehicle_skin: no race");
        std::string error;
        if (!race->renderer->SetVehicleSkin(skin != nullptr ? skin : "", &error)) return Fail(FVR_ERROR_LOAD, error);
        return Ok();
    });
}

FVR_API fvr_result fvr_race_set_vehicle_skin_bytes(fvr_race race, const void *zip, size_t byte_count) {
    return Guard([&]() -> fvr_result {
        if (race == nullptr || !race->renderer || (zip == nullptr && byte_count != 0u))
            return Fail(FVR_ERROR_INVALID_ARGUMENT, "race_set_vehicle_skin: no race or no bytes");
        const auto *begin = static_cast<const std::uint8_t *>(zip);
        std::string error;
        if (!race->renderer->SetVehicleSkinBytes(std::vector<std::uint8_t>(begin, begin + byte_count), &error))
            return Fail(FVR_ERROR_LOAD, error);
        return Ok();
    });
}

FVR_API std::int32_t fvr_race_lighting_pending(fvr_race race) {
    return race != nullptr && race->renderer && race->renderer->LightingPending() ? 1 : 0;
}

FVR_API fvr_result fvr_race_set_controls(fvr_race race, const fvr_control_event *events, std::uint32_t count) {
    return Guard([&]() -> fvr_result {
        if (race == nullptr || (count > 0u && events == nullptr)) {
            return Fail(FVR_ERROR_INVALID_ARGUMENT, "race_set_controls: null argument");
        }
        std::vector<fe::ControlEvent> controls;
        controls.reserve(count);
        for (std::uint32_t index = 0u; index < count; ++index) {
            fvr_control_event event;
            if (!ReadElement(events, index, &event)) {
                return Fail(FVR_ERROR_INVALID_ARGUMENT, "race_set_controls: unsized event");
            }
            if (event.control > FVR_CONTROL_RESPAWN) {
                return Fail(FVR_ERROR_INVALID_ARGUMENT, "race_set_controls: unknown control");
            }
            controls.push_back({event.time_ms, static_cast<fe::Control>(event.control), event.value});
        }
        std::string error;
        if (!race->race->SetControls(std::move(controls), &error)) {
            return Fail(FVR_ERROR_INVALID_ARGUMENT, error);
        }
        return Ok();
    });
}

FVR_API fvr_result fvr_race_step(fvr_race race, std::uint32_t ticks) {
    return Guard([&]() -> fvr_result {
        if (race == nullptr) return Fail(FVR_ERROR_INVALID_ARGUMENT, "race_step: null race");
        std::string error;
        if (!race->race->Step(ticks, &error)) return Fail(FVR_ERROR_INTERNAL, error);
        return Ok();
    });
}

namespace {
fvr_result WriteRaceState(const fe::RaceState &state, fvr_race_state *out);
}

FVR_API fvr_result fvr_race_get_state(fvr_race race, fvr_race_state *out) {
    if (race == nullptr || out == nullptr) {
        return Fail(FVR_ERROR_INVALID_ARGUMENT, "race_get_state: null argument");
    }
    return WriteRaceState(race->race->State(), out);
}

namespace {
fvr_result WriteRaceState(const fe::RaceState &state, fvr_race_state *out) {
    fvr_race_state value{};
    value.size = sizeof value;
    value.time_ms = state.timeMs;
    value.position[0] = state.position.x;
    value.position[1] = state.position.y;
    value.position[2] = state.position.z;
    value.rotation[0] = state.rotation.x;
    value.rotation[1] = state.rotation.y;
    value.rotation[2] = state.rotation.z;
    value.rotation[3] = state.rotation.w;
    value.velocity[0] = state.velocity.x;
    value.velocity[1] = state.velocity.y;
    value.velocity[2] = state.velocity.z;
    value.forward_speed = state.forwardSpeed;
    value.side_speed = state.sideSpeed;
    value.steer = state.steer;
    value.gas = state.gas;
    value.brake = state.brake;
    for (std::uint32_t wheel = 0u; wheel < 4u; ++wheel) {
        value.wheel_contact |= state.wheelContact[wheel] ? 1u << wheel : 0u;
        value.wheel_sliding |= state.wheelSliding[wheel] ? 1u << wheel : 0u;
    }
    value.checkpoints = state.checkpoints;
    value.checkpoints_total = state.checkpointsTotal;
    value.laps_completed = state.lapsCompleted;
    value.laps = state.laps;
    value.respawns = state.respawns;
    value.finished = state.finished ? 1u : 0u;
    value.finish_time_ms = state.finishTimeMs;
    if (!WriteInfo(value, out)) return Fail(FVR_ERROR_INVALID_ARGUMENT, "race_get_state: unsized output");
    return Ok();
}
}  // namespace

FVR_API fvr_result fvr_race_save(fvr_race race, fvr_snapshot *out) {
    return Guard([&]() -> fvr_result {
        if (race == nullptr || out == nullptr) return Fail(FVR_ERROR_INVALID_ARGUMENT, "race_save: null argument");
        auto snapshot = std::make_unique<fvr_snapshot_t>();
        snapshot->raceId = race->id;
        snapshot->snapshot = race->race->Save();
        if (!snapshot->snapshot.Valid()) return Fail(FVR_ERROR_INTERNAL, "race_save: no snapshot");
        *out = snapshot.release();
        return Ok();
    });
}

FVR_API fvr_result fvr_race_restore(fvr_race race, fvr_snapshot snapshot) {
    return Guard([&]() -> fvr_result {
        if (race == nullptr || snapshot == nullptr || snapshot->raceId != race->id) {
            return Fail(FVR_ERROR_INVALID_ARGUMENT, "race_restore: null or another race's snapshot");
        }
        std::string error;
        if (!race->race->Restore(snapshot->snapshot, &error)) return Fail(FVR_ERROR_INTERNAL, error);
        return Ok();
    });
}

FVR_API std::uint32_t fvr_snapshot_time_ms(fvr_snapshot snapshot) {
    return snapshot != nullptr ? snapshot->snapshot.TimeMs() : 0u;
}

FVR_API void fvr_snapshot_destroy(fvr_snapshot snapshot) { delete snapshot; }

struct fvr_cameras_t {
    std::uint64_t raceId = 0u;
    std::shared_ptr<const fe::Renderer::RaceCameras> cameras;
};

FVR_API fvr_result fvr_race_save_cameras(fvr_race race, fvr_cameras *out) {
    return Guard([&]() -> fvr_result {
        if (race == nullptr || out == nullptr) return Fail(FVR_ERROR_INVALID_ARGUMENT, "race_save_cameras: null argument");
        auto saved = race->renderer ? race->renderer->SaveRaceCameras() : nullptr;
        if (!saved) return Fail(FVR_ERROR_INVALID_ARGUMENT, "race_save_cameras: no race shown");
        *out = new fvr_cameras_t{race->id, std::move(saved)};
        return Ok();
    });
}

FVR_API fvr_result fvr_race_restore_cameras(fvr_race race, fvr_cameras cameras) {
    return Guard([&]() -> fvr_result {
        if (race == nullptr || cameras == nullptr || !cameras->cameras) {
            return Fail(FVR_ERROR_INVALID_ARGUMENT, "race_restore_cameras: null argument");
        }
        if (cameras->raceId != race->id) return Fail(FVR_ERROR_INVALID_ARGUMENT, "race_restore_cameras: another race's");
        if (race->renderer) race->renderer->RestoreRaceCameras(*cameras->cameras);
        return Ok();
    });
}

FVR_API void fvr_cameras_destroy(fvr_cameras cameras) { delete cameras; }

FVR_API fvr_result fvr_race_render(fvr_race race, fvr_target target, const fvr_race_view *in,
                                   const fvr_submit *submitIn) {
    return Guard([&]() -> fvr_result {
        fvr_race_view view;
        if (race == nullptr || !ReadDesc(in, &view) ||
            (target == nullptr && (view.flags & FVR_RACE_VIEW_CAMERA_ONLY) == 0u)) {
            return Fail(FVR_ERROR_INVALID_ARGUMENT, "race_render: null argument or unsized view");
        }
        if (target != nullptr && race->context != target->context) {
            return Fail(FVR_ERROR_INVALID_ARGUMENT, "race_render: race and target of different contexts");
        }
        if (view.camera > 3u) return Fail(FVR_ERROR_INVALID_ARGUMENT, "race_render: camera is 1, 2 or 3");
        fvr_submit submit;
        if (const fvr_result result = ReadSubmit(submitIn, &submit); result != FVR_OK) return result;
        fe::RaceFrame frame;
        frame.camera = view.camera == 0u ? 1 : static_cast<int>(view.camera);
        frame.clockMs = view.clock_ms;
        frame.tickBlend = view.tick_blend;
        frame.exactBlend = (view.flags & FVR_RACE_VIEW_EXACT_BLEND) != 0u;
        frame.hud = (view.flags & FVR_RACE_VIEW_HUD) != 0u;
        frame.rewinding = (view.flags & FVR_RACE_VIEW_REWINDING) != 0u;
        frame.vehicle = (view.flags & FVR_RACE_VIEW_NO_CAR) == 0u;
        frame.exactClock = (view.flags & FVR_RACE_VIEW_EXACT_CLOCK) != 0u;
        if ((view.flags & FVR_RACE_VIEW_INTERFACE_TIME) != 0u) frame.interfaceTimeMs = view.interface_time_ms;
        fvr_camera c;
        if (view.view_camera != nullptr && !ReadDesc(view.view_camera, &c)) {
            return Fail(FVR_ERROR_INVALID_ARGUMENT, "race_render: unsized view camera");
        }
        if (view.view_camera != nullptr) {
            fe::Camera camera;
            camera.position = {c.position[0], c.position[1], c.position[2]};
            camera.target = {c.target[0], c.target[1], c.target[2]};
            if (c.up[0] != 0.0f || c.up[1] != 0.0f || c.up[2] != 0.0f) camera.up = {c.up[0], c.up[1], c.up[2]};
            if (c.vertical_fov_degrees > 0.0f) camera.verticalFovDegrees = c.vertical_fov_degrees;
            if (c.near_clip > 0.0f) camera.nearClip = c.near_clip;
            if (c.far_clip > 0.0f) camera.farClip = c.far_clip;
            frame.viewCamera = camera;
        }
        if ((view.flags & FVR_RACE_VIEW_CAMERA_ONLY) != 0u) {
            // The cameras moved on to the frame; nothing drawn.
            frame.cameraOnly = true;
            if ((view.flags & FVR_RACE_VIEW_RESET) != 0u) race->renderer->ResetRacePresentation();
            race->renderer->RenderRace(frame, {nullptr, 0, 0});
            return Ok();
        }
        if (const fvr_result ready = CheckReady(*target, submit); ready != FVR_OK) return ready;
        if ((view.flags & FVR_RACE_VIEW_RESET) != 0u) race->renderer->ResetRacePresentation();
        BeginFrame(*target, submit);
        try {
            race->renderer->RenderRace(frame, {&target->Image(), static_cast<int>(target->width),
                                               static_cast<int>(target->height)});
            EndFrame(*target, submit);
        } catch (...) {
            AbortFrame(*target, submit);
            throw;
        }
        return Ok();
    });
}

namespace {

fe::Vec3 Vec(const float *v) { return {v[0], v[1], v[2]}; }

fe::Quat Rotation(const float *q) {
    if (q[0] == 0.0f && q[1] == 0.0f && q[2] == 0.0f && q[3] == 0.0f) return {};
    return {q[3], q[0], q[1], q[2]};
}

fe::GhostPose Ghost(const fvr_ghost_pose &pose) { return {Vec(pose.position), Rotation(pose.rotation), pose.brake}; }

}  // namespace

struct fvr_replay_t {
    fe::ReplayRun run;
    std::vector<fvr_control_event> controls;
    // The Challenge.Gbx the replay carries; empty when it carries none.
    std::vector<std::uint8_t> challenge;
};

FVR_API fvr_result fvr_race_move_crowd(fvr_race race, const fvr_ghost_pose *poses, const float *rolled,
                                       std::uint32_t count) {
    return Guard([&]() -> fvr_result {
        if (race == nullptr || poses == nullptr || rolled == nullptr || count == 0u) {
            return Fail(FVR_ERROR_INVALID_ARGUMENT, "race_move_crowd: null argument");
        }
        std::vector<fe::GhostPose> moved;
        moved.reserve(count);
        for (std::uint32_t index = 0u; index < count; ++index) {
            fvr_ghost_pose pose;
            if (!ReadElement(poses, index, &pose)) return Fail(FVR_ERROR_INVALID_ARGUMENT, "race_move_crowd: unsized pose");
            moved.push_back(Ghost(pose));
        }
        if (!race->renderer->MoveRaceCrowd(moved, std::vector<float>(rolled, rolled + count))) {
            return Fail(FVR_ERROR_INVALID_ARGUMENT, "race_move_crowd: the crowd is not one single-pose run per car");
        }
        return Ok();
    });
}

struct fvr_sim_t {
    std::uint64_t raceId = 0u;
    std::unique_ptr<fe::RaceSimulation> sim;
};

FVR_API fvr_result fvr_sim_create(fvr_race race, fvr_sim *out) {
    return Guard([&]() -> fvr_result {
        if (race == nullptr || out == nullptr) return Fail(FVR_ERROR_INVALID_ARGUMENT, "sim_create: null argument");
        std::string error;
        auto sim = std::make_unique<fvr_sim_t>();
        sim->raceId = race->id;
        sim->sim = fe::RaceSimulation::Create(*race->race, &error);
        if (!sim->sim) return Fail(FVR_ERROR_INTERNAL, error);
        *out = sim.release();
        return Ok();
    });
}

FVR_API void fvr_sim_destroy(fvr_sim sim) { delete sim; }

FVR_API fvr_result fvr_sim_restore(fvr_sim sim, fvr_snapshot snapshot) {
    return Guard([&]() -> fvr_result {
        if (sim == nullptr || snapshot == nullptr || snapshot->raceId != sim->raceId) {
            return Fail(FVR_ERROR_INVALID_ARGUMENT, "sim_restore: null or another race's snapshot");
        }
        std::string error;
        if (!sim->sim->Restore(snapshot->snapshot, &error)) return Fail(FVR_ERROR_INTERNAL, error);
        return Ok();
    });
}

FVR_API fvr_result fvr_sim_save(fvr_sim sim, fvr_snapshot *out) {
    return Guard([&]() -> fvr_result {
        if (sim == nullptr || out == nullptr) return Fail(FVR_ERROR_INVALID_ARGUMENT, "sim_save: null argument");
        auto snapshot = std::make_unique<fvr_snapshot_t>();
        snapshot->raceId = sim->raceId;
        snapshot->snapshot = sim->sim->Save();
        if (!snapshot->snapshot.Valid()) return Fail(FVR_ERROR_INTERNAL, "sim_save: no snapshot");
        *out = snapshot.release();
        return Ok();
    });
}

FVR_API fvr_result fvr_sim_set_controls(fvr_sim sim, const fvr_control_event *events, std::uint32_t count) {
    return Guard([&]() -> fvr_result {
        if (sim == nullptr || (count > 0u && events == nullptr)) {
            return Fail(FVR_ERROR_INVALID_ARGUMENT, "sim_set_controls: null argument");
        }
        std::vector<fe::ControlEvent> controls;
        controls.reserve(count);
        for (std::uint32_t index = 0u; index < count; ++index) {
            fvr_control_event event;
            if (!ReadElement(events, index, &event)) return Fail(FVR_ERROR_INVALID_ARGUMENT, "sim_set_controls: unsized event");
            if (event.control > FVR_CONTROL_RESPAWN) return Fail(FVR_ERROR_INVALID_ARGUMENT, "sim_set_controls: unknown control");
            controls.push_back({event.time_ms, static_cast<fe::Control>(event.control), event.value});
        }
        std::string error;
        if (!sim->sim->SetControls(controls, &error)) return Fail(FVR_ERROR_INVALID_ARGUMENT, error);
        return Ok();
    });
}

FVR_API fvr_result fvr_sim_step(fvr_sim sim, std::uint32_t ticks) {
    return Guard([&]() -> fvr_result {
        if (sim == nullptr) return Fail(FVR_ERROR_INVALID_ARGUMENT, "sim_step: null simulation");
        std::string error;
        for (std::uint32_t tick = 0u; tick < ticks; ++tick)
            if (!sim->sim->Step(&error)) return Fail(FVR_ERROR_INTERNAL, error);
        return Ok();
    });
}

FVR_API fvr_result fvr_sim_get_state(fvr_sim sim, fvr_race_state *out) {
    if (sim == nullptr || out == nullptr) return Fail(FVR_ERROR_INVALID_ARGUMENT, "sim_get_state: null argument");
    return WriteRaceState(sim->sim->State(), out);
}

FVR_API fvr_result fvr_race_set_ghost(fvr_race race, const fvr_ghost_pose *poses, std::uint32_t count) {
    return Guard([&]() -> fvr_result {
        if (race == nullptr || (count > 0u && poses == nullptr)) {
            return Fail(FVR_ERROR_INVALID_ARGUMENT, "race_set_ghost: null argument");
        }
        std::vector<fe::GhostPose> converted;
        converted.reserve(count);
        for (std::uint32_t index = 0u; index < count; ++index) {
            fvr_ghost_pose pose;
            if (!ReadElement(poses, index, &pose)) return Fail(FVR_ERROR_INVALID_ARGUMENT, "race_set_ghost: unsized pose");
            converted.push_back(Ghost(pose));
        }
        race->renderer->SetRaceGhost(std::move(converted));
        return Ok();
    });
}

FVR_API fvr_result fvr_race_hold_ghost(fvr_race race, const fvr_ghost_pose *pose) {
    return Guard([&]() -> fvr_result {
        if (race == nullptr) return Fail(FVR_ERROR_INVALID_ARGUMENT, "race_hold_ghost: null race");
        fvr_ghost_pose held;
        if (pose != nullptr && !ReadDesc(pose, &held)) {
            return Fail(FVR_ERROR_INVALID_ARGUMENT, "race_hold_ghost: unsized pose");
        }
        race->renderer->HoldRaceGhost(pose != nullptr ? std::optional<fe::GhostPose>(Ghost(held)) : std::nullopt);
        return Ok();
    });
}

FVR_API fvr_result fvr_race_set_crowd(fvr_race race, const fvr_ghost_pose *poses,
                                      const std::uint32_t *run_counts, std::uint32_t run_count,
                                      std::uint32_t step_ms, const fvr_crowd_car *cars,
                                      std::uint32_t car_count, const char *const *skins,
                                      std::uint32_t skin_count) {
    return Guard([&]() -> fvr_result {
        if (race == nullptr || (run_count > 0u && (poses == nullptr || run_counts == nullptr)) ||
            (car_count > 0u && cars == nullptr) || (skin_count > 0u && skins == nullptr)) {
            return Fail(FVR_ERROR_INVALID_ARGUMENT, "race_set_crowd: null argument");
        }
        if (car_count == 0u) {
            race->renderer->SetRaceCrowd({}, {});
            return Ok();
        }
        if (step_ms == 0u || step_ms % 10u != 0u) {
            return Fail(FVR_ERROR_INVALID_ARGUMENT, "race_set_crowd: step_ms must be a multiple of 10");
        }
        std::vector<std::vector<fe::GhostPose>> runs(run_count);
        std::uint32_t at = 0u;
        for (std::uint32_t r = 0u; r < run_count; ++r) {
            runs[r].reserve(run_counts[r]);
            for (std::uint32_t k = 0u; k < run_counts[r]; ++k, ++at) {
                fvr_ghost_pose pose;
                if (!ReadElement(poses, at, &pose)) return Fail(FVR_ERROR_INVALID_ARGUMENT, "race_set_crowd: unsized pose");
                runs[r].push_back(Ghost(pose));
            }
        }
        std::vector<fe::CrowdCar> crowd;
        crowd.reserve(car_count);
        for (std::uint32_t index = 0u; index < car_count; ++index) {
            fvr_crowd_car car;
            if (!ReadElement(cars, index, &car)) return Fail(FVR_ERROR_INVALID_ARGUMENT, "race_set_crowd: unsized car");
            crowd.push_back({car.run, car.start_ms, car.skin});
        }
        std::vector<std::string> names;
        for (std::uint32_t index = 0u; index < skin_count; ++index) names.emplace_back(skins[index] ? skins[index] : "");
        std::string error;
        if (!race->renderer->SetRaceCrowd(fe::PackCrowdRuns(runs, step_ms), std::move(crowd), std::move(names), &error)) {
            return Fail(FVR_ERROR_INVALID_ARGUMENT, error);
        }
        return Ok();
    });
}

FVR_API fvr_result fvr_race_set_overlays(fvr_race race, const fvr_overlay *overlays, std::uint32_t count) {
    return Guard([&]() -> fvr_result {
        if (race == nullptr || (count > 0u && overlays == nullptr)) {
            return Fail(FVR_ERROR_INVALID_ARGUMENT, "race_set_overlays: null argument");
        }
        std::vector<fe::Renderer::Overlay> converted;
        converted.reserve(count);
        for (std::uint32_t index = 0u; index < count; ++index) {
            fvr_overlay t;
            if (!ReadElement(overlays, index, &t)) return Fail(FVR_ERROR_INVALID_ARGUMENT, "race_set_overlays: unsized overlay");
            fe::Renderer::Overlay out;
            out.text = t.text != nullptr ? t.text : "";
            out.image = t.image;
            out.x = t.x;
            out.y = t.y;
            out.height = t.height;
            out.scaleX = t.scale_x;
            out.scaleY = t.scale_y;
            out.rotation = t.rotation;
            for (int k = 0; k < 4; ++k) out.color[k] = t.color[k];
            out.centered = t.centered != 0u;
            out.anchor = static_cast<int>(t.anchor);
            for (int k = 0; k < 3; ++k) out.world[k] = t.world[k];
            converted.push_back(std::move(out));
        }
        race->renderer->SetRaceOverlays(std::move(converted));
        return Ok();
    });
}

FVR_API fvr_result fvr_race_add_image(fvr_race race, const std::uint8_t *rgba, std::uint32_t width,
                                      std::uint32_t height, std::uint32_t *image) {
    return Guard([&]() -> fvr_result {
        if (race == nullptr || rgba == nullptr || image == nullptr || width == 0u || height == 0u) {
            return Fail(FVR_ERROR_INVALID_ARGUMENT, "race_add_image: null or empty argument");
        }
        *image = race->renderer->AddRaceImage(rgba, width, height);
        if (*image == 0u) return Fail(FVR_ERROR_INVALID_ARGUMENT, "race_add_image: the picture could not be made");
        return Ok();
    });
}

FVR_API fvr_result fvr_race_set_hud_parts(fvr_race race, std::uint32_t parts) {
    if (race == nullptr) return Fail(FVR_ERROR_INVALID_ARGUMENT, "race_set_hud_parts: null race");
    fe::Renderer::HudParts p;
    p.challengeInfo = (parts & FVR_HUD_CHALLENGE_INFO) != 0u;
    p.music = (parts & FVR_HUD_MUSIC) != 0u;
    p.countdown = (parts & FVR_HUD_COUNTDOWN) != 0u;
    p.raceTime = (parts & FVR_HUD_RACE_TIME) != 0u;
    p.speed = (parts & FVR_HUD_SPEED) != 0u;
    p.checkpoints = (parts & FVR_HUD_CHECKPOINTS) != 0u;
    p.stunts = (parts & FVR_HUD_STUNTS) != 0u;
    race->renderer->SetRaceHudParts(p);
    return Ok();
}

FVR_API fvr_result fvr_race_set_triangles(fvr_race race, const fvr_triangles *batches, std::uint32_t count) {
    return Guard([&]() -> fvr_result {
        if (race == nullptr || (count > 0u && batches == nullptr)) return Fail(FVR_ERROR_INVALID_ARGUMENT, "race_set_triangles: null argument");
        std::vector<fe::Renderer::Triangles> out;
        for (std::uint32_t i = 0u; i < count; ++i) {
            fvr_triangles b;
            if (!ReadElement(batches, i, &b)) return Fail(FVR_ERROR_INVALID_ARGUMENT, "race_set_triangles: unsized batch");
            if ((b.vertex_count > 0u && b.vertices == nullptr) || (b.index_count > 0u && b.indices == nullptr))
                return Fail(FVR_ERROR_INVALID_ARGUMENT, "race_set_triangles: null vertices or indices");
            fe::Renderer::Triangles t;
            t.screen = b.screen != 0u;
            for (std::uint32_t v = 0u; v < b.vertex_count; ++v) {
                fvr_triangle_vertex vertex;
                if (!ReadElement(b.vertices, v, &vertex)) return Fail(FVR_ERROR_INVALID_ARGUMENT, "race_set_triangles: unsized vertex");
                fe::Renderer::TriangleVertex out;
                for (int k = 0; k < 3; ++k) out.position[k] = vertex.position[k];
                for (int k = 0; k < 4; ++k) out.color[k] = vertex.color[k];
                t.vertices.push_back(out);
            }
            t.indices.assign(b.indices, b.indices + b.index_count);
            out.push_back(std::move(t));
        }
        race->renderer->SetRaceTriangles(std::move(out));
        return Ok();
    });
}

FVR_API fvr_result fvr_race_set_media_effects(fvr_race race, const fvr_media_effects *effects) {
    return Guard([&]() -> fvr_result {
        if (race == nullptr) return Fail(FVR_ERROR_INVALID_ARGUMENT, "race_set_media_effects: null race");
        if (effects == nullptr) {
            race->renderer->SetRaceMediaEffects(nullptr);
            return Ok();
        }
        fvr_media_effects e;
        if (!ReadElement(effects, 0u, &e)) return Fail(FVR_ERROR_INVALID_ARGUMENT, "race_set_media_effects: unsized");
        fe::Renderer::MediaEffects out;
        out.bloom = e.bloom != 0u;
        out.colors = e.colors != 0u;
        out.colorsIntensity = e.colors_intensity;
        out.colorsFarIntensity = e.colors_far_intensity;
        out.colorsDistance = e.colors_distance;
        out.colorsFarDistance = e.colors_far_distance;
        for (int i = 0; i < 12; ++i) {
            out.colorsNear[i] = e.colors_near[i];
            out.colorsFar[i] = e.colors_far[i];
        }
        out.depthOfField = e.depth_of_field != 0u;
        out.lensSize = e.lens_size;
        out.forceFocus = e.force_focus != 0u;
        out.focusZ = e.focus_z;
        out.lightTrails = e.light_trails != 0u;
        race->renderer->SetRaceMediaEffects(&out);
        return Ok();
    });
}

FVR_API fvr_result fvr_race_remove_image(fvr_race race, std::uint32_t image) {
    return Guard([&]() -> fvr_result {
        if (race == nullptr) return Fail(FVR_ERROR_INVALID_ARGUMENT, "race_remove_image: null race");
        race->renderer->RemoveRaceImage(image);
        return Ok();
    });
}

FVR_API fvr_result fvr_race_load_ghost(fvr_race race, const void *replay, std::size_t byte_count) {
    return Guard([&]() -> fvr_result {
        if (race == nullptr || replay == nullptr || byte_count == 0u) {
            return Fail(FVR_ERROR_INVALID_ARGUMENT, "race_load_ghost: null argument");
        }
        const auto *begin = static_cast<const std::uint8_t *>(replay);
        std::string error;
        if (!race->race->LoadGhost(std::vector<std::uint8_t>(begin, begin + byte_count), &error)) {
            return Fail(FVR_ERROR_LOAD, error);
        }
        return Ok();
    });
}

FVR_API fvr_result fvr_race_follow_ghost(fvr_race race, std::uint32_t time_ms, std::int32_t jump) {
    return Guard([&]() -> fvr_result {
        if (race == nullptr) return Fail(FVR_ERROR_INVALID_ARGUMENT, "race_follow_ghost: null race");
        std::string error;
        if (!race->race->FollowGhost(time_ms, jump != 0, &error)) return Fail(FVR_ERROR_INTERNAL, error);
        return Ok();
    });
}

FVR_API fvr_result fvr_race_set_ghost_smoothing(fvr_race race, std::int32_t on) {
    return Guard([&]() -> fvr_result {
        if (race == nullptr) return Fail(FVR_ERROR_INVALID_ARGUMENT, "race_set_ghost_smoothing: null race");
        race->race->SetGhostSmoothing(on != 0);
        return Ok();
    });
}

FVR_API std::uint32_t fvr_race_ghost_duration(fvr_race race) {
    return race != nullptr ? race->race->GhostDurationMs() : 0u;
}

FVR_API fvr_result fvr_race_set_routes(fvr_race race, const fvr_route *routes, std::uint32_t count) {
    return Guard([&]() -> fvr_result {
        if (race == nullptr || (count > 0u && routes == nullptr)) {
            return Fail(FVR_ERROR_INVALID_ARGUMENT, "race_set_routes: null argument");
        }
        std::vector<fe::RaceRoute> converted;
        converted.reserve(count);
        for (std::uint32_t index = 0u; index < count; ++index) {
            fvr_route route;
            if (!ReadElement(routes, index, &route) || (route.point_count > 0u && route.points == nullptr) ||
                route.style > FVR_ROUTE_THIN) {
                return Fail(FVR_ERROR_INVALID_ARGUMENT, "race_set_routes: bad route");
            }
            fe::RaceRoute out;
            out.style = static_cast<fe::RaceRoute::Style>(route.style);
            out.color = {{route.color[0], route.color[1], route.color[2]}};
            out.points.reserve(route.point_count);
            for (std::uint32_t point = 0u; point < route.point_count; ++point) {
                fvr_route_point in;
                if (!ReadElement(route.points, point, &in)) {
                    return Fail(FVR_ERROR_INVALID_ARGUMENT, "race_set_routes: unsized point");
                }
                fe::RacePathPoint p;
                p.position = Vec(in.position);
                p.rotation = Rotation(in.rotation);
                p.motion = static_cast<fe::RacePathPoint::Motion>(std::min(in.motion, FVR_MOTION_WALL));
                p.gate = (in.flags & FVR_ROUTE_POINT_GATE) != 0u;
                p.ring = (in.flags & FVR_ROUTE_POINT_RING) != 0u;
                out.points.push_back(p);
            }
            converted.push_back(std::move(out));
        }
        race->renderer->SetRaceRoutes(std::move(converted));
        return Ok();
    });
}

FVR_API fvr_result fvr_race_create_hologram_mesh(fvr_race race, const fvr_hologram_vertex *vertices,
                                                 std::uint32_t vertexCount, const std::uint32_t *indices,
                                                 std::uint32_t indexCount, std::uint32_t *mesh) {
    return Guard([&]() -> fvr_result {
        if (race == nullptr || mesh == nullptr || vertices == nullptr || indices == nullptr || vertexCount == 0u ||
            indexCount % 3u != 0u) {
            return Fail(FVR_ERROR_INVALID_ARGUMENT, "create_hologram_mesh: bad mesh");
        }
        fe::HologramMesh converted;
        converted.vertices.reserve(vertexCount);
        for (std::uint32_t index = 0u; index < vertexCount; ++index) {
            fvr_hologram_vertex v;
            if (!ReadElement(vertices, index, &v)) {
                return Fail(FVR_ERROR_INVALID_ARGUMENT, "create_hologram_mesh: unsized vertex");
            }
            converted.vertices.push_back({Vec(v.position), Vec(v.normal), v.u, v.v});
        }
        for (std::uint32_t index = 0u; index < indexCount; ++index) {
            if (indices[index] >= vertexCount) {
                return Fail(FVR_ERROR_INVALID_ARGUMENT, "create_hologram_mesh: index out of range");
            }
        }
        converted.indices.assign(indices, indices + indexCount);
        *mesh = race->renderer->CreateHologramMesh(converted);
        return Ok();
    });
}

FVR_API fvr_result fvr_race_destroy_hologram_mesh(fvr_race race, std::uint32_t mesh) {
    return Guard([&]() -> fvr_result {
        if (race == nullptr) return Fail(FVR_ERROR_INVALID_ARGUMENT, "destroy_hologram_mesh: null race");
        race->renderer->DestroyHologramMesh(mesh);
        return Ok();
    });
}

FVR_API fvr_result fvr_race_set_holograms(fvr_race race, const fvr_hologram *holograms, std::uint32_t count) {
    return Guard([&]() -> fvr_result {
        if (race == nullptr || (count > 0u && holograms == nullptr)) {
            return Fail(FVR_ERROR_INVALID_ARGUMENT, "race_set_holograms: null argument");
        }
        std::vector<fe::Hologram> converted;
        converted.reserve(count);
        for (std::uint32_t index = 0u; index < count; ++index) {
            fvr_hologram in;
            if (!ReadElement(holograms, index, &in) || in.look > FVR_HOLOGRAM_GLOW) {
                return Fail(FVR_ERROR_INVALID_ARGUMENT, "race_set_holograms: unsized hologram or bad look");
            }
            fe::Hologram out;
            out.mesh = in.mesh;
            out.position = Vec(in.position);
            out.rotation = Rotation(in.rotation);
            if (in.scale[0] != 0.0f || in.scale[1] != 0.0f || in.scale[2] != 0.0f) out.scale = Vec(in.scale);
            out.color = {{in.color[0], in.color[1], in.color[2], in.color[3]}};
            out.look = static_cast<fe::Hologram::Look>(in.look);
            out.emphasis = in.emphasis;
            out.onTop = (in.flags & FVR_HOLOGRAM_ON_TOP) != 0u;
            converted.push_back(out);
        }
        race->renderer->SetRaceHolograms(std::move(converted));
        return Ok();
    });
}

FVR_API fvr_result fvr_race_project(fvr_race race, const float point[3], float pixel[2]) {
    return Guard([&]() -> fvr_result {
        if (race == nullptr || point == nullptr || pixel == nullptr) {
            return Fail(FVR_ERROR_INVALID_ARGUMENT, "race_project: null argument");
        }
        const auto projected = race->renderer->ProjectRacePoint(Vec(point));
        if (!projected) return Fail(FVR_ERROR_NOT_READY, "race_project: behind the camera or no frame yet");
        pixel[0] = (*projected)[0];
        pixel[1] = (*projected)[1];
        return Ok();
    });
}

FVR_API fvr_result fvr_race_last_frame_view(fvr_race race, float viewProjection[16], float eye[3], float size[2]) {
    return Guard([&]() -> fvr_result {
        if (race == nullptr || viewProjection == nullptr || eye == nullptr || size == nullptr) {
            return Fail(FVR_ERROR_INVALID_ARGUMENT, "race_last_frame_view: null argument");
        }
        const auto view = race->renderer->LastRaceFrameView();
        if (!view) return Fail(FVR_ERROR_NOT_READY, "race_last_frame_view: no frame yet");
        for (int i = 0; i < 16; ++i) viewProjection[i] = view->viewProjection[static_cast<std::size_t>(i)];
        eye[0] = view->eye.x;
        eye[1] = view->eye.y;
        eye[2] = view->eye.z;
        size[0] = view->width;
        size[1] = view->height;
        return Ok();
    });
}

FVR_API fvr_result fvr_race_get_grid(fvr_race race, float *squareSize, float *squareHeight) {
    if (race == nullptr || squareSize == nullptr || squareHeight == nullptr) {
        return Fail(FVR_ERROR_INVALID_ARGUMENT, "race_get_grid: null argument");
    }
    const auto grid = race->race->BlockGrid();
    *squareSize = grid[0];
    *squareHeight = grid[1];
    return Ok();
}

FVR_API fvr_result fvr_race_cast(fvr_race race, const float from[3], const float to[3], float *fraction) {
    return Guard([&]() -> fvr_result {
        if (race == nullptr || from == nullptr || to == nullptr || fraction == nullptr) {
            return Fail(FVR_ERROR_INVALID_ARGUMENT, "race_cast: null argument");
        }
        const auto hit = race->race->CastSegment({from[0], from[1], from[2]}, {to[0], to[1], to[2]});
        if (!hit) return Fail(FVR_ERROR_NOT_READY, "race_cast: meets no surface");
        *fraction = *hit;
        return Ok();
    });
}

FVR_API fvr_result fvr_race_ray(fvr_race race, float x, float y, float origin[3], float direction[3]) {
    return Guard([&]() -> fvr_result {
        if (race == nullptr || origin == nullptr || direction == nullptr) {
            return Fail(FVR_ERROR_INVALID_ARGUMENT, "race_ray: null argument");
        }
        const auto ray = race->renderer->RaceRay(x, y);
        if (!ray) return Fail(FVR_ERROR_NOT_READY, "race_ray: no frame yet");
        origin[0] = ray->origin.x;
        origin[1] = ray->origin.y;
        origin[2] = ray->origin.z;
        direction[0] = ray->direction.x;
        direction[1] = ray->direction.y;
        direction[2] = ray->direction.z;
        return Ok();
    });
}

FVR_API fvr_result fvr_race_last_camera(fvr_race race, fvr_camera *camera) {
    return Guard([&]() -> fvr_result {
        if (race == nullptr || camera == nullptr) return Fail(FVR_ERROR_INVALID_ARGUMENT, "last_camera: null");
        const auto last = race->renderer->LastRaceCamera();
        if (!last) return Fail(FVR_ERROR_NOT_READY, "last_camera: no frame yet");
        fvr_camera value{};
        value.size = sizeof value;
        const fe::Vec3 *vectors[3] = {&last->position, &last->target, &last->up};
        float *out[3] = {value.position, value.target, value.up};
        for (int index = 0; index < 3; ++index) {
            out[index][0] = vectors[index]->x;
            out[index][1] = vectors[index]->y;
            out[index][2] = vectors[index]->z;
        }
        value.vertical_fov_degrees = last->verticalFovDegrees;
        value.near_clip = last->nearClip;
        value.far_clip = last->farClip;
        if (!WriteInfo(value, camera)) return Fail(FVR_ERROR_INVALID_ARGUMENT, "last_camera: unsized output");
        return Ok();
    });
}

FVR_API fvr_result fvr_replay_read(fvr_context context, const void *bytes, std::size_t byteCount,
                                   fvr_replay *out) {
    return Guard([&]() -> fvr_result {
        if (context == nullptr || bytes == nullptr || byteCount == 0u || out == nullptr) {
            return Fail(FVR_ERROR_INVALID_ARGUMENT, "replay_read: null argument");
        }
        *out = nullptr;
        const auto *begin = static_cast<const std::uint8_t *>(bytes);
        auto replay = std::make_unique<fvr_replay_t>();
        std::string error;
        if (!fe::ReadReplay(context->options, std::vector<std::uint8_t>(begin, begin + byteCount), &replay->run,
                            &error)) {
            return Fail(FVR_ERROR_LOAD, error);
        }
        for (const fe::ControlEvent &event : replay->run.controls) {
            replay->controls.push_back({sizeof(fvr_control_event), event.timeMs,
                                        static_cast<std::uint32_t>(event.control), event.value});
        }
        if (ReadReplayEmbeddedChallengeBytes(begin, byteCount, &replay->challenge) !=
            ReplayFileReadError::Success) {
            replay->challenge.clear();
        }
        *out = replay.release();
        return Ok();
    });
}

FVR_API void fvr_replay_destroy(fvr_replay replay) { delete replay; }

FVR_API fvr_result fvr_replay_get_challenge(fvr_replay replay, const void **bytes,
                                            size_t *byteCount) {
    if (replay == nullptr || bytes == nullptr || byteCount == nullptr) {
        return Fail(FVR_ERROR_INVALID_ARGUMENT, "replay_get_challenge: null");
    }
    if (replay->challenge.empty()) {
        return Fail(FVR_ERROR_LOAD, "replay_get_challenge: the replay carries no challenge");
    }
    *bytes = replay->challenge.data();
    *byteCount = replay->challenge.size();
    return Ok();
}

FVR_API fvr_result fvr_replay_get_info(fvr_replay replay, fvr_replay_info *out) {
    if (replay == nullptr || out == nullptr) return Fail(FVR_ERROR_INVALID_ARGUMENT, "replay_get_info: null");
    fvr_replay_info value{};
    value.size = sizeof value;
    value.track_uid = replay->run.trackUid.c_str();
    value.track_name = replay->run.trackName.c_str();
    value.player = replay->run.player.c_str();
    value.finished = replay->run.finishMs ? 1u : 0u;
    value.finish_ms = replay->run.finishMs.value_or(0u);
    value.controls = replay->controls.data();
    value.control_count = static_cast<std::uint32_t>(replay->controls.size());
    if (!WriteInfo(value, out)) return Fail(FVR_ERROR_INVALID_ARGUMENT, "replay_get_info: unsized output");
    return Ok();
}

}  // extern "C"
