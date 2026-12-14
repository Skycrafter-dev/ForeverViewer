#pragma once

#include "forevervalidator/experimental/physics_sandbox.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <deque>
#include <optional>

#include <glm/glm.hpp>

namespace foreverviewer {

// The native quality-four directional caster pass renders to Image (4751),
// a 512-square B8G8R8A8 target. Its viewport is (1, 1, 510, 510); the two
// excluded pixels are still the logical projection border below.
inline constexpr std::uint32_t NativeDirectionalVehicleShadowTextureSize =
        512u;
inline constexpr std::uint32_t NativeDirectionalVehicleShadowViewportInset =
        1u;

struct NativeVehicleProjectorSamplerState {
    bool clampU;
    bool clampV;
    bool linearMinification;
    bool linearMagnification;
    bool linearMipInterpolation;
};

// Contact-projector event 2015 binds D3D Clamp/Clamp with linear min/mag
// filtering and point selection between physical DXT1 mip levels.
inline constexpr NativeVehicleProjectorSamplerState
NativeVehicleProjectorSampler() {
    return {true, true, true, true, false};
}

// Legacy light-projector adjustment. The native contact shadow-volume path
// instead uses its retained corpus without a wheel-suspension translation.
inline constexpr glm::vec3 NativeVehicleProjectorSuspensionTranslation(
        float averageSuspensionOffset) {
    return {0.0f, -averageSuspensionOffset, 0.0f};
}

template <typename Sample>
inline const Sample &NativeVehicleContactShadowSample(
        const Sample &retainedSample, const Sample *) {
    // ShadowRenderVsh uses the retained corpus and material camera, not the
    // later local-effect presentation used by flares and directional shadows.
    return retainedSample;
}

inline glm::vec2 NativeVehicleContactShadowDepthScaleOffset(
        float center, float halfExtent,
        std::uint32_t rampWidth = NativeDirectionalVehicleShadowTextureSize) {
    // ShadowComputeShadeInVolume (0x009b6840), frustum-backed volume branch:
    // normalize against NearZ/FarZ, then add the ramp's 1.5-texel guard.
    const float scale = 0.5f / halfExtent;
    return {scale, (halfExtent - center) * scale +
                           1.5f / static_cast<float>(rampWidth)};
}

// The receiver's second fixed-function stage samples Image (14838), a
// 512x1 B8G8R8A8 distance ramp. The native texture builder truncates the
// cosine ramp to bytes and replaces the first texel with its white guard.
inline std::uint8_t NativeDirectionalVehicleShadowDistanceRampByte(
        std::uint32_t index) {
    index = std::min(index,
                     NativeDirectionalVehicleShadowTextureSize - 1u);
    if (index == 0u ||
        index == NativeDirectionalVehicleShadowTextureSize - 1u) {
        return 255u;
    }
    const double coordinate = static_cast<double>(index) /
            static_cast<double>(
                    NativeDirectionalVehicleShadowTextureSize - 1u);
    return static_cast<std::uint8_t>(255.0 *
            (1.0 - std::cos(1.5707963267948966 * coordinate)));
}

inline constexpr std::uint8_t
NativeDirectionalVehicleShadowDistanceRampAlphaByte(std::uint32_t index) {
    return index == 0u ? 0u : 255u;
}

// The visible quality-four receiver group at events 1952..2017 emits
// 1-clamp(3*dot(-light, normal), 0, 1) as diffuse color for the fixed-function
// texture blend. Event 1944's normal-free six-index draw contributes no pixels.
inline constexpr bool NativeDirectionalVehicleShadowSurfaceAttenuation =
        true;

inline constexpr float NativeVehicleShadowReceiverDiffuse(float lightDot) {
    return 1.0f - std::clamp(3.0f * std::max(lightDot, 0.0f), 0.0f, 1.0f);
}

inline constexpr float NativeVehicleShadowReceiverTextureBlend(
        float receiver, float distanceRamp, float diffuse,
        bool hasNormals) {
    const float stage0 = std::min(
            receiver + (hasNormals ? diffuse : 0.0f), 1.0f);
    return std::min(stage0 + distanceRamp, 1.0f);
}

// RenderDoc event 1944 binds the native directional vehicle shadow after its
// apply pass as a neutral B8G8R8A8 texture. Every fully covered caster texel
// is exactly 204 in all three color channels, independent of mood sunlight.
inline constexpr float NativeDirectionalVehicleShadowFactor = 204.0f / 255.0f;
// Uncovered texels retain zero alpha; the separable apply pass filters that
// coverage and receiver event 1965 blends with the sampled fractional alpha.
inline constexpr float NativeDirectionalVehicleShadowClearAlpha = 0.0f;
// The receiver's distance-fade plane (vertex constant GbxVisualToShadow1I):
// its extent, the vertical drop over which the fade runs, is this share of
// the projector's half width, and the plane reads this value at the caster
// center. Measured on the Stadium and Snow receivers (both within 0.1%).
inline constexpr float NativeDirectionalVehicleShadowFadeExtentPerHalfWidth = 0.7909f;
inline constexpr float NativeDirectionalVehicleShadowFadeAtCenter = 0.069f;
// The receiver fade plane's center (cF7.W) is the authored-box center the
// previous presented frame submitted: a 9.710 s presentation 50 ms after
// its previous frame read the 9.660 s center, and a fine capture 1 ms apart
// (an Island loop at 160 m/s) reads a center within a metre of the car.
// The projector itself uses the current live tree. The history keeps 50 ms
// of centers for the spot shadows' lead.
inline constexpr std::uint64_t NativeDirectionalVehicleShadowCenterDelayMs =
        50u;
// The spot-light shadows aim at the authored-box center two physics ticks
// after the drawn state's tick (the latest tick's corpus).
inline constexpr std::uint64_t NativeSpotVehicleShadowTickMs = 10u;
inline constexpr std::uint64_t NativeSpotVehicleShadowCasterLeadMs = 20u;
// The spot-light shadows fade over this many of the caster box's largest
// world half extent.
inline constexpr float NativeSpotVehicleShadowFadeLengthPerHalfExtent = 10.0f;

// The 512-square quality-four target has a five-pixel blur interior, distinct
// from the one-pixel viewport inset on each side. Shadow_ComputeWorldPrVolume
// uses the group's dimensions and blur border when fitting its caster box.
inline constexpr std::uint32_t NativeDirectionalVehicleShadowRasterBorder = 2u;
inline constexpr std::uint32_t NativeDirectionalVehicleShadowBlurBorder = 5u;

inline constexpr bool UsesVehicleContactShadowProjector(
        std::uint32_t shadowQuality) {
    return shadowQuality > 0u && shadowQuality <= 5u;
}

inline bool UsesDirectionalVehicleShadowProjector(
        std::uint32_t shadowQuality) {
    // VisibleZonePrepareShadowAndProjectors creates shadow volumes only at
    // Medium or above. Minimum retains the separate contact projector.
    return shadowQuality >= 2u && shadowQuality <= 5u;
}

// At quality five a mood with one car shadow (Day) leaves the car's sun
// shadow to the world cascades: no 512-square directional volume is drawn
// (Rally Day and Stadium race captures), so it softens and does not darken
// ground the cascades already shade. With more than one car shadow (Sunset,
// Night) the sun's is still a 009ad7e0 record volume (Stadium sunset).
inline constexpr bool DirectionalVehicleShadowNeedsShadowRecords(
        std::uint32_t shadowQuality) {
    return shadowQuality == 5u;
}

// Actual-RACE quality-four captures at 9.710 and 9.910 seconds each render
// and apply two independent 512-square directional volumes for the live car.
// Lower qualities retain one slot beside their positional projectors.
inline constexpr std::uint32_t NativeDirectionalVehicleShadowLayerCount(
        std::uint32_t shadowQuality) {
    return shadowQuality == 4u ? 2u
                              : (shadowQuality >= 2u && shadowQuality <= 5u ? 1u : 0u);
}

template <typename Box>
inline const Box &NativeDirectionalVehicleShadowCorpusCaster(
        const Box &authoredCorpusCaster, const Box &) {
    // The second quality-four target retains the owning corpus box. Wheel
    // suspension updates its live children, but not this authored box.
    return authoredCorpusCaster;
}

template <typename Box>
inline const Box &NativeDirectionalVehicleShadowLayerCaster(
        const Box &liveTreeCaster, const Box &collisionCorpusCaster,
        std::uint32_t layerCount, std::uint32_t layerIndex) {
    // Quality four prepares the live visual tree and its retained collision
    // corpus. A single volume projects the corpus (its projector's extents
    // match the native receivers' texture rows).
    return (layerCount > 1u && layerIndex == 1u) || layerCount == 1u
            ? collisionCorpusCaster : liveTreeCaster;
}

inline bool UsesPositionalVehicleShadowProjectors(
        std::uint32_t shadowQuality) {
    return shadowQuality >= 2u;
}

// From quality four the spot-light projectors are unclipped and fade along
// their axis (VisualToShadow1I: zero at the caster's nearest depth, one
// 23.5 m further), lit night-only lamps only at night, beside the
// directional receiver (Bay 3262584 Sunset at quality five: two gantry
// spots, matched plane constants).
inline bool UsesFadedPositionalVehicleShadowProjectors(
        std::uint32_t shadowQuality) {
    return shadowQuality >= 4u;
}

template <typename Sample>
inline const Sample &NativeVehicleGroundEffectCameraSample(
        const Sample &sceneSample, const Sample *synchronousSample) {
    return synchronousSample != nullptr ? *synchronousSample : sceneSample;
}

inline constexpr bool VehicleGroundEffectCanReuseSceneDepth(
        bool hasSynchronousCameraSample) {
    return !hasSynchronousCameraSample;
}

inline glm::vec4 NativeVehicleProjectorUvScaleOffset(
        const glm::vec2 &center, const glm::vec2 &half,
        std::uint32_t textureSize =
                NativeDirectionalVehicleShadowTextureSize,
        std::uint32_t viewportInset =
                NativeDirectionalVehicleShadowViewportInset) {
    const float size = static_cast<float>(textureSize);
    const float viewportScale = static_cast<float>(
            textureSize - 2u * viewportInset) / size;
    const glm::vec2 scale = -0.5f * viewportScale / half;
    const glm::vec2 offset = 0.5f * viewportScale * center / half +
            glm::vec2(0.5f + 0.5f / size);
    return {scale, offset};
}

struct NativeShadowBox {
    glm::vec3 center{0.0f};
    glm::vec3 half{0.0f};
};

inline NativeShadowBox NativeVehicleShadowLocalBox(
        const forevervalidator::experimental::PhysicsSandboxRenderInstance &instance) {
    // The native corpus consumes the retained center/half box. Converting
    // through extrema loses bits even when its two source trees are exact.
    if (instance.hasVehicleShadowAlignedBounds) {
        const auto &center = instance.vehicleShadowBoundsCenter;
        const auto &half = instance.vehicleShadowBoundsHalfExtents;
        return {{center.x, center.y, center.z}, {half.x, half.y, half.z}};
    }
    const glm::vec3 minimum{instance.vehicleShadowBoundsMin.x,
            instance.vehicleShadowBoundsMin.y, instance.vehicleShadowBoundsMin.z};
    const glm::vec3 maximum{instance.vehicleShadowBoundsMax.x,
            instance.vehicleShadowBoundsMax.y, instance.vehicleShadowBoundsMax.z};
    return {0.5f * (minimum + maximum), 0.5f * (maximum - minimum)};
}

inline bool ShadowBoxIntersectsClipVolume(
        const NativeShadowBox &box, const glm::mat4 &clipFromBox) {
    bool outside[6]{true, true, true, true, true, true};
    for (std::uint32_t corner = 0u; corner < 8u; ++corner) {
        const glm::vec3 point = box.center + glm::vec3{
                (corner & 1u) != 0u ? box.half.x : -box.half.x,
                (corner & 2u) != 0u ? box.half.y : -box.half.y,
                (corner & 4u) != 0u ? box.half.z : -box.half.z};
        const glm::vec4 clip = clipFromBox * glm::vec4(point, 1.0f);
        outside[0] &= clip.x < -clip.w;
        outside[1] &= clip.x > clip.w;
        outside[2] &= clip.y < -clip.w;
        outside[3] &= clip.y > clip.w;
        outside[4] &= clip.z < -clip.w;
        outside[5] &= clip.z > clip.w;
    }
    for (bool planeOutside : outside) {
        if (planeOutside) return false;
    }
    return true;
}

inline bool NativeVehicleShadowReceiverIntersectsFootprint(
        const NativeShadowBox &receiver, const glm::mat4 &projector) {
    bool outsideLeft = true;
    bool outsideRight = true;
    bool outsideBottom = true;
    bool outsideTop = true;
    for (std::uint32_t corner = 0u; corner < 8u; ++corner) {
        const glm::vec3 point = receiver.center + glm::vec3{
                (corner & 1u) != 0u ? receiver.half.x : -receiver.half.x,
                (corner & 2u) != 0u ? receiver.half.y : -receiver.half.y,
                (corner & 4u) != 0u ? receiver.half.z : -receiver.half.z};
        const glm::vec4 clip = projector * glm::vec4(point, 1.0f);
        if (!(clip.w > 0.0f)) continue;
        outsideLeft &= clip.x < -clip.w;
        outsideRight &= clip.x > clip.w;
        outsideBottom &= clip.y < -clip.w;
        outsideTop &= clip.y > clip.w;
    }
    return !(outsideLeft || outsideRight || outsideBottom || outsideTop);
}

// A receiver whose every corner lies clearly beyond one footprint side fails
// NativeVehicleShadowReceiverIntersectsFootprint. Each side function is
// affine, so its box maximum bounds every corner's, and the margin dwarfs
// the binary32 error of a corner's clip coordinates.
inline bool NativeVehicleShadowReceiverClearlyOutsideFootprint(
        const NativeShadowBox &receiver, const glm::mat4 &projector) {
    const glm::dvec3 center{receiver.center};
    const glm::dvec3 half = glm::abs(glm::dvec3{receiver.half});
    const glm::dvec3 extent = glm::abs(center) + half;
    const auto row = [&](int index) {
        return glm::dvec4{projector[0][index], projector[1][index],
                          projector[2][index], projector[3][index]};
    };
    const glm::dvec4 x = row(0);
    const glm::dvec4 y = row(1);
    const glm::dvec4 w = row(3);
    const auto beyond = [&](const glm::dvec4 &side, const glm::dvec4 &axis) {
        const double maximum = glm::dot(glm::dvec3{side}, center) +
                glm::dot(glm::abs(glm::dvec3{side}), half) + side.w;
        const double scale = glm::dot(glm::abs(glm::dvec3{axis}) +
                                              glm::abs(glm::dvec3{w}),
                                      extent) +
                std::abs(axis.w) + std::abs(w.w);
        return maximum < -1e-5 * scale;
    };
    return beyond(x + w, x) || beyond(w - x, x) ||
           beyond(y + w, y) || beyond(w - y, y);
}

class NativeVehicleShadowCenterHistory {
public:
    glm::vec3 Observe(std::uint64_t timeMs, const glm::vec3 &center) {
        if (!entries_.empty() &&
            (timeMs < entries_.back().timeMs ||
             timeMs - entries_.back().timeMs >
                     NativeDirectionalVehicleShadowCenterDelayMs)) {
            entries_.clear();
        }
        if (!entries_.empty() && timeMs == entries_.back().timeMs) {
            entries_.back().center = center;
        } else {
            entries_.push_back({timeMs, center});
        }
        const std::uint64_t target = timeMs >
                        NativeDirectionalVehicleShadowCenterDelayMs
                ? timeMs - NativeDirectionalVehicleShadowCenterDelayMs : 0u;
        while (entries_.size() > 1u && entries_[1].timeMs <= target) {
            entries_.pop_front();
        }
        // The previous presented frame's center (this one's on the first).
        return entries_.size() > 1u ? entries_[entries_.size() - 2u].center
                                    : entries_.back().center;
    }

    void Reset() { entries_.clear(); }

    // Where the latest center moves `leadMs` later along the quadratic
    // through it and two earlier observed centers at least a physics tick
    // apart (the path's curvature: a car in a loop; closer states would
    // amplify their rounding), from the latest; none before those exist.
    std::optional<glm::vec3> Lead(std::uint64_t leadMs) const {
        constexpr std::uint64_t Spacing = 10u;
        if (entries_.size() < 3u) return std::nullopt;
        const Entry &c = entries_.back();
        std::size_t bIndex = entries_.size() - 1u;
        while (bIndex > 0u && entries_[bIndex].timeMs + Spacing > c.timeMs) --bIndex;
        std::size_t aIndex = bIndex;
        while (aIndex > 0u && entries_[aIndex].timeMs + Spacing > entries_[bIndex].timeMs) --aIndex;
        if (aIndex == bIndex || entries_[bIndex].timeMs + Spacing > c.timeMs ||
                entries_[aIndex].timeMs + Spacing > entries_[bIndex].timeMs)
            return std::nullopt;
        const Entry &a = entries_[aIndex], &b = entries_[bIndex];
        const double ta = static_cast<double>(a.timeMs) - static_cast<double>(c.timeMs);
        const double tb = static_cast<double>(b.timeMs) - static_cast<double>(c.timeMs);
        if (!(ta < tb && tb < 0.0)) return std::nullopt;
        // Lagrange basis at t = leadMs, nodes ta, tb, 0, less the latest.
        const double t = static_cast<double>(leadMs);
        const double la = (t - tb) * t / ((ta - tb) * ta);
        const double lb = (t - ta) * t / ((tb - ta) * tb);
        const double lc = (t - ta) * (t - tb) / (ta * tb);
        const glm::dvec3 lead = la * glm::dvec3(a.center) + lb * glm::dvec3(b.center) + (lc - 1.0) * glm::dvec3(c.center);
        return glm::vec3(lead);
    }

private:
    struct Entry {
        std::uint64_t timeMs = 0u;
        glm::vec3 center{0.0f};
    };
    std::deque<Entry> entries_;
};

inline glm::vec4 NativeDirectionalVehicleShadowDistanceFadePlane(
        const glm::vec3 &lightDirection,
        const NativeShadowBox &authoredCasterWorld, float projectorHalfWidth) {
    const float scale = std::abs(lightDirection.y) /
            (NativeDirectionalVehicleShadowFadeExtentPerHalfWidth * projectorHalfWidth);
    return {-lightDirection * scale,
            NativeDirectionalVehicleShadowFadeAtCenter + glm::dot(
                    lightDirection, authoredCasterWorld.center) * scale};
}

inline NativeShadowBox TransformNativeShadowBox(
        const NativeShadowBox &box, const glm::mat4 &transform) {
    const glm::mat3 basis(transform);
    const glm::mat3 absoluteBasis{
            glm::abs(basis[0]), glm::abs(basis[1]), glm::abs(basis[2])};
    return {
            glm::vec3(transform * glm::vec4(box.center, 1.0f)),
            absoluteBasis * box.half};
}

inline NativeShadowBox NativeVehicleShadowBoxFromLiveTree(
        const NativeShadowBox &localTreeBox,
        const glm::mat4 &vehicleToWorld,
        const glm::vec3 &liveTreeMinimum,
        const glm::vec3 &liveTreeMaximum) {
    NativeShadowBox result = TransformNativeShadowBox(
            localTreeBox, vehicleToWorld);
    result.center = 0.5f * (liveTreeMinimum + liveTreeMaximum);
    return result;
}

inline float NativeShadowBlurScale(
        std::uint32_t width, std::uint32_t height,
        std::uint32_t border) {
    const std::uint32_t smaller = std::min(width, height);
    const std::uint32_t interior = smaller > border
            ? std::max(smaller - border, 4u) : 4u;
    return static_cast<float>(std::max(width, height)) /
           static_cast<float>(interior);
}

struct NativeShadowFrustumBounds {
    glm::vec3 minimum{0.0f};
    glm::vec3 maximum{0.0f};
    glm::vec3 center{0.0f};
    glm::vec3 half{0.0f};
};

inline NativeShadowFrustumBounds ComputeNativeVehicleShadowFrustum(
        const NativeShadowBox &casterWorld,
        const NativeShadowBox &receiverWorld,
        const glm::mat4 &worldToShadow,
        std::uint32_t textureWidth, std::uint32_t textureHeight,
        std::uint32_t blurBorder) {
    NativeShadowBox expandedCaster = casterWorld;
    expandedCaster.half *= NativeShadowBlurScale(
            textureWidth, textureHeight, blurBorder);
    const NativeShadowBox caster = TransformNativeShadowBox(
            expandedCaster, worldToShadow);
    const NativeShadowBox receiver = TransformNativeShadowBox(
            receiverWorld, worldToShadow);

    glm::vec3 minimum = caster.center - caster.half;
    glm::vec3 maximum = caster.center + caster.half;
    maximum.z = std::max(maximum.z, receiver.center.z + receiver.half.z);

    constexpr float RelativeExpansion = 1.0e-4f;
    minimum -= glm::abs(minimum) * RelativeExpansion;
    maximum += glm::abs(maximum) * RelativeExpansion;
    return {minimum, maximum, 0.5f * (minimum + maximum),
            0.5f * (maximum - minimum)};
}

} // namespace foreverviewer
