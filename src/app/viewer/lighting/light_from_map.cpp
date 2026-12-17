#include "app/viewer/draw/glsl_program.h"
#include "app/viewer/draw/material_helpers.h"
#include "app/viewer/draw/render_targets.h"
#include "app/viewer/passes/off_scene.h"
#include "app/viewer/renderer.h"
#include "app/viewer/renderer_internals.h"
#include "app/viewer/renderer_opaque_cells.h"
#include "app/viewer/vehicle_light_from_map.h"
#include "app/viewer/vehicle_particle_emitter_state.h"
#include "format/archive/archive_class_ids.h"
#include "light_from_map_frag.h"
#include "light_from_map_mip_frag.h"
#include "light_from_map_vert.h"
#include "post_vert.h"

#include <cstdlib>
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>

namespace foreverviewer {


bool Renderer::BuildLightFromMapProgram(std::string *error) {
    lightFromMapProgram_.program = BuildGlslProgram(*gpu_, LightFromMapVertexShader, LightFromMapFragmentShader, "light from map", error);
    if (!lightFromMapProgram_.program) return false;
    lightFromMapProgram_.modelSlot = lightFromMapProgram_.program->Uniform("uModel");
    lightFromMapProgram_.worldToLocalSlot = lightFromMapProgram_.program->Uniform("uVehicleWorldToLocal");
    lightFromMapProgram_.cameraCenterHalfSlot = lightFromMapProgram_.program->Uniform("uCameraCenterHalf");
    lightFromMapProgram_.cameraDepthCenterHalfSlot = lightFromMapProgram_.program->Uniform("uCameraDepthCenterHalf");
    lightFromMapProgram_.cameraToWhiteSlot = lightFromMapProgram_.program->Uniform("uCameraToWhite");
    lightFromMapProgram_.subVisualWeightSlot = lightFromMapProgram_.program->Uniform("uSubVisualWeight");
    lightFromMapProgram_.preLightScaleOffsetSlot = lightFromMapProgram_.program->Uniform("uPreLightScaleOffset");
    lightFromMapProgram_.preLightUvIndexSlot = lightFromMapProgram_.program->Uniform("uPreLightUvIndex");
    lightFromMapProgram_.preLightTextureSlot = lightFromMapProgram_.program->Uniform("uPreLightTexture");
    lightFromMapProgram_.packedPreLightSlot = lightFromMapProgram_.program->Uniform("uPackedPreLightAD");
    lightFromMapProgram_.lightGenScaleTransSlot = lightFromMapProgram_.program->Uniform("uLightGenScaleTrans");
    lightFromMapProgram_.rasterOffsetSlot = lightFromMapProgram_.program->Uniform("uRasterOffset");

    lightFromMapProgram_.mipProgram = BuildGlslProgram(*gpu_, PostVertexShader, LightFromMapMipFragmentShader,
                                               "light from map mip", error);
    if (!lightFromMapProgram_.mipProgram) return false;
    lightFromMapProgram_.mipTextureSlot = lightFromMapProgram_.mipProgram->Uniform("uTexture");
    lightFromMapProgram_.mipSourceLevelSlot = lightFromMapProgram_.mipProgram->Uniform("uSourceLevel");
    lightFromMap_.mipVertexInput.Clear();

    constexpr std::uint32_t AtlasSize = VehicleLightFromMapAtlasSize;
    constexpr std::uint32_t AtlasMipCount = VehicleLightFromMapMipCount;
    lightFromMap_.colorTexture = CreateRenderTexture(*gpu_, VK_FORMAT_R8G8B8A8_UNORM, AtlasSize, AtlasSize,
                                                    VK_FILTER_LINEAR, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                                                    "light from map", AtlasMipCount);
    gpu_->Sampling(lightFromMap_.colorTexture).minLod = 0.0f;
    lightFromMap_.mipTexture = CreateRenderTexture(*gpu_, VK_FORMAT_R8G8B8A8_UNORM, AtlasSize / 2u, AtlasSize / 2u,
                                                  VK_FILTER_NEAREST, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                                                  "light from map mips", AtlasMipCount - 1u);
    gpu_->Sampling(lightFromMap_.mipTexture).mipmaps = false;
    lightFromMap_.depthTexture = CreateRenderTexture(*gpu_, Depth24Format(gpu_->GetDevice()), AtlasSize, AtlasSize,
                                                    VK_FILTER_NEAREST, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                                                    "light from map depth");
    return true;
}

// The scene's LightFromMap bitmap parameters: its last LightFromMap bitmap's
// minimum atlas grid and object Y range, found once per scene (each call
// with printParameters, which prints them).
void Renderer::UpdateLightFromMapParameters(bool printParameters) {
    if (lightFromMap_.parametersScene == lists_.sceneGeneration && !printParameters) return;
    lightFromMap_.atlasGrid = 2u;
    lightFromMap_.objectYRange = {0.05f, 5.0f};
    lightFromMap_.visibleFilters = {0x0338u, 0u, 0x1338u, 0x1000u};
    lightFromMap_.parametersScene = lists_.sceneGeneration;
    for (const auto &material : scene_->materials) {
        for (const auto &bitmap : material.bitmaps) {
            if (bitmap.renderClassId != TMNF_CLASS_CPlugBitmapRenderLightFromMap) continue;
            lightFromMap_.atlasGrid = std::max(bitmap.lightFromMapMinimumAtlasGrid.value_or(2u), 1u);
            lightFromMap_.objectYRange = bitmap.lightFromMapObjectYRange.value_or(lightFromMap_.objectYRange);
            lightFromMap_.visibleFilters = bitmap.lightFromMapVisibleFilters.value_or(lightFromMap_.visibleFilters);
            if (printParameters) {
                std::fprintf(stderr, "LightFromMap draw parameters grid=%u objectY=%g,%g filters=%04x,%04x,%04x,%04x "
                             "source=%s\n", lightFromMap_.atlasGrid, lightFromMap_.objectYRange[0],
                             lightFromMap_.objectYRange[1], lightFromMap_.visibleFilters[0], lightFromMap_.visibleFilters[1],
                             lightFromMap_.visibleFilters[2], lightFromMap_.visibleFilters[3], bitmap.sourcePath.c_str());
            }
        }
    }
}

void Renderer::RecordLightFromMapRead(LightFromMapRead &read) {
    if (!read.buffer) {
        read.buffer = std::make_shared<vk::Buffer>(gpu_->Vulkan().Memory(), 64u, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                                   vk::MemoryUse::Readback);
    }
    vk::Image &atlas = gpu_->ImageOf(lightFromMap_.colorTexture);
    VkCommandBuffer commands = gpu_->Outside();
    const VkImageLayout layout = atlas.Layout();
    atlas.Transition(commands, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    VkBufferImageCopy copy{};
    copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 5u, 0u, 1u};
    copy.imageExtent = {4u, 4u, 1u};
    vkCmdCopyImageToBuffer(commands, atlas.Handle(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, read.buffer->Handle(),
                           1u, &copy);
    atlas.Transition(commands, layout == VK_IMAGE_LAYOUT_UNDEFINED ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
                                                                  : layout);
    read.frame = gpu_->CurrentFrame()->Number();
    read.request = lightFromMap_.readFrame;
}

std::array<std::uint8_t, 64u> Renderer::FinishLightFromMapRead(const LightFromMapRead &read) {
    std::array<std::uint8_t, 64u> mip5{};
    if (!read.buffer || read.frame == 0u) return mip5;
    // Waiting for this frame's read runs the frame so far: end the pass.
    if (gpu_->CurrentFrame() != nullptr && gpu_->CurrentFrame()->Number() == read.frame) gpu_->EndPass();
    gpu_->Vulkan().WaitFor(read.frame);
    read.buffer->Invalidate();
    std::memcpy(mip5.data(), read.buffer->Mapped(), mip5.size());
    return mip5;
}

void Renderer::RequestLightFromMapColors(std::uint32_t request, bool rgb,
                                           const std::array<float, 4> &scaleTrans) {
    if (lightFromMap_.reads.size() <= request) lightFromMap_.reads.resize(request + 1u);
    LightFromMapRead &read = lightFromMap_.reads[request][lightFromMap_.readFrame % 3u];
    RecordLightFromMapRead(read);
    read.rgb = rgb;
    read.scaleTrans = scaleTrans;
}

std::optional<VehicleParticleLightFromMapColors> Renderer::ReadLightFromMapColors(std::uint32_t request) {
    if (request >= lightFromMap_.reads.size()) return std::nullopt;
    auto &ring = lightFromMap_.reads[request];
    static const std::uint32_t lag = [] {
        const char *value = std::getenv("FOREVERVIEWER_LIGHT_FROM_MAP_LAG");
        return value != nullptr && std::atoi(value) == 2 ? 2u : 1u;
    }();
    // The read of the request `lag` frames before (the previous frame's by
    // default), else a newer one, else this frame's.
    LightFromMapRead *read = nullptr;
    for (std::uint32_t back = lag; back >= 1u && read == nullptr; --back) {
        LightFromMapRead *candidate = &ring[(lightFromMap_.readFrame + 3u - back) % 3u];
        if (candidate->frame != 0u && candidate->request + back == lightFromMap_.readFrame) read = candidate;
    }
    if (read == nullptr) {
        read = &ring[lightFromMap_.readFrame % 3u];
        if (read->frame == 0u || read->request != lightFromMap_.readFrame) return std::nullopt;
    }
    return NativeVehicleParticleLightFromMapColorsFromMip5(FinishLightFromMapRead(*read), read->rgb,
                                                          read->scaleTrans);
}

void Renderer::ResolveLightFromMapColors() {
    if (!lightFromMap_.colorsPending) return;
    lightFromMap_.colorsPending = false;
    if (lightFromMap_.async) {
        if (auto colors = ReadLightFromMapColors(0u)) vehicleParticle_.lightFromMapColors = *colors;
        return;
    }
    vehicleParticle_.lightFromMapColors =
            NativeVehicleParticleLightFromMapColorsFromMip5(
                    FinishLightFromMapRead(lightFromMap_.pendingRead), mood_.pendingLightFromMapRgb,
                    mood_.pendingLightGenScaleTrans);
}

// The instances a LightFromMap capture may draw whatever the frame (those
// RenderLightFromMap's tests keep but for visibility and mip level), found
// once per scene and lighting: lightFromMap_.candidates. Returns their key.
std::array<std::uintptr_t, 6> Renderer::UpdateLightFromMapCandidates() {
    // CPlugBitmapRender chunk 0x09086003 archives two
    // SPlugVisibleFilters as four Nat16 values held in u32 fields: the
    // item filter (tested, selected), then the shader filter (the car's
    // bitmap's own: Stadium's are (0x0338, 0) and (0x1338, 0x1000)).
    // CHmsViewport::RenderItem applies the item filter here. Do not
    // reinterpret the adjacent tested value as its selected mask.
    const std::uint32_t LightFromMapTestedCategories = lightFromMap_.visibleFilters[0];
    const std::uint32_t LightFromMapSelectedCategories = lightFromMap_.visibleFilters[1];
    const std::uint32_t LightFromMapTestedShaderCategories = lightFromMap_.visibleFilters[2];
    const std::uint32_t LightFromMapSelectedShaderCategories = lightFromMap_.visibleFilters[3];
    const std::array<std::uintptr_t, 6> lightFromMapKey{
            reinterpret_cast<std::uintptr_t>(scene_.get()), scene_->instances.size(), lightMap_.texture,
            reinterpret_cast<std::uintptr_t>(preLightMappings_.data()), textures_.size(),
            static_cast<std::uintptr_t>(lightFromMap_.visibleFilters[0]) |
                    static_cast<std::uintptr_t>(lightFromMap_.visibleFilters[1]) << 16u |
                    static_cast<std::uintptr_t>(lightFromMap_.visibleFilters[2]) << 32u |
                    static_cast<std::uintptr_t>(lightFromMap_.visibleFilters[3]) << 48u};
    if (lightFromMapKey != lightFromMap_.candidatesKey) {
        lightFromMap_.candidates.clear();
        for (std::size_t instanceIndex = 0u; instanceIndex < scene_->instances.size(); ++instanceIndex) {
            const auto &instance = scene_->instances[instanceIndex];
            if (instance.dynamicVehicle || instance.dynamicCloud ||
                (instance.visibleId & LightFromMapTestedCategories) !=
                        (LightFromMapSelectedCategories & LightFromMapTestedCategories) ||
                instance.meshIndex >= geometry_.meshes.size() || instance.meshIndex >= scene_->meshes.size() ||
                instance.materialIndex >= scene_->materials.size()) {
                continue;
            }
            const auto &material = scene_->materials[instance.materialIndex];
            if ((material.shaderVisibleId & LightFromMapTestedShaderCategories) !=
                        (LightFromMapSelectedShaderCategories & LightFromMapTestedShaderCategories) ||
                IsRaceHiddenMaterial(material) || !HasRaceColorMaterialDefinition(material) ||
                material.shaderPath == "Effects\\Media\\Shader\\Invisible.Shader.Gbx" ||
                material.transparent || material.additive) {
                continue;
            }
            lightFromMap_.candidates.push_back(static_cast<std::uint32_t>(instanceIndex));
        }
        lightFromMap_.candidatesKey = lightFromMapKey;
    }
    return lightFromMapKey;
}

// Renders the vehicle's light from map: the nearby world seen from the
// vehicle into the atlas, as at the vehicle pose `sampleVehicleWorldToLocal`.
void Renderer::RenderLightFromMap(vk::DrawState &ds, DrawProfile *const profile, const OffSceneFrame &frame,
                                  const glm::mat4 &sampleVehicleWorldToLocal, bool captureRequested) {
    if (!frame.hasLightFromMap) return;
    gpu_->SetTarget(TextureTarget(*gpu_, lightFromMap_.colorTexture, lightFromMap_.depthTexture));
    ds.Viewport(static_cast<float>(0), static_cast<float>(0), static_cast<float>(128), static_cast<float>(128));
    // Native LightFromMap enables depth testing and writes explicitly.
    // Do not depend on the previous frame having rendered the HUD.
    ds.DepthTest(true);
    ds.DepthWrite(true);
    ds.Scissor(false);
    ds.ClearColor(1.0f, 1.0f, 1.0f, 1.0f);
    ds.ClearDepthStencil(true, 1.0f);
    // D3D's first (top-left) cell occupies the upper-left OpenGL texture
    // quadrant.
    const std::int32_t lightFromMapTileSize = static_cast<std::int32_t>(
            128u / frame.lightFromMapAtlasGrid);
    ds.Viewport(static_cast<float>(0), static_cast<float>(128 - lightFromMapTileSize), static_cast<float>(lightFromMapTileSize), static_cast<float>(lightFromMapTileSize));
    ds.UseProgram(lightFromMapProgram_.program.get());
    ds.SetMatrix4(lightFromMapProgram_.worldToLocalSlot, glm::value_ptr(sampleVehicleWorldToLocal), 1, false);
    ds.SetFloats(lightFromMapProgram_.cameraCenterHalfSlot, glm::value_ptr(frame.lightFromMap.centerHalf), 4u, 1);
    ds.SetFloats(lightFromMapProgram_.cameraDepthCenterHalfSlot, glm::value_ptr(frame.lightFromMap.depthCenterHalf), 2u, 1);
    ds.SetFloats(lightFromMapProgram_.cameraToWhiteSlot, glm::value_ptr(frame.lightFromMap.cameraToWhite), 2u, 1);
    ds.SetFloats(lightFromMapProgram_.lightGenScaleTransSlot, mood_.lightGenScaleTrans, 4u, 1);
    // DXVK submits (0.5, 128.5, 64, -64). The viewer's positive-height
    // GL viewport therefore needs the opposite half-pixel sign on Y.
    const auto nativeLightFromMapRasterOffset =
            NativeLightFromMapRasterOffset(
                    static_cast<std::uint32_t>(lightFromMapTileSize));
    const glm::vec2 lightFromMapRasterOffset{
            nativeLightFromMapRasterOffset[0],
            nativeLightFromMapRasterOffset[1]};
    ds.SetFloats(lightFromMapProgram_.rasterOffsetSlot, glm::value_ptr(lightFromMapRasterOffset), 2u, 1);
    ds.BlendEnable(false);
    // The native generator uses D3DCULL_CCW. The mesh upload preserves
    // that front-face winding, so the corresponding OpenGL state culls
    // back faces. Culling the front set makes the road underside win the
    // capture depth and turns the vehicle light map nearly black.
    ds.CullEnable(true);
    ds.CullFace(VK_CULL_MODE_BACK_BIT);
    // The native D3D9 generator and race viewport both keep LESSEQUAL.
    ds.DepthCompare(VK_COMPARE_OP_LESS_OR_EQUAL);
    const bool lightFromMapCullingDisabled =
            CACHED_GETENV("FOREVERVIEWER_NO_LIGHT_FROM_MAP_CULLING") != nullptr;
    static bool reportedLightFromMapCandidates = false;
    const bool diagnoseLightFromMap =
            !reportedLightFromMapCandidates &&
            CACHED_GETENV("FOREVERVIEWER_LIGHT_FROM_MAP_DIAGNOSTICS") !=
            nullptr;
    std::size_t lightFromMapCandidateCount = 0u;
    // The instances that may draw whatever the frame (those the tests
    // below keep but for visibility and mip level), found once per
    // scene and lighting.
    const std::array<std::uintptr_t, 6> lightFromMapKey = UpdateLightFromMapCandidates();
    // The capture is an orthographic column around the vehicle. An
    // instance whose box lies wholly outside its X/Z extents (widened
    // by the raster offset and a margin) rasterizes nothing there: the
    // candidates are tested in parallel.
    // The candidates that may draw, ascending.
    std::vector<std::uint32_t> &inColumn = lightFromMap_.inColumn;
    inColumn.clear();
    if (lightFromMapCullingDisabled) {
        for (std::size_t candidateIndex = 0u; candidateIndex < lightFromMap_.candidates.size(); ++candidateIndex)
            inColumn.push_back(static_cast<std::uint32_t>(candidateIndex));
    } else {
        const glm::mat3 rotation(sampleVehicleWorldToLocal);
        const glm::mat3 absoluteRotation(glm::abs(rotation[0]), glm::abs(rotation[1]), glm::abs(rotation[2]));
        const float reachX = frame.lightFromMap.centerHalf.z *
                (1.0f + std::abs(lightFromMapRasterOffset.x) + 0.01f) + 0.05f;
        const float reachZ = frame.lightFromMap.centerHalf.w *
                (1.0f + std::abs(lightFromMapRasterOffset.y) + 0.01f) + 0.05f;
        // Static boxes by world cell (BuildOpaqueCells): a cell wholly
        // outside the column leaves out all its members, as their own
        // tests would; the others are tested.
        if (lightFromMap_.cellsKey != lightFromMapKey) {
            lightFromMap_.candidateList.clear();
            for (const std::uint32_t index : lightFromMap_.candidates)
                lightFromMap_.candidateList.push_back(&scene_->instances[index]);
            BuildOpaqueCells(lightFromMap_.cells, lightFromMap_.candidateList, 0u, scene_.get(),
                             [&](std::size_t position, NativeShadowBox *cellBox) {
                const auto &box = instanceWorldBoxes_[lightFromMap_.candidates[position]];
                if (box[3] < 0.0f) return 2;
                *cellBox = {glm::vec3(box[0], box[1], box[2]), glm::vec3(box[3], box[4], box[5])};
                return 1;
            });
            lightFromMap_.cellsKey = lightFromMapKey;
        }
        const auto outsideColumn = [&](const glm::vec3 &worldCenter, const glm::vec3 &worldHalf) {
            const glm::vec3 center = glm::vec3(sampleVehicleWorldToLocal * glm::vec4(worldCenter, 1.0f));
            const glm::vec3 half = absoluteRotation * worldHalf;
            return std::abs(center.x - frame.lightFromMap.centerHalf.x) - half.x > reachX ||
                    std::abs(center.z - frame.lightFromMap.centerHalf.y) - half.z > reachZ;
        };
        std::vector<std::uint32_t> &tested = lightFromMap_.tested;
        OpaqueCandidates(lightFromMap_.cells, &tested, [&](const NativeShadowBox &cellBox) {
            return outsideColumn(cellBox.center, cellBox.half);
        });
        for (const std::uint32_t candidateIndex : tested) {
            const auto &box = instanceWorldBoxes_[lightFromMap_.candidates[candidateIndex]];
            if (box[3] >= 0.0f &&
                outsideColumn(glm::vec3(box[0], box[1], box[2]), glm::vec3(box[3], box[4], box[5]))) continue;
            inColumn.push_back(candidateIndex);
        }
    }
    for (const std::uint32_t candidateIndex : inColumn) {
        const std::size_t instanceIndex = lightFromMap_.candidates[candidateIndex];
        const auto &instance = scene_->instances[instanceIndex];
        if (!frame.visibility.VisibleMipsActive(instance)) continue;
        const Mesh &mesh = geometry_.meshes[instance.meshIndex];
        const glm::mat4 model = frame.poses.Model(instance);
        const std::array<float, 4> identityPreLight{
                1.0f, 1.0f, 0.0f, 0.0f};
        const std::array<float, 4> &preLightMapping =
                instanceIndex < preLightMappings_.size()
                ? preLightMappings_[instanceIndex]
                : identityPreLight;
        int preLightUvIndex =
                materials_.preLightUvIndices[instance.materialIndex];
        if (preLightUvIndex < 0 || preLightUvIndex > 2 ||
            (preLightUvIndex == 1 && !mesh.hasUv1) ||
            (preLightUvIndex == 2 && !mesh.hasUv2)) {
            preLightUvIndex = 0;
        }
        const bool generatedPreLight = lightMap_.texture != 0u &&
                materials_.hasPreLightGen[instance.materialIndex] &&
                preLightMapping[0] > 0.0f &&
                preLightMapping[1] > 0.0f;
        const std::int32_t archivedPreLightIndex =
                materials_.lightingTextureIndices[instance.materialIndex];
        const bool archivedPreLight = !generatedPreLight &&
                archivedPreLightIndex >= 0 &&
                static_cast<std::size_t>(archivedPreLightIndex) <
                        textures_.size() &&
                textures_[static_cast<std::size_t>(
                        archivedPreLightIndex)].name != 0u && mesh.hasUv1;
        if (!generatedPreLight && !archivedPreLight) {
            continue;
        }
        if (profile != nullptr) profile->Count("lightfrommap draws");
        if (diagnoseLightFromMap) {
            const auto &sourceMesh =
                    scene_->meshes[instance.meshIndex];
            glm::vec3 localMinimum(
                    std::numeric_limits<float>::max());
            glm::vec3 localMaximum(
                    std::numeric_limits<float>::lowest());
            for (const auto &corner : std::array<glm::vec3, 8>{
                         glm::vec3{sourceMesh.boundsMin.x,
                                   sourceMesh.boundsMin.y,
                                   sourceMesh.boundsMin.z},
                         glm::vec3{sourceMesh.boundsMax.x,
                                   sourceMesh.boundsMin.y,
                                   sourceMesh.boundsMin.z},
                         glm::vec3{sourceMesh.boundsMin.x,
                                   sourceMesh.boundsMax.y,
                                   sourceMesh.boundsMin.z},
                         glm::vec3{sourceMesh.boundsMax.x,
                                   sourceMesh.boundsMax.y,
                                   sourceMesh.boundsMin.z},
                         glm::vec3{sourceMesh.boundsMin.x,
                                   sourceMesh.boundsMin.y,
                                   sourceMesh.boundsMax.z},
                         glm::vec3{sourceMesh.boundsMax.x,
                                   sourceMesh.boundsMin.y,
                                   sourceMesh.boundsMax.z},
                         glm::vec3{sourceMesh.boundsMin.x,
                                   sourceMesh.boundsMax.y,
                                   sourceMesh.boundsMax.z},
                         glm::vec3{sourceMesh.boundsMax.x,
                                   sourceMesh.boundsMax.y,
                                   sourceMesh.boundsMax.z}}) {
                const glm::vec3 local = glm::vec3(
                        sampleVehicleWorldToLocal * model *
                        glm::vec4(corner, 1.0f));
                localMinimum = glm::min(localMinimum, local);
                localMaximum = glm::max(localMaximum, local);
            }
            const bool overlapsTile =
                    localMaximum.x >=
                            frame.lightFromMap.centerHalf.x -
                                    frame.lightFromMap.centerHalf.z &&
                    localMinimum.x <=
                            frame.lightFromMap.centerHalf.x +
                                    frame.lightFromMap.centerHalf.z &&
                    localMaximum.z >=
                            frame.lightFromMap.centerHalf.y -
                                    frame.lightFromMap.centerHalf.w &&
                    localMinimum.z <=
                            frame.lightFromMap.centerHalf.y +
                                    frame.lightFromMap.centerHalf.w &&
                    -localMinimum.y >= frame.lightFromMap.nearDistance &&
                    -localMaximum.y <= frame.lightFromMap.farDistance;
            if (overlapsTile) {
                const auto &material =
                        scene_->materials[instance.materialIndex];
                std::fprintf(
                        stderr,
                        "LightFromMap candidate[%zu] instance=%zu "
                        "mesh=%u material=%u local=(%g,%g,%g)-"
                        "(%g,%g,%g) visible=0x%08x "
                        "shaderVisible=0x%04x block=%s object=%s "
                        "source=%s\n",
                        lightFromMapCandidateCount++, instanceIndex,
                        instance.meshIndex, instance.materialIndex,
                        localMinimum.x, localMinimum.y, localMinimum.z,
                        localMaximum.x, localMaximum.y, localMaximum.z,
                        instance.visibleId, material.shaderVisibleId,
                        instance.provenance.blockName.c_str(),
                        instance.provenance.sceneObjectId.c_str(),
                        material.sourcePath.c_str());
            }
        }
        ds.SetMatrix4(lightFromMapProgram_.modelSlot, glm::value_ptr(model), 1, false);
        const std::array<float, 4> &capturePreLightMapping =
                generatedPreLight ? preLightMapping : identityPreLight;
        ds.SetFloats(lightFromMapProgram_.preLightScaleOffsetSlot, capturePreLightMapping.data(), 4u, 1);
        ds.Set(lightFromMapProgram_.preLightUvIndexSlot, generatedPreLight ? preLightUvIndex : 1);
        ds.SetTexture(lightFromMapProgram_.preLightTextureSlot,
                      generatedPreLight
                      ? lightMap_.texture
                      : textures_[static_cast<std::size_t>(
                                archivedPreLightIndex)].name);
        ds.Set(lightFromMapProgram_.packedPreLightSlot, generatedPreLight && lightMap_.texturePackedAd
                        ? true : false);
        UseMeshInput(ds, mesh, frame.spriteFrame);
        DrawMeshElements(mesh, instance.materialIndex, lightFromMapProgram_.subVisualWeightSlot,
                         frame.subVisualTimeSeconds);
    }
    if (diagnoseLightFromMap) {
        reportedLightFromMapCandidates = true;
    }
    if (captureRequested) {
        if (const char *capturePath =
                    CACHED_GETENV("FOREVERVIEWER_LIGHT_FROM_MAP_CAPTURE")) {
            constexpr std::size_t AtlasSize = 128u;
            const auto texels = gpu_->Read(gpu_->ImageOf(lightFromMap_.colorTexture), 0u, 0u, 0, 0,
                                           AtlasSize, AtlasSize);
            std::vector<unsigned char> pixels(AtlasSize * AtlasSize * 3u);
            for (std::size_t texel = 0u; texel < AtlasSize * AtlasSize; ++texel) {
                std::memcpy(pixels.data() + texel * 3u, texels.data() + texel * 4u, 3u);
            }
            std::ofstream output(capturePath, std::ios::binary);
            if (output) {
                output << "P6\n" << AtlasSize << ' ' << AtlasSize
                       << "\n255\n";
                constexpr std::size_t RowBytes = AtlasSize * 3u;
                for (std::size_t y = AtlasSize; y-- > 0u;) {
                    output.write(reinterpret_cast<const char *>(
                                         pixels.data() + y * RowBytes),
                                 static_cast<std::streamsize>(RowBytes));
                }
            }
        }
    }
    // Generated mipmaps do not match DXVK's byte rounding. Reduce each
    // stored level explicitly, then copy it into the sampled atlas chain.
    ds.UseProgram(lightFromMapProgram_.mipProgram.get());
    ds.SetTexture(lightFromMapProgram_.mipTextureSlot, lightFromMap_.colorTexture);
    ds.Vertices() = lightFromMap_.mipVertexInput;
    ds.Topology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
    ds.DepthTest(false);
    ds.CullEnable(false);
    constexpr std::int32_t LightFromMapAtlasSize = VehicleLightFromMapAtlasSize;
    constexpr std::int32_t LightFromMapMipCount = VehicleLightFromMapMipCount;
    for (std::int32_t destinationLevel = 1;
         destinationLevel < LightFromMapMipCount;
         ++destinationLevel) {
        const std::int32_t destinationSize =
                LightFromMapAtlasSize >> destinationLevel;
        gpu_->SetTarget(TextureTarget(*gpu_, lightFromMap_.mipTexture, 0u,
                                      static_cast<std::uint32_t>(destinationLevel - 1)));
        ds.Viewport(static_cast<float>(0), static_cast<float>(0), static_cast<float>(destinationSize), static_cast<float>(destinationSize));
        ds.Set(lightFromMapProgram_.mipSourceLevelSlot, destinationLevel - 1);
        ds.Draw(3u);
        gpu_->CopyImage(gpu_->ImageOf(lightFromMap_.mipTexture), static_cast<std::uint32_t>(destinationLevel - 1),
                        0u, 0, 0, gpu_->ImageOf(lightFromMap_.colorTexture),
                        static_cast<std::uint32_t>(destinationLevel), 0u, 0, 0,
                        static_cast<std::uint32_t>(destinationSize), static_cast<std::uint32_t>(destinationSize));
    }
    if (!vehicleParticle_.lightFromMapColorsOverridden && lightFromMap_.async) {
        // Read back without waiting (see RequestLightFromMapColors).
        const std::uint32_t request = captureRequested ? 0u : ++lightFromMap_.readRequest;
        RequestLightFromMapColors(request, mood_.vehicleRgbLightFromMap,
                                  {mood_.lightGenScaleTrans[0], mood_.lightGenScaleTrans[1], mood_.lightGenScaleTrans[2],
                                   mood_.lightGenScaleTrans[3]});
        if (captureRequested) {
            lightFromMap_.colorsPending = true;
        } else if (auto colors = ReadLightFromMapColors(request)) {
            vehicleParticle_.lightFromMapColors = *colors;
        }
    } else if (!vehicleParticle_.lightFromMapColorsOverridden && captureRequested) {
        // The live colors are first read when particles draw; copying
        // them into a buffer now lets the GPU finish this capture
        // meanwhile instead of stalling the CPU on it here.
        RecordLightFromMapRead(lightFromMap_.pendingRead);
        lightFromMap_.colorsPending = true;
        mood_.pendingLightFromMapRgb = mood_.vehicleRgbLightFromMap;
        mood_.pendingLightGenScaleTrans = {mood_.lightGenScaleTrans[0], mood_.lightGenScaleTrans[1],
                                      mood_.lightGenScaleTrans[2], mood_.lightGenScaleTrans[3]};
    } else if (!vehicleParticle_.lightFromMapColorsOverridden) {
        std::array<std::uint8_t, 4u * 4u * 4u> mip5{};
        const auto texels = gpu_->Read(gpu_->ImageOf(lightFromMap_.colorTexture), 5u, 0u, 0, 0, 4u, 4u);
        std::memcpy(mip5.data(), texels.data(), mip5.size());
        vehicleParticle_.lightFromMapColors =
                NativeVehicleParticleLightFromMapColorsFromMip5(
                        mip5, mood_.vehicleRgbLightFromMap,
                        {mood_.lightGenScaleTrans[0], mood_.lightGenScaleTrans[1],
                         mood_.lightGenScaleTrans[2], mood_.lightGenScaleTrans[3]});
    }
    ds.DepthTest(true);
    ds.DepthCompare(VK_COMPARE_OP_LESS_OR_EQUAL);
    ds.CullEnable(true);
    ds.CullFace(VK_CULL_MODE_BACK_BIT);
}

}  // namespace foreverviewer
