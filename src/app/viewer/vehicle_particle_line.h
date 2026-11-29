#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace foreverviewer {

inline constexpr float NativeVehicleParticleLineAnisotropy(
        std::uint32_t configuredSamples, float deviceMaximum) {
    return std::min(static_cast<float>(configuredSamples), deviceMaximum);
}

constexpr float NativeVehicleParticleLineFixedStart(
        float endpoint, float lineVector, float lineSpeedScale) {
    return endpoint + lineVector * lineSpeedScale;
}

constexpr float NativeVehicleParticleLineExtendedVector(
        float fixedStart, float endpoint, float lineSpeedScale) {
    return lineSpeedScale == 0.0f
            ? 0.0f : (fixedStart - endpoint) / lineSpeedScale;
}

constexpr float NativeVehicleParticleLineStartTextureV(
        float endTextureV, float lineLength, float textureScale) {
    return endTextureV - lineLength * textureScale;
}

constexpr float NativeVehicleParticleLineEndTextureV(
        float startTextureV, float lineLength, float textureScale) {
    return startTextureV + lineLength * textureScale;
}

inline constexpr std::array<std::array<float, 2u>, 4u>
NativeVehicleParticleLineTextureCoordinates(
        float startTextureV, float endTextureV) {
    return {{{1.0f, startTextureV}, {0.0f, startTextureV},
             {0.0f, endTextureV}, {1.0f, endTextureV}}};
}

constexpr float NativeVehicleParticleLineHalfWidth(float evaluatedSize) {
    return evaluatedSize;
}

using NativeVehicleParticleLineEndpointRights =
        std::array<std::array<float, 3u>, 2u>;

inline constexpr NativeVehicleParticleLineEndpointRights
NativeVehicleParticleLineInitialEndpointRights(
        const std::array<float, 3u> &right) {
    return {right, right};
}

inline constexpr NativeVehicleParticleLineEndpointRights
NativeVehicleParticleLineExtendedEndpointRights(
        const NativeVehicleParticleLineEndpointRights &current,
        const std::array<float, 3u> &endRight) {
    return {current[0], endRight};
}

inline constexpr NativeVehicleParticleLineEndpointRights
NativeVehicleParticleLineEndpointHalfWidths(
        const NativeVehicleParticleLineEndpointRights &rights,
        float startSize, float endSize, bool alignEndpoints = true) {
    // MultiStateAddLinkVisual aligns the endpoint bases before building the
    // strip, including a wheel basis that has crossed a half turn.
    const float direction = alignEndpoints && (rights[0][0] * rights[1][0] +
            rights[0][1] * rights[1][1] + rights[0][2] * rights[1][2] < 0.0f)
            ? -1.0f : 1.0f;
    return {{{rights[0][0] * startSize,
              rights[0][1] * startSize,
              rights[0][2] * startSize},
             {rights[1][0] * endSize * direction,
              rights[1][1] * endSize * direction,
              rights[1][2] * endSize * direction}}};
}

inline constexpr NativeVehicleParticleLineEndpointRights
NativeVehicleParticleLineEndpointHalfWidths(
        const NativeVehicleParticleLineEndpointRights &rights, float size) {
    return NativeVehicleParticleLineEndpointHalfWidths(rights, size, size);
}

inline constexpr bool NativeVehicleParticleMarkIsAlive(
        std::uint64_t time, std::uint64_t birth, std::uint64_t lifetimeMs) {
    // GroupUpdateMultiState retains the deposited vertex through its death
    // clock. Unlike standard particles it does not evaluate an age envelope.
    return time >= birth && time - birth <= lifetimeMs;
}

template <typename Color>
constexpr std::array<Color, 4u> NativeVehicleParticleLineVertexColors(
        const Color &start, const Color &end) {
    return {start, start, end, end};
}

inline constexpr std::array<std::uint32_t, 6u>
NativeVehicleParticleLineTriangleCorners() {
    // Native (+start, -start, +end, -end) maps to viewer (1, 0, 2, 3).
    // Preserve native's 1-2 diagonal and reverse its winding for GL_FRONT.
    return {0u, 1u, 2u, 0u, 2u, 3u};
}

inline std::array<float, 3u> NativeVehicleParticleLineWidthAxis(
        const std::array<float, 3u> &line,
        const std::array<float, 3u> &surfaceUp,
        const std::array<float, 3u> &surfaceRight) {
    std::array<float, 3u> axis{
            line[1] * surfaceUp[2] - line[2] * surfaceUp[1],
            line[2] * surfaceUp[0] - line[0] * surfaceUp[2],
            line[0] * surfaceUp[1] - line[1] * surfaceUp[0]};
    float lengthSquared = axis[0] * axis[0] + axis[1] * axis[1] +
            axis[2] * axis[2];
    if (lengthSquared <= 1.0e-10f) {
        axis = {-surfaceRight[0], -surfaceRight[1], -surfaceRight[2]};
        lengthSquared = axis[0] * axis[0] + axis[1] * axis[1] +
                axis[2] * axis[2];
    }
    if (lengthSquared <= 1.0e-10f) return {1.0f, 0.0f, 0.0f};
    const float inverseLength = 1.0f / std::sqrt(lengthSquared);
    return {axis[0] * inverseLength, axis[1] * inverseLength,
            axis[2] * inverseLength};
}

}  // namespace foreverviewer
