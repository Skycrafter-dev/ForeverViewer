#pragma once

#include "engine/core/native_float.h"

#include <array>
#include <cmath>
#include <cstdint>

namespace foreverviewer {

inline constexpr std::uint64_t NativeVehicleParticleInitialEmissionTime =
        UINT32_MAX;

enum class NativeVehicleParticleContinuousScheduleAction {
    None,
    Reset,
    EmitImmediate,
    EmitPeriodic,
};

inline NativeVehicleParticleContinuousScheduleAction
NativeVehicleParticleContinuousSchedule(
        std::uint64_t currentTime, std::uint64_t lastEmissionTime,
        bool activationPending, std::uint64_t period) {
    // GroupEmitParticles resolves clock initialization/discontinuity before
    // its activation edge. A newly constructed type therefore consumes one
    // active update to replace the native 0xffffffff clock sentinel.
    if (currentTime <= lastEmissionTime ||
        currentTime - lastEmissionTime >= 5000u) {
        return NativeVehicleParticleContinuousScheduleAction::Reset;
    }
    if (activationPending) {
        return NativeVehicleParticleContinuousScheduleAction::EmitImmediate;
    }
    return currentTime - lastEmissionTime > period
            ? NativeVehicleParticleContinuousScheduleAction::EmitPeriodic
            : NativeVehicleParticleContinuousScheduleAction::None;
}

inline std::array<float, 3> NativeVehicleParticleContinuousPosition(
        const std::array<float, 3> &from, const std::array<float, 3> &to,
        float fraction) {
    std::array<float, 3> result{};
    for (std::size_t axis = 0; axis < result.size(); ++axis) {
        const float delta = static_cast<float>(NativeFloat::Add(to[axis], -static_cast<double>(from[axis])));
        const float step = static_cast<float>(NativeFloat::Multiply(delta, fraction));
        result[axis] = static_cast<float>(NativeFloat::Add(from[axis], step));
    }
    return result;
}

struct NativeVehicleParticleEmitterScheduleState {
    bool positionValid = true;
    bool activationPending = true;
    bool renderPreparationActive = false;
    bool hasEmitted = false;
    bool lineHeadDetached = false;
    bool distanceReactivationDeferred = false;

    bool Deactivate() {
        const bool detachLineHead = !activationPending && hasEmitted &&
                !lineHeadDetached;
        activationPending = true;
        renderPreparationActive = false;
        distanceReactivationDeferred = false;
        return detachLineHead;
    }

    bool ShouldDetachLineHead() const {
        return activationPending && hasEmitted && !lineHeadDetached;
    }

    void DetachLineHead() {
        lineHeadDetached = true;
    }

    bool DeferDistanceReactivation(bool deferReactivation) {
        if (!deferReactivation || !activationPending || !hasEmitted ||
            distanceReactivationDeferred) {
            return false;
        }
        distanceReactivationDeferred = true;
        return true;
    }

    void Emit() {
        activationPending = false;
        renderPreparationActive = true;
        hasEmitted = true;
        lineHeadDetached = false;
        distanceReactivationDeferred = false;
    }
};

inline std::uint32_t NativeVehicleParticleDistanceBirthCount(
        bool activationPending, float emitterTravel, float emissionDistance) {
    if (emissionDistance <= 0.0f) return 0u;
    if (activationPending) return 1u;
    if (emitterTravel <= 0.00001f) return 0u;
    return static_cast<std::uint32_t>(
            static_cast<double>(emitterTravel) / emissionDistance);
}

inline float NativeVehicleParticleDistanceSquared(
        const std::array<float, 3u> &previous,
        const std::array<float, 3u> &current) {
    const float x = current[0] - previous[0];
    const float y = current[1] - previous[1];
    const float z = current[2] - previous[2];
    // GroupEmitParticles (UF 00564f4d) runs with x87 PC=24, including
    // intermediates before the squared-length store: (Y*Y + X*X) + Z*Z.
    return static_cast<float>(NativeFloat::Add(
            NativeFloat::Add(NativeFloat::Multiply(y, y),
                    NativeFloat::Multiply(x, x)),
            NativeFloat::Multiply(z, z)));
}

inline bool NativeVehicleParticleMarkDistanceReached(
        const std::array<float, 3u> &previous,
        const std::array<float, 3u> &current, float emissionDistance) {
    // Mode 1 compares squared values directly; sqrt-rounding changes ties.
    const float threshold = emissionDistance * emissionDistance;
    return NativeVehicleParticleDistanceSquared(previous, current) > threshold;
}

inline float NativeVehicleParticleDistanceTravel(
        const std::array<float, 3u> &previous,
        const std::array<float, 3u> &current) {
    return static_cast<float>(std::sqrt(static_cast<double>(
            NativeVehicleParticleDistanceSquared(previous, current))));
}

inline std::array<float, 3u> NativeVehicleParticleDistanceStep(
        const std::array<float, 3u> &previous,
        const std::array<float, 3u> &current,
        float emitterTravel, float emissionDistance) {
    // GroupEmitParticles stores inverse length, normalized components, then
    // distance-scaled components as binary32 before repeatedly adding them.
    const float inverse = static_cast<float>(1.0 / emitterTravel);
    std::array<float, 3u> result{};
    for (std::size_t i = 0u; i < result.size(); ++i) {
        const float delta = current[i] - previous[i];
        const float normalized = delta * inverse;
        result[i] = normalized * emissionDistance;
    }
    return result;
}

inline std::array<float, 3u> NativeVehicleParticleDistanceAdvance(
        const std::array<float, 3u> &position,
        const std::array<float, 3u> &step) {
    return {position[0] + step[0], position[1] + step[1],
            position[2] + step[2]};
}

inline std::array<float, 3u> NativeVehicleParticleDistanceNextOrigin(
        const std::array<float, 3u> &previousOrigin,
        const std::array<float, 3u> &lastCrossing,
        std::uint32_t emittedCount) {
    // GroupEmitParticles leaves the owner position at its last generated
    // crossing and does not advance it when no crossing was generated.
    // Because crossings can overshoot the sampled emitter pose, that residual
    // distance participates in the next update.
    return emittedCount == 0u ? previousOrigin : lastCrossing;
}

inline std::uint64_t NativeVehicleParticleDistanceEmissionTime(
        std::uint64_t previousBirthTime, std::uint64_t currentTime,
        std::uint32_t emittedIndex, std::uint32_t birthCount) {
    if (birthCount == 0u || currentTime <= previousBirthTime) {
        return previousBirthTime;
    }
    return previousBirthTime +
            (currentTime - previousBirthTime) *
                    static_cast<std::uint64_t>(emittedIndex + 1u) /
                    birthCount;
}

// An active line (render kind 3) emits one more part while its render is
// prepared (GroupEmitOnePart, from 00563813): as many draws as a birth of
// its type makes.
inline std::uint32_t NativeVehicleParticleRenderPreparationRandomCallCount(
        bool active, std::uint32_t renderKind, std::uint32_t birthRandomCalls) {
    return active && renderKind == 3u ? birthRandomCalls : 0u;
}

}  // namespace foreverviewer
