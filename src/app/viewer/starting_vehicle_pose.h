#ifndef FOREVERVIEWER_STARTING_VEHICLE_POSE_H
#define FOREVERVIEWER_STARTING_VEHICLE_POSE_H

#include <forevervalidator/experimental/physics_sandbox_types.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace foreverviewer {

constexpr std::uint32_t StartingWheelContactSettleMs = 150u;

inline void ApplyStartingWheelCorpusPose(
        forevervalidator::experimental::PhysicsSandboxStateView &presentation,
        const forevervalidator::experimental::PhysicsSandboxStateView &settled) {
    if (presentation.timeMs > StartingWheelContactSettleMs) return;
    for (std::size_t index = 0u;
         index < presentation.car.wheelVisuals.size(); ++index) {
        // CSceneVehicleVis settles the wheel corpus separately. Suspension arms
        // continue to consume the simulation's authoritative displacement.
        presentation.car.wheelCorpusOffsetY[index] = std::max(
                presentation.car.wheelCorpusOffsetY[index],
                settled.car.wheelCorpusOffsetY[index]);
    }
}

} // namespace foreverviewer

#endif
