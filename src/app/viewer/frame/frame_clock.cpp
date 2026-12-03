#include "app/viewer/frame/frame_clock.h"

#include "app/viewer/cloud_composition.h"
#include "app/viewer/renderer_shared.h"
#include "app/viewer/scene_animation_clock.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>

namespace foreverviewer {

namespace {

const auto ProcessStartTime = std::chrono::steady_clock::now();

}  // namespace

std::chrono::steady_clock::duration ProcessUptime() {
    return std::chrono::steady_clock::now() - ProcessStartTime;
}

void FrameClock::Reset() {
    cloudOriginSeconds_ = -1.0;
    subVisualLastSeconds_ = -1.0;
    subVisualSeconds_ = 0.0;
}

FrameTimes FrameClock::Advance(std::optional<double> animationClockSeconds,
                               std::uint32_t presentationAdapterTimeMs,
                               std::uint32_t scenePrestartDurationMs) {
    FrameTimes times;
    times.presentationAdapterTimeMs = presentationAdapterTimeMs;
    times.animationClockOverride = animationClockSeconds.has_value();
    times.preciseUptimeSeconds = times.animationClockOverride
            ? *animationClockSeconds
            : std::chrono::duration<double>(ProcessUptime()).count();
    times.uptimeSeconds = static_cast<float>(times.preciseUptimeSeconds);

    if (times.animationClockOverride) {
        // CFuncPlug already advances during prestart. Keep its scene-local
        // origin separate from the race-relative clocks of other effects.
        subVisualSeconds_ = SceneAnimationElapsedSeconds(
                times.preciseUptimeSeconds, scenePrestartDurationMs);
        subVisualLastSeconds_ = times.preciseUptimeSeconds;
    } else if (subVisualLastSeconds_ < 0.0) {
        subVisualLastSeconds_ = times.preciseUptimeSeconds;
    } else {
        // TMUF feeds CFuncPlug at most 100 ms of elapsed time per frame.
        // Preserve that low-frame-rate cap while remaining smooth normally.
        subVisualSeconds_ += std::clamp(
                times.preciseUptimeSeconds - subVisualLastSeconds_, 0.0, 0.1);
        subVisualLastSeconds_ = times.preciseUptimeSeconds;
    }
    times.subVisualTimeSeconds = static_cast<float>(subVisualSeconds_);
    if (const char *forcedSubVisualTime =
                CACHED_GETENV("FOREVERVIEWER_SUBVISUAL_TIME")) {
        times.subVisualTimeSeconds = std::strtof(forcedSubVisualTime, nullptr);
    }

    // CSceneMobilClouds spaces roots by 16000, expands Stadium's active race
    // field to 8x8, and wraps every sprite child over the complete field.
    // OnRenderBefore advances the authored function along
    // (-sin(WindDir), -cos(WindDir)) before that wrapping step. Stadium Day
    // archives WindDir=0, so only Z moves in this specialization. Native's
    // weather clock is already 2.6 seconds old when race time reaches zero.
    if (times.animationClockOverride) {
        // Offline rendering ties the weather clock to race time instead of
        // the first rendered frame (it starts 2.6 s before race start).
        cloudOriginSeconds_ = 0.0;
    } else if (cloudOriginSeconds_ < 0.0) {
        // The native CFuncPlug clock resets as the race scene becomes live.
        // Start on the first actual render so resource-loading time cannot
        // advance either the weather simulation or its material function.
        cloudOriginSeconds_ = times.uptimeSeconds;
    }
    times.cloudElapsedSeconds = std::max(
            times.uptimeSeconds - static_cast<float>(cloudOriginSeconds_), 0.0f);
    // Offline, the clock is race time, negative through the countdown.
    times.cloudTimeSeconds = NativeCloudWeatherTime(times.animationClockOverride
            ? times.uptimeSeconds : times.cloudElapsedSeconds);
    // OnRenderBefore reads the current adapter, not the retained shader clock.
    times.cloudMotionTimeMs = presentationAdapterTimeMs;
    if (const char *forcedCloudTime = CACHED_GETENV("FOREVERVIEWER_CLOUD_TIME")) {
        times.cloudTimeSeconds = std::strtof(forcedCloudTime, nullptr);
        times.cloudElapsedSeconds = times.cloudTimeSeconds;
        if (std::isfinite(times.cloudTimeSeconds)) {
            times.cloudMotionTimeMs = static_cast<std::uint32_t>(std::clamp(
                    std::round(static_cast<double>(times.cloudTimeSeconds) * 1000.0),
                    0.0, static_cast<double>(UINT32_MAX)));
        }
    }
    return times;
}

}  // namespace foreverviewer
