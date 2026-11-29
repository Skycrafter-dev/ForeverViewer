#include "app/viewer/vehicle_particle_timeline.h"
#include "app/viewer/vehicle_particle_presentation_history.h"

#include <sstream>

int main() {
    std::istringstream history("FV_PARTICLE_HISTORY 1\n0 2340 2340 2330 2340 1 1 2340\n1 2350 2349 2340 2350 .9 .9 2349\n2 2350 2350 2340 2350 1 1 2350\n");
    const auto samples = foreverviewer::ReadVehicleParticlePresentationHistory(history);
    if (!samples || samples->size() != 3 || (*samples)[1].managerTimeMs != 2349 ||
        (*samples)[1].sourceBlend != .9f) return 20;
    for (const char *bad : {"FV_PARTICLE_HISTORY 1\n1 10 9 0 10 .9 .9 9\n",
                           "FV_PARTICLE_HISTORY 1\n0 10 9 0 20 .9 .9 9\n",
                           "FV_PARTICLE_HISTORY 1\n0 10 9 0 10 1.1 .9 9\n",
                           "FV_PARTICLE_HISTORY 1\n0 10 9 0 10 .9 1.1 9\n",
                           "FV_PARTICLE_HISTORY 1\n0 10 9 0 10 .9 .9 10\n",
                           "FV_PARTICLE_HISTORY 1\n0 -10 9 0 10 .9 .9 9\n",
                           "FV_PARTICLE_HISTORY 1\n0 10 9 0 10 .9 .9 9 trailing\n",
                           "FV_PARTICLE_HISTORY 1\n0 10 9 0 10 .9\n"}) {
        std::istringstream input(bad);
        if (foreverviewer::ReadVehicleParticlePresentationHistory(input)) return 21;
    }
    if (foreverviewer::NativeVehicleParticleAsyncBlend(4940) != 1 ||
        foreverviewer::NativeVehicleParticleAsyncBlend(4949) != .9f) return 22;
    if (foreverviewer::VehicleParticleManagerRaceTime(4949.9, 2600) != 2349 ||
        foreverviewer::VehicleParticleManagerRaceTime(2600, 2600) != 0 ||
        foreverviewer::VehicleParticleManagerRaceTime(2599, 2600) != 0) return 26;
    const auto defaultEnginePhase = foreverviewer::
            NativeVehicleParticleCaptureEnginePhase(true, std::nullopt);
    const auto explicitEnginePhase = foreverviewer::
            NativeVehicleParticleCaptureEnginePhase(true, 7u);
    if (!defaultEnginePhase.has_value() || *defaultEnginePhase != 1u ||
        !explicitEnginePhase.has_value() || *explicitEnginePhase != 7u ||
        foreverviewer::NativeVehicleParticleCaptureEnginePhase(
                false, std::nullopt).has_value() ||
        foreverviewer::
                NativeVehicleParticlePresentationPublishesCurrentBoundary(
                        false, false) ||
        !foreverviewer::
                NativeVehicleParticlePresentationPublishesCurrentBoundary(
                        false, true) ||
        !foreverviewer::
                NativeVehicleParticlePresentationPublishesCurrentBoundary(
                        true, false) ||
        foreverviewer::
                NativeVehicleParticlePresentationUsesPreviousGateSample(
                        false, false) ||
        !foreverviewer::
                NativeVehicleParticlePresentationUsesPreviousGateSample(
                        false, true) ||
        foreverviewer::
                NativeVehicleParticlePresentationUsesPreviousGateSample(
                        true, false) ||
        foreverviewer::
                NativeVehicleParticlePresentationUsesPreviousEmitterBoundary(
                        false, false) ||
        !foreverviewer::
                NativeVehicleParticlePresentationUsesPreviousEmitterBoundary(
                        false, true) ||
        foreverviewer::
                NativeVehicleParticlePresentationUsesPreviousEmitterBoundary(
                        true, false) ||
        !foreverviewer::
                NativeVehicleParticlePresentationRunsManagerUpdate(false) ||
        foreverviewer::
                NativeVehicleParticlePresentationRunsManagerUpdate(true) ||
        foreverviewer::
                NativeVehicleParticlePresentationDefersDistanceReactivation(
                        false, false) ||
        !foreverviewer::
                NativeVehicleParticlePresentationDefersDistanceReactivation(
                        false, true) ||
        foreverviewer::
                NativeVehicleParticlePresentationDefersDistanceReactivation(
                        true, false) ||
        foreverviewer::NativeVehicleParticlePresentationClockAdvanceMs(
                false, true) != 0u ||
        foreverviewer::NativeVehicleParticlePresentationClockAdvanceMs(
                true, false) != 10u ||
        foreverviewer::NativeVehicleParticlePresentationClockAdvanceMs(
                true, false, 8u) != 8u ||
        foreverviewer::
                NativeVehicleParticleTerminalPresentationRetainsPreviousClock(
                        false, false, false) ||
        !foreverviewer::
                NativeVehicleParticleTerminalPresentationRetainsPreviousClock(
                        true, false, false) ||
        foreverviewer::
                NativeVehicleParticleTerminalPresentationRetainsPreviousClock(
                        true, true, false) ||
        foreverviewer::
                NativeVehicleParticleTerminalPresentationRetainsPreviousClock(
                        true, false, true)) {
        return 14;
    }
    foreverviewer::VehicleParticlePresentationTimeline timeline;
    if (timeline.PresentationTimeMs(90u) != 90u) return 15;
    if (!timeline.Observe(0u)) return 1;
    if (timeline.PresentationTimeMs(90u) != 0u) return 16;
    if (timeline.Observe(10u)) return 2;
    if (!timeline.BeginPresentation(10u)) return 3;
    if (timeline.Observe(20u)) return 4;
    if (!timeline.BeginPresentation(20u)) return 5;
    timeline.MarkPresented();
    if (!timeline.HasPresentationAt(20u) || timeline.HasPresentationAt(19u)) return 23;
    if (timeline.Observe(30u) || !timeline.BeginPresentation(29u)) return 24;
    timeline.MarkPresented();
    if (timeline.Observe(30u) || !timeline.HasPresentationAt(29u)) return 25;
    if (!timeline.BeginRenderPreparation(20u)) return 10;
    if (timeline.BeginRenderPreparation(20u)) return 11;
    if (!timeline.BeginRenderPreparation(21u)) return 12;
    if (!timeline.Observe(15u)) return 6;
    if (!timeline.BeginPresentation(15u)) return 7;
    if (!timeline.BeginPresentation(16u)) return 8;
    if (timeline.PresentationTimeMs(90u) != 16u) return 17;
    timeline.Reset();
    if (timeline.BeginPresentation(100u)) return 9;
    return timeline.BeginRenderPreparation(100u) ? 0 : 13;
}
