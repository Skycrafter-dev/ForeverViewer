#include "app/viewer/vehicle_particle_random.h"

#include <cstdint>
#include <iostream>

int main() {
    for (const std::uint32_t seed : {0u, 1u, 0x77574f23u, UINT32_MAX}) {
        auto state = seed;
        for (unsigned call = 0; call < 5; ++call)
            foreverviewer::NativeVehicleParticleRandomAdvance(state);
        for (unsigned call = 0; call < 5; ++call)
            foreverviewer::NativeVehicleParticleRandomRetreat(state);
        if (state != seed) return 91;
    }
    std::uint32_t appliedState = 1;
    bool applied = false;
    foreverviewer::SynchronizeVehicleParticleRandomStateBeforeBirth(
            appliedState, {{std::nullopt, std::nullopt, 123u}}, {},
            0, 7, 0, 0, 0, &applied);
    if (!applied || appliedState != 123u) return 92;
    foreverviewer::SynchronizeVehicleParticleRandomStateBeforeBirth(
            appliedState, {}, {}, 1, 7, 1, 0, 1, &applied);
    if (applied || appliedState != 123u) return 93;
    if (foreverviewer::NativeVehicleParticleSplashAzimuth(
                282u, 400u, 9230.0f / 32767.0f) != 4.42621612548828125f ||
        foreverviewer::NativeVehicleParticleSplashElevation(180.0f) != 3.1415927410125732421875f) {
        std::cerr << "splash phase lost native PC24 operation order\n";
        return 1;
    }
    unsigned momentumCalls = 0u;
    const auto momentumRandom = [&]() { ++momentumCalls; return 0.25f; };
    const auto guardedMomentum = foreverviewer::NativeVehicleParticleSplashMomentum(
            {4.0f, 0.01f, 8.0f}, {0.0f, 3.0f, 4.0f},
            1.0f, 3.0f, momentumRandom);
    const auto movingMomentum = foreverviewer::NativeVehicleParticleSplashMomentum(
            {4.0f, -2.0f, 8.0f}, {0.0f, 3.0f, 4.0f},
            1.0f, 3.0f, momentumRandom);
    if (momentumCalls != 2u || guardedMomentum != std::array<float, 3>{} ||
        movingMomentum != std::array<float, 3>{15.0f, 0.0f, 30.0f}) {
        std::cerr << "splash momentum skipped the native guarded RNG call\n";
        return 1;
    }
    const auto parsed = foreverviewer::ParseVehicleParticleRandomState(
            "0x7e0b9b4b");
    if (!parsed.has_value() || *parsed != 0x7e0b9b4bu ||
        foreverviewer::ParseVehicleParticleRandomState("7e0b9b4b") ||
        foreverviewer::ParseVehicleParticleRandomState("0x7E0B9B4B")) {
        std::cerr << "captured particle state parser accepted a noncanonical value\n";
        return 1;
    }

    std::uint32_t state = *parsed;
    for (std::uint32_t call = 0u; call < 10u; ++call) {
        foreverviewer::NativeVehicleParticleRandomAdvance(state);
    }
    if (state != 0xe726c205u) {
        std::cerr << "native particle CRT transition count is wrong\n";
        return 1;
    }
    for (std::uint32_t call = 0u; call < 10u; ++call) {
        foreverviewer::NativeVehicleParticleRandomAdvance(state);
    }
    if (state != 0x56723ecfu) {
        std::cerr << "second captured particle CRT transition is wrong\n";
        return 1;
    }
    const auto checkpoint =
            foreverviewer::ParseVehicleParticleRandomCheckpoint(
                    "1290:0xd4d2a75b");
    if (!checkpoint.has_value() || *checkpoint != 0x8ec788b1u) {
        std::cerr << "captured later particle checkpoint did not rewind\n";
        return 1;
    }
    state = *checkpoint;
    for (std::uint32_t call = 0u; call < 1290u; ++call) {
        foreverviewer::NativeVehicleParticleRandomAdvance(state);
    }
    if (state != 0xd4d2a75bu ||
        foreverviewer::ParseVehicleParticleRandomCheckpoint(
                "0:0x8ec788b1") !=
                std::optional<std::uint32_t>(0x8ec788b1u) ||
        foreverviewer::ParseVehicleParticleRandomCheckpoint(
                "-1:0xd4d2a75b") ||
        foreverviewer::ParseVehicleParticleRandomCheckpoint(
                "1290:d4d2a75b") ||
        foreverviewer::ParseVehicleParticleRandomCheckpoint(
                "18446744073709551616:0xd4d2a75b")) {
        std::cerr << "captured particle checkpoint boundary is wrong\n";
        return 1;
    }

    if (foreverviewer::ResolveVehicleParticleRandomState(
                std::optional<std::uint32_t>(0x12345678u), "0x87654321") !=
                std::optional<std::uint32_t>(0x12345678u) ||
        foreverviewer::ResolveVehicleParticleRandomState(
                std::nullopt, "0x87654321") !=
                std::optional<std::uint32_t>(0x87654321u) ||
        foreverviewer::ResolveVehicleParticleRandomState(
                std::nullopt, "87654321") ||
        foreverviewer::ResolveVehicleParticleRandomState(
                std::nullopt, nullptr, "1290:0xd4d2a75b") !=
                std::optional<std::uint32_t>(0x8ec788b1u) ||
        foreverviewer::ResolveVehicleParticleRandomState(
                std::nullopt, nullptr, "1290:d4d2a75b") ||
        foreverviewer::ResolveVehicleParticleRandomState(
                std::nullopt, nullptr, nullptr)) {
        std::cerr << "captured particle environment boundary is wrong\n";
        return 1;
    }
    const auto birthStates =
            foreverviewer::ParseVehicleParticleRandomBirthStates(
                    "0x8ec788b1,0xd4d2a75b,0x7ab0f7ed");
    if (!birthStates.has_value() || birthStates->size() != 3u ||
        (*birthStates)[1].state != 0xd4d2a75bu ||
        foreverviewer::ParseVehicleParticleRandomBirthStates("") ||
        foreverviewer::ParseVehicleParticleRandomBirthStates(
                "0x8ec788b1,") ||
        foreverviewer::ParseVehicleParticleRandomBirthStates(
                "0x8ec788b1,d4d2a75b") ||
        foreverviewer::ParseVehicleParticleRandomBirthStates(
                "x:0x8ec788b1")) {
        std::cerr << "captured per-birth particle state parser is wrong\n";
        return 1;
    }
    // The runtime command-line stream uses the same complete parser as the
    // legacy environment fallback, including native group/emitter identities.
    const auto runtimeBirthStates =
            foreverviewer::ParseVehicleParticleRandomBirthStates(
                    "1/0:0x8ec788b1,1/1:0xd4d2a75b");
    if (!runtimeBirthStates.has_value() ||
        runtimeBirthStates->size() != 2u ||
        (*runtimeBirthStates)[0].groupIndex != 1u ||
        (*runtimeBirthStates)[0].emitterIndex != 0u ||
        (*runtimeBirthStates)[1].emitterIndex != 1u) {
        std::cerr << "runtime particle birth-state stream lost identity\n";
        return 1;
    }
    const auto overrides =
            foreverviewer::ParseVehicleParticleRandomBirthStateOverrides(
                    "84:0xd4d2a75b,85:0x81749895,86:0xe07ec3df,"
                    "87:0x4a0223b9,88:0xc59716a3,89:0x262eff1d");
    if (!overrides.has_value() || overrides->size() != 6u ||
        (*overrides)[0] != std::pair<std::uint64_t, std::uint32_t>(
                                   84u, 0xd4d2a75bu) ||
        (*overrides)[4] != std::pair<std::uint64_t, std::uint32_t>(
                                   88u, 0xc59716a3u) ||
        (*overrides)[5] != std::pair<std::uint64_t, std::uint32_t>(
                                   89u, 0x262eff1du) ||
        foreverviewer::ParseVehicleParticleRandomBirthStateOverrides("") ||
        foreverviewer::ParseVehicleParticleRandomBirthStateOverrides(
                "84:d4d2a75b") ||
        foreverviewer::ParseVehicleParticleRandomBirthStateOverrides(
                "84:0xd4d2a75b,84:0x262eff1d") ||
        foreverviewer::ParseVehicleParticleRandomBirthStateOverrides(
                "85:0xd4d2a75b,84:0x262eff1d")) {
        std::cerr << "sparse particle birth-state parser is wrong\n";
        return 1;
    }
    auto completedOverrides = *overrides;
    foreverviewer::CompleteAdjacentVehicleParticleRandomBirthBoundary(
            83u, completedOverrides);
    if (completedOverrides.size() != 7u ||
        completedOverrides.front() !=
                std::pair<std::uint64_t, std::uint32_t>(
                        83u, 0xcfa6b9b1u)) {
        std::cerr << "adjacent native particle birth was not recovered\n";
        return 1;
    }
    std::uint32_t recovered = completedOverrides.front().second;
    for (std::uint64_t call = 0u;
         call < foreverviewer::NativeVehicleParticleRandomCallsPerBirth;
         ++call) {
        foreverviewer::NativeVehicleParticleRandomAdvance(recovered);
    }
    if (recovered != completedOverrides[1].second) {
        std::cerr << "recovered particle boundary lost its ten-call edge\n";
        return 1;
    }
    auto nonAdjacentOverrides = *overrides;
    foreverviewer::CompleteAdjacentVehicleParticleRandomBirthBoundary(
            82u, nonAdjacentOverrides);
    if (nonAdjacentOverrides != *overrides) {
        std::cerr << "particle runtime guessed across an unobserved gap\n";
        return 1;
    }
    state = 0x12345678u;
    foreverviewer::SynchronizeVehicleParticleRandomStateBeforeBirth(
            state, *birthStates, {}, 1u, 0u, 1u);
    if (state != 0xd4d2a75bu) {
        std::cerr << "captured particle birth state was not applied\n";
        return 1;
    }
    // An explicit seed/checkpoint is only the fallback stream. A captured
    // per-birth boundary is the later, more precise native observation.
    state = 0x12345678u;
    foreverviewer::SynchronizeVehicleParticleRandomStateBeforeBirth(
            state, *birthStates, {}, 0u, 0u, 0u);
    if (state != 0x8ec788b1u) {
        std::cerr << "captured first birth did not override the seed stream\n";
        return 1;
    }
    foreverviewer::NativeVehicleParticleRandomAdvance(state);
    const std::uint32_t liveState = state;
    foreverviewer::SynchronizeVehicleParticleRandomStateBeforeBirth(
            state, *birthStates, {}, 3u, 0u, 3u);
    if (state != liveState) {
        std::cerr << "particle state fallback discarded the live stream\n";
        return 1;
    }
    for (std::uint32_t call = 0u; call < 10u; ++call) {
        foreverviewer::NativeVehicleParticleRandomAdvance(state);
    }
    if (state != 0x8f3fdfb2u) {
        std::cerr << "captured random prefix became a particle birth frontier\n";
        return 1;
    }
    foreverviewer::SynchronizeVehicleParticleRandomStateBeforeBirth(
            state, *birthStates, *overrides, 84u, 0u, 84u);
    if (state != 0xd4d2a75bu) {
        std::cerr << "sparse particle birth state was not applied\n";
        return 1;
    }
    const auto groupedBirthStates =
            foreverviewer::ParseVehicleParticleRandomBirthStates(
                    "0:0x8ec788b1,1:0xd4d2a75b,0:0x7ab0f7ed");
    if (!groupedBirthStates.has_value() ||
        (*groupedBirthStates)[1].groupIndex != 1u) {
        std::cerr << "grouped particle birth-state parser is wrong\n";
        return 1;
    }
    const auto globalBirthStates =
            foreverviewer::ParseVehicleParticleRandomBirthStates(
                    "*:0x8ec788b1,*:0xd4d2a75b");
    if (!globalBirthStates.has_value() ||
        (*globalBirthStates)[0].groupIndex.has_value() ||
        (*globalBirthStates)[1].groupIndex.has_value()) {
        std::cerr << "explicit global particle birth stream is wrong\n";
        return 1;
    }
    state = 0x12345678u;
    foreverviewer::SynchronizeVehicleParticleRandomStateBeforeBirth(
            state, *globalBirthStates, {}, 1u, 7u, 12u);
    if (state != 0xd4d2a75bu) {
        std::cerr << "global particle birth order lost its captured state\n";
        return 1;
    }
    const auto emitterBirthStates =
            foreverviewer::ParseVehicleParticleRandomBirthStates(
                    "1/0:0x8ec788b1,1/1:0xd4d2a75b,1/0:0x7ab0f7ed");
    if (!emitterBirthStates.has_value() ||
        (*emitterBirthStates)[1].groupIndex != 1u ||
        (*emitterBirthStates)[1].emitterIndex != 1u ||
        foreverviewer::ParseVehicleParticleRandomBirthStates(
                "1/:0x8ec788b1")) {
        std::cerr << "emitter-grouped particle state parser is wrong\n";
        return 1;
    }
    state = 0x12345678u;
    foreverviewer::SynchronizeVehicleParticleRandomStateBeforeBirth(
            state, *groupedBirthStates, {}, 1u, 0u, 0u);
    if (state != 0x8ec788b1u) {
        std::cerr << "native particle group lost its ordinal birth state\n";
        return 1;
    }
    foreverviewer::SynchronizeVehicleParticleRandomStateBeforeBirth(
            state, *groupedBirthStates, {}, 0u, 1u, 0u);
    if (state != 0xd4d2a75bu) {
        std::cerr << "matching native particle group lost its birth state\n";
        return 1;
    }
    foreverviewer::SynchronizeVehicleParticleRandomStateBeforeBirth(
            state, *groupedBirthStates, {}, 1u, 0u, 1u);
    if (state != 0x7ab0f7edu) {
        std::cerr << "native particle group ordinal drifted\n";
        return 1;
    }
    state = 0x12345678u;
    foreverviewer::SynchronizeVehicleParticleRandomStateBeforeBirth(
            state, *emitterBirthStates, {}, 0u, 1u, 0u, 0u, 1u);
    if (state != 0x7ab0f7edu) {
        std::cerr << "native particle emitter ordinal drifted\n";
        return 1;
    }
    const auto mixedBirthStates =
            foreverviewer::ParseVehicleParticleRandomBirthStates(
                    "1/1:0x8ec788b1,1/0:0xd4d2a75b,"
                    "0:0x7ab0f7ed,1/1:0x0d72b217,"
                    "0:0x6d2b79f5");
    if (!mixedBirthStates.has_value()) {
        std::cerr << "mixed native particle stream did not parse\n";
        return 1;
    }
    std::uint64_t fallbackOrdinal = 0u;
    state = 0x12345678u;
    if (!foreverviewer::SynchronizeVehicleParticleRandomStateBeforeBirth(
                state, *mixedBirthStates, {}, 0u, 1u, fallbackOrdinal,
                1u, 0u) || state != 0x8ec788b1u || fallbackOrdinal != 0u) {
        std::cerr << "exact emitter boundary lost ownership\n";
        return 1;
    }
    if (foreverviewer::SynchronizeVehicleParticleRandomStateBeforeBirth(
                state, *mixedBirthStates, {}, 1u, 0u, fallbackOrdinal,
                0u, 0u) || state != 0x7ab0f7edu) {
        std::cerr << "group fallback did not start at its own ordinal\n";
        return 1;
    }
    ++fallbackOrdinal;
    if (foreverviewer::SynchronizeVehicleParticleRandomStateBeforeBirth(
                state, *mixedBirthStates, {}, 2u, 0u, fallbackOrdinal,
                0u, 1u) || state != 0x6d2b79f5u) {
        std::cerr << "group fallback ordinal drifted after emitter boundary\n";
        return 1;
    }
    if (!foreverviewer::SynchronizeVehicleParticleRandomStateBeforeBirth(
                state, *mixedBirthStates, {}, 3u, 1u, fallbackOrdinal,
                1u, 1u) || state != 0x0d72b217u) {
        std::cerr << "later emitter boundary lost its emitter ordinal\n";
        return 1;
    }
    return 0;
}
