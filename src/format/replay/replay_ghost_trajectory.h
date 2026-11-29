#ifndef REPLAY_GHOST_TRAJECTORY_H
#define REPLAY_GHOST_TRAJECTORY_H

#include <stddef.h>
#include <stdint.h>

#include <array>
#include <limits>
#include <utility>
#include <vector>

#include "engine/core/finite_values.h"
enum class ReplayGhostTrajectoryCreateResult {
    Success,
    MissingOutput,
    InvalidFixedStep,
    TimestampOutOfRange,
    NonFinitePosition,
};

struct ReplayGhostWheelState {
    std::array<float, 4> damperAbsorb{};
    std::array<float, 4> spinAngle{};
    float frontSteerAngle = 0.0f;
    float pilotHeadRotateX = 0.0f;
    float pilotHeadRotateZ = 0.0f;
    float brakeInput = 0.0f;
};

inline bool DecodeReplayGhostWheelStateAfter170806(
        const std::uint8_t *bytes,
        std::size_t size,
        ReplayGhostWheelState *out) {
    if (bytes == nullptr || out == nullptr || size < 35u) return false;
    const auto readU16 = [](const std::uint8_t *value) {
        return static_cast<std::uint16_t>(value[0]) |
               static_cast<std::uint16_t>(value[1]) << 8u;
    };
    constexpr float WheelSpinPeriod = 1608.495483398438f;
    constexpr float Pi = 3.141592741012573f;
    ReplayGhostWheelState result;
    for (std::size_t wheel = 0u; wheel < 4u; ++wheel) {
        result.spinAngle[wheel] =
                static_cast<float>(readU16(bytes + 6u + wheel * 2u)) /
                65535.0f * WheelSpinPeriod;
        result.damperAbsorb[wheel] =
                static_cast<float>(bytes[23u + wheel * 2u]) /
                        255.0f * 4.0f - 2.0f;
    }
    result.frontSteerAngle =
            static_cast<float>(bytes[22u]) / 255.0f * (2.0f * Pi) - Pi;
    result.pilotHeadRotateX =
            static_cast<float>(bytes[19u]) / 255.0f * 2.0f - 1.0f;
    result.pilotHeadRotateZ =
            static_cast<float>(bytes[20u]) / 255.0f * 2.0f - 1.0f;
    result.brakeInput = static_cast<float>(bytes[16u]) / 255.0f;
    *out = result;
    return true;
}

class ReplayGhostTrajectory {
public:
    ReplayGhostTrajectory() = default;

    static ReplayGhostTrajectoryCreateResult CreateFixedStep(
            uint32_t fixedStepMs,
            std::vector<GmVec3> positions,
            ReplayGhostTrajectory *out) {
        std::vector<GmQuat> rotations(
                positions.size(), GmQuat{1.0f, 0.0f, 0.0f, 0.0f});
        return CreateFixedStep(
                fixedStepMs, std::move(positions), std::move(rotations), out);
    }

    static ReplayGhostTrajectoryCreateResult CreateFixedStep(
            uint32_t fixedStepMs,
            std::vector<GmVec3> positions,
            std::vector<GmQuat> rotations,
            ReplayGhostTrajectory *out) {
        return CreateFixedStep(fixedStepMs, std::move(positions),
                               std::move(rotations), {}, out);
    }

    static ReplayGhostTrajectoryCreateResult CreateFixedStep(
            uint32_t fixedStepMs,
            std::vector<GmVec3> positions,
            std::vector<GmQuat> rotations,
            std::vector<ReplayGhostWheelState> wheelStates,
            ReplayGhostTrajectory *out) {
        if (out == nullptr) {
            return ReplayGhostTrajectoryCreateResult::MissingOutput;
        }
        if (rotations.size() != positions.size()) {
            return ReplayGhostTrajectoryCreateResult::NonFinitePosition;
        }
        if (!wheelStates.empty() && wheelStates.size() != positions.size()) {
            return ReplayGhostTrajectoryCreateResult::NonFinitePosition;
        }
        if (!positions.empty()) {
            if (fixedStepMs == 0u ||
                fixedStepMs > static_cast<uint32_t>(
                        std::numeric_limits<int32_t>::max())) {
                return ReplayGhostTrajectoryCreateResult::InvalidFixedStep;
            }
            const size_t lastSampleIndex = positions.size() - 1u;
            const size_t lastTimeLimit = static_cast<size_t>(
                    std::numeric_limits<int32_t>::max());
            if (lastSampleIndex > lastTimeLimit / fixedStepMs) {
                return ReplayGhostTrajectoryCreateResult::TimestampOutOfRange;
            }
            for (size_t sampleIndex = 0u;
                 sampleIndex < positions.size(); ++sampleIndex) {
                const GmVec3 &position = positions[sampleIndex];
                const GmQuat &rotation = rotations[sampleIndex];
                if (!FiniteValues::IsFinite(position) ||
                    !FiniteValues::All(rotation.w, rotation.x,
                                       rotation.y, rotation.z)) {
                    return ReplayGhostTrajectoryCreateResult::NonFinitePosition;
                }
                if (!wheelStates.empty()) {
                    const ReplayGhostWheelState &wheelState =
                            wheelStates[sampleIndex];
                    if (!FiniteValues::All(
                                wheelState.damperAbsorb[0],
                                wheelState.damperAbsorb[1],
                                wheelState.damperAbsorb[2],
                                wheelState.damperAbsorb[3],
                                wheelState.spinAngle[0],
                                wheelState.spinAngle[1],
                                wheelState.spinAngle[2],
                                wheelState.spinAngle[3],
                                wheelState.frontSteerAngle,
                                wheelState.pilotHeadRotateX,
                                wheelState.pilotHeadRotateZ,
                                wheelState.brakeInput)) {
                        return ReplayGhostTrajectoryCreateResult::NonFinitePosition;
                    }
                }
            }
        }

        ReplayGhostTrajectory trajectory;
        trajectory.fixedStepMs_ = fixedStepMs;
        trajectory.positions_ = std::move(positions);
        trajectory.rotations_ = std::move(rotations);
        trajectory.wheelStates_ = std::move(wheelStates);
        *out = std::move(trajectory);
        return ReplayGhostTrajectoryCreateResult::Success;
    }

    uint32_t FixedStepMs() const {
        return fixedStepMs_;
    }

    size_t SampleCount() const {
        return positions_.size();
    }

    bool Empty() const {
        return positions_.empty();
    }

    size_t SampleTimeMs(size_t sampleIndex) const {
        return sampleIndex * static_cast<size_t>(fixedStepMs_);
    }

    const GmVec3 &PositionAt(size_t sampleIndex) const {
        return positions_[sampleIndex];
    }

    const GmQuat &RotationAt(size_t sampleIndex) const {
        return rotations_[sampleIndex];
    }

    bool HasWheelStates() const { return !wheelStates_.empty(); }

    const ReplayGhostWheelState &WheelStateAt(size_t sampleIndex) const {
        return wheelStates_[sampleIndex];
    }

    size_t CountThrough(int32_t inclusiveTimeMs) const {
        if (inclusiveTimeMs < 0) {
            return SampleCount();
        }
        if (positions_.empty()) {
            return 0u;
        }
        const size_t samplesThroughTime =
                static_cast<size_t>(inclusiveTimeMs) / fixedStepMs_ + 1u;
        return samplesThroughTime < positions_.size()
                       ? samplesThroughTime
                       : positions_.size();
    }

private:
    uint32_t fixedStepMs_ = 0u;
    std::vector<GmVec3> positions_;
    std::vector<GmQuat> rotations_;
    std::vector<ReplayGhostWheelState> wheelStates_;
};

#endif
