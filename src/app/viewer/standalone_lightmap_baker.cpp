#include "app/viewer/standalone_lightmap_baker.h"

#include "app/viewer/lightmap/bake_internal.h"
#include "app/viewer/lightmap_bake_passes.h"
#include "format/materials/encoded_texture.h"
#include "app/viewer/native_directional_shadow.h"
#include "app/viewer/native_lightmap_layout.h"
#include "app/viewer/native_render_geometry.h"
#include "app/viewer/native_shadow_slope.h"
#include "app/viewer/native_unit_vectors.h"
#include "app/viewer/native_world_grid_bounds.h"
#include "app/viewer/world_light_binding.h"
#include "engine/core/binary32_math.h"
#include "engine/rendering/native_camera_view.h"
#include "engine/rendering/native_visual_transform.h"
#include "engine/rendering/plug_tree_visual_mip_selection.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cfloat>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <iomanip>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <numeric>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <future>
#include <thread>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#ifndef _WIN32
#include <unistd.h>
#endif

#if ((defined(__i386__) || defined(__x86_64__)) && \
        (defined(__GNUC__) || defined(__clang__)) && defined(__SSE2__)) || \
        defined(_M_X64)
#define FOREVERVIEWER_STANDALONE_LIGHTMAP_SSE2 1
#include <emmintrin.h>
#include <xmmintrin.h>
#else
#define FOREVERVIEWER_STANDALONE_LIGHTMAP_SSE2 0
#endif

#if defined(_MSC_VER) && !defined(__clang__)
#include <intrin.h>
static inline int __builtin_ctzll(unsigned long long value) {
    unsigned long index = 0;
    _BitScanForward64(&index, value);
    return static_cast<int>(index);
}
#endif

#include <glm/glm.hpp>

namespace sandbox = forevervalidator::experimental;

namespace foreverviewer {
using namespace lightmap_bake;




bool BakeStandaloneLightMap(
        const sandbox::PhysicsSandboxRenderScene &scene,
        const StandaloneLightMapBakeOptions &options,
        StandaloneLightMapBakeResult *result,
        std::string *diagnostic) {
    const auto bakeStart = std::chrono::steady_clock::now();
    const bool profileStages = std::getenv("FV_LOAD_PROFILE") != nullptr;
    auto stageClock = bakeStart;
    const auto stage = [&](const char *name) {
        if (!profileStages) return;
        const auto now = std::chrono::steady_clock::now();
        std::fprintf(stderr, "bake-stage %s %.3fs\n", name, std::chrono::duration<double>(now - stageClock).count());
        stageClock = now;
    };
    if (result == nullptr || options.atlasSize == 0u ||
        options.shadowMapSize < 4u || options.shadowMapSize > 8192u ||
        options.shadowMapSize % PreparedOrthographicProjection::TileSize != 0u ||
        StandaloneLightMapAmbientSampleCount(options.lightMapCompute) == 0u) {
        SetDiagnostic(diagnostic, "standalone light-map request is invalid");
        return false;
    }
    if (options.atlasSize > 8192u) {
        SetDiagnostic(diagnostic, "standalone light-map atlas exceeds 8192");
        return false;
    }

    if (const char *traceCaster =
                std::getenv("FOREVERVIEWER_LIGHTMAP_TRACE_CASTER_INSTANCE")) {
        char *end = nullptr;
        const unsigned long parsed = std::strtoul(traceCaster, &end, 10);
        if (end != traceCaster && *end == '\0' &&
            parsed < scene.instances.size()) {
            const std::size_t instanceIndex = static_cast<std::size_t>(parsed);
            const auto &instance = scene.instances[instanceIndex];
            if (instance.materialIndex < scene.materials.size()) {
                const auto &material = scene.materials[instance.materialIndex];
                std::fprintf(
                        stderr,
                        "standalone lightmap caster instance=%zu "
                        "staticWorld=%u staticVision=%u shaderWord=%04x "
                        "vpackerWord=%04x shaderFlags=%08x req=%08x castsShadows=%u "
                        "vpacker=%u hasBox=%u shadowTex=%u/%u corpus=%llu "
                        "lod=%u far=%g mips=%zu treeBox=%g,%g,%g:%g,%g,%g "
                        "zoneBox=%g,%g,%g:%g,%g,%g levels=%u,%u,%u "
                        "block=%s object=%s material=%s\n",
                        instanceIndex,
                        StaticWorldInstance(instance) ? 1u : 0u,
                        instance.staticVisionCorpus ? 1u : 0u,
                        material.shaderVisibleId & 0xffffu,
                        instance.vpackerShaderVisibleId & 0xffffu,
                        material.shaderFlags,
                        material.shaderRequirementFlags,
                        instance.castsShadows ? 1u : 0u,
                        NativeVpackerTreeMaterial(material) ? 1u : 0u,
                        instance.hasVpackerTreeBounds ? 1u : 0u,
                        instance.shadowTexCastedCount,
                        instance.shadowTexCastedEnabled ? 1u : 0u,
                        static_cast<unsigned long long>(instance.corpusIdentity),
                        instance.lodLevel, instance.lodFarDistance,
                        instance.mipBindings.size(),
                        instance.vpackerTreeBoundsMin.x,
                        instance.vpackerTreeBoundsMin.y,
                        instance.vpackerTreeBoundsMin.z,
                        instance.vpackerTreeBoundsMax.x,
                        instance.vpackerTreeBoundsMax.y,
                        instance.vpackerTreeBoundsMax.z,
                        scene.vpackerBoundsMin.x, scene.vpackerBoundsMin.y,
                        scene.vpackerBoundsMin.z, scene.vpackerBoundsMax.x,
                        scene.vpackerBoundsMax.y, scene.vpackerBoundsMax.z,
                        scene.vpackerLevelX, scene.vpackerLevelY,
                        scene.vpackerLevelZ,
                        instance.provenance.blockName.c_str(),
                        instance.provenance.sceneObjectId.c_str(),
                        material.sourcePath.c_str());
                for (std::size_t bitmapIndex = 0u;
                     bitmapIndex < material.bitmaps.size(); ++bitmapIndex) {
                    const auto &bitmap = material.bitmaps[bitmapIndex];
                    std::fprintf(
                            stderr,
                            "standalone lightmap caster bitmap=%zu sampler=%s "
                            "path=%s texture=%d uv=%u generated=%08x "
                            "flags=%08x/%08x\n",
                            bitmapIndex, bitmap.samplerName.c_str(),
                            bitmap.sourcePath.c_str(),
                            bitmap.textureIndex.has_value()
                                    ? static_cast<int>(*bitmap.textureIndex)
                                    : -1,
                            bitmap.textureCoordinateIndex.value_or(0u),
                            bitmap.generatedUv.value_or(0u),
                            bitmap.archivedSamplerFlags,
                            bitmap.archivedFlags50);
                }
                for (std::size_t otherIndex = 0;
                     otherIndex < scene.instances.size(); ++otherIndex) {
                    const auto &other = scene.instances[otherIndex];
                    if (other.corpusIdentity != instance.corpusIdentity) {
                        continue;
                    }
                    const auto &otherMesh = scene.meshes[other.meshIndex];
                    std::fprintf(
                            stderr,
                            "standalone lightmap caster corpusObject "
                            "instance=%zu shadowTex=%u/%u registered=%u "
                            "treeBox=%u visible=%u casts=%u static=%u lod=%u "
                            "far=%g mips=%zu mesh=%u "
                            "vertices=%zu triangles=%zu material=%s "
                            "box=%g,%g,%g:%g,%g,%g block=%s object=%s\n",
                            otherIndex, other.shadowTexCastedCount,
                            other.shadowTexCastedEnabled ? 1u : 0u,
                            other.vpackerRegisteredObject ? 1u : 0u,
                            other.hasVpackerTreeBounds ? 1u : 0u,
                            other.visible ? 1u : 0u,
                            other.castsShadows ? 1u : 0u,
                            other.staticVisionCorpus ? 1u : 0u,
                            other.lodLevel, other.lodFarDistance,
                            other.mipBindings.size(), other.meshIndex,
                            otherMesh.vertices.size(),
                            otherMesh.indices.size() / 3u,
                            other.materialIndex < scene.materials.size()
                                    ? scene.materials[other.materialIndex]
                                              .sourcePath.c_str()
                                    : "<none>",
                            other.vpackerTreeBoundsMin.x,
                            other.vpackerTreeBoundsMin.y,
                            other.vpackerTreeBoundsMin.z,
                            other.vpackerTreeBoundsMax.x,
                            other.vpackerTreeBoundsMax.y,
                            other.vpackerTreeBoundsMax.z,
                            other.provenance.blockName.c_str(),
                            other.provenance.sceneObjectId.c_str());
                    for (const auto &binding : other.mipBindings) {
                        std::fprintf(
                                stderr,
                                "standalone lightmap caster corpusBinding "
                                "instance=%zu selector=%u level=%u\n",
                                otherIndex, binding.selectorIndex,
                                binding.level);
                    }
                    constexpr std::array<Vec3, 3u> diagnosticNativeTriangle{{
                            {183.99265f, 33.47744f, 671.60236f},
                            {183.99263f, 37.72599f, 672.74072f},
                            {182.36676f, 38.14677f, 671.17041f}}};
                    std::array<float, 3u> closestVertexDistanceSquared{
                            std::numeric_limits<float>::max(),
                            std::numeric_limits<float>::max(),
                            std::numeric_limits<float>::max()};
                    std::array<Vec3, 3u> closestVertices{};
                    for (const auto &vertex : otherMesh.vertices) {
                        const Vec3 world = TransformPoint(
                                other.worldTransform,
                                ToVec3(vertex.position));
                        for (std::size_t target = 0u; target < 3u; ++target) {
                            const Vec3 delta =
                                    world - diagnosticNativeTriangle[target];
                            const float distanceSquared = Dot(delta, delta);
                            if (distanceSquared <
                                closestVertexDistanceSquared[target]) {
                                closestVertexDistanceSquared[target] =
                                        distanceSquared;
                                closestVertices[target] = world;
                            }
                        }
                    }
                    std::fprintf(
                            stderr,
                            "standalone lightmap caster corpusClosest "
                            "instance=%zu a=%g@%g,%g,%g b=%g@%g,%g,%g "
                            "c=%g@%g,%g,%g\n",
                            otherIndex,
                            std::sqrt(closestVertexDistanceSquared[0]),
                            closestVertices[0].x, closestVertices[0].y,
                            closestVertices[0].z,
                            std::sqrt(closestVertexDistanceSquared[1]),
                            closestVertices[1].x, closestVertices[1].y,
                            closestVertices[1].z,
                            std::sqrt(closestVertexDistanceSquared[2]),
                            closestVertices[2].x, closestVertices[2].y,
                            closestVertices[2].z);
                }
                constexpr std::array<Vec3, 3u> diagnosticNativeTriangle{{
                        {183.99265f, 33.47744f, 671.60236f},
                        {183.99263f, 37.72599f, 672.74072f},
                        {182.36676f, 38.14677f, 671.17041f}}};
                constexpr std::array<std::array<std::size_t, 3u>, 6u>
                        diagnosticPermutations{{
                                {{0u, 1u, 2u}}, {{0u, 2u, 1u}},
                                {{1u, 0u, 2u}}, {{1u, 2u, 0u}},
                                {{2u, 0u, 1u}}, {{2u, 1u, 0u}}}};
                for (std::size_t candidateIndex = 0u;
                     candidateIndex < scene.instances.size();
                     ++candidateIndex) {
                    const auto &candidate = scene.instances[candidateIndex];
                    if (candidate.meshIndex >= scene.meshes.size()) continue;
                    const auto &mesh = scene.meshes[candidate.meshIndex];
                    for (std::size_t triangle = 0u;
                         triangle + 2u < mesh.indices.size(); triangle += 3u) {
                        std::array<Vec3, 3u> world{};
                        bool valid = true;
                        for (std::size_t corner = 0u; corner < 3u; ++corner) {
                            const std::uint32_t vertexIndex =
                                    mesh.indices[triangle + corner];
                            if (vertexIndex >= mesh.vertices.size()) {
                                valid = false;
                                break;
                            }
                            world[corner] = TransformPoint(
                                    candidate.worldTransform,
                                    ToVec3(mesh.vertices[vertexIndex].position));
                        }
                        if (!valid) continue;
                        float best = std::numeric_limits<float>::max();
                        for (const auto &permutation : diagnosticPermutations) {
                            float error = 0.0f;
                            for (std::size_t corner = 0u; corner < 3u;
                                 ++corner) {
                                const Vec3 delta = world[corner] -
                                        diagnosticNativeTriangle[
                                                permutation[corner]];
                                error += Dot(delta, delta);
                            }
                            best = std::min(best, error);
                        }
                        if (best > 1.0e-6f) continue;
                        const auto &candidateMaterial =
                                candidate.materialIndex < scene.materials.size()
                                ? scene.materials[candidate.materialIndex]
                                : sandbox::PhysicsSandboxRenderMaterial{};
                        std::fprintf(
                                stderr,
                                "standalone lightmap caster exactTriangle "
                                "instance=%zu triangle=%zu error=%g "
                                "corpus=%llu visible=%u casts=%u registered=%u "
                                "treeBox=%u lod=%u material=%s block=%s\n",
                                candidateIndex, triangle / 3u, best,
                                static_cast<unsigned long long>(
                                        candidate.corpusIdentity),
                                candidate.visible ? 1u : 0u,
                                candidate.castsShadows ? 1u : 0u,
                                candidate.vpackerRegisteredObject ? 1u : 0u,
                                candidate.hasVpackerTreeBounds ? 1u : 0u,
                                candidate.lodLevel,
                                candidateMaterial.sourcePath.c_str(),
                                candidate.provenance.blockName.c_str());
                    }
                }
                for (const auto &binding : instance.mipBindings) {
                    if (binding.selectorIndex >= scene.mipSelectors.size()) {
                        continue;
                    }
                    const auto &selector =
                            scene.mipSelectors[binding.selectorIndex];
                    std::fprintf(
                            stderr,
                            "standalone lightmap caster mip selector=%u "
                            "level=%u bounds=%g,%g,%g:%g,%g,%g far=",
                            binding.selectorIndex, binding.level,
                            selector.boundsMin.x, selector.boundsMin.y,
                            selector.boundsMin.z, selector.boundsMax.x,
                            selector.boundsMax.y, selector.boundsMax.z);
                    for (const float farDistance :
                         selector.levelFarDistances) {
                        std::fprintf(stderr, "%g,", farDistance);
                    }
                    std::fprintf(stderr, "\n");
                }
                for (std::size_t bitmapIndex = 0u;
                     bitmapIndex < material.bitmaps.size(); ++bitmapIndex) {
                    const auto &bitmap = material.bitmaps[bitmapIndex];
                    std::fprintf(
                            stderr,
                            "standalone lightmap caster bitmap instance=%zu "
                            "index=%zu sampler=%s generated=%08x texcoord=%u "
                            "texture=%u fileGen=%u source=%s\n",
                            instanceIndex, bitmapIndex,
                            bitmap.samplerName.c_str(),
                            bitmap.generatedUv.value_or(0u),
                            bitmap.textureCoordinateIndex.value_or(0u),
                            bitmap.textureIndex.value_or(InvalidIndex),
                            bitmap.fileGenKind.value_or(InvalidIndex),
                            bitmap.sourcePath.c_str());
                }
                for (std::size_t passIndex = 0u;
                     passIndex < material.shaderPasses.size(); ++passIndex) {
                    const auto &program =
                            material.shaderPasses[passIndex].pixelProgram;
                    std::fprintf(
                            stderr,
                            "standalone lightmap caster pixel instance=%zu "
                            "pass=%zu source=%s\n%.*s\n",
                            instanceIndex, passIndex,
                            program.selectedPath.c_str(),
                            static_cast<int>(program.source.size()),
                            program.source.c_str());
                }
            } else {
                std::fprintf(stderr,
                             "standalone lightmap caster instance=%zu "
                             "invalidMaterial=%u\n",
                             instanceIndex, instance.materialIndex);
            }
            SetDiagnostic(diagnostic,
                          "standalone light-map caster instance traced");
            return false;
        }
    }

    // A cancelled bake (options.cancel) stops its workers between chunks.
    const auto bakeCancelled = [&options]() {
        return options.cancel != nullptr && options.cancel->load(std::memory_order_relaxed);
    };
    StandaloneLightMapBakeResult output;
    output.instanceMappings = BuildPreLightMappings(scene, options.atlasSize);
    if (output.instanceMappings.size() != scene.instances.size()) {
        SetDiagnostic(diagnostic, "standalone light-map packed footprint exceeds native allocation grid");
        return false;
    }
    const std::size_t texelCount =
            static_cast<std::size_t>(options.atlasSize) * options.atlasSize;
    // Per-texel CPU receiver records (CPU raster only; a GPU raster keeps
    // its receivers on the device).
    std::vector<TexelRecord> records;
    struct OverlappingRgbReceiver {
        TexelRecord record;
        std::uint32_t next = InvalidIndex;
    };
    std::vector<OverlappingRgbReceiver> overlappingRgbReceivers;
    std::vector<std::uint32_t> overlappingRgbReceiverHeads;
    if (!options.ambientDirectionalAsRedGreen) {
        overlappingRgbReceiverHeads.assign(texelCount, InvalidIndex);
    }

    stage("start");
    const auto rasterStart = std::chrono::steady_clock::now();
    std::vector<TraceTriangle> traceTriangles;
    std::vector<std::vector<std::uint32_t>> sourceTriangleIds(
            scene.instances.size());
    Aabb vpackerBounds;
    Aabb shadowVolumeBounds;
    Aabb fallbackShadowVolumeBounds;
    NativeAlignedBox nativeShadowVolumeBounds;
    std::uint64_t shadowBoundsInstances = 0u;
    std::uint64_t fallbackShadowBoundsInstances = 0u;
    std::uint64_t vpackerOrdinaryObjectCount = 0u;
    std::uint64_t vpackerMipRecordCount = 0u;
    std::uint64_t vpackerFilteredOrdinaryObjectCount = 0u;
    std::uint64_t vpackerFilteredMipRecordCount = 0u;
    std::unordered_set<std::uint32_t> vpackerFilteredMipSelectors;
    std::map<std::uint32_t, std::array<std::uint64_t, 2u>> vpackerVisibleIds;
    const NativeVpackerCullScene nativeVpackerCullScene =
            BuildNativeVpackerCullScene(scene);
    stage("vpacker-cull-scene");
    for (const auto &object : scene.vpackerObjects) {
        ++vpackerVisibleIds[object.shaderVisibleId][object.mipRecord ? 1u : 0u];
        vpackerBounds.Include(ToVec3(object.boundsMin));
        vpackerBounds.Include(ToVec3(object.boundsMax));
        if (object.mipRecord) {
            ++vpackerMipRecordCount;
        } else {
            ++vpackerOrdinaryObjectCount;
        }
        if ((object.shaderVisibleId & 0x1318u) == 0x1000u) {
            if (object.mipRecord) {
                ++vpackerFilteredMipRecordCount;
                if (object.mipSelectorIndex != UINT32_MAX) {
                    vpackerFilteredMipSelectors.insert(
                            object.mipSelectorIndex);
                }
            } else {
                ++vpackerFilteredOrdinaryObjectCount;
            }
        }
    }

    for (const auto &instance : scene.instances) {
        if (!StaticWorldInstance(instance) ||
            instance.meshIndex >= scene.meshes.size() ||
            instance.materialIndex >= scene.materials.size() ||
            (!instance.hasVpackerTreeBounds &&
             !NativeVpackerTreeMaterial(
                     scene.materials[instance.materialIndex]))) {
            continue;
        }
        if (scene.vpackerObjects.empty() && instance.hasVpackerTreeBounds) {
            // CHmsPackLightMap::RenderLighting calls AllTreesHq with its
            // (0x1318, 0x1000) visible filter. CullOrAllTreeHqCell applies
            // that filter to the effective shader on every VPacker object.
            // AddTree itself requires a visible tree with a local box/shader
            // and rejects shader visible-id bit 0x0100.  The sandbox preserves
            // the resulting SHmsVPackerObject world box explicitly; use that
            // box rather than the visual mesh AABB used by the old
            // approximation.
            vpackerBounds.Include(Vec3{
                    instance.vpackerTreeBoundsMin.x,
                    instance.vpackerTreeBoundsMin.y,
                    instance.vpackerTreeBoundsMin.z});
            vpackerBounds.Include(Vec3{
                    instance.vpackerTreeBoundsMax.x,
                    instance.vpackerTreeBoundsMax.y,
                    instance.vpackerTreeBoundsMax.z});
        }
        // Hand-authored unit scenes predate the preserved VPacker boxes. Keep
        // an equivalent mesh-bound fallback only when the whole scene lacks
        // native VPacker bounds; real replay scenes take the path above.
        const auto &mesh = scene.meshes[instance.meshIndex];
        for (unsigned corner = 0u; corner < 8u; ++corner) {
            const Vec3 local{
                    (corner & 1u) != 0u ? mesh.boundsMax.x : mesh.boundsMin.x,
                    (corner & 2u) != 0u ? mesh.boundsMax.y : mesh.boundsMin.y,
                    (corner & 4u) != 0u ? mesh.boundsMax.z : mesh.boundsMin.z};
            fallbackShadowVolumeBounds.Include(
                    TransformPoint(instance.worldTransform, local));
        }
        ++fallbackShadowBoundsInstances;
    }
    // Synthetic/legacy scenes without preserved VPacker boxes participate in
    // the first ordinary cell. Native placement below also identifies objects
    // stored in the loose octree's root-cell fallback.
    std::vector<unsigned> nativeVpackerCellLevels(scene.instances.size(), 2u);
    if (scene.hasVpackerBounds) {
        vpackerBounds.minimum = {
                scene.vpackerBoundsMin.x, scene.vpackerBoundsMin.y,
                scene.vpackerBoundsMin.z};
        vpackerBounds.maximum = {
                scene.vpackerBoundsMax.x, scene.vpackerBoundsMax.y,
                scene.vpackerBoundsMax.z};
    }
    stage("shadow-volume");
    const Vec3 vpackerHalfExtent =
            (vpackerBounds.maximum - vpackerBounds.minimum) * 0.5f;
    const unsigned levelX = scene.hasVpackerBounds
            ? scene.vpackerLevelX : 2u;
    const unsigned levelY = scene.hasVpackerBounds
            ? scene.vpackerLevelY : 2u;
    const unsigned levelZ = scene.hasVpackerBounds
            ? scene.vpackerLevelZ : 2u;
    const unsigned levelCount = std::max({levelX, levelY, levelZ}) + 1u;
    for (std::size_t instanceIndex = 0u;
         instanceIndex < scene.instances.size(); ++instanceIndex) {
        const auto &instance = scene.instances[instanceIndex];
        if (!instance.hasVpackerTreeBounds) continue;
        const Vec3 objectHalfExtent{
                (instance.vpackerTreeBoundsMax.x -
                 instance.vpackerTreeBoundsMin.x) * 0.5f,
                (instance.vpackerTreeBoundsMax.y -
                 instance.vpackerTreeBoundsMin.y) * 0.5f,
                (instance.vpackerTreeBoundsMax.z -
                 instance.vpackerTreeBoundsMin.z) * 0.5f};
        const float ratio = std::max({
                objectHalfExtent.x * static_cast<float>(1u << levelX) /
                        vpackerHalfExtent.x,
                objectHalfExtent.y * static_cast<float>(1u << levelY) /
                        vpackerHalfExtent.y,
                objectHalfExtent.z * static_cast<float>(1u << levelZ) /
                        vpackerHalfExtent.z});
        unsigned levelIndex = 0u;
        if (ratio >= 1.0f) {
            levelIndex = static_cast<unsigned>(
                    std::lrintf(std::log2(ratio) + 0.5f));
        }
        bool outside = levelIndex >= levelCount;
        if (!outside) {
            const Vec3 objectCenter{
                    (instance.vpackerTreeBoundsMin.x +
                     instance.vpackerTreeBoundsMax.x) * 0.5f,
                    (instance.vpackerTreeBoundsMin.y +
                     instance.vpackerTreeBoundsMax.y) * 0.5f,
                    (instance.vpackerTreeBoundsMin.z +
                     instance.vpackerTreeBoundsMax.z) * 0.5f};
            const unsigned countX = std::max(1u, (1u << levelX) >> levelIndex);
            const unsigned countY = std::max(1u, (1u << levelY) >> levelIndex);
            const unsigned countZ = std::max(1u, (1u << levelZ) >> levelIndex);
            const auto cellIndex = [](float center, float minimum,
                                      float halfExtent, unsigned count) {
                return static_cast<int>(std::lrintf(
                        static_cast<float>(count) * (center - minimum) /
                                (2.0f * halfExtent) - 0.5f));
            };
            const int x = cellIndex(objectCenter.x, vpackerBounds.minimum.x,
                                    vpackerHalfExtent.x, countX);
            const int y = cellIndex(objectCenter.y, vpackerBounds.minimum.y,
                                    vpackerHalfExtent.y, countY);
            const int z = cellIndex(objectCenter.z, vpackerBounds.minimum.z,
                                    vpackerHalfExtent.z, countZ);
            outside = x < 0 || y < 0 || z < 0 ||
                    x >= static_cast<int>(countX) ||
                    y >= static_cast<int>(countY) ||
                    z >= static_cast<int>(countZ);
        }
        nativeVpackerCellLevels[instanceIndex] =
                outside ? 1u : levelIndex + 2u;
    }

    // AllTreesHq walks every allocated VPacker cell, including the root-cell
    // fallback at octree+96. MIP members are located with their aggregate
    // packing box, but contribute their own object box.
    if (!scene.vpackerObjects.empty()) {
        nativeShadowVolumeBounds = NativeAllTreesHqShadowBounds(
                nativeVpackerCullScene, &shadowBoundsInstances);
        shadowVolumeBounds = nativeShadowVolumeBounds.ToAabb();
    } else {
        for (std::size_t instanceIndex = 0u;
             instanceIndex < scene.instances.size(); ++instanceIndex) {
            const auto &instance = scene.instances[instanceIndex];
            if (!instance.hasVpackerTreeBounds ||
                (instance.vpackerShaderVisibleId & 0x1318u) != 0x1000u) {
                continue;
            }
            const Vec3 minimum = ToVec3(instance.vpackerTreeBoundsMin);
            const Vec3 maximum = ToVec3(instance.vpackerTreeBoundsMax);
            shadowVolumeBounds.Include(minimum);
            shadowVolumeBounds.Include(maximum);
            nativeShadowVolumeBounds.Include(
                    NativeAlignedBox::FromMinMax(minimum, maximum));
            ++shadowBoundsInstances;
            ++vpackerFilteredOrdinaryObjectCount;
        }
    }
    if (!shadowVolumeBounds.IsValid()) {
        if (fallbackShadowBoundsInstances == 0u) {
            SetDiagnostic(diagnostic,
                          "standalone light-map has no native HQ shadow bounds");
            return false;
        }
        shadowVolumeBounds = fallbackShadowVolumeBounds;
        nativeShadowVolumeBounds =
                NativeAlignedBox::FromAabb(fallbackShadowVolumeBounds);
        if (!vpackerBounds.IsValid()) vpackerBounds = fallbackShadowVolumeBounds;
        shadowBoundsInstances = fallbackShadowBoundsInstances;
    }
    if (std::getenv("FOREVERVIEWER_LIGHTMAP_TRACE_VPACKER_IDS") != nullptr) {
        std::vector<std::pair<std::uint32_t, std::array<std::uint64_t, 2u>>> ids(
                vpackerVisibleIds.begin(), vpackerVisibleIds.end());
        std::sort(ids.begin(), ids.end(), [](const auto &a, const auto &b) {
            return a.second[0] + a.second[1] > b.second[0] + b.second[1];
        });
        std::fprintf(stderr,
                     "standalone lightmap vpacker id histogram unique=%zu\n",
                     ids.size());
        for (const auto &[id, counts] : ids) {
            std::fprintf(stderr,
                         "standalone lightmap vpacker id=%04x ordinary=%llu "
                         "mip=%llu masked=%04x match=%u\n",
                         id & 0xffffu,
                         static_cast<unsigned long long>(counts[0]),
                         static_cast<unsigned long long>(counts[1]),
                         id & 0x1318u,
                         (id & 0x1318u) == 0x1000u ? 1u : 0u);
        }
        std::fprintf(stderr,
                     "standalone lightmap vpacker filtered bounds="
                     "%g,%g,%g:%g,%g,%g ordinary=%llu mip=%llu\n",
                     shadowVolumeBounds.minimum.x, shadowVolumeBounds.minimum.y,
                     shadowVolumeBounds.minimum.z, shadowVolumeBounds.maximum.x,
                     shadowVolumeBounds.maximum.y, shadowVolumeBounds.maximum.z,
                     static_cast<unsigned long long>(vpackerFilteredOrdinaryObjectCount),
                     static_cast<unsigned long long>(vpackerFilteredMipRecordCount));
    }
    if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
        Aabb reconstructedAllTreesHqBounds;
        std::uint64_t reconstructedAllTreesHqCount = 0u;
        std::uint64_t reconstructedAllTreesHqRootRejected = 0u;
        std::uint64_t reconstructedAllTreesHqFilterRejected = 0u;
        for (std::size_t instanceIndex = 0u;
             instanceIndex < scene.instances.size(); ++instanceIndex) {
            const auto &instance = scene.instances[instanceIndex];
            if (!instance.vpackerRegisteredObject ||
                !instance.hasVpackerTreeBounds) {
                continue;
            }
            if ((instance.vpackerShaderVisibleId & 0x1318u) != 0x1000u) {
                ++reconstructedAllTreesHqFilterRejected;
                continue;
            }
            ++reconstructedAllTreesHqCount;
            reconstructedAllTreesHqBounds.Include(Vec3{
                    instance.vpackerTreeBoundsMin.x,
                    instance.vpackerTreeBoundsMin.y,
                    instance.vpackerTreeBoundsMin.z});
            reconstructedAllTreesHqBounds.Include(Vec3{
                    instance.vpackerTreeBoundsMax.x,
                    instance.vpackerTreeBoundsMax.y,
                    instance.vpackerTreeBoundsMax.z});
        }
        std::fprintf(
                stderr,
                "standalone lightmap reconstructed AllTreesHq ordinary=%llu "
                "rootRejected=%llu filterRejected=%llu bounds="
                "%g,%g,%g:%g,%g,%g\n",
                static_cast<unsigned long long>(reconstructedAllTreesHqCount),
                static_cast<unsigned long long>(
                        reconstructedAllTreesHqRootRejected),
                static_cast<unsigned long long>(
                        reconstructedAllTreesHqFilterRejected),
                reconstructedAllTreesHqBounds.minimum.x,
                reconstructedAllTreesHqBounds.minimum.y,
                reconstructedAllTreesHqBounds.minimum.z,
                reconstructedAllTreesHqBounds.maximum.x,
                reconstructedAllTreesHqBounds.maximum.y,
                reconstructedAllTreesHqBounds.maximum.z);
    }
    struct VpackerCorpusState {
        std::uint64_t identity = 0u;
        std::uint8_t physicsFlagsLow = 0u;
        bool hasObject = false;
        bool hasRootObject = false;
        bool hasOrdinaryCellObject = false;
    };
    stage("vpacker-cells");
    std::vector<VpackerCorpusState> vpackerCorpuses;
    std::unordered_map<std::uint64_t, std::size_t> vpackerCorpusIndices;
    std::size_t vpackerRegisteredInstanceCount = 0u;
    std::size_t vpackerHqRecordCount = 0u;
    std::unordered_set<std::uint32_t> vpackerMipRecords;
    for (std::size_t instanceIndex = 0u;
         instanceIndex < scene.instances.size(); ++instanceIndex) {
        const auto &instance = scene.instances[instanceIndex];
        if (std::getenv("FOREVERVIEWER_LIGHTMAP_TRACE_VPACKER_STATE") !=
                    nullptr &&
            instance.provenance.blockName == "StadiumGrassClip") {
            std::fprintf(stderr,
                         "standalone lightmap vpacker candidate instance=%zu "
                         "corpus=%llu static=%u registered=%u bounds=%u "
                         "visible=%u shader=%08x vshader=%08x physics=%u "
                         "lod=%u\n",
                         instanceIndex,
                         static_cast<unsigned long long>(
                                 instance.corpusIdentity),
                         instance.staticVisionCorpus ? 1u : 0u,
                         instance.vpackerRegisteredObject ? 1u : 0u,
                         instance.hasVpackerTreeBounds ? 1u : 0u,
                         instance.visible ? 1u : 0u,
                         instance.shaderVisibleId,
                         instance.vpackerShaderVisibleId,
                         static_cast<unsigned>(
                                 instance.shadowTexCastedCount),
                         instance.lodLevel);
        }
        if (!instance.staticVisionCorpus || instance.dynamicCloud ||
            !instance.vpackerRegisteredObject ||
            !instance.hasVpackerTreeBounds) {
            continue;
        }
        ++vpackerRegisteredInstanceCount;
        if (instance.mipBindings.empty()) {
            ++vpackerHqRecordCount;
        } else if (vpackerMipRecords.insert(
                           instance.mipBindings.front().selectorIndex)
                           .second) {
            ++vpackerHqRecordCount;
        }
        if (std::getenv("FOREVERVIEWER_LIGHTMAP_TRACE_VPACKER_STATE") !=
            nullptr) {
            std::fprintf(stderr,
                         "standalone lightmap vpacker object instance=%zu "
                         "corpus=%llu cell=%u physics=%u purpose=%u lod=%u "
                         "position=%g,%g,%g block=%s object=%s\n",
                         instanceIndex,
                         static_cast<unsigned long long>(
                                 instance.corpusIdentity),
                         nativeVpackerCellLevels[instanceIndex],
                         static_cast<unsigned>(
                                 instance.shadowTexCastedCount),
                         static_cast<unsigned>(instance.purpose),
                         instance.lodLevel,
                         instance.worldTransform.translation.x,
                         instance.worldTransform.translation.y,
                         instance.worldTransform.translation.z,
                         instance.provenance.blockName.c_str(),
                         instance.provenance.sceneObjectId.c_str());
        }
        auto [found, inserted] = vpackerCorpusIndices.emplace(
                instance.corpusIdentity, vpackerCorpuses.size());
        if (inserted) {
            vpackerCorpuses.push_back({
                    instance.corpusIdentity,
                    instance.shadowTexCastedCount});
        }
        auto &corpus = vpackerCorpuses[found->second];
        corpus.hasObject = true;
        if (nativeVpackerCellLevels[instanceIndex] == 1u) {
            corpus.hasRootObject = true;
        } else {
            corpus.hasOrdinaryCellObject = true;
        }
    }
    const auto shadowCasterStateAdd = [](int &state, bool nonzeroLowByte) {
        if (state == 0) {
            if (nonzeroLowByte) state = 2;
        } else if (state == 1) {
            if (!nonzeroLowByte) state = 2;
        } else if (state == 3) {
            state = nonzeroLowByte ? 1 : 0;
        }
    };
    int directionalVpackerState = 3;
    int ambientVpackerState = 3;
    std::unordered_set<std::uint64_t> vpackerCasterCorpuses;
    for (const VpackerCorpusState &corpus : vpackerCorpuses) {
        if (!corpus.hasObject) continue;
        vpackerCasterCorpuses.insert(corpus.identity);
        shadowCasterStateAdd(
                directionalVpackerState, corpus.physicsFlagsLow != 0u);
        // AddNewSolid always folds a non-empty AddTree result into the
        // directional state. The ambient state is narrower: native updates it
        // only when every returned object was placed below the VPacker root
        // cell (vision-data values >= 2).
        if (corpus.hasOrdinaryCellObject && !corpus.hasRootObject) {
            shadowCasterStateAdd(
                    ambientVpackerState, corpus.physicsFlagsLow != 0u);
        }
    }
    const bool directionalUsesVpacker = directionalVpackerState == 1;
    const bool ambientUsesVpacker = ambientVpackerState == 1;
    if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
        std::fprintf(stderr, "standalone lightmap grid bounds=%g,%g,%g:%g,%g,%g levels=%u,%u,%u\n",
                     scene.vpackerBoundsMin.x, scene.vpackerBoundsMin.y, scene.vpackerBoundsMin.z,
                     scene.vpackerBoundsMax.x, scene.vpackerBoundsMax.y, scene.vpackerBoundsMax.z,
                     scene.vpackerLevelX, scene.vpackerLevelY, scene.vpackerLevelZ);
    }
    // Shadow_RenderCaster forwards shadow flag 0x400 only for the ambient
    // dome. RenderStaticTrees stores that bit in the CullObjects options,
    // where it suppresses the loose octree's root-cell fallback. Directional
    // shadows pass zero and therefore keep the root cell.
    const bool ambientIncludesRootVpackerCell = !ambientUsesVpacker;
    if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
        std::fprintf(stderr,
                     "standalone lightmap vpacker corpuses=%zu "
                     "directionalState=%d ambientState=%d casters=%zu "
                     "objects=%zu hqRecords=%zu "
                     "rawOrdinary=%llu rawMip=%llu allTreesHq=%llu "
                     "hqOrdinary=%llu hqMip=%llu\n",
                     vpackerCorpuses.size(), directionalVpackerState,
                     ambientVpackerState, vpackerCasterCorpuses.size(),
                     vpackerRegisteredInstanceCount,
                     vpackerHqRecordCount,
                     static_cast<unsigned long long>(
                             vpackerOrdinaryObjectCount),
                     static_cast<unsigned long long>(vpackerMipRecordCount),
                     static_cast<unsigned long long>(
                             vpackerFilteredOrdinaryObjectCount +
                             vpackerFilteredMipRecordCount),
                     static_cast<unsigned long long>(
                             vpackerFilteredOrdinaryObjectCount),
                     static_cast<unsigned long long>(
                             vpackerFilteredMipRecordCount));
    }
    const bool diagnosticStaticGridAllRegistered =
            std::getenv("FOREVERVIEWER_LIGHTMAP_TRACE_STATICGRID_ALL_REGISTERED") != nullptr;
    const bool diagnosticStaticGridPackingOnly =
            std::getenv("FOREVERVIEWER_LIGHTMAP_TRACE_STATICGRID_PACKING_ONLY") != nullptr;
    const bool diagnosticStaticGridAllStaticVision =
            std::getenv("FOREVERVIEWER_LIGHTMAP_TRACE_STATICGRID_ALL_STATICVISION") != nullptr;
    const bool diagnosticAllGeometry =
            std::getenv("FOREVERVIEWER_LIGHTMAP_TRACE_ALL_GEOMETRY") != nullptr;
    struct NativeShadowGroupMetadata {
        Vec3 center{};
        std::uint32_t groupOrdinal = InvalidIndex;
        std::uint32_t memberOrdinal = 0u;
        bool assigned = false;
    };
    std::vector<NativeShadowGroupMetadata> nativeShadowGroups(
            scene.instances.size());
    std::uint32_t nativeShadowGroupOrdinal = 0u;
    const auto assignShadowGroups =
            [&](const std::vector<NativeVpackerCullObject> &objects,
                bool overwrite) {
                for (const auto &object : objects) {
                    for (std::size_t member = 0u;
                         member < object.sourceInstanceIndices.size();
                         ++member) {
                        const std::uint32_t instanceIndex =
                                object.sourceInstanceIndices[member];
                        if (instanceIndex >= nativeShadowGroups.size() ||
                            (!overwrite &&
                             nativeShadowGroups[instanceIndex].assigned)) {
                            continue;
                        }
                        nativeShadowGroups[instanceIndex] = {
                                object.center, nativeShadowGroupOrdinal,
                                static_cast<std::uint32_t>(member), true};
                    }
                    ++nativeShadowGroupOrdinal;
                }
            };
    for (const auto &cell : nativeVpackerCullScene.cells) {
        // Packed and ordinary AddTree objects are the actual delayed draws.
        // A quality-0 MIP record may reference the same source instance, so
        // use it only when no primary VPacker object supplied draw metadata.
        assignShadowGroups(cell.packed, true);
        assignShadowGroups(cell.ordinary, true);
        assignShadowGroups(cell.mipTrees, false);
    }
    for (std::size_t instanceIndex = 0u;
         instanceIndex < scene.instances.size(); ++instanceIndex) {
        auto &metadata = nativeShadowGroups[instanceIndex];
        if (metadata.assigned) continue;
        const auto &instance = scene.instances[instanceIndex];
        if (instance.hasVpackerTreeBounds) {
            metadata.center =
                    (ToVec3(instance.vpackerTreeBoundsMin) +
                     ToVec3(instance.vpackerTreeBoundsMax)) *
                    0.5f;
        }
        metadata.groupOrdinal = nativeShadowGroupOrdinal++;
        metadata.assigned = true;
    }
    std::unordered_set<std::uint32_t> nativePackedVpackerInstances;
    for (const auto &cell : nativeVpackerCullScene.cells) {
        for (const auto &object : cell.packed) {
            nativePackedVpackerInstances.insert(
                    object.sourceInstanceIndices.begin(),
                    object.sourceInstanceIndices.end());
        }
    }
    std::uint64_t occluderStaticRejected = 0u;
    std::uint64_t occluderMaterialRejected = 0u;
    std::uint64_t vpackerRuntimeLodBypasses = 0u;
    std::uint64_t diagnosticStaticGridBypasses = 0u;
    Aabb casterBounds;
    NativeAlignedBox nativeCasterBounds;
    // A GPU bake that builds caster triangles itself gets one TraceTriangle
    // per caster instance (the instance's first valid triangle, carrying the
    // instance's bounds and triangle count).
    stage("caster-prepare");
    const bool meshCasters = options.passes != nullptr && options.passes->BuildsCasterTriangles();
    // Each texture's alpha scan once (many instances share a material).
    std::vector<std::int8_t> nonOpaqueAlpha(scene.textures.size(), -1);
    const auto textureHasNonOpaqueAlpha = [&](std::size_t textureIndex) {
        if (nonOpaqueAlpha[textureIndex] < 0) {
            nonOpaqueAlpha[textureIndex] = TextureHasNonOpaqueAlpha(scene.textures[textureIndex]) ? 1 : 0;
        }
        return nonOpaqueAlpha[textureIndex] != 0;
    };
    std::uint64_t meshCasterTriangles = 0u;
    // Scene textures kept encoded, decoded on the CPU when this reference
    // bake reads their texels (alpha-tested casters).
    std::unordered_map<std::uint32_t, sandbox::PhysicsSandboxRenderTexture> decodedTextures;
    const auto decodedTexture = [&](std::uint32_t index) -> const sandbox::PhysicsSandboxRenderTexture & {
        const sandbox::PhysicsSandboxRenderTexture &texture = scene.textures[index];
        if (texture.encoded == nullptr) return texture;
        const auto found = decodedTextures.find(index);
        if (found != decodedTextures.end()) return found->second;
        sandbox::PhysicsSandboxRenderTexture &decoded = decodedTextures[index];
        decoded = texture;
        DecodeSceneTextureTexels(&decoded);
        return decoded;
    };
    // An accepted caster instance: what its triangles are built from.
    struct CasterJob {
        std::size_t instanceIndex;
        const sandbox::PhysicsSandboxRenderMesh *mesh;
        const sandbox::PhysicsSandboxRenderMaterial *material;
        const sandbox::PhysicsSandboxMaterialBitmap *alphaBitmap;
        const sandbox::PhysicsSandboxRenderTexture *alphaTexture;
        std::uint32_t alphaUvIndex;
        NativeWorldAlphaState authoredAlpha;
        bool doubleSided, forcedAlpha01, instanceVpackerCaster, packedVpackerMember, runtimeShadowInstance;
    };
    std::vector<CasterJob> casterJobs;
    for (std::size_t instanceIndex = 0u;
         instanceIndex < scene.instances.size(); ++instanceIndex) {
        const auto &instance = scene.instances[instanceIndex];
        // AllTreesHq emits the ordinary object registered by AddTree
        // independently of the quality-0 STreeMipLocated record. The
        // ordinary object may deliberately be the final/low-detail branch of
        // CPlugTreeVisualMip, so runtime LOD selection must not discard it.
        // vpackerRegisteredObject records an ordinary object that AddTree
        // actually inserted. AllTreesHq applies its aggregate visible filter
        // while choosing cells; leaf materials are then filtered by the
        // forced-shadow pass. The aggregate shader word is not a leaf-level
        // rejection condition (screen and sign subvisuals commonly use 1).
        const bool ordinaryVpackerRecord =
                instance.vpackerRegisteredObject &&
                instance.hasVpackerTreeBounds;
        const bool anyRegisteredVpackerRecord =
                instance.vpackerRegisteredObject &&
                instance.hasVpackerTreeBounds;
        const bool vpackerMipInstance = std::any_of(
                instance.mipBindings.begin(), instance.mipBindings.end(),
                [&](const auto &binding) {
                    return vpackerFilteredMipSelectors.find(
                                   binding.selectorIndex) !=
                            vpackerFilteredMipSelectors.end();
                });
        const bool packingOnlyPurpose =
                instance.purpose == sandbox::PhysicsSandboxScenePurpose::Helper ||
                instance.purpose ==
                        sandbox::PhysicsSandboxScenePurpose::CheckpointTrigger ||
                instance.purpose == sandbox::PhysicsSandboxScenePurpose::
                        DedicatedInitialCollision;
        const bool diagnosticStaticGridSource =
                (diagnosticStaticGridAllRegistered &&
                 anyRegisteredVpackerRecord) ||
                (diagnosticStaticGridPackingOnly && packingOnlyPurpose &&
                 instance.staticVisionCorpus) ||
                (diagnosticStaticGridAllStaticVision &&
                 instance.staticVisionCorpus);
        const bool runtimeShadowInstance = ShadowWorldInstance(instance);
        const bool packedVpackerMember =
                nativePackedVpackerInstances.find(
                        static_cast<std::uint32_t>(instanceIndex)) !=
                nativePackedVpackerInstances.end();
        // A source tree's caster flag survives ordinary VPacker storage, but
        // AddNewPacked emits merged geometry under a fresh TreePacked node.
        // That generated tree has the default caster flag even when one of
        // its source leaves did not. Only actual packed membership gets this
        // exception; an ordinary non-caster remains absent from the forced
        // shadow pass.
        if (!instance.castsShadows && !packedVpackerMember &&
            !diagnosticAllGeometry) {
            ++occluderStaticRejected;
            continue;
        }
        if (!runtimeShadowInstance && !ordinaryVpackerRecord &&
            !vpackerMipInstance &&
            !diagnosticStaticGridSource && !diagnosticAllGeometry) {
            ++occluderStaticRejected;
            continue;
        }
        if (!runtimeShadowInstance && ordinaryVpackerRecord) {
            ++vpackerRuntimeLodBypasses;
        }
        if (!runtimeShadowInstance && diagnosticStaticGridSource) {
            ++diagnosticStaticGridBypasses;
        }
        if (!instance.staticVisionCorpus && !diagnosticAllGeometry) {
            ++occluderStaticRejected;
            continue;
        }
        if (instance.meshIndex >= scene.meshes.size() ||
            instance.materialIndex >= scene.materials.size() ||
            (!diagnosticAllGeometry &&
             !ShadowCasterMaterial(scene.materials[instance.materialIndex]))) {
            ++occluderMaterialRejected;
            continue;
        }
        const auto &mesh = scene.meshes[instance.meshIndex];
        const auto &material = scene.materials[instance.materialIndex];
        // Ordinary VPacker objects are tested directly even when they were
        // produced by the low-detail branch of CPlugTreeVisualMip::AddTree.
        // A matching STreeMipLocated record is an additional quality-0 tree,
        // not a replacement for that ordinary object.
        bool instanceVpackerCaster = ordinaryVpackerRecord ||
                vpackerMipInstance ||
                diagnosticStaticGridSource || diagnosticAllGeometry;
        for (const auto &binding : instance.mipBindings) {
            if (binding.level == 0u &&
                vpackerFilteredMipSelectors.find(binding.selectorIndex) !=
                        vpackerFilteredMipSelectors.end()) {
                instanceVpackerCaster = true;
                break;
            }
        }
        const bool doubleSided = diagnosticAllGeometry ||
                (material.shaderRequirementFlags & 0x400u) != 0u ||
                std::getenv(
                        "FOREVERVIEWER_LIGHTMAP_TRACE_ALL_DOUBLE_SIDED") !=
                        nullptr;
        // RenderVisual_PrepareVisualShader always selects the standard
        // Alpha01 forced-shadow wrapper for requirement bit 7 when bit 8 is
        // clear. With both bits set it selects that wrapper only when
        // GetTextureApplyOutputAlpha finds an ordinary UV0 alpha bitmap.
        // The generated pixel shader emits clip(MapAlpha01.a - 0.2).
        const bool alpha01Requirement = !diagnosticAllGeometry &&
                (material.shaderRequirementFlags & 0x80u) != 0u;
        const auto *outputAlphaBitmap = ShadowAlphaBitmap(material);
        const bool hasOutputAlphaTexture = outputAlphaBitmap != nullptr &&
                outputAlphaBitmap->textureIndex &&
                *outputAlphaBitmap->textureIndex < scene.textures.size();
        const bool outputAlphaEligible = outputAlphaBitmap != nullptr &&
                ShadowAlphaTexCoordIndex(*outputAlphaBitmap) == 0u &&
                (outputAlphaBitmap->archivedFlags50 & 4u) == 0u &&
                hasOutputAlphaTexture &&
                textureHasNonOpaqueAlpha(*outputAlphaBitmap->textureIndex);
        const bool forcedAlpha01 = alpha01Requirement &&
                ((material.shaderRequirementFlags & 0x100u) == 0u ||
                 outputAlphaEligible);
        const NativeWorldAlphaState authoredAlpha =
                NativeShadowAlphaTest(
                        material.shaderApplyField, hasOutputAlphaTexture);
        const bool authoredAlphaTest = !forcedAlpha01 &&
                authoredAlpha.compare != 6;
        const auto *alphaBitmap = forcedAlpha01 || authoredAlphaTest
                ? outputAlphaBitmap : nullptr;
        if (forcedAlpha01 &&
            (alphaBitmap == nullptr ||
             ShadowAlphaTexCoordIndex(*alphaBitmap) != 0u)) {
            // RenderVisual_PrepareVisualShader cannot build the standard
            // Alpha01 sampler-tweaked shadow shader when the output-alpha
            // bitmap address uses any nonzero/generated texcoord slot. It
            // returns false and the visual is omitted from Shadow_RenderCaster.
            ++occluderMaterialRejected;
            continue;
        }
        const sandbox::PhysicsSandboxRenderTexture *alphaTexture = nullptr;
        std::uint32_t alphaUvIndex = 0u;
        if (alphaBitmap != nullptr && alphaBitmap->textureIndex &&
            *alphaBitmap->textureIndex < scene.textures.size()) {
            const auto &candidate = decodedTexture(*alphaBitmap->textureIndex);
            if (candidate.width != 0u && candidate.height != 0u &&
                candidate.rgbaPixels.size() ==
                        static_cast<std::size_t>(candidate.width) *
                                candidate.height * 4u) {
                alphaTexture = &candidate;
                alphaUvIndex = alphaBitmap->textureCoordinateIndex.value_or(0u);
            }
        }
        const std::size_t triangleCount = mesh.indices.size() / 3u;
        sourceTriangleIds[instanceIndex].assign(triangleCount, InvalidIndex);
        // The triangles are built on the workers after this loop, merged in
        // instance order.
        casterJobs.push_back({instanceIndex, &mesh, &material, alphaBitmap, alphaTexture, alphaUvIndex,
                              authoredAlpha, doubleSided, forcedAlpha01, instanceVpackerCaster,
                              packedVpackerMember, runtimeShadowInstance});
    }
    // Each instance's triangles (or, for mesh casters, its proxy) on the
    // workers; bounds, counts and triangle order as one pass would give.
    struct CasterOutput {
        std::vector<TraceTriangle> triangles;
        std::vector<std::uint32_t> sourceTriangles;  // per non-proxy triangle
        Aabb bounds;
        std::uint64_t meshTriangles = 0u;
    };
    std::vector<CasterOutput> casterOutputs(casterJobs.size());
    const auto buildCasters = [&](const CasterJob &job, CasterOutput &out) {
        const std::size_t instanceIndex = job.instanceIndex;
        const auto &instance = scene.instances[instanceIndex];
        const auto &mesh = *job.mesh;
        const auto &material = *job.material;
        const auto *const alphaBitmap = job.alphaBitmap;
        const auto *const alphaTexture = job.alphaTexture;
        const std::uint32_t alphaUvIndex = job.alphaUvIndex;
        const NativeWorldAlphaState &authoredAlpha = job.authoredAlpha;
        const bool doubleSided = job.doubleSided;
        const bool forcedAlpha01 = job.forcedAlpha01;
        const bool instanceVpackerCaster = job.instanceVpackerCaster;
        const bool packedVpackerMember = job.packedVpackerMember;
        const bool runtimeShadowInstance = job.runtimeShadowInstance;
        const std::size_t triangleCount = mesh.indices.size() / 3u;
        std::optional<TraceTriangle> instanceProxy;
        for (std::size_t triangle = 0u; triangle < triangleCount; ++triangle) {
            const std::uint32_t ia = mesh.indices[triangle * 3u + 0u];
            const std::uint32_t ib = mesh.indices[triangle * 3u + 1u];
            const std::uint32_t ic = mesh.indices[triangle * 3u + 2u];
            if (ia >= mesh.vertices.size() || ib >= mesh.vertices.size() ||
                ic >= mesh.vertices.size()) {
                continue;
            }
            if (meshCasters && instanceProxy) {
                // After the instance's first triangle only its bounds and
                // count matter (same arithmetic as the full TraceTriangle).
                const Vec3 localA = ToVec3(mesh.vertices[ia].position);
                const Vec3 localB = ToVec3(mesh.vertices[ib].position);
                const Vec3 localC = ToVec3(mesh.vertices[ic].position);
                const Vec3 a = TransformPoint(instance.worldTransform, localA);
                const Vec3 b = TransformPoint(instance.worldTransform, localB);
                const Vec3 c = TransformPoint(instance.worldTransform, localC);
                const Vec3 edge1 = b - a;
                const Vec3 edge2 = c - a;
                if (LengthSquared(Cross(edge1, edge2)) < 1.0e-16f) continue;
                Aabb bounds;
                bounds.Include(a);
                bounds.Include(b);
                bounds.Include(c);
                out.bounds.Include(bounds);
                instanceProxy->bounds.Include(bounds);
                if (instanceProxy->hasNativeLocalTransform) {
                    instanceProxy->drawBounds.Include(localA);
                    instanceProxy->drawBounds.Include(localA + (localB - localA));
                    instanceProxy->drawBounds.Include(localA + (localC - localA));
                } else {
                    instanceProxy->drawBounds.Include(a);
                    instanceProxy->drawBounds.Include(a + edge1);
                    instanceProxy->drawBounds.Include(a + edge2);
                }
                ++instanceProxy->meshTriangles;
                ++out.meshTriangles;
                continue;
            }
            TraceTriangle traced;
            traced.nativeLocalA = ToVec3(mesh.vertices[ia].position);
            const Vec3 nativeLocalB = ToVec3(mesh.vertices[ib].position);
            const Vec3 nativeLocalC = ToVec3(mesh.vertices[ic].position);
            traced.nativeLocalEdge1 = nativeLocalB - traced.nativeLocalA;
            traced.nativeLocalEdge2 = nativeLocalC - traced.nativeLocalA;
            traced.nativeWorldTransform = instance.worldTransform;
            // VPacker bakes merged objects into a shared world-space vertex
            // buffer and draws it with the identity matrix. Ordinary and MIP
            // trees retain their local vertices and compose the instance
            // matrix into WorldToClip before the vertex shader dp4.
            traced.hasNativeLocalTransform = !packedVpackerMember;
            traced.a = TransformPoint(
                    instance.worldTransform, traced.nativeLocalA);
            const Vec3 b = TransformPoint(
                    instance.worldTransform, nativeLocalB);
            const Vec3 c = TransformPoint(
                    instance.worldTransform, nativeLocalC);
            traced.edge1 = b - traced.a;
            traced.edge2 = c - traced.a;
            traced.uvA = VertexUv(mesh.vertices[ia], alphaUvIndex);
            const Vec2 uvB = VertexUv(mesh.vertices[ib], alphaUvIndex);
            const Vec2 uvC = VertexUv(mesh.vertices[ic], alphaUvIndex);
            traced.uvB = uvB;
            traced.uvC = uvC;
            traced.uvEdge1 = {uvB.x - traced.uvA.x, uvB.y - traced.uvA.y};
            traced.uvEdge2 = {uvC.x - traced.uvA.x, uvC.y - traced.uvA.y};
            if (LengthSquared(Cross(traced.edge1, traced.edge2)) < 1.0e-16f) {
                continue;
            }
            traced.bounds.Include(traced.a);
            traced.bounds.Include(b);
            traced.bounds.Include(c);
            traced.centroid = (traced.a + b + c) / 3.0f;
            traced.instanceIndex = static_cast<std::uint32_t>(instanceIndex);
            traced.sourceTriangleIndex = static_cast<std::uint32_t>(triangle);
            traced.nativeShadowGroupCenter =
                    nativeShadowGroups[instanceIndex].center;
            traced.nativeShadowGroupOrdinal =
                    nativeShadowGroups[instanceIndex].groupOrdinal;
            traced.nativeShadowMemberOrdinal =
                    nativeShadowGroups[instanceIndex].memberOrdinal;
            traced.nativeShadowAlphaSortKey =
                    (material.shaderRequirementFlags & 0x80u) != 0u;
            // Directional Shadow_RenderCaster delays flagged casters by two
            // world units along its parallel DOV. PackLightMap's local spot
            // path does not apply this group offset.
            traced.shadowDepthOffset =
                    (material.shaderFlags & 0x10000u) != 0u ? 2.0f : 0.0f;
            traced.alphaAnisotropic = alphaBitmap != nullptr &&
                    NativeWorldUsesAnisotropicSampler(
                            alphaBitmap->archivedSamplerFlags,
                            alphaBitmap->archivedFlags50);
            if (alphaBitmap != nullptr) {
                traced.alphaAddress = NativeWorldSamplerAddress(
                        alphaBitmap->archivedSamplerFlags,
                        alphaBitmap->archivedFlags4c);
                traced.alphaMipLodBias = NativeWorldSamplerLodBias(
                        alphaBitmap->archivedSamplerFlags,
                        alphaBitmap->archivedMipMapLodBias,
                        alphaBitmap->archivedBitmapMipMapLodBias);
            }
            traced.doubleSided = doubleSided;
            traced.rootVpackerCell =
                    nativeVpackerCellLevels[instanceIndex] == 1u;
            traced.vpackerCaster = instanceVpackerCaster;
            traced.staticVisionCaster =
                    diagnosticAllGeometry ||
                    (runtimeShadowInstance && instance.staticVisionCorpus);
            traced.alphaTexture = alphaTexture;
            // HLSL clip() discards only negative values, so alpha == 0.2
            // survives. With the decoded 8-bit texture this is >= 51/255.
            traced.alphaCompare = alphaTexture == nullptr
                    ? 6u
                    : forcedAlpha01
                            ? 5u
                            : static_cast<std::uint32_t>(
                                      authoredAlpha.compare);
            traced.alphaReference = forcedAlpha01
                    ? 51u
                    : static_cast<std::uint8_t>(std::lround(
                              authoredAlpha.reference * 255.0f));
            traced.alphaUvIndex = alphaUvIndex;
            out.bounds.Include(traced.bounds);
            if (meshCasters) {
                // The positions the GPU draws: corner plus edge, in mesh
                // space for local transforms.
                const Vec3 drawA = traced.hasNativeLocalTransform ? traced.nativeLocalA : traced.a;
                const Vec3 drawB = traced.hasNativeLocalTransform
                        ? traced.nativeLocalA + traced.nativeLocalEdge1 : traced.a + traced.edge1;
                const Vec3 drawC = traced.hasNativeLocalTransform
                        ? traced.nativeLocalA + traced.nativeLocalEdge2 : traced.a + traced.edge2;
                if (!instanceProxy) {
                    instanceProxy = traced;
                    instanceProxy->bounds = Aabb{};
                }
                instanceProxy->bounds.Include(traced.bounds);
                instanceProxy->drawBounds.Include(drawA);
                instanceProxy->drawBounds.Include(drawB);
                instanceProxy->drawBounds.Include(drawC);
                ++instanceProxy->meshTriangles;
                ++out.meshTriangles;
                continue;
            }
            out.sourceTriangles.push_back(static_cast<std::uint32_t>(triangle));
            out.triangles.push_back(traced);
        }
        if (instanceProxy) out.triangles.push_back(*instanceProxy);
    };
    {
        std::uint32_t casterThreads = options.threadCount != 0u
                ? options.threadCount : std::max(1u, std::thread::hardware_concurrency());
        casterThreads = std::clamp<std::uint32_t>(casterThreads, 1u, 64u);
        std::atomic<std::size_t> nextJob{0u};
        const auto work = [&]() {
            for (std::size_t index = nextJob.fetch_add(1u); index < casterJobs.size();
                 index = nextJob.fetch_add(1u)) {
                buildCasters(casterJobs[index], casterOutputs[index]);
            }
        };
        if (casterThreads > 1u && casterJobs.size() > 1u) {
            ParallelExecutor casterExecutor(casterThreads);
            casterExecutor.Run(work);
        } else {
            work();
        }
    }
    for (std::size_t index = 0u; index < casterJobs.size(); ++index) {
        CasterOutput &out = casterOutputs[index];
        if (out.triangles.empty()) continue;
        casterBounds.Include(out.bounds);
        nativeCasterBounds.Include(out.bounds);
        meshCasterTriangles += out.meshTriangles;
        auto &ids = sourceTriangleIds[casterJobs[index].instanceIndex];
        for (std::size_t local = 0u; local < out.sourceTriangles.size(); ++local) {
            ids[out.sourceTriangles[local]] = static_cast<std::uint32_t>(traceTriangles.size() + local);
        }
        traceTriangles.insert(traceTriangles.end(), std::make_move_iterator(out.triangles.begin()),
                              std::make_move_iterator(out.triangles.end()));
        out = CasterOutput{};
    }
    if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
        std::size_t rootVpackerTriangles = 0u;
        std::size_t rootVpackerCasterTriangles = 0u;
        std::size_t ordinaryVpackerCasterTriangles = 0u;
        for (const TraceTriangle &triangle : traceTriangles) {
            if (triangle.rootVpackerCell) {
                ++rootVpackerTriangles;
                if (triangle.vpackerCaster) ++rootVpackerCasterTriangles;
            } else if (triangle.vpackerCaster) {
                ++ordinaryVpackerCasterTriangles;
            }
        }
        std::fprintf(stderr,
                     "standalone lightmap vpacker triangles root=%zu "
                     "rootCaster=%zu ordinaryCaster=%zu\n",
                     rootVpackerTriangles, rootVpackerCasterTriangles,
                     ordinaryVpackerCasterTriangles);
    }
    output.statistics.occluderTriangles = meshCasters ? meshCasterTriangles : traceTriangles.size();
    if (traceTriangles.empty()) {
        SetDiagnostic(diagnostic, "standalone light-map has no static occluders");
        return false;
    }

    std::uint64_t receiverTriangles = 0u;
    std::uint64_t receiverStaticRejected = 0u;
    std::uint64_t receiverInvalidRejected = 0u;
    std::uint64_t receiverUnmappedRejected = 0u;
    std::uint64_t receiverNoPreLightRejected = 0u;
    std::uint64_t receiverUvRejected = 0u;
    std::uint64_t receiverInstances = 0u;
    std::unordered_set<std::uint32_t> nativeReceiverInstances;
    std::unordered_set<std::uint32_t> nativeReceiverMipSelectors;
    for (const auto &object : scene.vpackerObjects) {
        if (object.mipRecord &&
            object.mipSelectorIndex != InvalidIndex) {
            nativeReceiverMipSelectors.insert(object.mipSelectorIndex);
        }
        if (object.contributesToShadowBounds &&
            object.sourceInstanceIndex < scene.instances.size()) {
            nativeReceiverInstances.insert(object.sourceInstanceIndex);
        }
    }
    for (std::uint32_t instanceIndex = 0u;
         instanceIndex < scene.instances.size(); ++instanceIndex) {
        const auto &instance = scene.instances[instanceIndex];
        if (std::any_of(
                    instance.mipBindings.begin(), instance.mipBindings.end(),
                    [&](const auto &binding) {
                        return binding.level == 0u &&
                                nativeReceiverMipSelectors.find(
                                        binding.selectorIndex) !=
                                        nativeReceiverMipSelectors.end();
                    })) {
            nativeReceiverInstances.insert(instanceIndex);
        }
    }
    Vec3 receiverBasisLengthMin{
            std::numeric_limits<float>::max(),
            std::numeric_limits<float>::max(),
            std::numeric_limits<float>::max()};
    Vec3 receiverBasisLengthMax{0.0f, 0.0f, 0.0f};
    // ComputeVisualUvToRaster uses CorpusToLightGenP for ordinary trees, but
    // uses the identity atlas transform for synthetic TreePacked objects.
    // Their vertex stream has already been rewritten into atlas coordinates,
    // so preserve that separate native vertex-shader stage only for members
    // that VPacker actually merged. A lone packable object remains ordinary.
    stage("casters");
    const auto receiverRasterStart = std::chrono::steady_clock::now();
    const auto packedPreLightInstances =
            NativeVpackerPackedInstances(nativeVpackerCullScene);
    const float atlas = static_cast<float>(options.atlasSize);
    std::optional<std::size_t> traceOnlyInstance;
    std::optional<std::array<std::uint32_t, 2u>> traceAtlasTexel;
    if (std::getenv("FOREVERVIEWER_LIGHTMAP_TRACE_ONLY") != nullptr) {
        if (const char *traceInstance =
                    std::getenv("FOREVERVIEWER_LIGHTMAP_TRACE_INSTANCE")) {
            char *end = nullptr;
            const unsigned long parsed = std::strtoul(traceInstance, &end, 10);
            if (end != traceInstance && *end == '\0' &&
                parsed < scene.instances.size()) {
                traceOnlyInstance = static_cast<std::size_t>(parsed);
            }
        }
        const char *traceAtlasX =
                std::getenv("FOREVERVIEWER_LIGHTMAP_TRACE_ATLAS_X");
        const char *traceAtlasY =
                std::getenv("FOREVERVIEWER_LIGHTMAP_TRACE_ATLAS_Y");
        if (traceAtlasX != nullptr && traceAtlasY != nullptr) {
            char *endX = nullptr;
            char *endY = nullptr;
            const unsigned long parsedX =
                    std::strtoul(traceAtlasX, &endX, 10);
            const unsigned long parsedY =
                    std::strtoul(traceAtlasY, &endY, 10);
            if (endX != traceAtlasX && *endX == '\0' &&
                endY != traceAtlasY && *endY == '\0' &&
                parsedX < options.atlasSize && parsedY < options.atlasSize) {
                traceAtlasTexel = std::array<std::uint32_t, 2u>{
                        static_cast<std::uint32_t>(parsedX),
                        static_cast<std::uint32_t>(parsedY)};
            }
        }
    }
    // Receivers rasterize per instance on worker threads in two passes: the
    // first finds the last triangle (in scene order) covering each texel,
    // the one a serial raster leaves in the record; the second writes it
    // and collects the overwritten fragments for the RGB overlap lists.
    // Tracing diagnostics keep the serial order.
    enum class RasterPhase { Serial, Winners, Records, Select };
    struct RasterCounters {
        std::uint64_t triangles = 0u, staticRejected = 0u, invalidRejected = 0u;
        std::uint64_t unmappedRejected = 0u, noPreLightRejected = 0u, uvRejected = 0u;
        std::uint64_t instances = 0u;
        Vec3 basisMin{std::numeric_limits<float>::max(), std::numeric_limits<float>::max(),
                      std::numeric_limits<float>::max()};
        Vec3 basisMax{0.0f, 0.0f, 0.0f};
    };
    struct OverlapFragment {
        std::uint32_t texel = 0u;
        std::uint32_t ordinal = 0u;
        TexelRecord record;
    };
    std::vector<std::uint32_t> triangleOrdinals(scene.instances.size(), 0u);
    {
        std::uint64_t ordinal = 0u;
        for (std::size_t instanceIndex = 0u; instanceIndex < scene.instances.size(); ++instanceIndex) {
            triangleOrdinals[instanceIndex] = static_cast<std::uint32_t>(ordinal);
            const auto meshIndex = scene.instances[instanceIndex].meshIndex;
            if (meshIndex < scene.meshes.size()) ordinal += scene.meshes[meshIndex].indices.size() / 3u;
        }
        if (ordinal >= InvalidIndex) {
            SetDiagnostic(diagnostic, "standalone light-map has too many receiver triangles");
            return false;
        }
    }
    std::unique_ptr<std::atomic<std::uint32_t>[]> rasterWinners;
    const auto rasterInstance = [&](std::size_t instanceIndex, RasterPhase phase,
                                    RasterCounters &counters,
                                    std::vector<OverlapFragment> &overlaps) {
        if (traceOnlyInstance && instanceIndex != *traceOnlyInstance) return;
        const auto &instance = scene.instances[instanceIndex];
        if (!StaticWorldInstance(instance)) {
            ++counters.staticRejected;
            return;
        }
        if (!nativeReceiverInstances.empty() &&
            nativeReceiverInstances.find(
                    static_cast<std::uint32_t>(instanceIndex)) ==
            nativeReceiverInstances.end()) {
            ++counters.staticRejected;
            return;
        }
        if (instance.meshIndex >= scene.meshes.size() ||
            instance.materialIndex >= scene.materials.size()) {
            ++counters.invalidRejected;
            return;
        }
        const std::array<float, 4u> mapping =
                output.instanceMappings[instanceIndex];
        if (mapping[0] == 0.0f || mapping[1] == 0.0f) {
            ++counters.unmappedRejected;
            return;
        }
        const auto uvIndex = PreLightUvIndex(
                scene.materials[instance.materialIndex]);
        if (!uvIndex) {
            ++counters.noPreLightRejected;
            return;
        }
        if (*uvIndex > 2u) {
            ++counters.uvRejected;
            return;
        }
        const Vec3 basisLengths{
                Length(ToVec3(instance.worldTransform.basisX)),
                Length(ToVec3(instance.worldTransform.basisY)),
                Length(ToVec3(instance.worldTransform.basisZ))};
        counters.basisMin.x =
                std::min(counters.basisMin.x, basisLengths.x);
        counters.basisMin.y =
                std::min(counters.basisMin.y, basisLengths.y);
        counters.basisMin.z =
                std::min(counters.basisMin.z, basisLengths.z);
        counters.basisMax.x =
                std::max(counters.basisMax.x, basisLengths.x);
        counters.basisMax.y =
                std::max(counters.basisMax.y, basisLengths.y);
        counters.basisMax.z =
                std::max(counters.basisMax.z, basisLengths.z);
        ++counters.instances;
        if (phase == RasterPhase::Select) {
            // The GPU rasterizes this instance's triangles.
            counters.triangles += scene.meshes[instance.meshIndex].indices.size() / 3u;
            return;
        }
        const auto &mesh = scene.meshes[instance.meshIndex];
        const std::size_t triangleCount = mesh.indices.size() / 3u;
        // CheckGeometryCompresion chooses DEC3N when the device supports it.
        // The classic static keeper sets this declaration bit; separate
        // vertex streams keep their authored float normal representation.
        const auto normalCompression = mesh.nativeUnitVectorCompressionEligible ? 2u : 0u;
        std::size_t directRectanglePair =
                std::numeric_limits<std::size_t>::max();
        NativeLlvmPipeVec3Planes directRectanglePositionPlanes{};
        NativeLlvmPipeVec3Planes directRectangleNormalPlanes{};
        for (std::size_t triangle = 0u; triangle < triangleCount; ++triangle) {
            const std::uint32_t indices[3u]{
                mesh.indices[triangle * 3u + 0u],
                mesh.indices[triangle * 3u + 1u],
                mesh.indices[triangle * 3u + 2u]};
            if (indices[0] >= mesh.vertices.size() ||
                indices[1] >= mesh.vertices.size() ||
                indices[2] >= mesh.vertices.size()) {
                continue;
            }
            std::array<Vec2, 3u> uv{};
            std::array<Vec3, 3u> position{};
            std::array<Vec3, 3u> normal{};
            const bool preconvertPacked =
                    packedPreLightInstances.find(instanceIndex) !=
                    packedPreLightInstances.end();
            for (unsigned vertex = 0u; vertex < 3u; ++vertex) {
                const auto &source = mesh.vertices[indices[vertex]];
                const Vec2 sourceUv = VertexUv(source, *uvIndex);
                uv[vertex] = NativeLightMapRasterPosition(
                        sourceUv, mapping, atlas, preconvertPacked);
                position[vertex] = NativeRasterShaderTransform(
                        instance.worldTransform, ToVec3(source.position), true);
                normal[vertex] = NativeRasterShaderTransform(
                        instance.worldTransform,
                        NativeRasterVertexNormal(ToVec3(source.normal), normalCompression),
                        false);
            }
            const float denominator =
                    (uv[1].y - uv[2].y) * (uv[0].x - uv[2].x) +
                    (uv[2].x - uv[1].x) * (uv[0].y - uv[2].y);
            if (std::fabs(denominator) < 1.0e-12f) continue;
            const std::array<Vec3, 3u> positionValues{
                    {position[0], position[1], position[2]}};
            const std::array<Vec3, 3u> normalValues{
                    {normal[0], normal[1], normal[2]}};
            if ((triangle & 1u) == 0u) {
                directRectanglePair =
                        std::numeric_limits<std::size_t>::max();
                if ((triangleCount & 1u) == 0u &&
                    triangle + 1u < triangleCount) {
                    std::array<Vec2, 6u> pairUv{};
                    std::array<Vec3, 6u> pairPosition{};
                    std::array<Vec3, 6u> pairNormal{};
                    for (std::size_t vertex = 0u; vertex < 3u; ++vertex) {
                        pairUv[vertex] = uv[vertex];
                        pairPosition[vertex] = position[vertex];
                        pairNormal[vertex] = normal[vertex];
                    }
                    bool validPair = true;
                    for (std::size_t vertex = 0u; vertex < 3u; ++vertex) {
                        const std::uint32_t nextIndex = mesh.indices[
                                (triangle + 1u) * 3u + vertex];
                        if (nextIndex >= mesh.vertices.size()) {
                            validPair = false;
                            break;
                        }
                        const auto &source = mesh.vertices[nextIndex];
                        pairUv[vertex + 3u] = NativeLightMapRasterPosition(
                                VertexUv(source, *uvIndex), mapping, atlas,
                                preconvertPacked);
                        pairPosition[vertex + 3u] =
                                NativeRasterShaderTransform(
                                        instance.worldTransform,
                                        ToVec3(source.position), true);
                        pairNormal[vertex + 3u] =
                                NativeRasterShaderTransform(
                                        instance.worldTransform,
                                        NativeRasterVertexNormal(
                                                ToVec3(source.normal), normalCompression),
                                        false);
                    }
                    if (validPair &&
                        NativeLlvmPipeRectangleAffineVec3Planes(
                                pairUv, pairPosition, pairNormal,
                                &directRectanglePositionPlanes,
                                &directRectangleNormalPlanes)) {
                        directRectanglePair = triangle / 2u;
                    }
                }
            }
            NativeLlvmPipeVec3Planes positionPlanes{};
            NativeLlvmPipeVec3Planes normalPlanes{};
            const bool hasNativePositionPlanes =
                    NativeLlvmPipeAffineVec3Planes(
                            uv, positionValues, &positionPlanes);
            const bool hasNativeNormalPlanes =
                    NativeLlvmPipeAffineVec3Planes(
                            uv, normalValues, &normalPlanes);
            const int minimumX = std::max(0, static_cast<int>(std::floor(
                    std::min({uv[0].x, uv[1].x, uv[2].x}) - 0.5f)));
            const int maximumX = std::min(
                    static_cast<int>(options.atlasSize) - 1,
                    static_cast<int>(std::ceil(
                            std::max({uv[0].x, uv[1].x, uv[2].x}) - 0.5f)));
            const int minimumY = std::max(0, static_cast<int>(std::floor(
                    std::min({uv[0].y, uv[1].y, uv[2].y}) - 0.5f)));
            const int maximumY = std::min(
                    static_cast<int>(options.atlasSize) - 1,
                    static_cast<int>(std::ceil(
                            std::max({uv[0].y, uv[1].y, uv[2].y}) - 0.5f)));
            if (minimumX > maximumX || minimumY > maximumY) continue;
            if (traceAtlasTexel && std::getenv(
                        "FOREVERVIEWER_LIGHTMAP_TRACE_RECEIVER_VERTICES") != nullptr &&
                (*traceAtlasTexel)[0] >= static_cast<std::uint32_t>(minimumX) &&
                (*traceAtlasTexel)[0] <= static_cast<std::uint32_t>(maximumX) &&
                (*traceAtlasTexel)[1] >= static_cast<std::uint32_t>(minimumY) &&
                (*traceAtlasTexel)[1] <= static_cast<std::uint32_t>(maximumY)) {
                std::fprintf(stderr, "standalone receiver vertices instance=%zu triangle=%zu packed=%u compression=%u mapping=%a,%a,%a,%a\n",
                             instanceIndex, triangle, preconvertPacked, normalCompression,
                             mapping[0], mapping[1], mapping[2], mapping[3]);
                for (std::size_t v = 0; v < 3; ++v) {
                    const auto sourceUv = VertexUv(mesh.vertices[indices[v]], *uvIndex);
                    std::fprintf(stderr, "standalone receiver vertex id=%u uv=%a,%a raster=%a,%a world=%a,%a,%a normal=%a,%a,%a\n",
                                 indices[v], sourceUv.x, sourceUv.y, uv[v].x, uv[v].y,
                                 position[v].x, position[v].y, position[v].z,
                                 normal[v].x, normal[v].y, normal[v].z);
                }
            }
            int rasterMinimumX = minimumX;
            int rasterMaximumX = maximumX;
            int rasterMinimumY = minimumY;
            int rasterMaximumY = maximumY;
            if (traceOnlyInstance &&
                std::getenv("FOREVERVIEWER_LIGHTMAP_TRACE_INSTANCE_BAKE") ==
                        nullptr) {
                const int targetX = std::clamp(
                        static_cast<int>(std::floor(
                                (mapping[2] + 0.5f * mapping[0]) * atlas)),
                        0, static_cast<int>(options.atlasSize) - 1);
                const int targetY = std::clamp(
                        static_cast<int>(std::floor(
                                (mapping[3] + 0.5f * mapping[1]) * atlas)),
                        0, static_cast<int>(options.atlasSize) - 1);
                if (targetX < minimumX || targetX > maximumX ||
                    targetY < minimumY || targetY > maximumY) {
                    continue;
                }
                rasterMinimumX = rasterMaximumX = targetX;
                rasterMinimumY = rasterMaximumY = targetY;
            }
            ++counters.triangles;
            std::uint32_t sourceTriangle = InvalidIndex;
            if (triangle < sourceTriangleIds[instanceIndex].size()) {
                sourceTriangle = sourceTriangleIds[instanceIndex][triangle];
            }
            const Vec3 faceNormal = Normalize(Cross(
                    position[1] - position[0], position[2] - position[0]));
            if (std::getenv(
                        "FOREVERVIEWER_LIGHTMAP_TRACE_NATIVE_FIRST_DRAW") !=
                    nullptr) {
                const auto nearPoint = [](const Vec3 &point, float x, float y,
                                          float z) {
                    return std::fabs(point.x - x) < 1.0e-4f &&
                            std::fabs(point.y - y) < 1.0e-4f &&
                            std::fabs(point.z - z) < 1.0e-4f;
                };
                bool hasA = false;
                bool hasB = false;
                bool hasC = false;
                for (const Vec3 &point : position) {
                    hasA = hasA || nearPoint(point, 32.0f, 9.0f, 0.0f);
                    hasB = hasB || nearPoint(point, 0.0f, 9.0f, 0.0f);
                    hasC = hasC || nearPoint(point, 0.0f, 9.0f, 32.0f);
                }
                if (hasA && hasB && hasC) {
                    std::fprintf(
                            stderr,
                            "standalone native first draw match instance=%zu "
                            "mesh=%u triangle=%zu mapping=%g,%g,%g,%g "
                            "uv=%g,%g:%g,%g:%g,%g raster=%g,%g:%g,%g:%g,%g\n",
                            instanceIndex, instance.meshIndex, triangle,
                            mapping[0], mapping[1], mapping[2], mapping[3],
                            VertexUv(mesh.vertices[indices[0]], *uvIndex).x,
                            VertexUv(mesh.vertices[indices[0]], *uvIndex).y,
                            VertexUv(mesh.vertices[indices[1]], *uvIndex).x,
                            VertexUv(mesh.vertices[indices[1]], *uvIndex).y,
                            VertexUv(mesh.vertices[indices[2]], *uvIndex).x,
                            VertexUv(mesh.vertices[indices[2]], *uvIndex).y,
                            uv[0].x, uv[0].y, uv[1].x, uv[1].y, uv[2].x,
                            uv[2].y);
                }
            }
            for (int y = rasterMinimumY; y <= rasterMaximumY; ++y) {
                const float py = static_cast<float>(y) + 0.5f;
                for (int x = rasterMinimumX; x <= rasterMaximumX; ++x) {
                    const bool rasterCovered =
                            NativeRasterCoversTexel(uv, x, y);
                    if (!rasterCovered)
                        continue;
                    const std::uint32_t ordinal =
                            triangleOrdinals[instanceIndex] +
                            static_cast<std::uint32_t>(triangle) + 1u;
                    if (phase == RasterPhase::Winners) {
                        auto &winner = rasterWinners[
                                static_cast<std::size_t>(y) * options.atlasSize +
                                static_cast<std::size_t>(x)];
                        std::uint32_t current =
                                winner.load(std::memory_order_relaxed);
                        while (current < ordinal &&
                               !winner.compare_exchange_weak(
                                       current, ordinal,
                                       std::memory_order_relaxed)) {
                        }
                        continue;
                    }
                    const float px = static_cast<float>(x) + 0.5f;
                    const float w0 = ((uv[1].y - uv[2].y) * (px - uv[2].x) +
                                      (uv[2].x - uv[1].x) * (py - uv[2].y)) /
                                     denominator;
                    const float w1 = ((uv[2].y - uv[0].y) * (px - uv[2].x) +
                                      (uv[0].x - uv[2].x) * (py - uv[2].y)) /
                                     denominator;
                    const float w2 = 1.0f - w0 - w1;
                    const std::size_t texelIndex =
                            static_cast<std::size_t>(y) * options.atlasSize +
                            static_cast<std::size_t>(x);
                    TexelRecord nextRecord;
                    if (hasNativePositionPlanes) {
                        nextRecord.position = NativeLlvmPipeEvaluateVec3Planes(
                                positionPlanes, x, y);
                    } else {
                        nextRecord.position = position[0] * w0 +
                                position[1] * w1 + position[2] * w2;
                    }
                    Vec3 interpolatedNormal;
                    if (hasNativeNormalPlanes) {
                        interpolatedNormal = NativeLlvmPipeEvaluateVec3Planes(
                                normalPlanes, x, y);
                    } else {
                        interpolatedNormal = normal[0] * w0 +
                                normal[1] * w1 + normal[2] * w2;
                    }
                    // RasterLmPosNrm.VHlsl writes the transformed vertex normal
                    // straight to TEXCOORD1, and the accumulation pixel shaders
                    // pass that interpolant directly to DoLightDir. There is no
                    // per-fragment normalize, so preserve its sub-unit length
                    // on smooth triangles just as the D3D9 rasterizer does.
                    nextRecord.normal =
                            LengthSquared(interpolatedNormal) > 1.0e-12f
                                    ? interpolatedNormal
                                    : faceNormal;
                    nextRecord.directPosition = nextRecord.position;
                    nextRecord.directNormal = nextRecord.normal;
                    if (directRectanglePair == triangle / 2u) {
                        nextRecord.directPosition =
                                NativeLlvmPipeEvaluateVec3Planes(
                                        directRectanglePositionPlanes, x, y);
                        const Vec3 directNormal =
                                NativeLlvmPipeEvaluateVec3Planes(
                                        directRectangleNormalPlanes, x, y);
                        nextRecord.directNormal =
                                LengthSquared(directNormal) > 1.0e-12f
                                ? directNormal
                                : faceNormal;
                    }
                    nextRecord.sourceTriangle = sourceTriangle;
                    nextRecord.chart =
                            static_cast<std::uint32_t>(instanceIndex);
                    if (phase == RasterPhase::Records) {
                        if (rasterWinners[texelIndex].load(
                                    std::memory_order_relaxed) == ordinal) {
                            records[texelIndex] = nextRecord;
                        } else if (!overlappingRgbReceiverHeads.empty()) {
                            overlaps.push_back(
                                    {static_cast<std::uint32_t>(texelIndex),
                                     ordinal, nextRecord});
                        }
                        continue;
                    }
                    TexelRecord &record = records[texelIndex];
                    if (!overlappingRgbReceiverHeads.empty() &&
                        record.chart != InvalidIndex) {
                        const auto overlapIndex = static_cast<std::uint32_t>(
                                overlappingRgbReceivers.size());
                        overlappingRgbReceivers.push_back(
                                {record,
                                 overlappingRgbReceiverHeads[texelIndex]});
                        overlappingRgbReceiverHeads[texelIndex] = overlapIndex;
                    }
                    record = nextRecord;
                }
            }
        }
    };
    RasterCounters rasterCounters;
    const bool serialRaster = traceOnlyInstance.has_value() || traceAtlasTexel.has_value() ||
            std::getenv("FOREVERVIEWER_LIGHTMAP_TRACE_NATIVE_FIRST_DRAW") != nullptr;
    // A GPU bake rasterizes receivers on the GPU; the CPU only selects
    // instances (RGB maps read the receivers back for their local lights).
    const bool gpuReceivers = options.passes != nullptr && options.passes->RastersReceivers() &&
            !serialRaster && !LightMapTraceRequested() &&
            std::getenv("FOREVERVIEWER_LIGHTMAP_GPU_CPU_RECEIVERS") == nullptr;
    const bool receiverCheck = gpuReceivers && std::getenv("FOREVERVIEWER_LIGHTMAP_RECEIVER_CHECK") != nullptr;
    if (!gpuReceivers || receiverCheck) records.resize(texelCount);
    std::vector<std::uint8_t> gpuCoverage;
    if (gpuReceivers) {
        std::vector<OverlapFragment> unused;
        std::vector<LightMapBakePasses::ReceiverInstance> receiverInstanceList;
        std::map<std::pair<const void *, std::uint32_t>, std::vector<std::array<float, 3u>>> rasterNormals;
        for (std::size_t instanceIndex = 0u; instanceIndex < scene.instances.size(); ++instanceIndex) {
            const auto before = rasterCounters.instances;
            rasterInstance(instanceIndex, RasterPhase::Select, rasterCounters, unused);
            if (rasterCounters.instances == before) continue;
            const auto &instance = scene.instances[instanceIndex];
            const auto &mesh = scene.meshes[instance.meshIndex];
            const auto compression = mesh.nativeUnitVectorCompressionEligible ? 2u : 0u;
            auto &normals = rasterNormals[{&mesh, compression}];
            if (normals.size() != mesh.vertices.size()) {
                normals.resize(mesh.vertices.size());
                for (std::size_t vertex = 0u; vertex < mesh.vertices.size(); ++vertex) {
                    const Vec3 normal = NativeRasterVertexNormal(ToVec3(mesh.vertices[vertex].normal), compression);
                    normals[vertex] = {normal.x, normal.y, normal.z};
                }
            }
            LightMapBakePasses::ReceiverInstance receiver;
            receiver.mesh = &mesh;
            receiver.rasterNormals = &normals;
            const auto &t = instance.worldTransform;
            receiver.transform = {t.basisX.x, t.basisX.y, t.basisX.z, t.basisY.x, t.basisY.y, t.basisY.z,
                                  t.basisZ.x, t.basisZ.y, t.basisZ.z, t.translation.x, t.translation.y,
                                  t.translation.z};
            receiver.mapping = output.instanceMappings[instanceIndex];
            receiver.uvIndex = *PreLightUvIndex(scene.materials[instance.materialIndex]);
            receiver.ordinalBase = triangleOrdinals[instanceIndex];
            receiver.chart = static_cast<std::uint32_t>(instanceIndex);
            receiver.packed = packedPreLightInstances.find(instanceIndex) != packedPreLightInstances.end();
            receiver.ambientEligible = NativeRgbAmbientMaterial(scene.materials[instance.materialIndex]);
            receiverInstanceList.push_back(receiver);
        }
        if (!options.passes->RasterReceivers(receiverInstanceList, !options.ambientDirectionalAsRedGreen,
                                             &gpuCoverage, diagnostic)) return false;
        if (!options.ambientDirectionalAsRedGreen && !receiverCheck &&
            !ReadGpuReceiverRecords(*options.passes, texelCount, &records, &overlappingRgbReceivers,
                                    &overlappingRgbReceiverHeads, diagnostic)) return false;
    } else if (serialRaster) {
        std::vector<OverlapFragment> unused;
        for (std::size_t instanceIndex = 0u; instanceIndex < scene.instances.size(); ++instanceIndex) {
            rasterInstance(instanceIndex, RasterPhase::Serial, rasterCounters, unused);
        }
    }
    // The CPU raster (both passes on the worker threads); a GPU bake runs it
    // only to check its receivers against it.
    const auto cpuRaster = [&]() {
        rasterWinners = std::make_unique<std::atomic<std::uint32_t>[]>(texelCount);
        for (std::size_t texel = 0u; texel < texelCount; ++texel) {
            rasterWinners[texel].store(0u, std::memory_order_relaxed);
        }
        std::uint32_t rasterThreads = options.threadCount != 0u
                ? options.threadCount : std::max(1u, std::thread::hardware_concurrency());
        rasterThreads = std::clamp(rasterThreads, 1u, 64u);
        ParallelExecutor rasterExecutor(rasterThreads);
        std::mutex rasterMutex;
        std::vector<OverlapFragment> overlapFragments;
        for (const RasterPhase phase : {RasterPhase::Winners, RasterPhase::Records}) {
            std::atomic<std::size_t> nextInstance{0u};
            rasterExecutor.Run([&]() {
                RasterCounters counters;
                std::vector<OverlapFragment> overlaps;
                for (std::size_t instanceIndex = nextInstance.fetch_add(1u);
                     instanceIndex < scene.instances.size();
                     instanceIndex = nextInstance.fetch_add(1u)) {
                    rasterInstance(instanceIndex, phase, counters, overlaps);
                }
                const std::lock_guard<std::mutex> lock(rasterMutex);
                if (phase == RasterPhase::Winners) {
                    rasterCounters.triangles += counters.triangles;
                    rasterCounters.staticRejected += counters.staticRejected;
                    rasterCounters.invalidRejected += counters.invalidRejected;
                    rasterCounters.unmappedRejected += counters.unmappedRejected;
                    rasterCounters.noPreLightRejected += counters.noPreLightRejected;
                    rasterCounters.uvRejected += counters.uvRejected;
                    rasterCounters.instances += counters.instances;
                    rasterCounters.basisMin = Minimum(rasterCounters.basisMin, counters.basisMin);
                    rasterCounters.basisMax = Maximum(rasterCounters.basisMax, counters.basisMax);
                }
                overlapFragments.insert(overlapFragments.end(),
                                        std::make_move_iterator(overlaps.begin()),
                                        std::make_move_iterator(overlaps.end()));
            });
        }
        std::sort(overlapFragments.begin(), overlapFragments.end(),
                  [](const OverlapFragment &left, const OverlapFragment &right) {
                      return left.texel != right.texel ? left.texel < right.texel
                                                       : left.ordinal < right.ordinal;
                  });
        for (const OverlapFragment &fragment : overlapFragments) {
            const auto overlapIndex = static_cast<std::uint32_t>(overlappingRgbReceivers.size());
            overlappingRgbReceivers.push_back(
                    {fragment.record, overlappingRgbReceiverHeads[fragment.texel]});
            overlappingRgbReceiverHeads[fragment.texel] = overlapIndex;
        }
    };
    if (!gpuReceivers && !serialRaster) cpuRaster();
    if (receiverCheck) {
        const RasterCounters gpuCounters = rasterCounters;
        rasterCounters = RasterCounters{};
        cpuRaster();
        rasterCounters = gpuCounters;
        if (!CheckGpuReceivers(*options.passes, records, overlappingRgbReceivers, overlappingRgbReceiverHeads,
                               options.atlasSize, diagnostic)) return false;
    }
    receiverTriangles = rasterCounters.triangles;
    receiverStaticRejected = rasterCounters.staticRejected;
    receiverInvalidRejected = rasterCounters.invalidRejected;
    receiverUnmappedRejected = rasterCounters.unmappedRejected;
    receiverNoPreLightRejected = rasterCounters.noPreLightRejected;
    receiverUvRejected = rasterCounters.uvRejected;
    receiverInstances = rasterCounters.instances;
    receiverBasisLengthMin = rasterCounters.basisMin;
    receiverBasisLengthMax = rasterCounters.basisMax;
    const auto receiverRasterEnd = std::chrono::steady_clock::now();
    output.statistics.receiverTriangles = receiverTriangles;
    output.statistics.rasterSeconds =
            std::chrono::duration<double>(std::chrono::steady_clock::now() -
                                          rasterStart)
                    .count();
    if (bakeCancelled()) {
        SetDiagnostic(diagnostic, "cancelled");
        return false;
    }
    if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
        std::fprintf(
                stderr,
                "standalone lightmap selection instances=%zu "
                "receivers=%llu rejectStatic=%llu rejectInvalid=%llu "
                "rejectUnmapped=%llu rejectNoPreLight=%llu rejectUv=%llu "
                "shadowBoundsInstances=%llu "
                "shadowBounds=%g,%g,%g:%g,%g,%g "
                "casterBounds=%g,%g,%g:%g,%g,%g "
                "receiverBasisLen=%g,%g,%g:%g,%g,%g "
                "occluderTriangles=%llu "
                "occluderRejectStatic=%llu occluderRejectMaterial=%llu\n",
                scene.instances.size(),
                static_cast<unsigned long long>(receiverInstances),
                static_cast<unsigned long long>(receiverStaticRejected),
                static_cast<unsigned long long>(receiverInvalidRejected),
                static_cast<unsigned long long>(receiverUnmappedRejected),
                static_cast<unsigned long long>(receiverNoPreLightRejected),
                static_cast<unsigned long long>(receiverUvRejected),
                static_cast<unsigned long long>(shadowBoundsInstances),
                shadowVolumeBounds.minimum.x, shadowVolumeBounds.minimum.y,
                shadowVolumeBounds.minimum.z, shadowVolumeBounds.maximum.x,
                shadowVolumeBounds.maximum.y, shadowVolumeBounds.maximum.z,
                casterBounds.minimum.x, casterBounds.minimum.y,
                casterBounds.minimum.z, casterBounds.maximum.x,
                casterBounds.maximum.y, casterBounds.maximum.z,
                receiverBasisLengthMin.x, receiverBasisLengthMin.y,
                receiverBasisLengthMin.z, receiverBasisLengthMax.x,
                receiverBasisLengthMax.y, receiverBasisLengthMax.z,
                static_cast<unsigned long long>(
                        output.statistics.occluderTriangles),
                static_cast<unsigned long long>(occluderStaticRejected),
                static_cast<unsigned long long>(occluderMaterialRejected));
        std::fprintf(
                stderr,
                "standalone lightmap ordinary vpacker runtime-lod "
                "bypasses=%llu "
                "diagnostic-static-grid-bypasses=%llu\n",
                static_cast<unsigned long long>(vpackerRuntimeLodBypasses),
                static_cast<unsigned long long>(diagnosticStaticGridBypasses));
    }

    std::vector<std::uint32_t> covered;
    covered.reserve(texelCount);
    for (std::uint32_t index = 0u;
         index < static_cast<std::uint32_t>(texelCount); ++index) {
        if (gpuReceivers ? gpuCoverage[index] != 0u : records[index].chart != InvalidIndex) {
            covered.push_back(index);
        }
    }
    output.statistics.coveredTexels = covered.size();
    if (covered.empty()) {
        SetDiagnostic(diagnostic, "standalone light-map rasterized no texels");
        return false;
    }
    if (traceAtlasTexel.has_value()) {
        const std::uint32_t x = (*traceAtlasTexel)[0];
        const std::uint32_t y = (*traceAtlasTexel)[1];
        const std::uint32_t texelIndex = y * options.atlasSize + x;
        const TexelRecord &record = records[texelIndex];
        if (record.chart != InvalidIndex &&
            record.chart < scene.instances.size()) {
            traceOnlyInstance = static_cast<std::size_t>(record.chart);
            std::fprintf(stderr,
                         "standalone lightmap atlas trace x=%u y=%u chart=%u "
                         "sourceTriangle=%u\n",
                         x, y, record.chart, record.sourceTriangle);
            if (!overlappingRgbReceiverHeads.empty()) {
                std::vector<const TexelRecord *> fragments;
                for (std::uint32_t overlap =
                             overlappingRgbReceiverHeads[texelIndex];
                     overlap != InvalidIndex;
                     overlap = overlappingRgbReceivers[overlap].next) {
                    fragments.push_back(
                            &overlappingRgbReceivers[overlap].record);
                }
                std::reverse(fragments.begin(), fragments.end());
                fragments.push_back(&record);
                for (std::size_t fragment = 0u;
                     fragment < fragments.size(); ++fragment) {
                    const TexelRecord &candidate = *fragments[fragment];
                    std::fprintf(
                            stderr,
                            "standalone lightmap atlas fragment index=%zu "
                            "chart=%u sourceTriangle=%u pos=%.9g,%.9g,%.9g "
                            "normal=%.9g,%.9g,%.9g hexpos=%a,%a,%a\n",
                            fragment, candidate.chart,
                            candidate.sourceTriangle,
                            candidate.position.x, candidate.position.y,
                            candidate.position.z, candidate.normal.x,
                            candidate.normal.y, candidate.normal.z,
                            static_cast<double>(candidate.position.x),
                            static_cast<double>(candidate.position.y),
                            static_cast<double>(candidate.position.z));
                }
            }
        } else {
            std::fprintf(stderr,
                         "standalone lightmap atlas trace x=%u y=%u uncovered\n",
                         x, y);
        }
    }

    output.rgbaPixels.assign(texelCount * 4u, 0u);
    output.coverageMask.assign(texelCount, 0u);
    for (const std::uint32_t index : covered) {
        output.coverageMask[index] = 255u;
    }
    for (const std::uint32_t index : covered) {
        output.rgbaPixels[static_cast<std::size_t>(index) * 4u + 3u] = 255u;
    }

    if (const char *receiverCapture = std::getenv(
                "FOREVERVIEWER_LIGHTMAP_TRACE_RECEIVER_CAPTURE")) {
        std::vector<float> row(options.atlasSize);
        for (std::size_t component = 0u; component < 6u; ++component) {
            std::ofstream capture(std::string(receiverCapture) + "." +
                                          std::to_string(component) + ".f32",
                                  std::ios::binary | std::ios::trunc);
            for (std::size_t y = 0u; y < options.atlasSize; ++y) {
                for (std::size_t x = 0u; x < options.atlasSize; ++x) {
                    const std::size_t index = y * options.atlasSize + x;
                    const auto &record = records[index];
                    const Vec3 &value = component < 3u
                            ? record.position : record.normal;
                    row[x] = output.coverageMask[index] == 0u ? 0.0f
                            : component % 3u == 0u ? value.x
                            : component % 3u == 1u ? value.y : value.z;
                }
                capture.write(reinterpret_cast<const char *>(row.data()),
                              static_cast<std::streamsize>(row.size() * sizeof(float)));
            }
            if (!capture) {
                SetDiagnostic(diagnostic, "standalone receiver capture failed");
                return false;
            }
        }
        std::ofstream mask(std::string(receiverCapture) + ".mask",
                           std::ios::binary | std::ios::trunc);
        mask.write(reinterpret_cast<const char *>(output.coverageMask.data()),
                   static_cast<std::streamsize>(output.coverageMask.size()));
        SetDiagnostic(diagnostic, mask ? "standalone receivers captured"
                                       : "standalone receiver mask capture failed");
        return false;
    }

    if (const char *ambientCapture = std::getenv(
                "FOREVERVIEWER_LIGHTMAP_TRACE_RGB_AMBIENT_CAPTURE")) {
        std::vector<std::uint8_t> pixels(texelCount * 4u, 0u);
        for (const std::uint32_t index : covered) {
            const auto &record = records[index];
            if (record.chart >= scene.instances.size()) continue;
            const auto &instance = scene.instances[record.chart];
            if (instance.materialIndex >= scene.materials.size() ||
                !NativeRgbAmbientMaterial(scene.materials[instance.materialIndex])) continue;
            const auto value = SampleRgbAmbientCube(options.rgbAmbientCubeFaces, record.normal);
            const std::size_t pixel = static_cast<std::size_t>(index) * 4u;
            pixels[pixel] = ToByte(value.x);
            pixels[pixel + 1u] = ToByte(value.y);
            pixels[pixel + 2u] = ToByte(value.z);
            pixels[pixel + 3u] = 255u;
        }
        std::ofstream capture(ambientCapture, std::ios::binary);
        capture.write(reinterpret_cast<const char *>(pixels.data()),
                      static_cast<std::streamsize>(pixels.size()));
        SetDiagnostic(diagnostic, capture ? "standalone RGB ambient base captured"
                                          : "standalone RGB ambient capture failed");
        return false;
    }

    if (const char *ambientEligibilityCapture = std::getenv(
                "FOREVERVIEWER_LIGHTMAP_TRACE_AMBIENT_ELIGIBILITY")) {
        std::vector<std::uint8_t> eligible(texelCount, 0u);
        for (const std::uint32_t index : covered) {
            const std::uint32_t instanceIndex = records[index].chart;
            if (instanceIndex >= scene.instances.size()) continue;
            const auto &instance = scene.instances[instanceIndex];
            if (instance.materialIndex < scene.materials.size() &&
                NativeRgbAmbientMaterial(
                        scene.materials[instance.materialIndex])) {
                eligible[index] = 255u;
            }
        }
        std::ofstream capture(ambientEligibilityCapture,
                              std::ios::binary | std::ios::trunc);
        capture.write(
                reinterpret_cast<const char *>(eligible.data()),
                static_cast<std::streamsize>(eligible.size()));
        SetDiagnostic(diagnostic,
                      "standalone RGB ambient eligibility captured");
        return false;
    }

    Vec3 sunDirection = Normalize({options.sunDirection[0],
                                   options.sunDirection[1],
                                   options.sunDirection[2]});
    if (std::getenv("FOREVERVIEWER_LIGHTMAP_TRACE_NEGATE_SUN_X") != nullptr) {
        sunDirection.x = -sunDirection.x;
    }
    const std::uint32_t requestedAmbientCount = options.ambientSampleCount != 0u
            ? options.ambientSampleCount
            : StandaloneLightMapAmbientSampleCount(options.lightMapCompute);
    if (requestedAmbientCount == 0u) {
        SetDiagnostic(diagnostic, "standalone light-map has no ambient samples");
        return false;
    }
    std::vector<Vec3> ambientSamples;
    if (!options.ambientSamples.empty()) {
        ambientSamples.reserve(options.ambientSamples.size());
        for (const auto &sample : options.ambientSamples) {
            // ComputeSpherePoints_Amb copies the authored buffer verbatim;
            // ShaderFxSetLightDir uploads that vector without normalizing it.
            ambientSamples.push_back({sample[0], sample[1], sample[2]});
        }
    } else {
        ambientSamples = UniformSphereSamples(requestedAmbientCount);
    }
    const std::uint32_t ambientCount =
            static_cast<std::uint32_t>(ambientSamples.size());
    if (ambientCount == 0u) {
        SetDiagnostic(diagnostic, "standalone light-map resolved no ambient samples");
        return false;
    }
    if (const char *rasterCapture = std::getenv(
                "FOREVERVIEWER_LIGHTMAP_TRACE_RASTER_CAPTURE")) {
        std::vector<std::uint16_t> firstSample(texelCount, 0u);
        const Vec3 incoming = ambientSamples.front() * -1.0f;
        const float scale = 4.0f / static_cast<float>(ambientCount);
        for (const std::uint32_t index : covered) {
            const float cosine =
                    std::max(0.0f, Dot(records[index].normal, incoming));
            firstSample[index] = static_cast<std::uint16_t>(std::lround(
                    QuantizeAccumulationUnorm16(cosine * scale) * 65535.0f));
        }
        std::ofstream capture(rasterCapture,
                              std::ios::binary | std::ios::trunc);
        capture.write(reinterpret_cast<const char *>(firstSample.data()),
                      static_cast<std::streamsize>(
                              firstSample.size() * sizeof(firstSample[0])));
        std::ofstream mask(std::string(rasterCapture) + ".mask",
                           std::ios::binary | std::ios::trunc);
        mask.write(reinterpret_cast<const char *>(output.coverageMask.data()),
                   static_cast<std::streamsize>(output.coverageMask.size()));
        std::fprintf(stderr,
                     "standalone lightmap raster capture sample=%g,%g,%g "
                     "path=%s\n",
                     ambientSamples.front().x, ambientSamples.front().y,
                     ambientSamples.front().z, rasterCapture);
        SetDiagnostic(diagnostic, "standalone light-map raster captured");
        return false;
    }
    if (options.shadowExtentScale > 1.0f) {
        nativeShadowVolumeBounds.half =
                nativeShadowVolumeBounds.half * options.shadowExtentScale;
    }
    const std::vector<Vec3> directionalSamples = NativeDirectionalConeSamples(
            sunDirection, options.directionalSampleCount,
            options.directionalHalfAngleDegrees,
            options.directionalSphereSamples,
            options.directionalSphereMaximumCount);
    std::vector<NativeShadowProjection> ambientShadowProjections;
    ambientShadowProjections.reserve(ambientSamples.size());
    const bool reverseAmbientProjection =
            std::getenv("FOREVERVIEWER_LIGHTMAP_TRACE_REVERSE_AMBIENT_DOV") !=
            nullptr;
    for (const Vec3 &sample : ambientSamples) {
        NativeShadowProjection projection = BuildNativeShadowProjection(
                nativeShadowVolumeBounds,
                reverseAmbientProjection ? sample * -1.0f : sample,
                &nativeCasterBounds, options.shadowMapSize);
        ambientShadowProjections.push_back(projection);
    }
    std::vector<std::vector<std::uint32_t>> ambientShadowMipLevels;
    if (ambientUsesVpacker) {
        ambientShadowMipLevels.reserve(ambientShadowProjections.size());
        for (std::size_t index = 0u;
             index < ambientShadowProjections.size(); ++index) {
            // AllTreesHq renders the authored quality-0 member of every MIP
            // tree. It does not make the runtime camera-distance selection
            // used by the ordinary world renderer.
            ambientShadowMipLevels.emplace_back(scene.mipSelectors.size(), 0u);
        }
    }
    std::vector<NativeShadowProjection> directionalShadowProjections;
    directionalShadowProjections.reserve(directionalSamples.size());
    for (const Vec3 &direction : directionalSamples) {
        NativeShadowProjection projection = BuildNativeShadowProjection(
                nativeShadowVolumeBounds, direction * -1.0f,
                &nativeCasterBounds, options.shadowMapSize);
        directionalShadowProjections.push_back(projection);
    }
    std::vector<std::vector<std::uint32_t>> directionalShadowMipLevels;
    if (directionalUsesVpacker) {
        directionalShadowMipLevels.reserve(
                directionalShadowProjections.size());
        for (std::size_t index = 0u;
             index < directionalShadowProjections.size(); ++index) {
            directionalShadowMipLevels.emplace_back(
                    scene.mipSelectors.size(), 0u);
        }
    }
    if (std::getenv("FOREVERVIEWER_LIGHTMAP_TRACE_SHADOW_PROJECTIONS") !=
        nullptr) {
        const auto dumpProjection = [](const char *kind, std::size_t index,
                                       const Vec3 &sample,
                                       const NativeShadowProjection &projection) {
            std::fprintf(
                    stderr,
                    "standalone lightmap shadow projection kind=%s index=%zu "
                    "sample=%g,%g,%g dov=%g,%g,%g half=%g,%g "
                    "near=%g far=%g range=%g inv=%0.9g receiverBias=%0.9g\n",
                    kind, index, sample.x, sample.y, sample.z,
                    projection.dov.x, projection.dov.y, projection.dov.z,
                    projection.halfX, projection.halfY, projection.nearZ,
                    projection.farZ, projection.farZ - projection.nearZ,
                    projection.inverseDepthRange,
                    projection.receiverDepthBias);
        };
        for (std::size_t index = 0u; index < ambientSamples.size(); ++index) {
            dumpProjection("ambient", index, ambientSamples[index],
                           ambientShadowProjections[index]);
        }
        for (std::size_t index = 0u; index < directionalSamples.size();
             ++index) {
            dumpProjection("directional", index, directionalSamples[index],
                           directionalShadowProjections[index]);
        }
    }

    const bool directionalTraceOnly =
            traceOnlyInstance.has_value() &&
            std::getenv("FOREVERVIEWER_LIGHTMAP_TRACE_DIRECTIONAL_ONLY") !=
                    nullptr &&
            std::getenv("FOREVERVIEWER_LIGHTMAP_TRACE_DIRECTION_VARIANTS") ==
                    nullptr;
    if (directionalTraceOnly) {
        const std::size_t instanceIndex = *traceOnlyInstance;
        const auto &mapping = output.instanceMappings[instanceIndex];
        const std::uint32_t x = traceAtlasTexel.has_value()
                ? (*traceAtlasTexel)[0]
                : std::min<std::uint32_t>(
                          options.atlasSize - 1u,
                          static_cast<std::uint32_t>(std::floor(
                                  (mapping[2] + 0.5f * mapping[0]) * atlas)));
        const std::uint32_t y = traceAtlasTexel.has_value()
                ? (*traceAtlasTexel)[1]
                : std::min<std::uint32_t>(
                          options.atlasSize - 1u,
                          static_cast<std::uint32_t>(std::floor(
                                  (mapping[3] + 0.5f * mapping[1]) * atlas)));
        const std::uint32_t texelIndex = y * options.atlasSize + x;
        const TexelRecord &record = records[texelIndex];
        if (record.chart == instanceIndex &&
            !directionalShadowProjections.empty()) {
            Aabb beamBounds;
            float beamPadding = 0.0f;
            for (const auto &projection : directionalShadowProjections) {
                const Vec3 receiverLight = NativeShadowLightSpace(
                        projection, record.position);
                beamBounds.Include(
                        record.position + projection.dov *
                                (projection.nearZ - receiverLight.z));
                beamBounds.Include(
                        record.position + projection.dov *
                                (projection.farZ - receiverLight.z));
                const float pixelWorld = 2.0f *
                        std::max(projection.halfX, projection.halfY) / 2048.0f;
                beamPadding = std::max(beamPadding, pixelWorld * 2.0f);
            }
            const Vec3 padding{beamPadding, beamPadding, beamPadding};
            beamBounds.minimum = beamBounds.minimum - padding;
            beamBounds.maximum = beamBounds.maximum + padding;

            const std::size_t before = traceTriangles.size();
            std::vector<std::uint32_t> remap(
                    before, InvalidIndex);
            std::vector<TraceTriangle> filtered;
            filtered.reserve(std::min<std::size_t>(before, 65536u));
            for (std::size_t oldIndex = 0u; oldIndex < before; ++oldIndex) {
                const TraceTriangle &triangle = traceTriangles[oldIndex];
                if (!BoundsIntersect(triangle.bounds, beamBounds)) continue;
                const bool mayCover = std::any_of(
                        directionalShadowProjections.begin(),
                        directionalShadowProjections.end(),
                        [&](const NativeShadowProjection &projection) {
                            return NativeShadowTriangleMayCoverReceiverSample(
                                    projection, triangle, record.position);
                        });
                if (!mayCover) continue;
                remap[oldIndex] = static_cast<std::uint32_t>(filtered.size());
                filtered.push_back(triangle);
            }
            for (TexelRecord &candidate : records) {
                if (candidate.sourceTriangle == InvalidIndex) continue;
                candidate.sourceTriangle =
                        candidate.sourceTriangle < remap.size()
                        ? remap[candidate.sourceTriangle] : InvalidIndex;
            }
            traceTriangles = std::move(filtered);
            std::fprintf(
                    stderr,
                    "standalone lightmap directional trace caster filter "
                    "before=%zu after=%zu beam=%g,%g,%g:%g,%g,%g\n",
                    before, traceTriangles.size(),
                    beamBounds.minimum.x, beamBounds.minimum.y,
                    beamBounds.minimum.z, beamBounds.maximum.x,
                    beamBounds.maximum.y, beamBounds.maximum.z);
            for (std::size_t triangleIndex = 0u;
                 triangleIndex < traceTriangles.size(); ++triangleIndex) {
                const TraceTriangle &triangle = traceTriangles[triangleIndex];
                const Vec3 b = triangle.a + triangle.edge1;
                const Vec3 c = triangle.a + triangle.edge2;
                const auto &caster = scene.instances[triangle.instanceIndex];
                const auto &material = caster.materialIndex < scene.materials.size()
                        ? scene.materials[caster.materialIndex]
                        : sandbox::PhysicsSandboxRenderMaterial{};
                std::fprintf(
                        stderr,
                        "standalone lightmap directional candidate index=%zu "
                        "instance=%u sourceTriangle=%u block=%s object=%s "
                        "material=%s a=%g,%g,%g b=%g,%g,%g c=%g,%g,%g\n",
                        triangleIndex, triangle.instanceIndex,
                        triangle.sourceTriangleIndex,
                        caster.provenance.blockName.c_str(),
                        caster.provenance.sceneObjectId.c_str(),
                        material.sourcePath.c_str(), triangle.a.x, triangle.a.y,
                        triangle.a.z, b.x, b.y, b.z, c.x, c.y, c.z);
            }
            struct DiagnosticGeometryHit {
                float distance;
                float u;
                float v;
                float determinant;
                std::size_t instanceIndex;
                std::size_t triangleIndex;
            };
            std::vector<DiagnosticGeometryHit> diagnosticGeometryHits;
            const NativeShadowProjection &diagnosticProjection =
                    directionalShadowProjections[0];
            const Vec2 diagnosticShadowPixel = NativeShadowTexturePixel(
                    diagnosticProjection, record.position);
            const float DiagnosticShadowSize = static_cast<float>(options.shadowMapSize);
            const float DiagnosticTextureScale =
                    -(DiagnosticShadowSize - 2.0f) * 0.5f /
                    DiagnosticShadowSize;
            const float DiagnosticTextureTranslate =
                    0.5f / DiagnosticShadowSize + 0.5f;
            const float diagnosticSampleU =
                    (std::floor(diagnosticShadowPixel.x) + 0.5f) /
                    DiagnosticShadowSize;
            const float diagnosticSampleV =
                    (std::floor(diagnosticShadowPixel.y) + 0.5f) /
                    DiagnosticShadowSize;
            const Vec3 diagnosticRayOrigin = diagnosticProjection.center +
                    diagnosticProjection.side *
                            ((diagnosticSampleU - DiagnosticTextureTranslate) /
                             DiagnosticTextureScale *
                             diagnosticProjection.halfX) +
                    diagnosticProjection.up *
                            ((diagnosticSampleV - DiagnosticTextureTranslate) /
                             DiagnosticTextureScale *
                             diagnosticProjection.halfY) +
                    diagnosticProjection.dov * diagnosticProjection.nearZ;
            for (std::size_t candidateInstanceIndex = 0u;
                 candidateInstanceIndex < scene.instances.size();
                 ++candidateInstanceIndex) {
                const auto &candidateInstance =
                        scene.instances[candidateInstanceIndex];
                if (candidateInstance.meshIndex >= scene.meshes.size() ||
                    candidateInstance.materialIndex >= scene.materials.size()) {
                    continue;
                }
                const auto &candidateMesh =
                        scene.meshes[candidateInstance.meshIndex];
                const auto &candidateMaterial =
                        scene.materials[candidateInstance.materialIndex];
                if (candidateInstance.provenance.sceneObjectId == "Warp" ||
                        candidateInstance.provenance.blockName ==
                            "StadiumInflatablePillar" ||
                    candidateInstance.provenance.blockName ==
                            "StadiumPlatformCheckpointLeft") {
                    const Vec3 meshMinimum = TransformPoint(
                            candidateInstance.worldTransform,
                            ToVec3(candidateMesh.boundsMin));
                    const Vec3 meshMaximum = TransformPoint(
                            candidateInstance.worldTransform,
                            ToVec3(candidateMesh.boundsMax));
                    std::fprintf(
                            stderr,
                            "standalone lightmap named-caster block=%s "
                            "instance=%zu pos=%g,%g,%g "
                            "meshBoundsCorners=%g,%g,%g:%g,%g,%g triangles=%zu "
                            "world=%u staticVision=%u visible=%u shadows=%u "
                            "material=%s\n",
                            candidateInstance.provenance.blockName.c_str(),
                            candidateInstanceIndex,
                            candidateInstance.worldTransform.translation.x,
                            candidateInstance.worldTransform.translation.y,
                            candidateInstance.worldTransform.translation.z,
                            meshMinimum.x, meshMinimum.y, meshMinimum.z,
                            meshMaximum.x, meshMaximum.y, meshMaximum.z,
                            candidateMesh.indices.size() / 3u,
                            ShadowWorldInstance(candidateInstance) ? 1u : 0u,
                            candidateInstance.staticVisionCorpus ? 1u : 0u,
                            candidateInstance.visible ? 1u : 0u,
                            candidateInstance.castsShadows ? 1u : 0u,
                            candidateMaterial.sourcePath.c_str());
                }
                for (std::size_t candidateTriangleIndex = 0u;
                     candidateTriangleIndex + 2u < candidateMesh.indices.size();
                     candidateTriangleIndex += 3u) {
                    const std::uint32_t ia =
                            candidateMesh.indices[candidateTriangleIndex];
                    const std::uint32_t ib =
                            candidateMesh.indices[candidateTriangleIndex + 1u];
                    const std::uint32_t ic =
                            candidateMesh.indices[candidateTriangleIndex + 2u];
                    if (ia >= candidateMesh.vertices.size() ||
                        ib >= candidateMesh.vertices.size() ||
                        ic >= candidateMesh.vertices.size()) {
                        continue;
                    }
                    TraceTriangle candidate;
                    candidate.a = TransformPoint(
                            candidateInstance.worldTransform,
                            ToVec3(candidateMesh.vertices[ia].position));
                    const Vec3 candidateB = TransformPoint(
                            candidateInstance.worldTransform,
                            ToVec3(candidateMesh.vertices[ib].position));
                    const Vec3 candidateC = TransformPoint(
                            candidateInstance.worldTransform,
                            ToVec3(candidateMesh.vertices[ic].position));
                    candidate.edge1 = candidateB - candidate.a;
                    candidate.edge2 = candidateC - candidate.a;
                    candidate.bounds.Include(candidate.a);
                    candidate.bounds.Include(candidateB);
                    candidate.bounds.Include(candidateC);
                    const Vec3 diagnosticP = Cross(
                            diagnosticProjection.dov, candidate.edge2);
                    const float diagnosticDeterminant = Dot(
                            candidate.edge1, diagnosticP);
                    if (std::fabs(diagnosticDeterminant) > 1.0e-9f) {
                        const float diagnosticInverse =
                                1.0f / diagnosticDeterminant;
                        const Vec3 diagnosticFromA =
                                diagnosticRayOrigin - candidate.a;
                        const float diagnosticU = Dot(
                                diagnosticFromA, diagnosticP) *
                                diagnosticInverse;
                        const Vec3 diagnosticQ = Cross(
                                diagnosticFromA, candidate.edge1);
                        const float diagnosticV = Dot(
                                diagnosticProjection.dov, diagnosticQ) *
                                diagnosticInverse;
                        const float diagnosticW =
                                1.0f - diagnosticU - diagnosticV;
                        const float diagnosticDistance = Dot(
                                candidate.edge2, diagnosticQ) *
                                diagnosticInverse;
                        if (diagnosticU >= -0.001f &&
                            diagnosticV >= -0.001f &&
                            diagnosticW >= -0.001f &&
                            diagnosticDistance > 0.0f &&
                            diagnosticDistance <
                                    diagnosticProjection.farZ -
                                            diagnosticProjection.nearZ) {
                            diagnosticGeometryHits.push_back({
                                    diagnosticDistance, diagnosticU,
                                    diagnosticV, diagnosticDeterminant,
                                    candidateInstanceIndex,
                                    candidateTriangleIndex / 3u});
                        }
                    }
                    if (!BoundsIntersect(candidate.bounds, beamBounds)) continue;
                    if (!std::any_of(
                                directionalShadowProjections.begin(),
                                directionalShadowProjections.end(),
                                [&](const NativeShadowProjection &projection) {
                                    return NativeShadowTriangleMayCoverReceiverSample(
                                            projection, candidate,
                                            record.position);
                                })) {
                        continue;
                    }
                    const bool accepted = ShadowWorldInstance(candidateInstance) &&
                            candidateInstance.staticVisionCorpus &&
                            ShadowCasterMaterial(candidateMaterial);
                    if (accepted) continue;
                    if (std::getenv(
                                "FOREVERVIEWER_LIGHTMAP_TRACE_REJECTED_CANDIDATES") ==
                        nullptr) {
                        continue;
                    }
                    std::fprintf(
                            stderr,
                            "standalone lightmap directional rejected-candidate "
                            "instance=%zu triangle=%zu world=%u staticVision=%u "
                            "materialAccepted=%u vpackerRegistered=%u treeBounds=%u "
                            "visibleId=%08x lod=%u mipLevel=%u "
                            "visible=%u casts=%u layer=%u block=%s object=%s material=%s "
                            "a=%g,%g,%g b=%g,%g,%g c=%g,%g,%g\n",
                            candidateInstanceIndex, candidateTriangleIndex / 3u,
                            ShadowWorldInstance(candidateInstance) ? 1u : 0u,
                            candidateInstance.staticVisionCorpus ? 1u : 0u,
                            ShadowCasterMaterial(candidateMaterial) ? 1u : 0u,
                            candidateInstance.vpackerRegisteredObject ? 1u : 0u,
                            candidateInstance.hasVpackerTreeBounds ? 1u : 0u,
                            candidateInstance.vpackerShaderVisibleId,
                            candidateInstance.lodLevel,
                            candidateInstance.mipBindings.empty() ? 0u :
                                    candidateInstance.mipBindings.front().level,
                            candidateInstance.visible ? 1u : 0u,
                            candidateInstance.castsShadows ? 1u : 0u,
                            static_cast<unsigned>(candidateInstance.renderLayer),
                            candidateInstance.provenance.blockName.c_str(),
                            candidateInstance.provenance.sceneObjectId.c_str(),
                            candidateMaterial.sourcePath.c_str(), candidate.a.x,
                            candidate.a.y, candidate.a.z, candidateB.x,
                            candidateB.y, candidateB.z, candidateC.x,
                            candidateC.y, candidateC.z);
                }
            }
            std::sort(
                    diagnosticGeometryHits.begin(), diagnosticGeometryHits.end(),
                    [](const DiagnosticGeometryHit &left,
                       const DiagnosticGeometryHit &right) {
                        return left.distance < right.distance;
                    });
            std::fprintf(
                    stderr,
                    "standalone lightmap all-geometry sample=0 shadow=%g,%g "
                    "receiver=%g,%g,%g hits=%zu\n",
                    diagnosticShadowPixel.x, diagnosticShadowPixel.y,
                    record.position.x, record.position.y, record.position.z,
                    diagnosticGeometryHits.size());
            for (std::size_t rank = 0u;
                 rank < std::min<std::size_t>(
                                diagnosticGeometryHits.size(), 64u);
                 ++rank) {
                const DiagnosticGeometryHit &hit = diagnosticGeometryHits[rank];
                const auto &hitInstance = scene.instances[hit.instanceIndex];
                const auto &hitMaterial =
                        hitInstance.materialIndex < scene.materials.size()
                        ? scene.materials[hitInstance.materialIndex]
                        : sandbox::PhysicsSandboxRenderMaterial{};
                std::fprintf(
                        stderr,
                        "standalone lightmap all-geometry hit rank=%zu "
                        "depth=%0.9g distance=%g instance=%zu triangle=%zu "
                        "uvw=%g,%g,%g det=%g world=%u staticVision=%u "
                        "registered=%u treeBounds=%u visibleId=%08x lod=%u "
                        "mipLevel=%u flags=%08x req=%08x block=%s object=%s "
                        "material=%s\n",
                        rank,
                        hit.distance * diagnosticProjection.inverseDepthRange,
                        hit.distance, hit.instanceIndex, hit.triangleIndex,
                        hit.u, hit.v, 1.0f - hit.u - hit.v,
                        hit.determinant,
                        ShadowWorldInstance(hitInstance) ? 1u : 0u,
                        hitInstance.staticVisionCorpus ? 1u : 0u,
                        hitInstance.vpackerRegisteredObject ? 1u : 0u,
                        hitInstance.hasVpackerTreeBounds ? 1u : 0u,
                        hitInstance.vpackerShaderVisibleId,
                        hitInstance.lodLevel,
                        hitInstance.mipBindings.empty() ? 0u :
                                hitInstance.mipBindings.front().level,
                        hitMaterial.shaderFlags,
                        hitMaterial.shaderRequirementFlags,
                        hitInstance.provenance.blockName.c_str(),
                        hitInstance.provenance.sceneObjectId.c_str(),
                        hitMaterial.sourcePath.c_str());
            }
        }
    }

    const bool traceOnCpu = options.passes == nullptr;
    TriangleBvh bvh(std::move(traceTriangles), false, traceOnCpu);
    const bool diagnosticExcludeReceiverInstance =
            std::getenv(
                    "FOREVERVIEWER_LIGHTMAP_TRACE_EXCLUDE_RECEIVER_INSTANCE") !=
            nullptr;

    if (const char *oraclePath = std::getenv(
                "FOREVERVIEWER_LIGHTMAP_TRACE_DIRECTIONAL_VISIBILITY_ORACLE")) {
        std::ifstream oracle(oraclePath, std::ios::binary);
        std::array<char, 32u> header{};
        std::vector<std::uint16_t> oraclePixels(texelCount * 2u);
        if (!oracle.read(header.data(), header.size()) ||
            !oracle.read(reinterpret_cast<char *>(oraclePixels.data()),
                         static_cast<std::streamsize>(
                                 oraclePixels.size() *
                                 sizeof(oraclePixels[0]))) ||
            directionalShadowProjections.empty()) {
            SetDiagnostic(diagnostic,
                          "standalone light-map visibility oracle is invalid");
            return false;
        }
        struct VisibilityMismatch {
            std::uint32_t texel;
            std::uint32_t chart;
            std::uint32_t hitTriangle;
            std::int32_t shadowX;
            std::int32_t shadowY;
            float hitU;
            float hitV;
            float receiverX;
            float receiverY;
            float receiverZ;
            float receiverDepth;
            float currentShadowDepth;
            std::uint8_t nativeVisible;
            std::uint8_t currentVisible;
            std::uint8_t padding[2];
        };
        std::vector<VisibilityMismatch> mismatches;
        std::unordered_map<std::uint32_t, std::uint64_t> falseBlockers;
        std::uint64_t nativeVisibleCount = 0u;
        std::uint64_t currentVisibleCount = 0u;
        float oracleRasterCenter = 0.5f;
        if (const char *center = std::getenv(
                    "FOREVERVIEWER_LIGHTMAP_TRACE_RASTER_CENTER")) {
            char *end = nullptr;
            const float parsed = std::strtof(center, &end);
            if (end != center && *end == '\0') oracleRasterCenter = parsed;
        }
        for (const std::uint32_t texelIndex : covered) {
            const bool nativeVisible =
                    oraclePixels[static_cast<std::size_t>(texelIndex) * 2u] !=
                    0u;
            std::uint32_t hit = InvalidIndex;
            const bool currentVisible = NativeShadowVisible(
                    bvh, directionalShadowProjections[0],
                    records[texelIndex].position, &hit, true,
                    0, 0, true, directionalUsesVpacker, InvalidIndex,
                    oracleRasterCenter,
                    directionalUsesVpacker ? &scene : nullptr,
                    directionalUsesVpacker
                            ? &directionalShadowMipLevels[0] : nullptr);
            nativeVisibleCount += nativeVisible ? 1u : 0u;
            currentVisibleCount += currentVisible ? 1u : 0u;
            if (nativeVisible == currentVisible) continue;
            const Vec2 shadowPixel = NativeShadowTexturePixel(
                    directionalShadowProjections[0],
                    records[texelIndex].position);
            float hitU = std::numeric_limits<float>::quiet_NaN();
            float hitV = std::numeric_limits<float>::quiet_NaN();
            if (hit != InvalidIndex && hit < bvh.Triangles().size()) {
                const float ShadowMapSize = static_cast<float>(options.shadowMapSize);
                const auto &projection = directionalShadowProjections[0];
                const float textureScale =
                        -(ShadowMapSize - 2.0f) * 0.5f / ShadowMapSize;
                const float textureTranslate =
                        0.5f / ShadowMapSize + 0.5f;
                const float sampleU =
                        (std::floor(shadowPixel.x) + oracleRasterCenter) /
                        ShadowMapSize;
                const float sampleV =
                        (std::floor(shadowPixel.y) + oracleRasterCenter) /
                        ShadowMapSize;
                const Vec3 rayOrigin = projection.center +
                        projection.side *
                                ((sampleU - textureTranslate) / textureScale *
                                 projection.halfX) +
                        projection.up *
                                ((sampleV - textureTranslate) / textureScale *
                                 projection.halfY) +
                        projection.dov * projection.nearZ;
                const TraceTriangle &triangle = bvh.Triangles()[hit];
                const Vec3 p = Cross(projection.dov, triangle.edge2);
                const float inverse = 1.0f / Dot(triangle.edge1, p);
                const Vec3 fromA = rayOrigin - triangle.a;
                hitU = Dot(fromA, p) * inverse;
                hitV = Dot(projection.dov,
                           Cross(fromA, triangle.edge1)) * inverse;
            }
            const Vec3 receiverLight = NativeShadowLightSpace(
                    directionalShadowProjections[0],
                    records[texelIndex].position);
            const float receiverDepth =
                    (receiverLight.z - directionalShadowProjections[0].nearZ) *
                            directionalShadowProjections[0].inverseDepthRange -
                    directionalShadowProjections[0].receiverDepthBias;
            const float currentShadowDepth = NativeShadowSampleDepth(
                    bvh, directionalShadowProjections[0],
                    static_cast<int>(std::floor(shadowPixel.x)),
                    static_cast<int>(std::floor(shadowPixel.y)), true, true,
                    directionalUsesVpacker, InvalidIndex, oracleRasterCenter,
                    directionalUsesVpacker ? &scene : nullptr,
                    directionalUsesVpacker
                            ? &directionalShadowMipLevels[0] : nullptr,
                    nullptr);
            mismatches.push_back({
                    texelIndex, records[texelIndex].chart, hit,
                    static_cast<std::int32_t>(std::floor(shadowPixel.x)),
                    static_cast<std::int32_t>(std::floor(shadowPixel.y)),
                    hitU, hitV, records[texelIndex].position.x,
                    records[texelIndex].position.y,
                    records[texelIndex].position.z, receiverDepth,
                    currentShadowDepth,
                    static_cast<std::uint8_t>(nativeVisible),
                    static_cast<std::uint8_t>(currentVisible), {0u, 0u}});
            if (nativeVisible && hit != InvalidIndex &&
                hit < bvh.Triangles().size()) {
                ++falseBlockers[bvh.Triangles()[hit].instanceIndex];
            }
        }
        std::ofstream mismatchOutput(
                std::string(oraclePath) + ".current-mismatches",
                std::ios::binary | std::ios::trunc);
        mismatchOutput.write(
                reinterpret_cast<const char *>(mismatches.data()),
                static_cast<std::streamsize>(
                        mismatches.size() * sizeof(mismatches[0])));
        std::vector<std::pair<std::uint32_t, std::uint64_t>> blockers(
                falseBlockers.begin(), falseBlockers.end());
        std::sort(blockers.begin(), blockers.end(),
                  [](const auto &left, const auto &right) {
                      return left.second > right.second;
                  });
        std::fprintf(
                stderr,
                "standalone lightmap directional visibility oracle "
                "center=%g native=%llu current=%llu mismatch=%zu\n",
                oracleRasterCenter,
                static_cast<unsigned long long>(nativeVisibleCount),
                static_cast<unsigned long long>(currentVisibleCount),
                mismatches.size());
        for (std::size_t rank = 0u;
             rank < std::min<std::size_t>(blockers.size(), 24u); ++rank) {
            const auto &instance = scene.instances[blockers[rank].first];
            const auto &material = instance.materialIndex < scene.materials.size()
                    ? scene.materials[instance.materialIndex]
                    : sandbox::PhysicsSandboxRenderMaterial{};
            std::fprintf(
                    stderr,
                    "standalone lightmap false blocker rank=%zu instance=%u "
                    "count=%llu flags=%08x block=%s object=%s material=%s\n",
                    rank, blockers[rank].first,
                    static_cast<unsigned long long>(blockers[rank].second),
                    material.shaderFlags,
                    instance.provenance.blockName.c_str(),
                    instance.provenance.sceneObjectId.c_str(),
                    material.sourcePath.c_str());
        }
        SetDiagnostic(diagnostic,
                      "standalone light-map visibility oracle compared");
        return false;
    }

    if (const char *shadowCapture = std::getenv(
                "FOREVERVIEWER_LIGHTMAP_TRACE_DIRECTIONAL_SHADOW_CAPTURE")) {
        std::size_t sampleIndex = 0u;
        if (const char *sample = std::getenv(
                    "FOREVERVIEWER_LIGHTMAP_TRACE_DIRECTIONAL_SHADOW_INDEX")) {
            char *end = nullptr;
            const unsigned long parsed = std::strtoul(sample, &end, 10);
            if (end != sample && *end == '\0') {
                sampleIndex = static_cast<std::size_t>(parsed);
            }
        }
        if (sampleIndex >= directionalShadowProjections.size()) {
            SetDiagnostic(diagnostic,
                          "standalone light-map shadow capture index is invalid");
            return false;
        }
        const std::uint32_t ShadowSize = options.shadowMapSize;
        const bool captureSlopeBias = std::getenv(
                "FOREVERVIEWER_LIGHTMAP_TRACE_SHADOW_NO_SLOPE") == nullptr;
        std::vector<float> depths(
                static_cast<std::size_t>(ShadowSize) * ShadowSize, 1.0f);
        std::vector<std::uint32_t> shadowHits(
                static_cast<std::size_t>(ShadowSize) * ShadowSize,
                InvalidIndex);
        std::atomic<std::size_t> nextShadowRow{0u};
        const std::uint32_t shadowThreadCount = std::clamp(
                std::thread::hardware_concurrency(), 1u, 64u);
        const auto shadowWorker = [&]() {
            for (;;) {
                const std::size_t y = nextShadowRow.fetch_add(1u);
                if (y >= ShadowSize) break;
                for (std::uint32_t x = 0u; x < ShadowSize; ++x) {
                    const std::size_t pixel = y * ShadowSize + x;
                    depths[pixel] = NativeShadowSampleDepth(
                            bvh, directionalShadowProjections[sampleIndex],
                            static_cast<int>(x), static_cast<int>(y), true,
                            captureSlopeBias, directionalUsesVpacker,
                            InvalidIndex, 0.5f,
                            directionalUsesVpacker ? &scene : nullptr,
                            directionalUsesVpacker
                                    ? &directionalShadowMipLevels[sampleIndex]
                                    : nullptr,
                            &shadowHits[pixel]);
                }
            }
        };
        std::vector<std::thread> shadowWorkers;
        shadowWorkers.reserve(shadowThreadCount);
        for (std::uint32_t thread = 0u; thread < shadowThreadCount; ++thread) {
            shadowWorkers.emplace_back(shadowWorker);
        }
        for (std::thread &thread : shadowWorkers) thread.join();
        std::ofstream capture(shadowCapture,
                              std::ios::binary | std::ios::trunc);
        capture.write(reinterpret_cast<const char *>(depths.data()),
                      static_cast<std::streamsize>(
                              depths.size() * sizeof(depths[0])));
        std::ofstream hitCapture(std::string(shadowCapture) + ".hits",
                                 std::ios::binary | std::ios::trunc);
        hitCapture.write(
                reinterpret_cast<const char *>(shadowHits.data()),
                static_cast<std::streamsize>(
                        shadowHits.size() * sizeof(shadowHits[0])));
        std::ofstream triangleCapture(
                std::string(shadowCapture) + ".triangles",
                std::ios::binary | std::ios::trunc);
        for (const TraceTriangle &triangle : bvh.Triangles()) {
            struct ShadowTriangleCapture {
                std::uint32_t instanceIndex;
                std::uint32_t sourceTriangleIndex;
                float points[9];
                float slopeBias;
            } captured{
                    triangle.instanceIndex, triangle.sourceTriangleIndex,
                    {triangle.a.x, triangle.a.y, triangle.a.z,
                     triangle.a.x + triangle.edge1.x,
                     triangle.a.y + triangle.edge1.y,
                     triangle.a.z + triangle.edge1.z,
                     triangle.a.x + triangle.edge2.x,
                     triangle.a.y + triangle.edge2.y,
                     triangle.a.z + triangle.edge2.z},
                    NativeShadowCasterSlopeBias(
                            directionalShadowProjections[sampleIndex],
                            triangle)};
            triangleCapture.write(
                    reinterpret_cast<const char *>(&captured),
                    static_cast<std::streamsize>(sizeof(captured)));
        }
        std::fprintf(stderr,
                     "standalone lightmap directional shadow captured "
                     "sample=%zu path=%s\n",
                     sampleIndex, shadowCapture);
        SetDiagnostic(diagnostic,
                      "standalone light-map directional shadow captured");
        return false;
    }

    if (traceOnlyInstance.has_value()) {
            const std::size_t instanceIndex = *traceOnlyInstance;
            const auto &mapping = output.instanceMappings[instanceIndex];
            const std::uint32_t x = traceAtlasTexel.has_value()
                    ? (*traceAtlasTexel)[0]
                    : std::min<std::uint32_t>(
                              options.atlasSize - 1u,
                              static_cast<std::uint32_t>(std::floor(
                                      (mapping[2] + 0.5f * mapping[0]) * atlas)));
            const std::uint32_t y = traceAtlasTexel.has_value()
                    ? (*traceAtlasTexel)[1]
                    : std::min<std::uint32_t>(
                              options.atlasSize - 1u,
                              static_cast<std::uint32_t>(std::floor(
                                      (mapping[3] + 0.5f * mapping[1]) * atlas)));
            const std::uint32_t texelIndex = y * options.atlasSize + x;
            const TexelRecord &record = records[texelIndex];
            const auto &tracedInstance = scene.instances[instanceIndex];
            const auto &tracedMaterial =
                    tracedInstance.materialIndex < scene.materials.size()
                    ? scene.materials[tracedInstance.materialIndex]
                    : sandbox::PhysicsSandboxRenderMaterial{};
            if (std::getenv("FOREVERVIEWER_LIGHTMAP_TRACE_DIRECTION_VARIANTS") !=
                nullptr) {
                const std::array<Vec3, 6u> permutations{
                    Vec3{sunDirection.x, sunDirection.y, sunDirection.z},
                    Vec3{sunDirection.x, sunDirection.z, sunDirection.y},
                    Vec3{sunDirection.y, sunDirection.x, sunDirection.z},
                    Vec3{sunDirection.y, sunDirection.z, sunDirection.x},
                    Vec3{sunDirection.z, sunDirection.x, sunDirection.y},
                    Vec3{sunDirection.z, sunDirection.y, sunDirection.x}};
                for (std::size_t permutation = 0u;
                     permutation < permutations.size(); ++permutation) {
                    for (unsigned signs = 0u; signs < 8u; ++signs) {
                        Vec3 direction = permutations[permutation];
                        if ((signs & 1u) != 0u) direction.x *= -1.0f;
                        if ((signs & 2u) != 0u) direction.y *= -1.0f;
                        if ((signs & 4u) != 0u) direction.z *= -1.0f;
                        const auto samples = NativeDirectionalConeSamples(
                                Normalize(direction),
                                options.directionalSampleCount,
                                options.directionalHalfAngleDegrees,
                                options.directionalSphereSamples,
                                options.directionalSphereMaximumCount);
                        unsigned visible = 0u;
                        for (const Vec3 &sample : samples) {
                            const auto projection = BuildNativeShadowProjection(
                                    nativeShadowVolumeBounds, sample * -1.0f,
                                    directionalUsesVpacker
                                            ? nullptr : &nativeCasterBounds);
                            const auto mipLevels = directionalUsesVpacker
                                    ? NativeShadowMipLevels(scene, projection)
                                    : std::vector<std::uint32_t>{};
                            if (NativeShadowVisible(
                                        bvh, projection, record.position,
                                        nullptr, true,
                                        0, 0, true,
                                        directionalUsesVpacker,
                                        diagnosticExcludeReceiverInstance
                                                ? record.chart : InvalidIndex,
                                        0.5f,
                                        directionalUsesVpacker ? &scene : nullptr,
                                        directionalUsesVpacker
                                                ? &mipLevels : nullptr)) {
                                ++visible;
                            }
                        }
                        std::fprintf(stderr,
                                     "standalone lightmap direction variant "
                                     "permutation=%zu signs=%u dir=%g,%g,%g "
                                     "visible=%u/%zu\n",
                                     permutation, signs, direction.x,
                                     direction.y, direction.z, visible,
                                     samples.size());
                    }
                }
            }
            if (record.sourceTriangle != InvalidIndex &&
                record.sourceTriangle < bvh.Triangles().size()) {
                const auto &sourceTriangle = bvh.Triangles()[record.sourceTriangle];
                const Vec3 sourceB = sourceTriangle.a + sourceTriangle.edge1;
                const Vec3 sourceC = sourceTriangle.a + sourceTriangle.edge2;
                std::fprintf(
                        stderr,
                        "standalone lightmap trace source instance=%zu "
                        "recordTriangle=%u triInstance=%u staticVision=%u "
                        "lmOccluder=%u req=%08x material=%s "
                        "a=%g,%g,%g b=%g,%g,%g c=%g,%g,%g\n",
                        instanceIndex, record.sourceTriangle,
                        sourceTriangle.instanceIndex,
                        tracedInstance.staticVisionCorpus ? 1u : 0u,
                        tracedInstance.occluderForLightMap ? 1u : 0u,
                        tracedMaterial.shaderRequirementFlags,
                        tracedMaterial.sourcePath.c_str(),
                        sourceTriangle.a.x, sourceTriangle.a.y, sourceTriangle.a.z,
                        sourceB.x, sourceB.y, sourceB.z,
                        sourceC.x, sourceC.y, sourceC.z);
            }
            std::unordered_map<std::uint32_t, std::pair<unsigned, float>> hits;
            float totalWeight = 0.0f;
            float blockedWeight = 0.0f;
            float selfBlockedWeight = 0.0f;
            unsigned selfBlockedRays = 0u;
            unsigned candidateRays = 0u;
            const bool traceSampleVisibility =
                    std::getenv(
                            "FOREVERVIEWER_LIGHTMAP_TRACE_SAMPLE_VISIBILITY") !=
                    nullptr;
            if (!directionalTraceOnly) {
                for (std::size_t sampleIndex = 0u;
                     sampleIndex < ambientSamples.size(); ++sampleIndex) {
                    const Vec3 &sample = ambientSamples[sampleIndex];
                    const Vec3 incoming = sample * -1.0f;
                    const float cosine =
                            std::max(0.0f, Dot(record.normal, incoming));
                    if (cosine <= 0.0f) continue;
                    ++candidateRays;
                    totalWeight += cosine;
                    std::uint32_t hit = InvalidIndex;
                    const bool shadowVisible = NativeShadowVisible(
                                bvh, ambientShadowProjections[sampleIndex],
                                record.position, &hit,
                                ambientIncludesRootVpackerCell,
                                0, 0, true,
                                ambientUsesVpacker,
                                diagnosticExcludeReceiverInstance
                                        ? record.chart : InvalidIndex,
                                0.5f,
                                ambientUsesVpacker ? &scene : nullptr,
                                ambientUsesVpacker
                                        ? &ambientShadowMipLevels[sampleIndex]
                                        : nullptr);
                    if (traceSampleVisibility) {
                        std::fprintf(
                                stderr,
                                "standalone lightmap sample visibility "
                                "kind=ambient index=%zu cosine=%g visible=%u "
                                "hit=%u\n",
                                sampleIndex, cosine, shadowVisible ? 1u : 0u,
                                hit);
                    }
                    if (!shadowVisible &&
                        hit != InvalidIndex && hit < bvh.Triangles().size()) {
                        blockedWeight += cosine;
                        if (hit == record.sourceTriangle) {
                            selfBlockedWeight += cosine;
                            ++selfBlockedRays;
                        }
                        const std::uint32_t blocker =
                                bvh.Triangles()[hit].instanceIndex;
                        auto &entry = hits[blocker];
                        ++entry.first;
                        entry.second += cosine;
                    }
                }
                if (std::getenv(
                            "FOREVERVIEWER_LIGHTMAP_TRACE_AMBIENT_VARIANTS") !=
                    nullptr) {
                    struct AmbientVariant {
                        const char *name;
                        bool includeRoot;
                        bool vpackerOnly;
                        bool receiverBias;
                        bool slopeBias;
                        bool reverseDov;
                    };
                    const std::array<AmbientVariant, 10u> Variants{{
                            {"current", ambientIncludesRootVpackerCell,
                             ambientUsesVpacker,
                             true, true, false},
                            {"include-root", true, ambientUsesVpacker,
                             true, true, false},
                            {"static-fallback", false, false,
                             true, true, false},
                            {"all-casters", true, false,
                             true, true, false},
                            {"no-receiver-bias", ambientIncludesRootVpackerCell,
                             ambientUsesVpacker, false, true, false},
                            {"no-slope-bias", ambientIncludesRootVpackerCell,
                             ambientUsesVpacker, true, false, false},
                            {"no-biases", ambientIncludesRootVpackerCell,
                             ambientUsesVpacker, false, false, false},
                            {"reverse-dov", ambientIncludesRootVpackerCell,
                             ambientUsesVpacker, true, true, true},
                            {"reverse-all", true, false, true, true, true},
                            {"reverse-all-no-bias", true, false,
                             false, false, true},
                    }};
                    for (const auto &variant : Variants) {
                        float variantBlockedWeight = 0.0f;
                        unsigned variantBlockedRays = 0u;
                        for (std::size_t sampleIndex = 0u;
                             sampleIndex < ambientSamples.size(); ++sampleIndex) {
                            const Vec3 incoming =
                                    ambientSamples[sampleIndex] * -1.0f;
                            const float cosine = std::max(
                                    0.0f, Dot(record.normal, incoming));
                            if (cosine <= 0.0f) continue;
                            NativeShadowProjection projection = variant.reverseDov
                                    ? BuildNativeShadowProjection(
                                              nativeShadowVolumeBounds,
                                              ambientSamples[sampleIndex] * -1.0f,
                                              variant.vpackerOnly
                                                      ? nullptr
                                                      : &nativeCasterBounds)
                                    : ambientShadowProjections[sampleIndex];
                            if (!variant.receiverBias) {
                                projection.receiverDepthBias = 0.0f;
                            }
                            const auto variantMipLevels = variant.vpackerOnly
                                    ? NativeShadowMipLevels(scene, projection)
                                    : std::vector<std::uint32_t>{};
                            if (!NativeShadowVisible(
                                        bvh, projection, record.position,
                                        nullptr, variant.includeRoot, 0, 0,
                                        variant.slopeBias, variant.vpackerOnly,
                                        diagnosticExcludeReceiverInstance
                                                ? record.chart : InvalidIndex,
                                        0.5f,
                                        variant.vpackerOnly ? &scene : nullptr,
                                        variant.vpackerOnly
                                                ? &variantMipLevels : nullptr)) {
                                variantBlockedWeight += cosine;
                                ++variantBlockedRays;
                            }
                        }
                        const float variantBase = ambientSamples.empty()
                                ? 0.0f
                                : (totalWeight - variantBlockedWeight) * 4.0f /
                                        static_cast<float>(ambientSamples.size());
                        const float variantOut = std::pow(
                                std::clamp(variantBase, 0.0f, 1.0f),
                                options.ambientPower);
                        std::fprintf(
                                stderr,
                                "standalone lightmap ambient variant %s "
                                "blocked=%u/%u weight=%g base=%g out=%g byte=%u\n",
                                variant.name, variantBlockedRays, candidateRays,
                                variantBlockedWeight, variantBase, variantOut,
                                static_cast<unsigned>(ToByte(variantOut)));
                    }
                }
                if (std::getenv(
                            "FOREVERVIEWER_LIGHTMAP_TRACE_AMBIENT_BIAS_SWEEP") !=
                    nullptr) {
                    constexpr std::array<float, 22u> BiasScales{
                            0.0f, 0.10f, 0.105f, 0.11f, 0.115f, 0.12f,
                            0.125f, 0.13f, 0.135f, 0.14f, 0.145f, 0.15f,
                            0.155f, 0.16f, 0.165f, 0.17f, 0.175f, 0.18f,
                            0.185f, 0.19f, 0.195f, 0.20f};
                    for (const float biasScale : BiasScales) {
                        float scaleBlockedWeight = 0.0f;
                        unsigned scaleBlockedRays = 0u;
                        for (std::size_t sampleIndex = 0u;
                             sampleIndex < ambientSamples.size(); ++sampleIndex) {
                            const Vec3 incoming = ambientSamples[sampleIndex] * -1.0f;
                            const float cosine =
                                    std::max(0.0f, Dot(record.normal, incoming));
                            if (cosine <= 0.0f) continue;
                            NativeShadowProjection projection =
                                    ambientShadowProjections[sampleIndex];
                            projection.receiverDepthBias *= biasScale;
                            if (!NativeShadowVisible(
                                        bvh, projection, record.position,
                                        nullptr,
                                        ambientIncludesRootVpackerCell,
                                        0, 0, true, ambientUsesVpacker,
                                        diagnosticExcludeReceiverInstance
                                                ? record.chart : InvalidIndex,
                                        0.5f,
                                        ambientUsesVpacker ? &scene : nullptr,
                                        ambientUsesVpacker
                                                ? &ambientShadowMipLevels[
                                                          sampleIndex]
                                                : nullptr)) {
                                scaleBlockedWeight += cosine;
                                ++scaleBlockedRays;
                            }
                        }
                        const float base = ambientSamples.empty()
                                ? 0.0f
                                : (totalWeight - scaleBlockedWeight) * 4.0f /
                                        static_cast<float>(ambientSamples.size());
                        const float powered = std::pow(
                                std::clamp(base, 0.0f, 1.0f),
                                options.ambientPower);
                        const int byteValue = std::clamp(
                                static_cast<int>(std::lround(powered * 255.0f)),
                                0, 255);
                        std::fprintf(
                                stderr,
                                "standalone lightmap ambient bias sweep "
                                "scale=%g blocked=%u/%u weight=%g base=%g "
                                "out=%g byte=%d\n",
                                biasScale, scaleBlockedRays, candidateRays,
                                scaleBlockedWeight, base, powered, byteValue);
                    }

                    // A receiver-depth-bias error can only change samples whose
                    // visibility threshold lies near scale 1.  Binary-search
                    // that threshold so subsequent native probes can focus on
                    // the exact caster/sample pairs rather than tuning a global
                    // multiplier.
                    for (std::size_t sampleIndex = 0u;
                         sampleIndex < ambientSamples.size(); ++sampleIndex) {
                        const Vec3 incoming = ambientSamples[sampleIndex] * -1.0f;
                        const float cosine =
                                std::max(0.0f, Dot(record.normal, incoming));
                        if (cosine <= 0.0f) continue;
                        const auto visibleAtScale = [&](float scale,
                                                        std::uint32_t *hit) {
                            NativeShadowProjection projection =
                                    ambientShadowProjections[sampleIndex];
                            projection.receiverDepthBias *= scale;
                            return NativeShadowVisible(
                                    bvh, projection, record.position, hit,
                                    ambientIncludesRootVpackerCell, 0, 0, true,
                                    ambientUsesVpacker,
                                    diagnosticExcludeReceiverInstance
                                            ? record.chart : InvalidIndex,
                                    0.5f,
                                    ambientUsesVpacker ? &scene : nullptr,
                                    ambientUsesVpacker
                                            ? &ambientShadowMipLevels[
                                                      sampleIndex]
                                            : nullptr);
                        };
                        if (visibleAtScale(0.0f, nullptr) ||
                            !visibleAtScale(1.5f, nullptr)) {
                            continue;
                        }
                        float low = 0.0f;
                        float high = 1.5f;
                        for (unsigned iteration = 0u; iteration < 24u;
                             ++iteration) {
                            const float middle = (low + high) * 0.5f;
                            if (visibleAtScale(middle, nullptr)) {
                                high = middle;
                            } else {
                                low = middle;
                            }
                        }
                        if (high < 0.08f || low > 0.25f) continue;
                        std::uint32_t hit = InvalidIndex;
                        visibleAtScale(low, &hit);
                        const TraceTriangle *blocker =
                                hit != InvalidIndex && hit < bvh.Triangles().size()
                                ? &bvh.Triangles()[hit]
                                : nullptr;
                        std::fprintf(
                                stderr,
                                "standalone lightmap ambient bias threshold "
                                "sample=%zu threshold=%g cosine=%g dir=%g,%g,%g "
                                "hit=%u instance=%u triangle=%u\n",
                                sampleIndex, high, cosine,
                                ambientSamples[sampleIndex].x,
                                ambientSamples[sampleIndex].y,
                                ambientSamples[sampleIndex].z,
                                hit,
                                blocker != nullptr ? blocker->instanceIndex
                                                   : InvalidIndex,
                                blocker != nullptr
                                        ? blocker->sourceTriangleIndex
                                        : InvalidIndex);
                    }
                }
            }
            if (!directionalTraceOnly &&
                std::getenv("FOREVERVIEWER_LIGHTMAP_TRACE_RASTER_CENTER_SWEEP") !=
                        nullptr) {
                constexpr std::array<float, 5u> RasterCenters{
                        0.0f, 0.25f, 0.5f, 0.75f, 1.0f};
                for (const float rasterCenter : RasterCenters) {
                    float rasterBlockedWeight = 0.0f;
                    unsigned rasterBlockedRays = 0u;
                    for (std::size_t sampleIndex = 0u;
                         sampleIndex < ambientSamples.size(); ++sampleIndex) {
                        const Vec3 incoming = ambientSamples[sampleIndex] * -1.0f;
                        const float cosine =
                                std::max(0.0f, Dot(record.normal, incoming));
                        if (cosine <= 0.0f) continue;
                        if (!NativeShadowVisible(
                                    bvh, ambientShadowProjections[sampleIndex],
                                    record.position, nullptr,
                                    ambientIncludesRootVpackerCell, 0, 0, true,
                                    ambientUsesVpacker,
                                    diagnosticExcludeReceiverInstance
                                            ? record.chart : InvalidIndex,
                                    rasterCenter,
                                    ambientUsesVpacker ? &scene : nullptr,
                                    ambientUsesVpacker
                                            ? &ambientShadowMipLevels[
                                                      sampleIndex]
                                            : nullptr)) {
                            rasterBlockedWeight += cosine;
                            ++rasterBlockedRays;
                        }
                    }
                    const float rasterBase = ambientSamples.empty()
                            ? 0.0f
                            : (totalWeight - rasterBlockedWeight) * 4.0f /
                                    static_cast<float>(ambientSamples.size());
                    const float rasterOut = std::pow(
                            std::clamp(rasterBase, 0.0f, 1.0f),
                            options.ambientPower);
                    std::fprintf(
                            stderr,
                            "standalone lightmap ambient raster-center sweep "
                            "center=%g blocked=%u/%u weight=%g base=%g out=%g "
                            "byte=%u\n",
                            rasterCenter, rasterBlockedRays, candidateRays,
                            rasterBlockedWeight, rasterBase, rasterOut,
                            static_cast<unsigned>(ToByte(rasterOut)));
                }
            }
            unsigned directionalVisible = 0u;
            unsigned directionalVisibleWithoutReceiverBias = 0u;
            unsigned directionalRayVisible = 0u;
            float directionalRayDistanceMin =
                    std::numeric_limits<float>::infinity();
            float directionalRayDistanceMax = 0.0f;
            float directionalEdgeMarginMin =
                    std::numeric_limits<float>::infinity();
            float directionalEdgeMarginMax = 0.0f;
            unsigned directionalEdgeMarginHalfPixel = 0u;
            unsigned directionalEdgeMarginOnePixel = 0u;
            float directionalSlopeBiasMin =
                    std::numeric_limits<float>::infinity();
            float directionalSlopeBiasMax = 0.0f;
            unsigned directionalSlopeBiasNonZero = 0u;
            std::unordered_map<std::uint32_t, unsigned> directionalHits;
            std::unordered_map<std::uint32_t, unsigned> directionalRayHits;
            std::unordered_map<std::uint64_t, unsigned>
                    directionalTriangleHits;
            std::unordered_map<std::uint64_t, unsigned>
                    directionalRayTriangleHits;
            const bool diagnosticDynamicStaticGridMips =
                    std::getenv(
                            "FOREVERVIEWER_LIGHTMAP_TRACE_DYNAMIC_STATICGRID_MIPS") !=
                    nullptr;
            unsigned directionalVisibleDynamicStaticGridMips = 0u;
            std::vector<std::uint64_t> dynamicMipLevelSelections;
            if (diagnosticDynamicStaticGridMips) {
                std::size_t maximumLevelCount = 0u;
                for (const auto &selector : scene.mipSelectors) {
                    maximumLevelCount = std::max(
                            maximumLevelCount,
                            selector.levelFarDistances.size());
                }
                dynamicMipLevelSelections.assign(maximumLevelCount, 0u);
            }
            for (std::size_t sampleIndex = 0u;
                 sampleIndex < directionalSamples.size(); ++sampleIndex) {
                std::vector<std::uint32_t> activeShadowMipLevels;
                if (diagnosticDynamicStaticGridMips) {
                    activeShadowMipLevels.assign(
                            scene.mipSelectors.size(), 0u);
                    const NativeShadowProjection &projection =
                            directionalShadowProjections[sampleIndex];
                    for (std::size_t selectorIndex = 0u;
                         selectorIndex < scene.mipSelectors.size();
                         ++selectorIndex) {
                        const auto &selector = scene.mipSelectors[selectorIndex];
                        const std::size_t levelCount =
                                selector.levelFarDistances.size();
                        if (!selector.hasBounds || levelCount <= 1u) continue;
                        const Vec3 minimum = ToVec3(selector.boundsMin);
                        const Vec3 maximum = ToVec3(selector.boundsMax);
                        const Vec3 center = (minimum + maximum) * 0.5f;
                        const Vec3 half = (maximum - minimum) * 0.5f;
                        const float centerDepth = Dot(
                                center - projection.center, projection.dov);
                        const float radius = Length(half);
                        // CHmsZoneVPacker::CellAreAllMipLow computes
                        //   -plane(center) - projectedRadius
                        // and multiplies by the clipping-frustum depth scale
                        // before SetQualityFromMinZ. For PackLightMap's
                        // orthographic shadow camera this is the selector's
                        // nearest projected depth measured from the shadow
                        // near plane.
                        const float minimumDepth =
                                centerDepth - radius - projection.nearZ;
                        const std::uint32_t level = SelectPlugTreeVisualMipLevel(
                                selector.levelFarDistances, minimumDepth, 1.0f);
                        activeShadowMipLevels[selectorIndex] = level;
                        if (level < dynamicMipLevelSelections.size()) {
                            ++dynamicMipLevelSelections[level];
                        }
                    }
                    if (NativeShadowVisible(
                                bvh,
                                directionalShadowProjections[sampleIndex],
                                record.position, nullptr,
                                true, 0, 0, true,
                                directionalUsesVpacker,
                                diagnosticExcludeReceiverInstance
                                        ? record.chart : InvalidIndex,
                                0.5f, &scene, &activeShadowMipLevels)) {
                        ++directionalVisibleDynamicStaticGridMips;
                    }
                }
                NativeShadowProjection unbiasedProjection =
                        directionalShadowProjections[sampleIndex];
                unbiasedProjection.receiverDepthBias = 0.0f;
                if (NativeShadowVisible(
                            bvh, unbiasedProjection, record.position,
                            nullptr, true, 0, 0, true,
                            directionalUsesVpacker,
                            diagnosticExcludeReceiverInstance
                                    ? record.chart : InvalidIndex,
                            0.5f,
                            directionalUsesVpacker ? &scene : nullptr,
                            directionalUsesVpacker
                                    ? &directionalShadowMipLevels[sampleIndex]
                                    : nullptr)) {
                    ++directionalVisibleWithoutReceiverBias;
                }
                std::uint32_t hit = InvalidIndex;
                const bool shadowVisible = NativeShadowVisible(
                        bvh, directionalShadowProjections[sampleIndex],
                        record.position, &hit, true,
                        0, 0, true,
                        directionalUsesVpacker,
                        diagnosticExcludeReceiverInstance
                                ? record.chart : InvalidIndex,
                        0.5f,
                        directionalUsesVpacker ? &scene : nullptr,
                        directionalUsesVpacker
                                ? &directionalShadowMipLevels[sampleIndex]
                                : nullptr);
                if (traceSampleVisibility) {
                    const auto &projection =
                            directionalShadowProjections[sampleIndex];
                    const Vec3 receiver = NativeShadowLightSpace(
                            projection, record.position);
                    const Vec2 texturePixel = NativeShadowTexturePixel(
                            projection, record.position);
                    const auto textureRows =
                            NativeOrthographicShadowTextureRows(projection);
                    const float receiverDepth = NativeShaderDp4(
                            record.position,
                            {textureRows[2u].x, textureRows[2u].y,
                             textureRows[2u].z},
                            textureRows[2u].w);
                    std::uint32_t tracedHit = InvalidIndex;
                    const float shadowDepth = NativeShadowSampleDepth(
                            bvh, projection,
                            static_cast<int>(std::floor(texturePixel.x)),
                            static_cast<int>(std::floor(texturePixel.y)), true,
                            true, directionalUsesVpacker,
                            diagnosticExcludeReceiverInstance
                                    ? record.chart : InvalidIndex,
                            0.5f,
                            directionalUsesVpacker ? &scene : nullptr,
                            directionalUsesVpacker
                                    ? &directionalShadowMipLevels[sampleIndex]
                                    : nullptr,
                            &tracedHit);
                    std::fprintf(
                            stderr,
                            "standalone lightmap sample visibility "
                            "kind=directional index=%zu visible=%u hit=%u "
                            "pixel=%a,%a depth=%a/%a light=%a,%a,%a "
                            "center=%a,%a,%a half=%a,%a nearFar=%a,%a\n",
                            sampleIndex, shadowVisible ? 1u : 0u, tracedHit,
                            static_cast<double>(texturePixel.x),
                            static_cast<double>(texturePixel.y),
                            static_cast<double>(receiverDepth),
                            static_cast<double>(shadowDepth),
                            static_cast<double>(receiver.x),
                            static_cast<double>(receiver.y),
                            static_cast<double>(receiver.z),
                            static_cast<double>(projection.center.x),
                            static_cast<double>(projection.center.y),
                            static_cast<double>(projection.center.z),
                            static_cast<double>(projection.halfX),
                            static_cast<double>(projection.halfY),
                            static_cast<double>(projection.nearZ),
                            static_cast<double>(projection.farZ));
                }
                if (hit != InvalidIndex && hit < bvh.Triangles().size()) {
                    const float slopeBias = NativeShadowCasterSlopeBias(
                            directionalShadowProjections[sampleIndex],
                            bvh.Triangles()[hit]);
                    directionalSlopeBiasMin = std::min(
                            directionalSlopeBiasMin, slopeBias);
                    directionalSlopeBiasMax = std::max(
                            directionalSlopeBiasMax, slopeBias);
                    if (slopeBias > 0.0f) ++directionalSlopeBiasNonZero;
                }
                if (shadowVisible) {
                    ++directionalVisible;
                } else if (hit != InvalidIndex && hit < bvh.Triangles().size()) {
                    const float edgeMargin =
                            NativeShadowProjectedEdgeMarginPixels(
                                    directionalShadowProjections[sampleIndex],
                                    bvh.Triangles()[hit], record.position);
                    directionalEdgeMarginMin = std::min(
                            directionalEdgeMarginMin, edgeMargin);
                    directionalEdgeMarginMax = std::max(
                            directionalEdgeMarginMax, edgeMargin);
                    if (edgeMargin < 0.5f) ++directionalEdgeMarginHalfPixel;
                    if (edgeMargin < 1.0f) ++directionalEdgeMarginOnePixel;
                    const TraceTriangle &blocker = bvh.Triangles()[hit];
                    ++directionalHits[blocker.instanceIndex];
                    ++directionalTriangleHits[
                            (static_cast<std::uint64_t>(blocker.instanceIndex)
                             << 32u) |
                             blocker.sourceTriangleIndex];
                }
                float rayDistance = 100000.0f;
                std::uint32_t rayHit = InvalidIndex;
                if (!bvh.NearestIntersection(
                            record.position, directionalSamples[sampleIndex],
                            0.001f, 100000.0f, &rayDistance, &rayHit)) {
                    ++directionalRayVisible;
                } else if (rayHit != InvalidIndex &&
                           rayHit < bvh.Triangles().size()) {
                    directionalRayDistanceMin = std::min(
                            directionalRayDistanceMin, rayDistance);
                    directionalRayDistanceMax = std::max(
                            directionalRayDistanceMax, rayDistance);
                    const TraceTriangle &blocker = bvh.Triangles()[rayHit];
                    ++directionalRayHits[blocker.instanceIndex];
                    ++directionalRayTriangleHits[
                            (static_cast<std::uint64_t>(blocker.instanceIndex)
                             << 32u) |
                            blocker.sourceTriangleIndex];
                }
            }
            if (diagnosticDynamicStaticGridMips) {
                std::fprintf(
                        stderr,
                        "standalone lightmap dynamic-staticgrid-mips "
                        "visible=%u/%zu selections=",
                        directionalVisibleDynamicStaticGridMips,
                        directionalSamples.size());
                for (std::size_t level = 0u;
                     level < dynamicMipLevelSelections.size(); ++level) {
                    std::fprintf(
                            stderr, "%s%zu:%llu", level == 0u ? "" : ",",
                            level,
                            static_cast<unsigned long long>(
                                    dynamicMipLevelSelections[level]));
                }
                std::fputc('\n', stderr);
            }
            if (std::getenv(
                        "FOREVERVIEWER_LIGHTMAP_TRACE_SHADOW_OFFSETS") !=
                nullptr) {
                unsigned visibleWithoutSlope = 0u;
                unsigned visibleWithoutSlopeOrReceiverBias = 0u;
                for (std::size_t sampleIndex = 0u;
                     sampleIndex < directionalSamples.size(); ++sampleIndex) {
                    if (NativeShadowVisible(
                                bvh,
                                directionalShadowProjections[sampleIndex],
                                record.position, nullptr,
                                true, 0, 0,
                                false, directionalUsesVpacker,
                                diagnosticExcludeReceiverInstance
                                        ? record.chart : InvalidIndex,
                                0.5f,
                                directionalUsesVpacker ? &scene : nullptr,
                                directionalUsesVpacker
                                        ? &directionalShadowMipLevels[
                                                  sampleIndex]
                                        : nullptr)) {
                        ++visibleWithoutSlope;
                    }
                    NativeShadowProjection projection =
                            directionalShadowProjections[sampleIndex];
                    projection.receiverDepthBias = 0.0f;
                    if (NativeShadowVisible(
                                bvh, projection, record.position, nullptr,
                                true, 0, 0, false,
                                directionalUsesVpacker,
                                diagnosticExcludeReceiverInstance
                                        ? record.chart : InvalidIndex,
                                0.5f,
                                directionalUsesVpacker ? &scene : nullptr,
                                directionalUsesVpacker
                                        ? &directionalShadowMipLevels[
                                                  sampleIndex]
                                        : nullptr)) {
                        ++visibleWithoutSlopeOrReceiverBias;
                    }
                }
                std::fprintf(
                        stderr,
                        "standalone lightmap shadow bias variants "
                        "noSlope=%u/%zu noSlopeNoReceiver=%u/%zu\n",
                        visibleWithoutSlope, directionalSamples.size(),
                        visibleWithoutSlopeOrReceiverBias,
                        directionalSamples.size());
                for (int offsetY = -3; offsetY <= 3; ++offsetY) {
                    for (int offsetX = -3; offsetX <= 3; ++offsetX) {
                        unsigned visible = 0u;
                        for (std::size_t sampleIndex = 0u;
                             sampleIndex < directionalSamples.size();
                             ++sampleIndex) {
                            if (NativeShadowVisible(
                                        bvh,
                                        directionalShadowProjections[
                                                sampleIndex],
                                        record.position, nullptr,
                                        true,
                                        offsetX, offsetY, true,
                                        directionalUsesVpacker,
                                        diagnosticExcludeReceiverInstance
                                                ? record.chart : InvalidIndex,
                                        0.5f,
                                        directionalUsesVpacker ? &scene : nullptr,
                                        directionalUsesVpacker
                                                ? &directionalShadowMipLevels[
                                                          sampleIndex]
                                                : nullptr)) {
                                ++visible;
                            }
                        }
                        std::fprintf(
                                stderr,
                                "standalone lightmap shadow offset x=%d y=%d "
                                "visible=%u/%zu\n",
                                offsetX, offsetY, visible,
                                directionalSamples.size());
                    }
                }
            }
            const float ambientBase = ambientSamples.empty()
                    ? 0.0f : (totalWeight - blockedWeight) * 4.0f /
                            static_cast<float>(ambientSamples.size());
            const float directionalBase = directionalSamples.empty()
                    ? 0.0f : static_cast<float>(directionalVisible) /
                            static_cast<float>(directionalSamples.size());
            float receiverBiasMin = std::numeric_limits<float>::infinity();
            float receiverBiasMax = 0.0f;
            float depthRangeMin = std::numeric_limits<float>::infinity();
            float depthRangeMax = 0.0f;
            float receiverBiasWorldMin =
                    std::numeric_limits<float>::infinity();
            float receiverBiasWorldMax = 0.0f;
            for (const auto &projection : directionalShadowProjections) {
                const float depthRange = projection.farZ - projection.nearZ;
                const float biasWorld =
                        projection.receiverDepthBias * depthRange;
                receiverBiasMin = std::min(
                        receiverBiasMin, projection.receiverDepthBias);
                receiverBiasMax = std::max(
                        receiverBiasMax, projection.receiverDepthBias);
                depthRangeMin = std::min(depthRangeMin, depthRange);
                depthRangeMax = std::max(depthRangeMax, depthRange);
                receiverBiasWorldMin = std::min(
                        receiverBiasWorldMin, biasWorld);
                receiverBiasWorldMax = std::max(
                        receiverBiasWorldMax, biasWorld);
            }
            std::vector<std::pair<std::uint32_t, std::pair<unsigned, float>>>
                    sortedHits(hits.begin(), hits.end());
            std::sort(sortedHits.begin(), sortedHits.end(),
                      [](const auto &left, const auto &right) {
                          return left.second.second > right.second.second;
                      });
            std::fprintf(stderr,
                         "standalone lightmap trace instance=%zu texel=%u,%u "
                         "chart=%u pos=%g,%g,%g normal=%g,%g,%g rays=%u "
                         "weight=%g blockedWeight=%g selfBlockedRays=%u "
                         "selfBlockedWeight=%g ambientBase=%g ambientOut=%g "
                         "dirVisible=%u/%zu "
                         "dirVisibleNoBias=%u/%zu "
                         "rayVisible=%u/%zu "
                         "rayDistance=%g..%g dirBase=%g dirOut=%g "
                         "receiverBias=%g..%g edgeMargin=%g..%g "
                         "edgeLtHalf=%u edgeLtOne=%u depthRange=%g..%g "
                         "biasWorld=%g..%g slopeBias=%g..%g nonZero=%u\n",
                         instanceIndex, x, y, record.chart,
                         record.position.x, record.position.y, record.position.z,
                         record.normal.x, record.normal.y, record.normal.z,
                         candidateRays, totalWeight, blockedWeight,
                         selfBlockedRays, selfBlockedWeight, ambientBase,
                         std::pow(std::clamp(ambientBase, 0.0f, 1.0f),
                                  options.ambientPower),
                         directionalVisible, directionalSamples.size(),
                         directionalVisibleWithoutReceiverBias,
                         directionalSamples.size(),
                         directionalRayVisible, directionalSamples.size(),
                         std::isfinite(directionalRayDistanceMin)
                                 ? directionalRayDistanceMin : 0.0f,
                         directionalRayDistanceMax,
                         directionalBase,
                         std::pow(std::clamp(directionalBase, 0.0f, 1.0f),
                                  options.directionalPower),
                         std::isfinite(receiverBiasMin) ? receiverBiasMin : 0.0f,
                         receiverBiasMax,
                         std::isfinite(directionalEdgeMarginMin)
                                 ? directionalEdgeMarginMin : 0.0f,
                         directionalEdgeMarginMax,
                         directionalEdgeMarginHalfPixel,
                         directionalEdgeMarginOnePixel,
                         std::isfinite(depthRangeMin) ? depthRangeMin : 0.0f,
                         depthRangeMax,
                         std::isfinite(receiverBiasWorldMin)
                                 ? receiverBiasWorldMin : 0.0f,
                         receiverBiasWorldMax,
                         std::isfinite(directionalSlopeBiasMin)
                                 ? directionalSlopeBiasMin : 0.0f,
                         directionalSlopeBiasMax,
                         directionalSlopeBiasNonZero);
            const std::size_t reportCount = std::min<std::size_t>(
                    sortedHits.size(), 16u);
            for (std::size_t index = 0u; index < reportCount; ++index) {
                const auto &hit = sortedHits[index];
                const auto &blocker = scene.instances[hit.first];
                const auto &material = blocker.materialIndex < scene.materials.size()
                        ? scene.materials[blocker.materialIndex]
                        : sandbox::PhysicsSandboxRenderMaterial{};
                std::fprintf(stderr,
                             "standalone lightmap blocker rank=%zu instance=%u "
                             "rays=%u weight=%g cell=%u block=%s object=%s material=%s "
                             "shader=%s\n",
                             index, hit.first, hit.second.first, hit.second.second,
                             nativeVpackerCellLevels[hit.first],
                             blocker.provenance.blockName.c_str(),
                             blocker.provenance.sceneObjectId.c_str(),
                             material.sourcePath.c_str(), material.shaderPath.c_str());
            }
            std::vector<std::pair<std::uint32_t, unsigned>> sortedDirectionalHits(
                    directionalHits.begin(), directionalHits.end());
            std::sort(sortedDirectionalHits.begin(), sortedDirectionalHits.end(),
                      [](const auto &left, const auto &right) {
                          return left.second > right.second;
                      });
            const std::size_t directionalReportCount = std::min<std::size_t>(
                    sortedDirectionalHits.size(), 16u);
            for (std::size_t index = 0u;
                 index < directionalReportCount; ++index) {
                const auto &hit = sortedDirectionalHits[index];
                const auto &blocker = scene.instances[hit.first];
                std::fprintf(stderr,
                             "standalone lightmap directional blocker rank=%zu "
                             "instance=%u rays=%u staticVision=%u castsShadows=%u "
                             "lmOccluder=%u shadowTex=%u/%u visibleId=%08x "
                             "req=%08x block=%s object=%s material=%s\n",
                             index, hit.first, hit.second,
                             blocker.staticVisionCorpus ? 1u : 0u,
                             blocker.castsShadows ? 1u : 0u,
                             blocker.occluderForLightMap ? 1u : 0u,
                             blocker.shadowTexCastedCount,
                             blocker.shadowTexCastedEnabled ? 1u : 0u,
                             blocker.visibleId,
                             blocker.materialIndex < scene.materials.size()
                                     ? scene.materials[blocker.materialIndex]
                                               .shaderRequirementFlags
                                     : 0u,
                             blocker.provenance.blockName.c_str(),
                             blocker.provenance.sceneObjectId.c_str(),
                             blocker.materialIndex < scene.materials.size()
                                     ? scene.materials[blocker.materialIndex]
                                               .sourcePath.c_str()
                                     : "");
            }
            std::vector<std::pair<std::uint32_t, unsigned>>
                    sortedDirectionalRayHits(
                            directionalRayHits.begin(), directionalRayHits.end());
            std::sort(sortedDirectionalRayHits.begin(),
                      sortedDirectionalRayHits.end(),
                      [](const auto &left, const auto &right) {
                          return left.second > right.second;
                      });
            const std::size_t directionalRayReportCount =
                    std::min<std::size_t>(sortedDirectionalRayHits.size(), 16u);
            for (std::size_t index = 0u;
                 index < directionalRayReportCount; ++index) {
                const auto &hit = sortedDirectionalRayHits[index];
                const auto &blocker = scene.instances[hit.first];
                const auto &material = blocker.materialIndex < scene.materials.size()
                        ? scene.materials[blocker.materialIndex]
                        : sandbox::PhysicsSandboxRenderMaterial{};
                std::fprintf(stderr,
                             "standalone lightmap directional ray blocker "
                             "rank=%zu instance=%u rays=%u staticVision=%u "
                             "castsShadows=%u lmOccluder=%u shadowTex=%u/%u "
                             "visibleId=%08x "
                             "req=%08x "
                             "block=%s object=%s "
                             "material=%s\n",
                             index, hit.first, hit.second,
                             blocker.staticVisionCorpus ? 1u : 0u,
                             blocker.castsShadows ? 1u : 0u,
                             blocker.occluderForLightMap ? 1u : 0u,
                             blocker.shadowTexCastedCount,
                             blocker.shadowTexCastedEnabled ? 1u : 0u,
                             blocker.visibleId,
                             material.shaderRequirementFlags,
                             blocker.provenance.blockName.c_str(),
                             blocker.provenance.sceneObjectId.c_str(),
                             material.sourcePath.c_str());
            }
            const auto reportTriangleHits = [&](const char *label,
                                                const auto &triangleHits) {
                std::vector<std::pair<std::uint64_t, unsigned>> sorted(
                        triangleHits.begin(), triangleHits.end());
                std::sort(sorted.begin(), sorted.end(),
                          [](const auto &left, const auto &right) {
                              return left.second > right.second;
                          });
                const std::size_t count = std::min<std::size_t>(sorted.size(), 16u);
                for (std::size_t index = 0u; index < count; ++index) {
                    const std::uint32_t instanceIndex =
                            static_cast<std::uint32_t>(sorted[index].first >> 32u);
                    const std::uint32_t triangleIndex =
                            static_cast<std::uint32_t>(sorted[index].first);
                    std::fprintf(
                            stderr,
                            "standalone lightmap %s triangle rank=%zu "
                            "instance=%u triangle=%u rays=%u\n",
                            label, index, instanceIndex, triangleIndex,
                            sorted[index].second);
                }
            };
            reportTriangleHits("directional blocker", directionalTriangleHits);
            reportTriangleHits(
                    "directional ray blocker", directionalRayTriangleHits);
            if (std::getenv("FOREVERVIEWER_LIGHTMAP_TRACE_ONLY") != nullptr &&
                std::getenv("FOREVERVIEWER_LIGHTMAP_TRACE_INSTANCE_BAKE") ==
                        nullptr) {
                SetDiagnostic(diagnostic, "standalone light-map trace-only stop");
                return false;
            }
    }

    const auto activeShadowTriangles = [&](bool vpackerOnly,
                                           bool includeRootVpackerCell,
                                           bool highestDetailOnly = true) {
        return NativeActiveShadowTriangles(bvh.Triangles(), scene,
                vpackerOnly, includeRootVpackerCell, highestDetailOnly);
    };
    TriangleBvh ambientBvh(activeShadowTriangles(
            ambientUsesVpacker, ambientIncludesRootVpackerCell), true, traceOnCpu);
    std::optional<TriangleBvh> distinctDirectionalBvh;
    const bool sharedShadowBvh =
            ambientUsesVpacker == directionalUsesVpacker &&
            ambientIncludesRootVpackerCell;
    if (!sharedShadowBvh) {
        distinctDirectionalBvh.emplace(
                activeShadowTriangles(directionalUsesVpacker, true), true, traceOnCpu);
    }
    const TriangleBvh &directionalBvh = sharedShadowBvh
            ? ambientBvh : *distinctDirectionalBvh;

    struct LocalLight {
        const sandbox::PhysicsSandboxRenderLight *source = nullptr;
        std::vector<Vec3> samplePositions;
        std::vector<NativeSpotShadowProjection> spotShadowProjections;
        std::vector<std::vector<std::uint32_t>> spotShadowMipLevels;
        std::unordered_map<std::uint32_t, std::uint32_t>
                spotReceiverFirstSample;
    };
    struct LocalLightCell {
        int x = 0;
        int y = 0;
        int z = 0;

        bool operator==(const LocalLightCell &other) const {
            return x == other.x && y == other.y && z == other.z;
        }
    };
    struct LocalLightCellHash {
        std::size_t operator()(const LocalLightCell &cell) const {
            std::size_t value = std::hash<int>{}(cell.x);
            value ^= std::hash<int>{}(cell.y) + 0x9e3779b9u +
                    (value << 6u) + (value >> 2u);
            value ^= std::hash<int>{}(cell.z) + 0x9e3779b9u +
                    (value << 6u) + (value >> 2u);
            return value;
        }
    };
    static constexpr float LocalLightCellSize = 32.0f;
    std::vector<LocalLight> localLights;
    std::vector<std::uint32_t> globalLocalLights;
    std::unordered_map<LocalLightCell, std::vector<std::uint32_t>,
                       LocalLightCellHash> localLightCells;
    std::optional<TriangleBvh> localShadowBvh;
    std::vector<std::uint32_t> localShadowMipLevels;
    std::optional<std::uint32_t> diagnosticLocalLightIndex;
    const char *onlyLocalSource =
            std::getenv("FOREVERVIEWER_LIGHTMAP_ONLY_LOCAL_SOURCE");
    const bool ignoreLocalReceiverInstance = std::getenv(
            "FOREVERVIEWER_LIGHTMAP_IGNORE_LOCAL_RECEIVER_INSTANCE") !=
            nullptr;
    if (!options.ambientDirectionalAsRedGreen &&
        std::getenv("FOREVERVIEWER_LIGHTMAP_DISABLE_LOCAL_LIGHTS") ==
                nullptr) {
        // Accepted lights in scene order; each one's samples, receiver
        // bounds and projections are built on the workers, then the lights
        // are registered in that order.
        std::vector<const sandbox::PhysicsSandboxRenderLight *> acceptedLights;
        for (const auto &light : scene.lights) {
            if (!light.visible || light.dynamicVehicle ||
                !HighestDetailLight(light) || (light.flags & 1u) == 0u ||
                !(light.radius > 0.0f) ||
                (light.type != sandbox::PhysicsSandboxRenderLightType::Ball &&
                 light.type != sandbox::PhysicsSandboxRenderLightType::Spot)) {
                continue;
            }
            if (onlyLocalSource != nullptr &&
                light.sourcePath.find(onlyLocalSource) == std::string::npos) {
                continue;
            }
            const Vec3 position = ToVec3(light.position);
            const Vec3 radius{light.radius, light.radius, light.radius};
            const Aabb lightBounds{position - radius, position + radius};
            if (!BoundsIntersect(lightBounds, shadowVolumeBounds)) continue;

            acceptedLights.push_back(&light);
        }
        const auto buildLocalLight = [&](const sandbox::PhysicsSandboxRenderLight &light) {
            const Vec3 position = ToVec3(light.position);
            LocalLight local;
            local.source = &light;
            if (light.type == sandbox::PhysicsSandboxRenderLightType::Spot &&
                light.imageRadius >= 0.0099999998f &&
                options.pointLightSampleCount > 3u) {
                const std::uint32_t side = NativeSpotSampleGridSide(
                        options.pointLightSampleCount);
                if (side > 1u) {
                    local.samplePositions.reserve(side * side);
                    for (std::uint32_t y = 0u; y < side; ++y) {
                        for (std::uint32_t x = 0u; x < side; ++x) {
                            local.samplePositions.push_back(
                                    NativeSpotSamplePosition(
                                            light, side, x, y));
                        }
                    }
                }
            }
            if (local.samplePositions.empty()) {
                local.samplePositions.push_back(position);
            }
            if (light.type == sandbox::PhysicsSandboxRenderLightType::Spot) {
                local.spotShadowProjections.reserve(
                        local.samplePositions.size());
                local.spotShadowMipLevels.reserve(
                        local.samplePositions.size());
                NativeAlignedBox accumulatedReceiverBounds;
                std::unordered_set<const NativeVpackerCullObject *>
                        accumulatedReceiverObjects;
                for (const Vec3 &samplePosition : local.samplePositions) {
                    std::unordered_set<std::uint32_t> sampleReceiverInstances;
                    const NativeAlignedBox sampleReceiverAlignedBounds =
                            NativeSpotReceiverBounds(
                            nativeVpackerCullScene, light, samplePosition,
                            &sampleReceiverInstances,
                            &accumulatedReceiverBounds,
                            &accumulatedReceiverObjects);
                    const Aabb sampleReceiverBounds =
                            sampleReceiverAlignedBounds.ToAabb();
                    const Aabb accumulatedReceiverAabb =
                            accumulatedReceiverBounds.ToAabb();
                    const std::uint32_t sampleIndex =
                            static_cast<std::uint32_t>(
                                    local.spotShadowProjections.size());
                    for (const std::uint32_t instanceIndex :
                         sampleReceiverInstances) {
                        local.spotReceiverFirstSample.try_emplace(
                                instanceIndex, sampleIndex);
                    }
                    // RenderLightSpotMulti resets CullTreesHq for its first
                    // sample only. Later samples union each newly culled
                    // object directly into the retained center/half box.
                    local.spotShadowProjections.push_back(
                            BuildNativeSpotShadowProjection(
                                    light, samplePosition,
                                    accumulatedReceiverBounds, options.shadowMapSize));
                    local.spotShadowMipLevels.push_back(
                            NativeSpotShadowMipLevels(
                                    scene,
                                    local.spotShadowProjections.back()));
                    if (std::getenv(
                                "FOREVERVIEWER_LIGHTMAP_TRACE_LOCAL_PROJECTIONS") !=
                                nullptr &&
                        light.sourcePath.find("StadiumspotCP") !=
                                std::string::npos &&
                        ((samplePosition.x > 539.0f &&
                          samplePosition.x < 544.0f &&
                          samplePosition.y > 92.0f &&
                          samplePosition.y < 96.0f) ||
                         (std::fabs(samplePosition.x - 237.281921f) < 0.001f &&
                          std::fabs(samplePosition.y - 47.591087f) < 0.001f &&
                          std::fabs(samplePosition.z - 665.902832f) < 0.001f))) {
                        const auto &projection =
                                local.spotShadowProjections.back();
                        std::fprintf(
                                stderr,
                                "standalone CP projection sample=%g,%g,%g "
                                "sampleBounds=%g,%g,%g:%g,%g,%g "
                                "accumulated=%g,%g,%g:%g,%g,%g "
                                "axes=%g,%g,%g;%g,%g,%g;%g,%g,%g "
                                "slopes=%g,%g,%g,%g near=%g far=%g\n",
                                samplePosition.x, samplePosition.y,
                                samplePosition.z,
                                sampleReceiverBounds.minimum.x,
                                sampleReceiverBounds.minimum.y,
                                sampleReceiverBounds.minimum.z,
                                sampleReceiverBounds.maximum.x,
                                sampleReceiverBounds.maximum.y,
                                sampleReceiverBounds.maximum.z,
                                accumulatedReceiverAabb.minimum.x,
                                accumulatedReceiverAabb.minimum.y,
                                accumulatedReceiverAabb.minimum.z,
                                accumulatedReceiverAabb.maximum.x,
                                accumulatedReceiverAabb.maximum.y,
                                accumulatedReceiverAabb.maximum.z,
                                projection.side.x, projection.side.y,
                                projection.side.z, projection.up.x,
                                projection.up.y, projection.up.z,
                                projection.dov.x, projection.dov.y,
                                projection.dov.z, projection.leftSlope,
                                projection.rightSlope,
                                projection.bottomSlope,
                                projection.topSlope, projection.nearZ,
                                projection.farZ);
                    }
                    if (std::getenv(
                                "FOREVERVIEWER_LIGHTMAP_TRACE_LOCAL_PROJECTIONS") !=
                                nullptr &&
                        light.sourcePath.find("StadiumspotBig") !=
                                std::string::npos &&
                        local.spotShadowProjections.size() ==
                                local.samplePositions.size()) {
                        const auto &projection =
                                local.spotShadowProjections.back();
                        std::fprintf(
                                stderr,
                                "standalone RGB final Big receiver sample="
                                "%g,%g,%g sampleBounds=%g,%g,%g:%g,%g,%g "
                                "accumulated=%g,%g,%g:%g,%g,%g near=%g "
                                "far=%g\n",
                                samplePosition.x, samplePosition.y,
                                samplePosition.z,
                                sampleReceiverBounds.minimum.x,
                                sampleReceiverBounds.minimum.y,
                                sampleReceiverBounds.minimum.z,
                                sampleReceiverBounds.maximum.x,
                                sampleReceiverBounds.maximum.y,
                                sampleReceiverBounds.maximum.z,
                                accumulatedReceiverAabb.minimum.x,
                                accumulatedReceiverAabb.minimum.y,
                                accumulatedReceiverAabb.minimum.z,
                                accumulatedReceiverAabb.maximum.x,
                                accumulatedReceiverAabb.maximum.y,
                                accumulatedReceiverAabb.maximum.z,
                                projection.nearZ, projection.farZ);
                    }
                    if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr &&
                        light.sourcePath.find("StadePodium") !=
                                std::string::npos &&
                        local.spotShadowProjections.size() == 1u) {
                        const auto &projection =
                                local.spotShadowProjections.back();
                        std::fprintf(
                                stderr,
                                "standalone RGB spot projection pos=%g,%g,%g "
                                "receiver=%g,%g,%g:%g,%g,%g near=%g far=%g "
                                "invRange=%g valid=%u path=%s\n",
                                samplePosition.x, samplePosition.y,
                                samplePosition.z,
                                accumulatedReceiverAabb.minimum.x,
                                accumulatedReceiverAabb.minimum.y,
                                accumulatedReceiverAabb.minimum.z,
                                accumulatedReceiverAabb.maximum.x,
                                accumulatedReceiverAabb.maximum.y,
                                accumulatedReceiverAabb.maximum.z,
                                projection.nearZ,
                                projection.farZ,
                                projection.inverseDepthRange,
                                projection.valid ? 1u : 0u,
                                light.sourcePath.c_str());
                    }
                }
            }
            return local;
        };
        std::vector<LocalLight> builtLights(acceptedLights.size());
        {
            // Traced diagnostics print per light: keep them in order.
            const bool serialLights = std::getenv("FOREVERVIEWER_LIGHTMAP_TRACE_LOCAL_PROJECTIONS") != nullptr ||
                    std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr;
            std::uint32_t lightThreads = options.threadCount != 0u
                    ? options.threadCount : std::max(1u, std::thread::hardware_concurrency());
            lightThreads = std::clamp<std::uint32_t>(lightThreads, 1u, 64u);
            std::atomic<std::size_t> nextLight{0u};
            const auto work = [&]() {
                for (std::size_t index = nextLight.fetch_add(1u); index < acceptedLights.size();
                     index = nextLight.fetch_add(1u)) {
                    builtLights[index] = buildLocalLight(*acceptedLights[index]);
                }
            };
            if (!serialLights && lightThreads > 1u && acceptedLights.size() > 1u) {
                ParallelExecutor lightExecutor(lightThreads);
                lightExecutor.Run(work);
            } else {
                work();
            }
        }
        for (std::size_t built = 0u; built < builtLights.size(); ++built) {
            const auto &light = *acceptedLights[built];
            const Vec3 position = ToVec3(light.position);
            localLights.push_back(std::move(builtLights[built]));
            const std::uint32_t localIndex =
                    static_cast<std::uint32_t>(localLights.size() - 1u);
            if (light.radius > 128.0f) {
                globalLocalLights.push_back(localIndex);
            } else {
                const float extent = light.radius + light.imageRadius;
                const auto cell = [](float value) {
                    return static_cast<int>(std::floor(
                            value / LocalLightCellSize));
                };
                const int minimumX = cell(position.x - extent);
                const int minimumY = cell(position.y - extent);
                const int minimumZ = cell(position.z - extent);
                const int maximumX = cell(position.x + extent);
                const int maximumY = cell(position.y + extent);
                const int maximumZ = cell(position.z + extent);
                for (int z = minimumZ; z <= maximumZ; ++z) {
                    for (int y = minimumY; y <= maximumY; ++y) {
                        for (int x = minimumX; x <= maximumX; ++x) {
                            localLightCells[{x, y, z}].push_back(localIndex);
                        }
                    }
                }
            }
        }
        if (std::getenv("FOREVERVIEWER_LIGHTMAP_LIST_LOCAL_LIGHTS") != nullptr) {
            for (std::size_t index = 0u; index < localLights.size(); ++index) {
                const auto &local = localLights[index];
                const auto &light = *local.source;
                std::fprintf(stderr, "standalone local light %zu type=%s radius=%g samples=%zu "
                        "position=%g,%g,%g source=%s\n", index,
                        light.type == sandbox::PhysicsSandboxRenderLightType::Spot ? "spot" : "ball",
                        light.radius, local.samplePositions.size(), light.position.x, light.position.y,
                        light.position.z, light.sourcePath.c_str());
            }
        }
        if (std::getenv(
                    "FOREVERVIEWER_LIGHTMAP_TRACE_LOCAL_PROJECTIONS") !=
            nullptr) {
            SetDiagnostic(diagnostic,
                          "standalone local-light projections traced");
            return false;
        }
        if (std::getenv("FOREVERVIEWER_LIGHTMAP_DISABLE_LOCAL_SHADOWS") ==
            nullptr) {
            // Shadow_RenderCaster takes the VPacker path while the aggregate
            // shadow state is exactly one. Local lights use the same forced
            // shadow bitmap as the directional pass, so they must not fall
            // back to the much broader StaticVision corpus set here.
            // The local-light volume sets shadow flag 0x400. That becomes
            // RenderStaticTrees' category selector 1, for which CullObjects
            // deliberately skips the root VPacker cell.
            // Unlike forced-HQ orthographic casters, a spot keeps every
            // level here and selects the active member per sample below.
            localShadowBvh.emplace(
                    activeShadowTriangles(true, false, false), true, traceOnCpu);
        }
        localShadowMipLevels.assign(scene.mipSelectors.size(), 0u);
        if (const char *position = std::getenv(
                    "FOREVERVIEWER_LIGHTMAP_TRACE_LOCAL_LIGHT_POSITION")) {
            Vec3 target;
            if (std::sscanf(position, "%f,%f,%f", &target.x, &target.y,
                            &target.z) == 3 && !localLights.empty()) {
                float nearest = std::numeric_limits<float>::infinity();
                for (std::uint32_t index = 0u; index < localLights.size();
                     ++index) {
                    const float distance = LengthSquared(
                            ToVec3(localLights[index].source->position) -
                            target);
                    if (distance < nearest) {
                        nearest = distance;
                        diagnosticLocalLightIndex = index;
                    }
                }
                const auto &selected =
                        localLights[*diagnosticLocalLightIndex];
                std::fprintf(
                        stderr,
                        "standalone RGB isolated local light=%u "
                        "position=%g,%g,%g samples=%zu source=%s\n",
                        *diagnosticLocalLightIndex,
                        selected.source->position.x,
                        selected.source->position.y,
                        selected.source->position.z,
                        selected.samplePositions.size(),
                        selected.source->sourcePath.c_str());
                std::fprintf(
                        stderr,
                        "standalone RGB isolated direction=%g,%g,%g "
                        "cosines=%g,%g radius=%g imageRadius=%g "
                        "basisX=%.9g,%.9g,%.9g basisY=%.9g,%.9g,%.9g\n",
                        selected.source->direction.x,
                        selected.source->direction.y,
                        selected.source->direction.z,
                        selected.source->innerCosine,
                        selected.source->outerCosine,
                        selected.source->radius,
                        selected.source->imageRadius,
                        selected.source->worldTransform.basisX.x,
                        selected.source->worldTransform.basisX.y,
                        selected.source->worldTransform.basisX.z,
                        selected.source->worldTransform.basisY.x,
                        selected.source->worldTransform.basisY.y,
                        selected.source->worldTransform.basisY.z);
            }
        }
        if (const char *shadowCapture = std::getenv(
                    "FOREVERVIEWER_LIGHTMAP_TRACE_LOCAL_SHADOW_CAPTURE")) {
            std::size_t targetSample = 0u;
            if (const char *sample = std::getenv(
                        "FOREVERVIEWER_LIGHTMAP_TRACE_LOCAL_SHADOW_INDEX")) {
                char *end = nullptr;
                const unsigned long parsed = std::strtoul(sample, &end, 10);
                if (end != sample && *end == '\0') {
                    targetSample = static_cast<std::size_t>(parsed);
                }
            }
            std::optional<Vec3> targetPosition;
            if (const char *position = std::getenv(
                        "FOREVERVIEWER_LIGHTMAP_TRACE_LOCAL_SHADOW_POSITION")) {
                Vec3 parsed;
                if (std::sscanf(position, "%f,%f,%f", &parsed.x, &parsed.y,
                                &parsed.z) == 3) {
                    targetPosition = parsed;
                }
            }
            const LocalLight *capturedLight = nullptr;
            std::size_t capturedLocalSample = 0u;
            std::size_t flattenedSample = 0u;
            float nearestTargetDistance =
                    std::numeric_limits<float>::infinity();
            for (const LocalLight &light : localLights) {
                for (std::size_t sampleIndex = 0u;
                     sampleIndex < light.samplePositions.size();
                     ++sampleIndex) {
                    const float targetDistance = targetPosition.has_value()
                            ? LengthSquared(light.samplePositions[sampleIndex] -
                                            *targetPosition)
                            : (flattenedSample + sampleIndex == targetSample
                                       ? 0.0f
                                       : std::numeric_limits<float>::infinity());
                    if (targetDistance < nearestTargetDistance) {
                        nearestTargetDistance = targetDistance;
                        capturedLight = &light;
                        capturedLocalSample = sampleIndex;
                        targetSample = flattenedSample + sampleIndex;
                    }
                }
                flattenedSample += light.samplePositions.size();
            }
            if (capturedLight == nullptr || !localShadowBvh.has_value() ||
                capturedLight->source->type != sandbox::
                        PhysicsSandboxRenderLightType::Spot) {
                SetDiagnostic(diagnostic,
                              "standalone local shadow capture index is invalid");
                return false;
            }
            const std::uint32_t ShadowSize = options.shadowMapSize;
            const NativeSpotShadowProjection &projection =
                    capturedLight->spotShadowProjections[capturedLocalSample];
            const std::vector<std::uint32_t> &mipLevels =
                    capturedLight->spotShadowMipLevels[capturedLocalSample];
            std::vector<float> depths(
                    static_cast<std::size_t>(ShadowSize) * ShadowSize, 1.0f);
            std::vector<std::uint32_t> shadowHits(depths.size(), InvalidIndex);
            std::atomic<std::size_t> nextShadowRow{0u};
            const std::uint32_t shadowThreadCount = std::clamp(
                    std::thread::hardware_concurrency(), 1u, 64u);
            const auto shadowWorker = [&]() {
                for (;;) {
                    const std::size_t y = nextShadowRow.fetch_add(1u);
                    if (y >= ShadowSize) break;
                    for (std::uint32_t x = 0u; x < ShadowSize; ++x) {
                        const std::size_t pixel = y * ShadowSize + x;
                        depths[pixel] = NativeSpotShadowSampleDepth(
                                *localShadowBvh, projection,
                                static_cast<int>(x), static_cast<int>(y),
                                scene, mipLevels, InvalidIndex,
                                &shadowHits[pixel]);
                    }
                }
            };
            std::vector<std::thread> shadowWorkers;
            shadowWorkers.reserve(shadowThreadCount);
            for (std::uint32_t thread = 0u; thread < shadowThreadCount;
                 ++thread) {
                shadowWorkers.emplace_back(shadowWorker);
            }
            for (std::thread &thread : shadowWorkers) thread.join();
            std::ofstream capture(shadowCapture,
                                  std::ios::binary | std::ios::trunc);
            capture.write(reinterpret_cast<const char *>(depths.data()),
                          static_cast<std::streamsize>(
                                  depths.size() * sizeof(depths[0])));
            std::ofstream hitCapture(std::string(shadowCapture) + ".hits",
                                     std::ios::binary | std::ios::trunc);
            hitCapture.write(
                    reinterpret_cast<const char *>(shadowHits.data()),
                    static_cast<std::streamsize>(
                            shadowHits.size() * sizeof(shadowHits[0])));
            std::ofstream texelCapture(std::string(shadowCapture) + ".texels",
                                       std::ios::binary | std::ios::trunc);
            texelCapture.write(
                    reinterpret_cast<const char *>(records.data()),
                    static_cast<std::streamsize>(
                            records.size() * sizeof(records[0])));
            struct CapturedTriangle {
                std::array<float, 9u> geometry{};
                std::uint32_t instance = InvalidIndex;
                std::uint32_t sourceTriangle = InvalidIndex;
                std::uint32_t flags = 0u;
            };
            std::vector<CapturedTriangle> capturedTriangles;
            capturedTriangles.reserve(localShadowBvh->Triangles().size());
            for (const TraceTriangle &triangle :
                 localShadowBvh->Triangles()) {
                capturedTriangles.push_back({
                        {triangle.a.x, triangle.a.y, triangle.a.z,
                         triangle.edge1.x, triangle.edge1.y, triangle.edge1.z,
                         triangle.edge2.x, triangle.edge2.y, triangle.edge2.z},
                        triangle.instanceIndex,
                        triangle.sourceTriangleIndex,
                        (triangle.doubleSided ? 1u : 0u) |
                                (triangle.rootVpackerCell ? 2u : 0u) |
                                (triangle.vpackerCaster ? 4u : 0u) |
                                (triangle.staticVisionCaster ? 8u : 0u) |
                                (triangle.alphaTexture != nullptr ? 16u : 0u)});
            }
            std::ofstream triangleCapture(
                    std::string(shadowCapture) + ".triangles",
                    std::ios::binary | std::ios::trunc);
            triangleCapture.write(
                    reinterpret_cast<const char *>(capturedTriangles.data()),
                    static_cast<std::streamsize>(capturedTriangles.size() *
                                                 sizeof(CapturedTriangle)));
            std::ofstream instanceCapture(
                    std::string(shadowCapture) + ".instances",
                    std::ios::trunc);
            for (std::size_t instanceIndex = 0u;
                 instanceIndex < scene.instances.size(); ++instanceIndex) {
                const auto &instance = scene.instances[instanceIndex];
                instanceCapture << instanceIndex << '\t'
                                << instance.meshIndex << '\t'
                                << instance.materialIndex << '\t'
                                << instance.provenance.blockName << '\t'
                                << instance.provenance.descriptorPath << '\t'
                                << instance.provenance.sceneObjectId;
                if (instance.materialIndex < scene.materials.size()) {
                    const auto &material =
                            scene.materials[instance.materialIndex];
                    instanceCapture << '\t' << material.shaderRequirementFlags
                                    << '\t' << material.shaderFlags;
                    for (const auto &bitmap : material.bitmaps) {
                        instanceCapture << '\t' << bitmap.samplerName;
                    }
                }
                instanceCapture << '\n';
            }
            const Vec3 &samplePosition =
                    capturedLight->samplePositions[capturedLocalSample];
            std::fprintf(
                    stderr,
                    "standalone RGB local shadow captured sample=%zu "
                    "localSample=%zu pos=%g,%g,%g sourcePos=%g,%g,%g "
                    "near=%g far=%g "
                    "slopes=%g,%g,%g,%g dov=%g,%g,%g source=%s\n",
                    targetSample, capturedLocalSample, samplePosition.x,
                    samplePosition.y, samplePosition.z,
                    capturedLight->source->position.x,
                    capturedLight->source->position.y,
                    capturedLight->source->position.z, projection.nearZ,
                    projection.farZ, projection.leftSlope,
                    projection.rightSlope, projection.bottomSlope,
                    projection.topSlope, projection.dov.x,
                    projection.dov.y, projection.dov.z,
                    capturedLight->source->sourcePath.c_str());
            SetDiagnostic(diagnostic,
                          "standalone local shadow map captured");
            return false;
        }
        if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
            std::size_t sampleCount = 0u;
            std::map<std::string, std::array<float, 4u>> sources;
            for (const LocalLight &light : localLights) {
                sampleCount += light.samplePositions.size();
                auto &source = sources[light.source->sourcePath];
                source[0u] += 1.0f;
                source[1u] = light.source->radius;
                source[2u] = light.source->imageRadius;
                source[3u] += static_cast<float>(
                        light.samplePositions.size());
            }
            std::fprintf(stderr,
                         "standalone RGB local lights=%zu samples=%zu\n",
                         localLights.size(), sampleCount);
            for (const auto &[path, values] : sources) {
                std::fprintf(stderr,
                             "standalone RGB local source count=%g radius=%g "
                             "imageRadius=%g samples=%g path=%s\n",
                             values[0u], values[1u], values[2u], values[3u],
                             path.c_str());
            }
        }
        if (std::getenv(
                    "FOREVERVIEWER_LIGHTMAP_DUMP_LOCAL_CONSTANTS") !=
                nullptr) {
            for (std::size_t index = 0u; index < localLights.size(); ++index) {
                const auto &light = *localLights[index].source;
                const std::size_t validShadowSamples = std::count_if(
                        localLights[index].spotShadowProjections.begin(),
                        localLights[index].spotShadowProjections.end(),
                        [](const NativeSpotShadowProjection &projection) {
                            return projection.valid;
                        });
                std::fprintf(
                        stderr,
                        "standalone local constant index=%zu position="
                        "%g,%g,%g direction=%g,%g,%g color=%g,%g,%g "
                        "cosines=%g,%g samples=%zu valid=%zu source=%s\n",
                        index, light.position.x, light.position.y,
                        light.position.z, light.direction.x,
                        light.direction.y, light.direction.z, light.color.x,
                        light.color.y, light.color.z, light.innerCosine,
                        light.outerCosine,
                        localLights[index].samplePositions.size(),
                        validShadowSamples,
                        light.sourcePath.c_str());
            }
        }
    }

    std::optional<std::uint32_t> traceWorkerTexel;
    if (const char *traceWorkerX =
                std::getenv("FOREVERVIEWER_LIGHTMAP_TRACE_WORKER_X")) {
        if (const char *traceWorkerY =
                    std::getenv("FOREVERVIEWER_LIGHTMAP_TRACE_WORKER_Y")) {
            char *endX = nullptr;
            char *endY = nullptr;
            const unsigned long parsedX =
                    std::strtoul(traceWorkerX, &endX, 10);
            const unsigned long parsedY =
                    std::strtoul(traceWorkerY, &endY, 10);
            if (endX != traceWorkerX && *endX == '\0' &&
                endY != traceWorkerY && *endY == '\0' &&
                parsedX < options.atlasSize && parsedY < options.atlasSize) {
                traceWorkerTexel = static_cast<std::uint32_t>(parsedY) *
                        options.atlasSize + static_cast<std::uint32_t>(parsedX);
            }
        }
    }
    if (traceWorkerTexel.has_value() &&
        std::getenv("FOREVERVIEWER_LIGHTMAP_TRACE_WORKER_ONLY") != nullptr) {
        covered.assign(1u, *traceWorkerTexel);
    }

    const bool gpuGlobal = options.passes != nullptr;
    if (gpuGlobal && (diagnosticExcludeReceiverInstance || ignoreLocalReceiverInstance ||
            std::getenv("FOREVERVIEWER_LIGHTMAP_TRACE_FULL_RASTER_PROJECTION") != nullptr)) {
        SetDiagnostic(diagnostic, "GPU global passes do not support receiver exclusion/full-raster diagnostics");
        return false;
    }
    const auto traceStart = std::chrono::steady_clock::now();
    if (std::getenv("FV_LOAD_PROFILE") != nullptr) {
        std::fprintf(stderr, "bake-setup: wall=%.3fs casters=%.3fs receivers=%.3fs after=%.3fs covered=%zu "
                "caster-triangles=%zu local-lights=%zu\n",
                std::chrono::duration<double>(traceStart - bakeStart).count(),
                std::chrono::duration<double>(receiverRasterStart - bakeStart).count(),
                std::chrono::duration<double>(receiverRasterEnd - receiverRasterStart).count(),
                std::chrono::duration<double>(traceStart - receiverRasterEnd).count(),
                covered.size(), bvh.Triangles().size(), localLights.size());
    }
    const char *accumulationCapture = std::getenv(
            "FOREVERVIEWER_LIGHTMAP_TRACE_ACCUM_CAPTURE");
    std::vector<std::uint16_t> ambientAccumulationCapture;
    std::vector<std::uint16_t> directionalAccumulationCapture;
    if (accumulationCapture != nullptr) {
        ambientAccumulationCapture.resize(texelCount);
        directionalAccumulationCapture.resize(texelCount);
    }
    std::atomic<std::size_t> next{0u};
    std::atomic<std::uint64_t> tracedRays{0u};
    std::atomic<std::uint64_t> blockedRays{0u};
    std::uint32_t threadCount = options.threadCount;
    if (threadCount == 0u) {
        threadCount = std::max(1u, std::thread::hardware_concurrency());
    }
    threadCount = std::min<std::uint32_t>(
            threadCount, static_cast<std::uint32_t>(covered.size()));
    threadCount = std::clamp(threadCount, 1u, 64u);
    if (bakeCancelled()) {
        SetDiagnostic(diagnostic, "cancelled");
        return false;
    }
    ParallelExecutor executor(threadCount);

    // Shadow maps are rendered one light sample at a time. Keep that same
    // traversal order here so every worker walks one projection coherently,
    // rather than cycling the entire set of projections for every atlas
    // texel. The accumulation order for each texel remains unchanged.
    std::vector<float> ambientAccumulations(texelCount, 0.0f);
    std::vector<float> directionalAccumulations(texelCount, 0.0f);
    const bool usePreparedVisibility =
            !diagnosticExcludeReceiverInstance &&
            std::getenv("FOREVERVIEWER_LIGHTMAP_NO_SHADOW") == nullptr &&
            std::getenv(
                    "FOREVERVIEWER_LIGHTMAP_TRACE_FULL_RASTER_PROJECTION") ==
                    nullptr;
    const auto traceProjection = [&](const TriangleBvh &shadowBvh,
                                     const NativeShadowProjection &projection,
                                     const std::vector<std::uint32_t> *mipLevels,
                                     const Vec3 &lightSample,
                                     bool ambientPass,
                                     std::size_t sampleIndex,
                                     float sampleScale,
                                     std::vector<float> *accumulations,
                                     bool vpacker,
                                     bool includeRootVpackerCell) {
        if (bakeCancelled()) return;
        const AlphaRasterFootprint projectionFootprint =
                NativeOrthographicShadowFootprint(projection, 0, 0);
        PreparedOrthographicProjection prepared =
                shadowBvh.PrepareOrthographicProjection(
                        projection.dov, projectionFootprint, true);
        prepared.textureRows =
                NativeOrthographicShadowTextureRows(projection);
        prepared.footprint = projectionFootprint;
        std::atomic<std::size_t> projectionNext{0u};
        std::atomic<std::uint64_t> projectionRays{0u};
        std::atomic<std::uint64_t> projectionBlocked{0u};
        const auto projectionWorker = [&]() {
            std::uint64_t localRays = 0u;
            std::uint64_t localBlocked = 0u;
            std::size_t lastReadyShadowTile =
                    std::numeric_limits<std::size_t>::max();
            constexpr std::size_t ProjectionChunkSize = 256u;
            for (;;) {
                const std::size_t first =
                        projectionNext.fetch_add(ProjectionChunkSize);
                if (first >= covered.size() || bakeCancelled()) break;
                const std::size_t end = std::min(
                        first + ProjectionChunkSize, covered.size());
                const auto sampleValueFor = [&](const TexelRecord &record) {
                    return ambientPass
                            ? std::max(0.0f, Dot(
                                      record.normal,
                                      lightSample * -1.0f))
                            : options.ambientDirectionalAsRedGreen
                                    ? 1.0f
                                    : std::max(0.0f, Dot(
                                              record.normal,
                                              lightSample));
                };
                const auto accumulateVisible = [&](
                        std::uint32_t texelIndex, float sampleValue,
                        bool visible) {
                    if (visible && sampleValue != 0.0f) {
                        (*accumulations)[texelIndex] =
                                QuantizeAccumulationUnorm16(
                                        (*accumulations)[texelIndex] +
                                        sampleValue * sampleScale);
                    }
                };
                std::size_t coveredIndex = first;
                if (usePreparedVisibility) {
                    for (; coveredIndex + 4u <= end; coveredIndex += 4u) {
                        std::array<std::uint32_t, 4u> texelIndices{};
                        std::array<const TexelRecord *, 4u> batchRecords{};
                        std::array<const Vec3 *, 4u> positions{};
                        std::array<float, 4u> sampleValues{};
                        std::array<bool, 4u> trace{};
                        for (std::size_t lane = 0u; lane < 4u; ++lane) {
                            texelIndices[lane] = covered[coveredIndex + lane];
                            batchRecords[lane] = &records[texelIndices[lane]];
                            positions[lane] = &batchRecords[lane]->position;
                            sampleValues[lane] =
                                    sampleValueFor(*batchRecords[lane]);
                            trace[lane] =
                                    !ambientPass || sampleValues[lane] > 0.0f;
                        }
                        std::array<NativePreparedShadowQuery, 4u> queries{};
                        NativeProjectPreparedShadowQueries4(
                                positions, prepared.textureRows, &queries, projection.shadowMapSize);
                        for (std::size_t lane = 0u; lane < 4u; ++lane) {
                            bool visible = false;
                            if (trace[lane]) {
                                ++localRays;
                                visible = NativeShadowVisiblePreparedQuery(
                                        shadowBvh, projection, queries[lane],
                                        prepared, &lastReadyShadowTile);
                                if (!visible) ++localBlocked;
                            }
                            accumulateVisible(
                                    texelIndices[lane], sampleValues[lane],
                                    visible);
                        }
                    }
                }
                for (; coveredIndex < end; ++coveredIndex) {
                    const std::uint32_t texelIndex = covered[coveredIndex];
                    const TexelRecord &record = records[texelIndex];
                    const float sampleValue = sampleValueFor(record);
                    bool visible = false;
                    if (!ambientPass || sampleValue > 0.0f) {
                        ++localRays;
                        visible = usePreparedVisibility
                                ? NativeShadowVisiblePrepared(
                                          shadowBvh, projection,
                                          record.position, prepared,
                                          &lastReadyShadowTile)
                                : NativeShadowVisible(
                                          shadowBvh, projection,
                                          record.position, nullptr,
                                          includeRootVpackerCell, 0, 0, true,
                                          vpacker,
                                          diagnosticExcludeReceiverInstance
                                                  ? record.chart
                                                  : InvalidIndex,
                                          0.5f,
                                          vpacker ? &scene : nullptr,
                                          vpacker ? mipLevels : nullptr,
                                          &prepared);
                        if (!visible) ++localBlocked;
                    }
                    accumulateVisible(texelIndex, sampleValue, visible);
                }
            }
            projectionRays.fetch_add(localRays);
            projectionBlocked.fetch_add(localBlocked);
        };
        executor.Run(projectionWorker);
        if (traceWorkerTexel.has_value()) {
            const auto index = *traceWorkerTexel;
            const auto &record = records[index];
            const float cosine = ambientPass
                    ? std::max(0.0f, Dot(record.normal, lightSample * -1.0f))
                    : options.ambientDirectionalAsRedGreen
                            ? 1.0f
                            : std::max(0.0f, Dot(record.normal, lightSample));
            std::fprintf(stderr,
                    "standalone lightmap stage kind=%s sample=%zu "
                    "texel=%u,%u direction=%.9g,%.9g,%.9g "
                    "position=%.9g,%.9g,%.9g normal=%.9g,%.9g,%.9g "
                    "cosine=%.9g scale=%.9g accumulated=%.9g\n",
                    ambientPass ? "ambient" : "directional", sampleIndex,
                    index % options.atlasSize, index / options.atlasSize,
                    lightSample.x, lightSample.y, lightSample.z,
                    record.position.x, record.position.y, record.position.z,
                    record.normal.x, record.normal.y, record.normal.z,
                    cosine, sampleScale, (*accumulations)[index]);
            std::array<NativePreparedShadowQuery, 4u> queries{};
            NativeProjectPreparedShadowQueries4(
                    {{&record.position, &record.position,
                      &record.position, &record.position}},
                    prepared.textureRows, &queries, projection.shadowMapSize);
            std::size_t lastTile = std::numeric_limits<std::size_t>::max();
            const bool visible = NativeShadowVisiblePreparedQuery(
                    shadowBvh, projection, queries[0], prepared, &lastTile);
            const auto shadowIndex =
                    static_cast<std::size_t>(queries[0].cacheY) * projection.shadowMapSize +
                    queries[0].cacheX;
            const auto packed = prepared.shadowTexelCache[shadowIndex];
            const auto depthBits = static_cast<std::uint32_t>(packed);
            float depth;
            std::memcpy(&depth, &depthBits, sizeof(depth));
            const auto encodedHit = static_cast<std::uint32_t>(packed >> 32u);
            const TraceTriangle *hit = encodedHit != 0u && encodedHit - 1u < shadowBvh.Triangles().size()
                    ? &shadowBvh.Triangles()[encodedHit - 1u] : nullptr;
            std::fprintf(stderr,
                    "standalone lightmap stage shadow kind=%s sample=%zu "
                    "texel=%d,%d receiverDepth=%.9g depth=%.9g visible=%u hit=%d/%d "
                    "doubleSided=%u alpha=%u local=%u\n",
                    ambientPass ? "ambient" : "directional", sampleIndex,
                    queries[0].cacheX, queries[0].cacheY,
                    queries[0].receiverDepth, depth, visible ? 1u : 0u,
                    hit ? static_cast<int>(hit->instanceIndex) : -1,
                    hit ? static_cast<int>(hit->sourceTriangleIndex) : -1,
                    hit && hit->doubleSided ? 1u : 0u, hit && hit->alphaTexture ? 1u : 0u,
                    hit && hit->hasNativeLocalTransform ? 1u : 0u);
            for (std::size_t row = 0; row < prepared.textureRows.size(); ++row) {
                const auto &value = prepared.textureRows[row];
                std::fprintf(stderr,
                        "standalone lightmap stage matrix kind=%s sample=%zu "
                        "row=%zu value=%.9g,%.9g,%.9g,%.9g\n",
                        ambientPass ? "ambient" : "directional", sampleIndex,
                        row, value.x, value.y, value.z, value.w);
            }
        }
        tracedRays.fetch_add(projectionRays.load());
        blockedRays.fetch_add(projectionBlocked.load());
    };
    if (options.ambientDirectionalAsRedGreen && !gpuGlobal) {
        const float ambientSampleScale =
                4.0f / static_cast<float>(ambientCount);
        for (std::size_t sampleIndex = 0u;
             sampleIndex < ambientSamples.size(); ++sampleIndex) {
            traceProjection(
                    ambientBvh, ambientShadowProjections[sampleIndex],
                    ambientUsesVpacker
                            ? &ambientShadowMipLevels[sampleIndex] : nullptr,
                    ambientSamples[sampleIndex], true, sampleIndex, ambientSampleScale,
                    &ambientAccumulations, ambientUsesVpacker,
                    ambientIncludesRootVpackerCell);
            if (sampleIndex == 0u) {
                if (const char *capturePath = std::getenv(
                            "FOREVERVIEWER_LIGHTMAP_TRACE_FIRST_ACCUM_CAPTURE")) {
                    std::vector<std::uint16_t> values(texelCount, 0u);
                    for (const auto index : covered) {
                        values[index] = static_cast<std::uint16_t>(std::lround(
                                ambientAccumulations[index] * 65535.0f));
                    }
                    std::ofstream capture(capturePath, std::ios::binary);
                    capture.write(reinterpret_cast<const char *>(values.data()),
                                  static_cast<std::streamsize>(values.size() * sizeof(values[0])));
                    std::ofstream mask(std::string(capturePath) + ".mask", std::ios::binary);
                    mask.write(reinterpret_cast<const char *>(output.coverageMask.data()),
                               static_cast<std::streamsize>(output.coverageMask.size()));
                    SetDiagnostic(diagnostic, "standalone first shadowed accumulation captured");
                    return false;
                }
            }
        }
    }
    const float directionalSampleScale = directionalSamples.empty()
            ? 0.0f : 1.0f / static_cast<float>(directionalSamples.size());
    for (std::size_t sampleIndex = 0u;
         !gpuGlobal && sampleIndex < directionalSamples.size(); ++sampleIndex) {
        traceProjection(
                directionalBvh, directionalShadowProjections[sampleIndex],
                directionalUsesVpacker
                        ? &directionalShadowMipLevels[sampleIndex] : nullptr,
                directionalSamples[sampleIndex], false, sampleIndex,
                directionalSampleScale, &directionalAccumulations,
                directionalUsesVpacker, true);
        if (sampleIndex == 0u) {
            if (const char *capturePath = std::getenv(
                        "FOREVERVIEWER_LIGHTMAP_TRACE_FIRST_DIRECTIONAL_CAPTURE")) {
                std::vector<std::uint16_t> values(texelCount, 0u);
                for (const auto index : covered) {
                    values[index] = static_cast<std::uint16_t>(std::lround(
                            directionalAccumulations[index] * 65535.0f));
                }
                std::ofstream capture(capturePath, std::ios::binary);
                capture.write(reinterpret_cast<const char *>(values.data()),
                              static_cast<std::streamsize>(values.size() * sizeof(values[0])));
                std::ofstream mask(std::string(capturePath) + ".mask", std::ios::binary);
                mask.write(reinterpret_cast<const char *>(output.coverageMask.data()),
                           static_cast<std::streamsize>(output.coverageMask.size()));
                SetDiagnostic(diagnostic, "standalone first directional accumulation captured");
                return false;
            }
        }
    }
    const bool gpuLocalLights = options.passes != nullptr &&
            !options.ambientDirectionalAsRedGreen && !ignoreLocalReceiverInstance;
    const auto worker = [&]() {
        std::uint64_t localRays = 0u;
        std::uint64_t localBlocked = 0u;
        PreparedPerspectiveTriangles preparedSpotTriangles;
        const bool prepareSpotTriangles = std::getenv(
                "FOREVERVIEWER_LIGHTMAP_TRACE_UNPREPARED_SPOT_TRIANGLES") == nullptr;
        std::vector<const TexelRecord *> rgbReceiverFragments;
        std::vector<std::uint32_t> rgbCellLights;
        constexpr std::size_t ChunkSize = 64u;
        for (;;) {
            const std::size_t first = next.fetch_add(ChunkSize);
            if (first >= covered.size() || bakeCancelled())
                break;
            const std::size_t end = std::min(first + ChunkSize, covered.size());
            for (std::size_t coveredIndex = first;
                 coveredIndex < end; ++coveredIndex) {
                const std::uint32_t texelIndex = covered[coveredIndex];
                const TexelRecord &record = records[texelIndex];
                const float ambientAccumulation =
                        ambientAccumulations[texelIndex];
                const float directionalAccumulation =
                        directionalAccumulations[texelIndex];
                const float ambientBase = ambientAccumulation;
                if (traceWorkerTexel.has_value() &&
                    texelIndex == *traceWorkerTexel) {
                    if (record.chart < scene.instances.size()) {
                        const auto &traceInstance =
                                scene.instances[record.chart];
                        if (diagnosticLocalLightIndex && std::getenv("FOREVERVIEWER_LIGHTMAP_TRACE_LOCAL_MIP")) {
                            const auto &light = localLights[*diagnosticLocalLightIndex];
                            if (!light.spotShadowProjections.empty()) {
                                const auto &projection = light.spotShadowProjections.front();
                                for (const auto &binding : traceInstance.mipBindings) {
                                    if (binding.selectorIndex >= scene.mipSelectors.size()) continue;
                                    const auto &selector = scene.mipSelectors[binding.selectorIndex];
                                    std::fprintf(stderr, "standalone local mip selector=%u hasBounds=%u aligned=%u level=%u center=%.9g,%.9g,%.9g half=%.9g,%.9g,%.9g near=%.9g fovHalf=%.9g dov=%.9g,%.9g,%.9g",
                                            binding.selectorIndex, selector.hasBounds, selector.hasAlignedBounds,
                                            light.spotShadowMipLevels.front()[binding.selectorIndex],
                                            selector.boundsCenter.x, selector.boundsCenter.y, selector.boundsCenter.z,
                                            selector.boundsHalfExtents.x, selector.boundsHalfExtents.y, selector.boundsHalfExtents.z,
                                            projection.nearZ, (projection.topSlope - projection.bottomSlope) * 0.5f,
                                            projection.dov.x, projection.dov.y, projection.dov.z);
                                    for (const auto distance : selector.levelFarDistances) std::fprintf(stderr, " far=%.9g", distance);
                                    std::fprintf(stderr, "\n");
                                }
                            }
                        }
                        std::fprintf(
                                stderr,
                                "standalone trace receiver instance=%u "
                                "corpus=%llu mesh=%u material=%u lod=%u "
                                "world=%g,%g,%g\n",
                                record.chart,
                                static_cast<unsigned long long>(
                                        traceInstance.corpusIdentity),
                                traceInstance.meshIndex,
                                traceInstance.materialIndex,
                                traceInstance.lodLevel,
                                traceInstance.worldTransform.translation.x,
                                traceInstance.worldTransform.translation.y,
                                traceInstance.worldTransform.translation.z);
                        for (const auto &vpacker : scene.vpackerObjects) {
                            if (vpacker.sourceInstanceIndex >=
                                scene.instances.size())
                                continue;
                            const auto &candidate =
                                    scene.instances
                                            [vpacker.sourceInstanceIndex];
                            if (candidate.corpusIdentity !=
                                traceInstance.corpusIdentity)
                                continue;
                            std::fprintf(
                                    stderr,
                                    "standalone trace receiver vpacker "
                                    "instance=%u mesh=%u material=%u lod=%u "
                                    "bounds=%g,%g,%g:%g,%g,%g\n",
                                    vpacker.sourceInstanceIndex,
                                    candidate.meshIndex,
                                    candidate.materialIndex, candidate.lodLevel,
                                    vpacker.boundsMin.x, vpacker.boundsMin.y,
                                    vpacker.boundsMin.z, vpacker.boundsMax.x,
                                    vpacker.boundsMax.y, vpacker.boundsMax.z);
                        }
                    }
                    std::fprintf(stderr,
                                 "standalone lightmap worker trace texel=%u,%u "
                                 "chart=%u pos=%a,%a,%a normal=%a,%a,%a "
                                 "ambientAccum=%g directionalAccum=%g/%zu\n",
                                 texelIndex % options.atlasSize,
                                 texelIndex / options.atlasSize, record.chart,
                                 record.position.x, record.position.y,
                                 record.position.z, record.normal.x,
                                 record.normal.y, record.normal.z,
                                 ambientAccumulation, directionalAccumulation,
                                 directionalSamples.size());
                }
                const float directionalBase = directionalAccumulation;
                if (accumulationCapture != nullptr) {
                    ambientAccumulationCapture[texelIndex] =
                            static_cast<std::uint16_t>(
                                    std::lround(ambientBase * 65535.0f));
                    directionalAccumulationCapture[texelIndex] =
                            static_cast<std::uint16_t>(
                                    std::lround(directionalBase * 65535.0f));
                }
                const std::size_t pixel =
                        static_cast<std::size_t>(texelIndex) * 4u;
                if (options.ambientDirectionalAsRedGreen) {
                    // Packed A/D cache storage contains the power-shaped
                    // masks. GlobalScaleTrans is applied by the consumer.
                    output.rgbaPixels[pixel + 0u] = ToByte(std::pow(
                            ambientBase, std::max(options.ambientPower, 0.0f)));
                    output.rgbaPixels[pixel + 1u] = ToByte(
                            std::pow(directionalBase,
                                     std::max(options.directionalPower, 0.0f)));
                    output.rgbaPixels[pixel + 2u] = 0u;
                } else {
                    const bool isolateLocal =
                            diagnosticLocalLightIndex.has_value() ||
                            onlyLocalSource != nullptr;
                    rgbReceiverFragments.clear();
                    if (!overlappingRgbReceiverHeads.empty()) {
                        for (std::uint32_t overlap =
                                     overlappingRgbReceiverHeads[texelIndex];
                             overlap != InvalidIndex;
                             overlap = overlappingRgbReceivers[overlap].next) {
                            rgbReceiverFragments.push_back(
                                    &overlappingRgbReceivers[overlap].record);
                        }
                        std::reverse(rgbReceiverFragments.begin(),
                                     rgbReceiverFragments.end());
                    }
                    rgbReceiverFragments.push_back(&record);
                    Vec3 ambientColor;
                    if (!isolateLocal &&
                        record.chart < scene.instances.size()) {
                        const auto &instance = scene.instances[record.chart];
                        if (instance.materialIndex < scene.materials.size() &&
                            NativeRgbAmbientMaterial(
                                    scene.materials[instance.materialIndex])) {
                            ambientColor = SampleRgbAmbientCube(
                                    options.rgbAmbientCubeFaces, record.normal);
                        }
                    }
                    std::array<float, 3u> target{};
                    for (std::size_t channel = 0u; channel < 3u; ++channel) {
                        const float ambient = channel == 0u   ? ambientColor.x
                                              : channel == 1u ? ambientColor.y
                                                              : ambientColor.z;
                        target[channel] =
                                static_cast<float>(ToByte(
                                        (isolateLocal ? 0.0f : ambient) +
                                        (isolateLocal
                                                 ? 0.0f
                                                 : directionalBase *
                                                           options.directionalColor
                                                                   [channel]))) /
                                255.0f;
                    }
                    const auto addLocalLight = [&](std::uint32_t localIndex) {
                        if (gpuLocalLights) return;
                        if (diagnosticLocalLightIndex.has_value() &&
                            localIndex != *diagnosticLocalLightIndex) {
                            return;
                        }
                        const bool traceLocal = traceWorkerTexel.has_value() &&
                                                texelIndex == *traceWorkerTexel;
                        const LocalLight &local = localLights[localIndex];
                        const auto &light = *local.source;
                        struct LocalLightContribution {
                            float accumulation = 0.0f;
                            std::array<float, 3u> directSource{};
                        };
                        const auto accumulateReceiver = [&](const TexelRecord
                                                                    &receiver) {
                            LocalLightContribution result;
                            float &accumulation = result.accumulation;
                            const bool directA8Render =
                                    local.samplePositions.size() == 1u;
                            const Vec3 &receiverPosition = directA8Render
                                    ? receiver.directPosition
                                    : receiver.position;
                            const Vec3 &receiverNormal = directA8Render
                                    ? receiver.directNormal
                                    : receiver.normal;
                            const float sampleScale =
                                    1.0f / local.samplePositions.size();
                            for (std::size_t sampleIndex = 0u;
                                 sampleIndex < local.samplePositions.size();
                                 ++sampleIndex) {
                                const Vec3 &samplePosition =
                                        local.samplePositions[sampleIndex];
                                if (light.type ==
                                            sandbox::
                                                    PhysicsSandboxRenderLightType::
                                                            Spot &&
                                    receiver.chart < scene.instances.size()) {
                                    const auto selected =
                                            local.spotReceiverFirstSample.find(
                                                    receiver.chart);
                                    if (selected ==
                                                local.spotReceiverFirstSample
                                                        .end() ||
                                        selected->second > sampleIndex) {
                                        accumulation =
                                                QuantizeAccumulationUnorm16(
                                                        accumulation);
                                        if (traceLocal) {
                                            std::fprintf(
                                                    stderr,
                                                    "standalone local trace "
                                                    "index=%u "
                                                    "sample=%zu/%zu source=%s "
                                                    "receiverCulled=1 "
                                                    "instance=%u "
                                                    "accumulation=%g\n",
                                                    localIndex, sampleIndex,
                                                    local.samplePositions
                                                            .size(),
                                                    light.sourcePath.c_str(),
                                                    receiver.chart,
                                                    accumulation);
                                        }
                                        continue;
                                    }
                                }
                                const Vec3 toLight =
                                        samplePosition - receiverPosition;
                                const bool spot = light.type ==
                                        sandbox::
                                                PhysicsSandboxRenderLightType::
                                                        Spot;
                                const NativeLocalLightShaderResult shader =
                                        NativeLocalLightShader(
                                                toLight, receiverNormal,
                                                spot
                                                        ? NativePreservedSpotDov(
                                                                  light)
                                                        : ToVec3(
                                                                  light.direction),
                                                light.radius,
                                                light.innerCosine,
                                                light.outerCosine, spot);
                                if (!(shader.distanceSquared > 1.0e-12f) ||
                                    shader.distanceSquared >=
                                            light.radius * light.radius) {
                                    accumulation = QuantizeAccumulationUnorm16(
                                            accumulation);
                                    continue;
                                }
                                const float distance =
                                        std::sqrt(shader.distanceSquared);
                                float value = shader.value;
                                bool visible = true;
                                std::uint32_t localHit = InvalidIndex;
                                float receiverDepth = 0.0f;
                                float shadowDepth = 1.0f;
                                int shadowX = -1;
                                int shadowY = -1;
                                // CHmsPackLightMap::RenderLightBall rasterizes
                                // the attenuation volume directly. Only spot
                                // lights enter ShadowLight and sample a shadow
                                // texture.
                                if (value > 0.0f &&
                                    localShadowBvh.has_value() &&
                                    light.type ==
                                            sandbox::
                                                    PhysicsSandboxRenderLightType::
                                                            Spot) {
                                    ++localRays;
                                    visible = NativeSpotShadowVisible(
                                            *localShadowBvh,
                                            local.spotShadowProjections
                                                    [sampleIndex],
                                            receiverPosition, scene,
                                            local.spotShadowMipLevels
                                                    [sampleIndex],
                                            ignoreLocalReceiverInstance
                                                    ? receiver.chart
                                                    : InvalidIndex,
                                            traceLocal ? &localHit : nullptr,
                                            traceLocal ? &receiverDepth
                                                       : nullptr,
                                            traceLocal ? &shadowDepth : nullptr,
                                            traceLocal ? &shadowX : nullptr,
                                            traceLocal ? &shadowY : nullptr,
                                            prepareSpotTriangles
                                                    ? &preparedSpotTriangles : nullptr);
                                    if (!visible) {
                                        value = 0.0f;
                                        ++localBlocked;
                                    }
                                }
                                if (local.samplePositions.size() == 1u &&
                                    visible) {
                                    result.directSource = {
                                            NativeDirectLocalLightSource(
                                                    shader, light.color.x),
                                            NativeDirectLocalLightSource(
                                                    shader, light.color.y),
                                            NativeDirectLocalLightSource(
                                                    shader, light.color.z)};
                                }
                                accumulation = NativeLocalLightAccumulationStep(
                                        accumulation, value, sampleScale,
                                        local.samplePositions.size() == 1u);
                                if (traceLocal) {
                                    const std::uint32_t hitInstance =
                                            localHit < localShadowBvh
                                                                    ->Triangles()
                                                                    .size()
                                                    ? localShadowBvh
                                                              ->Triangles()
                                                                      [localHit]
                                                              .instanceIndex
                                                    : InvalidIndex;
                                    std::fprintf(
                                            stderr,
                                            "standalone local trace index=%u "
                                            "sample=%zu/%zu source=%s "
                                            "distance=%g samplePosition="
                                            "%.9g,%.9g,%.9g "
                                            "lambert=%g attenuation=%g cone=%g "
                                            "visible=%u depth=%g/%g "
                                            "depthHex=%a/%a "
                                            "texel=%d,%d "
                                            "hit=%u/%u value=%g "
                                            "accumulation=%g\n",
                                            localIndex, sampleIndex,
                                            local.samplePositions.size(),
                                            light.sourcePath.c_str(), distance,
                                            samplePosition.x,
                                            samplePosition.y,
                                            samplePosition.z,
                                            shader.lambert,
                                            shader.attenuation,
                                            shader.cone,
                                            visible ? 1u : 0u, receiverDepth,
                                            shadowDepth,
                                            static_cast<double>(receiverDepth),
                                            static_cast<double>(shadowDepth),
                                            shadowX, shadowY,
                                            localHit, hitInstance, value,
                                            accumulation);
                                    if (hitInstance < scene.instances.size()) {
                                        const auto &instance =
                                                scene.instances[hitInstance];
                                        std::fprintf(
                                                stderr,
                                                "standalone local trace hit "
                                                "instance=%u "
                                                "mesh=%u material=%u lod=%u "
                                                "corpus=%llu "
                                                "path=%s\n",
                                                hitInstance, instance.meshIndex,
                                                instance.materialIndex,
                                                instance.lodLevel,
                                                static_cast<unsigned long long>(
                                                        instance.corpusIdentity),
                                                instance.materialIndex <
                                                                scene.materials
                                                                        .size()
                                                        ? scene.materials
                                                                  [instance.materialIndex]
                                                                          .sourcePath
                                                                          .c_str()
                                                        : "");
                                    }
                                }
                            }
                            return result;
                        };
                        const auto addReceiver = [&](const TexelRecord
                                                             &receiver) {
                            const LocalLightContribution contribution =
                                    accumulateReceiver(receiver);
                            const float accumulation =
                                    contribution.accumulation;
                            const std::array<float, 3u> before = target;
                            for (std::size_t channel = 0u; channel < 3u;
                                 ++channel) {
                                const float color = channel == 0u
                                        ? light.color.x
                                        : channel == 1u ? light.color.y
                                                        : light.color.z;
                                const float source =
                                        local.samplePositions.size() == 1u
                                        ? contribution.directSource[channel]
                                        : NativeMapAccumSource(
                                                  accumulation, color);
                                target[channel] = NativeAdditiveA8Blend(
                                        target[channel], source);
                            }
                            if (traceLocal) {
                                std::fprintf(
                                        stderr,
                                        "standalone local trace result "
                                        "index=%u "
                                        "samples=%zu accumulation=%g "
                                        "position=%g,%g,%g direction=%g,%g,%g "
                                        "before=%g,%g,%g after=%g,%g,%g "
                                        "receiver=%u/%u\n",
                                        localIndex,
                                        local.samplePositions.size(),
                                        accumulation, light.position.x,
                                        light.position.y, light.position.z,
                                        light.direction.x, light.direction.y,
                                        light.direction.z, before[0u],
                                        before[1u], before[2u], target[0u],
                                        target[1u], target[2u], receiver.chart,
                                        receiver.sourceTriangle);
                            }
                        };
                        // Single-sample ball/spot shaders render directly into
                        // the additive A8R8G8B8 target. Unlike the G16R16
                        // accumulation path, overlapping UV fragments each
                        // retain their own blend operation.
                        if (local.samplePositions.size() == 1u) {
                            for (const TexelRecord *receiver :
                                 rgbReceiverFragments) {
                                addReceiver(*receiver);
                            }
                        } else {
                            addReceiver(record);
                        }
                    };
                    for (const std::uint32_t localIndex : globalLocalLights) {
                        addLocalLight(localIndex);
                    }
                    rgbCellLights.clear();
                    for (const TexelRecord *receiver : rgbReceiverFragments) {
                        const LocalLightCell cell{static_cast<int>(std::floor(
                                                          receiver->position.x /
                                                          LocalLightCellSize)),
                                                  static_cast<int>(std::floor(
                                                          receiver->position.y /
                                                          LocalLightCellSize)),
                                                  static_cast<int>(std::floor(
                                                          receiver->position.z /
                                                          LocalLightCellSize))};
                        const auto cellLights = localLightCells.find(cell);
                        if (cellLights == localLightCells.end())
                            continue;
                        for (const std::uint32_t localIndex :
                             cellLights->second) {
                            if (std::find(rgbCellLights.begin(),
                                          rgbCellLights.end(),
                                          localIndex) == rgbCellLights.end()) {
                                rgbCellLights.push_back(localIndex);
                            }
                        }
                    }
                    for (const std::uint32_t localIndex : rgbCellLights) {
                        addLocalLight(localIndex);
                    }
                    for (std::size_t channel = 0u; channel < 3u; ++channel) {
                        output.rgbaPixels[pixel + channel] =
                                ToByte(target[channel]);
                    }
                }
                output.rgbaPixels[pixel + 3u] = 255u;
            }
        }
        tracedRays.fetch_add(localRays);
        blockedRays.fetch_add(localBlocked);
    };

    if (gpuGlobal) {
        using Passes = LightMapBakePasses;
        auto &passes = *options.passes;
        const auto gpuStart = std::chrono::steady_clock::now();
        std::vector<Passes::Receiver> receivers;
        std::vector<Passes::ReceiverRef> receiverRefs;
        if (!gpuReceivers) {
        receivers.reserve(covered.size());
        receiverRefs.reserve(covered.size());
        for (const auto pixel : covered) {
            const auto &r = records[pixel];
            bool ambientEligible = false;
            if (r.chart < scene.instances.size()) {
                const auto &instance = scene.instances[r.chart];
                ambientEligible = instance.materialIndex < scene.materials.size() &&
                        NativeRgbAmbientMaterial(scene.materials[instance.materialIndex]);
            }
            receiverRefs.push_back({static_cast<std::uint32_t>(receivers.size()), 0u});
            receivers.push_back({{r.position.x, r.position.y, r.position.z},
                    {r.normal.x, r.normal.y, r.normal.z},
                    {r.directPosition.x, r.directPosition.y, r.directPosition.z},
                    {r.directNormal.x, r.directNormal.y, r.directNormal.z}, pixel, true, ambientEligible});
        }
        if (!passes.SetGeometry({}, receivers, output.rgbaPixels, diagnostic)) return false;
        }
        const bool noShadow = std::getenv("FOREVERVIEWER_LIGHTMAP_NO_SHADOW") != nullptr;
        passes.AddExpectedPasses((options.ambientDirectionalAsRedGreen ? ambientSamples.size() : 0u) +
                                 directionalSamples.size());
        const bool cull = std::getenv("FOREVERVIEWER_LIGHTMAP_GPU_NO_CULL") == nullptr;
        std::uint64_t shadowPasses = 0u, shadowDraws = 0u;
        double casterSeconds = 0.0, buildSeconds = 0.0, recordSeconds = 0.0;
        const auto phase = [&](const TriangleBvh &shadowBvh,
                               const std::vector<NativeShadowProjection> &projections,
                               const std::vector<std::vector<std::uint32_t>> &mipLevels,
                               const std::vector<Vec3> &samples, bool useMipLevels,
                               unsigned channel, float sampleScale, float power) {
            const auto casterStart = std::chrono::steady_clock::now();
            const auto geometry = BuildGpuCasterGeometry(shadowBvh, true, meshCasters);
            if (meshCasters) {
                std::vector<Passes::ShadowDraw> all;
                all.reserve(geometry.groups.size());
                for (const auto &group : geometry.groups) all.push_back(GpuCasterDraw(group, &scene));
                if (!passes.PrepareCasters(all, diagnostic)) return false;
            }
            casterSeconds += std::chrono::duration<double>(std::chrono::steady_clock::now() - casterStart).count();
            if ((!meshCasters && !passes.SetCasters(geometry.vertices, geometry.triangles, diagnostic)) ||
                !(gpuReceivers ? passes.BeginAllReceivers(diagnostic)
                               : passes.BeginLight(receiverRefs, diagnostic))) return false;
            // Draw lists are built for a batch of samples at once on the
            // worker threads, then recorded in sample order.
            constexpr std::size_t DrawBatch = 16u;
            std::vector<std::vector<Passes::ShadowDraw>> batchDraws(DrawBatch);
            const auto buildDraws = [&](std::size_t sampleIndex, std::vector<Passes::ShadowDraw> &draws) {
                const auto &projection = projections[sampleIndex];
                const auto footprint = NativeOrthographicShadowFootprint(projection, 0, 0);
                draws.clear();
                for (const auto &group : geometry.groups) {
                    const auto &instance = scene.instances[group.triangle->instanceIndex];
                    if (useMipLevels && std::any_of(instance.mipBindings.begin(), instance.mipBindings.end(),
                                [&](const auto &binding) {
                                    return binding.selectorIndex >= mipLevels[sampleIndex].size() ||
                                            mipLevels[sampleIndex][binding.selectorIndex] != binding.level;
                                })) continue;
                    auto draw = GpuOrthographicCasterDraw(group, footprint, meshCasters ? &scene : nullptr);
                    if (cull) {
                        std::array<NativeShaderRow, 4u> rows{};
                        for (std::size_t row = 0u; row < rows.size(); ++row) {
                            const auto &r = draw.rows[row];
                            rows[row] = {r[0u], r[1u], r[2u], r[3u]};
                        }
                        if (!GpuShadowBoundsMayIntersect(group.bounds, rows, projection.shadowMapSize)) continue;
                    }
                    draws.push_back(draw);
                }
            };
            for (std::size_t sampleIndex = 0u; sampleIndex < samples.size(); ++sampleIndex) {
                if (!noShadow && sampleIndex % DrawBatch == 0u) {
                    const std::size_t batchEnd = std::min(samples.size(), sampleIndex + DrawBatch);
                    std::atomic<std::size_t> nextSample{sampleIndex};
                    const auto buildStart = std::chrono::steady_clock::now();
                    executor.Run([&]() {
                        for (std::size_t index = nextSample.fetch_add(1u); index < batchEnd;
                             index = nextSample.fetch_add(1u)) {
                            buildDraws(index, batchDraws[index % DrawBatch]);
                        }
                    });
                    buildSeconds += std::chrono::duration<double>(std::chrono::steady_clock::now() - buildStart).count();
                }
                const auto &draws = batchDraws[sampleIndex % DrawBatch];
                const auto &projection = projections[sampleIndex];
                const auto footprint = NativeOrthographicShadowFootprint(projection, 0, 0);
                Passes::GlobalShadowProjection gpuProjection;
                gpuProjection.center = {projection.center.x, projection.center.y, projection.center.z};
                gpuProjection.side = {projection.side.x, projection.side.y, projection.side.z};
                gpuProjection.up = {projection.up.x, projection.up.y, projection.up.z};
                gpuProjection.direction = {projection.dov.x, projection.dov.y, projection.dov.z};
                gpuProjection.halfExtent = {projection.halfX, projection.halfY};
                gpuProjection.pixelsPerWorld = {footprint.pixelsPerWorldX, footprint.pixelsPerWorldY};
                gpuProjection.nearZ = projection.nearZ;
                gpuProjection.depthRange = projection.farZ - projection.nearZ;
                gpuProjection.inverseDepthRange = projection.inverseDepthRange;
                if (!noShadow) {
                    const auto recordStart = std::chrono::steady_clock::now();
                    if (!passes.RenderGlobalShadow(draws, gpuProjection, diagnostic)) return false;
                    recordSeconds += std::chrono::duration<double>(std::chrono::steady_clock::now() - recordStart).count();
                    ++shadowPasses;
                    shadowDraws += draws.size();
                    if (traceWorkerTexel && *traceWorkerTexel < records.size() &&
                        records[*traceWorkerTexel].chart != InvalidIndex) {
                        // The GPU shadow texel the traced receiver reads, as the CPU trace prints it.
                        const Vec3 &position = records[*traceWorkerTexel].position;
                        std::array<NativePreparedShadowQuery, 4u> queries{};
                        NativeProjectPreparedShadowQueries4({{&position, &position, &position, &position}},
                                NativeOrthographicShadowTextureRows(projection), &queries,
                                projection.shadowMapSize);
                        float depth = 1.0f;
                        if (!passes.ReadShadowPixel(queries[0].cacheX, queries[0].cacheY, &depth, diagnostic))
                            return false;
                        std::fprintf(stderr, "gpu lightmap stage shadow kind=%s sample=%zu texel=%d,%d "
                                "receiverDepth=%.9g depth=%.9g visible=%u\n", channel == 0u ? "ambient" : "directional",
                                sampleIndex, queries[0].cacheX, queries[0].cacheY, queries[0].receiverDepth, depth,
                                queries[0].receiverDepth < depth ? 1u : 0u);
                        if (std::getenv("FOREVERVIEWER_LIGHTMAP_GPU_SHADOW_BLAME") != nullptr && depth < 1.0f &&
                            !draws.empty()) {
                            // The first draw whose prefix gives the final depth; then the full pass again.
                            std::size_t low = 0u, high = draws.size() - 1u;
                            while (low < high) {
                                const std::size_t middle = (low + high) / 2u;
                                const std::vector<Passes::ShadowDraw> prefix(draws.begin(),
                                        draws.begin() + static_cast<std::ptrdiff_t>(middle + 1u));
                                float prefixDepth = 1.0f;
                                if (!passes.RenderGlobalShadow(prefix, gpuProjection, diagnostic) ||
                                    !passes.ReadShadowPixel(queries[0].cacheX, queries[0].cacheY, &prefixDepth,
                                                            diagnostic)) return false;
                                if (prefixDepth == depth) high = middle;
                                else low = middle + 1u;
                            }
                            const auto &culprit = draws[low];
                            const auto *instance = culprit.casterId < scene.instances.size()
                                    ? &scene.instances[culprit.casterId] : nullptr;
                            std::fprintf(stderr, "gpu-shadow-blame draw=%zu/%zu instance=%u mesh=%u material=%s "
                                    "alpha=%u doubleSided=%u lod=%u first=%u count=%u\n", low, draws.size(),
                                    culprit.casterId, instance ? instance->meshIndex : InvalidIndex,
                                    instance && instance->materialIndex < scene.materials.size()
                                            ? scene.materials[instance->materialIndex].sourcePath.c_str() : "",
                                    culprit.alpha != nullptr, culprit.doubleSided, instance ? instance->lodLevel : 0u,
                                    culprit.first, culprit.count);
                            if (!passes.RenderGlobalShadow(draws, gpuProjection, diagnostic)) return false;
                        }
                    }
                }
                Passes::GlobalLightSample sample;
                const auto rows = NativeOrthographicShadowTextureRows(projection);
                for (std::size_t row = 0u; row < rows.size(); ++row) {
                    const auto &r = rows[row];
                    sample.textureRows[row] = {r.x, r.y, r.z, r.w};
                }
                sample.direction = {samples[sampleIndex].x, samples[sampleIndex].y, samples[sampleIndex].z};
                sample.scale = sampleScale;
                sample.ambient = channel == 0u;
                sample.directionalMask = options.ambientDirectionalAsRedGreen;
                sample.shadowed = !noShadow;
                if (!passes.AccumulateGlobal(sample, diagnostic)) return false;
                if (sampleIndex == 0u) {
                    if (const char *capturePath = std::getenv(channel == 0u
                                ? "FOREVERVIEWER_LIGHTMAP_TRACE_FIRST_ACCUM_CAPTURE"
                                : "FOREVERVIEWER_LIGHTMAP_TRACE_FIRST_DIRECTIONAL_CAPTURE")) {
                        std::vector<std::uint16_t> units;
                        if (!passes.ReadAccumulation(&units, diagnostic)) return false;
                        std::ofstream capture(capturePath, std::ios::binary);
                        capture.write(reinterpret_cast<const char *>(units.data()),
                                static_cast<std::streamsize>(units.size() * sizeof(units[0u])));
                        std::ofstream mask(std::string(capturePath) + ".mask", std::ios::binary);
                        mask.write(reinterpret_cast<const char *>(output.coverageMask.data()),
                                static_cast<std::streamsize>(output.coverageMask.size()));
                        SetDiagnostic(diagnostic, "GPU first global accumulation captured");
                        return false;
                    }
                }
            }
            if (accumulationCapture) {
                auto &capture = channel == 0u ? ambientAccumulationCapture : directionalAccumulationCapture;
                if (!passes.ReadAccumulation(&capture, diagnostic)) return false;
            }
            if (!options.ambientDirectionalAsRedGreen) {
                std::array<Passes::AmbientCubeFace, 6u> cube{};
                for (std::size_t face = 0u; face < cube.size(); ++face) {
                    if (options.rgbAmbientCubeFaces[face].empty()) continue;
                    const auto &source = options.rgbAmbientCubeFaces[face].front();
                    cube[face] = {source.width, source.height, &source.rgbaPixels};
                }
                return passes.FinishGlobalRgb(cube, options.directionalColor,
                        diagnosticLocalLightIndex.has_value() || onlyLocalSource != nullptr, diagnostic);
            }
            std::vector<std::uint8_t> powerCurve(65536u);
            for (std::uint32_t units = 0u; units < powerCurve.size(); ++units) {
                const float decoded = static_cast<float>(units) * (1.0f / 65535.0f);
                powerCurve[units] = ToByte(std::pow(decoded, std::max(power, 0.0f)));
            }
            return passes.FinishGlobal(channel, powerCurve, diagnostic);
        };
        if ((options.ambientDirectionalAsRedGreen &&
                    !phase(ambientBvh, ambientShadowProjections, ambientShadowMipLevels, ambientSamples,
                    ambientUsesVpacker, 0u, 4.0f / static_cast<float>(ambientCount), options.ambientPower)) ||
            !phase(directionalBvh, directionalShadowProjections, directionalShadowMipLevels, directionalSamples,
                    directionalUsesVpacker, 1u, directionalSampleScale, options.directionalPower)) return false;
        if (std::getenv("FV_LOAD_PROFILE")) {
            std::fprintf(stderr, "gpu-bake-global: wall=%.3fs casters=%.3fs draw-build=%.3fs record=%.3fs "
                    "samples=%zu/%zu shadow-passes=%llu draws=%llu\n",
                    std::chrono::duration<double>(std::chrono::steady_clock::now() - gpuStart).count(),
                    casterSeconds, buildSeconds, recordSeconds,
                    options.ambientDirectionalAsRedGreen ? ambientSamples.size() : 0u, directionalSamples.size(),
                    static_cast<unsigned long long>(shadowPasses), static_cast<unsigned long long>(shadowDraws));
        }
    } else {
        executor.Run(worker);
    }
    if (gpuLocalLights && !localLights.empty()) {
        const auto gpuStart = std::chrono::steady_clock::now();
        double prepareSeconds = 0.0, shadowSeconds = 0.0, lightSeconds = 0.0;
        std::uint64_t gpuShadowPasses = 0u, gpuShadowDraws = 0u;
        using Passes = LightMapBakePasses;
        auto &passes = *options.passes;
        const auto geometry = localShadowBvh ? BuildGpuCasterGeometry(*localShadowBvh, false, meshCasters)
                                             : GpuCasterGeometry{};
        if (meshCasters) {
            std::vector<Passes::ShadowDraw> all;
            all.reserve(geometry.groups.size());
            for (const auto &group : geometry.groups) all.push_back(GpuCasterDraw(group, &scene));
            if (!passes.PrepareCasters(all, diagnostic)) return false;
        }
        const auto &vertices = geometry.vertices;
        const auto &groups = geometry.groups;
        const auto receiverPlanStart = std::chrono::steady_clock::now();
        std::vector<Passes::Receiver> receivers;
        const bool generateReferences = passes.CanGenerateReceiverReferences();
        std::vector<std::uint32_t> receiverCharts;
        std::vector<bool> generatedLights(localLights.size(), false);
        std::vector<std::uint32_t> cpuGlobalLights;
        // Large-scope lights already select every pixel's fragments. Generate
        // only their chart references on the GPU; small-light cell unions and
        // direct-light overlap order stay on the existing path.
        for (const auto index : globalLocalLights) {
            if (generateReferences && localLights[index].samplePositions.size() > 1u &&
                    (!diagnosticLocalLightIndex || index == *diagnosticLocalLightIndex))
                generatedLights[index] = true;
            else cpuGlobalLights.push_back(index);
        }
        std::vector<std::vector<Passes::ReceiverRef>> lightReceivers(localLights.size());
        // Pixels are planned in chunks on the worker threads; the chunks
        // are then joined in pixel order, so receivers and every light's
        // references keep the serial order.
        struct ReceiverChunk {
            std::vector<Passes::Receiver> receivers;
            std::vector<std::uint32_t> charts;
            std::vector<std::pair<std::uint32_t, Passes::ReceiverRef>> references;
        };
        const std::size_t chunkPixels = 4096u;
        std::vector<ReceiverChunk> receiverChunks((covered.size() + chunkPixels - 1u) / chunkPixels);
        std::atomic<std::size_t> nextChunk{0u};
        executor.Run([&]() {
        std::vector<const TexelRecord *> fragments;
        std::vector<std::uint32_t> selectedLights;
        for (std::size_t chunkIndex = nextChunk.fetch_add(1u); chunkIndex < receiverChunks.size();
             chunkIndex = nextChunk.fetch_add(1u)) {
        ReceiverChunk &chunk = receiverChunks[chunkIndex];
        auto &receivers = chunk.receivers;
        auto &receiverCharts = chunk.charts;
        const std::size_t chunkEnd = std::min(covered.size(), (chunkIndex + 1u) * chunkPixels);
        for (std::size_t coveredIndex = chunkIndex * chunkPixels; coveredIndex < chunkEnd; ++coveredIndex) {
            const auto pixel = covered[coveredIndex];
            fragments.clear();
            if (!overlappingRgbReceiverHeads.empty()) {
                for (auto overlap = overlappingRgbReceiverHeads[pixel]; overlap != InvalidIndex;
                     overlap = overlappingRgbReceivers[overlap].next) {
                    fragments.push_back(&overlappingRgbReceivers[overlap].record);
                }
                std::reverse(fragments.begin(), fragments.end());
            }
            fragments.push_back(&records[pixel]);
            selectedLights = cpuGlobalLights;
            for (const auto *fragment : fragments) {
                const LocalLightCell cell{
                        static_cast<int>(std::floor(fragment->position.x / LocalLightCellSize)),
                        static_cast<int>(std::floor(fragment->position.y / LocalLightCellSize)),
                        static_cast<int>(std::floor(fragment->position.z / LocalLightCellSize))};
                const auto found = localLightCells.find(cell);
                if (found == localLightCells.end()) continue;
                for (const auto index : found->second) {
                    if (std::find(selectedLights.begin(), selectedLights.end(), index) == selectedLights.end())
                        selectedLights.push_back(index);
                }
            }
            for (const auto *fragment : fragments) {
                const auto receiverIndex = static_cast<std::uint32_t>(receivers.size());
                const auto &r = *fragment;
                receivers.push_back({{r.position.x, r.position.y, r.position.z},
                        {r.normal.x, r.normal.y, r.normal.z},
                        {r.directPosition.x, r.directPosition.y, r.directPosition.z},
                        {r.directNormal.x, r.directNormal.y, r.directNormal.z},
                        pixel, fragment == &records[pixel]});
                if (generateReferences) receiverCharts.push_back(r.chart);
                for (const auto index : selectedLights) {
                    if (diagnosticLocalLightIndex && index != *diagnosticLocalLightIndex) continue;
                    const auto &local = localLights[index];
                    std::uint32_t first = 0u;
                    if (local.source->type == sandbox::PhysicsSandboxRenderLightType::Spot &&
                        r.chart < scene.instances.size()) {
                        const auto found = local.spotReceiverFirstSample.find(r.chart);
                        if (found == local.spotReceiverFirstSample.end()) continue;
                        first = found->second;
                    }
                    chunk.references.push_back({index, {receiverIndex, first}});
                }
            }
        }
        }
        });
        // Joined on the workers: receivers by chunk offset; each light's
        // references by one worker, which walks the chunks in order.
        std::vector<std::uint32_t> chunkOffsets(receiverChunks.size() + 1u, 0u);
        for (std::size_t index = 0u; index < receiverChunks.size(); ++index) {
            chunkOffsets[index + 1u] = chunkOffsets[index] +
                    static_cast<std::uint32_t>(receiverChunks[index].receivers.size());
        }
        receivers.resize(chunkOffsets.back());
        if (generateReferences) receiverCharts.resize(chunkOffsets.back());
        {
            std::atomic<std::size_t> nextJoin{0u};
            std::atomic<std::uint32_t> nextWorker{0u};
            const std::uint32_t workers = executor.ThreadCount();
            executor.Run([&]() {
                for (std::size_t index = nextJoin.fetch_add(1u); index < receiverChunks.size();
                     index = nextJoin.fetch_add(1u)) {
                    const auto &chunk = receiverChunks[index];
                    std::copy(chunk.receivers.begin(), chunk.receivers.end(),
                              receivers.begin() + chunkOffsets[index]);
                    if (generateReferences) {
                        std::copy(chunk.charts.begin(), chunk.charts.end(),
                                  receiverCharts.begin() + chunkOffsets[index]);
                    }
                }
                const std::uint32_t worker = nextWorker.fetch_add(1u);
                for (std::size_t index = 0u; index < receiverChunks.size(); ++index) {
                    for (const auto &entry : receiverChunks[index].references) {
                        if (entry.first % workers != worker) continue;
                        lightReceivers[entry.first].push_back(
                                {entry.second.index + chunkOffsets[index], entry.second.firstSample});
                    }
                }
            });
        }
        receiverChunks.clear();
        if (generateReferences) {
            if (!passes.SetGeometryWithReceiverCharts(vertices, receivers, receiverCharts,
                    {}, diagnostic)) return false;
        } else if (!passes.SetGeometry(vertices, receivers, {}, diagnostic)) return false;
        const auto submitStart = std::chrono::steady_clock::now();
        const auto rowValues = [](const NativeShaderRow &r) {
            return std::array<float, 4u>{r.x, r.y, r.z, r.w};
        };
        const bool cullShadowGroups = std::getenv("FOREVERVIEWER_LIGHTMAP_GPU_NO_CULL") == nullptr;
        const auto spotFootprint = [](const NativeSpotShadowProjection &projection) {
            AlphaRasterFootprint footprint;
            footprint.perspective = true;
            footprint.shadowMapSize = projection.shadowMapSize;
            footprint.side = projection.side;
            footprint.up = projection.up;
            footprint.perspectiveDov = projection.dov;
            footprint.perspectivePosition = projection.position;
            footprint.perspectiveLeftSlope = projection.leftSlope;
            footprint.perspectiveRightSlope = projection.rightSlope;
            footprint.perspectiveBottomSlope = projection.bottomSlope;
            footprint.perspectiveTopSlope = projection.topSlope;
            footprint.perspectiveNearZ = projection.nearZ;
            footprint.perspectiveFarZ = projection.farZ;
            return footprint;
        };
        // A light sample without its shadow draws.
        const auto makeSample = [&](const LocalLight &local, std::size_t sampleIndex) {
            const auto &light = *local.source;
            const bool spot = light.type == sandbox::PhysicsSandboxRenderLightType::Spot;
            const Vec3 direction = spot ? NativePreservedSpotDov(light) : ToVec3(light.direction);
            const auto &position = local.samplePositions[sampleIndex];
            Passes::LightSample sample;
            sample.position = {position.x, position.y, position.z};
            sample.direction = {direction.x, direction.y, direction.z};
            sample.color = {light.color.x, light.color.y, light.color.z};
            sample.radius = light.radius;
            sample.innerCosine = light.innerCosine;
            sample.outerCosine = light.outerCosine;
            sample.scale = 1.0f / local.samplePositions.size();
            sample.index = static_cast<std::uint32_t>(sampleIndex);
            sample.spot = spot;
            sample.direct = local.samplePositions.size() == 1u;
            if (spot) {
                const auto &projection = local.spotShadowProjections[sampleIndex];
                const auto textureRows = NativePerspectiveShadowTextureRows(spotFootprint(projection));
                for (std::size_t row = 0u; row < 3u; ++row)
                    sample.textureRows[row] = rowValues(textureRows[row]);
                const NativeShaderRow viewZ{projection.dov.x, projection.dov.y, projection.dov.z,
                        NativeFloatTransformComponent(projection.position * -1.0f, projection.dov, 0.0f)};
                const float depthScale = projection.inverseDepthRange - projection.receiverDepthBias;
                sample.receiverDepthRow = {viewZ.x * depthScale, viewZ.y * depthScale,
                        viewZ.z * depthScale, viewZ.w * depthScale - projection.nearZ * projection.inverseDepthRange};
            }
            return sample;
        };
        const auto chartFirstSamples = [&](const LocalLight &local) {
            std::vector<std::uint32_t> firstSamples(scene.instances.size(), InvalidIndex);
            for (const auto &entry : local.spotReceiverFirstSample)
                if (entry.first < firstSamples.size()) firstSamples[entry.first] = entry.second;
            return firstSamples;
        };
        // Shadowed spot samples: the shadow-map texels their receivers read,
        // for every light at once (one wait), so each pass renders and
        // draws only what covers them.
        std::vector<std::vector<Passes::SpotBounds>> spotRects(localLights.size());
        const auto boundsStart = std::chrono::steady_clock::now();
        if (localShadowBvh && passes.CanQuerySpotBounds()) {
            std::vector<std::pair<std::uint32_t, std::uint32_t>> queried;
            for (std::size_t lightIndex = 0u; lightIndex < localLights.size(); ++lightIndex) {
                const auto &local = localLights[lightIndex];
                if (local.source->type != sandbox::PhysicsSandboxRenderLightType::Spot) continue;
                if (!generatedLights[lightIndex] && lightReceivers[lightIndex].empty()) continue;
                bool selected = false;
                for (std::size_t sampleIndex = 0u; sampleIndex < local.samplePositions.size(); ++sampleIndex) {
                    if (!local.spotShadowProjections[sampleIndex].valid) continue;
                    if (!selected) {
                        const auto firstSamples = generatedLights[lightIndex] ? chartFirstSamples(local)
                                                                              : std::vector<std::uint32_t>{};
                        if (!passes.SelectLight(generatedLights[lightIndex] ? nullptr : &lightReceivers[lightIndex],
                                    &firstSamples, true, diagnostic)) return false;
                        selected = true;
                    }
                    if (!passes.QuerySpotBounds(makeSample(local, sampleIndex), diagnostic)) return false;
                    queried.push_back({static_cast<std::uint32_t>(lightIndex), static_cast<std::uint32_t>(sampleIndex)});
                }
            }
            std::vector<Passes::SpotBounds> rects;
            if (!passes.ReadSpotBounds(&rects, diagnostic)) return false;
            for (std::size_t index = 0u; index < queried.size() && index < rects.size(); ++index) {
                auto &lightRects = spotRects[queried[index].first];
                if (lightRects.empty())
                    lightRects.assign(localLights[queried[index].first].samplePositions.size(), Passes::SpotBounds{});
                lightRects[queried[index].second] = rects[index];
            }
        }
        const double boundsSeconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - boundsStart).count();
        std::uint64_t skippedSpotSamples = 0u;
        // A sample's light values and, for spots, its shadow draws in
        // submission order.
        const auto prepareSample = [&](std::size_t lightIndex, std::size_t sampleIndex, Passes::LightSample &sample,
                                       std::vector<Passes::ShadowDraw> &draws) {
            const auto &local = localLights[lightIndex];
            sample = makeSample(local, sampleIndex);
            draws.clear();
            static const bool tileCull = std::getenv("FOREVERVIEWER_LIGHTMAP_GPU_NO_SPOT_TILES") == nullptr;
            const Passes::SpotBounds *bounds = nullptr;
            if (!spotRects[lightIndex].empty()) {
                if (tileCull) bounds = &spotRects[lightIndex][sampleIndex];
                sample.hasRect = true;
                sample.rect = spotRects[lightIndex][sampleIndex].rect;
            }
            const bool emptyRect = sample.hasRect && (sample.rect[0] > sample.rect[2] || sample.rect[1] > sample.rect[3]);
            if (!sample.spot || emptyRect) return;
            const auto &projection = local.spotShadowProjections[sampleIndex];
            if (!projection.valid) return;
            const AlphaRasterFootprint footprint = spotFootprint(projection);
            // Groups in submission order: the comparison keys of
            // NativeShadowSubmissionPrecedes, computed once per group.
            struct OrderedGroup {
                const GpuCasterGroup *group;
                float distance;
                std::array<NativeShaderRow, 4u> rows;
            };
            std::vector<OrderedGroup> ordered;
            const auto &levels = local.spotShadowMipLevels[sampleIndex];
            for (const auto &group : groups) {
                const auto &instance = scene.instances[group.triangle->instanceIndex];
                if (std::any_of(instance.mipBindings.begin(), instance.mipBindings.end(),
                            [&](const auto &binding) {
                                return binding.selectorIndex >= levels.size() || levels[binding.selectorIndex] != binding.level;
                            })) continue;
                const auto rows = NativePerspectiveProjector(*group.triangle, footprint).Rows();
                if (cullShadowGroups && !GpuShadowBoundsMayIntersect(group.bounds, rows,
                            projection.shadowMapSize)) continue;
                if (sample.hasRect && !GpuShadowBoundsMayCoverRect(group.bounds, rows,
                            projection.shadowMapSize, sample.rect)) continue;
                if (bounds != nullptr && !GpuShadowBoundsMayCoverTiles(group.bounds, rows,
                            projection.shadowMapSize, bounds->tiles)) continue;
                ordered.push_back({&group,
                        NativeShadowSortDistanceSquared(group.triangle->nativeShadowGroupCenter, footprint),
                        rows});
            }
            std::stable_sort(ordered.begin(), ordered.end(), [](const OrderedGroup &a, const OrderedGroup &b) {
                const TraceTriangle &candidate = *a.group->triangle;
                const TraceTriangle &current = *b.group->triangle;
                if (candidate.nativeShadowAlphaSortKey != current.nativeShadowAlphaSortKey)
                    return !candidate.nativeShadowAlphaSortKey;
                if (a.distance != b.distance) return a.distance < b.distance;
                if (candidate.nativeShadowGroupOrdinal != current.nativeShadowGroupOrdinal)
                    return candidate.nativeShadowGroupOrdinal < current.nativeShadowGroupOrdinal;
                if (candidate.nativeShadowMemberOrdinal != current.nativeShadowMemberOrdinal)
                    return candidate.nativeShadowMemberOrdinal < current.nativeShadowMemberOrdinal;
                return candidate.sourceTriangleIndex < current.sourceTriangleIndex;
            });
            draws.reserve(ordered.size());
            const float inverse = 1.0f / (projection.farZ - projection.nearZ);
            const float translation = -projection.nearZ * inverse;
            const bool clockwise = Dot(Cross(projection.side, projection.up), projection.dov) > 0.0f;
            for (const auto &entry : ordered) {
                auto draw = GpuCasterDraw(*entry.group, meshCasters ? &scene : nullptr);
                for (std::size_t row = 0u; row < 4u; ++row) draw.rows[row] = rowValues(entry.rows[row]);
                const auto &z = entry.rows[3u];
                const float w = z.w * inverse;
                draw.rows[4u] = {z.x * inverse, z.y * inverse, z.z * inverse, w + translation};
                draw.clockwise = clockwise;
                draws.push_back(draw);
            }
        };
        // Every light's samples in recording order. Batches of them are
        // prepared on the worker threads while the previous batch records.
        struct WorkItem {
            std::uint32_t light;
            std::uint32_t sample;
        };
        std::vector<WorkItem> work;
        for (std::size_t lightIndex = 0u; lightIndex < localLights.size(); ++lightIndex) {
            if (!generatedLights[lightIndex] && lightReceivers[lightIndex].empty()) continue;
            for (std::size_t sampleIndex = 0u; sampleIndex < localLights[lightIndex].samplePositions.size(); ++sampleIndex)
                work.push_back({static_cast<std::uint32_t>(lightIndex), static_cast<std::uint32_t>(sampleIndex)});
        }
        constexpr std::size_t WorkBatch = 64u;
        struct Prepared {
            std::vector<Passes::LightSample> samples;
            std::vector<std::vector<Passes::ShadowDraw>> draws;
        };
        std::array<Prepared, 2u> prepared;
        const auto prepareBatch = [&](std::size_t first, Prepared &batch) {
            const std::size_t end = std::min(work.size(), first + WorkBatch);
            batch.samples.resize(end - first);
            batch.draws.resize(end - first);
            std::atomic<std::size_t> next{first};
            executor.Run([&]() {
                for (std::size_t index = next.fetch_add(1u); index < end; index = next.fetch_add(1u)) {
                    prepareSample(work[index].light, work[index].sample, batch.samples[index - first],
                                  batch.draws[index - first]);
                }
            });
        };
        if (!work.empty()) {
            const auto prepareStart = std::chrono::steady_clock::now();
            prepareBatch(0u, prepared[0u]);
            prepareSeconds += std::chrono::duration<double>(std::chrono::steady_clock::now() - prepareStart).count();
        }
        for (std::size_t first = 0u; first < work.size(); first += WorkBatch) {
            Prepared &batch = prepared[(first / WorkBatch) % 2u];
            std::future<void> ahead;
            if (first + WorkBatch < work.size()) {
                ahead = std::async(std::launch::async, [&, first]() {
                    prepareBatch(first + WorkBatch, prepared[(first / WorkBatch + 1u) % 2u]);
                });
            }
            const std::size_t end = std::min(work.size(), first + WorkBatch);
            for (std::size_t index = first; index < end; ++index) {
                const std::size_t lightIndex = work[index].light;
                const std::size_t sampleIndex = work[index].sample;
                const auto &local = localLights[lightIndex];
                const auto &light = *local.source;
                const bool spot = light.type == sandbox::PhysicsSandboxRenderLightType::Spot;
                if (sampleIndex == 0u) {
                    Passes::LightReceiverBounds receiverBounds;
                    receiverBounds.minimum.fill(std::numeric_limits<float>::infinity());
                    receiverBounds.maximum.fill(-std::numeric_limits<float>::infinity());
                    bool finiteSamples = true;
                    for (const auto &position : local.samplePositions) {
                        const std::array<float, 3u> value{position.x, position.y, position.z};
                        for (unsigned axis = 0u; axis < value.size(); ++axis) {
                            finiteSamples = finiteSamples && std::isfinite(value[axis]);
                            receiverBounds.minimum[axis] = std::min(receiverBounds.minimum[axis], value[axis]);
                            receiverBounds.maximum[axis] = std::max(receiverBounds.maximum[axis], value[axis]);
                        }
                    }
                    receiverBounds.radius = light.radius;
                    if (!finiteSamples) receiverBounds.radius = std::numeric_limits<float>::quiet_NaN();
                    receiverBounds.sampleCount = static_cast<std::uint32_t>(local.samplePositions.size());
                    if (generatedLights[lightIndex]) {
                        if (!passes.BeginGeneratedLight(chartFirstSamples(local), spot, receiverBounds, diagnostic))
                            return false;
                    } else if (!passes.BeginLight(lightReceivers[lightIndex], diagnostic, &receiverBounds)) {
                        return false;
                    }
                }
                const auto &position = local.samplePositions[sampleIndex];
                Passes::LightSample &sample = batch.samples[index - first];
                const auto &draws = batch.draws[index - first];
                const bool emptyRect = sample.hasRect && (sample.rect[0] > sample.rect[2] || sample.rect[1] > sample.rect[3]);
                if (emptyRect && local.spotShadowProjections[sampleIndex].valid) {
                    // No receiver lit by this sample: its pass and
                    // accumulation change nothing.
                    ++skippedSpotSamples;
                } else {
                    if (spot) {
                        const auto &projection = local.spotShadowProjections[sampleIndex];
                        const auto &levels = local.spotShadowMipLevels[sampleIndex];
                        const auto shadowStart = std::chrono::steady_clock::now();
                        if (!passes.RenderSpotShadow(draws, sample, diagnostic)) return false;
                        shadowSeconds += std::chrono::duration<double>(std::chrono::steady_clock::now() - shadowStart).count();
                        ++gpuShadowPasses;
                        gpuShadowDraws += draws.size();
                        sample.shadowed = projection.valid && localShadowBvh.has_value();
                        if (sample.shadowed && traceWorkerTexel &&
                            std::getenv("FOREVERVIEWER_LIGHTMAP_GPU_SHADOW_COMPARE")) {
                            const auto &record = records[*traceWorkerTexel];
                            const Vec3 &receiver = sample.direct ? record.directPosition : record.position;
                            float receiverDepth = 0.0f, cpuDepth = 1.0f, gpuDepth = 1.0f;
                            int x = 0, y = 0;
                            std::uint32_t hit = InvalidIndex;
                            const bool cpuVisible = NativeSpotShadowVisible(*localShadowBvh, projection,
                                    receiver, scene, levels, InvalidIndex, &hit, &receiverDepth, &cpuDepth, &x, &y);
                            const int size = static_cast<int>(projection.shadowMapSize);
                            if (x >= 0 && y >= 0 && x < size && y < size &&
                                !passes.ReadShadowPixel(x, y, &gpuDepth, diagnostic)) return false;
                            if (cpuVisible != (receiverDepth < gpuDepth)) {
                                const auto *triangle = hit < localShadowBvh->Triangles().size()
                                        ? &localShadowBvh->Triangles()[hit] : nullptr;
                                std::fprintf(stderr, "gpu-shadow-compare light=%zu sample=%zu visible=%u/%u "
                                        "receiver=%a cpu=%a gpu=%a texel=%d,%d lightPosition=%.9g,%.9g,%.9g "
                                        "hit=%u/%u alpha=%u source=%s\n", lightIndex, sampleIndex,
                                        cpuVisible, receiverDepth < gpuDepth, receiverDepth, cpuDepth, gpuDepth,
                                        x, y, position.x, position.y, position.z,
                                        triangle ? triangle->instanceIndex : InvalidIndex,
                                        triangle ? triangle->sourceTriangleIndex : InvalidIndex,
                                        triangle && triangle->alphaTexture != nullptr, light.sourcePath.c_str());
                                if (std::getenv("FOREVERVIEWER_LIGHTMAP_GPU_SHADOW_BLAME") != nullptr && !draws.empty()) {
                                    // The first draw whose prefix gives the final depth.
                                    std::size_t low = 0u, high = draws.size() - 1u;
                                    while (low < high) {
                                        const std::size_t middle = (low + high) / 2u;
                                        const std::vector<Passes::ShadowDraw> prefix(draws.begin(),
                                                draws.begin() + static_cast<std::ptrdiff_t>(middle + 1u));
                                        float depth = 1.0f;
                                        if (!passes.RenderSpotShadow(prefix, sample, diagnostic) ||
                                            !passes.ReadShadowPixel(x, y, &depth, diagnostic)) return false;
                                        if (depth == gpuDepth) high = middle;
                                        else low = middle + 1u;
                                    }
                                    const auto &culprit = draws[low];
                                    const auto instanceIndex = culprit.casterId;
                                    const auto *instance = instanceIndex < scene.instances.size()
                                            ? &scene.instances[instanceIndex] : nullptr;
                                    std::fprintf(stderr, "gpu-shadow-blame draw=%zu/%zu instance=%u mesh=%u "
                                            "material=%s alpha=%u doubleSided=%u lod=%u\n", low, draws.size(),
                                            instanceIndex, instance ? instance->meshIndex : InvalidIndex,
                                            instance && instance->materialIndex < scene.materials.size()
                                                    ? scene.materials[instance->materialIndex].sourcePath.c_str() : "",
                                            culprit.alpha != nullptr, culprit.doubleSided, instance ? instance->lodLevel : 0u);
                                    if (instance != nullptr && instance->meshIndex < scene.meshes.size()) {
                                        // The culprit's triangles on the texel's centre ray.
                                        const float size = static_cast<float>(projection.shadowMapSize);
                                        const float scale = -(size - 2.0f) * 0.5f / size;
                                        const float translate = 0.5f / size + 0.5f;
                                        const float ndcX = ((x + 0.5f) / size - translate) / scale;
                                        const float ndcY = ((y + 0.5f) / size - translate) / scale;
                                        const float sx = 0.5f * (ndcX * (projection.rightSlope - projection.leftSlope) +
                                                projection.rightSlope + projection.leftSlope);
                                        const float sy = 0.5f * (ndcY * (projection.topSlope - projection.bottomSlope) +
                                                projection.topSlope + projection.bottomSlope);
                                        Vec3 ray{};
                                        NativeSpotRayDirection(projection.side, projection.up, projection.dov, sx, sy, &ray);
                                        const auto &mesh = scene.meshes[instance->meshIndex];
                                        for (std::size_t t = 0u; t + 2u < mesh.indices.size(); t += 3u) {
                                            const Vec3 a = TransformPoint(instance->worldTransform,
                                                    ToVec3(mesh.vertices[mesh.indices[t]].position));
                                            const Vec3 b = TransformPoint(instance->worldTransform,
                                                    ToVec3(mesh.vertices[mesh.indices[t + 1u]].position));
                                            const Vec3 c = TransformPoint(instance->worldTransform,
                                                    ToVec3(mesh.vertices[mesh.indices[t + 2u]].position));
                                            const Vec3 e1 = b - a, e2 = c - a;
                                            const Vec3 p = Cross(ray, e2);
                                            const float det = Dot(e1, p);
                                            if (std::fabs(det) < 1.0e-12f) continue;
                                            const Vec3 o = projection.position - a;
                                            const float u = Dot(o, p) / det;
                                            const Vec3 q = Cross(o, e1);
                                            const float v = Dot(ray, q) / det;
                                            const float distance = Dot(e2, q) / det;
                                            if (u < -0.01f || v < -0.01f || u + v > 1.01f || distance <= 0.0f) continue;
                                            std::fprintf(stderr, "gpu-shadow-blame triangle=%zu u=%g v=%g distance=%g "
                                                    "det=%g forward=%g a=%g,%g,%g b=%g,%g,%g c=%g,%g,%g\n", t / 3u, u, v,
                                                    distance, det, Dot(projection.dov, ray) * distance,
                                                    a.x, a.y, a.z, b.x, b.y, b.z, c.x, c.y, c.z);
                                        }
                                        std::fprintf(stderr, "gpu-shadow-blame receiver=%g,%g,%g near=%g far=%g\n",
                                                receiver.x, receiver.y, receiver.z, projection.nearZ, projection.farZ);
                                    }
                                    if (!passes.RenderSpotShadow(draws, sample, diagnostic)) return false;
                                }
                            }
                        }
                    }
                    const auto lightStart = std::chrono::steady_clock::now();
                    if (!passes.Accumulate(sample, diagnostic)) return false;
                    lightSeconds += std::chrono::duration<double>(std::chrono::steady_clock::now() - lightStart).count();
                }
                if (sampleIndex + 1u == local.samplePositions.size() && local.samplePositions.size() > 1u &&
                    !passes.FinishLight({light.color.x, light.color.y, light.color.z}, diagnostic)) {
                    return false;
                }
            }
            if (ahead.valid()) {
                const auto waitStart = std::chrono::steady_clock::now();
                ahead.get();
                prepareSeconds += std::chrono::duration<double>(std::chrono::steady_clock::now() - waitStart).count();
            }
        }
        const auto readbackStart = std::chrono::steady_clock::now();
        if (std::getenv("FV_LOAD_PROFILE") != nullptr) {
            const auto end = std::chrono::steady_clock::now();
            std::fprintf(stderr, "gpu-bake: global-pass=%.3fs gpu-local=%.3fs shadow-passes=%llu draws=%llu\n",
                    std::chrono::duration<double>(gpuStart - traceStart).count(),
                    std::chrono::duration<double>(end - gpuStart).count(),
                    static_cast<unsigned long long>(gpuShadowPasses),
                    static_cast<unsigned long long>(gpuShadowDraws));
            std::fprintf(stderr, "gpu-bake-host: geometry=%.3fs receivers-upload=%.3fs spot-bounds=%.3fs "
                    "prepare=%.3fs shadow-submit=%.3fs light-submit=%.3fs readback=%.3fs skipped-samples=%llu\n",
                    std::chrono::duration<double>(receiverPlanStart - gpuStart).count(),
                    std::chrono::duration<double>(submitStart - receiverPlanStart).count(), boundsSeconds,
                    prepareSeconds, shadowSeconds, lightSeconds,
                    std::chrono::duration<double>(end - readbackStart).count(),
                    static_cast<unsigned long long>(skippedSpotSamples));
        }
    }
    if (bakeCancelled()) {
        SetDiagnostic(diagnostic, "cancelled");
        return false;
    }
    if (accumulationCapture != nullptr) {
        std::ofstream ambientCapture(std::string(accumulationCapture) +
                                             ".ambient",
                                     std::ios::binary | std::ios::trunc);
        ambientCapture.write(reinterpret_cast<const char *>(
                                     ambientAccumulationCapture.data()),
                             static_cast<std::streamsize>(
                                     ambientAccumulationCapture.size() *
                                     sizeof(ambientAccumulationCapture[0])));
        std::ofstream directionalCapture(std::string(accumulationCapture) +
                                                 ".directional",
                                         std::ios::binary | std::ios::trunc);
        directionalCapture.write(
                reinterpret_cast<const char *>(
                        directionalAccumulationCapture.data()),
                static_cast<std::streamsize>(
                        directionalAccumulationCapture.size() *
                        sizeof(directionalAccumulationCapture[0])));
    }
    output.statistics.tracedRays = tracedRays.load();
    output.statistics.blockedRays = blockedRays.load();
    output.statistics.traceSeconds =
            std::chrono::duration<double>(std::chrono::steady_clock::now() -
                                          traceStart)
                    .count();

    if (options.passes != nullptr) {
        // The atlas is still on the GPU: dilate it there.
        if (!options.passes->Finish(options.gutterTexelCount, &output.rgbaPixels,
                                    &output.statistics.dilatedTexels, diagnostic)) {
            return false;
        }
    } else {
        DilateFourNeighbours(options.atlasSize, options.gutterTexelCount,
                             &output.rgbaPixels, &output.statistics.dilatedTexels);
    }

    std::ostringstream report;
    report << "standalone light map atlas=" << options.atlasSize
           << " samples=" << ambientCount
           << " receivers=" << output.statistics.receiverTriangles
           << " occluders=" << output.statistics.occluderTriangles
           << " covered=" << output.statistics.coveredTexels
           << " dilated=" << output.statistics.dilatedTexels
           << " rays=" << output.statistics.tracedRays
           << " blocked=" << output.statistics.blockedRays
           << " raster=" << std::fixed << std::setprecision(3)
           << output.statistics.rasterSeconds
           << "s trace=" << output.statistics.traceSeconds
           << "s shadow=" << options.shadowMapSize << "-r32f-point";
    SetDiagnostic(diagnostic, report.str());
    output.backend = "cpu";
    *result = std::move(output);
    return true;
}

bool WriteStandaloneLightMapPpm(
        const std::filesystem::path &path,
        const StandaloneLightMapBakeResult &lightMap,
        std::uint32_t atlasSize,
        std::string *error) {
    const std::size_t required = static_cast<std::size_t>(atlasSize) *
            atlasSize * 4u;
    if (atlasSize == 0u || lightMap.rgbaPixels.size() != required) {
        SetDiagnostic(error, "standalone light-map PPM dimensions are invalid");
        return false;
    }
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    if (!output) {
        SetDiagnostic(error, "standalone light-map PPM could not be opened");
        return false;
    }
    output << "P6\n" << atlasSize << ' ' << atlasSize << "\n255\n";
    for (std::uint32_t row = 0u; row < atlasSize; ++row) {
        const std::uint32_t sourceY = atlasSize - row - 1u;
        for (std::uint32_t x = 0u; x < atlasSize; ++x) {
            const std::size_t source =
                    (static_cast<std::size_t>(sourceY) * atlasSize + x) * 4u;
            output.put(static_cast<char>(lightMap.rgbaPixels[source + 0u]));
            output.put(static_cast<char>(lightMap.rgbaPixels[source + 1u]));
            output.put(static_cast<char>(lightMap.rgbaPixels[source + 2u]));
        }
    }
    if (!output.good()) {
        SetDiagnostic(error, "standalone light-map PPM write failed");
        return false;
    }
    return true;
}

} // namespace foreverviewer
