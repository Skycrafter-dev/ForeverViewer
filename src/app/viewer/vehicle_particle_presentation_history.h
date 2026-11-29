#pragma once

#include <cmath>
#include <charconv>
#include <cstdint>
#include <istream>
#include <limits>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

namespace foreverviewer {

// All times are relative to race start. Ordinals retain paints with equal
// UI timestamps; source endpoints are physics publications, not clock phases.
struct VehicleParticlePresentationSample {
    std::uint64_t ordinal = 0;
    std::uint64_t publishTimeMs = 0;
    std::uint64_t managerTimeMs = 0;
    std::uint64_t sourceFromTimeMs = 0;
    std::uint64_t sourceToTimeMs = 0;
    float sourceBlend = 0;
    float stateBlend = 0;
    std::uint64_t geometryTimeMs = 0;
};

inline std::optional<std::vector<VehicleParticlePresentationSample>>
ReadVehicleParticlePresentationHistory(std::istream &input) {
    std::string line;
    if (!std::getline(input, line) || line != "FV_PARTICLE_HISTORY 1") return {};
    std::vector<VehicleParticlePresentationSample> result;
    while (std::getline(input, line)) {
        if (line.empty()) continue;
        std::istringstream row(line);
        VehicleParticlePresentationSample sample;
        const auto integer = [&row](std::uint64_t &value) {
            std::string word;
            if (!(row >> word)) return false;
            const auto parsed = std::from_chars(word.data(), word.data() + word.size(), value);
            return parsed.ec == std::errc{} && parsed.ptr == word.data() + word.size();
        };
        if (!integer(sample.ordinal) || !integer(sample.publishTimeMs) ||
            !integer(sample.managerTimeMs) || !integer(sample.sourceFromTimeMs) ||
            !integer(sample.sourceToTimeMs) || !(row >> sample.sourceBlend >> sample.stateBlend) ||
            !integer(sample.geometryTimeMs)) return {};
        row >> std::ws;
        if (!row.eof() || sample.ordinal != result.size() ||
            !std::isfinite(sample.sourceBlend) || sample.sourceBlend < 0 ||
            sample.sourceBlend > 1 ||
            !std::isfinite(sample.stateBlend) || sample.stateBlend < 0 || sample.stateBlend > 1 ||
            sample.sourceFromTimeMs > sample.sourceToTimeMs ||
            sample.sourceToTimeMs > sample.publishTimeMs ||
            sample.geometryTimeMs > sample.managerTimeMs ||
            (!result.empty() &&
             (sample.publishTimeMs < result.back().publishTimeMs ||
              sample.managerTimeMs < result.back().managerTimeMs))) return {};
        result.push_back(sample);
    }
    if (result.empty()) return {};
    return result;
}

// ComputeAsyncState's non-zombie branch: exact boundaries select the current
// AfterContacts state, rather than wrapping to blend zero.
inline float NativeVehicleParticleAsyncBlend(
        std::uint64_t managerTimeMs, std::uint32_t periodMs = 10u) {
    if (periodMs == 0u || managerTimeMs % periodMs == 0u) return 1.0f;
    return static_cast<float>(managerTimeMs % periodMs) /
            static_cast<float>(periodMs);
}

inline std::uint64_t VehicleParticleManagerRaceTime(
        double presentedClockMs, std::uint32_t prestartMs) {
    const double race = presentedClockMs - static_cast<double>(prestartMs);
    if (!(race > 0.0)) return 0u;
    if (race >= static_cast<double>(std::numeric_limits<std::uint64_t>::max()))
        return std::numeric_limits<std::uint64_t>::max();
    return static_cast<std::uint64_t>(race);
}

} // namespace foreverviewer
