#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <vector>

#include <forevervalidator/camera.h>
#include <forevervalidator/experimental/physics_sandbox.h>
#include "app/viewer/render_camera.h"

namespace foreverviewer {

// TmForever's race clock counts whole milliseconds (its MwTime): physics
// ticks, the car's blend between ticks and the particles' clock all read it,
// so a frame drawn between two milliseconds shows the earlier one and the
// blend between two ticks moves in steps of 0.1.
inline std::int64_t NativeRaceClockUs(std::int64_t us) {
    return (us >= 0 ? us / 1000 : -((-us + 999) / 1000)) * 1000;
}
inline float NativeTickBlend(float blend) {
    return std::floor(std::clamp(blend, 0.0f, 1.0f) * 10.0f + 1e-4f) / 10.0f;
}

forevervalidator::camera::RaceCameraVehicleState CameraVehicle(
        const forevervalidator::experimental::PhysicsSandboxStateView &state,
        std::optional<std::uint32_t> presentationTimeMs = std::nullopt);

forevervalidator::camera::RaceCameraVehicleState PresentedCameraVehicle(
        const forevervalidator::experimental::PhysicsSandboxStateView &simulation,
        const forevervalidator::experimental::PhysicsSandboxStateView &visible,
        std::uint32_t cameraTimeMs);

// One retained native controller per viewport. Simulation ticks do not reset
// or advance it; each presentation supplies the visual pose and current inputs.
class RaceCameraPresentation {
  public:
    // The controller's whole state at one moment, to carry on from later.
    struct State {
        forevervalidator::camera::RaceCameraSession::State session;
        std::optional<std::uint32_t> respawnCount;
    };

    explicit RaceCameraPresentation(
            forevervalidator::camera::RaceCameraSession &session);
    RenderCameraOutput Evaluate(
            const forevervalidator::camera::RaceCameraQuery &query,
            std::uint32_t respawnCount = 0u);
    void Reset();
    void ForceOutput(const std::array<float, 12u> &location, float fieldOfViewDegrees) {
        session_.ForceOutput(location, fieldOfViewDegrees);
    }
    State Save() const;
    void Restore(const State &state);

  private:
    forevervalidator::camera::RaceCameraSession &session_;
    std::optional<std::uint32_t> respawnCount_;
};

inline constexpr std::uint32_t DefaultFinishCameraDurationMs = 3000u;

forevervalidator::camera::RaceCameraOutput EvaluateDefaultFinishCamera(
        const forevervalidator::camera::RaceCameraOutput &finishCamera,
        std::uint64_t elapsedMs);

RenderCameraOutput EvaluateDefaultFinishCamera(
        const RenderCameraOutput &finishCamera, std::uint64_t elapsedMs);

// Which wheels touch a surface while the countdown holds the car at its
// spawn pose with the reset suspension: a wheel within 2 cm of where the
// settled car rests it. (The Island car spawns 2.6 cm above that and its
// Race3 camera is airborne through the countdown; Bay's and Coast's cars are
// within 1.1 cm and are not.)
std::array<bool, 4> CountdownWheelHasSurface(
        const forevervalidator::experimental::PhysicsSandboxStateView &spawn,
        const forevervalidator::experimental::PhysicsSandboxStateView &settled);

forevervalidator::camera::RaceCameraVehicleState CountdownCameraVehicle(
        const forevervalidator::experimental::PhysicsSandboxStateView &state,
        const forevervalidator::experimental::PhysicsSandboxStateView
                &cameraTargetState,
        std::uint32_t presentationTimeMs);

// Inline: only race code, which links the simulation, calls it.
inline std::optional<forevervalidator::camera::SegmentHit> IntersectScene(
        const forevervalidator::experimental::PhysicsSandbox &session,
        const forevervalidator::camera::SegmentQuery &query) {
    const auto fraction = session.IntersectStaticSegment(
            {query.start.x, query.start.y, query.start.z},
            {query.end.x, query.end.y, query.end.z});
    return fraction ? std::optional<forevervalidator::camera::SegmentHit>(
                              {*fraction})
                    : std::nullopt;
}

forevervalidator::experimental::PhysicsSandboxStateView
InterpolatePresentationState(
        const forevervalidator::experimental::PhysicsSandboxStateView &from,
        const forevervalidator::experimental::PhysicsSandboxStateView &to,
        float blend,
        std::uint64_t presentationTimeMs);

forevervalidator::experimental::PhysicsSandboxStateView
InterpolateVehicleParticleSourceWindow(
        const forevervalidator::experimental::PhysicsSandboxStateView &from,
        const forevervalidator::experimental::PhysicsSandboxStateView &to,
        float sourceBlend, float stateBlend, std::uint64_t managerTimeMs);

forevervalidator::experimental::PhysicsSandboxStateView
InterpolateVehicleParticlePresentationState(
        const forevervalidator::experimental::PhysicsSandboxStateView &from,
        const forevervalidator::experimental::PhysicsSandboxStateView &to,
        std::uint64_t engineTimeMs,
        std::uint32_t simulationPeriodMs = 10u);

forevervalidator::experimental::PhysicsSandboxStateView
InterpolateVehicleParticlePresentationPhase(
        const forevervalidator::experimental::PhysicsSandboxStateView &from,
        const forevervalidator::experimental::PhysicsSandboxStateView &to,
        std::uint32_t enginePhaseMs,
        std::uint32_t simulationPeriodMs = 10u);

forevervalidator::experimental::PhysicsSandboxStateView
InterpolateVehicleParticleEmitterPresentationState(
        const forevervalidator::experimental::PhysicsSandboxStateView &from,
        const forevervalidator::experimental::PhysicsSandboxStateView &to,
        std::uint32_t simulationPeriodMs = 10u);

forevervalidator::experimental::PhysicsSandboxStateView
SelectVehicleParticleCaptureEmitterPresentationState(
        const forevervalidator::experimental::PhysicsSandboxStateView
                &previous,
        const forevervalidator::experimental::PhysicsSandboxStateView
                &current,
        bool usePreviousEmitterBoundary,
        bool publishCurrentBoundary,
        std::uint32_t simulationPeriodMs = 10u);

forevervalidator::experimental::PhysicsSandboxStateView
RetimestampVehicleParticleGatePresentationState(
        const forevervalidator::experimental::PhysicsSandboxStateView
                &previous,
        const forevervalidator::experimental::PhysicsSandboxStateView
                &current);

forevervalidator::experimental::PhysicsSandboxStateView
AdvanceVehicleParticlePresentationClock(
        const forevervalidator::experimental::PhysicsSandboxStateView &state,
        std::uint32_t advanceMs);

forevervalidator::experimental::PhysicsSandboxStateView
SelectVehicleParticleCapturePresentationState(
        const forevervalidator::experimental::PhysicsSandboxStateView
                &previous,
        const forevervalidator::experimental::PhysicsSandboxStateView
                &current,
        bool usePreviousGateSample,
        std::optional<std::uint64_t> explicitEngineTimeMs,
        std::optional<std::uint32_t> enginePhaseMs,
        bool retainTerminalPreviousClock,
        std::uint32_t simulationPeriodMs = 10u);

struct VehiclePresentationSamples {
    forevervalidator::experimental::PhysicsSandboxStateView visible;
    forevervalidator::experimental::PhysicsSandboxStateView particleEmitter;
    forevervalidator::experimental::PhysicsSandboxStateView effects;
};

VehiclePresentationSamples EvaluateVehiclePresentationSamples(
        const forevervalidator::experimental::PhysicsSandboxStateView &from,
        const forevervalidator::experimental::PhysicsSandboxStateView &to,
        float visibleBlend, std::uint64_t presentationTimeMs,
        std::uint32_t simulationPeriodMs = 10u);

// Explicit retained-hierarchy samples for repeated/forced capture histories.
// Ordinary playback and export use the two-state overload above.
VehiclePresentationSamples EvaluateVehiclePresentationSamples(
        const forevervalidator::experimental::PhysicsSandboxStateView
                &precedingSynchronized,
        const forevervalidator::experimental::PhysicsSandboxStateView
                &synchronized,
        const forevervalidator::experimental::PhysicsSandboxStateView &current,
        float visibleBlend, std::uint64_t presentationTimeMs,
        std::uint32_t simulationPeriodMs = 10u);

void AdvanceVehiclePresentationStateHistory(
        forevervalidator::experimental::PhysicsSandboxStateView
                &precedingSynchronized,
        forevervalidator::experimental::PhysicsSandboxStateView &synchronized,
        forevervalidator::experimental::PhysicsSandboxStateView &current,
        const forevervalidator::experimental::PhysicsSandboxStateView &next);

void SynchronizeVehiclePresentation(
        forevervalidator::experimental::PhysicsSandboxStateView &presentation,
        const forevervalidator::experimental::PhysicsSandboxStateView
                &vehicleState);

void SynchronizeVehicleWheelAnimation(
        forevervalidator::experimental::PhysicsSandboxStateView &presentation,
        const forevervalidator::experimental::PhysicsSandboxStateView
                &asynchronousState);

} // namespace foreverviewer
