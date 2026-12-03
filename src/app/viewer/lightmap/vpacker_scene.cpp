#include "app/viewer/standalone_lightmap_baker.h"

#include "app/viewer/lightmap/bake_internal.h"

namespace foreverviewer {
using namespace lightmap_bake;

std::vector<std::uint32_t> NativeVpackerPackedInstanceIndices(
        const sandbox::PhysicsSandboxRenderScene &scene) {
    const auto instances = NativeVpackerPackedInstances(
            BuildNativeVpackerCullScene(scene));
    std::vector<std::uint32_t> result(instances.begin(), instances.end());
    std::sort(result.begin(), result.end());
    return result;
}

std::vector<NativeVpackerPackedPrelightGroup> NativeVpackerPackedPrelightGroups(
        const sandbox::PhysicsSandboxRenderScene &scene) {
    std::vector<NativeVpackerPackedPrelightGroup> result;
    for (const auto &cell : BuildNativeVpackerCullScene(scene).cells) {
        for (const auto &object : cell.packed) {
            NativeVpackerPackedPrelightGroup group{
                    {object.center.x, object.center.y, object.center.z},
                    {object.halfExtents.x, object.halfExtents.y,
                     object.halfExtents.z},
                    object.sourceInstanceIndices, object.vertexCount,
                    object.packingMode, std::nullopt};
            if (object.packingLocation && object.packingIdentityRegistration) {
                NativeVpackerPackedFrame frame{*object.packingLocation,
                        std::vector<NativeVisualTransform::Pose>(object.sourceInstanceIndices.size())};
                std::vector<bool> filled(object.sourceInstanceIndices.size(), false);
                const auto inverse = NativeCameraView::Inverse(frame.location);
                bool complete = true;
                for (const auto registrationIndex : object.sourceRegistrations) {
                    const auto *registration = scene.vpackerHistory.empty() ? nullptr
                            : &scene.vpackerHistory[registrationIndex];
                    const auto &source = registration ? registration->object
                            : scene.vpackerObjects[registrationIndex];
                    const auto instanceIndex = registration && registration->sourceInstanceIndices.size() == 1u
                            ? registration->sourceInstanceIndices.front() : source.sourceInstanceIndex;
                    if ((registration && registration->sourceInstanceIndices.size() != 1u) ||
                        instanceIndex >= scene.instances.size()) {
                        complete = false;
                        break;
                    }
                    const auto &instance = scene.instances[instanceIndex];
                    const auto meshIndex = registration ? registration->meshIndex : instance.meshIndex;
                    const auto member = std::find(object.sourceInstanceIndices.begin(),
                            object.sourceInstanceIndices.end(), instanceIndex);
                    if (meshIndex >= scene.meshes.size() || meshIndex != instance.meshIndex ||
                        member == object.sourceInstanceIndices.end()) {
                        complete = false;
                        break;
                    }
                    const auto &mesh = scene.meshes[meshIndex];
                    const auto index = static_cast<std::size_t>(member - object.sourceInstanceIndices.begin());
                    if (filled[index] || mesh.sprite || mesh.hasPosition1 ||
                        mesh.vertices.size() != source.packingVertexCount) {
                        complete = false;
                        break;
                    }
                    filled[index] = true;
                    // The initial incoming source uses location slot zero,
                    // even when inverse(frame) * frame would not be identity.
                    if (registrationIndex == *object.packingIdentityRegistration) {
                        frame.sourceTransforms[index] = {{1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0}};
                    } else {
                        const auto &world = registration ? registration->worldTransform : instance.worldTransform;
                        const NativeVisualTransform::Pose pose{{
                                world.basisX.x, world.basisY.x, world.basisZ.x,
                                world.basisX.y, world.basisY.y, world.basisZ.y,
                                world.basisX.z, world.basisY.z, world.basisZ.z,
                                world.translation.x, world.translation.y, world.translation.z}};
                        frame.sourceTransforms[index] = NativeVisualTransform::Compose(pose, inverse);
                    }
                }
                if (complete && std::all_of(filled.begin(), filled.end(), [](bool value) { return value; })) {
                    group.frame = std::move(frame);
                }
            }
            result.push_back(std::move(group));
        }
    }
    return result;
}

std::vector<NativeVpackerMipRefreshCell>
BuildNativeVpackerMipRefreshCells(
        const sandbox::PhysicsSandboxRenderScene &scene) {
    struct CellState {
        NativeAlignedBox bounds;
        NativeVpackerMipRefreshCell output;
    };

    std::unordered_set<std::uint32_t> transportedMipSelectors;
    for (const auto &object : scene.vpackerObjects) {
        if (object.mipRecord && object.mipSelectorIndex != InvalidIndex) {
            transportedMipSelectors.insert(object.mipSelectorIndex);
        }
    }

    std::vector<std::optional<std::uint32_t>> registeredSelectors(
            scene.vpackerObjects.size());
    std::vector<bool> uncertainRegistrations(
            scene.vpackerObjects.size(), false);
    std::unordered_set<std::uint32_t> linkedMipSelectors;
    bool hasUncertainPhysicalRegistration = false;
    for (std::size_t index = 0u;
         index < scene.vpackerObjects.size(); ++index) {
        const auto &object = scene.vpackerObjects[index];
        if (object.mipRecord || object.incrementsPackedShadowCount) continue;
        // Physical members transport AddTree's parentMip (+0x60) directly.
        // Instance bindings remain a fallback for older synthetic tests.
        if (object.mipSelectorIndex != InvalidIndex) {
            if (object.mipSelectorIndex < scene.mipSelectors.size()) {
                registeredSelectors[index] = object.mipSelectorIndex;
                linkedMipSelectors.insert(object.mipSelectorIndex);
            } else {
                uncertainRegistrations[index] = true;
                hasUncertainPhysicalRegistration = true;
            }
            continue;
        }
        if (object.sourceInstanceIndex >= scene.instances.size()) {
            uncertainRegistrations[index] = true;
            hasUncertainPhysicalRegistration = true;
            continue;
        }
        for (const auto &binding :
             scene.instances[object.sourceInstanceIndex].mipBindings) {
            if (!transportedMipSelectors.count(binding.selectorIndex)) {
                continue;
            }
            if (registeredSelectors[index].has_value() &&
                *registeredSelectors[index] != binding.selectorIndex) {
                uncertainRegistrations[index] = true;
                registeredSelectors[index].reset();
                break;
            }
            registeredSelectors[index] = binding.selectorIndex;
        }
        if (!registeredSelectors[index].has_value() ||
            *registeredSelectors[index] >= scene.mipSelectors.size()) {
            uncertainRegistrations[index] = true;
            hasUncertainPhysicalRegistration = true;
            registeredSelectors[index].reset();
            continue;
        }
        linkedMipSelectors.insert(*registeredSelectors[index]);
    }

    std::vector<CellState> states;
    std::map<NativeVpackerCellKey, std::size_t> cellIndices;
    for (std::size_t index = 0u;
         index < scene.vpackerObjects.size(); ++index) {
        const auto &object = scene.vpackerObjects[index];
        if (object.mipRecord) {
            if (linkedMipSelectors.count(object.mipSelectorIndex)) continue;
            const bool hasExactDirectBounds =
                    object.mipSelectorIndex < scene.mipSelectors.size() &&
                    scene.mipSelectors[object.mipSelectorIndex]
                            .hasAlignedBounds;
            const NativeAlignedBox directBounds = hasExactDirectBounds
                    ? NativeAlignedBox{
                            ToVec3(scene.mipSelectors[object.mipSelectorIndex]
                                           .boundsCenter),
                            ToVec3(scene.mipSelectors[object.mipSelectorIndex]
                                           .boundsHalfExtents)}
                    : NativeVpackerObjectBounds(object);
            const NativeVpackerCellKey key =
                    NativeVpackerCellForBounds(scene, directBounds);
            const auto [entry, inserted] =
                    cellIndices.try_emplace(key, states.size());
            if (inserted) states.emplace_back();
            CellState &cell = states[entry->second];
            cell.output.key = key;
            if (hasUncertainPhysicalRegistration ||
                !object.hasAlignedBounds ||
                object.mipSelectorIndex >= scene.mipSelectors.size()) {
                cell.output.supported = false;
                continue;
            }
            const auto &selector =
                    scene.mipSelectors[object.mipSelectorIndex];
            if (!selector.hasAlignedBounds) {
                cell.output.supported = false;
                continue;
            }
            // AddNewSolid's empty-low-tree branch calls AddTreeMip directly
            // with the transformed MIP box: there is no preceding AddObject.
            cell.bounds.Include(directBounds);
            if (selector.levelFarDistances.size() < 2u) {
                cell.output.supported = false;
                continue;
            }
            cell.output.lowMipThreshold = std::max(
                    cell.output.lowMipThreshold,
                    selector.levelFarDistances[
                            selector.levelFarDistances.size() - 2u]);
            cell.output.records.push_back(NativeVpackerMipRecord(
                    object.mipSelectorIndex, directBounds));
            cell.output.selectorIndices.push_back(object.mipSelectorIndex);
            continue;
        }

        const NativeVpackerCellKey key =
                NativeVpackerCellForObject(scene, object);
        const auto [entry, inserted] =
                cellIndices.try_emplace(key, states.size());
        if (inserted) states.emplace_back();
        CellState &cell = states[entry->second];
        cell.output.key = key;
        const NativeAlignedBox placement =
                NativeVpackerPlacementBounds(object);
        cell.bounds.Include(placement);
        if (uncertainRegistrations[index]) {
            cell.output.supported = false;
            continue;
        }
        if (!registeredSelectors[index].has_value()) continue;

        // AddTreeMip unions before looking for a duplicate located record.
        cell.bounds.Include(placement);
        const std::uint32_t selectorIndex = *registeredSelectors[index];
        const auto &selector = scene.mipSelectors[selectorIndex];
        if (selector.levelFarDistances.size() < 2u) {
            cell.output.supported = false;
            continue;
        }
        cell.output.lowMipThreshold = std::max(
                cell.output.lowMipThreshold,
                selector.levelFarDistances[
                        selector.levelFarDistances.size() - 2u]);
        if (std::find(cell.output.selectorIndices.begin(),
                      cell.output.selectorIndices.end(), selectorIndex) ==
            cell.output.selectorIndices.end()) {
            cell.output.records.push_back(
                    NativeVpackerMipRecord(selectorIndex, placement));
            cell.output.selectorIndices.push_back(selectorIndex);
        }
    }

    std::unordered_map<std::uint32_t, std::size_t> selectorCells;
    for (std::size_t cellIndex = 0u; cellIndex < states.size(); ++cellIndex) {
        for (const std::uint32_t selectorIndex :
             states[cellIndex].output.selectorIndices) {
            const auto [entry, inserted] =
                    selectorCells.try_emplace(selectorIndex, cellIndex);
            if (!inserted && entry->second != cellIndex) {
                states[entry->second].output.supported = false;
                states[cellIndex].output.supported = false;
            }
        }
    }

    std::vector<NativeVpackerMipRefreshCell> result;
    result.reserve(states.size());
    const auto nativeBounds = BuildNativeVpackerGridBounds(scene, linkedMipSelectors);
    for (CellState &state : states) {
        if (nativeBounds) {
            const auto *cell = nativeBounds->Find(state.output.key);
            if (cell && cell->objects) {
                state.bounds = {{cell->bounds[0], cell->bounds[1], cell->bounds[2]},
                                {cell->bounds[3], cell->bounds[4], cell->bounds[5]}};
                state.output.hasNativeBounds = true;
            }
        }
        state.output.center = {state.bounds.center.x,
                               state.bounds.center.y,
                               state.bounds.center.z};
        state.output.halfExtents = {state.bounds.half.x,
                                    state.bounds.half.y,
                                    state.bounds.half.z};
        result.push_back(std::move(state.output));
    }
    return result;
}

std::optional<NativeWorldMipRuntime> BuildNativeVpackerWorldMipRuntime(
        const sandbox::PhysicsSandboxRenderScene &scene,
        const NativeWorldCullScene &grid, const std::vector<NativeVpackerMipRefreshCell> &cells) {
    NativeWorldMipRuntime result;
    result.mips.cells.resize(grid.cells.size());
    result.selectors.resize(scene.mipSelectors.size());
    result.registered.resize(scene.mipSelectors.size(), false);
    std::vector<bool> assigned(grid.cells.size() + 1u, false);
    for (const auto &cell : cells) {
        if (!cell.supported || !cell.hasNativeBounds) return std::nullopt;
        const NativeWorldCullCell *bounds = grid.outsideCell ? &*grid.outsideCell : nullptr;
        std::size_t index = grid.cells.size();
        if (cell.key[0] != 1u) {
            if (cell.key[0] < 2u || cell.key[0] - 2u >= grid.levels.size()) return std::nullopt;
            const auto &level = grid.levels[cell.key[0] - 2u];
            index = static_cast<std::size_t>(level.firstCell) + cell.key[1] +
                    static_cast<std::size_t>(cell.key[2]) * level.rowStride +
                    static_cast<std::size_t>(cell.key[3]) * level.layerStride;
            if (index >= grid.cells.size()) return std::nullopt;
            bounds = &grid.cells[index];
        }
        if (!bounds || bounds->kind != NativeWorldCullCell::Kind::Objects || assigned[index])
            return std::nullopt;
        assigned[index] = true;
        const NativeWorldCullBox box{{cell.center[0], cell.center[1], cell.center[2],
                cell.halfExtents[0], cell.halfExtents[1], cell.halfExtents[2]}};
        if (bounds->bounds != box || bounds->radius != NativeWorldObjectBoundsRadius(box))
            return std::nullopt;
        auto &target = index == grid.cells.size() ? result.mips.outside : result.mips.cells[index];
        target.center = cell.center;
        target.radius = bounds->radius;
        target.lowMipThreshold = cell.lowMipThreshold;
        for (const auto &record : cell.records) {
            const auto selectorIndex = record.selectorIndex;
            if (selectorIndex >= result.selectors.size() || result.registered[selectorIndex])
                return std::nullopt;
            const auto &far = scene.mipSelectors[selectorIndex].levelFarDistances;
            if (far.size() != 2u || !std::isfinite(far[0]) || far[0] <= 0.0f) return std::nullopt;
            result.registered[selectorIndex] = true;
            auto &selector = result.selectors[selectorIndex];
            // SetDistributionFromFarZs (0086b1b0), two-child branch. Child
            // ordinals are local handles; no game pointers are synthesized.
            selector.children = {0u, 1u};
            selector.distribution = {0u};
            selector.distributionStart = far[0];
            selector.inverseDistributionSpan = 100000.0f;
            const NativeWorldCullBox recordBox{{record.center[0], record.center[1], record.center[2],
                    record.halfExtents[0], record.halfExtents[1], record.halfExtents[2]}};
            target.records.push_back({selectorIndex, 0u, 0u, record.center,
                    NativeWorldObjectBoundsRadius(recordBox)});
        }
    }
    // Unwritten quality/depth are placeholders, not native initial state.
    // CollectNativeWorldMipFrame never uses them for a submitted decision.
    return result;
}

std::optional<NativeWorldCullScene> BuildNativeVpackerWorldCullScene(
        const sandbox::PhysicsSandboxRenderScene &scene) {
    if (!scene.hasVpackerBounds) return std::nullopt;
    const auto exact = [](const sandbox::PhysicsSandboxVpackerObject &object) {
        return object.mipRecord ? object.hasNativeMipRecord :
                object.hasAlignedBounds && (!object.hasPackingBounds || object.hasAlignedPackingBounds);
    };
    // Legacy synthetic metadata is sufficient for the older MIP helper, but
    // must not silently become an exact full-scene visibility input.
    if (scene.vpackerHistory.empty()) {
        for (const auto &object : scene.vpackerObjects)
            if (!exact(object)) return std::nullopt;
    } else {
        for (const auto &registration : scene.vpackerHistory)
            if (!exact(registration.object)) return std::nullopt;
    }
    const auto grid = BuildNativeVpackerGridBounds(scene, {});
    if (!grid) return std::nullopt;
    for (const auto &light : scene.lights) {
        if (scene.hasVpackerLightHistory) break;
        if (!light.visible || light.dynamicVehicle ||
            (light.nightOnly && !scene.nightLightsEnabled) ||
            light.type == sandbox::PhysicsSandboxRenderLightType::Frustum) continue;
        const auto *cell = grid->Find(NativeVpackerCellForBounds(scene, NativeVpackerLightBounds(light)));
        // Light-only allocation is not in the object event stream. Existing
        // finest/outside physical cells already include all visibility state.
        if (!cell || !cell->objects || !cell->physicalCount) return std::nullopt;
    }
    const auto bounds = NativeAlignedBox::FromMinMax(
            ToVec3(scene.vpackerBoundsMin), ToVec3(scene.vpackerBoundsMax));
    return grid->MakeCullScene({{bounds.center.x, bounds.center.y, bounds.center.z,
                                bounds.half.x, bounds.half.y, bounds.half.z}});
}

std::optional<NativeWorldPlaneCullScene> BuildNativeVpackerWorldPlaneCullScene(
        const sandbox::PhysicsSandboxRenderScene &scene) {
    auto grid = BuildNativeVpackerWorldCullScene(scene);
    if (!grid) return std::nullopt;
    NativeWorldPlaneCullScene result;
    result.grid = std::move(*grid);
    result.cells.resize(result.grid.cells.size());
    result.instanceCount = scene.instances.size();
    const auto ordinarySplitsForMesh = [&](std::uint32_t meshIndex) -> std::optional<NativeWorldSplitRange> {
        if (meshIndex >= scene.meshes.size()) return std::nullopt;
        const auto &mesh = scene.meshes[meshIndex];
        if (mesh.subVisualCount != 1u || !mesh.nativeVertexPrelightSplitCount ||
                *mesh.nativeVertexPrelightSplitCount != mesh.nativeVisualSplits.size()) return std::nullopt;
        return NativeWorldInitialVisualSplits(*mesh.nativeVertexPrelightSplitCount);
    };
    if (!scene.vpackerHistory.empty()) {
        struct CasterCorpus {
            std::optional<std::uint8_t> count;
            bool outside = false;
            bool inside = false;
        };
        std::map<std::tuple<std::uint64_t, std::uint32_t, std::uint64_t>, CasterCorpus> corpuses;
        bool complete = true;
        for (const auto &entry : scene.vpackerHistory) {
            // Direct AddTreeMip has no AddTree physical result to fold.
            if (entry.object.mipRecord) continue;
            if (!entry.shadowTexCastedCount) { complete = false; break; }
            auto &corpus = corpuses[{entry.added, entry.componentOrder, entry.corpusOrder}];
            if (corpus.count && corpus.count != entry.shadowTexCastedCount) {
                complete = false;
                break;
            }
            corpus.count = entry.shadowTexCastedCount;
            const auto key = NativeVpackerCellForObject(scene, entry.object);
            if (key[0] == 1u) corpus.outside = true;
            else corpus.inside = true;
        }
        if (complete) {
            result.shadowCasterStates = {{3u, 3u}};
            for (const auto &[key, corpus] : corpuses) {
                NativeWorldShadowCasterStateAdd((*result.shadowCasterStates)[0], *corpus.count);
                if (corpus.inside && !corpus.outside)
                    NativeWorldShadowCasterStateAdd((*result.shadowCasterStates)[1], *corpus.count);
            }
        }
    }
    for (const auto &cell : BuildNativeVpackerCullScene(scene).cells) {
        for (const auto *objects : {&cell.packed, &cell.ordinary}) {
            for (const auto &object : *objects) {
                if (object.sourceRegistrations.empty()) return std::nullopt;
                const auto registration = object.sourceRegistrations.front();
                const auto &source = scene.vpackerHistory.empty()
                        ? scene.vpackerObjects[registration]
                        : scene.vpackerHistory[registration].object;
                const auto key = NativeVpackerCellForObject(scene, source);
                auto *destination = &result.outside;
                if (key[0] != 1u) {
                    if (key[0] < 2u || key[0] - 2u >= result.grid.levels.size())
                        return std::nullopt;
                    const auto &level = result.grid.levels[key[0] - 2u];
                    const auto index = level.firstCell + key[1] +
                            key[2] * level.rowStride + key[3] * level.layerStride;
                    if (index >= result.cells.size() || result.grid.cells[index].kind !=
                            NativeWorldCullCell::Kind::Objects) return std::nullopt;
                    destination = &result.cells[index];
                } else if (!result.grid.outsideCell || result.grid.outsideCell->kind !=
                            NativeWorldCullCell::Kind::Objects) {
                    return std::nullopt;
                }
                const NativeWorldCullBox bounds{{
                        object.center.x, object.center.y, object.center.z,
                        object.halfExtents.x, object.halfExtents.y, object.halfExtents.z}};
                const float radius = NativeWorldObjectBoundsRadius(bounds);
                if (!std::all_of(bounds.begin(), bounds.end(),
                            [](float value) { return std::isfinite(value); }) ||
                    bounds[3] < 0.0f || bounds[4] < 0.0f || bounds[5] < 0.0f ||
                    !std::isfinite(radius) ||
                    std::any_of(object.sourceInstanceIndices.begin(), object.sourceInstanceIndices.end(),
                            [&](std::uint32_t index) { return index >= scene.instances.size(); }))
                    return std::nullopt;
                std::optional<NativeWorldObjectVisual> visual;
                std::optional<NativeWorldSplitRange> ordinarySplits;
                std::optional<NativeWorldPackedMipBinding> ordinaryMipBinding;
                bool nativeFaceCullDisabled = false;
                if (objects == &cell.packed) {
                    // Pack creates a new visual, then SetMerge copies vertex,
                    // index and split data without copying/computing +76 cones.
                    nativeFaceCullDisabled = true;
                    if (object.packingMode == 0u) {
                        visual = NativeWorldObjectVisual{{bounds[0], bounds[1], bounds[2]}, std::nullopt};
                    } else if (object.packingMode == 2u && object.packingLocation) {
                        const auto &center = object.packingLocalBounds.center;
                        visual = NativeWorldObjectVisual{{center.x, center.y, center.z},
                                *object.packingLocation};
                    }
                } else {
                    const auto *history = scene.vpackerHistory.empty()
                            ? nullptr : &scene.vpackerHistory[registration];
                    const auto *instance = source.sourceInstanceIndex < scene.instances.size()
                            ? &scene.instances[source.sourceInstanceIndex] : nullptr;
                    const auto meshIndex = history ? history->meshIndex
                            : instance ? instance->meshIndex : InvalidIndex;
                    const auto *world = history ? &history->worldTransform
                            : instance ? &instance->worldTransform : nullptr;
                    ordinarySplits = ordinarySplitsForMesh(meshIndex);
                    if (source.mipSelectorIndex < scene.mipSelectors.size()) {
                        const auto count = scene.mipSelectors[source.mipSelectorIndex].levelFarDistances.size();
                        if (count != 0u) ordinaryMipBinding = NativeWorldPackedMipBinding{
                                source.mipSelectorIndex, static_cast<std::uint32_t>(count - 1u)};
                    } else if (source.mipSelectorIndex == UINT32_MAX && source.incrementsPackedShadowCount) {
                        ordinaryMipBinding = NativeWorldPackedMipBinding{};
                    }
                    nativeFaceCullDisabled = meshIndex < scene.meshes.size() &&
                            scene.meshes[meshIndex].nativeFaceCullDisabled;
                    if (world && meshIndex < scene.meshes.size() && scene.meshes[meshIndex].boundsCenter) {
                        const auto &center = *scene.meshes[meshIndex].boundsCenter;
                        visual = NativeWorldObjectVisual{{center.x, center.y, center.z},
                                std::array<float, 12>{{world->basisX.x, world->basisY.x, world->basisZ.x,
                                  world->basisX.y, world->basisY.y, world->basisZ.y,
                                  world->basisX.z, world->basisY.z, world->basisZ.z,
                                  world->translation.x, world->translation.y, world->translation.z}}};
                    }
                }
                std::optional<NativeWorldPackedSubmission> submission;
                if (objects == &cell.packed) {
                    const auto buildSubmission = [&]() -> std::optional<NativeWorldPackedSubmission> {
                        const auto count = object.sourceInstanceIndices.size();
                        if (count > UINT16_MAX || object.sourceRegistrations.size() != count ||
                                object.nonMipSourceInstanceCount > count ||
                                object.packedShadowCount != object.nonMipSourceInstanceCount) return std::nullopt;
                        NativeWorldPackedSubmission value;
                        value.nonMipSplitCount = static_cast<std::uint32_t>(object.nonMipSourceInstanceCount);
                        value.splitMips.resize(count);
                        std::vector<bool> filled(count, false);
                        std::uint64_t vertices = 0u, indices = 0u;
                        for (const auto registrationIndex : object.sourceRegistrations) {
                            const auto *history = scene.vpackerHistory.empty() ? nullptr
                                    : &scene.vpackerHistory[registrationIndex];
                            const auto &member = history ? history->object : scene.vpackerObjects[registrationIndex];
                            if (history && history->sourceInstanceIndices.size() != 1u) return std::nullopt;
                            const auto instanceIndex = history ? history->sourceInstanceIndices.front()
                                    : member.sourceInstanceIndex;
                            const auto found = std::find(object.sourceInstanceIndices.begin(),
                                    object.sourceInstanceIndices.end(), instanceIndex);
                            if (instanceIndex >= scene.instances.size() || found == object.sourceInstanceIndices.end())
                                return std::nullopt;
                            const auto slot = static_cast<std::size_t>(found - object.sourceInstanceIndices.begin());
                            if (filled[slot]) return std::nullopt;
                            filled[slot] = true;
                            const auto &instance = scene.instances[instanceIndex];
                            const auto meshIndex = history ? history->meshIndex : instance.meshIndex;
                            if (meshIndex >= scene.meshes.size() || meshIndex != instance.meshIndex) return std::nullopt;
                            const auto &mesh = scene.meshes[meshIndex];
                            const std::uint64_t nativeVertices = member.packingVertexCount;
                            const std::uint64_t nativeIndices = member.packingTriangleIndexCount;
                            // Sprite registrations count native points, before
                            // MeshIndex expands each point into a viewer quad.
                            if (mesh.sprite) {
                                if (nativeIndices != 0u || mesh.vertices.size() != nativeVertices * 4u ||
                                        mesh.indices.size() != nativeVertices * 6u) return std::nullopt;
                            } else if (mesh.vertices.size() != nativeVertices ||
                                    mesh.indices.size() != nativeIndices) return std::nullopt;
                            vertices += nativeVertices;
                            indices += nativeIndices;
                            const bool nonMip = member.incrementsPackedShadowCount;
                            if (nonMip != (slot < value.nonMipSplitCount) ||
                                    nonMip != (member.mipSelectorIndex == UINT32_MAX)) return std::nullopt;
                            if (!nonMip) {
                                if (member.mipSelectorIndex >= scene.mipSelectors.size()) return std::nullopt;
                                const auto levels = scene.mipSelectors[member.mipSelectorIndex].levelFarDistances.size();
                                if (levels == 0u) return std::nullopt;
                                value.splitMips[slot] = {member.mipSelectorIndex, static_cast<std::uint32_t>(levels - 1u)};
                            }
                        }
                        if (vertices != object.vertexCount || indices != object.triangleIndexCount ||
                                !std::all_of(filled.begin(), filled.end(), [](bool value) { return value; })) return std::nullopt;
                        return value;
                    };
                    submission = buildSubmission();
                }
                destination->push_back({bounds, radius, object.sourceInstanceIndices, visual,
                        std::move(submission), ordinarySplits, nativeFaceCullDisabled, ordinaryMipBinding,
                        object.packingShaderFlags, objects == &cell.packed});
            }
        }
    }
    const auto visualPose = [](const sandbox::PhysicsSandboxTransform &pose) {
        return std::array<float, 12>{{pose.basisX.x, pose.basisY.x, pose.basisZ.x,
            pose.basisX.y, pose.basisY.y, pose.basisZ.y,
            pose.basisX.z, pose.basisY.z, pose.basisZ.z,
            pose.translation.x, pose.translation.y, pose.translation.z}};
    };
    std::unordered_map<std::uint32_t, std::vector<NativeWorldHighMipVisual>> highMipSelectors;
    for (std::uint32_t index = 0u; index < scene.instances.size(); ++index) {
        const auto &instance = scene.instances[index];
        // Plain descendants retain RenderTree preorder and their camera
        // stack. Nested selectors or incomplete tree paths remain guarded.
        if (!instance.staticVisionCorpus || (!instance.highMipLeaf && !instance.highMipVisualPose) ||
            instance.mipBindings.size() != 1u || instance.meshIndex >= scene.meshes.size()) continue;
        const auto &binding = instance.mipBindings.front();
        const auto &mesh = scene.meshes[instance.meshIndex];
        if (binding.selectorIndex >= scene.mipSelectors.size() || !mesh.boundsCenter) continue;
        const auto levelCount = scene.mipSelectors[binding.selectorIndex].levelFarDistances.size();
        if (levelCount < 2u || binding.level >= levelCount - 1u) continue;
        const auto &center = *mesh.boundsCenter;
        NativeWorldPlaneCullObject object;
        object.sourceInstanceIndices = {index};
        object.ordinarySplits = ordinarySplitsForMesh(instance.meshIndex);
        object.visual = NativeWorldObjectVisual{{center.x, center.y, center.z},
                visualPose(instance.highMipVisualPose ? instance.highMipVisualPose->parentTransform
                        : instance.worldTransform)};
        if (instance.highMipVisualPose) {
            object.visual->localTransforms.reserve(instance.highMipVisualPose->localTransforms.size());
            for (const auto &local : instance.highMipVisualPose->localTransforms)
                object.visual->localTransforms.push_back(visualPose(local));
        }
        highMipSelectors[binding.selectorIndex].push_back({binding.selectorIndex, binding.level, object});
    }
    result.highMipCells.resize(result.cells.size());
    for (const auto &cell : BuildNativeVpackerMipRefreshCells(scene)) {
        if (!cell.supported || !cell.hasNativeBounds) continue;
        auto *destination = &result.highMipOutside;
        const auto &key = cell.key;
        if (key[0] != 1u) {
            if (key[0] < 2u || key[0] - 2u >= result.grid.levels.size()) continue;
            const auto &level = result.grid.levels[key[0] - 2u];
            const auto index = level.firstCell + key[1] +
                    key[2] * level.rowStride + key[3] * level.layerStride;
            if (index >= result.cells.size() || result.grid.cells[index].kind !=
                    NativeWorldCullCell::Kind::Objects) continue;
            destination = &result.highMipCells[index];
        } else if (!result.grid.outsideCell || result.grid.outsideCell->kind !=
                NativeWorldCullCell::Kind::Objects) continue;
        for (const auto &record : cell.records) {
            const auto found = highMipSelectors.find(record.selectorIndex);
            if (found != highMipSelectors.end())
                destination->insert(destination->end(), found->second.begin(), found->second.end());
        }
    }
    return result;
}

std::vector<std::uint32_t> NativeVpackerPrelightInstanceCells(
        const sandbox::PhysicsSandboxRenderScene &scene,
        const std::vector<NativeVpackerMipRefreshCell> &cells) {
    std::vector<std::uint32_t> result(scene.instances.size(), InvalidIndex);
    std::vector<bool> ambiguous(scene.instances.size(), false);
    std::map<NativeVpackerCellKey, std::uint32_t> cellIndices;
    std::unordered_map<std::uint32_t, std::vector<std::uint32_t>> selectorCells;
    for (std::uint32_t index = 0u; index < cells.size(); ++index) {
        cellIndices.emplace(cells[index].key, index);
        for (const auto selector : cells[index].selectorIndices)
            selectorCells[selector].push_back(index);
    }
    const auto assign = [&](std::uint32_t instance, std::uint32_t cell) {
        if (instance >= result.size()) return;
        if (!cells[cell].supported ||
            (result[instance] != InvalidIndex && result[instance] != cell))
            ambiguous[instance] = true;
        result[instance] = cell;
    };
    // Packed and ordinary physical members use the AddObject cell. The
    // renderer must retain packed geometry's separate world-space handling.
    for (const auto &object : scene.vpackerObjects) {
        if (object.mipRecord) continue;
        const auto found = cellIndices.find(NativeVpackerCellForObject(scene, object));
        if (found != cellIndices.end()) assign(object.sourceInstanceIndex, found->second);
    }
    for (std::uint32_t index = 0u; index < scene.instances.size(); ++index) {
        for (const auto &binding : scene.instances[index].mipBindings) {
            if (binding.selectorIndex >= scene.mipSelectors.size()) continue;
            const auto &selector = scene.mipSelectors[binding.selectorIndex];
            // Cell::PrecalcLighting (0x561fa0) visits every TreeMip level
            // except the last, whose physical members were registered above.
            if (binding.level >= selector.levelFarDistances.size() ||
                binding.level + 1u >= selector.levelFarDistances.size()) continue;
            const auto found = selectorCells.find(binding.selectorIndex);
            if (found != selectorCells.end())
                for (const auto cell : found->second) assign(index, cell);
        }
    }
    for (std::size_t index = 0u; index < result.size(); ++index)
        if (ambiguous[index]) result[index] = InvalidIndex;
    return result;
}

std::optional<NativeWorldLightGatherTree> BuildNativeVpackerLightTree(
        const sandbox::PhysicsSandboxRenderScene &scene, bool isNight) {
    NativeWorldLightGatherTree tree;
    if (scene.hasVpackerBounds) {
        const std::array<unsigned, 3u> levels{{
                scene.vpackerLevelX, scene.vpackerLevelY, scene.vpackerLevelZ}};
        std::uint32_t offset = 0u;
        for (unsigned index = 0u; index <= std::max({levels[0], levels[1], levels[2]}); ++index) {
            NativeWorldLightGatherLevel level;
            level.offset = offset;
            for (std::size_t axis = 0u; axis < 3u; ++axis) {
                level.counts[axis] = 1u << (levels[axis] > index ? levels[axis] - index : 0u);
                level.childShifts[axis] = levels[axis] > index ? 1u : 0u;
            }
            offset += level.counts[0] * level.counts[1] * level.counts[2];
            tree.levels.push_back(level);
        }
        tree.cells.resize(offset);
    }
    const auto cellAt = [&](const NativeVpackerCellKey &key) -> NativeWorldLightGatherCell & {
        if (key[0] == 1u) return tree.overflow;
        const auto &level = tree.levels[key[0] - 2u];
        return tree.cells[level.offset + key[1] +
                level.counts[0] * (key[2] + key[3] * level.counts[1])];
    };
    const auto parents = [&](NativeVpackerCellKey key, const auto &visit) {
        if (key[0] == 1u) return;
        for (std::size_t index = key[0] - 2u; index + 1u < tree.levels.size(); ++index) {
            for (std::size_t axis = 0u; axis < 3u; ++axis)
                key[axis + 1u] >>= tree.levels[index].childShifts[axis];
            ++key[0];
            visit(cellAt(key));
        }
    };
    for (const auto &cell : BuildNativeVpackerMipRefreshCells(scene)) {
        if (!cell.supported) return std::nullopt;
        cellAt(cell.key).state = 2u;
        parents(cell.key, [](auto &parent) {
            if (parent.state == 0u) parent.state = 1u;
        });
    }
    if (!scene.hasVpackerLightHistory && isNight == scene.nightLightsEnabled) {
        if (const auto native = BuildNativeVpackerWorldCullScene(scene)) {
            assert(tree.cells.size() == native->cells.size());
            for (std::size_t index = 0u; index < tree.cells.size(); ++index)
                tree.cells[index].state = static_cast<std::uint32_t>(native->cells[index].kind);
            tree.overflow.state = native->outsideCell ? 2u : 0u;
        }
    }
    tree.lights.resize(scene.lights.size());
    if (scene.hasVpackerLightHistory && isNight == scene.nightLightsEnabled) {
        const auto grid = BuildNativeVpackerGridBounds(scene, {});
        if (!grid) return std::nullopt;
        bool valid = true;
        const auto copyCell = [&](NativeWorldLightGatherCell &to, const NativeVpackerCellKey &key) {
            to = NativeWorldLightGatherCell{};
            const auto *cell = grid->Find(key);
            if (!cell) return;
            to.state = cell->objects ? 2u : 1u;
            if (!cell->objects) return;
            to.lightBounds = cell->lightBounds;
            const auto copyLights = [&](const auto &from, auto &destination) {
                for (const auto id : from) {
                    const auto index = scene.vpackerLightHistory[id].sourceLightIndex;
                    if (index >= scene.lights.size()) valid = false;
                    else destination.push_back(index);
                }
            };
            copyLights(cell->ballLights, to.balls);
            copyLights(cell->spotLights, to.spots);
        };
        for (std::uint32_t index = 0u; index < tree.levels.size(); ++index) {
            const auto &level = tree.levels[index];
            for (std::uint32_t z = 0u; z < level.counts[2]; ++z)
                for (std::uint32_t y = 0u; y < level.counts[1]; ++y)
                    for (std::uint32_t x = 0u; x < level.counts[0]; ++x) {
                        const NativeVpackerCellKey key{{index + 2u, x, y, z}};
                        copyCell(cellAt(key), key);
                    }
        }
        copyCell(tree.overflow, {{1u, 0u, 0u, 0u}});
        if (!valid) return std::nullopt;
        for (std::size_t index = 0u; index < scene.lights.size(); ++index) {
            const auto &light = scene.lights[index];
            tree.lights[index] = {{light.position.x, light.position.y, light.position.z},
                                  {{light.radius, light.specularRadius, light.shadowRadius, light.imageRadius}},
                                  light.flags};
        }
        return tree;
    }
    for (std::uint32_t index = 0u; index < scene.lights.size(); ++index) {
        const auto &light = scene.lights[index];
        if (!light.visible || light.dynamicVehicle || (light.nightOnly && !isNight) ||
            light.type == sandbox::PhysicsSandboxRenderLightType::Frustum) continue;
        const NativeAlignedBox bounds = NativeVpackerLightBounds(light);
        const auto key = NativeVpackerCellForBounds(scene, bounds);
        auto &cell = cellAt(key);
        const std::array<float, 6u> registrationBounds{{
                bounds.center.x, bounds.center.y, bounds.center.z,
                bounds.half.x, bounds.half.y, bounds.half.z}};
        if (cell.state < 2u) {
            cell.lightBounds = registrationBounds;
            if (key[0] > 2u) {
                cell.lightBounds = NativeWorldChildLightBounds(
                        tree, cell.lightBounds, key[0] - 2u, {{key[1], key[2], key[3]}});
            }
        }
        cell.state = 2u;
        (light.type == sandbox::PhysicsSandboxRenderLightType::Spot ? cell.spots : cell.balls).push_back(index);
        NativeUnionWorldLightBounds(&cell.lightBounds, registrationBounds);
        const auto aggregate = cell.lightBounds;
        parents(key, [&](auto &parent) {
            if (parent.state == 0u) parent.state = 1u;
            else if (parent.state >= 2u) NativeUnionWorldLightBounds(&parent.lightBounds, aggregate);
        });
        tree.lights[index] = {{light.position.x, light.position.y, light.position.z},
                              {{light.radius, light.specularRadius, light.shadowRadius, light.imageRadius}},
                              light.flags};
    }
    return tree;
}

namespace {

// Calls fresh(cell) for each cell whose selectors CellAreAllMipLow refreshes.
template <typename Fresh>
void ForFreshVpackerMipCells(const std::vector<NativeVpackerMipRefreshCell> &cells,
                             const std::array<float, 4u> &nativeNearPlane, float projectionFactor,
                             float scaleZ, const Fresh &fresh) {
    for (const NativeVpackerMipRefreshCell &cell : cells) {
        if (!cell.supported || cell.lowMipThreshold == 0.0f) {
            continue;
        }
        const Vec3 center{cell.center[0u], cell.center[1u], cell.center[2u]};
        const Vec3 half{cell.halfExtents[0u], cell.halfExtents[1u],
                        cell.halfExtents[2u]};
        const float squaredY = half.y * half.y;
        const float squaredX = half.x * half.x;
        const float squaredZ = half.z * half.z;
        const float squaredRadius = (squaredY + squaredX) + squaredZ;
        const float radius = std::sqrt(squaredRadius);
        float planeDistance = nativeNearPlane[1u] * center.y;
        planeDistance += nativeNearPlane[0u] * center.x;
        planeDistance += nativeNearPlane[2u] * center.z;
        planeDistance += nativeNearPlane[3u];
        const float minimumDepth = -planeDistance - radius;
        const float projectionScale = projectionFactor * scaleZ;
        const float scaledDepth = minimumDepth * projectionScale;
        if (cell.lowMipThreshold <= scaledDepth) continue;
        fresh(cell);
    }
}

}  // namespace

void NativeVpackerMarkFreshMipSelectors(
        const std::vector<NativeVpackerMipRefreshCell> &cells,
        const std::array<float, 4u> &nativeNearPlane,
        float projectionFactor, float scaleZ, std::vector<std::uint8_t> &fresh) {
    ForFreshVpackerMipCells(cells, nativeNearPlane, projectionFactor, scaleZ,
                            [&](const NativeVpackerMipRefreshCell &cell) {
        for (const std::uint32_t index : cell.selectorIndices) {
            if (index < fresh.size()) fresh[index] = 1u;
        }
    });
}

std::vector<std::uint32_t> NativeVpackerFreshMipSelectorIndices(
        const std::vector<NativeVpackerMipRefreshCell> &cells,
        const std::array<float, 4u> &nativeNearPlane,
        float projectionFactor, float scaleZ) {
    std::vector<std::uint32_t> result;
    ForFreshVpackerMipCells(cells, nativeNearPlane, projectionFactor, scaleZ,
                            [&](const NativeVpackerMipRefreshCell &cell) {
        result.insert(result.end(), cell.selectorIndices.begin(),
                      cell.selectorIndices.end());
    });
    std::sort(result.begin(), result.end());
    result.erase(std::unique(result.begin(), result.end()), result.end());
    return result;
}

std::vector<std::uint32_t> NativeVpackerFreshMipSelectorIndices(
        const sandbox::PhysicsSandboxRenderScene &scene,
        const std::array<float, 4u> &nativeNearPlane,
        float projectionFactor, float scaleZ) {
    return NativeVpackerFreshMipSelectorIndices(
            BuildNativeVpackerMipRefreshCells(scene), nativeNearPlane,
            projectionFactor, scaleZ);
}

std::uint32_t StandaloneLightMapAmbientSampleCount(
        std::uint32_t lightMapCompute) {
    // Native packed Stadium caches record LAmbQ=256 independent of the atlas
    // display-quality selector.  lightMapCompute only decides whether the
    // standalone path is enabled here.
    return lightMapCompute == 0u ? 0u : 256u;
}

}  // namespace foreverviewer
