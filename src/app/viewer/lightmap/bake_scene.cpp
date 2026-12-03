#include "app/viewer/lightmap/bake_internal.h"

namespace foreverviewer::lightmap_bake {

Aabb NativeVpackerVertexBounds(
        const sandbox::PhysicsSandboxRenderScene &scene,
        std::uint32_t meshIndex, const NativeVisualTransform::Pose &pose) {
    Aabb result;
    if (meshIndex >= scene.meshes.size()) return result;
    for (const auto &vertex : scene.meshes[meshIndex].vertices) {
        const auto point = NativeRenderTransformPoint(
                {{vertex.position.x, vertex.position.y, vertex.position.z}}, pose);
        result.Include(Vec3{point[0], point[1], point[2]});
    }
    return result;
}

void NativeVpackerUpdateLocatedBounds(NativeVpackerCullObject &object) {
    const auto &box = object.packingLocalBounds;
    const auto world = NativeRenderTransformBox(
            {{box.center.x, box.center.y, box.center.z,
              box.half.x, box.half.y, box.half.z}}, *object.packingLocation);
    object.center = {world[0], world[1], world[2]};
    object.halfExtents = {world[3], world[4], world[5]};
    object.bounds = NativeAlignedBox{object.center, object.halfExtents}.ToAabb();
    object.packingGeometryBounds = object.bounds;
}

NativeAlignedBox NativeVpackerObjectBounds(
        const sandbox::PhysicsSandboxVpackerObject &object) {
    if (object.hasAlignedBounds) {
        return {ToVec3(object.boundsCenter),
                ToVec3(object.boundsHalfExtents)};
    }
    return NativeAlignedBox::FromMinMax(
            ToVec3(object.boundsMin), ToVec3(object.boundsMax));
}

NativeAlignedBox NativeVpackerPlacementBounds(
        const sandbox::PhysicsSandboxVpackerObject &object) {
    if (!object.hasPackingBounds) return NativeVpackerObjectBounds(object);
    if (object.hasAlignedPackingBounds) {
        return {ToVec3(object.packingBoundsCenter),
                ToVec3(object.packingBoundsHalfExtents)};
    }
    return NativeAlignedBox::FromMinMax(
            ToVec3(object.packingBoundsMin),
            ToVec3(object.packingBoundsMax));
}

NativeVpackerMipRefreshRecord NativeVpackerMipRecord(
        std::uint32_t selectorIndex, const NativeAlignedBox &bounds) {
    return {selectorIndex,
            {bounds.center.x, bounds.center.y, bounds.center.z},
            {bounds.half.x, bounds.half.y, bounds.half.z}};
}

NativeVpackerCellKey NativeVpackerCellForBounds(
        const sandbox::PhysicsSandboxRenderScene &scene,
        const NativeAlignedBox &objectBounds) {
    if (!scene.hasVpackerBounds) return {1u, 0u, 0u, 0u};

    const Vec3 center = objectBounds.center;
    const Vec3 halfExtents = objectBounds.half;
    const NativeAlignedBox grid = NativeAlignedBox::FromMinMax(
            ToVec3(scene.vpackerBoundsMin),
            ToVec3(scene.vpackerBoundsMax));
    const Vec3 gridMinimum = grid.MinimumCorner();
    const Vec3 gridHalfExtents = grid.half;
    const unsigned levelX = scene.vpackerLevelX;
    const unsigned levelY = scene.vpackerLevelY;
    const unsigned levelZ = scene.vpackerLevelZ;
    const unsigned levelCount = std::max({levelX, levelY, levelZ}) + 1u;
    const float finestHalfX = gridHalfExtents.x /
            static_cast<float>(1u << levelX);
    const float finestHalfY = gridHalfExtents.y /
            static_cast<float>(1u << levelY);
    const float finestHalfZ = gridHalfExtents.z /
            static_cast<float>(1u << levelZ);
    const float ratioX = (1.0f / finestHalfX) * halfExtents.x;
    const float ratioY = (1.0f / finestHalfY) * halfExtents.y;
    const float ratioZ = (1.0f / finestHalfZ) * halfExtents.z;
    const float ratio = std::max({ratioX, ratioY, ratioZ});
    unsigned levelIndex = 0u;
    if (ratio >= 1.0f) {
        static const float NativeInverseLn2 =
                1.0f / static_cast<float>(std::log(2.0));
        const float logarithm = static_cast<float>(
                std::log(static_cast<double>(ratio)));
        const float logarithmBase2 = logarithm * NativeInverseLn2;
        const float roundedLevel = logarithmBase2 + 0.5f;
        levelIndex = static_cast<unsigned>(std::nearbyint(roundedLevel));
    }
    if (levelIndex >= levelCount) return {1u, 0u, 0u, 0u};

    const unsigned countX = std::max(1u, (1u << levelX) >> levelIndex);
    const unsigned countY = std::max(1u, (1u << levelY) >> levelIndex);
    const unsigned countZ = std::max(1u, (1u << levelZ) >> levelIndex);
    const auto cellIndex = [](float coordinate, float minimum,
                              float halfExtent, unsigned count) {
        const float cellWidth = 2.0f * halfExtent;
        const float inverseCellSize =
                static_cast<float>(count) / cellWidth;
        const float delta = coordinate - minimum;
        const float product = inverseCellSize * delta;
        const float index = product - 0.5f;
        // TMUF uses x87 FISTP under its default round-to-nearest mode. This
        // intentionally sends centers just outside the loose-octree box to
        // the root cell instead of truncating them into an edge cell.
        return static_cast<int>(std::nearbyint(index));
    };
    const int x = cellIndex(center.x, gridMinimum.x,
                            gridHalfExtents.x, countX);
    const int y = cellIndex(center.y, gridMinimum.y,
                            gridHalfExtents.y, countY);
    const int z = cellIndex(center.z, gridMinimum.z,
                            gridHalfExtents.z, countZ);
    if (x < 0 || y < 0 || z < 0 || x >= static_cast<int>(countX) ||
        y >= static_cast<int>(countY) || z >= static_cast<int>(countZ)) {
        return {1u, 0u, 0u, 0u};
    }
    return {levelIndex + 2u, static_cast<std::uint32_t>(x),
            static_cast<std::uint32_t>(y),
            static_cast<std::uint32_t>(z)};
}

NativeVpackerCellKey NativeVpackerCellForObject(
        const sandbox::PhysicsSandboxRenderScene &scene,
        const sandbox::PhysicsSandboxVpackerObject &object) {
    return NativeVpackerCellForBounds(
            scene, NativeVpackerPlacementBounds(object));
}

NativeAlignedBox NativeVpackerLightBounds(
        const sandbox::PhysicsSandboxRenderLight &light) {
    float radius = 0.0f;
    if ((light.flags & 1u) != 0u && light.radius > radius) radius = light.radius;
    if ((light.flags & 8u) != 0u && light.specularRadius > radius) radius = light.specularRadius;
    if ((light.flags & 4u) != 0u && light.shadowRadius > radius) radius = light.shadowRadius;
    const Vec3 position = ToVec3(light.position);
    return light.type == sandbox::PhysicsSandboxRenderLightType::Spot
            ? NativeSpotLightBounds(position, ToVec3(light.worldTransform.basisZ), light.outerCosine, radius)
            : NativeAlignedBox{position, {radius, radius, radius}};
}

std::optional<NativeWorldGridBounds> BuildNativeVpackerGridBounds(
        const sandbox::PhysicsSandboxRenderScene &scene,
        const std::unordered_set<std::uint32_t> &linkedMipSelectors) {
    struct Event {
        std::uint64_t sequence;
        std::uint32_t component;
        std::uint64_t corpus;
        std::uint64_t order;
        bool remove;
        bool direct;
        bool parentMip;
        NativeVpackerCellKey key;
        NativeWorldGridBox bounds;
        std::uint16_t visibilityFlags;
        bool light = false;
        bool spot = false;
        std::uint32_t lightIndex = 0u;
    };
    std::vector<Event> events;
    const bool history = !scene.vpackerHistory.empty();
    std::set<NativeVpackerCellKey> lightCells;
    for (const auto &light : scene.lights) {
        if (scene.hasVpackerLightHistory) break;
        if (!light.visible || light.dynamicVehicle ||
            (light.nightOnly && !scene.nightLightsEnabled) ||
            light.type == sandbox::PhysicsSandboxRenderLightType::Frustum) continue;
        const auto key = NativeVpackerCellForBounds(scene, NativeVpackerLightBounds(light));
        // AddNewLight can materialize an intermediate ancestor and change
        // union order. Finest/outside light cells have no such descendants.
        if (key[0] > 2u) return std::nullopt;
        lightCells.insert(key);
    }
    const auto count = history ? scene.vpackerHistory.size() : scene.vpackerObjects.size();
    for (std::size_t index = 0; index < count; ++index) {
        const auto *registration = history ? &scene.vpackerHistory[index] : nullptr;
        const auto &object = registration ? registration->object : scene.vpackerObjects[index];
        NativeAlignedBox bounds = NativeVpackerPlacementBounds(object);
        if (object.mipRecord) {
            if (object.hasNativeMipRecord) {
                if (!object.directMipRecord) continue;
                bounds = {ToVec3(object.mipRecordBoundsCenter),
                          ToVec3(object.mipRecordBoundsHalfExtents)};
            } else {
                // Older synthetic scenes can resolve live records, but a
                // retired selector's identity/bounds must not be guessed.
                if (registration && registration->removed) return std::nullopt;
                if (linkedMipSelectors.count(object.mipSelectorIndex)) continue;
                if (object.mipSelectorIndex >= scene.mipSelectors.size()) return std::nullopt;
                const auto &selector = scene.mipSelectors[object.mipSelectorIndex];
                if (!selector.hasAlignedBounds) return std::nullopt;
                bounds = {ToVec3(selector.boundsCenter), ToVec3(selector.boundsHalfExtents)};
            }
        }
        const auto key = NativeVpackerCellForBounds(scene, bounds);
        Event event{registration ? registration->added : 0u,
                registration ? registration->componentOrder : 0u,
                registration ? registration->corpusOrder : 0u, index, false,
                object.mipRecord, !object.incrementsPackedShadowCount, key,
                {{bounds.center.x, bounds.center.y, bounds.center.z,
                  bounds.half.x, bounds.half.y, bounds.half.z}},
                static_cast<std::uint16_t>(object.shaderVisibleId)};
        events.push_back(event);
        if (registration && registration->removed && !object.mipRecord) {
            event.sequence = *registration->removed;
            event.component = 0u;
            event.corpus = 0u;
            event.order = registration->removalOrder;
            event.remove = true;
            events.push_back(event);
        }
    }
    if (scene.hasVpackerLightHistory) {
        for (std::size_t index = 0u; index < scene.vpackerLightHistory.size(); ++index) {
            const auto &registration = scene.vpackerLightHistory[index];
            const auto &light = registration.light;
            if (!light.visible || light.dynamicVehicle ||
                (light.nightOnly && !scene.nightLightsEnabled) ||
                light.type == sandbox::PhysicsSandboxRenderLightType::Frustum) continue;
            const auto bounds = NativeVpackerLightBounds(light);
            Event event{registration.added, registration.componentOrder, registration.corpusOrder,
                    index, false, false, false, NativeVpackerCellForBounds(scene, bounds),
                    {{bounds.center.x, bounds.center.y, bounds.center.z,
                      bounds.half.x, bounds.half.y, bounds.half.z}}, 0u, true,
                    light.type == sandbox::PhysicsSandboxRenderLightType::Spot,
                    static_cast<std::uint32_t>(index)};
            events.push_back(event);
            if (registration.removed) {
                event.sequence = *registration.removed;
                event.component = 0u;
                event.corpus = 0u;
                event.remove = true;
                events.push_back(event);
            }
        }
    }
    std::stable_sort(events.begin(), events.end(), [](const auto &a, const auto &b) {
        return std::tie(a.sequence, a.component, a.corpus, a.light, a.direct, a.order) <
                std::tie(b.sequence, b.component, b.corpus, b.light, b.direct, b.order);
    });
    NativeWorldGridBounds result(
            std::array<std::uint32_t, 3>{scene.vpackerLevelX, scene.vpackerLevelY, scene.vpackerLevelZ});
    for (const auto &event : events) {
        if (event.light) {
            if (event.remove) result.RemoveLight(event.key, event.lightIndex, event.spot);
            else result.AddLight(event.key, event.bounds, event.lightIndex, event.spot);
            continue;
        }
        if (event.remove) {
            const auto *cell = result.Find(event.key);
            // A light can keep the last physical member's cell alive. Do not
            // guess that lifetime without a transported light event stream.
            if (cell && cell->physicalCount == 1u && lightCells.count(event.key))
                return std::nullopt;
            result.RemoveObject(event.key);
        }
        else if (event.direct) result.AddDirectMip(event.key, event.bounds);
        else result.AddObject(event.key, event.bounds, event.parentMip, event.visibilityFlags);
    }
    return result;
}

bool NativeVpackerPlanesMatch(const NativeVpackerCullObject &left,
                              const NativeVpackerCullObject &right) {
    return Dot(left.planeNormal, right.planeNormal) >= 0.99000001f &&
            std::fabs(left.planeDistance - right.planeDistance) <= 0.1f;
}

bool NativeVpackerObjectsCanMerge(const NativeVpackerCullObject &left,
                                  const NativeVpackerCullObject &right) {
    return left.packable && right.packable &&
            left.packingShaderIndex != InvalidIndex &&
            left.packingShaderIndex == right.packingShaderIndex &&
            (right.packingMode != 2u ||
             NativeVpackerPlanesMatch(left, right));
}

NativeVpackerCullScene BuildNativeVpackerCullScene(
        const sandbox::PhysicsSandboxRenderScene &scene) {
    NativeVpackerCullScene result;
    std::map<NativeVpackerCellKey, std::size_t> cellIndices;
    struct Event {
        std::uint64_t sequence;
        std::uint32_t component;
        std::uint64_t order;
        std::size_t registration;
        bool remove;
    };
    std::vector<Event> events;
    const bool hasHistory = !scene.vpackerHistory.empty();
    if (hasHistory) {
        for (std::size_t i = 0u; i < scene.vpackerHistory.size(); ++i) {
            const auto &registration = scene.vpackerHistory[i];
            events.push_back({registration.added, registration.componentOrder, i, i, false});
            if (registration.removed) {
                events.push_back({*registration.removed, 0u,
                                  registration.removalOrder, i, true});
            }
        }
        std::stable_sort(events.begin(), events.end(), [](const auto &a, const auto &b) {
            return std::tie(a.sequence, a.component, a.order) <
                    std::tie(b.sequence, b.component, b.order);
        });
    } else {
        for (std::size_t i = 0u; i < scene.vpackerObjects.size(); ++i) {
            events.push_back({i, 0u, i, i, false});
        }
    }
    for (const auto &event : events) {
        const auto *registration = hasHistory
                ? &scene.vpackerHistory[event.registration] : nullptr;
        const auto &source = registration != nullptr
                ? registration->object : scene.vpackerObjects[event.registration];
        const NativeVpackerCellKey key =
                NativeVpackerCellForObject(scene, source);
        const auto [entry, inserted] = cellIndices.try_emplace(
                key, result.cells.size());
        if (inserted) result.cells.emplace_back();
        NativeVpackerCullCell &cell = result.cells[entry->second];
        if (event.remove) {
            const auto contains = [&](const NativeVpackerCullObject &object) {
                return std::find(object.sourceRegistrations.begin(),
                                 object.sourceRegistrations.end(), event.registration) !=
                        object.sourceRegistrations.end();
            };
            const auto removeWhole = [&](auto &objects) {
                const auto found = std::find_if(objects.begin(), objects.end(), contains);
                if (found == objects.end()) return false;
                *found = std::move(objects.back());
                objects.pop_back();
                return true;
            };
            if (source.mipRecord) {
                removeWhole(cell.mipTrees);
                continue;
            }
            const auto packed = std::find_if(cell.packed.begin(), cell.packed.end(), contains);
            if (packed == cell.packed.end()) {
                removeWhole(cell.ordinary);
                continue;
            }
            // Vtable +0xcc is GetTriangleIndexsCount(nullptr), not an index
            // pointer. Native tests both counts, including empty sources.
            if (packed->vertexCount == source.packingVertexCount &&
                packed->triangleIndexCount == source.packingTriangleIndexCount) {
                removeWhole(cell.packed);
                continue;
            }
            // SubObject/SubMerge retain the packed visual and its accumulated
            // bounds after partial removal, including a surviving singleton.
            packed->vertexCount -= source.packingVertexCount;
            packed->triangleIndexCount -= source.packingTriangleIndexCount;
            packed->packedShadowCount -= source.incrementsPackedShadowCount ? 1u : 0u;
            packed->sourceRegistrations.erase(std::find(
                    packed->sourceRegistrations.begin(), packed->sourceRegistrations.end(),
                    event.registration));
            for (const auto instance : registration->sourceInstanceIndices) {
                const auto found = std::find(packed->sourceInstanceIndices.begin(),
                                            packed->sourceInstanceIndices.end(), instance);
                if (found != packed->sourceInstanceIndices.end()) {
                    if (source.incrementsPackedShadowCount) --packed->nonMipSourceInstanceCount;
                    packed->sourceInstanceIndices.erase(found);
                }
            }
            continue;
        }

        NativeVpackerCullObject object;
        object.sourceRegistrations.push_back(event.registration);
        object.bounds = {ToVec3(source.boundsMin), ToVec3(source.boundsMax)};
        object.packingGeometryBounds = object.bounds;
        if (source.hasAlignedBounds) {
            object.center = ToVec3(source.boundsCenter);
            object.halfExtents = ToVec3(source.boundsHalfExtents);
        } else {
            object.center = (object.bounds.minimum + object.bounds.maximum) *
                    0.5f;
            object.halfExtents =
                    (object.bounds.maximum - object.bounds.minimum) * 0.5f;
        }
        object.planeNormal = {source.packingPlaneY.x,
                              source.packingPlaneY.y,
                              source.packingPlaneY.z};
        object.planeDistance = source.packingPlaneY.w;
        object.shaderVisibleId = source.shaderVisibleId;
        object.packingShaderIndex = source.packingShaderIndex;
        object.packingShaderFlags = source.packingShaderFlags;
        object.vertexCount = source.packingVertexCount;
        object.triangleIndexCount = source.packingTriangleIndexCount;
        object.packingMode = source.packingMode;
        object.packedShadowCount =
                source.incrementsPackedShadowCount ? 1u : 0u;
        if (registration != nullptr) {
            object.sourceInstanceIndices = registration->sourceInstanceIndices;
        } else if (source.mipRecord &&
            source.mipSelectorIndex != InvalidIndex) {
            for (std::uint32_t instanceIndex = 0u;
                 instanceIndex < scene.instances.size(); ++instanceIndex) {
                const auto &instance = scene.instances[instanceIndex];
                if (std::any_of(
                            instance.mipBindings.begin(),
                            instance.mipBindings.end(),
                            [&](const auto &binding) {
                                return binding.selectorIndex ==
                                                source.mipSelectorIndex &&
                                        binding.level == 0u;
                            })) {
                    object.sourceInstanceIndices.push_back(instanceIndex);
                }
            }
        } else if (source.sourceInstanceIndex < scene.instances.size()) {
            object.sourceInstanceIndices.push_back(
                    source.sourceInstanceIndex);
        }
        if (source.incrementsPackedShadowCount) {
            object.nonMipSourceInstanceCount =
                    object.sourceInstanceIndices.size();
        }
        object.contributesToShadowBounds =
                source.contributesToShadowBounds;
        if (const char *trace = std::getenv("FOREVERVIEWER_LIGHTMAP_TRACE_CULL_RECEIVER_INSTANCE")) {
            const auto index = static_cast<std::size_t>(std::strtoul(trace, nullptr, 10));
            if (index < scene.instances.size()) {
                const auto &instance = scene.instances[index];
                const bool related = std::find(object.sourceInstanceIndices.begin(),
                        object.sourceInstanceIndices.end(), index) != object.sourceInstanceIndices.end() ||
                        (source.mipRecord && std::any_of(instance.mipBindings.begin(),
                        instance.mipBindings.end(), [&](const auto &binding) {
                            return binding.selectorIndex == source.mipSelectorIndex && binding.level == 0u;
                        }));
                if (related) {
                    std::fprintf(stderr, "standalone receiver cull object instance=%zu source=%u mip=%u selector=%u flags=%x contributes=%u count=%u includes=%u bounds=%g,%g,%g:%g,%g,%g\n",
                        index, source.sourceInstanceIndex, source.mipRecord, source.mipSelectorIndex,
                        object.shaderVisibleId, object.contributesToShadowBounds, object.packedShadowCount,
                        std::find(object.sourceInstanceIndices.begin(), object.sourceInstanceIndices.end(), index) != object.sourceInstanceIndices.end(),
                        object.bounds.minimum.x, object.bounds.minimum.y, object.bounds.minimum.z,
                        object.bounds.maximum.x, object.bounds.maximum.y, object.bounds.maximum.z);
                }
            }
        }
        object.packable = source.packable &&
                (source.packingMode == 0u || source.packingMode == 2u) &&
                key[0] >= 2u;
        const auto *instance = source.sourceInstanceIndex < scene.instances.size()
                ? &scene.instances[source.sourceInstanceIndex] : nullptr;
        const auto meshIndex = registration != nullptr ? registration->meshIndex
                : instance != nullptr ? instance->meshIndex : InvalidIndex;
        if (object.packable && meshIndex < scene.meshes.size()) {
                const auto &mesh = scene.meshes[meshIndex];
                const auto &world = registration != nullptr
                        ? registration->worldTransform : instance->worldTransform;
                const std::array<float, 12u> nativeWorld{{
                        world.basisX.x, world.basisY.x, world.basisZ.x,
                        world.basisX.y, world.basisY.y, world.basisZ.y,
                        world.basisX.z, world.basisY.z, world.basisZ.z,
                        world.translation.x, world.translation.y,
                        world.translation.z}};
                if (!mesh.sprite && !mesh.hasPosition1 && !mesh.vertices.empty()) {
                    object.packingMeshIndex = meshIndex;
                    object.packingWorld = nativeWorld;
                }
                // SetMerge/AddMerge use CPU point transforms, not raster DP4.
                const Aabb vertexBounds = NativeVpackerVertexBounds(
                        scene, meshIndex, nativeWorld);
                if (vertexBounds.IsValid()) {
                    object.packingGeometryBounds = vertexBounds;
                }
        }
        cell.bounds.Include(object.bounds);

        if (source.mipRecord) {
            cell.mipTrees.push_back(std::move(object));
            continue;
        }
        if (object.packable) {
            auto packed = std::find_if(
                    cell.packed.begin(), cell.packed.end(),
                    [&](const NativeVpackerCullObject &candidate) {
                        return NativeVpackerObjectsCanMerge(candidate, object);
                    });
            if (packed != cell.packed.end()) {
                // AddObject (005594c0) commits to the first shader/plane
                // match. Its 0xffff overflow branch jumps directly to the
                // ordinary list instead of looking for another merge peer.
                if (packed->vertexCount + object.vertexCount > 0xffffu) {
                    cell.ordinary.push_back(std::move(object));
                    continue;
                }
                if (packed->packingLocation && object.packingMeshIndex != InvalidIndex) {
                    const auto relative = NativeVisualTransform::Compose(
                            object.packingWorld,
                            NativeCameraView::Inverse(*packed->packingLocation));
                    Aabb geometryBounds = packed->packingLocalBounds.ToAabb();
                    geometryBounds.Include(NativeVpackerVertexBounds(
                            scene, object.packingMeshIndex, relative));
                    packed->packingLocalBounds = NativeAlignedBox::FromAabb(geometryBounds);
                    NativeVpackerUpdateLocatedBounds(*packed);
                } else {
                    Aabb geometryBounds = packed->bounds;
                    geometryBounds.Include(object.packingGeometryBounds);
                    const NativeAlignedBox aligned =
                            NativeAlignedBox::FromAabb(geometryBounds);
                    packed->center = aligned.center;
                    packed->halfExtents = aligned.half;
                    packed->bounds = aligned.ToAabb();
                    packed->packingGeometryBounds = packed->bounds;
                    packed->packingLocation.reset();
                }
                packed->vertexCount += object.vertexCount;
                packed->triangleIndexCount += object.triangleIndexCount;
                packed->sourceRegistrations.insert(packed->sourceRegistrations.end(),
                        object.sourceRegistrations.begin(), object.sourceRegistrations.end());
                packed->packedShadowCount += object.packedShadowCount;
                // AddObject (00559db5) inserts non-MIP sources before the
                // MIP tail. Count transported instances separately because
                // synthetic or unresolved objects need not have one.
                packed->sourceInstanceIndices.insert(
                        object.packedShadowCount != 0u
                                ? packed->sourceInstanceIndices.begin() +
                                          packed->nonMipSourceInstanceCount
                                : packed->sourceInstanceIndices.end(),
                        object.sourceInstanceIndices.begin(),
                        object.sourceInstanceIndices.end());
                packed->nonMipSourceInstanceCount +=
                        object.nonMipSourceInstanceCount;
                packed->contributesToShadowBounds =
                        packed->contributesToShadowBounds ||
                        object.contributesToShadowBounds;
                continue;
            }
            auto ordinary = std::find_if(
                    cell.ordinary.begin(), cell.ordinary.end(),
                    [&](const NativeVpackerCullObject &candidate) {
                        return NativeVpackerObjectsCanMerge(candidate, object);
                    });
            if (ordinary != cell.ordinary.end()) {
                NativeVpackerCullObject merged = *ordinary;
                // AddNewPacked (00558ff0) receives the incoming shader.
                merged.packingShaderFlags = object.packingShaderFlags;
                Aabb geometryBounds = merged.packingGeometryBounds;
                geometryBounds.Include(object.packingGeometryBounds);
                const NativeAlignedBox aligned =
                        NativeAlignedBox::FromAabb(geometryBounds);
                merged.center = aligned.center;
                merged.halfExtents = aligned.half;
                merged.bounds = aligned.ToAabb();
                merged.packingGeometryBounds = merged.bounds;
                if (object.packingMode == 2u &&
                    ordinary->packingMeshIndex != InvalidIndex &&
                    object.packingMeshIndex != InvalidIndex) {
                    // AddObject (005594c0) retains the incoming source's frame.
                    // SetMerge builds local vertices; UpdateBBoxAndFaceCull
                    // transforms that stored box only after the merge.
                    merged.packingLocation = object.packingWorld;
                    merged.packingIdentityRegistration = event.registration;
                    const auto relative = NativeVisualTransform::Compose(
                            ordinary->packingWorld,
                            NativeCameraView::Inverse(object.packingWorld));
                    const NativeVisualTransform::Pose identity{{
                            1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0}};
                    Aabb localBounds = NativeVpackerVertexBounds(
                            scene, ordinary->packingMeshIndex, relative);
                    const Aabb addedBounds = NativeVpackerVertexBounds(
                            scene, object.packingMeshIndex, identity);
                    if (ordinary->packedShadowCount == 0u) {
                        Aabb orderedBounds = addedBounds;
                        orderedBounds.Include(localBounds);
                        localBounds = orderedBounds;
                    } else {
                        localBounds.Include(addedBounds);
                    }
                    merged.packingLocalBounds = NativeAlignedBox::FromAabb(localBounds);
                    merged.planeNormal = object.planeNormal;
                    merged.planeDistance = object.planeDistance;
                    NativeVpackerUpdateLocatedBounds(merged);
                }
                merged.vertexCount += object.vertexCount;
                merged.triangleIndexCount += object.triangleIndexCount;
                merged.sourceRegistrations.insert(merged.sourceRegistrations.end(),
                        object.sourceRegistrations.begin(), object.sourceRegistrations.end());
                // The initial pair (0055a07c) puts the existing source in
                // slot 1 if it has a MIP parent, even when both sources do.
                merged.sourceInstanceIndices.insert(
                        merged.packedShadowCount == 0u
                                ? merged.sourceInstanceIndices.begin()
                                : merged.sourceInstanceIndices.end(),
                        object.sourceInstanceIndices.begin(),
                        object.sourceInstanceIndices.end());
                merged.packedShadowCount += object.packedShadowCount;
                merged.nonMipSourceInstanceCount +=
                        object.nonMipSourceInstanceCount;
                merged.contributesToShadowBounds =
                        merged.contributesToShadowBounds ||
                        object.contributesToShadowBounds;
                *ordinary = std::move(cell.ordinary.back());
                cell.ordinary.pop_back();
                cell.packed.push_back(std::move(merged));
                continue;
            }
        }
        cell.ordinary.push_back(std::move(object));
    }
    return result;
}

NativeAlignedBox NativeAllTreesHqShadowBounds(
        const NativeVpackerCullScene &scene,
        std::uint64_t *includedObjectCount) {
    NativeAlignedBox result;
    const auto includeObjects = [&](const auto &objects,
                                    bool requirePackedShadowCount) {
        for (const NativeVpackerCullObject &object : objects) {
            if ((requirePackedShadowCount && object.packedShadowCount == 0u) ||
                !object.contributesToShadowBounds ||
                (object.shaderVisibleId & 0x1318u) != 0x1000u) {
                continue;
            }
            result.Include(NativeAlignedBox{
                    object.center, object.halfExtents});
            if (includedObjectCount != nullptr) ++*includedObjectCount;
        }
    };
    for (const NativeVpackerCullCell &cell : scene.cells) {
        // CullOrAllTreeHqCell visits the material-packed objects first, then
        // ordinary AddTree objects, then the quality-0 AddTreeMip records.
        // GmBoxAligned::Union recenters after every object, so preserving
        // this traversal order is observable at float boundaries.
        includeObjects(cell.packed, true);
        includeObjects(cell.ordinary, false);
        includeObjects(cell.mipTrees, false);
    }
    return result;
}

std::unordered_set<std::uint32_t> NativeVpackerPackedInstances(
        const NativeVpackerCullScene &scene) {
    std::unordered_set<std::uint32_t> result;
    for (const auto &cell : scene.cells) {
        for (const auto &object : cell.packed) {
            result.insert(object.sourceInstanceIndices.begin(),
                          object.sourceInstanceIndices.end());
        }
    }
    return result;
}

NativeAlignedBox NativeSpotReceiverBounds(
        const NativeVpackerCullScene &scene,
        const sandbox::PhysicsSandboxRenderLight &light,
        const Vec3 &samplePosition,
        std::unordered_set<std::uint32_t> *receiverInstances,
        NativeAlignedBox *accumulatedBounds,
        std::unordered_set<const NativeVpackerCullObject *> *
                accumulatedObjects) {
    NativeAlignedBox bounds;
    const Vec3 direction = Normalize(ToVec3(light.direction));
    const char *traceIndex = std::getenv("FOREVERVIEWER_LIGHTMAP_TRACE_CULL_RECEIVER_INSTANCE");
    const char *traceSource = std::getenv("FOREVERVIEWER_LIGHTMAP_TRACE_CULL_LIGHT_SOURCE");
    const auto traceInstance = traceIndex ? std::strtoul(traceIndex, nullptr, 10) : InvalidIndex;
    const bool trace = traceIndex && (!traceSource || light.sourcePath.find(traceSource) != std::string::npos);
    for (const auto &cell : scene.cells) {
        if (!cell.bounds.IsValid()) continue;
        const Vec3 cellCenter =
                (cell.bounds.minimum + cell.bounds.maximum) * 0.5f;
        const float cellRadius = Length(
                (cell.bounds.maximum - cell.bounds.minimum) * 0.5f);
        const bool cellIntersects = NativeSpotConeIntersectsSphere(
                    samplePosition, direction, light.outerCosine,
                    light.radius, cellCenter, cellRadius);
        if (trace) {
            const auto traceObjects = [&](const auto &objects, const char *kind) {
                for (const auto &object : objects) {
                    if (std::find(object.sourceInstanceIndices.begin(), object.sourceInstanceIndices.end(), traceInstance) == object.sourceInstanceIndices.end()) continue;
                    const bool objectIntersects = NativeSpotConeIntersectsSphere(samplePosition,
                            direction, light.outerCosine, light.radius, object.center, Length(object.halfExtents));
                    std::fprintf(stderr, "standalone receiver cull query instance=%lu source=%s sample=%g,%g,%g kind=%s cell=%u object=%u flags=%x contributes=%u count=%u\n",
                            traceInstance, light.sourcePath.c_str(), samplePosition.x, samplePosition.y, samplePosition.z,
                            kind, cellIntersects, objectIntersects, object.shaderVisibleId,
                            object.contributesToShadowBounds, object.packedShadowCount);
                }
            };
            traceObjects(cell.packed, "packed");
            traceObjects(cell.ordinary, "ordinary");
            traceObjects(cell.mipTrees, "mip");
        }
        if (!cellIntersects) {
            continue;
        }
        const auto include = [&](const NativeVpackerCullObject &object,
                                 bool usesPackedShadowCount) {
            if ((usesPackedShadowCount && object.packedShadowCount == 0u) ||
                !object.contributesToShadowBounds ||
                (object.shaderVisibleId & 0x1318u) != 0x1000u) {
                return;
            }
            const float sphereRadius = Length(object.halfExtents);
            const bool intersects = NativeSpotConeIntersectsSphere(
                    samplePosition, direction, light.outerCosine,
                    light.radius, object.center, sphereRadius);
            if (intersects) {
                bounds.Include(object.bounds);
                const bool newlyAccumulated = accumulatedObjects == nullptr ||
                        accumulatedObjects->insert(&object).second;
                if (accumulatedBounds != nullptr && newlyAccumulated) {
                    accumulatedBounds->Include(object.bounds);
                }
                if (receiverInstances != nullptr) {
                    for (const std::uint32_t instanceIndex :
                         object.sourceInstanceIndices) {
                        receiverInstances->insert(instanceIndex);
                    }
                }
            }
        };
        for (const auto &object : cell.packed) {
            include(object, true);
        }
        for (const auto &object : cell.ordinary) {
            include(object, true);
        }
        for (const auto &object : cell.mipTrees) {
            include(object, false);
        }
    }
    return bounds;
}

bool NativePreservedSpotAxes(
        const sandbox::PhysicsSandboxRenderLight &light,
        Vec3 *side, Vec3 *up) {
    const Vec3 authoredSide = ToVec3(light.worldTransform.basisX);
    const Vec3 authoredUp = ToVec3(light.worldTransform.basisY);
    if (!(LengthSquared(authoredSide) > 1.0e-12f) ||
        !(LengthSquared(authoredUp) > 1.0e-12f)) {
        return false;
    }
    *side = authoredSide;
    *up = authoredUp;
    return true;
}

Vec3 NativePreservedSpotDov(
        const sandbox::PhysicsSandboxRenderLight &light) {
    const Vec3 authoredDov = ToVec3(light.worldTransform.basisZ);
    return LengthSquared(authoredDov) > 1.0e-12f
            ? authoredDov
            : Normalize(ToVec3(light.direction));
}

bool NativeSpotRayDirection(
        const Vec3 &side, const Vec3 &up, const Vec3 &dov,
        float sampleX, float sampleY, Vec3 *direction) {
    const Vec3 dualX = Cross(up, dov);
    const Vec3 dualY = Cross(dov, side);
    const Vec3 dualZ = Cross(side, up);
    const float determinant = Dot(side, dualX);
    if (std::fabs(determinant) < 1.0e-12f) return false;
    const Vec3 ray =
            (dualX * sampleX + dualY * sampleY + dualZ) / determinant;
    if (!(LengthSquared(ray) > 1.0e-12f)) return false;
    *direction = Normalize(ray);
    return Dot(dov, *direction) > 0.0f;
}

float NativeMsvcSpotTangent(float cosine) {
    // The game passes the archived binary32 cosine through its statically
    // linked _CIacos and _CItan implementations, rounding between calls.
    return CItan(CIacos(cosine));
}

std::array<float, 2u> NativeAlignedPerspectiveDepthRange(
        const NativeAlignedBox &bounds, const Vec3 &position,
        const Vec3 &dov) {
    constexpr float FrustumExpansion = 0.00009999999747378752f;
    const float viewZTranslation = NativeFloatTransformComponent(
            position * -1.0f, dov, 0.0f);
    const float centerZ = NativeFloatTransformComponent(
            bounds.center, dov, viewZTranslation);
    const Vec3 absoluteDov{
            std::fabs(dov.x), std::fabs(dov.y), std::fabs(dov.z)};
    const float halfZ = NativeFloatTransformComponent(
            bounds.half, absoluteDov, 0.0f);
    float minimumZ = centerZ - halfZ;
    float maximumZ = std::max(
            centerZ + halfZ, 9.999999747378752e-6f);
    minimumZ = std::max(minimumZ, maximumZ * FrustumExpansion);
    return {
            minimumZ - std::fabs(minimumZ) * FrustumExpansion,
            maximumZ + std::fabs(maximumZ) * FrustumExpansion};
}

NativeAlignedPerspectiveFit NativeFitAlignedPerspectiveBounds(
        const NativeAlignedBox &bounds, const Vec3 &position,
        const Vec3 &side, const Vec3 &up, const Vec3 &dov) {
    const Vec3 inversePosition = position * -1.0f;
    const std::array<Vec3, 3u> axes{{side, up, dov}};
    std::array<float, 3u> transformedCenter{};
    for (std::size_t axis = 0u; axis < axes.size(); ++axis) {
        const float translation = NativeFloatTransformComponent(
                inversePosition, axes[axis], 0.0f);
        transformedCenter[axis] = NativeFloatTransformComponent(
                bounds.center, axes[axis], translation);
    }

    // GmFrustum::Set(GmBoxOriented) visits these signs in this order. The
    // box center is transformed once, then each signed half-axis is added in
    // camera space. Forming world-space min/max corners first loses the
    // native single-precision cancellation at nearly centered spot volumes.
    constexpr std::array<std::array<float, 3u>, 8u> CornerSigns{{
            {{1.0f, 1.0f, 1.0f}},
            {{-1.0f, 1.0f, 1.0f}},
            {{1.0f, -1.0f, 1.0f}},
            {{-1.0f, -1.0f, 1.0f}},
            {{1.0f, 1.0f, -1.0f}},
            {{-1.0f, 1.0f, -1.0f}},
            {{1.0f, -1.0f, -1.0f}},
            {{-1.0f, -1.0f, -1.0f}},
    }};
    const auto transformedCorner = [&](std::size_t corner) {
        const Vec3 signedHalf{
                bounds.half.x * CornerSigns[corner][0u],
                bounds.half.y * CornerSigns[corner][1u],
                bounds.half.z * CornerSigns[corner][2u]};
        return std::array<float, 3u>{
                NativeFloatTransformComponent(
                        signedHalf, side, transformedCenter[0u]),
                NativeFloatTransformComponent(
                        signedHalf, up, transformedCenter[1u]),
                NativeFloatTransformComponent(
                        signedHalf, dov, transformedCenter[2u])};
    };

    const std::array<float, 3u> first = transformedCorner(0u);
    NativeAlignedPerspectiveFit fit;
    fit.leftSlope = fit.rightSlope = first[0u] / first[2u];
    fit.bottomSlope = fit.topSlope = first[1u] / first[2u];
    fit.minimumZ = fit.maximumZ = first[2u];
    for (std::size_t corner = 1u; corner < CornerSigns.size(); ++corner) {
        const std::array<float, 3u> point = transformedCorner(corner);
        fit.minimumZ = std::min(fit.minimumZ, point[2u]);
        fit.maximumZ = std::max(fit.maximumZ, point[2u]);
        const float inverseZ = 1.0f / point[2u];
        const float x = inverseZ * point[0u];
        const float y = inverseZ * point[1u];
        fit.leftSlope = std::min(fit.leftSlope, x);
        fit.rightSlope = std::max(fit.rightSlope, x);
        fit.bottomSlope = std::min(fit.bottomSlope, y);
        fit.topSlope = std::max(fit.topSlope, y);
    }
    return fit;
}

NativeSpotShadowProjection BuildNativeSpotShadowProjection(
        const sandbox::PhysicsSandboxRenderLight &light,
        const Vec3 &samplePosition,
        const NativeAlignedBox &receiverBounds,
        std::uint32_t shadowMapSize) {
    constexpr float FrustumExpansion = 0.00009999999747378752f;
    const float ShadowMapSize = static_cast<float>(shadowMapSize);
    constexpr float PackLightMapDepthBias = 0.30000001192092896f;
    constexpr float NativeDepthBiasScale = 7.0f;

    NativeSpotShadowProjection result;
    result.shadowMapSize = shadowMapSize;
    result.position = samplePosition;
    const float cosine = std::clamp(light.outerCosine, 1.0e-6f, 1.0f);
    NativeAlignedBox bounds = NativeSpotLightBounds(
            samplePosition, Normalize(ToVec3(light.direction)), cosine,
            light.radius);
    if (!bounds.Intersect(receiverBounds)) return result;

    const Vec3 center = bounds.center;
    const Vec3 half = bounds.half;
    const float halfLength = Length(half);
    if (!(halfLength > 0.0f)) return result;
    const float proximity =
            (Length(center - samplePosition) - halfLength) / halfLength;
    const bool preserveLightCone = proximity <= 0.05000000074505806f;
    if (preserveLightCone) {
        // ShadowLightSpot refuses close spots wider than this threshold.
        if (!(light.outerCosine > 0.4990000128746033f)) return result;
        result.dov = std::getenv(
                             "FOREVERVIEWER_LIGHTMAP_TRACE_NORMALIZED_SPOT_DOV") !=
                        nullptr
                ? Normalize(ToVec3(light.direction))
                : NativePreservedSpotDov(light);
        // Flag 0x800 preserves the archived light location. Its transverse
        // rows and DOV survive independently, including the small length and
        // orthogonality errors introduced by native matrix composition. The
        // projected-texture matrix applies its own negative half-scale, so
        // these axes are not pre-flipped.
        if (!NativePreservedSpotAxes(light, &result.side, &result.up)) {
            NativeSetDovFrame(result.dov, &result.side, &result.up);
        }
        const float tangent = NativeMsvcSpotTangent(cosine);
        if (!(tangent > 0.0f)) return result;
        result.leftSlope = -tangent;
        result.rightSlope = tangent;
        result.bottomSlope = -tangent;
        result.topSlope = tangent;
    } else {
        // Without volume flag 0x800, Shadow_ComputeFrustumLocation looks at
        // the clipped receiver-box center and GmFrustum::Set fits all eight
        // transformed corners in homogeneous X/Z and Y/Z.
        const Vec3 fitDirection = center - samplePosition;
        result.dov = NativeX87Normalize(fitDirection);
        NativeSetDovFrame(fitDirection, &result.side, &result.up);
        // Shadow_ComputeFrustumLocation keeps SetDOV's forward row but uses
        // the opposite transverse pair when it installs the fitted camera.
        // This 180-degree rotation matters for asymmetric receiver volumes:
        // it swaps and negates both fitted slope intervals.
        result.side = result.side * -1.0f;
        result.up = result.up * -1.0f;
        result.leftSlope = std::numeric_limits<float>::max();
        result.rightSlope = -std::numeric_limits<float>::max();
        result.bottomSlope = std::numeric_limits<float>::max();
        result.topSlope = -std::numeric_limits<float>::max();
    }

    float minimumZ = std::numeric_limits<float>::max();
    float maximumZ = -std::numeric_limits<float>::max();
    if (preserveLightCone) {
        const std::array<float, 2u> depthRange =
                NativeAlignedPerspectiveDepthRange(
                        bounds, samplePosition, result.dov);
        result.nearZ = depthRange[0u];
        result.farZ = depthRange[1u];
    } else {
        const NativeAlignedPerspectiveFit fit =
                NativeFitAlignedPerspectiveBounds(
                        bounds, samplePosition, result.side, result.up,
                        result.dov);
        result.leftSlope = fit.leftSlope;
        result.rightSlope = fit.rightSlope;
        result.bottomSlope = fit.bottomSlope;
        result.topSlope = fit.topSlope;
        minimumZ = fit.minimumZ;
        maximumZ = fit.maximumZ;
    }
    if (!(result.rightSlope > result.leftSlope) ||
        !(result.topSlope > result.bottomSlope)) {
        return result;
    }
    result.leftSlope -= std::fabs(result.leftSlope) * FrustumExpansion;
    result.rightSlope += std::fabs(result.rightSlope) * FrustumExpansion;
    result.bottomSlope -= std::fabs(result.bottomSlope) * FrustumExpansion;
    result.topSlope += std::fabs(result.topSlope) * FrustumExpansion;
    if (!preserveLightCone) {
        maximumZ = std::max(maximumZ, 9.999999747378752e-6f);
        minimumZ = std::max(minimumZ, maximumZ * FrustumExpansion);
        result.nearZ =
                minimumZ - std::fabs(minimumZ) * FrustumExpansion;
        result.farZ =
                maximumZ + std::fabs(maximumZ) * FrustumExpansion;
    }
    if (!(result.farZ > result.nearZ)) return result;
    result.inverseDepthRange = 1.0f / (result.farZ - result.nearZ);
    const float projectionScale = std::min(
            2.0f / (result.rightSlope - result.leftSlope),
            2.0f / (result.topSlope - result.bottomSlope));
    const float depthScale = 2.0f * result.inverseDepthRange /
            std::max(projectionScale, 1.0e-12f);
    result.receiverDepthBias =
            2.0f * (PackLightMapDepthBias * NativeDepthBiasScale) /
            (ShadowMapSize + ShadowMapSize) * depthScale;
    result.valid = true;
    result.depthCache = std::make_shared<NativeShadowDepthCache>();
    return result;
}

float NativeSpotShadowCasterSlopeBias(
        const TraceTriangle &triangle,
        const AlphaRasterFootprint &footprint, int texelX, int texelY) {
    const auto depthAtTexel = [&](int x, int y, float *depth) {
        // Pixel-shader derivatives use all four quad lanes, including helper
        // lanes outside the clipped primitive. Select the clipped fan with the
        // covered fragment, then extrapolate that same attribute plane at the
        // other lane coordinates.
        *depth = NativePerspectiveShadowColorDepthAtSample(
                triangle, footprint, x, y);
        return std::isfinite(*depth);
    };
    const int quadX = texelX & ~1;
    const int quadY = texelY & ~1;
    float depth00 = 0.0f;
    float depth10 = 0.0f;
    float depth01 = 0.0f;
    if (!depthAtTexel(quadX, quadY, &depth00) ||
        !depthAtTexel(quadX + 1, quadY, &depth10) ||
        !depthAtTexel(quadX, quadY + 1, &depth01)) {
        return 0.0f;
    }
    return NativeSlopeMipSampleFromQuad(depth00, depth10, depth01);
}

[[maybe_unused]] float NativePerspectiveReceiverDepth(
        float receiverZ, float nearZ, float inverseDepthRange,
        float receiverDepthBias) {
    // Shadow_ComputeDepthRangeAndBias composes its bias matrix with a
    // perspective projection. The bias therefore multiplies homogeneous W
    // (the light-space Z), unlike the constant offset of an orthographic
    // directional projection.
    return (receiverZ - nearZ) * inverseDepthRange -
            receiverDepthBias * receiverZ;
}

float NativeSpotReceiverShaderDepth(
        const NativeSpotShadowProjection &projection,
        const Vec3 &receiverPosition) {
    const NativeShaderRow viewZ{
            projection.dov.x, projection.dov.y, projection.dov.z,
            NativeFloatTransformComponent(
                    projection.position * -1.0f, projection.dov, 0.0f)};
    const float depthScale =
            projection.inverseDepthRange - projection.receiverDepthBias;
    const float depthTranslation =
            -projection.nearZ * projection.inverseDepthRange;
    const NativeShaderRow depthRow{
            viewZ.x * depthScale,
            viewZ.y * depthScale,
            viewZ.z * depthScale,
            viewZ.w * depthScale + depthTranslation};
    return NativeShaderDp4(
            receiverPosition,
            {depthRow.x, depthRow.y, depthRow.z}, depthRow.w);
}

bool NativeShadowViewportContains(int x, int y, std::uint32_t shadowMapSize) {
    const int last = static_cast<int>(shadowMapSize) - 1;
    return x > 0 && x < last && y > 0 && y < last;
}

float NativeSpotShadowSampleDepth(
        const TriangleBvh &bvh,
        const NativeSpotShadowProjection &projection,
        int texelX, int texelY,
        const sandbox::PhysicsSandboxRenderScene &scene,
        const std::vector<std::uint32_t> &activeMipLevels,
        std::uint32_t ignoredInstance,
        std::uint32_t *hitTriangle,
        PreparedPerspectiveTriangles *preparedTriangles) {
    if (!projection.valid) {
        if (hitTriangle != nullptr) *hitTriangle = InvalidIndex;
        return 1.0f;
    }
    const float ShadowMapSize = static_cast<float>(projection.shadowMapSize);
    const float TextureScale =
            -(ShadowMapSize - 2.0f) * 0.5f / ShadowMapSize;
    const float TextureTranslate = 0.5f / ShadowMapSize + 0.5f;
    texelX = std::clamp(texelX, 0, static_cast<int>(projection.shadowMapSize) - 1);
    texelY = std::clamp(texelY, 0, static_cast<int>(projection.shadowMapSize) - 1);
    // ShadowLight renders with a one-texel inset, leaving the
    // one-texel clamp border at the clear depth.
    if (!NativeShadowViewportContains(texelX, texelY, projection.shadowMapSize)) {
        if (hitTriangle != nullptr) *hitTriangle = InvalidIndex;
        return 1.0f;
    }
    const float sampleU =
            (static_cast<float>(texelX) + 0.5f) / ShadowMapSize;
    const float sampleV =
            (static_cast<float>(texelY) + 0.5f) / ShadowMapSize;
    const float sampleNdcX =
            (sampleU - TextureTranslate) / TextureScale;
    const float sampleNdcY =
            (sampleV - TextureTranslate) / TextureScale;
    const float sampleX =
            0.5f * (sampleNdcX *
                            (projection.rightSlope - projection.leftSlope) +
                    projection.rightSlope + projection.leftSlope);
    const float sampleY =
            0.5f * (sampleNdcY *
                            (projection.topSlope - projection.bottomSlope) +
                    projection.topSlope + projection.bottomSlope);
    Vec3 rayDirection{};
    if (!NativeSpotRayDirection(
                projection.side, projection.up, projection.dov,
                sampleX, sampleY, &rayDirection)) {
        if (hitTriangle != nullptr) *hitTriangle = InvalidIndex;
        return 1.0f;
    }
    const float forward = Dot(projection.dov, rayDirection);
    if (!(forward > 0.0f)) return true;

    float hitDistance = projection.farZ / forward;
    std::uint32_t nearestTriangle = InvalidIndex;
    float shadowDepth = 1.0f;
    AlphaRasterFootprint rasterFootprint;
    rasterFootprint.shadowMapSize = projection.shadowMapSize;
    rasterFootprint.side = projection.side;
    rasterFootprint.up = projection.up;
    rasterFootprint.depth = projection.dov;
    const float representativeDepth =
            std::max((projection.nearZ + projection.farZ) * 0.5f, 1.0e-6f);
    rasterFootprint.pixelsPerWorldX =
            (ShadowMapSize - 2.0f) /
            ((projection.rightSlope - projection.leftSlope) *
             representativeDepth);
    rasterFootprint.pixelsPerWorldY =
            (ShadowMapSize - 2.0f) /
            ((projection.topSlope - projection.bottomSlope) *
             representativeDepth);
    rasterFootprint.perspective = true;
    rasterFootprint.perspectivePosition = projection.position;
    rasterFootprint.perspectiveDov = projection.dov;
    rasterFootprint.perspectiveNearZ = projection.nearZ;
    rasterFootprint.perspectiveFarZ = projection.farZ;
    rasterFootprint.constantDepthBias = 0.000009999999747378752f;
    rasterFootprint.slopeScaleDepthBias = 0.69999998807907104f;
    rasterFootprint.perspectiveLeftSlope = projection.leftSlope;
    rasterFootprint.perspectiveRightSlope = projection.rightSlope;
    rasterFootprint.perspectiveBottomSlope = projection.bottomSlope;
    rasterFootprint.perspectiveTopSlope = projection.topSlope;
    rasterFootprint.perspectiveTexelX = texelX;
    rasterFootprint.perspectiveTexelY = texelY;
    rasterFootprint.preparedPerspective = preparedTriangles;
    rasterFootprint.perspectiveProjection = &projection;
    if (bvh.NearestIntersection(
                projection.position, rayDirection,
                projection.nearZ / forward,
                projection.farZ / forward,
                &hitDistance, &nearestTriangle, false, true,
                &rasterFootprint,
                ignoredInstance, &scene, &activeMipLevels, false)) {
        const float slopeBias = NativeSpotShadowCasterSlopeBias(
                bvh.Triangles()[nearestTriangle], rasterFootprint,
                texelX, texelY);
        const float colorDepth = NativePerspectiveShadowColorDepth(
                bvh.Triangles()[nearestTriangle], rasterFootprint);
        if (hitTriangle != nullptr && std::getenv("FOREVERVIEWER_LIGHTMAP_TRACE_SPOT_DEPTH_COMPONENTS")) {
            const auto &hit = bvh.Triangles()[nearestTriangle];
            std::fprintf(stderr, "standalone spot depth components texel=%d,%d light=%.9g,%.9g,%.9g near=%.9g far=%.9g instance=%u raw=%.9g slope=%.9g world=%.9g,%.9g,%.9g:%.9g,%.9g,%.9g:%.9g,%.9g,%.9g\n",
                    texelX, texelY, projection.position.x, projection.position.y, projection.position.z,
                    projection.nearZ, projection.farZ, hit.instanceIndex, colorDepth, slopeBias,
                    hit.a.x, hit.a.y, hit.a.z, (hit.a + hit.edge1).x, (hit.a + hit.edge1).y, (hit.a + hit.edge1).z,
                    (hit.a + hit.edge2).x, (hit.a + hit.edge2).y, (hit.a + hit.edge2).z);
        }
        shadowDepth = std::min(
                1.0f, colorDepth + slopeBias);
    }
    if (hitTriangle != nullptr) *hitTriangle = nearestTriangle;
    return shadowDepth;
}

bool NativeSpotShadowVisible(
        const TriangleBvh &bvh,
        const NativeSpotShadowProjection &projection,
        const Vec3 &receiverPosition,
        const sandbox::PhysicsSandboxRenderScene &scene,
        const std::vector<std::uint32_t> &activeMipLevels,
        std::uint32_t ignoredInstance,
        std::uint32_t *hitTriangle,
        float *receiverDepthOut,
        float *shadowDepthOut,
        int *texelXOut,
        int *texelYOut,
        PreparedPerspectiveTriangles *preparedTriangles) {
    if (!projection.valid) return true;
    const Vec3 relative = receiverPosition - projection.position;
    const float receiverZ = Dot(projection.dov, relative);
    if (!(receiverZ > 0.0f)) return true;
    AlphaRasterFootprint footprint;
    footprint.shadowMapSize = projection.shadowMapSize;
    footprint.side = projection.side;
    footprint.up = projection.up;
    footprint.perspectiveDov = projection.dov;
    footprint.perspective = true;
    footprint.perspectivePosition = projection.position;
    footprint.perspectiveLeftSlope = projection.leftSlope;
    footprint.perspectiveRightSlope = projection.rightSlope;
    footprint.perspectiveBottomSlope = projection.bottomSlope;
    footprint.perspectiveTopSlope = projection.topSlope;
    footprint.perspectiveNearZ = projection.nearZ;
    footprint.perspectiveFarZ = projection.farZ;
    const std::array<float, 2u> texturePixel =
            NativePerspectiveShadowTexturePixel(
                    receiverPosition, footprint);
    const int texelX = static_cast<int>(std::floor(texturePixel[0u]));
    const int texelY = static_cast<int>(std::floor(texturePixel[1u]));
    const auto sampleDepth = [&]() {
        return NativeSpotShadowSampleDepth(
                bvh, projection, texelX, texelY, scene, activeMipLevels,
                ignoredInstance, hitTriangle, preparedTriangles);
    };
    static const bool disableCache =
            std::getenv("FOREVERVIEWER_LIGHTMAP_TRACE_DISABLE_SPOT_CACHE") != nullptr;
    const bool cacheable = projection.depthCache &&
            ignoredInstance == InvalidIndex && hitTriangle == nullptr &&
            !disableCache;
    const auto last = static_cast<int>(projection.shadowMapSize) - 1;
    const std::uint32_t key = static_cast<std::uint32_t>(std::clamp(texelY, 0, last)) *
                    projection.shadowMapSize +
            static_cast<std::uint32_t>(std::clamp(texelX, 0, last));
    const float shadowDepth = cacheable
            ? projection.depthCache->Sample(key, sampleDepth) : sampleDepth();
    // WorldPw01Shadow composes the depth projection and receiver bias into
    // one shader constant. Evaluate the resulting dp4 directly: expanding it
    // back into light-space Z changes exact shadow-map equality cases.
    const float receiverDepth = NativeSpotReceiverShaderDepth(
            projection, receiverPosition);
    if (receiverDepthOut != nullptr) *receiverDepthOut = receiverDepth;
    if (shadowDepthOut != nullptr) *shadowDepthOut = shadowDepth;
    if (texelXOut != nullptr) *texelXOut = texelX;
    if (texelYOut != nullptr) *texelYOut = texelY;
    return receiverDepth < shadowDepth;
}

std::vector<std::uint32_t> NativeSpotShadowMipLevels(
        const sandbox::PhysicsSandboxRenderScene &scene,
        const NativeSpotShadowProjection &projection) {
    std::vector<std::uint32_t> levels(scene.mipSelectors.size(), 0u);
    const float frustumHalfHeight =
            (projection.topSlope - projection.bottomSlope) * 0.5f;
    for (std::size_t selectorIndex = 0u;
         selectorIndex < scene.mipSelectors.size(); ++selectorIndex) {
        const auto &selector = scene.mipSelectors[selectorIndex];
        if (!selector.hasBounds || selector.levelFarDistances.size() <= 1u) {
            continue;
        }
        const Vec3 minimum = ToVec3(selector.boundsMin);
        const Vec3 maximum = ToVec3(selector.boundsMax);
        const Vec3 center = selector.hasAlignedBounds
                ? ToVec3(selector.boundsCenter)
                : (minimum + maximum) * 0.5f;
        const Vec3 half = selector.hasAlignedBounds
                ? ToVec3(selector.boundsHalfExtents)
                : (maximum - minimum) * 0.5f;
        const float centerDepth = Dot(
                center - projection.position, projection.dov);
        // AddTreeMip stores the aligned box as a bounding sphere for
        // CellAreAllMipLow. The native quality test subtracts that sphere's
        // radius, rather than the box's support radius along the view DOV.
        const float radius = Length(half);
        const float minimumDepth =
                centerDepth - radius - projection.nearZ;
        levels[selectorIndex] = SelectPlugTreeVisualMipLevel(
                selector.levelFarDistances, minimumDepth, 1.0f,
                frustumHalfHeight);
    }
    return levels;
}

std::vector<Vec3> NativeDirectionalConeSamples(
        const Vec3 &sourceDirection, std::uint32_t requestedCount,
        float halfAngleDegrees,
        const std::vector<std::array<float, 3u>> &sphereSamples,
        std::uint32_t sphereMaximumCount) {
    // The viewer stores the direction from the scene toward the source.
    // CMotionManagerWeathers installs the opposite vector as the native
    // directional-light DOV, and CHmsCorpusLight::GetDirection returns it.
    const Vec3 nativeDov = Normalize(sourceDirection * -1.0f);
    if (requestedCount <= 3u || halfAngleDegrees < 0.01f) {
        return {sourceDirection};
    }

    const float angleRadians = halfAngleDegrees * Pi / 180.0f;
    const float capFraction = (1.0f - std::cos(angleRadians)) * 0.5f;
    const std::uint32_t requestedSphereCount = capFraction > 0.0f
            ? static_cast<std::uint32_t>(
                    static_cast<float>(requestedCount) / capFraction)
            : 0u;
    if (halfAngleDegrees > 19.5f && requestedSphereCount != 0u &&
        static_cast<float>(sphereMaximumCount) * 0.5f >
                static_cast<float>(requestedSphereCount) &&
        static_cast<float>(sphereSamples.size()) * capFraction > 4.001f) {
        const float minimumDot = std::cos(angleRadians);
        std::vector<Vec3> capSamples;
        capSamples.reserve(sphereSamples.size());
        for (const auto &sample : sphereSamples) {
            const Vec3 point{sample[0], sample[1], sample[2]};
            if (Dot(point, nativeDov) >= minimumDot) {
                capSamples.push_back(point * -1.0f);
            }
        }
        if (!capSamples.empty()) return capSamples;
    }

    // Exact fallback in CHmsPackLightMap::ComputeSpherePoints_Dir. Requested
    // 64 yields a 9x9 disk containing 69 actual samples; RenderAccumBegin
    // normalizes by that actual buffer count.
    // The native FISTP runs with truncation before FILD/sqrt. Keeping the
    // fractional disk area changes every noncentral sample's cone angle.
    const auto diskArea = static_cast<std::uint32_t>(
            static_cast<std::uint64_t>(
                    static_cast<double>(requestedCount) * 4.0 /
                    static_cast<double>(Pi)));
    const float diameter = std::sqrt(static_cast<float>(diskArea));
    const float step = 2.0f / diameter;
    int roundedDiameter = static_cast<int>(
            std::nearbyint(diameter + 0.5f));
    int gridSide = 2 * ((roundedDiameter + 1) / 2) + 3;
    while (gridSide >= 3 && (gridSide - 1) * (step * 0.5f) > 1.0f) {
        gridSide -= 2;
    }
    const int half = (gridSide - 1) / 2;
    const float sinAngle = std::sin(angleRadians);
    Vec3 side;
    Vec3 up;
    NativeSetDovFrame(nativeDov, &side, &up);
    // The saved light frame uses SetDOVandUpV's up x DOV transverse axis,
    // opposite the shadow-camera helper's DOV x up convention.
    side = side * -1.0f;
    up = up * -1.0f;
    std::vector<Vec3> samples;
    samples.reserve(static_cast<std::size_t>(gridSide * gridSide));
    for (int iy = -half; iy <= half; ++iy) {
        for (int ix = -half; ix <= half; ++ix) {
            const float x = static_cast<float>(ix) * step;
            const float y = static_cast<float>(iy) * step;
            const float radiusSquared = x * x + y * y;
            if (radiusSquared > 1.0f) continue;
            const float localX = x * sinAngle;
            const float localY = y * sinAngle;
            const float localZ = std::sqrt(std::max(
                    0.0f, 1.0f - sinAngle * (radiusSquared * sinAngle)));
            // ComputeSpherePoints_Dir multiplies the local disk point by
            // the GmMat3::SetDOV matrix, whose native SetLine layout makes
            // this side*x + up*y + DOV*z.  The shader consumes the DOV,
            // while the CPU baker traces toward the source, hence the final
            // negation and no extra normalization pass.
            const Vec3 nativeSample{
                    (up.x * localY + side.x * localX) + nativeDov.x * localZ,
                    (up.y * localY + side.y * localX) + nativeDov.y * localZ,
                    (side.z * localX + up.z * localY) + nativeDov.z * localZ};
            samples.push_back(nativeSample * -1.0f);
        }
    }
    return samples.empty() ? std::vector<Vec3>{sourceDirection} : samples;
}

std::vector<std::uint32_t> NativeShadowMipLevels(
        const sandbox::PhysicsSandboxRenderScene &scene,
        const NativeShadowProjection &projection) {
    std::vector<std::uint32_t> levels(scene.mipSelectors.size(), 0u);
    for (std::size_t selectorIndex = 0u;
         selectorIndex < scene.mipSelectors.size(); ++selectorIndex) {
        const auto &selector = scene.mipSelectors[selectorIndex];
        if (!selector.hasBounds || selector.levelFarDistances.size() <= 1u) {
            continue;
        }
        const Vec3 minimum = ToVec3(selector.boundsMin);
        const Vec3 maximum = ToVec3(selector.boundsMax);
        const Vec3 center = selector.hasAlignedBounds
                ? ToVec3(selector.boundsCenter)
                : (minimum + maximum) * 0.5f;
        const Vec3 half = selector.hasAlignedBounds
                ? ToVec3(selector.boundsHalfExtents)
                : (maximum - minimum) * 0.5f;
        const float centerDepth = Dot(
                center - projection.center, projection.dov);
        const float radius = Length(half);
        // CellAreAllMipLow projects the nearest point of each MIP box into
        // the current shadow-camera depth before SetQualityFromMinZ.
        const float minimumDepth =
                centerDepth - radius - projection.nearZ;
        levels[selectorIndex] = SelectPlugTreeVisualMipLevel(
                selector.levelFarDistances, minimumDepth, 1.0f);
    }
    return levels;
}

std::uint8_t ToByte(float value) {
    return static_cast<std::uint8_t>(std::clamp(
            static_cast<int>(std::lround(value * 255.0f)), 0, 255));
}

std::uint32_t NativeRoundUnormUnits(float value, std::uint32_t maximum) {
    unsigned width = 0u;
    if (maximum == 255u) {
        width = 8u;
    } else if (maximum == 65535u) {
        width = 16u;
    } else {
        return static_cast<std::uint32_t>(std::clamp(
                std::lround(std::clamp(value, 0.0f, 1.0f) *
                            static_cast<float>(maximum)),
                0l, static_cast<long>(maximum)));
    }
    // lp_build_clamped_float_to_unsigned_norm places the rounded UNORM value
    // directly in the low mantissa bits. Keep the multiply and add as two
    // binary32 operations, matching llvmpipe's LLVM sequence.
    const float scale = static_cast<float>(maximum) /
            static_cast<float>(maximum + 1u);
    const float scaled = std::clamp(value, 0.0f, 1.0f) * scale;
    const float biased = scaled +
            static_cast<float>(1u << (23u - width));
    std::uint32_t bits = 0u;
    std::memcpy(&bits, &biased, sizeof(bits));
    return bits & maximum;
}

float QuantizeAccumulationUnorm16(float value) {
    // CDx9TextureKeeper::FindBestTextureFormat handles bitmap usage 22
    // specially. For a two-component GenRender image it tries D3DFMT_G16R16
    // (34) first, before G16R16F and G32R32F. PackLightMap's two ping-pong
    // accumulation bitmaps use exactly that usage and format-2 layout, so each
    // sample is stored as two 16-bit UNORM components before MapAccum reads it
    // on the next pass.
    // llvmpipe's mantissa conversion rounds exact ties to even. This is
    // observable when an accumulated light sample lands on an exact half.
    constexpr std::uint32_t Maximum = 65535u;
    // Texture fetch uses lp_build_unsigned_norm_to_float: convert the stored
    // integer to float, then multiply by one pre-rounded reciprocal. A float
    // division differs by one ULP at later accumulation boundaries.
    constexpr float InverseMaximum = 1.0f / static_cast<float>(Maximum);
    return static_cast<float>(NativeRoundUnormUnits(value, Maximum)) *
            InverseMaximum;
}

float NativeLlvmPipePowOne(float value) {
    if (value == 0.0f) return 0.0f;
    constexpr std::array<float, 5u> Log2Coefficients{{
            2.88539009343309178325f,
            0.961791550404184197881f,
            0.577440339438736392009f,
            0.403343858251329912514f,
            0.406718052498846252698f}};
    constexpr std::array<float, 6u> Exp2Coefficients{{
            1.0f,
            0.693153073200168932794f,
            0.240153617044375388211f,
            0.0558263180532956664775f,
            0.00898934009049466391101f,
            0.00187757667519147912699f}};
    std::uint32_t bits = 0u;
    std::memcpy(&bits, &value, sizeof(bits));
    const float logarithmExponent = static_cast<float>(
            static_cast<int>((bits >> 23u) & 0xffu) - 127);
    bits = (bits & 0x007fffffu) | 0x3f800000u;
    float mantissa = 0.0f;
    std::memcpy(&mantissa, &bits, sizeof(mantissa));
    const float y = (mantissa - 1.0f) / (mantissa + 1.0f);
    const float z = y * y;
    const float logarithm = std::fma(
            y, NativeLlvmPipePolynomial(z, Log2Coefficients),
            logarithmExponent);
    const int integerPart = static_cast<int>(std::floor(logarithm));
    const float fractionalPart = logarithm -
            static_cast<float>(integerPart);
    const std::uint32_t exponentBits = static_cast<std::uint32_t>(
            integerPart + 127) << 23u;
    float exponent = 0.0f;
    std::memcpy(&exponent, &exponentBits, sizeof(exponent));
    return exponent * NativeLlvmPipePolynomial(
            fractionalPart, Exp2Coefficients);
}

float NativeMapAccumSource(float accumulation, float color) {
    constexpr float Unorm16Scale = 1.0f / 65535.0f;
    const std::uint32_t units = NativeRoundUnormUnits(
            accumulation, 65535u);
    const float sampled = static_cast<float>(units) * Unorm16Scale;
    // MapAccum's ps_2_0 shader executes POW even though its exponent is one.
    // llvmpipe's log2/exp2 polynomial can move exact half-byte results to
    // either side of the A8 conversion threshold.
    return NativeLlvmPipePowOne(sampled) * color;
}

float NativeAdditiveA8Blend(float destination, float source) {
    // The RGB local-light pass renders its contribution into an A8R8G8B8
    // target with ONE/ONE blending. llvmpipe converts the source to the target
    // UNORM precision before the integer additive blend. Its mantissa-based
    // conversion is reproduced by NativeRoundUnormUnits.
    const std::uint32_t destinationByte = ToByte(destination);
    const std::uint32_t sourceByte = NativeRoundUnormUnits(source, 255u);
    return static_cast<float>(std::min(255u, destinationByte + sourceByte)) /
            255.0f;
}

float NativeLocalLightAccumulationStep(
        float accumulation, float value, float sampleScale,
        bool directA8Render) {
    const float result = accumulation + value * sampleScale;
    return directA8Render ? result : QuantizeAccumulationUnorm16(result);
}

float NativeLocalLightShaderDot(const Vec3 &a, const Vec3 &b) {
    // llvmpipe's ps_2_0 DP3 reduction adds Y and Z before X. This differs
    // from source-order scalar evaluation and is observable at G16 rounding
    // boundaries when all three interpolated normal components are nonzero.
    const float yz = a.y * b.y + a.z * b.z;
    return yz + a.x * b.x;
}

float NativeLocalLightDistanceSquared(const Vec3 &toLight) {
    // The distance DP3 reduces Y and Z before adding X. At float precision
    // this differs from source-order scalar evaluation and an FMA.
    const float yz = toLight.y * toLight.y + toLight.z * toLight.z;
    return yz + toLight.x * toLight.x;
}

float NativeLocalLightConeDot(const Vec3 &a, const Vec3 &b) {
    // The cone DP3 has the same Y/Z/X reduction as the distance DP3 in both
    // native light shaders. Their normal DP3 remains X/Z/Y.
    const float yz = a.y * b.y + a.z * b.z;
    return yz + a.x * b.x;
}

Vec3 NativeLocalLightIncoming(
        const Vec3 &toLight, float distanceSquared) {
    // The ps_2_0 light shader executes rsq followed by mul. Dividing each
    // component by the rounded distance differs by one ULP at some G16
    // accumulation thresholds.
    const float inverseDistance = 1.0f / std::sqrt(distanceSquared);
    return toLight * inverseDistance;
}

[[maybe_unused]] Vec3 NativeLocalLightIncoming(const Vec3 &toLight) {
    return NativeLocalLightIncoming(
            toLight, NativeLocalLightDistanceSquared(toLight));
}

NativeLocalLightShaderResult NativeLocalLightShader(
        const Vec3 &toLight, const Vec3 &normal, const Vec3 &direction,
        float radius, float innerCosine, float outerCosine, bool spot) {
    NativeLocalLightShaderResult result;
    result.distanceSquared = NativeLocalLightDistanceSquared(toLight);
    const Vec3 incoming = NativeLocalLightIncoming(
            toLight, result.distanceSquared);
    result.lambert = std::max(
            0.0f, NativeLocalLightShaderDot(normal, incoming));
    const float inverseRadiusSquared = 1.0f / (radius * radius);
    const float radialFalloff =
            result.distanceSquared * -inverseRadiusSquared;
    result.attenuation = std::max(
            radialFalloff + 1.0f, 0.0f);
    result.lambertAttenuation = result.lambert * result.attenuation;
    result.value = result.lambertAttenuation;
    if (spot) {
        const Vec3 inverseDirection = direction * -1.0f;
        const float coneDot =
                NativeLocalLightConeDot(incoming, inverseDirection);
        const float coneRange = innerCosine - outerCosine;
        result.cone = coneRange > 0.0f
                ? std::clamp((coneDot - outerCosine) *
                                     (1.0f / coneRange),
                             0.0f, 1.0f)
                : (coneDot >= outerCosine ? 1.0f : 0.0f);
        result.value *= result.cone;
    }
    return result;
}

float NativeDirectLocalLightSource(
        const NativeLocalLightShaderResult &shader, float color) {
    // The single-sample shader multiplies diffuse attenuation by the light
    // color before applying the cone. Reassociating these products crosses
    // A8 conversion thresholds for some spot lights.
    return (shader.lambertAttenuation * color) * shader.cone;
}

void DilateFourNeighbours(
        std::uint32_t size, std::uint32_t passCount,
        std::vector<std::uint8_t> *pixels, std::uint64_t *dilatedCount) {
    std::uint64_t count = 0u;
    for (std::uint32_t pass = 0u; pass < passCount; ++pass) {
        const std::vector<std::uint8_t> source = *pixels;
        const auto valid = [&](std::uint32_t index) {
            return source[static_cast<std::size_t>(index) * 4u + 3u] != 0u;
        };
        std::uint64_t passCountFilled = 0u;
        for (std::uint32_t y = 0u; y < size; ++y) {
            for (std::uint32_t x = 0u; x < size; ++x) {
                const std::uint32_t index = y * size + x;
                if (valid(index)) continue;
                std::array<std::uint32_t, 4u> neighbours{};
                std::size_t neighbourCount = 0u;
                if (x > 0u && valid(index - 1u))
                    neighbours[neighbourCount++] = index - 1u;
                if (x + 1u < size && valid(index + 1u))
                    neighbours[neighbourCount++] = index + 1u;
                if (y > 0u && valid(index - size))
                    neighbours[neighbourCount++] = index - size;
                if (y + 1u < size && valid(index + size))
                    neighbours[neighbourCount++] = index + size;
                if (neighbourCount == 0u) continue;

                // StdShader 36 (TexRender_Gutter) is applied once per requested
                // gutter texel. An empty center is replaced from its covered
                // four-neighbour samples and becomes coverage for the next pass.
                std::array<unsigned, 3u> color{};
                for (std::size_t neighbour = 0u; neighbour < neighbourCount;
                     ++neighbour) {
                    const std::size_t sourceOffset =
                            static_cast<std::size_t>(neighbours[neighbour]) * 4u;
                    for (std::size_t channel = 0u; channel < color.size();
                         ++channel) {
                        color[channel] += source[sourceOffset + channel];
                    }
                }
                const std::size_t destination =
                        static_cast<std::size_t>(index) * 4u;
                // Integer nearest-half-down models the archived four-neighbour
                // average. Stock GPU UNORM arithmetic still differs by one
                // channel unit at sparse ties; do not fit a rounding bias.
                const auto average = [neighbourCount](unsigned sum) {
                    return (sum + (neighbourCount - 1u) / 2u) /
                           neighbourCount;
                };
                for (std::size_t channel = 0u; channel < color.size();
                     ++channel) {
                    (*pixels)[destination + channel] =
                            static_cast<std::uint8_t>(average(color[channel]));
                }
                (*pixels)[destination + 3u] = 255u;
                ++passCountFilled;
            }
        }
        count += passCountFilled;
        if (passCountFilled == 0u) break;
    }
    if (dilatedCount != nullptr) *dilatedCount = count;
}

}  // namespace foreverviewer::lightmap_bake
