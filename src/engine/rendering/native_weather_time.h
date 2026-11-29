#pragma once

#include "engine/core/native_float.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace NativeWeatherTime {

struct State {
    std::uint32_t timer = 0, day = 0, phase = 0;
    float sample = 0.0f, daylight = 0.0f;
};

inline bool FromRemapped(float remapped, State *out) {
    using namespace NativeFloat;
    if (out == nullptr || !std::isfinite(remapped)) return false;
    constexpr float start = 0.25f, end = 0.75f, transition = 0.041666668f;
    constexpr std::uint32_t period = 86400000u;
    const double difference = Add(end, -start);
    const float edge = static_cast<float>(Multiply(transition, difference));
    const float span = static_cast<float>(Add(difference, -Add(edge, edge)));
    // JumpToTimeRemapped (00574170) tolerates both endpoint neighborhoods.
    // Reject inputs for which the original unit-step loop cannot progress.
    while (remapped < -0.001f) {
        const float next = static_cast<float>(Add(remapped, 1.0));
        if (next == remapped) return false;
        remapped = next;
    }
    while (remapped > 1.001f) {
        const float next = static_cast<float>(Add(remapped, -1.0));
        if (next == remapped) return false;
        remapped = next;
    }
    float mapped;
    if (remapped > 0.75f) {
        mapped = static_cast<float>(Add(Add(end, -edge),
                Multiply(Multiply(Add(remapped, -0.75), 4.0), edge)));
    } else if (remapped > 0.5f) {
        mapped = static_cast<float>(Add(Add(edge, start),
                Multiply(Multiply(Add(remapped, -0.5), 4.0), span)));
    } else if (remapped > 0.25f) {
        mapped = static_cast<float>(Add(Multiply(edge,
                Multiply(Add(remapped, -0.25), 4.0)), start));
    } else {
        mapped = static_cast<float>(Add(Multiply(Add(Add(start, 1.0), -end),
                Multiply(remapped, 4.0)), end));
        if (mapped > 1.0f) mapped = static_cast<float>(Add(mapped, -1.0));
    }

    State state;
    // SetNormedTime (00583c30) truncates the PC24 product to the integer
    // timer. UpdateAsync reads GetNormedTime (00571c40), not mapped directly.
    state.timer = static_cast<std::uint32_t>(Multiply(period, std::clamp(mapped, 0.0f, 1.0f)));
    const float normed = static_cast<float>(Divide(state.timer, period));
    if (normed < start || end < normed) {
        const float night = static_cast<float>(Add(Add(start, 1.0), -end));
        const float middle = static_cast<float>(Multiply(Add(end, start), 0.5));
        const bool before = middle >= normed;
        const double distance = before ? Add(Add(normed, 1.0), -end) : Add(normed, -end);
        state.daylight = before ? 0.0f : 1.0f;
        state.sample = static_cast<float>(Divide(Multiply(distance, 0.25), night));
    } else {
        state.daylight = std::clamp(static_cast<float>(Divide(
                Add(normed, -start), Add(end, -start))), 0.0f, 1.0f);
        if (transition <= state.daylight) {
            const double last = Add(1.0, -transition);
            if (state.daylight >= last) {
                state.phase = 3u;
                state.sample = static_cast<float>(Add(Multiply(Divide(
                        Add(Add(state.daylight, -1.0), transition), transition), 0.25), 0.75));
            } else {
                state.phase = 2u;
                state.day = 1u;
                state.sample = static_cast<float>(Add(Multiply(Divide(
                        Add(state.daylight, -transition), last), 0.25), 0.5));
            }
        } else {
            state.phase = 1u;
            state.sample = static_cast<float>(Add(Multiply(Divide(
                    state.daylight, transition), 0.25), 0.25));
        }
    }
    *out = state;
    return true;
}

} // namespace NativeWeatherTime
