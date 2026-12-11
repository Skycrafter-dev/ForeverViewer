#include <cstdio>
#include <cstdlib>
#include "app/viewer/presentation_state.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>

#include "engine/core/binary32_math.h"
#include "engine/core/gm_types.h"
#include "app/viewer/vehicle_particle_source.h"

namespace fv = forevervalidator;
namespace camera = forevervalidator::camera;
namespace sandbox = forevervalidator::experimental;

namespace foreverviewer {

camera::RaceCameraOutput EvaluateDefaultFinishCamera(
        const camera::RaceCameraOutput &finishCamera,
        std::uint64_t elapsedMs) {
    // MediaClipCreateDefaultFinish copies the final camera into two keys,
    // then moves the second key 4 m up and 7 m opposite its viewing axis.
    // CameraSimple::GetValue applies cosine easing over the three-second clip.
    camera::RaceCameraOutput result = finishCamera;
    const float phase = static_cast<float>(std::min<std::uint64_t>(
            elapsedMs, DefaultFinishCameraDurationMs)) /
            static_cast<float>(DefaultFinishCameraDurationMs);
    const float angle = phase * 3.141592741012573f;
    const float blend = std::clamp((1.0f - CIcos(angle)) * 0.5f, 0.0f, 1.0f);
    const auto &q = finishCamera.transform.rotation;
    GmMat3 rotation;
    rotation.Set(GmQuat{q.w, q.x, q.y, q.z});
    const auto &start = finishCamera.transform.position;
    const camera::Vector3 end{
            start.x + -7.0f * rotation.basisX.z,
            (start.y + 4.0f) + -7.0f * rotation.basisY.z,
            start.z + -7.0f * rotation.basisZ.z};
    result.transform.position = {
            start.x * (1.0f - blend) + end.x * blend,
            start.y * (1.0f - blend) + end.y * blend,
            start.z * (1.0f - blend) + end.z * blend};
    return result;
}

RenderCameraOutput EvaluateDefaultFinishCamera(
        const RenderCameraOutput &finishCamera, std::uint64_t elapsedMs) {
    RenderCameraOutput result(EvaluateDefaultFinishCamera(
            static_cast<const camera::RaceCameraOutput &>(finishCamera), elapsedMs));
    result.nativeBasis = finishCamera.nativeBasis;
    return result;
}

camera::RaceCameraVehicleState CameraVehicle(
        const sandbox::PhysicsSandboxStateView &state,
        std::optional<std::uint32_t> presentationTimeMs) {
    camera::RaceCameraVehicleState vehicle;
    vehicle.targetId = 1u;
    vehicle.timeMs = presentationTimeMs.value_or(
            static_cast<std::uint32_t>(std::min<std::uint64_t>(
                    state.timeMs,
                    std::numeric_limits<std::uint32_t>::max())));
    // The public camera API uses a view quaternion; physics uses car-to-world.
    vehicle.transform.rotation = {
            state.car.rotationW, -state.car.rotationX,
            -state.car.rotationY, -state.car.rotationZ};
    vehicle.transform.position = {
            state.car.position.x, state.car.position.y, state.car.position.z};
    vehicle.linearSpeed = {
            state.car.linearSpeed.x,
            state.car.linearSpeed.y,
            state.car.linearSpeed.z};
    // The controllers read the car's speed accessor (007bcd40): the body's
    // local forward velocity times the double 3.5999999046325684, in km/h.
    vehicle.signedSpeed = static_cast<float>(
            static_cast<double>(state.car.signedSpeed) * 3.5999999046325684);
    vehicle.steering = state.steering;
    vehicle.accelerate = state.accelerate;
    vehicle.brake = state.brake;
    vehicle.turbo = state.car.turbo;
    vehicle.cameraFlightTransition = state.car.cameraFlightTransition;
    vehicle.burning = state.car.burning;
    vehicle.gearChanged = state.car.gearChanged;
    vehicle.wheelContact = state.car.wheelContact;
    vehicle.wheelHasSurface = state.car.wheelHasSurface;
    vehicle.cameraSupportUp = {
            state.car.cameraSupportUp.x,
            state.car.cameraSupportUp.y,
            state.car.cameraSupportUp.z};
    return vehicle;
}

camera::RaceCameraVehicleState PresentedCameraVehicle(
        const sandbox::PhysicsSandboxStateView &simulation,
        const sandbox::PhysicsSandboxStateView &visible,
        std::uint32_t cameraTimeMs) {
    auto vehicle = CameraVehicle(simulation, cameraTimeMs);
    vehicle.resetTransform = vehicle.transform;
    vehicle.transform = CameraVehicle(visible, cameraTimeMs).transform;
    return vehicle;
}

RaceCameraPresentation::RaceCameraPresentation(camera::RaceCameraSession &session)
    : session_(session) {}

RenderCameraOutput RaceCameraPresentation::Evaluate(
        const camera::RaceCameraQuery &query, std::uint32_t respawnCount) {
    if (!respawnCount_ || *respawnCount_ != respawnCount) {
        session_.Reset(query.vehicle);
        respawnCount_ = respawnCount;
    }
    return NativeRenderCameraOutput(
            camera::detail::RaceCameraSessionAccess::Evaluate(session_, query));
}

void RaceCameraPresentation::Reset() { respawnCount_.reset(); }

RaceCameraPresentation::State RaceCameraPresentation::Save() const {
    return {session_.CaptureState(), respawnCount_};
}

void RaceCameraPresentation::Restore(const State &state) {
    session_.RestoreState(state.session);
    respawnCount_ = state.respawnCount;
}

std::array<bool, 4> CountdownWheelHasSurface(
        const sandbox::PhysicsSandboxStateView &spawn,
        const sandbox::PhysicsSandboxStateView &settled) {
    std::array<bool, 4> result{{true, true, true, true}};
    const float drop = spawn.car.position.y - settled.car.position.y;
    const std::size_t count = std::min({result.size(), spawn.car.wheelVisuals.size(),
                                        settled.car.wheelVisuals.size()});
    for (std::size_t index = 0u; index < count; ++index) {
        const float gap = drop + spawn.car.wheelVisuals[index].suspensionOffsetY -
                settled.car.wheelVisuals[index].suspensionOffsetY;
        result[index] = gap <= 0.02f;
    }
    return result;
}

camera::RaceCameraVehicleState CountdownCameraVehicle(
        const sandbox::PhysicsSandboxStateView &state,
        const sandbox::PhysicsSandboxStateView &cameraTargetState,
        std::uint32_t presentationTimeMs) {
    camera::RaceCameraVehicleState vehicle =
            CameraVehicle(state, presentationTimeMs);
    // The presentation state carries settled contact and wheel data, but the
    // native camera follows the mobil's authored spawn transform. Keeping the
    // target pose separate is observable in the native projection constants:
    // the A01 camera remains 3.3 m above the exact Y=90.21 spawn coordinate.
    vehicle.transform = CameraVehicle(cameraTargetState).transform;
    // Replay controls have not yet been dispatched during the presentation
    // countdown.
    vehicle.steering = 0.0f;
    vehicle.accelerate = 0.0f;
    vehicle.brake = 0.0f;
    vehicle.turbo = 0.0f;
    vehicle.cameraFlightTransition = 0.0f;
    vehicle.burning = false;
    vehicle.gearChanged = false;
    vehicle.wheelContact.fill(true);
    // The countdown pose carries the spawn's surfaces
    // (CountdownWheelHasSurface).
    vehicle.wheelHasSurface = state.car.wheelHasSurface;
    return vehicle;
}

sandbox::PhysicsSandboxStateView InterpolatePresentationState(
        const sandbox::PhysicsSandboxStateView &from,
        const sandbox::PhysicsSandboxStateView &to,
        float blend,
        std::uint64_t presentationTimeMs) {
    sandbox::PhysicsSandboxStateView result = to;
    blend = std::clamp(blend, 0.0f, 1.0f);
    const float fromBlend = 1.0f - blend;
    const auto lerp = [fromBlend, blend](float a, float b) {
        return a * fromBlend + b * blend;
    };
    const auto lerpVector = [&lerp](const fv::Vector3 &a,
                                    const fv::Vector3 &b) {
        return fv::Vector3{lerp(a.x, b.x), lerp(a.y, b.y), lerp(a.z, b.z)};
    };

    const GmQuat fromRotation{from.car.rotationW, from.car.rotationX,
                              from.car.rotationY, from.car.rotationZ};
    const GmQuat toRotation{to.car.rotationW, to.car.rotationX,
                            to.car.rotationY, to.car.rotationZ};
    GmQuat rotation{};
    rotation.SetSlerp(fromRotation, toRotation, blend);
    result.car.rotationW = rotation.w;
    result.car.rotationX = rotation.x;
    result.car.rotationY = rotation.y;
    result.car.rotationZ = rotation.z;
    if (from.car.corpusRotation || to.car.corpusRotation) {
        GmIso4 corpus;
        corpus.SetBlend(VehicleParticleCorpusTransform(from.car),
                        VehicleParticleCorpusTransform(to.car), blend);
        RetainVehicleParticleCorpusRotation(result.car, corpus.rotation);
    }
    result.car.position = lerpVector(from.car.position, to.car.position);
    result.car.linearSpeed = lerpVector(
            from.car.linearSpeed, to.car.linearSpeed);
    result.car.angularSpeed = lerpVector(
            from.car.angularSpeed, to.car.angularSpeed);
    result.car.signedSpeed = lerp(
            from.car.signedSpeed, to.car.signedSpeed);
    result.car.sideSpeed = lerp(from.car.sideSpeed, to.car.sideSpeed);
    // SVehicleState::VehicleStateSetBlend copies field 7 from the `to`
    // sample. `result` starts from `to`, so the burnout override remains a
    // discrete asynchronous visual field while side/forward speed blend.
    result.car.turboProgressRatio = lerp(
            from.car.turboProgressRatio, to.car.turboProgressRatio);
    result.car.dirtIntensity = lerp(
            from.car.dirtIntensity, to.car.dirtIntensity);
    result.car.pilotHeadRotateX = lerp(
            from.car.pilotHeadRotateX, to.car.pilotHeadRotateX);
    result.car.pilotHeadRotateZ = lerp(
            from.car.pilotHeadRotateZ, to.car.pilotHeadRotateZ);

    constexpr float WheelSpinPeriod = 1608.495483398438f;
    for (std::size_t index = 0u; index < result.car.wheelVisuals.size();
         ++index) {
        const auto &fromWheel = from.car.wheelVisuals[index];
        const auto &toWheel = to.car.wheelVisuals[index];
        auto &wheel = result.car.wheelVisuals[index];
        float fromSpin = fromWheel.spinAngle;
        float toSpin = toWheel.spinAngle;
        const float difference = toSpin - fromSpin;
        if (difference >= WheelSpinPeriod * 0.5f) {
            fromSpin += WheelSpinPeriod;
        } else if (difference <= -WheelSpinPeriod * 0.5f) {
            toSpin += WheelSpinPeriod;
        }
        wheel.spinAngle = lerp(fromSpin, toSpin);
        // VehicleUpdateAsync blends spin and visualRotation through the
        // wheel's async state, but CSceneVehicleCar then translates each
        // visual from SSurfaceHandler::CurrentPoint directly. That point is
        // the current physics sample, not an async interpolation.
        wheel.suspensionOffsetY = toWheel.suspensionOffsetY;
        // TexRender_Hemisphere transforms the solid box refreshed by the
        // asynchronous vehicle presentation. Keep its wheel-driven corpus
        // expansion on the same interpolation clock as the visual wheels.
        result.car.wheelCorpusOffsetY[index] =
                to.car.wheelCorpusOffsetY[index];
        const auto toMatrix = [](const sandbox::PhysicsSandboxTransform &value) {
            return GmMat3{
                    {value.basisX.x, value.basisX.y, value.basisX.z},
                    {value.basisY.x, value.basisY.y, value.basisY.z},
                    {value.basisZ.x, value.basisZ.y, value.basisZ.z}};
        };
        GmQuat fromSurfaceRotation{};
        fromSurfaceRotation.Set(toMatrix(fromWheel.surfaceRotation));
        GmQuat toSurfaceRotation{};
        toSurfaceRotation.Set(toMatrix(toWheel.surfaceRotation));
        GmQuat surfaceRotation{};
        surfaceRotation.SetSlerp(
                fromSurfaceRotation, toSurfaceRotation, blend);
        GmMat3 surfaceMatrix{};
        surfaceMatrix.Set(surfaceRotation);
        wheel.surfaceRotation.basisX = {
                surfaceMatrix.basisX.x,
                surfaceMatrix.basisX.y,
                surfaceMatrix.basisX.z};
        wheel.surfaceRotation.basisY = {
                surfaceMatrix.basisY.x,
                surfaceMatrix.basisY.y,
                surfaceMatrix.basisY.z};
        wheel.surfaceRotation.basisZ = {
                surfaceMatrix.basisZ.x,
                surfaceMatrix.basisZ.y,
                surfaceMatrix.basisZ.z};
        wheel.groundContactPosition = lerpVector(
                fromWheel.groundContactPosition,
                toWheel.groundContactPosition);
        result.car.wheelContact[index] =
                from.car.wheelContact[index] && to.car.wheelContact[index];
        result.car.wheelHasSurface[index] =
                from.car.wheelHasSurface[index] &&
                to.car.wheelHasSurface[index];
    }
    result.car.cameraSupportUp = lerpVector(
            from.car.cameraSupportUp, to.car.cameraSupportUp);
    const float supportLength = std::sqrt(
            result.car.cameraSupportUp.x * result.car.cameraSupportUp.x +
            result.car.cameraSupportUp.y * result.car.cameraSupportUp.y +
            result.car.cameraSupportUp.z * result.car.cameraSupportUp.z);
    if (supportLength > 1.0e-6f) {
        result.car.cameraSupportUp.x /= supportLength;
        result.car.cameraSupportUp.y /= supportLength;
        result.car.cameraSupportUp.z /= supportLength;
    }
    if (presentationTimeMs < to.timeMs) {
        // The async renderer interpolates pose and wheel visuals between
        // simulation ticks, but race/controller state changes are still owned
        // by the tick that produced them. Starting from `to` would leak a
        // checkpoint, finish, respawn, or input edge into the frame before the
        // native race update has actually reached it. Use the actual
        // presentation timestamp rather than the blend factor: the live loop
        // advances before rendering, so exact blend-1 frames are not
        // guaranteed.
        result.tick = from.tick;
        result.accelerate = from.accelerate;
        result.brake = from.brake;
        result.steering = from.steering;
        result.car.turbo = from.car.turbo;
        result.car.burning = from.car.burning;
        result.car.gearChanged = from.car.gearChanged;
        result.car.waterSplashEventCounter =
                from.car.waterSplashEventCounter;
        result.car.waterSplashLocalSpeed = from.car.waterSplashLocalSpeed;
        result.car.waterSplashEventPosition =
                from.car.waterSplashEventPosition;
        result.car.waterSplashEventPositionValid =
                from.car.waterSplashEventPositionValid;
        result.car.waterSplashVisualIntensity =
                from.car.waterSplashVisualIntensity;
        result.car.continuousWaterSplashActive =
                from.car.continuousWaterSplashActive;
        result.car.continuousWaterSplashPosition =
                from.car.continuousWaterSplashPosition;
        result.car.continuousWaterSplashVelocity =
                from.car.continuousWaterSplashVelocity;
        result.checkpointsCollected = from.checkpointsCollected;
        result.lastCheckpointTimeMs = from.lastCheckpointTimeMs;
        result.completedLaps = from.completedLaps;
        result.raceCompleted = from.raceCompleted;
        result.finishTimeMs = from.finishTimeMs;
        result.raceFinishTimeMs = from.raceFinishTimeMs;
        result.finishTime = from.finishTime;
        result.respawnCount = from.respawnCount;
        result.stuntsScore = from.stuntsScore;
    }
    result.timeMs = presentationTimeMs;
    result.racePresentationTimeMs = static_cast<std::int32_t>(
            std::min<std::uint64_t>(presentationTimeMs,
                                    std::numeric_limits<std::int32_t>::max()));
    return result;
}

namespace {
void SynchronizeParticleWheelContacts(
        sandbox::PhysicsSandboxStateView &result,
        const sandbox::PhysicsSandboxStateView &to) {
    const GmIso4 asyncTransform = VehicleParticleCorpusTransform(result.car);
    for (std::size_t index = 0u; index < result.car.wheelVisuals.size();
         ++index) {
        const auto &currentWheel = to.car.wheelVisuals[index];
        const GmVec3 localContact{
                currentWheel.localGroundContactPosition.x,
                currentWheel.localGroundContactPosition.y,
                currentWheel.localGroundContactPosition.z};
        GmVec3 asyncContact{};
        asyncContact.SetMult(localContact, asyncTransform);
        auto &wheel = result.car.wheelVisuals[index];
        wheel.groundContactPosition = {
                asyncContact.x, asyncContact.y, asyncContact.z};
        wheel.contactMaterialId = currentWheel.contactMaterialId;
        wheel.sliding = currentWheel.sliding;
        result.car.wheelContact[index] = to.car.wheelContact[index];
        result.car.wheelHasSurface[index] = to.car.wheelHasSurface[index];
    }
}
} // namespace

sandbox::PhysicsSandboxStateView
InterpolateVehicleParticleSourceWindow(
        const sandbox::PhysicsSandboxStateView &from,
        const sandbox::PhysicsSandboxStateView &to,
        float sourceBlend, float stateBlend, std::uint64_t managerTimeMs) {
    auto result = InterpolatePresentationState(from, to, stateBlend, to.timeMs);
    const auto owner = InterpolatePresentationState(from, to, sourceBlend, to.timeMs);
    GmIso4 corpus;
    corpus.SetBlend(VehicleParticleCorpusTransform(from.car),
                    VehicleParticleCorpusTransform(to.car), sourceBlend);
    result.car.position = {corpus.translation.x, corpus.translation.y, corpus.translation.z};
    result.car.rotationW = owner.car.rotationW;
    result.car.rotationX = owner.car.rotationX;
    result.car.rotationY = owner.car.rotationY;
    result.car.rotationZ = owner.car.rotationZ;
    RetainVehicleParticleCorpusRotation(result.car, corpus.rotation);
    SynchronizeParticleWheelContacts(result, to);
    result.timeMs = managerTimeMs;
    return result;
}

sandbox::PhysicsSandboxStateView
InterpolateVehicleParticlePresentationState(
        const sandbox::PhysicsSandboxStateView &from,
        const sandbox::PhysicsSandboxStateView &to,
        std::uint64_t engineTimeMs,
        std::uint32_t simulationPeriodMs) {
    const float blend = simulationPeriodMs == 0u
            ? 1.0f
            : static_cast<float>(engineTimeMs % simulationPeriodMs) /
                    static_cast<float>(simulationPeriodMs);
    auto result = InterpolatePresentationState(from, to, blend, to.timeMs);
    SynchronizeParticleWheelContacts(result, to);
    return result;
}

sandbox::PhysicsSandboxStateView
InterpolateVehicleParticlePresentationPhase(
        const sandbox::PhysicsSandboxStateView &from,
        const sandbox::PhysicsSandboxStateView &to,
        std::uint32_t enginePhaseMs,
        std::uint32_t simulationPeriodMs) {
    const std::uint64_t phase = simulationPeriodMs == 0u
            ? 0u : enginePhaseMs % simulationPeriodMs;
    return InterpolateVehicleParticlePresentationState(
            from, to, to.timeMs + phase, simulationPeriodMs);
}

sandbox::PhysicsSandboxStateView
InterpolateVehicleParticleEmitterPresentationState(
        const sandbox::PhysicsSandboxStateView &from,
        const sandbox::PhysicsSandboxStateView &to,
        std::uint32_t simulationPeriodMs) {
    // Explicit boundary-only capture histories can request this sample.
    // Ordinary presentations must retain their live interpolation phase.
    return InterpolateVehicleParticlePresentationState(
            from, to, to.timeMs, simulationPeriodMs);
}

sandbox::PhysicsSandboxStateView
SelectVehicleParticleCaptureEmitterPresentationState(
        const sandbox::PhysicsSandboxStateView &previous,
        const sandbox::PhysicsSandboxStateView &current,
        bool usePreviousEmitterBoundary,
        bool publishCurrentBoundary,
        std::uint32_t simulationPeriodMs) {
    if (publishCurrentBoundary && !usePreviousEmitterBoundary) {
        return current;
    }
    return InterpolateVehicleParticleEmitterPresentationState(
            previous, current, simulationPeriodMs);
}

sandbox::PhysicsSandboxStateView
RetimestampVehicleParticleGatePresentationState(
        const sandbox::PhysicsSandboxStateView &previous,
        const sandbox::PhysicsSandboxStateView &current) {
    sandbox::PhysicsSandboxStateView result = previous;
    result.timeMs = current.timeMs;
    result.racePresentationTimeMs = current.racePresentationTimeMs;
    return result;
}

sandbox::PhysicsSandboxStateView AdvanceVehicleParticlePresentationClock(
        const sandbox::PhysicsSandboxStateView &state,
        std::uint32_t advanceMs) {
    sandbox::PhysicsSandboxStateView result = state;
    const std::uint64_t maximum =
            std::numeric_limits<std::uint64_t>::max();
    result.timeMs = result.timeMs > maximum - advanceMs
            ? maximum : result.timeMs + advanceMs;
    return result;
}

sandbox::PhysicsSandboxStateView
SelectVehicleParticleCapturePresentationState(
        const sandbox::PhysicsSandboxStateView &previous,
        const sandbox::PhysicsSandboxStateView &current,
        bool usePreviousGateSample,
        std::optional<std::uint64_t> explicitEngineTimeMs,
        std::optional<std::uint32_t> enginePhaseMs,
        bool retainTerminalPreviousClock,
        std::uint32_t simulationPeriodMs) {
    // Native publishes both SetIsActive batches before GroupEmitParticles.
    // A captured engine timestamp owns the final gate, while an unqualified
    // terminal paint retains the particle manager's preceding clock. The
    // default interpolation phase describes non-terminal paints and must not
    // turn itself into an explicit terminal observation.
    if (explicitEngineTimeMs.has_value()) {
        return InterpolateVehicleParticlePresentationState(
                previous, current, *explicitEngineTimeMs,
                simulationPeriodMs);
    }
    if (retainTerminalPreviousClock) return previous;
    if (enginePhaseMs.has_value()) {
        return InterpolateVehicleParticlePresentationPhase(
                previous, current, *enginePhaseMs, simulationPeriodMs);
    }
    if (usePreviousGateSample) {
        return RetimestampVehicleParticleGatePresentationState(
                previous, current);
    }
    return current;
}

VehiclePresentationSamples EvaluateVehiclePresentationSamples(
        const sandbox::PhysicsSandboxStateView &from,
        const sandbox::PhysicsSandboxStateView &to, float visibleBlend,
        std::uint64_t presentationTimeMs,
        std::uint32_t simulationPeriodMs) {
    VehiclePresentationSamples result;
    result.visible = InterpolatePresentationState(
            from, to, visibleBlend, presentationTimeMs);
    result.effects = InterpolateVehicleParticleSourceWindow(
            from, to, visibleBlend, visibleBlend, presentationTimeMs);
    // The native car draw and GetEmitterData share the async transform.
    // Keep sub-millisecond video blends too; rounding only the emitter clock
    // would introduce a smaller version of the same tire/mark separation.
    (void)simulationPeriodMs;
    result.particleEmitter = result.effects;
    result.particleEmitter.timeMs = to.timeMs;
    SynchronizeParticleWheelContacts(result.particleEmitter, to);
    return result;
}

VehiclePresentationSamples EvaluateVehiclePresentationSamples(
        const sandbox::PhysicsSandboxStateView &precedingSynchronized,
        const sandbox::PhysicsSandboxStateView &synchronized,
        const sandbox::PhysicsSandboxStateView &current, float visibleBlend,
        std::uint64_t presentationTimeMs,
        std::uint32_t simulationPeriodMs) {
    auto result = EvaluateVehiclePresentationSamples(
            synchronized, current, visibleBlend, presentationTimeMs,
            simulationPeriodMs);
    auto hierarchy = InterpolatePresentationState(
            precedingSynchronized, synchronized, visibleBlend,
            presentationTimeMs);
    // VisualUpdateAsync advances the head one sample beyond the retained
    // parent transform; particle emission keeps its existing interval.
    hierarchy.car.pilotHeadRotateX = result.visible.car.pilotHeadRotateX;
    hierarchy.car.pilotHeadRotateZ = result.visible.car.pilotHeadRotateZ;
    SynchronizeVehiclePresentation(result.visible, hierarchy);
    SynchronizeVehicleWheelAnimation(result.visible, result.effects);
    return result;
}

void AdvanceVehiclePresentationStateHistory(
        sandbox::PhysicsSandboxStateView &precedingSynchronized,
        sandbox::PhysicsSandboxStateView &synchronized,
        sandbox::PhysicsSandboxStateView &current,
        const sandbox::PhysicsSandboxStateView &next) {
    precedingSynchronized = synchronized;
    synchronized = current;
    current = next;
}

void SynchronizeVehiclePresentation(
        sandbox::PhysicsSandboxStateView &presentation,
        const sandbox::PhysicsSandboxStateView &vehicleState) {
    presentation.car = vehicleState.car;
    presentation.accelerate = vehicleState.accelerate;
    presentation.brake = vehicleState.brake;
    presentation.steering = vehicleState.steering;
}

void SynchronizeVehicleWheelAnimation(
        sandbox::PhysicsSandboxStateView &presentation,
        const sandbox::PhysicsSandboxStateView &asynchronousState) {
    for (std::size_t index = 0u;
         index < presentation.car.wheelVisuals.size(); ++index) {
        // VisualUpdateAsync owns both animated rotations. Suspension is
        // published separately from the synchronized surface point.
        presentation.car.wheelVisuals[index].spinAngle =
                asynchronousState.car.wheelVisuals[index].spinAngle;
        presentation.car.wheelVisuals[index].surfaceRotation =
                asynchronousState.car.wheelVisuals[index].surfaceRotation;
    }
}

} // namespace foreverviewer
