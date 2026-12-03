#include "app/viewer/renderer.h"

#include "app/viewer/cloud_composition.h"
#include "app/viewer/draw/material_helpers.h"
#include "app/viewer/draw/material_samplers.h"
#include "app/viewer/draw/render_targets.h"
#include "app/viewer/draw/sprite_sorting.h"
#include "app/viewer/draw/texture_upload.h"
#include "app/viewer/draw/world_vertex_layout.h"
#include "app/viewer/draw_profile.h"
#include "app/viewer/frame/frame_camera.h"
#include "app/viewer/frame/frame_clock.h"
#include "app/viewer/frame/frame_context.h"
#include "app/viewer/frame/frame_scheduler.h"
#include "app/viewer/frame/instance_poses.h"
#include "app/viewer/frame/instance_table.h"
#include "app/viewer/frame/instance_visibility.h"
#include "app/viewer/frame/mip_selection.h"
#include "app/viewer/frame/sub_visual_animation.h"
#include "app/viewer/frame_side_work.h"
#include "app/viewer/hud_layout.h"
#include "app/viewer/hud_speed_distance.h"
#include "app/viewer/hud_timer.h"
#include "app/viewer/instance_derived_values.h"
#include "app/viewer/lighting/local_lights.h"
#include "app/viewer/native_bink_texture.h"
#include "app/viewer/native_camera_projection.h"
#include "app/viewer/native_cloud_light_occ.h"
#include "app/viewer/native_cloud_motion.h"
#include "app/viewer/native_cloud_visibility.h"
#include "app/viewer/native_colors_arithmetic.h"
#include "app/viewer/native_colors_tile.h"
#include "app/viewer/native_deferred_effects_draw.h"
#include "app/viewer/native_deferred_occlusion.h"
#include "app/viewer/native_deferred_prepass.h"
#include "app/viewer/native_deferred_real_queue.h"
#include "app/viewer/native_packed_geometry.h"
#include "app/viewer/native_render_radix_sort.h"
#include "app/viewer/native_scene_fx_runtime.h"
#include "app/viewer/native_scene_target.h"
#include "app/viewer/native_screen_texture.h"
#include "app/viewer/native_shader_uv.h"
#include "app/viewer/native_texture_post.h"
#include "app/viewer/native_vehicle_raster.h"
#include "app/viewer/native_vehicle_shadow.h"
#include "app/viewer/native_visual_projection.h"
#include "app/viewer/native_water_camera.h"
#include "app/viewer/native_water_coordinates.h"
#include "app/viewer/native_water_eye.h"
#include "app/viewer/native_water_multisample_target.h"
#include "app/viewer/native_water_plane.h"
#include "app/viewer/native_water_row_copy.h"
#include "app/viewer/native_water_stencil.h"
#include "app/viewer/native_water_targets.h"
#include "app/viewer/native_world_resources.h"
#include "app/viewer/native_world_sampler_desc.h"
#include "app/viewer/native_world_specular.h"
#include "app/viewer/native_world_sprite.h"
#include "app/viewer/parity_display.h"
#include "app/viewer/clouds/cloud_cull.h"
#include "app/viewer/draw/instance_recording.h"
#include "app/viewer/draw/main_queue.h"
#include "app/viewer/lighting/headlights.h"
#include "app/viewer/frame/main_view_culling.h"
#include "app/viewer/passes/off_scene.h"
#include "app/viewer/post/scene_fx.h"
#include "app/viewer/post/colors_effect.h"
#include "app/viewer/render_diagnostics.h"
#include "app/viewer/renderer_flares.h"
#include "app/viewer/renderer_internals.h"
#include "app/viewer/renderer_mesh.h"
#include "app/viewer/renderer_resident_window.h"
#include "app/viewer/renderer_shared.h"
#include "app/viewer/renderer_texture.h"
#include "app/viewer/renderer_transparent.h"
#include "app/viewer/renderer_vehicle_shadows.h"
#include "app/viewer/renderer_water_capture.h"
#include "app/viewer/scene/installed_assets.h"
#include "app/viewer/scene_adapter_time.h"
#include "app/viewer/scene_animation_clock.h"
#include "app/viewer/shadows/shadow_cascades.h"
#include "app/viewer/stadium_grass_mapping.h"
#include "app/viewer/standalone_lightmap_baker.h"
#include "app/viewer/vdep_fence.h"
#include "app/viewer/vehicle/light_from_map_camera.h"
#include "app/viewer/vehicle/vehicle_frame.h"
#include "app/viewer/vehicle/vehicle_visual_rig.h"
#include "app/viewer/vehicle_flare_composition.h"
#include "app/viewer/vehicle_light_from_map.h"
#include "app/viewer/vehicle_particle_line.h"
#include "app/viewer/vehicle_particle_sprite.h"
#include "app/viewer/water_height_normal.h"
#include "app/viewer/world_fog.h"
#include "app/viewer/world_light_binding.h"
#include "app/viewer/world_packets.h"
#include "app/viewer/world_texture_units.h"
#include "app/vk/load_profile.h"
#include "engine/rendering/native_shader_bitmap_updates.h"
#include "engine/rendering/native_sprite_geometry.h"
#include "engine/rendering/native_water_geometry.h"
#include "engine/resources/plug_file_img.h"
#include "format/archive/archive_class_ids.h"
#include "format/config/system_config_display_gbx_reader.h"

#include <glm/gtc/quaternion.hpp>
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
#include <deque>
#include <exception>
#include <fstream>
#include <functional>
#include <limits>
#include <numeric>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace foreverviewer {

namespace sandbox = forevervalidator::experimental;

namespace {

// Cube face texel (column, row) of `size`: the unit direction it faces.

} // namespace


namespace {

}  // namespace

Renderer::Renderer() = default;

void Renderer::ConfigureGhostTrajectory(
        std::vector<std::array<float, 3u>> positions,
        std::vector<std::array<float, 4u>> rotations,
        std::uint32_t fixedStepMs) {
    ConfigureGhostTrajectory(
            std::move(positions), std::move(rotations), fixedStepMs, {});
}

void Renderer::ConfigureGhostTrajectory(
        std::vector<std::array<float, 3u>> positions,
        std::vector<std::array<float, 4u>> rotations,
        std::uint32_t fixedStepMs,
        std::vector<float> brakeInputs) {
    ghostTrajectoryPositions_ = std::move(positions);
    ghostTrajectoryRotations_ = std::move(rotations);
    ghostTrajectoryBrakeInputs_ = std::move(brakeInputs);
    ghostTrajectoryStepMs_ = fixedStepMs;
    flarePresentation_.Reset();
}

Renderer::~Renderer() {
    DestroyGpuResources();
    window_.Close();
}

void Renderer::ApplyDefaultState() {
    vk::DrawState &ds = MainState();
    ds.DepthTest(true);
    // TMUF relies on declaration order for coplanar detail passes such as the
    // colored start-line surface over the base road visual.
    ds.DepthCompare(VK_COMPARE_OP_LESS_OR_EQUAL);
    ds.CullEnable(true);
    ds.CullFace(VK_CULL_MODE_BACK_BIT);
    ds.BlendEnable(true);
    ds.BlendFunc(VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA);
}

namespace {

bool PipelinePrewarmEnabled() {
    const char *setting = CACHED_GETENV("FOREVERVIEWER_PIPELINE_PREWARM");
    return setting == nullptr || std::string(setting) != "0";
}

std::uint32_t PrewarmThreads() {
    return std::max(1u, std::thread::hardware_concurrency());
}

}  // namespace

std::future<std::size_t> Renderer::StartPipelinePrewarm() {
    if (!PipelinePrewarmEnabled()) return {};
    // One core stays with the upload.
    return gpu_->Vulkan().GetPipelines().PrewarmAsync(std::max(1u, PrewarmThreads() - 1u));
}

void Renderer::FinishPipelinePrewarm(std::future<std::size_t> &early) {
    if (!PipelinePrewarmEnabled()) return;
    auto start = LoadProfile::Clock::now();
    const std::size_t earlyMade = early.valid() ? early.get() : 0u;
    LoadProfile::Add("pipelines/prewarm early (wait)", LoadProfile::Since(start), static_cast<long>(earlyMade));
    start = LoadProfile::Clock::now();
    const std::size_t lateMade = gpu_->Vulkan().GetPipelines().Prewarm(PrewarmThreads());
    LoadProfile::Add("pipelines/prewarm late", LoadProfile::Since(start), static_cast<long>(lateMade));
}

bool Renderer::BuildAllPrograms(std::string *error) {
    const LoadPhase phase("open/programs");
    return BuildProgram(error) && BuildSkyProgram(error) &&
            BuildHudProgram(error) && BuildHemiProgram(error) &&
            BuildLightFromMapProgram(error) && BuildLampReflectionProgram(error) &&
            BuildCloudLightOccProgram(error) && BuildShadowProgram(error) &&
            BuildVehicleShadowProgram(error) &&
            BuildVehicleProjectorProgram(error) &&
            BuildVehicleFlareProgram(error) &&
            BuildVehicleParticleProgram(error) && BuildFogProgram(error) &&
            BuildVDepGutterProgram(error) && BuildDepthResetProgram(error) &&
            BuildPostProgram(error) && racePath_.Build(*gpu_, error) &&
            raceHolograms_.Build(*gpu_, error) && BuildDebugOverlay(error);
}

bool Renderer::BuildDebugOverlay(std::string *error) {
    if (!debugOverlay_.Build(*gpu_, error)) return false;
    debugOverlay_.SetMode(DebugOverlay::ModeFromEnvironment());
    debugOverlay_.SetInfo(gpu_->GetDevice().Name() + (headless_ || external_ ? "" : "  vsync"));
    return true;
}

bool Renderer::CreateGpu(const vk::DeviceOptions &options, std::string *error) {
    try {
        ownedDevice_ = std::make_unique<vk::Device>(options);
        ownedContext_ = std::make_unique<vk::Context>(*ownedDevice_, RecordingThreads());
        ownedGpu_ = std::make_unique<vk::Gpu>(*ownedContext_);
        gpu_ = ownedGpu_.get();
        if (!gpuCacheDirectory_.empty()) ownedContext_->SetCacheDirectory(gpuCacheDirectory_);
        if (RenderDiagnostics::Get().diagnostics) {
            std::fprintf(stderr, "Vulkan device: %s\n", ownedDevice_->Name().c_str());
        }
        return true;
    } catch (const std::exception &failure) {
        if (error != nullptr) *error = failure.what();
        return false;
    }
}

bool Renderer::Open(int width, int height, const char *title,
                      std::string *error) {
    if (!window_.Open(width, height, title, error)) return false;
    vk::DeviceOptions options;
    options.instanceExtensions = window_.InstanceExtensions();
    options.createSurface = [this](VkInstance instance) { return window_.CreateSurface(instance); };
    if (!CreateGpu(options, error)) {
        window_.Close();
        return false;
    }
    int framebufferWidth = 0, framebufferHeight = 0;
    window_.FramebufferSize(&framebufferWidth, &framebufferHeight);
    try {
        presenter_ = std::make_unique<vk::Presenter>(*gpu_, static_cast<std::uint32_t>(framebufferWidth),
                                                     static_cast<std::uint32_t>(framebufferHeight), true);
    } catch (const std::exception &failure) {
        if (error != nullptr) *error = failure.what();
        return false;
    }
    if (!CreatePresentationTarget(framebufferWidth, framebufferHeight, error)) return false;
    ApplyDefaultState();
    return BuildAllPrograms(error);
}

bool Renderer::OpenHeadless(int width, int height, std::string *error) {
    if (width <= 0 || height <= 0) {
        if (error != nullptr) {
            *error = "headless output dimensions must be positive";
        }
        return false;
    }
    if (!CreateGpu(vk::DeviceOptions{}, error)) return false;
    headless_ = true;
    headlessWidth_ = width;
    headlessHeight_ = height;
    if (!CreatePresentationTarget(width, height, error)) return false;
    ApplyDefaultState();
    return BuildAllPrograms(error);
}

bool Renderer::OpenExternal(vk::Gpu &gpu, std::string *error) {
    gpu_ = &gpu;
    external_ = true;
    ApplyDefaultState();
    return BuildAllPrograms(error);
}

void Renderer::SetExternalTarget(vk::Image *color, int width, int height) {
    externalColor_ = color;
    externalWidth_ = width;
    externalHeight_ = height;
}

bool Renderer::CreatePresentationTarget(int width, int height,
                                          std::string *error) {
    if (presentationColorTexture_ != 0u) gpu_->DestroyTexture(presentationColorTexture_);
    if (presentationDepthTexture_ != 0u) gpu_->DestroyTexture(presentationDepthTexture_);
    try {
        vk::ImageDesc color;
        color.format = VK_FORMAT_R8G8B8A8_UNORM;
        color.width = static_cast<std::uint32_t>(width);
        color.height = static_cast<std::uint32_t>(height);
        color.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        presentationColorTexture_ = gpu_->CreateTexture(color, "presentation color");
        vk::SamplerDesc &sampling = gpu_->Sampling(presentationColorTexture_);
        sampling.minFilter = sampling.magFilter = VK_FILTER_NEAREST;
        sampling.mipmaps = false;
        presentationDepthTexture_ = CreateNativeSceneDepthTexture(
                *gpu_, static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height),
                "presentation depth");
    } catch (const std::exception &failure) {
        if (error != nullptr) *error = std::string("presentation target: ") + failure.what();
        return false;
    }
    return true;
}

std::uint32_t Renderer::RecordingThreads() {
    // FOREVERVIEWER_DRAW_THREADS sets how many threads record world draws
    // besides the frame thread (0: the frame thread only): by default one
    // per hardware thread but this one, up to six.
    static const std::uint32_t threads = [] {
        if (const char *value = std::getenv("FOREVERVIEWER_DRAW_THREADS")) {
            return static_cast<std::uint32_t>(std::max(0, std::atoi(value))) + 1u;
        }
        const unsigned hardware = std::thread::hardware_concurrency();
        return (hardware > 2u ? std::min(hardware - 1u, 6u) : 0u) + 1u;
    }();
    return threads;
}

void Renderer::FinishOwnFrame() {
    if (presenter_ && presentationColorTexture_ != 0u) {
        presenter_->Present(gpu_->ImageOf(presentationColorTexture_));
    } else {
        gpu_->EndFrame();
    }
    debugOverlay_.FrameFinished();
}

vk::PassTarget Renderer::PresentationTarget() {
    vk::PassTarget target;
    target.colorCount = 1u;
    if (external_) {
        target.colors[0] = externalColor_;
        return target;
    }
    target.colors[0] = &gpu_->ImageOf(presentationColorTexture_);
    target.depth = &gpu_->ImageOf(presentationDepthTexture_);
    return target;
}

bool Renderer::EnsureVDepTarget(int width, int height) {
    if (width <= 0 || height <= 0) return false;
    if (width == vdepTargetWidth_ && height == vdepTargetHeight_) return true;
    const auto w = static_cast<std::uint32_t>(width), h = static_cast<std::uint32_t>(height);
    for (vk::TextureId *texture : {&vdepColorTexture_, &vdepGutterTexture_, &vdepDepthTexture_}) {
        if (*texture != 0u) gpu_->DestroyTexture(*texture);
    }
    vdepColorTexture_ = CreateRenderTexture(*gpu_, VK_FORMAT_R8G8B8A8_UNORM, w, h, VK_FILTER_LINEAR,
                                            VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, "vdep color");
    vdepGutterTexture_ = CreateRenderTexture(*gpu_, VK_FORMAT_R8G8B8A8_UNORM, w, h, VK_FILTER_LINEAR,
                                             VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, "vdep gutter");
    vdepDepthTexture_ = CreateRenderTexture(*gpu_, Depth24Format(gpu_->GetDevice()), w, h, VK_FILTER_NEAREST,
                                            VK_SAMPLER_ADDRESS_MODE_REPEAT, "vdep depth");
    vdepTargetWidth_ = width;
    vdepTargetHeight_ = height;
    return true;
}

bool Renderer::EnsureFrameTargets(int width, int height) {
    if (width == frameTargetWidth_ && height == frameTargetHeight_) {
        return true;
    }
    const auto w = static_cast<std::uint32_t>(width), h = static_cast<std::uint32_t>(height);
    for (vk::TextureId *texture : {&sceneColorTexture_, &sceneDepthTexture_, &backgroundDepthTexture_, &fogTexture_,
                                   &depthOfFieldTexture_, &depthBlurTexture_, &colorsTexture_, &bloomTextures_[0],
                                   &bloomTextures_[1], &deferredDepthTexture_, &deferredNormalTexture_,
                                   &deferredDepthStencil_, &deferredShadowTextures_[0], &deferredShadowTextures_[1],
                                   &deferredDepthTopTexture_, &deferredNormalTopTexture_}) {
        if (*texture != 0u) gpu_->DestroyTexture(*texture);
    }
    // CSceneFxDepthOfField::CreateBitmaps marks every full-color scene-FX
    // target with WantedColorDepth=2. CDx9TextureKeeper resolves that to the
    // normalized 32-bit render path, so shader output is clamped before it is
    // sampled by the following effect rather than surviving as HDR values.
    const auto color = [&](const char *name, std::uint32_t targetWidth, std::uint32_t targetHeight) {
        return CreateRenderTexture(*gpu_, VK_FORMAT_R8G8B8A8_UNORM, targetWidth, targetHeight, VK_FILTER_LINEAR,
                                   VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, name);
    };
    sceneColorTexture_ = color("scene color", w, h);
    sceneDepthTexture_ = CreateNativeSceneDepthTexture(*gpu_, w, h, "scene depth");
    backgroundDepthTexture_ = CreateNativeSceneDepthTexture(*gpu_, w, h, "background depth");
    fogTexture_ = color("fog", w, h);
    depthOfFieldTexture_ = color("depth of field", w, h);
    // CSceneFxDepthOfField::CreateBitmaps calls GenRender(..., 2) for the
    // DepthBlur image and applies WantedColorDepth=2: two normalized 8-bit
    // channels. The MRT technique's two CPlugBitmapSampler instances both
    // call SetFiltering(..., 0), which resolves to D3DTEXF_POINT. In
    // particular, DepthBlur must not interpolate across object silhouettes
    // before the shader applies its depth rejection.
    vk::ImageDesc depthBlur;
    depthBlur.format = VK_FORMAT_R8G8_UNORM;
    depthBlur.width = w;
    depthBlur.height = h;
    depthBlur.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    depthBlur.swizzle = {VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_ZERO,
                         VK_COMPONENT_SWIZZLE_ONE};
    depthBlurTexture_ = gpu_->CreateTexture(depthBlur, "depth blur");
    vk::SamplerDesc &depthBlurSampling = gpu_->Sampling(depthBlurTexture_);
    depthBlurSampling.minFilter = depthBlurSampling.magFilter = VK_FILTER_NEAREST;
    depthBlurSampling.mipmaps = false;
    depthBlurSampling.addressU = depthBlurSampling.addressV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    colorsTexture_ = color("colors", w, h);
    const int bloomWidth = std::max(1, width / 4);
    const int bloomHeight = std::max(1, height / 4);
    for (vk::TextureId &texture : bloomTextures_) {
        texture = color("bloom", static_cast<std::uint32_t>(bloomWidth), static_cast<std::uint32_t>(bloomHeight));
    }
    if (deferredImageSpace_) {
        // The deferred viewport's targets: BitmapDeferredZ (R32F),
        // BitmapDeferredFaceNormalInC (A2B10G10R10) and the shared light
        // mask (A8R8G8B8, shadow RGB and occlusion alpha) with its blur
        // scratch; all point sampled, clamped.
        const auto target = [&](VkFormat format, const char *name) {
            return CreateRenderTexture(*gpu_, format, w, h, VK_FILTER_NEAREST,
                                       VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, name);
        };
        deferredDepthTexture_ = target(VK_FORMAT_R32_SFLOAT, "deferred depth");
        deferredNormalTexture_ = target(VK_FORMAT_A2B10G10R10_UNORM_PACK32, "deferred normals");
        deferredDepthStencil_ = CreateNativeSceneDepthTexture(*gpu_, w, h, "deferred depth stencil");
        deferredDepthTopTexture_ = target(VK_FORMAT_R32_SFLOAT, "deferred depth (top row)");
        deferredNormalTopTexture_ = target(VK_FORMAT_A2B10G10R10_UNORM_PACK32, "deferred normals (top row)");
        deferredShadowTextures_[0] = target(VK_FORMAT_R8G8B8A8_UNORM, "deferred light mask");
        deferredShadowTextures_[1] = target(VK_FORMAT_R8G8B8A8_UNORM, "deferred light mask blur");
    }
    frameTargetWidth_ = width;
    frameTargetHeight_ = height;
    bloomTargetWidth_ = bloomWidth;
    bloomTargetHeight_ = bloomHeight;
    return true;
}

bool Renderer::UpdateClassicDynamicVertices(std::uint32_t meshIndex,
        const std::vector<sandbox::PhysicsSandboxRenderVertex> &vertices) {
    if (!scene_ || meshIndex >= scene_->meshes.size() || meshIndex >= meshes_.size() ||
            !meshes_[meshIndex].classicDynamic ||
            vertices.size() != scene_->meshes[meshIndex].vertices.size()) return false;
    std::vector<GpuVertex> upload;
    upload.reserve(vertices.size());
    for (const auto &vertex : vertices) {
        upload.push_back(MakeGpuVertex(vertex,
                {vertex.color.x, vertex.color.y, vertex.color.z, vertex.color.w}, true, true));
    }
    // UploadScene owns this clone. Keep CPU geometry in step with the stream,
    // but leave the installed all-key box and index buffer untouched.
    if (lightMapBakeJob_) {
        // A background bake reads the scene: its copy waits for the bake.
        deferredClassicDynamicVertices_.emplace_back(meshIndex, vertices);
    } else {
        auto scene = std::const_pointer_cast<sandbox::PhysicsSandboxRenderScene>(scene_);
        scene->meshes[meshIndex].vertices = vertices;
    }
    gpu_->UpdateBuffer(meshes_[meshIndex].vertexBuffer, 0u, upload.data(), upload.size() * sizeof(GpuVertex));
    return true;
}

bool Renderer::HasInstalledLightMap(
        const sandbox::PhysicsSandboxRenderScene &scene,
        const assets::Provider &files, const std::string &mood,
        const std::string &mapName, const std::string &mapAuthor,
        const std::string &challengeUid) {
    if (CACHED_GETENV("FOREVERVIEWER_FORCE_STANDALONE_LIGHTMAP") != nullptr) {
        return false;
    }
    forevervalidator::config::SystemConfigDisplay display;
    ApplyParityDisplayTarget(display);
    return !FindInstalledLightMap(files,
                                  mapName, mapAuthor, challengeUid, mood, scene,
                                  LightMapQualitySize(display.lightMapQuality))
                    .empty();
}

void Renderer::BuildInstanceFrustumBoxes() {
    instanceFrustumBoxes_.assign(scene_->instances.size(), {});
    for (std::size_t index = 0u; index < scene_->instances.size(); ++index) {
        const auto &instance = scene_->instances[index];
        const int materialMode = instance.materialIndex < materialModes_.size()
                ? materialModes_[instance.materialIndex] : -1;
        if (index >= staticLightInteractions_.size() || !staticLightInteractions_[index].valid ||
            instance.meshIndex >= scene_->meshes.size() || scene_->meshes[instance.meshIndex].sprite ||
            materialMode == 37) {
            continue;
        }
        auto &box = instanceFrustumBoxes_[index];
        const auto &bounds = staticLightInteractions_[index];
        for (unsigned axis = 0u; axis < 3u; ++axis) {
            box.center[axis] = bounds.boundsCenter[axis];
            box.half[axis] = bounds.boundsHalfExtent[axis];
        }
        box.kind = materialMode == 22 ? InstanceFrustumBox::Fence : InstanceFrustumBox::Box;
    }
}

vk::SamplerDesc Renderer::SharedWorldSampler(const NativeWorldSamplerState &state, bool anisotropySupported,
                                             float configuredAnisotropy, float hardwareAnisotropy) {
    // Samplers are values; equal ones share one Vulkan sampler.
    return NativeWorldSamplerDesc(state, anisotropySupported, configuredAnisotropy, hardwareAnisotropy);
}

void Renderer::ApplyInstalledTextureFiltering() {
    const auto &capabilities = gpu_->GetDevice().Capabilities();
    if (anisotropicSampleCount_ <= 1u || !capabilities.samplerAnisotropy) {
        return;
    }
    const float maximum = capabilities.maxAnisotropy;
    const float samples = NativeRaceHudFontAnisotropy(
            anisotropicSampleCount_, maximum);
    vehicleParticleLineSampler_.anisotropy = NativeVehicleParticleLineAnisotropy(anisotropicSampleCount_, maximum);
    const auto apply = [&](std::uint32_t texture) {
        if (texture != 0u) gpu_->Sampling(texture).anisotropy = samples;
    };
    // Vehicle skin/detail samplers request anisotropy directly. Installed
    // scene-material samplers were promoted while their bitmaps were loaded.
    // Native HUD events 2650/2656/2659/2665 bind the same installed 4x
    // anisotropic sampler for both LED and United bitmap-font pages.
    apply(vehicleSkinTexture_);
    apply(ghostVehicleSkinTexture_);
    apply(ledFontTexture_);
    for (const std::uint32_t texture : unitedFontTextures_) {
        apply(texture);
    }
    for (Texture &texture : textures_) {
        if (texture.name != 0u && !texture.cube) {
            const vk::Image &image = gpu_->ImageOf(texture.name);
            const unsigned maximumDimension = std::max(image.Width(), image.Height());
            if (maximumDimension != 0u) {
                texture.maximumMipBias = static_cast<float>(
                        std::floor(std::log2(maximumDimension)));
            }
        }
        if (texture.anisotropic) {
            if (texture.dx9FilterModeAnisotropic) {
                // D3DTEXF_ANISOTROPIC stages: the game sets
                // D3DSAMP_MAXANISOTROPY to the configured sample count.
                gpu_->Sampling(texture.name).anisotropy =
                        std::min(static_cast<float>(anisotropicSampleCount_), maximum);
            } else {
                apply(texture.name);
            }
        }
    }
}

void Renderer::Draw(
        const forevervalidator::camera::RaceCameraOutput &camera,
        const sandbox::PhysicsSandboxStateView &state,
        const forevervalidator::camera::RaceCameraOutput *vehicleCamera,
        const sandbox::PhysicsSandboxStateView *particleEmitterState,
        bool advanceFlareQueries, bool synchronizeInitialFlareQuery,
        const sandbox::PhysicsSandboxStateView *vehicleEffectsState) {
    Draw(RenderCameraOutput(camera), state, vehicleCamera, particleEmitterState,
         advanceFlareQueries, synchronizeInitialFlareQuery, vehicleEffectsState);
}

bool Renderer::FullQuality() const {
    static const bool environment = [] {
        const char *value = std::getenv("FOREVERVIEWER_QUALITY");
        return value != nullptr && std::strcmp(value, "full") == 0;
    }();
    return fullQuality_ || environment;
}

// RecordingOffScene (renderer_shared.h) is set while the off-scene passes
// record (FOREVERVIEWER_OFFSCENE, on the thread recording them): the mip
// and LOD gates then read the levels they read where those passes stand in
// the frame, not what the stages after them (water captures, the main
// pass) set meanwhile.

// Water reflections left out (FOREVERVIEWER_WATER_STAND_IN): a 1x1 texture of the capture's clear colour
// (ARGB, as the capture pass clears) stands for the capture's image.
vk::TextureId Renderer::WaterReflectionStandIn(std::uint32_t argb) {
    const auto found = waterReflectionStandIns_.find(argb);
    if (found != waterReflectionStandIns_.end()) return found->second;
    vk::ImageDesc desc;
    desc.format = VK_FORMAT_R8G8B8A8_UNORM;
    desc.width = 1u;
    desc.height = 1u;
    const vk::TextureId texture = gpu_->CreateTexture(desc, "water reflection stand-in");
    const std::uint8_t rgba[4] = {static_cast<std::uint8_t>(argb >> 16u), static_cast<std::uint8_t>(argb >> 8u),
                                  static_cast<std::uint8_t>(argb), static_cast<std::uint8_t>(argb >> 24u)};
    gpu_->Upload(texture, 0u, 0u, 0u, 0u, 1u, 1u, rgba, sizeof rgba);
    vk::SamplerDesc &sampling = gpu_->Sampling(texture);
    sampling.minFilter = sampling.magFilter = VK_FILTER_NEAREST;
    sampling.addressU = sampling.addressV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    waterReflectionStandIns_.emplace(argb, texture);
    return texture;
}

// An instance's native world state, the same in every frame (see
// NativeWorldBinding): world draws of the delayed queues, but clouds,
// water and other layers.
const NativeWorldRenderState *Renderer::NativeWorldBindingOf(
        const sandbox::PhysicsSandboxRenderInstance &instance) const {
    if (instance.dynamicCloud ||
            instance.renderLayer != sandbox::PhysicsSandboxRenderLayer::World ||
            instance.materialIndex >= materialNativeWorldStates_.size() ||
            instance.meshIndex >= scene_->meshes.size() ||
            scene_->materials[instance.materialIndex].water) return nullptr;
    const auto &state = materialNativeWorldStates_[instance.materialIndex];
    if (!state) return nullptr;
    const auto &mesh = scene_->meshes[instance.meshIndex];
    const auto &material = scene_->materials[instance.materialIndex];
    if (instance.dynamicVehicle && (instance.dynamicVehicleIndex != 0u ||
            material.shaderPath !=
                    "Vehicles\\Media\\Shader\\SportCarBrakeDiscPC0.Shader.Gbx")) return nullptr;
    if (mesh.sprite) {
        if (mesh.spriteRecordStride != 28u ||
                !NativeWorldSpriteShader(material.shaderPath)) return nullptr;
    } else if (!NativeIndexedWorldOutputAlphaShader(material.shaderPath) &&
               !NativeIndexedWorldOpacityShader(material.shaderPath) &&
               !NativeIndexedWorldSpecialShader(material.shaderPath) &&
               !NativeFixedFunctionWorldAdditiveShader(material.shaderPath)) {
        return nullptr;
    }
    return &*state;
}

void Renderer::UpdateNativeWorldBindings() {
    if (nativeWorldBindingsScene_ == scene_.get() && nativeWorldBindings_.size() == scene_->instances.size() &&
        nativeWorldBindingsStates_ == materialNativeWorldStates_.data()) return;
    nativeWorldBindings_.resize(scene_->instances.size());
    for (std::size_t index = 0u; index < scene_->instances.size(); ++index) {
        nativeWorldBindings_[index] = NativeWorldBindingOf(scene_->instances[index]);
    }
    nativeWorldBindingsScene_ = scene_.get();
    nativeWorldBindingsStates_ = materialNativeWorldStates_.data();
}

const NativeWorldRenderState *Renderer::NativeWorldBinding(
        const sandbox::PhysicsSandboxRenderInstance &instance) const {
    return nativeWorldBindings_[static_cast<std::size_t>(&instance - scene_->instances.data())];
}

float Renderer::WorldDepthBiasUnitsScale() const {
    return NativeWorldD24DepthBiasUnitsScale(gpu_->GetDevice().VendorId());
}

void Renderer::BindNativeWorldState(const NativeWorldRenderState &state, vk::DrawState &ds) const {
    constexpr std::array<VkBlendFactor, 11u> factors{
            VK_BLEND_FACTOR_ZERO, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_SRC_COLOR,
            VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR, VK_BLEND_FACTOR_SRC_ALPHA,
            VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, VK_BLEND_FACTOR_DST_COLOR,
            VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR, VK_BLEND_FACTOR_DST_ALPHA,
            VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA, VK_BLEND_FACTOR_SRC_ALPHA_SATURATE};
    constexpr std::array<VkBlendOp, 5u> operations{
            VK_BLEND_OP_ADD, VK_BLEND_OP_SUBTRACT, VK_BLEND_OP_REVERSE_SUBTRACT, VK_BLEND_OP_MIN,
            VK_BLEND_OP_MAX};
    ds.BlendEnable(state.blendingEnabled);
    ds.BlendFunc(factors[static_cast<unsigned>(state.sourceFactor)],
                 factors[static_cast<unsigned>(state.destinationFactor)]);
    ds.BlendEquation(operations[static_cast<unsigned>(state.blendOperation)]);
    ds.DepthTest(state.depthTestEnabled);
    ds.DepthWrite(state.depthWrite == NativeWorldDepthWritePolicy::Enabled);
    ds.DepthCompare(state.depthCompare == NativeWorldDepthCompare::Less ? VK_COMPARE_OP_LESS
                    : state.depthCompare == NativeWorldDepthCompare::Always ? VK_COMPARE_OP_ALWAYS
                    : VK_COMPARE_OP_LESS_OR_EQUAL);
    if (state.depthBias.Enabled()) {
        ds.PolygonOffsetEnable(true);
        ds.PolygonOffsetValues(state.depthBias.slope, state.depthBias.constant * WorldDepthBiasUnitsScale());
    } else {
        ds.PolygonOffsetEnable(false);
    }
}

// The vertex range and sub-visual weight a draw of the mesh uses at
// `subVisualTimeSeconds`: the base vertex of its frame (a material of the
// animated mode whose mesh has several sub-visuals) and the blend weight.
std::pair<std::int32_t, float> Renderer::MeshDrawFrame(const Mesh &mesh, std::uint32_t materialIndex,
                                                       bool allowAnimation, float subVisualTimeSeconds) const {
    std::int32_t baseVertex = 0;
    float weight = 0.0f;
    std::uint32_t frame = 0u;
    const bool animated = allowAnimation &&
            materialIndex < materialModes_.size() &&
            materialModes_[materialIndex] == 37;
    if (animated && mesh.subVisualCount > 1u &&
        mesh.subVisualVertexCount > 0u) {
        // Stadium Warp authors a distinct CFuncPlug period and initial
        // phase for each flag, shared across every placement.
        const auto timing = StadiumWarpFlagAnimationTiming(
                scene_->materials[materialIndex].sourcePath);
        SubVisualAt(subVisualTimeSeconds, timing.initialPhase, timing.period, mesh.subVisualCount, frame, weight);
        baseVertex = static_cast<std::int32_t>(
                frame * mesh.subVisualVertexCount);
    }
    return std::pair<std::int32_t, float>(baseVertex, weight);
}

// Whether a packed (28-byte record) world sprite mesh draws through the
// native sprite path: its shader, texture, clouds texture, parameters and
// UV function are all supported. Other meshes always are.
bool Renderer::PackedWorldSpriteSupported(const sandbox::PhysicsSandboxRenderInstance &instance) const {
    const auto &mesh = scene_->meshes[instance.meshIndex];
    if (!mesh.sprite || mesh.spriteRecordStride != 28u) return true;
    const auto &material = scene_->materials[instance.materialIndex];
    const std::int32_t texture = materialTextureIndices_[instance.materialIndex];
    return NativeWorldSpriteShader(material.shaderPath) &&
            texture >= 0 && static_cast<std::size_t>(texture) < textures_.size() &&
            textures_[static_cast<std::size_t>(texture)].name != 0u &&
            cloudTexture_ != 0u &&
            NativeOrdinaryWorldSpriteParameters(mesh.spriteFlags,
                    mesh.spritePivotPoint.x, mesh.spritePivotPoint.y) &&
            materialCloudUvCaches_[instance.materialIndex].Value().has_value() &&
            ((mesh.spriteFlags & 0x40u) != 0u ||
             meshSpriteNormalsFlat_[instance.meshIndex] != 0u);
}

// Whether the water capture pass `water` leaves the instance undrawn (shader
// selection, fog pass, visible filters), known before any state is set:
// the draw returns at once for it, and the capture lists leave it out
// before it reaches a worker. maskReplacement: the stencil mask draws it
// through the replacement shader.
bool Renderer::CaptureOmits(const sandbox::PhysicsSandboxRenderInstance &instance, const WaterPassState &water,
                            bool *maskReplacement) const {
    if (water.bitmap != nullptr && instance.materialIndex < materialNativeShaders_.size()) {
        auto *shader = materialNativeShaders_[instance.materialIndex];
        const auto *render = water.bitmap->RenderPayload();
        // The base-plane capture has a null replacement shader. A forced
        // shader bypasses feedback wrapping (00991e30, 009a0590).
        if (shader != nullptr && render != nullptr) {
            const auto selection = NativeWaterGeometry::SelectShader(render->ShaderControl() != 0u,
                    NativeShaderBitmapUpdates::ContainsPreparedTarget(*shader, water.bitmap),
                    true, water.stencilMask);
            if (selection == NativeWaterGeometry::ShaderSelection::Omit ||
                    (selection == NativeWaterGeometry::ShaderSelection::Replacement && !water.stencilMask))
                return true;
            if (maskReplacement != nullptr)
                *maskReplacement = selection == NativeWaterGeometry::ShaderSelection::Replacement;
        } else if (water.stencilMask) {
            return true;
        }
    }
    if (water.fogPass && instance.renderLayer !=
                sandbox::PhysicsSandboxRenderLayer::Background &&
        instance.materialIndex < scene_->materials.size() &&
        (scene_->materials[instance.materialIndex].shaderRequirementFlags &
         0x40000u) != 0u) {
        return true;
    }
    return water.visibleFilters != nullptr &&
            instance.materialIndex < scene_->materials.size() &&
            !foreverviewer::NativeWaterInstanceVisible(
                    *water.visibleFilters, water.reflection,
                    instance.visibleId,
                    scene_->materials[instance.materialIndex].shaderVisibleId);
}

// Marks the instances of the rejected high-MIP branches, each once: by
// first instance, a branch's range continues what the earlier ones filled.
void Renderer::MarkRejectedBranches(const std::vector<std::uint8_t> &branchRejected,
                                    std::vector<std::uint8_t> &instanceRejected) const {
    std::size_t covered = 0u;
    for (const std::uint32_t branchIndex : highMipBranchOrder_) {
        const auto &branch = scene_->highMipBranches[branchIndex];
        const std::size_t end = std::size_t(branch.firstInstanceIndex) + branch.instanceCount;
        if (branchRejected[branchIndex] == 0u || end <= covered) continue;
        std::fill(instanceRejected.begin() + std::max<std::size_t>(branch.firstInstanceIndex, covered),
                  instanceRejected.begin() + end, 1u);
        covered = end;
    }
}

// The frame thread's draws of a mesh: its vertex input (with sorted sprite
// indices waiting for it), then its elements at the sub-visual frame of the
// time.
void Renderer::UseMeshInput(vk::DrawState &state, const Mesh &mesh, std::uint64_t spriteFrame) const {
    state.Vertices() = mesh.vertexInput;
    SortedSpriteIndices::Apply(&mesh, state.Vertices(), spriteFrame);
}

void Renderer::DrawMeshElements(const Mesh &mesh, std::uint32_t materialIndex, const vk::Constant &weightLocation,
                                float subVisualTimeSeconds, bool allowAnimation, std::optional<float> *knownWeight) {
    vk::DrawState &state = MainState();
    const auto [baseVertex, weight] = MeshDrawFrame(mesh, materialIndex, allowAnimation, subVisualTimeSeconds);
    if (knownWeight == nullptr || !*knownWeight ||
        std::memcmp(&**knownWeight, &weight, sizeof weight) != 0) {
        state.Set(weightLocation, weight);
        if (knownWeight != nullptr) *knownWeight = weight;
    }
    state.Topology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
    state.DrawIndexed(mesh.indexCount, 0u, baseVertex);
}

void Renderer::DrawWithModel(ModelDraws &queue, const sandbox::PhysicsSandboxRenderInstance &instance,
                             const glm::mat4 &model, std::uint64_t spriteFrame, float subVisualTimeSeconds) {
    const Mesh &mesh = meshes_[instance.meshIndex];
    vk::DrawState &state = MainState();
    state.SetMatrix4(queue.modelLocation, glm::value_ptr(model), 1, false);
    UseMeshInput(state, mesh, spriteFrame);
    DrawMeshElements(mesh, instance.materialIndex, queue.weightLocation, subVisualTimeSeconds);
}

void Renderer::Draw(
        const RenderCameraOutput &camera,
        const sandbox::PhysicsSandboxStateView &state,
        const forevervalidator::camera::RaceCameraOutput *vehicleCamera,
        const sandbox::PhysicsSandboxStateView *particleEmitterState,
        bool advanceFlareQueries, bool synchronizeInitialFlareQuery,
        const sandbox::PhysicsSandboxStateView *vehicleEffectsState) {
    // Windowed and headless renderers run their own frames; an embedding
    // host begins and ends the frame around Draw.
    // (Its failures reach the caller, a lost device's among them; while
    // another failure unwinds, its own are dropped.)
    struct OwnFrame {
        Renderer *renderer;
        int unwinding = std::uncaught_exceptions();
        ~OwnFrame() noexcept(false) {
            if (renderer == nullptr) return;
            if (std::uncaught_exceptions() == unwinding) {
                renderer->FinishOwnFrame();
                return;
            }
            try {
                renderer->FinishOwnFrame();
            } catch (...) {
            }
        }
    };
    const RenderDiagnostics &diagnostics = RenderDiagnostics::Get();
    if (!external_) gpu_->BeginFrame();
    const OwnFrame ownFrame{external_ ? nullptr : this};
    // The resident windows' trial (see ResidentChoice): this frame's way,
    // and its time once drawn (the GPU's comes two frames later).
    struct ResidentTiming {
        ResidentChoice &choice;
        vk::Gpu &gpu;
        std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
        int unwinding = std::uncaught_exceptions();
        ~ResidentTiming() {
            if (std::uncaught_exceptions() != unwinding) return;
            choice.wallMs[choice.frame % 4u] =
                    std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        }
    };
    ChooseResidentDrawing();
    const ResidentTiming residentTiming{residentChoice_, *gpu_};
    const bool fullQuality = FullQuality();
    if (pendingLightMapBake_) {
        lightMapBakeJob_ = std::make_unique<LightMapBakeJob>(std::move(*pendingLightMapBake_));
        pendingLightMapBake_.reset();
    }
    if (lightMapBakeJob_) PumpLightMapBake();
    vk::DrawState &ds = MainState();
    const bool anisotropicFilteringSupported = gpu_->GetDevice().Capabilities().samplerAnisotropy;
    auto effectsState = vehicleEffectsState != nullptr
            ? *vehicleEffectsState : state;
    auto waterEmitterState = particleEmitterState != nullptr
            ? *particleEmitterState : effectsState;
    if (deferredVehicleParticlePreparedDrawCount_ == 0u &&
        vehicleParticlePreparedDrawCount_ == 0u) {
        ApplyWaterPresentation(effectsState);
        waterEmitterState.car.continuousWaterSplashActive =
                effectsState.car.continuousWaterSplashActive;
        waterEmitterState.car.continuousWaterSplashPosition =
                effectsState.car.continuousWaterSplashPosition;
        waterEmitterState.car.continuousWaterSplashVelocity =
                effectsState.car.continuousWaterSplashVelocity;
        waterEmitterState.car.waterSplashVisualIntensity =
                effectsState.car.waterSplashVisualIntensity;
        waterEmitterState.car.waterSplashEventPosition = effectsState.car.waterSplashEventPosition;
        waterEmitterState.car.waterSplashEventPositionValid = effectsState.car.waterSplashEventPositionValid;
    }
    if (particleEmitterState != nullptr) particleEmitterState = &waterEmitterState;
    const auto &flarePresentation = flarePresentation_.Value();
    ObservePresentationState(effectsState);
    ObserveDirectionalFlareCameraPosition(state.timeMs, camera);
    UpdateVideoTextures();
    int width = 0;
    int height = 0;
    if (headless_) {
        width = headlessWidth_;
        height = headlessHeight_;
    } else if (external_) {
        width = externalWidth_;
        height = externalHeight_;
    } else {
        window_.FramebufferSize(&width, &height);
        const vk::Image *presented = presentationColorTexture_ != 0u
                ? &gpu_->ImageOf(presentationColorTexture_) : nullptr;
        if (width > 0 && height > 0 &&
            (presented == nullptr || presented->Width() != static_cast<std::uint32_t>(width) ||
             presented->Height() != static_cast<std::uint32_t>(height))) {
            if (!CreatePresentationTarget(width, height, nullptr)) return;
            presenter_->Resize(static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height));
        }
    }
    if (width <= 0 || height <= 0) {
        return;
    }
    if (!EnsureFrameTargets(width, height)) {
        return;
    }
    if (requestedVDepTargetWidth_ > 0 && requestedVDepTargetHeight_ > 0 &&
        !EnsureVDepTarget(requestedVDepTargetWidth_,
                          requestedVDepTargetHeight_)) {
        return;
    }
    vehicleWaterPresentation_.PublishCorpus(state);
    const FrameTimes frameTimes = frameClock_.Advance(
            animationClockSeconds_,
            ResolveLocalSceneAdapterTimeMs(presentationAdapterTimeMs_, state.racePresentationTimeMs,
                                           scenePrestartDurationMs_),
            scenePrestartDurationMs_);
    DrawProfile *const profile = DrawProfile::Get();
    if (profile != nullptr) profile->BeginFrame();
    debugOverlay_.BeginFrame();
    const std::uint64_t spriteFrame = SortedSpriteIndices::NextFrame();
    if (!instanceDerived_) instanceDerived_ = std::make_unique<InstanceDerivedValues>();
    lightFromMapAsync_ = true;
    ++lightFromMapReadFrame_;
    lightFromMapReadRequest_ = 0u;
    UpdateSceneLists();
    const unsigned drawThreads = RecordingThreads() - 1u;
    // Tracing switches print from inside draws, in order: one thread.
    const bool drawRecording = drawThreads != 0u &&
            !diagnostics.instanceInfo &&
            !diagnostics.traceWorldPrelight &&
            !diagnostics.traceNativeWorldState &&
            CACHED_GETENV("FOREVERVIEWER_TRACE_NATIVE_DDS") == nullptr &&
            CACHED_GETENV("FOREVERVIEWER_TRACE_OPACITY_NORMALIZATION") == nullptr &&
            CACHED_GETENV("FOREVERVIEWER_TRACE_CLOUD_PROJECTION") == nullptr &&
            CACHED_GETENV("FOREVERVIEWER_TRACE_AUTHORED_SHADERS") == nullptr;
    if (drawRecording && !drawWorkers_) drawWorkers_ = std::make_unique<RenderWorkers>(drawThreads);
    if (!drawRecording) drawWorkers_.reset();
    if (drawRecording && !sideWorkers_ && CACHED_GETENV("FOREVERVIEWER_NO_SIDE_WORKERS") == nullptr)
        sideWorkers_ = std::make_unique<RenderWorkers>(drawThreads, false);
    if (!drawRecording) sideWorkers_.reset();
    UpdateDrawFacts();
    const auto drawWithModel = [&](ModelDraws &queue, const sandbox::PhysicsSandboxRenderInstance &instance,
                                   const glm::mat4 &model) {
        DrawWithModel(queue, instance, model, spriteFrame, frameTimes.subVisualTimeSeconds);
    };
    gpu_->SetTarget(TextureTarget(*gpu_, sceneColorTexture_, sceneDepthTexture_));
    ds.Viewport(static_cast<float>(0), static_cast<float>(0), static_cast<float>(width), static_cast<float>(height));
    ClearNativeSceneTarget(ds, static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height));

    const FrameCamera frameCamera = MakeFrameCamera(camera, width, height);
    const VehicleCameraView vehicleCameraView = MakeVehicleCameraView(frameCamera, vehicleCamera, width, height);
    bool hasGhostPose = !ghostTrajectoryPositions_.empty() ||
            heldGhostPose_.has_value();
    glm::vec3 ghostPosition(0.0f);
    glm::quat ghostRotation(1.0f, 0.0f, 0.0f, 0.0f);
    SampleGhostPose(state.racePresentationTimeMs, ghostPosition, ghostRotation);
    glm::vec3 flareGhostPosition = ghostPosition;
    glm::quat flareGhostRotation = ghostRotation;
    // VisualUpdateAsync reads the current replay state, not the delayed pose
    // registered for flare projection. Captures can supply that engine clock.
    const float flareGhostBrakeInput = heldGhostPose_
            ? heldGhostPose_->brake
            : NativeGhostBrakeInput(
                      ghostTrajectoryBrakeInputs_, ghostTrajectoryStepMs_,
                      presentationVehicleStateTimeMs_.value_or(
                              state.racePresentationTimeMs));
    if (flarePresentation) {
        SampleGhostPose(flarePresentation->ghostRaceTimeMs,
                        flareGhostPosition, flareGhostRotation);
    }
    if (diagnostics.cameraDiagnostics) {
        const glm::vec3 carPosition{
                state.car.position.x, state.car.position.y,
                state.car.position.z};
        std::fprintf(stderr,
                     "render camera position=%g,%g,%g car=%g,%g,%g "
                     "distance=%g lens=%g,%g fov=%g near=%g far=%g\n",
                     frameCamera.position.x, frameCamera.position.y, frameCamera.position.z,
                     carPosition.x, carPosition.y, carPosition.z,
                     glm::length(carPosition - frameCamera.position),
                     camera.lens.parameter1, camera.lens.parameter2,
                     camera.lens.fieldOfViewDegrees,
                     camera.lens.nearClipDistance,
                     camera.lens.farClipDistance);
    }
    const int mainBranchFilter = MainBranchFilterMode();
    // Steps of the frame that may run while it waits for the workers (see
    // FrameSideWork).
    FrameSideWork sideWork;
    const FrameScheduler scheduler(drawWorkers_.get(), sideWorkers_.get(), sideWork);
    MipSelection mips;
    SelectMipLevels(frameCamera, scheduler, mips);
    std::vector<std::uint32_t> &activeMipLevels = mips.active;
    std::vector<std::uint32_t> &mainMipLevels = mips.main;
    const float mipProjectionFactor = mips.projectionFactor;
    const char *forcedMipLevel = diagnostics.forceMipLevel;
    const auto &mainCameraLocation = frameCamera.nativePose;
    // Main color and forced-low water captures retain separate level gates.
    // Light/shadow and automatic-MIP captures keep their existing selection.
    PassState passState;
    std::optional<std::vector<std::uint32_t>> &waterCaptureMipLevels = mips.waterCapture;
    const auto mipBindingsActive = [&](const auto &bindings, bool mainPass = false) {
        return mips.BindingsActive(bindings, mainPass);
    };
    instanceTable_.Update(*scene_, meshes_.size(), [&](std::uint32_t material) {
        return material < materialDrawFacts_.size() && materialDrawFacts_[material].raceColorDrawable;
    });
    const std::uint32_t activeVehicleLod = activeVehicleVisualIndex_;
    const auto materialRaceColorDrawable = [&](std::uint32_t material) {
        return materialDrawFacts_[material].raceColorDrawable;
    };
    const InstanceVisibility visibility(*scene_, instanceTable_, mips, passState, meshes_.size(),
                                        materialRaceColorDrawable, activeVehicleLod,
                                        worldMipRuntime_ ? &*worldMipRuntime_ : nullptr);
    const auto nativeVdepProjection = NativeFrustumMath::Projection(false,
            NativeVDepPerspectiveFrustum(vdepCameraFlags_, frameCamera.frustum), true, 1u);
    const glm::mat4 vdepProjection = NativeCameraOpenGlProjection(nativeVdepProjection);
    const glm::mat4 vdepViewProjection = vdepProjection * frameCamera.view;
    if (profile != nullptr) profile->Mark("mip-select");
    const sandbox::PhysicsSandboxRenderWater defaultWaterZone;
    PrepareWaterTargets(width, height);
    const auto &waterZone = scene_->water ? *scene_->water : defaultWaterZone;
    const auto waterPlane = NativeWaterPlane(waterZone.enabled, waterZone.position, waterZone.normal);
    std::deque<WaterCapture> waterCaptures;
    std::vector<std::array<WaterCapture *, 2>> materialWaterCaptures(scene_->materials.size());
    if (!CollectWaterCaptures(frameCamera, waterPlane, waterCaptures, materialWaterCaptures)) return;

    const float vehicleBodyPitch = VehicleTurboBodyPitch(effectsState, vehicleVisualRandomState_);

    const float cloudTravel = NativeCloudMotion::Travel(frameTimes.cloudMotionTimeMs, cloudFunction_.speed);
    const InstancePoses instancePoses(
            *scene_, state, vehicleBodyPitch, frameTimes.presentationAdapterTimeMs,
            GhostCarPose{hasGhostPose, ghostPosition, ghostRotation},
            CloudField{&cloudFunction_, cloudTravel, frameCamera.position, frameCamera.farDistance, &cloudSlots_, &cloudPoses_});
    // Each cloud's local pose, made once a frame in parallel: draws, tests
    // and sort keys ask for it many times.
    cloudPoses_.resize(cloudInstances_.size());
    scheduler.Chunks(cloudInstances_.size(), 32u, [&](std::size_t, std::size_t first, std::size_t last) {
        for (std::size_t slot = first; slot < last; ++slot) {
            cloudPoses_[slot] = instancePoses.ComputeCloudLocalPose(scene_->instances[cloudInstances_[slot]]);
        }
    });
    const auto &car = state.car;
    if (profile != nullptr) profile->Mark("sprites+materials");
    const VehicleFrame vehicleFrame = MakeVehicleFrame(
            *scene_, vehicleInstances_, activeVehicleLod, state, effectsState,
            flarePresentation ? &flarePresentation->vehicle : nullptr, instancePoses, diagnostics.diagnostics);
    if (profile != nullptr) profile->Mark("instance-transforms");
    UpdateLightFromMapParameters(diagnostics.diagnostics);
    const std::uint32_t lightFromMapAtlasGrid = lightFromMapAtlasGrid_;
    const LightFromMapCamera lightFromMapCamera =
            MakeLightFromMapCamera(vehicleFrame, lightFromMapAtlasGrid_, lightFromMapObjectYRange_);
    // CPlugBitmapRenderLightFromMap builds this per-object render target from
    // nearby zone geometry.  The zone's baked light-map object only chooses
    // the RGB versus ambient/directional remap; it is not an input texture and
    // may be absent (CVisionViewportDx9::TexRender_LightFromMap, 0x9909F0).
    const bool hasLightFromMap = lightFromMapEnabled_ && vehicleFrame.hasBounds &&
            lightFromMapColorTexture_ != 0u &&
            CACHED_GETENV("FOREVERVIEWER_SKIP_LIGHT_FROM_MAP") == nullptr;
    // A map without a light map (every environment but Stadium) gives the
    // vehicle nothing to read: its shaders run their plain mood lighting.
    // (The pass itself still runs: its results feed more than the shaders.)
    const bool vehicleReadsLightFromMap = hasLightFromMap && lightMapTexture_ != 0u;
    constexpr float DefaultCloudsPeriodSeconds = 342.0f;
    if (CACHED_GETENV("FOREVERVIEWER_LIGHT_FROM_MAP_DIAGNOSTICS") != nullptr) {
        std::fprintf(stderr,
                     "LightFromMap gate enabled=%u bounds=%u collision=%u framebuffer=%u result=%u\n",
                     lightFromMapEnabled_ ? 1u : 0u,
                     vehicleFrame.hasBounds ? 1u : 0u,
                     vehicleFrame.hasCollisionBounds ? 1u : 0u,
                     lightFromMapColorTexture_ != 0u ? 1u : 0u,
                     hasLightFromMap ? 1u : 0u);
    }
    if (profile != nullptr) profile->Mark("lightfrommap-setup");
    const glm::vec3 sunDirection = glm::normalize(
            glm::make_vec3(sunDirection_));
    const glm::mat3 specularLightRotation =
            NativeWorldSpecularLightRotation(glm::make_vec3(sunDirection_));
    const ShadowCascades shadowCascades = PlanShadowCascades(
            frameCamera, instancePoses, visibility, activeVehicleLod, car,
            GhostCarPose{hasGhostPose, ghostPosition, ghostRotation});
    if (profile != nullptr) profile->Mark("shadow-setup");
    // The off-scene passes up to the vehicle shadow maps (light from map,
    // particle presentations, shadow cascades, vehicle shadow maps; the
    // values the later stages take from them are set above) start from
    // main's draw state and leave it as they found it:
    // what they set is theirs, so that they can be recorded apart from the
    // later stages (which read none of it: FOREVERVIEWER_STATE_AUDIT=writers).
    // Their C++ results read later: the live vehicle shadows (vehicle
    // shadows), the particle state (DrawVehicleParticles).
    const vk::DrawState::Saved offSceneSaved = ds.Save();
    std::vector<LiveVehicleShadow> liveVehicleShadows;
    const OffSceneMode offSceneMode = OffSceneModeSetting();
    const OffSceneFrame offSceneFrame{
            state, particleEmitterState, effectsState, spriteFrame, frameTimes.subVisualTimeSeconds,
            diagnostics.forceMipLevel, mainBranchFilter, scheduler, mips, instancePoses, visibility, activeVehicleLod,
            vehicleFrame, lightFromMapCamera, hasLightFromMap, lightFromMapAtlasGrid, shadowCascades,
            gpu_->GetDevice().VendorId(), offSceneSaved, offSceneMode != OffSceneMode::Inline, liveVehicleShadows};
    // (Waits for the side thread when it goes, before what it reads.)
    OffSceneRun offScene;
    StartOffScene(offScene, ds, profile, offSceneFrame, offSceneMode);
    if (const char *capturePath = CACHED_GETENV("FOREVERVIEWER_SHADOW_CAPTURE")) DumpShadowMaps(capturePath);
    SetWorldFrameUniforms(ds, state, width, height, frameTimes, frameCamera, vehicleFrame, lightFromMapCamera,
                          vehicleReadsLightFromMap);
    const glm::mat3 worldToHemi = RenderVehicleHemisphere(ds, state, vehicleCamera, diagnostics, frameCamera,
                                                          vehicleCameraView, vehicleFrame, sunDirection, width, height);
    if (profile != nullptr) profile->Mark("hemisphere");
    // A live native CFuncShaderLayerUV probe identifies the shared
    // DefaultClouds object by its 85 shader consumers. Its archived period is
    // 342 seconds, mode is type 4, translation velocity is (1, 1), and scale
    // is (0.002, 0.002). ComputeFromTime wraps scene-local time by that period
    // before ComputeInternal writes the translated bitmap-address matrix.
    float cloudPhase = std::fmod(
            frameTimes.cloudTimeSeconds / DefaultCloudsPeriodSeconds, 1.0f);
    if (cloudPhase < 0.0f) cloudPhase += 1.0f;
    if (const char *forcedPhase =
                CACHED_GETENV("FOREVERVIEWER_CLOUD_PHASE")) {
        cloudPhase = std::fmod(std::strtof(forcedPhase, nullptr), 1.0f);
        if (cloudPhase < 0.0f) cloudPhase += 1.0f;
    }
    ds.Set(cloudPhaseSlot_, cloudPhase);
    // D3D packs the HLSL row-vector matrix transposed in the constant rows.
    // The captured cF0..cF2 values therefore numerically match this GLSL
    // column-vector multiplication without another transpose.
    ds.SetMatrix3(worldToHemiSlot_, glm::value_ptr(worldToHemi), 1, false);
    ds.SetFloats(cameraRightSlot_, glm::value_ptr(frameCamera.right), 3u, 1);
    ds.SetFloats(cameraUpSlot_, glm::value_ptr(frameCamera.up), 3u, 1);
    ds.SetMatrix4(lightViewProjectionsSlot_, glm::value_ptr(shadowCascades.textureProjections[0]), static_cast<std::int32_t>(ShadowCascadeCount), false);
    ds.SetFloats(shadowSplitWeightsSlot_, glm::value_ptr(shadowCascades.splitWeights[0]), 2u, static_cast<std::int32_t>(shadowCascades.splitWeights.size()));
    ds.Set(shadowFirstSplitSlot_, shadowCascades.firstSplit);
    ds.SetFloats(cameraForwardSlot_, glm::value_ptr(frameCamera.forward), 3u, 1);
    // (The fog's state, which the water captures change while they draw.)
    FogState fogState;
    if (scene_->fog.has_value()) {
        const sandbox::PhysicsSandboxRenderFog &fog = *scene_->fog;
        fogState.start = fog.start;
        fogState.end = fog.end;
        if ((fog.flags & 8u) == 0u) {
            fogState.start *= frameCamera.farDistance;
            fogState.end *= frameCamera.farDistance;
        }
        fogState.enabled = ((fog.flags >> 1u) & 3u) != 0u &&
                fogState.end > fogState.start;
    }
    fogState.worldEnabled = fogState.enabled &&
            NativeWorldUsesVertexFog(scene_->fog->flags);
    fogState.packedColor = scene_->fog
            ? NativeWorldFogColor({scene_->fog->color.x, scene_->fog->color.y,
                                   scene_->fog->color.z})
            : std::array<float, 3>{};
    if (fogState.enabled) {
        ds.SetFloats(nativeFogColorSlot_, fogState.packedColor.data(), 3u, 1);
    }
    static_assert(ShadowCascadeCount == WorldTextureUnits::ShadowCount);
    for (std::size_t cascade = 0u; cascade < ShadowCascadeCount; ++cascade) {
        ds.SetTexture(shadowTexturesSlot_, shadowDepthTextures_[cascade], static_cast<std::uint32_t>(cascade));
    }
    ds.SetTexture(backgroundDepthTextureSlot_, backgroundDepthTexture_);
    deferredMaskReady_ = false;
    ds.SetTexture(deferredMaskSlot_, WaterReflectionStandIn(0xffffffffu));
    ds.SetFloats(ambientOccMidGraySlot_, moodAmbientSettings_.parameters.midGray.data(), 3u, 1);
    ds.SetTexture(headlightTextureSlot_, headlightTexture_ != 0u ? headlightTexture_ : WaterReflectionStandIn(0xff000000u));
    ds.Set(headlightPassSlot_, false);
    ds.Set(backgroundDepthReadySlot_, false);

    std::optional<NativeVisualTransform::Matrix> cloudLightOccWorldProjection;
    glm::mat4 legacyCloudLightOccProjection(1.0f);
    UpdateLightGrid();
    const VehicleLights vehicleLightSet = SelectVehicleLights(
            *scene_, !vehicleInstances_.empty(), vehicleFrame.lightPosition, vehicleFrame.lightLocalHalf,
            diagnostics.localLightSubset, moodIsNight_);
    // An implementation limit: one query serves every draw.
    float maximumAnisotropy = 1.0f;
    if (anisotropicFilteringSupported) maximumAnisotropy = gpu_->GetDevice().Capabilities().maxAnisotropy;
    UpdateNativeWorldBindings();
    const auto captureOmits = [&](const sandbox::PhysicsSandboxRenderInstance &instance, bool *maskReplacement) {
        return CaptureOmits(instance, passState.water, maskReplacement);
    };
    // A world draw, through the draw state of the thread recording it.
    // Batched race-program draws carry their bounds for the pass's GPU cull
    // (FOREVERVIEWER_GPU_CULL=1). Off by default: while the CPU's own
    // frustum tests run first it removes ~1% of the draws left and costs
    // more GPU time than it saves.
    const bool worldGpuCulling = [&] {
        const char *value = CACHED_GETENV("FOREVERVIEWER_GPU_CULL");
        const auto &capabilities = gpu_->GetDevice().Capabilities();
        return value != nullptr && std::strcmp(value, "0") != 0 && capabilities.bufferDeviceAddress &&
                capabilities.drawIndirectCount && capabilities.multiDrawIndirect;
    }();
    static std::array<std::atomic<long>, 6> worldCullReasons{};
    FrameContext frame{diagnostics, profile, width, height, spriteFrame, state, effectsState, particleEmitterState,
                       vehicleCamera, frameTimes, frameCamera,
                       vehicleCameraView,
                       instancePoses, mips, visibility, vehicleFrame, vehicleLightSet, passState, fogState,
                       sunDirection, specularLightRotation, cloudPhase, hasLightFromMap, lightFromMapAtlasGrid,
                       nativeVdepProjection, vdepProjection, vdepViewProjection,
                       cloudLightOccWorldProjection, legacyCloudLightOccProjection,
                       waterZone, materialWaterCaptures,
                       anisotropicFilteringSupported, maximumAnisotropy, worldGpuCulling, &worldCullReasons};
    const auto drawInstanceWith = [&](const sandbox::PhysicsSandboxRenderInstance &instance, vk::DrawState &ds) {
        DrawInstance(instance, ds, frame);
    };
    // Draws that stay on the frame thread: materials drawn through authored
    // shaders (which vehicles never are), and vehicles with
    // FOREVERVIEWER_VEHICLE_DRAWS_ON_FRAME_THREAD.
    const auto drawInstance = [&](const sandbox::PhysicsSandboxRenderInstance &instance) {
        drawInstanceWith(instance, MainState());
    };
    if (worldPacketsScene_ != scene_.get() || worldPacketStamps_.size() != scene_->instances.size()) {
        worldPackets_.clear();
        worldPacketsScene_ = scene_.get();
        worldPacketStamps_.assign(scene_->instances.size(), 0u);
    }
    const bool packetsUsable = InstanceRecording::PacketsEnabled() && diagnostics.instanceInclude == nullptr && diagnostics.instanceExclude == nullptr &&
            diagnostics.materialFilter == nullptr && diagnostics.materialDebug == nullptr && diagnostics.instanceInfo == nullptr;
    packetWindowOrdinals_.clear();
    InstanceRecording recording{scheduler, packetsUsable};
    const auto evaluateInstanceDynamics = [&](const WorldPacket &packet, WorldDynamicValues &out) {
        return EvaluateInstanceDynamics(frame, packet, out);
    };
    const auto applyInstanceDynamics = [&](auto &target, const WorldDynamicValues &values) {
        ApplyInstanceDynamics(target, values);
    };
    const auto drawNeedsFrameThread = [&](const sandbox::PhysicsSandboxRenderInstance &instance) {
        return DrawNeedsFrameThread(frame, instance);
    };
    const auto windowPackets = [&](const vk::DrawState &main, const void *identity = nullptr) {
        return WindowPackets(frame, recording, main, identity);
    };
    const auto bindStreams = [&](vk::DrawState &state, bool bind) { BindStreams(state, bind); };
    const auto countResidentPacketChange = [&](const WorldPacket &packet) { CountResidentPacketChange(packet); };
    const auto capturePacket = [&](WorldPacket &packet, const sandbox::PhysicsSandboxRenderInstance &instance,
                                   vk::DrawState &state) { CapturePacket(frame, packet, instance, state); };
    const auto drawInstancesAfter = [&](const std::vector<const sandbox::PhysicsSandboxRenderInstance *> &instances,
                                        const auto &beforeEach, std::size_t minimumChunkDraws = 0u) {
        DrawInstancesAfter(frame, recording, instances, beforeEach, minimumChunkDraws);
    };
    const auto drawInstances = [&](const std::vector<const sandbox::PhysicsSandboxRenderInstance *> &instances) {
        drawInstancesAfter(instances, [](vk::DrawState &, const auto &) {});
    };
    // Draws the instances of master that visible(instance) keeps, in
    // order, as drawInstancesAfter does.
    // The frame's instance lists keep their storage from frame to frame.
    drawFrameLists_.Clear();
    const auto drawVisibleAfter = [&](const std::vector<const sandbox::PhysicsSandboxRenderInstance *> &master,
                                      const auto &visible, const auto &beforeEach) {
        drawFrameLists_.visibleInstances.clear();
        if (master.size() < 2u * VisibleChunk) {
            for (const auto *instance : master) {
                if (visible(*instance)) drawFrameLists_.visibleInstances.push_back(instance);
            }
        } else {
            // Big lists (the main opaque one) are tested by the workers in
            // slices; those kept draw in list order. visible must be safe to
            // call from several threads.
            std::vector<std::uint8_t> &kept = drawFrameLists_.visibleKept;
            kept.assign(master.size(), 0u);
            scheduler.Chunks(master.size(), VisibleChunk, [&](std::size_t, std::size_t first, std::size_t last) {
                for (std::size_t index = first; index < last; ++index) kept[index] = visible(*master[index]) ? 1u : 0u;
            });
            for (std::size_t index = 0u; index < master.size(); ++index) {
                if (kept[index] != 0u) drawFrameLists_.visibleInstances.push_back(master[index]);
            }
        }
        drawInstancesAfter(drawFrameLists_.visibleInstances, beforeEach);
    };
    // The main opaque window recorded once and drawn from its recording,
    // in ranges of its master list. A range is recorded
    // (vk::ResidentWindow) once every instance of it has its packet; then
    // the instances it draws now write their per-frame record words and
    // their runs' commands, and the range's runs that draw are drawn from
    // its recording. A range not recorded, or holding an instance drawn
    // now that its recording lacks (newly in view, captured again),
    // captures what it lacks and records again before it draws. The draws
    // are those drawVisibleAfter makes, in the same order.
    // Model-view poses composed on the GPU: in binary64 rounded as the
    // CPU's (NativeFloat's x87 emulation), so only with shaderFloat64.
    const bool residentGpuPoses = gpu_->GetDevice().Capabilities().shaderFloat64;
    // The high-MIP branch and leaf tests on the GPU too (same arithmetic),
    // when the branches nest (see branchesNest_).
    // (FOREVERVIEWER_RESIDENT_GPU_ITEMS=0: the CPU's.)
    static const bool residentGpuItemsAllowed = [] {
        const char *value = std::getenv("FOREVERVIEWER_RESIDENT_GPU_ITEMS");
        return value == nullptr || std::strcmp(value, "0") != 0;
    }();
    const bool residentGpuItems = residentGpuPoses && branchesNest_ && residentGpuItemsAllowed;
    // What the windows need of this frame (see DrawResidentWindow).
    const auto waterCaptureProjection = [&]() -> const std::array<float, 16> & {
        return passState.water.capture->nativeProjection;
    };
    const auto parallelSlices = [&](std::size_t count, std::size_t chunkSize,
                                    FunctionRef<void(std::size_t, std::size_t, std::size_t)> job) {
        scheduler.Chunks(count, chunkSize, job);
    };
    const auto windowPacketsOf = [&](const vk::DrawState &state, const void *identity) {
        return windowPackets(state, identity);
    };
    const auto eligible = [&](const sandbox::PhysicsSandboxRenderInstance &instance) {
        return visibility.DrawEligible(instance);
    };
    const auto eligibleAnyLevel = [&](const sandbox::PhysicsSandboxRenderInstance &instance) {
        return visibility.DrawEligibleAnyLevel(instance);
    };
    const auto applyDrawDynamics = [&](vk::DrawState &state, const WorldDynamicValues &values) {
        applyInstanceDynamics(state, values);
    };
    const auto applyRecordDynamics = [&](vk::RecordWriter &writer, const WorldDynamicValues &values) {
        applyInstanceDynamics(writer, values);
    };
    ResidentWindowFrame residentFrame{
            state, profile, drawFrameLists_.visibleInstances, drawFrameLists_.visibleKept, frameCamera.view, frameCamera.position, frameCamera.frustum, mipProjectionFactor,
            frameTimes.uptimeSeconds, cloudPhase, fogState.start, fogState.end, specularLightRotation, frameCamera.nativeProjection,
            nativeVdepProjection, passState.mainSceneColor, passState.useMainMipLevels, passState.vdepCapture, mainMipLevels,
            activeMipLevels, waterCaptureMipLevels, passState.water.view, passState.water.viewProjection,
            passState.water.cameraPosition, waterCaptureProjection, InstanceRecording::WorldBatching(), residentGpuPoses, residentGpuItems,
            parallelSlices, windowPacketsOf, eligible, eligibleAnyLevel, drawNeedsFrameThread, visibility,
            evaluateInstanceDynamics, applyDrawDynamics, applyRecordDynamics, bindStreams, drawInstanceWith,
            drawInstances, countResidentPacketChange, capturePacket, frameTimes.subVisualTimeSeconds};
    // A window (DrawResidentWindow), drawn by its packets instead should it fail.
    const auto drawResidentMain = [&](auto &&...arguments) {
        DrawResidentMain(residentFrame, std::forward<decltype(arguments)>(arguments)...);
    };

    ds.BlendEnable(false);
    ds.DepthWrite(true);
    // The lists no frame changes are the scene's (classifiedLists_), made
    // when it is classified; the others are this frame's.
    drawFrameLists_.worldOutputAlpha.reserve(128u);
    drawFrameLists_.worldDistance.reserve(128u);
    drawFrameLists_.transparent.reserve(128u);
    drawFrameLists_.clouds.reserve(64u);
    drawFrameLists_.vehicleOpaque.reserve(32u);
    drawFrameLists_.vehicleDistance.reserve(32u);
    drawFrameLists_.vehicleAdditive.reserve(16u);
    drawFrameLists_.vehicleAlphaAdditive.reserve(16u);
    if (profile != nullptr) profile->Mark("draw-setup");
    ClassifyFrameInstances(frame);
    const CloudCull cloudCull = BuildCloudCull(scheduler, instancePoses);
    const bool cloudLightOccReady = CaptureCloudLightOcclusion(ds, frame, scheduler, cloudCull);
    if (profile != nullptr) profile->Mark("classify-instances");
    const auto clipRow = [&](unsigned row) {
        return glm::vec4(frameCamera.viewProjection[0][row], frameCamera.viewProjection[1][row],
                         frameCamera.viewProjection[2][row], frameCamera.viewProjection[3][row]);
    };
    std::array<glm::vec4, 6u> sceneFrustumPlanes{{
            clipRow(3u) + clipRow(0u), clipRow(3u) - clipRow(0u),
            clipRow(3u) + clipRow(1u), clipRow(3u) - clipRow(1u),
            clipRow(3u) + clipRow(2u), clipRow(3u) - clipRow(2u)}};
    for (glm::vec4 &plane : sceneFrustumPlanes) {
        plane /= glm::length(glm::vec3(plane));
    }
    const bool disableVdepCulling =
            CACHED_GETENV("FOREVERVIEWER_NO_VDEP_CULLING") != nullptr;
    const auto outsideFrustumPlanes = [&](const sandbox::PhysicsSandboxRenderInstance *instance, bool cullDeformedFence,
                                          PlaneRange planes) {
        return OutsideFrustumPlanes(frame, instance, cullDeformedFence, planes);
    };
    const auto outsideSceneFrustum = [&](const auto *instance,
                                         bool disabled,
                                         bool cullDeformedFence) {
        if (disabled) return false;
        return outsideFrustumPlanes(instance, cullDeformedFence,
                                    sceneFrustumPlanes);
    };
    const bool disableCaptureCulling =
            CACHED_GETENV("FOREVERVIEWER_NO_CAPTURE_CULLING") != nullptr;
    if (profile != nullptr) profile->Mark("frustum");
    if (vdepTargetWidth_ > 0 && vdepTargetHeight_ > 0) {
        RecordVdepCapture(ds, frame, residentFrame, sceneFrustumPlanes, disableVdepCulling);
    }
    // This frame's captures queue their textures' mips (FlushWaterMips).
    pendingWaterMips_.clear();
    const auto flushWaterMips = [&] { FlushWaterMips(); };
    const auto publishWaterCapture = [&](WaterCapture &capture) { PublishWaterCapture(capture, passState.water.topOrigin); };
    // Captures drawn this frame, by everything their image depends on: two
    // water materials at one level share a reflection camera, and the second
    // capture's textures are then copied from the first's.
    std::vector<std::pair<std::vector<std::uint32_t>, const WaterCapture *>> drawnWaterCaptures;
    // Captures kept from the previous frame (see drawWaterCapture), by key,
    // and the capture groups (distinct keys) met so far.
    std::vector<std::vector<std::uint32_t>> keptWaterCaptures;
    std::uint64_t waterCaptureGroups = 0u;
    ++waterCaptureFrame_;
    const bool amortizeWaterCaptures = CACHED_GETENV("FOREVERVIEWER_NO_CAPTURE_AMORTIZATION") == nullptr &&
            presentationFrameDeltaSeconds_ && *presentationFrameDeltaSeconds_ > 0.0f &&
            *presentationFrameDeltaSeconds_ <= 0.008f;
    // How many frames in a row a capture may be kept: one, or above 333
    // frames a second as many as keep it no older than 4 ms.
    const std::uint32_t keptCaptureFrames = amortizeWaterCaptures
            ? std::max(1u, static_cast<std::uint32_t>(0.004f / *presentationFrameDeltaSeconds_ + 1e-3f)) : 1u;
    const bool waterCaptureCopies = CACHED_GETENV("FOREVERVIEWER_NO_CAPTURE_COPIES") == nullptr;
    // Background lists may draw after the opaque world where it left the
    // target as cleared, marked by a zero stencil (see the main pass); this
    // then writes the cleared depth back there, leaving the state as it
    // found it. Off: the background draws first.
    const bool reorderBackground = false;
    const auto resetUncoveredDepth = [&] { ResetUncoveredDepth(ds); };
    // What the captures need of this frame (see DrawWaterCapture).
    const auto captureSlices = [&](std::size_t count, std::size_t chunkSize,
                                   FunctionRef<void(std::size_t, std::size_t, std::size_t)> job) {
        scheduler.Chunks(count, chunkSize, job);
    };
    const auto captureEligible = [&](const sandbox::PhysicsSandboxRenderInstance &instance) {
        return visibility.DrawEligible(instance);
    };
    const auto captureOutside = [&](const sandbox::PhysicsSandboxRenderInstance *instance, bool cullDeformedFence,
                                    WaterCaptureFrame::Planes planes) {
        return outsideFrustumPlanes(instance, cullDeformedFence, planes);
    };
    const auto captureDrawsAfter = [&](const std::vector<const sandbox::PhysicsSandboxRenderInstance *> &instances,
                                       FunctionRef<void(vk::DrawState &, const sandbox::PhysicsSandboxRenderInstance &)>
                                               beforeEach) {
        drawInstancesAfter(instances, beforeEach);
    };
    const auto sortedResidentList = [&](ResidentMain &window, vk::ResidentCommands *commands,
                                        std::uint64_t masterVersion,
                                        const std::vector<const sandbox::PhysicsSandboxRenderInstance *> &master,
                                        FunctionRef<bool(const sandbox::PhysicsSandboxRenderInstance &)> visible,
                                        const std::vector<std::uint32_t> &order) {
        drawResidentMain(window, MainState(), masterVersion, commands, false, master, visible, visible,
                         [](const sandbox::PhysicsSandboxRenderInstance &) { return false; }, false, nullptr, nullptr,
                         nullptr, &order);
    };
    const auto captureResidentList = [&](ResidentMain &window, vk::ResidentCommands *commands,
                                         std::uint64_t masterVersion,
                                         const std::vector<const sandbox::PhysicsSandboxRenderInstance *> &master,
                                         FunctionRef<bool(const sandbox::PhysicsSandboxRenderInstance &)> visible) {
        drawResidentMain(window, MainState(), masterVersion, commands, false, master, visible, visible,
                         [](const sandbox::PhysicsSandboxRenderInstance &) { return false; }, false, nullptr, nullptr,
                         nullptr);
    };
    WaterCaptureFrame waterCaptureFrame{
            passState.water, fogState, waterCaptureMipLevels, passState.nativeWorld, drawFrameLists_.worldSpecial412, drawnWaterCaptures,
            keptWaterCaptures, waterCaptureGroups, profile, mainCameraLocation, waterZone, waterPlane, mainMipLevels,
            activeMipLevels, forcedMipLevel, activeVehicleLod, passState.mainSceneColor, passState.useMainMipLevels,
            worldGpuCulling, disableCaptureCulling,
            amortizeWaterCaptures, keptCaptureFrames, waterCaptureCopies, reorderBackground, captureSlices,
            captureEligible, captureOmits, captureOutside, drawInstance, drawInstances, captureDrawsAfter,
            captureResidentList, flushWaterMips, publishWaterCapture, resetUncoveredDepth};
    if (profile != nullptr) profile->Mark("vdep+water-setup");
    if (!classifiedLists_.water.empty() && !waterCaptures.empty()) {
        DrawWaterCaptures(ds, frame, waterCaptures, waterCaptureFrame);
    }
    if (profile != nullptr) profile->Mark("water-captures");
    // CHmsItem::GetCorpusCat assigns authored background items to their own
    // corpus category. Render that category with an independent depth field,
    // then discard its depth so every world corpus is in front of it.
    // The background lists draw whole, as programs (see drawVisibleAfter).
    const auto everyInstance = [](const sandbox::PhysicsSandboxRenderInstance &) { return true; };
    const auto drawBackground = [&]() {
        drawVisibleAfter(classifiedLists_.backgroundOpaque, everyInstance, [](auto &, const auto &) {});
        ds.BlendEnable(true);
        ds.DepthWrite(false);
        ds.BlendFunc(VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA);
        drawVisibleAfter(classifiedLists_.backgroundTransparent, everyInstance, [](auto &, const auto &) {});
        ds.BlendFunc(VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ONE);
        drawVisibleAfter(classifiedLists_.backgroundAdditive, everyInstance, [](auto &, const auto &) {});
        ds.BlendFunc(VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_ONE);
        drawVisibleAfter(classifiedLists_.backgroundAlphaAdditive, everyInstance, [](auto &, const auto &) {});
        ds.BlendEnable(false);
        ds.DepthWrite(true);
    };
    // Batched, the background lists draw after the main opaque window,
    // only where it left the target as cleared (it marks what it draws in
    // the stencil, which the scene's clear zeroed), and then the depth
    // there goes back to the cleared value: the image and depth of the
    // native order, without shading background under opaque geometry,
    // which covers it whole (opaque materials neither blend nor skip their
    // depth writes; the sky before them writes no depth).
    const bool backgroundAfterOpaque = reorderBackground &&
            !(classifiedLists_.backgroundOpaque.empty() && classifiedLists_.backgroundTransparent.empty() && classifiedLists_.backgroundAdditive.empty() &&
              classifiedLists_.backgroundAlphaAdditive.empty());
    MainViewCulling mainCulling;
    PrepareMainViewCulling(mainCulling, frame, scheduler, residentGpuItems);
    const auto mainWorldGeometryRejected = [&](const sandbox::PhysicsSandboxRenderInstance &instance) {
        return MainWorldGeometryRejected(mainCulling, frame, instance);
    };
    // The opaque instances the native world binding leaves to this pass,
    // the same from frame to frame; those visible now draw. Each test
    // touches only its own instance's entries, so workers make them.
    if (mainOpaqueInput_ != classifiedLists_.worldOpaque) {
        mainOpaqueInput_ = classifiedLists_.worldOpaque;
        ++mainOpaqueVersion_;
        mainOpaqueMaster_.clear();
        for (const sandbox::PhysicsSandboxRenderInstance *instance : classifiedLists_.worldOpaque) {
            if (NativeWorldBinding(*instance) == nullptr) mainOpaqueMaster_.push_back(instance);
        }
    }
    const auto mainOpaqueVisible = [&](const sandbox::PhysicsSandboxRenderInstance &instance) {
        // CellCullAndRenderObjects and RenderTree reject geometry before
        // RenderVisual selects +406, +415 or +424. Opaque is not exempt.
        return !mainWorldGeometryRejected(instance) &&
                !outsideSceneFrustum(&instance, mainCulling.disableScene, !mainCulling.disableFence);
    };
    const auto mainOpaqueVisibleButBox = [&](const sandbox::PhysicsSandboxRenderInstance &instance) {
        // Fences' boxes are deformed with the eye: their test stays here.
        const std::size_t index = static_cast<std::size_t>(&instance - scene_->instances.data());
        const bool fence = index < instanceFrustumBoxes_.size() &&
                instanceFrustumBoxes_[index].kind == InstanceFrustumBox::Fence;
        return !mainWorldGeometryRejected(instance) &&
                (!fence || !outsideSceneFrustum(&instance, mainCulling.disableScene, !mainCulling.disableFence));
    };
    const auto mainOpaqueBoxed = [&](const sandbox::PhysicsSandboxRenderInstance &instance) {
        const std::size_t index = static_cast<std::size_t>(&instance - scene_->instances.data());
        return !mainCulling.disableScene && index < instanceFrustumBoxes_.size() &&
                instanceFrustumBoxes_[index].kind == InstanceFrustumBox::Box;
    };
    // DeferedShadow_RenderImageSpace runs from shadow quality 4 with world
    // shadows; its occlusion (the only part the world programs read here:
    // they shade their own shadow lookups exactly as the resolve does) from
    // quality 5. A mood without its own CHmsAmbientOcc takes the defaults
    // (Bay and Coast draw OccZCmp with radius 0.024); a mood lit by a
    // light-map pack (Stadium) draws none.
    const bool deferredOcclusion = deferredImageSpace_ && !worldGpuCulling && deferredDepthTexture_ != 0u &&
            particleViewportShadowQuality_ >= 5u && moodAmbientSettings_.lightMapPackPath.empty() &&
            worldShadowMapsEnabled_ && directionalLightCastsShadows_ && !lowSunWithoutWorldShadows_;
    if (deferredOcclusion) {
        // The main window's instances from their own recordings.
        const auto drawMainWindow = [&] {
            drawResidentMain(residentDeferred_, MainState(), deferredMasterVersion_, residentDeferredCommands_.get(),
                             true, deferredMaster_, mainOpaqueVisible, mainOpaqueVisibleButBox, mainOpaqueBoxed,
                             !mainCulling.disableScene && !mainCulling.disableFence, &sceneFrustumPlanes,
                             &mainCulling.worldPlaneVisibility, mainCulling.lazyBranches ? nullptr : &mainCulling.highMipBranchRejected);
        };
        DrawDeferredOcclusion(ds, frame, recording, mainCulling, shadowCascades, mainOpaqueVisible, drawMainWindow);
    }
    // The main opaque window's commands written by the GPU, before the pass (the
    // background may begin it).
    if (gpu_->CurrentPass() == nullptr &&
        gpu_->GetDevice().Capabilities().bufferDeviceAddress) {
        if (!residentCommands_) residentCommands_ = std::make_unique<vk::ResidentCommands>(*gpu_);
        residentCommands_->Reserve();
        // (And the additive window's.)
        if (!residentAdditive_.commands) residentAdditive_.commands = std::make_unique<vk::ResidentCommands>(*gpu_);
        residentAdditive_.commands->Reserve();
        if (!residentSorted_.commands) residentSorted_.commands = std::make_unique<vk::ResidentCommands>(*gpu_);
        residentSorted_.commands->Reserve();
    }
    if (backgroundAfterOpaque) {
        ds.BlendEnable(false);
        ds.DepthWrite(true);
    } else {
        drawBackground();
    }
    // The scene pass culls its batched world draws on the GPU when it
    // begins here (the cull is recorded before the pass).
    if (worldGpuCulling && gpu_->CurrentPass() == nullptr) gpu_->CullNextPass();
    ds.ClearDepthStencil(true, 1.0f);
    passState.mainSceneColor = true;
    passState.useMainMipLevels = true;
    // Occluder pre-pass: the depth of the opaque draws large on screen
    // first, colour off and without fragment stage, so that the draws they
    // hide fail their depth test early. Exact: an occluder lays down the
    // depth its own draw writes below (same pipeline but for colour and the
    // fragment stage, which only computes colour: DepthOnlyRule), the depth
    // test is LEQUAL, so it still draws, and whatever it hides would have
    // ended under it (opaque draws only overwrite). A draw at its depth
    // (a tie) passes LEQUAL as it would have, before or after it.
    // On by default in full quality only: in default quality the GPU gains
    // ~0.1 ms from it (Disintegration, A01) while its CPU list test costs
    // 0.3 to 1 ms.
    static const float occluderAreaSet = [] {
        const char *value = std::getenv("FOREVERVIEWER_OCCLUDER_AREA");
        return value != nullptr ? static_cast<float>(std::atof(value)) : -1.0f;
    }();
    const float occluderArea = occluderAreaSet >= 0.0f ? occluderAreaSet : fullQuality ? 0.03f : 0.0f;
    if (occluderArea > 0.0f && !backgroundAfterOpaque && occluderRule_.program != nullptr) {
        // A box covering at least occluderArea of the screen (a box reaching
        // behind the eye counts as large).
        const auto large = [&](const sandbox::PhysicsSandboxRenderInstance &instance) {
            const std::size_t index = static_cast<std::size_t>(&instance - scene_->instances.data());
            if (index >= instanceFrustumBoxes_.size()) return false;
            const InstanceFrustumBox &box = instanceFrustumBoxes_[index];
            if (box.kind != InstanceFrustumBox::Box) return false;
            float x0 = 1.0f, y0 = 1.0f, x1 = -1.0f, y1 = -1.0f;
            for (int k = 0; k < 8; ++k) {
                const glm::vec4 c = frameCamera.viewProjection * glm::vec4(box.center[0] + ((k & 1) ? box.half[0] : -box.half[0]),
                                                               box.center[1] + ((k & 2) ? box.half[1] : -box.half[1]),
                                                               box.center[2] + ((k & 4) ? box.half[2] : -box.half[2]),
                                                               1.0f);
                if (c.w <= 1.0e-4f) return true;
                x0 = std::min(x0, c.x / c.w);
                x1 = std::max(x1, c.x / c.w);
                y0 = std::min(y0, c.y / c.w);
                y1 = std::max(y1, c.y / c.w);
            }
            x0 = std::max(x0, -1.0f);
            x1 = std::min(x1, 1.0f);
            y0 = std::max(y0, -1.0f);
            y1 = std::min(y1, 1.0f);
            return x1 > x0 && y1 > y0 && (x1 - x0) * (y1 - y0) * 0.25f >= occluderArea;
        };
        // The opaque window starts from the state it would without the
        // pre-pass (its packets are keyed by that state).
        vk::DrawState &main = MainState();
        main.RecordInto(nullptr);
        const vk::DrawState::Saved occluderSaved = main.Save();
        if (!occluderStart_) occluderStart_ = std::make_unique<vk::DrawState>(*gpu_);
        occluderStart_->KeepValuesOf(main);
        gpu_->DepthOnly(&occluderRule_);
        drawVisibleAfter(mainOpaqueMaster_, [&](const sandbox::PhysicsSandboxRenderInstance &instance) {
            return !mainWorldGeometryRejected(instance) &&
                    !outsideSceneFrustum(&instance, mainCulling.disableScene, !mainCulling.disableFence) && large(instance);
        }, [](auto &, const auto &) {});
        gpu_->DepthOnly(nullptr);
        main.RestoreFrom(*occluderStart_, occluderSaved);
    }
    if (backgroundAfterOpaque) {
        ds.Stencil(true);
        ds.StencilWriteMask(0xffu);
        ds.StencilFunction(VK_COMPARE_OP_ALWAYS, 1, 0xffu);
        ds.StencilOperation(VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_REPLACE);
    }
    drawResidentMain(residentMain_, MainState(), mainOpaqueVersion_, residentCommands_.get(), true, mainOpaqueMaster_,
                     mainOpaqueVisible,
                     mainOpaqueVisibleButBox, mainOpaqueBoxed, !mainCulling.disableScene && !mainCulling.disableFence,
                     &sceneFrustumPlanes,
                     &mainCulling.worldPlaneVisibility, mainCulling.lazyBranches ? nullptr : &mainCulling.highMipBranchRejected);
    if (backgroundAfterOpaque) {
        ds.StencilFunction(VK_COMPARE_OP_EQUAL, 0, 0xffu);
        ds.StencilOperation(VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP);
        ds.StencilWriteMask(0u);
        passState.mainSceneColor = false;
        passState.useMainMipLevels = false;
        drawBackground();
        passState.mainSceneColor = true;
        passState.useMainMipLevels = true;
        resetUncoveredDepth();
        ds.StencilWriteMask(0xffu);
        ds.Stencil(false);
    }
    // Custom +412 follows opaque geometry and precedes +415. Visibility is
    // decided before qsort: even an invisible equal-key entry changes ties.
    drawFrameLists_.worldSpecial412.erase(std::remove_if(drawFrameLists_.worldSpecial412.begin(), drawFrameLists_.worldSpecial412.end(),
            [&](const auto &entry) {
                const auto &instance = scene_->instances[entry.instanceIndex];
                return !visibility.DrawEligible(instance, true) || mainWorldGeometryRejected(instance);
            }), drawFrameLists_.worldSpecial412.end());
    SortNativeSpecialShaderQueue(drawFrameLists_.worldSpecial412);
    if (!drawFrameLists_.worldSpecial412.empty()) {
        const VkCompareOp previousDepthFunction = ds.DepthCompareOp();
        const bool previousDepthWrite = ds.DepthWriteEnabled();
        passState.nativeWorld = true;
        drawFrameLists_.windowInstances.clear();
        for (const auto &entry : drawFrameLists_.worldSpecial412) {
            drawFrameLists_.windowInstances.push_back(&scene_->instances[entry.instanceIndex]);
        }
        drawInstances(drawFrameLists_.windowInstances);
        passState.nativeWorld = false;
        ds.DepthCompare(previousDepthFunction);
        ds.DepthWrite(previousDepthWrite);
    }
    if (directionalBodyEnabled_ && moonFlareTexture_ != 0u) {
        DrawDirectionalBody(ds, frame);
    }
    // Native +415 precedes ShadowRender and writes depth without blending.
    // Its sorted keeper table/history is not yet transported; retain registration
    // order here rather than substituting an unrelated material/path order.
    // World cell/object and tree-box rejection precedes RenderVisual's choice
    // of delayed queue, so output-alpha providers share these geometry gates.
    passState.nativeWorld = true;
    drawFrameLists_.windowInstances.clear();
    for (const auto *instance : drawFrameLists_.worldOutputAlpha) {
        if (!mainWorldGeometryRejected(*instance)) drawFrameLists_.windowInstances.push_back(instance);
    }
    drawInstances(drawFrameLists_.windowInstances);
    passState.nativeWorld = false;
    ds.BlendEnable(false);
    ds.DepthWrite(true);
    ds.DepthCompare(VK_COMPARE_OP_LESS_OR_EQUAL);
    ds.BlendEquation(VK_BLEND_OP_ADD);
    if (profile != nullptr) profile->Mark("background+opaque");
    // Keep auxiliary views and projected receivers on their existing paths.
    // Only the main-camera distance phase admits normalized-opacity draws.
    drawFrameLists_.transparent.insert(drawFrameLists_.transparent.end(), drawFrameLists_.worldDistance.begin(), drawFrameLists_.worldDistance.end());
    // Retain legacy sort inputs so moving the proven +415 draws does not
    // also permute unrelated equal-distance legacy entries. Skip their
    // duplicate draw below; reflection/refraction keep their existing path.
    // The transparent instances' geometry tests (the queues below ask them
    // in order), made on the workers first: each instance's result and the
    // branches it reads are memoized, the same whoever asks first.
    scheduler.Chunks(drawFrameLists_.transparent.size(), 64u, [&](std::size_t, std::size_t first, std::size_t last) {
        for (std::size_t index = first; index < last; ++index) (void)mainWorldGeometryRejected(*drawFrameLists_.transparent[index]);
    });
    // The queues' preparation below is side steps (see FrameSideWork),
    // added in the order they ran in before: they run while the vehicle
    // shadows' and vehicle windows wait for their last jobs, or where their
    // results are first read. They read the frame's lists, camera and mip
    // levels, which nothing changes until then, and write what no worker's
    // job reads. (The transparent instances sort last: nothing before
    // depends on their order.)
    std::vector<NativeDeferredRealProvider> mainRealProviders;
    std::vector<NativeDeferredRealKey> mainRealQueue;
    std::vector<std::uint8_t> &mainRealSelected = mainRealSelected_;
    bool mainRealSupported = false;
    // What the steps read and write (FOREVERVIEWER_SIDE_WORK=check runs
    // them again on copies).
    MainQueueLists queueLists{&drawFrameLists_.transparent, &drawFrameLists_.clouds, &mainRealSelected, &mainRealEligible_, &mainRealProviders,
                              &mainRealQueue, &mainRealSupported};
    const auto cullClouds = [&] { CullClouds(frame, queueLists, cloudCull); };
    const auto findRealEligible = [&] { FindRealEligible(frame, queueLists, mainCulling); };
    const auto checkRealSupport = [&] { CheckRealSupport(frame, queueLists); };
    const auto buildRealProviders = [&] { BuildRealProviders(frame, queueLists); };
    const auto buildRealQueue = [&] { BuildRealQueue(frame, queueLists); };
    const auto sortClouds = [&] { SortClouds(frame, queueLists); };
    const auto sortTransparent = [&] { SortTransparent(frame, queueLists); };
    // Check mode: the inputs as the steps are added.
    const bool sideCheck = FrameSideWork::Check();
    MainQueueStore checkStore;
    if (sideCheck) {
        checkStore.transparent = drawFrameLists_.transparent;
        checkStore.clouds = drawFrameLists_.clouds;
    }
    sideWork.Add(cullClouds);
    sideWork.Add(findRealEligible);
    sideWork.Add(checkRealSupport);
    sideWork.Add(buildRealProviders);
    const std::size_t realQueueStep = sideWork.Add(buildRealQueue);
    const std::size_t sortCloudsStep = sideWork.Add(sortClouds);
    const std::size_t sortTransparentStep = sideWork.Add(sortTransparent);
    FinishOffScene(offScene, profile, "vehicle-shadows");
    // The vehicle shadow maps were drawn before the opaque scene (see
    // there); the state their last draws set is the state here.
    if (!liveVehicleShadows.empty()) {
        constexpr std::int32_t ShadowSize = static_cast<std::int32_t>(NativeDirectionalVehicleShadowTextureSize);
        ds.Scissor(false);
        ds.BlendEnable(false);
        ds.CullEnable(false);
        ds.DepthTest(false);
        ds.DepthWrite(true);
        ds.DepthCompare(VK_COMPARE_OP_LESS);
        ds.UseProgram(vehicleShadowBlurProgram_.get());
        ds.Vertices() = vehicleShadowVertexInput_;
        ds.Topology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
        ds.Viewport(0.0f, 0.0f, static_cast<float>(ShadowSize), static_cast<float>(ShadowSize));
    }
    gpu_->SetTarget(TextureTarget(*gpu_, sceneColorTexture_, sceneDepthTexture_));
    // The scene pass culls its batched world draws on the GPU (recorded
    // before the pass begins, so only when it has not begun yet).
    if (worldGpuCulling && gpu_->CurrentPass() == nullptr) gpu_->CullNextPass();

    if (worldGpuCulling && profile != nullptr) {
        // Counted (atomics on the GPU) only while profiling; frames late.
        vk::Culler &culler = gpu_->Culling();
        culler.Count(true);
        const vk::Culler::Counts counts = culler.LastCounts();
        profile->Count("gpu cull tested", static_cast<long>(counts.tested));
        profile->Count("gpu culled", static_cast<long>(counts.frustum + counts.occlusion));
        static const char *const reasons[] = {"cull eligible", "cull no box", "cull sprite", "cull dynamic vertices",
                                              "cull cloud", "cull fence"};
        for (std::size_t reason = 0u; reason < worldCullReasons.size(); ++reason)
            profile->Count(reasons[reason], worldCullReasons[reason].exchange(0));
    }
    ds.Viewport(static_cast<float>(0), static_cast<float>(0), static_cast<float>(width), static_cast<float>(height));
    ds.DepthTest(true);
    ds.DepthCompare(VK_COMPARE_OP_LESS_OR_EQUAL);
    const bool resolveWeatherFog = scene_->fog.has_value() &&
            ((scene_->fog->flags >> 1u) & 3u) != 0u;
    const bool deferStandardParticles =
            NativeVehicleParticleUsesFogResolvedTarget(
                    resolveWeatherFog,
                    NativeVehicleSmokeFixedFunctionStateDword2);
    const bool fixedFunctionFog = scene_->fog.has_value();
    const bool deferVehicleMarks =
            NativeVehicleParticleUsesFogResolvedTarget(
                    resolveWeatherFog,
                    NativeVehicleMarkFixedFunctionStateDword2);
    const glm::vec3 fixedFunctionFogColor = fixedFunctionFog
            ? glm::vec3(fogState.packedColor[0], fogState.packedColor[1], fogState.packedColor[2])
            : glm::vec3(0.0f);
    DrawVehicleParticles(
            effectsState, deferVehicleMarks
                    ? nullptr
                    : glm::value_ptr(frameCamera.viewProjection),
            glm::value_ptr(frameCamera.right),
            glm::value_ptr(frameCamera.up),
            glm::value_ptr(frameCamera.position), particleEmitterState,
            VehicleParticleRenderPass::BeforeDirectionalReceiver, false,
            fixedFunctionFog && NativeD3D9FixedFunctionFogEnabled(
                    NativeVehicleMarkFixedFunctionStateDword2),
            glm::value_ptr(fixedFunctionFogColor));
    const std::optional<HeadlightPass> headlightPass = FindHeadlightPass(vehicleFrame, activeVehicleLod);
    const auto drawHeadlightPass = [&](const std::vector<const sandbox::PhysicsSandboxRenderInstance *> &list) {
        if (headlightPass) DrawHeadlightPass(ds, frame, *headlightPass, list);
    };
    // With the headlight pass the car's shadows darken the scene after it
    // and the lamp reflections, as the game draws them: here the water and
    // the state their receivers leave (vehicleShadowsPart_).
    const bool lateVehicleShadows = headlightPass && CACHED_GETENV("FOREVERVIEWER_EARLY_VEHICLE_SHADOWS") == nullptr;
    const auto drawVehicleShadows = [&](int part) {
        // (Named: a frame's helpers refer to them.)
        const auto shadowMipsActive = [&](const sandbox::PhysicsSandboxRenderInstance &instance) {
            return visibility.VisibleMipsActive(instance);
        };
        const auto shadowModel = [&](const sandbox::PhysicsSandboxRenderInstance &instance) {
            return instancePoses.Model(instance);
        };
        const auto shadowMeshInput = [&](vk::DrawState &state, const Mesh &mesh) { UseMeshInput(state, mesh, spriteFrame); };
        const auto shadowMeshFrame = [&](const Mesh &mesh, std::uint32_t materialIndex, bool allowAnimation) {
            return MeshDrawFrame(mesh, materialIndex, allowAnimation, frameTimes.subVisualTimeSeconds);
        };
        VehicleShadowsFrame vehicleShadowsFrame{
                liveVehicleShadows, profile, width, height, frameCamera.viewProjection, vehicleCameraView.viewProjection, vehicleCamera,
                classifiedLists_.worldOpaque, classifiedLists_.water, drawFrameLists_.worldOutputAlpha, vehicleFrame.effectToWorld, vehicleFrame.toWorld, activeVehicleLod, captureSlices,
                shadowMipsActive, shadowModel, shadowMeshInput, shadowMeshFrame, drawWithModel, drawInstances};
        vehicleShadowsPart_ = part;
        DrawVehicleShadows(vehicleShadowsFrame);
        vehicleShadowsPart_ = 0;
    };
    drawVehicleShadows(lateVehicleShadows ? 1 : 0);
    if (profile != nullptr) profile->Mark("vehicle-shadows");
    if (sideCheck) {
        // The steps' results from their inputs as they are here, where they
        // ran before they were side steps (compared once they all ran).
        const MainQueueLists live = queueLists;
        queueLists = checkStore.Lists();
        cullClouds();
        findRealEligible();
        checkRealSupport();
        buildRealProviders();
        buildRealQueue();
        sortClouds();
        sortTransparent();
        queueLists = live;
    }
    // CSceneFxNod chunk 0x0a03a001 archives the installed chain as
    // HeadTrack(SSAA(Stereoscopy(Bloom(Colors(DOF(MotionBlur(camera))))))).
    // CameraOrSceneFxToTexture reaches the camera only at the innermost
    // input, so the player corpus belongs in the camera render target and is
    // subsequently processed by every active outer effect. It is not a
    // post-SceneFx overlay.
    ds.BlendEnable(false);
    ds.DepthWrite(true);
    if (profile != nullptr) profile->Mark("main-queue-build");
    // Native D3D keeps LEQUAL for both player and replay vehicle submissions.
    // Keep the inclusive compare local to the vehicle corpus rather than
    // changing coplanar scene-material ordering.
    ds.DepthCompare(VK_COMPARE_OP_LESS_OR_EQUAL);
    passState.localVehicleCamera = true;
    // Native Play Against submits both the player and replay vehicle to the
    // backbuffer through the ordinary textured queue. The replay submission
    // can therefore replace an exactly coincident player pose: drawn in
    // order.
    drawInstancesAfter(drawFrameLists_.vehicleOpaque, [](vk::DrawState &, const auto &) {}, InstanceRecording::VehicleChunkDraws);
    passState.localVehicleCamera = false;
    ds.DepthCompare(VK_COMPARE_OP_LESS);
    if (!hasVehicleVisual_) {
        DrawVehicle(state, glm::value_ptr(frameCamera.viewProjection));
    }
    ds.DepthCompare(VK_COMPARE_OP_LESS_OR_EQUAL);
    // Preserve the depth field that transparent draws see. Sampling the
    // attached scene depth texture would form a framebuffer feedback loop;
    // this copy lets WarpGlass distinguish a clear sky background from an
    // opaque surface before it blends.
    // Depth only: its readers (warp glass, the fog target's depth tests)
    // never test or read stencil.
    gpu_->CopyImage(gpu_->ImageOf(sceneDepthTexture_), 0u, 0u, 0, 0, gpu_->ImageOf(backgroundDepthTexture_), 0u, 0u,
                    0, 0, static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height),
                    VK_IMAGE_ASPECT_DEPTH_BIT);
    ds.Set(backgroundDepthReadySlot_, true);
    ds.BlendEnable(true);
    ds.BlendFunc(VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA);
    // The native real-key queue mixes world providers, vehicle and clouds.
    // Draw each packed provider's source splits consecutively in native order.
    ds.DepthWrite(false);
    passState.nativeWorld = true;
    sideWork.Finish(realQueueStep);
    for (const auto &key : mainRealQueue) {
        for (const auto source : mainRealProviders[key.recordIndex].sources) {
            const auto &instance = scene_->instances[source];
            passState.localVehicleCamera = instance.dynamicVehicle;
            drawInstance(instance);
        }
    }
    if (profile != nullptr) profile->Count("real-key draws", static_cast<long>(mainRealQueue.size()));
    passState.localVehicleCamera = false;
    if (profile != nullptr) profile->Mark("vehicle+main-queue");
    // Captured CloudsPC2 streams face the current presentation camera,
    // independently of the weather clock. Keep the frame's billboard axes.
    sideWork.Finish(sortCloudsStep);
    drawFrameLists_.windowInstances.clear();
    for (const sandbox::PhysicsSandboxRenderInstance *instance : drawFrameLists_.clouds) {
        if (!mainRealSelected[instance - scene_->instances.data()]) drawFrameLists_.windowInstances.push_back(instance);
    }
    drawInstancesAfter(drawFrameLists_.windowInstances, [&](auto &state, const sandbox::PhysicsSandboxRenderInstance &instance) {
        if (instance.meshIndex < meshes_.size() &&
            instance.meshIndex < scene_->meshes.size() &&
            !meshes_[instance.meshIndex].spritePositionStream) {
            SortLegacySpriteMesh(state, &meshes_[instance.meshIndex], meshes_[instance.meshIndex].sprite,
                                 scene_->meshes[instance.meshIndex],
                                 instancePoses.Model(instance), frameCamera.forward,
                                 frameCamera.position, spriteFrame);
        }
    }, InstanceRecording::CloudChunkDraws());
    ds.DepthWrite(false);
    // FOREVERVIEWER_GPU_PROFILE_SPLIT (diagnostic): the scene pass ends at
    // the clouds and transparent marks, so the GPU profile times them apart
    // (a mark inside a pass has no timestamp: the pass counts to the stage
    // it began in). Each split adds a pass.
    static const bool splitTail = std::getenv("FOREVERVIEWER_GPU_PROFILE_SPLIT") != nullptr;
    if (splitTail) gpu_->EndPass();
    if (profile != nullptr) profile->Mark("clouds");
    sideWork.Finish(sortTransparentStep);
    if (sideCheck) {
        const auto sameProviders = [](const NativeDeferredRealProvider &a, const NativeDeferredRealProvider &b) {
            return std::memcmp(a.center.data(), b.center.data(), sizeof a.center) == 0 &&
                    std::memcmp(&a.modelView, &b.modelView, sizeof a.modelView) == 0 && a.sources == b.sources;
        };
        const auto sameKeys = [](const NativeDeferredRealKey &a, const NativeDeferredRealKey &b) {
            return std::memcmp(&a.key, &b.key, sizeof a.key) == 0 && a.recordIndex == b.recordIndex;
        };
        const char *differs = drawFrameLists_.transparent != checkStore.transparent ? "transparent order"
                : drawFrameLists_.clouds != checkStore.clouds ? "clouds"
                : mainRealSupported != checkStore.supported ? "real-key support"
                : mainRealSelected != checkStore.selected ? "real-key selection"
                : !std::equal(mainRealProviders.begin(), mainRealProviders.end(), checkStore.providers.begin(),
                              checkStore.providers.end(), sameProviders) ? "real-key providers"
                : !std::equal(mainRealQueue.begin(), mainRealQueue.end(), checkStore.queue.begin(),
                              checkStore.queue.end(), sameKeys) ? "real-key queue" : nullptr;
        if (differs != nullptr) {
            std::fprintf(stderr, "side work check: the main queue's %s differs from its computation in place\n",
                         differs);
            std::abort();
        }
    }
    {
        // (Named: a frame's helpers refer to them.)
        const auto transparentBinding = [&](const sandbox::PhysicsSandboxRenderInstance &instance) {
            return NativeWorldBinding(instance);
        };
        const auto transparentPlaneRejected = [&](const sandbox::PhysicsSandboxRenderInstance &instance) {
            return MainWorldPlaneRejected(mainCulling, frame, instance);
        };
        const auto transparentRealKey = [&](const sandbox::PhysicsSandboxRenderInstance &instance) {
            return MainRealKey(instance);
        };
        TransparentFrame transparentFrame{
                drawFrameLists_.transparent, drawFrameLists_.vehicleDistance, classifiedLists_.additive, drawFrameLists_.vehicleAdditive, classifiedLists_.alphaAdditive, drawFrameLists_.vehicleAlphaAdditive,
                mainRealSelected, passState.localVehicleCamera, passState.nativeWorld, drawFrameLists_.windowInstances, effectsState,
                particleEmitterState, deferStandardParticles, vehicleCamera, frameCamera.viewProjection, vehicleCameraView.viewProjection,
                vehicleCameraView.right, vehicleCameraView.up, vehicleCameraView.position, fixedFunctionFog, fixedFunctionFogColor,
                transparentBinding, transparentPlaneRejected, drawInstance, drawInstances, captureResidentList,
                sortedResidentList, transparentRealKey};
        // After the main queue's world draws (native-bound instances draw
        // there), before the transparent lists.
        const bool lampReflections = headlightPass && CACHED_GETENV("FOREVERVIEWER_NO_LAMP_REFLECTIONS") == nullptr;
        // Only the projector receivers' programs leave a reflection mask in
        // the alpha: the rest of the scene's is 0 there.
        if (lampReflections) ClearLampReflectionMask();
        drawHeadlightPass(classifiedLists_.worldOpaque);
        if (lampReflections) DrawLampReflections(frameCamera.viewProjection, frameCamera.position, frameCamera.right, frameCamera.up, frameCamera.forward);
        if (lateVehicleShadows) {
            vk::DrawState &shadowState = MainState();
            const auto savedShadowState = shadowState.Save();
            drawVehicleShadows(2);
            shadowState.Restore(savedShadowState);
        }
        DrawTransparent(transparentFrame);
        drawHeadlightPass(drawFrameLists_.transparent);
    }
    if (splitTail) gpu_->EndPass();
    if (profile != nullptr) profile->Mark("transparent+additive");
    // (Named: a frame's helpers refer to them.)
    const auto flareMipsActive = [&](const FlareFrame::MipBindings &bindings) { return mipBindingsActive(bindings); };
    FlareFrame flareFrame{
            frameCamera.view, vehicleCameraView.view, frameCamera.projection, vehicleCameraView.projection,
            frameCamera.viewProjection, vehicleCameraView.viewProjection, frameCamera.position, frameCamera.right,
            frameCamera.up, vehicleCameraView.position, vehicleCameraView.right, vehicleCameraView.up, vehicleCamera,
            frameCamera.farDistance, vehicleCameraView.farDistance, frameCamera.farDistance, width, height, state,
            hasGhostPose, flareGhostPosition, flareGhostRotation, flareGhostBrakeInput, vehicleFrame.flareToWorld,
            activeVehicleLod, advanceFlareQueries, synchronizeInitialFlareQuery, frameTimes.animationClockOverride,
            cloudLightOccReady, flareMipsActive, {}};
    UpdateFlares(flareFrame);

    if (profile != nullptr) profile->Mark("flares");
    const vk::TextureId foggedSceneTexture =
            DrawParticlesAndFog(ds, frame, flareFrame, deferStandardParticles, deferVehicleMarks);
    if (profile != nullptr) profile->Mark("particles+fog");
    DumpFrameStage("scene", sceneColorTexture_, state.timeMs);
    DumpFrameStage("fog", foggedSceneTexture, state.timeMs);
    const SceneFxOutput sceneFx = DrawSceneFx(ds, frame, camera, foggedSceneTexture);
    DumpFrameStage("scenefx-input", sceneFx.texture, state.timeMs);
    if (sceneFx.colorsComposite) DumpFrameStage("colors", colorsTexture_, state.timeMs);
    if (profile != nullptr) profile->Mark("scenefx");
    DrawFinalComposite(ds, frame, sceneFx);
    if (profile != nullptr) profile->Mark("composite+hud");
    if (profile != nullptr) profile->EndFrame();
}

void Renderer::UpdateVideoTextures() {
    const std::uint64_t elapsedMilliseconds = animationClockSeconds_
            ? static_cast<std::uint64_t>(
                      std::max(*animationClockSeconds_ * 1000.0, 0.0))
            : static_cast<std::uint64_t>(std::chrono::duration_cast<
                      std::chrono::milliseconds>(ProcessUptime()).count());
    for (Texture &texture : textures_) {
        if (texture.name == 0u || texture.cube ||
            !texture.video || texture.video->FrameCount() == 0u ||
            texture.video->RateNumerator() == 0u ||
            texture.video->RateDenominator() == 0u) {
            continue;
        }
        std::string error;
        std::size_t frame = 0u;
        if (animationClockSeconds_) {
            // Preserve the public race-relative offline clock. It does not
            // supply native global load/decoder origins, so do not mix epochs.
            texture.video->DisableNativeClock();
        }
        if (texture.video->HasNativeClock()) {
            const auto selected = texture.video->NativeFrame(VideoClockMilliseconds, &error);
            if (!selected) {
                if (RenderDiagnostics::Get().diagnostics) {
                    std::fprintf(stderr, "native video clock update failed: %s\n", error.c_str());
                }
                continue;
            }
            frame = *selected;
        } else {
            const std::uint64_t framePosition =
                    (elapsedMilliseconds * texture.video->RateNumerator()) /
                    (1000ull * texture.video->RateDenominator());
            frame = static_cast<std::size_t>(framePosition % texture.video->FrameCount());
        }
        if (frame == texture.videoFrame) {
            continue;
        }
        if (texture.nativeVideoRgb565) {
            const auto *pixels = texture.video->FrameRgb565(static_cast<std::uint32_t>(frame), &error);
            if (pixels != nullptr) {
                WriteNativeBinkFrame(*gpu_, texture.name, texture.video->Width(), texture.video->Height(),
                                     pixels->data(), texture.videoMipmapped);
                texture.videoFrame = frame;
                // The next frame decodes on a worker meanwhile (the frame
                // clock plays the video forward).
                if (!texture.video->HasNativeClock())
                    texture.video->Prefetch(static_cast<std::uint32_t>((frame + 1u) % texture.video->FrameCount()), true);
            } else if (RenderDiagnostics::Get().diagnostics) {
                std::fprintf(stderr, "native video texture update failed: %s\n", error.c_str());
            }
            continue;
        }
        const std::vector<std::uint8_t> *pixels = texture.video->Frame(
                static_cast<std::uint32_t>(frame), &error);
        if (pixels == nullptr) {
            if (RenderDiagnostics::Get().diagnostics) {
                std::fprintf(stderr, "video texture update failed: %s\n",
                             error.c_str());
            }
            continue;
        }
        gpu_->Upload(texture.name, 0u, 0u, 0u, 0u, texture.video->Width(), texture.video->Height(), pixels->data(),
                     pixels->size());
        texture.videoFrame = frame;
        if (!texture.video->HasNativeClock())
            texture.video->Prefetch(static_cast<std::uint32_t>((frame + 1u) % texture.video->FrameCount()), false);
    }
}

void Renderer::ResetRacePresentation() {
    ResetVehicleParticleSimulation();
    vehicleParticleTimeline_.Reset();
    vehicleWaterPresentation_.Reset();
    flarePresentation_.Reset();
    directionalVehicleShadowCenterHistory_.Reset();
    racePresentationReset_ = true;
}

std::optional<glm::vec2> Renderer::ProjectToLastFrame(
        const glm::vec3 &point) const {
    if (!lastFrameViewProjection_) return std::nullopt;
    const glm::vec4 clip = *lastFrameViewProjection_ * glm::vec4(point, 1.0f);
    if (clip.w <= 1e-4f) return std::nullopt;
    const glm::vec2 ndc = glm::vec2(clip) / clip.w;
    return glm::vec2((ndc.x * 0.5f + 0.5f) * lastFrameSize_.x,
                     (0.5f - ndc.y * 0.5f) * lastFrameSize_.y);
}

std::optional<std::pair<glm::vec3, glm::vec3>> Renderer::RayThroughLastFrame(
        const glm::vec2 &pixel) const {
    if (!lastFrameViewProjection_ || lastFrameSize_.x <= 0.0f ||
        lastFrameSize_.y <= 0.0f) {
        return std::nullopt;
    }
    const glm::mat4 inverse = glm::inverse(*lastFrameViewProjection_);
    const float x = pixel.x / lastFrameSize_.x * 2.0f - 1.0f;
    const float y = 1.0f - pixel.y / lastFrameSize_.y * 2.0f;
    // Any depth inside the view volume lies on the ray in front of the eye.
    const glm::vec4 inside = inverse * glm::vec4(x, y, 0.5f, 1.0f);
    if (std::fabs(inside.w) < 1e-9f) return std::nullopt;
    const glm::vec3 origin = lastFrameEye_;
    const glm::vec3 direction = glm::vec3(inside) / inside.w - origin;
    if (glm::length(direction) < 1e-9f) return std::nullopt;
    return std::make_pair(origin, glm::normalize(direction));
}

void Renderer::ObserveState(
        const sandbox::PhysicsSandboxStateView &state) {
    vehicleWaterPresentation_.ObservePhysics(state);
    // Shadow_ComputeWorldPrVolume reads its distance-plane center from a
    // 50 ms vehicle cache advanced by runtime state, not only by paints that
    // survive to the display. Keep direct capture, offline video, and live
    // playback independent from how many intermediate frames are discarded.
    if (directionalVehicleShadowProjectorEnabled_ && scene_) {
        // The scene's vehicle instances, in order (Draw's list, once it
        // is this scene's; until then every instance).
        const bool listed = sceneListsScene_ == scene_.get() && sceneListsCount_ == scene_->instances.size();
        const std::size_t count = listed ? vehicleInstances_.size() : scene_->instances.size();
        for (std::size_t at = 0u; at < count; ++at) {
            const auto &instance = scene_->instances[listed ? vehicleInstances_[at] : at];
            if (!instance.dynamicVehicle ||
                instance.dynamicVehicleIndex != 0u ||
                !instance.hasVehicleShadowBounds) {
                continue;
            }
            const glm::vec3 localCenter = 0.5f * (glm::vec3{
                    instance.vehicleShadowBoundsMin.x,
                    instance.vehicleShadowBoundsMin.y,
                    instance.vehicleShadowBoundsMin.z} + glm::vec3{
                    instance.vehicleShadowBoundsMax.x,
                    instance.vehicleShadowBoundsMax.y,
                    instance.vehicleShadowBoundsMax.z});
            const auto &car = state.car;
            const glm::quat rotation(
                    car.rotationW, car.rotationX,
                    car.rotationY, car.rotationZ);
            const glm::vec3 center = glm::vec3{
                    car.position.x, car.position.y, car.position.z} +
                    rotation * localCenter;
            directionalVehicleShadowCenterHistory_.Observe(
                    state.timeMs, center);
            break;
        }
    }
    if (scene_ && !scene_->vehicleParticleEmitters.empty() &&
        !scene_->vehicleParticleModels.empty() &&
        vehicleParticleTimeline_.Observe(state.timeMs)) {
        ResetVehicleParticleSimulation();
    }
    const bool raceRewound = state.tick < observedRaceTick_ ||
            state.timeMs < observedRaceTimeMs_ || racePresentationReset_;
    racePresentationReset_ = false;
    if (raceRewound) {
        observedFinish_ = false;
        observedRespawnCount_ = 0u;
        hudDistance_.Reset();
        hudInputSpeed_.Reset();
        hudDisplayedDistanceSpeedTime_ = 0.0f;
        hudDisplayedSpeed_ = 0.0f;
        hudCheckpointValueLatchMs_.reset();
        hudSplit_ = {};
    }
    if (state.respawnCount > observedRespawnCount_) {
        // CTrackManiaRace::ResetPlayer clears its float distance accumulator.
        hudDistance_.Reset();
        hudInputSpeed_.Reset();
        hudDisplayedDistanceSpeedTime_ = 0.0f;
        hudDisplayedSpeed_ = 0.0f;
        hudCheckpointValueLatchMs_.reset();
        // PlayerOnReset immediately hides FrameCheckPointInfo and all of its
        // entries rather than waiting for the ordinary 2000 ms timeout.
        hudSplit_.ClearOnPlayerReset();
    }
    if (!raceRewound && state.timeMs >= observedRaceTimeMs_) {
        // InputRace accumulates ActualSizeMs * PlayerInfo.SpeedDisplay in a
        // binary32 field. SpeedDisplay is abs(GetSpeed()) in km/h; the bound
        // CarDistanceDisplay property divides this accumulator by 3600.
        const std::uint64_t elapsedMs = state.timeMs - observedRaceTimeMs_;
        if (elapsedMs != 0u) {
            hudDistance_.Advance(
                    static_cast<std::uint32_t>(elapsedMs),
                    static_cast<float>(hudInputSpeed_.Value()),
                    observedFinish_);
        }
    }
    // InternalOnCheckpoint includes each lap line in the player's event
    // count, even when OnFinishLine keeps the race active for another lap.
    const std::uint32_t checkpointEventCount =
            state.checkpointsCollected + state.completedLaps;
    const bool checkpointReached = hudSplit_.ObserveCheckpoint(
            checkpointEventCount, state.lastCheckpointTimeMs, state.timeMs);
    const bool finishReached =
            state.finishTimeMs.has_value() && !observedFinish_;
    if (finishReached) {
        hudSplit_.timeMs = state.raceFinishTimeMs.value_or(*state.finishTimeMs);
        hudSplit_.observedAtMs = state.timeMs;
        hudSplit_.isFinish = true;
    }
    if (checkpointReached || finishReached) {
        hudSplit_.deltaMs = RaceHudCheckpointDelta(
                *hudSplit_.timeMs, hudComparison_,
                checkpointEventCount);
        // InternalOnCheckpoint stores the host frame's timer, not the
        // checkpoint's simulation tick. UpdateAsync retains both published
        // values for 1000 ms while InputRace keeps advancing the accumulator.
        hudCheckpointValueLatchMs_ = hudPresentationTimeMs_;
    }
    observedRaceTick_ = state.tick;
    observedRaceTimeMs_ = state.timeMs;
    observedFinish_ = state.finishTimeMs.has_value();
    observedRespawnCount_ = state.respawnCount;
}

void Renderer::ObserveDirectionalFlarePresentationTime(
        std::uint64_t presentationTimeMs) {
    directionalFlarePresentationTimeMs_ = presentationTimeMs;
}

void Renderer::ObserveDirectionalFlareCameraPosition(
        std::uint64_t raceTimeMs,
        const forevervalidator::camera::RaceCameraOutput &camera) {
    const std::array<float, 3> position{
            camera.transform.position.x, camera.transform.position.y,
            camera.transform.position.z};
    if (!directionalFlareCameraPositionHistory_.empty() &&
        directionalFlareCameraPositionHistory_.back().raceTimeMs ==
                raceTimeMs) {
        directionalFlareCameraPositionHistory_.back().position = position;
        return;
    }
    if (!directionalFlareCameraPositionHistory_.empty() &&
        directionalFlareCameraPositionHistory_.back().raceTimeMs >
                raceTimeMs) {
        directionalFlareCameraPositionHistory_.clear();
    }
    directionalFlareCameraPositionHistory_.push_back({raceTimeMs, position});
}

void Renderer::ObservePresentationState(
        const sandbox::PhysicsSandboxStateView &state) {
    if (state.racePresentationTimeMs < 0) return;

    // InputRace integrates the longitudinal speed cached by UpdateAsync.
    // Draw also observes interpolated vehicle effects, so retain the race
    // publication rather than feeding that visual blend into the next tick.
    hudInputSpeed_.Update(std::fabs(state.raceHudSignedSpeed) * 3.6f);
    const bool valuesLatched = hudCheckpointValueLatchMs_.has_value() &&
            RaceHudSpeedDistanceValuesRemainLatched(
                    static_cast<std::uint32_t>(*hudCheckpointValueLatchMs_),
                    hudPresentationTimeMs_);
    hudDisplayedDistanceSpeedTime_ = SelectRaceHudDistancePublication(
            hudDisplayedDistanceSpeedTime_,
            hudDistance_.Value(), valuesLatched);
    if (!valuesLatched) {
        // Vanilla UpdateAsync copies PlayerInfo.SpeedDisplay. TMInterface's
        // optional real-speed override uses vector magnitude instead.
        hudDisplayedSpeed_ = static_cast<float>(hudInputSpeed_.Value());
        hudCheckpointValueLatchMs_.reset();
    }
}

void Renderer::ApplyWaterPresentation(
        sandbox::PhysicsSandboxStateView &state) {
    if (!vehicleWaterQuery_) return;
    const auto source = vehicleWaterPresentation_.Evaluate(state.timeMs);
    const auto water = vehicleWaterQuery_(source.frame, source.velocity);
    state.car.continuousWaterSplashActive = water.active;
    state.car.continuousWaterSplashPosition = water.position;
    state.car.continuousWaterSplashVelocity = source.velocity;
    state.car.waterSplashVisualIntensity = water.intensity;
    state.car.waterSplashEventPosition = water.eventPosition;
    state.car.waterSplashEventPositionValid = water.eventPositionValid;
    if (CACHED_GETENV("FOREVERVIEWER_WATER_DIAGNOSTICS") != nullptr) {
        std::fprintf(stderr,
                "water presentation time=%llu source=%g,%g,%g velocity=%g,%g,%g "
                "active=%u intensity=%g position=%g,%g,%g\n",
                static_cast<unsigned long long>(state.timeMs),
                source.frame[9], source.frame[10], source.frame[11],
                source.velocity.x, source.velocity.y, source.velocity.z,
                water.active ? 1u : 0u, water.intensity,
                water.position.x, water.position.y, water.position.z);
    }
}

void Renderer::DrawVehicle(
        const sandbox::PhysicsSandboxStateView &state,
        const float *) {
    vk::DrawState &ds = MainState();
    ds.Set(visualProjectionCoordinatesSlot_, 0);
    const auto &car = state.car;
    const glm::quat rotation(car.rotationW, car.rotationX,
                             car.rotationY, car.rotationZ);
    glm::mat4 model = glm::translate(
            glm::mat4(1.0f),
            glm::vec3(car.position.x, car.position.y, car.position.z));
    model *= glm::mat4_cast(rotation);
    model = glm::scale(model, glm::vec3(0.95f, 0.42f, 1.85f));
    const glm::vec4 tint(0.82f, 0.08f, 0.04f, 1.0f);
    ds.SetMatrix4(modelSlot_, glm::value_ptr(model), 1, false);
    ds.Set(spriteSlot_, false);
    ds.Set(spritePreparedSlot_, false);
    ds.SetFloats(tintSlot_, glm::value_ptr(tint), 4u, 1);
    ds.Set(useAlphaSlot_, false);
    ds.Set(debugInstanceSlot_, false);
    ds.Set(receivesShadowsSlot_, worldShadowMapsEnabled_ && directionalLightCastsShadows_ &&
                        !lowSunWithoutWorldShadows_ ? true : false);
    ds.Set(hasNormalTextureSlot_, false);
    ds.Set(hasSpecularTextureSlot_, false);
    ds.Set(hasSelfIllumTextureSlot_, false);
    ds.Set(hasLightingTextureSlot_, false);
    ds.Set(generatedLightingSlot_, false);
    const std::array<float, 4> defaultPreLightMapping{
            1.0f, 1.0f, 0.0f, 0.0f};
    ds.SetFloats(preLightScaleOffsetSlot_, defaultPreLightMapping.data(), 4u, 1);
    ds.Set(hasPreLightMappingSlot_, false);
    ds.Set(preLightUvIndexSlot_, 0);
    ds.Set(hasCloudTextureSlot_, false);
    ds.Set(materialModeSlot_, 0);
    ds.Set(nativeWarpLightingSlot_, false);
    ds.Set(nativeStartLogoSlot_, false);
    ds.Set(nativeRoadGridSlot_, false);
    ds.Set(nativeWarpMaterialSlot_, false);
    ds.Set(vehicleMaterialSlot_, false);
    ds.Set(hasFresnelTextureSlot_, false);
    ds.Set(hasEnvironmentTextureSlot_, false);
    ds.Set(localLightCountSlot_, 0);
    ds.Set(hasTextureSlot_, false);
    ds.Vertices() = vehicleVertexInput_;
    ds.Topology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
    ds.DrawIndexed(36u);
}

void Renderer::PollEvents() {
    if (!window_.IsOpen()) {
        return;
    }
    // Frames are presented as Draw ends.
    window_.PollEvents();
    for (int index = 0; index < 3; ++index) {
        const bool down = window_.KeyDown(static_cast<RenderWindow::Key>(
                static_cast<int>(RenderWindow::Key::Digit1) + index));
        if (down && !cameraKeysDown_[index]) {
            pendingCameraSelection_ = static_cast<std::uint32_t>(index);
        }
        cameraKeysDown_[index] = down;
    }
    const bool overlayDown = window_.KeyDown(RenderWindow::Key::F3);
    if (overlayDown && !overlayKeyDown_) debugOverlay_.CycleMode();
    overlayKeyDown_ = overlayDown;
    const bool vsyncDown = window_.KeyDown(RenderWindow::Key::V);
    if (vsyncDown && !vsyncKeyDown_) SetVsync(!vsync_);
    vsyncKeyDown_ = vsyncDown;
}

void Renderer::SetVsync(bool vsync) {
    vsync_ = vsync;
    if (presenter_) presenter_->SetVsync(vsync);
    debugOverlay_.SetInfo(gpu_->GetDevice().Name() + (vsync ? "  vsync" : "  no vsync"));
}

bool Renderer::ShouldClose() const {
    return window_.ShouldClose();
}

void Renderer::NoteResidentFailure(const char *what) {
    ResidentChoice &choice = residentChoice_;
    ++choice.failures;
    // A few failures in a run turn the resident windows off for good.
    constexpr int MostFailures = 3;
    if (choice.failures == MostFailures && !choice.failed) {
        choice.failed = true;
        std::fprintf(stderr, "renderer: resident windows off after %d failures (last: %s)\n", MostFailures, what);
    }
}

void Renderer::SetTitle(const std::string &title) {
    // (Drawn on the CPU because no GPU could: said where it shows.)
    const bool software = gpu_ != nullptr && gpu_->GetDevice().Software();
    window_.SetTitle(software ? title + " (no usable GPU: drawn by the CPU)" : title);
}

void Renderer::SetAnimationClock(
        std::optional<double> secondsSinceRaceStart) {
    animationClockSeconds_ = secondsSinceRaceStart;
}

void Renderer::UpdateShaderFunctions(std::uint32_t selectedAdapterTimeMs) {
    shaderFunctionAdapterTimeMs_ = selectedAdapterTimeMs;
    for (auto &cache : materialCloudUvCaches_) {
        cache.Update(selectedAdapterTimeMs);
    }
}

void Renderer::SetScenePrestartDurationMs(std::uint32_t durationMs) {
    scenePrestartDurationMs_ = durationMs;
}

bool Renderer::ReadFramePixels(std::vector<unsigned char> *rgbTopDown,
                                 int *outWidth, int *outHeight,
                                 std::string *error) const {
    int width = 0;
    int height = 0;
    if (headless_) {
        width = headlessWidth_;
        height = headlessHeight_;
    } else if (external_) {
        width = externalWidth_;
        height = externalHeight_;
    } else {
        if (!window_.IsOpen()) {
            if (error != nullptr) {
                *error = "capture requested without a window";
            }
            return false;
        }
        window_.FramebufferSize(&width, &height);
    }
    if (width <= 0 || height <= 0) {
        if (error != nullptr) {
            *error = "capture requested for an empty framebuffer";
        }
        return false;
    }
    vk::Image *image = external_ ? externalColor_
                                 : (presentationColorTexture_ != 0u ? &gpu_->ImageOf(presentationColorTexture_)
                                                                    : nullptr);
    if (image == nullptr) {
        if (error != nullptr) {
            *error = "capture requested without a frame image";
        }
        return false;
    }
    width = std::min(width, static_cast<int>(image->Width()));
    height = std::min(height, static_cast<int>(image->Height()));
    std::vector<std::byte> texels;
    try {
        texels = gpu_->Read(*image, 0u, 0u, 0, 0, static_cast<std::uint32_t>(width),
                            static_cast<std::uint32_t>(height));
    } catch (const std::exception &failure) {
        if (error != nullptr) {
            *error = std::string("framebuffer read failed: ") + failure.what();
        }
        return false;
    }
    const bool bgra = image->Desc().format == VK_FORMAT_B8G8R8A8_UNORM;
    std::vector<unsigned char> rows(
            static_cast<std::size_t>(width) * height * 3u);
    for (std::size_t texel = 0u; texel < rows.size() / 3u; ++texel) {
        const auto *source = reinterpret_cast<const unsigned char *>(texels.data()) + texel * 4u;
        rows[texel * 3u + 0u] = source[bgra ? 2u : 0u];
        rows[texel * 3u + 1u] = source[1u];
        rows[texel * 3u + 2u] = source[bgra ? 0u : 2u];
    }
    if (rgbTopDown != nullptr) {
        // Frames keep GL's bottom-up rows; flip into top-down output order.
        rgbTopDown->resize(rows.size());
        const std::size_t rowBytes = static_cast<std::size_t>(width) * 3u;
        for (int y = 0; y < height; ++y) {
            std::copy_n(
                    rows.data() + static_cast<std::size_t>(height - 1 - y) *
                                          rowBytes,
                    rowBytes,
                    rgbTopDown->data() + static_cast<std::size_t>(y) *
                                                 rowBytes);
        }
    }
    if (outWidth != nullptr) {
        *outWidth = width;
    }
    if (outHeight != nullptr) {
        *outHeight = height;
    }
    return true;
}

bool Renderer::CaptureFrame(const std::string &path,
                              std::string *error) const {
    std::vector<unsigned char> pixels;
    int width = 0;
    int height = 0;
    if (!ReadFramePixels(&pixels, &width, &height, error)) {
        return false;
    }
    std::ofstream output(path, std::ios::binary);
    if (!output) {
        if (error != nullptr) {
            *error = "capture output could not be opened";
        }
        return false;
    }
    output << "P6\n" << width << ' ' << height << "\n255\n";
    output.write(reinterpret_cast<const char *>(pixels.data()),
                 static_cast<std::streamsize>(pixels.size()));
    if (!output) {
        if (error != nullptr) {
            *error = "capture output write failed";
        }
        return false;
    }
    return true;
}

void Renderer::PumpLightMapBake() {
    if (std::optional<LightMapBakeOutput> output = lightMapBakeJob_->Take()) {
        // Same texture, new texels: draws and their packets keep their
        // bindings. The upload is ordered after earlier frames' reads.
        vk::Image &lightMapImage = gpu_->ImageOf(lightMapTexture_);
        if (output->textureLevels && output->textureLevels->LevelCount() == lightMapImage.Desc().mipLevels &&
            output->instanceMappings == preLightMappings_) {
            // Encoded on the device: copied once the encode's semaphore is
            // reached, the buffer kept until this frame retires.
            gpu_->Vulkan().WaitOnNextSubmit(output->textureLevels->Done(), VK_PIPELINE_STAGE_TRANSFER_BIT,
                                            output->textureLevels->DoneValue());
            const VkCommandBuffer commands = gpu_->Outside();
            lightMapImage.Transition(commands, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
            output->textureLevels->RecordCopy(commands, lightMapImage.Handle());
            lightMapImage.Transition(commands, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
            gpu_->Vulkan().Retire([levels = output->textureLevels]() {});
        } else if (output->levels.size() == lightMapImage.Desc().mipLevels &&
            output->instanceMappings == preLightMappings_) {
            for (std::size_t level = 0u; level < output->levels.size(); ++level) {
                const auto size = std::max(output->atlasSize >> level, 1u);
                gpu_->Upload(lightMapTexture_, static_cast<std::uint32_t>(level), 0u, 0u, 0u, size, size,
                             output->levels[level].data(), output->levels[level].size());
            }
        } else {
            std::fprintf(stderr, "background light map does not fit its texture\n");
        }
        if (RenderDiagnostics::Get().diagnostics) {
            std::fprintf(stderr, "background light map %s: %s bake=%.3fs compress=%.3fs backend=%s\n",
                         output->final ? "full" : "coarse", output->fromCache ? "cache" : "baked",
                         output->bakeSeconds, output->compressSeconds, output->backend.c_str());
        }
    }
    if (!lightMapBakeJob_->Finished()) return;
    std::string failure;
    if (lightMapBakeJob_->Failed(&failure)) {
        std::fprintf(stderr, "background light-map bake failed: %s\n", failure.c_str());
    }
    lightMapBakeJob_.reset();
    if (!deferredClassicDynamicVertices_.empty()) {
        auto scene = std::const_pointer_cast<sandbox::PhysicsSandboxRenderScene>(scene_);
        for (auto &[meshIndex, vertices] : deferredClassicDynamicVertices_) {
            scene->meshes[meshIndex].vertices = std::move(vertices);
        }
        deferredClassicDynamicVertices_.clear();
    }
}

void Renderer::DestroyGpuResources() {
    pendingLightMapBake_.reset();
    lightMapBakeJob_.reset();
    deferredClassicDynamicVertices_.clear();
    if (gpu_ == nullptr) {
        return;
    }
    gpu_->Vulkan().Drain();
    debugOverlay_.Release();
    materialAuthoredPreLight_.clear();
    materialAuthoredTSelfI_.clear();
    materialAuthoredWorld_.clear();
    particleAuthoredPasses_.clear();
    particleBitmapBindings_.clear();
    materialNativeWaterTargets_.clear();
    materialNativeShaders_.clear();
    nativeWorldResources_.reset();
    materialAuthoredTSelfISamplers_.clear();
    ;
    ;
    gpu_->DestroyBuffer(sharedNativeUnitVectorBuffer_);
    sharedNativeUnitVectorBuffer_ = 0u;
    ;
    gpu_->DestroyBuffer(sharedVertexBuffer_);
    gpu_->DestroyBuffer(sharedIndexBuffer_);
    sharedVertexBuffer_ = sharedIndexBuffer_ = 0u;
    for (Mesh &mesh : meshes_) {
        gpu_->DestroyBuffer(mesh.indexBuffer);
        gpu_->DestroyBuffer(mesh.vertexBuffer);
        gpu_->DestroyBuffer(mesh.spritePointsBuffer);
        gpu_->DestroyBuffer(mesh.nativeUnitVectorBuffer);
    }
    meshes_.clear();
    gpu_->DestroyBuffer(worldVertexPrelightBuffer_);
    worldVertexPrelightBuffer_ = 0u;
    worldVertexPrelightOffsets_.clear();
    worldPackedInstances_.clear();
    worldIdentityPackedInstances_.clear();
    gpu_->DestroyBuffer(worldPackedPositionBuffer_);
    worldPackedPositionBuffer_ = 0u;
    worldPackedPositionOffsets_.clear();
    worldPackedSpriteCenters_.clear();
    worldPackedSpriteOffsets_.clear();
    worldPackedPositionFrames_.clear();
    worldShadowPhysicalSources_.clear();
    gpu_->DestroyBuffer(tunnelPackedNormalBuffer_);
    tunnelPackedNormalBuffer_ = 0u;
    tunnelPackedNormalOffsets_.clear();
    materialNativeTunnelReflection_.clear();
    materialTunnelReflectionXy_.clear();
    worldMipRefreshCells_.clear();
    worldPlaneCullScene_.reset();
    worldOutsideOnlySources_.clear();
    worldBaseFrameCache_ = {}
    ;
    worldMipRuntime_.reset();
    preLightMappings_.clear();
    for (Texture &texture : textures_) {
        gpu_->DestroyTexture(texture.name);
    }
    textures_.clear();
    materialShadowSamplers_.clear();
    materialWaterFogAlphaSamplers_.clear();
    materialGeneratedSpecularSamplers_.clear();
    materialEnvironmentCubeSamplers_.clear();
    materialSkyCloudFunctions_.clear();
    materialClassicSamplers_.clear();
    materialSurfaceSamplers_.clear();
    materialWaterSamplers_.clear();
    vehicleFlareStates_.clear();
    flarePresentation_.Reset();
    ghostVehicleFlareStates_.clear();
    directionalFlareState_ = {}
    ;
    gpu_->DestroyTexture(skyTexture_);
    skyTexture_ = 0u;
    gpu_->DestroyTexture(skyCeilingTexture_);
    skyCeilingTexture_ = 0u;
    gpu_->DestroyTexture(skyColorTexture_);
    skyColorTexture_ = 0u;
    gpu_->DestroyTexture(sunFlareTexture_);
    sunFlareTexture_ = 0u;
    gpu_->DestroyTexture(moonFlareTexture_);
    moonFlareTexture_ = 0u;
    gpu_->DestroyTexture(defaultFlareTexture_);
    defaultFlareTexture_ = 0u;
    gpu_->DestroyTexture(vehicleFlareTexture_);
    vehicleFlareTexture_ = 0u;
    gpu_->DestroyTexture(environmentTexture_);
    environmentTexture_ = 0u;
    gpu_->DestroyTexture(environmentTextureFromLevel3_);
    environmentTextureFromLevel3_ = 0u;
    gpu_->DestroyTexture(softEnvironmentTexture_);
    softEnvironmentTexture_ = 0u;
    gpu_->DestroyTexture(materialEnvironmentTexture_);
    materialEnvironmentTexture_ = 0u;
    gpu_->DestroyTexture(ambientCubeTexture_);
    ambientCubeTexture_ = 0u;
    gpu_->DestroyTexture(cloudTexture_);
    cloudTexture_ = 0u;
    gpu_->DestroyTexture(nativeCloudTexture_);
    nativeCloudTexture_ = 0u;
    gpu_->DestroyTexture(vehicleCloudTexture_);
    vehicleCloudTexture_ = 0u;
    gpu_->DestroyTexture(lightMapTexture_);
    lightMapTexture_ = 0u;
    lightMapTexturePackedAd_ = false;
    gpu_->DestroyTexture(vehicleSkinTexture_);
    vehicleSkinTexture_ = 0u;
    gpu_->DestroyTexture(ghostVehicleSkinTexture_);
    ghostVehicleSkinTexture_ = 0u;
    skyProgram_.reset();
    for (vk::TextureId texture : unitedFontTextures_) gpu_->DestroyTexture(texture);
    unitedFontTextures_.clear();
    gpu_->DestroyTexture(ledFontTexture_);
    gpu_->DestroyTexture(hudBottomTexture_);
    gpu_->DestroyTexture(hudRaceTimerTexture_);
    gpu_->DestroyTexture(hudCountdownTexture_);
    gpu_->DestroyTexture(hudChallengeTexture_);
    gpu_->DestroyTexture(hudBgs1Texture_);
    gpu_->DestroyTexture(hudIconsTexture_);
    gpu_->DestroyTexture(hudPlayerCardTexture_);
    gpu_->DestroyTexture(hudPlayerCardSecondaryTexture_);
    gpu_->DestroyTexture(silverMedalTexture_);
    gpu_->DestroyTexture(goldMedalTexture_);
    gpu_->DestroyTexture(authorMedalTexture_);
    gpu_->DestroyTexture(avatarTexture_);
    ledFontTexture_ = 0u;
    hudBottomTexture_ = 0u;
    hudRaceTimerTexture_ = 0u;
    hudCountdownTexture_ = 0u;
    hudChallengeTexture_ = 0u;
    hudBgs1Texture_ = 0u;
    hudIconsTexture_ = 0u;
    hudPlayerCardTexture_ = 0u;
    hudPlayerCardSecondaryTexture_ = 0u;
    silverMedalTexture_ = 0u;
    goldMedalTexture_ = 0u;
    authorMedalTexture_ = 0u;
    avatarTexture_ = 0u;
    hudProgram_.reset();
    gpu_->DestroyTexture(hemiNormalTexture_);
    hemiNormalTexture_ = 0u;
    gpu_->DestroyTexture(hemiSpecTexture_);
    hemiSpecTexture_ = 0u;
    hemiProgram_.reset();
    for (vk::TextureId *texture : {&deferredRandomTexture_, &deferredDepthTexture_, &deferredNormalTexture_,
                                   &deferredDepthStencil_, &deferredShadowTextures_[0], &deferredShadowTextures_[1],
                                   &deferredDepthTopTexture_, &deferredNormalTopTexture_}) {
        if (*texture != 0u) gpu_->DestroyTexture(*texture);
        *texture = 0u;
    }
    deferredEffects_.reset();
    deferredFlipProgram_.reset();
    if (deferredQuadBuffer_ != 0u) gpu_->DestroyBuffer(deferredQuadBuffer_);
    deferredQuadBuffer_ = 0u;
    gpu_->DestroyTexture(lightFromMapDepthTexture_);
    lightFromMapDepthTexture_ = 0u;
    gpu_->DestroyTexture(lightFromMapColorTexture_);
    gpu_->DestroyTexture(lightFromMapBackupTexture_);
    lightFromMapBackupTexture_ = 0u;
    lightFromMapReads_.clear();
    lightFromMapColorTexture_ = 0u;
    gpu_->DestroyTexture(lightFromMapMipTexture_);
    lightFromMapMipTexture_ = 0u;
    lightFromMapMipProgram_.reset();
    lightFromMapProgram_.reset();
    gpu_->DestroyTexture(cloudLightOccTexture_);
    cloudLightOccTexture_ = 0u;
    cloudLightOccCopyProgram_.reset();
    cloudLightOccProgram_.reset();
    for (vk::TextureId texture : shadowDepthTextures_) gpu_->DestroyTexture(texture);
    shadowDepthTextures_.fill(0u);
    lightFromMapColorsPending_ = false;
    gpu_->DestroyTexture(shadowStaticTexture_);
    shadowStaticTexture_ = 0u;
    shadowStaticSize_ = 0;
    for (const auto &standIn : waterReflectionStandIns_) gpu_->DestroyTexture(standIn.second);
    waterReflectionStandIns_.clear();
    shadowStaticKey_.clear();
    shadowProgram_.reset();
    shadowOpaqueProgram_.reset();
    shadowSpriteProgram_.reset();
    shadowOpaqueSpriteProgram_.reset();
    gpu_->DestroyTexture(vehicleShadowScratchTexture_);
    vehicleShadowScratchTexture_ = 0u;
    gpu_->DestroyTexture(vehicleShadowDistanceRampTexture_);
    vehicleShadowDistanceRampTexture_ = 0u;
    for (vk::TextureId texture : vehicleShadowTextures_) gpu_->DestroyTexture(texture);
    vehicleShadowTextures_.fill(0u);
    vehicleShadowReceiverProgram_.reset();
    vehicleShadowBlurProgram_.reset();
    vehicleShadowCasterProgram_.reset();
    gpu_->DestroyTexture(vehicleProjectorTexture_);
    vehicleProjectorTexture_ = 0u;
    gpu_->DestroyTexture(headlightTexture_);
    headlightTexture_ = 0u;
    vehicleProjectorProgram_.reset();
    gpu_->DestroyBuffer(vehicleFlareVertexBuffer_);
    vehicleFlareVertexBuffer_ = 0u;
    vehicleFlareProgram_.reset();
    vehicleFlareOcclusionProgram_.reset();
    gpu_->DestroyBuffer(vehicleParticleVertexBuffer_);
    vehicleParticleVertexBuffer_ = 0u;
    vehicleParticleProgram_.reset();
    vehicleParticles_.clear();
    vehicleParticlePriorPreparedParticles_.clear();
    vehicleParticlePriorPreparedPresentationTimeMs_.reset();
    vehicleParticleEmissionAccumulators_.clear();
    vehicleParticleEmitterLastPositions_.clear();
    vehicleParticleEmitterLastEmissionTimes_.clear();
    vehicleParticleEmitterScheduleStates_.clear();
    vehicleParticleGroupNextSlots_.clear();
    vehicleParticleGroupBirthSequences_.clear();
    vehicleParticleEmitterBirthSequences_.clear();
    gpu_->DestroyTexture(sceneDepthTexture_);
    sceneDepthTexture_ = 0u;
    gpu_->DestroyTexture(backgroundDepthTexture_);
    backgroundDepthTexture_ = 0u;
    gpu_->DestroyTexture(sceneColorTexture_);
    sceneColorTexture_ = 0u;
    gpu_->DestroyTexture(depthOfFieldTexture_);
    depthOfFieldTexture_ = 0u;
    gpu_->DestroyTexture(depthBlurTexture_);
    depthBlurTexture_ = 0u;
    waterTargets_.reset();
    waterSupportedSamples_.clear();
    waterResolveState_ = 0u;
    waterResolve_.reset();
    waterTexturePost_.reset();
    waterStencil_.reset();
    waterTargetViewportWidth_ = 0;
    waterTargetViewportHeight_ = 0;
    gpu_->DestroyTexture(vdepDepthTexture_);
    gpu_->DestroyTexture(vdepColorTexture_);
    gpu_->DestroyTexture(vdepGutterTexture_);
    vdepGutterProgram_.reset();
    depthResetProgram_.reset();
    racePath_.Release();
    raceHolograms_.Release();
    vdepDepthTexture_ = 0u;
    vdepColorTexture_ = 0u;
    vdepGutterTexture_ = 0u;
    vdepTargetWidth_ = 0;
    vdepTargetHeight_ = 0;
    postProgram_.reset();
    depthBlurProgram_.reset();
    gpu_->DestroyTexture(fogTexture_);
    fogTexture_ = 0u;
    fogProgram_.reset();
    for (vk::TextureId texture : bloomTextures_) gpu_->DestroyTexture(texture);
    bloomTextures_[0] = 0u;
    bloomTextures_[1] = 0u;
    bloomProgram_.reset();
    gpu_->DestroyTexture(colorsTexture_);
    colorsTexture_ = 0u;
    colorsProgram_.reset();
    colorsTilePixels_.clear();
    colorsTileWidth_ = 0u;
    colorsTileHeight_ = 0u;
    gpu_->DestroyBuffer(vehicleIndexBuffer_);
    gpu_->DestroyBuffer(vehicleVertexBuffer_);
    if (residentVariant_.valid()) residentVariant_.wait();
    program_.reset();
}

} // namespace foreverviewer
