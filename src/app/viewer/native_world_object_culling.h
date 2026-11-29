#pragma once

#include "native_world_visibility.h"

#include <cstring>
#include <memory>
#include <mutex>

namespace foreverviewer {

struct NativeWorldObjectMip {
    std::uint32_t quality = 0;
    std::uint32_t lastLevel = 0;
};

struct NativeWorldCullObject {
    bool packed = false;
    NativeWorldCullBox bounds{};
    float radius = 0.0f;
    std::array<std::array<float, 7>, 2> faceCullCones{{
            {{0, 0, 0, 0, 0, 0, 2}}, {{0, 0, 0, 0, 0, 0, 2}}}};
    // The effective shader after the viewport's optional wrapper lookup.
    std::optional<std::uint32_t> shaderRequirements;
    std::uint16_t firstSplit = 0;
    std::uint16_t splitCount = 0;
    std::uint32_t nonMipSplitCount = 0;
    std::vector<NativeWorldObjectMip> splitMips;
    std::optional<NativeWorldObjectMip> ordinaryMip;
};

struct NativeWorldObjectCullState {
    std::vector<NativeWorldCullPlane> planes;
    std::uint32_t basePlaneCount = 0;
    std::uint32_t insidePlanes = 0;
    std::uint32_t options = 0;
    std::optional<std::array<float, 3>> cameraPoint;
    std::array<float, 3> cameraDirection{};
    std::vector<std::vector<NativeWorldCullPlane>> occlusionVolumes;
    bool waterProjection = false;
    bool allMipLow = false;
};

struct NativeWorldCellDraw {
    std::uint32_t objectIndex = 0;
    std::uint16_t firstSplit = 0;
    std::uint16_t splitCount = 0;
    std::uint32_t clipPlanes = 0;
};

struct NativeWorldSplitRange {
    std::uint16_t first = 0;
    std::uint16_t count = 0;
};

constexpr NativeWorldSplitRange NativeWorldInitialVisualSplits(std::uint32_t splitCount) {
    // CPlugTree starts with +84 = 0. SetVisual (0084b670) stores the new
    // provider's nonzero split count as a WORD, leaving the first split zero.
    return {0u, static_cast<std::uint16_t>(splitCount)};
}

// CellCullAndRenderObjects (00552110): a new MIP run starts on equality,
// but its continuation accepts quality >= lastLevel. Non-MIP splits precede
// the MIP tail, and each disconnected run creates another render record.
// Each range, in order, to emit.
template <typename Emit>
inline void ForEachNativeWorldPackedSplitRange(
        std::uint32_t nonMipSplitCount, const std::vector<NativeWorldObjectMip> &mips,
        bool allMipLow, Emit &&emit) {
    const auto count = static_cast<std::uint32_t>(mips.size());
    assert(nonMipSplitCount <= count);
    if (allMipLow) {
        emit(NativeWorldSplitRange{0u, static_cast<std::uint16_t>(count)});
        return;
    }
    std::uint32_t first = 0u, end = nonMipSplitCount;
    for (;;) {
        if (first >= nonMipSplitCount) {
            while (first < count && mips[first].quality != mips[first].lastLevel) ++first;
            if (first == count) break;
            end = first + 1u;
        }
        while (end < count && mips[end].quality >= mips[end].lastLevel) ++end;
        emit(NativeWorldSplitRange{static_cast<std::uint16_t>(first), static_cast<std::uint16_t>(end - first)});
        if (end + 1u >= count) break;
        first = end + 1u;
        end += 2u;
    }
}

inline std::vector<NativeWorldSplitRange> NativeWorldPackedSplitRanges(
        std::uint32_t nonMipSplitCount, const std::vector<NativeWorldObjectMip> &mips,
        bool allMipLow) {
    std::vector<NativeWorldSplitRange> result;
    ForEachNativeWorldPackedSplitRange(nonMipSplitCount, mips, allMipLow,
                                       [&](NativeWorldSplitRange range) { result.push_back(range); });
    return result;
}

inline float NativeWorldObjectBoundsRadius(const NativeWorldCullBox &bounds) {
    using namespace render_geometry_detail;
    // UpdateBBoxAndFaceCull (00557390) spills y*y + x*x + z*z before sqrt.
    const float square = static_cast<float>(Add(Add(
            Multiply(bounds[4], bounds[4]), Multiply(bounds[3], bounds[3])),
            Multiply(bounds[5], bounds[5])));
    return static_cast<float>(std::sqrt(static_cast<double>(square)));
}

namespace world_object_cull_detail {

inline std::uint32_t Bits(float value) {
    std::uint32_t result;
    std::memcpy(&result, &value, sizeof result);
    return result;
}

inline float PlaneDistance(const NativeWorldCullPlane &p, const NativeWorldCullBox &b) {
    using namespace render_geometry_detail;
    return static_cast<float>(Add(Add(Add(Multiply(p[1], b[1]),
            Multiply(p[0], b[0])), Multiply(p[2], b[2])), p[3]));
}

inline float PlaneExtent(const NativeWorldCullPlane &p, const NativeWorldCullBox &b) {
    using namespace render_geometry_detail;
    return static_cast<float>(Add(Add(Multiply(p[5], b[4]),
            Multiply(p[4], b[3])), Multiply(p[6], b[5])));
}

inline bool ConeVisible(const NativeWorldCullObject &object,
                       const NativeWorldObjectCullState &state) {
    using namespace render_geometry_detail;
    const auto slot = (state.options >> 9u) & 3u;
    if (slot >= 2u) return true;
    const auto &cone = object.faceCullCones[slot];
    if (cone[6] >= 1.0f || (*object.shaderRequirements & 0x400u) != 0u) return true;
    if (!state.cameraPoint) {
        const auto &d = state.cameraDirection;
        const float dot = static_cast<float>(Add(Add(Multiply(cone[4], d[1]),
                Multiply(cone[3], d[0])), Multiply(cone[5], d[2])));
        return cone[6] > -dot;
    }
    std::array<float, 3> delta{};
    for (std::size_t i = 0; i < 3u; ++i)
        delta[i] = static_cast<float>(Add((*state.cameraPoint)[i], -cone[i]));
    const float dot = static_cast<float>(Add(Add(Multiply(delta[0], cone[3]),
            Multiply(delta[1], cone[4])), Multiply(delta[2], cone[5])));
    auto sign = ~Bits(dot);
    if (((Bits(dot) ^ Bits(cone[6])) & 0x80000000u) == 0u) {
        // Follow the x87 stack instructions, not the decompiler's reordered sum.
        const float lengthSquared = static_cast<float>(Add(Add(
                Multiply(delta[0], delta[0]), Multiply(delta[1], delta[1])),
                Multiply(delta[2], delta[2])));
        const float difference = static_cast<float>(Add(Multiply(dot, dot),
                -Multiply(Multiply(cone[6], cone[6]), lengthSquared)));
        sign ^= Bits(difference);
    }
    return (sign & 0x80000000u) == 0u;
}

inline bool Occluded(const NativeWorldCullObject &object,
                     const NativeWorldObjectCullState &state) {
    for (const auto &volume : state.occlusionVolumes) {
        bool sphereInside = true;
        for (const auto &plane : volume)
            if (-object.radius < PlaneDistance(plane, object.bounds)) sphereInside = false;
        if (sphereInside) return true;
        bool boxInside = true;
        for (const auto &plane : volume)
            if (-PlaneExtent(plane, object.bounds) < PlaneDistance(plane, object.bounds)) boxInside = false;
        if (boxInside) return true;
    }
    return false;
}

inline std::optional<std::uint32_t> ClipBounds(const NativeWorldCullBox &bounds,
        float radius, const NativeWorldObjectCullState &state, std::uint32_t count) {
    if (state.insidePlanes == (1u << state.planes.size()) - 1u) return 0u;
    std::array<float, 16> distances{}, extents{};
    for (std::uint32_t i = 0; i < count; ++i) {
        if ((state.insidePlanes & (1u << i)) != 0u) continue;
        distances[i] = PlaneDistance(state.planes[i], bounds);
        if (distances[i] > radius) return std::nullopt;
    }
    for (std::uint32_t i = 0; i < count; ++i) {
        if ((state.insidePlanes & (1u << i)) != 0u) continue;
        extents[i] = PlaneExtent(state.planes[i], bounds);
        if (extents[i] < distances[i]) return std::nullopt;
    }
    std::uint32_t clip = 0u;
    for (std::uint32_t i = state.basePlaneCount; i < count; ++i) {
        if ((state.insidePlanes & (1u << i)) == 0u &&
                -radius <= distances[i] && -extents[i] <= distances[i])
            clip |= 1u << (i - state.basePlaneCount);
    }
    return clip;
}

inline std::optional<std::uint32_t> ClipPlanes(const NativeWorldCullObject &object,
        const NativeWorldObjectCullState &state) {
    if (!object.shaderRequirements) return std::nullopt;
    const auto requirements = *object.shaderRequirements;
    const auto count = (requirements & 0x40000000u) != 0u || (requirements & 0x7cu) >= 0x78u ?
            state.basePlaneCount : static_cast<std::uint32_t>(state.planes.size());
    return ClipBounds(object.bounds, object.radius, state, count);
}

} // namespace world_object_cull_detail

struct NativeWorldObjectVisual {
    std::array<float, 3> center{};
    // Unlocated mode-zero TreePacked keeps the camera location unchanged.
    std::optional<std::array<float, 12>> world = std::nullopt;
    // High-detail trees retain their root parent in world and push each
    // local after composing that parent with the camera, not before it.
    std::vector<std::array<float, 12>> localTransforms{};
};

struct NativeWorldPackedMipBinding {
    std::uint32_t selectorIndex = UINT32_MAX;
    std::uint32_t lastLevel = 0u;
};

struct NativeWorldPackedSubmission {
    std::uint32_t nonMipSplitCount = 0u;
    // One native visual split per sourceInstanceIndices entry. Unsupported
    // multi-instance registrations must not be flattened into guessed splits.
    std::vector<NativeWorldPackedMipBinding> splitMips;
};

struct NativeWorldPlaneCullObject {
    NativeWorldCullBox bounds{};
    float radius = 0.0f;
    std::vector<std::uint32_t> sourceInstanceIndices;
    // The provider's stored local center and retained tree location, not its
    // transformed culling box. Absent when the visual cannot be reconstructed.
    std::optional<NativeWorldObjectVisual> visual = std::nullopt;
    std::optional<NativeWorldPackedSubmission> packedSubmission = std::nullopt;
    // Ordinary archive-loaded trees, before any subvisual animation rewrite.
    std::optional<NativeWorldSplitRange> ordinarySplits = std::nullopt;
    // UpdateBBoxAndFaceCull sets only the two caps to 2 when visual +76 is
    // null. The other twelve words are unspecified and must not be invented.
    // False means unknown, not an enabled cone. High-MIP callbacks bypass
    // this physical-object gate and leave the field unknown.
    bool nativeFaceCullDisabled = false;
    // AddTree stores the physical ordinary member's parent at +96. An
    // engaged binding with UINT32_MAX means known no parent; absent is unknown.
    std::optional<NativeWorldPackedMipBinding> ordinaryMipBinding = std::nullopt;
    std::optional<std::uint32_t> sourceShaderFlags = std::nullopt;
    bool packed = false;
};

struct NativeWorldHighMipVisual {
    std::uint32_t selectorIndex = UINT32_MAX;
    std::uint32_t level = UINT32_MAX;
    NativeWorldPlaneCullObject object;
};

struct NativeWorldPlaneCullScene {
    NativeWorldCullScene grid;
    std::vector<std::vector<NativeWorldPlaneCullObject>> cells;
    std::vector<NativeWorldPlaneCullObject> outside;
    std::size_t instanceCount = 0u;
    // CellAreAllMipLow's record order, before either physical object buffer.
    std::vector<std::vector<NativeWorldHighMipVisual>> highMipCells;
    std::vector<NativeWorldHighMipVisual> highMipOutside;
    // AddNewSolid's retained EShadowCaster values at manager +116/+120.
    std::optional<std::array<std::uint32_t, 2>> shadowCasterStates;
    // Which sources have registrations (NativeWorldPlaneSources' starting
    // point, without and with the high-detail trees), made on first use.
    struct Registered {
        std::once_flag made;
        std::vector<std::uint8_t> sources[2];
        // NativeWorldPlaneVisibility's start: 0 for registered sources.
        std::once_flag visibleMade;
        std::vector<std::uint8_t> visible;
    };
    std::shared_ptr<Registered> registered = std::make_shared<Registered>();
};

inline void NativeWorldShadowCasterStateAdd(std::uint32_t &state, std::uint8_t count) {
    // ShadowCasterStateAdd (00555950): 3 is empty, 2 is mixed.
    if (state == 3u) state = count != 0u;
    else if ((state == 0u && count != 0u) || (state == 1u && count == 0u)) state = 2u;
}

// A source can have several physical registrations. Inside membership wins;
// high-detail trees inherit the owning MIP record's cell, not their own box.
inline std::vector<std::uint8_t> NativeWorldOutsideOnlySources(
        const NativeWorldPlaneCullScene &scene) {
    std::vector<std::uint8_t> result(scene.instanceCount, 0u);
    const auto mark = [&](const NativeWorldPlaneCullObject &object, std::uint8_t value) {
        for (const auto source : object.sourceInstanceIndices) {
            assert(source < result.size());
            result[source] = value;
        }
    };
    for (const auto &object : scene.outside) mark(object, 1u);
    for (const auto &tree : scene.highMipOutside) mark(tree.object, 1u);
    for (const auto &cell : scene.cells)
        for (const auto &object : cell) mark(object, 0u);
    for (const auto &cell : scene.highMipCells)
        for (const auto &tree : cell) mark(tree.object, 0u);
    return result;
}

// Native cell preorder and physical packed-before-ordinary order. This is only
// the plane gate; the caller still owns shader, cone, MIP and volume decisions.
// Optional high-detail providers retain RenderTree's separate visibility gate;
// they must not be tested against physical-object planes or appended globally.
inline std::vector<const NativeWorldPlaneCullObject *> CollectNativeWorldPlaneObjects(
        const NativeWorldPlaneCullScene &scene,
        const std::array<NativeWorldCullPlane, 6> &frustumPlanes,
        const std::vector<std::uint32_t> *activeMipLevels = nullptr,
        bool skipOutside = false) {
    assert(scene.cells.size() == scene.grid.cells.size());
    std::vector<const NativeWorldPlaneCullObject *> result;
    struct Visitor {
        const NativeWorldPlaneCullScene &scene;
        std::vector<const NativeWorldPlaneCullObject *> &result;
        const std::vector<std::uint32_t> *activeMipLevels;
        NativeWorldObjectCullState state;
        void RenderCell(std::uint32_t index, std::uint32_t mask) {
            state.insidePlanes = mask;
            if (activeMipLevels && (index == UINT32_MAX || index < scene.highMipCells.size())) {
                const auto &trees = index == UINT32_MAX ? scene.highMipOutside : scene.highMipCells[index];
                for (const auto &tree : trees) {
                    if (tree.selectorIndex < activeMipLevels->size() &&
                        tree.level == (*activeMipLevels)[tree.selectorIndex])
                        result.push_back(&tree.object);
                }
            }
            const auto &objects = index == UINT32_MAX ? scene.outside : scene.cells[index];
            for (const auto &object : objects) {
                if (!world_object_cull_detail::ClipBounds(
                            object.bounds, object.radius, state, state.basePlaneCount)) continue;
                result.push_back(&object);
            }
        }
        void UpdateVolumes(std::uint32_t, std::uint32_t, const NativeWorldCullBox &) {}
        void CopyVolumes(std::uint32_t, std::uint32_t) {}
    } visitor{scene, result, activeMipLevels, {}};
    visitor.state.planes.assign(frustumPlanes.begin(), frustumPlanes.end());
    visitor.state.basePlaneCount = static_cast<std::uint32_t>(frustumPlanes.size());
    WalkNativeWorldCullScene(scene.grid, visitor.state.planes, 0u, skipOutside, visitor);
    return result;
}

enum class NativeWorldPlaneSourceVisibility : std::uint8_t { Unknown, Rejected, Visible };

// NativeWorldPlaneSources' starting point (with the high-detail trees
// when `trees`): registered sources rejected, the others unknown.
inline const std::vector<std::uint8_t> &NativeWorldPlaneRegisteredSources(
        const NativeWorldPlaneCullScene &scene, bool trees) {
    using Visibility = NativeWorldPlaneSourceVisibility;
    std::call_once(scene.registered->made, [&] {
        for (const bool withTrees : {false, true}) {
            std::vector<std::uint8_t> &marks = scene.registered->sources[withTrees];
            marks.assign(scene.instanceCount, static_cast<std::uint8_t>(Visibility::Unknown));
            const auto mark = [&](const auto &object) {
                for (const auto index : object.sourceInstanceIndices) {
                    assert(index < marks.size());
                    marks[index] = static_cast<std::uint8_t>(Visibility::Rejected);
                }
            };
            for (const auto &object : scene.outside) mark(object);
            for (const auto &objects : scene.cells)
                for (const auto &object : objects) mark(object);
            if (!withTrees) continue;
            for (const auto &tree : scene.highMipOutside) mark(tree.object);
            for (const auto &cell : scene.highMipCells)
                for (const auto &tree : cell) mark(tree.object);
        }
    });
    return scene.registered->sources[trees];
}

// Retain unknown providers separately so callers can keep their fallback gate.
// Repeated physical/high-detail registrations OR their native visibility.
inline std::vector<NativeWorldPlaneSourceVisibility> NativeWorldPlaneSources(
        const NativeWorldPlaneCullScene &scene,
        const std::array<NativeWorldCullPlane, 6> &frustumPlanes,
        const std::vector<std::uint32_t> *activeMipLevels = nullptr,
        bool skipOutside = false) {
    using Visibility = NativeWorldPlaneSourceVisibility;
    // Registered sources start rejected.
    const std::vector<std::uint8_t> &registered = NativeWorldPlaneRegisteredSources(scene, activeMipLevels != nullptr);
    std::vector<Visibility> result(scene.instanceCount);
    std::memcpy(result.data(), registered.data(), result.size());
    for (const auto *object : CollectNativeWorldPlaneObjects(
                scene, frustumPlanes, activeMipLevels, skipOutside))
        for (const auto source : object->sourceInstanceIndices) result[source] = Visibility::Visible;
    return result;
}

// Unknown sources remain eligible for existing main-view callers.
inline std::vector<std::uint8_t> NativeWorldPlaneVisibility(
        const NativeWorldPlaneCullScene &scene,
        const std::array<NativeWorldCullPlane, 6> &frustumPlanes) {
    // (As NativeWorldPlaneSources gives them: registered sources rejected
    // but those of the objects found.)
    std::call_once(scene.registered->visibleMade, [&] {
        (void)NativeWorldPlaneSources(scene, frustumPlanes);
        const std::vector<std::uint8_t> &registered = scene.registered->sources[0];
        scene.registered->visible.resize(registered.size());
        for (std::size_t index = 0; index < registered.size(); ++index) {
            scene.registered->visible[index] =
                    registered[index] != static_cast<std::uint8_t>(NativeWorldPlaneSourceVisibility::Rejected);
        }
    });
    std::vector<std::uint8_t> result = scene.registered->visible;
    for (const auto *object : CollectNativeWorldPlaneObjects(scene, frustumPlanes))
        for (const auto source : object->sourceInstanceIndices) result[source] = 1u;
    return result;
}

// CellCullAndRenderObjects (00552110), after CellAreAllMipLow. The caller
// supplies finite native bounds/cones, refreshed MIP qualities, effective
// shaders and volume contents, with nonMipSplitCount <= splitMips.size().
// Water intersection is evaluated lazily by the native-order callback.
// Each draw, in order, to emit; prepare(i) runs once an object passes
// the visibility tests, before its mips are read (the tests read none).
template <typename WaterTest, typename Prepare, typename Emit>
void ForEachNativeWorldCellDraw(
        const std::vector<NativeWorldCullObject> &objects,
        const NativeWorldObjectCullState &state, WaterTest &&waterTest, Prepare &&prepare, Emit &&emit) {
    using namespace world_object_cull_detail;
    assert(state.planes.size() <= 16u && state.basePlaneCount <= state.planes.size());
    for (bool packed : {true, false}) {
        for (std::uint32_t i = 0; i < objects.size(); ++i) {
            const auto &object = objects[i];
            if (object.packed != packed) continue;
            const auto clip = ClipPlanes(object, state);
            if (!clip || !ConeVisible(object, state)) continue;
            if (state.waterProjection && !waterTest(i)) continue;
            if (Occluded(object, state)) continue;
            prepare(i);
            if (!packed) {
                if (!object.ordinaryMip || state.allMipLow ||
                        object.ordinaryMip->quality >= object.ordinaryMip->lastLevel)
                    emit(NativeWorldCellDraw{i, object.firstSplit, object.splitCount, *clip});
                continue;
            }
            ForEachNativeWorldPackedSplitRange(object.nonMipSplitCount, object.splitMips, state.allMipLow,
                    [&](NativeWorldSplitRange range) {
                emit(NativeWorldCellDraw{i, range.first, range.count, *clip});
            });
        }
    }
}

template <typename WaterTest>
std::vector<NativeWorldCellDraw> CollectNativeWorldCellDraws(
        const std::vector<NativeWorldCullObject> &objects,
        const NativeWorldObjectCullState &state, WaterTest &&waterTest) {
    std::vector<NativeWorldCellDraw> draws;
    ForEachNativeWorldCellDraw(objects, state, waterTest, [](std::uint32_t) {},
                               [&](const NativeWorldCellDraw &draw) { draws.push_back(draw); });
    return draws;
}

} // namespace foreverviewer
