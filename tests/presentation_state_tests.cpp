#include "app/viewer/capture_presentation_history.h"
#include "app/viewer/hud_speed_distance.h"
#include "app/viewer/presentation_state.h"
#include "app/viewer/vehicle_particle_source.h"
#include "app/viewer/scene_animation_clock.h"
#include "app/viewer/video_presentation_clock.h"
#include "app/viewer/vehicle_water_presentation.h"
#include "data/camera/native_camera_config.h"
#include "simulation/runtime/replay_simulation_runtime.h"
#include "simulation/runtime/replay_wheel_visual_state.h"

#include <cmath>
#include <iostream>
#include <utility>
#include <vector>

namespace camera = forevervalidator::camera;
namespace sandbox = forevervalidator::experimental;

namespace {

bool Close(float a, float b, float epsilon = 1.0e-4f) {
    return std::fabs(a - b) <= epsilon;
}

bool SameCamera(const camera::RaceCameraOutput &a,
                const camera::RaceCameraOutput &b) {
    const auto &p = a.transform.position;
    const auto &q = b.transform.position;
    const auto &r = a.transform.rotation;
    const auto &s = b.transform.rotation;
    return p.x == q.x && p.y == q.y && p.z == q.z &&
           r.w == s.w && r.x == s.x && r.y == s.y && r.z == s.z &&
           a.lens.fieldOfViewDegrees == b.lens.fieldOfViewDegrees &&
           a.lens.parameter1 == b.lens.parameter1 &&
           a.lens.parameter2 == b.lens.parameter2 &&
           a.lens.nearClipDistance == b.lens.nearClipDistance &&
           a.lens.farClipDistance == b.lens.farClipDistance;
}

bool TestWaterPresentationSnapshots() {
    foreverviewer::VehicleWaterPresentation water;
    sandbox::PhysicsSandboxStateView physics;
    physics.car.position = {10.0f, 2.0f, 3.0f};
    physics.car.visualLocalLinearSpeed = {0.0f, 0.0f, 10.0f};
    water.ObservePhysics(physics);
    auto paint = physics;
    paint.car.position.x = 20.0f;
    water.PublishCorpus(paint);
    physics.timeMs = 10u;
    physics.car.position.x = 1000.0f;
    water.ObservePhysics(physics);
    const auto oneTick = water.Evaluate(2618u);
    const auto boundary = water.Evaluate(2620u);
    if (!Close(oneTick.frame[9], 18.0f) || boundary.frame[9] != 20.0f) {
        std::cerr << "water did not blend retained corpus snapshots at native phase\n";
        return false;
    }
    // Repeated paints without physics must not shift the snapshot pair.
    paint.car.position.x = 30.0f;
    water.PublishCorpus(paint);
    water.ObservePhysics(physics);
    if (!Close(water.Evaluate(2618u).frame[9], 18.0f)) return false;
    physics.timeMs = 20u;
    water.ObservePhysics(physics);
    physics.timeMs = 30u;
    water.ObservePhysics(physics);
    if (water.Evaluate(2631u).frame[9] != 30.0f) {
        std::cerr << "multiple physics ticks did not retain the same painted pose\n";
        return false;
    }
    // Velocity belongs to the retained corpus basis, not the current body.
    paint.car.rotationW = std::sqrt(0.5f);
    paint.car.rotationY = std::sqrt(0.5f);
    water.PublishCorpus(paint);
    physics.timeMs = 40u;
    water.ObservePhysics(physics);
    const auto turning = water.Evaluate(2645u);
    if (!Close(turning.velocity.x, 5.0f) || !Close(turning.velocity.z, 5.0f)) {
        std::cerr << "water velocity did not blend in retained corpus coordinates\n";
        return false;
    }
    physics.timeMs = 0u;
    water.ObservePhysics(physics);
    if (water.Evaluate(2600u).frame[9] != 1000.0f) return false;
    physics.timeMs = 10u;
    ++physics.respawnCount;
    physics.car.position.x = 42.0f;
    water.ObservePhysics(physics);
    if (water.Evaluate(2610u).frame[9] != 42.0f) return false;
    return true;
}

bool TestRecordedParticleSourceWindow() {
    sandbox::PhysicsSandboxStateView from, to;
    from.timeMs = 2340;
    to.timeMs = 2350;
    from.car.rotationW = to.car.rotationW = 1;
    from.car.position = {10, 2, 3};
    to.car.position = {20, 2, 3};
    to.car.wheelVisuals[0].localGroundContactPosition = {1, 0, 0};
    to.car.wheelVisuals[0].sliding = true;
    from.car.corpusRotation = to.car.corpusRotation =
            std::array<float, 9>{1, 0, 0, 0, 1, 0, 0, 0, 1};
    const auto sample = foreverviewer::InterpolateVehicleParticleSourceWindow(
            from, to, .9f, 1.0f, 2349);
    const auto emitter = foreverviewer::NativeVehicleParticleWheelEmitterPosition(
            sample.car, {1, 0, 0}, {0, .01f, 0}, true);
    const auto worldEmitter = foreverviewer::NativeVehicleParticleWheelEmitterPosition(
            sample.car, {1, 0, 0}, {0, .01f, 0}, false);
    from.car.position = {203.416061401f, 8.395431519f, 364.219543457f};
    to.car.position = {203.095840454f, 8.350892067f, 364.218688965f};
    const auto native = foreverviewer::InterpolateVehicleParticleSourceWindow(
            from, to, .899999976f, 1, 2349);
    if (native.car.position.x != 203.127868652f ||
        native.car.position.y != 8.355345726f ||
        native.car.position.z != 364.218780518f) return false;
    return sample.timeMs == 2349 && sample.car.corpusRotation &&
            Close(emitter.x, 20) && Close(emitter.y, 2.01f) &&
            worldEmitter.x == 1 && worldEmitter.y == .01f &&
            Close(sample.car.position.x, 19) &&
            Close(sample.car.wheelVisuals[0].groundContactPosition.x, 20) &&
            sample.car.wheelVisuals[0].sliding;
}

bool TestPresentedCameraInputs() {
    sandbox::PhysicsSandboxStateView simulation;
    simulation.timeMs = 100u;
    simulation.car.position = {12.0f, 3.0f, 8.0f};
    simulation.car.rotationW = 1.0f;
    simulation.car.signedSpeed = 140.0f;
    simulation.steering = -0.7f;
    simulation.car.wheelContact = {true, false, true, false};
    simulation.car.wheelHasSurface = {false, false, true, true};
    auto visible = simulation;
    visible.car.position = {11.0f, 2.0f, 7.0f};
    visible.car.signedSpeed = 120.0f;
    visible.steering = 0.1f;
    visible.car.wheelContact.fill(false);
    const auto input = foreverviewer::PresentedCameraVehicle(
            simulation, visible, 3107u);
    if (input.timeMs != 3107u || input.transform.position.x != 11.0f ||
        input.transform.position.y != 2.0f || input.transform.position.z != 7.0f ||
        !input.resetTransform || input.resetTransform->position.x != 12.0f ||
        input.signedSpeed != static_cast<float>(140.0 * 3.5999999046325684) ||
        input.steering != -0.7f ||
        input.wheelContact != simulation.car.wheelContact ||
        input.wheelHasSurface != simulation.car.wheelHasSurface) {
        std::cerr << "camera must read the visible pose, simulation reset pose, current vehicle inputs and km/h speed\n";
        return false;
    }
    return true;
}

bool TestCameraPresentationLifecycle() {
    const auto environment = camera::detail::RaceCameraEnvironmentFactory::Create(
            NativeCameraConfig());
    for (const auto profile : {camera::RaceCameraProfile::Race2,
                               camera::RaceCameraProfile::Race3}) {
        for (const unsigned fps : {30u, 60u, 120u, 144u}) {
            camera::RaceCameraSession actual(environment, profile);
            camera::RaceCameraSession expected(environment, profile);
            foreverviewer::RaceCameraPresentation presentation(actual);
            camera::RaceCameraOutput previous;
            unsigned movingSubticks = 0u;
            std::uint64_t previousTick = 0u;
            for (unsigned frame = 0; frame <= fps * 2; ++frame) {
                const unsigned time = frame * 1000u / fps;
                sandbox::PhysicsSandboxStateView simulation;
                simulation.timeMs = time / 10u * 10u;
                simulation.car.rotationW = 1.0f;
                simulation.car.position = {static_cast<float>(simulation.timeMs) * 0.03f, 0.0f, 0.0f};
                simulation.car.signedSpeed = 108.0f;
                simulation.accelerate = 1.0f;
                simulation.car.cameraSupportUp = {0.0f, 10.0f, 0.0f};
                simulation.car.wheelContact.fill(true);
                simulation.car.wheelHasSurface.fill(true);
                auto visible = simulation;
                const float angle = static_cast<float>(time) * 0.0005f;
                visible.car.rotationW = std::cos(angle);
                visible.car.rotationY = std::sin(angle);
                visible.car.position.x = static_cast<float>(time) * 0.03f;
                camera::RaceCameraQuery query{
                        foreverviewer::PresentedCameraVehicle(simulation, visible, time), {}};
                const unsigned respawns = time >= 1000u ? 1u : 0u;
                // A respawn and an explicit camera reselection are reset
                // events. Neither a physics tick nor a render frame is one.
                if (frame == 0u || frame == fps) expected.Reset(query.vehicle);
                if (frame == fps + fps / 2u) {
                    presentation.Reset();
                    expected.Reset(query.vehicle);
                }
                const auto output = presentation.Evaluate(query, respawns);
                if (!SameCamera(output, expected.Evaluate(query))) {
                    std::cerr << "camera lifecycle diverged at " << fps << " fps, frame " << frame << '\n';
                    return false;
                }
                if (frame && previousTick == simulation.timeMs &&
                    output.transform.position.x != previous.transform.position.x) ++movingSubticks;
                previous = output;
                previousTick = simulation.timeMs;
            }
            if (fps > 100u && movingSubticks == 0u) {
                std::cerr << "camera froze between physics ticks at " << fps << " fps\n";
                return false;
            }
        }
    }
    return true;
}

bool TestDefaultFinishCamera() {
    camera::RaceCameraOutput start;
    start.transform.position = {10.0f, 20.0f, 30.0f};
    start.lens = {75.0f, 30.0f, 3.0f, 0.2f, 50000.0f};
    for (const std::uint64_t time : {0u, 750u, 1500u, 3000u, 9000u}) {
        const auto actual = foreverviewer::EvaluateDefaultFinishCamera(start, time);
        const float expectedBlend = time == 0u ? 0.0f
                : time == 750u ? 0.1464466094f
                : time == 1500u ? 0.5f : 1.0f;
        if (!Close(actual.transform.position.x, 10.0f) ||
            !Close(actual.transform.position.y, 20.0f + 4.0f * expectedBlend) ||
            !Close(actual.transform.position.z, 30.0f - 7.0f * expectedBlend) ||
            actual.transform.rotation.w != start.transform.rotation.w ||
            actual.transform.rotation.x != start.transform.rotation.x ||
            actual.transform.rotation.y != start.transform.rotation.y ||
            actual.transform.rotation.z != start.transform.rotation.z ||
            actual.lens.fieldOfViewDegrees != start.lens.fieldOfViewDegrees ||
            actual.lens.parameter1 != start.lens.parameter1 ||
            actual.lens.parameter2 != start.lens.parameter2 ||
            actual.lens.nearClipDistance != start.lens.nearClipDistance ||
            actual.lens.farClipDistance != start.lens.farClipDistance) {
            std::cerr << "default finish camera lost its native keys or easing\n";
            return false;
        }
    }
    // A01's captured final camera is pitched and faces negative world X.
    start.transform.position = {29.247297287f, 117.576835632f, 179.000625610f};
    start.transform.rotation = {
            0.704427719f, -0.0690679029f, 0.703036010f, -0.0689314529f};
    const auto end = foreverviewer::EvaluateDefaultFinishCamera(start, 3000u);
    if (!Close(end.transform.position.x, 36.113976897f) ||
        !Close(end.transform.position.y, 122.936440767f) ||
        !Close(end.transform.position.z, 178.987049908f)) {
        std::cerr << "default finish camera retreat used the wrong viewing axis\n";
        return false;
    }
    return true;
}

bool TestSceneAnimationClockIncludesConfiguredPrestart() {
    using foreverviewer::SceneAnimationElapsedSeconds;
    const auto close = [](double actual, double expected) {
        return std::fabs(actual - expected) < 1.0e-12;
    };
    if (!close(SceneAnimationElapsedSeconds(-3.0, 2600u), 0.0) ||
        !close(SceneAnimationElapsedSeconds(-2.6, 2600u), 0.0) ||
        !close(SceneAnimationElapsedSeconds(-1.0, 2600u), 1.6) ||
        !close(SceneAnimationElapsedSeconds(0.0, 2600u), 2.6) ||
        !close(SceneAnimationElapsedSeconds(9.71, 2600u), 12.31) ||
        !close(SceneAnimationElapsedSeconds(9.73, 2600u), 12.33) ||
        !close(SceneAnimationElapsedSeconds(9.73, 1700u), 11.43) ||
        !close(SceneAnimationElapsedSeconds(9.73, 0u), 9.73) ||
        !close(SceneAnimationElapsedSeconds(0.001, 2600u) -
                       SceneAnimationElapsedSeconds(-0.001, 2600u),
               0.002)) {
        std::cerr << "scene animation clock must include the configured "
                     "countdown without resetting at race zero\n";
        return false;
    }
    return true;
}

bool TestVideoFrameClockKeepsRaceStartOnTheFrameGrid() {
    using foreverviewer::VideoFrameTimeUs;
    // A 2.6-second countdown ends on frame 78 at 30 fps and frame 156 at
    // 60 fps. Truncating the frame interval put both frames before race zero.
    if (VideoFrameTimeUs(78u, 30) != 2600000 ||
        VideoFrameTimeUs(156u, 60) != 2600000 ||
        VideoFrameTimeUs(3u, 60) != 50000 ||
        VideoFrameTimeUs(144u * 3600u, 144) != 3600000000LL) {
        std::cerr << "video frame clock drifted across a race boundary\n";
        return false;
    }
    for (std::uint64_t index = 0; index < 600u; ++index) {
        const std::int64_t step = VideoFrameTimeUs(index + 1u, 144) -
                VideoFrameTimeUs(index, 144);
        if (step != 6944 && step != 6945) {
            std::cerr << "video frame clock lost its rational cadence\n";
            return false;
        }
    }
    return true;
}

bool TestReplayWheelVisualRotationAppliesSteerToSurfaceFrame() {
    GmMat3 surfaceRotation;
    surfaceRotation.SetIdentity();
    surfaceRotation.RotateZ(0.31f);

    GmMat3 expected = surfaceRotation;
    expected.RotateY(-0.27f);
    const GmMat3 actual =
            forevervalidator::simulation::
                    BuildReplayWheelVisualRotation(surfaceRotation, -0.27f);

    constexpr GmAxis axes[] = {GmAxis::X, GmAxis::Y, GmAxis::Z};
    for (const GmAxis row : axes) {
        for (const GmAxis column : axes) {
            if (!Close(actual.Element(row, column),
                       expected.Element(row, column))) {
                std::cerr << "replay wheel steering was not applied to the "
                             "current surface frame\n";
                return false;
            }
        }
    }
    return true;
}

sandbox::PhysicsSandboxStateView StateAtOrigin() {
    sandbox::PhysicsSandboxStateView state;
    state.car.position = {0.0f, 0.0f, 0.0f};
    state.car.rotationW = 1.0f;
    return state;
}

bool TestInterpolationEndpoints() {
    sandbox::PhysicsSandboxStateView from = StateAtOrigin();
    sandbox::PhysicsSandboxStateView to = StateAtOrigin();
    to.car.position = {10.0f, 20.0f, 30.0f};
    to.car.signedSpeed = 40.0f;

    const auto atFrom = foreverviewer::InterpolatePresentationState(
            from, to, 0.0f, 123u);
    const auto atTo = foreverviewer::InterpolatePresentationState(
            from, to, 1.0f, 456u);

    if (!Close(atFrom.car.position.x, 0.0f) ||
        !Close(atFrom.car.position.y, 0.0f) ||
        !Close(atFrom.car.position.z, 0.0f) ||
        !Close(atFrom.car.signedSpeed, 0.0f)) {
        std::cerr << "blend 0 did not reproduce the from state\n";
        return false;
    }
    if (!Close(atTo.car.position.x, 10.0f) ||
        !Close(atTo.car.position.y, 20.0f) ||
        !Close(atTo.car.position.z, 30.0f) ||
        !Close(atTo.car.signedSpeed, 40.0f)) {
        std::cerr << "blend 1 did not reproduce the to state\n";
        return false;
    }
    if (atFrom.timeMs != 123u || atTo.timeMs != 456u ||
        atFrom.racePresentationTimeMs != 123 ||
        atTo.racePresentationTimeMs != 456) {
        std::cerr << "presentation time was not applied\n";
        return false;
    }
    return true;
}

bool TestInterpolationMidpoint() {
    sandbox::PhysicsSandboxStateView from = StateAtOrigin();
    sandbox::PhysicsSandboxStateView to = StateAtOrigin();
    from.car.position = {0.0f, 0.0f, 0.0f};
    to.car.position = {10.0f, -20.0f, 30.0f};
    from.car.sideSpeed = -2.0f;
    to.car.sideSpeed = 6.0f;
    from.car.wheelSpeedOverrideActive = false;
    to.car.wheelSpeedOverrideActive = true;

    const auto mid = foreverviewer::InterpolatePresentationState(
            from, to, 0.5f, 50u);
    if (!Close(mid.car.position.x, 5.0f) ||
        !Close(mid.car.position.y, -10.0f) ||
        !Close(mid.car.position.z, 15.0f) ||
        !Close(mid.car.sideSpeed, 2.0f) ||
        !mid.car.wheelSpeedOverrideActive) {
        std::cerr << "midpoint lerp is wrong: " << mid.car.position.x
                  << ',' << mid.car.position.y << ',' << mid.car.position.z
                  << '\n';
        return false;
    }
    return true;
}

bool TestParticleAsyncClockAndCurrentLocalContact() {
    sandbox::PhysicsSandboxStateView from = StateAtOrigin();
    sandbox::PhysicsSandboxStateView to = StateAtOrigin();
    from.timeMs = 90u;
    to.timeMs = 100u;
    from.car.position = {0.0f, 0.0f, 0.0f};
    to.car.position = {10.0f, 0.0f, 0.0f};
    to.car.wheelVisuals[0].localGroundContactPosition = {2.0f, 0.0f, 0.0f};
    to.car.wheelVisuals[0].groundContactPosition = {12.0f, 0.0f, 0.0f};
    to.car.wheelVisuals[0].contactMaterialId = 16u;
    to.car.wheelVisuals[0].sliding = true;
    to.car.wheelContact[0] = true;
    to.car.wheelHasSurface[0] = true;

    const auto state =
            foreverviewer::InterpolateVehicleParticlePresentationState(
                    from, to, 121u, 10u);
    if (!Close(state.car.position.x, 1.0f) ||
        !Close(state.car.wheelVisuals[0].groundContactPosition.x, 3.0f) ||
        state.car.wheelVisuals[0].contactMaterialId != 16u ||
        !state.car.wheelVisuals[0].sliding ||
        !state.car.wheelContact[0] || !state.car.wheelHasSurface[0]) {
        std::cerr << "particle async presentation did not use MwTime residue "
                     "and current wheel-local contact\n";
        return false;
    }
    return true;
}

bool TestParticleAsyncPhase() {
    sandbox::PhysicsSandboxStateView from = StateAtOrigin();
    sandbox::PhysicsSandboxStateView to = StateAtOrigin();
    from.timeMs = 90u;
    to.timeMs = 100u;
    from.car.position = {0.0f, 0.0f, 0.0f};
    to.car.position = {10.0f, 0.0f, 0.0f};
    const auto state =
            foreverviewer::InterpolateVehicleParticlePresentationPhase(
                    from, to, 1u, 10u);
    if (!Close(state.car.position.x, 1.0f) || state.timeMs != 100u) {
        std::cerr << "particle async phase did not preserve race time or "
                     "select native blend residue\n";
        return false;
    }
    return true;
}

bool TestParticleEmitterUsesCachedBoundaryTransform() {
    sandbox::PhysicsSandboxStateView from = StateAtOrigin();
    sandbox::PhysicsSandboxStateView to = StateAtOrigin();
    from.timeMs = 90u;
    to.timeMs = 100u;
    from.racePresentationTimeMs = 90;
    to.racePresentationTimeMs = 100;
    from.car.position = {0.0f, 0.0f, 0.0f};
    to.car.position = {10.0f, 0.0f, 0.0f};
    from.car.wheelVisuals[0].sliding = true;
    to.car.wheelVisuals[0].sliding = false;
    to.car.wheelVisuals[0].localGroundContactPosition = {2.0f, 0.0f, 0.0f};
    to.car.wheelVisuals[0].groundContactPosition = {12.0f, 0.0f, 0.0f};

    const auto state =
            foreverviewer::InterpolateVehicleParticleEmitterPresentationState(
                    from, to);
    const auto firstPairedPaint = foreverviewer::
            SelectVehicleParticleCaptureEmitterPresentationState(
                    from, to, true, true);
    const auto repeatedPairedPaint = foreverviewer::
            SelectVehicleParticleCaptureEmitterPresentationState(
                    from, to, false, true);
    if (!Close(state.car.position.x, 0.0f) ||
        !Close(state.car.wheelVisuals[0].groundContactPosition.x, 2.0f) ||
        state.timeMs != 100u) {
        std::cerr << "particle emitter did not retain the cached simulation "
                     "boundary transform\n";
        return false;
    }
    if (!Close(firstPairedPaint.car.position.x, 0.0f) ||
        !Close(firstPairedPaint.car.wheelVisuals[0].groundContactPosition.x,
               2.0f) || firstPairedPaint.car.wheelVisuals[0].sliding ||
        !Close(repeatedPairedPaint.car.position.x, 10.0f) ||
        !Close(repeatedPairedPaint.car.wheelVisuals[0].groundContactPosition.x,
               12.0f)) {
        std::cerr << "paired particle emitters did not combine the cached "
                     "car boundary with the published wheel-local contact\n";
        return false;
    }

    const auto gateState =
            foreverviewer::RetimestampVehicleParticleGatePresentationState(
                    from, to);
    if (!Close(gateState.car.position.x, from.car.position.x) ||
        !gateState.car.wheelVisuals[0].sliding ||
        gateState.timeMs != to.timeMs ||
        gateState.racePresentationTimeMs != to.racePresentationTimeMs) {
        std::cerr << "particle gate did not retain the preceding sample at "
                     "the current manager clock\n";
        return false;
    }
    return true;
}

bool TestParticleExplicitEngineTimingOwnsFinalGate() {
    sandbox::PhysicsSandboxStateView previous = StateAtOrigin();
    sandbox::PhysicsSandboxStateView current = StateAtOrigin();
    previous.timeMs = 90u;
    current.timeMs = 100u;
    previous.car.position = {0.0f, 0.0f, 0.0f};
    current.car.position = {10.0f, 0.0f, 0.0f};
    previous.car.wheelVisuals[0].sliding = true;
    current.car.wheelVisuals[0].sliding = false;

    const auto timedFirstPaint = foreverviewer::
            SelectVehicleParticleCapturePresentationState(
                    previous, current, true, std::nullopt, 1u, false);
    const auto terminalDefaultPhase = foreverviewer::
            SelectVehicleParticleCapturePresentationState(
                    previous, current, false, std::nullopt, 1u, true);
    const auto terminalExplicitTime = foreverviewer::
            SelectVehicleParticleCapturePresentationState(
                    previous, current, false, 101u, 1u, true);
    const auto untimedFirstPaint = foreverviewer::
            SelectVehicleParticleCapturePresentationState(
                    previous, current, true, std::nullopt, std::nullopt,
                    false);
    const auto repeatedPaint = foreverviewer::
            AdvanceVehicleParticlePresentationClock(timedFirstPaint, 10u);
    if (!Close(timedFirstPaint.car.position.x, 1.0f) ||
        timedFirstPaint.car.wheelVisuals[0].sliding ||
        timedFirstPaint.timeMs != 100u) {
        std::cerr << "paired particle gate did not publish the final engine "
                     "phase\n";
        return false;
    }
    if (!Close(terminalDefaultPhase.car.position.x, 0.0f) ||
        terminalDefaultPhase.timeMs != previous.timeMs ||
        !Close(terminalExplicitTime.car.position.x, 1.0f) ||
        terminalExplicitTime.timeMs != current.timeMs) {
        std::cerr << "terminal particle clock did not distinguish the default "
                     "phase from captured engine time\n";
        return false;
    }
    if (!Close(untimedFirstPaint.car.position.x, 0.0f) ||
        !untimedFirstPaint.car.wheelVisuals[0].sliding ||
        untimedFirstPaint.timeMs != 100u) {
        std::cerr << "untimed particle history lost its preceding fallback\n";
        return false;
    }
    if (!Close(repeatedPaint.car.position.x, 1.0f) ||
        repeatedPaint.timeMs != 110u ||
        repeatedPaint.racePresentationTimeMs != 100) {
        std::cerr << "repeated particle paint did not advance only the "
                     "particle-manager clock\n";
        return false;
    }
    return true;
}

bool TestVehiclePresentationSamplesKeepDistinctClocks() {
    sandbox::PhysicsSandboxStateView from = StateAtOrigin();
    sandbox::PhysicsSandboxStateView to = StateAtOrigin();
    from.timeMs = 100u;
    to.timeMs = 110u;
    from.car.position = {0.0f, 0.0f, 0.0f};
    to.car.position = {10.0f, 0.0f, 0.0f};

    const auto samples = foreverviewer::EvaluateVehiclePresentationSamples(
            from, to, 0.6f, 106u);
    if (!Close(samples.visible.car.position.x, 6.0f) ||
        samples.visible.timeMs != 106u ||
        !Close(samples.particleEmitter.car.position.x, 6.0f) ||
        samples.particleEmitter.timeMs != 110u) {
        std::cerr << "particle emitter lost the live interpolation phase\n";
        return false;
    }
    return true;
}

bool TestOrdinaryParticleEmitterUsesLiveWheelFrame() {
    auto from = StateAtOrigin();
    auto to = StateAtOrigin();
    from.timeMs = 90u;
    to.timeMs = 100u;
    from.car.position = {0.0f, 2.0f, 0.0f};
    to.car.position = {10.0f, 2.0f, 0.0f};
    for (std::size_t wheel = 0u; wheel < 4u; ++wheel) {
        from.car.wheelVisuals[wheel].localGroundContactPosition = {-99.0f, 0.0f, 0.0f};
        to.car.wheelVisuals[wheel].localGroundContactPosition = {
                static_cast<float>(wheel), -2.0f, 3.0f};
        to.car.wheelContact[wheel] = true;
        to.car.wheelVisuals[wheel].sliding = true;
    }
    for (std::uint64_t phase = 0u; phase < 10u; ++phase) {
        const auto samples = foreverviewer::EvaluateVehiclePresentationSamples(
                from, to, static_cast<float>(phase) / 10.0f, 100u + phase);
        for (std::size_t wheel = 0u; wheel < 4u; ++wheel) {
            const auto &contact = samples.particleEmitter.car.wheelVisuals[wheel];
            if (!Close(contact.groundContactPosition.x,
                       static_cast<float>(phase + wheel)) ||
                !Close(contact.groundContactPosition.y, 0.0f) ||
                !Close(contact.groundContactPosition.z, 3.0f) ||
                !contact.sliding || !samples.particleEmitter.car.wheelContact[wheel]) {
                std::cerr << "ordinary particle emitter retained a tick boundary or stale local contact\n";
                return false;
            }
        }
    }
    const auto fractional = foreverviewer::EvaluateVehiclePresentationSamples(
            from, to, 2.0f / 3.0f, 107u);
    if (!Close(fractional.visible.car.position.x,
               fractional.particleEmitter.car.position.x, 0.0f)) {
        std::cerr << "video emitter phase was rounded independently of the car\n";
        return false;
    }
    return true;
}

bool TestNativeOrdinarySkidEmitterFrame() {
    // GetEmitterData at native MwTime 15769, Axell A01 local RACE.
    // Both deposition and the virtual successor use this interpolated frame.
    auto from = StateAtOrigin();
    auto to = StateAtOrigin();
    from.timeMs = 13150u;
    to.timeMs = 13160u;
    from.car.position = {974.5300293f, 24.05088425f, 606.3757935f};
    to.car.position = {975.0670166f, 24.05124855f, 605.354248f};
    from.car.rotationW = 0.2143817693f;
    from.car.rotationX = 0.02484891564f;
    from.car.rotationY = 0.9764086604f;
    from.car.rotationZ = 0.007015156094f;
    to.car.rotationW = 0.2109331191f;
    to.car.rotationX = 0.02507423051f;
    to.car.rotationY = 0.9771540165f;
    to.car.rotationZ = 0.006970176473f;
    const float local[4][3]{
            {0.8630120158f, -0.1024747193f, 1.782088995f},
            {-0.8629900217f, -0.01401042938f, 1.782088995f},
            {-0.8849999905f, -0.01399600506f, -1.205502033f},
            {0.885002017f, -0.09460023046f, -1.205502033f}};
    // Remove the authored 0.04 m emitter-local lift from the traced positions.
    const float expected[4][3]{
            {974.96013469f, 23.9990937f, 603.47510538f},
            {976.53392669f, 23.9978539f, 604.18927838f},
            {975.31938769f, 23.9876325f, 606.91889238f},
            {973.70592369f, 23.9990041f, 606.18683638f}};
    for (std::size_t wheel = 0u; wheel < 4u; ++wheel) {
        to.car.wheelVisuals[wheel].localGroundContactPosition = {
                local[wheel][0], local[wheel][1], local[wheel][2]};
    }
    const auto samples = foreverviewer::EvaluateVehiclePresentationSamples(
            from, to, 0.9f, 13169u);
    for (std::size_t wheel = 0u; wheel < 4u; ++wheel) {
        const auto &p = samples.particleEmitter.car.wheelVisuals[wheel].groundContactPosition;
        if (!Close(p.x, expected[wheel][0], 0.0002f) ||
            !Close(p.y, expected[wheel][1], 0.0002f) ||
            !Close(p.z, expected[wheel][2], 0.0002f)) {
            std::cerr << "ordinary skid source disagrees with native GetEmitterData\n";
            return false;
        }
    }
    return true;
}

bool TestVehiclePresentationHistoryRetainsThreeSamples() {
    sandbox::PhysicsSandboxStateView preceding = StateAtOrigin();
    sandbox::PhysicsSandboxStateView synchronized = StateAtOrigin();
    sandbox::PhysicsSandboxStateView current = StateAtOrigin();
    sandbox::PhysicsSandboxStateView next = StateAtOrigin();
    synchronized.timeMs = 10u;
    current.timeMs = 20u;
    next.timeMs = 30u;

    foreverviewer::AdvanceVehiclePresentationStateHistory(
            preceding, synchronized, current, next);
    if (preceding.timeMs != 10u || synchronized.timeMs != 20u ||
        current.timeMs != 30u) {
        std::cerr << "presentation history lost the preceding scene sample\n";
        return false;
    }
    return true;
}

bool TestVehicleSynchronizationPreservesRaceState() {
    sandbox::PhysicsSandboxStateView presentation = StateAtOrigin();
    presentation.timeMs = 20u;
    presentation.racePresentationTimeMs = 20;
    presentation.checkpointsCollected = 2u;
    presentation.car.position = {20.0f, 0.0f, 0.0f};
    presentation.accelerate = 1.0f;

    sandbox::PhysicsSandboxStateView synchronized = StateAtOrigin();
    synchronized.timeMs = 10u;
    synchronized.car.position = {10.0f, 2.0f, 3.0f};
    synchronized.brake = 1.0f;

    foreverviewer::SynchronizeVehiclePresentation(
            presentation, synchronized);
    if (presentation.timeMs != 20u ||
        presentation.racePresentationTimeMs != 20 ||
        presentation.checkpointsCollected != 2u ||
        !Close(presentation.car.position.x, 10.0f) ||
        !Close(presentation.car.position.y, 2.0f) ||
        !Close(presentation.car.position.z, 3.0f) ||
        presentation.accelerate != 0.0f ||
        presentation.brake != 1.0f) {
        std::cerr << "vehicle synchronization changed Race/HUD state\n";
        return false;
    }
    return true;
}

bool TestPublishedDynaSpeedRemainsUnblended() {
    CTrackManiaRace race;
    ReplaySimulationRuntime runtime(
            race, forevervalidator::SimulationBackend::Reference);
    // Retained pre-integration velocity at 0..50 ms. The earlier rendered-speed
    // oracle used TMInterface's magnitude override, not the vanilla speedometer.
    const GmVec3 nativeSpeeds[] = {
            {0.0f, 0.0f, 0.0f}, {0.0f, -0.300000012f, 0.0f},
            {0.120000005f, -0.541925490f, 0.0f},
            {0.280000031f, -0.823698044f, 0.0f},
            {0.440000057f, -1.08805418f, -4.0e-8f},
            {0.599995732f, -1.329129696f, -5.1e-8f}};
    const unsigned expected[] = {0u, 1u, 1u, 3u, 4u, 5u};
    for (std::size_t i = 0; i < std::size(nativeSpeeds); ++i) {
        ReplaySimulationRuntime::RuntimeClone clone;
        clone.body.writeState.linearSpeed = nativeSpeeds[i];
        clone.body.currentState.linearSpeed = {20.0f, -30.0f, 40.0f};
        runtime.RestoreRuntimeClone(std::move(clone));
        const auto published = runtime.CurrentRaceCameraState().raceHudLinearSpeed;
        const auto speed = foreverviewer::RaceHudIntegerSpeed(
                foreverviewer::RaceHudAbsoluteSpeedKmh(
                        published.x, published.y, published.z));
        if (speed != expected[i] || runtime.CurrentFrame().linearSpeed.x != 20.0f) {
            std::cerr << "HUD publication consumed or changed the integrated body\n";
            return false;
        }
        auto previous = StateAtOrigin();
        auto current = StateAtOrigin();
        current.raceHudLinearSpeed = {published.x, published.y, published.z};
        for (float blend : {0.0f, 0.5f, 1.0f}) {
            const auto samples = foreverviewer::EvaluateVehiclePresentationSamples(
                    previous, previous, current, blend, i * 10u);
            for (const auto *sample : {&samples.visible, &samples.effects}) {
                if (sample->raceHudLinearSpeed.x != published.x ||
                    sample->raceHudLinearSpeed.y != published.y ||
                    sample->raceHudLinearSpeed.z != published.z) {
                    std::cerr << "car interpolation changed the published HUD speed\n";
                    return false;
                }
            }
        }
    }
    return true;
}

bool TestRaceHudDistanceIgnoresVisualSpeedBlend() {
    // Native UpdateAsync/InputRace at race 5440..5480 ms: the cached speed
    // advances 220, 221, 221, 221, 221 while the accumulator advances from
    // 687330 to 696160. Discarded paints must not restore the previous speed.
    foreverviewer::RaceHudInputSpeedCache cache;
    cache.Update(220.0f);
    float distance = 687330.0f;
    const float expected[] = {689530.0f, 691740.0f, 693950.0f, 696160.0f};
    for (float blend : {0.0f, 0.5f, 1.0f}) {
        distance = 687330.0f;
        cache.Update(220.0f);
        for (std::size_t tick = 0; tick < std::size(expected); ++tick) {
            distance = foreverviewer::AccumulateRaceHudDistance(
                    distance, 10u, static_cast<float>(cache.Value()));
            auto previous = StateAtOrigin();
            auto current = StateAtOrigin();
            previous.car.signedSpeed = 220.0f / 3.6f;
            current.car.signedSpeed = 221.5f / 3.6f;
            current.raceHudSignedSpeed = current.car.signedSpeed;
            const auto samples = foreverviewer::EvaluateVehiclePresentationSamples(
                    previous, previous, current, blend, 5450u + tick * 10u);
            for (const auto *sample : {&samples.visible, &samples.effects}) {
                cache.Update(std::fabs(sample->raceHudSignedSpeed) * 3.6f);
                if (cache.Value() != 221u || distance != expected[tick]) {
                    std::cerr << "visual interpolation changed InputRace distance\n";
                    return false;
                }
            }
        }
    }
    return true;
}

bool TestPilotHeadUsesNativeFeedbackAxesAndAsyncClock() {
    CTrackManiaRace race;
    ReplaySimulationRuntime runtime(
            race, forevervalidator::SimulationBackend::Reference);
    ReplaySimulationRuntime::RuntimeClone clone;
    auto &physics = clone.vehicle.car.frameHistory.physicsCurrent;
    // Recovered from the native pilot/body world matrices at 14.820 s.
    physics.feedbackSideSpringValue = 0.401425630f;
    physics.feedbackForwardSpringValue = -0.053817403f;
    runtime.RestoreRuntimeClone(std::move(clone));
    const auto cameraState = runtime.CurrentRaceCameraState();
    if (!Close(cameraState.pilotHeadRotateX, -0.053817403f, 1.0e-7f) ||
        !Close(cameraState.pilotHeadRotateZ, 0.401425630f, 1.0e-7f)) {
        std::cerr << "pilot head feedback axes differ from native draw matrix\n";
        return false;
    }
    sandbox::PhysicsSandboxStateView preceding = StateAtOrigin();
    preceding.timeMs = 14780u;
    preceding.car.position = {979.666626f, 24.0377998f, 449.592499f};
    preceding.car.pilotHeadRotateX = -0.0534011424f;
    preceding.car.pilotHeadRotateZ = 0.466158807f;
    preceding.car.wheelVisuals[0].suspensionOffsetY = 0.1f;
    preceding.car.wheelVisuals[0].spinAngle = 0.2f;
    sandbox::PhysicsSandboxStateView synchronized = StateAtOrigin();
    synchronized.timeMs = 14790u;
    synchronized.car.position = {979.617065f, 24.0364819f, 448.421661f};
    synchronized.car.pilotHeadRotateX = -0.0535465218f;
    synchronized.car.pilotHeadRotateZ = 0.447398931f;
    synchronized.car.wheelVisuals[0].suspensionOffsetY = 0.3f;
    synchronized.car.wheelVisuals[0].spinAngle = 0.4f;
    sandbox::PhysicsSandboxStateView current = StateAtOrigin();
    current.timeMs = 14800u;
    current.car.position = {979.566223f, 24.0349102f, 447.250427f};
    current.car.pilotHeadRotateX = -0.0536857918f;
    current.car.pilotHeadRotateZ = 0.425683916f;
    current.car.wheelVisuals[0].suspensionOffsetY = 0.5f;
    current.car.wheelVisuals[0].spinAngle = 0.6f;
    // Native first-paint body constants at 14.800 s use the retained parent,
    // while the head matrix uses the 14.790 s feedback values above.
    const auto samples = foreverviewer::EvaluateVehiclePresentationSamples(
            preceding, synchronized, current, 0.0f, 14800u);
    auto presentation = current;
    foreverviewer::SynchronizeVehiclePresentation(presentation, samples.visible);
    if (!Close(presentation.car.position.z, preceding.car.position.z) ||
        !Close(presentation.car.pilotHeadRotateX,
               synchronized.car.pilotHeadRotateX,
               1.0e-7f) ||
        !Close(presentation.car.pilotHeadRotateZ,
               synchronized.car.pilotHeadRotateZ,
               1.0e-7f) || presentation.timeMs != current.timeMs ||
        !Close(presentation.car.wheelVisuals[0].suspensionOffsetY, 0.3f) ||
        !Close(presentation.car.wheelVisuals[0].spinAngle, 0.4f)) {
        std::cerr << "pilot head lost its asynchronous presentation clock\n";
        return false;
    }
    const auto end = foreverviewer::EvaluateVehiclePresentationSamples(
            preceding, synchronized, current, 1.0f, 14810u);
    const auto shifted = foreverviewer::EvaluateVehiclePresentationSamples(
            synchronized, current, current, 0.0f, 14810u);
    const auto middle = foreverviewer::EvaluateVehiclePresentationSamples(
            preceding, synchronized, current, 0.5f, 14805u);
    if (!Close(end.visible.car.position.z, shifted.visible.car.position.z, 0.0f) ||
        !Close(end.visible.car.pilotHeadRotateZ,
               shifted.visible.car.pilotHeadRotateZ, 0.0f) ||
        !Close(middle.visible.car.position.z,
               (preceding.car.position.z + synchronized.car.position.z) * 0.5f) ||
        !Close(middle.visible.car.pilotHeadRotateZ,
               (synchronized.car.pilotHeadRotateZ + current.car.pilotHeadRotateZ) * 0.5f) ||
        !Close(samples.effects.car.position.z, synchronized.car.position.z) ||
        !Close(samples.particleEmitter.car.position.z,
               synchronized.car.position.z)) {
        std::cerr << "retained hierarchy/head interpolation changed its clocks\n";
        return false;
    }
    return true;
}

bool TestLocalRaceRetainsFullPrecisionWheelPhase() {
    auto preceding = StateAtOrigin();
    auto synchronized = StateAtOrigin();
    auto current = StateAtOrigin();
    preceding.timeMs = 22480u;
    synchronized.timeMs = 22490u;
    current.timeMs = 22500u;
    preceding.car.position.x = 1.0f;
    synchronized.car.position.x = 2.0f;
    current.car.position.x = 3.0f;
    // Native draw 953 retains the unquantized physics wheel state; the
    // replay's packed fourth-wheel phase is instead 222.8356018 radians.
    const float from[] = {211.5703583f, 211.7817841f,
                          231.1967010f, 222.8571014f};
    const float to[] = {213.5266266f, 213.7380524f,
                        233.1529694f, 224.8133698f};
    const auto setSurfaceYaw = [](auto &wheel, float angle) {
        const float cosine = std::cos(angle);
        const float sine = std::sin(angle);
        wheel.surfaceRotation.basisX = {cosine, 0.0f, -sine};
        wheel.surfaceRotation.basisY = {0.0f, 1.0f, 0.0f};
        wheel.surfaceRotation.basisZ = {sine, 0.0f, cosine};
    };
    for (std::size_t wheel = 0u; wheel < 4u; ++wheel) {
        preceding.car.wheelVisuals[wheel].spinAngle = from[wheel] - 2.0f;
        synchronized.car.wheelVisuals[wheel].spinAngle = from[wheel];
        current.car.wheelVisuals[wheel].spinAngle = to[wheel];
        synchronized.car.wheelVisuals[wheel].suspensionOffsetY = -0.2f;
        current.car.wheelVisuals[wheel].suspensionOffsetY = -0.3f;
        setSurfaceYaw(preceding.car.wheelVisuals[wheel], 0.3f);
        setSurfaceYaw(synchronized.car.wheelVisuals[wheel], 0.2f);
        setSurfaceYaw(current.car.wheelVisuals[wheel], 0.1f);
    }
    for (const float blend : {0.0f, 0.25f, 0.5f, 0.75f, 1.0f}) {
        const auto samples = foreverviewer::EvaluateVehiclePresentationSamples(
                preceding, synchronized, current, blend, 22500u);
        auto presentation = StateAtOrigin();
        foreverviewer::SynchronizeVehiclePresentation(
                presentation, samples.visible);
        auto effects = samples.effects;
        foreverviewer::SynchronizeVehicleWheelAnimation(effects, presentation);
        for (std::size_t wheel = 0u; wheel < 4u; ++wheel) {
            const float expected = from[wheel] +
                    (to[wheel] - from[wheel]) * blend;
            const float expectedSurfaceZ = -std::sin(0.2f - 0.1f * blend);
            if (presentation.car.wheelVisuals[wheel].spinAngle != expected ||
                effects.car.wheelVisuals[wheel].spinAngle != expected ||
                !Close(presentation.car.wheelVisuals[wheel]
                               .surfaceRotation.basisX.z,
                       expectedSurfaceZ) ||
                !Close(effects.car.wheelVisuals[wheel]
                               .surfaceRotation.basisX.z,
                       expectedSurfaceZ) ||
                presentation.car.wheelVisuals[wheel].suspensionOffsetY != -0.2f ||
                effects.car.wheelVisuals[wheel].suspensionOffsetY != -0.3f ||
                !Close(presentation.car.position.x, 1.0f + blend)) {
                std::cerr << "local RACE wheel precision or sample ownership changed\n";
                return false;
            }
        }
    }
    return true;
}

bool TestWheelAnimationUsesAsynchronousRotation() {
    sandbox::PhysicsSandboxStateView presentation = StateAtOrigin();
    sandbox::PhysicsSandboxStateView asynchronous = StateAtOrigin();
    for (std::size_t index = 0u;
         index < presentation.car.wheelVisuals.size(); ++index) {
        presentation.car.wheelVisuals[index].spinAngle =
                static_cast<float>(index + 1u);
        presentation.car.wheelVisuals[index].suspensionOffsetY =
                static_cast<float>(10u + index);
        asynchronous.car.wheelVisuals[index].spinAngle =
                static_cast<float>(20u + index);
        asynchronous.car.wheelVisuals[index].suspensionOffsetY =
                static_cast<float>(30u + index);
        presentation.car.wheelVisuals[index].surfaceRotation.basisX =
                {1.0f, 0.0f, static_cast<float>(40u + index)};
        asynchronous.car.wheelVisuals[index].surfaceRotation.basisX =
                {1.0f, 0.0f, static_cast<float>(50u + index)};
    }

    foreverviewer::SynchronizeVehicleWheelAnimation(
            presentation, asynchronous);
    for (std::size_t index = 0u;
         index < presentation.car.wheelVisuals.size(); ++index) {
        if (!Close(presentation.car.wheelVisuals[index].spinAngle,
                   static_cast<float>(20u + index)) ||
            !Close(presentation.car.wheelVisuals[index].suspensionOffsetY,
                   static_cast<float>(10u + index)) ||
            !Close(presentation.car.wheelVisuals[index]
                           .surfaceRotation.basisX.z,
                   static_cast<float>(50u + index))) {
            std::cerr << "asynchronous wheel rotation changed synchronized pose\n";
            return false;
        }
    }
    return true;
}

bool TestWheelSpinWrap() {
    sandbox::PhysicsSandboxStateView from = StateAtOrigin();
    sandbox::PhysicsSandboxStateView to = StateAtOrigin();
    // Spin just past the wrap boundary: the direct midpoint (~795) would spin
    // the wheel backwards; the wrapped midpoint stays near 1609.
    from.car.wheelVisuals[0].spinAngle = 1600.0f;
    to.car.wheelVisuals[0].spinAngle = 10.0f;

    const auto mid = foreverviewer::InterpolatePresentationState(
            from, to, 0.5f, 0u);
    constexpr float wrappedMidpoint =
            (1600.0f + 10.0f + 1608.495483398438f) / 2.0f;
    if (!Close(mid.car.wheelVisuals[0].spinAngle, wrappedMidpoint)) {
        std::cerr << "wheel spin did not wrap across the half period: "
                  << mid.car.wheelVisuals[0].spinAngle << '\n';
        return false;
    }
    return true;
}

bool TestWheelContactConjunction() {
    sandbox::PhysicsSandboxStateView from = StateAtOrigin();
    sandbox::PhysicsSandboxStateView to = StateAtOrigin();
    from.car.wheelContact.fill(true);
    to.car.wheelContact.fill(true);
    from.car.wheelHasSurface.fill(true);
    to.car.wheelHasSurface.fill(true);
    to.car.wheelHasSurface[1] = false;

    const auto mid = foreverviewer::InterpolatePresentationState(
            from, to, 0.5f, 0u);
    if (!mid.car.wheelContact[0]) {
        std::cerr << "wheel contact should persist while both states "
                     "contact\n";
        return false;
    }
    if (mid.car.wheelHasSurface[1]) {
        std::cerr << "wheel surface should require both states\n";
        return false;
    }
    return true;
}

bool TestDiscreteRaceStateDoesNotLeakFromFutureTick() {
    sandbox::PhysicsSandboxStateView from = StateAtOrigin();
    sandbox::PhysicsSandboxStateView to = StateAtOrigin();
    from.tick = 10u;
    to.tick = 11u;
    from.timeMs = 10u;
    to.timeMs = 20u;
    from.accelerate = 0.0f;
    from.brake = 0.0f;
    from.steering = 0.0f;
    to.accelerate = 1.0f;
    to.brake = 1.0f;
    to.steering = -1.0f;
    from.car.turbo = 0.0f;
    to.car.turbo = 1.0f;
    from.car.burning = false;
    to.car.burning = true;
    from.car.gearChanged = false;
    to.car.gearChanged = true;
    from.car.waterSplashVisualIntensity = 0.25f;
    to.car.waterSplashVisualIntensity = 0.75f;
    from.car.continuousWaterSplashActive = true;
    to.car.continuousWaterSplashActive = true;
    from.car.continuousWaterSplashPosition = {1.0f, 2.0f, 3.0f};
    to.car.continuousWaterSplashPosition = {4.0f, 5.0f, 6.0f};
    from.checkpointsCollected = 0u;
    to.checkpointsCollected = 1u;
    to.lastCheckpointTimeMs = 20u;
    from.raceCompleted = false;
    to.raceCompleted = true;
    to.finishTimeMs = 20u;
    to.raceFinishTimeMs = 20u;
    from.respawnCount = 0u;
    to.respawnCount = 1u;
    to.stuntsScore = 100u;

    const auto beforeTick = foreverviewer::InterpolatePresentationState(
            from, to, 0.75f, 17u);
    if (beforeTick.tick != from.tick ||
        beforeTick.accelerate != from.accelerate ||
        beforeTick.brake != from.brake ||
        beforeTick.steering != from.steering ||
        beforeTick.car.turbo != from.car.turbo ||
        beforeTick.car.burning != from.car.burning ||
        beforeTick.car.gearChanged != from.car.gearChanged ||
        !Close(beforeTick.car.waterSplashVisualIntensity,
               from.car.waterSplashVisualIntensity) ||
        beforeTick.car.continuousWaterSplashActive !=
                from.car.continuousWaterSplashActive ||
        !Close(beforeTick.car.continuousWaterSplashPosition.x,
               from.car.continuousWaterSplashPosition.x) ||
        !Close(beforeTick.car.continuousWaterSplashPosition.y,
               from.car.continuousWaterSplashPosition.y) ||
        !Close(beforeTick.car.continuousWaterSplashPosition.z,
               from.car.continuousWaterSplashPosition.z) ||
        beforeTick.checkpointsCollected != from.checkpointsCollected ||
        beforeTick.lastCheckpointTimeMs != from.lastCheckpointTimeMs ||
        beforeTick.raceCompleted != from.raceCompleted ||
        beforeTick.finishTimeMs != from.finishTimeMs ||
        beforeTick.raceFinishTimeMs != from.raceFinishTimeMs ||
        beforeTick.respawnCount != from.respawnCount ||
        beforeTick.stuntsScore != from.stuntsScore) {
        std::cerr << "future tick race state leaked into interpolation\n";
        return false;
    }

    const auto atTick = foreverviewer::InterpolatePresentationState(
            from, to, 1.0f, to.timeMs);
    const auto atTickWithPreadvancedLoopBlend =
            foreverviewer::InterpolatePresentationState(
                    from, to, 0.0f, to.timeMs);
    if (atTick.tick != to.tick ||
        atTick.accelerate != to.accelerate ||
        atTick.brake != to.brake ||
        atTick.steering != to.steering ||
        atTick.car.turbo != to.car.turbo ||
        atTick.car.burning != to.car.burning ||
        atTick.car.gearChanged != to.car.gearChanged ||
        !Close(atTick.car.waterSplashVisualIntensity,
               to.car.waterSplashVisualIntensity) ||
        atTick.car.continuousWaterSplashActive !=
                to.car.continuousWaterSplashActive ||
        !Close(atTick.car.continuousWaterSplashPosition.x,
               to.car.continuousWaterSplashPosition.x) ||
        !Close(atTick.car.continuousWaterSplashPosition.y,
               to.car.continuousWaterSplashPosition.y) ||
        !Close(atTick.car.continuousWaterSplashPosition.z,
               to.car.continuousWaterSplashPosition.z) ||
        atTick.checkpointsCollected != to.checkpointsCollected ||
        atTick.lastCheckpointTimeMs != to.lastCheckpointTimeMs ||
        atTick.raceCompleted != to.raceCompleted ||
        atTick.finishTimeMs != to.finishTimeMs ||
        atTick.raceFinishTimeMs != to.raceFinishTimeMs ||
        atTick.respawnCount != to.respawnCount ||
        atTick.stuntsScore != to.stuntsScore) {
        std::cerr << "tick boundary did not adopt current race state\n";
        return false;
    }
    if (atTickWithPreadvancedLoopBlend.tick != to.tick ||
        atTickWithPreadvancedLoopBlend.checkpointsCollected !=
                to.checkpointsCollected ||
        atTickWithPreadvancedLoopBlend.finishTimeMs != to.finishTimeMs ||
        atTickWithPreadvancedLoopBlend.accelerate != to.accelerate) {
        std::cerr << "pre-advanced loop blend delayed current race state\n";
        return false;
    }
    return true;
}

bool TestCameraVehicleInvertsRotation() {
    sandbox::PhysicsSandboxStateView state = StateAtOrigin();
    state.car.rotationW = 0.8f;
    state.car.rotationX = 0.2f;
    state.car.rotationY = -0.4f;
    state.car.rotationZ = 0.4f;
    state.timeMs = 5000u;

    const auto vehicle = foreverviewer::CameraVehicle(state);
    if (!Close(vehicle.transform.rotation.w, 0.8f) ||
        !Close(vehicle.transform.rotation.x, -0.2f) ||
        !Close(vehicle.transform.rotation.y, 0.4f) ||
        !Close(vehicle.transform.rotation.z, -0.4f)) {
        std::cerr << "camera rotation is not the inverse frame\n";
        return false;
    }
    if (vehicle.timeMs != 5000u) {
        std::cerr << "camera time should default to the state time\n";
        return false;
    }
    const auto overridden = foreverviewer::CameraVehicle(state, 77u);
    if (overridden.timeMs != 77u) {
        std::cerr << "camera time override was not applied\n";
        return false;
    }
    return true;
}

bool TestCountdownCameraUsesTargetPose() {
    sandbox::PhysicsSandboxStateView state = StateAtOrigin();
    state.car.position = {5.0f, 5.0f, 5.0f};
    state.steering = 0.7f;
    state.accelerate = 1.0f;
    state.car.turbo = 1.0f;
    state.car.cameraFlightTransition = 1.0f;
    state.car.burning = true;
    state.car.gearChanged = true;
    sandbox::PhysicsSandboxStateView target = StateAtOrigin();
    target.car.position = {1.0f, 2.0f, 3.0f};

    const auto vehicle = foreverviewer::CountdownCameraVehicle(
            state, target, 250u);
    if (!Close(vehicle.transform.position.x, 1.0f) ||
        !Close(vehicle.transform.position.y, 2.0f) ||
        !Close(vehicle.transform.position.z, 3.0f)) {
        std::cerr << "countdown camera must follow the spawn target pose\n";
        return false;
    }
    if (vehicle.steering != 0.0f || vehicle.accelerate != 0.0f ||
        vehicle.brake != 0.0f || vehicle.turbo != 0.0f ||
        vehicle.cameraFlightTransition != 0.0f ||
        vehicle.burning || vehicle.gearChanged) {
        std::cerr << "countdown camera must zero race-only signals\n";
        return false;
    }
    if (vehicle.timeMs != 250u) {
        std::cerr << "countdown camera time was not applied\n";
        return false;
    }
    return true;
}

bool TestCapturePauseHistoryIsExplicitAndIndexed() {
    using foreverviewer::CapturePresentationPause;
    using foreverviewer::CapturePresentationPausesMatchHistory;
    using foreverviewer::CapturePresentationIsPaused;
    using foreverviewer::ParseCapturePresentationPause;
    const auto parsed = ParseCapturePresentationPause("14800:0");
    if (!parsed || *parsed != CapturePresentationPause{14800u, 0u}) return false;
    for (const auto value : {"", ":0", "14800:", "-1:0", "1:-1",
                             "1:0:2", "1.5:0", "1:18446744073709551616"}) {
        if (ParseCapturePresentationPause(value)) {
            std::cerr << "invalid capture pause was accepted\n";
            return false;
        }
    }
    const std::vector<std::uint64_t> history{
            14790u, 14790u, 14800u, 14800u, 14800u, 14810u};
    const std::vector<CapturePresentationPause> pauses{{14800u, 0u}};
    if (!CapturePresentationPausesMatchHistory(pauses, history) ||
        !CapturePresentationIsPaused(pauses, 14800u, 0u) ||
        CapturePresentationIsPaused(pauses, 14800u, 1u) ||
        CapturePresentationIsPaused(pauses, 14800u, 2u) ||
        CapturePresentationPausesMatchHistory({{14800u, 3u}}, history) ||
        CapturePresentationPausesMatchHistory({{14820u, 0u}}, history) ||
        CapturePresentationPausesMatchHistory({{14800u, 0u}, {14800u, 0u}}, history) ||
        CapturePresentationPausesMatchHistory({{14800u, 0u}, {14790u, 0u}}, history)) {
        std::cerr << "capture pause changed an undeclared presentation\n";
        return false;
    }
    return true;
}

bool TestCapturePresentationWarmupRetainsTargetPaint() {
    using foreverviewer::CapturePresentationVehicleStateClocksMatchHistory;
    using foreverviewer::ParseCapturePresentationVehicleStateClock;
    const auto stateClock = ParseCapturePresentationVehicleStateClock("20:30");
    if (!stateClock || stateClock->first != 20u || stateClock->second != 30u ||
        ParseCapturePresentationVehicleStateClock("-1:20") ||
        ParseCapturePresentationVehicleStateClock("20:-1") ||
        ParseCapturePresentationVehicleStateClock("20:30:40") ||
        ParseCapturePresentationVehicleStateClock("20:") ||
        ParseCapturePresentationVehicleStateClock("20:18446744073709551616") ||
        !CapturePresentationVehicleStateClocksMatchHistory(
                {{10u, 10u}, {10u, 20u}, {20u, 20u}}, {10u, 10u, 20u}, 20u) ||
        CapturePresentationVehicleStateClocksMatchHistory({{10u, 10u}}, {}, 10u) ||
        CapturePresentationVehicleStateClocksMatchHistory({{10u, 10u}}, {20u}, 20u) ||
        CapturePresentationVehicleStateClocksMatchHistory({{10u, 10u}}, {10u}, 20u) ||
        CapturePresentationVehicleStateClocksMatchHistory(
                {{10u, 20u}, {20u, 10u}}, {10u, 20u}, 20u)) {
        std::cerr << "async vehicle state clocks did not match declared paints\n";
        return false;
    }
    using foreverviewer::CapturePresentationFrameDeltasMatchHistory;
    if (!CapturePresentationFrameDeltasMatchHistory(
                {{10u, 0.09f}, {10u, 0.09f}, {20u, 0.0f}},
                {10u, 10u, 20u}, 20u) ||
        CapturePresentationFrameDeltasMatchHistory(
                {{10u, 0.09f}}, {}, 10u) ||
        CapturePresentationFrameDeltasMatchHistory(
                {{10u, 0.09f}}, {10u, 10u}, 10u) ||
        CapturePresentationFrameDeltasMatchHistory(
                {{10u, 0.09f}}, {20u}, 20u) ||
        CapturePresentationFrameDeltasMatchHistory(
                {{10u, 0.09f}}, {10u}, 20u) ||
        CapturePresentationFrameDeltasMatchHistory(
                {{10u, -0.01f}}, {10u}, 10u) ||
        CapturePresentationFrameDeltasMatchHistory(
                {{10u, std::numeric_limits<float>::quiet_NaN()}},
                {10u}, 10u)) {
        std::cerr << "capture frame deltas did not match the declared paints\n";
        return false;
    }
    const auto historical =
            foreverviewer::CapturePresentationWarmup(2u, false);
    const auto target = foreverviewer::CapturePresentationWarmup(2u, true);
    const auto empty = foreverviewer::CapturePresentationWarmup(0u, true);
    if (historical.drawCount != 2u || target.drawCount != 1u ||
        empty.drawCount != 0u || !historical.advanceFlareQueries ||
        !target.advanceFlareQueries || empty.advanceFlareQueries ||
        historical.synchronizeInitialFlareQuery ||
        target.synchronizeInitialFlareQuery ||
        empty.synchronizeInitialFlareQuery) {
        std::cerr << "capture warmup did not retain the final target paint\n";
        return false;
    }
    return true;
}

} // namespace

int main() {
    return TestWaterPresentationSnapshots() &&
                   TestRecordedParticleSourceWindow() &&
                   TestPresentedCameraInputs() && TestCameraPresentationLifecycle() &&
                   TestDefaultFinishCamera() &&
                   TestSceneAnimationClockIncludesConfiguredPrestart() &&
                   TestVideoFrameClockKeepsRaceStartOnTheFrameGrid() &&
                   TestReplayWheelVisualRotationAppliesSteerToSurfaceFrame() &&
                   TestInterpolationEndpoints() &&
                   TestInterpolationMidpoint() &&
                   TestParticleAsyncClockAndCurrentLocalContact() &&
                   TestParticleAsyncPhase() &&
                   TestParticleEmitterUsesCachedBoundaryTransform() &&
                   TestParticleExplicitEngineTimingOwnsFinalGate() &&
                   TestOrdinaryParticleEmitterUsesLiveWheelFrame() &&
                   TestNativeOrdinarySkidEmitterFrame() &&
                   TestVehiclePresentationSamplesKeepDistinctClocks() &&
                   TestVehiclePresentationHistoryRetainsThreeSamples() &&
                   TestVehicleSynchronizationPreservesRaceState() &&
                   TestPublishedDynaSpeedRemainsUnblended() &&
                   TestRaceHudDistanceIgnoresVisualSpeedBlend() &&
                   TestPilotHeadUsesNativeFeedbackAxesAndAsyncClock() &&
                   TestLocalRaceRetainsFullPrecisionWheelPhase() &&
                   TestWheelAnimationUsesAsynchronousRotation() &&
                   TestWheelSpinWrap() && TestWheelContactConjunction() &&
                   TestDiscreteRaceStateDoesNotLeakFromFutureTick() &&
                   TestCameraVehicleInvertsRotation() &&
                   TestCountdownCameraUsesTargetPose() &&
                   TestCapturePauseHistoryIsExplicitAndIndexed() &&
                   TestCapturePresentationWarmupRetainsTargetPaint()
           ? 0
           : 1;
}
