#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace foreverviewer {

inline float NativeVehicleParticleFrictionIntensity(
        float rawIntensity, float minimum) {
    return (1.0f - minimum) * rawIntensity + minimum;
}

inline std::array<float, 3u> NativeVehicleParticleSpriteOriginOffset(
        const std::array<float, 3u> &halfRight,
        const std::array<float, 3u> &halfUp,
        const std::array<float, 2u> &origin) {
    return {-halfRight[0] * origin[0] - halfUp[0] * origin[1],
            -halfRight[1] * origin[0] - halfUp[1] * origin[1],
            -halfRight[2] * origin[0] - halfUp[2] * origin[1]};
}

// TMUF PartBirthParamsInit 00563100 stores the frame after its color sample.
inline std::uint32_t NativeVehicleParticleAtlasBirthFrame(
        std::uint32_t mode, std::uint32_t columns, std::uint32_t rows,
        std::uint32_t fixedFrame, float randomUnit) {
    if (mode == 1u) return fixedFrame;
    if (mode == 2u) {
        return static_cast<std::uint32_t>(
                static_cast<double>(randomUnit) * columns * rows);
    }
    return UINT32_MAX;
}

// UpdateAtlasTexCoords 00883620 builds a row-major table; LoadSprite falls
// back to its first rectangle when an inclusive rand endpoint selects N.
inline std::array<float, 2u> NativeVehicleParticleAtlasCoordinates(
        const std::array<float, 2u> &uv, std::uint32_t mode,
        std::uint32_t columns, std::uint32_t rows, std::uint32_t frame) {
    if (mode == 0u) return uv;
    columns = std::max(columns & 0xffffu, 1u);
    rows = std::max(rows & 0xffffu, 1u);
    if (frame >= columns * rows) frame = 0u;
    return {(static_cast<float>(frame % columns) + uv[0]) / columns,
            (static_cast<float>(frame / columns) + uv[1]) / rows};
}

// Event 2400's fixed-function smoke pipeline has alpha testing disabled.
inline constexpr bool NativeVehicleParticleAlphaTestEnabled = false;

inline constexpr float NativeVehicleParticleViewportOriginScale =
        63.0f / 64.0f;
inline constexpr bool NativeVehicleParticleDepthClampEnabled = true;
inline constexpr bool NativeVehicleParticleCullFrontFaces = true;
inline constexpr float NativeVehicleParticleFixedFogEnd = 5000.0f;

// The generated DXVK fixed-function shader maps D3D9 fog enable to bit 25 of
// state dword 2. Smoke event 2372 stores 0x000000fe there, while skid-mark
// event 1651 stores zero, so their bound fog constants are dormant.
constexpr bool NativeD3D9FixedFunctionFogEnabled(
        std::uint32_t stateDword2) {
    return (stateDword2 & (1u << 25u)) != 0u;
}

// Weather fog is resolved as a scene-color pass in the GL renderer. A native
// particle draw with fixed-function fog disabled must therefore be submitted
// to the resolved target rather than being included in that scene pass.
constexpr bool NativeVehicleParticleUsesFogResolvedTarget(
        bool weatherFogEnabled, std::uint32_t stateDword2) {
    return weatherFogEnabled &&
            !NativeD3D9FixedFunctionFogEnabled(stateDword2);
}

inline constexpr std::uint32_t NativeVehicleSmokeFixedFunctionStateDword2 =
        0x000000feu;
inline constexpr std::uint32_t NativeVehicleMarkFixedFunctionStateDword2 =
        0x00000000u;

inline float NativeVehicleParticleFixedFogFactor(float axialDistance) {
    return std::clamp(
            (NativeVehicleParticleFixedFogEnd - axialDistance) /
                    NativeVehicleParticleFixedFogEnd,
            0.0f, 1.0f);
}

inline std::array<float, 3u> NativeVehicleParticleFixedFogColor(
        const std::array<float, 3u> &source,
        const std::array<float, 3u> &fog, float axialDistance) {
    const float factor = NativeVehicleParticleFixedFogFactor(axialDistance);
    return {fog[0] + (source[0] - fog[0]) * factor,
            fog[1] + (source[1] - fog[1]) * factor,
            fog[2] + (source[2] - fog[2]) * factor};
}

inline std::array<float, 4u> NativeVehicleParticleVertexColor(
        const std::array<float, 4u> &color) {
    // The standard-sprite writer multiplies RGBA by 255 and converts each
    // channel with x87 FISTP before storing D3DCOLOR in the 24-byte vertex.
    // The default x87 control word rounds ties to even.
    std::array<float, 4u> packed{};
    for (std::size_t channel = 0u; channel < packed.size(); ++channel) {
        packed[channel] = std::nearbyint(
                std::clamp(color[channel], 0.0f, 1.0f) * 255.0f) / 255.0f;
    }
    return packed;
}

inline std::uint64_t NativeVehicleParticleLifetimeMilliseconds(
        float lifetimeSeconds) {
    // GroupEmitOnePart converts the randomized binary32 lifetime to the
    // integer birth/death clocks stored at slot offsets 0 and 4. The active
    // evaluator divides those integer clocks; it does not retain the source
    // float in the live slot.
    return std::max(
            static_cast<std::uint64_t>(
                    std::max(lifetimeSeconds, 0.001f) * 1000.0f),
            std::uint64_t{1u});
}

inline float NativeVehicleParticleLife(
        std::uint64_t presentationTimeMs, std::uint64_t birthTimeMs,
        float lifetimeSeconds) {
    const std::uint64_t ageMs = presentationTimeMs > birthTimeMs
            ? presentationTimeMs - birthTimeMs : 0u;
    const std::uint64_t lifetimeMs =
            NativeVehicleParticleLifetimeMilliseconds(lifetimeSeconds);
    return std::clamp(
            static_cast<float>(ageMs) /
                    static_cast<float>(lifetimeMs),
            0.0f, 1.0f);
}

inline bool NativeVehicleParticleIsAlive(
        std::uint64_t presentationTimeMs, std::uint64_t birthTimeMs,
        float lifetimeSeconds) {
    const std::uint64_t ageMs = presentationTimeMs > birthTimeMs
            ? presentationTimeMs - birthTimeMs : 0u;
    return ageMs <
            NativeVehicleParticleLifetimeMilliseconds(lifetimeSeconds);
}

inline std::array<float, 3u> NativeVehicleParticleDampedPosition(
        const std::array<float, 3u> &position,
        const std::array<float, 3u> &velocity, float ageSeconds,
        float weight, float friction) {
    if (friction <= 1.0e-5f) {
        return {position[0] + velocity[0] * ageSeconds,
                position[1] + velocity[1] * ageSeconds +
                        weight * (0.5f * ageSeconds * ageSeconds),
                position[2] + velocity[2] * ageSeconds};
    }
    // GroupUpdateStandard's x87 helper writes every intermediate back to
    // binary32 before the next vector operation. Preserve those boundaries;
    // the algebraically equivalent combined expression drifts at world-scale
    // coordinates after the final additions.
    volatile float gravityOverFriction = weight / friction;
    volatile float gravityTravel = weight * (ageSeconds / friction);
    volatile float decay = std::exp(-friction * ageSeconds);
    volatile float response = (decay - 1.0f) / friction;
    volatile float x = position[0] + (-velocity[0]) * response;
    volatile float y = position[1] + gravityTravel;
    y = y + (gravityOverFriction - velocity[1]) * response;
    volatile float z = position[2] + (-velocity[2]) * response;
    return {x, y, z};
}

// The native race capture submits render-kind 3 skid ribbons at event 1651,
// before directional receiver event 1965. Smoke follows at event 2400.
constexpr bool NativeVehicleParticleBeforeDirectionalReceiver(
        std::uint32_t renderKind) {
    return renderKind == 3u;
}

constexpr bool NativeVehicleParticleSpriteUsesAuthoredOrigin(
        std::uint32_t renderKind) {
    return renderKind == 0u;
}

// Every render kind turns its sprites by the particle's angle.
constexpr float NativeVehicleParticleSpriteRotation(
        std::uint32_t /*renderKind*/, float angle) {
    return angle;
}

constexpr bool NativeVehicleParticleSpriteUsesCachedEmitterTransform(
        std::uint32_t renderKind) {
    return renderKind == 0u || renderKind == 3u;
}

constexpr bool NativeVehicleParticleSpriteUsesCachedEmitterLighting(
        std::uint32_t renderKind) {
    return renderKind == 0u || renderKind == 3u;
}

struct VehicleParticleTextureAddress {
    bool clampU = false;
    bool clampV = false;
    bool transparentBorderU = false;
    bool transparentBorderV = false;
    bool d3dIsotropicLod = false;
};

inline float NativeVehicleParticleD3dIsotropicFootprint(
        float duDx, float dvDx, float duDy, float dvDy,
        float textureWidth, float textureHeight) {
    const float x = std::abs(duDx * textureWidth) +
            std::abs(dvDx * textureHeight);
    const float y = std::abs(duDy * textureWidth) +
            std::abs(dvDy * textureHeight);
    return std::max(std::max(x, y), 1.0f);
}

constexpr std::array<float, 2u> NativeVehicleParticleTextureSampleCoordinates(
        const std::array<float, 2u> &uv) {
    // The captured event-2400 BC3 chain is the installed DDS chain with every
    // block row and every block's index rows reversed. Apply that native
    // loader convention at sampling rather than rewriting archived bytes.
    return {uv[0], 1.0f - uv[1]};
}

constexpr VehicleParticleTextureAddress NativeVehicleParticleTextureAddress(
        std::uint32_t renderKind) {
    // DXVK exposes D3D9 CLAMP as transparent clamp-to-border: event 2372
    // applies it to both standard-sprite axes, while event 1631 applies it
    // only to the cross-strip axis of line particles. These states are
    // independent of the world-material bitmap's archived default.
    // Event 2372's standard smoke sampler is linear without anisotropy, so
    // its implicit LOD uses D3D9's L1 texel footprint. Event 1631 promotes
    // lines to the configured anisotropic sampler instead.
    return {renderKind == 0u || renderKind == 3u, renderKind == 0u,
            renderKind == 0u || renderKind == 3u, renderKind == 0u,
            renderKind == 0u};
}

constexpr std::array<float, 3u> NativeVehicleParticleSpriteAnchorOffset(
        const std::array<float, 3u> &rotatedUp, float evaluatedHeight) {
    return {rotatedUp[0] * 0.5f * evaluatedHeight,
            rotatedUp[1] * 0.5f * evaluatedHeight,
            rotatedUp[2] * 0.5f * evaluatedHeight};
}

constexpr std::array<std::uint32_t, 6u>
NativeVehicleParticleSpriteTriangleCorners(std::uint32_t renderKind) {
    // The standard writer stores BL, BR, TL, TR and indexes 0,1,2,1,3,2.
    // The viewer corner array is BL, BR, TR, TL.
    return renderKind == 0u
            ? std::array<std::uint32_t, 6u>{0u, 1u, 3u, 1u, 2u, 3u}
            : std::array<std::uint32_t, 6u>{0u, 1u, 2u, 0u, 2u, 3u};
}

constexpr std::array<std::array<float, 2u>, 4u>
NativeVehicleParticleSpriteTextureCoordinates(std::uint32_t renderKind) {
    // Event 2400 stores standard-sprite bottom vertices at V=0 and top
    // vertices at V=1. Its captured left edge follows the opposite billboard
    // right basis from the viewer's corner array, so standard U is reversed.
    // Other decoded sprite writers retain their existing convention until
    // independently captured.
    return renderKind == 0u
            ? std::array<std::array<float, 2u>, 4u>{
                      {{1.0f, 0.0f}, {0.0f, 0.0f},
                       {0.0f, 1.0f}, {1.0f, 1.0f}}}
            : std::array<std::array<float, 2u>, 4u>{
                      {{0.0f, 1.0f}, {1.0f, 1.0f},
                       {1.0f, 0.0f}, {0.0f, 0.0f}}};
}

}  // namespace foreverviewer
