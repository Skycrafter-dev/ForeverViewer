#include "app/viewer/crowd/crowd_mesh_cache.h"

#include <cstdio>

int main() {
    using namespace foreverviewer;
    using namespace foreverviewer::crowd;
    const auto check = [](bool ok, const char *why) {
        if (!ok) std::fprintf(stderr, "%s\n", why);
        return ok;
    };

    CrowdMesh mesh;
    mesh.levels = 2u;
    mesh.levelError[1] = 0.125f;
    mesh.levelTriangles[0] = 3u;
    mesh.levelTriangles[1] = 2u;
    mesh.parts = {{0u, 3u, 0u, 1u, true, 0u, 0u}, {3u, 3u, 1u, 1u, false, 1u, 2u}};
    mesh.boxCenter = glm::vec3(1.0f, 2.0f, 3.0f);
    mesh.boxHalf = glm::vec3(4.0f, 5.0f, 6.0f);
    mesh.rayClasses = {{true, 0u, 0u, 2u, false, -1, {}}, {false, 1u, 2u, 1u, false, 1, {1u, 1u}}};
    mesh.words = {1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u};
    mesh.rayTriangles = {0u, 1u, 2u, 1u, 2u, 3u, 3u, 4u, 5u};
    mesh.rayTriangleClusters = {0u, 1u, 0x80000000u};
    mesh.casterLevels.push_back({0.125f, 2u, false, {}, {{0u, 3u}, {3u, 3u}}});

    const auto bytes = SaveCrowdMesh(mesh);
    CrowdMesh restored;
    if (!check(LoadCrowdMesh(bytes, restored), "could not load latest layout") ||
        !check(restored.rayClasses.size() == 2u, "lost a ray class") ||
        !check(restored.rayClasses[0].animatedPart == -1 && restored.rayClasses[0].parts.empty(),
               "rigid geometry gained an animation") ||
        !check(restored.rayClasses[1].animatedPart == 1 && restored.rayClasses[1].parts == mesh.rayClasses[1].parts,
               "warm cache lost animated group mapping") ||
        !check(SaveCrowdMesh(restored) == bytes, "bytes changed across a round trip")) return 1;

    auto legacy = bytes;
    const std::uint32_t obsolete = 1u;
    std::memcpy(legacy.data(), &obsolete, sizeof obsolete);
    if (!check(!LoadCrowdMesh(legacy, restored), "accepted the obsolete layout without animated groups")) return 1;
    auto truncated = bytes;
    truncated.pop_back();
    if (!check(!LoadCrowdMesh(truncated, restored), "accepted truncated data") ||
        !check(SaveCrowdMesh(restored) == bytes, "failed load overwrote the mesh")) return 1;

    auto parts = std::vector<CrowdPartSource>{{{0.0f, 1.0f, 2.0f}, {0u, 1u, 2u}, true, 0u, 0u}};
    const auto shape = CrowdMeshShape(parts);
    auto changed = parts;
    changed[0].cullBack = false;
    if (!check(CrowdMeshShape(changed) != shape, "cull mode is missing from the cache identity")) return 1;
    changed = parts;
    changed[0].environment = 1;
    if (!check(CrowdMeshShape(changed) != shape, "environment is missing from the cache identity")) return 1;
    changed = parts;
    changed[0].group = 2;
    if (!check(CrowdMeshShape(changed) != shape, "animated grouping is missing from the cache identity")) return 1;
    return 0;
}
