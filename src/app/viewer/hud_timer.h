#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <string>

#include <forevervalidator/experimental/physics_sandbox_types.h>

namespace foreverviewer {

inline constexpr std::int32_t NativePublishedRaceTimerTime(
        std::int32_t racePresentationTimeMs) {
    // Race controls publish on the 10 ms simulation cadence. For negative
    // inter-tick samples, C++ division truncates toward zero, so explicitly
    // retain the preceding (more negative) presentation.
    const std::int32_t remainder = racePresentationTimeMs % 10;
    const std::int64_t published = remainder < 0
            ? static_cast<std::int64_t>(racePresentationTimeMs) -
                    (10 + remainder)
            : static_cast<std::int64_t>(racePresentationTimeMs) - remainder;
    return published < std::numeric_limits<std::int32_t>::min()
            ? racePresentationTimeMs
            : static_cast<std::int32_t>(published);
}

constexpr float NativeStadiumStartLightPhase(
        std::int32_t racePresentationTimeMs) {
    // The material consumes the same published RACE control clock as the
    // chrono. Native therefore retains the preceding color throughout each
    // inter-tick interval, including yellow from 0 through 9 ms.
    const std::int32_t publishedTime =
            NativePublishedRaceTimerTime(racePresentationTimeMs);
    if (publishedTime < -2590) return 0.0f;
    if (publishedTime < -800) return 1.0f;
    return publishedTime <= 0 ? 0.5f : 0.0f;
}

constexpr int NativeLocalRaceCountdownIndex(
        std::int32_t racePresentationTimeMs) {
    // UpdateCountDownIndex (UF 0047ac30) reads the asynchronous race adapter,
    // not the chrono's 10 ms publication. Local reset starts that adapter at
    // 1 ms and snaps race start to 2600 ms; divide that actual 2599 ms span.
    constexpr std::int64_t raceStartMs = 2600;
    constexpr std::int64_t countdownStartMs = 1;
    const std::int64_t now = racePresentationTimeMs + raceStartMs;
    if (countdownStartMs < now && now < raceStartMs) {
        return static_cast<int>(3 * (now - countdownStartMs) /
                                (raceStartMs - countdownStartMs));
    }
    if (racePresentationTimeMs >= 0 && racePresentationTimeMs < 500) return 3;
    return -1;
}

struct NativeLocalRaceCountdownCueVisual {
    int index = -1;
    float opacity = 0.0f;
};

class NativeLocalRaceCountdownCueState {
public:
    void Observe(std::int32_t racePresentationTimeMs,
                 std::int64_t interfaceTimeMs) {
        if (interfaceTimeMs < lastInterfaceTimeMs_) {
            // A new interface-clock epoch, e.g. replaying a capture history.
            activeIndex_ = -1;
        }
        const int index = NativeLocalRaceCountdownIndex(racePresentationTimeMs);
        // ControlSetVisible only calls Show on a visibility edge. A pause,
        // repeated paint, or restart within the same digit cannot rearm it.
        if (index != activeIndex_) {
            activeIndex_ = index;
            cueStartInterfaceTimeMs_ = interfaceTimeMs;
        }
        lastInterfaceTimeMs_ = interfaceTimeMs;
    }

    NativeLocalRaceCountdownCueVisual Visual(
            std::int64_t interfaceTimeMs) const {
        // 321Go.ControlStyle.Gbx, EffectSimi show keys: (0,1), (.4,1), (.5,0).
        constexpr std::int64_t visibleDurationMs = 500;
        constexpr std::int64_t fadeDurationMs = 100;
        if (activeIndex_ < 0 || interfaceTimeMs < cueStartInterfaceTimeMs_) {
            return {};
        }
        const std::int64_t elapsed =
                interfaceTimeMs - cueStartInterfaceTimeMs_;
        if (elapsed >= visibleDurationMs) return {};
        const std::int64_t fadeStart = visibleDurationMs - fadeDurationMs;
        // ApplyCurrentEffect supplies float seconds. ComputeBlendCoef uses
        // the difference of the serialized float key times in x87 precision.
        const float seconds = static_cast<float>(
                static_cast<double>(elapsed) * static_cast<double>(0.001f));
        const float blend = static_cast<float>(
                (static_cast<double>(seconds) - static_cast<double>(0.4f)) /
                (static_cast<double>(0.5f) - static_cast<double>(0.4f)));
        const float opacity = elapsed <= fadeStart ? 1.0f : 1.0f - blend;
        return {activeIndex_, opacity};
    }

    std::int64_t LastInterfaceTimeMs() const {
        return lastInterfaceTimeMs_;
    }

private:
    std::int64_t lastInterfaceTimeMs_ = 0;
    int activeIndex_ = -1;
    std::int64_t cueStartInterfaceTimeMs_ = 0;
};

inline std::string FormatRaceTime(std::uint64_t timeMs) {
    char text[32]{};
    const auto hours = static_cast<unsigned long long>(timeMs / 3600000u);
    const auto minutes = static_cast<unsigned long long>(
            (timeMs / 60000u) % 60u);
    const auto seconds = static_cast<unsigned long long>(
            (timeMs / 1000u) % 60u);
    const auto centiseconds = static_cast<unsigned long long>(
            (timeMs / 10u) % 100u);
    if (hours != 0u) {
        std::snprintf(text, sizeof(text), "%llu:%02llu:%02llu.%02llu",
                      hours, minutes, seconds, centiseconds);
    } else {
        std::snprintf(text, sizeof(text), "%llu:%02llu.%02llu",
                      minutes, seconds, centiseconds);
    }
    return text;
}

inline std::string FormatRacePresentationTime(std::int32_t timeMs) {
    // Actual solo Race mode exposes raceClock - playerStartTime to the
    // format-5 EntryRaceTime control, so the chrono is signed during the
    // prestart countdown and becomes positive after the start.
    const bool negative = timeMs < 0;
    const std::uint64_t magnitude = negative
            ? static_cast<std::uint64_t>(-
                      static_cast<std::int64_t>(timeMs))
            : static_cast<std::uint64_t>(timeMs);
    return (negative ? "-" : "") + FormatRaceTime(magnitude);
}

inline std::string FormatEntryRaceTime(
        const forevervalidator::experimental::PhysicsSandboxStateView &state,
        std::uint32_t stuntsTimeLimitMs) {
    // Native BindControls uses Race.NbRespawns with format 1 only for
    // Platform. All other modes use Race.CurrentTime with format 5; in
    // Stunts, CurrentTime is the remaining time-limit countdown.
    if (state.playMode.has_value() &&
        *state.playMode == forevervalidator::PlayMode::Platform) {
        return std::to_string(state.respawnCount);
    }
    const std::int32_t publishedTime =
            NativePublishedRaceTimerTime(state.racePresentationTimeMs);
    // GetCurrentStandardTime reads the retained player race time after
    // finishing, not the advancing presentation/interface clock.
    const bool finished = state.raceCompleted && state.raceFinishTimeMs.has_value();
    const std::uint32_t elapsedMs = finished
            ? *state.raceFinishTimeMs
            : publishedTime > 0 ? static_cast<std::uint32_t>(publishedTime) : 0u;
    if (state.playMode.has_value() &&
        *state.playMode == forevervalidator::PlayMode::Stunts) {
        return FormatRaceTime(stuntsTimeLimitMs > elapsedMs
                                       ? stuntsTimeLimitMs - elapsedMs
                                       : 0u);
    }
    if (finished) return FormatRaceTime(elapsedMs);
    return FormatRacePresentationTime(
            NativePublishedRaceTimerTime(state.racePresentationTimeMs));
}

} // namespace foreverviewer
