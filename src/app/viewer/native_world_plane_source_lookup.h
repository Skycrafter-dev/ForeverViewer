#pragma once

// NativeWorldPlaneSources' result for one source at a time: the walk of the
// scene's cells runs once per view, and a source asked for is visible when
// one of its registrations is found as CollectNativeWorldPlaneObjects finds
// objects (a high-detail tree of a rendered cell at its selector's active
// level, or an object of a rendered cell its bounds test keeps), else it
// keeps its registered starting value. Cheaper than the whole collection
// when few sources are asked for.

#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>
#include <vector>

#include "app/viewer/native_world_object_culling.h"

namespace foreverviewer {

class NativeWorldPlaneSourceLookup {
public:
    // Lists the registrations of `scene`'s sources (once per scene).
    void Bind(const NativeWorldPlaneCullScene &scene) {
        if (scene_ == &scene && registeredOwner_ == scene.registered.get()) return;
        scene_ = &scene;
        registeredOwner_ = scene.registered.get();
        registered_ = &NativeWorldPlaneRegisteredSources(scene, true);
        first_.assign(scene.instanceCount + 1u, 0u);
        // Every registration: objects of the cells (and the outside cell),
        // then high-detail trees.
        const auto each = [&](const auto &visitObject, const auto &visitTree) {
            for (const auto &object : scene.outside) visitObject(object, Outside);
            for (std::uint32_t cell = 0u; cell < scene.cells.size(); ++cell)
                for (const auto &object : scene.cells[cell]) visitObject(object, cell);
            for (const auto &tree : scene.highMipOutside) visitTree(tree, Outside);
            for (std::uint32_t cell = 0u; cell < scene.highMipCells.size(); ++cell)
                for (const auto &tree : scene.highMipCells[cell]) visitTree(tree, cell);
        };
        const auto count = [&](const NativeWorldPlaneCullObject &object) {
            for (const auto source : object.sourceInstanceIndices) ++first_[source + 1u];
        };
        each([&](const NativeWorldPlaneCullObject &object, std::uint32_t) { count(object); },
             [&](const NativeWorldHighMipVisual &tree, std::uint32_t) { count(tree.object); });
        for (std::size_t source = 1u; source < first_.size(); ++source) first_[source] += first_[source - 1u];
        registrations_.resize(first_.back());
        std::vector<std::uint32_t> fill(first_.begin(), first_.end() - 1);
        const auto add = [&](const NativeWorldPlaneCullObject &object, const Registration &registration) {
            for (const auto source : object.sourceInstanceIndices) registrations_[fill[source]++] = registration;
        };
        each([&](const NativeWorldPlaneCullObject &object, std::uint32_t cell) { add(object, {cell, &object, nullptr}); },
             [&](const NativeWorldHighMipVisual &tree, std::uint32_t cell) { add(tree.object, {cell, nullptr, &tree}); });
        const std::size_t slots = std::max(scene.cells.size(), scene.highMipCells.size()) + 1u;
        cellStamps_.assign(slots, 0u);
        cellMasks_.assign(slots, 0u);
        stamp_ = 0u;
    }

    // Walks the cells for a view, as CollectNativeWorldPlaneObjects does.
    // False when a cell is rendered twice with different plane masks (then
    // ask the whole collection instead).
    bool Begin(const std::array<NativeWorldCullPlane, 6> &frustumPlanes,
               const std::vector<std::uint32_t> &activeMipLevels, bool skipOutside) {
        if (++stamp_ == 0u) {
            std::fill(cellStamps_.begin(), cellStamps_.end(), 0u);
            stamp_ = 1u;
        }
        levels_ = &activeMipLevels;
        planes_.assign(frustumPlanes.begin(), frustumPlanes.end());
        stateOfMask_.fill(-1);
        states_.clear();
        struct Visitor {
            NativeWorldPlaneSourceLookup &lookup;
            bool consistent = true;
            void RenderCell(std::uint32_t index, std::uint32_t mask) {
                const std::size_t slot = index == UINT32_MAX ? 0u : index + 1u;
                if (lookup.cellStamps_[slot] == lookup.stamp_ && lookup.cellMasks_[slot] != mask) consistent = false;
                lookup.cellStamps_[slot] = lookup.stamp_;
                lookup.cellMasks_[slot] = mask;
                if (mask < lookup.stateOfMask_.size() && lookup.stateOfMask_[mask] < 0) {
                    lookup.stateOfMask_[mask] = static_cast<std::int8_t>(lookup.states_.size());
                    NativeWorldObjectCullState state;
                    state.planes = lookup.planes_;
                    state.basePlaneCount = static_cast<std::uint32_t>(lookup.planes_.size());
                    state.insidePlanes = mask;
                    lookup.states_.push_back(std::move(state));
                } else if (mask >= lookup.stateOfMask_.size()) {
                    consistent = false;
                }
            }
            void UpdateVolumes(std::uint32_t, std::uint32_t, const NativeWorldCullBox &) {}
            void CopyVolumes(std::uint32_t, std::uint32_t) {}
        } visitor{*this};
        WalkNativeWorldCullScene(scene_->grid, planes_, 0u, skipOutside, visitor);
        return visitor.consistent;
    }

    // Source `source`'s visibility for the view of the last Begin. Reads
    // only: callers may ask from several threads at once.
    NativeWorldPlaneSourceVisibility Of(std::uint32_t source) const {
        for (std::uint32_t at = first_[source]; at < first_[source + 1u]; ++at) {
            const Registration &registration = registrations_[at];
            const std::size_t slot = registration.cell == Outside ? 0u : registration.cell + 1u;
            if (cellStamps_[slot] != stamp_) continue;
            if (registration.tree != nullptr) {
                // (Trees exist only in the cells highMipCells covers.)
                if (registration.cell != Outside && registration.cell >= scene_->highMipCells.size()) continue;
                const auto &tree = *registration.tree;
                if (tree.selectorIndex < levels_->size() && tree.level == (*levels_)[tree.selectorIndex]) {
                    return NativeWorldPlaneSourceVisibility::Visible;
                }
                continue;
            }
            const NativeWorldObjectCullState &state = states_[static_cast<std::size_t>(stateOfMask_[cellMasks_[slot]])];
            if (world_object_cull_detail::ClipBounds(registration.object->bounds, registration.object->radius, state,
                                                      state.basePlaneCount)) {
                return NativeWorldPlaneSourceVisibility::Visible;
            }
        }
        return static_cast<NativeWorldPlaneSourceVisibility>((*registered_)[source]);
    }

    std::size_t Size() const { return first_.empty() ? 0u : first_.size() - 1u; }

private:
    static constexpr std::uint32_t Outside = UINT32_MAX;
    struct Registration {
        std::uint32_t cell = 0u;
        const NativeWorldPlaneCullObject *object = nullptr;
        const NativeWorldHighMipVisual *tree = nullptr;
    };
    const NativeWorldPlaneCullScene *scene_ = nullptr;
    const void *registeredOwner_ = nullptr;
    const std::vector<std::uint8_t> *registered_ = nullptr;
    std::vector<std::uint32_t> first_;
    std::vector<Registration> registrations_;
    std::vector<std::uint32_t> cellStamps_, cellMasks_;
    std::uint32_t stamp_ = 0u;
    const std::vector<std::uint32_t> *levels_ = nullptr;
    std::vector<NativeWorldCullPlane> planes_;
    std::array<std::int8_t, 64> stateOfMask_{};
    std::vector<NativeWorldObjectCullState> states_;
};

}  // namespace foreverviewer
