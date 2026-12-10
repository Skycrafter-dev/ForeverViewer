#include "app/viewer/draw/material_helpers.h"
#include "app/viewer/draw/material_samplers.h"
#include "app/viewer/frame/instance_table.h"
#include "app/viewer/instance_derived_values.h"
#include "app/viewer/native_visual_projection.h"
#include "app/viewer/native_world_sprite.h"
#include "app/viewer/renderer_internals.h"
#include "app/viewer/renderer_shared.h"
#include "app/viewer/world_light_binding.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <numeric>
#include <unordered_map>
#include <utility>

namespace foreverviewer {

namespace sandbox = forevervalidator::experimental;



// The scene's vehicle instances and low-quality world sprites (by
// shader), in order, which per-frame loops go through rather than
// every instance.
void Renderer::UpdateSceneLists() {
    if (lists_.sceneListsScene != scene_.get() || lists_.sceneListsCount != scene_->instances.size() ||
        branches_.highMipBranchOrder.size() != scene_->highMipBranches.size()) {
        lists_.vehicleInstances.clear();
        lists_.lowQualitySpriteInstances.clear();
        lists_.cloudInstances.clear();
        lists_.cloudSlots.assign(scene_->instances.size(), NoCloudSlot);
        for (std::size_t index = 0u; index < scene_->instances.size(); ++index) {
            const auto &instance = scene_->instances[index];
            if (instance.dynamicVehicle) lists_.vehicleInstances.push_back(static_cast<std::uint32_t>(index));
            if (instance.dynamicCloud && instance.meshIndex < scene_->meshes.size()) {
                lists_.cloudSlots[index] = static_cast<std::uint32_t>(lists_.cloudInstances.size());
                lists_.cloudInstances.push_back(static_cast<std::uint32_t>(index));
            }
            if (instance.materialIndex < scene_->materials.size() &&
                NativeLowQualityWorldSpriteShader(scene_->materials[instance.materialIndex].shaderPath)) {
                lists_.lowQualitySpriteInstances.push_back(static_cast<std::uint32_t>(index));
            }
        }
        capture_.drawableMaterials.clear();
        capture_.cullEntries.clear();
        ++capture_.cullVersion;
        instanceTable_.Clear();
        branches_.leafWorldBoxes.assign(scene_->instances.size(), {0.0, 0.0, 0.0, -1.0, 0.0, 0.0});
        branches_.cullFlags.assign(scene_->instances.size(), 0u);
        instanceFacts_.material.resize(scene_->instances.size());
        instanceFacts_.visibleId.resize(scene_->instances.size());
        instanceFacts_.layer.resize(scene_->instances.size());
        visualChains_.assign(scene_->instances.size(), {});
        for (std::size_t index = 0u; index < scene_->instances.size(); ++index) {
            const auto &instance = scene_->instances[index];
            instanceFacts_.material[index] = instance.materialIndex;
            instanceFacts_.visibleId[index] = instance.visibleId;
            instanceFacts_.layer[index] = static_cast<std::uint8_t>(instance.renderLayer);
            if (instance.staticVisionCorpus && instance.highMipVisualPose &&
                    instance.renderLayer == sandbox::PhysicsSandboxRenderLayer::World) {
                const auto &pose = *instance.highMipVisualPose;
                auto &chain = visualChains_[index];
                chain.push_back(NativeVisualWorldPose(ToMatrix(pose.parentTransform)));
                for (const auto &local : pose.localTransforms) chain.push_back(NativeVisualWorldPose(ToMatrix(local)));
            }
            std::uint8_t &flags = branches_.cullFlags[index];
            if (instance.dynamicVehicle || instance.dynamicCloud ||
                    instance.renderLayer != sandbox::PhysicsSandboxRenderLayer::World)
                flags |= BranchTree::CullNever;
            if (instance.staticVisionCorpus) flags |= BranchTree::CullCorpus;
            if (instance.highMipLeaf && instance.staticVisionCorpus) flags |= BranchTree::CullLeaf;
            if (!instance.highMipLeaf || !instance.staticVisionCorpus) continue;
            const auto &leaf = *instance.highMipLeaf;
            const auto pose = NativeVisualWorldPose(ToMatrix(leaf.parentTransform));
            const std::array<double, 3> center{leaf.boundsCenter.x, leaf.boundsCenter.y, leaf.boundsCenter.z};
            const std::array<double, 3> half{leaf.boundsHalfExtents.x, leaf.boundsHalfExtents.y, leaf.boundsHalfExtents.z};
            auto &box = branches_.leafWorldBoxes[index];
            for (std::size_t row = 0u; row < 3u; ++row) {
                box[row] = static_cast<double>(pose[row * 3u]) * center[0] + static_cast<double>(pose[row * 3u + 1u]) * center[1] +
                        static_cast<double>(pose[row * 3u + 2u]) * center[2] + static_cast<double>(pose[9u + row]);
                box[3u + row] = std::abs(static_cast<double>(pose[row * 3u])) * half[0] +
                        std::abs(static_cast<double>(pose[row * 3u + 1u])) * half[1] +
                        std::abs(static_cast<double>(pose[row * 3u + 2u])) * half[2];
            }
        }
        branches_.highMipBranchWorldBoxes.resize(scene_->highMipBranches.size());
        branches_.poseRanges.assign(scene_->highMipBranches.size(), BranchPoses{});
        branches_.poses.clear();
        for (std::size_t branchIndex = 0u; branchIndex < scene_->highMipBranches.size(); ++branchIndex) {
            const auto &branch = scene_->highMipBranches[branchIndex];
            BranchPoses &range = branches_.poseRanges[branchIndex];
            range.first = static_cast<std::uint32_t>(branches_.poses.size());
            branches_.poses.push_back(NativeVisualWorldPose(ToMatrix(branch.parentTransform)));
            for (const auto &transform : branch.parentLocalTransforms)
                branches_.poses.push_back(NativeVisualWorldPose(ToMatrix(transform)));
            range.count = static_cast<std::uint32_t>(branches_.poses.size()) - range.first;
            range.box = {branch.boundsCenter.x, branch.boundsCenter.y, branch.boundsCenter.z,
                         branch.boundsHalfExtents.x, branch.boundsHalfExtents.y, branch.boundsHalfExtents.z};
            const auto toDouble = [](const NativeVisualTransform::Pose &pose) {
                std::array<double, 12> result{};
                std::copy(pose.begin(), pose.end(), result.begin());
                return result;
            };
            // The branch's pose: its parent's, then each local's in turn.
            std::array<double, 12> pose = toDouble(NativeVisualWorldPose(ToMatrix(branch.parentTransform)));
            for (const auto &transform : branch.parentLocalTransforms) {
                const auto local = toDouble(NativeVisualWorldPose(ToMatrix(transform)));
                std::array<double, 12> composed{};
                for (std::size_t row = 0u; row < 3u; ++row) {
                    for (std::size_t column = 0u; column < 3u; ++column) {
                        composed[row * 3u + column] = pose[row * 3u] * local[column] +
                                pose[row * 3u + 1u] * local[3u + column] + pose[row * 3u + 2u] * local[6u + column];
                    }
                    composed[9u + row] = pose[row * 3u] * local[9] + pose[row * 3u + 1u] * local[10] +
                            pose[row * 3u + 2u] * local[11] + pose[9u + row];
                }
                pose = composed;
            }
            const std::array<double, 3> center{branch.boundsCenter.x, branch.boundsCenter.y, branch.boundsCenter.z};
            const std::array<double, 3> half{branch.boundsHalfExtents.x, branch.boundsHalfExtents.y,
                                             branch.boundsHalfExtents.z};
            auto &box = branches_.highMipBranchWorldBoxes[branchIndex];
            for (std::size_t row = 0u; row < 3u; ++row) {
                box[row] = pose[row * 3u] * center[0] + pose[row * 3u + 1u] * center[1] +
                        pose[row * 3u + 2u] * center[2] + pose[9u + row];
                box[3u + row] = std::abs(pose[row * 3u]) * half[0] + std::abs(pose[row * 3u + 1u]) * half[1] +
                        std::abs(pose[row * 3u + 2u]) * half[2];
            }
        }
        branches_.highMipBranchOrder.resize(scene_->highMipBranches.size());
        std::iota(branches_.highMipBranchOrder.begin(), branches_.highMipBranchOrder.end(), 0u);
        std::stable_sort(branches_.highMipBranchOrder.begin(), branches_.highMipBranchOrder.end(),
                         [&](std::uint32_t left, std::uint32_t right) {
                             return scene_->highMipBranches[left].firstInstanceIndex <
                                     scene_->highMipBranches[right].firstInstanceIndex;
                         });
        {
            // The valid branches by first instance, then the longer first:
            // an enclosing branch comes before the branches it holds.
            const std::size_t instances = scene_->instances.size();
            std::vector<std::uint32_t> order;
            for (std::uint32_t branch = 0u; branch < scene_->highMipBranches.size(); ++branch) {
                const auto &entry = scene_->highMipBranches[branch];
                if (entry.firstInstanceIndex > instances || entry.instanceCount > instances - entry.firstInstanceIndex) continue;
                order.push_back(branch);
            }
            const auto endOf = [&](std::uint32_t branch) {
                return std::size_t(scene_->highMipBranches[branch].firstInstanceIndex) +
                        scene_->highMipBranches[branch].instanceCount;
            };
            std::stable_sort(order.begin(), order.end(), [&](std::uint32_t left, std::uint32_t right) {
                const auto &a = scene_->highMipBranches[left], &b = scene_->highMipBranches[right];
                if (a.firstInstanceIndex != b.firstInstanceIndex) return a.firstInstanceIndex < b.firstInstanceIndex;
                return endOf(left) > endOf(right);
            });
            branches_.nest = true;
            branches_.parent.assign(scene_->highMipBranches.size(), ~0u);
            branches_.instanceBranch.assign(instances, ~0u);
            std::vector<std::uint32_t> open;
            for (const std::uint32_t branch : order) {
                const std::size_t first = scene_->highMipBranches[branch].firstInstanceIndex;
                while (!open.empty() && endOf(open.back()) <= first) open.pop_back();
                if (!open.empty() && endOf(branch) > endOf(open.back())) branches_.nest = false;
                branches_.parent[branch] = open.empty() ? ~0u : open.back();
                open.push_back(branch);
                // (Those it holds come after: they fill theirs again.)
                std::fill(branches_.instanceBranch.begin() + static_cast<std::ptrdiff_t>(first),
                          branches_.instanceBranch.begin() + static_cast<std::ptrdiff_t>(endOf(branch)), branch);
            }
        }
        lists_.sceneListsScene = scene_.get();
        lists_.sceneListsCount = scene_->instances.size();
    }
}

// The scene's per-instance draw facts (chains, derived values, material
// facts), made again when the scene changes.
void Renderer::UpdateDrawFacts() {
    if (drawFactsScene_ != scene_.get()) {
        drawFactsScene_ = scene_.get();
        resident_.mainOpaqueInput.clear();
        resident_.mainOpaqueMaster.clear();
        *instanceDerived_ = {};
        instanceDerived_->Reserve(scene_->instances.size());
        // Draws of one placed block form a chain whose order is kept when
        // opaque draws are grouped by material.
        {
            std::unordered_map<std::uint64_t, std::uint32_t> chains;
            lists_.instanceChains.resize(scene_->instances.size());
            for (std::size_t index = 0u; index < scene_->instances.size(); ++index) {
                const auto &provenance = scene_->instances[index].provenance;
                const std::uint64_t key = provenance.placementIdentity
                        ? (*provenance.placementIdentity & ((1ull << 62) - 1u)) | (1ull << 62)
                        : provenance.blockInstanceId ? *provenance.blockInstanceId | (2ull << 62)
                        : index | (3ull << 62);
                lists_.instanceChains[index] = chains.emplace(key, static_cast<std::uint32_t>(chains.size()))
                        .first->second;
            }
            lists_.chainPositions.assign(chains.size(), 0u);
            lists_.opaqueOrderInput.clear();
        }
        static constexpr std::uint32_t DefaultEnvironmentCubeUv = 0x000f8009u;
        materials_.drawFacts.assign(scene_->materials.size(), {});
        for (std::size_t index = 0u; index < scene_->materials.size(); ++index) {
            const auto &material = scene_->materials[index];
            auto &facts = materials_.drawFacts[index];
            facts.raceColorDrawable = !IsRaceColorHiddenMaterial(material) &&
                    HasRaceColorMaterialDefinition(material);
            facts.lowQualityWorldSprite = NativeLowQualityWorldSpriteShader(material.shaderPath);
            facts.grass = material.shaderPath.find("Grass") != std::string::npos;
            facts.daySpecular = NativeWorldUsesDaySpecularShader(material);
            facts.daySpecularSamplerSkips = NativeWorldDaySpecularSamplerSkips(material);
            facts.turboRoulette = std::any_of(
                    material.shaderPasses.begin(), material.shaderPasses.end(),
                    [](const sandbox::PhysicsSandboxShaderPass &pass) {
                        // The TLight mood sibling runs the same program.
                        return pass.pixelProgram.sourcePath ==
                                "Techno2\\Media\\Text\\PHLSL\\"
                                "TDiff_Spec_Nrm TOcc CSpecSoft TurboRoulette PC3.PHlsl.Txt" ||
                                pass.pixelProgram.sourcePath ==
                                "Techno2\\Media\\Text\\PHLSL\\"
                                "TDiff_Spec_Nrm TLight CSpecSoft TurboRoulette PC3.PHlsl.Txt";
                    });
            // Diff Diff A Light X2 Grass (StadiumWarpGrass in the RGB
            // light-map moods) lights the grass with its Lighting bitmap.
            facts.grassLightMap = material.shaderPasses.size() == 1u &&
                    material.shaderPasses.front().pixelProgram.sourcePath ==
                            "Techno2\\Media\\Text\\PHLSL\\Diff Diff A Light X2 Grass PC3.PHlsl.Txt";
            facts.defaultEnvironmentCube = std::any_of(
                    material.bitmaps.begin(), material.bitmaps.end(),
                    [](const sandbox::PhysicsSandboxMaterialBitmap &bitmap) {
                        return bitmap.generatedUv &&
                                *bitmap.generatedUv == DefaultEnvironmentCubeUv;
                    });
            facts.ambientOcclusion = NativeWorldUsesAmbientOcclusion(
                    material.modelPath, material.shaderPath);
            facts.authoredLighting = NativeWorldUsesAuthoredLighting(material.modelPath);
            facts.startLogo = material.sourcePath ==
                    "Stadium\\Media\\Material\\StadiumStartLogo.Material.Gbx";
            facts.roadGrid = material.sourcePath ==
                    "Stadium\\Media\\Material\\StadiumRoadGrid.Material.Gbx";
            facts.roadMain = material.sourcePath ==
                    "Stadium\\Media\\Material\\StadiumRoad.Material.Gbx";
            facts.warpGlass = material.sourcePath.find("StadiumWarpGlass") != std::string::npos;
            int priority = -1;
            for (std::size_t bitmap = 0u; bitmap < material.bitmaps.size(); ++bitmap) {
                const int candidatePriority =
                        SamplerPriority(material.bitmaps[bitmap].samplerName);
                if (IsColorSampler(material.bitmaps[bitmap].samplerName) &&
                    candidatePriority > priority) {
                    facts.primaryColorBitmap = static_cast<std::int32_t>(bitmap);
                    priority = candidatePriority;
                }
            }
            const auto &shaderPasses = material.shaderPasses;
            facts.skipFakeSpec = shaderPasses.size() == 1u &&
                    std::find(shaderPasses[0].pixelProgram.skippedSamplers.begin(),
                              shaderPasses[0].pixelProgram.skippedSamplers.end(), "FakeSpec") !=
                            shaderPasses[0].pixelProgram.skippedSamplers.end();
        }
        materials_.drawsOnFrameThread.assign(scene_->materials.size(), 0u);
        for (std::size_t index = 0u; index < scene_->materials.size(); ++index) {
            // 2: authored shaders (their pipelines draw through the frame
            // thread's state). Point-filtered adverts draw anywhere: their
            // filter is a sampler description of the draw.
            std::uint8_t needsGl = 0u;
#ifdef FOREVERVIEWER_AUTHORED_SHADERS
            // (The game's programs draw on any thread: see AuthoredTarget.
            // The older PreLight and TSelfI passes keep to the frame thread.)
            const bool gamePass = (index < materials_.authoredWorld.size() && materials_.authoredWorld[index]) ||
                    (index < materials_.authoredFixed.size() && materials_.authoredFixed[index]);
            const bool olderPass = (index < materials_.authoredPreLight.size() && materials_.authoredPreLight[index]) ||
                    (index < materials_.authoredTSelfI.size() && materials_.authoredTSelfI[index]);
            // (With the game's programs, the older passes draw only for a
            // material without one of its passes.)
            if (olderPass && !gamePass) needsGl |= 2u;
#endif
            materials_.drawsOnFrameThread[index] = needsGl;
        }
        instanceStartRoadBorder_.assign(scene_->instances.size(), 0u);
        for (std::size_t index = 0u; index < scene_->instances.size(); ++index) {
            const auto &instance = scene_->instances[index];
            instanceStartRoadBorder_[index] =
                    instance.materialIndex < scene_->materials.size() &&
                    instance.provenance.blockName == "StadiumRoadMainStartLine" &&
                    scene_->materials[instance.materialIndex].sourcePath ==
                            "Stadium\\Media\\Material\\StadiumRoadBorder.Material.Gbx";
        }
        instanceWorldBoxes_.assign(scene_->instances.size(), {0.0f, 0.0f, 0.0f, -1.0f, 0.0f, 0.0f});
        for (std::size_t index = 0u; index < scene_->instances.size(); ++index) {
            const auto &instance = scene_->instances[index];
            if (instance.dynamicVehicle || instance.dynamicCloud ||
                instance.meshIndex >= scene_->meshes.size()) continue;
            const auto &mesh = scene_->meshes[instance.meshIndex];
            if (mesh.hasPosition1) continue;
            const glm::mat4 model = ToMatrix(instance.worldTransform);
            const glm::vec3 localCenter = 0.5f * (glm::vec3(mesh.boundsMin.x, mesh.boundsMin.y, mesh.boundsMin.z) +
                                                  glm::vec3(mesh.boundsMax.x, mesh.boundsMax.y, mesh.boundsMax.z));
            const glm::vec3 localHalf = 0.5f * (glm::vec3(mesh.boundsMax.x, mesh.boundsMax.y, mesh.boundsMax.z) -
                                                glm::vec3(mesh.boundsMin.x, mesh.boundsMin.y, mesh.boundsMin.z));
            const glm::vec3 center = glm::vec3(model * glm::vec4(localCenter, 1.0f));
            const glm::mat3 rotation(model);
            const glm::vec3 half = glm::mat3(glm::abs(rotation[0]), glm::abs(rotation[1]),
                                             glm::abs(rotation[2])) * localHalf;
            if (!(half.x >= 0.0f && half.y >= 0.0f && half.z >= 0.0f)) continue;
            instanceWorldBoxes_[index] = {center.x, center.y, center.z, half.x, half.y, half.z};
        }
        geometry_.meshSpriteNormalsFlat.assign(scene_->meshes.size(), 0u);
        for (std::size_t index = 0u; index < scene_->meshes.size(); ++index) {
            const auto &mesh = scene_->meshes[index];
            geometry_.meshSpriteNormalsFlat[index] = std::none_of(
                    mesh.vertices.begin(), mesh.vertices.end(),
                    [](const auto &vertex) { return vertex.normal.y != 0.0f; });
        }
    }
}

}  // namespace foreverviewer
