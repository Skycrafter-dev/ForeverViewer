#ifndef FOREVERVIEWER_NATIVE_WORLD_LOCAL_PRELIGHT_H
#define FOREVERVIEWER_NATIVE_WORLD_LOCAL_PRELIGHT_H

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace foreverviewer {

struct NativeWorldLocalPrelightLight {
    std::array<float, 3u> position{};
    std::array<float, 3u> inverseForward{{0.0f, 0.0f, -1.0f}};
    // Cached GxLight RGB at +0x2c: baseColor * intensity * diffuseMultiplier.
    std::array<float, 3u> color{};
    std::array<float, 3u> ambientColor{};
    std::array<float, 3u> baseColor{{1.0f, 1.0f, 1.0f}};
    float intensity = 1.0f;
    float radius = 0.0f;
    std::uint32_t attenuationFlags = 0u;
    float attenuationLinear = 0.0f;
    float attenuationQuadratic = 0.0f;
    float innerCosine = 1.0f;
    float outerCosine = 0.0f;
    float falloff = 1.0f;
};

struct NativeWorldPrelightVertex {
    std::array<float, 3u> position{};
    std::array<float, 3u> normal{};
};

struct NativeWorldLocalPrelight {
    std::array<float, 3u> rgb{};
    float alpha = 1.0f;
};

inline bool NativeWorldPrelightUsesDirectSpotTraversal(
        std::size_t vertexCount, std::uint32_t splitCount,
        const std::array<float, 3u> &visualHalf,
        const std::array<float, 3u> &finestCellHalf) {
    // PrecalcLighting (0x560b90) first decides whether to build a vertex
    // octree. Without one, more than 200 vertices use the authored splits.
    if (splitCount > 1u) return vertexCount <= 200u;
    const float visualSum = (visualHalf[1] + visualHalf[0]) + visualHalf[2];
    const float cellSum = (finestCellHalf[1] + finestCellHalf[0]) + finestCellHalf[2];
    return !(cellSum * 500.0f < static_cast<float>(vertexCount) * visualSum);
}

namespace detail {

inline float NativeLocalPrelightClamp01(float value) {
    return std::clamp(value, 0.0f, 1.0f);
}

inline float NativeLocalPrelightDot(const std::array<float, 3u> &first,
                                    const std::array<float, 3u> &second) {
    // The prelight thread's x87 control word is 0x007f: every arithmetic
    // instruction rounds to a 24-bit significand. Native evaluates Y+X, then Z.
    const float yProduct = first[1] * second[1];
    const float xProduct = first[0] * second[0];
    const float yx = yProduct + xProduct;
    const float zProduct = first[2] * second[2];
    return yx + zProduct;
}

struct NativeLocalPrelightVector {
    std::array<float, 3u> direction{};
    float distance = 0.0f;
};

inline bool
NativeLocalPrelightDirection(const NativeWorldLocalPrelightLight &light,
                             const NativeWorldPrelightVertex &vertex,
                             NativeLocalPrelightVector *result) {
    std::array<float, 3u> delta{};
    for (std::size_t axis = 0u; axis < delta.size(); ++axis)
        delta[axis] = light.position[axis] - vertex.position[axis];
    const float xSquared = delta[0] * delta[0];
    const float ySquared = delta[1] * delta[1];
    const float xySquared = xSquared + ySquared;
    const float zSquared = delta[2] * delta[2];
    const float distanceSquared = xySquared + zSquared;
    const float distance = std::sqrt(distanceSquared);
    if (!(distance >= 0.00001f) || !(light.radius >= distance))
        return false;

    const float inverseDistance = 1.0f / distance;
    for (std::size_t axis = 0u; axis < delta.size(); ++axis)
        result->direction[axis] = delta[axis] * inverseDistance;
    result->distance = distance;
    return true;
}

inline float
NativeLocalPrelightRadialAttenuation(const NativeWorldLocalPrelightLight &light,
                                     float distance) {
    if ((light.attenuationFlags & 0x38u) != 0u) {
        const float ratio = distance / light.radius;
        const float ratioSquared = ratio * ratio;
        return 1.0f - ratioSquared;
    }
    const float quadratic = light.attenuationQuadratic * distance;
    const float linear = quadratic + light.attenuationLinear;
    const float scaled = linear * distance;
    return 1.0f / (scaled + 1.0f);
}

inline float NativeLocalPrelightDiffuseAttenuation(
        float radialAttenuation, const NativeWorldPrelightVertex &vertex,
        const std::array<float, 3u> &direction, bool hasNormals) {
    if (!hasNormals)
        return radialAttenuation;
    const float cosine = NativeLocalPrelightDot(vertex.normal, direction);
    return radialAttenuation * std::max(cosine, 0.0f);
}

inline void NativeLocalPrelightAddScaled(std::array<float, 3u> *destination,
                                         const std::array<float, 3u> &source,
                                         float scale) {
    for (std::size_t channel = 0u; channel < destination->size(); ++channel) {
        const float contribution = source[channel] * scale;
        (*destination)[channel] = (*destination)[channel] + contribution;
    }
}

inline float
NativeLocalPrelightSpotAttenuation(const NativeWorldLocalPrelightLight &light,
                                   float distance, float cosine) {
    if (light.outerCosine > cosine)
        return 0.0f;
    const float radial = NativeLocalPrelightRadialAttenuation(light, distance);
    if (!(light.innerCosine > cosine))
        return radial;

    const float coneNumerator = cosine - light.outerCosine;
    const float coneDenominator = light.innerCosine - light.outerCosine;
    const float fraction = coneNumerator / coneDenominator;
    const float cone = std::pow(fraction, light.falloff);
    return cone * radial;
}

} // namespace detail

inline bool
NativeAddWorldBallPrelight(const NativeWorldLocalPrelightLight &light,
                           const NativeWorldPrelightVertex &vertex,
                           bool hasNormals,
                           NativeWorldLocalPrelight *prelight) {
    if (prelight == nullptr)
        return false;
    detail::NativeLocalPrelightVector lightVector;
    if (!detail::NativeLocalPrelightDirection(light, vertex, &lightVector))
        return false;

    const float radialAttenuation =
            detail::NativeLocalPrelightRadialAttenuation(light,
                                                         lightVector.distance);
    const float diffuseAttenuation =
            detail::NativeLocalPrelightDiffuseAttenuation(
                    radialAttenuation, vertex, lightVector.direction,
                    hasNormals);

    // CHmsZoneVPacker::PrecalcLighting (0x00560b90), negative-intensity ball
    // branch. Both alpha factors are applied sequentially to the stored alpha.
    if (light.intensity < 0.0f) {
        const float ambientRedComplement = detail::NativeLocalPrelightClamp01(
                1.0f - light.ambientColor[0]);
        const float ambientFactor = detail::NativeLocalPrelightClamp01(
                1.0f - radialAttenuation * ambientRedComplement);
        prelight->alpha = prelight->alpha * ambientFactor;

        const float baseRedComplement =
                detail::NativeLocalPrelightClamp01(1.0f - light.baseColor[0]);
        const float diffuseFactor = detail::NativeLocalPrelightClamp01(
                1.0f - baseRedComplement * diffuseAttenuation);
        prelight->alpha = prelight->alpha * diffuseFactor;
        return true;
    }

    const float ambientAttenuation = radialAttenuation * light.intensity;
    detail::NativeLocalPrelightAddScaled(&prelight->rgb, light.ambientColor,
                                         ambientAttenuation);
    detail::NativeLocalPrelightAddScaled(&prelight->rgb, light.color,
                                         diffuseAttenuation);
    return true;
}

inline bool
NativeAddWorldSpotPrelight(const NativeWorldLocalPrelightLight &light,
                           const NativeWorldPrelightVertex &vertex,
                           bool hasNormals,
                           NativeWorldLocalPrelight *prelight) {
    if (prelight == nullptr)
        return false;
    detail::NativeLocalPrelightVector lightVector;
    if (!detail::NativeLocalPrelightDirection(light, vertex, &lightVector))
        return false;

    // PrecalcLighting_Spot (0x005609d0) receives inverse forward in the
    // tree-local frame, matching its light-to-vertex cone convention.
    const float coneCosine = detail::NativeLocalPrelightDot(
            light.inverseForward, lightVector.direction);
    const float attenuation = detail::NativeLocalPrelightSpotAttenuation(
            light, lightVector.distance, coneCosine);
    if (!(attenuation >= 0.0001f))
        return false;

    const float diffuseAttenuation =
            detail::NativeLocalPrelightDiffuseAttenuation(
                    attenuation, vertex, lightVector.direction, hasNormals);
    detail::NativeLocalPrelightAddScaled(&prelight->rgb, light.color,
                                         diffuseAttenuation);
    return true;
}

} // namespace foreverviewer

#endif
