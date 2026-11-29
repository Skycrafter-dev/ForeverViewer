#include "app/viewer/native_world_object_culling.h"
#include "app/viewer/native_world_water.h"

#include <iostream>

int main() {
    using namespace foreverviewer;
    NativeWorldWaterRegion region{16, 16, 1, {{0, 0}}, {{1, 1}}};
    using world_water_detail::CellCoordIsInside;
    using world_water_detail::CellCoordToIndices;
    if (!CellCoordIsInside(region, {{0, 0}}) || CellCoordIsInside(region, {{16, 0}}) ||
            CellCoordIsInside(region, {{0, 16}}) || CellCoordIsInside(region, {{-1, 0}})) return 1;
    if (CellCoordToIndices(region, {{1, 3}}) != std::array<std::int32_t, 2>{{0, 2}} ||
            CellCoordToIndices(region, {{2, 4}}) != std::array<std::int32_t, 2>{{2, 4}}) return 2;
    if (CellCoordToIndices(region, {{std::nextafter(1.0f, 2.0f), -100}}) !=
            std::array<std::int32_t, 2>{{1, 0}} ||
            CellCoordToIndices(region, {{100, 1e30f}}) != std::array<std::int32_t, 2>{{15, 0}}) return 3;

    std::array<float, 6> bounds{{4, 2, 4, 1, 1, 1}};
    const std::array<float, 3> camera{{0, 0, 0}};
    std::array<std::uint32_t, 256> cells{};
    std::vector<std::uint32_t> reads;
    auto cellValue = [&](std::uint32_t index) { reads.push_back(index); return cells.at(index); };
    if (NativeWorldProjectionHitsWater(region, bounds, camera, cellValue)) return 4;
    const std::vector<std::uint32_t> corners{17, 16, 68, 66, 1, 0, 36, 34};
    if (reads.size() != 33u || !std::equal(corners.begin(), corners.end(), reads.begin())) return 5;
    for (std::uint32_t y = 0; y < 5u; ++y)
        for (std::uint32_t x = 0; x < 5u; ++x)
            if (reads[8u + y * 5u + x] != y * 16u + x) return 6;

    // No projected corner touches this cell; only the interior rectangle finds it.
    cells[51] = 0x10000u;
    reads.clear();
    if (!NativeWorldProjectionHitsWater(region, bounds, camera, cellValue) ||
            reads.size() != 27u || reads.back() != 51u) return 7;
    cells.fill(0);
    cells[0] = 1;
    region.waterHeight = std::nextafter(0.01f, 0.0f);
    reads.clear();
    if (NativeWorldProjectionHitsWater(region, bounds, camera, cellValue) || !reads.empty()) return 8;
    region.waterHeight = 0.01f;
    if (!NativeWorldProjectionHitsWater(region, bounds, camera, cellValue)) return 9;
    cells.fill(0);
    bounds = {{0, 0.01f, 0, 0, 0, 0}};
    if (NativeWorldProjectionHitsWater(region, bounds, camera, cellValue)) return 10;
    bounds[1] = std::nextafter(0.01f, 0.0f);
    reads.clear();
    if (!NativeWorldProjectionHitsWater(region, bounds, camera, cellValue) || !reads.empty()) return 11;
    region.waterHeight = 1;
    bounds = {{-4, 2, 4, 1, 1, 1}};
    if (!NativeWorldProjectionHitsWater(region, bounds, camera, cellValue) || !reads.empty()) return 12;

    NativeWorldCullObject object;
    object.bounds = {{4, 2, 4, 1, 1, 1}};
    object.shaderRequirements = 0;
    NativeWorldObjectCullState state;
    state.waterProjection = true;
    auto water = [&](std::uint32_t) {
        return NativeWorldProjectionHitsWater(region, object.bounds, camera, cellValue);
    };
    if (!CollectNativeWorldCellDraws({object}, state, water).empty()) return 13;
    cells[51] = 1;
    if (CollectNativeWorldCellDraws({object}, state, water).size() != 1u) return 14;
    std::cout << "Native water projection, nearest-even cells and interior occupancy passed.\n";
    return 0;
}
