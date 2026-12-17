#include "app/viewer/frame/frame_camera.h"
#include "app/viewer/native_vehicle_raster.h"
#include "app/viewer/render_diagnostics.h"
#include "app/viewer/renderer_internals.h"
#include "app/viewer/renderer_shared.h"
#include "app/viewer/vehicle/vehicle_frame.h"
#include "format/archive/archive_class_ids.h"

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

namespace sandbox = forevervalidator::experimental;

// The lights that may light a car's hemisphere: the scene's, in order, but
// those these per-scene tests leave out (found again when the scene or the
// night changes).
const std::vector<std::uint32_t> &Renderer::HemisphereLights() {
    if (hemi_.lightsScene != scene_.get() || hemi_.lightsCount != scene_->lights.size() ||
        hemi_.lightsNight != mood_.isNight) {
        hemi_.lights.clear();
        for (std::size_t index = 0u; index < scene_->lights.size(); ++index) {
            const auto &light = scene_->lights[index];
            if ((light.flags & 8u) == 0u || light.dynamicVehicle || (light.nightOnly && !mood_.isNight) ||
                !(light.specularRadius > 0.0f)) {
                continue;
            }
            hemi_.lights.push_back(static_cast<std::uint32_t>(index));
        }
        hemi_.lightsScene = scene_.get();
        hemi_.lightsCount = scene_->lights.size();
        hemi_.lightsNight = mood_.isNight;
    }
    return hemi_.lights;
}

// The first hemisphere bitmap's parameters, the scene's own (its diffuse
// and alpha exponents): found once per scene.
const std::array<float, 2> &Renderer::HemisphereParameters() {
    if (hemi_.parametersScene != scene_.get() || hemi_.parametersMaterials != scene_->materials.size()) {
        hemi_.parameters = {1.0f, 50.0f};
        bool foundHemisphereParameters = false;
        for (const auto &material : scene_->materials) {
            for (const auto &bitmap : material.bitmaps) {
                if (bitmap.renderClassId !=
                            TMNF_CLASS_CPlugBitmapRenderHemisphere ||
                    !bitmap.hemisphereRadius || !bitmap.hemisphereUnderBlend) {
                    continue;
                }
                hemi_.parameters = {*bitmap.hemisphereRadius, *bitmap.hemisphereUnderBlend};
                foundHemisphereParameters = true;
                break;
            }
            if (foundHemisphereParameters) break;
        }
        hemi_.parametersScene = scene_.get();
        hemi_.parametersMaterials = scene_->materials.size();
    }
    return hemi_.parameters;
}

// The vehicle's hemisphere specular: the sun and the scene's hemisphere
// lights rendered into the hemisphere texture as seen from the vehicle's
// material camera. Returns the world-to-hemisphere rotation the vehicle
// materials sample it with; leaves the scene target bound.
glm::mat3 Renderer::RenderVehicleHemisphere(vk::DrawState &ds, const forevervalidator::experimental::PhysicsSandboxStateView &state,
                                            const forevervalidator::camera::RaceCameraOutput *vehicleCamera,
                                            const RenderDiagnostics &diagnostics, const FrameCamera &frameCamera,
                                            const VehicleCameraView &vehicleCameraView, const VehicleFrame &vehicleFrame,
                                            glm::vec3 sunDirection, int width, int height) {
    constexpr std::size_t MaximumHemiLights = 32u;
    std::array<glm::vec4, MaximumHemiLights> hemiLightColors{};
    std::array<glm::vec3, MaximumHemiLights> hemiLightDirections{};
    std::size_t hemiLightCount = 0u;
    for (const std::uint32_t lightIndex : HemisphereLights()) {
        const auto &light = scene_->lights[lightIndex];
        if (hemiLightCount >= MaximumHemiLights) continue;
        const glm::vec3 delta = glm::vec3(
                light.position.x, light.position.y, light.position.z) -
                vehicleFrame.hemiPosition;
        const float distanceSquared = glm::dot(delta, delta);
        const float radiusSquared =
                light.specularRadius * light.specularRadius;
        if (!(distanceSquared >= 0.001f) || distanceSquared > radiusSquared) {
            continue;
        }
        const glm::vec3 direction = delta / std::sqrt(distanceSquared);
        float attenuation = 1.0f - distanceSquared / radiusSquared;
        if (light.type !=
                sandbox::PhysicsSandboxRenderLightType::Ball) {
            const float coneDot = glm::dot(
                    direction,
                    -glm::vec3(light.direction.x, light.direction.y,
                               light.direction.z));
            if (coneDot < light.outerCosine) {
                continue;
            }
            if (coneDot < light.innerCosine) {
                const float cone = (coneDot - light.outerCosine) /
                        std::max(light.innerCosine - light.outerCosine,
                                 1e-5f);
                // TexRender_Hemisphere applies GxLightSpot::Falloff to the
                // cone blend before multiplying the specular-radius fade.
                attenuation *= std::pow(cone, light.falloff);
            }
        }
        if (attenuation < 0.001f) {
            continue;
        }
        hemiLightColors[hemiLightCount] = glm::vec4(
                glm::clamp(glm::vec3(
                                   light.specularColor.x,
                                   light.specularColor.y,
                                   light.specularColor.z) *
                                   attenuation,
                           glm::vec3(0.0f), glm::vec3(1.0f)),
                attenuation);
        hemiLightDirections[hemiLightCount] = direction;
        ++hemiLightCount;
    }
    ds.Set(worldProgram_.hemiLightCountSlot, static_cast<std::int32_t>(hemiLightCount));
    if (hemiLightCount != 0u) {
        ds.SetFloats(worldProgram_.hemiLightColorAttenuationSlot, glm::value_ptr(hemiLightColors[0]), 4u, static_cast<std::int32_t>(hemiLightCount));
        ds.SetFloats(worldProgram_.hemiLightDirectionSlot, glm::value_ptr(hemiLightDirections[0]), 3u, static_cast<std::int32_t>(hemiLightCount));
    }
    // TexRender_Hemisphere builds this basis with SetDOVandUpV from the
    // camera-to-corpus direction, transposes it, and uses the resulting rows
    // for both its light quads and GbxHemiWorldToEye_MapHemiSpec.
    // TexRender_Hemisphere stores the transposed SetDOVandUpV basis. Its
    // CPU light path multiplies that stored matrix by a column vector, while
    // the vehicle HLSL evaluates mul(reflection, GbxHemiWorldToEye). Those
    // two operations use opposite sides of the same native matrix. The
    // local-player corpus supplies the scene camera to both this generator
    // and its subsequent material draws, before the later effect paint.
    const glm::vec3 &hemiCameraPosition =
            NativeVehicleMaterialCameraSample(
                    frameCamera.position, vehicleCamera != nullptr
                            ? &vehicleCameraView.position : nullptr);
    const glm::vec3 &hemiCameraUp = NativeVehicleMaterialCameraSample(
            frameCamera.up, vehicleCamera != nullptr ? &vehicleCameraView.up : nullptr);
    const glm::mat3 worldToHemi = NativeVehicleHemiWorldToEye(
            hemiCameraPosition, hemiCameraUp, vehicleFrame.hemiPosition);
    if (diagnostics.diagnostics) {
        const glm::vec3 hemiSun = glm::normalize(
                worldToHemi * sunDirection) * glm::vec3(-1.0f, 1.0f, 1.0f);
        static std::uint64_t lastHemiDiagnosticTick =
                std::numeric_limits<std::uint64_t>::max();
        if (lastHemiDiagnosticTick != state.tick) {
            lastHemiDiagnosticTick = state.tick;
            std::fprintf(stderr,
                         "vehicle hemi sun direction=%g,%g,%g matrix="
                         "%g,%g,%g;%g,%g,%g;%g,%g,%g\n",
                         hemiSun.x, hemiSun.y, hemiSun.z,
                         worldToHemi[0][0], worldToHemi[1][0],
                         worldToHemi[2][0], worldToHemi[0][1],
                         worldToHemi[1][1], worldToHemi[2][1],
                         worldToHemi[0][2], worldToHemi[1][2],
                         worldToHemi[2][2]);
        }
    }
    gpu_->SetTarget(TextureTarget(*gpu_, hemi_.specTexture));
    const std::int32_t HemiTargetSize = hemi_.specTargetSize;
    const std::int32_t HemiCellSize = HemiTargetSize / 2;
    ds.Viewport(static_cast<float>(0), static_cast<float>(0), static_cast<float>(HemiTargetSize), static_cast<float>(HemiTargetSize));
    ds.Scissor(false);
    ds.ClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    ds.UseProgram(hemiProgram_.program.get());
    ds.Set(hemiProgram_.passInverseTargetSizeSlot, 1.0f / static_cast<float>(HemiTargetSize));
    ds.SetTexture(hemiProgram_.normalTextureSlot, hemi_.normalTexture);
    ds.SetMatrix3(hemiProgram_.passWorldToHemiSlot, glm::value_ptr(worldToHemi), 1, false);
    const float hemiDiffuseExponent = HemisphereParameters()[0];
    const float hemiAlphaExponent = HemisphereParameters()[1];
    ds.Set(hemiProgram_.passDiffuseExponentSlot, hemiDiffuseExponent);
    ds.Set(hemiProgram_.passAlphaExponentSlot, hemiAlphaExponent);
    ds.DepthTest(false);
    ds.DepthWrite(false);
    ds.CullEnable(false);
    ds.BlendEnable(true);
    ds.BlendEquation(VK_BLEND_OP_ADD);
    ds.BlendFunc(VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ONE);
    ds.Vertices() = hemi_.vertexInput;
    ds.Topology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
    const auto drawHemiLight = [&](const glm::vec4 &colorAttenuation,
                                   const glm::vec3 &direction) {
        // TexRender_HemiAddQuad stores this value through GxBGRAColor::Set
        // before the visual reaches the shader. Preserve that truncating
        // UNORM8 boundary rather than supplying unattainable float precision.
        const glm::vec4 packedColor = glm::floor(glm::clamp(
                colorAttenuation, glm::vec4(0.0f), glm::vec4(1.0f)) *
                255.0f) / 255.0f;
        ds.SetFloats(hemiProgram_.passColorAttenuationSlot, glm::value_ptr(packedColor), 4u, 1);
        ds.SetFloats(hemiProgram_.passDirectionSlot, glm::value_ptr(direction), 3u, 1);
        // Layout 1's first corpus occupies the lower-left half-sized atlas
        // rect. The render target capture and load-ID constants confirm the
        // native 128-square viewport in the 256-square HemiSpec bitmap.
        ds.Viewport(static_cast<float>(0), static_cast<float>(0), static_cast<float>(HemiCellSize), static_cast<float>(HemiCellSize));
        ds.Draw(3u);
    };
    // StdShader 25 replaces its ExpL/ExpA defaults with the render bitmap's
    // archived radius/under-blend values. TexRender_Hemisphere receives the
    // weather-modulated directional RGB (LightSun/LightMoon), whereas the
    // separate lens-flare path uses Directional.SceneLight's white base RGB.
    // GxLightNotAmbient::GetSpecularRGB multiplies the active directional
    // light by its archived 0.8 specular multiplier. The diffuse vehicle
    // vertex path uses the unscaled weather color.
    const float DirectionalSpecularMultiplier = 0.8f;
    drawHemiLight(glm::vec4(
            mood_.sunColor[0] * DirectionalSpecularMultiplier,
            mood_.sunColor[1] * DirectionalSpecularMultiplier,
            mood_.sunColor[2] * DirectionalSpecularMultiplier,
            1.0f), sunDirection);
    for (std::size_t index = 0u; index < hemiLightCount; ++index) {
        drawHemiLight(hemiLightColors[index], hemiLightDirections[index]);
    }
    if (const char *capturePath =
                CACHED_GETENV("FOREVERVIEWER_HEMI_CAPTURE")) {
        const std::size_t TargetSize = static_cast<std::size_t>(hemi_.specTargetSize);
        const auto texels = gpu_->Read(gpu_->ImageOf(hemi_.specTexture), 0u, 0u, 0, 0,
                                       static_cast<std::uint32_t>(TargetSize),
                                       static_cast<std::uint32_t>(TargetSize));
        std::vector<unsigned char> pixels(TargetSize * TargetSize * 4u);
        std::memcpy(pixels.data(), texels.data(), pixels.size());
        std::ofstream output(capturePath, std::ios::binary);
        if (output) {
            output << "P6\n" << TargetSize << ' ' << TargetSize
                   << "\n255\n";
            const std::size_t RowBytes = TargetSize * 4u;
            for (std::size_t y = TargetSize; y-- > 0u;) {
                for (std::size_t x = 0u; x < TargetSize; ++x) {
                    output.write(reinterpret_cast<const char *>(
                                         pixels.data() + y * RowBytes + x * 4u),
                                 3);
                }
            }
        }
        std::ofstream alphaOutput(
                std::string(capturePath) + ".alpha.pgm", std::ios::binary);
        if (alphaOutput) {
            alphaOutput << "P5\n" << TargetSize << ' ' << TargetSize
                        << "\n255\n";
            const std::size_t RowBytes = TargetSize * 4u;
            for (std::size_t y = TargetSize; y-- > 0u;) {
                for (std::size_t x = 0u; x < TargetSize; ++x) {
                    alphaOutput.put(static_cast<char>(
                            pixels[y * RowBytes + x * 4u + 3u]));
                }
            }
        }
    }
    gpu_->SetTarget(TextureTarget(*gpu_, targets_.sceneColorTexture, targets_.sceneDepthTexture));
    ds.Viewport(static_cast<float>(0), static_cast<float>(0), static_cast<float>(width), static_cast<float>(height));
    ds.DepthWrite(true);
    ds.DepthTest(true);
    ds.CullEnable(true);
    ds.CullFace(VK_CULL_MODE_BACK_BIT);
    ds.BlendFunc(VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA);
    ds.UseProgram(worldProgram_.program.get());
    return worldToHemi;
}

}  // namespace foreverviewer
