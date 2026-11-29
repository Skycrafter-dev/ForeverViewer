#ifndef FOREVERVIEWER_NATIVE_WORLD_SPLIT_PRELIGHT_H
#define FOREVERVIEWER_NATIVE_WORLD_SPLIT_PRELIGHT_H

#include "native_world_light_gather.h"
#include "forevervalidator/experimental/physics_sandbox.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace foreverviewer {

inline bool NativeWorldPrelightSplitRangesValid(
        std::size_t vertexCount,
        const std::vector<forevervalidator::experimental::PhysicsSandboxRenderVisualSplit> &splits) {
    return std::all_of(splits.begin(), splits.end(), [vertexCount](const auto &split) {
        return split.vertexStart <= vertexCount;
    });
}

inline std::vector<std::uint32_t> NativeWorldPrelightSplitSpotVertices(
        std::size_t vertexCount,
        const std::vector<forevervalidator::experimental::PhysicsSandboxRenderVisualSplit> &splits,
        const std::array<float, 6u> &lightBounds) {
    std::vector<std::uint32_t> result;
    if (vertexCount <= 200u || splits.size() <= 1u) {
        for (std::uint32_t index = 0u; index < vertexCount; ++index) result.push_back(index);
        return result;
    }
    // PrecalcLighting (0x560b90) uses the actual first start, not zero.
    // Nonmonotonic ranges can visit vertices more than once; keep that order.
    for (std::size_t split = 0u; split < splits.size(); ++split) {
        const auto &source = splits[split];
        const std::array<float, 6u> bounds{{
                source.boundsCenter.x, source.boundsCenter.y, source.boundsCenter.z,
                source.boundsHalfExtents.x, source.boundsHalfExtents.y, source.boundsHalfExtents.z}};
        if (!NativeWorldLightBoundsIntersect(bounds, lightBounds)) continue;
        const auto end = split + 1u < splits.size() ? splits[split + 1u].vertexStart : vertexCount;
        for (auto index = source.vertexStart; index < end; ++index) result.push_back(index);
    }
    return result;
}

} // namespace foreverviewer

#endif
