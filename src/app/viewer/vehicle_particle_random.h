#pragma once

#include "engine/core/native_float.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace foreverviewer {

struct VehicleParticleRandomBirthState {
    // GroupEmitOnePart entry, after any mode-3 splash generation prefix.
    std::optional<std::uint32_t> groupIndex;
    std::optional<std::uint32_t> emitterIndex;
    std::uint32_t state = 0u;
};

inline constexpr std::uint64_t NativeVehicleParticleRandomCallsPerBirth = 10u;

inline std::uint32_t NativeVehicleParticleRandomAdvance(
        std::uint32_t &state) {
    state = state * 214013u + 2531011u;
    return (state >> 16u) & 0x7fffu;
}

inline void NativeVehicleParticleRandomRetreat(std::uint32_t &state) {
    constexpr std::uint32_t inverse = 0xb9b33155u;
    static_assert(inverse * 214013u == 1u);
    state = (state - 2531011u) * inverse;
}

inline float NativeVehicleParticleRandomUnit(std::uint32_t &state) {
    return static_cast<float>(NativeVehicleParticleRandomAdvance(state)) /
            32767.0f;
}

inline float NativeVehicleParticleSplashAzimuth(
        std::uint32_t index, std::uint32_t count, float randomUnit) {
    // GenerateSplashPart (UF 0056c460): stored jitter, stored fraction,
    // multiply by widened binary32 pi, then double it at x87 PC=24.
    const float jitter = randomUnit - 0.5f;
    const float part = static_cast<float>(NativeFloat::Add(
            jitter, NativeFloat::RoundMantissa(static_cast<double>(index))));
    const float fraction = static_cast<float>(NativeFloat::Divide(
            part, NativeFloat::RoundMantissa(static_cast<double>(count))));
    const double angle = NativeFloat::Multiply(fraction, 3.1415927410125732421875);
    return static_cast<float>(NativeFloat::Add(angle, angle));
}

inline float NativeVehicleParticleSplashElevation(float degrees) {
    return static_cast<float>(NativeFloat::Multiply(
            NativeFloat::Divide(degrees, 180.0), 3.1415927410125732421875));
}

template <typename RandomUnit>
std::array<float, 3> NativeVehicleParticleSplashMomentum(
        const std::array<float, 3> &sourceVelocity,
        const std::array<float, 3> &splashVelocity,
        float minimum, float maximum, RandomUnit randomUnit) {
    const float verticalSpeed = std::fabs(sourceVelocity[1]);
    float x = 0.0f;
    float z = 0.0f;
    if (verticalSpeed > 0.01f) {
        const float inverse = 1.0f / verticalSpeed;
        x = sourceVelocity[0] * inverse;
        z = sourceVelocity[2] * inverse;
    }
    // GroupEmitParticles consumes RandReal even when the horizontal
    // direction was cleared by the near-zero vertical-speed guard.
    const float fraction = randomUnit();
    const float scale = (maximum - minimum) * fraction + minimum;
    const float squared = static_cast<float>(NativeFloat::Add(
            NativeFloat::Add(NativeFloat::Multiply(splashVelocity[1], splashVelocity[1]),
                    NativeFloat::Multiply(splashVelocity[0], splashVelocity[0])),
            NativeFloat::Multiply(splashVelocity[2], splashVelocity[2])));
    const float speed = static_cast<float>(std::sqrt(static_cast<double>(squared)));
    const float momentum = speed * scale;
    return {x * momentum, 0.0f * momentum, z * momentum};
}

inline std::uint32_t NativeVehicleParticleRandomRewind(
        std::uint32_t state, std::uint64_t callCount) {
    // 214013 is odd, so it has this multiplicative inverse modulo 2^32.
    std::uint32_t baseMultiplier = 0xb9b33155u;
    std::uint32_t baseIncrement =
            0u - baseMultiplier * 2531011u;
    std::uint32_t multiplier = 1u;
    std::uint32_t increment = 0u;
    while (callCount != 0u) {
        if ((callCount & 1u) != 0u) {
            increment = baseMultiplier * increment + baseIncrement;
            multiplier = baseMultiplier * multiplier;
        }
        baseIncrement = baseMultiplier * baseIncrement + baseIncrement;
        baseMultiplier *= baseMultiplier;
        callCount >>= 1u;
    }
    return multiplier * state + increment;
}

inline std::optional<std::uint32_t> ParseVehicleParticleRandomState(
        const std::string &value) {
    if (value.size() != 10u || value[0] != '0' || value[1] != 'x') {
        return std::nullopt;
    }
    std::uint32_t result = 0u;
    for (std::size_t index = 2u; index < value.size(); ++index) {
        const char digit = value[index];
        std::uint32_t nibble = 0u;
        if (digit >= '0' && digit <= '9') {
            nibble = static_cast<std::uint32_t>(digit - '0');
        } else if (digit >= 'a' && digit <= 'f') {
            nibble = static_cast<std::uint32_t>(digit - 'a' + 10);
        } else {
            return std::nullopt;
        }
        result = (result << 4u) | nibble;
    }
    return result;
}

inline std::optional<std::uint32_t> ParseVehicleParticleRandomCheckpoint(
        const std::string &value) {
    const std::size_t separator = value.find(':');
    if (separator == std::string::npos || separator == 0u ||
        separator + 1u >= value.size()) {
        return std::nullopt;
    }
    std::uint64_t callCount = 0u;
    for (std::size_t index = 0u; index < separator; ++index) {
        const char digit = value[index];
        if (digit < '0' || digit > '9') return std::nullopt;
        const std::uint64_t component =
                static_cast<std::uint64_t>(digit - '0');
        if (callCount >
            (std::numeric_limits<std::uint64_t>::max() - component) / 10u) {
            return std::nullopt;
        }
        callCount = callCount * 10u + component;
    }
    const auto state = ParseVehicleParticleRandomState(
            value.substr(separator + 1u));
    if (!state.has_value()) return std::nullopt;
    return NativeVehicleParticleRandomRewind(*state, callCount);
}

inline std::optional<std::uint32_t> ResolveVehicleParticleRandomState(
        const std::optional<std::uint32_t> &explicitState,
        const char *capturedEnvironmentState,
        const char *capturedEnvironmentCheckpoint = nullptr) {
    if (explicitState.has_value()) return explicitState;
    if (capturedEnvironmentState != nullptr) {
        return ParseVehicleParticleRandomState(capturedEnvironmentState);
    }
    if (capturedEnvironmentCheckpoint == nullptr) return std::nullopt;
    return ParseVehicleParticleRandomCheckpoint(
            capturedEnvironmentCheckpoint);
}

inline std::optional<std::vector<VehicleParticleRandomBirthState>>
ParseVehicleParticleRandomBirthStates(const std::string &value) {
    if (value.empty()) return std::nullopt;
    std::vector<VehicleParticleRandomBirthState> states;
    std::size_t offset = 0u;
    while (offset < value.size()) {
        const std::size_t separator = value.find(',', offset);
        const std::size_t end = separator == std::string::npos
                ? value.size() : separator;
        const std::size_t groupSeparator = value.find(':', offset);
        std::optional<std::uint32_t> groupIndex;
        std::optional<std::uint32_t> emitterIndex;
        std::size_t stateOffset = offset;
        if (groupSeparator != std::string::npos && groupSeparator < end) {
            if (groupSeparator == offset) return std::nullopt;
            if (groupSeparator == offset + 1u && value[offset] == '*') {
                // Lightweight native hooks observe one opaque particle-group
                // object per emitter. Their only stable identity is the
                // contiguous global birth order, not the object address.
                stateOffset = groupSeparator + 1u;
            } else {
                const std::size_t emitterSeparator =
                        value.find('/', offset);
                const std::size_t groupEnd =
                        emitterSeparator != std::string::npos &&
                                emitterSeparator < groupSeparator
                        ? emitterSeparator : groupSeparator;
                std::uint64_t parsedGroup = 0u;
                for (std::size_t index = offset; index < groupEnd; ++index) {
                    const char digit = value[index];
                    if (digit < '0' || digit > '9') return std::nullopt;
                    parsedGroup = parsedGroup * 10u +
                            static_cast<std::uint64_t>(digit - '0');
                    if (parsedGroup >
                        std::numeric_limits<std::uint32_t>::max()) {
                        return std::nullopt;
                    }
                }
                groupIndex = static_cast<std::uint32_t>(parsedGroup);
                if (groupEnd != groupSeparator) {
                    if (groupEnd + 1u == groupSeparator) return std::nullopt;
                    std::uint64_t parsedEmitter = 0u;
                    for (std::size_t index = groupEnd + 1u;
                         index < groupSeparator; ++index) {
                        const char digit = value[index];
                        if (digit < '0' || digit > '9') return std::nullopt;
                        parsedEmitter = parsedEmitter * 10u +
                                static_cast<std::uint64_t>(digit - '0');
                        if (parsedEmitter >
                            std::numeric_limits<std::uint32_t>::max()) {
                            return std::nullopt;
                        }
                    }
                    emitterIndex =
                            static_cast<std::uint32_t>(parsedEmitter);
                }
                stateOffset = groupSeparator + 1u;
            }
        }
        const auto state = ParseVehicleParticleRandomState(
                value.substr(stateOffset, end - stateOffset));
        if (!state.has_value()) return std::nullopt;
        states.push_back({groupIndex, emitterIndex, *state});
        if (separator == std::string::npos) break;
        offset = separator + 1u;
        if (offset == value.size()) return std::nullopt;
    }
    return states;
}

inline std::optional<std::vector<std::pair<std::uint64_t, std::uint32_t>>>
ParseVehicleParticleRandomBirthStateOverrides(const std::string &value) {
    if (value.empty()) return std::nullopt;
    std::vector<std::pair<std::uint64_t, std::uint32_t>> overrides;
    std::size_t offset = 0u;
    while (offset < value.size()) {
        const std::size_t separator = value.find(',', offset);
        const std::size_t end = separator == std::string::npos
                ? value.size() : separator;
        const std::size_t colon = value.find(':', offset);
        if (colon == std::string::npos || colon >= end || colon == offset) {
            return std::nullopt;
        }
        std::uint64_t birthIndex = 0u;
        for (std::size_t index = offset; index < colon; ++index) {
            const char digit = value[index];
            if (digit < '0' || digit > '9') return std::nullopt;
            const std::uint64_t component =
                    static_cast<std::uint64_t>(digit - '0');
            if (birthIndex >
                (std::numeric_limits<std::uint64_t>::max() - component) /
                        10u) {
                return std::nullopt;
            }
            birthIndex = birthIndex * 10u + component;
        }
        const auto state = ParseVehicleParticleRandomState(
                value.substr(colon + 1u, end - colon - 1u));
        if (!state.has_value() ||
            (!overrides.empty() && birthIndex <= overrides.back().first)) {
            return std::nullopt;
        }
        overrides.emplace_back(birthIndex, *state);
        if (separator == std::string::npos) break;
        offset = separator + 1u;
        if (offset == value.size()) return std::nullopt;
    }
    return overrides;
}

inline void CompleteAdjacentVehicleParticleRandomBirthBoundary(
        std::size_t capturedBirthCount,
        std::vector<std::pair<std::uint64_t, std::uint32_t>> &overrides) {
    if (capturedBirthCount == 0u || overrides.empty() ||
        overrides.front().first != capturedBirthCount + 1u) {
        return;
    }
    overrides.insert(overrides.begin(), {
            static_cast<std::uint64_t>(capturedBirthCount),
            NativeVehicleParticleRandomRewind(
                    overrides.front().second,
                    NativeVehicleParticleRandomCallsPerBirth)});
}

inline bool SynchronizeVehicleParticleRandomStateBeforeBirth(
        std::uint32_t &state,
        const std::vector<VehicleParticleRandomBirthState> &capturedBirthStates,
        const std::vector<std::pair<std::uint64_t, std::uint32_t>> &overrides,
        std::uint64_t birthIndex, std::uint32_t groupIndex,
        std::uint64_t groupBirthIndex, std::uint32_t groupEmitterIndex = 0u,
        std::uint64_t emitterBirthIndex = 0u, bool *checkpointApplied = nullptr) {
    if (checkpointApplied) *checkpointApplied = false;
    if (birthIndex < capturedBirthStates.size()) {
        const auto &captured =
                capturedBirthStates[static_cast<std::size_t>(birthIndex)];
        if (!captured.groupIndex.has_value()) {
            state = captured.state;
            if (checkpointApplied) *checkpointApplied = true;
        }
    }
    bool matchedEmitter = false;
    std::uint64_t matchingEmitterBirthIndex = 0u;
    for (const auto &captured : capturedBirthStates) {
        if (!captured.groupIndex.has_value() ||
            !captured.emitterIndex.has_value() ||
            *captured.groupIndex != groupIndex ||
            *captured.emitterIndex != groupEmitterIndex) {
            continue;
        }
        if (matchingEmitterBirthIndex == emitterBirthIndex) {
            state = captured.state;
            if (checkpointApplied) *checkpointApplied = true;
            matchedEmitter = true;
            break;
        }
        ++matchingEmitterBirthIndex;
    }
    // Detailed traces tag each boundary with its native particle group.
    // Resolve those streams by group ordinal so a scheduler discrepancy in
    // one model cannot shift the captured identities of another model.
    if (!matchedEmitter) {
        std::uint64_t matchingGroupBirthIndex = 0u;
        for (const auto &captured : capturedBirthStates) {
            if (!captured.groupIndex.has_value() ||
                captured.emitterIndex.has_value() ||
                *captured.groupIndex != groupIndex) {
                continue;
            }
            if (matchingGroupBirthIndex == groupBirthIndex) {
                state = captured.state;
                if (checkpointApplied) *checkpointApplied = true;
                break;
            }
            ++matchingGroupBirthIndex;
        }
    }
    const auto override = std::lower_bound(
            overrides.begin(), overrides.end(), birthIndex,
            [](const auto &entry, std::uint64_t index) {
                return entry.first < index;
            });
    if (override != overrides.end() && override->first == birthIndex) {
        state = override->second;
        if (checkpointApplied) *checkpointApplied = true;
    }
    return matchedEmitter;
}

}  // namespace foreverviewer
