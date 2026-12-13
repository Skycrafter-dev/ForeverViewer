#include "app/viewer/cloud_composition.h"
#include "app/viewer/clouds/cloud_cull.h"
#include "app/viewer/draw/sprite_sorting.h"
#include "app/viewer/draw/world_vertex_layout.h"
#include "app/viewer/frame/frame_camera.h"
#include "app/viewer/frame/frame_context.h"
#include "app/viewer/frame/frame_scheduler.h"
#include "app/viewer/frame/instance_poses.h"
#include "app/viewer/native_cloud_light_occ.h"
#include "app/viewer/native_cloud_visibility.h"
#include "app/viewer/renderer_internals.h"
#include "app/viewer/renderer_mesh.h"
#include "app/viewer/renderer_shared.h"
#include "engine/rendering/native_sprite_geometry.h"

#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <limits>

namespace foreverviewer {


// The clouds' leaves up to the first without bounds, their poses made
// in parallel.
CloudCull Renderer::BuildCloudCull(const FrameScheduler &scheduler, const InstancePoses &instancePoses) const {
    std::size_t cloudLeafCount = 0u;
    for (const auto *instance : lists_.drawFrameLists.clouds) {
        if (instance->meshIndex >= scene_->meshes.size() ||
            instance->cloudRootIndex >= NativeCloudVisibility::RootCount) break;
        const auto &mesh = scene_->meshes[instance->meshIndex];
        if (!mesh.boundsCenter || !mesh.boundsHalfExtents) break;
        ++cloudLeafCount;
    }
    CloudCull cull;
    cull.leaves.resize(cloudLeafCount);
    scheduler.Chunks(cloudLeafCount, 32u, [&](std::size_t, std::size_t firstCloud, std::size_t lastCloud) {
        for (std::size_t cloudIndex = firstCloud; cloudIndex < lastCloud; ++cloudIndex) {
            const auto *instance = lists_.drawFrameLists.clouds[cloudIndex];
            const auto &mesh = scene_->meshes[instance->meshIndex];
            const auto &center = *mesh.boundsCenter;
            const auto &half = *mesh.boundsHalfExtents;
            cull.leaves[cloudIndex] = {instance->cloudRootIndex,
                    {center.x, center.y, center.z, half.x, half.y, half.z},
                    instancePoses.CloudLocalPose(*instance)};
        }
    });
    if (!lists_.drawFrameLists.clouds.empty() && cull.leaves.size() == lists_.drawFrameLists.clouds.size()) {
        cull.hierarchy = NativeCloudVisibility::Build(cull.leaves);
    }
    return cull;
}

// The clouds' light occlusion capture: the clouds seen from the sun, which
// the world's receivers darken by. Returns whether it was drawn.
bool Renderer::CaptureCloudLightOcclusion(vk::DrawState &ds, const FrameContext &frame, const FrameScheduler &scheduler,
                                          const CloudCull &cloudCull) {
    bool cloudLightOccReady = false;
    if (!lists_.drawFrameLists.clouds.empty() && cloudLightOcc_.texture != 0u) {
        const auto *firstCloud = lists_.drawFrameLists.clouds.front();
        const std::int32_t maskIndex =
                firstCloud->materialIndex <
                        materials_.occlusionTextureIndices.size()
                ? materials_.occlusionTextureIndices[firstCloud->materialIndex]
                : -1;
        const std::int32_t atlasIndex =
                firstCloud->materialIndex < materials_.textureIndices.size()
                ? materials_.textureIndices[firstCloud->materialIndex] : -1;
        NativeCloudLightOccParameters lightOccParameters;
        if (firstCloud->materialIndex < scene_->materials.size()) {
            const auto &material =
                    scene_->materials[firstCloud->materialIndex];
            for (const auto &bitmap : material.bitmaps) {
                if (!bitmap.lightOccProjectionExtent &&
                    !bitmap.lightOccUnderBlend) {
                    continue;
                }
                lightOccParameters = NativeCloudLightOccArchiveParameters(
                        bitmap.lightOccProjectionExtent,
                        bitmap.lightOccUnderBlend);
                break;
            }
        }
        const NativeCloudLightOccProjectionScales lightOccProjectionScales =
                NativeCloudLightOccMatchedProjectionScales(
                        lightOccParameters.projectionExtentDegrees);
        const auto lightCamera = NativeCloudLightOcc::MakeCamera(
                NativeCloudLightOcc::LightOrientation(
                        {mood_.sunDirection[0], mood_.sunDirection[1], mood_.sunDirection[2]}),
                {frame.camera.position.x, frame.camera.position.y, frame.camera.position.z},
                lightOccParameters.projectionExtentDegrees, frame.camera.cloudFrustum);
        if (maskIndex >= 0 && atlasIndex >= 0 &&
            static_cast<std::size_t>(maskIndex) < textures_.size() &&
            static_cast<std::size_t>(atlasIndex) < textures_.size()) {
            gpu_->SetTarget(TextureTarget(*gpu_, cloudLightOcc_.texture));
            ds.Viewport(static_cast<float>(0), static_cast<float>(0), static_cast<float>(cloudLightOcc_.targetSize), static_cast<float>(cloudLightOcc_.targetSize));
            ds.ColorMask(true, true, true, true);
            ds.DepthTest(false);
            ds.DepthWrite(false);
            ds.ScissorEnable(false);
            ds.CullEnable(false);
            ds.BlendEnable(false);
            ds.ClearColor(1.0f, 1.0f, 1.0f, 1.0f);

            const glm::vec3 lightForward = glm::normalize(
                    glm::make_vec3(mood_.sunDirection));
            glm::vec3 lightRight = glm::cross(
                    lightForward, glm::vec3(0.0f, 1.0f, 0.0f));
            if (glm::dot(lightRight, lightRight) < 1e-8f) {
                lightRight = glm::vec3(1.0f, 0.0f, 0.0f);
            } else {
                lightRight = glm::normalize(lightRight);
            }
            const glm::vec3 lightUp = glm::normalize(
                    glm::cross(lightRight, lightForward));
            ds.UseProgram(cloudLightOccProgram_.program.get());
            ds.Set(cloudLightOccProgram_.inverseViewportSlot, 1.0f / static_cast<float>(cloudLightOcc_.targetSize), 1.0f / static_cast<float>(cloudLightOcc_.targetSize));
            ds.SetFloats(cloudLightOccProgram_.cameraPositionSlot, glm::value_ptr(frame.camera.position), 3u, 1);
            // TexRender_LightOcc expands the point clouds with the light
            // camera's billboard basis, not the race camera's view basis.
            ds.SetFloats(cloudLightOccProgram_.cameraRightSlot, glm::value_ptr(lightRight), 3u, 1);
            ds.SetFloats(cloudLightOccProgram_.cameraUpSlot, glm::value_ptr(lightUp), 3u, 1);
            ds.SetFloats(cloudLightOccProgram_.rightSlot, glm::value_ptr(lightRight), 3u, 1);
            ds.SetFloats(cloudLightOccProgram_.upSlot, glm::value_ptr(lightUp), 3u, 1);
            ds.SetFloats(cloudLightOccProgram_.forwardSlot, glm::value_ptr(lightForward), 3u, 1);
            ds.Set(cloudLightOccProgram_.cotHalfFovSlot, lightOccProjectionScales.producer);
            ds.Set(cloudLightOccProgram_.underBlendSlot, lightOccParameters.underBlend);
            // Native events 771..813 bind the same non-anisotropic sampler
            // resource 435 here as CloudsPC2 later uses for the atlas.
            ds.SetTexture(cloudLightOccProgram_.atlasTextureSlot, textures_[atlasIndex].name, cloudAtlasSampler_);
            ds.BlendEnable(true);
            ds.BlendFunc(VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA);
            ds.CullEnable(false);
            std::vector<std::uint8_t> cloudVisibility;
            if (cloudCull.hierarchy) {
                cloudVisibility = NativeCloudVisibility::Cull(cloudCull.leaves,
                        *cloudCull.hierarchy, lightCamera.view,
                        NativeWorldFrustum{false, lightCamera.frustum});
            }
            // Each cloud's bounds, tests and sprite order are made in
            // parallel; this thread draws the clouds in order.
            struct CloudLightOccDraw {
                bool drawn = false;
                glm::mat4 model{1.0f};
                glm::vec3 fadeMinimum{0.0f};
                glm::vec3 inverseExtent{0.0f};
                NativeVisualTransform::Pose modelView{};
                NativeVisualTransform::Matrix clip{};
            };
            std::vector<CloudLightOccDraw> cloudLightOccDraws(lists_.drawFrameLists.clouds.size());
            // Each prepared cloud's sprite sort keys, made with its bounds.
            std::vector<std::vector<float>> &cloudLightOccKeys = cloudLightOcc_.sortKeys;
            if (cloudLightOccKeys.size() < lists_.drawFrameLists.clouds.size()) cloudLightOccKeys.resize(lists_.drawFrameLists.clouds.size());
            scheduler.Chunks(lists_.drawFrameLists.clouds.size(), 16u, [&](std::size_t, std::size_t firstCloud, std::size_t lastCloud) {
            for (std::size_t cloudIndex = firstCloud; cloudIndex < lastCloud; ++cloudIndex) {
                const auto *instance = lists_.drawFrameLists.clouds[cloudIndex];
                if (instance->meshIndex >= geometry_.meshes.size()) {
                    continue;
                }
                const Mesh &mesh = geometry_.meshes[instance->meshIndex];
                const glm::mat4 model = frame.poses.Model(*instance);
                const auto &sourceMesh = scene_->meshes[instance->meshIndex];
                const bool preparedSprite = mesh.spritePositionStream;
                const bool nativeVisibility = preparedSprite && cloudVisibility.size() == lists_.drawFrameLists.clouds.size();
                if (nativeVisibility && !cloudVisibility[cloudIndex]) continue;
                std::array<glm::vec3, 8u> lightBounds{};
                glm::vec3 lightMinimum(std::numeric_limits<float>::max());
                glm::vec3 lightMaximum(std::numeric_limits<float>::lowest());
                float maximumDiameter = 0.0f;
                for (std::size_t vertexIndex = 0u;
                     vertexIndex < sourceMesh.vertices.size();
                     vertexIndex += 4u) {
                    const auto &vertex = sourceMesh.vertices[vertexIndex];
                    const glm::vec3 center = glm::vec3(
                            model * glm::vec4(vertex.position.x,
                                              vertex.position.y,
                                              vertex.position.z, 1.0f));
                    lightMinimum = glm::min(lightMinimum, center);
                    lightMaximum = glm::max(lightMaximum, center);
                    const float ratio = vertex.normal.z;
                    float diameter = vertex.normal.x;
                    if (ratio < 0.999f) {
                        if (ratio >= 0.001f) {
                            diameter /= ratio;
                        }
                    } else {
                        diameter *= ratio;
                    }
                    maximumDiameter = std::max(maximumDiameter, diameter);
                }
                const glm::vec3 fadeMinimum = lightMinimum;
                const glm::vec3 fadeMaximum = lightMaximum;
                // Keep center bounds for the legacy fade mapping. Prepared
                // sprites use the stored native hierarchy for visibility.
                const glm::vec3 visualExtent(maximumDiameter * 0.5f);
                lightMinimum -= visualExtent;
                lightMaximum += visualExtent;
                float cameraMinimumX =
                        std::numeric_limits<float>::max();
                float cameraMaximumX =
                        std::numeric_limits<float>::lowest();
                float cameraMinimumY =
                        std::numeric_limits<float>::max();
                float cameraMaximumY =
                        std::numeric_limits<float>::lowest();
                float cameraMinimumDepth =
                        std::numeric_limits<float>::max();
                float cameraMaximumDepth =
                        std::numeric_limits<float>::lowest();
                for (unsigned corner = 0u; corner < 8u; ++corner) {
                    lightBounds[corner] = glm::vec3(
                            (corner & 1u) != 0u ? lightMaximum.x
                                                : lightMinimum.x,
                            (corner & 2u) != 0u ? lightMaximum.y
                                                : lightMinimum.y,
                            (corner & 4u) != 0u ? lightMaximum.z
                                                : lightMinimum.z) - frame.camera.position;
                    cameraMinimumX = std::min(
                            cameraMinimumX,
                            glm::dot(lightBounds[corner], frame.camera.right));
                    cameraMaximumX = std::max(
                            cameraMaximumX,
                            glm::dot(lightBounds[corner], frame.camera.right));
                    cameraMinimumY = std::min(
                            cameraMinimumY,
                            glm::dot(lightBounds[corner], frame.camera.up));
                    cameraMaximumY = std::max(
                            cameraMaximumY,
                            glm::dot(lightBounds[corner], frame.camera.up));
                    cameraMinimumDepth = std::min(
                            cameraMinimumDepth,
                            glm::dot(lightBounds[corner], frame.camera.forward));
                    cameraMaximumDepth = std::max(
                            cameraMaximumDepth,
                            glm::dot(lightBounds[corner], frame.camera.forward));
                }
                const float cameraTanHalfFov =
                        frame.camera.frustum[4];
                const float cameraAspect =
                        static_cast<float>(frame.width) /
                        static_cast<float>(frame.height);
                // Nonordinary sprites without retained native geometry keep
                // their legacy path; it must not prefilter prepared sprites.
                if (!nativeVisibility && !NativeCloudLightOccFrustumIntersects(
                            cameraMinimumX / cameraAspect,
                            cameraMaximumX / cameraAspect,
                            cameraMinimumY, cameraMaximumY,
                            cameraMinimumDepth, cameraMaximumDepth,
                            cameraTanHalfFov,
                            0.2f, 50000.0f)) {
                    continue;
                }
                const float tanHalfFov = preparedSprite
                        ? lightCamera.frustum[4] : std::tan(glm::radians(15.0f));
                float minimumX = std::numeric_limits<float>::max();
                float maximumX = std::numeric_limits<float>::lowest();
                float minimumY = std::numeric_limits<float>::max();
                float maximumY = std::numeric_limits<float>::lowest();
                float minimumDepth = std::numeric_limits<float>::max();
                float maximumDepth = std::numeric_limits<float>::lowest();
                for (const auto &corner : lightBounds) {
                    minimumX = std::min(minimumX,
                                        glm::dot(corner, lightRight));
                    maximumX = std::max(maximumX,
                                        glm::dot(corner, lightRight));
                    minimumY = std::min(minimumY,
                                        glm::dot(corner, lightUp));
                    maximumY = std::max(maximumY,
                                        glm::dot(corner, lightUp));
                    minimumDepth = std::min(minimumDepth,
                            glm::dot(corner, lightForward));
                    maximumDepth = std::max(maximumDepth,
                            glm::dot(corner, lightForward));
                }
                // The prepared producer inherits the scene camera's depth
                // range. Nonordinary sprite modes retain their legacy path.
                if (!nativeVisibility && !NativeCloudLightOccFrustumIntersects(
                            minimumX, maximumX, minimumY, maximumY,
                            minimumDepth, maximumDepth, tanHalfFov,
                            preparedSprite ? lightCamera.frustum[2] : 0.1f,
                            preparedSprite ? lightCamera.frustum[5] : 51200.0f)) {
                    continue;
                }
                const auto fadeMapping = NativeCloudLightOccFadeBounds(
                        {fadeMinimum.x, fadeMinimum.y, fadeMinimum.z},
                        {fadeMaximum.x, fadeMaximum.y, fadeMaximum.z});
                CloudLightOccDraw &draw = cloudLightOccDraws[cloudIndex];
                draw.drawn = true;
                draw.model = model;
                draw.fadeMinimum = fadeMinimum;
                draw.inverseExtent = {fadeMapping.inverseExtent[0], fadeMapping.inverseExtent[1],
                                      fadeMapping.inverseExtent[2]};
                if (preparedSprite) {
                    draw.modelView = frame.poses.ModelView(*instance, model, lightCamera.view);
                    draw.clip = NativeVisualTransform::Project(draw.modelView, lightCamera.projection);
                    SpriteSortKeys(sourceMesh, draw.modelView, instance->dynamicCloud,
                                   &cloudLightOccKeys[cloudIndex]);
                }
            }
            });
            for (std::size_t cloudIndex = 0; cloudIndex < lists_.drawFrameLists.clouds.size(); ++cloudIndex) {
                const CloudLightOccDraw &draw = cloudLightOccDraws[cloudIndex];
                if (!draw.drawn) continue;
                const auto *instance = lists_.drawFrameLists.clouds[cloudIndex];
                const Mesh &mesh = geometry_.meshes[instance->meshIndex];
                const auto &sourceMesh = scene_->meshes[instance->meshIndex];
                const glm::mat4 &model = draw.model;
                const bool preparedSprite = mesh.spritePositionStream;
                ds.Set(cloudLightOccProgram_.spritePreparedSlot, preparedSprite);
                ds.SetFloats(cloudLightOccProgram_.fadeBoundsMinimumSlot, glm::value_ptr(draw.fadeMinimum), 3u, 1);
                ds.SetFloats(cloudLightOccProgram_.fadeBoundsInverseExtentSlot, glm::value_ptr(draw.inverseExtent), 3u, 1);
                ds.SetMatrix4(cloudLightOccProgram_.modelSlot, glm::value_ptr(model), 1, false);
                // Sprites whose quads hold one point expand on the GPU.
                const bool spriteExpand = preparedSprite && mesh.spriteShared;
                ds.Set(cloudLightOccProgram_.spriteExpandSlot, spriteExpand);
                if (preparedSprite) {
                    const auto &modelView = draw.modelView;
                    // Native matrices are row-major; transpose only their GL upload.
                    ds.SetMatrix4(cloudLightOccProgram_.visualProjectionSlot, draw.clip.data(), 1, true);
                    const auto axes = NativeSpriteGeometry::Initialize(modelView, 0x43u, 1u);
                    if (spriteExpand) {
                        const std::array<float, 8> spriteAxes{axes.height[0], axes.height[1], axes.height[2], 0.0f,
                                                              axes.width[0], axes.width[1], axes.width[2], 0.0f};
                        ds.SetFloats(cloudLightOccProgram_.spriteAxesSlot, spriteAxes.data(), 4u, 2);
                    }
                    std::vector<NativeSpriteGeometry::Vector> positions(spriteExpand ? 0u : sourceMesh.vertices.size());
                    constexpr std::array<unsigned, 4> PerimeterToNative{0u, 1u, 3u, 2u};
                    for (std::size_t first = 0; first < positions.size(); first += 4u) {
                        const auto &point = sourceMesh.vertices[first];
                        const auto quad = NativeSpriteGeometry::Expand(axes,
                                {point.position.x, point.position.y, point.position.z},
                                point.normal.x, point.normal.z);
                        for (unsigned corner = 0; corner < 4; ++corner) {
                            positions[first + corner] = quad[PerimeterToNative[corner]];
                        }
                    }
                    const auto &keys = cloudLightOccKeys[cloudIndex];
                    UploadSortedSprites(ds, &geometry_.meshes[instance->meshIndex], scene_->meshes[instance->meshIndex],
                                        keys.data(), keys.size(), frame.spriteFrame);
                    UseMeshInput(ds, mesh, frame.spriteFrame);
                    if (!spriteExpand) {
                        const vk::RingSpan positionSpan =
                                ds.Stream(positions.data(), positions.size() * sizeof(positions[0]), 4u);
                        ds.Vertices().buffers[SpritePositionBinding] = positionSpan.buffer;
                        ds.Vertices().offsets[SpritePositionBinding] = positionSpan.offset;
                    }
                } else {
                    SortLegacySpriteMesh(ds, &mesh, mesh.sprite, sourceMesh, model, lightForward,
                                         frame.camera.position, frame.spriteFrame);
                    UseMeshInput(ds, mesh, frame.spriteFrame);
                }
                ds.Topology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
                ds.DrawIndexed(mesh.indexCount);
            }
            ds.UseProgram(cloudLightOccProgram_.copyProgram.get());
            ds.SetTexture(cloudLightOccProgram_.copyTextureSlot, textures_[maskIndex].name);
            ds.Vertices() = cloudLightOcc_.vertexInput;
            ds.BlendEnable(true);
            ds.BlendFunc(VK_BLEND_FACTOR_DST_COLOR, VK_BLEND_FACTOR_ZERO);
            ds.Draw(3u);
            cloudLightOccReady = true;
            if (const char *capturePath = CACHED_GETENV(
                        "FOREVERVIEWER_CLOUD_LIGHT_OCC_CAPTURE")) {
                const std::size_t Size =
                        static_cast<std::size_t>(cloudLightOcc_.targetSize);
                const auto texels = gpu_->Read(gpu_->ImageOf(cloudLightOcc_.texture), 0u, 0u, 0, 0,
                                               static_cast<std::uint32_t>(Size), static_cast<std::uint32_t>(Size));
                std::vector<unsigned char> pixels(Size * Size * 3u);
                for (std::size_t texel = 0u; texel < Size * Size; ++texel) {
                    std::memcpy(pixels.data() + texel * 3u, texels.data() + texel * 4u, 3u);
                }
                std::ofstream output(capturePath, std::ios::binary);
                if (output) {
                    output << "P6\n" << Size << ' ' << Size << "\n255\n";
                    const std::size_t RowBytes = Size * 3u;
                    for (std::size_t y = Size; y-- > 0u;) {
                        output.write(reinterpret_cast<const char *>(
                                             pixels.data() + y * RowBytes),
                                     static_cast<std::streamsize>(RowBytes));
                    }
                }
            }

            glm::mat4 lightView(1.0f);
            lightView[0] = glm::vec4(lightRight.x, lightUp.x,
                                     lightForward.x, 0.0f);
            lightView[1] = glm::vec4(lightRight.y, lightUp.y,
                                     lightForward.y, 0.0f);
            lightView[2] = glm::vec4(lightRight.z, lightUp.z,
                                     lightForward.z, 0.0f);
            lightView[3] = glm::vec4(-glm::dot(lightRight, frame.camera.position),
                                     -glm::dot(lightUp, frame.camera.position),
                                     -glm::dot(lightForward, frame.camera.position),
                                     1.0f);
            glm::mat4 lightProjection(0.0f);
            const float cotHalfFov = lightOccProjectionScales.consumer;
            lightProjection[0][0] = cotHalfFov;
            lightProjection[1][1] = cotHalfFov;
            lightProjection[2][2] = 1.0f;
            lightProjection[2][3] = 1.0f;
            const glm::mat4 clip = lightProjection * lightView;
            glm::mat4 textureBias(1.0f);
            constexpr auto lightOccTextureBias = NativeCloudLightOccTextureBias();
            textureBias[0][0] = lightOccTextureBias[0];
            textureBias[1][1] = lightOccTextureBias[1];
            textureBias[3][0] = lightOccTextureBias[2];
            textureBias[3][1] = lightOccTextureBias[3];
            frame.legacyCloudLightOccProjection = textureBias * clip;
            frame.cloudLightOccWorldProjection = NativeCloudLightOcc::WorldProjection(lightCamera);
            gpu_->SetTarget(TextureTarget(*gpu_, targets_.sceneColorTexture, targets_.sceneDepthTexture));
            ds.Viewport(static_cast<float>(0), static_cast<float>(0), static_cast<float>(frame.width), static_cast<float>(frame.height));
            ds.DepthTest(true);
            ds.DepthWrite(true);
            ds.BlendEnable(false);
            ds.UseProgram(worldProgram_.program.get());
            ds.Set(worldProgram_.inverseViewportSlot, 1.0f / static_cast<float>(frame.width), 1.0f / static_cast<float>(frame.height));
            ds.SetMatrix4(worldProgram_.cloudLightOccProjectionSlot, glm::value_ptr(frame.legacyCloudLightOccProjection), 1, false);
            // Constant 47 reads the active directional light's base RGB and
            // retained weather parameter, with factor 1 (009ba060).
            ds.SetFloats(worldProgram_.cloudLightOccColorSlot, cloudLightOcc_.color, 3u, 1);
        }
    }
    return cloudLightOccReady;
}

}  // namespace foreverviewer
