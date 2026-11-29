#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

namespace foreverviewer {

inline constexpr bool NativeVehicleParticleEmitterUsesOwnerTransform(
        std::uint32_t sourceValue) {
    // EmitterGetEmitParamsAsync: emitter+0x7c gates BOTH frame and velocity.
    return sourceValue != 0u;
}

using VehicleParticleLightFromMapColors =
        std::array<std::array<std::uint8_t, 3u>, 4u>;

inline const VehicleParticleLightFromMapColors *
NativeVehicleParticleEmitterLightFromMapColors(
        bool usesCachedEmitterTransform,
        const std::optional<VehicleParticleLightFromMapColors> &liveColors,
        const std::optional<VehicleParticleLightFromMapColors> &cachedColors) {
    if (usesCachedEmitterTransform && cachedColors.has_value()) {
        return &*cachedColors;
    }
    return liveColors.has_value() ? &*liveColors : nullptr;
}

inline bool VehicleParticlePresentationNeedsLightingPreparation(
        bool lightingPrepared, bool colorsOverridden) {
    return !lightingPrepared && !colorsOverridden;
}

template <typename Presentation>
std::vector<Presentation> TakeVehicleParticlePresentationsAfterLighting(
        bool lightingPrepared, std::vector<Presentation> *deferred) {
    if (!lightingPrepared || deferred == nullptr) return {};
    return std::exchange(*deferred, {});
}

template <typename Presentation>
void QueueVehicleParticlePresentation(
        const Presentation &state, const Presentation &emitterState,
        std::vector<Presentation> *deferred,
        std::vector<Presentation> *deferredEmitters,
        std::size_t preparedDrawCount = 1u,
        std::size_t *deferredPreparedDrawCount = nullptr) {
    if (deferred == nullptr || deferredEmitters == nullptr) return;
    deferred->push_back(state);
    deferredEmitters->push_back(emitterState);
    if (deferredPreparedDrawCount != nullptr) {
        *deferredPreparedDrawCount += preparedDrawCount;
    }
}

inline std::size_t TakeVehicleParticlePreparedDrawsAfterLighting(
        bool lightingPrepared, std::size_t *deferredPreparedDrawCount) {
    if (!lightingPrepared || deferredPreparedDrawCount == nullptr) return 0u;
    return std::exchange(*deferredPreparedDrawCount, 0u);
}

inline constexpr bool QueueImplicitVehicleParticleCapturePresentation(
        bool hasExplicitPresentationHistory) {
    return !hasExplicitPresentationHistory;
}

inline bool ConsumeVehicleParticlePreparedDraw(std::size_t *drawCount) {
    if (drawCount == nullptr || *drawCount == 0u) return false;
    --*drawCount;
    return true;
}

template <typename State>
const State &NativeVehicleParticleDrawState(
        bool beforeDirectionalReceiver, bool hasPriorPreparation,
        const State &priorPreparation, const State &current) {
    // GroupUpdateMultiState's live endpoint and the car use the same async
    // presentation in an uninterrupted native frame. Retaining an entire
    // earlier preparation adds a frame of motion to the tire/mark separation.
    // Forced repeated-paint captures are not a publication-delay contract.
    (void)beforeDirectionalReceiver;
    (void)hasPriorPreparation;
    (void)priorPreparation;
    return current;
}

inline std::optional<VehicleParticleLightFromMapColors>
NativeVehicleParticlePriorLightingRecord(
        const std::optional<VehicleParticleLightFromMapColors> &published,
        const std::optional<VehicleParticleLightFromMapColors> &generated) {
    return published.has_value() ? published : generated;
}

inline std::array<std::uint8_t, 3u>
NativeVehicleParticleLightFromMapColorFromTexel(
        const std::array<std::uint8_t, 3u> &rgb, bool rgbMode,
        const std::array<float, 4u> &lightGenScaleAdTransDa) {
    if (rgbMode) return rgb;
    // TexRender_LightFromMap_Download decodes Day AD using LightGen's
    // scale/translation, not the vehicle shader's LightFromMap remap.
    const float red = rgb[0] * 0.003921568859368563f;
    const float green = rgb[1] * 0.003921568859368563f;
    const float ambient = red * lightGenScaleAdTransDa[0] +
            lightGenScaleAdTransDa[3];
    const float directional = green * lightGenScaleAdTransDa[1] +
            lightGenScaleAdTransDa[2];
    // Native keeps the weighted sum and final byte product in x87 registers,
    // but stores the summed intensity as float before GxBGRAColor::Set.
    const float intensity = static_cast<float>(
            static_cast<double>(ambient) * static_cast<double>(0.3f) +
            directional);
    const auto gray = static_cast<std::uint8_t>(
            static_cast<double>(std::clamp(intensity, 0.0f, 1.0f)) * 255.0);
    return {gray, gray, gray};
}

inline VehicleParticleLightFromMapColors
NativeVehicleParticleLightFromMapColorsFromMip5(
        const std::array<std::uint8_t, 4u * 4u * 4u> &rgba, bool rgbMode,
        const std::array<float, 4u> &lightGenScaleAdTransDa) {
    // The native 128-square atlas is sampled at forced mip 5. Its upper-left
    // 64-square object cell is therefore the 2x2 block x=0..1, y=2..3 in GL
    // texture coordinates. VisualUpdateAsync packs +X/+Z, -X/+Z, +X/-Z,
    // -X/-Z, matching the contact-sign index recovered at 0x007cc0bf.
    constexpr std::array<std::array<std::size_t, 2u>, 4u> texels{{
            {{0u, 3u}}, {{1u, 3u}}, {{0u, 2u}}, {{1u, 2u}}}};
    VehicleParticleLightFromMapColors result{};
    for (std::size_t index = 0u; index < result.size(); ++index) {
        const std::size_t offset =
                (texels[index][1] * 4u + texels[index][0]) * 4u;
        result[index] = NativeVehicleParticleLightFromMapColorFromTexel(
                {rgba[offset], rgba[offset + 1u], rgba[offset + 2u]},
                rgbMode, lightGenScaleAdTransDa);
    }
    return result;
}

inline VehicleParticleLightFromMapColors
NativeVehicleParticleLightFromMapColorsFromMip5(
        const std::array<std::uint8_t, 4u * 4u * 4u> &rgba) {
    return NativeVehicleParticleLightFromMapColorsFromMip5(
            rgba, true, {1.0f, 1.0f, 0.0f, 0.0f});
}

inline std::optional<VehicleParticleLightFromMapColors>
ParseVehicleParticleLightFromMapColors(std::string_view text) {
    VehicleParticleLightFromMapColors result{};
    std::size_t offset = 0u;
    const auto nibble = [](char value) -> std::optional<std::uint8_t> {
        if (value >= '0' && value <= '9') {
            return static_cast<std::uint8_t>(value - '0');
        }
        if (value >= 'a' && value <= 'f') {
            return static_cast<std::uint8_t>(value - 'a' + 10);
        }
        return std::nullopt;
    };
    for (std::size_t color = 0u; color < result.size(); ++color) {
        if (offset + 8u > text.size() || text[offset] != '0' ||
            text[offset + 1u] != 'x') {
            return std::nullopt;
        }
        offset += 2u;
        for (std::size_t channel = 0u; channel < 3u; ++channel) {
            const auto high = nibble(text[offset++]);
            const auto low = nibble(text[offset++]);
            if (!high.has_value() || !low.has_value()) return std::nullopt;
            result[color][channel] = static_cast<std::uint8_t>(
                    (*high << 4u) | *low);
        }
        if (color + 1u < result.size()) {
            if (offset >= text.size() || text[offset++] != ',') {
                return std::nullopt;
            }
        }
    }
    return offset == text.size()
            ? std::optional<VehicleParticleLightFromMapColors>(result)
            : std::nullopt;
}

inline std::size_t NativeVehicleParticleLightFromMapColorIndex(
        float localContactX, float localContactZ) {
    // VisualUpdateAsync 0x007cc0bf..0x007cc0f4 uses the non-positive side
    // of each local X/Z comparison as bits 0/1 of the four-color index.
    return (localContactX > 0.0f ? 0u : 1u) +
            (localContactZ > 0.0f ? 0u : 2u);
}

inline std::array<float, 3u> NativeVehicleParticleLightFromMapColor(
        const VehicleParticleLightFromMapColors &colors,
        float localContactX, float localContactZ) {
    const auto &color = colors[NativeVehicleParticleLightFromMapColorIndex(
            localContactX, localContactZ)];
    return {color[0] / 255.0f, color[1] / 255.0f, color[2] / 255.0f};
}

struct VehicleParticleEmitterGateState {
    bool visualActive = true;
    bool hasSimulationWheel = false;
    bool materialFilterPresent = false;
    bool materialMatches = false;
    bool requiresWheelSliding = false;
    bool wheelSliding = false;
    bool requiresAllWheelsSliding = false;
    bool allWheelsSliding = false;
    bool wheelSpeedOverrideActive = false;
};

inline bool NativeVehicleParticleEmitterIsActive(
        const VehicleParticleEmitterGateState &state) {
    if (!state.visualActive) return false;
    if (!state.hasSimulationWheel) return true;
    if (state.materialFilterPresent && !state.materialMatches) return false;
    if (state.requiresAllWheelsSliding &&
        !state.wheelSpeedOverrideActive && !state.allWheelsSliding) {
        return false;
    }
    if (state.requiresWheelSliding &&
        !state.wheelSpeedOverrideActive && !state.wheelSliding) {
        return false;
    }
    return true;
}

inline float NativeVehicleParticleEmitterIntensity(
        float baseRate,
        const std::array<float, 3u> &absoluteVelocityRate,
        float wheelSpeedOverrideRate,
        float sideSpeed,
        float forwardSpeed,
        bool wheelSpeedOverrideActive) {
    const float absoluteSideSpeed = std::fabs(sideSpeed);
    const float absoluteForwardSpeed = std::fabs(forwardSpeed);
    const float velocityRate = absoluteVelocityRate[1] * 0.0f +
            absoluteSideSpeed * absoluteVelocityRate[0] +
            absoluteVelocityRate[2] * absoluteForwardSpeed;
    return baseRate + velocityRate +
            (wheelSpeedOverrideActive && wheelSpeedOverrideRate != 0.0f
                     ? 1.0f
                     : 0.0f);
}

inline std::array<float, 3u> NativeVehicleParticleEmitterVelocity(
        const std::array<float, 3u> &baseDirection,
        const std::array<float, 3u> &velocityDirectionScale,
        const std::array<float, 3u> &wheelSpeedOverrideDirectionScale,
        float sideSpeed,
        float forwardSpeed,
        bool wheelSpeedOverrideActive) {
    const std::array<float, 3u> localVelocity{sideSpeed, 0.0f, forwardSpeed};
    const float overrideScale = wheelSpeedOverrideActive ? 1.0f : 0.0f;
    std::array<float, 3u> result{};
    for (std::size_t index = 0u; index < result.size(); ++index) {
        result[index] = baseDirection[index] +
                localVelocity[index] * velocityDirectionScale[index] +
                localVelocity[index] *
                        wheelSpeedOverrideDirectionScale[index] *
                        overrideScale;
    }
    return result;
}

} // namespace foreverviewer
