#ifndef FOREVERVIEWER_NATIVE_WORLD_LIGHT_GATHER_H
#define FOREVERVIEWER_NATIVE_WORLD_LIGHT_GATHER_H

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace foreverviewer {

inline std::array<float, 6u> NativeWorldSpotRegistrationBounds(
        const std::array<float, 3u> &position,
        const std::array<float, 3u> &direction, float cosine, float radius) {
    // GmBoxAligned::SetFromConeAndRadius (0x8e5410). The stored direction
    // and cosine are not normalized or clamped by this function.
    const float sine = std::sqrt(1.0f - cosine * cosine);
    std::array<float, 6u> result{};
    for (std::size_t axis = 0u; axis < 3u; ++axis) {
        const float component = direction[axis];
        const float perpendicular = std::sqrt(1.0f - component * component);
        float upper = radius;
        if (cosine >= component) {
            const float extent = perpendicular * sine + component * cosine;
            upper = (extent > 0.0f ? extent : 0.0f) * radius;
        }
        float lower = -radius;
        if (-component <= cosine) {
            const float extent = perpendicular * sine - cosine * component;
            lower = -radius * (extent > 0.0f ? extent : 0.0f);
        }
        lower = position[axis] + lower;
        upper = position[axis] + upper;
        result[axis] = (upper + lower) * 0.5f;
        result[axis + 3u] = (upper - lower) * 0.5f;
    }
    return result;
}

struct NativeWorldLightGatherLight {
    std::array<float, 3u> position{};
    std::array<float, 4u> radii{};
    std::uint32_t flags = 0u;
};

struct NativeWorldLightGatherCell {
    // Native slots distinguish empty (0), children only (1), and a cell (2).
    std::uint32_t state = 0u;
    std::array<float, 6u> lightBounds{{0.0f, 0.0f, 0.0f, -1.0f, -1.0f, -1.0f}};
    std::vector<std::uint32_t> balls;
    std::vector<std::uint32_t> spots;
};

struct NativeWorldLightGatherLevel {
    std::uint32_t offset = 0u;
    std::array<std::uint32_t, 3u> counts{{1u, 1u, 1u}};
    std::array<std::uint32_t, 3u> childShifts{};
};

struct NativeWorldLightGatherTree {
    std::vector<NativeWorldLightGatherLevel> levels;
    std::vector<NativeWorldLightGatherCell> cells;
    NativeWorldLightGatherCell overflow;
    std::vector<NativeWorldLightGatherLight> lights;
};

struct NativeWorldLightGatherResult {
    std::vector<std::uint32_t> balls;
    std::vector<std::uint32_t> spots;
};

inline void NativeUnionWorldLightBounds(std::array<float, 6u> *box,
                                       const std::array<float, 6u> &other) {
    if (!((*box)[3] >= 0.0f)) {
        *box = other;
        return;
    }
    if (!(other[3] >= 0.0f)) return;
    for (std::size_t axis = 0u; axis < 3u; ++axis) {
        float minimum = (*box)[axis] - (*box)[axis + 3u];
        float maximum = (*box)[axis] + (*box)[axis + 3u];
        const float otherMinimum = other[axis] - other[axis + 3u];
        const float otherMaximum = other[axis + 3u] + other[axis];
        if (minimum > otherMinimum) minimum = otherMinimum;
        if (maximum < otherMaximum) maximum = otherMaximum;
        (*box)[axis] = (minimum + maximum) * 0.5f;
        (*box)[axis + 3u] = (maximum - minimum) * 0.5f;
    }
}

namespace detail {

template <class Visitor>
inline void NativeVisitWorldLightChildren(
        const NativeWorldLightGatherTree &tree, std::uint32_t parentLevel,
        const std::array<std::uint32_t, 3u> &parent, const Visitor &visit) {
    const auto &level = tree.levels[parentLevel - 1u];
    std::array<std::uint32_t, 3u> first{}, end{};
    for (std::size_t axis = 0u; axis < 3u; ++axis) {
        first[axis] = parent[axis] << level.childShifts[axis];
        end[axis] = (parent[axis] + 1u) << level.childShifts[axis];
    }
    for (auto z = first[2]; z < end[2]; ++z) {
        for (auto y = first[1]; y < end[1]; ++y) {
            for (auto x = first[0]; x < end[0]; ++x) {
                const auto index = level.offset + x +
                        level.counts[0] * (y + z * level.counts[1]);
                visit(tree.cells[index], std::array<std::uint32_t, 3u>{{x, y, z}});
            }
        }
    }
}

} // namespace detail

inline std::array<float, 6u> NativeWorldChildLightBounds(
        const NativeWorldLightGatherTree &tree, std::array<float, 6u> bounds,
        std::uint32_t parentLevel, const std::array<std::uint32_t, 3u> &parent) {
    // UnionWithChildrenBBoxLight (0x55dfe0) uses a child's aggregate when
    // present, descending only through sentinels or invalid aggregates.
    const auto recurse = [&](const auto &self, std::uint32_t level,
                             const std::array<std::uint32_t, 3u> &position) -> void {
        detail::NativeVisitWorldLightChildren(tree, level, position,
                [&](const auto &cell, const auto &childPosition) {
                    if (cell.state == 0u) return;
                    if (cell.state < 2u || cell.lightBounds[3] < 0.0f) {
                        if (level > 1u) self(self, level - 1u, childPosition);
                    } else {
                        NativeUnionWorldLightBounds(&bounds, cell.lightBounds);
                    }
                });
    };
    if (parentLevel != 0u) recurse(recurse, parentLevel, parent);
    return bounds;
}

inline bool NativeWorldLightBoundsIntersect(
        const std::array<float, 6u> &left,
        const std::array<float, 6u> &right) {
    // GmBoxAligned::TestInter (0x537530), including inclusive contact
    // and unordered comparisons. Keep center/half instead of min/max.
    for (std::size_t axis = 3u; axis-- > 0u;) {
        const float distance = std::fabs(right[axis] - left[axis]);
        const float extent = right[axis + 3u] + left[axis + 3u];
        if (!(extent >= distance)) return false;
    }
    return true;
}

inline NativeWorldLightGatherResult NativeGatherWorldLights(
        const NativeWorldLightGatherTree &tree,
        const std::array<float, 6u> &queryBounds,
        std::uint32_t requiredFlags, std::uint32_t radiusChannel = 0u) {
    NativeWorldLightGatherResult result;
    if (radiusChannel >= 4u) return result;
    const auto intersects = NativeWorldLightBoundsIntersect;
    const auto append = [&](const auto &indices, auto *output) {
        for (const auto index : indices) {
            const auto &light = tree.lights[index];
            if ((light.flags & requiredFlags) != requiredFlags) continue;
            const float radius = light.radii[radiusChannel];
            const std::array<float, 6u> bounds{{
                    light.position[0], light.position[1], light.position[2],
                    radius, radius, radius}};
            // Both balls and spots use a radius cube at this stage. The
            // spot cone only bounds its octree registration/ancestor cells.
            if (intersects(queryBounds, bounds)) output->push_back(index);
        }
    };
    const auto visit = [&](const NativeWorldLightGatherCell &cell) {
        append(cell.balls, &result.balls);
        append(cell.spots, &result.spots);
    };
    const auto recurse = [&](const auto &self, std::uint32_t parentLevel,
                             const std::array<std::uint32_t, 3u> &parent) -> void {
        detail::NativeVisitWorldLightChildren(tree, parentLevel, parent,
                [&](const auto &cell, const auto &position) {
                    if (cell.state == 0u) return;
                    if (cell.state >= 2u) {
                        if (!(cell.lightBounds[3] < 0.0f) &&
                            !intersects(cell.lightBounds, queryBounds)) return;
                        visit(cell);
                    }
                    if (parentLevel > 1u) self(self, parentLevel - 1u, position);
                });
    };
    // AddInteractLightsInternal/Recur (0x55e730/0x55e2f0): overflow first,
    // then top-level lights, then parent-before-child Z/Y/X traversal.
    if (tree.overflow.state >= 2u) visit(tree.overflow);
    if (!tree.levels.empty()) {
        const auto &top = tree.cells[tree.levels.back().offset];
        if (top.state >= 2u && top.lightBounds[3] >= 0.0f) visit(top);
        if (tree.levels.size() >= 2u) {
            recurse(recurse, static_cast<std::uint32_t>(tree.levels.size() - 1u),
                    {{0u, 0u, 0u}});
        }
    }
    return result;
}

} // namespace foreverviewer

#endif
