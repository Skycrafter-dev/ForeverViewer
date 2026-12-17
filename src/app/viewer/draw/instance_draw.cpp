#include "app/viewer/lighting/headlights.h"
#include "engine/rendering/native_shadow_factor.h"
#include "app/viewer/game_batch.h"
#ifdef FOREVERVIEWER_AUTHORED_SHADERS
#include "app/viewer/authored_shader_pipeline.h"
#endif
#include "app/viewer/draw/texture_unit_bindings.h"
#include "app/viewer/draw/material_helpers.h"
#include "app/viewer/draw/sprite_sorting.h"
#include "app/viewer/draw/world_vertex_layout.h"
#include "app/viewer/draw_profile.h"
#include "app/viewer/frame/frame_camera.h"
#include "app/viewer/frame/frame_clock.h"
#include "app/viewer/frame/frame_context.h"
#include "app/viewer/frame/instance_poses.h"
#include "app/viewer/frame/instance_visibility.h"
#include "app/viewer/frame/mip_selection.h"
#include "app/viewer/hud_timer.h"
#include "app/viewer/instance_derived_values.h"
#include "app/viewer/lighting/local_lights.h"
#include "app/viewer/native_bay_interior.h"
#include "app/viewer/native_camera_projection.h"
#include "app/viewer/native_capture_lighting.h"
#include "app/viewer/native_cloud_light_occ.h"
#include "app/viewer/native_deferred_prepass.h"
#include "app/viewer/native_fixed_sky.h"
#include "app/viewer/native_main_raster.h"
#include "app/viewer/native_packed_geometry.h"
#include "app/viewer/native_screen_texture.h"
#include "app/viewer/native_shader_pass_samplers.h"
#include "app/viewer/native_shader_uv.h"
#include "app/viewer/native_surface_sampler.h"
#include "app/viewer/native_vehicle_raster.h"
#include "app/viewer/native_visual_projection.h"
#include "app/viewer/native_warp_screen.h"
#include "app/viewer/native_water_eye.h"
#include "app/viewer/native_water_parameters.h"
#include "app/viewer/native_water_stencil.h"
#include "app/viewer/native_water_targets.h"
#include "app/viewer/native_world_specular.h"
#include "app/viewer/native_world_sprite.h"
#include "app/viewer/render_diagnostics.h"
#include "app/viewer/renderer.h"
#include "app/viewer/renderer_mesh.h"
#include "app/viewer/renderer_shared.h"
#include "app/viewer/renderer_texture.h"
#include "app/viewer/renderer_vehicle_shadows.h"
#include "app/viewer/renderer_water_capture.h"
#include "app/viewer/scene_animation_clock.h"
#include "app/viewer/standalone_lightmap_baker.h"
#include "app/viewer/vdep_fence.h"
#include "app/viewer/vehicle/vehicle_frame.h"
#include "app/viewer/vehicle_light_from_map.h"
#include "app/viewer/vehicle/light_from_map_camera.h"
#include "format/archive/archive_class_ids.h"
#include "app/viewer/water_height_normal.h"
#include "app/viewer/world_fog.h"
#include "app/viewer/world_light_binding.h"
#include "app/viewer/world_packets.h"
#include "engine/rendering/native_sprite_geometry.h"
#include "engine/rendering/native_water_fog.h"
#include "engine/rendering/native_water_geometry.h"
#include "engine/resources/plug_file_img.h"

#ifdef FOREVERVIEWER_AUTHORED_SHADERS
#include "app/viewer/authored_prelight.h"
#include "app/viewer/authored_tselfi.h"
#include "app/viewer/authored_world_pass.h"
#include "app/viewer/crowd/crowd_capture.h"
#include "app/viewer/draw/game_values_gpu.h"
#include "app/viewer/authored_std_gpu_pass.h"
#include "app/viewer/native_world_fixed_state.h"
#include "app/viewer/authored_fixed_pass.h"
#include "app/viewer/scene_adapter_time.h"
#endif

#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <chrono>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <map>
#include <mutex>
#include <string_view>

namespace foreverviewer {

namespace sandbox = forevervalidator::experimental;

namespace {

// Whether index is in one of list's ranges ("3,10-20,7"; the list ends at
// the first entry that is not a number).
bool ListedIndex(const char *list, std::size_t index) {
    const char *cursor = list;
    while (*cursor != '\0') {
        char *end = nullptr;
        const std::size_t first = static_cast<std::size_t>(std::strtoull(cursor, &end, 10));
        std::size_t last = first;
        if (end != cursor && *end == '-') {
            cursor = end + 1;
            last = static_cast<std::size_t>(std::strtoull(cursor, &end, 10));
        }
        if (end == cursor) break;
        if (index >= first && index <= last) return true;
        cursor = *end == ',' ? end + 1 : end;
    }
    return false;
}

// Whether this part uses the separately posed ghost's own light box.
bool GhostOwnLighting(const sandbox::PhysicsSandboxRenderInstance &instance, const FrameContext &frame) {
    return frame.ghostLights != nullptr && instance.dynamicVehicleIndex == 1u && frame.poses.Ghost().present;
}

}  // namespace

inline bool Renderer::HasTexture(std::int32_t index) const {
    return index >= 0 && static_cast<std::size_t>(index) < textures_.size() &&
           textures_[static_cast<std::size_t>(index)].name != 0u;
}

// The instance's local lights (point and spot, nearest and faded as the
// game's ComputeCorpusLighted) set for its draw; returns the capture's
// lighting (whether projectors light it).
NativeCaptureLighting Renderer::SetInstanceLights(vk::DrawState &ds, const sandbox::PhysicsSandboxRenderInstance &instance,
                                                 const FrameContext &frame, std::size_t instanceIndex,
                                                 const glm::mat4 &model, InstanceDynamics *dynamics,
                                                 const glm::vec3 &worldCenter, const glm::vec3 &lightReference,
                                                 const glm::vec3 &localHalfExtent,
                                                 std::vector<LightCandidate> *selected) {
    thread_local std::vector<LightCandidate> pointLightCandidates;
    thread_local std::vector<LightCandidate> spotLightCandidates;
    thread_local std::vector<LightCandidate> lightCandidates;
    pointLightCandidates.clear();
    spotLightCandidates.clear();
    const CachedStaticLights *cachedLights =
            instanceIndex < staticLightInteractions_.size() &&
            staticLightInteractions_[instanceIndex].valid
            ? &staticLightInteractions_[instanceIndex] : nullptr;
    // Lights bound to mip levels come and go with the camera.
    if (dynamics != nullptr && (cachedLights == nullptr || cachedLights->hasMipBindings)) {
        dynamics->uncacheable = true;
    }
    if (cachedLights != nullptr) {
        const auto appendCached = [&](const auto &cached,
                                      auto *candidates) {
            for (const auto &candidate : cached) {
                const auto &light = scene_->lights[candidate.lightIndex];
                if (cachedLights->hasMipBindings &&
                    !frame.mips.BindingsActive(light.mipBindings)) {
                    continue;
                }
                candidates->push_back({candidate.score, candidate.weight,
                                       candidate.intersects, &light});
            }
        };
        appendCached(cachedLights->point, &pointLightCandidates);
        appendCached(cachedLights->spot, &spotLightCandidates);
    } else {
        const glm::vec3 corpusLocalHalf = instance.dynamicVehicle
                ? frame.vehicle.lightLocalHalf : localHalfExtent;
        const glm::mat3 corpusRotation(model);
        const glm::vec3 corpusWorldHalf =
                glm::mat3(glm::abs(corpusRotation[0]),
                          glm::abs(corpusRotation[1]),
                          glm::abs(corpusRotation[2])) *
                corpusLocalHalf;
        // (A vehicle's parts: around its own light box, the ghost car's
        // its own.)
        const bool ghost = instance.dynamicVehicle && GhostOwnLighting(instance, frame);
        const VehicleLights &vehicleLights = ghost ? *frame.ghostLights : frame.vehicleLights;
        const glm::vec3 corpusCenter = !instance.dynamicVehicle ? worldCenter
                : ghost ? frame.vehicle.ghostLightPosition : frame.vehicle.lightPosition;
        const float corpusRadius = glm::length(corpusLocalHalf);
        // The frame's vehicle lights (see VehicleLight) serve unscaled
        // parts; other parts test every light.
        const bool vehicleListed = instance.dynamicVehicle &&
                glm::all(glm::lessThanEqual(corpusWorldHalf, glm::vec3(vehicleLights.reach)));
        if (vehicleListed) {
            for (const VehicleLight &vehicleLight : vehicleLights.lights) {
                const auto &light = *vehicleLight.candidate.light;
                if (!frame.mips.BindingsActive(light.mipBindings)) continue;
                if (glm::any(glm::greaterThan(vehicleLight.centerDelta,
                                              corpusWorldHalf + glm::vec3(light.radius)))) {
                    continue;
                }
                (light.type == sandbox::PhysicsSandboxRenderLightType::Spot
                         ? spotLightCandidates : pointLightCandidates).push_back(vehicleLight.candidate);
            }
        }
        const auto considerLight = [&](const sandbox::PhysicsSandboxRenderLight &light) {
            if (!frame.mips.BindingsActive(light.mipBindings)) {
                return;
            }
            const char *localLightSubset = frame.diagnostics.localLightSubset;
            if (instance.dynamicVehicle && localLightSubset != nullptr &&
                ((std::strcmp(localLightSubset, "big") == 0 &&
                  light.sourcePath.find("StadiumspotBig") ==
                          std::string::npos) ||
                 (std::strcmp(localLightSubset, "small") == 0 &&
                  light.sourcePath.find("StadiumspotCP") ==
                          std::string::npos))) {
                return;
            }
            const float lightRadius = light.radius;
            if (light.dynamicVehicle || (light.nightOnly && !mood_.isNight) ||
                (light.flags & 1u) == 0u ||
                !(lightRadius > 0.0f) ||
                !(light.interactionBoundsRadius > 0.0f)) {
                return;
            }
            const glm::vec3 lightPosition{
                    light.position.x, light.position.y, light.position.z};
            // AddInteractLights first intersects the corpus' world-aligned
            // box with an axis-aligned light-radius box. ComputeCorpusLighted
            // then sorts every broad-phase candidate, including the first
            // non-intersecting one used to fade the last selected light.
            const glm::vec3 centerDelta = glm::abs(
                    lightPosition - corpusCenter);
            if (glm::any(glm::greaterThan(
                        centerDelta,
                        corpusWorldHalf + glm::vec3(lightRadius)))) {
                return;
            }
            const float centerDistance = glm::length(
                    lightPosition - lightReference);
            bool intersects = centerDistance < lightRadius + corpusRadius;
            if (intersects &&
                light.type ==
                        sandbox::PhysicsSandboxRenderLightType::Spot) {
                intersects = NativeSphereIntersectsSpotCapCone(
                        light, lightReference, corpusRadius);
            }
            auto &candidates = light.type ==
                            sandbox::PhysicsSandboxRenderLightType::Spot
                    ? spotLightCandidates : pointLightCandidates;
            const bool spotMiss = light.type ==
                            sandbox::PhysicsSandboxRenderLightType::Spot &&
                    !intersects;
            candidates.push_back(
                    {spotMiss ? std::numeric_limits<float>::max()
                              : centerDistance / lightRadius,
                     1.0f, intersects, &light});
        };
        thread_local std::vector<std::uint32_t> nearby;
        if (!vehicleListed && !instance.dynamicVehicle && !lightGrid_.starts.empty() &&
            lightGridQuery(corpusCenter - corpusWorldHalf, corpusCenter + corpusWorldHalf, nearby)) {
            // The lights whose box reaches the corpus' cells, in order.
            for (const std::uint32_t index : nearby) considerLight(scene_->lights[index]);
        } else if (!vehicleListed) {
            for (const auto &light : scene_->lights) considerLight(light);
        }
    }
    constexpr std::size_t MaximumLightsPerType = 8u;
    const auto sortAndFade = [=](
            std::vector<LightCandidate> *candidates) {
        std::stable_sort(
                candidates->begin(), candidates->end(),
                [](const LightCandidate &lhs,
                   const LightCandidate &rhs) {
                    return lhs.score < rhs.score;
                });
        const std::size_t intersectingCount = static_cast<std::size_t>(
                std::count_if(candidates->begin(), candidates->end(),
                              [](const LightCandidate &candidate) {
                    return candidate.intersects;
                }));
        const std::size_t selectedCount = std::min(
                MaximumLightsPerType, intersectingCount);
        // ComputeCorpusLighted writes one transition scalar beside each
        // hardware light. Slot zero keeps one. Every later selected slot
        // uses its sorted neighbors when a following broad-phase
        // candidate exists, including the first unselected candidate.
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
    const std::size_t pointBroadphaseCandidateCount =
            cachedLights != nullptr && !cachedLights->hasMipBindings
            ? cachedLights->pointBroadphaseCount
            : pointLightCandidates.size();
    const std::size_t spotBroadphaseCandidateCount =
            cachedLights != nullptr && !cachedLights->hasMipBindings
            ? cachedLights->spotBroadphaseCount
            : spotLightCandidates.size();
    if (cachedLights == nullptr || cachedLights->hasMipBindings) {
        sortAndFade(&pointLightCandidates);
        sortAndFade(&spotLightCandidates);
    }
    lightCandidates.clear();
    lightCandidates.insert(lightCandidates.end(),
                           pointLightCandidates.begin(),
                           pointLightCandidates.end());
    lightCandidates.insert(lightCandidates.end(),
                           spotLightCandidates.begin(),
                           spotLightCandidates.end());
    constexpr std::size_t MaximumLocalLights =
            MaximumLightsPerType * 2u;
    const std::size_t lightCount =
            frame.diagnostics.noLocalLights ? 0u : lightCandidates.size();
    if (const char *value = frame.diagnostics.instanceInfo) {
        if (instanceIndex == static_cast<std::size_t>(
                                     std::strtoull(value, nullptr, 10))) {
            std::fprintf(stderr,
                         "viewer draw instance[%zu] local-lights=%zu\n",
                         instanceIndex, lightCount);
            for (std::size_t index = 0u; index < lightCount; ++index) {
                const auto &light = *lightCandidates[index].light;
                std::fprintf(stderr,
                             "viewer draw instance[%zu] light[%zu] "
                             "type=%d position=%g,%g,%g radius=%g "
                             "color=%g,%g,%g flags=%08x projector=%s "
                             "source=%s\n",
                             instanceIndex, index,
                             static_cast<int>(light.type),
                             light.position.x, light.position.y,
                             light.position.z, light.radius,
                             light.color.x, light.color.y, light.color.z,
                             light.flags,
                             light.projectorBitmapPath.c_str(),
                             light.sourcePath.c_str());
            }
        }
    }
    if (instance.dynamicVehicle && frame.diagnostics.diagnostics) {
        static std::atomic<bool> reportedVehicleLights{false};
        if (!reportedVehicleLights) {
            std::fprintf(stderr,
                         "vehicle interacting lights point-broad=%zu "
                         "spot-broad=%zu total=%zu selected=%zu\n",
                         pointBroadphaseCandidateCount,
                         spotBroadphaseCandidateCount,
                         lightCandidates.size(), lightCount);
            for (std::size_t index = 0u; index < lightCount; ++index) {
                const auto &light = *lightCandidates[index].light;
                std::fprintf(stderr,
                             "vehicle light[%zu] type=%d position=%g,%g,%g "
                             "direction=%g,%g,%g radius=%g specRadius=%g "
                             "shadowRadius=%g color=%g,%g,%g "
                             "specular=%g,%g,%g flags=%08x inner=%g "
                             "outer=%g falloff=%g shadowIntensity=%g "
                             "shadowColor=%g,%g,%g "
                             "score=%g weight=%g\n",
                             index, static_cast<int>(light.type),
                             light.position.x, light.position.y,
                             light.position.z, light.direction.x,
                             light.direction.y, light.direction.z,
                             light.radius, light.specularRadius,
                             light.shadowRadius, light.color.x, light.color.y,
                             light.color.z, light.specularColor.x,
                             light.specularColor.y,
                             light.specularColor.z, light.flags,
                             light.innerCosine,
                             light.outerCosine, light.falloff,
                             light.shadowIntensity,
                             light.shadowColor.x, light.shadowColor.y,
                             light.shadowColor.z,
                             lightCandidates[index].score,
                             lightCandidates[index].weight);
            }
            std::size_t hemiIndex = 0u;
            for (const auto &light : scene_->lights) {
                if ((light.flags & 8u) == 0u || light.dynamicVehicle ||
                    (light.nightOnly && !mood_.isNight) ||
                    !(light.specularRadius > 0.0f)) {
                    continue;
                }
                const glm::vec3 lightPosition{
                        light.position.x, light.position.y,
                        light.position.z};
                const glm::vec3 delta = lightPosition -
                        frame.vehicle.hemiPosition;
                const float distanceSquared = glm::dot(delta, delta);
                if (!(distanceSquared >= 0.001f) ||
                    distanceSquared >= light.specularRadius *
                            light.specularRadius) {
                    continue;
                }
                const glm::vec3 direction = delta /
                        std::sqrt(distanceSquared);
                float attenuation = 1.0f - distanceSquared /
                        (light.specularRadius * light.specularRadius);
                if (light.type ==
                        sandbox::PhysicsSandboxRenderLightType::Spot) {
                    const float coneDot = glm::dot(
                            direction,
                            -glm::vec3(light.direction.x,
                                       light.direction.y,
                                       light.direction.z));
                    if (coneDot < light.outerCosine) continue;
                    if (coneDot < light.innerCosine) {
                        const float cone =
                                (coneDot - light.outerCosine) /
                                (light.innerCosine -
                                 light.outerCosine);
                        attenuation *= std::pow(cone, light.falloff);
                    }
                }
                if (attenuation < 0.001f) continue;
                std::fprintf(stderr,
                             "vehicle hemi candidate[%zu] position=%g,%g,%g "
                             "direction=%g,%g,%g attenuation=%g "
                             "color=%g,%g,%g path=%s\n",
                             hemiIndex++, light.position.x,
                             light.position.y, light.position.z,
                             direction.x, direction.y, direction.z,
                             attenuation,
                             std::clamp(light.specularColor.x * attenuation,
                                        0.0f, 1.0f),
                             std::clamp(light.specularColor.y * attenuation,
                                        0.0f, 1.0f),
                             std::clamp(light.specularColor.z * attenuation,
                                        0.0f, 1.0f),
                             light.sourcePath.c_str());
            }
            reportedVehicleLights = true;
        }
    }
    std::array<glm::vec4, MaximumLocalLights> lightColors{};
    std::array<glm::vec4, MaximumLocalLights> lightPositions{};
    std::array<glm::vec4, MaximumLocalLights> lightDirections{};
    std::array<std::int32_t, MaximumLocalLights> lightIsSpot{};
    std::array<float, MaximumLocalLights> lightFalloffs{};
    for (std::size_t index = 0u; index < lightCount; ++index) {
        const auto &light = *lightCandidates[index].light;
        const glm::vec3 lightColor{
                light.color.x, light.color.y, light.color.z};
        const float lightRadius = light.radius;
        const float inverseRadiusSquared =
                1.0f / (lightRadius * lightRadius);
        const float inverseCosineRange = 1.0f / std::max(
                light.innerCosine - light.outerCosine, 1e-5f);
        lightColors[index] = {
                lightColor.x,
                lightColor.y,
                lightColor.z,
                inverseRadiusSquared};
        lightPositions[index] = {
                light.position.x, light.position.y, light.position.z,
                inverseCosineRange};
        lightDirections[index] = {
                light.direction.x, light.direction.y,
                light.direction.z, light.outerCosine};
        lightIsSpot[index] =
                light.type == sandbox::PhysicsSandboxRenderLightType::Spot
                ? 1 : 0;
        lightFalloffs[index] = light.falloff;
    }
    const auto *captureLightingRender = frame.pass.water.bitmap ? frame.pass.water.bitmap->RenderPayload() : nullptr;
    const auto captureLightingFlags = captureLightingRender ? captureLightingRender->NativeFlags()[0] : 0u;
    const NativeCaptureLighting captureLighting = captureLightingRender
            ? NativePlanarCaptureLighting(captureLightingFlags,
                    NativeTextureCaptureLighting(captureLightingFlags, 1u, 1u))
            : NativeCaptureLighting{1u, 1u};
    if (selected != nullptr) {
        selected->clear();
        if (captureLighting.projectors && !instance.funcTreeAnimation)
            selected->assign(lightCandidates.begin(), lightCandidates.begin() + static_cast<std::ptrdiff_t>(lightCount));
    }
    return captureLighting;
}

// The units' samplers as the material's sampler bindings and the display's
// filtering give them (anisotropy, trilinear, address modes).
void Renderer::SetInstanceSamplers(vk::DrawState &ds, const FrameContext &frame, TextureUnitBindings &units,
                                   const sandbox::PhysicsSandboxRenderInstance &instance,
                                   const sandbox::PhysicsSandboxRenderMaterial &instanceMaterial,
                                   const MaterialTables::TextureIndices &textures, int materialMode,
                                   bool nativeWarpLighting, bool nativeStartLogo, bool nativeRoadMain, bool transparent) {
    const auto worldSamplerBindings =
            NativeWorldMaterialSamplerBindings(materialMode);
    const bool worldSamplerAnisotropy =
            !worldSamplerBindings.front().samplerName.empty() &&
            frame.anisotropicFilteringSupported;
    const auto requestsAnisotropy = [&](std::string_view samplerName,
                                        std::int32_t index) {
        const auto &bitmaps =
                scene_->materials[instance.materialIndex].bitmaps;
        const auto sampler = std::find_if(
                bitmaps.begin(), bitmaps.end(), [&](const auto &bitmap) {
                    return bitmap.samplerName == samplerName;
                });
        if (sampler != bitmaps.end()) {
            return NativeWorldUsesAnisotropicSampler(
                    sampler->archivedSamplerFlags,
                    sampler->archivedFlags50);
        }
        return HasTexture(index) &&
                textures_[static_cast<std::size_t>(index)].anisotropic;
    };
    const bool promoteWorldTrilinear = NativeWorldPromotesTrilinear(
            nativeWarpLighting, nativeStartLogo, transparent);
    const auto worldSamples = [&](std::string_view samplerName,
                                  std::int32_t index, float maximum) {
        return NativeWorldSamplerAnisotropy(
                requestsAnisotropy(samplerName, index), promoteWorldTrilinear,
                static_cast<float>(options_.anisotropicSampleCount), maximum);
    };
    // Mode 4's first two texture roles are Advert and Mask, not the
    // Diffuse and Normal roles used by the world specular family.
    const bool screenMaterial = materialMode == 4;
    // Sampling this draw gives a material texture on a unit: its own,
    // changed for the draw only.
    const auto textureSamplingAt = [&](std::uint32_t unit, std::int32_t index) -> vk::SamplerDesc * {
        if (!HasTexture(index)) return nullptr;
        units.Activate(unit);
        units.Bind(false, textures_[static_cast<std::size_t>(index)].name);
        return &units.Sampling(*gpu_);
    };
    const auto samplerTextureIndex = [&](unsigned unit) -> std::int32_t {
        switch (unit) {
        case 0u: return textures.diffuse;
        case 2u: return textures.normal;
        case 3u: return textures.specular;
        case 4u: return textures.selfIllum;
        case 9u: return textures.blend2;
        case 10u: return textures.translucent;
        case 14u: return textures.mask;
        default: return -1;
        }
    };
    if (materialMode == 22) {
        constexpr std::array<VkSamplerAddressMode, 4u> addresses{
                VK_SAMPLER_ADDRESS_MODE_REPEAT, VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT,
                VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER};
        for (std::size_t i = 0u; i < worldSamplerBindings.size(); ++i) {
            const auto &binding = worldSamplerBindings[i];
            const auto index = samplerTextureIndex(binding.textureUnit);
            if (binding.samplerName.empty() || !HasTexture(index)) continue;
            const auto sampler = std::find_if(
                    instanceMaterial.bitmaps.begin(), instanceMaterial.bitmaps.end(),
                    [&](const auto &bitmap) {
                        return bitmap.samplerName == binding.samplerName;
                    });
            if (sampler == instanceMaterial.bitmaps.end()) continue;
            // VDep's FenceA and FadeXZ inherit independent bitmap defaults.
            const auto address = NativeWorldSamplerAddress(
                    sampler->archivedSamplerFlags, sampler->archivedFlags4c);
            vk::SamplerDesc &sampling = *textureSamplingAt(binding.textureUnit, index);
            sampling.addressU = addresses[address[0]];
            sampling.addressV = addresses[address[1]];
            sampling.lodBias = NativeWorldSamplerLodBias(
                    sampler->archivedSamplerFlags,
                    sampler->archivedMipMapLodBias,
                    sampler->archivedBitmapMipMapLodBias);
        }
    }
    if (materialMode == 11 || materialMode == 29) {
        // Diff [Fresnel] DiffA X2's Borders map keeps its own bitmap
        // addressing (Speed's parking marks mirror; their UVs leave 0..1).
        constexpr std::array<VkSamplerAddressMode, 4u> addresses{
                VK_SAMPLER_ADDRESS_MODE_REPEAT, VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT,
                VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER};
        const auto borders = std::find_if(instanceMaterial.bitmaps.begin(), instanceMaterial.bitmaps.end(),
                [](const auto &bitmap) { return bitmap.samplerName == "Borders"; });
        if (borders != instanceMaterial.bitmaps.end()) {
            if (vk::SamplerDesc *sampling = textureSamplingAt(9u, textures.blend2)) {
                const auto address = NativeWorldSamplerAddress(borders->archivedSamplerFlags, borders->archivedFlags4c);
                sampling->addressU = addresses[address[0]];
                sampling->addressV = addresses[address[1]];
            }
        }
    }
    if (worldSamplerAnisotropy) {
        const float maximum = frame.maximumAnisotropy;
        for (const auto &binding : worldSamplerBindings) {
            if (binding.samplerName.empty()) continue;
            const std::int32_t index = samplerTextureIndex(binding.textureUnit);
            if (vk::SamplerDesc *sampling = textureSamplingAt(binding.textureUnit, index)) {
                sampling->anisotropy = worldSamples(binding.samplerName, index, maximum);
            }
        }
    }
    const auto setTextureAddress = [&](std::uint32_t unit, std::int32_t index,
                                       VkSamplerAddressMode wrapS, VkSamplerAddressMode wrapT) {
        if (vk::SamplerDesc *sampling = textureSamplingAt(unit, index)) {
            sampling->addressU = wrapS;
            sampling->addressV = wrapT;
        }
    };
    if (materialMode == 5 || materialMode == 36) {
        // The native start-road draw is intentionally asymmetric:
        // stages 0-2 wrap U but clamp V. This keeps its mirrored mesh
        // seam on the neutral top row instead of blending the green
        // opposite edge. Other mode-5 maps wrap both axes, while the
        // start logo clamps both.
        const VkSamplerAddressMode wrapS = nativeStartLogo
                ? VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE : VK_SAMPLER_ADDRESS_MODE_REPEAT;
        const VkSamplerAddressMode wrapT = nativeStartLogo || nativeRoadMain
                ? VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE : VK_SAMPLER_ADDRESS_MODE_REPEAT;
        setTextureAddress(0u, textures.diffuse, wrapS, wrapT);
        setTextureAddress(2u, textures.normal, wrapS, wrapT);
        setTextureAddress(3u, textures.specular, wrapS, wrapT);
    }
    // The native PC3 Fresnel sampler clamps grazing view directions, as
    // both captured vehicle Fresnel stages do (Repeat wraps negative
    // reflected Z on the side glass).
    if ((NativeWorldUsesClampedFresnel(materialMode) && HasTexture(textures.fresnel)) ||
        materialMode == 7 || materialMode == 8) {
        setTextureAddress(7u, textures.fresnel, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                          VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);
    }
    units.Activate(0u);
    const auto surfaceSamplerBindings = NativeWorldSurfaceSamplerBindings(materialMode);
    for (std::size_t slot = 0; slot < surfaceSamplerBindings.size(); ++slot) {
        const auto &sampler = materials_.surfaceSamplers[instance.materialIndex][slot];
        if (sampler) units.BindSampler(surfaceSamplerBindings[slot].textureUnit, sampler);
    }
    const auto classicSamplerBindings = NativeWorldClassicSamplerBindings(materialMode);
    for (std::size_t slot = 0u; slot < classicSamplerBindings.size(); ++slot) {
        if (!classicSamplerBindings[slot].samplerName.empty())
            units.BindSampler(classicSamplerBindings[slot].textureUnit,
                        materials_.classicSamplers[instance.materialIndex][slot]);
    }
    const auto waterSamplerBindings = NativeWorldWaterSamplerBindings(materialMode);
    for (std::size_t slot = 0u; slot < waterSamplerBindings.size(); ++slot) {
        if (!waterSamplerBindings[slot].samplerName.empty())
            units.BindSampler(waterSamplerBindings[slot].textureUnit,
                        materials_.waterSamplers[instance.materialIndex][slot]);
    }
    if (materialMode == 60 || materialMode == 63 || materialMode == 64) {
        // Both native atlas paths clamp U/V with trilinear, non-anisotropic
        // sampling.
        units.BindSampler(0u, cloudAtlasSampler_);
    }
}

// Draws one scene instance with its material into the current pass, through
// the draw state of the thread recording it (the frame's pass state says
// which pass and view).
namespace {
// FOREVERVIEWER_TRACE_DRAW_SPLIT (diagnostic): time spent in DrawInstance
// before the game's programs' branch, and in it, summed over all threads.
std::atomic<std::uint64_t> drawSplitBefore{0}, drawSplitAuthored{0}, drawSplitCount{0};
inline std::uint64_t DrawSplitNow() {
    return static_cast<std::uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count());
}
}  // namespace

void Renderer::DrawInstance(const sandbox::PhysicsSandboxRenderInstance &instance, vk::DrawState &ds,
                            const FrameContext &frame, bool predictGame) {
    static const bool traceSplit = std::getenv("FOREVERVIEWER_TRACE_DRAW_SPLIT") != nullptr;
    const std::uint64_t splitStart = traceSplit ? DrawSplitNow() : 0u;
    const auto setUniform1i = [&](const vk::Constant &slot, std::int32_t value) { ds.Set(slot, value); };
    // The texture units' bindings (see TextureUnitBindings).
    TextureUnitBindings &units = TextureUnitBindings::Begin();
    // The mesh draws from the shared world geometry (so that draws of
    // different meshes can go as one multi-draw).
    bool sharedGeometry = false;
    // The race program's draws of this instance, for GPU culling: its
    // clip matrix and box (flags 0: never culled).
    WorldCullBounds cull;
    bool waterMaskReplacement = false;
    if (CaptureOmits(instance, frame.pass.water, &waterMaskReplacement)) return;
    const std::size_t instanceIndex = static_cast<std::size_t>(
            &instance - scene_->instances.data());
    if (frame.diagnostics.instanceInclude != nullptr && !ListedIndex(frame.diagnostics.instanceInclude, instanceIndex)) {
        return;
    }
    // Clouds beyond a host's shorter far distance stay, at the back of the
    // depth range (their own reach is the race frustum's: FrameCamera).
    ds.DepthClamp(instance.dynamicCloud && frame.camera.cloudFarDistance > frame.camera.farDistance);
    // A member of a packed object another member draws in this list.
    if (instanceIndex < packedDraws_.instanceGroup.size() && packedDraws_.instanceGroup[instanceIndex] >= 0) {
        const auto group = static_cast<std::size_t>(packedDraws_.instanceGroup[instanceIndex]);
        if (packedDraws_.whole[group] == packedDraws_.list && packedDraws_.leader[group] != instanceIndex) return;
    }
#ifdef FOREVERVIEWER_AUTHORED_SHADERS
    // Kept draws of the game's programs: drawn again from here.
    if (predictGame && DrawKeptGameInstance(instance, ds, frame, instanceIndex)) return;
    // A fixed-function material's draws, kept for this pass from here: the
    // key the kept draws are found by, taken before this draw sets its state.
    // (Its layers' time-driven values are not kept: see GameBuiltinReadsLayers.)
    GameStaticValues *fixedKept = nullptr;
    std::uint64_t fixedKey = 0u;
    if (instance.materialIndex < materials_.authoredFixed.size() && materials_.authoredFixed[instance.materialIndex] &&
            !materials_.trafficLightGlows[instance.materialIndex] && GameBatchScope::Active(ds) &&
            instanceIndex < gameStaticValues_.size() && !frame.diagnostics.instanceIds &&
            frame.diagnostics.instanceInfo == nullptr && frame.diagnostics.materialDebug == nullptr &&
            frame.diagnostics.materialFilter == nullptr && GameKeptPass(frame, instance)) {
        fixedKept = &gameStaticValues_[instanceIndex];
        fixedKey = GamePassKey(ds, frame, deferred_.prepassActive && deferred_.stdGpuMode != 0u, instanceIndex);
    }
    // The game's programs bind and draw into this draw's state (a worker's).
    AuthoredTargetScope authoredTarget(ds);
    // A draw that will take the game's programs: the world program's value
    // and texture sets below do nothing (the rest of its state stays). Should
    // it not take them after all, it draws again without (see the end).
    struct ValueSkip {
        vk::DrawState &ds;
        ~ValueSkip() { ds.SuppressValues(nullptr); }
    } valueSkip{ds};
    // (The scene's color pass and the water captures draw the world
    // program's pass, the pre-pass its depth programs.)
    const bool predictedPass = (frame.pass.mainSceneColor || frame.pass.water.capture != nullptr || frame.pass.vdepCapture || frame.pass.sceneBackground ||
                                (deferred_.prepassActive && deferred_.stdGpuMode != 0u)) &&
            (!deferred_.prepassActive || deferred_.stdGpuMode != 0u);
    if (predictGame && predictedPass &&
            !frame.pass.water.fogPass && !headlightPassActive_ && !instance.dynamicVehicle && !instance.dynamicCloud &&
            !frame.diagnostics.instanceIds &&
            ((deferred_.prepassActive && deferred_.stdGpuMode != 0u) ||
             (instance.materialIndex < materials_.authoredWorld.size() && materials_.authoredWorld[instance.materialIndex])) &&
            instance.meshIndex < scene_->meshes.size() && !scene_->meshes[instance.meshIndex].sprite)
        ds.SuppressValues(worldProgram_.program.get());
#endif
    if (frame.diagnostics.instanceExclude != nullptr && ListedIndex(frame.diagnostics.instanceExclude, instanceIndex)) {
        return;
    }
    const char *materialFilter = frame.diagnostics.materialFilter;
    if (materialFilter != nullptr &&
        instance.materialIndex != static_cast<std::uint32_t>(
                std::strtoul(materialFilter, nullptr, 10))) {
        return;
    }
    if (!frame.visibility.DrawEligible(instance) && !(captureAnyLevel && frame.visibility.DrawEligibleAnyLevel(instance))) {
        return;
    }
    const auto &instanceMaterial =
            scene_->materials[instance.materialIndex];
    const MaterialDrawFacts &facts = materials_.drawFacts[instance.materialIndex];
    if (instance.dynamicVehicle) {
        const auto vehicleSunDirection = NativeVehicleShaderSunDirection(
                {mood_.sunDirection[0], mood_.sunDirection[1], mood_.sunDirection[2]});
    } else {
    }
    const glm::mat4 model = frame.poses.Model(instance);
    InstanceDynamics *const dynamics = dynamicsCapture;
    if (dynamics != nullptr) {
        dynamics->instanceIndex = static_cast<std::uint32_t>(instanceIndex);
        dynamics->model = model;
        // The game's programs bind their own constants and streams per draw.
        static const bool gamePrograms = true;
        // (Record form: their draws note their own values, see CapturePacket.)
        dynamics->uncacheable = dynamics->uncacheable || instance.dynamicVehicle || instance.dynamicCloud ||
                instance.funcTreeAnimation.has_value() ||
                (gamePrograms && ((instance.materialIndex < materials_.authoredWorld.size() &&
                                   materials_.authoredWorld[instance.materialIndex]) ||
                                  (instance.materialIndex < materials_.authoredFixed.size() &&
                                   materials_.authoredFixed[instance.materialIndex])));
    }
#ifdef FOREVERVIEWER_AUTHORED_SHADERS
    // A predicted draw through the game's programs of a static world object
    // in the scene pass: from only what it reads.
    static const bool traceTimes = CACHED_GETENV("FOREVERVIEWER_TRACE_GAME_TIMES") != nullptr;
    static std::atomic<std::uint64_t> fastNs{0}, fastDraws{0};
    const std::uint64_t fastStart = traceTimes ? DrawSplitNow() : 0u;
    struct FastTime {
        bool on; std::uint64_t start;
        ~FastTime() {
            if (!on) return;
            fastNs += DrawSplitNow() - start;
            if (++fastDraws % 20000u == 0u)
                std::fprintf(stderr, "game-times per fast-path call: %.2f us\n", fastNs.exchange(0) / 20000e3);
        }
    } fastTime{traceTimes, fastStart};
    static const bool traceFast = CACHED_GETENV("FOREVERVIEWER_TRACE_GAME_FAST") != nullptr;
    if (ds.SuppressedValues() != nullptr &&
            DrawGameInstanceFast(instance, ds, frame, instanceIndex, model)) {
        if (traceFast) {
            static std::atomic<std::uint64_t> fast{0};
            if (++fast % 50000u == 0u) std::fprintf(stderr, "game-fast %llu\n", static_cast<unsigned long long>(fast.load()));
        }
        return;
    }
    // (A draw of the whole setup draws after the batch's.)
    FlushGameBatch(ds);
    if (traceFast) {
        static std::atomic<std::uint64_t> slow{0};
        if (++slow % 50000u == 0u)
            std::fprintf(stderr, "game-full %llu (predicted %d main %d prepass %d material %u)\n",
                         static_cast<unsigned long long>(slow.load()), ds.SuppressedValues() != nullptr,
                         frame.pass.mainSceneColor, deferred_.prepassActive, instance.materialIndex);
    }
#endif
    if (const char *value = frame.diagnostics.instanceInfo) {
        if (instanceIndex == static_cast<std::size_t>(
                                     std::strtoull(value, nullptr, 10))) {
            const glm::mat4 screen = frame.camera.viewProjection * model;
            for (int row = 0; row < 4; ++row) {
                std::fprintf(stderr,
                             "viewer instance[%zu] screen%d="
                             "%.9g,%.9g,%.9g,%.9g\n",
                             instanceIndex, row, screen[0][row],
                             screen[1][row], screen[2][row],
                             screen[3][row]);
            }
        }
    }
    const auto &sourceMesh = scene_->meshes[instance.meshIndex];
    if (waterMaskReplacement) {
        const auto &mesh = geometry_.meshes[instance.meshIndex];
        const bool packed = worldPacked_.positionBuffer != 0u &&
                instanceIndex < worldPacked_.positionOffsets.size() &&
                worldPacked_.positionOffsets[instanceIndex] != NativePackedWorldPositions::Missing && !sourceMesh.sprite;
        const bool framed = packed && instanceIndex < worldPacked_.positionFrames.size() &&
                worldPacked_.positionFrames[instanceIndex].has_value();
        const auto camera = NativeVisualViewPose(*frame.pass.water.view);
        const auto world = framed ? *worldPacked_.positionFrames[instanceIndex]
                : NativeVisualWorldPose(packed ? glm::mat4(1.0f) : model);
        auto modelView = packed ? NativeVisualTransform::Compose(world, camera)
                : frame.poses.ModelView(instance, model, camera);
        if (!packed && instance.staticVisionCorpus && instance.highMipVisualPose &&
                instance.renderLayer == sandbox::PhysicsSandboxRenderLayer::World) {
            const auto &pose = *instance.highMipVisualPose;
            modelView = NativeVisualTransform::Compose(NativeVisualWorldPose(ToMatrix(pose.parentTransform)), camera);
            for (const auto &local : pose.localTransforms)
                modelView = NativeVisualTransform::Compose(NativeVisualWorldPose(ToMatrix(local)), modelView);
        }
        const auto matrix = NativeVisualTransform::Project(modelView,
                frame.pass.water.capture->nativeProjection);
        const auto reference = NativeWaterGeometry::StencilReference(
                NativeWaterGeometry::VisualPlane(world), frame.waterZone.geometryPlanes);
        if (!water_.stencil) water_.stencil = std::make_unique<NativeWaterStencil>(*gpu_);
        if (frame.profile != nullptr) frame.profile->Count("mask draws");
        // DrawMask sets and restores the state it uses (on the frame
        // thread's draw state: stencil masks are drawn there).
        water_.stencil->DrawMask(gpu_->Handle(packed ? worldPacked_.positionBuffer : mesh.vertexBuffer),
                packed ? 3u * sizeof(float) : sizeof(GpuVertex),
                packed ? worldPacked_.positionOffsets[instanceIndex] * 3u * sizeof(float) : offsetof(GpuVertex, position),
                gpu_->Handle(mesh.indexBuffer), mesh.indexCount, matrix, reference,
                frame.pass.water.width, frame.pass.water.height, frame.pass.water.topOrigin);
        return;
    }
    // The sprite block below rejects sprites this pass never draws, but
    // only after the lighting work. The same tests run here first; a
    // rejected sprite then skips that work and the light uniforms it
    // would set, which every drawn instance sets for itself.
    if (sourceMesh.sprite && sourceMesh.spriteRecordStride == 28u) {
        if (!PackedWorldSpriteSupported(instance) || frame.pass.vdepCapture) return;
        if (facts.lowQualityWorldSprite) {
            const auto *render = frame.pass.water.bitmap ? frame.pass.water.bitmap->RenderPayload() : nullptr;
            const auto flags = render ? render->NativeFlags()[0] : 0u;
            const auto lighting = render
                    ? NativePlanarCaptureLighting(flags, NativeTextureCaptureLighting(flags, 1u, 1u))
                    : NativeCaptureLighting{1u, 1u};
            // The main view draws them shadowed (TDiff PX2 Sprite LowQ:
            // ambient to sun by N.L times the base cascade's shadow);
            // captures only unshadowed.
            if ((frame.pass.water.viewProjection != nullptr &&
                 (lighting.shadows != 0u || lighting.projectors != 0u)) ||
                !frame.pass.nativeWorld ||
                NativeWorldSpriteColorMode(instanceMaterial.shaderFlags) != 1u ||
                (worldPacked_.instances[instanceIndex] &&
                 worldPacked_.spriteOffsets[instanceIndex] == NativePackedVisualPositions::Missing) ||
                NativeWorldBinding(instance) == nullptr) return;
        } else if (frame.pass.water.viewProjection != nullptr) {
            return;
        }
    }
    const glm::vec3 localCenter{
            (sourceMesh.boundsMin.x + sourceMesh.boundsMax.x) * 0.5f,
            (sourceMesh.boundsMin.y + sourceMesh.boundsMax.y) * 0.5f,
            (sourceMesh.boundsMin.z + sourceMesh.boundsMax.z) * 0.5f};
    const glm::vec3 worldCenter = glm::vec3(
            model * glm::vec4(localCenter, 1.0f));
    if (instance.dynamicCloud && frame.diagnostics.cloudDiagnostics) {
        const glm::mat4 eyeModel = frame.camera.view * model;
        std::fprintf(stderr,
                     "cloud draw instance=%zu center=%g,%g,%g "
                     "camera-distance=%g eye-depth=%g indices=%zu "
                     "solid=%u root=%u "
                     "model=%g,%g,%g eyeZ=%g,%g,%g,%g\n",
                     instanceIndex, worldCenter.x, worldCenter.y,
                     worldCenter.z, glm::length(worldCenter - frame.camera.position),
                     glm::dot(worldCenter - frame.camera.position, frame.camera.forward),
                     sourceMesh.indices.size(), instance.cloudSolidIndex,
                     instance.cloudRootIndex,
                     model[3].x, model[3].y, model[3].z,
                     eyeModel[0][2], eyeModel[1][2],
                     eyeModel[2][2], eyeModel[3][2]);
    }
    const glm::vec3 lightReference = !instance.dynamicVehicle ? worldCenter
            : GhostOwnLighting(instance, frame) ? frame.vehicle.ghostLightPosition : frame.vehicle.lightPosition;
    const glm::vec3 localHalfExtent{
            (sourceMesh.boundsMax.x - sourceMesh.boundsMin.x) * 0.5f,
            (sourceMesh.boundsMax.y - sourceMesh.boundsMin.y) * 0.5f,
            (sourceMesh.boundsMax.z - sourceMesh.boundsMin.z) * 0.5f};
    float treeMipFraction = 0.0f;
    if (!instance.dynamicVehicle && instance.lodFarDistance > 0.0f &&
        std::isfinite(instance.lodFarDistance)) {
        float minimumDepth = std::numeric_limits<float>::max();
        const glm::mat4 viewModel = frame.camera.view * model;
        for (unsigned corner = 0u; corner < 8u; ++corner) {
            const glm::vec3 local{
                    (corner & 1u) != 0u ? sourceMesh.boundsMax.x
                                        : sourceMesh.boundsMin.x,
                    (corner & 2u) != 0u ? sourceMesh.boundsMax.y
                                        : sourceMesh.boundsMin.y,
                    (corner & 4u) != 0u ? sourceMesh.boundsMax.z
                                        : sourceMesh.boundsMin.z};
            const glm::vec4 cameraCorner =
                    viewModel * glm::vec4(local, 1.0f);
            minimumDepth = std::min(minimumDepth, -cameraCorner.z);
        }
        treeMipFraction = std::clamp(
                minimumDepth / instance.lodFarDistance, 0.0f, 1.0f);
    }
    // The corpus light set the game's programs read (LightN* constants).
    thread_local std::vector<LightCandidate> corpusLights;
    const NativeCaptureLighting captureLighting = SetInstanceLights(ds, instance, frame, instanceIndex, model, dynamics,
                                                                  worldCenter, lightReference, localHalfExtent, &corpusLights);
    // The material's textures (diffuse changed below for native diffuse rows).
    MaterialTables::TextureIndices textures = materials_.TexturesOf(instance.materialIndex);
    const Mesh &mesh = geometry_.meshes[instance.meshIndex];
    int materialMode = materials_.modes[instance.materialIndex];
    if (sourceMesh.sprite && sourceMesh.spriteRecordStride == 28u) {
        if (!PackedWorldSpriteSupported(instance) || frame.pass.vdepCapture) return;
        if (facts.lowQualityWorldSprite) {
            // Captures draw them unshadowed only; the main view with the
            // base cascade's shadow.
            if ((frame.pass.water.viewProjection != nullptr &&
                 (captureLighting.shadows != 0u || captureLighting.projectors != 0u)) ||
                !frame.pass.nativeWorld ||
                NativeWorldSpriteColorMode(instanceMaterial.shaderFlags) != 1u ||
                (worldPacked_.instances[instanceIndex] &&
                 worldPacked_.spriteOffsets[instanceIndex] == NativePackedVisualPositions::Missing) ||
                NativeWorldBinding(instance) == nullptr) return;
            materialMode = 64;
        } else {
            if (frame.pass.water.viewProjection != nullptr) return;
            materialMode = 63;
        }
    }
    const bool packedLowQualitySprite = materialMode == 64 &&
            worldPacked_.spriteOffsets[instanceIndex] != NativePackedVisualPositions::Missing;
    const bool nativeMainVehicleBody = instance.dynamicVehicle &&
            materialMode == 6 && sourceMesh.indices.size() == 25812u;
    const auto nativeDiffuseIndex = materials_.nativeDiffuseTextureIndices[instance.materialIndex];
    const bool nativeDiffuseRows = frame.pass.mainSceneColor && materialMode == 39 && nativeDiffuseIndex >= 0;
    if (nativeDiffuseRows) textures.diffuse = nativeDiffuseIndex;
    if (nativeDiffuseRows && CACHED_GETENV("FOREVERVIEWER_TRACE_NATIVE_DDS") != nullptr) {
        std::fprintf(stderr, "native-dds-draw instance=%zu material=%u texture=%d\n",
                instanceIndex, instance.materialIndex, textures.diffuse);
    }
    const bool nativeStartRoadBorder = instanceStartRoadBorder_[instanceIndex] != 0u;
    const auto materialViewportOrigin =
            NativeMaterialViewportOriginScale(
                    instance.dynamicVehicle, materialMode == 4);
    const auto vdepViewportOrigin = foreverviewer::NativeVDepViewportOriginScale();
    const float viewportOriginXScale = frame.pass.vdepCapture
            ? vdepViewportOrigin[0]
            : materialViewportOrigin.x;
    const float viewportOriginYScale = frame.pass.vdepCapture
            ? vdepViewportOrigin[1] : nativeStartRoadBorder
            ? 1.0f
            : materialViewportOrigin.y;
    const bool usesGeneratedLightMap = lightMap_.texture != 0u &&
            materials_.hasPreLightGen[instance.materialIndex];
    const std::array<float, 4> defaultPreLightMapping{
            1.0f, 1.0f, 0.0f, 0.0f};
    const std::array<float, 4> &preLightMapping =
            instanceIndex < preLightMappings_.size()
            ? preLightMappings_[instanceIndex]
            : defaultPreLightMapping;
    int preLightUvIndex =
            materials_.preLightUvIndices[instance.materialIndex];
    if (preLightUvIndex < 0 || preLightUvIndex > 2 ||
        (preLightUvIndex == 1 && !mesh.hasUv1) ||
        (preLightUvIndex == 2 && !mesh.hasUv2)) {
        preLightUvIndex = 0;
    }
    const bool hasPreLightCoordinates =
            preLightUvIndex == 0 ? true :
            (preLightUvIndex == 1 ? mesh.hasUv1 : mesh.hasUv2);
    const bool hasPreLightMapping = usesGeneratedLightMap &&
            hasPreLightCoordinates &&
            preLightMapping[0] > 0.0f && preLightMapping[1] > 0.0f;
    const bool hasGeneratedLighting = hasPreLightMapping;
    const bool grassMaterial = facts.grass;
    const bool exactPrelightSpecularProgram = facts.daySpecular;
    const auto &worldSpecularSamplerSkips = facts.daySpecularSamplerSkips;
    const bool exactPrelightTurboProgram = facts.turboRoulette;
    if (grassMaterial && hasGeneratedLighting &&
        textures.blend2 >= 0 && textures.blendMask >= 0 &&
        textures.stripe >= 0) {
        materialMode = textures.occlusion >= 0 ? 3 : 2;
    }
    const bool hasDefaultEnvironmentCube = sceneTextures_.environmentTexture != 0u &&
            facts.defaultEnvironmentCube;
    const bool hasReflectionTexture =
            HasTexture(textures.reflection) ||
            hasDefaultEnvironmentCube;
    if (exactPrelightSpecularProgram &&
        mesh.hasUv1 &&
        HasTexture(textures.diffuse) &&
        (worldSpecularSamplerSkips[3] || HasTexture(textures.normal)) &&
        HasTexture(textures.specular) &&
        (worldSpecularSamplerSkips[1] ||
         (HasTexture(textures.occlusion) && HasTexture(textures.lighting))) &&
        HasTexture(textures.fresnel) &&
        HasTexture(textures.reflection) &&
        (worldSpecularSamplerSkips[0] || !hasGeneratedLighting ||
         HasTexture(textures.preLight))) {
        materialMode = 5;
    }
    if (exactPrelightTurboProgram &&
        mesh.hasUv1 &&
        HasTexture(textures.diffuse) &&
        HasTexture(textures.normal) &&
        HasTexture(textures.specular) &&
        HasTexture(textures.occlusion) &&
        HasTexture(textures.lighting) &&
        HasTexture(textures.fresnel) &&
        HasTexture(textures.reflection) &&
        (!hasGeneratedLighting ||
         HasTexture(textures.preLight))) {
        materialMode = 36;
    }
    if ((materialMode != 9 && materialMode != 12 && materialMode != 20 &&
         materialMode != 30 && materialMode != 33 &&
         materialMode != 35 && materialMode != 55 &&
         materialMode != 56 && materialMode != 65 &&
         !HasTexture(textures.diffuse)) ||
        (materialMode == 9 &&
         (sceneTextures_.skyColorTexture == 0u ||
          !HasTexture(textures.skyHorizon))) ||
        (materialMode >= 1 && materialMode <= 3 &&
         (!HasTexture(textures.blend2) ||
          !HasTexture(textures.blendMask) ||
          !HasTexture(textures.stripe) ||
          !HasTexture(textures.fresnel))) ||
        (materialMode == 1 && !HasTexture(textures.lighting)) ||
        ((materialMode == 2 || materialMode == 3 ||
          ((materialMode == 5 || materialMode == 36) &&
           hasGeneratedLighting && !worldSpecularSamplerSkips[0])) &&
         !HasTexture(textures.preLight) &&
         lightMap_.texture == 0u) ||
        (materialMode == 3 && !HasTexture(textures.occlusion)) ||
        (materialMode == 4 && !HasTexture(textures.mask)) ||
        ((materialMode == 5 || materialMode == 36) &&
         ((!worldSpecularSamplerSkips[3] && !HasTexture(textures.normal)) ||
          !HasTexture(textures.specular) ||
          (!worldSpecularSamplerSkips[1] &&
           (!HasTexture(textures.occlusion) || !HasTexture(textures.lighting))) ||
          !HasTexture(textures.fresnel) ||
          !HasTexture(textures.reflection) ||
          (hasGeneratedLighting && !worldSpecularSamplerSkips[0] && lightMap_.texture == 0u))) ||
        (materialMode == 7 &&
         (!HasTexture(textures.fresnel) ||
          !hasReflectionTexture)) ||
        (materialMode == 8 &&
         (!HasTexture(textures.fresnel) ||
          !hasReflectionTexture ||
          !HasTexture(textures.translucent))) ||
        ((materialMode == 10 || materialMode == 11) &&
         !HasTexture(textures.fresnel)) ||
        (materialMode == 11 &&
         !HasTexture(textures.blend2)) ||
        (materialMode == 13 &&
         !HasTexture(textures.reflection)) ||
        (materialMode == 14 &&
         !HasTexture(textures.specular)) ||
        (materialMode == 15 &&
         !HasTexture(textures.reflection)) ||
        ((materialMode == 18 || materialMode == 19) &&
         (!HasTexture(textures.blend2) ||
          !HasTexture(textures.blendMask))) ||
        (materialMode == 19 &&
         !HasTexture(textures.stripe)) ||
        ((materialMode == 20 || materialMode == 30) &&
         (!HasTexture(textures.normal) ||
          !HasTexture(textures.fresnel) ||
          frame.materialWaterCaptures[instance.materialIndex][0] == nullptr ||
          (frame.materialWaterCaptures[instance.materialIndex][0]->standIn == 0u &&
           frame.materialWaterCaptures[instance.materialIndex][0]->target->width == 0))) ||
        (materialMode == 33 &&
         (frame.materialWaterCaptures[instance.materialIndex][0] == nullptr ||
          (frame.materialWaterCaptures[instance.materialIndex][0]->standIn == 0u &&
           frame.materialWaterCaptures[instance.materialIndex][0]->target->width == 0))) ||
        (materialMode == 22 &&
         (!HasTexture(textures.blend2) ||
          vdep_.targetWidth == 0 || vdep_.targetHeight == 0)) ||
        ((materialMode == 24 || materialMode == 25) &&
         !HasTexture(textures.blend2)) ||
        (materialMode == 25 &&
         !HasTexture(textures.blendMask)) ||
        (materialMode == 26 &&
         !HasTexture(textures.reflection)) ||
        (materialMode == 27 &&
         (!HasTexture(textures.lighting) ||
          !HasTexture(textures.blend2) || !mesh.hasUv1)) ||
        (materialMode == 28 &&
         (!HasTexture(textures.lighting) || !mesh.hasUv1)) ||
        (materialMode == 29 &&
         !HasTexture(textures.blend2)) ||
        (materialMode == 31 &&
         (!HasTexture(textures.selfIllum) ||
          !HasTexture(textures.fresnel) ||
          !HasTexture(textures.specular) ||
          !hasReflectionTexture)) ||
        (materialMode == 32 &&
         (!HasTexture(textures.translucent) ||
          !HasTexture(textures.fresnel) ||
          !HasTexture(textures.specular) ||
          !hasReflectionTexture ||
          !HasTexture(textures.paraSphere))) ||
        (materialMode == 34 &&
         (!HasTexture(textures.blend2) ||
          !HasTexture(textures.specular))) ||
        ((materialMode == 35 || materialMode == 56) &&
         (!HasTexture(textures.selfIllum) ||
          !HasTexture(textures.blend2) || !mesh.hasUv1)) ||
        (materialMode == 37 &&
         (!sourceMesh.hasPosition1 || !sourceMesh.hasNormal1 ||
          !HasTexture(textures.specular) ||
          !HasTexture(textures.fresnel) ||
          !HasTexture(textures.reflection))) ||
        (materialMode == 40 &&
         (!HasTexture(textures.blend2) ||
          !HasTexture(textures.blendMask) ||
          !HasTexture(textures.stripe))) ||
        (materialMode == 41 &&
         (!HasTexture(textures.fresnel) ||
          (!HasTexture(textures.reflection) && sceneTextures_.environmentTexture == 0u) ||
          !HasTexture(textures.paraSphere))) ||
        (materialMode == 42 &&
         (!HasTexture(textures.fresnel) ||
          (!HasTexture(textures.reflection) && sceneTextures_.environmentTexture == 0u) ||
          !HasTexture(textures.specular))) ||
        (materialMode == 43 &&
         !HasTexture(textures.blend2)) ||
        ((materialMode == 44 || materialMode == 45) &&
         !HasTexture(textures.blendMask)) ||
        (materialMode == 45 &&
         !HasTexture(textures.blend2)) ||
        ((materialMode == 49 || materialMode == 51) &&
         (!HasTexture(textures.blend2) ||
          !HasTexture(textures.blendMask))) ||
        (materialMode == 51 &&
         !HasTexture(textures.stripe)) ||
        ((materialMode >= 49 && materialMode <= 51) &&
         ((materialMode != 49 && !HasTexture(textures.occlusion)) ||
          (!HasTexture(textures.preLight) &&
           lightMap_.texture == 0u))) ||
        ((materialMode == 52 || materialMode == 53 || materialMode == 61 ||
          materialMode == 62) &&
         (!HasTexture(textures.normal) ||
          !HasTexture(textures.specular) ||
          !HasTexture(textures.fresnel) ||
          !HasTexture(textures.reflection) ||
          (!HasTexture(textures.preLight) &&
           lightMap_.texture == 0u))) ||
        (materialMode == 52 &&
         !HasTexture(textures.occlusion)) ||
        (materialMode == 61 && !HasTexture(textures.lighting)) ||
        (materialMode == 55 &&
         (!HasTexture(textures.normalizationCube) ||
          !HasTexture(textures.specular) ||
          !HasTexture(textures.fresnel) ||
          (!HasTexture(textures.reflection) && sceneTextures_.environmentTexture == 0u))) ||
        (materialMode == 57 &&
         !HasTexture(textures.blend2)) ||
        (materialMode == 58 && !mesh.hasUv1)) {
        materialMode = 0;
    }
    const bool vehicleMaterial =
            (materialMode >= 6 && materialMode <= 8) ||
            materialMode == 26;
    if (const char *value = frame.diagnostics.instanceInfo) {
        if (instanceIndex == static_cast<std::size_t>(
                                     std::strtoull(value, nullptr, 10))) {
            std::fprintf(stderr,
                         "viewer draw instance[%zu] mode=%d visibleId=%08x generated=%d "
                         "mapping=%d prelightUv=%d uv1=%d uv2=%d "
                         "textures=%d,%d,%d,%d,%d,%d\n",
                         instanceIndex, materialMode, instance.visibleId,
                         hasGeneratedLighting ? 1 : 0,
                         hasPreLightMapping ? 1 : 0,
                         preLightUvIndex,
                         mesh.hasUv1 ? 1 : 0, mesh.hasUv2 ? 1 : 0,
                         textures.diffuse, textures.normal,
                         textures.specular, textures.lighting,
                         textures.fresnel, textures.reflection);
            for (const auto &bitmap :
                 scene_->materials[instance.materialIndex].bitmaps) {
                const auto address = NativeWorldSamplerAddress(
                        bitmap.archivedSamplerFlags, bitmap.archivedFlags4c);
                std::fprintf(stderr,
                             "viewer draw instance[%zu] bitmap sampler=%s "
                             "source=%s image=%s tc=%d gen=%d "
                             "flags=%08x/%08x address=%u,%u\n",
                             instanceIndex, bitmap.samplerName.c_str(),
                             bitmap.sourcePath.c_str(),
                             bitmap.imageSourcePath.c_str(),
                             bitmap.textureCoordinateIndex
                                     ? static_cast<int>(
                                               *bitmap.textureCoordinateIndex)
                                     : -1,
                             bitmap.fileGenKind
                                     ? static_cast<int>(*bitmap.fileGenKind)
                                     : -1,
                             bitmap.archivedSamplerFlags,
                             bitmap.archivedFlags4c, address[0], address[1]);
            }
            for (const auto &pass :
                 scene_->materials[instance.materialIndex].shaderPasses) {
                std::fprintf(stderr,
                             "viewer draw instance[%zu] render-state=0x%08x "
                             "programs vertex=%s pixel=%s\n",
                             instanceIndex, pass.renderState,
                             pass.vertexProgram.sourcePath.c_str(),
                             pass.pixelProgram.sourcePath.c_str());
                if (!pass.vertexProgram.source.empty()) {
                    std::fprintf(stderr,
                                 "viewer draw instance[%zu] vertex-source:\n%s\n",
                                 instanceIndex,
                                 pass.vertexProgram.source.c_str());
                }
                if (!pass.pixelProgram.source.empty()) {
                    std::fprintf(stderr,
                                 "viewer draw instance[%zu] pixel-source:\n%s\n",
                                 instanceIndex,
                                 pass.pixelProgram.source.c_str());
                }
            }
        }
    }
    const bool nativeDaySpecular = materialMode == 5 && exactPrelightSpecularProgram;
    const float reflectionStrength =
            materials_.reflectionStrengths[instance.materialIndex];
    // CarGlassMultiSpecPC3p2's EnvCubic sampler is a viewport binding to
    // the active mood cube. The archived DefaultEnvCubic bitmap is only
    // its placeholder; uploading that Techno image produces the neutral
    // gray garage reflection instead of the live race environment.
    const bool nativeAmbientOcclusion = facts.ambientOcclusion;
    const bool nativeWarpLighting = !nativeAmbientOcclusion &&
            facts.authoredLighting;
    const bool nativeStartLogo = facts.startLogo;
    const bool nativeRoadGrid = facts.roadGrid;
    const bool nativeRoadMain = facts.roadMain;
    const bool nativeWarpMaterial = facts.warpGlass;
    const Texture *authoredReflection = textures.reflection >= 0 &&
                    static_cast<std::size_t>(textures.reflection) <
                            textures_.size()
            ? &textures_[static_cast<std::size_t>(textures.reflection)]
            : nullptr;
    const std::uint32_t reflectionTexture = NativeWorldReflectionTexture(
            materialMode, sceneTextures_.environmentTexture,
            authoredReflection != nullptr ? authoredReflection->name : 0u,
            authoredReflection != nullptr && authoredReflection->moodRemapped,
            nativeWarpMaterial, sceneTextures_.materialEnvironmentTexture,
            sceneTextures_.softEnvironmentTexture);
    const bool reflective = reflectionStrength > 0.0f &&
            reflectionTexture != 0u;
    const NativeWorldRenderState *nativeWorldState = frame.pass.nativeWorld
            ? NativeWorldBinding(instance) : nullptr;
    const bool transparent = nativeWorldState != nullptr
            ? nativeWorldState->blendingEnabled : instanceMaterial.transparent;
    const std::uint32_t selectedVehicleSkinTexture =
            instance.dynamicVehicleIndex == 1u
            ? ghost_.vehicleSkinTexture
            : sceneTextures_.vehicleSkinTexture;
    const bool useVehicleSkin = instance.dynamicVehicle &&
            selectedVehicleSkinTexture != 0u &&
            materials_.usesVehicleSkin[instance.materialIndex];
    if (useVehicleSkin && frame.diagnostics.cameraDiagnostics) {
        // Vehicle draws are recorded by several threads.
        static std::mutex reportedVehicleEyesMutex;
        static std::vector<bool> reportedVehicleEyes;
        bool report = false;
        {
            const std::lock_guard<std::mutex> lock(reportedVehicleEyesMutex);
            if (reportedVehicleEyes.size() != scene_->instances.size()) {
                reportedVehicleEyes.assign(scene_->instances.size(), false);
            }
            report = !reportedVehicleEyes[instanceIndex];
            reportedVehicleEyes[instanceIndex] = true;
        }
        if (report) {
            const glm::vec3 eyeInVisual = glm::vec3(
                    glm::inverse(model) * glm::vec4(frame.camera.position, 1.0f));
            std::fprintf(stderr,
                         "vehicle eye-in-visual instance=%zu value=%g,%g,%g "
                         "origin=%g,%g,%g mesh=%u material=%u object=%s\n",
                         instanceIndex, eyeInVisual.x, eyeInVisual.y,
                         eyeInVisual.z, model[3].x, model[3].y,
                         model[3].z, instance.meshIndex,
                         instance.materialIndex,
                         instance.provenance.sceneObjectId.c_str());
        }
    }
    const glm::vec4 tint =
            scene_->materials[instance.materialIndex].additive
            ? glm::vec4(2.4f, 2.4f, 2.4f, 1.0f)
            : (textures.diffuse >= 0 || useVehicleSkin
                       ? glm::vec4(1.0f)
                       : MaterialTint(
                                 scene_->materials[
                                         instance.materialIndex]));
    const auto bindTextureWithLodBias = [&](std::int32_t index,
                                            float lodBias) {
        if (index < 0 ||
            static_cast<std::size_t>(index) >= textures_.size()) {
            units.Bind(false, 0u);
            return;
        }
        const Texture &texture = textures_[static_cast<std::size_t>(index)];
        units.Bind(false, texture.name);
        if (!texture.cube) units.Sampling(*gpu_).lodBias = lodBias;
    };
    const auto primaryLodBias = [&]() {
        const sandbox::PhysicsSandboxMaterialBitmap *color =
                facts.primaryColorBitmap >= 0
                ? &instanceMaterial.bitmaps[static_cast<std::size_t>(facts.primaryColorBitmap)]
                : nullptr;
        if (color == nullptr) return 0.0f;
        if ((color->archivedSamplerFlags & 0x80u) == 0u) {
            return color->archivedMipMapLodBias;
        }
        // The bias follows the camera distance.
        if (dynamics != nullptr) dynamics->uncacheable = true;
        const float start = std::clamp(
                color->archivedMipMapLodBias, 0.0f, 0.999f);
        const float fraction = std::clamp(
                (treeMipFraction - start) / (1.0f - start),
                0.0f, 1.0f);
        return textures.diffuse >= 0 &&
                static_cast<std::size_t>(textures.diffuse) < textures_.size()
                ? textures_[static_cast<std::size_t>(textures.diffuse)]
                          .maximumMipBias * fraction
                : 0.0f;
    }();
    const glm::vec3 cloudBoundsMinimum{
            sourceMesh.boundsMin.x,
            sourceMesh.boundsMin.y,
            sourceMesh.boundsMin.z};
    const glm::vec3 cloudBoundsExtent{
            sourceMesh.boundsMax.x - sourceMesh.boundsMin.x,
            sourceMesh.boundsMax.y - sourceMesh.boundsMin.y,
            sourceMesh.boundsMax.z - sourceMesh.boundsMin.z};
    const glm::vec3 cloudBoundsScale{
            cloudBoundsExtent.x != 0.0f ? 1.0f / cloudBoundsExtent.x
                                        : 0.0f,
            cloudBoundsExtent.y != 0.0f ? 1.0f / cloudBoundsExtent.y
                                        : 0.0f,
            cloudBoundsExtent.z != 0.0f ? 1.0f / cloudBoundsExtent.z
                                        : 0.0f};
    const glm::vec3 cloudBoundsOffset =
            -cloudBoundsMinimum * cloudBoundsScale;
    // Only the sprite (63) and cloud (60) shaders read the box.
    if (materialMode == 60 || materialMode == 63) {
    }
    const glm::mat4 spriteModel = packedLowQualitySprite ? glm::mat4(1.0f) : model;
    const auto &cloudUv =
            materials_.cloudUvCaches[instance.materialIndex].Value();
    // The game's car programs read the scene camera (cF40..43), not the
    // later effect paint's.
    const bool useVehicleCamera = !frame.pass.localVehicleCamera && instance.dynamicVehicle &&
            instance.dynamicVehicleIndex == 0u &&
            frame.vehicleCamera.separate &&
            materialMode != 9 && materialMode != 43 &&
            !frame.pass.vdepCapture && frame.pass.water.viewProjection == nullptr;
    glm::mat4 instanceViewProjection =
            frame.pass.water.viewProjection != nullptr
                    ? *frame.pass.water.viewProjection
                    : (frame.pass.vdepCapture
                       ? frame.vdepViewProjection
                       : (useVehicleCamera
                          ? NativeVehicleMaterialCameraSample(
                                    frame.camera.viewProjection, &frame.vehicleCamera.viewProjection)
                          : frame.camera.viewProjection));
    const auto &projectionMaterial = scene_->materials[instance.materialIndex];
    const auto projectionRequirements = materials_.preparedShaderRequirements[instance.materialIndex].value_or(
            projectionMaterial.effectiveShaderRequirementFlags.value_or(
                    projectionMaterial.shaderRequirementFlags));
    const bool hasPackedPosition = worldPacked_.positionBuffer != 0u &&
            instanceIndex < worldPacked_.positionOffsets.size() &&
            worldPacked_.positionOffsets[instanceIndex] != NativePackedWorldPositions::Missing &&
            NativePackedWorldPositionCanReplaceModelTransform(sourceMesh.sprite, materialMode);
    const bool hasPackedFramePosition = hasPackedPosition &&
            instanceIndex < worldPacked_.positionFrames.size() && worldPacked_.positionFrames[instanceIndex];
    // Merged visuals quantize after their CPU merge transform. Their
    // separate prepared vector streams are not supplied by this path.
    const bool nativeUnitVectorCompression = mesh.nativeUnitVectorBuffer != 0u &&
            !instance.dynamicVehicle && !instance.dynamicCloud &&
            (instanceIndex >= worldPacked_.instances.size() || !worldPacked_.instances[instanceIndex]);
    const bool hasPackedWorldPosition = hasPackedPosition && !hasPackedFramePosition;
    // (Every material the game's programs draw is drawn in visual space.)
    const bool programmable = materials_.usesVisualProjection[instance.materialIndex] ||
            (((instance.materialIndex < materials_.authoredWorld.size() &&
                                 materials_.authoredWorld[instance.materialIndex]) ||
                                (instance.materialIndex < materials_.authoredFixed.size() &&
                                 materials_.authoredFixed[instance.materialIndex])));
    const bool preparedSprite = mesh.spritePositionStream &&
            !instance.dynamicVehicle && (materialMode == 60 || materialMode == 63 || materialMode == 64);
    const bool nativeCloudLightOcc = materialMode == 60 && preparedSprite && frame.cloudLightOccWorldProjection;
    if (materialMode == 60 && frame.cloudLightOccWorldProjection) {
        if (dynamics != nullptr) {
            dynamics->set |= WorldDynamicValues::CloudLightOccProjection;
            dynamics->nativeCloudLightOcc = nativeCloudLightOcc;
            dynamics->cloudLightOccWorld = NativeVisualWorldPose(model);
        }
        if (nativeCloudLightOcc) {
            const auto world = NativeVisualWorldPose(model);
            const auto rows = NativeCloudLightOcc::ProjectionRows(world, *frame.cloudLightOccWorldProjection);
            std::array<float, 16> projection{};
            std::copy(rows[0].begin(), rows[0].end(), projection.begin());
            std::copy(rows[1].begin(), rows[1].end(), projection.begin() + 4);
            std::copy(rows[2].begin(), rows[2].end(), projection.begin() + 12);
        } else {
        }
    }
    // The game's programs draw vehicles in their visual space too.
    const bool authoredVehicle = instance.dynamicVehicle;
    // (A packed visual without a packed stream draws in its own visual
    // space: the game's programs draw only in visual coordinates.)
    const int visualCoordinates = NativeVisualProjectionCoordinates(
            programmable, sourceMesh.sprite, instance.dynamicVehicle && !authoredVehicle,
            instanceIndex < worldPacked_.instances.size() && worldPacked_.instances[instanceIndex] &&
                    (hasPackedWorldPosition || hasPackedFramePosition),
            hasPackedWorldPosition, preparedSprite, hasPackedFramePosition);
    const bool nativeCloudUv = cloudUv.has_value() &&
            (materialMode == 45 || materialMode == 63 || materialMode == 64 || (programmable && !sourceMesh.sprite &&
             !instance.dynamicVehicle && !instance.dynamicCloud));
    // Generator 12 composes the submitted position stream's world pose,
    // not the source visual's placement after VPacker has merged it.
    const auto cloudWorld = visualCoordinates == 2 || packedLowQualitySprite ? NativeVisualWorldPose(glm::mat4(1.0f))
            : visualCoordinates == 3 ? *worldPacked_.positionFrames[instanceIndex]
            : NativeVisualWorldPose(model);
    if (nativeCloudUv) {
        const auto rows = NativeProjectedCloudUvRows(cloudWorld, *cloudUv);
        if (dynamics != nullptr) {
            dynamics->set |= WorldDynamicValues::CloudUvRows;
            dynamics->cloudWorld = cloudWorld;
        }
    }
    // (The VDep capture draws through the game's programs as the scene
    // pass does, from its own projection.)
    const bool nativeScenePass = frame.pass.mainSceneColor || frame.pass.water.viewProjection != nullptr ||
            frame.pass.vdepCapture ||
            (frame.pass.sceneBackground);
    const bool nativeRaster = nativeScenePass && visualCoordinates != 0;
    const auto &instanceNativeProjection = frame.pass.water.viewProjection != nullptr
            ? frame.pass.water.capture->nativeProjection
            : frame.pass.vdepCapture ? frame.nativeVdepProjection
            : useVehicleCamera ? frame.vehicleCamera.nativeProjection : frame.camera.nativeProjection;
    const glm::mat4 &instanceView = frame.pass.water.viewProjection != nullptr
            ? *frame.pass.water.view
            : useVehicleCamera ? frame.vehicleCamera.view : frame.camera.view;
    auto visualModelView = preparedSprite || visualCoordinates != 0
            ? (visualCoordinates == 2 || packedLowQualitySprite ? NativeVisualViewPose(instanceView)
               : visualCoordinates == 3 ? NativeVisualTransform::Compose(
                         *worldPacked_.positionFrames[instanceIndex], NativeVisualViewPose(instanceView))
               : frame.poses.ModelView(instance, model, NativeVisualViewPose(instanceView)))
            : NativeVisualTransform::Pose{};
    if (nativeScenePass && instance.staticVisionCorpus && instance.highMipVisualPose &&
            instance.renderLayer == sandbox::PhysicsSandboxRenderLayer::World &&
            !packedLowQualitySprite && (preparedSprite || visualCoordinates == 1)) {
        // RenderStaticGridTree -> RenderTree retains a separate camera
        // stack; composing the flattened world pose reassociates it.
        const auto &pose = *instance.highMipVisualPose;
        visualModelView = NativeVisualTransform::Compose(
                NativeVisualWorldPose(ToMatrix(pose.parentTransform)), NativeVisualViewPose(instanceView));
        for (const auto &local : pose.localTransforms) {
            visualModelView = NativeVisualTransform::Compose(
                    NativeVisualWorldPose(ToMatrix(local)), visualModelView);
        }
    }
    // Sprites whose quads' four vertices hold one point expand on the
    // GPU (see uSpriteExpand); the others' corners are made here.
    // The game's programs read the corners the CPU expands (as the game's
    // CPlugVisualSprite stream).
    const bool authoredSprite = preparedSprite;
    const bool spriteExpand = preparedSprite && mesh.spriteShared && !packedLowQualitySprite && !authoredSprite;
    // A prepared sprite's corners (and colors) for this draw.
    vk::RingSpan spritePositions{};
    vk::RingSpan spriteColors{};
    vk::RingSpan spriteUvs{};
    if (preparedSprite) {
        // Projection reflects X (viewport bit 0). RenderCameraNormal sets
        // camera bit 0; TexRender_Water_PlaneR clears it for reflection.
        const auto axes = NativeSpriteGeometry::Initialize(visualModelView, 1u,
                frame.pass.water.viewProjection != nullptr && frame.pass.water.mirrored ? 0u : 1u);
        if (instance.dynamicCloud && CACHED_GETENV("FOREVERVIEWER_TRACE_CLOUD_AXES") != nullptr)
            std::fprintf(stderr, "cloud-axes height=%g width=%g\n",
                    std::sqrt(axes.height[0] * axes.height[0] + axes.height[1] * axes.height[1] + axes.height[2] * axes.height[2]),
                    std::sqrt(axes.width[0] * axes.width[0] + axes.width[1] * axes.width[1] + axes.width[2] * axes.width[2]));
        constexpr std::array<unsigned, 4> PerimeterToNative{0u, 1u, 3u, 2u};
        if (spriteExpand) {
            const std::array<float, 8> spriteAxes{axes.height[0], axes.height[1], axes.height[2], 0.0f,
                                                  axes.width[0], axes.width[1], axes.width[2], 0.0f};
            std::array<float, 16> cornerColors{};
            if (materialMode == 64) {
                const auto corners = NativeSpriteGeometry::LowQualityColors(axes, NativeVisualWorldPose(spriteModel));
                for (unsigned vertex = 0u; vertex < 4u; ++vertex) {
                    // As the BGRA attribute reads it.
                    const std::uint32_t color = corners[PerimeterToNative[vertex]];
                    cornerColors[vertex * 4u] = static_cast<float>((color >> 16u) & 255u) / 255.0f;
                    cornerColors[vertex * 4u + 1u] = static_cast<float>((color >> 8u) & 255u) / 255.0f;
                    cornerColors[vertex * 4u + 2u] = static_cast<float>(color & 255u) / 255.0f;
                    cornerColors[vertex * 4u + 3u] = static_cast<float>(color >> 24u) / 255.0f;
                }
            }
        }
        std::vector<NativeSpriteGeometry::Vector> positions(spriteExpand ? 0u : sourceMesh.vertices.size());
        for (std::size_t first = 0; first < positions.size(); first += 4u) {
            const auto &point = sourceMesh.vertices[first];
            const auto center = packedLowQualitySprite
                    ? worldPacked_.spriteCenters[worldPacked_.spriteOffsets[instanceIndex] + first / 4u]
                    : NativeSpriteGeometry::Vector{point.position.x, point.position.y, point.position.z};
            const auto quad = NativeSpriteGeometry::Expand(axes,
                    center,
                    point.normal.x, point.normal.z);
            for (unsigned corner = 0; corner < 4; ++corner) {
                positions[first + corner] = quad[PerimeterToNative[corner]];
            }
        }
        if (!spriteExpand) spritePositions = ds.Stream(positions.data(), positions.size() * sizeof(positions[0]), 4u);
        if (authoredSprite) {
            // LoadSprites' texture coordinates: the corner's within the atlas
            // cell the point selects (the integer in its normal's Y; the
            // clouds' 4x4 atlas, else the visual's grid when it has one), in
            // D3D's rows.
            const bool atlas = instance.dynamicCloud || (sourceMesh.spriteFlags & 0x40u) != 0u;
            const std::uint32_t gridU = instance.dynamicCloud ? 4u : std::max(1u, sourceMesh.spriteAtlasGridU);
            const std::uint32_t gridV = instance.dynamicCloud ? 4u : std::max(1u, sourceMesh.spriteAtlasGridV);
            std::vector<std::array<float, 2>> uvs(sourceMesh.vertices.size());
            for (std::size_t vertex = 0; vertex < uvs.size(); ++vertex) {
                const auto &point = sourceMesh.vertices[vertex];
                std::uint32_t tile = 0u;
                if (atlas) std::memcpy(&tile, &point.normal.y, sizeof tile);
                if (tile >= gridU * gridV) tile = 0u;
                uvs[vertex] = {(static_cast<float>(tile % gridU) + point.uv0.x) / static_cast<float>(gridU),
                               (static_cast<float>(tile / gridU) + point.uv0.y) / static_cast<float>(gridV)};
            }
            spriteUvs = ds.Stream(uvs.data(), uvs.size() * sizeof(uvs[0]), 4u);
        }
        if (materialMode == 64 && !spriteExpand) {
            const auto corners = NativeSpriteGeometry::LowQualityColors(axes, NativeVisualWorldPose(spriteModel));
            std::vector<std::uint32_t> colors(positions.size());
            for (std::size_t vertex = 0; vertex < colors.size(); ++vertex)
                colors[vertex] = corners[PerimeterToNative[vertex % 4u]];
            spriteColors = ds.Stream(colors.data(), colors.size() * sizeof(colors[0]), 4u);
        }
        SortSpriteMesh(ds, &mesh, sourceMesh, visualModelView, instance.dynamicCloud, frame.spriteFrame);
    }
    if (NativeShaderProjection::OverridesDepth(projectionRequirements)) {
        const glm::mat4 &instanceProjection = frame.pass.water.viewProjection != nullptr
                ? frame.pass.water.capture->projection
                : frame.pass.vdepCapture ? frame.vdepProjection
                : useVehicleCamera ? frame.vehicleCamera.projection : frame.camera.projection;
        // Native shader bias changes the active pass projection before
        // composing visual/camera transforms, not the camera's far plane.
        instanceViewProjection = NativeShaderOpenGlProjection(
                instanceProjection, projectionRequirements) * instanceView;
    }
    const glm::mat4 modelViewProjection = visualCoordinates != 0
            ? NativeVisualClipMatrix(instanceNativeProjection, visualModelView, projectionRequirements)
            : instanceViewProjection * model;
    if (instance.dynamicVehicle && frame.pass.water.viewProjection &&
            CACHED_GETENV("FOREVERVIEWER_WATER_DRAW_DUMP")) {
        const auto *time = CACHED_GETENV("FOREVERVIEWER_WATER_DRAW_DUMP_MS");
        if (time && frame.state.timeMs == std::strtoull(time, nullptr, 10)) {
            std::fprintf(stderr, "water vehicle instance=%zu material=%u visual=%d reflection=%d model=",
                    instanceIndex, instance.materialIndex, visualCoordinates, frame.pass.water.reflection);
            for (unsigned i = 0; i < 16; ++i) std::fprintf(stderr, " %.9g", glm::value_ptr(model)[i]);
            std::fprintf(stderr, " mvp=");
            for (unsigned i = 0; i < 16; ++i) std::fprintf(stderr, " %.9g", glm::value_ptr(modelViewProjection)[i]);
            std::fputc('\n', stderr);
        }
    }
    // GPU culling: positions are uVisualProjection * local (visual
    // coordinates 1) or uViewProjection * uModel * local (0), local
    // inside the mesh's position box; packed or generated positions,
    // sprites and deformed fences are not.
    // Packed positions (visual coordinates 2 and 3, or a packed world
    // stream) are what the matrix transforms, boxed per instance.
    cull = {};
    const bool cullPacked = visualCoordinates >= 2 || hasPackedWorldPosition;
    const bool cullBoxed = cullPacked
            ? instanceIndex < worldPacked_.positionBoxes.size() && worldPacked_.positionBoxes[instanceIndex][7] != 0.0f
            : mesh.hasPositionBox;
    if (frame.profile != nullptr && frame.worldGpuCulling) {
        // Why draws are not culled (frame profile).
        const int reason = !cullBoxed ? 1 : sourceMesh.sprite || preparedSprite ? 2 : mesh.classicDynamic ? 3
                : instance.dynamicCloud ? 4 : materialMode == 22 ? 5 : 0;
        (*frame.worldCullReasons)[reason].fetch_add(1, std::memory_order_relaxed);
    }
    if (frame.worldGpuCulling && cullBoxed && !sourceMesh.sprite && !preparedSprite && !mesh.classicDynamic &&
            !instance.dynamicCloud && materialMode != 22) {
        const glm::mat4 cullModel = cullPacked ? glm::mat4(1.0f) : spriteModel;
        const glm::mat4 clip = visualCoordinates != 0 ? modelViewProjection : instanceViewProjection * cullModel;
        std::memcpy(cull.clip.data(), glm::value_ptr(clip), sizeof cull.clip);
        if (cullPacked) {
            const auto &box = worldPacked_.positionBoxes[instanceIndex];
            cull.center = {box[0], box[1], box[2], 0.0f};
            cull.half = {box[4], box[5], box[6], 0.0f};
        } else {
            cull.center = mesh.positionCenter;
            cull.half = mesh.positionHalf;
        }
        cull.flags = vk::CullFrustum;
        // Visual coordinates' clip depth is D3D's 0..w; outside native
        // raster the shader maps it to -w..w (2z - w).
        if (visualCoordinates != 0 && !nativeRaster) cull.flags |= vk::CullDepthDirect;
        if (dynamics != nullptr) {
            dynamics->cull = cull;
            dynamics->cullVisual = visualCoordinates != 0;
            dynamics->cullViewProjection = instanceViewProjection;
            dynamics->cullModel = cullModel;
        }
    }
    if (materialMode == 33) {
        NativeScreenTextureRows rows{};
        for (const auto &bitmap : projectionMaterial.bitmaps) {
            if (bitmap.samplerName != "RenderEnv" || !bitmap.generatedUv ||
                NativeShaderUvGenerateMode(*bitmap.generatedUv) != 16u ||
                bitmap.fileGenIntegerParameters.size() < 2 ||
                bitmap.fileGenIntegerParameters[0] == 0 || bitmap.fileGenIntegerParameters[1] == 0)
                continue;
            const auto visualProjection = NativeVisualTransform::Project(visualModelView,
                    NativeShaderProjection::ApplyDepth(instanceNativeProjection, projectionRequirements));
            // CopyNativeWaterTextureRows publishes top-origin storage.
            // The normal camera viewport retains its native flags (1).
            rows = NativeScreenTextureProjection(visualProjection,
                    bitmap.fileGenIntegerParameters[0], bitmap.fileGenIntegerParameters[1],
                    1u, NativeBitmapOrigin(bitmap.archivedFlags54.value_or(0u), true),
                    bitmap.textureCoordinateTransform);
            if (dynamics != nullptr) dynamics->screenBitmap = &bitmap;
            break;
        }
        if (dynamics != nullptr) dynamics->set |= WorldDynamicValues::WaterScreenProjection;
    }
    const auto fogPlane = NativeWorldFogPlane(
            {modelViewProjection[0][3], modelViewProjection[1][3],
             modelViewProjection[2][3], modelViewProjection[3][3]},
            frame.fog.start, frame.fog.end);
    const glm::vec3 instanceCameraPosition = frame.pass.water.cameraPosition != nullptr
            ? *frame.pass.water.cameraPosition
            : useVehicleCamera
            ? NativeVehicleMaterialCameraSample(frame.camera.position, &frame.vehicleCamera.position)
            : frame.camera.position;
    if (dynamics != nullptr) {
        dynamics->materialMode = materialMode;
        dynamics->visualCoordinates = visualCoordinates;
        dynamics->preparedSprite = preparedSprite;
        dynamics->packedLowQualitySprite = packedLowQualitySprite;
        dynamics->requirements = projectionRequirements;
        dynamics->set |= WorldDynamicValues::ViewProjection | WorldDynamicValues::VisualProjection |
                WorldDynamicValues::FogPlane | WorldDynamicValues::CameraPosition;
        dynamics->uncacheable = dynamics->uncacheable || useVehicleCamera || preparedSprite;
    }
    std::array<const sandbox::PhysicsSandboxMaterialBitmap *, 4> terrainBitmaps{};
    std::size_t terrainLayerCount = 0;
    if (visualCoordinates != 0) {
        if (materialMode >= 1 && materialMode <= 3) terrainLayerCount = 4;
        else if (materialMode == 18 || materialMode == 19 ||
                 materialMode == 49 || materialMode == 51) terrainLayerCount = 3;
        else if (materialMode == 10 || materialMode == 11 || materialMode == 24 ||
                 materialMode == 25 || materialMode == 29 || materialMode == 48 ||
                 materialMode == 53 || materialMode == 62 ||
                 (materialMode == 5 && materials_.projectedSpecular[instance.materialIndex])) terrainLayerCount = 1;
        // These single-address programs load GbxVPositionToTexCoord0,
        // including PDisp's DispH01 address rather than its diffuse layer.
        if (terrainLayerCount == 1 && !projectionMaterial.bitmaps.empty())
            terrainBitmaps[0] = &projectionMaterial.bitmaps.front();
        constexpr std::array<std::string_view, 4> layers{"Blend1", "Blend2", "BlendI", "Stripe"};
        for (std::size_t layer = 0; terrainLayerCount > 1 && layer < terrainLayerCount; ++layer) {
            const auto found = std::find_if(projectionMaterial.bitmaps.begin(),
                    projectionMaterial.bitmaps.end(), [&](const auto &bitmap) {
                        return bitmap.samplerName == layers[layer];
                    });
            if (found != projectionMaterial.bitmaps.end()) terrainBitmaps[layer] = &*found;
        }
    }
    const bool nativeTerrainUv = terrainLayerCount != 0 && std::all_of(
            terrainBitmaps.begin(), terrainBitmaps.begin() + terrainLayerCount,
            [](const auto *bitmap) { return bitmap != nullptr && bitmap->generatedUv &&
                    NativeShaderUvGenerateMode(*bitmap->generatedUv) == 4u; });
    if (nativeTerrainUv) {
        const auto world = visualCoordinates == 2 ? NativeVisualWorldPose(glm::mat4(1.0f))
                : visualCoordinates == 3 ? *worldPacked_.positionFrames[instanceIndex]
                : NativeVisualWorldPose(model);
        const auto eye = MakeNativeWaterEyeContext(world, instanceCameraPosition).eyeInVisual;
        std::array<std::array<float, 4>, 8> rows{};
        for (std::size_t layer = 0; layer < terrainLayerCount; ++layer) {
            const auto &bitmap = *terrainBitmaps[layer];
            const auto address = NativeWorldSamplerAddress(
                    bitmap.archivedSamplerFlags, bitmap.archivedFlags4c);
            const auto flags = (bitmap.archivedSamplerFlags & ~0x78u) |
                    (address[0] << 3u) | (address[1] << 5u);
            const auto pair = NativeTerrainUvRows(world, bitmap.textureCoordinateTransform,
                    {eye.x, eye.y, eye.z}, flags);
            rows[layer * 2] = pair[0];
            rows[layer * 2 + 1] = pair[1];
        }
        if (dynamics != nullptr) {
            dynamics->set |= WorldDynamicValues::TerrainUvRows;
            dynamics->terrainWorld = world;
            dynamics->terrainLayerCount = terrainLayerCount;
            dynamics->terrainBitmaps = terrainBitmaps;
        }
    }
    const bool nativeTunnelReflection = materialMode == 27 && visualCoordinates == 2 &&
            geometry_.tunnelPackedNormalBuffer != 0u && instanceIndex < geometry_.tunnelPackedNormalOffsets.size() &&
            geometry_.tunnelPackedNormalOffsets[instanceIndex] != NativePackedWorldPositions::Missing;
    const auto &shaderPasses = scene_->materials[instance.materialIndex].shaderPasses;
    const bool nativeBayEye = NativeBayUsesVertexEye(shaderPasses, materialMode, visualCoordinates);
    if (nativeBayEye) {
        const auto world = NativeVisualWorldPose(visualCoordinates == 2 ? glm::mat4(1.0f) : model);
        const auto context = MakeNativeWaterEyeContext(world, instanceCameraPosition);
        if (dynamics != nullptr) {
            dynamics->set |= WorldDynamicValues::BayEye;
            dynamics->bayWorld = world;
        }
    }
    const bool skipFakeSpec = facts.skipFakeSpec;
    if (nativeTunnelReflection) {
        const auto world = NativeVisualWorldPose(glm::mat4(1.0f));
        const auto eye = MakeNativeWaterEyeContext(world, instanceCameraPosition).eyeInVisual;
        const auto rows = NativeReflectionUvRows(world, materials_.tunnelReflectionXy[instance.materialIndex]);
        if (dynamics != nullptr) dynamics->set |= WorldDynamicValues::TunnelEye;
    }
    const bool nativeWaterEye = NativeWaterUsesVertexEye(materialMode, visualCoordinates) ||
            (materialMode == 55 && visualCoordinates >= 1 && visualCoordinates <= 3);
    if (materialMode == 20 || materialMode == 30) {
        const auto parameters = NativeWaterParameters(
                scene_->materials[instance.materialIndex].shaderPasses);
    }
    if (materialMode == 32) {
        const auto parameters = NativeBayInteriorParametersFor(
                scene_->materials[instance.materialIndex].shaderPasses);
    }
    if (nativeWaterEye) {
        const auto waterWorld = visualCoordinates == 2 ? NativeVisualWorldPose(glm::mat4(1.0f))
                : visualCoordinates == 3 ? *worldPacked_.positionFrames[instanceIndex]
                : NativeVisualWorldPose(model);
        const auto context = MakeNativeWaterEyeContext(waterWorld, instanceCameraPosition);
        if (dynamics != nullptr) {
            dynamics->set |= WorldDynamicValues::WaterEye;
            dynamics->waterWorld = waterWorld;
        }
    }
    const bool worldSpaceSpecular = instanceIndex < geometry_.worldIdentityPackedInstances.size() &&
            geometry_.worldIdentityPackedInstances[instanceIndex];
    // Plane-relative packed mode 2 still needs its merged normal and
    // lighting streams. Its projection frame alone does not prove specular.
    const bool nativeSpecular = materialMode >= 13 && materialMode <= 15 &&
            (instanceIndex >= worldPacked_.instances.size() ||
             !worldPacked_.instances[instanceIndex] || worldSpaceSpecular);
    {
        // RenderVisual's pre-pass queues leave out a static visual whose
        // shader requires 0x100 (or a late phase), and the general queues
        // the transparent shaders (archive flag 0x200000).
        bool baseOnly = false;
        if (deferred_.maskReady && frame.pass.mainSceneColor && !headlightPassActive_ && !instance.dynamicVehicle) {
            const auto queue = NativeDeferredPrepassQueue(1u, instanceMaterial.effectiveShaderRequirementFlags.value_or(
                    instanceMaterial.shaderRequirementFlags));
            baseOnly = !queue || (*queue != 0u && *queue != 3u && (instanceMaterial.shaderFlags & 0x200000u) != 0u);
        }
        // A water capture's programs sample the base shadow map alone.
        // Such a visual's program reads the shadow map itself, with no
        // image-space mask: it takes no VDepAmbOcc either.
    }
    const bool nativeNormYDiffusePrelight = materialMode == 38 &&
            NativeWorldNormYDiffusePrelightShader(instanceMaterial) &&
            (instanceIndex >= worldPacked_.instances.size() || !worldPacked_.instances[instanceIndex] ||
             (worldSpaceSpecular && NativeWorldPackedNormYPrelightShader(instanceMaterial)));
    const bool nativeBaseDiffusePrelight = (nativeNormYDiffusePrelight ||
            ((materialMode == 16 || materialMode == 17) &&
             NativeWorldBaseDiffusePrelightShader(instanceMaterial))) &&
            !sourceMesh.sprite && !instance.dynamicVehicle && !instance.dynamicCloud &&
            (instanceIndex >= worldPacked_.instances.size() ||
             !worldPacked_.instances[instanceIndex] || worldSpaceSpecular);
    const bool nativeTwoSidedDiffusePrelight = materialMode == 17 &&
            !sourceMesh.sprite && !instance.dynamicVehicle && !instance.dynamicCloud &&
            NativeWorldTwoSidedDiffusePrelightShader(instanceMaterial) &&
            (instanceIndex >= worldPacked_.instances.size() ||
             !worldPacked_.instances[instanceIndex] || worldSpaceSpecular);
    const bool terrainMapPrelight = materialMode == 2 || materialMode == 3 ||
            (materialMode >= 49 && materialMode <= 51);
    if (nativeSpecular || nativeBaseDiffusePrelight || terrainMapPrelight || materialMode == 64) {
        const NativeWorldSpecularFrame &specularFrame = instanceDerived_->SpecularFrame(
                instanceIndex, worldSpaceSpecular ? glm::mat4(1.0f) : model,
                frame.specularLightRotation);
        const glm::vec3 eyeInVisual = NativeWorldSpecularEye(specularFrame, instanceCameraPosition);
        if (dynamics != nullptr) {
            dynamics->set |= WorldDynamicValues::Specular;
            dynamics->worldSpaceSpecular = worldSpaceSpecular;
            dynamics->specularLight = frame.specularLightRotation;
            dynamics->specularFrame = specularFrame;
        }
    }
    if (dynamics != nullptr) dynamics->set |= WorldDynamicValues::VDepViewProjection;
    const auto &genericMaterial =
            scene_->materials[instance.materialIndex];
    const auto fixedSkyColor = materialMode == 43
            ? NativeFixedSkyColor(genericMaterial) : std::nullopt;
    const glm::vec3 materialAmbient = genericMaterial.hasGenericMaterial
            ? glm::make_vec3(
                      genericMaterial.genericMaterialValues.data() + 7u)
            : glm::vec3(1.0f);
    const glm::vec3 materialEmissive = genericMaterial.hasGenericMaterial
            ? glm::make_vec3(
                      genericMaterial.genericMaterialValues.data() + 11u)
            : glm::vec3(1.0f);
    const bool debugInstance = frame.diagnostics.instanceIds;
    const std::uint32_t debugId = static_cast<std::uint32_t>(
            &instance - scene_->instances.data()) + 1u;
    // Vehicles are white: their silhouette, apart from the scene's ids.
    const glm::vec3 debugColor = instance.dynamicVehicle ? glm::vec3(1.0f) : glm::vec3(
            static_cast<float>(debugId & 0xffu) / 255.0f,
            static_cast<float>((debugId >> 8u) & 0xffu) / 255.0f,
            static_cast<float>((debugId >> 16u) & 0xffu) / 255.0f);
    // Only the instance-ID path reads the color.
    if (debugInstance) {
        ds.Set(worldProgram_.debugInstanceSlot, true);
        ds.SetFloats(worldProgram_.debugInstanceColorSlot, glm::value_ptr(debugColor), 3u, 1);
    }
    // Proven world delayed routes use native automatic output alpha. Preserve
    // the existing authored/continuous-alpha path for other material modes.
    const auto effectiveShaderApplyField =
            materials_.effectiveShaderApplyFields[instance.materialIndex].value_or(
                    instanceMaterial.shaderApplyField);
    const NativeAlphaState alphaTest = nativeWorldState != nullptr
            ? nativeWorldState->alpha : NativeAlphaTest(instanceMaterial,
                    textures.diffuse >= 0 || useVehicleSkin, effectiveShaderApplyField);
    if (transparent && !frame.pass.water.fogPass && nativeWorldState == nullptr) {
        const bool automaticCutout = materialMode != 60 &&
                alphaTest.compare != 6 &&
                (effectiveShaderApplyField & 0x1fu) == 4u &&
                ((effectiveShaderApplyField >> 5u) & 0x1fu) == 5u;
        ds.BlendFunc(automaticCutout ? VK_BLEND_FACTOR_ONE : VK_BLEND_FACTOR_SRC_ALPHA,
                     VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA);
    }
    // Coast's packed road permutation is submitted with the native
    // DefaultClouds function at 398 ms plus the captured 8 ms scene
    // origin. Its material clock is frozen during the countdown and then
    // follows race time. Restrict this clock to the exact prelit
    // CoastRoad visual so vehicle and other weather consumers retain
    // their independently captured phase.
    constexpr float CoastRoadCloudInitialPhase = 0.406f;
    const bool nativeCoastRoadCloudPhase = materialMode == 14 &&
            instance.meshIndex < geometry_.meshVertexColorIsPrelight.size() &&
            geometry_.meshVertexColorIsPrelight[instance.meshIndex];
    const float coastRoadCloudPhase = std::fmod(
            CoastRoadCloudInitialPhase +
                    0.001f * static_cast<float>(std::max(
                            frame.state.racePresentationTimeMs, 0)),
            1.0f);
    if (dynamics != nullptr) {
        dynamics->set |= WorldDynamicValues::CloudPhase;
        dynamics->coastRoadCloudPhase = nativeCoastRoadCloudPhase;
    }
    if (instanceMaterial.water) {
        const auto &captures = frame.materialWaterCaptures[instance.materialIndex];
        for (unsigned slot = 0; slot < captures.size(); ++slot) {
            const auto *capture = captures[slot];
            units.Activate(19u + slot);
            const bool native = materialMode == 20 || materialMode == 30 || materialMode == 33;
            units.Bind(false, capture == nullptr ? 0u
                    : capture->standIn != 0u ? capture->standIn
                    : native ? capture->target->nativeColor : capture->target->color);
            if (capture && dynamics != nullptr) {
                dynamics->set |= slot == 0u ? WorldDynamicValues::WaterReflectionProjection
                                            : WorldDynamicValues::WaterRefractionProjection;
            }
        }
        units.Activate(0u);
    }
    auto materialAnimation = BaySignAnimation(
            scene_->materials[instance.materialIndex].sourcePath,
            shaderFunctionAdapterTimeMs_);
    if (materialMode == 59) {
        materialAnimation[0] = NativeStadiumStartLightPhase(
                frame.state.racePresentationTimeMs);
    }
    if (dynamics != nullptr) {
        dynamics->set |= WorldDynamicValues::MaterialAnimation;
        dynamics->signPeriod = BaySignPeriod(scene_->materials[instance.materialIndex].sourcePath);
    }
    const glm::vec3 vdepEyeVisual = glm::vec3(
            instanceDerived_->InverseModel(instanceIndex, model) *
            glm::vec4(frame.camera.position, 1.0f));
    if (dynamics != nullptr) {
        dynamics->set |= WorldDynamicValues::SlotEye;
        dynamics->inverseModel = instanceDerived_->InverseModel(instanceIndex, model);
    }
    if (materialMode == 63) {
        const glm::vec3 nativeSunInVisual = glm::normalize(
                glm::inverse(glm::mat3(model)) * -frame.sunDirection);
    }
    if (dynamics != nullptr) dynamics->set |= WorldDynamicValues::VDepTreeMipMaxZ;
    const char *materialDebug = frame.diagnostics.materialDebug;
    const bool instanceReceivesShadows =
                !captureLighting.shadows ||
                !options_.worldShadowMapsEnabled || !mood_.directionalLightCastsShadows || lowSunWithoutWorldShadows_ ||
                        // Water takes no shadow, but SeaTransMultiYPC3 (rivers) does.
                        (scene_->materials[instance.materialIndex].water && materialMode != 30) ||
                        NativeWorldDirectionalShadowReceiverRejected(
                                instance.shadowReceiverGroupMask,
                                scene_->materials[instance.materialIndex]
                                        .shaderShadowReceiverGroupMask)
                        ? false : true;
    units.Activate(0u);
    if (materialMode == 9) {
        units.Bind(false, sceneTextures_.skyColorTexture);
    } else if (materialMode == 43 && sceneTextures_.skyCeilingTexture != 0u) {
        units.Bind(false, sceneTextures_.skyCeilingTexture);
    } else if (useVehicleSkin) {
        units.Bind(false, selectedVehicleSkinTexture);
    } else if (textures.diffuse >= 0 &&
        static_cast<std::size_t>(textures.diffuse) < textures_.size()) {
        bindTextureWithLodBias(textures.diffuse, primaryLodBias);
    } else {
        units.Bind(false, 0u);
    }
    SetInstanceSamplers(ds, frame, units, instance, instanceMaterial, textures, materialMode, nativeWarpLighting,
                        nativeStartLogo, nativeRoadMain, transparent);
    const auto &drawBitmaps =
            scene_->materials[instance.materialIndex].bitmaps;
    const bool pointAdvert = materialMode == 4 &&
            HasTexture(textures.diffuse) &&
            std::any_of(drawBitmaps.begin(), drawBitmaps.end(),
                        [](const auto &bitmap) {
                return bitmap.samplerName == "Advert" &&
                        NativeWorldUsesPointSampler(
                                bitmap.archivedSamplerFlags);
            });
    if (pointAdvert) {
        // TSelfI TDiffA PX2 preserves the Advert keeper's point filter.
        vk::SamplerDesc &sampling = units.Sampling(*gpu_);
        sampling.minFilter = sampling.magFilter = VK_FILTER_NEAREST;
        sampling.mipmap = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    }
    if (mesh.sprite || materials_.doubleSided[instance.materialIndex]) {
        ds.CullEnable(false);
    } else {
        ds.CullEnable(true);
    }
    // The mesh's vertex input, with the unit vectors it was packed with,
    // and this draw's sprite streams and sorted indices.
    const bool cachedNativeVectors = nativeUnitVectorCompression && mesh.hasNativeUnitVectorInput;
    vk::VertexInputState &input = ds.Vertices();
    sharedGeometry = mesh.shared && spritePositions.buffer == VK_NULL_HANDLE &&
            spriteColors.buffer == VK_NULL_HANDLE && (!cachedNativeVectors || mesh.sharedNativeVectors);
    if (sharedGeometry) {
        input = cachedNativeVectors ? geometry_.sharedNativeUnitVectorInputs[mesh.packedColor]
                                    : geometry_.sharedVertexInputs[mesh.packedColor];
    } else {
        input = cachedNativeVectors ? mesh.nativeUnitVectorInput : mesh.vertexInput;
    }
    if (spritePositions.buffer != VK_NULL_HANDLE) {
        input.buffers[SpritePositionBinding] = spritePositions.buffer;
        input.offsets[SpritePositionBinding] = spritePositions.offset;
    }
    if (spriteColors.buffer != VK_NULL_HANDLE) {
        input.buffers[SpriteColorBinding] = spriteColors.buffer;
        input.offsets[SpriteColorBinding] = spriteColors.offset;
    }
    SortedSpriteIndices::Apply(&mesh, input, frame.spriteFrame);
    const bool hasGeneratedPrelight =
            ((materialMode >= 13 && materialMode <= 19) || materialMode == 34 || materialMode == 10 || materialMode == 11 ||
             materialMode == 24 || materialMode == 25 || materialMode == 29 ||
             materialMode == 31 || materialMode == 32 ||
             materialMode == 38 || materialMode == 41 || materialMode == 42 || materialMode == 46 || materialMode == 48) &&
            instanceIndex < geometry_.worldVertexPrelightOffsets.size() &&
            geometry_.worldVertexPrelightOffsets[instanceIndex] !=
                    std::numeric_limits<std::size_t>::max();
    bool useTransTreeMip = false;
    float transTreeMipAlpha = 1.0f;
    // AlpineTunnelGlowVolumePC2 writes GbxTransTreeMip.x into its COLOR0
    // alpha unconditionally.
    if ((materialMode == 38 && (hasGeneratedPrelight || nativeNormYDiffusePrelight) &&
         scene_->materials[instance.materialIndex].shaderTransTreeMipEnabled) ||
        materialMode == 57) {
        const bool packed = instanceIndex < worldPacked_.instances.size() &&
                worldPacked_.instances[instanceIndex];
        if (packed || instance.mipBindings.empty()) {
            // AddNewPacked creates a parentless TreePacked; the native
            // GenColorAlpha constant keeps its default one.
            useTransTreeMip = true;
        } else {
            // The alpha follows the mip selection each frame: a value
            // of the frame; the shading differs without a fresh one
            // (frames where that changes draw it by its code).
            const auto &nearest = instance.mipBindings.back();
            const bool main = frame.visibility.TreeMipFromMain(nearest.selectorIndex);
            const std::optional<float> alpha = frame.visibility.TreeMipAlpha(nearest.selectorIndex, main);
            if (alpha) {
                useTransTreeMip = true;
                transTreeMipAlpha = *alpha;
            }
            if (dynamics != nullptr) {
                dynamics->set |= WorldDynamicValues::TreeMipAlpha;
                dynamics->treeMipSelector = nearest.selectorIndex;
                dynamics->treeMipMain = main;
                dynamics->treeMipFresh = alpha.has_value();
            }
        }
    }
    // An unproved/stale MIP constant must not masquerade as native alpha.
    const bool nativeDiffusePrelightReady = nativeBaseDiffusePrelight &&
            (!nativeNormYDiffusePrelight || !instanceMaterial.shaderTransTreeMipEnabled || useTransTreeMip);
    if (frame.diagnostics.traceWorldPrelight &&
        (materialMode == 17 || materialMode == 19 || materialMode == 31 ||
         materialMode == 32 || materialMode == 38)) {
        std::fprintf(stderr,
                "world-prelight instance=%zu mesh=%u generated=%d packed=%d "
                "selector=%u mip-alpha-enabled=%d mip-alpha=%a native-normy=%d native-diffuse=%d\n",
                instanceIndex, instance.meshIndex, hasGeneratedPrelight,
                instanceIndex < worldPacked_.instances.size() &&
                        worldPacked_.instances[instanceIndex],
                instance.mipBindings.empty() ? UINT32_MAX
                        : instance.mipBindings.back().selectorIndex,
                useTransTreeMip, static_cast<double>(transTreeMipAlpha),
                nativeNormYDiffusePrelight, nativeDiffusePrelightReady);
    }
    // Per-instance streams: generated prelight colors (10), packed
    // world positions (11) and tunnel normals (13). They follow the
    // mesh's own vertex numbering: with the shared geometry the
    // program reads the first two from the storage blocks at the
    // mesh's place in it (uStreamPull; drawInstancesAfter binds the
    // blocks); tunnel normals keep the mesh's own buffers.
    static const bool streamPullOff = std::getenv("FOREVERVIEWER_STREAM_PULL") != nullptr &&
            std::strcmp(std::getenv("FOREVERVIEWER_STREAM_PULL"), "0") == 0;
    const bool pullStreams = !streamPullOff && sharedGeometry && !nativeTunnelReflection && streamBlocksBound &&
            (hasGeneratedPrelight || hasPackedPosition) && worldProgram_.streamPullSlot.Valid() &&
            worldProgram_.drawDataBindings[1] >= 0 && worldProgram_.drawDataBindings[2] >= 0;
    if (sharedGeometry && !pullStreams && (hasGeneratedPrelight || hasPackedPosition || nativeTunnelReflection)) {
        sharedGeometry = false;
        input = cachedNativeVectors ? mesh.nativeUnitVectorInput : mesh.vertexInput;
        SortedSpriteIndices::Apply(&mesh, input, frame.spriteFrame);
    }
    std::array<int, 4> streamPull{};
    if (pullStreams) {
        const auto shift = static_cast<std::int64_t>(mesh.sharedFirstVertex);
        if (hasGeneratedPrelight) {
            streamPull[0] = static_cast<int>(
                    static_cast<std::int64_t>(geometry_.worldVertexPrelightOffsets[instanceIndex] / 4u) - shift);
            streamPull[2] = 1;
        }
        if (hasPackedPosition) {
            streamPull[1] = static_cast<int>(
                    static_cast<std::int64_t>(worldPacked_.positionOffsets[instanceIndex]) - shift);
            streamPull[3] = 1;
        }
    }
    if (hasGeneratedPrelight && !pullStreams) {
        input.Binding(PrelightBinding, gpu_->Handle(geometry_.worldVertexPrelightBuffer),
                      geometry_.worldVertexPrelightOffsets[instanceIndex], 4u);
        input.Attribute(10u, PrelightBinding, VK_FORMAT_B8G8R8A8_UNORM, 0u);
    } else {
        input.RemoveAttribute(10u);
    }
    if (hasPackedPosition && !pullStreams) {
        input.Binding(PackedPositionBinding, gpu_->Handle(worldPacked_.positionBuffer),
                      worldPacked_.positionOffsets[instanceIndex] * 3u * sizeof(float), 3u * sizeof(float));
        input.Attribute(11u, PackedPositionBinding, VK_FORMAT_R32G32B32_SFLOAT, 0u);
    } else {
        input.RemoveAttribute(11u);
    }
    if (nativeTunnelReflection) {
        input.Binding(TunnelNormalBinding, gpu_->Handle(geometry_.tunnelPackedNormalBuffer),
                      geometry_.tunnelPackedNormalOffsets[instanceIndex] * sizeof(std::uint32_t), sizeof(std::uint32_t));
        input.Attribute(13u, TunnelNormalBinding, VK_FORMAT_A2B10G10R10_SNORM_PACK32, 0u);
    } else {
        input.RemoveAttribute(13u);
    }
    if (nativeUnitVectorCompression && !cachedNativeVectors) {
        SetUnitVectorAttributes(input, gpu_->Handle(mesh.nativeUnitVectorBuffer));
    }
    if (materialMode == 26) {
        // The native fixed-function rear-light draw uses D3DCMP_LESSEQUAL.
        // Its D24 value is equal to the body at parts of the inset lamp
        // surface, so the stricter vehicle compare hides the housing.
        ds.DepthCompare(VK_COMPARE_OP_LESS_OR_EQUAL);
    }
    // D3D9's fixed-point depth interpolator keeps a shallow inner body
    // triangle in front where OpenGL reverses two values separated by
    // less than one millionth. A tiny slope term reproduces that ordering
    // without applying a constant bias to the body against the world.
    if (nativeMainVehicleBody || nativeStartRoadBorder) {
        ds.PolygonOffsetEnable(true);
        if (nativeStartRoadBorder) {
            // D3D's fixed-point interpolation keeps the coplanar border
            // in front of the start-logo quad by thirteen D24 units.
            ds.PolygonOffsetValues(0.0f, -13.0f);
        } else {
            ds.PolygonOffsetValues(0.0006f, 0.0f);
        }
    }
    if (nativeWorldState != nullptr) {
        BindNativeWorldState(*nativeWorldState, ds);
    }
    // Instance ids replace what lies behind: a blend would mix two ids.
    if (debugInstance) ds.BlendEnable(false);
    // The IsNight moods' lamp reflections add by the scene's alpha, and the
    // game draws its alpha-tested opaque surfaces after them: here, drawn
    // before them, they leave no alpha (no reflection is added on them).
    const bool zeroOutputAlpha = mood_.isNight && frame.pass.mainSceneColor && !transparent && alphaTest.compare != 6 &&
            !headlightPassActive_ && !debugInstance && !ds.BlendEnabled();
    // D3D9 fog after the pixel stage, as world.frag applies it.
    const bool nativeDrawFog = frame.fog.enabled && !frame.pass.vdepCapture && frame.fog.worldEnabled &&
            NativeWorldShaderFogEnabled(projectionRequirements) && !instance.dynamicCloud;
    if (headlightPassActive_) {
        // The headlight pass adds its term to what the scene drew;
        // a translucent surface's, weighed by its output alpha.
        ds.BlendEnable(true);
        // An opaque CSpecL receiver's projector program writes
        // LightReflect * gloss as its alpha (the lamp reflections'
        // mask); the others leave the alpha as drawn.
        const bool writesReflectAlpha = !instanceMaterial.transparent &&
                (materialMode == 13 || materialMode == 14) &&
                !materials_.selfIllumCSpecL[instance.materialIndex];
        ds.BlendFuncSeparate(instanceMaterial.transparent ? VK_BLEND_FACTOR_SRC_ALPHA : VK_BLEND_FACTOR_ONE,
                             VK_BLEND_FACTOR_ONE,
                             writesReflectAlpha ? VK_BLEND_FACTOR_ONE : VK_BLEND_FACTOR_ZERO,
                             writesReflectAlpha ? VK_BLEND_FACTOR_ZERO : VK_BLEND_FACTOR_ONE);
        // Bay's glass (mode 32) feeds the projector into its reflection
        // weight, so its pass redraws the whole opaque result instead.
        if (materialMode == 32 && !instanceMaterial.transparent) ds.BlendEnable(false);
        ds.DepthWrite(false);
    }
    // (The VDep capture rasterizes into its own target.)
    const NativeMainRasterScope nativeRasterScope(ds, nativeRaster,
            frame.pass.water.viewProjection != nullptr ? frame.pass.water.width
                    : frame.pass.vdepCapture ? vdep_.targetWidth : frame.width,
            frame.pass.water.viewProjection != nullptr ? frame.pass.water.height
                    : frame.pass.vdepCapture ? vdep_.targetHeight : frame.height,
            frame.pass.water.topOrigin);
    bool authoredDrawn = false;
#ifdef FOREVERVIEWER_AUTHORED_SHADERS
    // The retained state the game's programs read for this draw: poses,
    // projection, eye, mood light, adapter time, fog and clouds.
    // What a draw through the game's programs reads (see GameDrawSetup).
    GameDrawSetup gameSetup;
    gameSetup.instance = &instance;
    gameSetup.instanceIndex = instanceIndex;
    gameSetup.material = &instanceMaterial;
    gameSetup.sourceMesh = &sourceMesh;
    gameSetup.mesh = &mesh;
    gameSetup.alphaTest = alphaTest;
    gameSetup.authoredSprite = authoredSprite;
    gameSetup.authoredVehicle = authoredVehicle;
    gameSetup.debugInstance = debugInstance;
    gameSetup.nativeRaster = nativeRaster;
    gameSetup.nativeUnitVectorCompression = nativeUnitVectorCompression;
    gameSetup.instanceReceivesShadows = instanceReceivesShadows;
    gameSetup.useVehicleSkin = useVehicleSkin;
    gameSetup.zeroOutputAlpha = zeroOutputAlpha;
    gameSetup.nativeDrawFog = nativeDrawFog;
    gameSetup.hasPreLightMapping = hasPreLightMapping;
    gameSetup.visualCoordinates = visualCoordinates;
    gameSetup.nativeDiffuseIndex = nativeDiffuseIndex;
    gameSetup.cloudUv = &cloudUv;
    gameSetup.cloudWorld = cloudWorld;
    gameSetup.visualModelView = visualModelView;
    gameSetup.instanceNativeProjection = &instanceNativeProjection;
    gameSetup.instanceView = instanceView;
    gameSetup.modelViewProjection = modelViewProjection;
    gameSetup.projectionRequirements = projectionRequirements;
    gameSetup.textures = textures;
    gameSetup.preLightMapping = preLightMapping;
    gameSetup.corpusLights = &corpusLights;
    gameSetup.spritePositions = spritePositions;
    gameSetup.spriteColors = spriteColors;
    gameSetup.spriteUvs = spriteUvs;
    gameSetup.units = &units;
    gameSetup.splitStart = splitStart;
    const auto nativeDrawInputs = [&] { return GameDrawInputs(gameSetup, frame); };
    // The viewport's fixed registers the programs read (RenderCameraBegin,
    // LightLoadAndEnable, BindedConstantSetFog).
    const auto SetFixedState = [&](NativeWorldFixedState &fixedState) { GameFixedState(gameSetup, frame, fixedState); };
    // The scene pass and the water captures draw through the game's programs.
    // The water captures too (their fog pass draws through the game's
    // standard shaders: its LEQUAL redraw has the same position arithmetic).
    const bool colorPassCamera = frame.pass.mainSceneColor || frame.pass.water.capture != nullptr ||
            frame.pass.vdepCapture ||
            (frame.pass.sceneBackground);
    // D3D9 user clip plane 0 under a vertex program: the capture's world
    // plane in the draw's visual space (the programs test their input
    // position against it).
    gameSetup.colorPassCamera = colorPassCamera;
    const auto authoredClipPlane = [&] { return GameClipPlane(gameSetup, frame); };
#ifdef FOREVERVIEWER_AUTHORED_SHADERS
    // The deferred pre-pass through the game's programs: GeomToDepth or
    // GeomToFaceNormalInC (deferred_.stdGpuMode), the _Alpha01 variant for an
    // alpha-tested draw, with its alpha image.
    if (deferred_.stdGpuMode != 0u && deferred_.prepassActive && !sourceMesh.sprite) {
        DrawGamePrepass(gameSetup, frame);
        return;
    }
#endif
    // A fixed-function material with its generated programs and recorded
    // pixel stages.
    const auto &fixedPass = materials_.authoredFixed[instance.materialIndex];
    if (fixedPass && colorPassCamera && nativeRaster && !debugInstance && !frame.pass.water.fogPass &&
            !headlightPassActive_ && !deferred_.prepassActive && !sourceMesh.sprite &&
            (!instance.dynamicVehicle || authoredVehicle) && !instance.dynamicCloud) {
        const VkBuffer vertices = gpu_->Handle(mesh.vertexBuffer);
        std::array<AuthoredVertexStream, 6> streams{{
            {EPlugVDcl_Position, EPlugVDclType_Float3, vertices, sizeof(GpuVertex), offsetof(GpuVertex, position)},
            {EPlugVDcl_Normal, EPlugVDclType_Float3, vertices, sizeof(GpuVertex), offsetof(GpuVertex, normal)},
            {EPlugVDcl_Color0, mesh.packedColor ? EPlugVDclType_ColorD3D : EPlugVDclType_Float4,
                    vertices, sizeof(GpuVertex), offsetof(GpuVertex, color)},
            {EPlugVDcl_TexCoord0, EPlugVDclType_Float2, vertices, sizeof(GpuVertex), offsetof(GpuVertex, uv)},
            {EPlugVDcl_TexCoord1, EPlugVDclType_Float2, vertices, sizeof(GpuVertex), offsetof(GpuVertex, uv1)},
            {EPlugVDcl_TexCoord2, EPlugVDclType_Float2, vertices, sizeof(GpuVertex), offsetof(GpuVertex, uv2)}}};
        if (visualCoordinates == 2 || visualCoordinates == 3) {
            // Packed visuals: positions and normals in the packed frame.
            streams[0].buffer = gpu_->Handle(worldPacked_.positionBuffer);
            streams[0].stride = 3 * sizeof(float);
            streams[0].offset = worldPacked_.positionOffsets[instanceIndex] * 3 * sizeof(float);
            if (worldPacked_.normalBuffer != 0u) {
                streams[1].buffer = gpu_->Handle(worldPacked_.normalBuffer);
                streams[1].stride = 3 * sizeof(float);
                streams[1].offset = worldPacked_.positionOffsets[instanceIndex] * 3 * sizeof(float);
            }
        } else if (nativeUnitVectorCompression) {
            streams[1].type = EPlugVDclType_Dec3N;
            streams[1].buffer = gpu_->Handle(mesh.nativeUnitVectorBuffer);
            streams[1].stride = sizeof(GpuNativeUnitVectors);
            streams[1].offset = offsetof(GpuNativeUnitVectors, packed);
        }
        NativeWorldShaderInputs inputs = nativeDrawInputs();
        NativeWorldFixedState fixedState;
        SetFixedState(fixedState);
        inputs.fixedState = &fixedState;
        AuthoredFixedPass::Draw draw;
        draw.inputs = &inputs;
        if (cloudUv) draw.cloudXy = *cloudUv;
        draw.streams = streams.data(); draw.streamCount = streams.size();
        draw.indices = gpu_->Handle(mesh.indexBuffer); draw.count = mesh.indexCount;
        draw.alphaTest = {static_cast<std::uint32_t>(alphaTest.compare + 2),
                static_cast<std::uint32_t>(std::lround(alphaTest.reference * 255.0f)), 0u};
        draw.alphaTest.fog = nativeDrawFog;
        draw.alphaTest.fogColor = frame.fog.packedColor;
        draw.alphaTest.zeroAlpha = zeroOutputAlpha;
        draw.alphaTest.clipPlane = authoredClipPlane();
        draw.value = [&](const NativeAuthoredValueRequest &request, NativeAuthoredWords *words, std::size_t count) {
            // The start lights' glow: red, amber from -866.7 ms, green from
            // the start (a third of the glow image each).
            if (const auto &glow = materials_.trafficLightGlows[instance.materialIndex];
                    glow && request.definition == 149u && request.usage == glow->layer && count == 2u) {
                const auto time = frame.state.racePresentationTimeMs;
                if (glow->startSign) {
                    // Frames 0, 1, 2 at D3D offsets 2/3, 1/3, 0.
                    const float animation = NativeStadiumStartLightPhase(time);
                    const float frameIndex = std::floor(3.0f * animation * 0.99999f);
                    const std::array<std::array<float, 4>, 2> rows{{{1, 0, 0, 0},
                                                                    {0, 1.0f / 3.0f, 0, (2.0f - frameIndex) / 3.0f}}};
                    std::memcpy(words, rows.data(), sizeof rows);
                    return true;
                }
                const float phase = 3 * time < -2600 ? 0.0f : time < 0 ? 1.0f / 3.0f : 2.0f / 3.0f;
                const std::array<std::array<float, 4>, 2> rows = glow->horizontal
                        ? std::array<std::array<float, 4>, 2>{{{1.0f / 3.0f, 0, 0, phase}, {0, 1, 0, 0}}}
                        : std::array<std::array<float, 4>, 2>{{{1, 0, 0, 0}, {0, 1.0f / 3.0f, 0, phase}}};
                std::memcpy(words, rows.data(), sizeof rows);
                return true;
            }
            if (request.definition != 0u || request.usage != 0u || count != 4u) return false;
            std::array<std::array<float, 4>, 4> rows;
            for (std::size_t row = 0; row < 4; ++row)
                for (std::size_t column = 0; column < 4; ++column)
                    rows[row][column] = modelViewProjection[column][row];
            std::memcpy(words, rows.data(), sizeof rows);
            return true;
        };
        const auto &layers = materials_.authoredFixedLayers[instance.materialIndex];
        draw.texture = [&](const NativeAuthoredSampler &, std::uint32_t layer, CPlugBitmapAddress &)
                -> std::optional<AuthoredShaderTextureBinding> {
            if (layer >= layers.size() || layers[layer].texture == 0u) return {};
            return AuthoredShaderTextureBinding{0u, layers[layer].texture, layers[layer].sampler};
        };
        draw.flippedRows = [&](std::uint32_t layer) {
            return layer < layers.size() && layers[layer].flippedRows;
        };
        std::string diagnostic;
        units.Apply(ds, worldSamplerUnits_);
        if (CrowdCapture *capture = CrowdCapturing()) NoteCrowdDraw(*capture, inputs, gameSetup, frame, false, false);
        GameSlotRecorder recorder;
        recorder.fixed = fixedPass;
        draw.batchable = fixedKept != nullptr;
        if (fixedKept != nullptr) GameSlotRecording() = &recorder;
        authoredDrawn = fixedPass->UpdateUvFunctions(shaderFunctionAdapterTimeMs_, &diagnostic) &&
                fixedPass->DrawElements(draw, &diagnostic);
        GameSlotRecording() = nullptr;
        if (fixedKept != nullptr && authoredDrawn)
            KeepGameDraws(*fixedKept, fixedKey, gpu_->ResourceGeneration(), recorder, gameSetup, instance, instanceIndex,
                          frame, model, frame.pass.water.capture != nullptr && frame.pass.water.viewProjection != nullptr);
        if (!authoredDrawn || CACHED_GETENV("FOREVERVIEWER_TRACE_AUTHORED_SHADERS") != nullptr)
            std::fprintf(stderr, "authored-fixed-draw instance=%zu material=%u drawn=%d source=%s shader=%s diagnostic=%s\n",
                    instanceIndex, instance.materialIndex, authoredDrawn, instanceMaterial.sourcePath.c_str(),
                    instanceMaterial.shaderPath.c_str(), diagnostic.c_str());
    }
    GameDrawTrace gameTrace;
    authoredDrawn = DrawGameWorld(gameSetup, ds, frame, authoredDrawn, &gameTrace);
    const bool retained = gameTrace.retained, retainedPrelightReady = gameTrace.prelightReady,
            retainedShadowReady = gameTrace.shadowReady;
    const auto &authored = materials_.authoredPreLight[instance.materialIndex];
    if (!authoredDrawn && authored && frame.pass.mainSceneColor && nativeRaster && nativeDiffuseRows && !debugInstance && !frame.pass.water.fogPass && !headlightPassActive_ && !deferred_.prepassActive &&
            !sourceMesh.sprite && !instance.dynamicVehicle && !instance.dynamicCloud) {
        AuthoredPreLight::Draw draw;
        draw.alphaTest = {static_cast<std::uint32_t>(alphaTest.compare + 2),
                static_cast<std::uint32_t>(std::lround(alphaTest.reference * 255.0f)), 0};
        for (std::size_t row = 0; row < 4; ++row)
            for (std::size_t column = 0; column < 4; ++column)
                draw.cameraRows[row][column] = modelViewProjection[column][row];
        const VkBuffer vertices = gpu_->Handle(mesh.vertexBuffer);
        draw.position = {vertices, sizeof(GpuVertex), offsetof(GpuVertex, position)};
        if (visualCoordinates == 2 || visualCoordinates == 3)
            draw.position = {gpu_->Handle(worldPacked_.positionBuffer), 3 * sizeof(float),
                    worldPacked_.positionOffsets[instanceIndex] * 3 * sizeof(float)};
        draw.color = {vertices, sizeof(GpuVertex), offsetof(GpuVertex, color)};
        draw.uv = {vertices, sizeof(GpuVertex), offsetof(GpuVertex, uv)};
        draw.packedColor = mesh.packedColor;
        draw.indices = gpu_->Handle(mesh.indexBuffer);
        draw.count = mesh.indexCount;
        draw.diffuse = textures_[static_cast<std::size_t>(textures.diffuse)].name;
        draw.sampler = units.Sampler(0);
        std::string diagnostic;
        units.Apply(ds, worldSamplerUnits_);
        authoredDrawn = authored->DrawElements(draw, &diagnostic);
        if (!authoredDrawn)
            std::fprintf(stderr, "Authored PreLight draw fallback: %s\n", diagnostic.c_str());
        if (CACHED_GETENV("FOREVERVIEWER_TRACE_AUTHORED_SHADERS") != nullptr)
            std::fprintf(stderr, "authored-prelight-draw instance=%zu material=%u drawn=%d coordinates=%d\n",
                    instanceIndex, instance.materialIndex, authoredDrawn, visualCoordinates);
    }
    const auto &authoredCloud = materials_.authoredTSelfI[instance.materialIndex];
    if (!authoredDrawn && authoredCloud && materialMode == 47 && frame.pass.mainSceneColor && nativeRaster &&
            nativeDiffuseIndex >= 0 && cloudUv && !debugInstance && !frame.pass.water.fogPass && !headlightPassActive_ && !deferred_.prepassActive &&
            !sourceMesh.sprite && !instance.dynamicVehicle && !instance.dynamicCloud) {
        AuthoredTSelfI::Draw draw;
        draw.alphaTest = {static_cast<std::uint32_t>(alphaTest.compare + 2),
                static_cast<std::uint32_t>(std::lround(alphaTest.reference * 255.0f)), 0};
        for (std::size_t row = 0; row < 4; ++row)
            for (std::size_t column = 0; column < 4; ++column)
                draw.cameraRows[row][column] = modelViewProjection[column][row];
        // The loader uses the world pose of the submitted position stream,
        // not the pre-merge placement of a visual packed into world/frame coordinates.
        draw.cloudRows = NativeProjectedCloudUvRows(cloudWorld, *cloudUv);
        const VkBuffer vertices = gpu_->Handle(mesh.vertexBuffer);
        draw.position = {vertices, sizeof(GpuVertex), offsetof(GpuVertex, position)};
        if (visualCoordinates == 2 || visualCoordinates == 3)
            draw.position = {gpu_->Handle(worldPacked_.positionBuffer), 3 * sizeof(float),
                    worldPacked_.positionOffsets[instanceIndex] * 3 * sizeof(float)};
        draw.normal = {vertices, sizeof(GpuVertex), offsetof(GpuVertex, normal)};
        draw.packedNormal = nativeUnitVectorCompression;
        if (draw.packedNormal)
            draw.normal = {gpu_->Handle(mesh.nativeUnitVectorBuffer), sizeof(GpuNativeUnitVectors),
                    offsetof(GpuNativeUnitVectors, packed)};
        draw.uv = {vertices, sizeof(GpuVertex), offsetof(GpuVertex, uv)};
        draw.indices = gpu_->Handle(mesh.indexBuffer);
        draw.count = mesh.indexCount;
        draw.diffuse = textures_[static_cast<std::size_t>(nativeDiffuseIndex)].name;
        draw.clouds = sceneTextures_.nativeCloudTexture;
        draw.diffuseSampler = materials_.authoredTSelfISamplers[instance.materialIndex][0];
        draw.cloudSampler = materials_.authoredTSelfISamplers[instance.materialIndex][1];
        std::string diagnostic;
        units.Apply(ds, worldSamplerUnits_);
        authoredDrawn = authoredCloud->DrawElements(draw, &diagnostic);
        if (!authoredDrawn)
            std::fprintf(stderr, "Authored TSelfI draw fallback: %s\n", diagnostic.c_str());
        if (CACHED_GETENV("FOREVERVIEWER_TRACE_AUTHORED_SHADERS") != nullptr)
            std::fprintf(stderr, "authored-tselfi-draw instance=%zu material=%u drawn=%d coordinates=%d clock=%u\n",
                    instanceIndex, instance.materialIndex, authoredDrawn, visualCoordinates,
                    materials_.cloudUvCaches[instance.materialIndex].SelectedAdapterTimeMs().value_or(0u));
    }
#endif
#ifdef FOREVERVIEWER_AUTHORED_SHADERS
    // The refraction's water fog through FogRender's standard shaders.
    if (frame.pass.water.fogPass && visualCoordinates != 0 && nativeWorldResources_ && frame.pass.water.fogTexture != 0u) {
        if (!water_.fogPassesTried) {
            water_.fogPassesTried = true;
            for (std::uint32_t index = 0; index < water_.fogPasses.size(); ++index) {
                if (FindNativeStdShaderProgram(NativeStdShader::WaterFog + index, 0u, NativeStdGpuStage::Vertex) == nullptr)
                    continue;
                std::string error;
                water_.fogPasses[index] = AuthoredStdGpuPass::CreateStandard(*gpu_, *nativeWorldResources_,
                        NativeStdShader::WaterFog + index, 0u, &error);
                if (!water_.fogPasses[index])
                    std::fprintf(stderr, "Water fog shader %u unavailable: %s\n", NativeStdShader::WaterFog + index,
                            error.c_str());
            }
        }
        const auto alphaIndex = materials_.waterFogAlphaTextureIndices[instance.materialIndex];
        const auto shader = NativeWaterFog::Shader(true,
                NativeWaterFog::Tiled(scene_->water.has_value(), frame.waterZone.renderTileHeight),
                materials_.preparedShaderRequirements[instance.materialIndex].value_or(
                        instanceMaterial.shaderRequirementFlags), alphaIndex >= 0);
        const bool alpha = (shader & 1u) != 0u;
        const auto &fogPass = water_.fogPasses[shader - NativeStdShader::WaterFog];
        if (fogPass) {
            const VkBuffer vertices = gpu_->Handle(mesh.vertexBuffer);
            std::array<AuthoredVertexStream, 2> streams{{
                {EPlugVDcl_Position, EPlugVDclType_Float3, vertices, sizeof(GpuVertex), offsetof(GpuVertex, position)},
                {EPlugVDcl_TexCoord0, EPlugVDclType_Float2, vertices, sizeof(GpuVertex), offsetof(GpuVertex, uv)}}};
            if (visualCoordinates == 2 || visualCoordinates == 3) {
                streams[0].buffer = gpu_->Handle(worldPacked_.positionBuffer);
                streams[0].stride = 3 * sizeof(float);
                streams[0].offset = worldPacked_.positionOffsets[instanceIndex] * 3 * sizeof(float);
            }
            AuthoredStdGpuPass::Draw draw;
            draw.streams = streams.data();
            draw.streamCount = streams.size();
            draw.indices = gpu_->Handle(mesh.indexBuffer);
            draw.count = mesh.indexCount;
            draw.vertexOffset = MeshDrawFrame(mesh, instance.materialIndex, true, frame.times.subVisualTimeSeconds).first;
            // A packed object draws whole (see PackedDrawGroups).
            PackedDrawGroups::Group *packedGroup = nullptr;
            if (draw.vertexOffset == 0) {
                bool skip = false;
                packedGroup = ClaimPackedGroup(instanceIndex, visualCoordinates, &skip);
                if (skip) return;
            }
            if (packedGroup != nullptr) {
                streams[0].offset = worldPacked_.positionOffsets[packedGroup->members.front()] * 3u * sizeof(float);
                streams[1].buffer = gpu_->Handle(packedDraws_.vertexBuffer);
                streams[1].offset = offsetof(GpuVertex, uv) +
                        static_cast<std::size_t>(packedGroup->firstVertex) * sizeof(GpuVertex);
                draw.indices = gpu_->Handle(packedDraws_.indexBuffer);
                draw.indexByteOffset = static_cast<std::size_t>(packedGroup->firstIndex) * sizeof(std::uint32_t);
                draw.count = packedGroup->indexCount;
            }
            draw.alphaTest.clipPlane = authoredClipPlane();
            NativeWorldShaderInputs fogInputs = nativeDrawInputs();
            fogInputs.dayTime = {0.0f, frame.pass.water.fogDayTime, 0.0f, 0.0f};
            const NativeWorldShaderConstants fogConstants(fogInputs);
            draw.value = [&](const NativeAuthoredValueRequest &request, NativeAuthoredWords *words, std::size_t count) {
                if (request.definition >= 40u && request.definition <= 42u && count == 1u) {
                    std::memcpy(words, frame.pass.water.fogConstants[request.definition - 40u].data(), 16u);
                    return true;
                }
                return fogConstants(request, words, count);
            };
            draw.texture = [&](const NativeAuthoredSampler &sampler) -> std::optional<AuthoredShaderTextureBinding> {
                if (sampler.name == "WaterFogDayTimed")
                    return AuthoredShaderTextureBinding{0u, frame.pass.water.fogTexture, frame.pass.water.fogSampler};
                if (sampler.name == "Alpha" && alpha && alphaIndex >= 0)
                    return AuthoredShaderTextureBinding{0u, textures_[static_cast<std::size_t>(alphaIndex)].name,
                            materials_.waterFogAlphaSamplers[instance.materialIndex]};
                return {};
            };
            std::string diagnostic;
            if (fogPass->DrawElements(draw, &diagnostic)) return;
            if (CACHED_GETENV("FOREVERVIEWER_TRACE_AUTHORED_SHADERS") != nullptr)
                std::fprintf(stderr, "authored-water-fog instance=%zu failed: %s\n", instanceIndex, diagnostic.c_str());
        }
    }
#endif
    if (frame.pass.water.fogPass) {
        const auto index = materials_.waterFogAlphaTextureIndices[instance.materialIndex];
        const auto shader = NativeWaterFog::Shader(visualCoordinates != 0,
                NativeWaterFog::Tiled(scene_->water.has_value(), frame.waterZone.renderTileHeight),
                materials_.preparedShaderRequirements[instance.materialIndex].value_or(
                        instanceMaterial.shaderRequirementFlags), index >= 0);
        units.Activate(0u);
        units.Bind(false, index >= 0 ? textures_[index].name : 0u);
        units.BindSampler(0u, materials_.waterFogAlphaSamplers[instance.materialIndex]);
    }
#ifdef FOREVERVIEWER_AUTHORED_SHADERS
    // Predicted for the game's programs, it did not take them: again, with
    // the world program's values.
    if (!authoredDrawn && ds.SuppressedValues() != nullptr) {
        ds.SuppressValues(nullptr);
        static std::atomic<std::uint64_t> mispredicted{0};
        if (CACHED_GETENV("FOREVERVIEWER_TRACE_DRAW_SPLIT") != nullptr && ++mispredicted % 1000u == 0u)
            std::fprintf(stderr, "draw-predict missed %llu\n", static_cast<unsigned long long>(mispredicted.load()));
        DrawInstance(instance, ds, frame, false);
        return;
    }
#endif
    // FOREVERVIEWER_INSTANCE_IDS (diagnostic): the game's programs leave the
    // draw to the world program, which writes the instance's id colour.
    if (debugInstance && !authoredDrawn) {
        const Mesh &idMesh = geometry_.meshes[instance.meshIndex];
        ds.SetMatrix4(worldProgram_.modelSlot, glm::value_ptr(model), 1, false);
        const auto [idBaseVertex, idWeight] =
                MeshDrawFrame(idMesh, instance.materialIndex, true, frame.times.subVisualTimeSeconds);
        (void)idWeight;
        units.Apply(ds, worldSamplerUnits_);
        ds.Topology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
        if (sharedGeometry) {
            ds.DrawIndexed(idMesh.indexCount, idMesh.sharedFirstIndex,
                           idBaseVertex + static_cast<std::int32_t>(idMesh.sharedFirstVertex));
        } else {
            ds.DrawIndexed(idMesh.indexCount, 0u, idBaseVertex);
        }
        authoredDrawn = true;
    }
    if (frame.profile != nullptr && &ds == &MainState()) frame.profile->Count("draws");
    // FOREVERVIEWER_TRACE_DRAW_PATH (diagnostic): every draw the game's
    // programs did not take (it draws nothing), with what kept it from them.
    if (!authoredDrawn && CACHED_GETENV("FOREVERVIEWER_TRACE_DRAW_PATH") != nullptr)
        std::fprintf(stderr, "undrawn instance=%zu material=%u mode=%d shader=%s main=%d prepass=%d headlight=%d waterfog=%d "
                "fixed=%d retained=%d prelitReady=%d shadowReady=%d sprite=%d vehicle=%d cloud=%d debug=%d raster=%d "
                "capture=%d stencil=%d vdep=%d background=%d coordinates=%d\n",
                instanceIndex, instance.materialIndex, materialMode, instanceMaterial.shaderPath.c_str(),
                frame.pass.mainSceneColor, deferred_.prepassActive, headlightPassActive_, frame.pass.water.fogPass,
                fixedPass != nullptr, retained, retainedPrelightReady, retainedShadowReady,
                sourceMesh.sprite, instance.dynamicVehicle, instance.dynamicCloud, debugInstance, nativeRaster,
                frame.pass.water.capture != nullptr, frame.pass.water.stencilMask, frame.pass.vdepCapture,
                frame.pass.sceneBackground, visualCoordinates);
    if (materialMode == 26) {
        ds.DepthCompare(VK_COMPARE_OP_LESS);
    }
    if (nativeMainVehicleBody || nativeStartRoadBorder || nativeWorldState != nullptr) {
        ds.PolygonOffsetEnable(false);
    }
}

#ifdef FOREVERVIEWER_AUTHORED_SHADERS
// A static world object whose material draws through the game's programs,
// in the scene pass: the values that draw reads (GameDrawSetup), computed as
// DrawInstance computes them, then the draw. False when it does not apply
// or did not draw (DrawInstance then draws the object).
bool Renderer::DrawGameInstanceFast(const sandbox::PhysicsSandboxRenderInstance &instance, vk::DrawState &ds,
                                    const FrameContext &frame, std::size_t instanceIndex, const glm::mat4 &model) {
    const std::uint32_t materialIndex = instance.materialIndex;
    const bool prepass = deferred_.prepassActive && deferred_.stdGpuMode != 0u;
    // (A water capture's colour pass, from its own camera.)
    const bool capture = frame.pass.water.capture != nullptr && frame.pass.water.viewProjection != nullptr;
    if (!(frame.pass.mainSceneColor || capture || frame.pass.vdepCapture) || (deferred_.prepassActive && !prepass) ||
            frame.pass.water.fogPass || headlightPassActive_ || (capture && prepass) ||
            (frame.pass.vdepCapture && (prepass || capture)) || frame.pass.sceneBackground ||
            (!capture && (frame.pass.water.capture != nullptr || frame.pass.water.viewProjection != nullptr)) ||
            frame.pass.water.stencilMask || frame.diagnostics.instanceIds ||
            frame.diagnostics.instanceInfo != nullptr || frame.diagnostics.materialDebug != nullptr ||
            instance.dynamicVehicle || instance.dynamicCloud || instance.funcTreeAnimation.has_value() ||
            dynamicsCapture != nullptr)
        return false;
    if (materialIndex >= materials_.authoredWorld.size() || !materials_.authoredWorld[materialIndex] ||
            materials_.authoredFixed[materialIndex])
        return false;
    // (Modes whose setup changes what the draw reads.)
    const int materialMode = materials_.modes[materialIndex];
    if (materialMode == 22 || materialMode == 26 || materialMode == 39 || materialMode == 60 ||
            materialMode == 63 || materialMode == 64)
        return false;
    const auto &instanceMaterial = scene_->materials[materialIndex];
    if (instanceMaterial.water) return false;
    const auto &sourceMesh = scene_->meshes[instance.meshIndex];
    if (sourceMesh.sprite) return false;
    const Mesh &mesh = geometry_.meshes[instance.meshIndex];

    // The draws kept from an earlier frame of this pass (see GameSlotAdd):
    // drawn again with this frame's per-frame values. Not of a receiver
    // the headlight reaches (a packed object's member: when its list chose
    // as when they were kept, see ReplayGameSlots).
    // (Record form: DrawState batches the draws; packets keep them.)
    const bool batchable = GameBatchScope::Active(ds);
    GameStaticValues *kept = batchable && instanceIndex < gameStaticValues_.size() &&
            !(!prepass && frameHeadlight_ && HeadlightReceiversDraw(frame.pass) &&
              materials_.authoredWorldProjector[materialIndex][0] && HeadlightReachesDraw(*frameHeadlight_, instance))
            ? &gameStaticValues_[instanceIndex] : nullptr;
    const std::uint64_t generation = gpu_->ResourceGeneration();
    const std::uint64_t passKey = kept != nullptr ? GamePassKey(ds, frame, prepass, instanceIndex) : 0u;
    if (kept != nullptr) {
        const int kind = ReplayKeptGame(*kept, passKey, instance, frame, instanceIndex, model, capture);
        if (kind == 0) return true;
        if (kind == 1) kept = nullptr;  // (Drawn whole in this pass.)
    }

    GameDrawSetup setup;
    setup.instance = &instance;
    setup.instanceIndex = instanceIndex;
    setup.material = &instanceMaterial;
    setup.sourceMesh = &sourceMesh;
    setup.mesh = &mesh;
    setup.splitStart = 0u;
    // The corpus light set (and whether captures shadow it).
    const glm::vec3 localCenter{(sourceMesh.boundsMin.x + sourceMesh.boundsMax.x) * 0.5f,
                                (sourceMesh.boundsMin.y + sourceMesh.boundsMax.y) * 0.5f,
                                (sourceMesh.boundsMin.z + sourceMesh.boundsMax.z) * 0.5f};
    const glm::vec3 worldCenter = glm::vec3(model * glm::vec4(localCenter, 1.0f));
    const glm::vec3 localHalfExtent{(sourceMesh.boundsMax.x - sourceMesh.boundsMin.x) * 0.5f,
                                    (sourceMesh.boundsMax.y - sourceMesh.boundsMin.y) * 0.5f,
                                    (sourceMesh.boundsMax.z - sourceMesh.boundsMin.z) * 0.5f};
    thread_local std::vector<LightCandidate> corpusLights;
    // (The pre-pass's programs read no light.)
    NativeCaptureLighting captureLighting{};
    if (prepass) corpusLights.clear();
    else captureLighting = SetInstanceLights(ds, instance, frame, instanceIndex, model, nullptr, worldCenter, worldCenter,
                                             localHalfExtent, &corpusLights);
    setup.corpusLights = &corpusLights;
    setup.textures = materials_.TexturesOf(materialIndex);
    setup.nativeDiffuseIndex = materials_.nativeDiffuseTextureIndices[materialIndex];
    // The generated light map's placement.
    const bool usesGeneratedLightMap = lightMap_.texture != 0u && materials_.hasPreLightGen[materialIndex];
    const std::array<float, 4> defaultPreLightMapping{1.0f, 1.0f, 0.0f, 0.0f};
    setup.preLightMapping = instanceIndex < preLightMappings_.size() ? preLightMappings_[instanceIndex]
                                                                     : defaultPreLightMapping;
    int preLightUvIndex = materials_.preLightUvIndices[materialIndex];
    if (preLightUvIndex < 0 || preLightUvIndex > 2 || (preLightUvIndex == 1 && !mesh.hasUv1) ||
            (preLightUvIndex == 2 && !mesh.hasUv2))
        preLightUvIndex = 0;
    const bool hasPreLightCoordinates = preLightUvIndex == 0 ? true : (preLightUvIndex == 1 ? mesh.hasUv1 : mesh.hasUv2);
    setup.hasPreLightMapping = usesGeneratedLightMap && hasPreLightCoordinates && setup.preLightMapping[0] > 0.0f &&
            setup.preLightMapping[1] > 0.0f;
    // Render state and alpha test.
    const NativeWorldRenderState *nativeWorldState = frame.pass.nativeWorld ? NativeWorldBinding(instance) : nullptr;
    const bool transparent = nativeWorldState != nullptr ? nativeWorldState->blendingEnabled : instanceMaterial.transparent;
    const auto effectiveShaderApplyField =
            materials_.effectiveShaderApplyFields[materialIndex].value_or(instanceMaterial.shaderApplyField);
    setup.alphaTest = nativeWorldState != nullptr ? nativeWorldState->alpha
            : NativeAlphaTest(instanceMaterial, setup.textures.diffuse >= 0, effectiveShaderApplyField);
    if (transparent && nativeWorldState == nullptr) {
        const bool automaticCutout = setup.alphaTest.compare != 6 && (effectiveShaderApplyField & 0x1fu) == 4u &&
                ((effectiveShaderApplyField >> 5u) & 0x1fu) == 5u;
        ds.BlendFunc(automaticCutout ? VK_BLEND_FACTOR_ONE : VK_BLEND_FACTOR_SRC_ALPHA,
                     VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA);
    }
    setup.projectionRequirements = materials_.preparedShaderRequirements[materialIndex].value_or(
            instanceMaterial.effectiveShaderRequirementFlags.value_or(instanceMaterial.shaderRequirementFlags));
    // The visual's coordinates and poses.
    const bool hasPackedPosition = worldPacked_.positionBuffer != 0u && instanceIndex < worldPacked_.positionOffsets.size() &&
            worldPacked_.positionOffsets[instanceIndex] != NativePackedWorldPositions::Missing;
    const bool hasPackedFramePosition = hasPackedPosition && instanceIndex < worldPacked_.positionFrames.size() &&
            worldPacked_.positionFrames[instanceIndex];
    setup.nativeUnitVectorCompression = mesh.nativeUnitVectorBuffer != 0u &&
            (instanceIndex >= worldPacked_.instances.size() || !worldPacked_.instances[instanceIndex]);
    const bool hasPackedWorldPosition = hasPackedPosition && !hasPackedFramePosition;
    setup.visualCoordinates = NativeVisualProjectionCoordinates(true, false, false,
            instanceIndex < worldPacked_.instances.size() && worldPacked_.instances[instanceIndex],
            hasPackedWorldPosition, false, hasPackedFramePosition);
    if (setup.visualCoordinates == 0) return false;
    setup.cloudUv = &materials_.cloudUvCaches[materialIndex].Value();
    setup.cloudWorld = setup.visualCoordinates == 2 ? NativeVisualWorldPose(glm::mat4(1.0f))
            : setup.visualCoordinates == 3 ? *worldPacked_.positionFrames[instanceIndex]
            : NativeVisualWorldPose(model);
    setup.nativeRaster = true;
    setup.instanceNativeProjection = capture ? &frame.pass.water.capture->nativeProjection
            : frame.pass.vdepCapture ? &frame.nativeVdepProjection : &frame.camera.nativeProjection;
    setup.instanceView = capture ? *frame.pass.water.view : frame.camera.view;
    setup.visualModelView = GameVisualModelView(instance, instanceIndex, model, setup.instanceView,
                                                setup.visualCoordinates, frame);
    setup.modelViewProjection = NativeVisualClipMatrix(*setup.instanceNativeProjection, setup.visualModelView,
                                                       setup.projectionRequirements);
    setup.instanceReceivesShadows = !(!captureLighting.shadows || !options_.worldShadowMapsEnabled ||
            !mood_.directionalLightCastsShadows || lowSunWithoutWorldShadows_ ||
            NativeWorldDirectionalShadowReceiverRejected(instance.shadowReceiverGroupMask,
                                                         instanceMaterial.shaderShadowReceiverGroupMask));
    if (mesh.sprite || materials_.doubleSided[materialIndex]) ds.CullEnable(false);
    else ds.CullEnable(true);
    const bool nativeStartRoadBorder = instanceStartRoadBorder_[instanceIndex] != 0u;
    if (nativeStartRoadBorder) {
        ds.PolygonOffsetEnable(true);
        ds.PolygonOffsetValues(0.0f, -13.0f);
    }
    if (nativeWorldState != nullptr) BindNativeWorldState(*nativeWorldState, ds);
    setup.zeroOutputAlpha = mood_.isNight && frame.pass.mainSceneColor && !transparent && setup.alphaTest.compare != 6 &&
            !ds.BlendEnabled();
    setup.nativeDrawFog = frame.fog.enabled && !frame.pass.vdepCapture && frame.fog.worldEnabled &&
            NativeWorldShaderFogEnabled(setup.projectionRequirements);
    setup.colorPassCamera = true;
    setup.batchable = batchable;
    // A packet's capture (record form): what its poses and inputs are made
    // from. Not of a packed object's member (the list decides which member
    // draws it) nor of a receiver a headlight may reach.
    if (GameSlotRecorder *recorder = GameSlotRecording(); recorder != nullptr && recorder->records) {
        recorder->posed = true;
        recorder->pose.visualCoordinates = setup.visualCoordinates;
        recorder->pose.cloudWorld = setup.cloudWorld;
        recorder->pose.projectionRequirements = setup.projectionRequirements;
        recorder->pose.hasPreLightMapping = setup.hasPreLightMapping;
        recorder->pose.preLightMapping = setup.preLightMapping;
        recorder->pose.cameraBitmap = std::any_of(instanceMaterial.bitmaps.begin(), instanceMaterial.bitmaps.end(),
                [](const auto &bitmap) { return bitmap.renderClassId == TMNF_CLASS_CPlugBitmapRenderCamera; });
        // (A packed object's member: its list's choice, made again each list,
        // must be the same when it draws again; ahead of the frames that
        // draw it, it is not known.)
        recorder->pose.packedGroup = instanceIndex < packedDraws_.instanceGroup.size()
                ? packedDraws_.instanceGroup[instanceIndex] : -1;
        recorder->pose.packedWhole = false;
        if (recorder->pose.packedGroup >= 0 && captureAnyLevel) {
            recorder->uncacheable = true;
            recorder->reasons |= 4096u;
        }
        if (!prepass && frameHeadlight_ && materials_.authoredWorldProjector[materialIndex][0]) {
            recorder->uncacheable = true;
            recorder->reasons |= 8192u;
        }
    }
    const int rasterWidth = capture ? frame.pass.water.width : frame.pass.vdepCapture ? vdep_.targetWidth : frame.width;
    const int rasterHeight = capture ? frame.pass.water.height : frame.pass.vdepCapture ? vdep_.targetHeight : frame.height;
    TextureUnitBindings &units = TextureUnitBindings::Begin();
    setup.units = &units;
    bool drawn = false;
    GameSlotRecorder recorder;
    if (kept != nullptr) GameSlotRecording() = &recorder;
    {
        const NativeMainRasterScope nativeRasterScope(ds, true, rasterWidth, rasterHeight,
                                                      capture && frame.pass.water.topOrigin);
        drawn = prepass ? DrawGamePrepass(setup, frame) : DrawGameWorld(setup, ds, frame, false, nullptr);
    }
    GameSlotRecording() = nullptr;
    static const bool traceKept = CACHED_GETENV("FOREVERVIEWER_TRACE_GAME_KEPT") != nullptr;
    if (traceKept && kept != nullptr) {
        static std::atomic<std::uint64_t> counts[4]{};
        ++counts[!drawn ? 0 : recorder.uncacheable ? 1 : recorder.adds.empty() ? 2 : 3];
        static std::atomic<std::uint64_t> reasons[10]{};
        for (unsigned bit = 0; bit < 10; ++bit)
            if (recorder.reasons >> bit & 1u) ++reasons[bit];
        if ((counts[0] + counts[1] + counts[2] + counts[3]) % 2000u == 0u)
            std::fprintf(stderr, "game-kept reasons projector %llu own %llu animated %llu value %llu time %llu "
                         "unbatched %llu bank %llu unkept %llu late %llu nopass %llu\n",
                         static_cast<unsigned long long>(reasons[0].exchange(0)), static_cast<unsigned long long>(reasons[1].exchange(0)),
                         static_cast<unsigned long long>(reasons[2].exchange(0)), static_cast<unsigned long long>(reasons[3].exchange(0)),
                         static_cast<unsigned long long>(reasons[4].exchange(0)), static_cast<unsigned long long>(reasons[5].exchange(0)),
                         static_cast<unsigned long long>(reasons[6].exchange(0)),
                         static_cast<unsigned long long>(reasons[7].exchange(0)),
                         static_cast<unsigned long long>(reasons[8].exchange(0)),
                         static_cast<unsigned long long>(reasons[9].exchange(0)));
        if ((counts[0] + counts[1] + counts[2] + counts[3]) % 2000u == 0u)
            std::fprintf(stderr, "game-kept records: undrawn %llu uncacheable %llu empty %llu kept %llu\n",
                         static_cast<unsigned long long>(counts[0].exchange(0)),
                         static_cast<unsigned long long>(counts[1].exchange(0)),
                         static_cast<unsigned long long>(counts[2].exchange(0)),
                         static_cast<unsigned long long>(counts[3].exchange(0)));
    }
    // Kept for the next frames when every draw went in a batch (made
    // again while its values change, up to a few times).
    if (kept != nullptr && drawn)
        KeepGameDraws(*kept, passKey, generation, recorder, setup, instance, instanceIndex, frame, model, capture);
    if (nativeStartRoadBorder || nativeWorldState != nullptr) ds.PolygonOffsetEnable(false);
    return drawn;
}
#endif

#ifdef FOREVERVIEWER_AUTHORED_SHADERS
// An instance's draws just made for a pass, kept for the next frames when
// every draw went in a batch (made again while its values change, up to a
// few times).
void Renderer::KeepGameDraws(GameStaticValues &keptValues, std::uint64_t passKey, std::uint64_t generation,
                             GameSlotRecorder &recorder, const GameDrawSetup &setup,
                             const sandbox::PhysicsSandboxRenderInstance &instance, std::size_t instanceIndex,
                             const FrameContext &frame, const glm::mat4 &model, bool capture) {
    GameStaticValues *const kept = &keptValues;
    const auto &instanceMaterial = scene_->materials[instance.materialIndex];
        GameSlotEntry entry;
        entry.passKey = passKey;
        entry.generation = generation;
        entry.never = recorder.uncacheable || recorder.adds.empty();
        entry.tween = recorder.tween;
        entry.tweenVertex = recorder.tweenVertex;
        entry.adds = std::move(recorder.adds);
        entry.timed = std::move(recorder.timed);
        entry.visualCoordinates = setup.visualCoordinates;
        entry.cloudWorld = setup.cloudWorld;
        entry.projectionRequirements = setup.projectionRequirements;
        entry.hasPreLightMapping = setup.hasPreLightMapping;
        entry.preLightMapping = setup.preLightMapping;
        entry.cameraBitmap = std::any_of(instanceMaterial.bitmaps.begin(), instanceMaterial.bitmaps.end(),
                [](const auto &bitmap) { return bitmap.renderClassId == TMNF_CLASS_CPlugBitmapRenderCamera; });
        entry.packedGroup = instanceIndex < packedDraws_.instanceGroup.size() ? packedDraws_.instanceGroup[instanceIndex] : -1;
        entry.packedWhole = recorder.pose.packedWhole;
        GameStaticValues::Lock lock(*kept);
        if (!kept->slots) kept->slots = std::make_shared<GameSlotEntries>();
        auto &entries = kept->slots->entries;
        const auto same = std::find_if(entries.begin(), entries.end(),
                                       [&](const GameSlotEntry &known) { return known.passKey == passKey; });
        static const bool verifyKept = CACHED_GETENV("FOREVERVIEWER_GAME_KEPT_VERIFY") != nullptr;
        if (verifyKept && !entry.never) ReplayGameSlots(entry, instance, frame, instanceIndex, model, capture, true);
        if (same != entries.end()) {
            entry.changes = same->changes + (same->generation == generation ? 1u : 0u);
            static const bool trace = CACHED_GETENV("FOREVERVIEWER_TRACE_GAME_KEPT") != nullptr;
            if (trace && entry.changes == 5u) {
                static std::atomic<int> shown{0};
                if (shown++ < 12)
                    std::fprintf(stderr, "game-kept never instance %zu material %u shader %s packed %d whole %d->%d "
                                 "capture %d prepass %d vdep %d\n", instanceIndex, instance.materialIndex,
                                 instanceMaterial.shaderPath.c_str(), entry.packedGroup, same->packedWhole ? 1 : 0,
                                 entry.packedWhole ? 1 : 0, capture ? 1 : 0, deferred_.prepassActive ? 1 : 0,
                                 frame.pass.vdepCapture ? 1 : 0);
            }
            if (entry.changes > 4u) {
                entry.never = true;
                entry.adds.clear();
                entry.timed.clear();
            }
            *same = std::move(entry);
        } else {
            entries.push_back(std::move(entry));
        }
    }
#endif

#ifdef FOREVERVIEWER_AUTHORED_SHADERS
// The key of an instance's kept draws (GameSlotEntry::passKey): the pass,
// the base state but what each draw sets itself (its program, vertex input,
// cull and depth bias), the viewport and a packed member's list choice.
std::uint64_t Renderer::GamePassKey(vk::DrawState &ds, const FrameContext &frame, bool prepass,
                                    std::size_t instanceIndex) const {
    const std::int32_t group = instanceIndex < packedDraws_.instanceGroup.size()
            ? packedDraws_.instanceGroup[instanceIndex] : -1;
    const bool packedWhole = gamePackedKey_ >= 0 ? gamePackedKey_ == 1
            : group >= 0 && packedDraws_.whole[static_cast<std::size_t>(group)] == packedDraws_.list &&
              packedDraws_.leader[static_cast<std::size_t>(group)] == instanceIndex;
    std::uint64_t key = 0xcbf29ce484222325ull;
    const auto mix = [&](std::uint64_t word) { key = (key ^ word) * 0x100000001b3ull; };
    // (Drawn for a game window: the window's start state.)
    vk::PipelineDesc desc = gameKeyState_ != nullptr ? gameKeyState_->desc : ds.Pipeline();
    desc.specialized = {};
    desc.source = nullptr;
    desc.program = 0u;
    desc.cullMode = desc.frontFace = desc.depthBias = 0u;
    desc.vertexBindingCount = desc.vertexAttributeCount = 0u;
    desc.vertexStrides = {};
    desc.attributes = {};
    desc.instanceBindings = 0u;
    desc.topology = 0u;
    for (const std::uint64_t word : {static_cast<std::uint64_t>(prepass), static_cast<std::uint64_t>(deferred_.stdGpuMode),
             // (A capture by its image: its WaterCapture is made each frame.)
             static_cast<std::uint64_t>(frame.pass.mainSceneColor), std::uint64_t{frame.pass.vdepCapture},
             reinterpret_cast<std::uint64_t>(frame.pass.water.capture != nullptr ? frame.pass.water.capture->bitmap : nullptr),
             static_cast<std::uint64_t>(frame.pass.water.capture != nullptr),
             static_cast<std::uint64_t>(frame.pass.water.reflection), static_cast<std::uint64_t>(frame.pass.water.mirrored),
             // (Each water plane's pass mirrors about its own plane.)
             std::uint64_t{frame.pass.water.plane},
             static_cast<std::uint64_t>(frame.pass.water.topOrigin), static_cast<std::uint64_t>(frame.fog.enabled),
             static_cast<std::uint64_t>(frame.fog.worldEnabled), static_cast<std::uint64_t>(deferred_.maskReady),
             vk::PipelineDescHash{}(desc), static_cast<std::uint64_t>(packedWhole)}) {
        mix(word);
    }
    const auto current = ds.CurrentViewport();
    const std::array<float, 4> viewport = gameKeyState_ != nullptr ? gameKeyState_->viewport
            : std::array<float, 4>{current.x, current.y, current.width, current.height};
    for (const float value : viewport) {
        std::uint32_t word;
        std::memcpy(&word, &value, sizeof word);
        mix(word);
    }
    static const char *traceKey = CACHED_GETENV("FOREVERVIEWER_TRACE_GAME_KEY");
    if (traceKey != nullptr && instanceIndex == static_cast<std::size_t>(std::atoll(traceKey))) {
        std::fprintf(stderr, "game-key %zu: %016llx window %d prepass %d std %u main %d capture %p fog %d/%d mask %d desc %016llx "
                     "whole %d viewport %g %g %g %g\n", instanceIndex, static_cast<unsigned long long>(key),
                     gameKeyState_ != nullptr, prepass, deferred_.stdGpuMode, frame.pass.mainSceneColor,
                     static_cast<const void *>(frame.pass.water.capture), frame.fog.enabled, frame.fog.worldEnabled,
                     deferred_.maskReady, static_cast<unsigned long long>(vk::PipelineDescHash{}(desc)), packedWhole,
                     viewport[0], viewport[1], viewport[2], viewport[3]);
    }
    return key;
}

// Draws an instance's kept draws of the pass `passKey` again: 0 drawn, 1 its
// draws are drawn whole in this pass (not kept), 2 none kept (yet).
int Renderer::ReplayKeptGame(GameStaticValues &kept, std::uint64_t passKey,
                             const sandbox::PhysicsSandboxRenderInstance &instance, const FrameContext &frame,
                             std::size_t instanceIndex, const glm::mat4 &model, bool capture) {
    const std::uint64_t generation = gpu_->ResourceGeneration();
    static const bool traceKept = CACHED_GETENV("FOREVERVIEWER_TRACE_GAME_KEPT") != nullptr;
    static const bool traceReplay = CACHED_GETENV("FOREVERVIEWER_TRACE_GAME_TIMES") != nullptr;
    bool replayed = false, found = false;
    {
        GameStaticValues::Lock lock(kept);
        if (kept.slots) {
            for (const auto &entry : kept.slots->entries) {
                if (entry.passKey != passKey) continue;
                found = entry.never;
                if (traceKept && entry.never) {
                    static std::mutex mutex;
                    static std::map<std::string, std::uint64_t> byShader;
                    static std::uint64_t hits = 0u;
                    std::lock_guard<std::mutex> hold(mutex);
                    ++byShader[scene_->materials[instance.materialIndex].shaderPath + (capture ? " capture" : "") +
                               (frame.pass.vdepCapture ? " vdep" : "") + (deferred_.prepassActive ? " prepass" : "") +
                               (frame.pass.mainSceneColor ? " main" : "") + (entry.adds.empty() ? " empty" : "")];
                    if (++hits % 50000u == 0u) {
                        std::vector<std::pair<std::uint64_t, std::string>> top;
                        for (const auto &[name, count] : byShader) top.emplace_back(count, name);
                        std::sort(top.rbegin(), top.rend());
                        for (std::size_t at = 0; at < std::min<std::size_t>(top.size(), 8u); ++at)
                            std::fprintf(stderr, "game-kept never-hit %llu %s\n",
                                         static_cast<unsigned long long>(top[at].first), top[at].second.c_str());
                        byShader.clear();
                    }
                }
                if (!entry.never && entry.generation == generation) {
                    const std::uint64_t start = traceReplay ? DrawSplitNow() : 0u;
                    replayed = ReplayGameSlots(entry, instance, frame, instanceIndex, model, capture);
                    if (traceReplay && replayed) {
                        static std::atomic<std::uint64_t> ns{0}, count{0};
                        ns += DrawSplitNow() - start;
                        if (++count % 20000u == 0u)
                            std::fprintf(stderr, "game-times per replay: %.2f us (%zu adds)\n", ns.exchange(0) / 20000e3,
                                         entry.adds.size());
                    }
                }
                break;
            }
        }
    }
    if (traceKept) {
        static std::atomic<std::uint64_t> counts[3]{}, total{0};
        ++counts[replayed ? 0 : found ? 1 : 2];
        if (++total % 100000u == 0u)
            std::fprintf(stderr, "game-kept replayed %llu never %llu missing %llu\n",
                         static_cast<unsigned long long>(counts[0].exchange(0)),
                         static_cast<unsigned long long>(counts[1].exchange(0)),
                         static_cast<unsigned long long>(counts[2].exchange(0)));
    }
    return replayed ? 0 : found ? 1 : 2;
}

// DrawInstance's first step for an instance whose game program draws are
// kept for this pass: only what decides they draw, then the kept draws
// (true: drawn; else DrawInstance goes on as usual).
// Whether a pass keeps (and draws again) an instance's game draws: the
// scene's colour pass, a water capture's, the VDep capture or the game
// pre-pass, of a static object.
bool Renderer::GameKeptPass(const FrameContext &frame, const sandbox::PhysicsSandboxRenderInstance &instance) const {
    const bool prepass = deferred_.prepassActive && deferred_.stdGpuMode != 0u;
    const bool capture = frame.pass.water.capture != nullptr && frame.pass.water.viewProjection != nullptr;
    return !(!(frame.pass.mainSceneColor || capture || frame.pass.vdepCapture) || (deferred_.prepassActive && !prepass) ||
            frame.pass.water.fogPass || headlightPassActive_ || (capture && prepass) ||
            (frame.pass.vdepCapture && (prepass || capture)) || frame.pass.sceneBackground ||
            (!capture && (frame.pass.water.capture != nullptr || frame.pass.water.viewProjection != nullptr)) ||
            frame.pass.water.stencilMask || instance.dynamicVehicle || instance.dynamicCloud ||
            instance.funcTreeAnimation.has_value());
}

// The receiver pass of 0x009b6890 for the sun's volume: the base map
// compared at the visual, the light's incidence and the volume's colour (the
// sun's shadow factor), multiplied into the scene (DESTCOLOR, ZERO).
void Renderer::DrawShadowlessReceiverPass(vk::DrawState &ds, const sandbox::PhysicsSandboxRenderInstance &instance,
                                          const FrameContext &frame, const std::array<float, 12> &visualWorld) {
    if (instance.meshIndex >= geometry_.meshes.size() || !scene_->directionalLight) return;
    // A world object's: after its own draws, which a game batch may still
    // hold; and never kept (a kept replay draws the batch alone).
    const bool world = !instance.dynamicVehicle;
    if (world) {
        FlushGameBatch(ds);
        if (GameSlotRecorder *recorder = GameSlotRecording()) {
            recorder->uncacheable = true;
            recorder->reasons |= 16384u;
        }
    }
    auto &programs = vehicleShadowPrograms_;
    const auto saved = ds.Save();
    glm::mat4 model(1.0f);
    for (int row = 0; row < 3; ++row) {
        for (int column = 0; column < 3; ++column) model[column][row] = visualWorld[row * 3 + column];
        model[3][row] = visualWorld[9 + row];
    }
    const auto &sun = *scene_->directionalLight;
    const GmVec3 factor = ComputeNativeDirectionalShadowFactor(
            {mood_.sunColor[0] * sun.intensity, mood_.sunColor[1] * sun.intensity, mood_.sunColor[2] * sun.intensity},
            sun.shadowIntensity, {sun.shadowColor[0], sun.shadowColor[1], sun.shadowColor[2]}, 1.0f);
    const std::array<float, 4> volumeColor{factor.x, factor.y, factor.z, -0.1f};
    static bool reported = false;
    if (!reported && CACHED_GETENV("FOREVERVIEWER_TRACE_AUTHORED_SHADERS") != nullptr) {
        reported = true;
        std::fprintf(stderr, "shadowless-receiver volume colour %g,%g,%g\n", factor.x, factor.y, factor.z);
    }
    ds.UseProgram(programs.shadowlessProgram.get());
    ds.SetMatrix4(programs.shadowlessViewProjectionSlot, glm::value_ptr(frame.camera.viewProjection), 1, false);
    ds.Set(programs.shadowlessInverseViewportSlot, 1.0f / static_cast<float>(frame.width), 1.0f / static_cast<float>(frame.height));
    ds.SetMatrix4(programs.shadowlessShadowProjectionSlot, glm::value_ptr(shadow_.baseTextureProjection), 1, false);
    const glm::vec3 sunDirection = glm::normalize(glm::vec3(mood_.sunDirection[0], mood_.sunDirection[1], mood_.sunDirection[2]));
    ds.SetFloats(programs.shadowlessSunDirectionSlot, glm::value_ptr(sunDirection), 3u, 1);
    ds.SetFloats(programs.shadowlessVolumeColorSlot, volumeColor.data(), 4u, 1);
    ds.SetTexture(programs.shadowlessShadowTextureSlot, shadow_.depthTextures[0]);
    ds.BlendEnable(true);
    ds.BlendEquation(VK_BLEND_OP_ADD);
    ds.BlendFunc(VK_BLEND_FACTOR_DST_COLOR, VK_BLEND_FACTOR_ZERO);
    ds.DepthTest(true);
    ds.DepthWrite(false);
    ds.DepthCompare(VK_COMPARE_OP_LESS_OR_EQUAL);
    ds.CullEnable(true);
    ds.CullFace(VK_CULL_MODE_BACK_BIT);
    ds.PolygonOffsetEnable(false);
    if (world) {
        // (Inside the game programs' raster scope: back to this program's
        // own depth convention and viewport.) Its own pass laid its depth
        // with the game's program: a nudge toward the eye keeps this one on it.
        ds.ZeroToOneDepth(false);
        ds.Viewport(0.0f, 0.0f, static_cast<float>(frame.width), static_cast<float>(frame.height));
        ds.PolygonOffsetEnable(true);
        ds.PolygonOffsetValues(-1.0f, -1.0f);
    }
    // (Into this draw's own state: game draws record on their own.)
    const Mesh &mesh = geometry_.meshes[instance.meshIndex];
    ds.SetMatrix4(programs.shadowlessModelSlot, glm::value_ptr(model), 1, false);
    UseMeshInput(ds, mesh, frame.spriteFrame);
    const auto [baseVertex, weight] = MeshDrawFrame(mesh, instance.materialIndex, true, frame.times.subVisualTimeSeconds);
    ds.Set(programs.shadowlessSubVisualWeightSlot, weight);
    ds.Topology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
    ds.DrawIndexed(mesh.indexCount, 0u, baseVertex);
    ds.Restore(saved);
}

bool Renderer::DrawKeptGameInstance(const sandbox::PhysicsSandboxRenderInstance &instance, vk::DrawState &ds,
                                    const FrameContext &frame, std::size_t instanceIndex) {
    if (dynamicsCapture != nullptr || !GameBatchScope::Active(ds) ||
            instanceIndex >= gameStaticValues_.size())
        return false;
    const auto &diagnostics = frame.diagnostics;
    if (diagnostics.instanceIds || diagnostics.instanceInfo != nullptr || diagnostics.materialDebug != nullptr ||
            diagnostics.materialFilter != nullptr || diagnostics.instanceExclude != nullptr ||
            diagnostics.instanceInclude != nullptr)
        return false;
    // (DrawGameInstanceFast's passes, without the per-object setup.)
    const bool prepass = deferred_.prepassActive && deferred_.stdGpuMode != 0u;
    const bool capture = frame.pass.water.capture != nullptr && frame.pass.water.viewProjection != nullptr;
    if (!GameKeptPass(frame, instance)) return false;
    GameStaticValues &kept = gameStaticValues_[instanceIndex];
    {
        // (Nothing kept: the usual way, which keeps them.)
        GameStaticValues::Lock lock(kept);
        if (!kept.slots || kept.slots->entries.empty()) return false;
    }
    if (!frame.visibility.DrawEligible(instance)) return false;
    const std::uint32_t materialIndex = instance.materialIndex;
    if (!prepass && frameHeadlight_ && HeadlightReceiversDraw(frame.pass) && materialIndex < materials_.authoredWorldProjector.size() &&
            materials_.authoredWorldProjector[materialIndex][0] && HeadlightReachesDraw(*frameHeadlight_, instance))
        return false;
    const glm::mat4 model = frame.poses.Model(instance);
    AuthoredTargetScope authoredTarget(ds);
    return ReplayKeptGame(kept, GamePassKey(ds, frame, prepass, instanceIndex), instance, frame, instanceIndex, model,
                          capture) == 0;
}
#endif

#ifdef FOREVERVIEWER_AUTHORED_SHADERS
std::array<float, 12> Renderer::GameVisualModelView(const sandbox::PhysicsSandboxRenderInstance &instance,
                                                    std::size_t instanceIndex, const glm::mat4 &model,
                                                    const glm::mat4 &view, int coordinates,
                                                    const FrameContext &frame) const {
    const auto viewPose = NativeVisualViewPose(view);
    // (The high-MIP visual's static poses made with the scene lists.)
    if (coordinates == 1 && instanceIndex < visualChains_.size() && visualChains_.size() == scene_->instances.size() &&
            &scene_->instances[instanceIndex] == &instance) {
        const auto &chain = visualChains_[instanceIndex];
        if (!chain.empty()) {
            std::array<float, 12> modelView = NativeVisualTransform::Compose(chain[0], viewPose);
            for (std::size_t local = 1u; local < chain.size(); ++local)
                modelView = NativeVisualTransform::Compose(chain[local], modelView);
            return modelView;
        }
    }
    std::array<float, 12> modelView = coordinates == 2 ? viewPose
            : coordinates == 3 ? NativeVisualTransform::Compose(*worldPacked_.positionFrames[instanceIndex], viewPose)
            : frame.poses.ModelView(instance, model, viewPose);
    if (instance.staticVisionCorpus && instance.highMipVisualPose &&
            instance.renderLayer == sandbox::PhysicsSandboxRenderLayer::World && coordinates == 1) {
        const auto &pose = *instance.highMipVisualPose;
        modelView = NativeVisualTransform::Compose(NativeVisualWorldPose(ToMatrix(pose.parentTransform)), viewPose);
        for (const auto &local : pose.localTransforms)
            modelView = NativeVisualTransform::Compose(NativeVisualWorldPose(ToMatrix(local)), modelView);
    }
    return modelView;
}

// Whether a mesh's draws tween between its sub-visuals' vertices (see
// MeshDrawFrame).
bool Renderer::MeshTweens(const Mesh &mesh, std::uint32_t materialIndex) const {
    return materialIndex < materials_.modes.size() && materials_.modes[materialIndex] == 37 &&
            mesh.subVisualCount > 1u && mesh.subVisualVertexCount > 0u;
}

// A tweened mesh's kept draws' vertex offsets: moved from the recorded
// frame's first vertex to this frame's.
std::int32_t Renderer::TweenShift(const GameSlotEntry &entry, const sandbox::PhysicsSandboxRenderInstance &instance,
                                  const FrameContext &frame) const {
    if (!entry.tween) return 0;
    return MeshDrawFrame(geometry_.meshes[instance.meshIndex], instance.materialIndex, true,
                         frame.times.subVisualTimeSeconds).first - entry.tweenVertex;
}

// GbxVisualPw01Shadow0 of an own-map receiver: visual to the base
// cascade's [0, 1] map coordinates (rows as the camera's).
// GbxVPositionTo01LightFromMap's rows in world space (none without the
// car's LightFromMap): world to the first atlas cell, the capture's box in
// car space (x, z) to [-1, 1], then a quarter of the atlas around (0.25,
// 0.75). A visual's rows are these times its visual-to-world matrix.
std::optional<std::array<glm::vec4, 2>> Renderer::VehicleLightFromMapRows(const FrameContext &frame) const {
    if (!frame.hasLightFromMap) return std::nullopt;
    const LightFromMapCamera camera = MakeLightFromMapCamera(frame.vehicle, frame.lightFromMapAtlasGrid,
                                                             lightFromMap_.objectYRange);
    const glm::mat4 &toLocal = frame.vehicle.worldToLocal;
    const glm::vec4 localX(toLocal[0][0], toLocal[1][0], toLocal[2][0], toLocal[3][0]);
    const glm::vec4 localZ(toLocal[0][2], toLocal[1][2], toLocal[2][2], toLocal[3][2]);
    const glm::vec4 &c = camera.centerHalf;
    glm::vec4 u = localX * (-0.25f / c.z);
    u.w += 0.25f * c.x / c.z + 0.25f;
    glm::vec4 v = localZ * (0.25f / c.w);
    v.w += -0.25f * c.y / c.w + 0.75f;
    return std::array<glm::vec4, 2>{u, v};
}

std::optional<std::array<glm::vec4, 2>> Renderer::VehicleLightFromMapLocalRows(const FrameContext &frame) const {
    if (!frame.hasLightFromMap) return std::nullopt;
    const LightFromMapCamera camera = MakeLightFromMapCamera(frame.vehicle, frame.lightFromMapAtlasGrid,
                                                             lightFromMap_.objectYRange);
    const glm::vec4 &c = camera.centerHalf;
    glm::vec4 u(-0.25f / c.z, 0.0f, 0.0f, 0.0f);
    u.w += 0.25f * c.x / c.z + 0.25f;
    glm::vec4 v(0.0f, 0.0f, 0.25f / c.w, 0.0f);
    v.w += -0.25f * c.y / c.w + 0.75f;
    return std::array<glm::vec4, 2>{u, v};
}

// A crowd's capture (crowd/crowd_capture.h): what the draw about to be made
// makes its pose-dependent built-ins from.
void Renderer::NoteCrowdDraw(CrowdCapture &capture, const NativeWorldShaderInputs &in, const GameDrawSetup &setup,
                             const FrameContext &frame, bool maskReceiver, bool ownReceiver) const {
    CrowdDrawValues values;
    values.projection = in.projection;
    values.view = NativeVisualViewPose(setup.instanceView);
    values.eye = in.eye;
    if (!in.lights.empty()) values.sun = in.lights[0].world;
    values.fog = in.fog;
    if (maskReceiver) values.maskSize = in.renderTargetSize;
    values.screenProjection = in.screenProjection;
    values.ownShadow = ownReceiver;
    if (ownReceiver) {
        NativeVisualTransform::Matrix camera{};
        std::memcpy(camera.data(), glm::value_ptr(shadow_.baseTextureProjection), sizeof camera);
        values.ownShadowCamera = camera;
    }
    values.cloudUv = setup.cloudUv != nullptr ? *setup.cloudUv : std::nullopt;
    if (const auto rows = VehicleLightFromMapRows(frame))
        values.lightFromMap = std::array<std::array<float, 4>, 2>{
                std::array<float, 4>{(*rows)[0].x, (*rows)[0].y, (*rows)[0].z, (*rows)[0].w},
                std::array<float, 4>{(*rows)[1].x, (*rows)[1].y, (*rows)[1].z, (*rows)[1].w}};
    values.balls = in.balls;
    values.spots = in.spots;
    values.localLights = in.localLights;
    values.cameraZ01Custom = in.cameraZ01Custom;
    values.worldToClouds = in.worldToClouds;
    values.fogHeight = in.fixedState != nullptr ? in.fixedState->FogHeight()
                                                : std::optional<std::array<float, 2>>{{in.fog.heightScale, in.fog.heightTranslation}};
    capture.pending = std::move(values);
    capture.pendingClouds.clear();
    capture.pendingGenerations.clear();
    capture.pendingHalves.clear();
}

std::array<std::array<float, 4>, 4> Renderer::OwnShadowRows(const std::array<float, 12> &cloudWorld) const {
    glm::mat4 visualToWorld(1.0f);
    for (int row = 0; row < 3; ++row) {
        for (int column = 0; column < 3; ++column) visualToWorld[column][row] = cloudWorld[row * 3 + column];
        visualToWorld[3][row] = cloudWorld[9 + row];
    }
    const glm::mat4 projection = shadow_.baseTextureProjection * visualToWorld;
    std::array<std::array<float, 4>, 4> rows;
    for (std::size_t row = 0; row < 4; ++row)
        for (std::size_t column = 0; column < 4; ++column) rows[row][column] = projection[column][row];
    return rows;
}

bool Renderer::GameVisualChain(const sandbox::PhysicsSandboxRenderInstance &instance, std::size_t instanceIndex,
                               const glm::mat4 &model, int coordinates,
                               std::vector<std::array<float, 12>> &chain) const {
    chain.clear();
    if (coordinates == 1 && instanceIndex < visualChains_.size() && visualChains_.size() == scene_->instances.size() &&
            &scene_->instances[instanceIndex] == &instance && !visualChains_[instanceIndex].empty()) {
        chain = visualChains_[instanceIndex];
        return true;
    }
    if (coordinates == 2) return true;
    if (coordinates == 3) {
        if (instanceIndex >= worldPacked_.positionFrames.size() || !worldPacked_.positionFrames[instanceIndex]) return false;
        chain.push_back(*worldPacked_.positionFrames[instanceIndex]);
        return true;
    }
    if (coordinates != 1 || instance.dynamicCloud || instance.dynamicVehicle) return false;
    if (instance.staticVisionCorpus && instance.highMipVisualPose &&
            instance.renderLayer == sandbox::PhysicsSandboxRenderLayer::World)
        return false;
    chain.push_back(NativeVisualWorldPose(model));
    return true;
}

bool Renderer::ReplayGameSlots(const GameSlotEntry &entry, const sandbox::PhysicsSandboxRenderInstance &instance,
                               const FrameContext &frame, std::size_t instanceIndex, const glm::mat4 &model,
                               bool capture, bool verify) {
    // A packed object's member: drawn again only when its list chose as when
    // it was kept (the group whole, it the first member; else alone).
    bool claimGroup = false;
    if (entry.packedGroup >= 0) {
        const auto group = static_cast<std::size_t>(entry.packedGroup);
        if (group >= packedDraws_.whole.size()) return false;
        const bool whole = packedDraws_.whole[group] == packedDraws_.list && packedDraws_.leader[group] == instanceIndex;
        if (whole != entry.packedWhole) {
            static const bool trace = CACHED_GETENV("FOREVERVIEWER_TRACE_GAME_KEPT") != nullptr;
            static std::atomic<std::uint64_t> mismatches{0};
            if (trace && ++mismatches % 20000u == 0u)
                std::fprintf(stderr, "game-kept packed choice differs %llu (kept whole %d)\n",
                             static_cast<unsigned long long>(mismatches.load()), entry.packedWhole ? 1 : 0);
            return false;
        }
        claimGroup = whole;
    }
    vk::DrawState &target = AuthoredTarget(*gpu_);
    GameBatch &batch = GameBatch::For(target);
    const std::int32_t tweenShift = TweenShift(entry, instance, frame);
    thread_local std::vector<std::size_t> appendedRuns;
    appendedRuns.clear();
    thread_local std::vector<std::vector<std::uint32_t>> verifyWords;
    if (verify && verifyWords.size() < entry.adds.size()) verifyWords.resize(entry.adds.size());
    const bool made = ComputeKeptValues(entry, instance, frame, instanceIndex, model, capture, [&](std::size_t index) {
        const GameSlotAdd &add = entry.adds[index];
        std::uint32_t *words = nullptr;
        if (verify) {
            verifyWords[index].assign(add.words.size(), 0u);
            words = verifyWords[index].data();
        } else {
            words = batch.Append(target, *add.state, true, *add.program, add.indices, add.count, add.firstIndex,
                                 add.vertexOffset + tweenShift);
            appendedRuns.push_back(batch.LastRun());
        }
        std::memcpy(words, add.words.data(), add.words.size() * sizeof(std::uint32_t));
        return words;
    });
    if (verify && made) {
        for (std::size_t index = 0; index < entry.adds.size(); ++index) {
            const GameSlotAdd &add = entry.adds[index];
            const std::uint32_t *words = verifyWords[index].data();
            for (const auto &dynamic : add.dynamics) {
                const std::size_t first = dynamic.unit * 4u, last = first + dynamic.count * 4u;
                if (std::equal(words + first, words + last, add.words.begin() + first)) continue;
                static std::atomic<int> shown{0};
                if (shown++ > 40) continue;
                std::fprintf(stderr, "game-kept verify instance %zu definition %u usage %u layer %d:", instanceIndex,
                             dynamic.definition, dynamic.usage, dynamic.layer ? 1 : 0);
                for (std::size_t word = first; word < last; ++word) {
                    float recorded, value;
                    std::memcpy(&recorded, &add.words[word], 4);
                    std::memcpy(&value, &words[word], 4);
                    std::fprintf(stderr, " %g/%g", recorded, value);
                }
                std::fprintf(stderr, "\n");
            }
        }
    }
    // (Nothing draws when a value could not be made.)
    if (!made)
        for (auto run = appendedRuns.rbegin(); run != appendedRuns.rend(); ++run) batch.DropLastOf(*run);
    if (made && claimGroup && !verify)
        packedDraws_.drawn[static_cast<std::size_t>(entry.packedGroup)].store(packedDraws_.list, std::memory_order_relaxed);
    return made;
}

namespace {

// FOREVERVIEWER_TRACE_GAME_VALUES: the kept draws' values by definition,
// made on the GPU and on the CPU (reported every 100 frames).
struct GameValueCounts {
    std::array<std::atomic<std::uint32_t>, 512> gpu{}, cpu{};
};
GameValueCounts &ValueCounts() {
    static GameValueCounts counts;
    return counts;
}

}  // namespace

void Renderer::ReportGameValueCounts() {
    static const bool trace = CACHED_GETENV("FOREVERVIEWER_TRACE_GAME_VALUES") != nullptr;
    static std::uint32_t frames = 0u;
    if (!trace || ++frames % 100u != 0u) return;
    auto &counts = ValueCounts();
    std::fprintf(stderr, "game-values per frame (definition gpu cpu):");
    for (std::size_t definition = 0; definition < counts.gpu.size(); ++definition) {
        const std::uint32_t gpu = counts.gpu[definition].exchange(0u), cpu = counts.cpu[definition].exchange(0u);
        if (gpu + cpu != 0u) std::fprintf(stderr, " %zu:%u/%u", definition, gpu / 100u, cpu / 100u);
    }
    std::fprintf(stderr, "\n");
}

bool Renderer::ComputeKeptValues(const GameSlotEntry &entry, const sandbox::PhysicsSandboxRenderInstance &instance,
                                 const FrameContext &frame, std::size_t instanceIndex, const glm::mat4 &model,
                                 bool capture, FunctionRef<std::uint32_t *(std::size_t)> wordsFor,
                                 const GameValuesEmit *emit) {
    static const bool trace = CACHED_GETENV("FOREVERVIEWER_TRACE_GAME_KEPT") != nullptr;
    static const bool traceValues = CACHED_GETENV("FOREVERVIEWER_TRACE_GAME_VALUES") != nullptr;
    // (Layers whose values changed since: made again.)
    for (const auto &timed : entry.timed) {
        if (!timed.pass->UpdateUvFunctions(shaderFunctionAdapterTimeMs_, nullptr) ||
                timed.pass->LayersVersion() != timed.version) {
            if (trace) {
                static std::atomic<int> shown{0};
                if (shown++ < 10) std::fprintf(stderr, "game-kept stale layers %llu -> %llu\n",
                        static_cast<unsigned long long>(timed.version),
                        static_cast<unsigned long long>(timed.pass->LayersVersion()));
            }
            return false;
        }
    }
    // The camera's values the GPU makes (GameValuesEmit): their tasks first;
    // the others made here (none left: done).
    thread_local std::vector<std::uint32_t *> addWords;
    thread_local std::vector<std::uint8_t> onGpu;
    const bool emitting = emit != nullptr && emit->gpu != nullptr && emit->poses != 0u;
    if (emitting) {
        std::size_t total = 0u;
        for (const auto &add : entry.adds) total += add.dynamics.size();
        addWords.assign(entry.adds.size(), nullptr);
        onGpu.assign(total, 0u);
        std::uint32_t view = ~0u, projection = ~0u, constant = ~0u;
        std::size_t requirement = emit->count;
        for (std::size_t at = 0u; at < emit->count; ++at)
            if (emit->requirements[at] == entry.projectionRequirements) {
                view = emit->views[at];
                projection = emit->projections[at];
                constant = emit->constants[at];
                requirement = at;
            }
        thread_local std::vector<GameValuesGpu::Task> pending;
        thread_local std::vector<std::uint32_t> pendingFlat;
        pending.clear();
        pendingFlat.clear();
        std::size_t flat = 0u, left = 0u;
        for (std::size_t index = 0; index < entry.adds.size(); ++index) {
            const GameSlotAdd &add = entry.adds[index];
            std::uint32_t *const words = addWords[index] = wordsFor(index);
            for (const auto &dynamic : add.dynamics) {
                std::uint32_t *const at = words + dynamic.unit * 4u;
                GameValuesGpu::Task task;
                task.destination = emit->arenaAddress + static_cast<VkDeviceAddress>(
                        reinterpret_cast<const std::byte *>(at) - emit->arenaData);
                task.poses = emit->poses;
                task.chain = emit->chain;
                task.view = view;
                task.matrix = projection;
                bool done = false, queued = false;
                if (view != ~0u && dynamic.bank == AuthoredConstantBank::Float && dynamic.layer) {
                    // The clouds' rows (from the draw's generated rows).
                    if (dynamic.definition == 152u && dynamic.count == 2u && add.fixed == nullptr && emit->cloud != ~0u &&
                            dynamic.clouds) {
                        task.kind = GameValuesGpu::Cloud;
                        task.matrix = emit->cloud;
                        queued = true;
                    }
                } else if (view != ~0u && dynamic.bank == AuthoredConstantBank::Float) {
                    const bool shadowMatrix = (dynamic.definition == 118u || dynamic.definition == 119u) &&
                            dynamic.count == 4u && dynamic.usage < 4u;
                    if (dynamic.definition == 0u && dynamic.count == 4u && projection != ~0u && add.fixed == nullptr) {
                        task.kind = GameValuesGpu::Project;
                        queued = true;
                    } else if (dynamic.definition == 35u && dynamic.count == 1u) {
                        task.kind = GameValuesGpu::Eye;
                        queued = true;
                    } else if (dynamic.definition == 137u && dynamic.count == 1u) {
                        task.kind = GameValuesGpu::Fog;
                        queued = true;
                    } else if (dynamic.definition == 7u && dynamic.count == 1u) {
                        task.kind = GameValuesGpu::Row;
                        queued = true;
                    } else if (dynamic.definition == 140u && dynamic.count == 1u && constant != ~0u) {
                        task.kind = GameValuesGpu::Copy;
                        task.chain = 1u;
                        task.matrix = constant;
                        queued = true;
                    } else if (shadowMatrix && add.complete == 2u && dynamic.usage == 0u) {
                        // (An own-map receiver's: its map's, made here.)
                        const auto rows = OwnShadowRows(entry.cloudWorld);
                        std::memcpy(at, rows.data(), sizeof rows);
                        done = true;
                    } else if (shadowMatrix && add.complete == 1u && dynamic.usage == 0u) {
                        // (The mask receiver's mask: its projection and size.)
                        std::uint32_t mask = ~0u;
                        for (std::size_t size = 0u; size < emit->maskCount && requirement < emit->count; ++size)
                            if (emit->maskSizes[size] == add.maskSize) mask = emit->masks[requirement * emit->maskCount + size];
                        if (mask != ~0u) {
                            task.kind = GameValuesGpu::Mask;
                            task.matrix = mask;
                            queued = true;
                        }
                    } else if (shadowMatrix) {
                        // (No shadow map in the kept draws' inputs: identity rows.)
                        const float rows[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
                        std::memcpy(at, rows, sizeof rows);
                        done = true;
                    }
                }
                if (queued) {
                    pending.push_back(task);
                    pendingFlat.push_back(static_cast<std::uint32_t>(flat));
                    done = true;
                }
                onGpu[flat++] = done ? 1u : 0u;
                if (traceValues && dynamic.definition < 512u) ValueCounts().gpu[dynamic.definition] += done ? 1u : 0u;
                if (traceValues && !done && (dynamic.definition == 118u || dynamic.definition == 140u)) {
                    static std::atomic<int> shown{0};
                    if (shown++ < 6)
                        std::fprintf(stderr, "game-values cpu: definition %u count %u usage %u layer %d complete %u "
                                     "mask %ux%u view %u constant %u\n", dynamic.definition, dynamic.count, dynamic.usage,
                                     dynamic.layer ? 1 : 0, add.complete, add.maskSize[0], add.maskSize[1], view, constant);
                }
                left += done ? 0u : 1u;
            }
        }
        // (All of them, else none: then made here.)
        if (!emit->gpu->AddTasks(pending.data(), static_cast<std::uint32_t>(pending.size()))) {
            for (const std::uint32_t at : pendingFlat) onGpu[at] = 0u;
            left += pending.size();
        }
        if (left == 0u) return true;
    }
    const auto &material = scene_->materials[instance.materialIndex];
    const auto &sourceMesh = scene_->meshes[instance.meshIndex];
    const glm::mat4 &view = capture ? *frame.pass.water.view : frame.camera.view;
    // The inputs of the frame, pass and requirements (GameDrawInputs'),
    // made once on this thread; the instance's own set below.
    thread_local NativeWorldShaderInputs inputs;
    thread_local std::uint64_t inputsKey = ~std::uint64_t(0);
    std::uint64_t key = 0xcbf29ce484222325ull;
    for (const std::uint64_t word : {frame.spriteFrame, reinterpret_cast<std::uint64_t>(&frame),
             reinterpret_cast<std::uint64_t>(capture ? frame.pass.water.capture : nullptr),
             reinterpret_cast<std::uint64_t>(frame.pass.water.cameraPosition), std::uint64_t{frame.pass.vdepCapture},
             static_cast<std::uint64_t>(entry.projectionRequirements), static_cast<std::uint64_t>(entry.cameraBitmap)})
        key = (key ^ word) * 0x100000001b3ull;
    if (key != inputsKey) {
        static const std::vector<LightCandidate> noLights;
        GameDrawSetup setup;
        setup.instance = &instance;
        setup.instanceIndex = instanceIndex;
        setup.material = &material;
        setup.sourceMesh = &sourceMesh;
        setup.mesh = &geometry_.meshes[instance.meshIndex];
        setup.corpusLights = &noLights;
        setup.projectionRequirements = entry.projectionRequirements;
        setup.instanceNativeProjection = capture ? &frame.pass.water.capture->nativeProjection
                : frame.pass.vdepCapture ? &frame.nativeVdepProjection : &frame.camera.nativeProjection;
        // (With the sun: some texture projections read it.)
        inputs = GameDrawInputs(setup, frame, false);
        inputsKey = key;
    }
    inputs.world = entry.cloudWorld;
    // (A tweened mesh's weight: this frame's, as completeInputs sets it.)
    inputs.subVisualWeight.reset();
    if (entry.tween) {
        const auto [frameVertex, frameWeight] = MeshDrawFrame(geometry_.meshes[instance.meshIndex], instance.materialIndex,
                                                              true, frame.times.subVisualTimeSeconds);
        if (frameVertex != 0 || frameWeight != 0.0f)
            inputs.subVisualWeight = static_cast<std::uint8_t>(std::lround(std::clamp(frameWeight, 0.0f, 1.0f) * 255.0f));
    }
    inputs.modelView = GameVisualModelView(instance, instanceIndex, model, view, entry.visualCoordinates, frame);
    NativeWorldShaderInputs::Bounds box;
    for (int axis = 0; axis < 3; ++axis) {
        const float low = (&sourceMesh.boundsMin.x)[axis], high = (&sourceMesh.boundsMax.x)[axis];
        box.center[axis] = 0.5f * (low + high);
        box.halfExtent[axis] = 0.5f * (high - low);
    }
    inputs.bounds = box;
    if (entry.hasPreLightMapping) {
        const auto &mapping = entry.preLightMapping;
        inputs.lightGen = std::array<float, 8>{mapping[0], 0.0f, 0.0f, mapping[2], 0.0f, -mapping[1], 0.0f,
                                               1.0f - mapping[3]};
    } else {
        inputs.lightGen.reset();
    }
    const NativeWorldShaderConstants producer(inputs);
    const auto &registry = NativeAuthoredBuiltinRegistry();
    // (A mask receiver's inputs: the mask added while its values are made.)
    const auto plainShadow = inputs.shadows[0];
    const auto plainKeeper = inputs.keeperFlags;
    const auto plainTarget = inputs.renderTargetSize;
    const auto &cloudUv = materials_.cloudUvCaches[instance.materialIndex].Value();
    std::size_t flat = 0u;
    for (std::size_t index = 0; index < entry.adds.size(); ++index) {
        const GameSlotAdd &add = entry.adds[index];
        std::uint32_t *words = emitting ? addWords[index] : wordsFor(index);
        if (add.complete == 1u) {
            inputs.shadows[0] = NativeWorldShaderInputs::Shadow{0x8000u, {}};
            inputs.keeperFlags = plainKeeper | 0x400000u;
            inputs.renderTargetSize = add.maskSize;
        } else if (add.complete == 2u) {
            inputs.shadows[0] = NativeWorldShaderInputs::Shadow{0u, {}};
        }
        if (add.layers) AuthoredWorldPass::NewDrawValues();
        bool made = true;
        for (const auto &dynamic : add.dynamics) {
            if (emitting && onGpu[flat++] != 0u) continue;
            if (traceValues && dynamic.definition < 512u) ++ValueCounts().cpu[dynamic.definition];
            NativeAuthoredValueRequest request;
            request.bank = dynamic.bank;
            request.usage = dynamic.usage;
            request.definition = dynamic.definition;
            request.name = registry[dynamic.definition].name;
            auto *destination = reinterpret_cast<NativeAuthoredWords *>(words + dynamic.unit * 4u);
            // (A fixed-function pass's clip matrix: its draw's own, from the
            // projection with the draw's depth convention.)
            if (add.fixed != nullptr && dynamic.definition == 0u && dynamic.count == 4u) {
                const auto &projection = capture ? frame.pass.water.capture->nativeProjection
                        : frame.pass.vdepCapture ? frame.nativeVdepProjection : frame.camera.nativeProjection;
                const glm::mat4 clip = NativeVisualClipMatrix(projection, inputs.modelView, entry.projectionRequirements);
                std::array<std::array<float, 4>, 4> rows;
                for (std::size_t row = 0; row < 4; ++row)
                    for (std::size_t column = 0; column < 4; ++column) rows[row][column] = clip[column][row];
                std::memcpy(destination, rows.data(), sizeof rows);
                continue;
            }
            // (A fixed-function pass's layers: from the pass, brought to the
            // frame's time.)
            if (add.fixed != nullptr && dynamic.layer) {
                if (!add.fixed->UpdateUvFunctions(shaderFunctionAdapterTimeMs_, nullptr) ||
                        !add.fixed->LoadKept(request, inputs, cloudUv, destination, dynamic.count)) {
                    made = false;
                    break;
                }
                continue;
            }
            // (An own-map receiver's shadow matrix: its map's, as DrawGameWorld
            // makes it.)
            if (add.complete == 2u && dynamic.definition == 118u && dynamic.usage == 0u && dynamic.count == 4u &&
                    !dynamic.layer) {
                const auto rows = OwnShadowRows(entry.cloudWorld);
                std::memcpy(destination, rows.data(), sizeof rows);
                continue;
            }
            // (The clouds' shadow layer: from the material's cloud UVs, as
            // DrawGameWorld makes it.)
            if (dynamic.definition == 152u && dynamic.count == 2u && cloudUv && dynamic.clouds) {
                const auto rows = NativeProjectedCloudUvRows(entry.cloudWorld, *cloudUv);
                std::memcpy(destination, rows.data(), sizeof rows);
                continue;
            }
            if (dynamic.layer ? !add.layers->LoadConstants(request, inputs, destination, dynamic.count)
                              : !producer(request, destination, dynamic.count)) {
                if (trace) {
                    static std::atomic<int> shown{0};
                    if (shown++ < 10) std::fprintf(stderr, "game-kept value failed definition %u usage %u count %u complete %u\n",
                            dynamic.definition, dynamic.usage, dynamic.count, add.complete);
                }
                made = false;
                break;
            }
        }
        if (add.complete != 0u) {
            inputs.shadows[0] = plainShadow;
            inputs.keeperFlags = plainKeeper;
            inputs.renderTargetSize = plainTarget;
        }
        if (!made) return false;
    }
    return true;
}
bool Renderer::GameDynamicWords(const GameSlotEntry &entry, const sandbox::PhysicsSandboxRenderInstance &instance,
                                const FrameContext &frame, std::size_t instanceIndex, const glm::mat4 &model,
                                bool capture, std::vector<std::uint32_t> &out) {
    // (Layers whose other values changed since: captured again.)
    for (const auto &timed : entry.timed) {
        if (!timed.pass->UpdateUvFunctions(shaderFunctionAdapterTimeMs_, nullptr) ||
                timed.pass->LayersVersion() != timed.version)
            return false;
    }
    const auto &material = scene_->materials[instance.materialIndex];
    const auto &sourceMesh = scene_->meshes[instance.meshIndex];
    const glm::mat4 &view = capture ? *frame.pass.water.view : frame.camera.view;
    // The inputs of the frame, pass and requirements (GameDrawInputs'),
    // made once on this thread; the instance's own set below.
    thread_local NativeWorldShaderInputs inputs;
    thread_local std::uint64_t inputsKey = ~std::uint64_t(0);
    std::uint64_t key = 0xcbf29ce484222325ull;
    for (const std::uint64_t word : {frame.spriteFrame, reinterpret_cast<std::uint64_t>(&frame),
             reinterpret_cast<std::uint64_t>(capture ? frame.pass.water.capture : nullptr),
             reinterpret_cast<std::uint64_t>(frame.pass.water.cameraPosition), std::uint64_t{frame.pass.vdepCapture},
             static_cast<std::uint64_t>(entry.projectionRequirements), static_cast<std::uint64_t>(entry.cameraBitmap)})
        key = (key ^ word) * 0x100000001b3ull;
    if (key != inputsKey) {
        static const std::vector<LightCandidate> noLights;
        GameDrawSetup setup;
        setup.instance = &instance;
        setup.instanceIndex = instanceIndex;
        setup.material = &material;
        setup.sourceMesh = &sourceMesh;
        setup.mesh = &geometry_.meshes[instance.meshIndex];
        setup.corpusLights = &noLights;
        setup.projectionRequirements = entry.projectionRequirements;
        setup.instanceNativeProjection = capture ? &frame.pass.water.capture->nativeProjection
                : frame.pass.vdepCapture ? &frame.nativeVdepProjection : &frame.camera.nativeProjection;
        // (With the sun: some texture projections read it.)
        inputs = GameDrawInputs(setup, frame, false);
        inputsKey = key;
    }
    inputs.world = entry.cloudWorld;
    // (A tweened mesh's weight: this frame's, as completeInputs sets it.)
    inputs.subVisualWeight.reset();
    if (entry.tween) {
        const auto [frameVertex, frameWeight] = MeshDrawFrame(geometry_.meshes[instance.meshIndex], instance.materialIndex,
                                                              true, frame.times.subVisualTimeSeconds);
        if (frameVertex != 0 || frameWeight != 0.0f)
            inputs.subVisualWeight = static_cast<std::uint8_t>(std::lround(std::clamp(frameWeight, 0.0f, 1.0f) * 255.0f));
    }
    inputs.modelView = GameVisualModelView(instance, instanceIndex, model, view, entry.visualCoordinates, frame);
    NativeWorldShaderInputs::Bounds box;
    for (int axis = 0; axis < 3; ++axis) {
        const float low = (&sourceMesh.boundsMin.x)[axis], high = (&sourceMesh.boundsMax.x)[axis];
        box.center[axis] = 0.5f * (low + high);
        box.halfExtent[axis] = 0.5f * (high - low);
    }
    inputs.bounds = box;
    if (entry.hasPreLightMapping) {
        const auto &mapping = entry.preLightMapping;
        inputs.lightGen = std::array<float, 8>{mapping[0], 0.0f, 0.0f, mapping[2], 0.0f, -mapping[1], 0.0f,
                                               1.0f - mapping[3]};
    } else {
        inputs.lightGen.reset();
    }
    const NativeWorldShaderConstants producer(inputs);
    const auto &registry = NativeAuthoredBuiltinRegistry();
    const auto plainShadow = inputs.shadows[0];
    const auto plainKeeper = inputs.keeperFlags;
    const auto plainTarget = inputs.renderTargetSize;
    std::size_t total = 0u;
    for (const GameSlotAdd &add : entry.adds)
        for (const auto &dynamic : add.dynamics) total += 4u * dynamic.count;
    out.resize(total);
    std::size_t base = 0u;
    const auto &cloudUv = materials_.cloudUvCaches[instance.materialIndex].Value();
    for (const GameSlotAdd &add : entry.adds) {
        if (add.complete == 1u) {
            inputs.shadows[0] = NativeWorldShaderInputs::Shadow{0x8000u, {}};
            inputs.keeperFlags = plainKeeper | 0x400000u;
            inputs.renderTargetSize = add.maskSize;
        } else if (add.complete == 2u) {
            inputs.shadows[0] = NativeWorldShaderInputs::Shadow{0u, {}};
        }
        if (add.layers) AuthoredWorldPass::NewDrawValues();
        bool made = true;
        std::size_t words = 0u;
        for (const auto &dynamic : add.dynamics) {
            NativeAuthoredValueRequest request;
            request.bank = dynamic.bank;
            request.usage = dynamic.usage;
            request.definition = dynamic.definition;
            request.name = registry[dynamic.definition].name;
            auto *destination = reinterpret_cast<NativeAuthoredWords *>(out.data() + base + dynamic.unit);
            words = std::max<std::size_t>(words, dynamic.unit + 4u * dynamic.count);
            // (An own-map receiver's shadow matrix: its map's, as DrawGameWorld
            // makes it.)
            if (add.complete == 2u && dynamic.definition == 118u && dynamic.usage == 0u && dynamic.count == 4u &&
                    !dynamic.layer) {
                const auto rows = OwnShadowRows(entry.cloudWorld);
                std::memcpy(destination, rows.data(), sizeof rows);
                continue;
            }
            // (The clouds' shadow layer: from the material's cloud UVs, as
            // DrawGameWorld makes it.)
            if (dynamic.definition == 152u && dynamic.count == 2u && cloudUv && dynamic.clouds) {
                const auto rows = NativeProjectedCloudUvRows(entry.cloudWorld, *cloudUv);
                std::memcpy(destination, rows.data(), sizeof rows);
                continue;
            }
            if (dynamic.layer ? !add.layers->LoadConstants(request, inputs, destination, dynamic.count)
                              : !producer(request, destination, dynamic.count)) {
                made = false;
                break;
            }
        }
        if (add.complete != 0u) {
            inputs.shadows[0] = plainShadow;
            inputs.keeperFlags = plainKeeper;
            inputs.renderTargetSize = plainTarget;
        }
        if (!made) return false;
        base += words;
    }
    return true;
}
#endif

#ifdef FOREVERVIEWER_AUTHORED_SHADERS
namespace {
// Built-ins whose value for a pass and object does not change from frame to
// frame (they read the object's pose, the mood, the material, its layers'
// fixed sizes, its light-map placement): GPU_LoadCstFloats' cases.
bool GameBuiltinStatic(const NativeAuthoredValueRequest &request) {
    if (request.parameter != nullptr || !request.sampler.empty()) return false;
    switch (request.definition) {
    case 5: case 32: case 39: case 43: case 46: case 48: case 51: case 53: case 55: case 115: case 125: case 126:
    case 158: case 159: case 160: case 161: case 162: case 170: case 181: case 182: case 184: case 187: case 188:
    case 189: case 196: case 205:
        return true;
    default:
        return false;
    }
}

// Built-ins that follow the camera or the time and read no light, layer or
// fixed register: from the inputs without lights.
bool GameBuiltinFast(const NativeAuthoredValueRequest &request) {
    if (request.parameter != nullptr || !request.sampler.empty()) return false;
    return GameBuiltinPerFrame(request.definition);
}
}  // namespace

bool Renderer::GameStaticValues::Find(std::uint64_t key, NativeAuthoredWords *words, std::size_t count) {
    Lock lock(*this);
    for (const auto &entry : entries)
        if (entry.key == key && entry.count == count) {
            std::copy_n(entry.words.begin(), count, words);
            return true;
        }
    return false;
}

void Renderer::GameStaticValues::Store(std::uint64_t key, const NativeAuthoredWords *words, std::size_t count) {
    Lock lock(*this);
    for (const auto &entry : entries)
        if (entry.key == key) return;
    Entry entry;
    entry.key = key;
    entry.count = static_cast<std::uint8_t>(count);
    std::copy_n(words, count, entry.words.begin());
    entries.push_back(entry);
}

std::uint64_t Renderer::GameStaticValues::Key(const void *pass, bool packed, const NativeAuthoredValueRequest &request) {
    return (static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(pass)) << 16u) ^
            (static_cast<std::uint64_t>(packed) << 63u) ^ (static_cast<std::uint64_t>(request.bank) << 60u) ^
            (static_cast<std::uint64_t>(request.definition & 0xffffu) << 32u) ^ request.usage;
}


// The deferred pre-pass through the game's programs: GeomToDepth or
// GeomToFaceNormalInC (deferred_.stdGpuMode), the _Alpha01 variant for an
// alpha-tested draw, with its alpha image. (True: the pre-pass took it.)
bool Renderer::DrawGamePrepass(const GameDrawSetup &setup, const FrameContext &frame) {
    static const bool traceTimes = CACHED_GETENV("FOREVERVIEWER_TRACE_GAME_TIMES") != nullptr;
    static std::atomic<std::uint64_t> prepassNs{0}, prepassDraws{0};
    struct PrepassTime {
        bool on; std::uint64_t start;
        ~PrepassTime() {
            if (!on) return;
            prepassNs += DrawSplitNow() - start;
            if (++prepassDraws % 20000u == 0u)
                std::fprintf(stderr, "game-times per pre-pass draw: %.2f us\n", prepassNs.exchange(0) / 20000e3);
        }
    } prepassTime{traceTimes, traceTimes ? DrawSplitNow() : 0u};
    const auto &instance = *setup.instance;
    const std::size_t instanceIndex = setup.instanceIndex;
    const Mesh &mesh = *setup.mesh;
    const auto &alphaTest = setup.alphaTest;
    const int visualCoordinates = setup.visualCoordinates;
    const auto nativeDiffuseIndex = setup.nativeDiffuseIndex;
    const auto nativeDrawInputs = [&] { return GameDrawInputs(setup, frame); };
        const bool alphaTested = alphaTest.compare + 2 != 8;
        auto &pass = deferred_.stdGpu[(deferred_.stdGpuMode == 2u ? 2u : 0u) + (alphaTested ? 1u : 0u)];
        if (!pass) return true;
        const VkBuffer vertices = gpu_->Handle(mesh.vertexBuffer);
        std::array<AuthoredVertexStream, 2> streams{{
            {EPlugVDcl_Position, EPlugVDclType_Float3, vertices, sizeof(GpuVertex), offsetof(GpuVertex, position)},
            {EPlugVDcl_TexCoord0, EPlugVDclType_Float2, vertices, sizeof(GpuVertex), offsetof(GpuVertex, uv)}}};
        if (visualCoordinates == 2 || visualCoordinates == 3) {
            streams[0].buffer = gpu_->Handle(worldPacked_.positionBuffer);
            streams[0].stride = 3 * sizeof(float);
            streams[0].offset = worldPacked_.positionOffsets[instanceIndex] * 3 * sizeof(float);
        }
        // The alpha image: the program's output-alpha layer, else the diffuse.
        vk::TextureId alphaTexture = 0u;
        std::optional<vk::SamplerDesc> alphaSampler;
        if (alphaTested) {
            const auto &layers = materials_.authoredWorldLayers[instance.materialIndex];
            const auto &retainedPass = materials_.authoredWorld[instance.materialIndex];
            std::uint32_t layer = 0u;
            if (retainedPass && retainedPass->Pass() && retainedPass->Pass()->FileGpu(1))
                layer = retainedPass->Pass()->FileGpu(1)->OutputAlphaTextureApplyIndex();
            if (layer < layers.size() && layers[layer].texture != 0u) {
                alphaTexture = layers[layer].texture;
                alphaSampler = layers[layer].sampler;
            } else if (nativeDiffuseIndex >= 0) {
                alphaTexture = textures_[static_cast<std::size_t>(nativeDiffuseIndex)].name;
            }
            if (alphaTexture == 0u) return true;
        }
        AuthoredStdGpuPass::Draw draw;
        draw.batchable = setup.batchable;
        draw.streams = streams.data();
        draw.streamCount = streams.size();
        draw.indices = gpu_->Handle(mesh.indexBuffer);
        draw.count = mesh.indexCount;
        draw.vertexOffset = MeshDrawFrame(mesh, instance.materialIndex, true, frame.times.subVisualTimeSeconds).first;
        // A packed object draws whole (see PackedDrawGroups).
        PackedDrawGroups::Group *packedGroup = nullptr;
        if (draw.vertexOffset == 0) {
            bool skip = false;
            packedGroup = ClaimPackedGroup(instanceIndex, visualCoordinates, &skip);
            if (skip) return true;
        }
        if (packedGroup != nullptr)
            if (GameSlotRecorder *recorder = GameSlotRecording(); recorder != nullptr)
                recorder->pose.packedWhole = true;
        if (packedGroup != nullptr) {
            streams[0].offset = worldPacked_.positionOffsets[packedGroup->members.front()] * 3u * sizeof(float);
            streams[1].buffer = gpu_->Handle(packedDraws_.vertexBuffer);
            streams[1].offset = offsetof(GpuVertex, uv) + static_cast<std::size_t>(packedGroup->firstVertex) * sizeof(GpuVertex);
            draw.indices = gpu_->Handle(packedDraws_.indexBuffer);
            draw.indexByteOffset = static_cast<std::size_t>(packedGroup->firstIndex) * sizeof(std::uint32_t);
            draw.count = packedGroup->indexCount;
        }
        // Batched (or in record form), a shared mesh reads its indices from
        // the shared array (the same values), so that draws of other meshes
        // go in its run.
        if (draw.batchable && packedGroup == nullptr && mesh.shared &&
                geometry_.sharedIndexBuffer != 0u) {
            draw.indices = gpu_->Handle(geometry_.sharedIndexBuffer);
            draw.indexByteOffset = static_cast<std::size_t>(mesh.sharedFirstIndex) * sizeof(std::uint32_t);
        }
        const auto reference = static_cast<std::uint32_t>(std::lround(alphaTest.reference * 255.0f));
        // (Its programs read no light.)
        NativeWorldShaderInputs prepassInputs = GameDrawInputs(setup, frame, true);
        prepassInputs.frustum = frame.camera.frustum;
        prepassInputs.alphaReference = reference;
        const NativeWorldShaderConstants prepassConstants(prepassInputs);
        draw.value = [&](const NativeAuthoredValueRequest &request, NativeAuthoredWords *words, std::size_t count) {
            return prepassConstants(request, words, count);
        };
        if (CrowdCapture *capture = CrowdCapturing()) NoteCrowdDraw(*capture, prepassInputs, setup, frame, false, false);
        draw.texture = [&](const NativeAuthoredSampler &sampler) -> std::optional<AuthoredShaderTextureBinding> {
            if (sampler.name != "Alpha01" || alphaTexture == 0u) return {};
            return AuthoredShaderTextureBinding{0u, alphaTexture, alphaSampler};
        };
        std::string diagnostic;
        const bool drawn = pass->DrawElements(draw, &diagnostic);
        if (!drawn && CACHED_GETENV("FOREVERVIEWER_TRACE_AUTHORED_SHADERS") != nullptr)
            std::fprintf(stderr, "authored-prepass instance=%zu mode=%u failed: %s\n", instanceIndex,
                    deferred_.stdGpuMode, diagnostic.c_str());
        return true;
}

// The retained state the game's programs read for a draw: poses,
// projection, eye, mood light, adapter time, fog and clouds.
NativeWorldShaderInputs Renderer::GameDrawInputs(const GameDrawSetup &setup, const FrameContext &frame,
                                                 bool withoutLights) const {
    const auto &instanceMaterial = *setup.material;
    const auto &sourceMesh = *setup.sourceMesh;
    const auto &cloudWorld = setup.cloudWorld;
    const auto &visualModelView = setup.visualModelView;
    const auto &instanceNativeProjection = *setup.instanceNativeProjection;
    const auto projectionRequirements = setup.projectionRequirements;
    const bool hasPreLightMapping = setup.hasPreLightMapping;
    const std::array<float, 4> &preLightMapping = setup.preLightMapping;
    const auto &corpusLights = *setup.corpusLights;
    NativeWorldShaderInputs inputs;
    inputs.world = cloudWorld;
    inputs.modelView = visualModelView;
    // The projection with the shader's depth requirement, as the camera
    // constant composes it.
    const auto depthProjection = NativeShaderProjection::ApplyDepth(instanceNativeProjection, projectionRequirements);
    std::copy(depthProjection.begin(), depthProjection.end(), inputs.projection.begin());
    const glm::vec3 eye = frame.pass.water.cameraPosition != nullptr ? *frame.pass.water.cameraPosition
                                                                    : frame.camera.position;
    inputs.eye = {eye.x, eye.y, eye.z};
    inputs.ambient = {mood_.ambientColor[0], mood_.ambientColor[1], mood_.ambientColor[2], 1.0f};
    // GbxGameUnder: a vehicle's own underground blend.
    if (setup.instance != nullptr && setup.instance->dynamicVehicle)
        inputs.underwaterBlend =
                vehicle_.underground[std::min<std::size_t>(setup.instance->dynamicVehicleIndex, 1u)].blend;
    // The mood's directional light: its pose's Z axis is the direction
    // the light travels (the opposite of the direction to the sun), X the
    // horizontal (Z.z, 0, -Z.x) normalized, Y = Z x X (as the game's
    // GbxVisualToLightDir0 rows).
    NativeWorldShaderLight sun;
    {
        const glm::vec3 z = -glm::vec3(mood_.sunDirection[0], mood_.sunDirection[1], mood_.sunDirection[2]);
        const float horizontal = std::sqrt(z.z * z.z + z.x * z.x);
        const glm::vec3 x = horizontal > 0.0f ? glm::vec3(z.z, 0.0f, -z.x) / horizontal : glm::vec3(1, 0, 0);
        const glm::vec3 y = glm::cross(z, x);
        sun.world = {x.x, y.x, z.x, x.y, y.y, z.y, x.z, y.z, z.z, 0, 0, 0};
    }
    sun.rgb = {mood_.sunColor[0], mood_.sunColor[1], mood_.sunColor[2]};
    sun.doubleSidedRgb = {mood_.doubleSidedLightColor[0], mood_.doubleSidedLightColor[1],
                          mood_.doubleSidedLightColor[2]};
    // GbxLightDirRgbFlare: ComputeFlareRGB over the light's base colour.
    sun.flare = NativeWorldShaderLight::Flare{sun.rgb, directionalFlare_.parameter};
    if (!withoutLights) inputs.lights.push_back(sun);
    // GPU_LoadCstFloats case 112: the viewport adapter time.
    inputs.time = {NativeGpuTimeSeconds(frame.times.presentationAdapterTimeMs), 0.0f, 0.0f};
    // Linear fog (D3DFOG_LINEAR) for a material that enables fog.
    if (frame.fog.enabled && frame.fog.end > frame.fog.start &&
            NativeWorldShaderFogEnabled(projectionRequirements)) {
        inputs.fog.enabled = true;
        inputs.fog.mode = 3u;
        inputs.fog.end = frame.fog.end;
        inputs.fog.inverseSpan = 1.0f / (frame.fog.end - frame.fog.start);
    }
    // GbxAmbientOccMidGray: the mood's ambient-occlusion mid gray.
    inputs.ambientOcclusionMidGray = std::array<float, 3>{mood_.ambientSettings.parameters.midGray[0],
            mood_.ambientSettings.parameters.midGray[1], mood_.ambientSettings.parameters.midGray[2]};
    // GbxPrelight_ScaleTrans: the collection's prelight range.
    const auto prelightScaleTrans = NativeVertexPrelightScaleTrans(scene_->collectionPrelightRange);
    inputs.prelightScaleTranslation = {prelightScaleTrans[0], prelightScaleTrans[1]};
    inputs.localLights = !withoutLights;
    for (const LightCandidate &candidate : withoutLights ? std::vector<LightCandidate>{} : corpusLights) {
        const auto &light = *candidate.light;
        const bool spot = light.type == sandbox::PhysicsSandboxRenderLightType::Spot;
        NativeWorldShaderLocalLight local;
        local.fade = candidate.weight;
        local.rgbInverseRadius2 = {light.color.x, light.color.y, light.color.z, 1.0f / (light.radius * light.radius)};
        local.position = {light.position.x, light.position.y, light.position.z};
        local.positionW = spot ? 1.0f / std::max(light.innerCosine - light.outerCosine, 1e-5f)
                               : light.radius * light.radius;
        local.direction = {light.direction.x, light.direction.y, light.direction.z};
        local.cosOuter = light.outerCosine;
        (spot ? inputs.spots : inputs.balls).push_back(local);
    }
    // The map's generated light map (PreLightGen): GbxVTexCoordToLightGenP
    // is the corpus' atlas placement as float4x2 columns over (u, v, 0, 1)
    // (v reversed: the light map's rows run bottom up here), and
    // GbxLightGenP_ScaleAD_TransDA the mood's scale and translation.
    if (hasPreLightMapping)
        inputs.lightGen = std::array<float, 8>{preLightMapping[0], 0.0f, 0.0f, preLightMapping[2],
                                               0.0f, -preLightMapping[1], 0.0f, 1.0f - preLightMapping[3]};
    inputs.turboRoulette = turboRouletteRgb_;
    inputs.prelightScale = {mood_.lightGenScaleTrans[0], mood_.lightGenScaleTrans[1],
                            mood_.lightGenScaleTrans[2], mood_.lightGenScaleTrans[3]};
    // A camera render (the fences' VDep capture) is projected with the
    // capture's own frustum (texgen 16 over the screen projection).
    if (std::any_of(instanceMaterial.bitmaps.begin(), instanceMaterial.bitmaps.end(), [](const auto &bitmap) {
            return bitmap.renderClassId == TMNF_CLASS_CPlugBitmapRenderCamera;
        })) {
        NativeVisualTransform::Matrix screen{};
        std::copy(frame.nativeVdepProjection.begin(), frame.nativeVdepProjection.end(), screen.begin());
        inputs.screenProjection = screen;
    }
    // The camera's frustum (its far Z fades the clouds' opacity from
    // 0.9 of it, 0x00d13ca0); the clouds', the race frustum's reach.
    inputs.frustum = setup.instance != nullptr && setup.instance->dynamicCloud ? frame.camera.cloudFrustum : frame.camera.frustum;
    inputs.cloudsOpacityStart = 0.9f;
    // The visual's box (GbxVisualMadBBox01 and the box-relative constants).
    NativeWorldShaderInputs::Bounds box;
    for (int axis = 0; axis < 3; ++axis) {
        const float low = (&sourceMesh.boundsMin.x)[axis], high = (&sourceMesh.boundsMax.x)[axis];
        box.center[axis] = 0.5f * (low + high);
        box.halfExtent[axis] = 0.5f * (high - low);
    }
    inputs.bounds = box;
    inputs.cloudsMin = {mood_.skyCloudsMin[0], mood_.skyCloudsMin[1], mood_.skyCloudsMin[2], 1.0f};
    inputs.cloudsMax = {mood_.skyCloudsMax[0], mood_.skyCloudsMax[1], mood_.skyCloudsMax[2], 1.0f};
    return inputs;
}

// The viewport's fixed registers the programs read (RenderCameraBegin,
// LightLoadAndEnable, BindedConstantSetFog).
void Renderer::GameFixedState(const GameDrawSetup &setup, const FrameContext &frame,
                              NativeWorldFixedState &fixedState) const {
    const glm::mat4 &instanceView = setup.instanceView;
    const NativeWorldFixedState::AmbientLight ambient{1u,
            {mood_.ambientColor[0], mood_.ambientColor[1], mood_.ambientColor[2]}, 1.0f};
    const NativeWorldFixedState::DirectionalLight direct{1u,
            {mood_.sunColor[0], mood_.sunColor[1], mood_.sunColor[2]},
            {mood_.doubleSidedLightColor[0], mood_.doubleSidedLightColor[1], mood_.doubleSidedLightColor[2]}};
    fixedState.SetLighting(&ambient, true, &direct, 1u);
    const NativeWorldFixedState::Capabilities capabilities{0u, 0x300u};
    fixedState.BeginCamera(0u, NativeVisualViewPose(instanceView), capabilities);
    NativeWorldShaderFog fog;
    fog.enabled = frame.fog.enabled ? 1u : 0u;
    fog.mode = 3u;
    fog.start = frame.fog.start;
    fog.end = frame.fog.end;
    fixedState.SetFog(&fog, frame.fog.packedColor, capabilities);
}

// D3D9 user clip plane 0 under a vertex program: the capture's world
// plane in the draw's visual space (the programs test their input
// position against it).
std::array<float, 4> Renderer::GameClipPlane(const GameDrawSetup &setup, const FrameContext &frame) const {
    const auto projectionRequirements = setup.projectionRequirements;
    const auto &cloudWorld = setup.cloudWorld;
    std::array<float, 4> plane{0.0f, 0.0f, 0.0f, 1.0f};
    if (!frame.pass.water.clipPlane || NativeShaderProjection::IgnoresUserClipPlanes(projectionRequirements))
        return plane;
    const auto &world = cloudWorld;
    const auto &p = *frame.pass.water.clipPlane;
    glm::dvec4 visual;
    for (int column = 0; column < 3; ++column)
        visual[column] = double(p[0]) * world[column] + double(p[1]) * world[3 + column] +
                double(p[2]) * world[6 + column];
    visual[3] = double(p[0]) * world[9] + double(p[1]) * world[10] + double(p[2]) * world[11] + double(p[3]);
    for (int i = 0; i < 4; ++i) plane[i] = static_cast<float>(visual[i]);
    return plane;
}

// A draw through the game's programs of a programmable material (with its
// receiver, projector, prelit and packed variants): whether it drew (`drawn`
// already: it does not).
bool Renderer::DrawGameWorld(const GameDrawSetup &setup, vk::DrawState &ds, const FrameContext &frame, bool drawn,
                             GameDrawTrace *trace) {
    const auto &instance = *setup.instance;
    const std::size_t instanceIndex = setup.instanceIndex;
    const auto &instanceMaterial = *setup.material;
    const auto &sourceMesh = *setup.sourceMesh;
    const Mesh &mesh = *setup.mesh;
    const auto &alphaTest = setup.alphaTest;
    const bool authoredSprite = setup.authoredSprite, authoredVehicle = setup.authoredVehicle,
            debugInstance = setup.debugInstance, colorPassCamera = setup.colorPassCamera,
            nativeRaster = setup.nativeRaster, nativeUnitVectorCompression = setup.nativeUnitVectorCompression,
            instanceReceivesShadows = setup.instanceReceivesShadows, useVehicleSkin = setup.useVehicleSkin,
            zeroOutputAlpha = setup.zeroOutputAlpha, nativeDrawFog = setup.nativeDrawFog,
            hasPreLightMapping = setup.hasPreLightMapping;
    const int visualCoordinates = setup.visualCoordinates;
    const auto nativeDiffuseIndex = setup.nativeDiffuseIndex;
    const auto &cloudUv = *setup.cloudUv;
    const auto &cloudWorld = setup.cloudWorld;
    const auto &visualModelView = setup.visualModelView;
    const auto &instanceNativeProjection = *setup.instanceNativeProjection;
    const glm::mat4 &modelViewProjection = setup.modelViewProjection;
    const auto projectionRequirements = setup.projectionRequirements;
    const auto &textures = setup.textures;
    const vk::RingSpan spritePositions = setup.spritePositions, spriteColors = setup.spriteColors,
            spriteUvs = setup.spriteUvs;
    TextureUnitBindings &units = *setup.units;
    static const bool traceSplit = std::getenv("FOREVERVIEWER_TRACE_DRAW_SPLIT") != nullptr;
    const std::uint64_t splitStart = setup.splitStart;
    const auto nativeDrawInputs = [&] { return GameDrawInputs(setup, frame); };
    const auto SetFixedState = [&](NativeWorldFixedState &fixedState) { GameFixedState(setup, frame, fixedState); };
    const auto authoredClipPlane = [&] { return GameClipPlane(setup, frame); };
    (void)alphaTest; (void)useVehicleSkin; (void)nativeDiffuseIndex; (void)textures; (void)spriteColors;
    (void)debugInstance; (void)traceSplit; (void)splitStart; (void)authoredSprite;
    bool authoredDrawn = drawn;
    // Prelit programs read the generated vertex prelight as COLOR0; an
    // object the packer gave none draws the programs loaded without it.
    const bool prelightStream = instanceIndex < geometry_.worldVertexPrelightOffsets.size() &&
            geometry_.worldVertexPrelightOffsets[instanceIndex] != std::numeric_limits<std::size_t>::max();
    const auto &unlitPasses = materials_.authoredWorldUnlit[instance.materialIndex];
    // (Not yet where the packer prelights in mode 2, whose stream is not
    // made here: there the hand-written modes still draw them.)
    const bool unlitInstead = materials_.authoredWorldPrelit[instance.materialIndex] && !prelightStream &&
            unlitPasses[0] != nullptr && scene_->collectionPrelightMode == 1u;
    const auto &retained = unlitInstead ? unlitPasses[0] : materials_.authoredWorld[instance.materialIndex];
    const auto &retainedLayers = materials_.authoredWorldLayers[instance.materialIndex];
    const bool retainedPrelit = materials_.authoredWorldPrelit[instance.materialIndex] && !unlitInstead;
    const bool retainedPrelightReady = !retainedPrelit || prelightStream;
    if (retained && frame.pass.mainSceneColor && CACHED_GETENV("FOREVERVIEWER_TRACE_AUTHORED_GATE") != nullptr)
        std::fprintf(stderr, "authored-world-ready instance=%zu coordinates=%d material=%u prelit=%d prelightReady=%d receives=%d ownShadow=%d\n",
                instanceIndex, visualCoordinates, instance.materialIndex, materials_.authoredWorldPrelit[instance.materialIndex] ? 1 : 0,
                (instanceIndex < geometry_.worldVertexPrelightOffsets.size() &&
                 geometry_.worldVertexPrelightOffsets[instanceIndex] != std::numeric_limits<std::size_t>::max()) ? 1 : 0,
                instanceReceivesShadows ? 1 : 0, materials_.authoredWorldOwnShadow[instance.materialIndex] ? 1 : 0);
    if (retained && CACHED_GETENV("FOREVERVIEWER_TRACE_AUTHORED_GATE") != nullptr)
        std::fprintf(stderr, "authored-world-gate material=%u drawn=%d main=%d raster=%d diffuse=%d layers=%zu debug=%d fog=%d headlight=%d prepass=%d sprite=%d vehicle=%d cloud=%d\n",
                instance.materialIndex, authoredDrawn, frame.pass.mainSceneColor, nativeRaster, nativeDiffuseIndex,
                materials_.authoredWorldLayers[instance.materialIndex].size(), debugInstance, frame.pass.water.fogPass,
                headlightPassActive_, deferred_.prepassActive, sourceMesh.sprite, instance.dynamicVehicle, instance.dynamicCloud);
    // (A receiver whose shadow variant the cache could not make, as the
    // game's CreateShadowShader leaves it, draws its plain programs.)
    const bool retainedShadowReady = true;
    // A receiver the frame's headlight reaches (in the passes that draw
    // them): the shader's projector programs.
    const auto &projectorPasses = materials_.authoredWorldProjector[instance.materialIndex];
    const HeadlightPass *projector = projectorPasses[0] && !unlitInstead && frameHeadlight_ &&
            HeadlightReceiversDraw(frame.pass) &&
            !deferred_.prepassActive && HeadlightReachesDraw(*frameHeadlight_, instance) ? &*frameHeadlight_ : nullptr;
    if (!authoredDrawn && retained && colorPassCamera && nativeRaster && retainedPrelightReady && retainedShadowReady &&
            (nativeDiffuseIndex >= 0 || !retainedLayers.empty()) && !debugInstance && !frame.pass.water.fogPass &&
            !headlightPassActive_ && !deferred_.prepassActive &&
            (!sourceMesh.sprite || authoredSprite) && (!instance.dynamicVehicle || authoredVehicle) &&
            (!instance.dynamicCloud || authoredSprite)) {
        const std::uint64_t splitBranch = traceSplit ? DrawSplitNow() : 0u;
        struct SplitEnd {
            bool on; std::uint64_t start, branch;
            ~SplitEnd() {
                if (!on) return;
                const auto now = DrawSplitNow();
                drawSplitBefore += branch - start;
                drawSplitAuthored += now - branch;
                if (++drawSplitCount % 20000u == 0u)
                    std::fprintf(stderr, "draw-split draws=%llu before=%.3f ms authored=%.3f ms (per 20000)\n",
                            static_cast<unsigned long long>(drawSplitCount.load()), drawSplitBefore.exchange(0) / 1e6,
                            drawSplitAuthored.exchange(0) / 1e6);
            }
        } splitEnd{traceSplit, splitStart, splitBranch};
        const VkBuffer vertices = gpu_->Handle(mesh.vertexBuffer);
        std::array<AuthoredVertexStream, 6> streams{{
            {EPlugVDcl_Position, EPlugVDclType_Float3, vertices, sizeof(GpuVertex), offsetof(GpuVertex, position)},
            {EPlugVDcl_Normal, EPlugVDclType_Float3, vertices, sizeof(GpuVertex), offsetof(GpuVertex, normal)},
            {EPlugVDcl_Color0, mesh.packedColor ? EPlugVDclType_ColorD3D : EPlugVDclType_Float4,
                    vertices, sizeof(GpuVertex), offsetof(GpuVertex, color)},
            {EPlugVDcl_TexCoord0, EPlugVDclType_Float2, vertices, sizeof(GpuVertex), offsetof(GpuVertex, uv)},
            {EPlugVDcl_TexCoord1, EPlugVDclType_Float2, vertices, sizeof(GpuVertex), offsetof(GpuVertex, uv1)},
            {EPlugVDcl_TexCoord2, EPlugVDclType_Float2, vertices, sizeof(GpuVertex), offsetof(GpuVertex, uv2)}}};
        if (visualCoordinates == 2 || visualCoordinates == 3) {
            // Packed visuals: positions and normals in the packed frame.
            streams[0].buffer = gpu_->Handle(worldPacked_.positionBuffer);
            streams[0].stride = 3 * sizeof(float);
            streams[0].offset = worldPacked_.positionOffsets[instanceIndex] * 3 * sizeof(float);
            if (worldPacked_.normalBuffer != 0u) {
                streams[1].buffer = gpu_->Handle(worldPacked_.normalBuffer);
                streams[1].stride = 3 * sizeof(float);
                streams[1].offset = worldPacked_.positionOffsets[instanceIndex] * 3 * sizeof(float);
            }
        } else if (nativeUnitVectorCompression) {
            streams[1].type = EPlugVDclType_Dec3N;
            streams[1].buffer = gpu_->Handle(mesh.nativeUnitVectorBuffer);
            streams[1].stride = sizeof(GpuNativeUnitVectors);
            streams[1].offset = offsetof(GpuNativeUnitVectors, packed);
        }
        if (spritePositions.buffer != VK_NULL_HANDLE) {
            streams[0] = {EPlugVDcl_Position, EPlugVDclType_Float3, spritePositions.buffer,
                          static_cast<std::uint32_t>(sizeof(NativeSpriteGeometry::Vector)),
                          static_cast<std::size_t>(spritePositions.offset)};
        }
        if (spriteColors.buffer != VK_NULL_HANDLE) {
            streams[2] = {EPlugVDcl_Color0, EPlugVDclType_ColorD3D, spriteColors.buffer, 4u,
                          static_cast<std::size_t>(spriteColors.offset)};
        }
        if (spriteUvs.buffer != VK_NULL_HANDLE) {
            streams[3] = {EPlugVDcl_TexCoord0, EPlugVDclType_Float2, spriteUvs.buffer, 2u * sizeof(float),
                          static_cast<std::size_t>(spriteUvs.offset)};
        }
        std::array<AuthoredVertexStream, 11> allStreams{};
        std::copy(streams.begin(), streams.end(), allStreams.begin());
        std::size_t streamCount = streams.size();
        // The tangent frame (TANGENT = TangentU, BINORMAL = TangentV): the
        // packed visuals' rotated as their positions.
        if ((visualCoordinates == 2 || visualCoordinates == 3) && worldPacked_.tangentBuffer != 0u) {
            const std::size_t offset = worldPacked_.positionOffsets[instanceIndex] * 3 * sizeof(float);
            allStreams[streamCount++] = {EPlugVDcl_TangentU, EPlugVDclType_Float3,
                                         gpu_->Handle(worldPacked_.tangentBuffer), 3 * sizeof(float), offset};
            allStreams[streamCount++] = {EPlugVDcl_TangentV, EPlugVDclType_Float3,
                                         gpu_->Handle(worldPacked_.binormalBuffer), 3 * sizeof(float), offset};
        }
        if (visualCoordinates == 1) {
            allStreams[streamCount++] = {EPlugVDcl_TangentU, EPlugVDclType_Float3, vertices, sizeof(GpuVertex),
                                         offsetof(GpuVertex, tangent)};
            allStreams[streamCount++] = {EPlugVDcl_TangentV, EPlugVDclType_Float3, vertices, sizeof(GpuVertex),
                                         offsetof(GpuVertex, binormal)};
            // A tween's second key (POSITION1, NORMAL1).
            allStreams[streamCount++] = {EPlugVDcl_Position1, EPlugVDclType_Float3, vertices, sizeof(GpuVertex),
                                         offsetof(GpuVertex, position1)};
            allStreams[streamCount++] = {EPlugVDcl_Normal1, EPlugVDclType_Float3, vertices, sizeof(GpuVertex),
                                         offsetof(GpuVertex, normal1)};
        }
        if (retainedPrelit) {
            allStreams[2] = {EPlugVDcl_Color0, EPlugVDclType_ColorD3D, gpu_->Handle(geometry_.worldVertexPrelightBuffer),
                             4u, geometry_.worldVertexPrelightOffsets[instanceIndex]};
            allStreams[streamCount++] = {EPlugVDcl_Color1, mesh.packedColor ? EPlugVDclType_ColorD3D : EPlugVDclType_Float4,
                                         vertices, sizeof(GpuVertex), offsetof(GpuVertex, color)};
        }
        // Materials with bound layers take every builtin from the draw's state.
        const bool genericBindings = !retainedLayers.empty();
        // A shadow receiver draws the shader's receiver variant, which reads
        // the deferred shadow mask (CWorldShaderShadowCache context 3).
        const auto &shadowVariant = unlitInstead ? unlitPasses[1] : materials_.authoredWorldShadow[instance.materialIndex];
        const auto &ownShadowVariant = unlitInstead ? unlitPasses[2]
                : materials_.authoredWorldOwnShadowPass[instance.materialIndex];
        const bool ownShadowMaterial = materials_.authoredWorldOwnShadow[instance.materialIndex];
        // A mood lit by a light-map pack in its RGB context (Sunset, Night)
        // takes the permutations without the shadow stage: the light map
        // holds the shadows.
        const bool rgbLightMapContext = mood_.vehicleRgbLightFromMap &&
                !mood_.ambientSettings.lightMapPackPath.empty();
        // A visual of the distance-sorted blended queue (+424) is not in the
        // depth pre-pass, so the image-space mask holds the surface behind
        // it: the game draws it with the receiver on a map of its own.
        const NativeWorldRenderState *delayedBinding = NativeWorldBinding(instance);
        const bool distanceQueued = delayedBinding != nullptr &&
                delayedBinding->delayedBuffer == NativeWorldMainDelayedBuffer::Distance424;
        const bool receiverVariant = genericBindings && shadowVariant && frame.pass.mainSceneColor &&
                !rgbLightMapContext && !distanceQueued &&
                !ownShadowMaterial && instanceReceivesShadows && deferred_.maskReady &&
                deferred_.shadowTextures[0] != 0u;
        // The receivers on a map of their own (the shader's keeper keeps no
        // shared mask, every receiver in a capture, and every receiver on a
        // mood without the image-space mask, lit by a light-map pack): the
        // base cascade.
        const bool ownReceiver = genericBindings && ownShadowVariant && instanceReceivesShadows && !rgbLightMapContext &&
                (ownShadowMaterial || !frame.pass.mainSceneColor || distanceQueued ||
                 (!deferred_.maskReady)) &&
                shadow_.depthTextures[0] != 0u;
        // (A headlight's receiver: the projector copy of the variant it draws.)
        const std::size_t variantIndex = receiverVariant ? 1u : ownReceiver ? 2u : 0u;
        const std::shared_ptr<AuthoredWorldPass> &activePass =
                projector != nullptr && projectorPasses[variantIndex] ? projectorPasses[variantIndex]
                : receiverVariant ? shadowVariant : ownReceiver ? ownShadowVariant : retained;
        // An animated mesh (the flags' sub-visuals): its current frame's
        // vertices, tweened toward the next (POSITION1) by constant 136.
        const auto [frameVertex, frameWeight] = MeshDrawFrame(mesh, instance.materialIndex, true,
                                                              frame.times.subVisualTimeSeconds);
        // (Kept draws: none of a headlight's receiver or an animated mesh; a
        // mask receiver's inputs add the mask, an own-map receiver's its map.)
        if (GameSlotRecorder *recorder = GameSlotRecording()) {
            // (A tweened mesh's: its frame's first vertex and weight made
            // again each frame; not of a sprite's positions.)
            const bool tween = MeshTweens(mesh, instance.materialIndex);
            if (projector != nullptr || !genericBindings || (tween && spritePositions.buffer != VK_NULL_HANDLE)) {
                recorder->uncacheable = true;
                recorder->reasons |= (projector != nullptr ? 1u : 0u) | (tween ? 4u : 0u);
            }
            recorder->tween = tween;
            recorder->tweenVertex = frameVertex;
            recorder->complete = receiverVariant ? 1u : ownReceiver ? 2u : 0u;
            if (receiverVariant) {
                const auto &mask = gpu_->ImageOf(deferred_.shadowTextures[0]);
                recorder->maskSize = {mask.Width(), mask.Height()};
            }
        }
        NativeWorldFixedState fixedState;
        // The packed object this draws, if any (set below; its light-map
        // coordinates come pre-placed).
        PackedDrawGroups::Group *packedGroup = nullptr;
        // The inputs the built-ins read, made on the first request that
        // needs them (`withoutLights`: those of the built-ins that follow the
        // camera and the time, which read no light: see GameBuiltinFast).
        std::optional<NativeWorldShaderInputs> fullInputs, fastInputs;
        std::optional<NativeWorldShaderConstants> fastProducer;
        const auto completeInputs = [&](NativeWorldShaderInputs &made) {
            if (frameVertex != 0 || frameWeight != 0.0f)
                made.subVisualWeight = static_cast<std::uint8_t>(std::lround(std::clamp(frameWeight, 0.0f, 1.0f) * 255.0f));
            if (receiverVariant) {
                const auto &mask = gpu_->ImageOf(deferred_.shadowTextures[0]);
                made.shadows[0] = NativeWorldShaderInputs::Shadow{0x8000u, {}};
                made.keeperFlags |= 0x400000u;
                made.renderTargetSize = std::array<std::uint32_t, 2>{mask.Width(), mask.Height()};
            }
            if (ownReceiver) made.shadows[0] = NativeWorldShaderInputs::Shadow{0u, {}};
            if (packedGroup != nullptr && packedGroup->lightUvOffset != std::numeric_limits<std::size_t>::max() &&
                    hasPreLightMapping)
                made.lightGen = std::array<float, 8>{1.0f, 0.0f, 0.0f, 0.0f, 0.0f, -1.0f, 0.0f, 1.0f};
        };
        const auto inputsFor = [&]() -> NativeWorldShaderInputs & {
            if (!fullInputs) {
                fullInputs.emplace(genericBindings ? nativeDrawInputs() : NativeWorldShaderInputs{});
                if (genericBindings) {
                    SetFixedState(fixedState);
                    fullInputs->fixedState = &fixedState;
                }
                completeInputs(*fullInputs);
            }
            return *fullInputs;
        };
        const auto fastValue = [&](const NativeAuthoredValueRequest &request, NativeAuthoredWords *words,
                                   std::size_t count) {
            if (!fastProducer) {
                fastInputs.emplace(GameDrawInputs(setup, frame, true));
                completeInputs(*fastInputs);
                fastProducer.emplace(*fastInputs);
            }
            return (*fastProducer)(request, words, count);
        };
        // The built-ins of this pass and object that do not change from
        // frame to frame, kept from its first draw.
        // (Not of an object that moves: those read its pose, as the light's
        // direction in it.)
        GameStaticValues *staticValues = instanceIndex < gameStaticValues_.size() && genericBindings &&
                        !instance.funcTreeAnimation && !instance.dynamicVehicle && !instance.dynamicCloud
                ? &gameStaticValues_[instanceIndex] : nullptr;
        // GbxVisualPw01Shadow0 of an own-map receiver: visual to the base
        // cascade's [0, 1] map coordinates (rows as the camera's).
        const auto ownShadowRows = [&] { return OwnShadowRows(cloudWorld); };
        // The car's own constants: GbxVPositionTo01LightFromMap (0xbf), the
        // LightFromMap scales (0xc3, 0xc4), the hemisphere's basis and atlas
        // rect (0xa8, 0xa9) and the dirt (0xc5, 0xc6).
        const auto VehicleConstant = [&](const NativeAuthoredValueRequest &request, NativeAuthoredWords *words,
                                         std::size_t count) {
            const auto put = [&](std::size_t index, const std::array<float, 4> &value) {
                std::memcpy(&words[index], value.data(), sizeof(NativeAuthoredWords));
            };
            switch (request.definition) {
            case 191u: {
                if (count != 2u) return false;
                // Without the car's LightFromMap the rows are (0, 0, 0, 0.5).
                const auto rows = VehicleLightFromMapRows(frame);
                if (!rows) {
                    if (CACHED_GETENV("FOREVERVIEWER_TRACE_AUTHORED_SHADERS") != nullptr)
                        std::fprintf(stderr, "vehicle-light-from-map none\n");
                    put(0, {0, 0, 0, 0.5f});
                    put(1, {0, 0, 0, 0.5f});
                    return true;
                }
                const glm::vec4 u = (*rows)[0], v = (*rows)[1];
                glm::mat4 visualToWorld(1.0f);
                for (int row = 0; row < 3; ++row) {
                    for (int column = 0; column < 3; ++column) visualToWorld[column][row] = cloudWorld[row * 3 + column];
                    visualToWorld[3][row] = cloudWorld[9 + row];
                }
                const glm::vec4 uVisual = u * visualToWorld, vVisual = v * visualToWorld;
                if (CACHED_GETENV("FOREVERVIEWER_TRACE_AUTHORED_SHADERS") != nullptr) {
                    const glm::vec4 center(frame.vehicle.hemiPosition, 1.0f);
                    std::fprintf(stderr, "vehicle-light-from-map center-uv=%g,%g grid=%u\n",
                            glm::dot(u, center), glm::dot(v, center), frame.lightFromMapAtlasGrid);
                }
                put(0, {uVisual.x, uVisual.y, uVisual.z, uVisual.w});
                put(1, {vVisual.x, vVisual.y, vVisual.z, vVisual.w});
                return true;
            }
            case 195u:
                if (count != 1u) return false;
                put(0, {mood_.vehicleLightFromMapRgbScaleTrans[0], mood_.vehicleLightFromMapRgbScaleTrans[1], 0, 1});
                return true;
            case 196u:
                if (count != 1u) return false;
                put(0, {mood_.vehicleLightFromMapAdMapping[0], mood_.vehicleLightFromMapAdMapping[1],
                        mood_.vehicleLightFromMapAdMapping[2], mood_.vehicleLightFromMapAdMapping[3]});
                return true;
            case 168u:
                // mul(row, GbxHemiWorldToEye): register j holds output j's weights.
                if (count != 3u) return false;
                for (int j = 0; j < 3; ++j)
                    put(static_cast<std::size_t>(j), {hemi_.worldToEye[0][j], hemi_.worldToEye[1][j],
                                                      hemi_.worldToEye[2][j], 0});
                return true;
            case 169u:
                // The local car's cell is the atlas' lower-left quarter
                // (0.5, 0.5, 0.5, 0); this target's rows run bottom up.
                if (count != 1u) return false;
                put(0, {0.5f, -0.5f, 0.5f, 0.0f});
                return true;
            case 197u:
            case 198u:
                if (count != 1u) return false;
                put(0, {frame.state.car.dirtIntensity, 0, 0, 1});
                return true;
            default: return false;
            }
        };
        if (instance.dynamicVehicle && CACHED_GETENV("FOREVERVIEWER_TRACE_VEHICLE_STREAMS") != nullptr) {
            std::uint32_t maxIndex = 0u;
            for (const auto index : sourceMesh.indices) maxIndex = std::max(maxIndex, index);
            std::fprintf(stderr, "vehicle-streams vehicle=%u material=%u coords=%d streams=%zu vertices=%zu indices=%zu/%u max=%u prelit=%d\n",
                    instance.dynamicVehicleIndex, instance.materialIndex, visualCoordinates, streamCount,
                    sourceMesh.vertices.size(), sourceMesh.indices.size(), mesh.indexCount, maxIndex, retainedPrelit ? 1 : 0);
        }
        // A packed object draws whole, as the game draws its merged visual:
        // the members' vertices from the merged buffers, the packed streams
        // from its first member on.
        if (spritePositions.buffer == VK_NULL_HANDLE && frameVertex == 0 && instanceIndex < packedDraws_.instanceGroup.size() &&
                packedDraws_.instanceGroup[instanceIndex] >= 0) {
            const auto &candidate = packedDraws_.groups[static_cast<std::size_t>(packedDraws_.instanceGroup[instanceIndex])];
            if (!retainedPrelit || (candidate.prelightOffset != std::numeric_limits<std::size_t>::max() &&
                                    packedDraws_.prelightBuffer != 0u)) {
                bool skip = false;
                packedGroup = ClaimPackedGroup(instanceIndex, visualCoordinates, &skip);
                if (skip) return true;  // (another member draws it)
            }
        if (packedGroup != nullptr)
            if (GameSlotRecorder *recorder = GameSlotRecording(); recorder != nullptr)
                recorder->pose.packedWhole = true;
        }
        if (packedGroup != nullptr) {
            const VkBuffer merged = gpu_->Handle(packedDraws_.vertexBuffer);
            const std::size_t firstPacked = worldPacked_.positionOffsets[packedGroup->members.front()] * 3u * sizeof(float);
            const VkBuffer packedBuffers[4]{
                    gpu_->Handle(worldPacked_.positionBuffer),
                    worldPacked_.normalBuffer != 0u ? gpu_->Handle(worldPacked_.normalBuffer) : VK_NULL_HANDLE,
                    worldPacked_.tangentBuffer != 0u ? gpu_->Handle(worldPacked_.tangentBuffer) : VK_NULL_HANDLE,
                    worldPacked_.binormalBuffer != 0u ? gpu_->Handle(worldPacked_.binormalBuffer) : VK_NULL_HANDLE};
            const VkBuffer prelight = geometry_.worldVertexPrelightBuffer != 0u
                    ? gpu_->Handle(geometry_.worldVertexPrelightBuffer) : VK_NULL_HANDLE;
            for (std::size_t index = 0u; index < streamCount; ++index) {
                auto &stream = allStreams[index];
                if (stream.buffer == vertices) {
                    stream.buffer = merged;
                    stream.offset += static_cast<std::size_t>(packedGroup->firstVertex) * sizeof(GpuVertex);
                } else if (stream.buffer != VK_NULL_HANDLE &&
                           std::find(std::begin(packedBuffers), std::end(packedBuffers), stream.buffer) !=
                                   std::end(packedBuffers)) {
                    stream.offset = firstPacked;
                } else if (prelight != VK_NULL_HANDLE && stream.buffer == prelight) {
                    stream.buffer = gpu_->Handle(packedDraws_.prelightBuffer);
                    stream.offset = packedGroup->prelightOffset;
                }
            }
            if (packedGroup->lightUvOffset != std::numeric_limits<std::size_t>::max() && hasPreLightMapping) {
                const auto declaration = packedGroup->lightUvIndex == 0u ? EPlugVDcl_TexCoord0
                        : packedGroup->lightUvIndex == 1u ? EPlugVDcl_TexCoord1 : EPlugVDcl_TexCoord2;
                for (std::size_t index = 0u; index < streamCount; ++index) {
                    auto &stream = allStreams[index];
                    if (stream.declaration != declaration) continue;
                    stream = {declaration, EPlugVDclType_Float2, gpu_->Handle(packedDraws_.lightUvBuffer),
                              2u * sizeof(float), packedGroup->lightUvOffset};
                }
            }
        }
        // The pass being drawn (a shader of several passes draws each).
        const AuthoredWorldPass *drawingPass = activePass.get();
        AuthoredWorldPass::Draw draw;
        draw.batchable = setup.batchable;
        draw.streams = allStreams.data(); draw.streamCount = streamCount;
        draw.indices = gpu_->Handle(mesh.indexBuffer); draw.count = mesh.indexCount;
        if (spritePositions.buffer == VK_NULL_HANDLE) draw.vertexOffset = frameVertex;
        if (packedGroup != nullptr) {
            draw.indices = gpu_->Handle(packedDraws_.indexBuffer);
            draw.indexByteOffset = static_cast<std::size_t>(packedGroup->firstIndex) * sizeof(std::uint32_t);
            draw.count = packedGroup->indexCount;
            draw.vertexOffset = 0;
        }
        // Batched (or in record form), a shared mesh reads its indices from
        // the shared array (the same values: its streams stay its own), so
        // that draws of other meshes go in its run.
        if (draw.batchable && packedGroup == nullptr && mesh.shared &&
                geometry_.sharedIndexBuffer != 0u && spritePositions.buffer == VK_NULL_HANDLE) {
            draw.indices = gpu_->Handle(geometry_.sharedIndexBuffer);
            draw.indexByteOffset = static_cast<std::size_t>(mesh.sharedFirstIndex) * sizeof(std::uint32_t);
        }
        // Sprites drawn in the order their sort put them (back to front).
        if (authoredSprite && ds.Vertices().indexBuffer != VK_NULL_HANDLE &&
                ds.Vertices().indexType == VK_INDEX_TYPE_UINT32) {
            draw.indices = ds.Vertices().indexBuffer;
            draw.indexByteOffset = static_cast<std::size_t>(ds.Vertices().indexOffset);
        }
        draw.alphaTest = {static_cast<std::uint32_t>(alphaTest.compare + 2),
                static_cast<std::uint32_t>(std::lround(alphaTest.reference * 255.0f)), 0u};
        if (genericBindings) {
            draw.alphaTest.fog = nativeDrawFog;
            draw.alphaTest.fogColor = frame.fog.packedColor;
            draw.alphaTest.zeroAlpha = zeroOutputAlpha;
        }
        draw.alphaTest.clipPlane = authoredClipPlane();
        const auto gameValue = [&](const NativeAuthoredValueRequest &request, NativeAuthoredWords *words, std::size_t count) {
            // A vehicle's underground materials' parameters as the vehicle's
            // underground update sets them (CSceneVehicle 0x7caa22): the
            // projector's add 1 - blend, the ambient from the scene's ambient
            // light toward the program's own default over the blend.
            if (request.parameter && instance.dynamicVehicle && instance.vehicleEnvironment == 2u && count != 0u) {
                const float blend = vehicle_.underground[std::min<std::size_t>(instance.dynamicVehicleIndex, 1u)].blend;
                const auto word = [](float value) { std::uint32_t bits; std::memcpy(&bits, &value, 4); return bits; };
                const auto value = [&](std::size_t component) {
                    const NativeAuthoredWords &source = request.programDefault ? *request.programDefault : words[0];
                    float result; std::memcpy(&result, &source[component], 4); return result;
                };
                if (request.name == "ProjectorAdd") {
                    words[0] = {0u, 0u, 0u, word(1.0f - blend)};
                    return true;
                }
                if (request.name == "Ambient") {
                    const float open = mood_.ambientColor[0];
                    const float ambient = open + (value(0) - open) * blend;
                    words[0] = {word(ambient), word(ambient), word(ambient), word(1.0f)};
                    return true;
                }
            }
            // FOREVERVIEWER_TRACE_GAME_LOADS (diagnostic): the built-ins the
            // game's world draws load, by definition, per 200000 loads.
            static const bool traceLoads = CACHED_GETENV("FOREVERVIEWER_TRACE_GAME_LOADS") != nullptr;
            if (traceLoads && !request.parameter) {
                static std::array<std::atomic<std::uint32_t>, 256> loadCounts{};
                static std::atomic<std::uint32_t> loads{0};
                if (request.definition < loadCounts.size()) ++loadCounts[request.definition];
                if (++loads % 200000u == 0u) {
                    std::string line = "game-loads";
                    for (std::size_t d = 0; d < loadCounts.size(); ++d)
                        if (const auto n = loadCounts[d].exchange(0)) line += " " + std::to_string(d) + ":" + std::to_string(n);
                    std::fprintf(stderr, "%s\n", line.c_str());
                }
            }
            if (!genericBindings && request.definition == 0u && request.usage == 0u && count == 4u) {
                std::array<std::array<float, 4>, 4> rows;
                for (std::size_t row = 0; row < 4; ++row)
                    for (std::size_t column = 0; column < 4; ++column)
                        rows[row][column] = modelViewProjection[column][row];
                std::memcpy(words, rows.data(), sizeof rows);
                return true;
            }
            if (request.definition == 152u && count == 2u && cloudUv &&
                    (genericBindings ? drawingPass->ProjectsClouds(request.usage) : request.usage == 1u)) {
                const auto rows = NativeProjectedCloudUvRows(cloudWorld, *cloudUv);
                std::memcpy(words, rows.data(), sizeof rows);
                return true;
            }
            // The water captures' plane projections (the game's
            // GbxWorldPz01PlaneReflec / Refrac rows).
            if (genericBindings && instanceMaterial.water && count == 3u &&
                    (request.name == "WorldPz01PlaneReflec" || request.name == "WorldPz01PlaneRefrac")) {
                const auto &captures = frame.materialWaterCaptures[instance.materialIndex];
                const auto *capture = captures[request.name == "WorldPz01PlaneReflec" ? 0u : 1u];
                if (capture == nullptr) return false;
                std::memcpy(words, capture->coordinates.data(), 12u * sizeof(float));
                return true;
            }
            // A water material's RenderEnv capture, projected over the screen
            // (texgen 16 with the bitmap's own size and origin).
            if (genericBindings && instanceMaterial.water && count == 3u &&
                    (request.definition == 152u || request.definition == 153u || request.definition == 156u)) {
                for (const auto &bitmap : instanceMaterial.bitmaps) {
                    if (bitmap.samplerName != "RenderEnv" || !bitmap.generatedUv || !bitmap.shaderTextureApplyIndex ||
                            *bitmap.shaderTextureApplyIndex != request.usage ||
                            NativeShaderUvGenerateMode(*bitmap.generatedUv) != 16u ||
                            bitmap.fileGenIntegerParameters.size() < 2 ||
                            bitmap.fileGenIntegerParameters[0] == 0 || bitmap.fileGenIntegerParameters[1] == 0)
                        continue;
                    const auto visualProjection = NativeVisualTransform::Project(visualModelView,
                            NativeShaderProjection::ApplyDepth(instanceNativeProjection, projectionRequirements));
                    const auto rows = NativeScreenTextureProjection(visualProjection,
                            bitmap.fileGenIntegerParameters[0], bitmap.fileGenIntegerParameters[1],
                            1u, NativeBitmapOrigin(bitmap.archivedFlags54.value_or(0u), true),
                            bitmap.textureCoordinateTransform);
                    std::memcpy(words, rows.data(), sizeof rows);
                    return true;
                }
            }
            if (instance.dynamicVehicle && genericBindings && VehicleConstant(request, words, count)) return true;
            // The headlight's projector (PixelProjector): visual to its
            // projective [0, 1] coordinates (x, y, w rows), its position in
            // the visual with 1 / far^2, its colour.
            if (projector != nullptr && request.usage == 0u) {
                const HeadlightPass &light = *projector;
                // (The pose's rows, as NativeVisualWorldPose lays them.)
                glm::mat4 visualToWorld(1.0f);
                for (int column = 0; column < 3; ++column)
                    for (int row = 0; row < 3; ++row) visualToWorld[column][row] = cloudWorld[row * 3 + column];
                for (int row = 0; row < 3; ++row) visualToWorld[3][row] = cloudWorld[9 + row];
                if (request.name == "VisualPz01Projector" && count == 3u) {
                    const glm::mat4 rows = light.projection * visualToWorld;
                    std::array<std::array<float, 4>, 3> out;
                    for (int column = 0; column < 4; ++column) {
                        out[0][column] = rows[column][0];
                        out[1][column] = rows[column][1];
                        out[2][column] = rows[column][3];
                    }
                    std::memcpy(words, out.data(), sizeof out);
                    return true;
                }
                if (request.name == "ProjectorPos_wInvFarZ2" && count == 1u) {
                    const glm::vec4 position = glm::inverse(visualToWorld) * glm::vec4(glm::vec3(light.position), 1.0f);
                    const std::array<float, 4> out{position.x, position.y, position.z, light.position.w};
                    std::memcpy(words, out.data(), sizeof out);
                    return true;
                }
                if ((request.name == "ProjectorRgb" || request.name == "ProjectorBaseRgb") && count == 1u) {
                    const glm::vec3 &rgb = request.name == "ProjectorRgb" ? light.color : light.baseColor;
                    const std::array<float, 4> out{rgb.x, rgb.y, rgb.z, 1.0f};
                    std::memcpy(words, out.data(), sizeof out);
                    return true;
                }
            }
            // GbxVisualPz01LightOcc: the visual into the light occlusion map.
            if (instance.dynamicCloud && request.definition == 179u && count == 3u && frame.cloudLightOccWorldProjection) {
                const auto rows = NativeCloudLightOcc::ProjectionRows(cloudWorld, *frame.cloudLightOccWorldProjection);
                std::memcpy(words, rows.data(), sizeof rows);
                return true;
            }
            if (ownReceiver && request.definition == 118u && request.usage == 0u && count == 4u) {
                const auto rows = ownShadowRows();
                std::memcpy(words, rows.data(), sizeof rows);
                return true;
            }
            if (!genericBindings) return drawingPass->LoadUvConstants(request, words, count);
            // A built-in that does not change from frame to frame: kept from
            // this pass's first draw of the object; one that follows the camera
            // or the time: from the inputs without lights.
            const bool staticBuiltin = staticValues != nullptr && GameBuiltinStatic(request) && count <= 4u;
            const std::uint64_t staticKey = staticBuiltin ? GameStaticValues::Key(drawingPass, packedGroup != nullptr,
                                                                                 request) : 0u;
            if (staticBuiltin && staticValues->Find(staticKey, words, count)) return true;
            if (GameBuiltinFast(request)) {
                if (fastValue(request, words, count)) return true;
                if (GameSlotRecorder *recorder = GameSlotRecording()) {
                    recorder->uncacheable = true;
                    recorder->reasons |= 8u;
                }
            }
            if (drawingPass->LoadConstants(request, inputsFor(), words, count)) {
                if (staticBuiltin) staticValues->Store(staticKey, words, count);
                return true;
            }
            // The map's sampler constants (the cascade has no bitmap of the material's).
            if (ownReceiver && request.definition >= 158u && request.definition <= 162u) {
                NativeWorldShaderInputs sized = inputsFor();
                sized.samplers.assign(request.usage + 1u, NativeWorldShaderSampler{});
                sized.precedingSamplers = 0u;
                const auto &map = gpu_->ImageOf(shadow_.depthTextures[0]);
                sized.samplers[request.usage].deviceImageSize = std::array<std::uint32_t, 2>{map.Width(), map.Height()};
                return NativeWorldShaderConstants(sized)(request, words, count);
            }
            return false;
        };
        // FOREVERVIEWER_TRACE_GAME_VALUES=INSTANCE (diagnostic): the values the
        // instance's game-program draws load (name, usage, words).
        draw.value = [&](const NativeAuthoredValueRequest &request, NativeAuthoredWords *words, std::size_t count) {
            const bool loaded = gameValue(request, words, count);
            static const char *traceValues = CACHED_GETENV("FOREVERVIEWER_TRACE_GAME_VALUES");
            if (traceValues != nullptr && std::strtoull(traceValues, nullptr, 10) == instanceIndex) {
                std::string line = "game-value " + std::to_string(instanceIndex) + " " + std::string(request.name) +
                        " def=" + std::to_string(request.definition) + " usage=" + std::to_string(request.usage) +
                        (loaded ? "" : " (none)");
                const auto *values = reinterpret_cast<const float *>(words);
                for (std::size_t i = 0; loaded && i < count * 4u; ++i) line += (i % 4u ? "," : " ") + std::to_string(values[i]);
                std::fprintf(stderr, "%s\n", line.c_str());
            }
            return loaded;
        };
        const std::optional<vk::SamplerDesc> diffuseSampler = units.Sampler(0);
        draw.texture = [&](const NativeAuthoredSampler &sampler, CPlugBitmapAddress &address)
                -> std::optional<AuthoredShaderTextureBinding> {
            if (genericBindings) {
                const auto overridden = [&](const char *list) {
                    return list != nullptr && sampler.dimension == 1u &&
                            (";" + std::string(list) + ";").find(";" + sampler.name + ";") != std::string::npos;
                };
                if (overridden(CACHED_GETENV("FOREVERVIEWER_AUTHORED_WHITE")))
                    return AuthoredShaderTextureBinding{0u, WaterReflectionStandIn(0xffffffffu), std::nullopt};
                if (overridden(CACHED_GETENV("FOREVERVIEWER_AUTHORED_BLACK")))
                    return AuthoredShaderTextureBinding{0u, WaterReflectionStandIn(0xff000000u), std::nullopt};
                // (RenderEnv: the reflection capture another sampler name reads.)
                if (instanceMaterial.water &&
                        (sampler.name == "Reflect" || sampler.name == "Refrac" || sampler.name == "RenderEnv")) {
                    const auto &captures = frame.materialWaterCaptures[instance.materialIndex];
                    const auto *capture = captures[sampler.name == "Refrac" ? 1u : 0u];
                    if (capture == nullptr) return {};
                    return AuthoredShaderTextureBinding{0u, capture->standIn != 0u ? capture->standIn
                            : capture->target->nativeColor, std::nullopt};
                }
                if (sampler.name == "Projector" && projector != nullptr) {
                    vk::SamplerDesc clamp;
                    clamp.addressU = clamp.addressV = clamp.addressW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
                    return sceneTextures_.headlightTexture != 0u
                            ? std::optional<AuthoredShaderTextureBinding>(AuthoredShaderTextureBinding{
                                      0u, sceneTextures_.headlightTexture, clamp})
                            : std::nullopt;
                }
                if (sampler.name == "GbxShadow0") {
                    if (ownReceiver) {
                        // Common.PHlsl's BilinearDepthCmp reads the map's depths (DShadow_NeedCmp).
                        vk::SamplerDesc point;
                        point.minFilter = point.magFilter = VK_FILTER_NEAREST;
                        point.mipmaps = false;
                        point.addressU = point.addressV = point.addressW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
                        return AuthoredShaderTextureBinding{0u, shadow_.depthTextures[0], point};
                    }
                    return receiverVariant ? std::optional<AuthoredShaderTextureBinding>(AuthoredShaderTextureBinding{
                                    0u, deferred_.shadowTextures[0], gpu_->Sampling(deferred_.shadowTextures[0])})
                            : std::nullopt;
                }
                if (instance.dynamicVehicle && CACHED_GETENV("FOREVERVIEWER_TRACE_VEHICLE_STREAMS") != nullptr)
                    std::fprintf(stderr, "vehicle-sampler %s dimension=%u\n", sampler.name.c_str(), sampler.dimension);
                if (instance.dynamicVehicle) {
                    // The car's render targets (TexRender_Hemisphere,
                    // TexRender_LightFromMap) and the player's skin.
                    if (sampler.name == "HemiSpec")
                        return hemi_.specTexture != 0u ? std::optional<AuthoredShaderTextureBinding>(
                                AuthoredShaderTextureBinding{0u, hemi_.specTexture, std::nullopt}) : std::nullopt;
                    if (sampler.name == "LightFromMap") {
                        if (!frame.hasLightFromMap || lightFromMap_.colorTexture == 0u)
                            return AuthoredShaderTextureBinding{0u, WaterReflectionStandIn(0xffffffffu), std::nullopt};
                        // The sampler's MaxMipLevel reads the atlas cell's
                        // average level (NativeLightFromMapSamplerMinLod).
                        const auto &bitmaps = instanceMaterial.bitmaps;
                        const auto bitmap = std::find_if(bitmaps.begin(), bitmaps.end(),
                                [](const auto &candidate) { return candidate.samplerName == "LightFromMap"; });
                        vk::SamplerDesc lightFromMapSampler = gpu_->Sampling(lightFromMap_.colorTexture);
                        lightFromMapSampler.minLod = static_cast<float>(NativeLightFromMapSamplerMinLod(
                                bitmap != bitmaps.end() ? bitmap->archivedSamplerFlags : 0u,
                                !mood_.vehicleRgbLightFromMap,
                                VehicleLightFromMapAtlasSize / frame.lightFromMapAtlasGrid));
                        return AuthoredShaderTextureBinding{0u, lightFromMap_.colorTexture, lightFromMapSampler};
                    }
                    const std::uint32_t nativeSkin = instance.dynamicVehicleIndex == 1u
                            ? ghost_.vehicleSkinNativeTexture : sceneTextures_.vehicleSkinNativeTexture;
                    // (A crowd's capture keeps the material's own: its cars' skins are their own.)
                    if (sampler.name == "Diffuse_Gloss" && useVehicleSkin && nativeSkin != 0u && CrowdCapturing() == nullptr)
                        return AuthoredShaderTextureBinding{0u, nativeSkin, std::nullopt};
                }
                // The fences' camera render (CPlugBitmapRenderCamera): the VDep capture.
                {
                    const auto &bitmaps = instanceMaterial.bitmaps;
                    const auto bitmap = std::find_if(bitmaps.begin(), bitmaps.end(), [&](const auto &candidate) {
                        return candidate.samplerName == sampler.name;
                    });
                    if (bitmap != bitmaps.end() && bitmap->renderClassId != 0u &&
                            CACHED_GETENV("FOREVERVIEWER_TRACE_AUTHORED_SHADERS") != nullptr)
                        std::fprintf(stderr, "render-bitmap sampler=%s class=%08x vdep=%u\n", sampler.name.c_str(),
                                bitmap->renderClassId, static_cast<unsigned>(vdep_.colorTexture));
                    if (bitmap != bitmaps.end() && bitmap->renderClassId == TMNF_CLASS_CPlugBitmapRenderCamera)
                        return vdep_.colorTexture != 0u ? std::optional<AuthoredShaderTextureBinding>(
                                AuthoredShaderTextureBinding{0u, vdep_.colorTexture, std::nullopt}) : std::nullopt;
                }
                // The map's light map: its loaded image, else the baked one.
                // The clouds' light occlusion (CPlugBitmapRenderLightOcc).
                if (instance.dynamicCloud && (sampler.name == "Occlusion" || sampler.name.find("LightOcc") != std::string::npos))
                    return cloudLightOcc_.texture != 0u && frame.cloudLightOccWorldProjection
                            ? std::optional<AuthoredShaderTextureBinding>(AuthoredShaderTextureBinding{
                                      0u, cloudLightOcc_.texture, std::nullopt})
                            : std::nullopt;
                if (sampler.name == "PreLightGen")
                    return hasPreLightMapping ? std::optional<AuthoredShaderTextureBinding>(
                            AuthoredShaderTextureBinding{0u, HasTexture(textures.preLight)
                                    ? textures_[static_cast<std::size_t>(textures.preLight)].name : lightMap_.texture,
                                    std::nullopt}) : std::nullopt;
                static const bool traceClouds = std::getenv("FOREVERVIEWER_TRACE_SAMPLERS") != nullptr;
                if (traceClouds && sampler.name == "Clouds")
                    std::fprintf(stderr, "sampler-clouds material=%s cloudUv=%d projects=%d\n",
                                 instanceMaterial.sourcePath.c_str(), cloudUv ? 1 : 0,
                                 drawingPass->ProjectsClouds(sampler.slot) ? 1 : 0);
                if (sampler.name == "Clouds" && cloudUv) {
                    const std::uint32_t clouds = sceneTextures_.nativeCloudTexture;
                    return clouds != 0u ? std::optional<AuthoredShaderTextureBinding>(AuthoredShaderTextureBinding{
                                                  0u, clouds, std::nullopt})
                                        : std::nullopt;
                }
                auto &shader = drawingPass->Shader();
                static const bool traceSamplers = std::getenv("FOREVERVIEWER_TRACE_SAMPLERS") != nullptr;
                for (u32 layer = 0; layer < retainedLayers.size(); ++layer) {
                    if (shader.GetBitmapAdrToRenderFromId(layer) != &address) continue;
                    if (traceSamplers) {
                        const auto *bitmap = address.Bitmap();
                        std::fprintf(stderr, "sampler-layer %s layer=%u texture=%u bitmap=%s\n", sampler.name.c_str(), layer,
                                retainedLayers[layer].texture,
                                bitmap && bitmap->Image() ? "image" : bitmap ? "no-image" : "none");
                    }
                    if (retainedLayers[layer].texture == 0u) return {};
                    return AuthoredShaderTextureBinding{0u, retainedLayers[layer].texture, retainedLayers[layer].sampler};
                }
                if (traceSamplers) std::fprintf(stderr, "sampler-unbound %s\n", sampler.name.c_str());
                return {};
            }
            if (sampler.dimension != 1u) return {};
            // (A headlight's receiver among them: the projector image.)
            if (sampler.name == "Projector" && projector != nullptr) {
                vk::SamplerDesc clamp;
                clamp.addressU = clamp.addressV = clamp.addressW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
                return sceneTextures_.headlightTexture != 0u
                        ? std::optional<AuthoredShaderTextureBinding>(AuthoredShaderTextureBinding{
                                  0u, sceneTextures_.headlightTexture, clamp})
                        : std::nullopt;
            }
            if (sampler.name == "Diffuse") return AuthoredShaderTextureBinding{0u,
                    textures_[static_cast<std::size_t>(nativeDiffuseIndex)].name,
                    materials_.authoredTSelfI[instance.materialIndex]
                        ? materials_.authoredTSelfISamplers[instance.materialIndex][0] : diffuseSampler};
            if (sampler.name == "Clouds" && cloudUv && materials_.authoredTSelfI[instance.materialIndex])
                return AuthoredShaderTextureBinding{0u, sceneTextures_.nativeCloudTexture,
                        materials_.authoredTSelfISamplers[instance.materialIndex][1]};
            return {};
        };
        std::string diagnostic;
        units.Apply(ds, worldSamplerUnits_);
        const auto &extraPasses = materials_.authoredWorldExtraPasses[instance.materialIndex];
        // Each pass of a shader of several takes its own render state (as
        // the keeper's Undirty sets it per pass); the state is restored after.
        const vk::PipelineDesc keptPipeline = ds.Pipeline();
        const bool keptCull = ds.CullEnabled();
        const VkCullModeFlags keptCullFace = ds.CullFaceMode();
        const std::array<float, 3> keptDepthBias = ds.DepthBiasValues();
        const auto passState = [&](std::size_t passIndex) {
            NativeWorldRenderStateInput stateInput;
            stateInput.effectiveRequirementFlags = projectionRequirements;
            stateInput.shaderApplyField = materials_.effectiveShaderApplyFields[instance.materialIndex].value_or(
                    instanceMaterial.shaderApplyField);
            stateInput.provenOutputAlphaAvailable =
                    NativeWorldOutputAlphaAvailable(instanceMaterial, projectionRequirements).value_or(false);
            stateInput.passIndex = passIndex;
            stateInput.viewportShadowQuality = options_.particleViewportShadowQuality;
            stateInput.passRenderState = instanceMaterial.shaderPasses[passIndex].renderState;
            stateInput.passRenderStateAvailable = true;
            const auto state = NativeWorldAutomaticRenderState(stateInput);
            if (!state.IsSupported()) return false;
            // In NativeEGxBlendFactor order: destination colour (6, 7) before
            // destination alpha (8, 9).
            static constexpr std::array<VkBlendFactor, 11> factors{VK_BLEND_FACTOR_ZERO, VK_BLEND_FACTOR_ONE,
                    VK_BLEND_FACTOR_SRC_COLOR, VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR, VK_BLEND_FACTOR_SRC_ALPHA,
                    VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, VK_BLEND_FACTOR_DST_COLOR, VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR,
                    VK_BLEND_FACTOR_DST_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA, VK_BLEND_FACTOR_SRC_ALPHA_SATURATE};
            static constexpr std::array<VkBlendOp, 5> operations{VK_BLEND_OP_ADD, VK_BLEND_OP_SUBTRACT,
                    VK_BLEND_OP_REVERSE_SUBTRACT, VK_BLEND_OP_MIN, VK_BLEND_OP_MAX};
            if (state.depthBias.Enabled()) {
                ds.PolygonOffsetEnable(true);
                ds.PolygonOffsetValues(state.depthBias.slope, state.depthBias.constant * WorldDepthBiasUnitsScale());
            } else {
                ds.PolygonOffsetEnable(false);
            }
            ds.BlendEnable(state.blendingEnabled);
            ds.BlendEquation(operations[static_cast<std::size_t>(state.blendOperation)]);
            ds.BlendFunc(factors[static_cast<std::size_t>(state.sourceFactor)],
                         factors[static_cast<std::size_t>(state.destinationFactor)]);
            ds.DepthWrite(state.depthWrite == NativeWorldDepthWritePolicy::Enabled);
            ds.DepthCompare(state.depthCompare == NativeWorldDepthCompare::Less ? VK_COMPARE_OP_LESS
                            : state.depthCompare == NativeWorldDepthCompare::Always ? VK_COMPARE_OP_ALWAYS
                                                                                    : VK_COMPARE_OP_LESS_OR_EQUAL);
            if (NativeWorldDisablesFaceCulling(projectionRequirements, stateInput.passRenderState)) {
                ds.CullEnable(false);
            } else {
                ds.CullEnable(true);
                // The car's parts are wound the other way round from the
                // world's (their own draws cull the back faces): its glass,
                // drawn here, keeps its outer faces like the game's CW cull.
                const bool inverted = ((stateInput.passRenderState >> 8u) & 3u) == 1u;
                ds.CullFace(inverted != instance.dynamicVehicle ? VK_CULL_MODE_BACK_BIT : VK_CULL_MODE_FRONT_BIT);
            }
            // (The cars' glass into the flares' depth: FlareGlassDepth.)
            if (glassDepthOnly_) {
                ds.BlendEnable(false);
                ds.DepthWrite(true);
                ds.ColorMask(false, false, false, false);
            }
            draw.alphaTest.compare = state.alphaTestEnabled ? static_cast<std::uint32_t>(state.alpha.compare + 2) : 8u;
            draw.alphaTest.reference = static_cast<std::uint32_t>(std::lround(state.alpha.reference * 255.0f));
            // (FOREVERVIEWER_TRACE_GAME_VALUES: each pass's state too.)
            static const char *tracePasses = CACHED_GETENV("FOREVERVIEWER_TRACE_GAME_VALUES");
            if (tracePasses != nullptr && std::strtoull(tracePasses, nullptr, 10) == instanceIndex)
                std::fprintf(stderr, "game-pass %zu pass=%zu renderState=%08x blend=%d src=%u dst=%u op=%u zwrite=%d zcmp=%u "
                             "cull=%d face=%u apply=%08x receives=%d groups=%x/%x\n", instanceIndex, passIndex,
                             stateInput.passRenderState,
                             state.blendingEnabled ? 1 : 0, static_cast<unsigned>(state.sourceFactor),
                             static_cast<unsigned>(state.destinationFactor), static_cast<unsigned>(state.blendOperation),
                             state.depthWrite == NativeWorldDepthWritePolicy::Enabled ? 1 : 0,
                             static_cast<unsigned>(state.depthCompare), ds.CullEnabled() ? 1 : 0,
                             static_cast<unsigned>(ds.CullFaceMode()), stateInput.shaderApplyField,
                             setup.instanceReceivesShadows ? 1 : 0, instance.shadowReceiverGroupMask,
                             instanceMaterial.shaderShadowReceiverGroupMask);
            if (tracePasses != nullptr && std::strtoull(tracePasses, nullptr, 10) == instanceIndex && passIndex == 0u) {
                const auto rows = OwnShadowRows(setup.cloudWorld);
                std::fprintf(stderr, "game-pass %zu base-map rows %g,%g,%g,%g %g,%g,%g,%g %g,%g,%g,%g %g,%g,%g,%g\n",
                             instanceIndex, rows[0][0], rows[0][1], rows[0][2], rows[0][3], rows[1][0], rows[1][1],
                             rows[1][2], rows[1][3], rows[2][0], rows[2][1], rows[2][2], rows[2][3], rows[3][0],
                             rows[3][1], rows[3][2], rows[3][3]);
            }
            return true;
        };
        if (GameSlotRecorder *recorder = GameSlotRecording()) {
            // (Their layers' versions once brought to this time.)
            const auto timed = [&](const std::shared_ptr<AuthoredWorldPass> &pass) {
                if (!pass->TimeDriven()) return;
                if (!pass->UpdateUvFunctions(shaderFunctionAdapterTimeMs_, nullptr)) {
                    recorder->uncacheable = true;
                    recorder->reasons |= 16u;
                }
                recorder->timed.push_back({pass, pass->LayersVersion()});
            };
            timed(activePass);
            for (const auto &extra : extraPasses) timed(extra);
        }
        GameSlotRecorder *const slotRecorder = GameSlotRecording();
        if (slotRecorder != nullptr) slotRecorder->pass = activePass;
        // A crowd's capture: what this draw's pose-dependent built-ins are
        // made from (see crowd/crowd_capture.h).
        CrowdCapture *const crowdCapture = CrowdCapturing();
        const auto crowdClouds = [&](const AuthoredWorldPass &pass) {
            if (crowdCapture == nullptr) return;
            crowdCapture->pendingClouds.assign(16u, false);
            crowdCapture->pendingGenerations.assign(16u, 0xffu);
            crowdCapture->pendingHalves.assign(16u, false);
            for (std::uint32_t usage = 0u; usage < 16u; ++usage) {
                crowdCapture->pendingClouds[usage] = cloudUv.has_value() && pass.ProjectsClouds(usage);
                if (const auto generation = pass.UvGeneration(usage))
                    crowdCapture->pendingGenerations[usage] = static_cast<std::uint8_t>(*generation);
                crowdCapture->pendingHalves[usage] = pass.UvHalfTransform(usage);
            }
        };
        if (crowdCapture != nullptr) {
            NoteCrowdDraw(*crowdCapture, inputsFor(), setup, frame, receiverVariant, ownReceiver);
            crowdClouds(*activePass);
        }
        authoredDrawn = (extraPasses.empty() || passState(0u)) &&
                activePass->UpdateUvFunctions(shaderFunctionAdapterTimeMs_, &diagnostic) &&
                activePass->DrawElements(draw, &diagnostic);
        for (std::size_t extra = 0u; authoredDrawn && extra < extraPasses.size(); ++extra) {
            drawingPass = extraPasses[extra].get();
            if (slotRecorder != nullptr) slotRecorder->pass = extraPasses[extra];
            crowdClouds(*extraPasses[extra]);
            if (!passState(extra + 1u) || !extraPasses[extra]->UpdateUvFunctions(shaderFunctionAdapterTimeMs_, &diagnostic) ||
                    !extraPasses[extra]->DrawElements(draw, &diagnostic))
                std::fprintf(stderr, "World pass %zu of %s not drawn: %s\n", extra + 1u, instanceMaterial.sourcePath.c_str(),
                             diagnostic.c_str());
        }
        if (slotRecorder != nullptr) slotRecorder->pass.reset();
        if (!extraPasses.empty()) {
            ds.Pipeline() = keptPipeline;
            ds.CullFace(keptCullFace);
            ds.CullEnable(keptCull);
            ds.PolygonOffsetValues(keptDepthBias[2], keptDepthBias[0], keptDepthBias[1]);
        }
        // A sun shadow receiver whose shader takes no shadow (no receiver
        // variant: CWorldShaderShadowCache could not specialize it) draws one
        // more pass after its own, for the sun's volume (0x00972304 ->
        // 0x009b6890): the car's glass, the world's self-lit signs.
        if (authoredDrawn && (genericBindings || !instance.dynamicVehicle) && frame.pass.mainSceneColor &&
                instanceReceivesShadows && !rgbLightMapContext && !shadowVariant && !ownShadowVariant &&
                !ownShadowMaterial && shadow_.depthTextures[0] != 0u)
            DrawShadowlessReceiverPass(ds, instance, frame, cloudWorld);

        if (CACHED_GETENV("FOREVERVIEWER_TRACE_AUTHORED_SHADERS") != nullptr)
            std::fprintf(stderr, "authored-world-draw instance=%zu material=%u drawn=%d receiver=%d own=%d mask=%d diagnostic=%s\n",
                    instanceIndex, instance.materialIndex, authoredDrawn, receiverVariant ? 1 : 0, ownReceiver ? 1 : 0,
                    deferred_.maskReady ? 1 : 0, diagnostic.c_str());
    }
    if (trace != nullptr) *trace = {retained != nullptr, retainedPrelightReady, retainedShadowReady};
    return authoredDrawn;
}
#endif

}  // namespace foreverviewer
