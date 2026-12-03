#pragma once

// The clocks a frame reads.
//
// Live, the animation clocks run on process uptime; offline (an animation
// clock the host sets, race time in seconds) they follow it exactly, so a
// frame is the same whenever it is drawn.

#include <chrono>
#include <cstdint>
#include <optional>

namespace foreverviewer {

// Time since the process started.
std::chrono::steady_clock::duration ProcessUptime();

struct FrameTimes {
    // The scene adapter clock (race time plus the prestart), which material
    // functions and the GPU's time constants read.
    std::uint32_t presentationAdapterTimeMs = 0u;
    // Whether the host drives the animation clock (offline rendering).
    bool animationClockOverride = false;
    // The animation clock: the host's, else process uptime.
    double preciseUptimeSeconds = 0.0;
    float uptimeSeconds = 0.0f;
    // The CFuncPlug clock of animated sub-visuals.
    float subVisualTimeSeconds = 0.0f;
    // The weather clock: time since the scene became live (race time
    // offline), as it reaches the clouds' simulation and their motion.
    float cloudElapsedSeconds = 0.0f;
    float cloudTimeSeconds = 0.0f;
    std::uint32_t cloudMotionTimeMs = 0u;
};

class FrameClock {
public:
    // A new scene: the clocks start again at its first frame.
    void Reset();
    // This frame's times; advances the clocks.
    FrameTimes Advance(std::optional<double> animationClockSeconds,
                       std::uint32_t presentationAdapterTimeMs,
                       std::uint32_t scenePrestartDurationMs);

private:
    double cloudOriginSeconds_ = -1.0;
    double subVisualLastSeconds_ = -1.0;
    double subVisualSeconds_ = 0.0;
};

}  // namespace foreverviewer
