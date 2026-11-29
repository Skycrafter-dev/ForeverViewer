#pragma once

#include "engine/core/native_float.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace foreverviewer {

// TexRender_Water_PlaneR (00991e30) updates this runtime bit before drawing.
// Archived bitmap flags alone do not describe a completed reflection target.
constexpr std::uint32_t NativePlanarTextureOriginFlags(std::uint32_t bitmapFlags,
        std::uint32_t renderFlags, std::uint32_t waterFlags) {
    return (waterFlags & 2u) == 0u ? bitmapFlags :
            (bitmapFlags & ~0x400u) | ((renderFlags & 8u) == 0u ? 0x400u : 0u);
}

struct NativeTextureBlurTap {
    float bias = 0.5f;
    float weight = 0.0f;
};

// SetDxTransformUVMatrix (0096ebb0), generated source 13, identity plus
// texel bias. The source bitmap's flags54 bit 10 reverses V after the bias.
inline std::array<float, 4> NativeTextureBlurUv(unsigned width, unsigned height,
        bool flipped, float xBias, float yBias) {
    using NativeFloat::Multiply;
    using NativeFloat::Divide;
    using NativeFloat::Add;
    const float x = static_cast<float>(Divide(1.0, width));
    const float y = static_cast<float>(Divide(flipped ? -1.0 : 1.0, height));
    return {static_cast<float>(Multiply(width, x)), static_cast<float>(Multiply(height, y)),
            static_cast<float>(Multiply(xBias, x)),
            static_cast<float>(Add(Multiply(yBias, y), flipped ? 1.0 : 0.0))};
}

struct NativeTexturePostVertex {
    std::array<float, 4> position{};
    std::array<std::array<float, 2>, 5> coordinates{};
};

// RenderShaderOnFullQuad (0098fbb0) chooses the overlay projection from
// destination flags54 bit 10 versus the native top-row origin. StdShader36
// explicitly requests inverted Y and the additional half-texel correction.
inline std::array<NativeTexturePostVertex, 4> NativeTexturePostQuad(
        unsigned width, unsigned height, bool gutter, bool sourceFlipped,
        bool destinationFlipped, const std::array<float, 4> &biases = {}, bool vertical = false) {
    std::array<NativeTexturePostVertex, 4> result{};
    const float inverseWidth = static_cast<float>(NativeFloat::Divide(1.0, width));
    const float inverseHeight = static_cast<float>(NativeFloat::Divide(1.0, height));
    constexpr std::array<std::array<float, 2>, 5> gutterBias{{{0, 0}, {1, 0}, {0, 1}, {-1, 0}, {0, -1}}};
    for (unsigned corner = 0; corner < 4; ++corner) {
        const float u = static_cast<float>(corner & 1u), v = static_cast<float>(corner >> 1u);
        const float x = u * 2.0f - 1.0f, y = v * 2.0f - 1.0f;
        auto &vertex = result[corner];
        vertex.position = {gutter ? static_cast<float>(NativeFloat::Add(x, -inverseWidth)) : x,
                gutter ? static_cast<float>(NativeFloat::Add(-y, inverseHeight)) : (destinationFlipped ? y : -y),
                0.5f, 1.0f};
        for (unsigned index = 0; index < (gutter ? 5u : 4u); ++index) {
            if (gutter) {
                vertex.coordinates[index] = {static_cast<float>(NativeFloat::Add(u,
                        NativeFloat::Multiply(gutterBias[index][0], inverseWidth))),
                        static_cast<float>(NativeFloat::Add(v,
                        NativeFloat::Multiply(gutterBias[index][1], inverseHeight)))};
            } else {
                const auto uv = NativeTextureBlurUv(width, height, sourceFlipped,
                        vertical ? 0.5f : biases[index], vertical ? biases[index] : 0.5f);
                vertex.coordinates[index] = {static_cast<float>(NativeFloat::Add(NativeFloat::Multiply(u, uv[0]), uv[2])),
                        static_cast<float>(NativeFloat::Add(NativeFloat::Multiply(v, uv[1]), uv[3]))};
            }
        }
    }
    return result;
}

// TexRender_BlurHV (00993270) rounds even counts down, combines adjacent
// Gaussian taps for bilinear sampling, and draws groups of four additively.
// The bias includes the D3D texel-center offset; it is not a pixel delta.
inline std::vector<NativeTextureBlurTap> NativeTextureBlurTaps(std::uint32_t count) {
    if (count <= 1u) return {};
    count = (count - 1u) | 1u;
    using NativeFloat::Add;
    using NativeFloat::Divide;
    using NativeFloat::Multiply;
    const float radius = std::max(static_cast<float>(Multiply(count - 1u, 0.5)), 0.5f);
    const float logarithm = static_cast<float>(std::log(2.0));
    const float factor = static_cast<float>(Divide(Divide(logarithm, radius), radius));
    std::vector<float> weights(count);
    float sum = 0.0f;
    for (std::uint32_t index = 0; index < count; ++index) {
        const float offset = static_cast<float>(Add(index, -radius));
        const float exponent = static_cast<float>(Multiply(Multiply(offset, -offset), factor));
        weights[index] = static_cast<float>(std::exp(static_cast<double>(exponent)));
        sum = static_cast<float>(Add(sum, weights[index]));
    }
    const float scale = static_cast<float>(Divide(1.0, sum));
    for (float &weight : weights) weight = static_cast<float>(Multiply(scale, weight));
    std::vector<NativeTextureBlurTap> taps;
    taps.reserve((count + 1u) / 2u);
    for (std::uint32_t index = 0; index + 1u < count; index += 2u) {
        const double weight = Add(weights[index], weights[index + 1u]);
        const float offset = static_cast<float>(Add(Add(index, -radius), Divide(weights[index + 1u], weight)));
        taps.push_back({static_cast<float>(Add(offset, 0.5)), static_cast<float>(weight)});
    }
    taps.push_back({0.5f, weights.back()});
    return taps;
}

} // namespace foreverviewer
