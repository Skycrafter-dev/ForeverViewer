#pragma once

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

namespace foreverviewer {

using CapturePresentationPause = std::pair<std::uint64_t, std::size_t>;

inline std::optional<CapturePresentationPause> ParseCapturePresentationPause(
        std::string_view value) {
    const auto separator = value.find(':');
    if (separator == std::string_view::npos) return std::nullopt;
    CapturePresentationPause result;
    const char *begin = value.data();
    const char *middle = begin + separator;
    const char *end = begin + value.size();
    const auto time = std::from_chars(begin, middle, result.first);
    const auto index = std::from_chars(middle + 1, end, result.second);
    if (time.ec != std::errc{} || time.ptr != middle ||
        index.ec != std::errc{} || index.ptr != end) {
        return std::nullopt;
    }
    return result;
}

inline bool CapturePresentationPausesMatchHistory(
        const std::vector<CapturePresentationPause> &pauses,
        const std::vector<std::uint64_t> &presentations) {
    if (!std::is_sorted(pauses.begin(), pauses.end()) ||
        std::adjacent_find(pauses.begin(), pauses.end()) != pauses.end() ||
        !std::is_sorted(presentations.begin(), presentations.end())) return false;
    for (const auto &pause : pauses) {
        const auto range = std::equal_range(
                presentations.begin(), presentations.end(), pause.first);
        if (pause.second >= static_cast<std::size_t>(range.second - range.first)) {
            return false;
        }
    }
    return true;
}

inline bool CapturePresentationIsPaused(
        const std::vector<CapturePresentationPause> &pauses,
        std::uint64_t timeMs, std::size_t presentationIndex) {
    return std::binary_search(pauses.begin(), pauses.end(),
                             CapturePresentationPause{timeMs, presentationIndex});
}

constexpr float CapturePresentationVehicleBlend(bool paused) {
    return paused ? 0.0f : 1.0f;
}

inline bool CapturePresentationFrameDeltasMatchHistory(
        const std::vector<std::pair<std::uint64_t, float>> &deltas,
        const std::vector<std::uint64_t> &presentations,
        std::uint64_t targetTimeMs) {
    if (deltas.empty()) return true;
    if (deltas.size() != presentations.size() ||
        presentations.back() != targetTimeMs) return false;
    for (std::size_t index = 0u; index < deltas.size(); ++index) {
        if (deltas[index].first != presentations[index] ||
            !std::isfinite(deltas[index].second) ||
            deltas[index].second < 0.0f) return false;
    }
    return true;
}

using CapturePresentationVehicleStateClock =
        std::pair<std::uint64_t, std::uint64_t>;

inline std::optional<CapturePresentationVehicleStateClock>
ParseCapturePresentationVehicleStateClock(std::string_view value) {
    const auto separator = value.find(':');
    if (separator == std::string_view::npos) return std::nullopt;
    CapturePresentationVehicleStateClock result;
    const char *begin = value.data();
    const char *middle = begin + separator;
    const char *end = begin + value.size();
    const auto race = std::from_chars(begin, middle, result.first);
    const auto state = std::from_chars(middle + 1, end, result.second);
    if (race.ec != std::errc{} || race.ptr != middle ||
        state.ec != std::errc{} || state.ptr != end) return std::nullopt;
    return result;
}

inline bool CapturePresentationVehicleStateClocksMatchHistory(
        const std::vector<CapturePresentationVehicleStateClock> &clocks,
        const std::vector<std::uint64_t> &presentations,
        std::uint64_t targetTimeMs) {
    if (clocks.empty()) return true;
    if (clocks.size() != presentations.size() ||
        presentations.back() != targetTimeMs ||
        !std::is_sorted(presentations.begin(), presentations.end())) return false;
    for (std::size_t index = 0u; index < clocks.size(); ++index) {
        if (clocks[index].first != presentations[index] ||
            (index != 0u && clocks[index].second < clocks[index - 1u].second)) {
            return false;
        }
    }
    return true;
}

struct CapturePresentationWarmupPlan {
    std::size_t drawCount = 0u;
    bool advanceFlareQueries = false;
    bool synchronizeInitialFlareQuery = true;
};

constexpr CapturePresentationWarmupPlan CapturePresentationWarmup(
        std::size_t declaredPresentations, bool targetPresentation) {
    // The requested capture is itself the last declared target paint.
    return {
        targetPresentation && declaredPresentations != 0u
                ? declaredPresentations - 1u : declaredPresentations,
        declaredPresentations != 0u,
        false,
    };
}

} // namespace foreverviewer
