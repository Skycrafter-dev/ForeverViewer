#ifndef FOREVERVIEWER_RENDER_RACE_HPP
#define FOREVERVIEWER_RENDER_RACE_HPP

// C++ wrapper over the optional race layer (render_race.h), as render.hpp
// wraps render.h: move-only owners, no exceptions, fvr_last_error() says
// why a call failed.

#include <foreverviewer/render.hpp>
#include <foreverviewer/render_race.h>

#include <cstdint>
#include <vector>

namespace fvr {

class Snapshot : public detail::Owner<fvr_snapshot, fvr_snapshot_destroy> {
public:
    using Owner::Owner;
    std::uint32_t TimeMs() const { return fvr_snapshot_time_ms(Get()); }
};

class Replay : public detail::Owner<fvr_replay, fvr_replay_destroy> {
public:
    using Owner::Owner;
    static Replay Read(const Context &context, const void *bytes, std::size_t count) {
        fvr_replay handle = nullptr;
        fvr_replay_read(context.Get(), bytes, count, &handle);
        return Replay(handle);
    }
    fvr_replay_info Info() const {
        fvr_replay_info info = FVR_INIT(fvr_replay_info);
        fvr_replay_get_info(Get(), &info);
        return info;
    }
};

class Race : public detail::Owner<fvr_race, fvr_race_destroy> {
public:
    using Owner::Owner;
    static Race Create(const Context &context, const fvr_map_desc &map) {
        fvr_race handle = nullptr;
        fvr_race_create(context.Get(), &map, &handle);
        return Race(handle, context.Life());
    }
    static Race Create(const Context &context, const char *path) {
        fvr_map_desc map = FVR_INIT(fvr_map_desc);
        map.path = path;
        return Create(context, map);
    }
    bool SetControls(const std::vector<fvr_control_event> &events) const {
        return fvr_race_set_controls(Get(), events.data(), static_cast<std::uint32_t>(events.size())) == FVR_OK;
    }
    bool Step(std::uint32_t ticks = 1u) const { return fvr_race_step(Get(), ticks) == FVR_OK; }
    // The car's skin from the next frame on, as Scene::SetVehicleSkin.
    bool SetVehicleSkin(const char *skin) const { return fvr_race_set_vehicle_skin(Get(), skin) == FVR_OK; }
    bool SetVehicleSkinBytes(const void *zip, std::size_t count) const {
        return fvr_race_set_vehicle_skin_bytes(Get(), zip, count) == FVR_OK;
    }
    fvr_race_state State() const {
        fvr_race_state state = FVR_INIT(fvr_race_state);
        fvr_race_get_state(Get(), &state);
        return state;
    }
    Snapshot Save() const {
        fvr_snapshot handle = nullptr;
        fvr_race_save(Get(), &handle);
        return Snapshot(handle);
    }
    bool Restore(const Snapshot &snapshot) const { return fvr_race_restore(Get(), snapshot.Get()) == FVR_OK; }
    bool Render(fvr_target target, const fvr_race_view &view, const fvr_submit *submit = nullptr) const {
        return fvr_race_render(Get(), target, &view, submit) == FVR_OK;
    }
    bool Render(const Target &target, const fvr_race_view &view, const fvr_submit *submit = nullptr) const {
        return Render(target.Get(), view, submit);
    }
    bool SetGhost(const std::vector<fvr_ghost_pose> &poses) const {
        return fvr_race_set_ghost(Get(), poses.data(), static_cast<std::uint32_t>(poses.size())) == FVR_OK;
    }
    bool HoldGhost(const fvr_ghost_pose *pose) const { return fvr_race_hold_ghost(Get(), pose) == FVR_OK; }
    bool SetRoutes(const std::vector<fvr_route> &routes) const {
        return fvr_race_set_routes(Get(), routes.data(), static_cast<std::uint32_t>(routes.size())) == FVR_OK;
    }
    bool SetHolograms(const std::vector<fvr_hologram> &holograms) const {
        return fvr_race_set_holograms(Get(), holograms.data(), static_cast<std::uint32_t>(holograms.size())) ==
               FVR_OK;
    }
};

}  // namespace fvr

#endif
