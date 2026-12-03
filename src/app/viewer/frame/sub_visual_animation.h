#pragma once

// An animated sub-visual (a mesh with several frames of vertices, such as
// the Stadium Warp flags): the frame and blend weight it draws at a time on
// the CFuncPlug clock.

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace foreverviewer {

// The frame of `frames` and the blend weight toward the next one at
// `timeSeconds`, for an animation of `period` seconds starting at
// `initialPhase` (a fraction of the period).
inline void SubVisualAt(float timeSeconds, float initialPhase, float period, std::uint32_t frames,
                        std::uint32_t &frame, float &weight) {
    float phase = std::fmod(initialPhase + timeSeconds / period, 1.0f);
    if (phase < 0.0f) phase += 1.0f;
    const float framePosition = phase * static_cast<float>(frames);
    frame = std::min<std::uint32_t>(static_cast<std::uint32_t>(framePosition), frames - 1u);
    // SetSubVisualIndex stores the natural-key blend as an unsigned byte;
    // D3D then exposes that byte as a normalized stream value.
    weight = std::floor((framePosition - static_cast<float>(frame)) * 255.0f) / 255.0f;
}

}  // namespace foreverviewer
