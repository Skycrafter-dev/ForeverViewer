#include "app/viewer/native_world_visibility.h"

#include <iostream>
#include <tuple>

namespace {
struct Visitor {
    std::vector<std::pair<std::uint32_t, std::uint32_t>> rendered;
    std::vector<std::tuple<std::uint32_t, std::uint32_t, bool>> volumes;
    void RenderCell(std::uint32_t index, std::uint32_t mask) { rendered.emplace_back(index, mask); }
    void UpdateVolumes(std::uint32_t level, std::uint32_t parent, const foreverviewer::NativeWorldCullBox &) {
        volumes.emplace_back(level, parent, true);
    }
    void CopyVolumes(std::uint32_t to, std::uint32_t from) { volumes.emplace_back(to, from, false); }
};
}

int main() {
    using namespace foreverviewer;
    std::vector<NativeWorldCullPlane> planes{{{1, 0, 0, 0, 1, 0, 0}}};
    std::uint32_t mask = 0x42;
    if (NativeWorldCellIsVisible(planes, {{2, 0, 0, 1, 1, 1}}, 1, 1, mask) || mask != 0x42) return 1;
    if (!NativeWorldCellIsVisible(planes, {{1, 0, 0, 1, 1, 1}}, 1, 1, mask) || mask) return 2;
    if (!NativeWorldCellIsVisible(planes, {{-1, 0, 0, 1, 1, 1}}, 1, 1, mask) || mask) return 3;
    if (!NativeWorldCellIsVisible(planes, {{-2, 0, 0, 1, 1, 1}}, 1, 1, mask) || mask != 1) return 4;
    mask = 0x42;
    if (!NativeWorldCellIsVisible(planes, {{2, 0, 0, 3, 1, 1}}, 4, 1, mask) || mask != 0x42) return 5;
    if (NativeWorldCellIsVisible(planes, {{2, 0, 0, 1, 1, 1}}, 4, 1, mask) || mask != 0x42) return 6;
    if (!NativeWorldCellIsVisible({}, {{0, 0, 0, 0, 0, 0}}, 1, 0, mask) || mask) return 7;

    NativeWorldCullScene scene;
    scene.bounds = {{-10, 0, 0, 1, 1, 1}};
    scene.levels.resize(2);
    scene.levels[0].rowStride = 2;
    scene.levels[0].layerStride = 4;
    scene.levels[0].childShifts = {{1, 1, 1}};
    scene.levels[1].radius = 2;
    scene.levels[1].minimumExtent = 1;
    scene.cells.resize(9);
    for (auto &cell : scene.cells) {
        cell.kind = NativeWorldCullCell::Kind::Objects;
        cell.bounds = {{0, 0, 0, 1, 1, 1}};
        cell.visibilityFlags = 2;
    }
    scene.cells[1].kind = NativeWorldCullCell::Kind::Empty;
    scene.cells[2].kind = NativeWorldCullCell::Kind::Branch;
    scene.cells[3].visibilityFlags = 1;
    scene.cells[4].bounds[3] = -1;
    scene.outsideCell = scene.cells[0];
    planes.push_back({{0, 1, 0, -10, 0, 1, 0}});
    Visitor visitor;
    WalkNativeWorldCullScene(scene, planes, 2, false, visitor);
    const std::vector<std::pair<std::uint32_t, std::uint32_t>> expected{
        {UINT32_MAX, 0}, {8, 3}, {0, 1}, {4, 1}, {5, 1}, {6, 1}, {7, 1}};
    if (visitor.rendered != expected) return 8;
    if (visitor.volumes.size() != 13u) return 9;
    visitor = {};
    WalkNativeWorldCullScene(scene, planes, 2, true, visitor);
    if (visitor.rendered.size() != expected.size() - 1u || visitor.rendered.front().first != 8u) return 10;
    std::cout << "Native cell plane masks and octree traversal passed.\n";
    return 0;
}
