#pragma once

#include "native_render_geometry.h"

#include <array>
#include <cassert>
#include <cstdint>
#include <optional>
#include <vector>

namespace foreverviewer {

using NativeWorldCullBox = std::array<float, 6>;
// Native world planes retain the three absolute normal components.
using NativeWorldCullPlane = std::array<float, 7>;

// CHmsZoneVPacker::CellCullAndRenderObjectsIsVisible, 005530d0. Inputs
// are finite native bounds and at most 16 planes; touching is visible.
inline bool NativeWorldCellIsVisible(const std::vector<NativeWorldCullPlane> &planes,
        const NativeWorldCullBox &box, float radius, float minimumExtent,
        std::uint32_t &insidePlanes) {
    using namespace render_geometry_detail;
    assert(planes.size() <= 16u);
    std::array<float, 16> distances{};
    for (std::size_t i = 0; i < planes.size(); ++i) {
        const auto &p = planes[i];
        distances[i] = static_cast<float>(Add(Add(Add(
                Multiply(p[0], box[0]), Multiply(p[1], box[1])),
                Multiply(box[2], p[2])), p[3]));
        if (distances[i] > radius) return false;
    }
    bool sphereMask = Add(minimumExtent, minimumExtent) >= radius;
    if (!sphereMask) {
        sphereMask = true;
        for (std::size_t i = 0; i < planes.size(); ++i)
            if (distances[i] > minimumExtent) sphereMask = false;
    }
    if (sphereMask) {
        insidePlanes = 0u;
        for (std::size_t i = 0; i < planes.size(); ++i)
            if (distances[i] < -radius) insidePlanes |= 1u << i;
    } else {
        for (std::size_t i = 0; i < planes.size(); ++i) {
            const auto &p = planes[i];
            const float extent = static_cast<float>(Add(Add(
                    Multiply(p[4], box[3]), Multiply(p[5], box[4])),
                    Multiply(box[5], p[6])));
            if (extent < distances[i]) return false;
        }
        // The exact-box branch leaves the inherited mask unchanged.
    }
    return true;
}

struct NativeWorldCullCell {
    enum class Kind { Empty, Branch, Objects };
    Kind kind = Kind::Empty;
    NativeWorldCullBox bounds{};
    float radius = 0.0f;
    float minimumExtent = 0.0f;
    std::uint16_t visibilityFlags = 0;
};

struct NativeWorldCullLevel {
    std::uint32_t firstCell = 0;
    std::uint32_t rowStride = 0;
    std::uint32_t layerStride = 0;
    std::array<std::uint32_t, 3> childShifts{};
    std::array<float, 3> cellSize{};
    std::array<float, 3> cellCenterOrigin{};
    float radius = 0.0f;
    float minimumExtent = 0.0f;
};

struct NativeWorldCullScene {
    NativeWorldCullBox bounds{};
    // Native order: finest level first, root last. Empty slots and branch-only
    // sentinels are significant and must not be compacted out of the grid.
    std::vector<NativeWorldCullLevel> levels;
    std::vector<NativeWorldCullCell> cells;
    std::optional<NativeWorldCullCell> outsideCell;
    std::uint32_t packedObjectCount = 0u;
    std::optional<NativeWorldCullBox> shadowPackedBounds;
    std::optional<NativeWorldCullBox> shadowAllBounds;
};

// Visitor contract: RenderCell(index, mask), UpdateVolumes(level, parent, box),
// CopyVolumes(destination, source). levels.size() denotes the viewport's volume
// context; UINT32_MAX denotes the outside cell. Object-level culling, MIP
// selection and volume contents remain the visitor's responsibility.
template <typename Visitor>
void WalkNativeWorldCullScene(const NativeWorldCullScene &scene,
        const std::vector<NativeWorldCullPlane> &planes, std::uint16_t visibilityFilter,
        bool skipOutside, Visitor &visitor) {
    using namespace render_geometry_detail;
    using Kind = NativeWorldCullCell::Kind;
    assert(planes.size() <= 16u);
    if (scene.outsideCell && scene.outsideCell->kind == Kind::Objects && !skipOutside)
        visitor.RenderCell(UINT32_MAX, 0u);
    if (scene.cells.empty() || scene.cells.back().kind == Kind::Empty) return;
    assert(!scene.levels.empty());
    const auto viewportLevel = static_cast<std::uint32_t>(scene.levels.size());
    const auto rootLevel = viewportLevel - 1u;
    const std::uint32_t allPlanes = (1u << planes.size()) - 1u;
    auto test = [&](std::uint32_t index, const NativeWorldCullBox &box,
                    float radius, float extent, std::uint32_t &mask) {
        if (!NativeWorldCellIsVisible(planes, box, radius, extent, mask)) return false;
        if (scene.cells[index].kind == Kind::Objects) visitor.RenderCell(index, mask);
        return true;
    };
    auto recur = [&](auto &&self, std::uint32_t parent, std::array<std::uint32_t, 3> coordinate,
                     std::uint32_t inheritedMask) -> void {
        const auto levelIndex = parent - 1u;
        const auto &level = scene.levels[levelIndex];
        std::array<std::uint32_t, 3> first{}, end{};
        for (std::size_t axis = 0; axis < 3u; ++axis) {
            assert(level.childShifts[axis] < 32u);
            first[axis] = coordinate[axis] << level.childShifts[axis];
            end[axis] = (coordinate[axis] + 1u) << level.childShifts[axis];
        }
        for (auto z = first[2]; z < end[2]; ++z) {
            for (auto y = first[1]; y < end[1]; ++y) {
                for (auto x = first[0]; x < end[0]; ++x) {
                    const auto index = level.firstCell + y * level.rowStride +
                            z * level.layerStride + x;
                    assert(index < scene.cells.size());
                    const auto &cell = scene.cells[index];
                    if (cell.kind == Kind::Empty) continue;
                    if (cell.kind == Kind::Branch ||
                            (cell.visibilityFlags & visibilityFilter) == visibilityFilter) {
                        std::uint32_t mask = inheritedMask;
                        bool visible = true;
                        if (inheritedMask == allPlanes) {
                            if (cell.kind == Kind::Objects) {
                                if (cell.bounds[3] >= 0.0f)
                                    visitor.UpdateVolumes(levelIndex, parent, cell.bounds);
                                // The native fast path passes literal 1, not allPlanes.
                                visitor.RenderCell(index, 1u);
                            }
                        } else {
                            NativeWorldCullBox box = cell.bounds;
                            float radius = cell.radius, extent = cell.minimumExtent;
                            if (cell.kind == Kind::Branch || cell.bounds[3] < 0.0f) {
                                const std::array<std::uint32_t, 3> position{{x, y, z}};
                                for (std::size_t axis = 0; axis < 3u; ++axis) {
                                    box[axis] = static_cast<float>(Add(Multiply(
                                            static_cast<double>(position[axis]), level.cellSize[axis]),
                                            level.cellCenterOrigin[axis]));
                                    box[axis + 3u] = level.cellSize[axis];
                                }
                                radius = level.radius;
                                extent = level.minimumExtent;
                            }
                            visitor.UpdateVolumes(levelIndex, parent, box);
                            visible = test(index, box, radius, extent, mask);
                        }
                        if (visible && parent > 1u) self(self, parent - 1u, {{x, y, z}}, mask);
                    }
                    visitor.CopyVolumes(viewportLevel, parent);
                }
            }
        }
    };
    visitor.CopyVolumes(rootLevel, viewportLevel);
    std::uint32_t mask = 0u;
    if (test(static_cast<std::uint32_t>(scene.cells.size() - 1u), scene.bounds,
             scene.levels.back().radius, scene.levels.back().minimumExtent, mask)) {
        if (rootLevel > 0u) recur(recur, rootLevel, {{0u, 0u, 0u}}, mask);
        visitor.CopyVolumes(viewportLevel, rootLevel);
    }
}

} // namespace foreverviewer
