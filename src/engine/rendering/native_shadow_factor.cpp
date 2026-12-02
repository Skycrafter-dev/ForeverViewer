#include "engine/rendering/native_shadow_factor.h"

#include <algorithm>
#include <cmath>

namespace {

float HlsValue(float minimum, float maximum, float hue) {
    if (hue < 0.0f) hue += 1.0f;
    if (hue > 1.0f) hue -= 1.0f;
    if (6.0f * hue < 1.0f) {
        return minimum + (maximum - minimum) * 6.0f * hue;
    }
    if (2.0f * hue < 1.0f) return maximum;
    if (3.0f * hue < 2.0f) {
        return minimum + (maximum - minimum) * (2.0f / 3.0f - hue) * 6.0f;
    }
    return minimum;
}

GmVec3 RgbToHls(const GmVec3 &color) {
    const float minimum = std::min({color.x, color.y, color.z});
    const float maximum = std::max({color.x, color.y, color.z});
    const float lightness = 0.5f * (minimum + maximum);
    const float range = maximum - minimum;
    if (std::fabs(range) < 0.00001f) {
        return {0.5f, lightness, 0.0f};
    }
    const float saturation = range /
            (lightness > 0.5f ? 2.0f - minimum - maximum
                              : minimum + maximum);
    float hue = 0.0f;
    if (std::fabs(color.x - maximum) < 0.00001f) {
        hue = (color.y - color.z) / range;
    } else if (std::fabs(color.y - maximum) < 0.00001f) {
        hue = (color.z - color.x) / range + 2.0f;
    } else {
        hue = (color.x - color.y) / range + 4.0f;
    }
    hue /= 6.0f;
    if (hue < 0.0f) hue += 1.0f;
    return {hue, lightness, saturation};
}

GmVec3 HlsToRgb(float hue, float lightness, float saturation) {
    if (std::fabs(saturation) < 0.00001f) {
        return {lightness, lightness, lightness};
    }
    const float maximum = lightness > 0.5f
            ? saturation + lightness - saturation * lightness
            : (saturation + 1.0f) * lightness;
    const float minimum = 2.0f * lightness - maximum;
    return {HlsValue(minimum, maximum, hue + 1.0f / 3.0f),
            HlsValue(minimum, maximum, hue),
            HlsValue(minimum, maximum, hue - 1.0f / 3.0f)};
}

}  // namespace

GmVec3 ComputeNativeDirectionalShadowFactor(
        const GmVec3 &lightColor, float shadowIntensity,
        const GmVec3 &shadowColor, float casterShadowMultiplier) {
    const float lightMaximum = std::max({lightColor.x, lightColor.y, lightColor.z});
    const float lightness = 1.0f - lightMaximum * shadowIntensity * casterShadowMultiplier;
    const GmVec3 shadowHls = RgbToHls(shadowColor);
    return HlsToRgb(shadowHls.x, lightness, shadowHls.z);
}

GmVec3 ComputeNativePositionalShadowFactor(
        const NativeShadowLightSample &light,
        const GmVec3 &casterCenter,
        float casterShadowMultiplier) {
    if (!(light.radius > 0.0f)) return {1.0f, 1.0f, 1.0f};
    const GmVec3 delta{casterCenter.x - light.position.x,
                       casterCenter.y - light.position.y,
                       casterCenter.z - light.position.z};
    const float distanceSquared =
            delta.x * delta.x + delta.y * delta.y + delta.z * delta.z;
    float attenuation = 1.0f - std::min(
            distanceSquared / (light.radius * light.radius), 1.0f);
    attenuation *= light.shadowIntensity;
    if (light.spot) {
        if (!(distanceSquared > 0.0f) ||
            !(light.innerCosine > light.outerCosine)) {
            attenuation = 0.0f;
        } else {
            const float inverseDistance = 1.0f / std::sqrt(distanceSquared);
            const float cosine =
                    (delta.x * light.direction.x +
                     delta.y * light.direction.y +
                     delta.z * light.direction.z) * inverseDistance;
            attenuation *= std::clamp(
                    (cosine - light.outerCosine) /
                            (light.innerCosine - light.outerCosine),
                    0.0f, 1.0f);
        }
    }
    attenuation *= casterShadowMultiplier;
    const float lightMaximum = std::max({light.color.x, light.color.y,
                                         light.color.z}) * light.intensity;
    const float lightness = 1.0f - lightMaximum * attenuation;
    const GmVec3 shadowHls = RgbToHls(light.shadowColor);
    return HlsToRgb(shadowHls.x, lightness, shadowHls.z);
}
