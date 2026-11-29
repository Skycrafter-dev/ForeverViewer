#pragma once

#include "native_render_geometry.h"

#include <algorithm>
#include <cassert>
#include <cmath>

namespace foreverviewer {

struct NativeWorldWaterRegion {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    float waterHeight = 0.0f;
    std::array<float, 2> offset{};
    std::array<float, 2> scale{};
};

namespace world_water_detail {

inline bool CellCoordIsInside(const NativeWorldWaterRegion &region,
                             const std::array<float, 2> &coordinate) {
    return coordinate[0] >= 0.0f && coordinate[0] < static_cast<double>(region.width) &&
            coordinate[1] >= 0.0f && coordinate[1] < static_cast<double>(region.height);
}

inline std::array<std::int32_t, 2> CellCoordToIndices(
        const NativeWorldWaterRegion &region, const std::array<float, 2> &coordinate) {
    using namespace render_geometry_detail;
    std::array<std::int32_t, 2> result{};
    const std::array<std::uint32_t, 2> dimensions{{region.width, region.height}};
    for (std::size_t i = 0; i < 2u; ++i) {
        const float shifted = static_cast<float>(Add(coordinate[i], -0.5));
        const double rounded = std::nearbyint(static_cast<double>(shifted));
        // FISTP produces the indefinite integer on overflow, then native clamps it to zero.
        const auto value = rounded >= -2147483648.0 && rounded < 2147483648.0 ?
                static_cast<std::int32_t>(rounded) : std::numeric_limits<std::int32_t>::min();
        result[i] = std::clamp(value, 0, static_cast<std::int32_t>(dimensions[i] - 1u));
    }
    return result;
}

} // namespace world_water_detail

// CHmsWaterRegion::DoesProjHitWater (005602c0). Requires nearest rounding,
// finite coordinates and positive grid dimensions no greater than INT32_MAX.
// CellValue reads a native four-byte occupancy entry at the supplied index.
template <typename CellValue>
bool NativeWorldProjectionHitsWater(const NativeWorldWaterRegion &region,
        const std::array<float, 6> &bounds, const std::array<float, 3> &camera,
        CellValue &&cellValue) {
    using namespace render_geometry_detail;
    using namespace world_water_detail;
    assert(region.width > 0u && region.width <= 0x7fffffffu &&
            region.height > 0u && region.height <= 0x7fffffffu);
    const float height = static_cast<float>(Add(region.waterHeight, -camera[1]));
    if (height < 0.01f) return false;
    std::array<float, 3> relativeCenter{};
    for (std::size_t axis = 0; axis < 3u; ++axis)
        relativeCenter[axis] = static_cast<float>(Add(bounds[axis], -camera[axis]));
    std::array<std::int32_t, 2> minimum{{static_cast<std::int32_t>(region.width),
            static_cast<std::int32_t>(region.height)}}, maximum{{-1, -1}};
    for (unsigned corner = 0; corner < 8u; ++corner) {
        std::array<float, 3> relative{};
        for (std::size_t axis = 0; axis < 3u; ++axis) {
            const float extent = (corner & (1u << axis)) != 0u ? -bounds[axis + 3u] : bounds[axis + 3u];
            relative[axis] = static_cast<float>(Add(extent, relativeCenter[axis]));
        }
        if (relative[1] < 0.01f) return true;
        const float factor = static_cast<float>(RoundMantissa(static_cast<double>(height) / relative[1]));
        std::array<float, 2> coordinate{};
        for (std::size_t i = 0; i < 2u; ++i) {
            const auto axis = 2u * i;
            float projected = static_cast<float>(Multiply(relative[axis], factor));
            projected = static_cast<float>(Add(camera[axis], projected));
            projected = static_cast<float>(Add(region.offset[i], projected));
            coordinate[i] = static_cast<float>(Multiply(projected, region.scale[i]));
        }
        if (!CellCoordIsInside(region, coordinate)) return true;
        const auto indices = CellCoordToIndices(region, coordinate);
        if (cellValue(static_cast<std::uint32_t>(indices[0]) +
                static_cast<std::uint32_t>(indices[1]) * region.width) != 0u) return true;
        for (std::size_t i = 0; i < 2u; ++i) {
            minimum[i] = std::min(minimum[i], indices[i]);
            maximum[i] = std::max(maximum[i], indices[i]);
        }
    }
    for (auto y = minimum[1]; y <= maximum[1]; ++y)
        for (auto x = minimum[0]; x <= maximum[0]; ++x)
            if (cellValue(static_cast<std::uint32_t>(x) +
                    static_cast<std::uint32_t>(y) * region.width) != 0u) return true;
    return false;
}

} // namespace foreverviewer
