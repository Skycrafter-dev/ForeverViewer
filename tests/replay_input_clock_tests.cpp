#include <iostream>
#include <vector>

#include "format/replay/replay_input_clock.h"

namespace {

ReplayInputEvent Press(
        std::uint32_t timeMs,
        ReplayInputActionKind action) {
    return {timeMs, action,
            ReplayInputActionValue::Switch(
                    ReplayInputSwitchState::Pressed)};
}

bool Check(bool condition, const char *message) {
    if (!condition) {
        std::cerr << message << '\n';
    }
    return condition;
}

} // namespace

int main() {
    ReplayInputMetadata metadata;
    metadata.durationMs = 14850u;
    std::vector<ReplayInputEvent> events{
            Press(165535u, ReplayInputActionKind::RaceRunning),
            Press(165535u, ReplayInputActionKind::Accelerate),
            Press(180395u, ReplayInputActionKind::FinishLine),
    };
    ReplayInputProvenance provenance = ReplayInputProvenance::Unmarked;
    bool okay = Check(
            ReplayInputClock::NormalizeStoredEvents(
                    &events, metadata, &provenance),
            "native one-tick-late finish marker was rejected");
    okay &= Check(events.size() == 3u &&
                          events[0].timeMs == 100000u &&
                          events[1].timeMs == 100000u &&
                          events[2].timeMs == 114850u,
                  "stored input clock was not normalized to native base");
    okay &= Check(provenance == ReplayInputProvenance::Scripted,
                  "stored input provenance was not retained");

    std::vector<ReplayInputEvent> excessive{
            Press(165535u, ReplayInputActionKind::RaceRunning),
            Press(180396u, ReplayInputActionKind::FinishLine),
    };
    okay &= Check(
            !ReplayInputClock::NormalizeStoredEvents(
                    &excessive, metadata, &provenance),
            "finish discrepancy beyond one native tick was accepted");

    std::vector<ReplayInputEvent> ordinary{
            Press(20u, ReplayInputActionKind::Accelerate)};
    okay &= Check(
            ReplayInputClock::NormalizeStoredEvents(
                    &ordinary, metadata, &provenance) &&
                    ordinary[0].timeMs == 20u &&
                    provenance == ReplayInputProvenance::Unmarked,
            "ordinary input clock was modified");
    return okay ? 0 : 1;
}
