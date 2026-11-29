#include "format/replay/replay_input_clock.h"

#include <cstdint>
#include <limits>

namespace ReplayInputClock {
namespace {

constexpr std::uint32_t ScriptedClockOffsetMs = 0xffffu;
constexpr std::uint32_t StoredTimeBaseMs = 100000u;
constexpr std::uint32_t FinishToleranceMs = 10u;

} // namespace

bool NormalizeStoredEvents(
        std::vector<ReplayInputEvent> *events,
        const ReplayInputMetadata &metadata,
        ReplayInputProvenance *provenance) {
    if (events == nullptr || provenance == nullptr) {
        return false;
    }
    *provenance = ReplayInputProvenance::Unmarked;

    bool isScriptedClock = false;
    for (const ReplayInputEvent &event : *events) {
        if (event.action == ReplayInputActionKind::RaceRunning &&
            event.timeMs % 10u == 5u) {
            isScriptedClock = true;
            break;
        }
    }
    if (!isScriptedClock) {
        return true;
    }

    const ReplayInputEvent *storedRaceRunning = nullptr;
    for (const ReplayInputEvent &event : *events) {
        if (event.action == ReplayInputActionKind::RaceRunning &&
            event.value.IsCanonicalPress()) {
            storedRaceRunning = &event;
            break;
        }
    }
    const std::uint32_t clockOffset =
            storedRaceRunning != nullptr &&
                    storedRaceRunning->timeMs >= StoredTimeBaseMs
            ? storedRaceRunning->timeMs - StoredTimeBaseMs
            : ScriptedClockOffsetMs;
    for (ReplayInputEvent &event : *events) {
        if (event.timeMs < clockOffset) {
            return false;
        }
        event.timeMs -= clockOffset;
    }

    const ReplayInputEvent *raceRunning = nullptr;
    ReplayInputEvent *finishLine = nullptr;
    for (ReplayInputEvent &event : *events) {
        if (raceRunning == nullptr &&
            event.action == ReplayInputActionKind::RaceRunning &&
            event.value.IsCanonicalPress()) {
            raceRunning = &event;
        }
        if (event.action == ReplayInputActionKind::FinishLine &&
            event.value.IsCanonicalPress()) {
            finishLine = &event;
        }
    }
    if (raceRunning != nullptr && finishLine != nullptr) {
        if (finishLine->timeMs < raceRunning->timeMs ||
            raceRunning->timeMs >
                    std::numeric_limits<std::uint32_t>::max() -
                            metadata.durationMs) {
            return false;
        }
        const std::uint32_t markerDuration =
                finishLine->timeMs - raceRunning->timeMs;
        const std::uint32_t discrepancy = markerDuration > metadata.durationMs
                ? markerDuration - metadata.durationMs
                : metadata.durationMs - markerDuration;
        if (discrepancy > FinishToleranceMs) {
            return false;
        }
        finishLine->timeMs = raceRunning->timeMs + metadata.durationMs;
    }
    *provenance = ReplayInputProvenance::Scripted;
    return true;
}

} // namespace ReplayInputClock
