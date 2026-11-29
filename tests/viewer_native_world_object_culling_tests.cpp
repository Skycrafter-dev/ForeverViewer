#include "app/viewer/native_world_object_culling.h"

#include <iostream>

namespace {
float Float(std::uint32_t bits) {
    float result;
    std::memcpy(&result, &bits, sizeof result);
    return result;
}
foreverviewer::NativeWorldCullObject Object(bool packed) {
    foreverviewer::NativeWorldCullObject result;
    result.packed = packed;
    result.bounds = {{0, 0, 0, 1, 1, 1}};
    result.radius = 2;
    result.shaderRequirements = 0;
    result.firstSplit = 7;
    result.splitCount = 4;
    return result;
}
}

int main() {
    using namespace foreverviewer;
    NativeWorldObjectCullState state;
    state.cameraPoint = {{0, 0, 10}};
    state.planes = {{{1, 0, 0, 0, 1, 0, 0}}, {{1, 0, 0, 0, 1, 0, 0}}};
    state.basePlaneCount = 1;
    state.waterProjection = true;
    std::vector<NativeWorldCullObject> objects{Object(false), Object(true), Object(false), Object(true)};
    objects[0].ordinaryMip = NativeWorldObjectMip{0, 1};
    objects[1].nonMipSplitCount = 1;
    objects[1].splitMips = {{0, 0}, {1, 1}, {0, 1}, {1, 1}, {1, 1}, {0, 1}, {1, 1}};
    objects[3].shaderRequirements.reset();
    std::vector<std::uint32_t> waterCalls;
    auto water = [&](std::uint32_t i) { waterCalls.push_back(i); return true; };
    auto draws = CollectNativeWorldCellDraws(objects, state, water);
    if (draws.size() != 4u || waterCalls != std::vector<std::uint32_t>{1, 0, 2}) return 1;
    const std::array<std::uint16_t, 4> starts{{0, 3, 6, 7}}, counts{{2, 2, 1, 4}};
    for (std::size_t i = 0; i < draws.size(); ++i) {
        if (draws[i].objectIndex != (i < 3u ? 1u : 2u) || draws[i].firstSplit != starts[i] ||
                draws[i].splitCount != counts[i] || draws[i].clipPlanes != 1u) return 2;
    }
    state.allMipLow = true;
    draws = CollectNativeWorldCellDraws(objects, state, water);
    if (draws.size() != 3u || draws[0].firstSplit || draws[0].splitCount != 7u || draws[1].objectIndex) return 3;
    objects[1].shaderRequirements = 0x78;
    draws = CollectNativeWorldCellDraws(objects, state, water);
    if (draws[0].clipPlanes) return 4;
    objects = {Object(false)};
    objects[0].faceCullCones[0] = {{0, 0, 0, 0, 0, 1, 0}};
    waterCalls.clear();
    if (!CollectNativeWorldCellDraws(objects, state, water).empty() || !waterCalls.empty()) return 5;
    state.cameraPoint = {{0, 0, -10}};
    if (CollectNativeWorldCellDraws(objects, state, water).size() != 1u) return 6;
    state.cameraPoint.reset();
    state.cameraDirection = {{0, 0, 0}};
    if (!CollectNativeWorldCellDraws(objects, state, water).empty()) return 7;
    objects[0].shaderRequirements = 0x400;
    if (CollectNativeWorldCellDraws(objects, state, water).size() != 1u) return 8;
    state.occlusionVolumes = {{{{1, 0, 0, -3, 1, 0, 0}}}};
    waterCalls.clear();
    if (!CollectNativeWorldCellDraws(objects, state, water).empty() || waterCalls != std::vector<std::uint32_t>{0}) return 9;
    state.occlusionVolumes = {{}};
    if (!CollectNativeWorldCellDraws(objects, state, water).empty()) return 10;
    state.occlusionVolumes.clear();
    state.insidePlanes = 3;
    draws = CollectNativeWorldCellDraws(objects, state, water);
    if (draws.size() != 1u || draws[0].clipPlanes) return 11;
    if (!CollectNativeWorldCellDraws(objects, state, [](auto) { return false; }).empty()) return 12;
    // Native boundary: reordering the squared-distance sum admits this object.
    state = {};
    state.cameraPoint = {{Float(0xc60b07bfu), Float(0x45ad746cu), Float(0x4529e5e8u)}};
    objects = {Object(false)};
    objects[0].faceCullCones[0] = {{0, 0, 0, Float(0xbf260671u),
            Float(0x3ea08372u), Float(0x3f31917cu), Float(0x3f5e080fu)}};
    if (!CollectNativeWorldCellDraws(objects, state, water).empty()) return 13;
    objects[0].packed = true;
    objects[0].splitMips = {{0, 0}};
    if (!CollectNativeWorldCellDraws(objects, state, water).empty()) return 14;
    NativeWorldPlaneCullScene scene;
    scene.instanceCount = 4u;
    scene.grid.outsideCell = NativeWorldCullCell{};
    scene.grid.outsideCell->kind = NativeWorldCullCell::Kind::Objects;
    scene.outside = {
            {{{10, 0, 0, 1, 1, 1}}, 2.0f, {0, 1}},
            {{{1, 0, 0, 1, 1, 1}}, 2.0f, {1, 2}}};
    std::array<NativeWorldCullPlane, 6> planes{};
    planes[0] = {{1, 0, 0, 0, 1, 0, 0}};
    if (NativeWorldPlaneVisibility(scene, planes) !=
            std::vector<std::uint8_t>{0, 1, 1, 1}) return 15;
    // Native touching boxes pass; multiple registrations OR their visibility,
    // while the unregistered source retains its existing draw eligibility.
    if (NativeWorldObjectBoundsRadius({{0, 0, 0, 3, 4, 0}}) != 5.0f) return 16;
    // Captured UpdateBBoxAndFaceCull: adding z*z before y*y loses one ULP.
    if (world_object_cull_detail::Bits(NativeWorldObjectBoundsRadius(
                {{0, 0, 0, Float(0x415e19d6u), Float(0x3f930176u), Float(0x413258ecu)}})) !=
            0x418eb7efu) return 17;
    scene.highMipOutside = {
            {1u, 0u, {{{100, 0, 0, 1, 1, 1}}, 2.0f, {3}}},
            {0u, 1u, {{{100, 0, 0, 1, 1, 1}}, 2.0f, {0}}},
            {1u, 1u, {{{100, 0, 0, 1, 1, 1}}, 2.0f, {1}}},
            {8u, 0u, {{{100, 0, 0, 1, 1, 1}}, 2.0f, {2}}}};
    const std::vector<std::uint32_t> levels{1u, 0u};
    auto ordered = CollectNativeWorldPlaneObjects(scene, planes, &levels);
    if (ordered.size() != 3u || ordered[0] != &scene.highMipOutside[0].object ||
        ordered[1] != &scene.highMipOutside[1].object || ordered[2] != &scene.outside[1]) return 18;
    // Physical visibility must not consume tree boxes, and legacy callers do
    // not include high callbacks. Their separate RenderTree gate owns these.
    if (CollectNativeWorldPlaneObjects(scene, planes).size() != 1u ||
        NativeWorldPlaneVisibility(scene, planes) != std::vector<std::uint8_t>{0, 1, 1, 1}) return 19;
    scene = {};
    scene.grid.outsideCell = NativeWorldCullCell{};
    scene.grid.outsideCell->kind = NativeWorldCullCell::Kind::Objects;
    scene.grid.levels.resize(2u);
    scene.grid.levels[0].rowStride = scene.grid.levels[0].layerStride = 2u;
    scene.grid.levels[0].childShifts = {{1u, 0u, 0u}};
    scene.grid.levels[1].firstCell = 2u;
    scene.grid.cells.resize(3u);
    scene.cells.resize(3u);
    scene.highMipCells.resize(3u);
    for (std::uint32_t i = 0u; i < 3u; ++i) {
        scene.grid.cells[i].kind = NativeWorldCullCell::Kind::Objects;
        scene.cells[i] = {{{}, 0.0f, {i * 10u}}};
        scene.highMipCells[i] = {{1u, 0u, {{}, 0.0f, {i * 10u + 1u}}}};
    }
    scene.outside = {{{}, 0.0f, {90u}}};
    scene.highMipOutside = {{1u, 0u, {{}, 0.0f, {91u}}}};
    ordered = CollectNativeWorldPlaneObjects(scene, {}, &levels);
    std::vector<std::uint32_t> sourceOrder;
    for (const auto *object : ordered) sourceOrder.push_back(object->sourceInstanceIndices.front());
    if (sourceOrder != std::vector<std::uint32_t>{91u, 90u, 21u, 20u, 1u, 0u, 11u, 10u}) return 20;
    scene.instanceCount = 94u;
    scene.outside.push_back({{}, 0.0f, {0u, 1u}});
    scene.highMipOutside.push_back({0u, 0u, {{}, 0.0f, {10u, 11u}}});
    const auto outside = NativeWorldOutsideOnlySources(scene);
    for (std::uint32_t i = 0; i < outside.size(); ++i)
        if (outside[i] != (i == 90u || i == 91u)) return 21;
    std::uint32_t casterState = 3u;
    NativeWorldShadowCasterStateAdd(casterState, 7u);
    if (casterState != 1u) return 22;
    NativeWorldShadowCasterStateAdd(casterState, 255u);
    if (casterState != 1u) return 23;
    NativeWorldShadowCasterStateAdd(casterState, 0u);
    NativeWorldShadowCasterStateAdd(casterState, 1u);
    if (casterState != 2u) return 24;
    using Visibility = NativeWorldPlaneSourceVisibility;
    auto sources = NativeWorldPlaneSources(scene, {}, &levels, true);
    if (sources[90] != Visibility::Rejected || sources[91] != Visibility::Rejected ||
        sources[0] != Visibility::Visible || sources[11] != Visibility::Visible ||
        sources[93] != Visibility::Unknown) return 25;
    sources = NativeWorldPlaneSources(scene, {}, nullptr, true);
    if (sources[91] != Visibility::Unknown || sources[1] != Visibility::Rejected ||
        sources[10] != Visibility::Visible || sources[93] != Visibility::Unknown) return 26;
    // A high-detail provider bypasses the physical box test, but not its cell.
    sources = NativeWorldPlaneSources(scene, {}, &levels);
    if (sources[90] != Visibility::Visible || sources[91] != Visibility::Visible) return 27;
    if (CollectNativeWorldPlaneObjects(scene, {}, &levels, true).size() != 6u) return 28;
    // Original CellCullAndRenderObjects rejects base planes before choosing
    // the callback's delayed buffer. Opaque, output-alpha, real and custom
    // shader requirements all retain the same physical geometry rejection.
    state = {};
    state.planes = {{{1, 0, 0, 0, 1, 0, 0}}};
    state.basePlaneCount = 1u;
    for (const auto requirements : {0u, 0xb000ec00u, 0x80u, 0x100u, 0x40000u}) {
        for (bool packed : {false, true}) {
            objects = {Object(packed)};
            objects[0].shaderRequirements = requirements;
            objects[0].bounds[0] = 10.0f;
            objects[0].nonMipSplitCount = 1u;
            objects[0].splitMips = {{0u, 0u}};
            if (!CollectNativeWorldCellDraws(objects, state, [](auto) { return true; }).empty()) return 29;
            objects[0].bounds[0] = 1.0f;
            if (CollectNativeWorldCellDraws(objects, state, [](auto) { return true; }).size() != 1u) return 30;
        }
    }
    std::cout << "Native object gates, clipping masks and packed MIP runs passed.\n";
    return 0;
}
