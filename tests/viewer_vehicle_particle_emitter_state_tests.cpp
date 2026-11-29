#include "app/viewer/vehicle_particle_emitter_state.h"

#include <cmath>
#include <iostream>

namespace {

bool Close(float a, float b) { return std::fabs(a - b) <= 1.0e-6f; }

bool TestNativeGatePredicates() {
    if (foreverviewer::NativeVehicleParticleEmitterUsesOwnerTransform(0u) ||
        !foreverviewer::NativeVehicleParticleEmitterUsesOwnerTransform(1u)) {
        std::cerr << "world-space emitter inherited the vehicle transform\n";
        return false;
    }
    foreverviewer::VehicleParticleEmitterGateState gate;
    if (!foreverviewer::NativeVehicleParticleEmitterIsActive(gate)) return false;
    gate.visualActive = false;
    if (foreverviewer::NativeVehicleParticleEmitterIsActive(gate)) {
        std::cerr << "inactive non-wheel emitter bypassed its visual gate\n";
        return false;
    }
    gate.visualActive = true;
    gate.hasSimulationWheel = true;
    gate.materialFilterPresent = true;
    gate.materialMatches = true;
    gate.requiresWheelSliding = true;
    if (foreverviewer::NativeVehicleParticleEmitterIsActive(gate)) {
        std::cerr << "wheel sliding predicate was not applied\n";
        return false;
    }
    gate.wheelSpeedOverrideActive = true;
    if (!foreverviewer::NativeVehicleParticleEmitterIsActive(gate)) {
        std::cerr << "wheel-speed override did not bypass sliding\n";
        return false;
    }
    gate.materialMatches = false;
    if (foreverviewer::NativeVehicleParticleEmitterIsActive(gate)) {
        std::cerr << "wheel-speed override bypassed material matching\n";
        return false;
    }
    gate.materialMatches = true;
    gate.requiresWheelSliding = false;
    gate.requiresAllWheelsSliding = true;
    gate.wheelSpeedOverrideActive = false;
    if (foreverviewer::NativeVehicleParticleEmitterIsActive(gate)) {
        std::cerr << "all-wheel sliding predicate was not applied\n";
        return false;
    }
    gate.allWheelsSliding = true;
    return foreverviewer::NativeVehicleParticleEmitterIsActive(gate);
}

bool TestNativeIntensityAndVelocity() {
    const std::array<float, 3u> absoluteRate{2.0f, 100.0f, 3.0f};
    const float ordinary = foreverviewer::NativeVehicleParticleEmitterIntensity(
            1.0f, absoluteRate, 4.0f, -5.0f, -7.0f, false);
    const float override = foreverviewer::NativeVehicleParticleEmitterIntensity(
            1.0f, absoluteRate, 4.0f, -5.0f, -7.0f, true);
    if (!Close(ordinary, 32.0f) || !Close(override, 33.0f)) {
        std::cerr << "native emitter intensity terms are wrong\n";
        return false;
    }

    const std::array<float, 3u> base{1.0f, 2.0f, 3.0f};
    const std::array<float, 3u> velocityScale{4.0f, 5.0f, 6.0f};
    const std::array<float, 3u> overrideScale{7.0f, 8.0f, 9.0f};
    const auto ordinaryVelocity =
            foreverviewer::NativeVehicleParticleEmitterVelocity(
                    base, velocityScale, overrideScale, 2.0f, 3.0f, false);
    const auto overrideVelocity =
            foreverviewer::NativeVehicleParticleEmitterVelocity(
                    base, velocityScale, overrideScale, 2.0f, 3.0f, true);
    return Close(ordinaryVelocity[0], 9.0f) &&
            Close(ordinaryVelocity[1], 2.0f) &&
            Close(ordinaryVelocity[2], 21.0f) &&
            Close(overrideVelocity[0], 23.0f) &&
            Close(overrideVelocity[1], 2.0f) &&
            Close(overrideVelocity[2], 48.0f);
}

bool TestNativeLightFromMapColorSelection() {
    const auto parsed = foreverviewer::ParseVehicleParticleLightFromMapColors(
            "0xaa7f5b,0xb4855a,0x9a7453,0xae7e58");
    if (!parsed.has_value() ||
        foreverviewer::ParseVehicleParticleLightFromMapColors(
                "0xAA7f5b,0xb4855a,0x9a7453,0xae7e58").has_value() ||
        foreverviewer::ParseVehicleParticleLightFromMapColors(
                "0xaa7f5b,0xb4855a,0xae7e58").has_value()) {
        std::cerr << "captured LightFromMap colors were not parsed strictly\n";
        return false;
    }
    const std::array<std::array<float, 2u>, 4u> contacts{{
            {{1.0f, 1.0f}}, {{-1.0f, 1.0f}},
            {{1.0f, -1.0f}}, {{-1.0f, -1.0f}}}};
    for (std::size_t index = 0u; index < contacts.size(); ++index) {
        if (foreverviewer::NativeVehicleParticleLightFromMapColorIndex(
                    contacts[index][0], contacts[index][1]) != index) {
            std::cerr << "native contact quadrant selected the wrong color\n";
            return false;
        }
    }
    if (foreverviewer::NativeVehicleParticleLightFromMapColorIndex(
                0.0f, 0.0f) != 3u) {
        std::cerr << "native zero contact signs selected the wrong color\n";
        return false;
    }
    const auto color = foreverviewer::NativeVehicleParticleLightFromMapColor(
            *parsed, 1.0f, -1.0f);
    return Close(color[0], 154.0f / 255.0f) &&
            Close(color[1], 116.0f / 255.0f) &&
            Close(color[2], 83.0f / 255.0f);
}

bool TestNativeLightFromMapSampleOwnership() {
    const foreverviewer::VehicleParticleLightFromMapColors liveValue{{
            {{1u, 2u, 3u}}, {{4u, 5u, 6u}},
            {{7u, 8u, 9u}}, {{10u, 11u, 12u}}}};
    const foreverviewer::VehicleParticleLightFromMapColors cachedValue{{
            {{21u, 22u, 23u}}, {{24u, 25u, 26u}},
            {{27u, 28u, 29u}}, {{30u, 31u, 32u}}}};
    const std::optional<foreverviewer::VehicleParticleLightFromMapColors>
            live = liveValue;
    const std::optional<foreverviewer::VehicleParticleLightFromMapColors>
            cached = cachedValue;
    const auto *ordinary =
            foreverviewer::NativeVehicleParticleEmitterLightFromMapColors(
                    false, live, cached);
    const auto *boundary =
            foreverviewer::NativeVehicleParticleEmitterLightFromMapColors(
                    true, live, cached);
    const auto *fallback =
            foreverviewer::NativeVehicleParticleEmitterLightFromMapColors(
                    true, live, std::nullopt);
    const auto *missing =
            foreverviewer::NativeVehicleParticleEmitterLightFromMapColors(
                    false, std::nullopt, cached);
    if (ordinary != &*live || boundary != &*cached || fallback != &*live ||
        missing != nullptr) {
        std::cerr << "particle lighting did not follow emitter ownership\n";
        return false;
    }
    return true;
}

bool TestPresentationLightingQueuePreservesPaints() {
    std::vector<int> presentations;
    std::vector<int> emitterPresentations;
    std::size_t preparedDraws = 0u;
    foreverviewer::QueueVehicleParticlePresentation(
            10, 9, &presentations, &emitterPresentations, 2u,
            &preparedDraws);
    foreverviewer::QueueVehicleParticlePresentation(
            10, 8, &presentations, &emitterPresentations, 1u,
            &preparedDraws);
    const auto queued =
            foreverviewer::TakeVehicleParticlePresentationsAfterLighting(
                    true, &presentations);
    const auto queuedEmitters =
            foreverviewer::TakeVehicleParticlePresentationsAfterLighting(
                    true, &emitterPresentations);
    if (foreverviewer::TakeVehicleParticlePreparedDrawsAfterLighting(
                false, &preparedDraws) != 0u || preparedDraws != 3u ||
        foreverviewer::TakeVehicleParticlePreparedDrawsAfterLighting(
                true, &preparedDraws) != 3u || preparedDraws != 0u) {
        return false;
    }
    return queued == std::vector<int>({10, 10}) &&
            queuedEmitters == std::vector<int>({9, 8}) &&
            presentations.empty() && emitterPresentations.empty();
}

bool TestImplicitCapturePresentationOwnership() {
    return foreverviewer::
                   QueueImplicitVehicleParticleCapturePresentation(false) &&
            !foreverviewer::
                    QueueImplicitVehicleParticleCapturePresentation(true);
}

bool TestPreparedDrawMultiplicityIsConsumedExactly() {
    std::size_t preparedDraws = 2u;
    return foreverviewer::ConsumeVehicleParticlePreparedDraw(
                   &preparedDraws) && preparedDraws == 1u &&
            foreverviewer::ConsumeVehicleParticlePreparedDraw(
                    &preparedDraws) && preparedDraws == 0u &&
            !foreverviewer::ConsumeVehicleParticlePreparedDraw(
                    &preparedDraws);
}

bool TestParticleDrawUsesCurrentManagerPreparation() {
    const std::vector<int> prior{10, 20};
    const std::vector<int> current{10, 20, 30};
    const auto &skids = foreverviewer::NativeVehicleParticleDrawState(
            true, true, prior, current);
    const auto &smoke = foreverviewer::NativeVehicleParticleDrawState(
            false, true, prior, current);
    const auto &firstSkids = foreverviewer::NativeVehicleParticleDrawState(
            true, false, prior, current);
    const std::uint64_t priorTime = 10030u;
    const std::uint64_t currentTime = 10040u;
    const auto &skidTime = foreverviewer::NativeVehicleParticleDrawState(
            true, true, priorTime, currentTime);
    const auto &smokeTime = foreverviewer::NativeVehicleParticleDrawState(
            false, true, priorTime, currentTime);
    return &skids == &current && &smoke == &current &&
            &firstSkids == &current && skidTime == currentTime &&
            smokeTime == currentTime;
}

bool TestNativeLightFromMapMip5Extraction() {
    std::array<std::uint8_t, 4u * 4u * 4u> mip{};
    const auto set = [&mip](std::size_t x, std::size_t y,
                            std::array<std::uint8_t, 3u> color) {
        const std::size_t offset = (y * 4u + x) * 4u;
        std::copy(color.begin(), color.end(), mip.begin() + offset);
        mip[offset + 3u] = 255u;
    };
    set(0u, 3u, {10u, 11u, 12u});
    set(1u, 3u, {20u, 21u, 22u});
    set(0u, 2u, {30u, 31u, 32u});
    set(1u, 2u, {40u, 41u, 42u});
    set(3u, 0u, {250u, 251u, 252u});
    const auto colors =
            foreverviewer::NativeVehicleParticleLightFromMapColorsFromMip5(
                    mip);
    const foreverviewer::VehicleParticleLightFromMapColors expected{{
            {{10u, 11u, 12u}}, {{20u, 21u, 22u}},
            {{30u, 31u, 32u}}, {{40u, 41u, 42u}}}};
    if (colors != expected) {
        std::cerr << "mip-5 object cell did not map to native sign order\n";
        return false;
    }
    return true;
}

bool TestNativeLightFromMapAdReconstruction() {
    using foreverviewer::NativeVehicleParticleLightFromMapColorFromTexel;
    const std::array<float, 4u> identity{1.0f, 1.0f, 0.0f, 0.0f};
    const std::array<float, 4u> translated{0.5f, 0.25f, 0.1f, 0.2f};
    for (unsigned value = 0u; value < 256u; ++value) {
        const std::array<std::uint8_t, 3u> rgb{
                static_cast<std::uint8_t>(value),
                static_cast<std::uint8_t>(255u - value), 17u};
        if (NativeVehicleParticleLightFromMapColorFromTexel(
                    rgb, true, translated) != rgb) return false;
    }
    const auto gray = [](std::uint8_t value) {
        return std::array<std::uint8_t, 3u>{value, value, value};
    };
    if (NativeVehicleParticleLightFromMapColorFromTexel(
                {255u, 0u, 245u}, false, identity) != gray(76u) ||
        NativeVehicleParticleLightFromMapColorFromTexel(
                {0u, 0u, 255u}, false, identity) != gray(0u) ||
        NativeVehicleParticleLightFromMapColorFromTexel(
                {255u, 255u, 0u}, false, identity) != gray(255u) ||
        NativeVehicleParticleLightFromMapColorFromTexel(
                {0u, 0u, 9u}, false, translated) != gray(40u) ||
        NativeVehicleParticleLightFromMapColorFromTexel(
                {255u, 255u, 9u}, false, translated) != gray(142u) ||
        NativeVehicleParticleLightFromMapColorFromTexel(
                {0u, 0u, 255u}, false,
                {1.0f, 1.0f, -1.0f, -1.0f}) != gray(0u)) {
        std::cerr << "Day AD lighting was not decoded to native grayscale\n";
        return false;
    }
    std::array<std::uint8_t, 4u * 4u * 4u> mip{};
    mip[(3u * 4u) * 4u] = 255u;
    mip[(3u * 4u + 1u) * 4u + 1u] = 255u;
    mip[(2u * 4u) * 4u + 2u] = 255u;
    const foreverviewer::VehicleParticleLightFromMapColors expected{
            gray(76u), gray(255u), gray(0u), gray(0u)};
    return foreverviewer::NativeVehicleParticleLightFromMapColorsFromMip5(
                   mip, false, identity) == expected;
}

bool TestPresentationWaitsForLiveLighting() {
    using foreverviewer::
            VehicleParticlePresentationNeedsLightingPreparation;
    if (!VehicleParticlePresentationNeedsLightingPreparation(false, false)) {
        std::cerr << "unprepared live lighting did not defer presentation\n";
        return false;
    }
    if (VehicleParticlePresentationNeedsLightingPreparation(true, false)) {
        std::cerr << "prepared live lighting still deferred presentation\n";
        return false;
    }
    if (VehicleParticlePresentationNeedsLightingPreparation(false, true)) {
        std::cerr << "explicit captured colors did not bypass preparation\n";
        return false;
    }
    std::vector<int> deferred{10, 10, 20};
    auto beforeLighting = foreverviewer::
            TakeVehicleParticlePresentationsAfterLighting(false, &deferred);
    if (!beforeLighting.empty() || deferred.size() != 3u) {
        std::cerr << "presentation history drained before lighting\n";
        return false;
    }
    auto afterLighting = foreverviewer::
            TakeVehicleParticlePresentationsAfterLighting(true, &deferred);
    if (afterLighting != std::vector<int>({10, 10, 20}) ||
        !deferred.empty()) {
        std::cerr << "presentation history did not drain once in order\n";
        return false;
    }
    return true;
}

bool TestNativeParticleLightingPublishesAfterConsumption() {
    const foreverviewer::VehicleParticleLightFromMapColors generated{{
            {{10u, 20u, 30u}}, {{40u, 50u, 60u}},
            {{70u, 80u, 90u}}, {{100u, 110u, 120u}}}};
    auto nextGenerated = generated;
    nextGenerated[0] = {1u, 2u, 3u};
    std::optional<foreverviewer::VehicleParticleLightFromMapColors> published;
    const auto initialized =
            foreverviewer::NativeVehicleParticlePriorLightingRecord(
                    published, generated);
    published = generated;
    if (foreverviewer::NativeVehicleParticlePriorLightingRecord(
                published, nextGenerated) != generated) {
        std::cerr << "particle update consumed the newly generated lighting "
                     "record instead of the published record\n";
        return false;
    }
    if (initialized != generated) {
        std::cerr << "first particle lighting record did not initialize\n";
        return false;
    }
    return true;
}

} // namespace

int main() {
    return TestNativeLightFromMapAdReconstruction() &&
            TestNativeGatePredicates() && TestNativeIntensityAndVelocity() &&
                   TestNativeLightFromMapColorSelection() &&
                   TestNativeLightFromMapSampleOwnership() &&
                   TestPresentationLightingQueuePreservesPaints() &&
                   TestImplicitCapturePresentationOwnership() &&
                   TestPreparedDrawMultiplicityIsConsumedExactly() &&
                   TestParticleDrawUsesCurrentManagerPreparation() &&
                   TestNativeLightFromMapMip5Extraction() &&
                   TestPresentationWaitsForLiveLighting() &&
                   TestNativeParticleLightingPublishesAfterConsumption()
            ? 0
            : 1;
}
