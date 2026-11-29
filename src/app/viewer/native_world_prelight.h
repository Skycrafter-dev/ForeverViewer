#ifndef FOREVERVIEWER_NATIVE_WORLD_PRELIGHT_H
#define FOREVERVIEWER_NATIVE_WORLD_PRELIGHT_H

#include "format/materials/tga_image.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace foreverviewer {

using NativePrelightCubeMipChains =
        std::array<std::vector<TgaFormat::RgbaImage>, 6u>;

inline constexpr float NativePrelightMaximumTextureCoordinate = 0.9999f;

struct NativePrelightCubeLookup {
    std::size_t face = 0u;
    float u = 0.5f;
    float v = 0.5f;
};

struct NativeWorldAmbientPrelight {
    std::array<float, 3u> rgb{};
    std::uint32_t packedArgb = 0xff000000u;
};

namespace detail {

inline bool NativePrelightImageIsValid(const TgaFormat::RgbaImage &image) {
    return image.width != 0u && image.height != 0u &&
           image.pixels.size() >=
                   static_cast<std::size_t>(image.width) * image.height * 4u;
}

inline std::optional<std::array<std::uint8_t, 3u>>
NativePrelightPointSample(const TgaFormat::RgbaImage &image, float u, float v,
                          bool clampCoordinates) {
    if (!NativePrelightImageIsValid(image))
        return std::nullopt;
    if (clampCoordinates) {
        u = std::clamp(u, 0.0f, NativePrelightMaximumTextureCoordinate);
        v = std::clamp(v, 0.0f, NativePrelightMaximumTextureCoordinate);
    }
    if (!std::isfinite(u) || !std::isfinite(v))
        return std::nullopt;

    // CPlugFileImg::GetWrappedPixel(float*) (0x008500c0) converts normalized
    // coordinates to integer texels. The integer overload (0x00850050) wraps
    // with the native power-of-two bit mask. Decoded DDS rows remain in their
    // source order here; this CPU path must not apply the OpenGL row flip.
    int x = static_cast<int>(static_cast<float>(image.width) * u);
    int y = static_cast<int>(static_cast<float>(image.height) * v);
    while (x < 0)
        x += image.width;
    while (y < 0)
        y += image.height;
    const std::size_t wrappedX = static_cast<unsigned>(x) & (image.width - 1u);
    const std::size_t wrappedY = static_cast<unsigned>(y) & (image.height - 1u);
    const std::size_t offset = (wrappedY * image.width + wrappedX) * 4u;
    return std::array<std::uint8_t, 3u>{{image.pixels[offset],
                                         image.pixels[offset + 1u],
                                         image.pixels[offset + 2u]}};
}

} // namespace detail

inline NativePrelightCubeLookup
NativePrelightCubePointLookup(const std::array<float, 3u> &direction) {
    // CPlugFileImg::FilterCubePixel (0x008505f0). Ties retain the earlier
    // X/Y axis and the sign bit selects the adjacent negative face.
    std::size_t axis = 0u;
    float majorMagnitude = std::fabs(direction[0]);
    if (std::fabs(direction[1]) > majorMagnitude) {
        axis = 1u;
        majorMagnitude = std::fabs(direction[1]);
    }
    if (std::fabs(direction[2]) > majorMagnitude)
        axis = 2u;

    const float major = direction[axis];
    const std::size_t face = 2u * axis + (std::signbit(major) ? 1u : 0u);
    float u = 0.0f;
    float v = 0.0f;
    switch (face) {
    case 0u:
        u = -direction[2];
        v = -direction[1];
        break;
    case 1u:
        u = direction[2];
        v = -direction[1];
        break;
    case 2u:
        u = direction[0];
        v = direction[2];
        break;
    case 3u:
        u = direction[0];
        v = -direction[2];
        break;
    case 4u:
        u = direction[0];
        v = -direction[1];
        break;
    default:
        u = -direction[0];
        v = -direction[1];
        break;
    }
    if (std::fabs(major) > 0.00001f) {
        // FilterCubePixel stores the reciprocal before both multiplies.
        const float inverseMajor = 1.0f / major;
        u *= inverseMajor;
        v *= inverseMajor;
    } else {
        u = 0.0f;
        v = 0.0f;
    }
    return {face, u * 0.5f + 0.5f, v * 0.5f + 0.5f};
}

inline std::optional<std::array<std::uint8_t, 3u>>
NativePrelightSampleCubePoint(const NativePrelightCubeMipChains &cube,
                              const std::array<float, 3u> &direction) {
    const NativePrelightCubeLookup lookup =
            NativePrelightCubePointLookup(direction);
    if (cube[lookup.face].empty())
        return std::nullopt;
    return detail::NativePrelightPointSample(cube[lookup.face].front(),
                                             lookup.u, lookup.v, false);
}

inline std::optional<std::array<std::uint8_t, 3u>>
NativePrelightSampleGradientPoint(const TgaFormat::RgbaImage &gradient,
                                  float worldY, float minimumY,
                                  float maximumY) {
    // CHmsZoneVPacker::PrecalcLighting (0x00560b90) uses normalized world Y
    // and CPlugFileImg::FilterWrappedPixel (0x00850110) with point filtering
    // and clamp addressing. The second coordinate is exactly zero.
    const float inverseRange = 1.0f / (maximumY - minimumY);
    const float u = (worldY - minimumY) * inverseRange;
    return detail::NativePrelightPointSample(gradient, u, 0.0f, true);
}

inline std::uint32_t NativePackWorldPrelight(const std::array<float, 3u> &rgb,
                                             float alpha = 1.0f,
                                             float materialAlpha = 1.0f) {
    // GxBGRAColor::Set (0x005607b0) writes B,G,R,A bytes. Interpreted as the
    // little-endian packed integer used by the vertex stream, that is ARGB.
    // FMUL runs at the native 24-bit precision before FLDCW selects
    // truncation for FISTP. Retaining a double product changes byte boundaries.
    const auto saturate = [](float value) {
        return !(value > 0.0f) ? 0.0f : std::min(value, 1.0f);
    };
    const auto byte = [](float value) -> std::uint32_t {
        const float scaled = value * 255.0f;
        if (!std::isfinite(scaled) || scaled >= 0x1p31 || scaled < -0x1p31)
            return 0u;
        return static_cast<std::uint8_t>(static_cast<std::int32_t>(scaled));
    };
    // PrecalcLighting clamps accumulated alpha before multiplying the
    // original SMaterial diffuse alpha. GxBGRAColor::Set does not reclamp it.
    const float packedAlpha = saturate(alpha) * materialAlpha;
    return (byte(packedAlpha) << 24u) | (byte(saturate(rgb[0])) << 16u) |
           (byte(saturate(rgb[1])) << 8u) | byte(saturate(rgb[2]));
}

inline NativeWorldAmbientPrelight NativeSampleWorldAmbientPrelight(
        const NativePrelightCubeMipChains *cube,
        const TgaFormat::RgbaImage *gradient, float worldY, float minimumY,
        float maximumY, const std::array<float, 3u> &ambientIntensity,
        const std::array<float, 3u> &direction = {{0.0f, 1.0f, 0.0f}},
        bool useNormals = true) {
    // SMaterial flag 0x4 controls the image path. Without it, native keeps
    // runtime GetIntensRGB even when the light owns a cube or gradient.
    // The normal-enabled path keeps GetIntensRGB only without both images;
    // entering the image path starts from white, even for gradient-only data.
    const bool usesImages = useNormals && (cube != nullptr || gradient != nullptr);
    std::array<float, 3u> cubeRgb =
            usesImages ? std::array<float, 3u>{{1.0f, 1.0f, 1.0f}}
                       : ambientIntensity;
    if (useNormals && cube != nullptr) {
        const auto sampled = NativePrelightSampleCubePoint(*cube, direction);
        if (sampled) {
            for (std::size_t channel = 0u; channel < cubeRgb.size();
                 ++channel) {
                cubeRgb[channel] = (*sampled)[channel] * (1.0f / 255.0f);
            }
        }
    }

    // A missing gradient is the native 0.5 gray default, which becomes one
    // after the explicit factor of two in PrecalcLighting.
    std::array<float, 3u> gradientRgb{{0.5f, 0.5f, 0.5f}};
    if (useNormals && gradient != nullptr) {
        const auto sampled = NativePrelightSampleGradientPoint(
                *gradient, worldY, minimumY, maximumY);
        if (sampled) {
            for (std::size_t channel = 0u; channel < gradientRgb.size();
                 ++channel) {
                gradientRgb[channel] = (*sampled)[channel] * (1.0f / 255.0f);
            }
        }
    }

    NativeWorldAmbientPrelight result;
    for (std::size_t channel = 0u; channel < result.rgb.size(); ++channel) {
        result.rgb[channel] = cubeRgb[channel] * (2.0f * gradientRgb[channel]);
    }
    result.packedArgb = NativePackWorldPrelight(result.rgb);
    return result;
}

} // namespace foreverviewer

#endif
