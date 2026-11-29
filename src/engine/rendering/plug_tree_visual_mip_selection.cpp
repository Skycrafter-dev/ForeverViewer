#include "engine/rendering/plug_tree_visual_mip_selection.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>

#include "engine/core/binary32_math.h"

float PlugTreeVisualMipAlpha(float scaledDepth, float firstFarDistance) {
    // CDx9ShaderKeeper::GPU_LoadCstFloats (009b8ca0), GbxTransTreeMip.
    return std::clamp(1.0f - scaledDepth / firstFarDistance, 0.0f, 1.0f);
}

float PackedPlugTreeVisualMipMinimumDepth(
        const GmVec3 &center,
        const GmVec3 &halfExtents,
        const GmVec4 &nearPlane) {
    // AddTreeMip (005570f0) stores the authored aligned box's sphere.
    // CellAreAllMipLow (00551eb0) measures it against the near clip plane.
    const float radius = CIsqrt(halfExtents.LengthSquaredYXZ());
    const float planeDistance =
            ((center.y * nearPlane.y + nearPlane.x * center.x) +
             center.z * nearPlane.z) + nearPlane.w;
    return -planeDistance - radius;
}

std::uint32_t SelectPlugTreeVisualMipLevel(
        const std::vector<float> &levelFarDistances,
        float minimumDepth,
        float scaleZ,
        float frustumHalfHeight) {
    const std::size_t count = levelFarDistances.size();
    if (count == 0u) {
        return UINT32_MAX;
    }

    std::vector<std::uint32_t> distribution;
    float distributionStart = 0.0f;
    float inverseDistributionSpan = 0.0f;
    if (count <= 2u) {
        distribution.push_back(0u);
        distributionStart = count > 1u
                ? levelFarDistances[0]
                : std::numeric_limits<float>::max() * 0.1f;
        inverseDistributionSpan = 100000.0f;
    } else if (count == 3u) {
        distribution.push_back(1u);
        distributionStart = levelFarDistances[0];
        inverseDistributionSpan =
                1.0f / (levelFarDistances[1] - levelFarDistances[0]);
    } else {
        constexpr std::size_t MaximumDistributionSize = 5u;
        distribution.resize(MaximumDistributionSize);
        distributionStart = levelFarDistances[0];
        const float span = levelFarDistances[count - 2u] - distributionStart;
        inverseDistributionSpan = 1.0f / span;
        std::size_t level = 1u;
        for (std::size_t index = 0u;
             index < MaximumDistributionSize; ++index) {
            const float sample = distributionStart +
                    static_cast<float>(index) * span /
                            static_cast<float>(MaximumDistributionSize);
            while (level + 1u < count &&
                   levelFarDistances[level] < sample) {
                ++level;
            }
            distribution[index] = static_cast<std::uint32_t>(level);
        }
    }

    // RenderBefore (0x86b110) scales depth by half the perspective frustum
    // height before SetQualityFromMinZ applies s_ScaleZ. Ortho uses one.
    const float projectedDepth = minimumDepth * frustumHalfHeight;
    const float fraction =
            (scaleZ * projectedDepth - distributionStart) *
            inverseDistributionSpan;
    if (fraction < 0.00001f) {
        return 0u;
    }
    if (fraction > 0.9999899864196777f) {
        return static_cast<std::uint32_t>(count - 1u);
    }
    const float distributionPosition =
            static_cast<float>(distribution.size()) * fraction;
    const float centeredIndex = distributionPosition - 0.5f;
    // SetQualityFromMinZ (00551e7b) uses nearest-even FISTP, not truncation.
    const int distributionIndex = std::max(
            static_cast<int>(std::lrint(centeredIndex)), 0);
    const std::uint32_t selected = distribution[std::min<std::size_t>(
            static_cast<std::size_t>(distributionIndex),
            distribution.size() - 1u)];
    return std::min(selected, static_cast<std::uint32_t>(count - 1u));
}
