#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace foreverviewer {

inline double SceneAnimationElapsedSeconds(
        double secondsSinceRaceStart, std::uint32_t prestartDurationMs) {
    return std::max(secondsSinceRaceStart +
                            static_cast<double>(prestartDurationMs) / 1000.0,
                    0.0);
}

struct StadiumWarpFlagTiming {
    float period = 1.0f;
    float initialPhase = 0.0f;
};

inline StadiumWarpFlagTiming StadiumWarpFlagAnimationTiming(
        std::string_view materialPath) {
    constexpr std::string_view Prefix = "StadiumWarpFlag";
    const std::size_t flag = materialPath.find(Prefix);
    if (flag == std::string_view::npos ||
        flag + Prefix.size() >= materialPath.size()) return {};
    const char letter = materialPath[flag + Prefix.size()];
    if (letter < 'A' || letter > 'X') return {};
    // The native function tree visits these authored sequences in X-to-A order.
    static constexpr std::array<float, 24> Periods{{
            15.3887997f, 8.57919979f, 10.7855997f, 14.8624001f,
            11.1215992f, 9.76639938f, 12.0960007f, 9.69919968f,
            10.4944f, 12.5439997f, 9.8448f, 10.0799999f,
            9.52000046f, 11.1552f, 14.0873594f, 8.47391987f,
            13.2831993f, 9.22274113f, 11.4753962f, 10.3269148f,
            14.1998644f, 7.97954082f, 12.4447346f, 9.33228779f,
    }};
    static constexpr std::array<float, 24> Phases{{
            0.897000015f, 0.324800014f, 0.186000004f,
            0.620999992f, 0.730000019f, 0.221000001f,
            0.931999981f, 0.633000016f, 0.828999996f,
            0.129999995f, 0.377999991f, 0.0f, 0.0f,
            0.578000009f, 0.966000021f, 0.692200005f,
            0.209999993f, 0.762000024f, 0.472600013f,
            0.625310004f, 0.1087f, 0.587800026f,
            0.968540013f, 0.792400002f,
    }};
    const std::size_t timing = static_cast<std::size_t>('X' - letter);
    return {Periods[timing], Phases[timing]};
}

}  // namespace foreverviewer
