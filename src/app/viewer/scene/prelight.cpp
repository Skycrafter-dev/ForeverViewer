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
    const bool gamePrograms = CACHED_GETENV("FOREVERVIEWER_AUTHORED_WORLD") != nullptr;
    // (Mode 2 is opt-in until its stream is checked against the game's.)
    const bool directionalPrelight = scene_->collectionPrelightMode == 2u &&
            CACHED_GETENV("FOREVERVIEWER_AUTHORED_MODE2_PRELIGHT") != nullptr;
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
            (worldPacked_.instances[index] && !packedGroup) ||
            instanceCells[index] >= mipPacked_.worldMipRefreshCells.size())
            return;
        const auto &transform = instance.worldTransform;
        const auto &mesh = scene_->meshes[instance.meshIndex];
        const auto &material = scene_->materials[instance.materialIndex];
        if (!prelitProgram && (materials_.modes[instance.materialIndex] == 31 ||
             materials_.modes[instance.materialIndex] == 32) &&
            !NativeBayProgramPairMatches(material.shaderPasses,
                    materials_.modes[instance.materialIndex]))
            return;
        // Mode-0 TDiff uses the same merged prelight stream as other PC3
        // diffuse shaders. Faded variants still need their alpha witness.
        if (!prelitProgram && materials_.modes[instance.materialIndex] == 16 &&
            material.shaderTransTreeMipEnabled)
            return;
        if (!prelitProgram && (materials_.modes[instance.materialIndex] == 18 ||
             materials_.modes[instance.materialIndex] == 24 ||
             materials_.modes[instance.materialIndex] == 25 ||
             materials_.modes[instance.materialIndex] == 46 ||
             materials_.modes[instance.materialIndex] == 48) &&
            material.shaderTransTreeMipEnabled)
            return;
        // TDiffG_SelfI CSpecL's vertex program reads the same streams.
        if (!prelitProgram && materials_.modes[instance.materialIndex] == 13 && material.shaderPath !=
                    "Techno\\Media\\Shader\\TDiffG PX2 CSpecL PC3.Shader.Gbx" &&
            !materials_.selfIllumCSpecL[instance.materialIndex])
            return;
        if (!prelitProgram && packedGroup && materials_.modes[instance.materialIndex] == 38 &&
            !NativeWorldPackedNormYPrelightShader(material))
            return;
        const bool twoSided = materials_.modes[instance.materialIndex] == 17 &&
                NativeWorldTwoSidedDiffusePrelightShader(material);
        // NoDot ignores the material's fade request because its source does
        // not declare TransTreeMip. Ordinary faded shaders remain separate.
        if (!prelitProgram && materials_.modes[instance.materialIndex] == 17 &&
            !twoSided &&
            (material.shaderTransTreeMipEnabled || material.shaderPath !=
                    "Techno\\Media\\Shader\\TDiff PX2 Trans PC3.Shader.Gbx"))
            return;
        const auto ambientNormal = NativeWorldVertexPrelightUsesNormal(material);
        if (twoSided && !ambientNormal.has_value()) return;
        // The image path is controlled by SMaterial's authored normal bit,
        // not by NormY or the presence of a visual normal declaration.
        const bool useNormals = (material.genericMaterialFlags & 4u) != 0u;
        if (!mesh.boundsCenter || !mesh.boundsHalfExtents ||
            !NativeWorldCanVertexPrelight(mesh, material) ||
            (!useNormals && !twoSided))
            return;
        const bool usesAmbient = NativeWorldVertexPrelightUsesAmbient(material);
        // Mode 1 on PC3 clears packer +0xf8 bit 0x10, so neither the
        // non-normal nor the no-image path adds directional RGB on the CPU.
        if (usesAmbient && !ambient)
            return;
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
        const auto &gathered = cellLights[instanceCells[index]];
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

}  // namespace foreverviewer
