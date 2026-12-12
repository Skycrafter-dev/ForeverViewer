#pragma once

// The game's underground test for vehicles (CSceneVehicle's underground
// state, which drives GbxGameUnder and the vehicle's underground
// environment materials).
//
// Each frame the game casts a ray 40 m down from 1 m above the car through
// the blocks' collision. A block that is underground throughout gives the
// blend 1; a partly underground block with a segment from its face toward
// open air to its face toward the underground gives the hit's place along
// that segment; anything else leaves the car above ground. Under ground,
// a second ray 40 m up from the car must hit a ceiling, which decides the
// blend the same way; without one the car is above ground with the blend
// found below. A vehicle takes each result except a second one above
// ground in a row (its blend stays until it is under ground again), and
// draws its underground environment while under ground with a blend over
// one half.

#include <forevervalidator/experimental/physics_sandbox_types.h>

#include <cstdint>
#include <unordered_map>
#include <vector>

class CGameCtnChallenge;
class ReplaySceneBlockPlacements;
class StaticSceneModelCollection;

forevervalidator::experimental::PhysicsSandboxUndergroundProbe BuildUndergroundProbe(
        CGameCtnChallenge &challenge,
        const ReplaySceneBlockPlacements &placements,
        const StaticSceneModelCollection &models);

// One test's result: whether the car is under ground, and its blend.
struct UndergroundSample {
    bool underground = false;
    float blend = 0.0f;
};

class UndergroundProbeQuery {
public:
    UndergroundProbeQuery() = default;
    explicit UndergroundProbeQuery(const forevervalidator::experimental::PhysicsSandboxUndergroundProbe &probe);

    bool Empty() const { return probe_ == nullptr || probe_->zones.empty(); }
    UndergroundSample Sample(const forevervalidator::Vector3 &position) const;

private:
    struct Hit {
        std::int32_t zone = -1;
        forevervalidator::Vector3 point{};
    };
    // The nearest triangle crossing the vertical from `top` down to
    // `bottom` (down) or from `bottom` up to `top` (up).
    bool Cast(float x, float z, float bottom, float top, bool down, Hit *hit) const;
    UndergroundSample Classify(const Hit &hit) const;
    static std::uint64_t CellKey(std::int32_t x, std::int32_t z) {
        return (static_cast<std::uint64_t>(static_cast<std::uint32_t>(x)) << 32u) |
               static_cast<std::uint32_t>(z);
    }

    const forevervalidator::experimental::PhysicsSandboxUndergroundProbe *probe_ = nullptr;
    std::unordered_map<std::uint64_t, std::vector<std::uint32_t>> cells_;
};

// A vehicle's underground state across frames (CSceneVehicle +0x2a4/+0x2a8).
struct UndergroundVehicleState {
    bool underground = false;
    float blend = 0.0f;

    void Apply(const UndergroundSample &sample) {
        if (!sample.underground && !underground) return;
        underground = sample.underground;
        blend = sample.blend;
    }
    // The vehicle draws its underground environment.
    bool UndergroundEnvironment() const { return underground && blend > 0.5f; }
};
