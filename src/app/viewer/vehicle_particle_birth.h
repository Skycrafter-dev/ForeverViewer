#pragma once

#include <array>
#include <cmath>
#include <cstdint>

namespace foreverviewer {

// PartBirthParamsInit (TMUF 00563100). Zone scale belongs to SEmitParams,
// independently of its frame. Calls are sequenced: rejected sphere trials
// consume all three samples, in Z/Y/X order.
template <class RandomUnit>
std::array<float, 3> NativeVehicleParticleBirthPosition(
        std::uint32_t kind, const std::array<float, 6> &values,
        const std::array<float, 3> &emitterZone, RandomUnit randomUnit) {
    std::array<float, 3> point{};
    if (kind == 0u) return {values[0], values[1], values[2]};
    if (kind == 1u) {
        for (float &component : point) component = 2.0f * randomUnit() - 1.0f;
    } else if (kind == 2u) {
        point = {values[0], values[1], values[2]};
    } else if (kind == 3u) {
        do {
            point[2] = 2.0f * randomUnit() - 1.0f;
            point[1] = 2.0f * randomUnit() - 1.0f;
            point[0] = 2.0f * randomUnit() - 1.0f;
        } while (point[0] * point[0] + point[1] * point[1] +
                 point[2] * point[2] > 1.0f);
    } else if (kind == 4u) {
        const float angle = randomUnit() * 6.2831855f;
        point = {std::cos(angle), std::sin(angle), 0.0f};
    }
    for (std::size_t i = 0; i < point.size(); ++i)
        point[i] *= emitterZone[i] * values[i + 3];
    return point;
}

inline std::array<float, 2> NativeVehicleParticleZoneSize(
        const std::array<float, 6> &values,
        const std::array<float, 3> &emitterZone, float sizeScale) {
    return {sizeScale * (emitterZone[0] * values[3]),
            sizeScale * (emitterZone[1] * values[4])};
}

} // namespace foreverviewer
