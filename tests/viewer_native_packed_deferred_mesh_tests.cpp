#include "app/viewer/native_packed_deferred_mesh.h"

#include <cstring>
#include <iostream>

namespace {
using namespace foreverviewer;
namespace sandbox = forevervalidator::experimental;
void Check(bool value, const char *message) { if (!value) throw std::runtime_error(message); }
std::uint32_t Bits(float value) { std::uint32_t bits; std::memcpy(&bits, &value, 4); return bits; }

void Verify() {
    sandbox::PhysicsSandboxRenderScene scene;
    scene.meshes.resize(2); scene.instances.resize(2);
    for (unsigned i = 0; i < 2; ++i) {
        auto &mesh = scene.meshes[i];
        mesh.vertices.resize(3); mesh.indices = i ? std::vector<std::uint32_t>{2,1,0} : std::vector<std::uint32_t>{0,1,2};
        mesh.hasUv0 = true;
        for (unsigned v = 0; v < 3; ++v) {
            mesh.vertices[v].position = {float(v), -0.0f, float(i)};
            mesh.vertices[v].uv0 = {-float(v), float(v+i)};
        }
        // A packed split denotes the whole source, not these source splits.
        mesh.nativeVisualSplits.resize(2);
        scene.instances[i].meshIndex = i;
        scene.instances[i].worldTransform.translation = {float(i*10), 2.0f, 3.0f};
    }
    NativeVpackerPackedPrelightGroup group;
    group.sourceInstanceIndices = {1,0}; group.vertexCount = 6;
    auto merged = BuildNativePackedDeferredMesh(scene, group);
    Check(bool(merged) && merged->mesh.hasUv0 && merged->splits.size() == 2, "Packed sources did not merge");
    Check(merged->mesh.indices == std::vector<std::uint32_t>{2,1,0,3,4,5}, "Packed index order/base changed");
    Check(merged->mesh.vertices.size() == 6 && merged->mesh.vertices[0].position.x == 10.0f &&
        merged->mesh.vertices[0].position.y == 2.0f && merged->mesh.vertices[0].position.z == 4.0f &&
        merged->mesh.vertices[3].position.x == 0.0f && merged->mesh.vertices[3].position.z == 3.0f,
        "Packed source order or world transform changed");
    Check(Bits(merged->mesh.vertices[0].uv0.x) == Bits(-0.0f) && merged->mesh.vertices[1].uv0.y == 2.0f,
        "Packed UV words changed");
    const auto range = merged->Range({1,65535});
    Check(range.indexStart == 3 && range.indexCount == 3 && range.vertexMin == 3 && range.vertexCount == 3,
        "Packed source split selection changed");
    Check(merged->Range({0,0}).indexCount == 0 && merged->Range({0,2}).indexCount == 6,
        "Zero or complete split count changed");
    bool rejected = false;
    try { merged->Range({2,0}); } catch (const std::invalid_argument &) { rejected = true; }
    Check(rejected, "Out-of-range split accepted");
    group.packingMode = 2;
    Check(!BuildNativePackedDeferredMesh(scene, group), "Located packing accepted a missing frame");
    NativeVpackerPackedFrame frame;
    frame.location = {{1,0,0,0,1,0,0,0,1,100,200,300}};
    frame.sourceTransforms = {{{1,0,0,0,1,0,0,0,1,-7,0,0}}, {{1,0,0,0,1,0,0,0,1,0,0,0}}};
    group.frame = frame;
    merged = BuildNativePackedDeferredMesh(scene, group);
    Check(bool(merged) && merged->mesh.vertices[0].position.x == -7.0f &&
        Bits(merged->mesh.vertices[0].position.y) == 0u && merged->mesh.vertices[3].position.x == 0.0f,
        "Located packing repeated the retained frame or skipped identity arithmetic");
    for (unsigned invalid = 0; invalid < 16; ++invalid) {
        auto changed = scene; auto bad = group;
        if (invalid == 0) bad.vertexCount = 7;
        if (invalid == 1) bad.sourceInstanceIndices = {1,1};
        if (invalid == 2) bad.sourceInstanceIndices[0] = UINT32_MAX;
        if (invalid == 3) changed.instances[1].dynamicVehicle = true;
        if (invalid == 4) changed.instances[1].dynamicCloud = true;
        if (invalid == 5) changed.meshes[1].sprite = true;
        if (invalid == 6) changed.meshes[1].indices[0] = 3;
        if (invalid == 7) changed.meshes[1].indices.push_back(0);
        if (invalid == 8) bad.frame->sourceTransforms.pop_back();
        if (invalid == 9) bad.packingMode = 1;
        if (invalid == 10) changed.meshes[1].hasPosition1 = true;
        if (invalid == 11) bad.sourceInstanceIndices.clear();
        if (invalid == 12) bad.vertexCount = 0;
        if (invalid == 13) bad.vertexCount = 65536;
        if (invalid == 14) changed.instances[1].meshIndex = UINT32_MAX;
        if (invalid == 15) for (auto &mesh : changed.meshes) mesh.indices.clear();
        if (BuildNativePackedDeferredMesh(changed, bad))
            throw std::runtime_error("Unsupported packed geometry accepted: " + std::to_string(invalid));
    }
    scene.meshes[1].hasUv0 = false;
    merged = BuildNativePackedDeferredMesh(scene, group);
    Check(bool(merged) && !merged->mesh.hasUv0, "Missing source UVs were fabricated");

    scene.meshes[1].vertices.resize(65532);
    scene.meshes[1].indices = {0, 1, 65531};
    group.packingMode = 0; group.vertexCount = 65535; group.frame.reset();
    merged = BuildNativePackedDeferredMesh(scene, group);
    Check(bool(merged) && merged->mesh.indices == std::vector<std::uint32_t>{0,1,65531,65532,65533,65534},
        "Native 16-bit vertex capacity or index base changed");
    const auto tail = merged->Range({1,1});
    Check(tail.indexStart == 3 && tail.indexCount == 3 && tail.vertexMin == 65532 && tail.vertexCount == 3,
        "Last packed split lost its high vertex base");
}
} // namespace

int main() {
    try { Verify(); std::cout << "Packed deferred positions, source order, split ranges and rejection checks passed.\n"; }
    catch (const std::exception &error) { std::cerr << error.what() << '\n'; return 1; }
}
