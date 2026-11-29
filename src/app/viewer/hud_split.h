#pragma once

#include <algorithm>
#include <cstdint>
#include <limits>
#include <optional>
#include <vector>

namespace foreverviewer {

struct RaceHudComparison {
    std::uint32_t raceTimeMs = UINT32_MAX;
    std::vector<std::uint32_t> checkpointTimesMs;

    std::uint32_t TimeAtCheckpoint(std::uint32_t index) const {
        // CGameCtnGhost::GetCheckpointTime falls back to the ghost's race time.
        return index < checkpointTimesMs.size()
                ? checkpointTimesMs[index] : raceTimeMs;
    }
};

inline std::optional<std::int32_t> RaceHudCheckpointDelta(
        std::uint32_t timeMs,
        const std::optional<RaceHudComparison> &comparison,
        std::uint32_t checkpointEventCount) {
    if (!comparison || checkpointEventCount == 0u) return std::nullopt;
    const std::uint32_t raw =
            timeMs - comparison->TimeAtCheckpoint(checkpointEventCount - 1u);
    const std::int32_t delta = static_cast<std::int32_t>(
            raw <= static_cast<std::uint32_t>(std::numeric_limits<std::int32_t>::max())
                    ? static_cast<std::int64_t>(raw)
                    : static_cast<std::int64_t>(raw) - 0x100000000ll);
    // DisplayCheckPointInfo uses signed -1 as its empty-entry sentinel.
    return delta == -1 ? std::nullopt : std::optional<std::int32_t>(delta);
}

inline const char *RaceHudCheckpointDeltaColor(std::int32_t delta) {
    return delta > 0 ? "$d00" : "$00d";
}

struct RaceHudSplitState {
    std::optional<std::uint32_t> timeMs;
    std::optional<std::int32_t> deltaMs;
    std::uint64_t observedAtMs = 0u;
    bool isFinish = false;

    bool ObserveCheckpoint(
            std::uint32_t eventCount,
            std::optional<std::uint32_t> checkpointTimeMs,
            std::uint64_t interfaceTimeMs) {
        const bool reached = eventCount > observedCheckpointEventCount_;
        observedCheckpointEventCount_ = eventCount;
        if (!reached) return false;
        timeMs = checkpointTimeMs.value_or(
                static_cast<std::uint32_t>(std::min<std::uint64_t>(
                        interfaceTimeMs,
                        std::numeric_limits<std::uint32_t>::max())));
        observedAtMs = interfaceTimeMs;
        isFinish = false;
        return true;
    }

    void ClearOnPlayerReset() {
        timeMs.reset();
        deltaMs.reset();
        observedAtMs = 0u;
        isFinish = false;
    }

private:
    std::uint32_t observedCheckpointEventCount_ = 0u;
};

} // namespace foreverviewer
