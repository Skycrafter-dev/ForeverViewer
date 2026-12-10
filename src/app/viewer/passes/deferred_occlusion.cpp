#include "app/viewer/game_programs.h"
#include "app/viewer/draw/instance_recording.h"
#include "app/viewer/frame/frame_camera.h"
#include "app/viewer/frame/frame_context.h"
#include "app/viewer/frame/instance_visibility.h"
#include "app/viewer/frame/main_view_culling.h"
#include "app/viewer/native_deferred_effects_draw.h"
#include "app/viewer/native_deferred_occlusion.h"
#include "app/viewer/native_deferred_prepass.h"
#include "app/viewer/authored_std_gpu_pass.h"
#include "app/viewer/native_std_gpu_programs.h"
#include "app/viewer/native_world_resources.h"
#include "app/viewer/renderer_internals.h"
#include "app/viewer/renderer_shared.h"
#include "app/viewer/shadows/shadow_cascades.h"
#include "app/viewer/standalone_lightmap_baker.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <utility>

namespace foreverviewer {

namespace sandbox = forevervalidator::experimental;

// DeferedShadow_RenderImageSpace's pre-passes and resolve: the opaque draws
// (the main lists, native-bound and +415 output-alpha) into the linear
// depth, then into the face normals over the same depth, then the occlusion
// mask the world programs read. `drawMainWindow` draws the main window's
// instances from their own recordings.
void Renderer::DrawDeferredOcclusion(vk::DrawState &ds, const FrameContext &frame,
                                     MainViewCulling &culling, const ShadowCascades &shadows,
                                     FunctionRef<bool(const sandbox::PhysicsSandboxRenderInstance &)> mainOpaqueVisible,
                                     FunctionRef<void(int)> drawMainWindow, bool occlusionPass) {
    // DeferedShadow_RenderImageSpace's pre-passes: the opaque draws
    // (the main lists, native-bound and +415 output-alpha) into the
    // linear depth, then into the face normals over the same depth.
    vk::DrawState &main = MainState();
    main.RecordInto(nullptr);
    const vk::DrawState::Saved deferredSaved = main.Save();
    if (!occluderStart_) occluderStart_ = std::make_unique<vk::DrawState>(*gpu_);
    occluderStart_->KeepValuesOf(main);
    // (Before the scene pass begins: it draws the background and clears
    // its depth after.)
    const vk::PassTarget sceneTarget = gpu_->CurrentTarget();
    frame.pass.mainSceneColor = true;
    frame.pass.useMainMipLevels = true;
    // RenderVisual's prepass queues (NativeDeferredPrepassQueue): a static
    // visual whose shader requires 0x100 (or a late phase) is left out;
    // dynamic collections (the vehicles) take +409.
    const auto prepassEligible = [&](const sandbox::PhysicsSandboxRenderInstance &instance) {
        const auto &material = scene_->materials[instance.materialIndex];
        const auto queue = NativeDeferredPrepassQueue(1u, material.effectiveShaderRequirementFlags.value_or(
                material.shaderRequirementFlags));
        if (!queue) return false;
        // The general queues' consumer (0099f0e0, as the image-space
        // pass calls it) skips a record whose shader has archive flag
        // 0x200000 (the transparent shaders'); the basic queues do not.
        const bool basic = *queue == 0u || *queue == 3u;
        return basic || (material.shaderFlags & 0x200000u) == 0u;
    };
    std::vector<const sandbox::PhysicsSandboxRenderInstance *> nativeOpaque;
    for (const auto *instance : lists_.classifiedLists.worldOpaque) {
        if (NativeWorldBinding(*instance) != nullptr && mainOpaqueVisible(*instance) &&
            prepassEligible(*instance)) nativeOpaque.push_back(instance);
    }
    for (const auto *instance : lists_.drawFrameLists.worldOutputAlpha) {
        if (!MainWorldGeometryRejected(culling, frame, *instance) && prepassEligible(*instance)) nativeOpaque.push_back(instance);
    }
    // The water visuals queue like any other: the image-space pass
    // draws those its queue rule keeps.
    for (const auto *instance : lists_.classifiedLists.water) {
        if (!MainWorldGeometryRejected(culling, frame, *instance) && prepassEligible(*instance)) nativeOpaque.push_back(instance);
    }
    std::vector<const sandbox::PhysicsSandboxRenderInstance *> vehiclePrepass;
    for (const auto *instance : lists_.drawFrameLists.vehicleOpaque) {
        if (frame.visibility.DrawEligible(*instance)) vehiclePrepass.push_back(instance);
    }
    if (resident_.deferredMasterSource != resident_.mainOpaqueVersion) {
        resident_.deferredMaster.clear();
        for (const auto *instance : resident_.mainOpaqueMaster) {
            if (prepassEligible(*instance)) resident_.deferredMaster.push_back(instance);
        }
        resident_.deferredMasterSource = resident_.mainOpaqueVersion;
        ++resident_.deferredMasterVersion;
    }
    const auto drawPrepass = [&](const vk::DrawState::DepthOnlyRule &rule) {
        // (Authored native draws take the world program here: the rule
        // forces its pre-pass outputs.)
        deferred_.prepassActive = true;
        gpu_->DepthOnly(&rule);
        drawMainWindow(-1);
        DrawInstances(frame, vehiclePrepass);
        frame.pass.nativeWorld = true;
        DrawInstances(frame, nativeOpaque);
        frame.pass.nativeWorld = false;
        gpu_->DepthOnly(nullptr);
        deferred_.prepassActive = false;
    };
    // The game's pre-pass programs, made once: GeomToDepth (vertex 3, pixel
    // GeomToDepth[_Alpha01]) and GeomToFaceNormalInC (vertex 7, pixel
    // GeomToFaceNormalInC[_Alpha01]), as 0099aa80 pairs them.
    if (!deferred_.stdGpuTried && nativeWorldResources_ && GamePrograms() && !GameProgramsExclude("prepass")) {
        deferred_.stdGpuTried = true;
        namespace P = NativeStdGpuPixel;
        namespace V = NativeStdGpuVertex;
        const std::array<std::array<std::uint32_t, 3>, 4> pairs{{
                {V::GeomToDepth, 0u, P::GeomToDepth}, {V::GeomToDepth, V::Alpha01Flags, P::Alpha01(P::GeomToDepth)},
                {V::GeomToFaceNormalInC, 0u, P::GeomToFaceNormalInC},
                {V::GeomToFaceNormalInC, V::Alpha01Flags, P::Alpha01(P::GeomToFaceNormalInC)}}};
        for (std::size_t index = 0; index < pairs.size(); ++index) {
            std::string error;
            deferred_.stdGpu[index] = AuthoredStdGpuPass::Create(*gpu_, *nativeWorldResources_, pairs[index][0],
                    pairs[index][1], pairs[index][2], &error);
            if (!deferred_.stdGpu[index]) std::fprintf(stderr, "Pre-pass program %zu unavailable: %s\n", index, error.c_str());
        }
    }
    if (GamePrograms() &&
            std::all_of(deferred_.stdGpu.begin(), deferred_.stdGpu.end(), [](const auto &pass) { return pass != nullptr; })) {
        // As the game draws them: GeomToDepth into the linear depth, then
        // GeomToFaceNormalInC into the face normals over the same depth.
        // (FOREVERVIEWER_GAME_WINDOWS: the main instances through their
        // windows, else tested here.)
        static const bool gameWindows = [] {
            const char *value = std::getenv("FOREVERVIEWER_GAME_WINDOWS");
            return value == nullptr || std::strcmp(value, "0") != 0;
        }();
        std::vector<const sandbox::PhysicsSandboxRenderInstance *> residentPrepass;
        if (!gameWindows)
            for (const auto *instance : resident_.deferredMaster)
                if (mainOpaqueVisible(*instance)) residentPrepass.push_back(instance);
        const auto drawStdGpu = [&](std::uint32_t mode) {
            deferred_.prepassActive = true;
            deferred_.stdGpuMode = mode;
            if (gameWindows) drawMainWindow(static_cast<int>(mode) - 1);
            else DrawInstances(frame, residentPrepass);
            DrawInstances(frame, vehiclePrepass);
            frame.pass.nativeWorld = true;
            DrawInstances(frame, nativeOpaque);
            frame.pass.nativeWorld = false;
            deferred_.stdGpuMode = 0u;
            deferred_.prepassActive = false;
        };
        gpu_->SetTarget(TextureTarget(*gpu_, deferred_.depthTexture, deferred_.depthStencil));
        ds.Viewport(0.0f, 0.0f, static_cast<float>(frame.width), static_cast<float>(frame.height));
        ds.ClearColor(1.0f, 1.0f, 1.0f, 1.0f, 0u);
        ds.ClearDepthStencil(true, 1.0f);
        ds.ColorMask(true, true, true, true, 0u);
        drawStdGpu(1u);
        // The face normals feed the occlusion alone: without it the game
        // draws the depth pass only.
        if (occlusionPass) {
            gpu_->SetTarget(TextureTarget(*gpu_, deferred_.normalTexture, deferred_.depthStencil));
            ds.Viewport(0.0f, 0.0f, static_cast<float>(frame.width), static_cast<float>(frame.height));
            ds.ClearColor(127.0f / 255.0f, 127.0f / 255.0f, 0.0f, 0.0f, 0u);
            drawStdGpu(2u);
        }
    } else {
    // (Native draws the two in turn; one pass with both targets writes
    // the same values.)
    vk::PassTarget prepassTarget = TextureTarget(*gpu_, deferred_.depthTexture, deferred_.depthStencil);
    prepassTarget.colors[1] = &gpu_->ImageOf(deferred_.normalTexture);
    prepassTarget.colorCount = 2u;
    gpu_->SetTarget(prepassTarget);
    // The window's commands written by the GPU, before its pass.
    if (gpu_->CurrentPass() == nullptr && gpu_->GetDevice().Capabilities().bufferDeviceAddress) {
        if (!resident_.deferredCommands) resident_.deferredCommands = std::make_unique<vk::ResidentCommands>(*gpu_);
        resident_.deferredCommands->Reserve();
    }
    ds.Viewport(0.0f, 0.0f, static_cast<float>(frame.width), static_cast<float>(frame.height));
    ds.ClearColor(1.0f, 1.0f, 1.0f, 1.0f, 0u);
    ds.ClearColor(127.0f / 255.0f, 127.0f / 255.0f, 0.0f, 0.0f, 1u);
    ds.ClearDepthStencil(true, 1.0f);
    drawPrepass(deferred_.depthRule);
    }
    // The native chain keeps its targets top row first: copy the two.
    const auto flipInto = [&](vk::TextureId destination, vk::TextureId source) {
        gpu_->SetTarget(TextureTarget(*gpu_, destination));
        ds.Viewport(0.0f, 0.0f, static_cast<float>(frame.width), static_cast<float>(frame.height));
        ds.Scissor(false);
        ds.DepthTest(false);
        ds.DepthWrite(false);
        ds.BlendEnable(false);
        ds.CullEnable(false);
        ds.UseProgram(worldProgram_.deferredFlipProgram.get());
        vk::SamplerDesc point = gpu_->Sampling(source);
        ds.SetTexture(worldProgram_.deferredFlipSourceSlot, source, point);
        ds.Draw(3u);
    };
    flipInto(deferred_.depthTopTexture, deferred_.depthTexture);
    if (occlusionPass) flipInto(deferred_.normalTopTexture, deferred_.normalTexture);
    // DeferredShadowPssm, OccZCmp and BlurHV_Depth into the light mask.
    {
        const auto W = static_cast<std::uint32_t>(frame.width), H = static_cast<std::uint32_t>(frame.height);
        const float halfX = 0.5f / static_cast<float>(W), halfY = 0.5f / static_cast<float>(H);
        const auto frustum = NativeDeferredPerspectiveFrustum(frame.camera.fieldOfViewDegrees, static_cast<float>(frame.width) / frame.height,
                                                             frame.camera.nearDistance, frame.camera.farDistance);
        NativeDeferredEffectGeometry quad;
        quad.vertices = &deferred_.quadInput;
        quad.count = 6u;
        NativeDeferredEffectRaster raster;
        // DXVK's D3D9 rasterization: the pixel grid half a pixel off the
        // viewport's, so the prepared half-texel offsets land on texel
        // centres (not on their edges, which drivers round apart).
        raster.viewport = {{0.5f, 0.5f, static_cast<float>(frame.width), static_cast<float>(frame.height)}};
        raster.scissor = {{0, 0, frame.width, frame.height}};
        const auto pointSampler = [&](vk::TextureId texture) {
            vk::SamplerDesc sampler = gpu_->Sampling(texture);
            sampler.minFilter = sampler.magFilter = VK_FILTER_NEAREST;
            sampler.mipmaps = false;
            sampler.addressU = sampler.addressV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
            return sampler;
        };
        // Camera (D3D: x right, y up, z forward) to each cascade's map.
        glm::mat4 cameraToWorldD3D = frame.camera.cameraToWorld;
        cameraToWorldD3D[2] = -cameraToWorldD3D[2];
        std::vector<NativeDeferredShadowMatrix> cameraToShadow;
        std::vector<std::array<float, 2>> splitWeights;
        // The base map, then the active splits (as shadowSpecularFor).
        std::vector<std::size_t> activeCascades{0u};
        for (std::size_t cascade = 1u + static_cast<std::size_t>(shadows.firstSplit); cascade < ShadowCascadeCount; ++cascade)
            activeCascades.push_back(cascade);
        const unsigned shadowCount = static_cast<unsigned>(activeCascades.size());
        for (const std::size_t cascade : activeCascades) {
            const glm::mat4 product = shadows.textureProjections[cascade] * cameraToWorldD3D;
            NativeDeferredShadowMatrix rows{};
            for (int row = 0; row < 4; ++row)
                for (int column = 0; column < 4; ++column) rows[row * 4 + column] = product[column][row];
            cameraToShadow.push_back(rows);
            if (cascade > 0u)
                splitWeights.push_back({{shadows.splitWeights[cascade - 1u].x, shadows.splitWeights[cascade - 1u].y}});
        }
        gpu_->SetTarget(TextureTarget(*gpu_, deferred_.shadowTextures[0]));
        ds.ClearColor(1.0f, 1.0f, 1.0f, 1.0f);
        // The world programs shade their own shadow lookups (the same
        // values): the resolve runs for a dump of the mask and for the
        // game's own receiver programs.
        // The game's own receiver programs read
        // the resolved mask, as the game's do.
        const bool resolveShadows = CACHED_GETENV("FOREVERVIEWER_DEFERRED_DUMP") != nullptr ||
                GamePrograms();
        if (const auto constants = resolveShadows
                ? BuildNativeDeferredShadowConstants(frustum, cameraToShadow, splitWeights)
                : std::nullopt) {
            NativeDeferredHardwareShadowParameters resolve;
            resolve.shadowCount = shadowCount;
            resolve.projection = {{{{-1.0f, 0.0f, 0.0f, 0.0f}}, {{0.0f, 1.0f, 0.0f, 0.0f}},
                                   {{0.0f, 0.0f, 0.5f, 0.5f}}, {{0.0f, 0.0f, 0.0f, 1.0f}}}};
            resolve.depthTexCoord = {{{{1.0f, 0.0f, 0.0f, halfX}}, {{0.0f, -1.0f, 0.0f, 1.0f + halfY}}}};
            resolve.constants = *constants;
            resolve.depth = {deferred_.depthTopTexture, pointSampler(deferred_.depthTopTexture)};
            for (unsigned i = 0; i < shadowCount; ++i)
                resolve.shadows[i] = {shadow_.depthTextures[activeCascades[i]],
                                      gpu_->Sampling(shadow_.depthTextures[activeCascades[i]])};
            raster.colorMask = 7u;
            deferred_.effects->DrawHardwareShadow(quad, resolve, raster);
        }
        // OccZCmp: occlusion into the alpha (none on a mood lit by a
        // light-map pack: the alpha keeps the clear's one).
        if (occlusionPass) {
        const float radius = mood_.ambientSettings.parameters.radius;
        const auto occlusion = BuildNativeDeferredOcclusionConstants(frustum, W, H, true, true, radius);
        NativeDeferredEffectParameters ao;
        ao.effect = NativeDeferredEffect::Occlusion;
        ao.vertex[0] = {{-1.0f, 0.0f, 0.0f, 0.0f}};
        ao.vertex[1] = {{0.0f, 1.0f, 0.0f, 0.0f}};
        ao.vertex[2] = {{0.0f, 0.0f, 0.5f, 0.5f}};
        ao.vertex[3] = {{0.0f, 0.0f, 0.0f, 1.0f}};
        ao.vertex[4] = {{1.0f, 0.0f, 0.0f, halfX}};
        ao.vertex[5] = {{0.0f, -1.0f, 0.0f, 1.0f + halfY}};
        ao.vertex[6] = {{static_cast<float>(W), static_cast<float>(H), 0.5f, 1.0f}};
        ao.vertex[7] = {{64.0f, 64.0f, 0.5f, 1.0f}};
        for (std::size_t i = 0; i < 5u; ++i) ao.vertex[8u + i] = occlusion.vertex[i];
        // SetShaderLoadFx_OccZCmp's eight sphere points.
        constexpr float a = 0.794105f, b = 0.328929f, c = 0.511081f;
        const std::array<std::array<float, 4>, 8> sphere{{{{-a, b, c, 0}}, {{b, -a, -c, 0}}, {{a, b, -c, 0}},
                {{-b, -a, c, 0}}, {{-a, -b, -c, 0}}, {{b, a, c, 0}}, {{a, -b, c, 0}}, {{-b, a, -c, 0}}}};
        for (std::size_t i = 0; i < 8u; ++i) ao.pixel[i] = sphere[i];
        for (std::size_t i = 0; i < 4u; ++i) ao.pixel[8u + i] = occlusion.pixel[i];
        ao.textures[0] = {deferred_.depthTopTexture, pointSampler(deferred_.depthTopTexture)};
        ao.textures[1] = {deferred_.normalTopTexture, pointSampler(deferred_.normalTopTexture)};
        ao.textures[2] = {deferred_.randomTexture, gpu_->Sampling(deferred_.randomTexture)};
        raster.colorMask = 8u;
        deferred_.effects->Draw(quad, ao, raster);
        if (const char *prefix = CACHED_GETENV("FOREVERVIEWER_DEFERRED_DUMP")) {
            gpu_->EndPass();
            vk::Image &image = gpu_->ImageOf(deferred_.shadowTextures[0]);
            const auto bytes = gpu_->Read(image, 0u, 0u, 0, 0, image.Width(), image.Height());
            std::ofstream out(std::string(prefix) + "-resolve.raw", std::ios::binary);
            out.write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        }
        // BlurHV_Depth with the mood's tap count (odd, rounded up) and
        // final power: horizontal into the scratch, vertical back into
        // the light mask's alpha.
        const std::uint32_t taps = mood_.ambientSettings.parameters.blurTapCount | 1u;
        for (const bool vertical : {false, true}) {
            if (taps != 15u && taps != 21u) break;
            NativeDeferredEffectParameters blur;
            blur.effect = taps == 15u ? NativeDeferredEffect::Blur15 : NativeDeferredEffect::Blur21;
            blur.vertex[0] = {{-1.0f, 0.0f, 0.0f, 0.0f}};
            blur.vertex[1] = {{0.0f, -1.0f, 0.0f, 0.0f}};
            blur.vertex[2] = {{0.0f, 0.0f, 0.5f, 0.5f}};
            blur.vertex[3] = {{0.0f, 0.0f, 0.0f, 1.0f}};
            blur.vertex[4] = {{1.0f, 0.0f, 0.0f, halfX}};
            blur.vertex[5] = {{0.0f, 1.0f, 0.0f, halfY}};
            blur.vertex[6] = {{1.0f, 0.0f, 0.0f, halfX}};
            blur.vertex[7] = {{0.0f, -1.0f, 0.0f, 1.0f - halfY}};
            const auto rows = BuildNativeDeferredBlurConstants(taps, W, H, frame.camera.farDistance, 0.1f,
                    mood_.ambientSettings.parameters.power, vertical);
            for (std::size_t i = 0; i < rows.size() && i < blur.pixel.size(); ++i) blur.pixel[i] = rows[i];
            blur.textures[0] = {deferred_.depthTopTexture, pointSampler(deferred_.depthTopTexture)};
            const vk::TextureId source = deferred_.shadowTextures[vertical ? 1 : 0];
            blur.textures[1] = {source, pointSampler(source)};
            gpu_->SetTarget(TextureTarget(*gpu_, deferred_.shadowTextures[vertical ? 0 : 1]));
            // The scratch takes every channel; only the occlusion returns
            // (the shadow RGB stays the resolve's, unblurred).
            raster.colorMask = vertical ? 8u : 15u;
            deferred_.effects->Draw(quad, blur, raster);
        }
        }
    }
    if (const char *prefix = CACHED_GETENV("FOREVERVIEWER_DEFERRED_DUMP")) {
        gpu_->EndPass();
        for (const auto &[texture, name] : {std::pair{deferred_.depthTexture, "depth"},
                                            std::pair{deferred_.normalTexture, "normal"},
                                            std::pair{deferred_.shadowTextures[0], "mask"}}) {
            vk::Image &image = gpu_->ImageOf(texture);
            const auto bytes = gpu_->Read(image, 0u, 0u, 0, 0, image.Width(), image.Height());
            std::ofstream out(std::string(prefix) + "-" + name + ".raw", std::ios::binary);
            out.write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        }
    }
    gpu_->SetTarget(sceneTarget);
    main.RestoreFrom(*occluderStart_, deferredSaved);
    vk::SamplerDesc maskSampler = gpu_->Sampling(deferred_.shadowTextures[0]);
    ds.SetTexture(worldProgram_.deferredMaskSlot, deferred_.shadowTextures[0], maskSampler);
    deferred_.maskReady = true;
}

}  // namespace foreverviewer
