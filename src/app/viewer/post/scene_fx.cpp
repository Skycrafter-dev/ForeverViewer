#include "app/viewer/post/scene_fx.h"

#include "app/viewer/draw/texture_upload.h"
#include "app/viewer/frame/frame_camera.h"
#include "app/viewer/frame/frame_clock.h"
#include "app/viewer/frame/frame_context.h"
#include "app/viewer/native_colors_arithmetic.h"
#include "app/viewer/native_colors_tile.h"
#include "app/viewer/native_scene_fx_runtime.h"
#include "app/viewer/post/colors_effect.h"
#include "app/viewer/render_diagnostics.h"
#include "app/viewer/renderer_internals.h"
#include "app/viewer/renderer_shared.h"
#include "app/viewer/scene_adapter_time.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include "app/viewer/native_water_targets.h"

namespace foreverviewer {


// The SceneFx chain over the fogged scene: depth of field, bloom and the
// Colors effect in the order the installed SceneFxNod chain places them.
SceneFxOutput Renderer::DrawSceneFx(vk::DrawState &ds, const FrameContext &frame, const RenderCameraOutput &camera,
                                    vk::TextureId foggedSceneTexture) {
    // The installed SceneFxNod chain places DepthOfFieldMRT inside Colors
    // and Bloom: the active node renders its selected input first, then
    // applies itself. Preserve that authored order instead of blurring the
    // already color-corrected and bloomed result.
    vk::TextureId sceneFxTexture = foggedSceneTexture;
    const auto sceneFxRoute = sceneFxRuntime_.BuildRenderRouteFromCallback();
    const auto rendersSceneFx = [&](NativeSceneFxEffectKind kind) {
        return std::any_of(sceneFxRoute.begin(), sceneFxRoute.end(),
                           [&](std::size_t index) {
            return sceneFxRuntime_.Node(index)->effectKind == kind;
        });
    };
    const MediaEffects *media = mediaEffects_ ? &*mediaEffects_ : nullptr;
    const bool renderColors = rendersSceneFx(NativeSceneFxEffectKind::Colors) || (media && media->colors);
    const bool renderBloom = rendersSceneFx(NativeSceneFxEffectKind::Bloom) || (media && media->bloom);
    const bool mediaDepthOfField = media && media->depthOfField;
    if (rendersSceneFx(NativeSceneFxEffectKind::DepthOfField) || mediaDepthOfField) {
        // FxRender refreshes FocusZ from CHmsCamera+356 whenever the
        // effect's override flag is clear. CHmsCamera::SetCamVal copies
        // GmLensVal::parameter1 into that field.
        // A MediaTracker depth blur forces FocusZ and sets the lens size
        // (CGameCtnMediaBlockFxBlurDepth 0x738a00).
        const float wantedFocus = mediaDepthOfField && media->forceFocus ? media->focusZ : camera.lens.parameter1;
        const float focusDistance = std::max(wantedFocus, frame.camera.nearDistance * 1.01f);
        const float focalBlur = std::max(mediaDepthOfField ? media->lensSize : depthOfField_.focalBlur, 0.01f);
        const float focalScale = focalBlur / std::max(
                std::abs(frame.camera.frustum[4] / focalBlur -
                         1.0f / focusDistance),
                1e-5f);
        gpu_->SetTarget(TextureTarget(*gpu_, targets_.depthBlurTexture));
        ds.Viewport(static_cast<float>(0), static_cast<float>(0), static_cast<float>(frame.width), static_cast<float>(frame.height));
        ds.UseProgram(postProgram_.depthBlurProgram.get());
        ds.SetTexture(postProgram_.depthBlurDepthTextureSlot, targets_.sceneDepthTexture);
        ds.Set(postProgram_.depthBlurNearFarSlot, frame.camera.nearDistance, frame.camera.farDistance);
        ds.Set(postProgram_.depthBlurFocusScaleSlot, focusDistance, focalScale);
        ds.Draw(3u);

        gpu_->SetTarget(TextureTarget(*gpu_, depthOfField_.texture));
        ds.Viewport(static_cast<float>(0), static_cast<float>(0), static_cast<float>(frame.width), static_cast<float>(frame.height));
        ds.UseProgram(postProgram_.program.get());
        // CSceneFxDepthOfField::CreateShaders assigns filtering mode zero to
        // the MRT scene-color sampler as well as DepthBlur.
        vk::SamplerDesc pointScene = gpu_->Sampling(foggedSceneTexture);
        pointScene.minFilter = pointScene.magFilter = VK_FILTER_NEAREST;
        ds.SetTexture(postProgram_.sceneTextureSlot, foggedSceneTexture, pointScene);
        ds.SetTexture(postProgram_.depthTextureSlot, targets_.depthBlurTexture);
        ds.Set(postProgram_.texelSizeSlot, 1.0f / frame.width, 1.0f / frame.height);
        if (frame.diagnostics.diagnostics) {
            static bool loggedDepthOfFieldFrame = false;
            if (!loggedDepthOfFieldFrame) {
                std::fprintf(stderr,
                             "depth of field frame fov=%g near=%g far=%g "
                             "lens=%g,%g focus=%g focalScale=%g maxCoc=%g\n",
                             frame.camera.fieldOfViewDegrees, frame.camera.nearDistance, frame.camera.farDistance,
                             camera.lens.parameter1, camera.lens.parameter2,
                             focusDistance, focalScale,
                             depthOfField_.maximumCoc);
                loggedDepthOfFieldFrame = true;
            }
        }
        ds.Set(postProgram_.maximumCocSlot, depthOfField_.maximumCoc);
        ds.Set(postProgram_.effectsEnabledSlot, true);
        ds.Draw(3u);
        sceneFxTexture = depthOfField_.texture;
    }
    const bool mediaPost = media && (media->bloom || media->colors);
    const bool runColorsComposite = (options_.postEffectsEnabled || mediaPost) &&
            (renderBloom || renderColors);
    if (runColorsComposite) {
        ds.UseProgram(postProgram_.bloomProgram.get());
        const auto bloomPass = [&](vk::TextureId source, vk::TextureId destination,
                                   bool extract, bool horizontal,
                                   float sourceWidth, float sourceHeight) {
            gpu_->SetTarget(TextureTarget(*gpu_, destination));
            ds.Viewport(static_cast<float>(0), static_cast<float>(0), static_cast<float>(targets_.bloomTargetWidth), static_cast<float>(targets_.bloomTargetHeight));
            ds.SetTexture(postProgram_.bloomSourceTextureSlot, source);
            ds.Set(postProgram_.bloomTexelSizeSlot, 1.0f / sourceWidth, 1.0f / sourceHeight);
            ds.Set(postProgram_.bloomExtractSlot, extract ? true : false);
            ds.Set(postProgram_.bloomHorizontalSlot, horizontal ? true : false);
            ds.Draw(3u);
        };
        if (renderBloom) {
            bloomPass(sceneFxTexture, targets_.bloomTextures[0], true, true,
                      static_cast<float>(frame.width), static_cast<float>(frame.height));
            bloomPass(targets_.bloomTextures[0], targets_.bloomTextures[1], false, true,
                      static_cast<float>(targets_.bloomTargetWidth),
                      static_cast<float>(targets_.bloomTargetHeight));
            bloomPass(targets_.bloomTextures[1], targets_.bloomTextures[0], false, false,
                      static_cast<float>(targets_.bloomTargetWidth),
                      static_cast<float>(targets_.bloomTargetHeight));
        } else {
            gpu_->SetTarget(TextureTarget(*gpu_, targets_.bloomTextures[0]));
            ds.Viewport(static_cast<float>(0), static_cast<float>(0), static_cast<float>(targets_.bloomTargetWidth), static_cast<float>(targets_.bloomTargetHeight));
            ds.Scissor(false);
            ds.ClearColor(0.0f, 0.0f, 0.0f, 0.0f);
        }

        // ComputeParamFromInputs indexes the camera GmIso4 as a GmMat3[2].
        // The second "matrix" begins at float 9, so m[0..2] are the camera
        // translation, not a rotation row. Chunk 0x0a034002 supplies the
        // per-axis spatial scales and time divisors after this projection.
        const glm::vec3 tileAxisU = glm::normalize(
                glm::vec3(0.0f, -1.0f, 1.0f));
        const glm::vec3 tileAxisV = glm::normalize(
                glm::vec3(2.0f, 1.0f, -1.0f));
        const float colorsTime = NativeSceneAdapterTimeSeconds(frame.times.presentationAdapterTimeMs);
        const auto tileUv = NativeColorsTileUv(
                {{glm::dot(tileAxisU, frame.camera.position), glm::dot(tileAxisV, frame.camera.position)}},
                colorsTile_.spatialScale, colorsTile_.weightRange, colorsTime);
        const float tileU = tileUv[0];
        const float tileV = tileUv[1];
        const std::array<std::uint8_t, 4> tilePixel = FilterWrappedPixel(
                colorsTile_.pixels, colorsTile_.width, colorsTile_.height,
                tileU, tileV);
        // SFxColorParams Set (0x7e9b50) and Add (0x7e9c00): every value
        // scaled by w, the modulate channels about 1.
        const auto setParams = [](const std::array<float, 12> &source, float w) {
            std::array<float, 12> out{};
            for (std::size_t i = 0; i < 12u; ++i)
                out[i] = (i >= 5u && i <= 7u) ? (source[i] - 1.0f) * w + 1.0f : source[i] * w;
            return out;
        };
        const auto addParams = [](std::array<float, 12> &target, const std::array<float, 12> &source, float w) {
            for (std::size_t i = 0; i < 12u; ++i)
                target[i] += (i >= 5u && i <= 7u) ? (source[i] - 1.0f) * w : source[i] * w;
        };
        // The block's near parameters, scaled by its intensity, under the
        // map's colour tile (CSceneFxColors 0x7eab00).
        std::array<float, 12> colorsParameter{{
                0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                1.0f, 1.0f, 1.0f,
                0.0f, 0.0f, 0.0f, 0.0f}};
        if (media && media->colors) colorsParameter = setParams(media->colorsNear, media->colorsIntensity);
        const float tileWeight = colorsTile_.weight;
        if (renderColors) {
            colorsParameter[2] += NativeColorsMapChannel(
                    colorsTile_.channelRanges[0], tilePixel[0]) * tileWeight;
            colorsParameter[3] += NativeColorsMapChannel(
                    colorsTile_.channelRanges[1], tilePixel[1]) * tileWeight;
            colorsParameter[4] += NativeColorsMapChannel(
                    colorsTile_.channelRanges[2], tilePixel[2]) * tileWeight;
            colorsParameter[1] += NativeColorsMapChannel(
                    colorsTile_.channelRanges[3], tilePixel[3]) * tileWeight;
            colorsParameter[8] += tileWeight;
            colorsParameter[9] += tileWeight;
            colorsParameter[10] += tileWeight;
        }
        colorsParameter[0] = std::clamp(colorsParameter[0], 0.0f, 1.0f);
        colorsParameter[1] -= std::floor(colorsParameter[1]);
        for (std::size_t index = 2u; index <= 4u; ++index) {
            colorsParameter[index] = std::clamp(
                    colorsParameter[index], -1.0f, 1.0f);
        }
        for (std::size_t index = 5u; index <= 11u; ++index) {
            colorsParameter[index] = std::clamp(
                    colorsParameter[index], 0.0f, 1.0f);
        }
        const ColorsShaderValues colorsValues =
                ComputeColorsShaderValues(colorsParameter);
        // The far set (0x7ebd10): the near one weighed by 1 - k plus the
        // block's far parameters by k = farIntensity * intensity.
        ColorsShaderValues colorsFarValues = colorsValues;
        float depthStart = 100.0f, depthEnd = 1000.0f;
        if (media && media->colors) {
            const float k = media->colorsFarIntensity * media->colorsIntensity;
            std::array<float, 12> far = setParams(colorsParameter, 1.0f - k);
            addParams(far, media->colorsFar, k);
            colorsFarValues = ComputeColorsShaderValues(far);
            depthStart = media->colorsDistance;
            depthEnd = media->colorsFarDistance;
        }
        if (frame.diagnostics.diagnostics) {
            static bool reportedColors = false;
            if (!reportedColors) {
                reportedColors = true;
                std::fprintf(
                        stderr,
                        "colors tile uv=(%.7g,%.7g) rgba=(%u,%u,%u,%u) "
                        "param=(%.7g,%.7g,%.7g) contrast=%.7g\n",
                        tileU, tileV, tilePixel[0], tilePixel[1],
                        tilePixel[2], tilePixel[3], colorsParameter[2],
                        colorsParameter[3], colorsParameter[4],
                        colorsValues.contrast[0]);
            }
        }

        gpu_->SetTarget(TextureTarget(*gpu_, targets_.colorsTexture));
        ds.Viewport(static_cast<float>(0), static_cast<float>(0), static_cast<float>(frame.width), static_cast<float>(frame.height));
        ds.UseProgram(postProgram_.colorsProgram.get());
        ds.SetTexture(postProgram_.colorsSceneTextureSlot, sceneFxTexture);
        ds.SetTexture(postProgram_.colorsBloomTextureSlot, targets_.bloomTextures[0]);
        ds.SetTexture(postProgram_.colorsDepthTextureSlot, targets_.sceneDepthTexture);
        ds.Set(postProgram_.colorsNearFarSlot, frame.camera.nearDistance, frame.camera.farDistance);
        ds.Set(postProgram_.colorsDepthRangeSlot, depthStart, depthEnd);
        ds.SetFloats(postProgram_.colorsContrastSlot, colorsValues.contrast.data(), 3u, 1);
        ds.SetFloats(postProgram_.colorsContrastFarSlot, colorsFarValues.contrast.data(), 3u, 1);
        ds.SetFloats(postProgram_.colorsLinearRowsSlot, colorsValues.linearRows.data(), 4u, 3);
        ds.SetFloats(postProgram_.colorsLinearFarRowsSlot, colorsFarValues.linearRows.data(), 4u, 3);
        ds.Draw(3u);
    }
    return {sceneFxTexture, runColorsComposite};
}

// FOREVERVIEWER_FRAME_STAGE_DUMP=PREFIX with FOREVERVIEWER_FRAME_STAGE_DUMP_MS
// (a race time, or *) writes `texture` as PREFIX-STAGE.ppm.
void Renderer::DumpFrameStage(const char *stage, vk::TextureId texture, std::uint64_t timeMs) {
    if (!stageRawDumpPrefix_.empty()) {
        // FOREVERVIEWER_POSE_SWEEP_STAGES: comma list of the stages written (all when unset).
        if (const char *only = std::getenv("FOREVERVIEWER_POSE_SWEEP_STAGES")) {
            const std::string list = std::string(",") + only + ",";
            if (list.find(std::string(",") + stage + ",") == std::string::npos) return;
        }
        vk::Image &image = gpu_->ImageOf(texture);
        const auto w = static_cast<std::int32_t>(image.Width());
        const auto h = static_cast<std::int32_t>(image.Height());
        const auto texels = gpu_->Read(image, 0u, 0u, 0, 0, image.Width(), image.Height());
        const auto *rgba = reinterpret_cast<const char *>(texels.data());
        std::ofstream out(stageRawDumpPrefix_ + "-" + stage + ".rgba", std::ios::binary);
        for (std::int32_t y = h - 1; y >= 0; --y) out.write(rgba + static_cast<std::size_t>(y) * w * 4u, w * 4);
        return;
    }
    const char *prefix = CACHED_GETENV("FOREVERVIEWER_FRAME_STAGE_DUMP");
    const char *time = CACHED_GETENV("FOREVERVIEWER_FRAME_STAGE_DUMP_MS");
    // "*" dumps every frame (the last one drawn stays).
    if (!prefix || !time ||
        (std::strcmp(time, "*") != 0 && timeMs != std::strtoull(time, nullptr, 10))) return;
    vk::Image &image = gpu_->ImageOf(texture);
    const auto w = static_cast<std::int32_t>(image.Width());
    const auto h = static_cast<std::int32_t>(image.Height());
    const auto texels = gpu_->Read(image, 0u, 0u, 0, 0, image.Width(), image.Height());
    const auto *rgba = reinterpret_cast<const unsigned char *>(texels.data());
    std::vector<unsigned char> rgb(static_cast<std::size_t>(w) * h * 3u);
    for (std::int32_t y = 0; y < h; ++y)
        for (std::int32_t x = 0; x < w; ++x)
            std::copy_n(rgba + (static_cast<std::size_t>(h - 1 - y) * w + x) * 4u,
                        3u, rgb.data() + (static_cast<std::size_t>(y) * w + x) * 3u);
    std::ofstream out(std::string(prefix) + "-" + stage + ".ppm", std::ios::binary);
    out << "P6\n" << w << ' ' << h << "\n255\n";
    out.write(reinterpret_cast<const char *>(rgb.data()), rgb.size());
}

void Renderer::DumpWaterTargets(const std::string &prefix) {
    if (!water_.targets) return;
    std::uint32_t ordinal = 0u;
    water_.targets->ForEach([&](const NativeWaterTarget &target) {
        if (target.nativeColor == 0u) return;
        vk::Image &image = gpu_->ImageOf(target.nativeColor);
        const auto w = static_cast<std::int32_t>(image.Width()), h = static_cast<std::int32_t>(image.Height());
        const auto texels = gpu_->Read(image, 0u, 0u, 0, 0, image.Width(), image.Height());
        std::ofstream out(prefix + "-water" + std::to_string(ordinal++) + "-" + std::to_string(w) + "x" +
                std::to_string(h) + ".rgba", std::ios::binary);
        out.write(reinterpret_cast<const char *>(texels.data()), static_cast<std::streamsize>(texels.size()));
    });
}

}  // namespace foreverviewer
