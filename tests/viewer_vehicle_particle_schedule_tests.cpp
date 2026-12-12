#include "app/viewer/vehicle_particle_schedule.h"

int main() {
    const auto continuous = foreverviewer::NativeVehicleParticleContinuousPosition(
            {539.7115478515625f, 8.100000381469727f, 559.9991455078125f},
            {535.2469482421875f, 8.100000381469727f, 559.9989013671875f}, 50.0f / 60.0f);
    if (continuous != std::array<float, 3>{535.9910278320312f, 8.100000381469727f,
                                          559.9989624023438f}) return 90;
    const std::array<float, 3> boundaryPrevious{0, 0, 0};
    const std::array<float, 3> boundaryCurrent{1, 0.00034526698f, 0};
    if (!foreverviewer::NativeVehicleParticleMarkDistanceReached(boundaryPrevious, boundaryCurrent, 1) ||
            foreverviewer::NativeVehicleParticleDistanceTravel(boundaryPrevious, boundaryCurrent) != 1.0f ||
            foreverviewer::NativeVehicleParticleMarkDistanceReached(boundaryPrevious, {1, 0, 0}, 1)) return 1;
    using foreverviewer::NativeVehicleParticleEmitterScheduleState;
    using foreverviewer::NativeVehicleParticleContinuousSchedule;
    using foreverviewer::NativeVehicleParticleContinuousScheduleAction;
    using foreverviewer::NativeVehicleParticleDistanceBirthCount;
    using foreverviewer::NativeVehicleParticleDistanceEmissionTime;
    using foreverviewer::NativeVehicleParticleDistanceNextOrigin;
    using foreverviewer::NativeVehicleParticleDistanceStep;
    using foreverviewer::NativeVehicleParticleDistanceTravel;
    using foreverviewer::NativeVehicleParticleDistanceAdvance;
    using foreverviewer::NativeVehicleParticleInitialEmissionTime;
    using foreverviewer::
            NativeVehicleParticleRenderPreparationRandomCallCount;
    if (NativeVehicleParticleDistanceBirthCount(true, 0.0f, 0.2f) != 1u) {
        return 1;
    }
    if (NativeVehicleParticleDistanceBirthCount(false, 0.0f, 0.2f) != 0u) {
        return 2;
    }
    if (NativeVehicleParticleDistanceBirthCount(false, 0.39f, 0.2f) != 1u) {
        return 3;
    }
    if (NativeVehicleParticleDistanceBirthCount(false, 0.41f, 0.2f) != 2u) {
        return 4;
    }
    if (NativeVehicleParticleDistanceBirthCount(true, 0.0f, 0.0f) != 0u) {
        return 5;
    }
    // Native A02 input 123640 -> 123696. A single combined lerp differs by
    // one X ULP; the next update consumes the repeatedly rounded origin.
    const std::array<float, 3u> nativePrevious{
            204.78746032714844f, 8.524041175842285f, 363.39947509765625f};
    const std::array<float, 3u> nativeCurrent{
            204.54486083984375f, 8.487496376037598f, 363.3883361816406f};
    const float nativeTravel = NativeVehicleParticleDistanceTravel(nativePrevious, nativeCurrent);
    const auto step = NativeVehicleParticleDistanceStep(
            nativePrevious, nativeCurrent, nativeTravel, 0.15000000596046448f);
    const auto deposited = NativeVehicleParticleDistanceAdvance(
            NativeVehicleParticleDistanceAdvance(nativePrevious, step), step);
    if (deposited != std::array<float, 3u>{
                204.49110412597656f, 8.479399681091309f, 363.3858642578125f}) return 23;
    // PC3 A02 input 120419, live x87 CW=0x007f. Wide products before
    // the squared-length store move the birth one X ULP to the right.
    const std::array<float, 3u> pc3Previous{
            202.9529266357422f, 8.286565780639648f, 365.0895080566406f};
    const std::array<float, 3u> pc3Current{
            202.72671508789062f, 8.245585441589355f, 365.0872802734375f};
    const auto pc3Step = NativeVehicleParticleDistanceStep(
            pc3Previous, pc3Current,
            NativeVehicleParticleDistanceTravel(pc3Previous, pc3Current),
            0.15000000596046448f);
    if (NativeVehicleParticleDistanceAdvance(
                NativeVehicleParticleDistanceAdvance(pc3Previous, pc3Step), pc3Step) !=
            std::array<float, 3u>{202.65773010253906f,
                    8.233091354370117f, 365.0865783691406f}) return 24;
    const std::array<float, 3u> repeatedPose{0.4f, 0.0f, 0.0f};
    if (NativeVehicleParticleDistanceBirthCount(
                false, repeatedPose[0], 0.2f) != 2u) {
        return 18;
    }
    const auto straightStep = NativeVehicleParticleDistanceStep(
            {0.0f, 0.0f, 0.0f}, repeatedPose, 0.4f, 0.2f);
    auto lastCrossing = std::array<float, 3u>{0.0f, 0.0f, 0.0f};
    for (unsigned i = 0u; i < 3u; ++i)
        lastCrossing = NativeVehicleParticleDistanceAdvance(lastCrossing, straightStep);
    const auto nextOrigin =
            NativeVehicleParticleDistanceNextOrigin(
                    {0.0f, 0.0f, 0.0f}, lastCrossing, 2u);
    const auto noEmissionOrigin =
            NativeVehicleParticleDistanceNextOrigin(
                    nextOrigin, repeatedPose, 0u);
    if (NativeVehicleParticleDistanceBirthCount(
                false, nextOrigin[0] - repeatedPose[0], 0.2f) != 1u ||
        noEmissionOrigin != nextOrigin) {
        return 19;
    }
    std::uint64_t birthTime = 9550u;
    const std::uint64_t threeBirthTimes[3]{9553u, 9557u, 9560u};
    for (std::uint32_t index = 0u; index < 3u; ++index) {
        birthTime = NativeVehicleParticleDistanceEmissionTime(
                birthTime, 9560u, index, 3u);
        if (birthTime != threeBirthTimes[index]) return 15;
    }
    birthTime = 9560u;
    const std::uint64_t fourBirthTimes[4]{9562u, 9566u, 9569u, 9570u};
    for (std::uint32_t index = 0u; index < 4u; ++index) {
        birthTime = NativeVehicleParticleDistanceEmissionTime(
                birthTime, 9570u, index, 4u);
        if (birthTime != fourBirthTimes[index]) return 16;
    }
    if (NativeVehicleParticleDistanceEmissionTime(10u, 20u, 0u, 0u) !=
                10u ||
        NativeVehicleParticleDistanceEmissionTime(20u, 10u, 0u, 1u) !=
                20u) return 17;
    NativeVehicleParticleEmitterScheduleState state;
    if (!state.positionValid || !state.activationPending ||
        state.renderPreparationActive || state.hasEmitted ||
        state.ShouldDetachLineHead() ||
        state.DeferDistanceReactivation(true)) return 7;
    state.Emit();
    if (!state.positionValid || state.activationPending ||
        !state.renderPreparationActive || !state.hasEmitted ||
        state.ShouldDetachLineHead()) return 8;
    if (state.DeferDistanceReactivation(true)) return 21;
    if (!state.Deactivate()) return 9;
    if (!state.positionValid || !state.activationPending ||
        state.renderPreparationActive || !state.hasEmitted ||
        !state.ShouldDetachLineHead()) return 10;
    state.DetachLineHead();
    if (state.ShouldDetachLineHead()) return 11;
    if (state.Deactivate() || state.ShouldDetachLineHead()) return 12;
    if (state.DeferDistanceReactivation(false) ||
        !state.DeferDistanceReactivation(true) ||
        state.DeferDistanceReactivation(true)) return 22;
    state.Emit();
    if (!state.positionValid || state.activationPending ||
        !state.renderPreparationActive || !state.hasEmitted ||
        state.ShouldDetachLineHead()) return 13;
    if (NativeVehicleParticleRenderPreparationRandomCallCount(
                true, 3u, 9u) != 9u ||
        NativeVehicleParticleRenderPreparationRandomCallCount(
                true, 3u, 11u) != 11u ||
        NativeVehicleParticleRenderPreparationRandomCallCount(
                false, 3u, 9u) != 0u ||
        NativeVehicleParticleRenderPreparationRandomCallCount(
                true, 0u, 9u) != 0u) return 14;
    if (NativeVehicleParticleContinuousSchedule(
                8240u, NativeVehicleParticleInitialEmissionTime,
                true, 50u) !=
            NativeVehicleParticleContinuousScheduleAction::Reset ||
        NativeVehicleParticleContinuousSchedule(8250u, 8240u, true, 50u) !=
            NativeVehicleParticleContinuousScheduleAction::EmitImmediate ||
        NativeVehicleParticleContinuousSchedule(8300u, 8250u, false, 50u) !=
            NativeVehicleParticleContinuousScheduleAction::None ||
        NativeVehicleParticleContinuousSchedule(8310u, 8250u, false, 50u) !=
            NativeVehicleParticleContinuousScheduleAction::EmitPeriodic ||
        NativeVehicleParticleContinuousSchedule(9000u, 8250u, true, 50u) !=
            NativeVehicleParticleContinuousScheduleAction::EmitImmediate ||
        NativeVehicleParticleContinuousSchedule(13250u, 8250u, true, 50u) !=
            NativeVehicleParticleContinuousScheduleAction::Reset) {
        return 20;
    }
    return 0;
}
