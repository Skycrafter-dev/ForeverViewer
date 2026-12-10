#include <map>
#include "app/viewer/draw/world_vertex_layout.h"
#include "app/viewer/installed_user_content.h"
#include "app/viewer/lighting/local_lights.h"
#include "app/viewer/load_parallel.h"
#include "app/viewer/mood_image_binding.h"
#include "app/viewer/native_bay_interior.h"
#include "app/viewer/native_packed_geometry.h"
#include "app/viewer/native_shadow_caster_scene.h"
#include "app/viewer/native_tunnel_reflection.h"
#include "app/viewer/native_visual_projection.h"
#include "app/viewer/native_world_local_prelight.h"
#include "app/viewer/native_world_prelight.h"
#include "app/viewer/native_world_split_prelight.h"
#include "app/viewer/native_world_vertex_octree.h"
#include "app/viewer/render_diagnostics.h"
#include "app/viewer/renderer.h"
#include "app/viewer/renderer_internals.h"
#include "app/viewer/renderer_shared.h"
#include "app/viewer/scene/installed_assets.h"
#include "app/viewer/standalone_lightmap_baker.h"
#include "app/viewer/world_light_binding.h"
#include "app/vk/load_profile.h"
#include "engine/physics/geometry/geometry_helpers.h"
#include "format/materials/dds_image.h"
#include "format/materials/tga_image.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <mutex>
#include <utility>

namespace foreverviewer {

namespace sandbox = forevervalidator::experimental;

bool Renderer::BuildWorldVertexPrelight(
    const assets::Provider &files,
    const assets::GameFile &moodDirectory,
    const std::vector<GameSkinImageRemap> &imageRemaps,
    std::uint32_t shaderQuality, float moodTime, std::string *error) {
    LoadMarks marks("prelight");
    geometry_.worldVertexPrelightOffsets.assign(scene_->instances.size(),
                                       std::numeric_limits<std::size_t>::max());
    worldPacked_.instances.assign(scene_->instances.size(), false);
    geometry_.worldIdentityPackedInstances.assign(scene_->instances.size(), false);
    const auto packedGroups = NativeVpackerPackedPrelightGroups(*scene_);
    auto packedSprites = BuildNativePackedSpriteCenters(*scene_, packedGroups);
    worldPacked_.spriteCenters = std::move(packedSprites.positions);
    worldPacked_.spriteOffsets = std::move(packedSprites.instanceOffsets);
    auto packedPositions = BuildNativePackedVisualPositions(*scene_, packedGroups);
    worldPacked_.positionOffsets = std::move(packedPositions.instanceOffsets);
    worldPacked_.positionFrames = std::move(packedPositions.instanceFrames);
    worldPacked_.positionBoxes.assign(scene_->instances.size(), {});
    for (std::size_t index = 0u; index < scene_->instances.size(); ++index) {
        const std::size_t first = worldPacked_.positionOffsets[index];
        const auto meshIndex = scene_->instances[index].meshIndex;
        if (first == NativePackedWorldPositions::Missing || meshIndex >= scene_->meshes.size()) continue;
        const std::size_t end = std::min(packedPositions.positions.size(),
                                         first + scene_->meshes[meshIndex].vertices.size());
        if (end <= first) continue;
        std::array<float, 3> low{}, high{};
        low.fill(std::numeric_limits<float>::max());
        high.fill(std::numeric_limits<float>::lowest());
        for (std::size_t vertex = first; vertex < end; ++vertex) {
            for (int axis = 0; axis < 3; ++axis) {
                low[axis] = std::min(low[axis], packedPositions.positions[vertex][axis]);
                high[axis] = std::max(high[axis], packedPositions.positions[vertex][axis]);
            }
        }
        auto &box = worldPacked_.positionBoxes[index];
        for (int axis = 0; axis < 3; ++axis) {
            box[axis] = 0.5f * (low[axis] + high[axis]);
            box[4 + axis] = 0.5f * (high[axis] - low[axis]) +
                    1.0e-6f * (std::fabs(low[axis]) + std::fabs(high[axis])) + 1.0e-7f;
        }
        box[7] = std::isfinite(box[4] + box[5] + box[6]) ? 1.0f : 0.0f;
    }
    gpu_->DestroyBuffer(worldPacked_.positionBuffer);
    worldPacked_.positionBuffer = 0u;
    gpu_->DestroyBuffer(worldPacked_.normalBuffer);
    worldPacked_.normalBuffer = 0u;
    gpu_->DestroyBuffer(worldPacked_.tangentBuffer);
    worldPacked_.tangentBuffer = 0u;
    gpu_->DestroyBuffer(worldPacked_.binormalBuffer);
    worldPacked_.binormalBuffer = 0u;
    if (!packedPositions.positions.empty() && packedPositions.tangents.size() == packedPositions.positions.size() &&
            packedPositions.binormals.size() == packedPositions.positions.size()) {
        worldPacked_.tangentBuffer = gpu_->CreateBuffer(
                packedPositions.tangents.size() * sizeof(packedPositions.tangents[0]),
                VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, vk::MemoryUse::Device, packedPositions.tangents.data());
        worldPacked_.binormalBuffer = gpu_->CreateBuffer(
                packedPositions.binormals.size() * sizeof(packedPositions.binormals[0]),
                VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, vk::MemoryUse::Device, packedPositions.binormals.data());
    }
    if (!packedPositions.positions.empty() && packedPositions.normals.size() == packedPositions.positions.size())
        worldPacked_.normalBuffer = gpu_->CreateBuffer(
                packedPositions.normals.size() * sizeof(packedPositions.normals[0]),
                VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, vk::MemoryUse::Device, packedPositions.normals.data());
    if (!packedPositions.positions.empty()) {
        worldPacked_.positionBuffer = gpu_->CreateBuffer(
                packedPositions.positions.size() * sizeof(packedPositions.positions[0]),
                VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, vk::MemoryUse::Device,
                packedPositions.positions.data());
    }
    std::vector<const NativeVpackerPackedPrelightGroup *> packedPrelightGroups(
            scene_->instances.size(), nullptr);
    for (const auto &group : packedGroups) {
        for (const auto index : group.sourceInstanceIndices) {
            if (index >= scene_->instances.size()) continue;
            worldPacked_.instances[index] = true;
            geometry_.worldIdentityPackedInstances[index] = group.packingMode == 0u;
        }
        // Mode 2 uses a plane-relative merge transform. Only mode 0's
        // identity TreePacked and complete source split ranges are handled.
        if (!NativePackedPrelightGroupComplete(*scene_, group)) continue;
        for (const auto index : group.sourceInstanceIndices)
            packedPrelightGroups[index] = &group;
    }
    marks.Next("packed groups");
    geometry_.tunnelPackedNormalOffsets.assign(scene_->instances.size(), NativePackedWorldPositions::Missing);
    std::vector<std::uint32_t> tunnelNormals;
    for (std::size_t index = 0; index < scene_->instances.size(); ++index) {
        const auto &instance = scene_->instances[index];
        if (!geometry_.worldIdentityPackedInstances[index] ||
            worldPacked_.positionOffsets[index] == NativePackedWorldPositions::Missing ||
            instance.materialIndex >= materials_.nativeTunnelReflection.size() ||
            !materials_.nativeTunnelReflection[instance.materialIndex]) continue;
        const auto world = NativeVisualWorldPose(ToMatrix(instance.worldTransform));
        const auto first = tunnelNormals.size();
        bool complete = true;
        for (const auto &vertex : scene_->meshes[instance.meshIndex].vertices) {
            const auto packed = NativeTunnelPackedNormal(
                    {vertex.normal.x, vertex.normal.y, vertex.normal.z}, world);
            if (!packed) { complete = false; break; }
            tunnelNormals.push_back(*packed);
        }
        if (complete) geometry_.tunnelPackedNormalOffsets[index] = first;
        else tunnelNormals.resize(first);
    }
    gpu_->DestroyBuffer(geometry_.tunnelPackedNormalBuffer);
    geometry_.tunnelPackedNormalBuffer = 0u;
    if (!tunnelNormals.empty()) {
        geometry_.tunnelPackedNormalBuffer = gpu_->CreateBuffer(
                tunnelNormals.size() * sizeof(tunnelNormals[0]),
                VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, vk::MemoryUse::Device,
                tunnelNormals.data());
    }
    marks.Next("tunnel normals");
    mipPacked_.worldMipRefreshCells = BuildNativeVpackerMipRefreshCells(*scene_);
    marks.Next("mip refresh cells");
    worldPlaneCullScene_ = BuildNativeVpackerWorldPlaneCullScene(*scene_);
    marks.Next("plane cull scene");
    worldShadowPhysicalSources_ = worldPlaneCullScene_
            ? BuildNativeShadowPhysicalSources(*worldPlaneCullScene_)
            : std::vector<std::optional<NativeShadowPhysicalSource>>{};
    worldOutsideOnlySources_ = worldPlaneCullScene_
            ? NativeWorldOutsideOnlySources(*worldPlaneCullScene_) : std::vector<std::uint8_t>{};
    worldBaseFrameCache_ = {};
    mipPacked_.worldMipRuntime = worldPlaneCullScene_
            ? BuildNativeVpackerWorldMipRuntime(*scene_, worldPlaneCullScene_->grid, mipPacked_.worldMipRefreshCells)
            : std::nullopt;
    if (RenderDiagnostics::Get().traceWorldPrelight) {
        std::fprintf(stderr,
                "world-prelight cells=%zu supported=%zu collection-mode=%u shader-quality=%u\n",
                mipPacked_.worldMipRefreshCells.size(),
                static_cast<std::size_t>(std::count_if(
                        mipPacked_.worldMipRefreshCells.begin(), mipPacked_.worldMipRefreshCells.end(),
                        [](const auto &cell) { return cell.supported; })),
                scene_->collectionPrelightMode, shaderQuality);
    }
    // SetCreateParams selects quality 2 only for mode 1 on a PC3 device.
    // Quality 1 folds authored COLOR1 into the CPU stream instead. Mode 2
    // (packer +0xf8 bit 0x10 kept) bakes the same stream and adds the
    // directional lights to it, while its prelight is active.
    marks.Next("shadow sources+mip runtime");
    // The game's programs read the stream of every object whose shader was
    // reloaded prelit (ShaderPreLit_GetCopy); the hand-written modes, theirs.
    const bool gamePrograms = true;
    const bool directionalPrelight = scene_->collectionPrelightMode == 2u;
    if (shaderQuality < 3u || (scene_->collectionPrelightMode != 1u &&
            !(gamePrograms && directionalPrelight && NativeWorldPrelightActive(*scene_, shaderQuality, moodTime))))
        return true;
    // The mood's directional light (its color, double-sided color and the
    // direction to it, -GetLine(2)).
    const std::array<float, 3> sunRgb{mood_.sunColor[0], mood_.sunColor[1], mood_.sunColor[2]};
    const std::array<float, 3> sunDoubleSidedRgb{mood_.doubleSidedLightColor[0], mood_.doubleSidedLightColor[1],
                                                 mood_.doubleSidedLightColor[2]};
    const std::array<float, 3> toSun{mood_.sunDirection[0], mood_.sunDirection[1], mood_.sunDirection[2]};
    const auto lightTree = BuildNativeVpackerLightTree(*scene_, mood_.isNight);
    if (!lightTree) return true;
    const auto instanceCells = NativeVpackerPrelightInstanceCells(*scene_, mipPacked_.worldMipRefreshCells);
    const std::array<float, 3u> finestCellHalf{{
            ((scene_->vpackerBoundsMax.x - scene_->vpackerBoundsMin.x) * 0.5f) /
                    static_cast<float>(1u << scene_->vpackerLevelX),
            ((scene_->vpackerBoundsMax.y - scene_->vpackerBoundsMin.y) * 0.5f) /
                    static_cast<float>(1u << scene_->vpackerLevelY),
            ((scene_->vpackerBoundsMax.z - scene_->vpackerBoundsMin.z) * 0.5f) /
                    static_cast<float>(1u << scene_->vpackerLevelZ)}};
    std::vector<NativeWorldLightGatherResult> cellLights(mipPacked_.worldMipRefreshCells.size());
    for (std::size_t index = 0u; index < mipPacked_.worldMipRefreshCells.size(); ++index) {
        const auto &cell = mipPacked_.worldMipRefreshCells[index];
        // PrecalcLighting (0x562200) always shades the overflow cell, but
        // gathers its local lights only when the mood's create flag is set.
        if (!cell.supported ||
            (cell.key[0] == 1u && !mood_.ambientSettings.lightOutsideVpacker)) continue;
        cellLights[index] = NativeGatherWorldLights(*lightTree,
                {{cell.center[0], cell.center[1], cell.center[2],
                  cell.halfExtents[0], cell.halfExtents[1], cell.halfExtents[2]}}, 1u);
    }
    const auto *ambient = scene_->ambient ? &*scene_->ambient : nullptr;
    const std::array<float, 3> runtimeAmbient{mood_.ambientColor[0], mood_.ambientColor[1], mood_.ambientColor[2]};
    const auto readImage = [&](const std::string &path,
                               std::vector<unsigned char> *bytes) {
        const auto installed = InstalledPath(files, path);
        const auto resolved =
            ResolveMoodImagePath(path, installed, moodDirectory, imageRemaps, false);
        if (ReadFileBytes(resolved, bytes))
            return true;
        const std::string collection = path.substr(0u, path.find('\\'));
        return ExtractInstalledPackFile(files, collection.c_str(),
                                        path.c_str(), bytes);
    };
    std::optional<NativePrelightCubeMipChains> cube;
    std::optional<TgaFormat::RgbaImage> gradient;
    std::vector<unsigned char> bytes;
    if (ambient && !ambient->cubeImagePath.empty()) {
        if (readImage(ambient->cubeImagePath, &bytes))
            cube = DdsFormat::DecodeRgbaCubeMipChains(bytes.data(), bytes.size());
        if (!cube) {
            if (error)
                *error = "native prelight cube could not be decoded: " +
                         ambient->cubeImagePath;
            return false;
        }
    }
    if (ambient && !ambient->gradientImagePath.empty()) {
        bytes.clear();
        if (readImage(ambient->gradientImagePath, &bytes))
            gradient = DdsFormat::DecodeRgba(bytes.data(), bytes.size());
        if (!gradient) {
            if (error)
                *error = "native prelight gradient could not be decoded: " +
                         ambient->gradientImagePath;
            return false;
        }
    }
    // Instances are shaded in parallel, each into its own colors; their
    // streams are then laid out in instance order as before.
    marks.Next("lights+images");
    std::vector<std::vector<std::uint32_t>> instanceColors(scene_->instances.size());
    std::vector<std::uint8_t> instanceShaded(scene_->instances.size(), 0u);
    std::vector<std::optional<NativeWorldVertexOctree>> vertexOctrees(scene_->meshes.size());
    std::vector<std::once_flag> vertexOctreesBuilt(scene_->meshes.size());
    // FOREVERVIEWER_TRACE_PRELIGHT_SKIP (diagnostic): the prelit programs'
    // instances left without a stream, by the test that left them.
    static const bool traceSkips = CACHED_GETENV("FOREVERVIEWER_TRACE_PRELIGHT_SKIP") != nullptr;
    std::mutex skipMutex;
    std::map<std::pair<int, std::string>, int> skips;
    const auto skipReason = [&](int reason, std::size_t index) {
        if (!traceSkips) return;
        const auto &instance = scene_->instances[index];
        if (instance.materialIndex >= materials_.authoredWorldPrelit.size() ||
                !materials_.authoredWorldPrelit[instance.materialIndex]) return;
        std::lock_guard<std::mutex> lock(skipMutex);
        ++skips[{reason, scene_->materials[instance.materialIndex].sourcePath}];
    };
    LoadParallelFor(scene_->instances.size(), 16u, [&](std::size_t index) {
        const auto &instance = scene_->instances[index];
        const auto *packedGroup = packedPrelightGroups[index];
        const bool prelitProgram = gamePrograms && instance.materialIndex < materials_.authoredWorldPrelit.size() &&
                materials_.authoredWorldPrelit[instance.materialIndex];
        // Moving trees (CFuncTree) keep the dynamic vertex-light program:
        // vertex color x (ambient + sun N.L), never a prelight stream.
        if (instance.dynamicVehicle || instance.dynamicCloud || instance.funcTreeAnimation ||
            instance.meshIndex >= scene_->meshes.size() ||
            instance.materialIndex >= materials_.modes.size() ||
            (!prelitProgram && (materials_.modes[instance.materialIndex] < 13 ||
              materials_.modes[instance.materialIndex] > 15) &&
             materials_.modes[instance.materialIndex] != 10 &&
             materials_.modes[instance.materialIndex] != 11 &&
             materials_.modes[instance.materialIndex] != 16 &&
             materials_.modes[instance.materialIndex] != 34 &&
             materials_.modes[instance.materialIndex] != 17 &&
             materials_.modes[instance.materialIndex] != 18 &&
             materials_.modes[instance.materialIndex] != 19 &&
             materials_.modes[instance.materialIndex] != 24 &&
             materials_.modes[instance.materialIndex] != 25 &&
             materials_.modes[instance.materialIndex] != 29 &&
             materials_.modes[instance.materialIndex] != 31 &&
             materials_.modes[instance.materialIndex] != 32 &&
             materials_.modes[instance.materialIndex] != 38 &&
             materials_.modes[instance.materialIndex] != 41 &&
             materials_.modes[instance.materialIndex] != 42 &&
             materials_.modes[instance.materialIndex] != 46 &&
             materials_.modes[instance.materialIndex] != 48) ||
            (worldPacked_.instances[index] && !packedGroup && !prelitProgram) ||
            (instanceCells[index] >= mipPacked_.worldMipRefreshCells.size() && !prelitProgram))
            { skipReason(1, index); return; }
        const auto &transform = instance.worldTransform;
        const auto &mesh = scene_->meshes[instance.meshIndex];
        const auto &material = scene_->materials[instance.materialIndex];
        if (!prelitProgram && (materials_.modes[instance.materialIndex] == 31 ||
             materials_.modes[instance.materialIndex] == 32) &&
            !NativeBayProgramPairMatches(material.shaderPasses,
                    materials_.modes[instance.materialIndex]))
            { skipReason(2, index); return; }
        // Mode-0 TDiff uses the same merged prelight stream as other PC3
        // diffuse shaders. Faded variants still need their alpha witness.
        if (!prelitProgram && materials_.modes[instance.materialIndex] == 16 &&
            material.shaderTransTreeMipEnabled)
            { skipReason(3, index); return; }
        if (!prelitProgram && (materials_.modes[instance.materialIndex] == 18 ||
             materials_.modes[instance.materialIndex] == 24 ||
             materials_.modes[instance.materialIndex] == 25 ||
             materials_.modes[instance.materialIndex] == 46 ||
             materials_.modes[instance.materialIndex] == 48) &&
            material.shaderTransTreeMipEnabled)
            { skipReason(4, index); return; }
        // TDiffG_SelfI CSpecL's vertex program reads the same streams.
        if (!prelitProgram && materials_.modes[instance.materialIndex] == 13 && material.shaderPath !=
                    "Techno\\Media\\Shader\\TDiffG PX2 CSpecL PC3.Shader.Gbx" &&
            !materials_.selfIllumCSpecL[instance.materialIndex])
            { skipReason(5, index); return; }
        if (!prelitProgram && packedGroup && materials_.modes[instance.materialIndex] == 38 &&
            !NativeWorldPackedNormYPrelightShader(material))
            { skipReason(6, index); return; }
        const bool twoSided = materials_.modes[instance.materialIndex] == 17 &&
                NativeWorldTwoSidedDiffusePrelightShader(material);
        // NoDot ignores the material's fade request because its source does
        // not declare TransTreeMip. Ordinary faded shaders remain separate.
        if (!prelitProgram && materials_.modes[instance.materialIndex] == 17 &&
            !twoSided &&
            (material.shaderTransTreeMipEnabled || material.shaderPath !=
                    "Techno\\Media\\Shader\\TDiff PX2 Trans PC3.Shader.Gbx"))
            { skipReason(7, index); return; }
        const auto ambientNormal = NativeWorldVertexPrelightUsesNormal(material);
        if (twoSided && !ambientNormal.has_value()) return;
        // The image path is controlled by SMaterial's authored normal bit,
        // not by NormY or the presence of a visual normal declaration.
        const bool useNormals = (material.genericMaterialFlags & 4u) != 0u;
        if (!mesh.boundsCenter || !mesh.boundsHalfExtents ||
            !NativeWorldCanVertexPrelight(mesh, material) ||
            (!useNormals && !twoSided))
            { skipReason(8, index); return; }
        const bool usesAmbient = NativeWorldVertexPrelightUsesAmbient(material);
        // Mode 1 on PC3 clears packer +0xf8 bit 0x10, so neither the
        // non-normal nor the no-image path adds directional RGB on the CPU.
        if (usesAmbient && !ambient)
            { skipReason(9, index); return; }
        GmIso4 world;
        world.rotation.basisX = {transform.basisX.x, transform.basisX.y,
                                 transform.basisX.z};
        world.rotation.basisY = {transform.basisY.x, transform.basisY.y,
                                 transform.basisY.z};
        world.rotation.basisZ = {transform.basisZ.x, transform.basisZ.y,
                                 transform.basisZ.z};
        world.translation = {transform.translation.x, transform.translation.y,
                             transform.translation.z};
        GmIso4 inverse;
        GmIso4 identity;
        identity.SetIdentity();
        const bool identityTransform = packedGroup ||
                world.IsNearlyEqual(identity) != 0u;
        if (identityTransform) inverse.SetIdentity();
        else inverse.SetInverse(world);
        std::array<float, 6u> visualBounds{{
                mesh.boundsCenter->x, mesh.boundsCenter->y, mesh.boundsCenter->z,
                mesh.boundsHalfExtents->x, mesh.boundsHalfExtents->y, mesh.boundsHalfExtents->z}};
        std::array<float, 6u> splitBounds{};
        if (packedGroup) {
            GmBoxAligned sourceBox;
            sourceBox.center = {mesh.boundsCenter->x, mesh.boundsCenter->y,
                                mesh.boundsCenter->z};
            sourceBox.halfExtents = {mesh.boundsHalfExtents->x,
                                     mesh.boundsHalfExtents->y,
                                     mesh.boundsHalfExtents->z};
            GmBoxAligned splitBox;
            splitBox.SetMult(sourceBox, world);
            splitBounds = {{splitBox.center.x, splitBox.center.y, splitBox.center.z,
                            splitBox.halfExtents.x, splitBox.halfExtents.y,
                            splitBox.halfExtents.z}};
            visualBounds = {{packedGroup->center[0], packedGroup->center[1],
                             packedGroup->center[2], packedGroup->halfExtents[0],
                             packedGroup->halfExtents[1], packedGroup->halfExtents[2]}};
        }
        // (A prelit program's object without a cell of its own: no cell's
        // gathered lights.)
        static const NativeWorldLightGatherResult noLights{};
        const auto &gathered = instanceCells[index] < cellLights.size() ? cellLights[instanceCells[index]] : noLights;
        const NativeWorldVertexOctree *vertexOctree = nullptr;
        bool authoredSplitTraversal = false;
        if (!packedGroup && !gathered.spots.empty()) {
            if (!mesh.nativeVertexPrelightSplitCount) return;
            if (!NativeWorldPrelightUsesDirectSpotTraversal(mesh.vertices.size(),
                    *mesh.nativeVertexPrelightSplitCount,
                    {{mesh.boundsHalfExtents->x, mesh.boundsHalfExtents->y,
                      mesh.boundsHalfExtents->z}}, finestCellHalf)) {
                if (*mesh.nativeVertexPrelightSplitCount > 1u) {
                    // The classic archive parser rejects referenced streams.
                    // Native wrapping gives these visuals an octree-free stream;
                    // more than one authored split prevents octree construction.
                    if (mesh.nativeVisualSplits.size() != *mesh.nativeVertexPrelightSplitCount ||
                        !NativeWorldPrelightSplitRangesValid(mesh.vertices.size(), mesh.nativeVisualSplits)) return;
                    authoredSplitTraversal = true;
                } else {
                    auto &cached = vertexOctrees[instance.meshIndex];
                    std::call_once(vertexOctreesBuilt[instance.meshIndex], [&] {
                        std::vector<std::array<float, 3u>> positions;
                        positions.reserve(mesh.vertices.size());
                        for (const auto &vertex : mesh.vertices)
                            positions.push_back({{vertex.position.x, vertex.position.y,
                                                  vertex.position.z}});
                        cached.emplace();
                        cached->Build(positions);
                    });
                    vertexOctree = &*cached;
                }
            }
        }
        std::vector<std::vector<std::uint32_t>> vertexSpotLights;
        const bool selectSpotVertices = vertexOctree || authoredSplitTraversal;
        if (selectSpotVertices) vertexSpotLights.resize(mesh.vertices.size());
        std::vector<NativeWorldLocalPrelightLight> ballLights, spotLights;
        const auto appendLight = [&](std::uint32_t lightIndex, bool spot) {
            const auto &light = scene_->lights[lightIndex];
            GmVec3 position{light.position.x, light.position.y, light.position.z};
            if (!identityTransform) position = GmMath::TransformPoint(inverse, position);
            // AddLight copies and negates GetLine(2); it does not normalize
            // the stored direction as the runtime projector path does.
            const auto &forward = light.worldTransform.basisZ;
            GmVec3 direction{-forward.x, -forward.y, -forward.z};
            if (!identityTransform)
                direction = GmMath::TransformDirection(inverse.rotation, direction);
            const std::array<float, 6u> bounds = spot
                    ? NativeWorldSpotRegistrationBounds(
                            {{position.x, position.y, position.z}},
                            {{-direction.x, -direction.y, -direction.z}},
                            light.outerCosine, light.radius)
                    : std::array<float, 6u>{{position.x, position.y, position.z,
                                             light.radius, light.radius, light.radius}};
            NativeWorldVertexOctreeQuery spotVertices;
            if (spot && vertexOctree) {
                // Native bypasses the visual AABB once its position stream has
                // an octree. Query leaves are broad-phase candidates, not a
                // replacement per-vertex box test.
                spotVertices = vertexOctree->Query(bounds);
                if (!spotVertices.allIncluded && spotVertices.indices.empty()) return;
            } else if (!NativeWorldLightBoundsIntersect(visualBounds, bounds)) return;
            if (spot && authoredSplitTraversal) {
                spotVertices.indices = NativeWorldPrelightSplitSpotVertices(
                        mesh.vertices.size(), mesh.nativeVisualSplits, bounds);
                if (spotVertices.indices.empty()) return;
            }
            // SetMerge creates one split per source visual and no octree.
            // Above 200 vertices the native spot loop visits only intersecting
            // split ranges, even when the complete merged bounds intersect.
            if (spot && packedGroup && packedGroup->vertexCount > 200u &&
                !NativeWorldLightBoundsIntersect(splitBounds, bounds)) return;
            NativeWorldLocalPrelightLight local;
            local.position = {position.x, position.y, position.z};
            local.inverseForward = {direction.x, direction.y, direction.z};
            local.color = {light.color.x, light.color.y, light.color.z};
            local.ambientColor = {light.ambientColor.x, light.ambientColor.y,
                                  light.ambientColor.z};
            local.baseColor = {light.baseColor.x, light.baseColor.y, light.baseColor.z};
            local.intensity = light.intensity;
            local.radius = light.radius;
            local.attenuationFlags = light.attenuationFlags;
            local.attenuationLinear = light.attenuationLinear;
            local.attenuationQuadratic = light.attenuationQuadratic;
            local.innerCosine = light.innerCosine;
            local.outerCosine = light.outerCosine;
            local.falloff = light.falloff;
            if (spot && selectSpotVertices) {
                const auto spotIndex = static_cast<std::uint32_t>(spotLights.size());
                if (spotVertices.allIncluded) {
                    for (auto &lights : vertexSpotLights) lights.push_back(spotIndex);
                } else {
                    for (const auto vertex : spotVertices.indices)
                        vertexSpotLights[vertex].push_back(spotIndex);
                }
            }
            (spot ? spotLights : ballLights).push_back(local);
        };
        for (const auto light : gathered.balls) appendLight(light, false);
        for (const auto light : gathered.spots) appendLight(light, true);
        instanceShaded[index] = 1u;
        instanceColors[index].reserve(mesh.vertices.size());
        for (std::size_t vertexIndex = 0u; vertexIndex < mesh.vertices.size(); ++vertexIndex) {
            const auto &vertex = mesh.vertices[vertexIndex];
            const float worldY = transform.basisX.y * vertex.position.x +
                                 transform.basisY.y * vertex.position.y +
                                 transform.basisZ.y * vertex.position.z +
                                 transform.translation.y;
            NativeWorldLocalPrelight prelight{{{0.0f, 0.0f, 0.0f}}, 1.0f};
            if (usesAmbient) {
                // NoDot follows the original shader's effective requirement,
                // independently of its compiled vertex inputs. Preserve the
                // existing normal contracts for the other qualified paths.
                GmVec3 ambientDirection{0.0f, 1.0f, 0.0f};
                if (useNormals && (twoSided ? *ambientNormal : materials_.modes[instance.materialIndex] != 38)) {
                    ambientDirection = GmMath::TransformDirection(world.rotation,
                            {vertex.normal.x, vertex.normal.y, vertex.normal.z});
                }
                prelight.rgb = NativeSampleWorldAmbientPrelight(
                    cube ? &*cube : nullptr, gradient ? &*gradient : nullptr,
                    worldY, ambient->heightMin, ambient->heightMax,
                    runtimeAmbient,
                    {{ambientDirection.x, ambientDirection.y,
                      ambientDirection.z}}, useNormals).rgb;
            }
            if (directionalPrelight) {
                if (useNormals) {
                    // PrecalcLighting 00561313: N.L of the visual's own
                    // normal with the light's world direction, never below 0.
                    const float lit = std::max(0.0f, vertex.normal.x * toSun[0] + vertex.normal.y * toSun[1] +
                                                             vertex.normal.z * toSun[2]);
                    for (int c = 0; c < 3; ++c) prelight.rgb[c] += lit * sunRgb[c];
                } else {
                    // The constant (no-normal) ambient takes the light's
                    // double-sided color, saturated.
                    for (int c = 0; c < 3; ++c)
                        prelight.rgb[c] = std::clamp(prelight.rgb[c] + sunDoubleSidedRgb[c], 0.0f, 1.0f);
                }
            }
            NativeWorldPrelightVertex input{
                {vertex.position.x, vertex.position.y, vertex.position.z},
                {vertex.normal.x, vertex.normal.y, vertex.normal.z}};
            if (packedGroup) {
                const auto position = GmMath::TransformPoint(world,
                        {vertex.position.x, vertex.position.y, vertex.position.z});
                const auto normal = GmMath::TransformDirection(world.rotation,
                        {vertex.normal.x, vertex.normal.y, vertex.normal.z});
                input.position = {{position.x, position.y, position.z}};
                input.normal = {{normal.x, normal.y, normal.z}};
            }
            // The native packer uses every interacting ball, then every spot.
            // Runtime projector selection's per-type cap is not a prelight cap.
            for (const auto &light : ballLights)
                NativeAddWorldBallPrelight(light, input, useNormals, &prelight);
            if (selectSpotVertices) {
                for (const auto light : vertexSpotLights[vertexIndex])
                    NativeAddWorldSpotPrelight(spotLights[light], input, useNormals, &prelight);
            } else {
                for (const auto &light : spotLights)
                    NativeAddWorldSpotPrelight(light, input, useNormals, &prelight);
            }
            instanceColors[index].push_back(NativePackWorldPrelight(
                prelight.rgb, prelight.alpha, material.genericMaterialValues[6]));
        }
    });
    for (const auto &[key, count] : skips)
        std::fprintf(stderr, "prelight-skip reason=%d count=%d material=%s\n", key.first, count, key.second.c_str());
    std::vector<std::uint32_t> colors;
    for (std::size_t index = 0u; index < scene_->instances.size(); ++index) {
        if (!instanceShaded[index]) continue;
        geometry_.worldVertexPrelightOffsets[index] = colors.size() * sizeof(colors[0]);
        colors.insert(colors.end(), instanceColors[index].begin(), instanceColors[index].end());
    }
    if (!colors.empty()) {
        geometry_.worldVertexPrelightBuffer = gpu_->CreateBuffer(
                colors.size() * sizeof(colors[0]), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                vk::MemoryUse::Device, colors.data());
    }
    return true;
}

void Renderer::BuildStaticLightInteractions() {
    staticLightInteractions_.clear();
    staticLightInteractions_.resize(scene_->instances.size());
    // Each instance's candidates are its own: instances run in parallel.
    LoadParallelFor(scene_->instances.size(), 64u, [&](std::size_t instanceIndex) {
        const auto &instance = scene_->instances[instanceIndex];
        if (instance.dynamicVehicle || instance.dynamicCloud ||
            instance.meshIndex >= scene_->meshes.size()) {
            return;
        }
        auto &cache = staticLightInteractions_[instanceIndex];
        cache.valid = true;
        const auto &mesh = scene_->meshes[instance.meshIndex];
        const glm::mat4 model = ToMatrix(instance.worldTransform);
        const glm::vec3 localCenter{
                (mesh.boundsMin.x + mesh.boundsMax.x) * 0.5f,
                (mesh.boundsMin.y + mesh.boundsMax.y) * 0.5f,
                (mesh.boundsMin.z + mesh.boundsMax.z) * 0.5f};
        const glm::vec3 worldCenter = glm::vec3(
                model * glm::vec4(localCenter, 1.0f));
        const glm::vec3 localHalfExtent{
                (mesh.boundsMax.x - mesh.boundsMin.x) * 0.5f,
                (mesh.boundsMax.y - mesh.boundsMin.y) * 0.5f,
                (mesh.boundsMax.z - mesh.boundsMin.z) * 0.5f};
        const glm::mat3 corpusRotation(model);
        const glm::vec3 corpusWorldHalf =
                glm::mat3(glm::abs(corpusRotation[0]),
                          glm::abs(corpusRotation[1]),
                          glm::abs(corpusRotation[2])) * localHalfExtent;
        for (unsigned axis = 0u; axis < 3u; ++axis) {
            cache.boundsCenter[axis] = worldCenter[axis];
            cache.boundsHalfExtent[axis] = corpusWorldHalf[axis];
        }
        const float corpusRadius = glm::length(localHalfExtent);
        for (std::size_t lightIndex = 0u;
             lightIndex < scene_->lights.size(); ++lightIndex) {
            const auto &light = scene_->lights[lightIndex];
            const float lightRadius = light.radius;
            if (light.dynamicVehicle || (light.nightOnly && !mood_.isNight) ||
                (light.flags & 1u) == 0u || !(lightRadius > 0.0f) ||
                !(light.interactionBoundsRadius > 0.0f)) {
                continue;
            }
            const glm::vec3 lightPosition{
                    light.position.x, light.position.y, light.position.z};
            const glm::vec3 centerDelta = glm::abs(
                    lightPosition - worldCenter);
            if (glm::any(glm::greaterThan(
                        centerDelta,
                        corpusWorldHalf + glm::vec3(lightRadius)))) {
                continue;
            }
            const float centerDistance = glm::length(
                    lightPosition - worldCenter);
            bool intersects = centerDistance < lightRadius + corpusRadius;
            if (intersects && light.type ==
                        sandbox::PhysicsSandboxRenderLightType::Spot) {
                intersects = NativeSphereIntersectsSpotCapCone(
                        light, worldCenter, corpusRadius);
            }
            const bool spotMiss = light.type ==
                            sandbox::PhysicsSandboxRenderLightType::Spot &&
                    !intersects;
            auto &candidates = light.type ==
                            sandbox::PhysicsSandboxRenderLightType::Spot
                    ? cache.spot : cache.point;
            candidates.push_back({
                    static_cast<std::uint32_t>(lightIndex),
                    spotMiss ? std::numeric_limits<float>::max()
                             : centerDistance / lightRadius,
                    1.0f, intersects});
            cache.hasMipBindings |= !light.mipBindings.empty();
        }
        cache.pointBroadphaseCount = cache.point.size();
        cache.spotBroadphaseCount = cache.spot.size();
        const auto sortAndFade = [&](auto *candidates) {
            std::stable_sort(candidates->begin(), candidates->end(),
                             [](const auto &lhs, const auto &rhs) {
                                 return lhs.score < rhs.score;
                             });
            if (cache.hasMipBindings) return;
            const std::size_t intersectingCount = static_cast<std::size_t>(
                    std::count_if(candidates->begin(), candidates->end(),
                                  [](const auto &candidate) {
                                      return candidate.intersects;
                                  }));
            const std::size_t selectedCount = std::min<std::size_t>(
                    8u, intersectingCount);
            for (std::size_t index = 1u;
                 index < selectedCount && index + 1u < candidates->size();
                 ++index) {
                const float range = (*candidates)[index + 1u].score -
                        (*candidates)[index - 1u].score;
                (*candidates)[index].weight = range <= 1e-5f ? 0.0f :
                        ((*candidates)[index + 1u].score -
                         (*candidates)[index].score) / range;
            }
            candidates->resize(selectedCount);
        };
        sortAndFade(&cache.point);
        sortAndFade(&cache.spot);
    });
}

void Renderer::DestroyPackedDrawGroups() {
    for (auto *buffer : {&packedDraws_.vertexBuffer, &packedDraws_.indexBuffer, &packedDraws_.prelightBuffer,
                         &packedDraws_.lightUvBuffer}) {
        if (*buffer != 0u) gpu_->DestroyBuffer(*buffer);
        *buffer = 0u;
    }
    packedDraws_.groups.clear();
    gameStaticValues_.clear();
    packedDraws_.instanceGroup.clear();
    packedDraws_.drawn.reset();
}

// A packed object qualifies when its members share the material, draw from
// the packed streams in member order (contiguous positions), are neither
// sprites nor animated, and all or none have prelight.
namespace {
// Two scene materials the game's packer sees as one shader: the same
// material and shader files and the same bitmaps.
bool SameDrawMaterial(const sandbox::PhysicsSandboxRenderMaterial &a, const sandbox::PhysicsSandboxRenderMaterial &b) {
    if (a.sourcePath != b.sourcePath || a.shaderPath != b.shaderPath || a.bitmaps.size() != b.bitmaps.size())
        return false;
    for (std::size_t i = 0; i < a.bitmaps.size(); ++i) {
        const auto &x = a.bitmaps[i], &y = b.bitmaps[i];
        if (x.samplerName != y.samplerName || x.sourcePath != y.sourcePath || x.imageSourcePath != y.imageSourcePath ||
                x.archivedSamplerFlags != y.archivedSamplerFlags ||
                x.replacementImage.has_value() != y.replacementImage.has_value() ||
                (x.replacementImage && x.replacementImage->path != y.replacementImage->path))
            return false;
    }
    return true;
}
}  // namespace

void Renderer::BuildPackedDrawGroups() {
    DestroyPackedDrawGroups();
    // (And the game's draws' per-object built-ins, made afresh.)
    if (scene_) gameStaticValues_.assign(scene_->instances.size(), GameStaticValues{});
    if (!scene_) return;
    packedDraws_.instanceGroup.assign(scene_->instances.size(), -1);
    const auto packedGroups = NativeVpackerPackedPrelightGroups(*scene_);
    struct Copy { std::uint32_t source; VkDeviceSize from, to, bytes; };
    std::vector<Copy> vertexCopies, prelightCopies;
    std::vector<std::uint32_t> indices;
    std::vector<std::array<float, 2>> lightUvs;
    std::uint32_t vertexCount = 0u;
    std::size_t prelightBytes = 0u;
    std::size_t members = 0u;
    std::array<std::size_t, 6> rejected{};
    // Light-mapped objects left out: by light-map coordinate channel 0-2 (no
    // own channel), and for a missing placement.
    std::array<std::size_t, 4> lightRejected{};
    std::size_t packedMembers = 0u, sameSource = 0u;
    for (const auto &packed : packedGroups) {
        packedMembers += packed.sourceInstanceIndices.size();
        bool same = !packed.sourceInstanceIndices.empty();
        for (const auto index : packed.sourceInstanceIndices) {
            const auto &a = scene_->materials[scene_->instances[packed.sourceInstanceIndices.front()].materialIndex];
            const auto &b = scene_->materials[scene_->instances[index].materialIndex];
            if (a.sourcePath != b.sourcePath || a.shaderPath != b.shaderPath) same = false;
        }
        if (same) ++sameSource;
    }
    for (const auto &packed : packedGroups) {
        const auto &sources = packed.sourceInstanceIndices;
        if (sources.size() < 2u) { ++rejected[5]; continue; }
        bool ok = true;
        const auto first = sources.front();
        if (first >= scene_->instances.size()) continue;
        const auto material = scene_->instances[first].materialIndex;
        std::size_t expected = first < worldPacked_.positionOffsets.size() ? worldPacked_.positionOffsets[first]
                                                                            : NativePackedWorldPositions::Missing;
        const bool prelit = first < geometry_.worldVertexPrelightOffsets.size() &&
                geometry_.worldVertexPrelightOffsets[first] != std::numeric_limits<std::size_t>::max();
        bool packedColor = false;
        const bool lightMapped = material < materials_.hasPreLightGen.size() && materials_.hasPreLightGen[material];
        const std::uint32_t lightUvIndex = lightMapped && material < materials_.preLightUvIndices.size()
                ? static_cast<std::uint32_t>(std::max(0, materials_.preLightUvIndices[material])) : 0u;
        // The light-map coordinates replace their channel in the merged
        // vertices: channel 0 only when no other bitmap reads it (the
        // others' coordinates generated from the position, as the grass's).
        const bool lightChannelOwn = !lightMapped || lightUvIndex != 0u ||
                std::none_of(scene_->materials[material].bitmaps.begin(), scene_->materials[material].bitmaps.end(),
                        [](const auto &bitmap) {
                            return bitmap.samplerName != "PreLightGen" && bitmap.textureCoordinateIndex.value_or(0u) == 0u &&
                                    bitmap.generatedUv.value_or(0u) == 0u;
                        });
        for (std::size_t i = 0; i < sources.size() && ok; ++i) {
            const auto index = sources[i];
            if (index >= scene_->instances.size()) { ok = false; break; }
            const auto &instance = scene_->instances[index];
            if (instance.materialIndex != material && !SameDrawMaterial(scene_->materials[material],
                                                                         scene_->materials[instance.materialIndex])) {
                ++rejected[0]; ok = false; break;
            }
            // Each member's light-map placement is written into the
            // coordinates: on a channel of its own, placed.
            if (lightMapped && instance.meshIndex < scene_->meshes.size()) {
                const auto &channels = scene_->meshes[instance.meshIndex];
                const bool hasChannel = lightUvIndex == 0u ? lightChannelOwn
                        : lightUvIndex == 1u ? channels.hasUv1 : lightUvIndex == 2u && channels.hasUv2;
                if (!hasChannel) { ++lightRejected[lightUvIndex < 3u ? lightUvIndex : 3u]; ok = false; break; }
                if (index >= preLightMappings_.size() || !(preLightMappings_[index][0] > 0.0f) ||
                        !(preLightMappings_[index][1] > 0.0f)) { ++lightRejected[3]; ok = false; break; }
            }
            if ( instance.dynamicVehicle || instance.dynamicCloud ||
                    instance.funcTreeAnimation || instance.meshIndex >= geometry_.meshes.size()) { ok = false; break; }
            const auto &mesh = geometry_.meshes[instance.meshIndex];
            const auto &source = scene_->meshes[instance.meshIndex];
            if (source.sprite || source.hasPosition1 || mesh.subVisualCount > 1u || mesh.vertexBuffer == 0u ||
                    mesh.classicDynamic) { ++rejected[1]; ok = false; break; }
            if (i == 0u) packedColor = mesh.packedColor;
            else if (mesh.packedColor != packedColor) { ++rejected[2]; ok = false; break; }
            if (expected == NativePackedWorldPositions::Missing || worldPacked_.positionOffsets[index] != expected) {
                ++rejected[3]; ok = false; break;
            }
            expected += source.vertices.size();
            const bool memberPrelit = geometry_.worldVertexPrelightOffsets[index] != std::numeric_limits<std::size_t>::max();
            if (memberPrelit != prelit) { ++rejected[4]; ok = false; break; }
        }
        if (!ok) continue;
        PackedDrawGroups::Group group;
        group.members = sources;
        group.firstVertex = vertexCount;
        group.firstIndex = static_cast<std::uint32_t>(indices.size());
        if (prelit) group.prelightOffset = prelightBytes;
        if (lightMapped) {
            group.lightUvOffset = lightUvs.size() * sizeof(lightUvs[0]);
            group.lightUvIndex = lightUvIndex;
        }
        std::uint32_t base = 0u;
        for (const auto index : sources) {
            const auto &instance = scene_->instances[index];
            const auto &mesh = geometry_.meshes[instance.meshIndex];
            const auto &source = scene_->meshes[instance.meshIndex];
            const auto count = static_cast<std::uint32_t>(source.vertices.size());
            vertexCopies.push_back({mesh.vertexBuffer, 0u, static_cast<VkDeviceSize>(vertexCount + base) * sizeof(GpuVertex),
                                    static_cast<VkDeviceSize>(count) * sizeof(GpuVertex)});
            if (prelit)
                prelightCopies.push_back({geometry_.worldVertexPrelightBuffer, geometry_.worldVertexPrelightOffsets[index],
                                          prelightBytes + static_cast<VkDeviceSize>(base) * 4u, count * 4u});
            for (const auto vertex : source.indices) indices.push_back(vertex + base);
            if (lightMapped) {
                const auto &m = preLightMappings_[index];
                for (const auto &vertex : source.vertices) {
                    const auto &uv = lightUvIndex == 0u ? vertex.uv0 : lightUvIndex == 1u ? vertex.uv1 : vertex.uv2;
                    lightUvs.push_back({m[0] * uv.x + m[2], m[1] * uv.y + m[3]});
                }
            }
            base += count;
        }
        group.indexCount = static_cast<std::uint32_t>(indices.size()) - group.firstIndex;
        vertexCount += base;
        if (prelit) prelightBytes += static_cast<std::size_t>(base) * 4u;
        const auto groupIndex = static_cast<std::int32_t>(packedDraws_.groups.size());
        for (const auto index : sources) packedDraws_.instanceGroup[index] = groupIndex;
        members += sources.size();
        packedDraws_.groups.push_back(std::move(group));
    }
    packedDraws_.whole.assign(packedDraws_.groups.size(), 0u);
    packedDraws_.leader.assign(packedDraws_.groups.size(), 0u);
    packedDraws_.counted.assign(packedDraws_.groups.size(), 0u);
    packedDraws_.count.assign(packedDraws_.groups.size(), 0u);
    packedDraws_.drawn = std::make_unique<std::atomic<std::uint64_t>[]>(packedDraws_.groups.size());
    for (std::size_t i = 0; i < packedDraws_.groups.size(); ++i) packedDraws_.drawn[i].store(0u);
    // FOREVERVIEWER_TRACE_UNPACKED (diagnostic): the materials of the
    // instances in no packed object, by count.
    if (CACHED_GETENV("FOREVERVIEWER_TRACE_UNPACKED") != nullptr) {
        std::vector<bool> packedInstance(scene_->instances.size(), false);
        for (const auto &packed : packedGroups)
            for (const auto index : packed.sourceInstanceIndices)
                if (index < packedInstance.size()) packedInstance[index] = true;
        std::map<std::string, std::size_t> counts;
        for (std::size_t index = 0; index < scene_->instances.size(); ++index) {
            const auto &instance = scene_->instances[index];
            if (packedInstance[index] || instance.materialIndex >= scene_->materials.size()) continue;
            const auto &mesh = scene_->meshes[instance.meshIndex];
            ++counts[scene_->materials[instance.materialIndex].sourcePath + (mesh.sprite ? " [sprite]" : "") +
                     (instance.dynamicVehicle ? " [vehicle]" : "") + (instance.vpackerRegisteredObject ? " [registered]" : "") +
                     (instance.staticVisionCorpus ? " [corpus]" : "")];
        }
        std::vector<std::pair<std::size_t, std::string>> sorted;
        for (const auto &[name, count] : counts) sorted.emplace_back(count, name);
        std::sort(sorted.rbegin(), sorted.rend());
        for (std::size_t i = 0; i < sorted.size() && i < 25; ++i)
            std::fprintf(stderr, "unpacked %zu %s\n", sorted[i].first, sorted[i].second.c_str());
    }
    if (packedDraws_.groups.empty()) {
        if (CACHED_GETENV("FOREVERVIEWER_TRACE_AUTHORED_SHADERS") != nullptr)
            std::fprintf(stderr, "packed draws: none of %zu packed objects; rejected material %zu kind %zu color %zu"
                         " positions %zu prelight %zu single %zu\n", packedGroups.size(), rejected[0], rejected[1],
                         rejected[2], rejected[3], rejected[4], rejected[5]);
        return;
    }
    packedDraws_.vertexBuffer = gpu_->CreateBuffer(static_cast<VkDeviceSize>(vertexCount) * sizeof(GpuVertex),
                                                   VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, vk::MemoryUse::Device);
    packedDraws_.indexBuffer = gpu_->CreateBuffer(indices.size() * sizeof(std::uint32_t), VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
                                                  vk::MemoryUse::Device, indices.data());
    if (!lightUvs.empty())
        packedDraws_.lightUvBuffer = gpu_->CreateBuffer(lightUvs.size() * sizeof(lightUvs[0]),
                                                        VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, vk::MemoryUse::Device,
                                                        lightUvs.data());
    if (prelightBytes != 0u)
        packedDraws_.prelightBuffer = gpu_->CreateBuffer(prelightBytes, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                                                         vk::MemoryUse::Device);
    gpu_->Immediate([&](VkCommandBuffer commands) {
        const VkBuffer vertices = gpu_->Handle(packedDraws_.vertexBuffer);
        for (const auto &copy : vertexCopies) {
            const VkBufferCopy region{copy.from, copy.to, copy.bytes};
            vkCmdCopyBuffer(commands, gpu_->Handle(copy.source), vertices, 1u, &region);
        }
        if (packedDraws_.prelightBuffer != 0u) {
            const VkBuffer prelight = gpu_->Handle(packedDraws_.prelightBuffer);
            for (const auto &copy : prelightCopies) {
                const VkBufferCopy region{copy.from, copy.to, copy.bytes};
                vkCmdCopyBuffer(commands, gpu_->Handle(copy.source), prelight, 1u, &region);
            }
        }
    });
    if (CACHED_GETENV("FOREVERVIEWER_TRACE_AUTHORED_SHADERS") != nullptr)
        std::fprintf(stderr, "packed draws: %zu groups of %zu instances (%zu packed objects, %zu instances), %u vertices;"
                     " rejected material %zu kind %zu color %zu positions %zu prelight %zu single %zu light-uv %zu/%zu/%zu placement %zu;"
                     " members %zu, same source %zu\n",
                     packedDraws_.groups.size(), members, packedGroups.size(), scene_->instances.size(), vertexCount,
                     rejected[0], rejected[1], rejected[2], rejected[3], rejected[4], rejected[5], lightRejected[0], lightRejected[1],
                     lightRejected[2], lightRejected[3], packedMembers, sameSource);
}

Renderer::PackedDrawGroups::Group *Renderer::ClaimPackedGroup(std::size_t instanceIndex, int coordinates, bool *skip) {
    *skip = false;
    if (instanceIndex >= packedDraws_.instanceGroup.size() || packedDraws_.instanceGroup[instanceIndex] < 0 ||
            (coordinates != 2 && coordinates != 3))
        return nullptr;
    const auto group = static_cast<std::size_t>(packedDraws_.instanceGroup[instanceIndex]);
    const std::uint64_t list = packedDraws_.list;
    if (packedDraws_.whole[group] != list) return nullptr;
    // The list's first member draws it (the others' turn skips).
    if (packedDraws_.leader[group] != instanceIndex) {
        *skip = true;
        return nullptr;
    }
    std::uint64_t last = packedDraws_.drawn[group].load(std::memory_order_relaxed);
    if (last == list || !packedDraws_.drawn[group].compare_exchange_strong(last, list)) {
        *skip = true;
        return nullptr;
    }
    return &packedDraws_.groups[group];
}

}  // namespace foreverviewer
