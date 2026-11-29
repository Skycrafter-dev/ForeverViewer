#pragma once

#include <array>
#include <cstdint>
#include <optional>

#include <forevervalidator/experimental/physics_sandbox_types.h>
#include "engine/core/gm_types.h"

namespace foreverviewer {

// AfterContacts snapshots the retained visual corpus, not the dynamic body.
// Advance each physics tick, and publish the corpus only on an actual paint.
class VehicleWaterPresentation {
public:
    using State = forevervalidator::experimental::PhysicsSandboxStateView;
    using Vector = forevervalidator::Vector3;

    void Reset() { *this = {}; }

    void ObservePhysics(const State &state) {
        if (!timeMs_ || state.timeMs < *timeMs_ || respawnCount_ != state.respawnCount) {
            Reset();
            PublishCorpus(state);
            current_.location = retained_;
            previous_ = current_;
            respawnCount_ = state.respawnCount;
        }
        if (timeMs_ && state.timeMs == *timeMs_) return;
        previous_ = current_;
        current_.location = retained_;
        const auto &speed = state.car.visualLocalLinearSpeed;
        current_.velocity = {speed.x, speed.y, speed.z};
        current_.velocity.Mult(retained_.rotation);
        timeMs_ = state.timeMs;
    }

    void PublishCorpus(const State &state) {
        retained_.rotation.Set(GmQuat{state.car.rotationW, state.car.rotationX,
                                     state.car.rotationY, state.car.rotationZ});
        retained_.translation = {state.car.position.x, state.car.position.y,
                                 state.car.position.z};
    }

    struct Source {
        std::array<float, 12> frame{};
        Vector velocity{};
    };

    Source Evaluate(std::uint64_t engineTimeMs, std::uint32_t periodMs = 10u) const {
        const auto phase = periodMs != 0u ? engineTimeMs % periodMs : 0u;
        const float blend = phase == 0u ? 1.0f
                : static_cast<float>(phase) / static_cast<float>(periodMs);
        GmIso4 location = current_.location;
        GmVec3 velocity = current_.velocity;
        if (blend < 1.0f) {
            location.SetBlend(previous_.location, current_.location, blend);
            velocity = {previous_.velocity.x + (velocity.x - previous_.velocity.x) * blend,
                        previous_.velocity.y + (velocity.y - previous_.velocity.y) * blend,
                        previous_.velocity.z + (velocity.z - previous_.velocity.z) * blend};
        }
        const auto x = location.rotation.Row(GmAxis::X);
        const auto y = location.rotation.Row(GmAxis::Y);
        const auto z = location.rotation.Row(GmAxis::Z);
        return {{x.x, x.y, x.z, y.x, y.y, y.z, z.x, z.y, z.z,
                 location.translation.x, location.translation.y, location.translation.z},
                {velocity.x, velocity.y, velocity.z}};
    }

private:
    struct Snapshot {
        GmIso4 location{};
        GmVec3 velocity{};
    };
    GmIso4 retained_{};
    Snapshot previous_{};
    Snapshot current_{};
    std::optional<std::uint64_t> timeMs_;
    std::uint32_t respawnCount_ = 0u;
};

} // namespace foreverviewer
