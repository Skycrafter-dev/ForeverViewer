#include "app/viewer/draw/material_helpers.h"
#include "app/viewer/draw/render_targets.h"
#include "app/viewer/draw_profile.h"
#include "app/viewer/frame/frame_scheduler.h"
#include "app/viewer/frame/instance_poses.h"
#include "app/viewer/frame/instance_table.h"
#include "app/viewer/frame/instance_visibility.h"
#include "app/viewer/frame/mip_selection.h"
#include "app/viewer/native_cloud_visibility.h"
#include "app/viewer/native_directional_shadow.h"
#include "app/viewer/native_packed_geometry.h"
#include "app/viewer/native_shadow_caster_scene.h"
#include "app/viewer/native_visual_projection.h"
#include "app/viewer/native_world_sprite.h"
#include "app/viewer/passes/off_scene.h"
#include "app/viewer/renderer_internals.h"
#include "app/viewer/renderer_mesh.h"
#include "app/viewer/renderer_shared.h"
#include "app/viewer/renderer_vehicle_shadows.h"
#include "app/viewer/renderer_water_capture.h"
#include "app/viewer/shadows/shadow_cascades.h"
#include "app/viewer/shadows/shadow_caster_record.h"
#include "app/viewer/world_light_binding.h"
#include "engine/rendering/native_sprite_geometry.h"

#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <limits>
#include <utility>

namespace foreverviewer {

namespace sandbox = forevervalidator::experimental;

// Draws the directional shadow cascades: selects each cascade's casters
// (static and dynamic, with the base map's kept selections) and records
// them into its shadow map.
void Renderer::RecordShadowCascades(vk::DrawState &ds, DrawProfile *const profile, const OffSceneFrame &frame) {

    ds.UseProgram(shadowProgram_.get());
    // Shadow_RenderCaster uses strict LESS for directional cascades.
    // Its clockwise native cull mode becomes FRONT after caster Y conversion.
    ds.CullFace(VK_CULL_MODE_FRONT_BIT);
    ds.DepthCompare(VK_COMPARE_OP_LESS);
    // Native enables depth clipping independently of Vulkan's depth clamp.
    // GL_DEPTH_CLAMP would remove the near/far clipping planes instead.
    ds.DepthClamp(false);
    // Native D16 raster state keeps the constant depth bias and uses the
    // directional group's collection-specific slope setting.
    const auto nativeShadowBiasUnits = NativeDirectionalShadowD16BiasUnits(frame.vendorId);
    ds.PolygonOffsetEnable(true);
    ds.PolygonOffsetValues(directionalShadowBias_.slope, nativeShadowBiasUnits.value_or(0.32768f));
    const bool pssmSkipsOutside = NativeDirectionalShadowPssmSkipsOutside(
            scene_->collectionShadowReceiverMode);
    const std::vector<std::uint8_t> &outsideShadowSources = worldOutsideOnlySources_;
    const bool pssmHasNativeState = worldPlaneCullScene_ && worldPlaneCullScene_->shadowCasterStates;
    const bool pssmUsesStaticTrees = !pssmHasNativeState ||
            (*worldPlaneCullScene_->shadowCasterStates)[pssmSkipsOutside ? 1u : 0u] == 1u;
    const bool disableShadowCulling =
            CACHED_GETENV("FOREVERVIEWER_NO_SHADOW_CULLING") != nullptr;
    const bool shadowStaticCacheEnabled =
            CACHED_GETENV("FOREVERVIEWER_NO_SHADOW_CACHE") == nullptr;
    using ShadowCaster = ShadowCasterRecord;
    std::vector<ShadowCaster> shadowCasters;
    // The base cascade's static casters, in the base built list.
    std::vector<const ShadowCaster *> staticShadowCasters;
    if (!shadowCasterCandidatesReady_) {
        shadowCasterCandidates_.clear();
        for (const sandbox::PhysicsSandboxRenderInstance &instance :
             scene_->instances) {
            if (!CastsWhileShown(instance) || !instance.castsShadows ||
                instance.meshIndex >= meshes_.size() ||
                instance.materialIndex >= scene_->materials.size() ||
                !CastsInShadowPass(
                        scene_->materials[instance.materialIndex]) ||
                NativeShadowShaderUnconditionallyRejected(instance.shaderVisibleId) ||
                !NativeShadowMaterialCasts(
                        scene_->materials[instance.materialIndex].shaderFlags) ||
                materialShadowShaders_[instance.materialIndex].kind == NativeShadowShaderKind::Rejected) {
                continue;
            }
            shadowCasterCandidates_.push_back(static_cast<std::uint32_t>(
                    &instance - scene_->instances.data()));
        }
        shadowCasterCandidatesReady_ = true;
    }
    // The PSSM cascades share one light view. Results that depend only on
    // that view are computed once per frame and reused: same inputs, same
    // arithmetic, same values.
    if (++shadowKeptStamp_ == 0u) {
        std::fill(shadowKeptStamps_.begin(), shadowKeptStamps_.end(), 0u);
        shadowKeptStamp_ = 1u;
    }
    if (++shadowSharedStamp_ == 0u) {
        std::fill(shadowSharedLocationStamps_.begin(), shadowSharedLocationStamps_.end(), 0u);
        std::fill(shadowSharedLeafStamps_.begin(), shadowSharedLeafStamps_.end(), 0u);
        shadowSharedStamp_ = 1u;
    }
    shadowSharedLocations_.resize(scene_->instances.size());
    shadowSharedLeafBoxes_.resize(scene_->instances.size());
    shadowSharedLocationStamps_.resize(scene_->instances.size(), 0u);
    shadowSharedLeafStamps_.resize(scene_->instances.size(), 0u);
    std::array<bool, ShadowCascadeCount> cascadeSharesPssmView{};
    for (std::size_t cascade = 1u; cascade < ShadowCascadeCount; ++cascade) {
        cascadeSharesPssmView[cascade] = std::memcmp(frame.shadows.views[cascade].data(), frame.shadows.pssmView.data(),
                                                     sizeof frame.shadows.pssmView) == 0;
    }
    const auto sharesPssmView = [&](std::size_t cascade) { return cascadeSharesPssmView[cascade]; };
    std::vector<std::optional<NativeCloudVisibility::Box>> sharedBranchBoxes(
            scene_->highMipBranches.size());
    // Whether a world box lies so far outside an orthographic cascade's
    // volume, on one of its axes, that NativeCloudVisibility::Intersects
    // would reject it whatever its float rounding: the box through the
    // cascade's view, its extents widened by the rotation's magnitudes,
    // must clear the volume by a margin far beyond that rounding.
    const auto clearlyOutsideShadowVolume = [&](const std::array<double, 6> &world, std::size_t cascade) {
        const NativeWorldFrustum &frustum = frame.shadows.frusta[cascade];
        if (!frustum.orthographic) return false;
        const auto &view = frame.shadows.views[cascade];
        const auto &volume = frustum.values;
        for (std::size_t axis = 0u; axis < 3u; ++axis) {
            const double center = view[axis * 3u] * world[0] + view[axis * 3u + 1u] * world[1] +
                    view[axis * 3u + 2u] * world[2] + view[9u + axis];
            const double half = std::abs(view[axis * 3u]) * world[3] + std::abs(view[axis * 3u + 1u]) * world[4] +
                    std::abs(view[axis * 3u + 2u]) * world[5];
            const double distance = std::abs(center - volume[axis]);
            const double extent = half + volume[axis + 3u];
            const double margin = 0.05 + 1e-5 * (std::abs(center) + half + std::abs(volume[axis]) +
                                                 std::abs(volume[axis + 3u]));
            if (distance - extent > margin) return true;
        }
        return false;
    };
    // Shadow program state as last set in this pass, so draws skip setting
    // the same values again.
    struct ShadowDrawState {
        std::optional<bool> cullDisabled;
        std::optional<std::int32_t> alphaCompare;
        std::optional<float> alphaReference;
        std::optional<vk::TextureId> texture;
        std::optional<std::optional<vk::SamplerDesc>> sampler;
        bool opaqueProgram = false;
        bool spriteProgram = false;
    } shadowGl;
    const auto sameFloat = [](const std::optional<float> &known, float value) {
        return known && std::memcmp(&*known, &value, sizeof value) == 0;
    };
    // A caster's draw inputs computed before it draws: the matrix its
    // program reads (the model, or the whole raster projection for
    // retained and sprite casters) and a prepared sprite's height and
    // width axes, from which the shadow programs expand its quads (see
    // ShadowVertexShader).
    struct PreparedShadowCaster {
        glm::mat4 matrix{1.0f};
        std::array<float, 6> spriteAxes{};
    };
    // Everything drawing a caster computes but draw state. A list's casters
    // are distinct instances and touch only their own instances' cached
    // locations and rasters, so they prepare in parallel.
    const auto prepareShadowCaster = [&](const ShadowCaster &caster, std::size_t cascade,
                                         std::int32_t shadowSize, bool nativePackedShadowPass,
                                         PreparedShadowCaster &prepared) {
        const sandbox::PhysicsSandboxRenderInstance &instance = *caster.instance;
        const auto shadowInstanceIndex = static_cast<std::size_t>(&instance - scene_->instances.data());
        const bool preparedShadowSprite = caster.sprite;
        const auto shadowSourceShaderFlags = caster.sourceShaderFlags;
        // The base cascade's raster matrices depend only on the caster and
        // the base light volume, which holds still while the vehicle stays
        // inside the static casters' box: they are kept across frames.
        const bool baseRasterKept = cascade == 0u && caster.retained && !caster.sprite;
        const bool baseRasterKnown = baseRasterKept &&
                shadowBaseRasterStamps_[shadowInstanceIndex] == shadowBaseRasterStamp_;
        std::optional<NativeWorldVisualLocation> retainedShadowLocation;
        if (caster.retained && !baseRasterKnown) {
            NativeWorldObjectVisual retainedVisual;
            if (caster.physicalSource == nullptr &&
                !(sharesPssmView(cascade) &&
                  shadowSharedLocationStamps_[shadowInstanceIndex] == shadowSharedStamp_)) {
                const auto &retainedPose = nativePackedShadowPass
                        ? instance.highMipVisualPose : instance.corpusVisualPose;
                retainedVisual.world = NativeVisualWorldPose(ToMatrix(retainedPose->parentTransform));
                for (const auto &local : retainedPose->localTransforms) {
                    retainedVisual.localTransforms.push_back(NativeVisualWorldPose(ToMatrix(local)));
                }
            }
            // CreateVolumes (009b21f0) sets bit 3 for the nonzero shadow
            // formats. This directional pass uses that extra-bias path.
            const NativeShadowCasterLight light{8u, false,
                    {{-sunDirection_[0], -sunDirection_[1], -sunDirection_[2]}},
                    directionalShadowBias_.extra};
            const bool shared = sharesPssmView(cascade);
            if (shared && shadowSharedLocationStamps_[shadowInstanceIndex] == shadowSharedStamp_) {
                retainedShadowLocation = shadowSharedLocations_[shadowInstanceIndex];
            } else {
                retainedShadowLocation = BuildNativeShadowCasterSceneLocation(
                        caster.physicalSource != nullptr ? caster.physicalSource->visual : retainedVisual,
                        frame.shadows.views[cascade], shadowSourceShaderFlags, light);
                if (shared && retainedShadowLocation) {
                    shadowSharedLocations_[shadowInstanceIndex] = *retainedShadowLocation;
                    shadowSharedLocationStamps_[shadowInstanceIndex] = shadowSharedStamp_;
                }
            }
        }
        // Retained and sprite casters project through uSpriteProjection;
        // the shader reads uModel only for the others.
        if (!caster.retained && !preparedShadowSprite) {
            prepared.matrix = NativeDirectionalShadowCasterModel(
                    frame.poses.Model(instance), glm::make_vec3(sunDirection_),
                    shadowSourceShaderFlags, directionalShadowBias_.extra);
        }
        if (caster.retained && !preparedShadowSprite) {
            if (!baseRasterKnown) {
                const auto clip = NativeVisualTransform::Project(retainedShadowLocation->modelView,
                                                                 frame.shadows.projections[cascade]);
                prepared.matrix = NativeDirectionalShadowRasterProjection(
                        glm::transpose(glm::make_mat4(clip.data())), static_cast<float>(shadowSize));
                if (baseRasterKept) {
                    std::memcpy(shadowBaseRasters_[shadowInstanceIndex].data(),
                                glm::value_ptr(prepared.matrix), sizeof(float) * 16u);
                    shadowBaseRasterStamps_[shadowInstanceIndex] = shadowBaseRasterStamp_;
                }
            } else {
                prepared.matrix = glm::make_mat4(shadowBaseRasters_[shadowInstanceIndex].data());
            }
        }
        if (preparedShadowSprite) {
            // RenderStaticTrees retains the camera stack before preparing
            // each sprite. Neither the main-camera quad nor a collapsed
            // projection * world product represents this caster geometry.
            auto modelView = frame.poses.ModelView(instance, frame.poses.Model(instance), frame.shadows.views[cascade]);
            if (retainedShadowLocation) {
                modelView = retainedShadowLocation->modelView;
            } else if (instance.highMipVisualPose) {
                const auto &pose = *instance.highMipVisualPose;
                modelView = NativeVisualTransform::Compose(
                        NativeVisualWorldPose(ToMatrix(pose.parentTransform)), frame.shadows.views[cascade]);
                for (const auto &local : pose.localTransforms) {
                    modelView = NativeVisualTransform::Compose(NativeVisualWorldPose(ToMatrix(local)), modelView);
                }
            }
            const auto axes = NativeSpriteGeometry::Initialize(modelView, 1u, 1u);
            prepared.spriteAxes = {axes.height[0], axes.height[1], axes.height[2],
                                   axes.width[0], axes.width[1], axes.width[2]};
            const auto clip = NativeVisualTransform::Project(modelView, frame.shadows.projections[cascade]);
            prepared.matrix = NativeDirectionalShadowRasterProjection(
                    glm::transpose(glm::make_mat4(clip.data())), static_cast<float>(shadowSize));
        }
    };
    // A caster's alpha test and the texture and sampler it samples.
    struct ShadowCasterMaterial {
        NativeAlphaState alpha;
        vk::TextureId texture = 0u;
        std::optional<vk::SamplerDesc> sampler;
        std::int32_t nativeDxtRows = false;
    };
    const auto shadowCasterMaterial = [&](const ShadowCaster &caster) {
        const sandbox::PhysicsSandboxRenderInstance &instance = *caster.instance;
        const auto &material = scene_->materials[instance.materialIndex];
        const auto shadowShader = materialShadowShaders_[instance.materialIndex];
        const std::int32_t textureIndex =
                shadowShader.kind == NativeShadowShaderKind::Alpha
                ? materialShadowTextureIndices_[instance.materialIndex]
                : instance.materialIndex < materialTextureIndices_.size()
                ? materialTextureIndices_[instance.materialIndex] : -1;
        const bool hasTexture = textureIndex >= 0 &&
                static_cast<std::size_t>(textureIndex) < textures_.size();
        ShadowCasterMaterial result;
        result.alpha =
                shadowShader.kind == NativeShadowShaderKind::Opaque ? NativeAlphaState{} :
                shadowShader.kind == NativeShadowShaderKind::Alpha
                ? NativeForcedShadowAlphaTest(*materialEffectiveShaderApplyFields_[instance.materialIndex],
                                             material.shaderApplyField2)
                : NativeShadowAlphaTest(material, hasTexture);
        result.nativeDxtRows = shadowShader.kind == NativeShadowShaderKind::Alpha &&
                hasTexture && textures_[textureIndex].nativeDxtRows;
        if (result.alpha.compare != 6) {
            result.texture = textures_[textureIndex].name;
            if (shadowShader.kind == NativeShadowShaderKind::Alpha) {
                result.sampler = materialShadowSamplers_[instance.materialIndex];
            }
        }
        return result;
    };
    // Sets a caster's culling, alpha test and texture.
    const auto applyShadowCasterState = [&](vk::DrawState &ds, ShadowDrawState &shadowGl, const ShadowCaster &caster,
                                            const ShadowCasterMaterial &casterMaterial) {
        if (shadowGl.cullDisabled != caster.cullDisabled) {
            ds.CullEnable(!caster.cullDisabled);
            shadowGl.cullDisabled = caster.cullDisabled;
        }
        const NativeAlphaState &alpha = casterMaterial.alpha;
        if (!shadowGl.opaqueProgram && shadowGl.alphaCompare != alpha.compare) {
            ds.Set(shadowAlphaCompareSlot_, alpha.compare);
            shadowGl.alphaCompare = alpha.compare;
        }
        if (!shadowGl.opaqueProgram && !sameFloat(shadowGl.alphaReference, alpha.reference)) {
            ds.Set(shadowAlphaReferenceSlot_, alpha.reference);
            shadowGl.alphaReference = alpha.reference;
        }
        const auto sameSampler = [](const std::optional<vk::SamplerDesc> &left,
                                    const std::optional<vk::SamplerDesc> &right) {
            return left.has_value() == right.has_value() && (!left || *left == *right);
        };
        if (alpha.compare != 6 &&
            (shadowGl.texture != casterMaterial.texture || !shadowGl.sampler ||
             !sameSampler(*shadowGl.sampler, casterMaterial.sampler))) {
            if (casterMaterial.sampler) {
                ds.SetTexture(shadowTextureSlot_, casterMaterial.texture, *casterMaterial.sampler);
            } else {
                ds.SetTexture(shadowTextureSlot_, casterMaterial.texture);
            }
            shadowGl.texture = casterMaterial.texture;
            shadowGl.sampler = casterMaterial.sampler;
        }
    };
    // A cascade's casters made ready to draw: each caster's slot (see
    // ShadowVertexShader) and indexed indirect command, streamed with the
    // prepared sprites' positions.
    struct ShadowCasterSet {
        // The casters, in `owned` or in the frame's PSSM casters.
        std::vector<const ShadowCaster *> casters;
        std::vector<ShadowCaster> owned;
        std::vector<PreparedShadowCaster> prepared;
        std::vector<ShadowCasterMaterial> materials;
        // 1 for a caster whose box lies wholly outside the map's clip
        // volume: clipped whole, it draws nothing and is left out.
        std::vector<std::uint8_t> outside;
        glm::mat4 lightViewProjection{1.0f};
        vk::RingSpan slotSpan{}, commandSpan{};
        // Runs of casters drawn by one indirect draw: the first caster and
        // the run's commands (consecutive casters drawing the same
        // elements are instances of one command).
        struct Run {
            std::uint32_t firstCaster = 0u, firstCommand = 0u, commands = 0u;
        };
        std::vector<Run> runs;
    };
    // Prepares a set's casters, the draw workers preparing chunks of them.
    // The PSSM casters' materials, by their place in the built list: the
    // same for every PSSM cascade, made once a frame.
    const auto prepareShadowCasters = [&](ShadowCasterSet &set, std::size_t cascade, std::int32_t shadowSize,
                                          bool nativePackedShadowPass, const glm::mat4 &casterLightViewProjection) {
        const auto prepareStart = std::chrono::steady_clock::now();
        const std::vector<const ShadowCaster *> &casters = set.casters;
        set.lightViewProjection = casterLightViewProjection;
        set.materials.assign(casters.size(), {});
        set.prepared.assign(casters.size(), {});
        set.outside.assign(casters.size(), 0u);
        // The workers write the slots straight into the frame's ring. Slot
        // 0 is no slot: caster i reads slot i + 1.
        constexpr std::size_t SlotWords = 28u;
        set.slotSpan = ds.Stream(nullptr, (casters.size() + 1u) * SlotWords * sizeof(std::uint32_t));
        std::uint32_t *const slotWords = reinterpret_cast<std::uint32_t *>(set.slotSpan.data);
        std::vector<VkDrawIndexedIndirectCommand> commands(casters.size());
        const auto writeCaster = [&](std::size_t index) {
            const ShadowCaster &caster = *casters[index];
            const PreparedShadowCaster &prepared = set.prepared[index];
            const sandbox::PhysicsSandboxRenderInstance &instance = *caster.instance;
            const auto shadowInstanceIndex = static_cast<std::size_t>(&instance - scene_->instances.data());
            const auto &shadowMesh = scene_->meshes[instance.meshIndex];
            const Mesh &mesh = meshes_[instance.meshIndex];
            const auto [baseVertex, weight] = MeshDrawFrame(mesh, instance.materialIndex, true, frame.subVisualTimeSeconds);
            const bool packedPosition = caster.packed && caster.retained;
            std::uint32_t *words = slotWords + (index + 1u) * SlotWords;
            std::memcpy(words, glm::value_ptr(prepared.matrix), sizeof prepared.matrix);
            words[16] = (caster.sprite ? 1u : 0u) | (caster.retained ? 2u : 0u) | (packedPosition ? 4u : 0u) |
                    ((shadowMesh.spriteFlags & 0x40u) != 0u ? 8u : 0u) |
                    (set.materials[index].nativeDxtRows ? 16u : 0u) | (caster.sprite ? 32u : 0u);
            std::memcpy(&words[17], &weight, sizeof weight);
            words[18] = 0xffffffffu;
            if (caster.sprite) {
                std::memcpy(&words[18], &prepared.spriteAxes[0], sizeof(float));
                std::memcpy(&words[23], &prepared.spriteAxes[1], 5u * sizeof(float));
            }
            words[19] = mesh.shared ? mesh.sharedFirstVertex : 0u;
            words[20] = packedPosition
                    ? static_cast<std::uint32_t>(worldPackedPositionOffsets_[shadowInstanceIndex] * 3u) : 0u;
            words[21] = shadowMesh.spriteAtlasGridU;
            words[22] = shadowMesh.spriteAtlasGridV;
            VkDrawIndexedIndirectCommand &command = commands[index];
            command.indexCount = mesh.indexCount;
            command.instanceCount = 1u;
            command.firstIndex = mesh.shared ? mesh.sharedFirstIndex : 0u;
            command.vertexOffset = baseVertex + static_cast<std::int32_t>(mesh.shared ? mesh.sharedFirstVertex : 0u);
            command.firstInstance = static_cast<std::uint32_t>(index + 1u);
            // Its box (packed world positions, or the mesh's, both frames
            // of a morph) against the clip volume (no depth clamp; the near
            // plane z = -w holds for -w..w and 0..w clip depth both).
            // Sprites expand in the shader: never left out.
            const float *center = nullptr, *half = nullptr;
            if (packedPosition) {
                const auto &box = worldPackedPositionBoxes_[shadowInstanceIndex];
                if (box[7] != 0.0f) {
                    center = box.data();
                    half = box.data() + 4;
                }
            } else if (!caster.sprite && mesh.hasPositionBox) {
                center = mesh.positionCenter.data();
                half = mesh.positionHalf.data();
            }
            if (center != nullptr && !disableShadowCulling) {
                const glm::mat4 clip = caster.retained ? prepared.matrix : set.lightViewProjection * prepared.matrix;
                bool out[6] = {true, true, true, true, true, true};
                for (int k = 0; k < 8; ++k) {
                    const glm::vec4 c = clip * glm::vec4(center[0] + ((k & 1) ? half[0] : -half[0]),
                                                         center[1] + ((k & 2) ? half[1] : -half[1]),
                                                         center[2] + ((k & 4) ? half[2] : -half[2]), 1.0f);
                    // Beyond by a relative margin: the shader's products round differently.
                    const float margin = 1.0e-5f * std::fabs(c.w);
                    out[0] = out[0] && c.x < -c.w - margin;
                    out[1] = out[1] && c.x > c.w + margin;
                    out[2] = out[2] && c.y < -c.w - margin;
                    out[3] = out[3] && c.y > c.w + margin;
                    out[4] = out[4] && c.z < -c.w - margin;
                    out[5] = out[5] && c.z > c.w + margin;
                }
                set.outside[index] = out[0] || out[1] || out[2] || out[3] || out[4] || out[5];
            }
        };
        constexpr std::size_t ChunkCasters = 32u;
        const std::size_t chunks = (casters.size() + ChunkCasters - 1u) / ChunkCasters;
        const auto prepareChunk = [&](std::size_t chunk) {
            const std::size_t last = std::min(casters.size(), (chunk + 1u) * ChunkCasters);
            for (std::size_t index = chunk * ChunkCasters; index < last; ++index) {
                prepareShadowCaster(*casters[index], cascade, shadowSize, nativePackedShadowPass, set.prepared[index]);
                set.materials[index] = shadowCasterMaterial(*casters[index]);
                writeCaster(index);
            }
        };
        if (drawWorkers_ && chunks > 1u && !SideThread::OnSideThread()) {
            drawWorkers_->Run(chunks, prepareChunk);
            drawWorkers_->WaitAll();
        } else if (sideWorkers_ && chunks > 1u && SideThread::OnSideThread()) {
            sideWorkers_->Run(chunks, prepareChunk);
            sideWorkers_->WaitAll();
        } else {
            for (std::size_t chunk = 0u; chunk < chunks; ++chunk) prepareChunk(chunk);
        }
        // Whether caster `index` draws with the state and vertex input of
        // the caster before it.
        const auto sameDraw = [&](std::size_t index, std::size_t previousIndex) {
            const ShadowCaster &caster = *casters[index], &previous = *casters[previousIndex];
            const bool opaque = shadowOpaqueProgram_ != nullptr && caster.opaque;
            if (opaque != (shadowOpaqueProgram_ != nullptr && previous.opaque) ||
                caster.sprite != previous.sprite ||
                caster.cullDisabled != previous.cullDisabled) {
                return false;
            }
            const Mesh &mesh = meshes_[caster.meshIndex];
            const Mesh &previousMesh = meshes_[previous.meshIndex];
            if (mesh.shared != previousMesh.shared ||
                (!mesh.shared && caster.meshIndex != previous.meshIndex)) {
                return false;
            }
            if (opaque) return true;
            const ShadowCasterMaterial &material = set.materials[index],
                                       &previousMaterial = set.materials[previousIndex];
            if (material.alpha.compare != previousMaterial.alpha.compare ||
                std::memcmp(&material.alpha.reference, &previousMaterial.alpha.reference, sizeof(float)) != 0) {
                return false;
            }
            return material.alpha.compare == 6 ||
                    (material.texture == previousMaterial.texture &&
                     material.sampler.has_value() == previousMaterial.sampler.has_value() &&
                     (!material.sampler || *material.sampler == *previousMaterial.sampler));
        };
        set.runs.clear();
        std::size_t kept = 0u, previous = 0u;
        long leftOut = 0;
        for (std::size_t index = 0u; index < casters.size(); ++index) {
            if (set.outside[index] != 0u) {
                ++leftOut;
                continue;
            }
            const VkDrawIndexedIndirectCommand &command = commands[index];
            const bool same = !set.runs.empty() && sameDraw(index, previous);
            previous = index;
            if (!same) {
                set.runs.push_back({static_cast<std::uint32_t>(index), static_cast<std::uint32_t>(kept), 0u});
            } else {
                VkDrawIndexedIndirectCommand &last = commands[kept - 1u];
                if (last.indexCount == command.indexCount && last.firstIndex == command.firstIndex &&
                    last.vertexOffset == command.vertexOffset &&
                    last.firstInstance + last.instanceCount == command.firstInstance) {
                    ++last.instanceCount;
                    continue;
                }
            }
            commands[kept++] = command;
            ++set.runs.back().commands;
        }
        set.commandSpan = kept == 0u ? vk::RingSpan{}
                : ds.Stream(commands.data(), kept * sizeof(VkDrawIndexedIndirectCommand));
        if (profile != nullptr) {
            profile->Count("casters outside", leftOut);
            profile->Count("prepare us", static_cast<long>(std::chrono::duration_cast<std::chrono::microseconds>(
                                                 std::chrono::steady_clock::now() - prepareStart).count()));
        }
    };
    // Draws a prepared set into the current target: casters write depth
    // only, so any order leaves the same map, and consecutive casters with
    // the same program, state and vertex input draw as one indirect draw.
    // The alpha-tested program is current again afterwards.
    const auto recordShadowCasters = [&](const ShadowCasterSet &set) {
        const std::vector<const ShadowCaster *> &casters = set.casters;
        const auto useProgram = [&](vk::DrawState &ds, ShadowDrawState &shadowGl, bool opaque, bool sprite = false) {
            const vk::Program *program = opaque ? (sprite ? shadowOpaqueSpriteProgram_.get() : shadowOpaqueProgram_.get())
                    : sprite ? shadowSpriteProgram_.get() : shadowProgram_.get();
            ds.UseProgram(program);
            ds.SetMatrix4(shadowLightViewProjectionSlot_, glm::value_ptr(set.lightViewProjection), 1, false);
            ds.StorageBuffer(static_cast<std::uint32_t>(shadowBlockBindings_[0]), set.slotSpan.buffer,
                             set.slotSpan.offset);
            ds.StorageBuffer(static_cast<std::uint32_t>(shadowBlockBindings_[1]),
                             gpu_->Handle(worldPackedPositionBuffer_));
            shadowGl = {};
            shadowGl.opaqueProgram = opaque;
            shadowGl.spriteProgram = sprite;
        };
        useProgram(ds, shadowGl, false);
        ds.Topology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
        std::size_t draws = 0u;
        for (const ShadowCasterSet::Run &run : set.runs) {
            const std::size_t first = run.firstCaster;
            const ShadowCaster &caster = *casters[first];
            const bool opaque = shadowOpaqueProgram_ != nullptr && caster.opaque;
            const bool sprite = caster.sprite;
            if (opaque != shadowGl.opaqueProgram || sprite != shadowGl.spriteProgram) {
                useProgram(ds, shadowGl, opaque, sprite);
                ds.Topology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
            }
            applyShadowCasterState(ds, shadowGl, caster, set.materials[first]);
            const Mesh &mesh = meshes_[caster.instance->meshIndex];
            // The programs read no vertex color: either shared array serves
            // a mesh in the shared geometry. A sprite expands from its
            // points (see Mesh::spritePointsBuffer).
            ds.Vertices() = mesh.shared ? sharedVertexInputs_[0]
                    : sprite && !mesh.spriteShared ? mesh.spritePointsInput : mesh.vertexInput;
            ds.DrawIndexedIndirect(set.commandSpan.buffer,
                                   set.commandSpan.offset + run.firstCommand * sizeof(VkDrawIndexedIndirectCommand),
                                   run.commands, sizeof(VkDrawIndexedIndirectCommand));
            draws += run.commands;
        }
        if (profile != nullptr) {
            long sprites = 0, pointSprites = 0, opaqueSprites = 0;
            for (const ShadowCaster *caster : casters) {
                if (!caster->sprite) continue;
                ++sprites;
                if (!meshes_[caster->instance->meshIndex].spriteShared) ++pointSprites;
                if (shadowOpaqueProgram_ != nullptr && caster->opaque) ++opaqueSprites;
            }
            profile->Count("sprite casters", sprites);
            profile->Count("points copies", pointSprites);
            profile->Count("opaque sprites", opaqueSprites);
            profile->Count("casters", static_cast<long>(casters.size()));
            profile->Count("caster runs", static_cast<long>(set.runs.size()));
            profile->Count("caster draws", static_cast<long>(draws));
        }
        if (shadowGl.opaqueProgram || shadowGl.spriteProgram) useProgram(ds, shadowGl, false);
    };
    // The casters a chunk of candidates selects, in order, and the shadow
    // state the last of them sets.
    struct ShadowSelection {
        std::vector<ShadowCaster> casters;
        // A PSSM cascade's: its casters among the PSSM casters built.
        std::vector<const ShadowCaster *> pssmCasters;
        // In the base cascade: a caster without a rectangle, the rectangles
        // of the casters that came and of the moving ones, and the casters
        // that stay put.
        bool baseUnbounded = false;
        std::vector<std::array<std::int32_t, 4>> baseCame;
        std::vector<std::array<std::int32_t, 4>> baseMoving;
        std::vector<std::uint32_t> baseStable;
    };
    std::vector<ShadowSelection> shadowSelections;
    // Whether this frame made sure of the PSSM cascades' built casters.
    bool pssmCastersBuilt = false;
    std::vector<std::uint8_t> shadowBranchRejected;
    // The candidates in the order casters draw in (see recordShadowCasters):
    // runs of equal state, then material and mesh, then the scene's order.
    // A frame's selection keeps it, and needs no sort.
    if (!shadowCasterCandidatesSorted_) {
        std::vector<std::pair<std::array<std::uint64_t, 4>, std::uint32_t>> keys;
        keys.reserve(shadowCasterCandidates_.size());
        for (const std::uint32_t candidate : shadowCasterCandidates_) {
            const auto &instance = scene_->instances[candidate];
            ShadowCaster probe;
            probe.instance = &instance;
            const ShadowCasterMaterial material = shadowCasterMaterial(probe);
            const auto shadowShader = materialShadowShaders_[instance.materialIndex];
            const bool cullDisabled = shadowShader.kind != NativeShadowShaderKind::Unknown
                    ? shadowShader.doubleSided
                    : NativeDirectionalShadowDisablesFaceCulling(
                              scene_->materials[instance.materialIndex].shaderRequirementFlags);
            const bool alphaTested = !(shadowOpaqueProgram_ != nullptr && material.alpha.compare == 6);
            std::uint32_t reference = 0u;
            if (alphaTested) std::memcpy(&reference, &material.alpha.reference, sizeof reference);
            keys.push_back({{std::uint64_t{alphaTested} << 63u | std::uint64_t{cullDisabled} << 62u |
                                     (alphaTested ? material.texture : 0u),
                             std::uint64_t{alphaTested && material.sampler.has_value()} << 32u |
                                     static_cast<std::uint32_t>(alphaTested ? material.alpha.compare : 0),
                             std::uint64_t{reference} << 32u | instance.materialIndex,
                             std::uint64_t{instance.meshIndex}},
                            candidate});
        }
        std::stable_sort(keys.begin(), keys.end(),
                         [](const auto &left, const auto &right) { return left.first < right.first; });
        for (std::size_t index = 0u; index < keys.size(); ++index) shadowCasterCandidates_[index] = keys[index].second;
        shadowCasterCandidatesSorted_ = true;
    }
    // The packed cascades' native plane sources (NativeWorldPlaneSources:
    // the registered sources rejected but those of the objects found
    // visible, the others unknown), each independent: made in parallel.
    // The objects found stamp their sources, so a cascade reads a source as
    // visible where its stamp is the frame's, else as registered.
    std::array<bool, ShadowCascadeCount> cascadeHasSources{};
    const std::vector<std::uint8_t> *registeredSources = nullptr;
    if (pssmHasNativeState && pssmUsesStaticTrees) {
        registeredSources = &NativeWorldPlaneRegisteredSources(*worldPlaneCullScene_, true);
        if (++shadowSourceStamp_ == 0u) {
            for (auto &stamps : shadowSourceStamps_) std::fill(stamps.begin(), stamps.end(), 0u);
            shadowSourceStamp_ = 1u;
        }
    }
    // With the PSSM prefilter (see below), a cascade finds the sources and
    // mip levels of the casters it tests only (NativeWorldPlaneSourceLookup,
    // pssmKept); else each cascade's sources are made here.
    // FOREVERVIEWER_SHADOW_SOURCES_CHECK=1 makes both and aborts where they
    // differ.
    static const int shadowPrefilterMode = [] {
        const char *value = std::getenv("FOREVERVIEWER_SHADOW_PREFILTER");
        if (value == nullptr) return 1;
        return std::strcmp(value, "check") == 0 ? 2 : std::atoi(value) != 0 ? 1 : 0;
    }();
    static const bool checkShadowSources = std::getenv("FOREVERVIEWER_SHADOW_SOURCES_CHECK") != nullptr;
    const bool lazyPssm = shadowPrefilterMode == 1 && !disableShadowCulling;
    const auto collectShadowSources = [&](std::size_t cascade) {
        std::vector<std::uint32_t> &stamps = shadowSourceStamps_[cascade];
        stamps.resize(worldPlaneCullScene_->instanceCount, 0u);
        for (const auto *object : CollectNativeWorldPlaneObjects(*worldPlaneCullScene_, frame.shadows.planes[cascade],
                                                                 &frame.mips.active, pssmSkipsOutside)) {
            for (const auto source : object->sourceInstanceIndices) stamps[source] = shadowSourceStamp_;
        }
        cascadeHasSources[cascade] = true;
    };
    const auto diagS0 = std::chrono::steady_clock::now();
    if (!lazyPssm) {
        frame.scheduler.Chunks(ShadowCascadeCount, 1u, [&](std::size_t cascade, std::size_t, std::size_t) {
            if (cascade != 0u && frame.shadows.active[cascade] && registeredSources != nullptr) collectShadowSources(cascade);
        });
    }
    if (profile != nullptr) profile->Count("sources us", static_cast<long>(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - diagS0).count()));
    // Each cascade's casters are selected and prepared first, all cascades
    // before any draws; the maps are then drawn in order (see below).
    struct ShadowCascadePlan {
        // The base cascade: its map starts from the static casters' copy
        // (staticCopy), which is redrawn first (staticRebuild) from
        // `staticCasters`, and restored whole or in `dirty` rectangles.
        bool clearWhole = false;
        bool staticCopy = false;
        bool staticRebuild = false;
        bool restoreWhole = false;
        std::vector<std::array<std::int32_t, 4>> dirty;
        ShadowCasterSet staticCasters;
        ShadowCasterSet casters;
    };
    std::array<ShadowCascadePlan, ShadowCascadeCount> cascadePlans;
    for (std::size_t cascade = 0u; cascade < ShadowCascadeCount; ++cascade) {
        const std::int32_t shadowSize = static_cast<std::int32_t>(
                cascade == 0u ? baseWorldShadowMapSize_ : 1280u);
        ShadowCascadePlan &plan = cascadePlans[cascade];
        // The base cascade's map may be kept (see below): cleared once known.
        const bool deferredClear = cascade == 0u && shadowStaticCacheEnabled;
        if (!frame.shadows.active[cascade]) {
            if (cascade == 0u) shadowBaseKept_ = false;
            continue;
        }
        // DXVK renders the D3D shadow target through a negative-height
        // viewport with [0,1] depth. Keep the receiver matrix native and
        // convert both axes at the caster's GL clip-space boundary.
        const glm::mat4 casterLightViewProjection =
                NativeDirectionalShadowRasterProjection(
                        frame.shadows.lightViewProjections[cascade],
                        static_cast<float>(shadowSize));
        const auto shadowClipRow = [&](unsigned row) {
            return glm::vec4(casterLightViewProjection[0][row],
                             casterLightViewProjection[1][row],
                             casterLightViewProjection[2][row],
                             casterLightViewProjection[3][row]);
        };
        std::array<glm::vec4, 4u> shadowPlanes{{
                shadowClipRow(3u) + shadowClipRow(0u),
                shadowClipRow(3u) - shadowClipRow(0u),
                shadowClipRow(3u) + shadowClipRow(1u),
                shadowClipRow(3u) - shadowClipRow(1u)}};
        for (glm::vec4 &plane : shadowPlanes) {
            plane /= glm::length(glm::vec3(plane));
        }
        const bool nativePackedShadowPass = cascade != 0u && pssmHasNativeState && pssmUsesStaticTrees;
        if (cascade == 0u) {
            std::vector<std::uint32_t> key;
            const auto addKey = [&key](const void *data, std::size_t size) {
                const auto *bytes = static_cast<const unsigned char *>(data);
                for (std::size_t offset = 0u; offset < size; offset += 4u) {
                    std::uint32_t word = 0u;
                    std::memcpy(&word, bytes + offset, std::min<std::size_t>(4u, size - offset));
                    key.push_back(word);
                }
            };
            const auto *scenePointer = scene_.get();
            addKey(&scenePointer, sizeof scenePointer);
            addKey(&shadowSize, sizeof shadowSize);
            addKey(frame.shadows.views[cascade].data(), sizeof frame.shadows.views[cascade]);
            addKey(frame.shadows.frusta[cascade].values.data(), sizeof frame.shadows.frusta[cascade].values);
            addKey(sunDirection_, 3u * sizeof(float));
            addKey(&directionalShadowBias_.extra, sizeof(float));
            if (key != shadowBaseRasterKey_ ||
                shadowBaseRasterStamps_.size() != scene_->instances.size()) {
                shadowBaseRasterKey_ = std::move(key);
                if (++shadowBaseRasterStamp_ == 0u ||
                    shadowBaseRasterStamps_.size() != scene_->instances.size()) {
                    shadowBaseRasterStamps_.assign(scene_->instances.size(), 0u);
                    shadowBaseRasters_.resize(scene_->instances.size());
                    shadowBaseRasterStamp_ = 1u;
                }
            }
        }
        std::size_t shadowSourceCount = cascadeHasSources[cascade] ? registeredSources->size() : 0u;
        const std::uint32_t *shadowSourceStamps = shadowSourceStamps_[cascade].data();
        const auto shadowWorldSource = [&](std::size_t instance) {
            return shadowSourceStamps[instance] == shadowSourceStamp_ ? NativeWorldPlaneSourceVisibility::Visible
                    : static_cast<NativeWorldPlaneSourceVisibility>((*registeredSources)[instance]);
        };
        // A valid branch rejected by this cascade's view (`share`: may use
        // and fill the boxes of the PSSM view shared by the cascades).
        const auto cascadeBranchTest = [&](std::size_t branchIndex, bool share) {
            if (clearlyOutsideShadowVolume(highMipBranchWorldBoxes_[branchIndex], cascade)) return true;
            const BranchPoses &range = branchPoseRanges_[branchIndex];
            const NativeCloudVisibility::Box box{
                    range.box[0], range.box[1], range.box[2], range.box[3], range.box[4], range.box[5]};
            // (Decided in binary64 where clearly so, see FilteredRejected.)
            std::optional<bool> filtered;
            if (frame.branchFilter != 0) {
                filtered = NativeCloudVisibility::FilteredRejected(branchPoses_.data() + range.first, range.count,
                                                                   frame.shadows.views[cascade], box, frame.shadows.frusta[cascade]);
                if (filtered && frame.branchFilter == 1) return *filtered;
            }
            const bool shared = share && sharesPssmView(cascade);
            NativeCloudVisibility::Box viewBox{};
            if (shared && sharedBranchBoxes[branchIndex]) {
                viewBox = *sharedBranchBoxes[branchIndex];
            } else {
                const auto *pose = branchPoses_.data() + range.first;
                auto parentView = NativeVisualTransform::Compose(pose[0], frame.shadows.views[cascade]);
                for (std::uint32_t local = 1u; local < range.count; ++local) {
                    parentView = NativeVisualTransform::Compose(pose[local], parentView);
                }
                viewBox = NativeCloudVisibility::Transform(box, parentView);
                if (shared) sharedBranchBoxes[branchIndex] = viewBox;
            }
            const bool rejected = !NativeCloudVisibility::Intersects(frame.shadows.frusta[cascade], viewBox);
            if (filtered && *filtered != rejected) {
                std::fprintf(stderr, "branch filter: cascade %zu branch %zu decided %d, exact %d\n", cascade, branchIndex,
                             *filtered, rejected);
                std::abort();
            }
            return rejected;
        };
        // Where the branches nest, a caster's branches are tested when asked
        // (its chain, outermost first, each once for the cascade); else every
        // branch, each instance of the rejected ones marked.
        const bool lazyShadowBranches = nativePackedShadowPass && branchesNest_;
        std::vector<std::uint8_t> shadowHighMipBranchRejected(
                nativePackedShadowPass && !lazyShadowBranches ? scene_->instances.size() : 0u, 0u);
        std::vector<std::atomic<std::uint8_t>> shadowBranchKnown(lazyShadowBranches ? scene_->highMipBranches.size() : 0u);
        if (nativePackedShadowPass && !lazyShadowBranches) {
            shadowBranchRejected.assign(scene_->highMipBranches.size(), 0u);
            frame.scheduler.Chunks(scene_->highMipBranches.size(), 64u, [&](std::size_t, std::size_t firstBranch,
                                                                     std::size_t lastBranch) {
                for (std::size_t branchIndex = firstBranch; branchIndex < lastBranch; ++branchIndex) {
                    const auto &branch = scene_->highMipBranches[branchIndex];
                    const std::size_t first = branch.firstInstanceIndex;
                    if (first > scene_->instances.size() ||
                        branch.instanceCount > scene_->instances.size() - first) continue;
                    shadowBranchRejected[branchIndex] = cascadeBranchTest(branchIndex, true) ? 1u : 0u;
                }
            });
            MarkRejectedBranches(shadowBranchRejected, shadowHighMipBranchRejected);
        }
        const auto inRejectedShadowBranch = [&](std::size_t scene) {
            if (!lazyShadowBranches) return shadowHighMipBranchRejected[scene] != 0u;
            std::array<std::uint32_t, 64> chain;
            std::size_t depth = 0u;
            const auto known = [&](std::uint32_t branch) {
                std::atomic<std::uint8_t> &entry = shadowBranchKnown[branch];
                std::uint8_t value = entry.load(std::memory_order_relaxed);
                if (value == 0u) {
                    // (Workers test at once: no shared boxes.)
                    value = cascadeBranchTest(branch, false) ? 2u : 1u;
                    entry.store(value, std::memory_order_relaxed);
                }
                return value == 2u;
            };
            for (std::uint32_t branch = instanceBranch_[scene]; branch != ~0u; branch = branchParent_[branch]) {
                if (depth == chain.size()) {
                    if (known(branch)) return true;
                    continue;
                }
                chain[depth++] = branch;
            }
            while (depth-- > 0u) {
                if (known(chain[depth])) return true;
            }
            return false;
        };
        const auto shadowHighMipRejected = [&](const auto &instance) {
            if (!nativePackedShadowPass) return false;
            if (const InstanceHot *hot = frame.visibility.Entry(instance)) {
                if ((hot->flags & (InstanceHot::StaticVision | InstanceHot::Vehicle | InstanceHot::Cloud)) !=
                    InstanceHot::StaticVision) return false;
                if (inRejectedShadowBranch(static_cast<std::size_t>(&instance - scene_->instances.data()))) return true;
                if ((hot->flags & InstanceHot::HighMipLeaf) == 0u) return false;
            } else {
                if (!instance.staticVisionCorpus || instance.dynamicVehicle || instance.dynamicCloud) return false;
                if (inRejectedShadowBranch(static_cast<std::size_t>(&instance - scene_->instances.data()))) return true;
                if (!instance.highMipLeaf) return false;
            }
            const auto &leaf = *instance.highMipLeaf;
            const NativeCloudVisibility::Box box{
                    leaf.boundsCenter.x, leaf.boundsCenter.y, leaf.boundsCenter.z,
                    leaf.boundsHalfExtents.x, leaf.boundsHalfExtents.y, leaf.boundsHalfExtents.z};
            const std::size_t index = static_cast<std::size_t>(&instance - scene_->instances.data());
            const bool shared = sharesPssmView(cascade);
            if (frame.branchFilter == 1 && (!shared || shadowSharedLeafStamps_[index] != shadowSharedStamp_)) {
                const auto parentPose = NativeVisualWorldPose(ToMatrix(leaf.parentTransform));
                if (const auto rejected = NativeCloudVisibility::FilteredRejected(
                            &parentPose, 1u, frame.shadows.views[cascade], box, frame.shadows.frusta[cascade])) {
                    return *rejected;
                }
            }
            if (!shared || shadowSharedLeafStamps_[index] != shadowSharedStamp_) {
                const auto parentView = NativeVisualTransform::Compose(
                        NativeVisualWorldPose(ToMatrix(leaf.parentTransform)), frame.shadows.views[cascade]);
                shadowSharedLeafBoxes_[index] = NativeCloudVisibility::Transform(box, parentView);
                shadowSharedLeafStamps_[index] = shared ? shadowSharedStamp_ : 0u;
            }
            // RenderTree tests its stored box before pushing the node's local.
            return !NativeCloudVisibility::Intersects(frame.shadows.frusta[cascade],
                    shadowSharedLeafBoxes_[index]);
        };
        const auto shadowLodActive = [&](const auto &instance) {
            if (const InstanceHot *hot = frame.visibility.Entry(instance)) {
                if ((hot->flags & InstanceHot::Vehicle) != 0u) return frame.visibility.LodActive(instance, frame.activeVehicleLod);
                const bool staticTreePass = cascade != 0u && (hot->flags & InstanceHot::StaticVision) != 0u &&
                        pssmUsesStaticTrees;
                const NativeWaterCaptureMipBinding *mip = instanceTable_.Mips(*hot);
                for (std::uint32_t binding = 0u; binding < hot->mipCount; ++binding, ++mip) {
                    if (mip->selector >= frame.mips.active.size() || mip->level !=
                            NativeDirectionalShadowWorldMipLevel(staticTreePass || frame.forcedMipLevel != nullptr,
                                    frame.mips.active[mip->selector])) return false;
                }
                return true;
            }
            if (instance.dynamicVehicle) return frame.visibility.LodActive(instance, frame.activeVehicleLod);
            const bool staticTreePass = cascade != 0u && instance.staticVisionCorpus && pssmUsesStaticTrees;
            for (const auto &binding : instance.mipBindings) {
                if (binding.selectorIndex >= frame.mips.active.size() || binding.level !=
                        NativeDirectionalShadowWorldMipLevel(staticTreePass || frame.forcedMipLevel != nullptr,
                                frame.mips.active[binding.selectorIndex])) return false;
            }
            return true;
        };
        // In the base cascade, the casters' texel rectangles and which of
        // them came or stay put (see the static casters' copy below).
        const bool trackBase = cascade == 0u && shadowStaticCacheEnabled;
        const auto &rasterProjection = casterLightViewProjection;
        const auto rectOf = [&](const glm::vec3 &center, const glm::vec3 &half) {
            const float scale = 0.5f * static_cast<float>(shadowSize - 2);
            const float x = rasterProjection[0][0] * center.x + rasterProjection[1][0] * center.y +
                    rasterProjection[2][0] * center.z + rasterProjection[3][0];
            const float y = rasterProjection[0][1] * center.x + rasterProjection[1][1] * center.y +
                    rasterProjection[2][1] * center.z + rasterProjection[3][1];
            const float extentX = std::abs(rasterProjection[0][0]) * half.x + std::abs(rasterProjection[1][0]) * half.y +
                    std::abs(rasterProjection[2][0]) * half.z;
            const float extentY = std::abs(rasterProjection[0][1]) * half.x + std::abs(rasterProjection[1][1]) * half.y +
                    std::abs(rasterProjection[2][1]) * half.z;
            const auto window = [&](float ndc, float sign) {
                return 1.0f + (ndc + 1.0f) * scale + sign * 2.0f;
            };
            return std::array<std::int32_t, 4>{
                    std::clamp(static_cast<std::int32_t>(std::floor(window(x - extentX, -1.0f))), 0, shadowSize),
                    std::clamp(static_cast<std::int32_t>(std::floor(window(y - extentY, -1.0f))), 0, shadowSize),
                    std::clamp(static_cast<std::int32_t>(std::ceil(window(x + extentX, 1.0f))), 0, shadowSize),
                    std::clamp(static_cast<std::int32_t>(std::ceil(window(y + extentY, 1.0f))), 0, shadowSize)};
        };
        // A caster's rectangle; false when it has none.
        const auto casterRect = [&](const ShadowCaster &caster, std::array<std::int32_t, 4> &rect) {
            const sandbox::PhysicsSandboxRenderInstance &instance = *caster.instance;
            const auto index = static_cast<std::size_t>(&instance - scene_->instances.data());
            if (!instance.dynamicVehicle && shadowBaseRectStamps_[index] == shadowBaseRasterStamp_) {
                rect = shadowBaseRects_[index];
                return rect[0] <= rect[2];
            }
            const auto &mesh = scene_->meshes[instance.meshIndex];
            const glm::vec3 localCenter = 0.5f * (glm::vec3(mesh.boundsMin.x, mesh.boundsMin.y, mesh.boundsMin.z) +
                                                  glm::vec3(mesh.boundsMax.x, mesh.boundsMax.y, mesh.boundsMax.z));
            const glm::vec3 localHalf = 0.5f * (glm::vec3(mesh.boundsMax.x, mesh.boundsMax.y, mesh.boundsMax.z) -
                                                glm::vec3(mesh.boundsMin.x, mesh.boundsMin.y, mesh.boundsMin.z));
            if (instance.dynamicVehicle) {
                const glm::mat4 model = frame.poses.Model(instance);
                const glm::mat3 rotation(model);
                rect = rectOf(glm::vec3(model * glm::vec4(localCenter, 1.0f)),
                        glm::mat3(glm::abs(rotation[0]), glm::abs(rotation[1]), glm::abs(rotation[2])) * localHalf);
                return true;
            }
            const auto &box = instanceWorldBoxes_[index];
            std::array<std::int32_t, 4> made{1, 1, 0, 0};
            if (box[3] >= 0.0f) {
                glm::vec3 half(box[3], box[4], box[5]);
                if (caster.sprite) {
                    // A corner's offset from its point is height and
                    // width axes, rows of the model-view with its scale
                    // (see NativeSpriteGeometry::Initialize), times half
                    // the size and the size times the ratio: at most half
                    // the size times one plus the ratio, times the
                    // model's squared Frobenius norm.
                    float reach = 0.0f;
                    for (std::size_t first = 0u; first < mesh.vertices.size(); first += 4u) {
                        const auto &point = mesh.vertices[first];
                        reach = std::max(reach, std::abs(point.normal.x) * (1.0f + std::abs(point.normal.z)));
                    }
                    const glm::mat3 rotation(ToMatrix(instance.worldTransform));
                    const float norm = glm::dot(rotation[0], rotation[0]) + glm::dot(rotation[1], rotation[1]) +
                            glm::dot(rotation[2], rotation[2]);
                    half += glm::vec3(0.5f * reach * norm * 1.001f + 0.01f);
                }
                made = rectOf(glm::vec3(box[0], box[1], box[2]), half);
                // Empty-free: a rectangle at least a texel wide.
                made[2] = std::max(made[2], made[0] + 1);
                made[3] = std::max(made[3], made[1] + 1);
            }
            shadowBaseRects_[index] = made;
            shadowBaseRectStamps_[index] = shadowBaseRasterStamp_;
            rect = made;
            return made[0] <= made[2];
        };
        const bool orthographic = rasterProjection[0][3] == 0.0f && rasterProjection[1][3] == 0.0f &&
                rasterProjection[2][3] == 0.0f && rasterProjection[3][3] == 1.0f;
        if (trackBase && shadowBaseRectStamps_.size() != scene_->instances.size()) {
            shadowBaseRectStamps_.assign(scene_->instances.size(), 0u);
            shadowBaseRects_.resize(scene_->instances.size());
            shadowBaseSeen_.assign(scene_->instances.size(), 0u);
        }
        const std::uint32_t baseLastFrame = shadowBaseFrame_;
        const std::uint32_t baseFrameMark = trackBase ? ++shadowBaseFrame_ : shadowBaseFrame_;
        // Whether this cascade keeps a candidate at the frame's mip levels
        // (its LOD) and outside lists; the first tests of a caster's build.
        const auto casterKept = [&](std::uint32_t candidate) {
            const sandbox::PhysicsSandboxRenderInstance &instance =
                    scene_->instances[candidate];
            if (!shadowLodActive(instance)) return false;
            const auto shadowInstanceIndex = static_cast<std::size_t>(candidate);
            if (cascade != 0u && pssmHasNativeState && pssmUsesStaticTrees && pssmSkipsOutside &&
                instance.staticVisionCorpus && !instance.dynamicVehicle &&
                shadowInstanceIndex < outsideShadowSources.size() && outsideShadowSources[shadowInstanceIndex])
                return false;
            return true;
        };
        // A candidate as this cascade draws it, but for its visibility and
        // the tests of casterKept; false when it draws nothing whatever the
        // view and the mip levels. The same for every PSSM cascade.
        const auto buildCaster = [&](std::uint32_t candidate, ShadowCaster &caster) {
            const sandbox::PhysicsSandboxRenderInstance &instance =
                    scene_->instances[candidate];
            const auto shadowInstanceIndex = static_cast<std::size_t>(candidate);
            const auto &material =
                    scene_->materials[instance.materialIndex];
            const auto &shadowMesh = scene_->meshes[instance.meshIndex];
            const auto shadowShader = materialShadowShaders_[instance.materialIndex];
            const auto &retainedPose = nativePackedShadowPass
                    ? instance.highMipVisualPose : instance.corpusVisualPose;
            const auto *physicalSource = nativePackedShadowPass && instance.staticVisionCorpus &&
                    !instance.dynamicVehicle && !instance.dynamicCloud &&
                    instance.renderLayer == sandbox::PhysicsSandboxRenderLayer::World &&
                    shadowInstanceIndex < worldShadowPhysicalSources_.size() &&
                    worldShadowPhysicalSources_[shadowInstanceIndex]
                    ? &*worldShadowPhysicalSources_[shadowInstanceIndex] : nullptr;
            const bool packedShadowGeometry = physicalSource && physicalSource->packed &&
                    !shadowMesh.sprite && !shadowMesh.hasPosition1 &&
                    worldPackedPositionBuffer_ != 0u &&
                    shadowInstanceIndex < worldPackedPositionOffsets_.size() &&
                    worldPackedPositionOffsets_[shadowInstanceIndex] != NativePackedVisualPositions::Missing;
            const bool physicalShadowGeometry = physicalSource &&
                    (packedShadowGeometry || (!physicalSource->packed && instance.corpusVisualPose));
            const auto shadowSourceShaderFlags = physicalShadowGeometry
                    ? physicalSource->shaderFlags : instance.sourceShaderFlags.value_or(material.shaderFlags);
            // The draw builds the retained location; whether it exists is
            // known here. BuildNativeWorldVisualLocation refuses only an
            // unlocated visual with local transforms, and a retained pose
            // always supplies a world location.
            const bool retainedShadowLocation =
                    (physicalShadowGeometry || (retainedPose && instance.sourceShaderFlags)) &&
                    !instance.dynamicVehicle && !instance.dynamicCloud &&
                    instance.renderLayer == sandbox::PhysicsSandboxRenderLayer::World &&
                    (!physicalShadowGeometry || physicalSource->visual.world ||
                     physicalSource->visual.localTransforms.empty());
            const bool preparedShadowSprite = (nativePackedShadowPass || retainedShadowLocation) && instance.staticVisionCorpus &&
                    !instance.dynamicVehicle && !instance.dynamicCloud && shadowMesh.sprite &&
                    shadowMesh.spriteRecordStride == 28u &&
                    meshes_[instance.meshIndex].spritePositionStream &&
                    NativeHighQualityWorldSpriteShader(material.shaderPath);
            if (shadowMesh.sprite && shadowMesh.spriteRecordStride == 28u && !preparedShadowSprite) return false;
            caster.instance = &instance;
            caster.physicalSource = physicalShadowGeometry ? physicalSource : nullptr;
            caster.sourceShaderFlags = shadowSourceShaderFlags;
            caster.packed = packedShadowGeometry;
            caster.retained = retainedShadowLocation;
            caster.sprite = preparedShadowSprite;
            caster.cullDisabled = shadowShader.kind != NativeShadowShaderKind::Unknown
                    ? shadowShader.doubleSided
                    : NativeDirectionalShadowDisablesFaceCulling(material.shaderRequirementFlags);
            caster.sourcesVisibility = nativePackedShadowPass && instance.staticVisionCorpus &&
                    !instance.dynamicVehicle && !instance.dynamicCloud;
            caster.planeTested = !instance.dynamicVehicle && !instance.dynamicCloud &&
                    instance.materialIndex < materialModes_.size() &&
                    materialModes_[instance.materialIndex] != 37 &&
                    shadowInstanceIndex < staticLightInteractions_.size() &&
                    staticLightInteractions_[shadowInstanceIndex].valid;
            caster.sceneIndex = static_cast<std::uint32_t>(shadowInstanceIndex);
            caster.meshIndex = instance.meshIndex;
            if (caster.planeTested) {
                const auto &bounds = staticLightInteractions_[shadowInstanceIndex];
                caster.planeBox = {bounds.boundsCenter[0], bounds.boundsCenter[1], bounds.boundsCenter[2],
                                   bounds.boundsHalfExtent[0], bounds.boundsHalfExtent[1], bounds.boundsHalfExtent[2]};
            }
            const Mesh &casterMesh = meshes_[instance.meshIndex];
            const std::int32_t casterTexture =
                    shadowShader.kind == NativeShadowShaderKind::Alpha
                    ? materialShadowTextureIndices_[instance.materialIndex]
                    : instance.materialIndex < materialTextureIndices_.size()
                    ? materialTextureIndices_[instance.materialIndex] : -1;
            const bool casterHasTexture = casterTexture >= 0 &&
                    static_cast<std::size_t>(casterTexture) < textures_.size();
            const NativeAlphaState casterAlpha =
                    shadowShader.kind == NativeShadowShaderKind::Opaque ? NativeAlphaState{} :
                    shadowShader.kind == NativeShadowShaderKind::Alpha
                    ? NativeForcedShadowAlphaTest(*materialEffectiveShaderApplyFields_[instance.materialIndex],
                                                 material.shaderApplyField2)
                    : NativeShadowAlphaTest(material, casterHasTexture);
            caster.opaque = casterAlpha.compare == 6;
            // An Alpha shader samples through its own sampler object; other
            // alpha tests read whatever parameters the texture holds, which
            // earlier frames' world passes change.
            const bool sampledThroughTexture = casterAlpha.compare != 6 &&
                    shadowShader.kind != NativeShadowShaderKind::Alpha;
            const bool animated = materialModes_[instance.materialIndex] == 37 &&
                    casterMesh.subVisualCount > 1u && casterMesh.subVisualVertexCount > 0u;
            caster.staticEligible = shadowStaticCacheEnabled &&
                    !instance.dynamicVehicle && !instance.dynamicCloud && !instance.funcTreeAnimation &&
                    instance.mipBindings.empty() && !preparedShadowSprite && !animated &&
                    !sampledThroughTexture;
            caster.baseKind = instance.dynamicCloud || animated ? ShadowCaster::BaseRedraw
                    : instance.dynamicVehicle || instance.funcTreeAnimation || sampledThroughTexture
                    ? ShadowCaster::BaseMoving
                    : ShadowCaster::BaseStable;
            return true;
        };
        // Whether a caster this cascade's view may show is in it, by the
        // native plane sources, the high-MIP trees and the light
        // interaction planes, in that order.
        const auto casterVisible = [&](const ShadowCaster &caster) {
            if (disableShadowCulling) return true;
            const sandbox::PhysicsSandboxRenderInstance &instance = *caster.instance;
            const std::size_t shadowInstanceIndex = caster.sceneIndex;
            const auto nativeShadowVisibility = caster.sourcesVisibility &&
                    shadowInstanceIndex < shadowSourceCount
                    ? shadowWorldSource(shadowInstanceIndex) : NativeWorldPlaneSourceVisibility::Unknown;
            if (nativeShadowVisibility == NativeWorldPlaneSourceVisibility::Rejected) return false;
            if (shadowHighMipRejected(instance)) return false;
            if (nativeShadowVisibility != NativeWorldPlaneSourceVisibility::Unknown || !caster.planeTested) {
                return true;
            }
            glm::vec3 center(caster.planeBox[0], caster.planeBox[1], caster.planeBox[2]);
            if ((caster.sourceShaderFlags & 0x10000u) != 0u) {
                center -= glm::make_vec3(sunDirection_) * directionalShadowBias_.extra;
            }
            const glm::vec3 half(caster.planeBox[3], caster.planeBox[4], caster.planeBox[5]);
            for (const glm::vec4 &plane : shadowPlanes) {
                const glm::vec3 normal(plane);
                if (glm::dot(normal, center) + plane.w +
                            glm::dot(glm::abs(normal), half) < -0.5f) {
                    return false;
                }
            }
            return true;
        };
        const auto selectStart = std::chrono::steady_clock::now();
        // The casters but for their visibility: the base cascade's [0] and
        // the PSSM cascades' [1], the same for all five. They depend on the
        // scene and on these inputs only, so they are kept while the inputs
        // hold the same values.
        const std::size_t variant = cascade == 0u ? 0u : 1u;
        if (!(variant == 1u && pssmCastersBuilt)) {
            std::vector<std::uint32_t> key;
            const auto addKey = [&key](const void *data, std::size_t size) {
                const auto *bytes = static_cast<const unsigned char *>(data);
                for (std::size_t offset = 0u; offset < size; offset += 4u) {
                    std::uint32_t word = 0u;
                    std::memcpy(&word, bytes + offset, std::min<std::size_t>(4u, size - offset));
                    key.push_back(word);
                }
            };
            const auto *scenePointer = scene_.get();
            addKey(&scenePointer, sizeof scenePointer);
            const std::uint64_t sizes[] = {shadowCasterCandidates_.size(), textures_.size(), meshes_.size(),
                                           frame.mips.active.size()};
            addKey(sizes, sizeof sizes);
            const std::uint32_t words[] = {frame.activeVehicleLod, frame.forcedMipLevel != nullptr,
                                           static_cast<std::uint32_t>(worldPackedPositionBuffer_),
                                           pssmHasNativeState, pssmUsesStaticTrees, pssmSkipsOutside,
                                           shadowStaticCacheEnabled};
            addKey(words, sizeof words);
            // The candidates' records depend on these inputs (not the mip
            // levels); which of them a cascade keeps depends on the mip
            // levels too.
            std::vector<ShadowCaster> &records = shadowCasterRecords_[variant];
            if (key != shadowRecordKeys_[variant]) {
                const auto buildStart = std::chrono::steady_clock::now();
                constexpr std::size_t ChunkBuild = 256u;
                std::vector<std::vector<ShadowCaster>> built(
                        (shadowCasterCandidates_.size() + ChunkBuild - 1u) / ChunkBuild);
                frame.scheduler.Chunks(shadowCasterCandidates_.size(), ChunkBuild, [&](std::size_t chunk,
                        std::size_t firstCandidate, std::size_t lastCandidate) {
                    for (std::size_t candidateIndex = firstCandidate; candidateIndex < lastCandidate;
                         ++candidateIndex) {
                        ShadowCaster caster;
                        if (buildCaster(shadowCasterCandidates_[candidateIndex], caster)) {
                            built[chunk].push_back(caster);
                        }
                    }
                });
                records.clear();
                for (const auto &chunk : built) records.insert(records.end(), chunk.begin(), chunk.end());
                ++shadowRecordBuilds_[variant];
                shadowRecordKeys_[variant] = key;
                shadowBuiltKeys_[variant].clear();
                if (profile != nullptr) {
                    profile->Count("caster builds");
                    profile->Count("build us", static_cast<long>(std::chrono::duration_cast<std::chrono::microseconds>(
                                                         std::chrono::steady_clock::now() - buildStart).count()));
                }
            }
            addKey(frame.mips.active.data(), frame.mips.active.size() * sizeof(std::uint32_t));
            if (variant == 1u && lazyPssm) {
                // The prefilter tests the mip levels of the casters it
                // finds only (see below): the PSSM built list and its
                // filter are left stale, and made whole when next asked.
                shadowRecordFilters_[1].records = ~std::uint64_t(0);
                shadowBuiltKeys_[1].clear();
                shadowBuiltCasters_[1].clear();
            } else if (key != shadowBuiltKeys_[variant]) {
                const auto filterStart = std::chrono::steady_clock::now();
                // Which records the mip levels keep: all tested when the
                // records are new, else those of the selectors whose level
                // changed (a record's test reads only its own selectors'
                // levels; the rest of what it reads is in the records' key).
                ShadowRecordFilter &filter = shadowRecordFilters_[variant];
                bool changed = false;
                if (filter.records != shadowRecordBuilds_[variant] || filter.levels.size() != frame.mips.active.size()) {
                    filter.records = shadowRecordBuilds_[variant];
                    filter.kept.assign(records.size(), 0u);
                    frame.scheduler.Chunks(records.size(), 1024u, [&](std::size_t, std::size_t first, std::size_t last) {
                        for (std::size_t index = first; index < last; ++index) {
                            filter.kept[index] = casterKept(records[index].sceneIndex) ? 1u : 0u;
                        }
                    });
                    filter.bySelector.assign(frame.mips.active.size(), {});
                    for (std::size_t index = 0u; index < records.size(); ++index) {
                        const auto &instance = scene_->instances[records[index].sceneIndex];
                        const auto add = [&](std::uint32_t selector) {
                            if (selector < filter.bySelector.size()) filter.bySelector[selector].push_back(static_cast<std::uint32_t>(index));
                        };
                        if (const InstanceHot *hot = frame.visibility.Entry(instance)) {
                            if ((hot->flags & InstanceHot::Vehicle) != 0u) continue;
                            const NativeWaterCaptureMipBinding *mip = instanceTable_.Mips(*hot);
                            for (std::uint32_t binding = 0u; binding < hot->mipCount; ++binding) add(mip[binding].selector);
                        } else if (!instance.dynamicVehicle) {
                            for (const auto &binding : instance.mipBindings) add(binding.selectorIndex);
                        }
                    }
                    filter.stamps.assign(records.size(), 0u);
                    changed = true;
                } else {
                    ++filter.stamp;
                    for (std::size_t selector = 0u; selector < frame.mips.active.size(); ++selector) {
                        if (frame.mips.active[selector] == filter.levels[selector]) continue;
                        for (const std::uint32_t index : filter.bySelector[selector]) {
                            if (filter.stamps[index] == filter.stamp) continue;
                            filter.stamps[index] = filter.stamp;
                            const std::uint8_t kept = casterKept(records[index].sceneIndex) ? 1u : 0u;
                            changed = changed || kept != filter.kept[index];
                            filter.kept[index] = kept;
                        }
                    }
                }
                filter.levels = frame.mips.active;
                static const bool checkFilter = std::getenv("FOREVERVIEWER_SHADOW_FILTER_CHECK") != nullptr;
                if (checkFilter) {
                    for (std::size_t index = 0u; index < records.size(); ++index) {
                        if ((casterKept(records[index].sceneIndex) ? 1u : 0u) == filter.kept[index]) continue;
                        std::fprintf(stderr, "shadow filter: record %zu (scene %u) kept %u, tested now %u\n", index,
                                     records[index].sceneIndex, filter.kept[index], 1u - filter.kept[index]);
                        std::abort();
                    }
                }
                std::vector<const ShadowCaster *> &casters = shadowBuiltCasters_[variant];
                if (changed) {
                    casters.clear();
                    for (std::size_t index = 0u; index < records.size(); ++index) {
                        if (filter.kept[index] != 0u) casters.push_back(&records[index]);
                    }
                    ++shadowBuiltListGenerations_[variant];
                }
                shadowBuiltKeys_[variant] = std::move(key);
                if (profile != nullptr) {
                    profile->Count("caster filters");
                    profile->Count("filter us", static_cast<long>(std::chrono::duration_cast<std::chrono::microseconds>(
                                                          std::chrono::steady_clock::now() - filterStart).count()));
                }
            }
            if (variant == 1u) pssmCastersBuilt = true;
        }
        const std::vector<const ShadowCaster *> &builtCasters = shadowBuiltCasters_[variant];
        // A PSSM caster whose box lies clearly outside the cascade's clip
        // volume draws nothing (prepareShadowCasters leaves it out by its
        // `outside` test), so it is neither tested for visibility nor
        // prepared. Each record's world box holds the box that test projects
        // (packed positions or the mesh's, through the caster's world
        // location or model, as preparing builds them), widened for rounding,
        // and the test below keeps a margin far beyond the difference between
        // that box and the prepared matrices' products. Set
        // FOREVERVIEWER_SHADOW_PREFILTER=0 to test every caster, =check to
        // test every caster and abort where a caster left out here drew.
        const std::vector<ShadowCaster> &pssmRecords = shadowCasterRecords_[1];
        bool prefilterPssm = cascade != 0u && shadowPrefilterMode != 0 && !disableShadowCulling && orthographic &&
                (lazyPssm || shadowRecordFilters_[1].kept.size() == pssmRecords.size());
        // Whether the frame's mip levels keep PSSM record `index`, tested
        // once a frame for the cascades (casterKept is the same for them).
        const auto pssmKept = [&](std::size_t index) {
            if (shadowKeptStamps_.size() != pssmRecords.size()) {
                shadowKeptStamps_.assign(pssmRecords.size(), 0u);
                shadowKept_.assign(pssmRecords.size(), 0u);
            }
            if (shadowKeptStamps_[index] != shadowKeptStamp_) {
                shadowKeptStamps_[index] = shadowKeptStamp_;
                shadowKept_[index] = casterKept(pssmRecords[index].sceneIndex) ? 1u : 0u;
            }
            return shadowKept_[index] != 0u;
        };
        std::vector<const ShadowCaster *> prefilteredCasters;
        if (prefilterPssm) {
            const auto prefilterStart = std::chrono::steady_clock::now();
            const std::array<float, 4> light{sunDirection_[0], sunDirection_[1], sunDirection_[2],
                                             directionalShadowBias_.extra};
            if (shadowPrefilterRecords_ != shadowRecordBuilds_[1] ||
                std::memcmp(shadowPrefilterLight_.data(), light.data(), sizeof light) != 0) {
                shadowPrefilterRecords_ = shadowRecordBuilds_[1];
                shadowPrefilterLight_ = light;
                if (profile != nullptr) profile->Count("prefilter builds");
                std::vector<ShadowCasterPrefilter::Box> boxes(pssmRecords.size());
                frame.scheduler.Chunks(pssmRecords.size(), 512u, [&](std::size_t, std::size_t first, std::size_t last) {
                    for (std::size_t index = first; index < last; ++index) {
                        const ShadowCaster &caster = pssmRecords[index];
                        ShadowCasterPrefilter::Box &out = boxes[index];
                        out = {0.0f, 0.0f, 0.0f, std::numeric_limits<float>::infinity(),
                               std::numeric_limits<float>::infinity(), std::numeric_limits<float>::infinity()};
                        const sandbox::PhysicsSandboxRenderInstance &instance = *caster.instance;
                        if (caster.sprite || instance.dynamicVehicle || instance.dynamicCloud) continue;
                        const Mesh &mesh = meshes_[instance.meshIndex];
                        const float *center = nullptr, *half = nullptr;
                        if (caster.packed && caster.retained) {
                            const auto &box = worldPackedPositionBoxes_[caster.sceneIndex];
                            if (box[7] != 0.0f) {
                                center = box.data();
                                half = box.data() + 4;
                            }
                        } else if (mesh.hasPositionBox) {
                            center = mesh.positionCenter.data();
                            half = mesh.positionHalf.data();
                        }
                        if (center == nullptr) continue;
                        // The world pose: rows of the rotation, then the
                        // translation (NativeRenderTransformPoint's order).
                        std::array<double, 12> pose{};
                        if (caster.retained) {
                            NativeWorldObjectVisual retainedVisual;
                            if (caster.physicalSource == nullptr) {
                                const auto &retainedPose = nativePackedShadowPass
                                        ? instance.highMipVisualPose : instance.corpusVisualPose;
                                if (!retainedPose) continue;
                                retainedVisual.world = NativeVisualWorldPose(ToMatrix(retainedPose->parentTransform));
                                for (const auto &local : retainedPose->localTransforms) {
                                    retainedVisual.localTransforms.push_back(NativeVisualWorldPose(ToMatrix(local)));
                                }
                            }
                            const NativeShadowCasterLight casterLight{8u, false,
                                    {{-sunDirection_[0], -sunDirection_[1], -sunDirection_[2]}},
                                    directionalShadowBias_.extra};
                            const auto location = BuildNativeShadowCasterSceneLocation(
                                    caster.physicalSource != nullptr ? caster.physicalSource->visual : retainedVisual,
                                    NativeVisualTransform::Pose{{1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0}},
                                    caster.sourceShaderFlags, casterLight);
                            if (!location) continue;
                            for (std::size_t value = 0u; value < 12u; ++value) pose[value] = location->world[value];
                        } else {
                            const glm::mat4 model = NativeDirectionalShadowCasterModel(
                                    ToMatrix(instance.worldTransform), glm::make_vec3(sunDirection_),
                                    caster.sourceShaderFlags, directionalShadowBias_.extra);
                            for (std::size_t axis = 0u; axis < 3u; ++axis) {
                                for (std::size_t k = 0u; k < 3u; ++k) pose[axis * 3u + k] = model[k][axis];
                                pose[9u + axis] = model[3][axis];
                            }
                        }
                        std::array<double, 6> world{};
                        for (std::size_t axis = 0u; axis < 3u; ++axis) {
                            double c = pose[9u + axis], h = 0.0;
                            for (std::size_t k = 0u; k < 3u; ++k) {
                                c += pose[axis * 3u + k] * center[k];
                                h += std::abs(pose[axis * 3u + k]) * half[k];
                            }
                            world[axis] = c;
                            world[3u + axis] = h + 1.0e-4 * (std::abs(c) + h) + 1.0e-3;
                        }
                        if (!std::all_of(world.begin(), world.end(), [](double v) { return std::isfinite(v); }) ||
                            std::abs(world[0]) + std::abs(world[1]) + std::abs(world[2]) > 1.0e7) continue;
                        for (std::size_t value = 0u; value < 6u; ++value) out[value] = static_cast<float>(world[value]);
                    }
                });
                shadowPrefilter_.Build(std::move(boxes), {sunDirection_[0], sunDirection_[1], sunDirection_[2]});
            }
            prefilterPssm = shadowPrefilter_.Size() == pssmRecords.size() && shadowPrefilter_.Begin(rasterProjection);
            if (prefilterPssm && shadowPrefilterMode == 1) {
                shadowPrefilter_.ForEachKept([&](std::size_t index) {
                    if (pssmKept(index)) prefilteredCasters.push_back(&pssmRecords[index]);
                });
            }
            if (profile != nullptr) {
                profile->Count("prefilter us", static_cast<long>(std::chrono::duration_cast<std::chrono::microseconds>(
                                                       std::chrono::steady_clock::now() - prefilterStart).count()));
                profile->Count("prefilter kept", static_cast<long>(prefilteredCasters.size()));
            }
        }
        if (cascade != 0u && lazyPssm && !prefilterPssm) {
            // (No prefilter for this cascade: every record the levels keep.)
            for (std::size_t index = 0u; index < pssmRecords.size(); ++index) {
                if (pssmKept(index)) prefilteredCasters.push_back(&pssmRecords[index]);
            }
        }
        const std::vector<const ShadowCaster *> &pssmCandidates =
                (prefilterPssm && shadowPrefilterMode == 1) || (cascade != 0u && lazyPssm)
                ? prefilteredCasters : builtCasters;
        if (lazyPssm && cascade != 0u && registeredSources != nullptr) {
            const auto sourcesStart = std::chrono::steady_clock::now();
            bool found = false;
            if (prefilterPssm) {
                shadowSourceLookup_.Bind(*worldPlaneCullScene_);
                if (shadowSourceLookup_.Begin(frame.shadows.planes[cascade], frame.mips.active, pssmSkipsOutside)) {
                    std::vector<std::uint32_t> &stamps = shadowSourceStamps_[cascade];
                    stamps.resize(worldPlaneCullScene_->instanceCount, 0u);
                    for (const ShadowCaster *caster : pssmCandidates) {
                        if (caster->sourcesVisibility && caster->sceneIndex < stamps.size() &&
                            shadowSourceLookup_.Of(caster->sceneIndex) == NativeWorldPlaneSourceVisibility::Visible) {
                            stamps[caster->sceneIndex] = shadowSourceStamp_;
                        }
                    }
                    found = true;
                    if (checkShadowSources) {
                        std::vector<std::uint8_t> collected(stamps.size(), 0u);
                        for (const auto *object : CollectNativeWorldPlaneObjects(
                                     *worldPlaneCullScene_, frame.shadows.planes[cascade], &frame.mips.active, pssmSkipsOutside)) {
                            for (const auto source : object->sourceInstanceIndices) collected[source] = 1u;
                        }
                        for (const ShadowCaster *caster : pssmCandidates) {
                            if (!caster->sourcesVisibility || caster->sceneIndex >= stamps.size()) continue;
                            const bool lazy = stamps[caster->sceneIndex] == shadowSourceStamp_;
                            if (lazy == (collected[caster->sceneIndex] != 0u)) continue;
                            std::fprintf(stderr, "shadow sources: cascade %zu scene %u lookup %d, collection %d\n", cascade,
                                         caster->sceneIndex, lazy, !lazy);
                            std::abort();
                        }
                    }
                }
            }
            if (!found) collectShadowSources(cascade);
            cascadeHasSources[cascade] = true;
            shadowSourceCount = registeredSources->size();
            shadowSourceStamps = shadowSourceStamps_[cascade].data();
            if (profile != nullptr) {
                profile->Count("sources us", static_cast<long>(std::chrono::duration_cast<std::chrono::microseconds>(
                                                      std::chrono::steady_clock::now() - sourcesStart).count()));
            }
        }
        // The base cascade's static casters it shows depend on the built
        // list and the base light volume only, which holds still while the
        // vehicle stays inside the static casters' box: kept while those
        // hold the same values. Its other casters select every frame.
        if (cascade == 0u) {
            // Static casters have no mip bindings: every mip level keeps
            // them, so they are listed from the records, and the others
            // from the base cascade's kept list.
            const std::vector<ShadowCaster> &baseRecords = shadowCasterRecords_[0];
            if (shadowBaseLists_ != shadowRecordKeys_[0]) {
                shadowBaseStaticAll_.clear();
                for (std::size_t index = 0u; index < baseRecords.size(); ++index) {
                    if (baseRecords[index].staticEligible)
                        shadowBaseStaticAll_.push_back(static_cast<std::uint32_t>(index));
                }
                shadowBaseLists_ = shadowRecordKeys_[0];
                shadowBaseStaticKey_.clear();
            }
            if (shadowBaseOthersListGeneration_ != shadowBuiltListGenerations_[0] ||
                shadowBaseOthersKey_.empty()) {
                shadowBaseOthers_.clear();
                for (std::size_t index = 0u; index < builtCasters.size(); ++index) {
                    if (!builtCasters[index]->staticEligible) shadowBaseOthers_.push_back(static_cast<std::uint32_t>(index));
                }
                shadowBaseOthersKey_ = shadowBuiltKeys_[0];
                shadowBaseOthersListGeneration_ = shadowBuiltListGenerations_[0];
                ++shadowBaseOthersGeneration_;
            }
            std::vector<std::uint32_t> key = shadowRecordKeys_[0];
            const auto addWords = [&key](const void *data, std::size_t size) {
                const auto *bytes = static_cast<const unsigned char *>(data);
                for (std::size_t offset = 0u; offset < size; offset += 4u) {
                    std::uint32_t word = 0u;
                    std::memcpy(&word, bytes + offset, std::min<std::size_t>(4u, size - offset));
                    key.push_back(word);
                }
            };
            addWords(glm::value_ptr(casterLightViewProjection), 16u * sizeof(float));
            addWords(sunDirection_, 3u * sizeof(float));
            addWords(&directionalShadowBias_.extra, sizeof(float));
            if (key != shadowBaseStaticKey_) {
                constexpr std::size_t ChunkStatic = 512u;
                std::vector<std::vector<std::uint32_t>> shown(
                        (shadowBaseStaticAll_.size() + ChunkStatic - 1u) / ChunkStatic);
                frame.scheduler.Chunks(shadowBaseStaticAll_.size(), ChunkStatic, [&](std::size_t chunk, std::size_t first,
                                                                             std::size_t last) {
                    for (std::size_t index = first; index < last; ++index) {
                        if (casterVisible(baseRecords[shadowBaseStaticAll_[index]])) {
                            shown[chunk].push_back(shadowBaseStaticAll_[index]);
                        }
                    }
                });
                shadowBaseStaticShown_.clear();
                for (const auto &chunk : shown) {
                    shadowBaseStaticShown_.insert(shadowBaseStaticShown_.end(), chunk.begin(), chunk.end());
                }
                shadowBaseStaticKey_ = std::move(key);
                if (profile != nullptr) profile->Count("static selections");
            }
            for (const std::uint32_t index : shadowBaseStaticShown_) {
                staticShadowCasters.push_back(&baseRecords[index]);
            }
        }
        // Candidates select independently: each touches only its own
        // instance's cached leaf box. (The few prefiltered ones in small
        // chunks, so that the workers share them.)
        const std::size_t ChunkCandidates = cascade != 0u && prefilterPssm && shadowPrefilterMode == 1 ? 16u : 256u;
        const std::size_t selectionCount = cascade == 0u ? shadowBaseOthers_.size() : pssmCandidates.size();
        // Overlapping rectangles (a vehicle's parts) restore as one.
        const auto mergeBaseRects = [](std::vector<std::array<std::int32_t, 4>> &rects) {
            for (std::size_t first = 0u; first < rects.size(); ++first) {
                for (std::size_t other = first + 1u; other < rects.size();) {
                    auto &a = rects[first];
                    const auto &b = rects[other];
                    if (a[0] < b[2] && b[0] < a[2] && a[1] < b[3] && b[1] < a[3]) {
                        a = {std::min(a[0], b[0]), std::min(a[1], b[1]), std::max(a[2], b[2]), std::max(a[3], b[3])};
                        rects.erase(rects.begin() + static_cast<std::ptrdiff_t>(other));
                        other = first + 1u;
                    } else {
                        ++other;
                    }
                }
            }
        };
        // The base cascade's other casters that stay put keep their
        // visibility and rectangles while their list and the light's raster
        // hold (see casterVisible and casterRect: neither reads the camera),
        // and a kept map changes only where casters moved, came or left. So,
        // with the map kept, the casters that move are selected and, of
        // those that stay put, the ones reaching the rectangles the map will
        // restore (the same merged rectangles as below): the casters the full
        // selection's draws would keep. The full selection runs otherwise,
        // and makes the cache.
        ShadowBaseSelectionCache &baseCache = shadowBaseSelectionCache_;
        bool baseFast = false;
        if (cascade == 0u && trackBase && shadowBaseKept_ && !staticShadowCasters.empty() && baseCache.valid &&
            baseCache.generation == shadowBaseOthersGeneration_ && baseCache.rasterStamp == shadowBaseRasterStamp_ &&
            CACHED_GETENV("FOREVERVIEWER_NO_BASE_SELECTION_CACHE") == nullptr) {
            ShadowSelection selection;
            std::vector<std::pair<std::uint32_t, ShadowCaster>> chosen;
            bool bounded = true;
            for (const std::uint32_t candidate : baseCache.everyFrame) {
                const ShadowCaster &built = *builtCasters[shadowBaseOthers_[candidate]];
                if (!casterVisible(built)) continue;
                ShadowCaster caster = built;
                if (caster.baseKind == ShadowCaster::BaseRedraw || !casterRect(caster, caster.baseRect) ||
                    caster.baseKind != ShadowCaster::BaseMoving) {
                    bounded = false;
                    break;
                }
                selection.baseMoving.push_back(caster.baseRect);
                chosen.emplace_back(candidate, caster);
            }
            std::vector<std::array<std::int32_t, 4>> restored = shadowBaseMoving_;
            restored.insert(restored.end(), selection.baseMoving.begin(), selection.baseMoving.end());
            mergeBaseRects(restored);
            if (bounded && restored.size() <= 64u && shadowBaseStable_ == baseCache.stableInstances) {
                if (++baseCache.mark == 0u) {
                    std::fill(baseCache.marks.begin(), baseCache.marks.end(), 0u);
                    baseCache.mark = 1u;
                }
                for (const auto &rect : restored) {
                    const std::int32_t lastColumn = std::min((rect[2] - 1) / baseCache.cellSize, baseCache.columns - 1);
                    const std::int32_t lastRow = std::min((rect[3] - 1) / baseCache.cellSize, baseCache.columns - 1);
                    for (std::int32_t row = std::max(rect[1] / baseCache.cellSize, 0); row <= lastRow; ++row) {
                        for (std::int32_t column = std::max(rect[0] / baseCache.cellSize, 0); column <= lastColumn;
                             ++column) {
                            for (const std::uint32_t at : baseCache.cells[static_cast<std::size_t>(
                                         row * baseCache.columns + column)]) {
                                if (baseCache.marks[at] == baseCache.mark) continue;
                                const auto &other = baseCache.stableRects[at];
                                if (!(other[0] < rect[2] && rect[0] < other[2] && other[1] < rect[3] &&
                                      rect[1] < other[3])) continue;
                                baseCache.marks[at] = baseCache.mark;
                                ShadowCaster caster = *builtCasters[shadowBaseOthers_[baseCache.stable[at]]];
                                caster.baseRect = other;
                                chosen.emplace_back(baseCache.stable[at], caster);
                            }
                        }
                    }
                }
                std::sort(chosen.begin(), chosen.end(),
                          [](const auto &a, const auto &b) { return a.first < b.first; });
                for (auto &entry : chosen) selection.casters.push_back(std::move(entry.second));
                for (const std::uint32_t instance : baseCache.stableInstances) shadowBaseSeen_[instance] = baseFrameMark;
                selection.baseStable = baseCache.stableInstances;
                shadowSelections.assign(1u, std::move(selection));
                baseFast = true;
                if (profile != nullptr) profile->Count("base selections kept");
            }
        }
        if (!baseFast) {
        shadowSelections.resize((selectionCount + ChunkCandidates - 1u) / ChunkCandidates);
        frame.scheduler.Chunks(selectionCount, ChunkCandidates, [&](std::size_t chunk,
                std::size_t firstCandidate, std::size_t lastCandidate) {
        ShadowSelection &selection = shadowSelections[chunk];
        selection = {};
        for (std::size_t candidateIndex = firstCandidate; candidateIndex < lastCandidate; ++candidateIndex) {
            if (cascade != 0u) {
                if (casterVisible(*pssmCandidates[candidateIndex])) {
                    selection.pssmCasters.push_back(pssmCandidates[candidateIndex]);
                }
                continue;
            }
            const ShadowCaster &built = *builtCasters[shadowBaseOthers_[candidateIndex]];
            if (!casterVisible(built)) continue;
            ShadowCaster caster = built;
            const auto shadowInstanceIndex = static_cast<std::size_t>(caster.instance - scene_->instances.data());
            if (trackBase) {
                if (caster.baseKind == ShadowCaster::BaseRedraw || !casterRect(caster, caster.baseRect)) {
                    selection.baseUnbounded = true;
                } else if (caster.baseKind == ShadowCaster::BaseMoving) {
                    selection.baseMoving.push_back(caster.baseRect);
                } else {
                    if (shadowBaseSeen_[shadowInstanceIndex] != baseLastFrame) selection.baseCame.push_back(caster.baseRect);
                    shadowBaseSeen_[shadowInstanceIndex] = baseFrameMark;
                    selection.baseStable.push_back(static_cast<std::uint32_t>(shadowInstanceIndex));
                }
            }
            selection.casters.push_back(caster);
        }
        });
        if (cascade == 0u && trackBase && CACHED_GETENV("FOREVERVIEWER_NO_BASE_SELECTION_CACHE") == nullptr) {
            baseCache.valid = false;
            bool bounded = true;
            for (const ShadowSelection &selection : shadowSelections) bounded = bounded && !selection.baseUnbounded;
            if (bounded) {
                baseCache.everyFrame.clear();
                baseCache.stable.clear();
                baseCache.stableInstances.clear();
                baseCache.stableRects.clear();
                for (std::uint32_t candidate = 0u; candidate < shadowBaseOthers_.size(); ++candidate) {
                    const ShadowCaster &built = *builtCasters[shadowBaseOthers_[candidate]];
                    if (built.baseKind != ShadowCaster::BaseStable || built.instance->dynamicVehicle) {
                        baseCache.everyFrame.push_back(candidate);
                        continue;
                    }
                    if (!casterVisible(built)) continue;
                    std::array<std::int32_t, 4> rect{};
                    if (!casterRect(built, rect)) {
                        baseCache.everyFrame.push_back(candidate);
                        continue;
                    }
                    baseCache.stable.push_back(candidate);
                    baseCache.stableInstances.push_back(
                            static_cast<std::uint32_t>(built.instance - scene_->instances.data()));
                    baseCache.stableRects.push_back(rect);
                }
                baseCache.columns = (shadowSize + baseCache.cellSize - 1) / baseCache.cellSize;
                baseCache.cells.assign(static_cast<std::size_t>(baseCache.columns * baseCache.columns), {});
                for (std::uint32_t at = 0u; at < baseCache.stableRects.size(); ++at) {
                    const auto &rect = baseCache.stableRects[at];
                    const std::int32_t lastColumn = std::min((rect[2] - 1) / baseCache.cellSize, baseCache.columns - 1);
                    const std::int32_t lastRow = std::min((rect[3] - 1) / baseCache.cellSize, baseCache.columns - 1);
                    for (std::int32_t row = std::max(rect[1] / baseCache.cellSize, 0); row <= lastRow; ++row) {
                        for (std::int32_t column = std::max(rect[0] / baseCache.cellSize, 0); column <= lastColumn;
                             ++column) {
                            baseCache.cells[static_cast<std::size_t>(row * baseCache.columns + column)].push_back(at);
                        }
                    }
                }
                baseCache.marks.assign(baseCache.stable.size(), 0u);
                baseCache.mark = 0u;
                baseCache.generation = shadowBaseOthersGeneration_;
                baseCache.rasterStamp = shadowBaseRasterStamp_;
                baseCache.valid = true;
            }
        }
        }
        if (profile != nullptr) {
            profile->Count(cascade == 0u ? "select base us" : "select pssm us",
                           static_cast<long>(std::chrono::duration_cast<std::chrono::microseconds>(
                                   std::chrono::steady_clock::now() - selectStart).count()));
        }
        for (const ShadowSelection &selection : shadowSelections) {
            shadowCasters.insert(shadowCasters.end(), selection.casters.begin(), selection.casters.end());
            plan.casters.casters.insert(plan.casters.casters.end(), selection.pssmCasters.begin(),
                                        selection.pssmCasters.end());
        }
        if (deferredClear && staticShadowCasters.empty()) {
            plan.clearWhole = true;
            shadowBaseKept_ = false;
        }
        if (cascade == 0u && !staticShadowCasters.empty()) {
            // The base cascade's static casters keep their depth while the
            // light volume holds still. A LESS depth target ends at each
            // texel's nearest caster in any draw order, so the cached depth
            // plus this frame's moving casters equals drawing them all.
            std::vector<std::uint32_t> key;
            const auto addKey = [&key](const void *data, std::size_t size) {
                const auto *bytes = static_cast<const unsigned char *>(data);
                for (std::size_t offset = 0u; offset < size; offset += 4u) {
                    std::uint32_t word = 0u;
                    std::memcpy(&word, bytes + offset, std::min<std::size_t>(4u, size - offset));
                    key.push_back(word);
                }
            };
            const auto *scenePointer = scene_.get();
            addKey(&scenePointer, sizeof scenePointer);
            addKey(&shadowSize, sizeof shadowSize);
            addKey(glm::value_ptr(casterLightViewProjection), 16u * sizeof(float));
            addKey(frame.shadows.views[cascade].data(), sizeof frame.shadows.views[cascade]);
            addKey(frame.shadows.frusta[cascade].values.data(), sizeof frame.shadows.frusta[cascade].values);
            addKey(sunDirection_, 3u * sizeof(float));
            addKey(&directionalShadowBias_.slope, sizeof(float));
            addKey(&directionalShadowBias_.extra, sizeof(float));
            const float biasUnits = nativeShadowBiasUnits.value_or(0.32768f);
            addKey(&biasUnits, sizeof biasUnits);
            for (const ShadowCaster *caster : staticShadowCasters) {
                key.push_back(static_cast<std::uint32_t>(caster->instance - scene_->instances.data()));
            }
            if (shadowStaticTexture_ == 0u || shadowStaticSize_ != shadowSize) {
                if (SideThread::OnSideThread()) throw std::runtime_error("A texture made on the side thread");
                if (shadowStaticTexture_ != 0u) gpu_->DestroyTexture(shadowStaticTexture_);
                shadowStaticTexture_ = CreateRenderTexture(
                        *gpu_, VK_FORMAT_D16_UNORM, static_cast<std::uint32_t>(shadowSize),
                        static_cast<std::uint32_t>(shadowSize), VK_FILTER_NEAREST,
                        VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, "static shadow casters");
                shadowStaticSize_ = shadowSize;
                shadowStaticKey_.clear();
            }
            const bool staticRebuilt = key != shadowStaticKey_;
            if (baseFast && staticRebuilt) {
                // The whole map redraws: every caster the full selection
                // keeps (the cache's, which stand, and the moving ones).
                std::vector<std::uint8_t> isStable(shadowBaseOthers_.size(), 0u);
                for (std::uint32_t at = 0u; at < baseCache.stable.size(); ++at) isStable[baseCache.stable[at]] = 1u;
                std::vector<ShadowCaster> all;
                std::uint32_t stableAt = 0u;
                for (std::uint32_t candidate = 0u; candidate < shadowBaseOthers_.size(); ++candidate) {
                    const ShadowCaster &built = *builtCasters[shadowBaseOthers_[candidate]];
                    if (isStable[candidate] != 0u) {
                        ShadowCaster caster = built;
                        caster.baseRect = baseCache.stableRects[stableAt++];
                        all.push_back(caster);
                    } else if (casterVisible(built)) {
                        ShadowCaster caster = built;
                        casterRect(caster, caster.baseRect);
                        all.push_back(caster);
                    }
                }
                shadowCasters.swap(all);
            }
            plan.staticCopy = true;
            if (staticRebuilt) {
                if (profile != nullptr) profile->Count("static rebuilds");
                plan.staticRebuild = true;
                plan.staticCasters.casters = staticShadowCasters;
                prepareShadowCasters(plan.staticCasters, cascade, shadowSize, nativePackedShadowPass,
                                     casterLightViewProjection);
                shadowStaticKey_ = std::move(key);
            }
            if (profile != nullptr) profile->Count("static casters", static_cast<long>(staticShadowCasters.size()));
            // The map is kept from the last frame, which drew the static
            // copy and that frame's other casters. Drawn again, a caster
            // that stays put writes nothing new; restored from the copy,
            // a rectangle loses what the casters that left or moved wrote
            // there, and then takes this frame's casters that reach it. So
            // only the rectangles of casters that came, went or moved are
            // restored and the casters reaching them drawn: the same map.
            // Each caster's rectangle covers its world box through the
            // raster projection, widened by two texels; a sprite's box
            // also by how far its quads reach from their points.
            // The selection found the casters' rectangles (see casterRect),
            // which casters came and which stay put.
            bool bounded = orthographic;
            std::vector<std::array<std::int32_t, 4>> dirty;
            std::vector<std::array<std::int32_t, 4>> moving;
            std::vector<std::uint32_t> &stable = shadowBaseNextStable_;
            stable.clear();
            for (const ShadowSelection &selection : shadowSelections) {
                bounded = bounded && !selection.baseUnbounded;
                dirty.insert(dirty.end(), selection.baseCame.begin(), selection.baseCame.end());
                moving.insert(moving.end(), selection.baseMoving.begin(), selection.baseMoving.end());
                stable.insert(stable.end(), selection.baseStable.begin(), selection.baseStable.end());
            }
            bool redraw = staticRebuilt || !shadowBaseKept_ || !bounded;
            if (!redraw) {
                for (const std::uint32_t instanceIndex : shadowBaseStable_) {
                    if (shadowBaseSeen_[instanceIndex] != baseFrameMark) dirty.push_back(shadowBaseRects_[instanceIndex]);
                }
                dirty.insert(dirty.end(), shadowBaseMoving_.begin(), shadowBaseMoving_.end());
                dirty.insert(dirty.end(), moving.begin(), moving.end());
                mergeBaseRects(dirty);
                if (dirty.size() > 64u) redraw = true;
            }
            plan.restoreWhole = redraw;
            if (!redraw) {
                plan.dirty = dirty;
                std::vector<ShadowCaster> reaching;
                for (std::size_t index = 0u; index < shadowCasters.size(); ++index) {
                    const auto &rect = shadowCasters[index].baseRect;
                    if (std::any_of(dirty.begin(), dirty.end(), [&](const auto &other) {
                            return rect[0] < other[2] && other[0] < rect[2] && rect[1] < other[3] && other[1] < rect[3];
                        })) {
                        reaching.push_back(shadowCasters[index]);
                    }
                }
                shadowCasters.swap(reaching);
                if (profile != nullptr) profile->Count("base kept");
            }
            shadowBaseKept_ = bounded;
            shadowBaseStable_.swap(stable);
            shadowBaseMoving_ = std::move(moving);
            staticShadowCasters.clear();
        }
        plan.casters.owned.swap(shadowCasters);
        shadowCasters.clear();
        for (const ShadowCaster &caster : plan.casters.owned) plan.casters.casters.push_back(&caster);
        prepareShadowCasters(plan.casters, cascade, shadowSize, nativePackedShadowPass, casterLightViewProjection);
        if (prefilterPssm && shadowPrefilterMode == 2) {
            for (std::size_t index = 0u; index < plan.casters.casters.size(); ++index) {
                const auto record = static_cast<std::size_t>(plan.casters.casters[index] - pssmRecords.data());
                if (record >= pssmRecords.size() || !shadowPrefilter_.LeftOut(record) ||
                    plan.casters.outside[index] != 0u) continue;
                std::fprintf(stderr, "shadow prefilter: cascade %zu caster %zu (scene %u) left out but draws\n", cascade,
                             index, plan.casters.casters[index]->sceneIndex);
                std::abort();
            }
        }
    }
    // The maps, in order.
    const auto drawStart = std::chrono::steady_clock::now();
    for (std::size_t cascade = 0u; cascade < ShadowCascadeCount; ++cascade) {
        const std::int32_t shadowSize = static_cast<std::int32_t>(
                cascade == 0u ? baseWorldShadowMapSize_ : 1280u);
        const ShadowCascadePlan &plan = cascadePlans[cascade];
        const vk::PassTarget cascadeTarget = TextureTarget(*gpu_, 0u, shadowDepthTextures_[cascade]);
        const auto wholeViewport = [&]() {
            ds.Viewport(0.0f, 0.0f, static_cast<float>(shadowSize), static_cast<float>(shadowSize));
        };
        // Shadow_RenderCaster calls ViewportShrink1PixelBorder after clearing.
        const auto casterViewport = [&]() {
            ds.Viewport(1.0f, 1.0f, static_cast<float>(shadowSize - 2), static_cast<float>(shadowSize - 2));
        };
        // An inactive cascade's map is read as cleared (lit): cleared once,
        // it stays so until a frame draws it again.
        if (!frame.shadows.active[cascade]) {
            if (!shadowCascadeCleared_[cascade]) {
                gpu_->SetTarget(cascadeTarget);
                wholeViewport();
                ds.ClearDepthStencil(true, 1.0f);
                shadowCascadeCleared_[cascade] = true;
            }
            continue;
        }
        shadowCascadeCleared_[cascade] = false;
        gpu_->SetTarget(cascadeTarget);
        wholeViewport();
        const bool deferredClear = cascade == 0u && shadowStaticCacheEnabled;
        if (!deferredClear || plan.clearWhole) ds.ClearDepthStencil(true, 1.0f);
        casterViewport();
        if (plan.staticCopy) {
            if (plan.staticRebuild) {
                gpu_->SetTarget(TextureTarget(*gpu_, 0u, shadowStaticTexture_));
                wholeViewport();
                ds.ClearDepthStencil(true, 1.0f);
                casterViewport();
                recordShadowCasters(plan.staticCasters);
            }
            vk::Image &staticDepth = gpu_->ImageOf(shadowStaticTexture_);
            vk::Image &cascadeDepth = gpu_->ImageOf(shadowDepthTextures_[cascade]);
            if (plan.restoreWhole) {
                gpu_->Blit(staticDepth, 0, 0, shadowSize, shadowSize, cascadeDepth, 0, 0, shadowSize, shadowSize,
                           VK_FILTER_NEAREST, VK_IMAGE_ASPECT_DEPTH_BIT);
            } else {
                for (const auto &rect : plan.dirty) {
                    gpu_->Blit(staticDepth, rect[0], rect[1], rect[2], rect[3], cascadeDepth, rect[0], rect[1],
                               rect[2], rect[3], VK_FILTER_NEAREST, VK_IMAGE_ASPECT_DEPTH_BIT);
                }
            }
            gpu_->SetTarget(cascadeTarget);
            casterViewport();
        }
        recordShadowCasters(plan.casters);
    }
    if (profile != nullptr) {
        profile->Count("draw us", static_cast<long>(std::chrono::duration_cast<std::chrono::microseconds>(
                                          std::chrono::steady_clock::now() - drawStart).count()));
    }
}

}  // namespace foreverviewer
