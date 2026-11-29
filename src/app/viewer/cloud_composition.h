#ifndef FOREVERVIEWER_CLOUD_COMPOSITION_H
#define FOREVERVIEWER_CLOUD_COMPOSITION_H

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace foreverviewer {

inline constexpr std::array<std::uint32_t, 6u>
NativeCloudSpriteTriangleIndices(std::uint32_t firstVertex) noexcept {
    // Native uses (00,10,01,11) with triangles (0,1,2), (1,3,2).
    // The render mesh stores UV corners in perimeter order (00,10,11,01).
    return {firstVertex, firstVertex + 1u, firstVertex + 3u,
            firstVertex + 1u, firstVertex + 2u, firstVertex + 3u};
}

struct NativeCloudLightOccFadeMapping {
    std::array<float, 3> inverseExtent{};
    std::array<float, 3> offset{};
};

struct NativeCloudLightOccParameters {
    float projectionExtentDegrees = 30.0f;
    float underBlend = 0.3f;
};

struct NativeCloudLightOccProjectionScales {
    float producer = 0.0f;
    float consumer = 0.0f;
};

struct NativeCloudAtlasSamplerState {
    bool clampU;
    bool clampV;
    bool linearMinification;
    bool linearMagnification;
    bool linearMipInterpolation;
    float maximumAnisotropy;
    float minimumLod;
    float maximumLod;
};

// The weather clock starts 2.6 seconds before race time zero: through the
// countdown it runs from zero (race time -2.6 s) to 2.6.
inline constexpr float NativeCloudWeatherTime(
        float raceSeconds) noexcept {
    constexpr float PrestartSeconds = 2.6f;
    const float time = PrestartSeconds + raceSeconds;
    return time > 0.0f ? time : 0.0f;
}

inline bool NativeCloudBoundsOutsidePlane(
        const std::array<float, 8u> &signedDistances) noexcept {
    return std::all_of(
            signedDistances.begin(), signedDistances.end(),
            [](float distance) { return distance < 0.0f; });
}

enum class NativeCloudAtlasPass {
    LightOccProducer,
    CloudsPc2Consumer,
};

inline constexpr NativeCloudAtlasSamplerState NativeCloudAtlasSampler(
        NativeCloudAtlasPass pass) {
    (void)pass;
    return {true, true, true, true, true, 1.0f, 0.0f, 15.996f};
}

inline NativeCloudLightOccParameters NativeCloudLightOccArchiveParameters(
        std::optional<float> projectionExtentDegrees,
        std::optional<float> underBlend) {
    NativeCloudLightOccParameters result;
    if (projectionExtentDegrees.has_value()) {
        result.projectionExtentDegrees = *projectionExtentDegrees;
    }
    if (underBlend.has_value()) {
        result.underBlend = *underBlend;
    }
    return result;
}

inline float NativeCloudLightOccCotHalfFov(float projectionExtentDegrees) {
    constexpr float Pi = 3.14159265358979323846f;
    return 1.0f / std::tan(
            projectionExtentDegrees * (Pi / 360.0f));
}

inline NativeCloudLightOccProjectionScales
NativeCloudLightOccMatchedProjectionScales(float projectionExtentDegrees) {
    const float scale =
            NativeCloudLightOccCotHalfFov(projectionExtentDegrees);
    return {scale, scale};
}

inline float NativeCloudLightOccSourceAlpha(
        float atlasAlpha, float underBlend, float distanceFade) {
    return atlasAlpha * underBlend * distanceFade;
}

inline bool NativeCloudLightOccFrustumIntersects(
        float minimumX,
        float maximumX,
        float minimumY,
        float maximumY,
        float minimumDepth,
        float maximumDepth,
        float tangentHalfFov,
        float nearDistance = 0.1f,
        float farDistance = 51200.0f) {
    const float projectionExtent = maximumDepth * tangentHalfFov;
    return maximumDepth >= nearDistance && minimumDepth <= farDistance &&
            maximumX >= -projectionExtent &&
            minimumX <= projectionExtent &&
            maximumY >= -projectionExtent &&
            minimumY <= projectionExtent;
}

inline NativeCloudLightOccFadeMapping NativeCloudLightOccFadeBounds(
        const std::array<float, 3> &minimum,
        const std::array<float, 3> &maximum) {
    NativeCloudLightOccFadeMapping result;
    for (std::size_t channel = 0u; channel < 3u; ++channel) {
        const float extent = maximum[channel] - minimum[channel];
        result.inverseExtent[channel] = extent > 0.0f ? 1.0f / extent : 0.0f;
        result.offset[channel] =
                -minimum[channel] * result.inverseExtent[channel];
    }
    return result;
}

inline std::array<float, 3> NativeCloudLightOccComposite(
        const std::array<float, 3> &cloud,
        const std::array<float, 3> &lightOcc,
        const std::array<float, 3> &directionalColor) {
    std::array<float, 3> result{};
    for (std::size_t channel = 0u; channel < result.size(); ++channel) {
        const float blend = std::clamp(lightOcc[channel], 0.0f, 1.0f);
        result[channel] = cloud[channel] +
                (directionalColor[channel] - cloud[channel]) * blend;
    }
    return result;
}

inline constexpr std::array<float, 2> NativeCloudLightOccCopyUv(
        const std::array<float, 2> &renderTargetUv) noexcept {
    return {renderTargetUv[0], 1.0f - renderTargetUv[1]};
}

inline constexpr std::array<float, 4> NativeCloudLightOccTextureBias() noexcept {
    // XY scale and offset from the native light clip coordinates to GL UV.
    // CloudsPC2's c14/c15 project into the D3D target's top-left origin.
    return {0.5f, -0.5f, 0.5f, 0.5f};
}

} // namespace foreverviewer

#endif
