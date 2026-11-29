#pragma once

// Renderer::OpaqueCells: the world's opaque instances in cells of space,
// tested a cell at a time (the vehicle shadows' receivers and projectors,
// the light-from-map's candidates).

#include "app/viewer/native_vehicle_shadow.h"

#include <forevervalidator/experimental/physics_sandbox_types.h>

#include <glm/glm.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <utility>
#include <vector>

namespace foreverviewer {

using OpaqueList = std::vector<const forevervalidator::experimental::PhysicsSandboxRenderInstance *>;

// Fills `cells` for `opaque`: boxOf(position, &box) is 0 to leave the
// instance out, 1 with its world box, 2 when it has none.
template <typename Cells, typename BoxOf>
void BuildOpaqueCells(Cells &cells, const OpaqueList &opaque, std::uint64_t generation, const void *scene,
                      const BoxOf &boxOf) {
    constexpr float CellSize = 64.0f;
    std::map<std::array<std::int32_t, 3>, std::vector<std::pair<std::uint32_t, NativeShadowBox>>> byCell;
    cells.cells.clear();
    cells.members.clear();
    cells.unbounded.clear();
    for (std::size_t position = 0u; position < opaque.size(); ++position) {
        NativeShadowBox box;
        const int kind = boxOf(position, &box);
        if (kind == 0) continue;
        if (kind == 2) {
            cells.unbounded.push_back(static_cast<std::uint32_t>(position));
            continue;
        }
        byCell[{static_cast<std::int32_t>(std::floor(box.center.x / CellSize)),
                static_cast<std::int32_t>(std::floor(box.center.y / CellSize)),
                static_cast<std::int32_t>(std::floor(box.center.z / CellSize))}]
                .push_back({static_cast<std::uint32_t>(position), box});
    }
    for (const auto &[key, members] : byCell) {
        glm::dvec3 low(std::numeric_limits<double>::max()), high(std::numeric_limits<double>::lowest());
        for (const auto &[position, box] : members) {
            const glm::dvec3 half = glm::abs(glm::dvec3(box.half));
            low = glm::min(low, glm::dvec3(box.center) - half);
            high = glm::max(high, glm::dvec3(box.center) + half);
        }
        // Widened well past the binary32 rounding of center and half (and
        // of the tests' own arithmetic), so that the cell's box holds every
        // member's and rejects only where each member's test would.
        const glm::dvec3 margin = 1.0e-4 * (glm::abs(low) + glm::abs(high)) + 1.0e-3;
        typename Cells::Cell cell;
        cell.box.center = glm::vec3(0.5 * (low + high));
        cell.box.half = glm::vec3(0.5 * (high - low) + margin);
        cell.first = static_cast<std::uint32_t>(cells.members.size());
        cell.count = static_cast<std::uint32_t>(members.size());
        for (const auto &member : members) cells.members.push_back(member.first);
        cells.cells.push_back(cell);
    }
    cells.generation = generation;
    cells.scene = scene;
}

// The positions of `cells` whose cell `outside` does not reject, and the
// unbounded ones, ascending.
template <typename Cells, typename Outside>
void OpaqueCandidates(const Cells &cells, std::vector<std::uint32_t> *candidates, const Outside &outside) {
    candidates->assign(cells.unbounded.begin(), cells.unbounded.end());
    for (const auto &cell : cells.cells) {
        if (outside(cell.box)) continue;
        candidates->insert(candidates->end(), cells.members.begin() + cell.first,
                           cells.members.begin() + cell.first + cell.count);
    }
    std::sort(candidates->begin(), candidates->end());
}

}  // namespace foreverviewer
