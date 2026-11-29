#pragma once

#include "native_world_visibility.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <map>

namespace foreverviewer {

using NativeWorldGridKey = std::array<std::uint32_t, 4>;
using NativeWorldGridBox = std::array<float, 6>;

// GmLooseOctree's bounds and masks are registration state, not a bottom-up
// reduction of the final objects and lights.
class NativeWorldGridBounds {
public:
    struct Cell {
        bool objects = false;
        std::uint32_t physicalCount = 0;
        NativeWorldGridBox bounds{{0.0f, 0.0f, 0.0f, -1.0f, -1.0f, -1.0f}};
        float radius = 0.0f;
        float minimumExtent = 0.0f;
        std::uint16_t visibilityFlags = 0u;
        NativeWorldGridBox lightBounds{{0.0f, 0.0f, 0.0f, -1.0f, -1.0f, -1.0f}};
        std::vector<std::uint32_t> ballLights;
        std::vector<std::uint32_t> spotLights;
    };

    explicit NativeWorldGridBounds(std::array<std::uint32_t, 3> levels)
        : levels_(levels), levelCount_(*std::max_element(levels.begin(), levels.end()) + 1u) {}

    const Cell *Find(const NativeWorldGridKey &key) const {
        const auto found = cells_.find(key);
        return found == cells_.end() ? nullptr : &found->second;
    }

    // AddObject 005584a0, followed by AddTreeMip in CHmsZoneVPacker::AddObject.
    void AddObject(const NativeWorldGridKey &key, const NativeWorldGridBox &box,
                   bool parentMip, std::uint16_t visibilityFlags = 0u) {
        auto &cell = Materialize(key);
        if (cell.physicalCount) {
            Union(cell.bounds, box);
        } else {
            FlagParents(key);
            cell.bounds = box;
            if (key[0] > 2u) {
                IncludeChildren(cell.bounds, key);
                IncludeChildLights(cell.lightBounds, key);
                IncludeChildVisibility(cell.visibilityFlags, key);
            }
        }
        ++cell.physicalCount;
        Changed(cell);
        UpdateParents(key, cell.bounds);
        // The second union is significant, even for a duplicate MIP record.
        // Unlike AddObject's first union, it does not propagate to parents.
        if (parentMip) {
            Union(cell.bounds, box);
            Changed(cell);
        }
        AddVisibility(key, visibilityFlags);
    }

    // AddNewSolid's empty-low-tree branch; called after all physical
    // objects of that corpus, not at the logical MIP's tree-traversal position.
    void AddDirectMip(const NativeWorldGridKey &key, const NativeWorldGridBox &box) {
        const auto *previous = Find(key);
        const bool fresh = !previous || !previous->objects;
        auto &cell = Materialize(key);
        if (fresh) {
            FlagParents(key);
            if (key[0] > 2u) {
                IncludeChildren(cell.bounds, key);
                IncludeChildLights(cell.lightBounds, key);
                IncludeChildVisibility(cell.visibilityFlags, key);
            }
        }
        Union(cell.bounds, box);
        Changed(cell);
        UpdateParents(key, cell.bounds);
    }

    // SubObject/CellDelete 00558eb0/005586b0. Surviving cells and their parents
    // retain their bounds; a deleted cell leaves a branch only with children.
    void RemoveObject(const NativeWorldGridKey &key) {
        auto found = cells_.find(key);
        assert(found != cells_.end() && found->second.objects && found->second.physicalCount);
        if (--found->second.physicalCount || !found->second.ballLights.empty() ||
            !found->second.spotLights.empty()) return;
        if (key[0] == 1u) {
            cells_.erase(found);
            return;
        }
        if (HasChildren(key)) {
            found->second = Cell{};
            return;
        }
        cells_.erase(found);
        auto parent = key;
        while (AdvanceParent(parent)) {
            auto entry = cells_.find(parent);
            if (entry != cells_.end() && entry->second.objects) break;
            if (HasChildren(parent)) break;
            if (entry != cells_.end()) cells_.erase(entry);
        }
    }

    // AddNewLight 0055e470. Light allocation can materialize an ancestor
    // before its first object; both descendant boxes and masks then matter.
    void AddLight(const NativeWorldGridKey &key, const NativeWorldGridBox &box,
                  std::uint32_t id, bool spot) {
        const auto *previous = Find(key);
        const bool fresh = !previous || !previous->objects;
        auto &cell = Materialize(key);
        if (fresh) {
            cell.lightBounds = box;
            if (key[0] > 2u) {
                IncludeChildren(cell.bounds, key);
                IncludeChildLights(cell.lightBounds, key);
                IncludeChildVisibility(cell.visibilityFlags, key);
                Changed(cell);
            }
        }
        (spot ? cell.spotLights : cell.ballLights).push_back(id);
        Union(cell.lightBounds, box);
        auto parent = key;
        while (AdvanceParent(parent)) {
            auto &ancestor = cells_[parent];
            if (ancestor.objects) Union(ancestor.lightBounds, cell.lightBounds);
        }
    }

    // RemoveLight 0055def0 uses ReplaceByLastAt, but neither deletes the
    // now-empty cell nor shrinks any light/object bounds or visibility mask.
    void RemoveLight(const NativeWorldGridKey &key, std::uint32_t id, bool spot) {
        auto found = cells_.find(key);
        assert(found != cells_.end() && found->second.objects);
        auto &lights = spot ? found->second.spotLights : found->second.ballLights;
        const auto entry = std::find(lights.begin(), lights.end(), id);
        if (entry == lights.end()) return;
        *entry = lights.back();
        lights.pop_back();
    }

    // Update 0054f5e0 and CHmsVPackerLevelBase::Init 0054d200. Branch
    // geometry uses full cell widths, not the half-widths of a tight octree.
    NativeWorldCullScene MakeCullScene(const NativeWorldGridBox &bounds) const {
        using namespace render_geometry_detail;
        NativeWorldCullScene scene;
        scene.bounds = bounds;
        std::array<std::uint32_t, 3> counts{};
        for (std::size_t axis = 0u; axis < 3u; ++axis) {
            assert(levels_[axis] < 32u);
            counts[axis] = 1u << levels_[axis];
        }
        const auto copyCell = [](const Cell &cell) {
            NativeWorldCullCell result;
            result.kind = cell.objects ? NativeWorldCullCell::Kind::Objects
                                       : NativeWorldCullCell::Kind::Branch;
            if (cell.objects) {
                result.bounds = cell.bounds;
                result.radius = cell.radius;
                result.minimumExtent = cell.minimumExtent;
                result.visibilityFlags = cell.visibilityFlags;
            }
            return result;
        };
        for (std::uint32_t index = 0u; index < levelCount_; ++index) {
            NativeWorldCullLevel level;
            level.firstCell = static_cast<std::uint32_t>(scene.cells.size());
            level.rowStride = counts[0];
            level.layerStride = counts[0] * counts[1];
            for (std::size_t axis = 0u; axis < 3u; ++axis) {
                level.childShifts[axis] = counts[axis] > 1u ? 1u : 0u;
                level.cellSize[axis] = static_cast<float>(RoundMantissa(
                        Multiply(bounds[axis + 3u], 2.0) / counts[axis]));
                const float half = static_cast<float>(Multiply(level.cellSize[axis], 0.5));
                const float minimum = static_cast<float>(Add(bounds[axis], -bounds[axis + 3u]));
                level.cellCenterOrigin[axis] = static_cast<float>(Add(half, minimum));
            }
            Cell geometry;
            std::copy(level.cellSize.begin(), level.cellSize.end(), geometry.bounds.begin() + 3u);
            Changed(geometry);
            level.radius = geometry.radius;
            level.minimumExtent = geometry.minimumExtent;
            scene.levels.push_back(level);
            for (std::uint32_t z = 0u; z < counts[2]; ++z)
                for (std::uint32_t y = 0u; y < counts[1]; ++y)
                    for (std::uint32_t x = 0u; x < counts[0]; ++x) {
                        const auto *cell = Find({{index + 2u, x, y, z}});
                        scene.cells.push_back(cell ? copyCell(*cell) : NativeWorldCullCell{});
                    }
            for (std::size_t axis = 0u; axis < 3u; ++axis)
                counts[axis] >>= level.childShifts[axis];
        }
        if (const auto *outside = Find({{1u, 0u, 0u, 0u}}))
            scene.outsideCell = copyCell(*outside);
        // ComputeBBoxPacked/All (009aca50/009aca90) use the live physical
        // count and retained outside cell, not shader-filtered visual boxes.
        // AddObject counts physical low-MIP members too; AddTreeMip does not.
        for (const auto &[key, cell] : cells_)
            if (key[0] != 1u) scene.packedObjectCount += cell.physicalCount;
        if (scene.packedObjectCount != 0u) {
            auto packed = bounds;
            for (std::size_t axis = 3u; axis < 6u; ++axis)
                packed[axis] = static_cast<float>(Multiply(packed[axis], 2.0));
            scene.shadowPackedBounds = scene.shadowAllBounds = packed;
        }
        if (scene.outsideCell && scene.outsideCell->kind == NativeWorldCullCell::Kind::Objects) {
            if (scene.shadowAllBounds) Union(*scene.shadowAllBounds, scene.outsideCell->bounds);
            else scene.shadowAllBounds = scene.outsideCell->bounds;
        }
        return scene;
    }

private:
    static void Union(NativeWorldGridBox &to, const NativeWorldGridBox &from) {
        using namespace render_geometry_detail;
        if (to[3] < 0.0f) {
            to = from;
            return;
        }
        if (from[3] < 0.0f) return;
        for (std::size_t axis = 0; axis < 3u; ++axis) {
            float low = static_cast<float>(Add(to[axis], -to[axis + 3u]));
            float high = static_cast<float>(Add(to[axis], to[axis + 3u]));
            const float otherLow = static_cast<float>(Add(from[axis], -from[axis + 3u]));
            const float otherHigh = static_cast<float>(Add(from[axis], from[axis + 3u]));
            if (low > otherLow) low = otherLow;
            if (high < otherHigh) high = otherHigh;
            const float sum = static_cast<float>(Add(low, high));
            const float difference = static_cast<float>(Add(high, -low));
            to[axis] = static_cast<float>(Multiply(sum, 0.5));
            to[axis + 3u] = static_cast<float>(Multiply(difference, 0.5));
        }
    }

    static void Changed(Cell &cell) {
        using namespace render_geometry_detail;
        const auto &b = cell.bounds;
        const float square = static_cast<float>(Add(Add(Multiply(b[4], b[4]),
                Multiply(b[3], b[3])), Multiply(b[5], b[5])));
        cell.radius = static_cast<float>(std::sqrt(static_cast<double>(square)));
        cell.minimumExtent = b[5] < b[4] ? b[5] : b[4];
        if (cell.minimumExtent >= b[3]) cell.minimumExtent = b[3];
    }

    Cell &Materialize(const NativeWorldGridKey &key) {
        auto &cell = cells_[key];
        if (!cell.objects) {
            cell = Cell{};
            cell.objects = true;
        }
        return cell;
    }

    bool AdvanceParent(NativeWorldGridKey &key) const {
        if (key[0] < 2u) return false;
        const auto level = key[0] - 2u;
        if (level + 1u >= levelCount_) return false;
        for (std::size_t axis = 0; axis < 3u; ++axis)
            key[axis + 1u] >>= levels_[axis] > level ? 1u : 0u;
        ++key[0];
        return true;
    }

    template <typename Visitor>
    void Children(const NativeWorldGridKey &key, Visitor visit) const {
        if (key[0] <= 2u) return;
        std::array<std::uint32_t, 3> first{}, end{};
        const auto childLevel = key[0] - 3u;
        for (std::size_t axis = 0; axis < 3u; ++axis) {
            const auto shift = levels_[axis] > childLevel ? 1u : 0u;
            first[axis] = key[axis + 1u] << shift;
            end[axis] = (key[axis + 1u] + 1u) << shift;
        }
        for (auto z = first[2]; z < end[2]; ++z)
            for (auto y = first[1]; y < end[1]; ++y)
                for (auto x = first[0]; x < end[0]; ++x)
                    visit(NativeWorldGridKey{{key[0] - 1u, x, y, z}});
    }

    bool HasChildren(const NativeWorldGridKey &key) const {
        bool found = false;
        Children(key, [&](const auto &child) { found = found || Find(child); });
        return found;
    }

    void IncludeChildren(NativeWorldGridBox &box, const NativeWorldGridKey &key) const {
        Children(key, [&](const auto &child) {
            const auto *cell = Find(child);
            if (!cell) return;
            if (cell->objects && cell->bounds[3] >= 0.0f) Union(box, cell->bounds);
            else IncludeChildren(box, child);
        });
    }

    // 00556150 recurses only through branch sentinels. An allocated child's
    // mask contributes even when its object box is invalid.
    void IncludeChildVisibility(std::uint16_t &mask, const NativeWorldGridKey &key) const {
        Children(key, [&](const auto &child) {
            const auto *cell = Find(child);
            if (!cell) return;
            if (cell->objects) mask |= cell->visibilityFlags;
            else IncludeChildVisibility(mask, child);
        });
    }

    void IncludeChildLights(NativeWorldGridBox &box, const NativeWorldGridKey &key) const {
        Children(key, [&](const auto &child) {
            const auto *cell = Find(child);
            if (!cell) return;
            if (cell->objects && cell->lightBounds[3] >= 0.0f) Union(box, cell->lightBounds);
            else IncludeChildLights(box, child);
        });
    }

    // CellUpdateParent_AddVisibleId 005578a0. Only the incoming bits travel
    // upward, stopping at the first allocated cell that already has them.
    void AddVisibility(NativeWorldGridKey key, std::uint16_t mask) {
        auto &cell = cells_.at(key);
        if ((cell.visibilityFlags & mask) == mask) return;
        cell.visibilityFlags |= mask;
        while (AdvanceParent(key)) {
            auto found = cells_.find(key);
            if (found == cells_.end() || !found->second.objects) continue;
            if ((found->second.visibilityFlags & mask) == mask) break;
            found->second.visibilityFlags |= mask;
        }
    }

    void FlagParents(NativeWorldGridKey key) {
        while (AdvanceParent(key)) {
            if (!cells_.try_emplace(key).second) break;
        }
    }

    void UpdateParents(NativeWorldGridKey key, const NativeWorldGridBox &box) {
        while (AdvanceParent(key)) {
            auto found = cells_.find(key);
            if (found == cells_.end() || !found->second.objects) continue;
            Union(found->second.bounds, box);
            Changed(found->second);
        }
    }

    std::array<std::uint32_t, 3> levels_;
    std::uint32_t levelCount_;
    std::map<NativeWorldGridKey, Cell> cells_;
};

} // namespace foreverviewer
