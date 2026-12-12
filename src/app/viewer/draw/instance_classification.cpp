#ifdef FOREVERVIEWER_AUTHORED_SHADERS
#include "app/viewer/authored_fixed_pass.h"
#include "app/viewer/authored_shader_gpu.h"
#include "app/viewer/authored_world_pass.h"
#endif
#include "app/viewer/draw/material_helpers.h"
#include "app/viewer/frame/frame_context.h"
#include "app/viewer/frame/instance_poses.h"
#include "app/viewer/frame/instance_visibility.h"
#include "app/viewer/render_diagnostics.h"
#include "app/viewer/renderer_internals.h"
#include "app/viewer/renderer_shared.h"
#include "app/viewer/world_light_binding.h"

#include <algorithm>
#include <array>
#include <unordered_map>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <utility>

namespace foreverviewer {

namespace sandbox = forevervalidator::experimental;

// The list an instance joins depends on the scene, its material and its
// layer only, but for vehicles, the +412 queue and the delayed world
// lists: the other lists are made once per scene and copied, and only
// the instances that may join those are classified in each frame.
void Renderer::ClassifyFrameInstances(const FrameContext &frame) {
    const std::uint64_t classifyKey = lists_.sceneGeneration;
    const bool classifyAll = classifyKey != lists_.classifiedKey || frame.diagnostics.cloudDiagnostics;
    ClassifiedLists &classified = lists_.classifiedLists;
    if (classifyAll) {
        lists_.frameClassifiedInstances.clear();
        classified = {};
        ++lists_.classifiedGeneration;
    } else {
        lists_.drawFrameLists.clouds = classified.clouds;
        lists_.drawFrameLists.transparent = classified.transparent;
    }
    const std::size_t classifyCount = classifyAll
            ? scene_->instances.size() : lists_.frameClassifiedInstances.size();
    for (std::size_t position = 0u; position < classifyCount; ++position) {
        const sandbox::PhysicsSandboxRenderInstance &instance = scene_->instances[
                classifyAll ? position : lists_.frameClassifiedInstances[position]];
        const bool ordinaryWorld = !instance.dynamicVehicle && !instance.dynamicCloud &&
                instance.renderLayer == sandbox::PhysicsSandboxRenderLayer::World &&
                instance.materialIndex < scene_->materials.size() &&
                !scene_->materials[instance.materialIndex].water;
        if (classifyAll) {
            const auto *state = ordinaryWorld ? NativeWorldBinding(instance) : nullptr;
            if (instance.dynamicVehicle ||
                (state != nullptr &&
                 (state->specialDelayedPhase == NativeSpecialShaderPhase::BeforeOutputAlpha412 ||
                  state->delayedBuffer == NativeWorldMainDelayedBuffer::OutputAlpha415 ||
                  (state->delayedBuffer == NativeWorldMainDelayedBuffer::Distance424 &&
                   !scene_->materials[instance.materialIndex].transparent)))) {
                lists_.frameClassifiedInstances.push_back(static_cast<std::uint32_t>(position));
            }
        }
        // The car only while it is shown; the ghost visual only with a
        // ghost pose (without one it would stand on the car).
        if (instance.dynamicVehicle &&
            ((instance.dynamicVehicleIndex == 0u && !vehicle_.localVehicleVisible) ||
             (instance.dynamicVehicleIndex == 1u && !frame.poses.Ghost().present))) {
            continue;
        }
        // The vehicle's parts of the environment it does not draw now.
        if (instance.dynamicVehicle && instance.vehicleEnvironment != 0u &&
            (instance.vehicleEnvironment == 2u) !=
                    vehicle_.underground[std::min<std::size_t>(instance.dynamicVehicleIndex, 1u)].UndergroundEnvironment()) {
            continue;
        }
        if (ordinaryWorld) {
            if (const auto *state = NativeWorldBinding(instance);
                state && state->specialDelayedPhase == NativeSpecialShaderPhase::BeforeOutputAlpha412) {
                // Each RenderZone owns its delayed queue. Do not discard
                // capture candidates using the main camera's admission.
                lists_.drawFrameLists.worldSpecial412.push_back({NativeSpecialShaderSortKey(
                        *materials_.preparedShaderRequirements[instance.materialIndex], 0u),
                        static_cast<std::size_t>(&instance - scene_->instances.data())});
                continue;
            }
        }
        if (ordinaryWorld && frame.visibility.DrawEligible(instance, true) &&
                PackedWorldSpriteSupported(instance)) {
            // Native visibility and active-MIP gates precede delayed enqueue.
            if (const auto *state = NativeWorldBinding(instance)) {
                if (state->delayedBuffer == NativeWorldMainDelayedBuffer::OutputAlpha415)
                    lists_.drawFrameLists.worldOutputAlpha.push_back(&instance);
                else if (state->delayedBuffer == NativeWorldMainDelayedBuffer::Distance424) {
                    if (!scene_->materials[instance.materialIndex].transparent)
                        lists_.drawFrameLists.worldDistance.push_back(&instance);
                }
            }
        }
        if (instance.dynamicVehicle) {
            const auto *binding = NativeWorldBinding(instance);
            if ((instance.materialIndex < scene_->materials.size() &&
                 scene_->materials[instance.materialIndex].transparent) ||
                (binding != nullptr && binding->delayedBuffer ==
                        NativeWorldMainDelayedBuffer::Distance424)) {
                // Retain tree traversal order across blend classifications;
                // concatenating glass and brake-disc buckets changes ties.
                lists_.drawFrameLists.vehicleDistance.push_back(&instance);
            }
            if (instance.materialIndex < scene_->materials.size() &&
                scene_->materials[instance.materialIndex].transparent) {
                continue;
            } else if (instance.materialIndex < scene_->materials.size() &&
                       UsesSourceAlphaAdditiveBlend(
                               EffectiveShaderApplyFor(instance.materialIndex))) {
                lists_.drawFrameLists.vehicleAlphaAdditive.push_back(&instance);
            } else if (instance.materialIndex < scene_->materials.size() &&
                       scene_->materials[instance.materialIndex].additive) {
                lists_.drawFrameLists.vehicleAdditive.push_back(&instance);
            } else {
                lists_.drawFrameLists.vehicleOpaque.push_back(&instance);
            }
        } else if (!classifyAll) {
            // Its list was copied from the scene's.
        } else if (instance.renderLayer ==
            sandbox::PhysicsSandboxRenderLayer::Background) {
            if (!options_.farClipBackground &&
                (instance.materialIndex >= materials_.modes.size() ||
                 (materials_.modes[instance.materialIndex] != 9 &&
                  materials_.modes[instance.materialIndex] != 43))) {
                continue;
            }
            if (instance.materialIndex < scene_->materials.size() &&
                scene_->materials[instance.materialIndex].transparent) {
                classified.backgroundTransparent.push_back(&instance);
            } else if (instance.materialIndex < scene_->materials.size() &&
                       UsesSourceAlphaAdditiveBlend(
                               EffectiveShaderApplyFor(instance.materialIndex))) {
                classified.backgroundAlphaAdditive.push_back(&instance);
            } else if (instance.materialIndex < scene_->materials.size() &&
                       scene_->materials[instance.materialIndex].additive) {
                classified.backgroundAdditive.push_back(&instance);
            } else {
                classified.backgroundOpaque.push_back(&instance);
            }
        } else if (instance.dynamicCloud) {
            if (frame.diagnostics.cloudDiagnostics) {
                const auto &material =
                        scene_->materials[instance.materialIndex];
                const auto &cloudMesh =
                        scene_->meshes[instance.meshIndex];
                float cloudSpriteSizeMinimum =
                        std::numeric_limits<float>::max();
                float cloudSpriteSizeMaximum =
                        std::numeric_limits<float>::lowest();
                for (const auto &vertex : cloudMesh.vertices) {
                    cloudSpriteSizeMinimum = std::min(
                            cloudSpriteSizeMinimum, vertex.normal.x);
                    cloudSpriteSizeMaximum = std::max(
                            cloudSpriteSizeMaximum, vertex.normal.x);
                }
                std::fprintf(stderr,
                             "cloud instance=%zu solid=%u visible=%u "
                             "mesh=%u material=%u bounds="
                             "%g,%g,%g..%g,%g,%g size=%g..%g "
                             "shader=%s model=%s\n",
                             static_cast<std::size_t>(
                                     &instance - scene_->instances.data()),
                             instance.cloudSolidIndex,
                             instance.visible ? 1u : 0u,
                             instance.meshIndex, instance.materialIndex,
                             cloudMesh.boundsMin.x,
                             cloudMesh.boundsMin.y,
                             cloudMesh.boundsMin.z,
                             cloudMesh.boundsMax.x,
                             cloudMesh.boundsMax.y,
                             cloudMesh.boundsMax.z,
                             cloudSpriteSizeMinimum,
                             cloudSpriteSizeMaximum,
                             material.shaderPath.c_str(),
                             material.modelPath.c_str());
            }
            lists_.drawFrameLists.clouds.push_back(&instance);
        } else if (instance.materialIndex < scene_->materials.size() &&
                   scene_->materials[instance.materialIndex].water) {
            classified.water.push_back(&instance);
        } else if (instance.materialIndex < scene_->materials.size() &&
            scene_->materials[instance.materialIndex].transparent) {
            lists_.drawFrameLists.transparent.push_back(&instance);
        } else if (instance.materialIndex < scene_->materials.size() &&
                   UsesSourceAlphaAdditiveBlend(
                           EffectiveShaderApplyFor(instance.materialIndex))) {
            classified.alphaAdditive.push_back(&instance);
        } else if (instance.materialIndex < scene_->materials.size() &&
                   scene_->materials[instance.materialIndex].additive) {
            classified.additive.push_back(&instance);
        } else {
            classified.worldOpaque.push_back(&instance);
        }
    }
    const auto startLineMaterial = [&](const auto *instance,
                                       const char *materialPath) {
        return instance->provenance.blockName ==
                       "StadiumRoadMainStartLine" &&
                instance->materialIndex < scene_->materials.size() &&
                scene_->materials[instance->materialIndex].sourcePath ==
                        materialPath;
    };
    // Per instance, whether it is the start line's logo (1) or road border
    // (2), found once per scene.
    if (lists_.startLineScene != scene_.get() || lists_.startLineParts.size() != scene_->instances.size()) {
        lists_.startLineParts.assign(scene_->instances.size(), 0u);
        for (const auto &instance : scene_->instances) {
            const std::size_t index = static_cast<std::size_t>(&instance - scene_->instances.data());
            if (startLineMaterial(&instance, "Stadium\\Media\\Material\\StadiumStartLogo.Material.Gbx")) {
                lists_.startLineParts[index] = 1u;
            } else if (startLineMaterial(&instance, "Stadium\\Media\\Material\\StadiumRoadBorder.Material.Gbx")) {
                lists_.startLineParts[index] = 2u;
            }
        }
        lists_.startLineScene = scene_.get();
    }
    const auto startLinePart = [&](const auto *instance) {
        return lists_.startLineParts[static_cast<std::size_t>(instance - scene_->instances.data())];
    };
    // A copied opaque list was ordered when it was made.
    auto &classifiedOpaque = classified.worldOpaque;
    const auto startLogo = !classifyAll ? classifiedOpaque.end() : std::find_if(
            classifiedOpaque.begin(), classifiedOpaque.end(), [&](const auto *instance) { return startLinePart(instance) == 1u; });
    const auto startRoadBorder = !classifyAll ? classifiedOpaque.end() : std::find_if(
            classifiedOpaque.begin(), classifiedOpaque.end(), [&](const auto *instance) { return startLinePart(instance) == 2u; });
    if (startLogo != classifiedOpaque.end() &&
        startRoadBorder != classifiedOpaque.end() && startRoadBorder < startLogo) {
        // The native static-solid batch submits the logo first, followed by
        // the shared road-border batch that owns their coplanar edge.
        std::iter_swap(startLogo, startRoadBorder);
    }
    // Opaque draws grouped by material. A texture binding change makes the
    // driver revalidate every sampler the race program declares on the next
    // draw, and in native order most draws change textures. Each placed
    // block's draws keep their relative order, so its coplanar parts still
    // resolve as natively; between blocks only exact depth ties can change,
    // a few pixels per frame. The order is kept while the opaque list is.
#ifdef FOREVERVIEWER_AUTHORED_SHADERS
    // With the game's programs, the shader keepers' order (qsort with
    // 009564c0: the shader's signed 7-bit priority, word +0x1c bits 19-25;
    // the pixel programs' average instruction tally; the first layer's
    // bitmap, by allocation, here by first load), each keeper's draws in
    // their insertion order.
    if (classifyAll && CACHED_GETENV("FOREVERVIEWER_NATIVE_DRAW_ORDER") == nullptr) {
        if (lists_.classifiedLists.worldOpaque == lists_.opaqueOrderInput) {
            classifiedOpaque = lists_.opaqueOrderOutput;
        } else {
            lists_.opaqueOrderInput = lists_.classifiedLists.worldOpaque;
            const auto keys = KeeperOrderKeys();
            std::vector<std::pair<std::array<std::int64_t, 4>, std::uint32_t>> order;
            order.reserve(lists_.opaqueOrderInput.size());
            for (std::size_t position = 0u; position < lists_.opaqueOrderInput.size(); ++position) {
                const auto material = lists_.opaqueOrderInput[position]->materialIndex;
                order.emplace_back(material < keys.size() ? keys[material]
                                                          : std::array<std::int64_t, 4>{0, 0, INT64_MAX, material},
                                   static_cast<std::uint32_t>(position));
            }
            std::sort(order.begin(), order.end());
            lists_.opaqueOrderOutput.clear();
            for (const auto &entry : order) lists_.opaqueOrderOutput.push_back(lists_.opaqueOrderInput[entry.second]);
            classifiedOpaque = lists_.opaqueOrderOutput;
        }
    } else
#endif
    if (classifyAll && CACHED_GETENV("FOREVERVIEWER_NATIVE_DRAW_ORDER") == nullptr) {
        if (lists_.classifiedLists.worldOpaque == lists_.opaqueOrderInput) {
            classifiedOpaque = lists_.opaqueOrderOutput;
        } else {
            lists_.opaqueOrderInput = lists_.classifiedLists.worldOpaque;
            // Within a material, draws of one mesh are consecutive, so that
            // they go as instances of one draw (FOREVERVIEWER_INSTANCE_ORDER=0:
            // by position only).
            static const bool meshOrder = [] {
                const char *value = std::getenv("FOREVERVIEWER_INSTANCE_ORDER");
                return value == nullptr || std::strcmp(value, "0") != 0;
            }();
            // Level 16 bits, material 24, mesh 24; then position.
            std::vector<std::pair<std::uint64_t, std::uint32_t>> keys;
            keys.reserve(lists_.classifiedLists.worldOpaque.size());
            for (std::size_t position = 0u; position < lists_.classifiedLists.worldOpaque.size(); ++position) {
                const auto *instance = lists_.classifiedLists.worldOpaque[position];
                const std::uint32_t chain = lists_.instanceChains[
                        static_cast<std::size_t>(instance - scene_->instances.data())];
                const std::uint64_t level = std::min<std::uint32_t>(lists_.chainPositions[chain]++, 0xffffu);
                const std::uint64_t mesh = meshOrder ? instance->meshIndex & 0xffffffu : 0u;
                keys.emplace_back((level << 48u) |
                                  (static_cast<std::uint64_t>(instance->materialIndex & 0xffffffu) << 24u) | mesh,
                                  static_cast<std::uint32_t>(position));
            }
            for (const auto *instance : lists_.classifiedLists.worldOpaque) {
                lists_.chainPositions[lists_.instanceChains[static_cast<std::size_t>(
                        instance - scene_->instances.data())]] = 0u;
            }
            std::sort(keys.begin(), keys.end());
            lists_.opaqueOrderOutput.clear();
            for (const auto &key : keys) {
                lists_.opaqueOrderOutput.push_back(lists_.opaqueOrderInput[key.second]);
            }
            classifiedOpaque = lists_.opaqueOrderOutput;
        }
    }
    if (classifyAll) {
        classified.clouds = lists_.drawFrameLists.clouds;
        classified.transparent = lists_.drawFrameLists.transparent;
        lists_.classifiedKey = classifyKey;
    }
}

#ifdef FOREVERVIEWER_AUTHORED_SHADERS
// Per material, its shader keeper's sort key: priority, pixel instruction
// tally, first bitmap's load order, then the keeper itself (its draws stay
// together). Materials the game's programs do not draw come last.
std::vector<std::array<std::int64_t, 4>> Renderer::KeeperOrderKeys() const {
    std::vector<std::array<std::int64_t, 4>> keys(scene_->materials.size(),
            std::array<std::int64_t, 4>{0, 0, INT64_MAX, INT64_MAX});
    std::unordered_map<const void *, std::int64_t> bitmapOrder, keeperOrder;
    for (std::size_t material = 0u; material < scene_->materials.size(); ++material) {
        CPlugShader *shader = nullptr;
        std::uint32_t tally = 0u;
        if (material < materials_.authoredWorld.size() && materials_.authoredWorld[material]) {
            const auto &pass = *materials_.authoredWorld[material];
            shader = &pass.Shader();
            if (const auto *pixel = pass.Pass() ? dynamic_cast<const AuthoredShaderGpu *>(pass.Pass()->FileGpu(1u)) : nullptr;
                    pixel && pixel->CompiledProgram())
                tally = pixel->CompiledProgram()->stage.InstructionSlots();
        } else if (material < materials_.authoredFixed.size() && materials_.authoredFixed[material]) {
            shader = materials_.authoredFixed[material]->Shader();
        }
        if (shader == nullptr) continue;
        const std::int32_t word = static_cast<std::int32_t>(shader->Requirement().RenderStateWord(0u));
        const std::int64_t priority = static_cast<std::int32_t>(static_cast<std::uint32_t>(word) << 6u) >> 25;
        std::int64_t bitmap = 0;
        if (shader->GetBitmapAdrToRenderCount() != 0u) {
            if (const auto *address = shader->GetBitmapAdrToRenderFromId(0u); address && address->Bitmap())
                bitmap = bitmapOrder.try_emplace(address->Bitmap(), static_cast<std::int64_t>(bitmapOrder.size() + 1u))
                                 .first->second;
        }
        const std::int64_t keeper = keeperOrder.try_emplace(shader, static_cast<std::int64_t>(keeperOrder.size()))
                                            .first->second;
        keys[material] = {priority, static_cast<std::int64_t>(tally), bitmap, keeper};
    }
    return keys;
}
#endif

// Whether the game draws a material's opaque visuals with the
// alpha-tested ones, after the vehicle marks and the sky: its shader's
// first render state word, bit 7 (set on the alpha-tested grids, fences
// and awnings, clear on the road beside them). Without the game's shader:
// the material's own alpha test.
bool Renderer::MaterialDrawsAlphaTested(std::uint32_t material) const {
#ifdef FOREVERVIEWER_AUTHORED_SHADERS
    const CPlugShader *shader = nullptr;
    if (material < materials_.authoredWorld.size() && materials_.authoredWorld[material])
        shader = &materials_.authoredWorld[material]->Shader();
    else if (material < materials_.authoredFixed.size() && materials_.authoredFixed[material])
        shader = materials_.authoredFixed[material]->Shader();
    if (shader != nullptr) return (shader->Requirement().RenderStateWord(0u) & 0x80u) != 0u;
#endif
    return NativeAlphaTest(scene_->materials[material], true, EffectiveShaderApplyFor(material)).compare != 6;
}

// A material's shader apply fields as its draws take them.
std::uint32_t Renderer::EffectiveShaderApplyFor(std::uint32_t materialIndex) const {
    return materials_.effectiveShaderApplyFields[materialIndex].value_or(scene_->materials[materialIndex].shaderApplyField);
}

}  // namespace foreverviewer
