#pragma once

#include <array>

namespace foreverviewer {

inline std::array<float, 2> NativeColorsTileUv(
        const std::array<float, 2> &projectedPosition,
        const std::array<float, 2> &spatialScale,
        const std::array<float, 2> &timeDivisor,
        float timeSeconds) {
    std::array<float, 2> result{};
    for (std::size_t axis = 0u; axis < result.size(); ++axis) {
        // ComputeParamFromInputs (0x007eb4ee) stores these intermediates
        // separately, including the reciprocal before the time product.
        const float spatial = projectedPosition[axis] * spatialScale[axis];
        const float reciprocal = 1.0f / timeDivisor[axis];
        const float temporal = timeSeconds * reciprocal;
        result[axis] = spatial + temporal;
    }
    return result;
}

}  // namespace foreverviewer
