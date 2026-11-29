#include "app/viewer/native_world_local_prelight.h"
#include "app/viewer/native_world_light_gather.h"
#include "app/viewer/native_world_prelight.h"
#include "app/viewer/native_world_vertex_octree.h"
#include "app/viewer/native_world_split_prelight.h"
#include "app/viewer/mood_image_binding.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>

namespace {

TgaFormat::RgbaImage SolidImage(std::uint16_t width, std::uint16_t height,
                                std::array<std::uint8_t, 4u> rgba) {
    TgaFormat::RgbaImage image;
    image.width = width;
    image.height = height;
    image.pixels.resize(static_cast<std::size_t>(width) * height * 4u);
    for (std::size_t offset = 0u; offset < image.pixels.size(); offset += 4u)
        std::copy(rgba.begin(), rgba.end(), image.pixels.begin() + offset);
    return image;
}

void SetPixel(TgaFormat::RgbaImage *image, std::uint16_t x, std::uint16_t y,
              std::array<std::uint8_t, 4u> rgba) {
    const std::size_t offset =
            (static_cast<std::size_t>(y) * image->width + x) * 4u;
    std::copy(rgba.begin(), rgba.end(), image->pixels.begin() + offset);
}

float FloatFromBits(std::uint32_t bits) {
    float value = 0.0f;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

bool RgbNear(const std::array<float, 3u> &actual,
             const std::array<float, 3u> &expected, float tolerance) {
    for (std::size_t channel = 0u; channel < actual.size(); ++channel) {
        if (std::fabs(actual[channel] - expected[channel]) > tolerance)
            return false;
    }
    return true;
}

foreverviewer::NativePrelightCubeMipChains CubeFixture() {
    foreverviewer::NativePrelightCubeMipChains cube;
    for (std::size_t face = 0u; face < cube.size(); ++face) {
        cube[face].push_back(
                SolidImage(4u, 4u,
                           {{static_cast<std::uint8_t>(10u + face),
                             static_cast<std::uint8_t>(20u + face),
                             static_cast<std::uint8_t>(30u + face), 255u}}));
    }
    return cube;
}

bool TestNativeRuntimeAmbientProducer() {
    // Original GxLight_SetColorFromImage -> SetCreateParams -> PrecalcLighting:
    // 12288 cases, 294912 output words, including image regeneration failure,
    // non-normal/no-image paths, NoAmbient, and material alpha quantization.
    std::uint64_t hash = 14695981039346656037ull;
    const auto add = [&](std::uint32_t word) { hash = (hash ^ word) * 1099511628211ull; };
    const auto real = [&](float value) {
        std::uint32_t word;
        std::memcpy(&word, &value, sizeof word);
        add(word);
    };
    foreverviewer::NativePrelightCubeMipChains cube;
    for (auto &face : cube) face.push_back(SolidImage(1, 1, {33, 67, 101, 255}));
    const auto gradient = SolidImage(1, 1, {127, 63, 31, 255});
    for (unsigned value = 0; value < 256; ++value) for (unsigned state = 0; state < 3; ++state)
    for (unsigned normal = 0; normal < 2; ++normal) for (unsigned images = 0; images < 4; ++images)
    for (unsigned ambient = 0; ambient < 2; ++ambient) {
        const std::array<std::uint8_t, 4> pixel = state == 1
                ? std::array<std::uint8_t, 4>{255, 255, 255, 255}
                : std::array<std::uint8_t, 4>{static_cast<std::uint8_t>(value),
                    static_cast<std::uint8_t>(value * 37), static_cast<std::uint8_t>(value * 91), 255};
        const auto runtime = foreverviewer::NativeWeatherImageRgb(pixel);
        for (const float channel : runtime) real(channel);
        real(1.0f);
        const std::array<float, 3> rgb = ambient
                ? foreverviewer::NativeSampleWorldAmbientPrelight(images & 1 ? &cube : nullptr,
                    images & 2 ? &gradient : nullptr, 0, 0, 1, runtime, {0, 1, 0}, normal != 0).rgb
                : std::array<float, 3>{0, 0, 0};
        for (unsigned v = 0; v < 4; ++v) {
            for (const float channel : rgb) real(channel);
            real(1.0f);
        }
        const auto color = foreverviewer::NativePackWorldPrelight(rgb, 1, (value & 3u) * 0.25f);
        for (unsigned v = 0; v < 4; ++v) add(color);
    }
    if (hash != 0xba4a1eb8f8f0a435ull) {
        std::cerr << "Runtime ambient producer differs from native weather/prelight chain\n";
        return false;
    }
    return true;
}

bool TestCubeFaceProjectionAndRawRows() {
    using foreverviewer::NativePrelightCubePointLookup;
    const std::array<std::array<float, 3u>, 6u> axes{{{{1.0f, 0.0f, 0.0f}},
                                                      {{-1.0f, 0.0f, 0.0f}},
                                                      {{0.0f, 1.0f, 0.0f}},
                                                      {{0.0f, -1.0f, 0.0f}},
                                                      {{0.0f, 0.0f, 1.0f}},
                                                      {{0.0f, 0.0f, -1.0f}}}};
    for (std::size_t face = 0u; face < axes.size(); ++face) {
        const auto lookup = NativePrelightCubePointLookup(axes[face]);
        if (lookup.face != face || lookup.u != 0.5f || lookup.v != 0.5f) {
            std::cerr << "FilterCubePixel axis projection changed\n";
            return false;
        }
    }

    auto cube = CubeFixture();
    SetPixel(&cube[2][0], 2u, 2u, {{71u, 73u, 79u, 255u}});
    SetPixel(&cube[2][0], 2u, 1u, {{181u, 183u, 191u, 255u}});
    const auto up = foreverviewer::NativePrelightSampleCubePoint(
            cube, {{0.0f, 1.0f, 0.0f}});
    if (!up || *up != std::array<std::uint8_t, 3u>{{71u, 73u, 79u}}) {
        std::cerr << "NormY cube sample flipped decoded DDS rows\n";
        return false;
    }

    // At the +X face's exact lower-right edge, FilterWrappedPixel mode 0
    // wraps both coordinates rather than applying the gradient's clamp mode.
    SetPixel(&cube[0][0], 0u, 0u, {{101u, 103u, 107u, 255u}});
    const auto edge = foreverviewer::NativePrelightSampleCubePoint(
            cube, {{1.0f, -1.0f, -1.0f}});
    if (!edge || *edge != std::array<std::uint8_t, 3u>{{101u, 103u, 107u}})
        return false;

    // Native FilterCubePixel uses +Z on the +Y face, unlike the -Y face's
    // numerator. Its signed major-axis reciprocal then determines the UV.
    const auto positiveY = NativePrelightCubePointLookup({{0.25f, 1.0f, 0.5f}});
    const auto negativeY = NativePrelightCubePointLookup({{0.25f, -1.0f, 0.5f}});
    SetPixel(&cube[2][0], 2u, 3u, {{83u, 89u, 97u, 255u}});
    const auto oriented = foreverviewer::NativePrelightSampleCubePoint(
            cube, {{0.25f, 1.0f, 0.5f}});
    const auto reciprocal = NativePrelightCubePointLookup(
            {{FloatFromBits(0x408ae679u), FloatFromBits(0xbf71babbu),
              FloatFromBits(0x3f319733u)}});
    return positiveY.face == 2u && positiveY.u == 0.625f && positiveY.v == 0.75f &&
           negativeY.face == 3u && negativeY.u == 0.375f && negativeY.v == 0.75f &&
           reciprocal.face == 0u && reciprocal.u == FloatFromBits(0x3ed71623u) &&
           reciprocal.v == FloatFromBits(0x3f1bd84eu) &&
           oriented && *oriented == std::array<std::uint8_t, 3u>{{83u, 89u, 97u}};
}

bool TestGradientClampAndDefault() {
    auto gradient = SolidImage(4u, 2u, {{0u, 0u, 0u, 255u}});
    SetPixel(&gradient, 0u, 0u, {{11u, 13u, 17u, 255u}});
    SetPixel(&gradient, 3u, 0u, {{31u, 37u, 41u, 255u}});
    SetPixel(&gradient, 3u, 1u, {{211u, 223u, 227u, 255u}});
    const auto below = foreverviewer::NativePrelightSampleGradientPoint(
            gradient, -10.0f, 0.0f, 4.0f);
    const auto atMaximum = foreverviewer::NativePrelightSampleGradientPoint(
            gradient, 4.0f, 0.0f, 4.0f);
    const auto above = foreverviewer::NativePrelightSampleGradientPoint(
            gradient, 10.0f, 0.0f, 4.0f);
    if (!below || !atMaximum || !above ||
        *below != std::array<std::uint8_t, 3u>{{11u, 13u, 17u}} ||
        *atMaximum != std::array<std::uint8_t, 3u>{{31u, 37u, 41u}} ||
        *above != *atMaximum) {
        std::cerr << "FilterWrappedPixel clamp or source-row lookup changed\n";
        return false;
    }

    // This boundary differs from direct division. PrecalcLighting stores the
    // reciprocal first, then multiplies; the native result selects texel 682.
    auto reciprocalGradient = SolidImage(1024u, 1u, {{0u, 0u, 0u, 255u}});
    SetPixel(&reciprocalGradient, 682u, 0u, {{43u, 47u, 53u, 255u}});
    SetPixel(&reciprocalGradient, 683u, 0u, {{211u, 223u, 227u, 255u}});
    const auto reciprocal = foreverviewer::NativePrelightSampleGradientPoint(
            reciprocalGradient, FloatFromBits(0x4469a3cfu),
            FloatFromBits(0x444cd79cu), FloatFromBits(0x44780483u));
    if (!reciprocal ||
        *reciprocal != std::array<std::uint8_t, 3u>{{43u, 47u, 53u}}) {
        std::cerr << "gradient normalization skipped stored reciprocal\n";
        return false;
    }

    const std::array<float, 3u> ambient{{0.25f, 0.5f, 0.75f}};
    const auto defaultGradient =
            foreverviewer::NativeSampleWorldAmbientPrelight(
                    nullptr, nullptr, 2.0f, 0.0f, 4.0f, ambient);
    return defaultGradient.rgb == ambient &&
           defaultGradient.packedArgb == 0xff3f7fbfu;
}

bool TestNativeRallyTraceFixture() {
    // proof-native-rally-prelight-gradient, tree 2. Source VAs:
    // PrecalcLighting 0x00560b90, FilterCubePixel 0x008505f0,
    // FilterWrappedPixel 0x00850110, GxBGRAColor::Set 0x005607b0.
    // The complete trace proves all 24,568 cube/gradient lookups; 23 packed
    // colors receive later local-light contributions and are intentionally
    // outside this ambient-only fixture.
    auto cube = CubeFixture();
    SetPixel(&cube[2][0], 2u, 2u, {{255u, 255u, 255u, 255u}});
    const auto gradient = SolidImage(1u, 1u, {{61u, 62u, 65u, 255u}});
    const auto sample = foreverviewer::NativeSampleWorldAmbientPrelight(
            &cube, &gradient, 0.0660136f, 0.0f, 1.0f,
            {{0.42352945f, 0.46274513f, 0.49019611f}});
    std::array<std::uint32_t, 3u> bits{};
    std::memcpy(bits.data(), sample.rgb.data(), sizeof(bits));
    if (bits != std::array<std::uint32_t, 3u>{{0x3ef4f4f6u, 0x3ef8f8fau,
                                               0x3f028283u}} ||
        sample.packedArgb != 0xff7a7c82u) {
        std::cerr << "native Rally ambient trace sample changed\n";
        return false;
    }

    const auto gradientOnly = foreverviewer::NativeSampleWorldAmbientPrelight(
            nullptr, &gradient, 0.5f, 0.0f, 1.0f, {{0.25f, 0.5f, 0.75f}});
    if (gradientOnly.packedArgb != 0xff7a7c82u) {
        std::cerr << "gradient-only path did not start from white\n";
        return false;
    }

    const auto unclampedAmbient =
            foreverviewer::NativeSampleWorldAmbientPrelight(
                    nullptr, nullptr, 0.5f, 0.0f, 1.0f,
                    {{-0.25f, 0.501f, 1.25f}});
    auto overbrightGradient = SolidImage(1u, 1u, {{255u, 255u, 255u, 255u}});
    const auto overbright = foreverviewer::NativeSampleWorldAmbientPrelight(
            &cube, &overbrightGradient, 0.5f, 0.0f, 1.0f, {{0.0f, 0.0f, 0.0f}});
    return unclampedAmbient.rgb ==
                   std::array<float, 3u>{{-0.25f, 0.501f, 1.25f}} &&
           unclampedAmbient.packedArgb == 0xff007fffu &&
           overbright.rgb == std::array<float, 3u>{{2.0f, 2.0f, 2.0f}} &&
           overbright.packedArgb == 0xffffffffu;
}

bool TestNativeBallPrelight() {
    using namespace foreverviewer;
    NativeWorldLocalPrelightLight light;
    light.position = {{0.0f, 0.0f, 2.0f}};
    light.color = {{0.5f, 0.25f, 0.125f}};
    light.ambientColor = {{0.125f, 0.25f, 0.5f}};
    light.baseColor = {{0.5f, 1.0f, 1.0f}};
    light.intensity = 2.0f;
    light.radius = 4.0f;
    light.attenuationFlags = 0x08u;
    NativeWorldPrelightVertex vertex;
    vertex.normal = {{0.0f, 0.0f, 1.0f}};
    NativeWorldLocalPrelight lit{{{0.0625f, 0.125f, 0.25f}}, 1.0f};
    if (!NativeAddWorldBallPrelight(light, vertex, true, &lit) ||
        lit.rgb != std::array<float, 3u>{{0.625f, 0.6875f, 1.09375f}} ||
        lit.alpha != 1.0f) {
        std::cerr << "positive radial ball contribution changed\n";
        return false;
    }

    // NormY models still use their original mesh normal for local lights.
    vertex.normal = {{1.0f, 0.0f, 0.0f}};
    NativeWorldLocalPrelight sideFacing{{{0.0625f, 0.125f, 0.25f}}, 1.0f};
    if (!NativeAddWorldBallPrelight(light, vertex, true, &sideFacing) ||
        sideFacing.rgb != std::array<float, 3u>{{0.25f, 0.5f, 1.0f}}) {
        std::cerr << "ball diffuse replaced the original mesh normal\n";
        return false;
    }
    NativeWorldLocalPrelight normalFree{{{0.0625f, 0.125f, 0.25f}}, 1.0f};
    if (!NativeAddWorldBallPrelight(light, vertex, false, &normalFree) ||
        normalFree.rgb != std::array<float, 3u>{{0.625f, 0.6875f, 1.09375f}}) {
        std::cerr << "normal-free ball lost its radial diffuse term\n";
        return false;
    }

    light.intensity = -1.0f;
    light.ambientColor[0] = 0.25f;
    vertex.normal = {{0.0f, 0.0f, 1.0f}};
    NativeWorldLocalPrelight subtractive{{{0.2f, 0.3f, 0.4f}}, 0.5f};
    if (!NativeAddWorldBallPrelight(light, vertex, true, &subtractive) ||
        subtractive.rgb != std::array<float, 3u>{{0.2f, 0.3f, 0.4f}} ||
        subtractive.alpha != 0.13671875f) {
        std::cerr << "negative ball alpha factors changed\n";
        return false;
    }

    light.intensity = 1.0f;
    light.attenuationFlags = 0u;
    light.attenuationLinear = 0.5f;
    light.attenuationQuadratic = 0.25f;
    light.ambientColor = {{1.0f, 0.0f, 0.0f}};
    light.color = {{0.0f, 0.0f, 0.0f}};
    NativeWorldLocalPrelight hyperbolic;
    if (!NativeAddWorldBallPrelight(light, vertex, true, &hyperbolic) ||
        hyperbolic.rgb[0] != FloatFromBits(0x3eaaaaabu)) {
        std::cerr << "hyperbolic ball attenuation changed\n";
        return false;
    }

    NativeWorldLocalPrelight skipped{{{0.1f, 0.2f, 0.3f}}, 0.4f};
    light.position = vertex.position;
    if (NativeAddWorldBallPrelight(light, vertex, true, &skipped) ||
        skipped.rgb != std::array<float, 3u>{{0.1f, 0.2f, 0.3f}} ||
        skipped.alpha != 0.4f) {
        std::cerr << "zero-distance ball was not skipped\n";
        return false;
    }
    light.position = {{0.0f, 0.0f, 2.0f}};
    light.radius = 1.0f;
    if (NativeAddWorldBallPrelight(light, vertex, true, &skipped)) {
        std::cerr << "out-of-radius ball was not skipped\n";
        return false;
    }
    return true;
}

bool TestNativeMaterialAlphaPacking() {
    using foreverviewer::NativePackWorldPrelight;
    const std::array<float, 3u> rgb{{0.25f, 0.5f, 0.75f}};
    // PrecalcLighting saturates the accumulated value, then multiplies
    // SMaterial diffuse alpha. GxBGRAColor::Set truncates to a byte.
    return NativePackWorldPrelight(rgb, 2.0f, 0.5f) == 0x7f3f7fbfu &&
           NativePackWorldPrelight(rgb, 0.5f, 0.5f) == 0x3f3f7fbfu &&
           NativePackWorldPrelight(rgb, -1.0f, 0.5f) == 0x003f7fbfu &&
           NativePackWorldPrelight(rgb, 1.0f, 2.0f) == 0xfe3f7fbfu &&
           NativePackWorldPrelight(rgb, 1.0f, -1.0f) == 0x013f7fbfu &&
           // Native FMUL rounds these to +/-257 before FISTP truncates.
           NativePackWorldPrelight(rgb, 1.0f, FloatFromBits(0x3f810101u)) ==
                   0x013f7fbfu &&
           NativePackWorldPrelight(rgb, 1.0f, FloatFromBits(0xbf810101u)) ==
                   0xff3f7fbfu &&
           NativePackWorldPrelight(rgb, 1.0f, FloatFromBits(0x4b000001u)) ==
                   0x003f7fbfu;
}

bool TestNativeSpotPrelight() {
    using namespace foreverviewer;
    NativeWorldLocalPrelightLight light;
    light.position = {{0.0f, 0.0f, 0.0f}};
    light.inverseForward = {{0.0f, 0.0f, -1.0f}};
    light.color = {{0.5f, 0.25f, 0.125f}};
    light.ambientColor = {{100.0f, 100.0f, 100.0f}};
    light.radius = 4.0f;
    light.attenuationFlags = 0x08u;
    light.innerCosine = 0.9f;
    light.outerCosine = 0.7f;
    light.falloff = 2.0f;
    NativeWorldPrelightVertex vertex;
    vertex.position = {{0.0f, 0.0f, 2.0f}};
    vertex.normal = {{0.0f, 0.0f, -1.0f}};
    NativeWorldLocalPrelight axial;
    if (!NativeAddWorldSpotPrelight(light, vertex, true, &axial) ||
        axial.rgb != std::array<float, 3u>{{0.375f, 0.1875f, 0.09375f}} ||
        axial.alpha != 1.0f) {
        std::cerr << "axial spot contribution changed\n";
        return false;
    }

    light.inverseForward = {{0.6f, 0.0f, -0.8f}};
    NativeWorldLocalPrelight cone;
    if (!NativeAddWorldSpotPrelight(light, vertex, true, &cone) ||
        !RgbNear(cone.rgb,
                 std::array<float, 3u>{{0.09375f, 0.046875f, 0.0234375f}},
                 1.0e-6f)) {
        std::cerr << "spot cone falloff changed\n";
        return false;
    }
    light.inverseForward = {{0.8f, 0.0f, -0.6f}};
    NativeWorldLocalPrelight outside{{{0.1f, 0.2f, 0.3f}}, 0.4f};
    if (NativeAddWorldSpotPrelight(light, vertex, true, &outside) ||
        outside.rgb != std::array<float, 3u>{{0.1f, 0.2f, 0.3f}} ||
        outside.alpha != 0.4f) {
        std::cerr << "spot outside outer cone was not skipped\n";
        return false;
    }
    light.inverseForward = {{0.0f, 0.0f, -1.0f}};
    vertex.position[2] = light.radius;
    if (NativeAddWorldSpotPrelight(light, vertex, true, &outside)) {
        std::cerr << "sub-threshold spot attenuation was not skipped\n";
        return false;
    }
    return true;
}

bool TestNativeRallySpotExactBits() {
    using namespace foreverviewer;
    NativeWorldLocalPrelightLight light;
    light.position = {{FloatFromBits(0x41000000u), FloatFromBits(0x41200000u),
                       FloatFromBits(0x42400000u)}};
    light.inverseForward = {{FloatFromBits(0x3f800000u),
                             FloatFromBits(0x80000000u),
                             FloatFromBits(0x80000000u)}};
    light.color = {{FloatFromBits(0x3f7cfcfdu), FloatFromBits(0x3f63e3e4u),
                    FloatFromBits(0x3f189899u)}};
    light.baseColor = light.color;
    light.intensity = FloatFromBits(0x3f800000u);
    light.radius = FloatFromBits(0x42600000u);
    light.attenuationFlags = 0x08u;
    light.attenuationQuadratic = FloatFromBits(0x3b29b77eu);
    light.falloff = FloatFromBits(0x3f800000u);
    light.innerCosine = FloatFromBits(0x3effffffu);
    light.outerCosine = FloatFromBits(0xbe31d0d5u);
    NativeWorldPrelightVertex vertex;
    vertex.position = {{FloatFromBits(0x40e00003u), FloatFromBits(0x41000000u),
                        FloatFromBits(0x41cffffeu)}};
    vertex.normal = {{FloatFromBits(0x00000000u), FloatFromBits(0x3f800000u),
                      FloatFromBits(0x00000000u)}};
    NativeWorldLocalPrelight prelight{
            {{FloatFromBits(0x3ef4f4f6u), FloatFromBits(0x3ef8f8fau),
              FloatFromBits(0x3f028283u)}},
            FloatFromBits(0x3f800000u)};
    if (!NativeAddWorldSpotPrelight(light, vertex, true, &prelight)) {
        std::cerr << "captured Rally spot was skipped\n";
        return false;
    }
    std::array<std::uint32_t, 3u> rgbBits{};
    std::uint32_t alphaBits = 0u;
    std::memcpy(rgbBits.data(), prelight.rgb.data(), sizeof(rgbBits));
    std::memcpy(&alphaBits, &prelight.alpha, sizeof(alphaBits));
    return rgbBits == std::array<std::uint32_t, 3u>{{0x3f00c0dau, 0x3f02237fu,
                                                     0x3f064b6fu}} &&
           alphaBits == 0x3f800000u;
}

} // namespace

bool TestNativeOctreeLightOrderAndFiltering() {
    using namespace foreverviewer;
    NativeWorldLightGatherTree tree;
    tree.levels = {{0u, {{4u, 2u, 2u}}, {{1u, 1u, 1u}}},
                   {16u, {{2u, 1u, 1u}}, {{1u, 0u, 0u}}},
                   {18u, {{1u, 1u, 1u}}, {{0u, 0u, 0u}}}};
    tree.cells.resize(19u);
    tree.lights.resize(12u);
    for (auto &light : tree.lights) {
        light.radii = {{16.0f, 32.0f, 64.0f, 0.0f}};
        light.flags = 9u;
    }
    const auto records = [&](NativeWorldLightGatherCell &cell,
                              std::vector<std::uint32_t> balls,
                              std::vector<std::uint32_t> spots = {}) {
        cell.state = 2u;
        cell.lightBounds = {{0.0f, 0.0f, 0.0f, 64.0f, 64.0f, 64.0f}};
        cell.balls = std::move(balls);
        cell.spots = std::move(spots);
    };
    records(tree.overflow, {0u}, {9u});
    records(tree.cells[18u], {1u});
    records(tree.cells[16u], {2u}, {10u});
    records(tree.cells[17u], {3u});
    records(tree.cells[0u], {5u, 4u}, {11u});
    records(tree.cells[1u], {6u});
    records(tree.cells[4u], {7u});
    records(tree.cells[8u], {8u});
    const std::array<float, 6u> box{{0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f}};
    auto gathered = NativeGatherWorldLights(tree, box, 1u);
    if (gathered.balls != std::vector<std::uint32_t>{0u, 1u, 2u, 5u, 4u, 6u, 7u, 8u, 3u} ||
        gathered.spots != std::vector<std::uint32_t>{9u, 10u, 11u}) {
        std::cerr << "Native overflow/parent-first Z/Y/X light order changed\n";
        return false;
    }
    tree.cells[16u].lightBounds = {{1000.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f}};
    gathered = NativeGatherWorldLights(tree, box, 1u);
    if (gathered.balls != std::vector<std::uint32_t>{0u, 1u, 3u} ||
        gathered.spots != std::vector<std::uint32_t>{9u}) return false;
    tree.cells[16u].state = 1u;
    tree.lights[4u].flags = 8u;
    tree.lights[5u].position[0] = 16.0f;
    gathered = NativeGatherWorldLights(tree, box, 1u);
    if (gathered.balls != std::vector<std::uint32_t>{0u, 1u, 5u, 6u, 7u, 8u, 3u}) return false;
    tree.lights[5u].position[0] = std::nextafter(16.0f, 17.0f);
    gathered = NativeGatherWorldLights(tree, box, 1u);
    if (gathered.balls != std::vector<std::uint32_t>{0u, 1u, 6u, 7u, 8u, 3u}) return false;
    gathered = NativeGatherWorldLights(tree, box, 9u, 1u);
    return gathered.balls == std::vector<std::uint32_t>{0u, 1u, 5u, 6u, 7u, 8u, 3u} &&
            gathered.spots == std::vector<std::uint32_t>{9u, 11u};
}

bool TestNativeSpotTraversalDispatch() {
    using foreverviewer::NativeWorldPrelightUsesDirectSpotTraversal;
    const std::array<float, 3u> half{{10.0f, 20.0f, 30.0f}};
    const std::array<float, 3u> cell{{2.0f, 4.0f, 6.0f}};
    return NativeWorldPrelightUsesDirectSpotTraversal(100u, 0u, half, cell) &&
           NativeWorldPrelightUsesDirectSpotTraversal(100u, 1u, half, cell) &&
           !NativeWorldPrelightUsesDirectSpotTraversal(101u, 0u, half, cell) &&
           !NativeWorldPrelightUsesDirectSpotTraversal(101u, 1u, half, cell) &&
           NativeWorldPrelightUsesDirectSpotTraversal(200u, 2u, half, cell) &&
           !NativeWorldPrelightUsesDirectSpotTraversal(201u, 2u, half, cell);
}

bool TestNativeVertexOctree() {
    // Original BuildFromPos (0x8edf80) and query (0x8ed640), unit-input.bin
    // in native-vertex-octree-proof. Leaves deliberately overselect vertices.
    foreverviewer::NativeWorldVertexOctree tree;
    std::vector<std::array<float, 3u>> positions;
    for (unsigned i = 0u; i < 33u; ++i) positions.push_back({{float(i), 0.0f, 0.0f}});
    tree.Build(positions);
    if (tree.UsesWideIndices() || tree.EncodedBytes().size() != 206u) return false;
    const auto middle = tree.Query({{16.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f}});
    const auto first = tree.Query({{0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f}});
    const auto all = tree.Query({{16.0f, 0.0f, 0.0f, 16.0f, 0.0f, 0.0f}});
    const auto none = tree.Query({{-2.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f}});
    if (middle.allIncluded || middle.indices != std::vector<std::uint32_t>{16u, 9u, 10u, 11u, 12u, 13u, 14u, 15u} ||
        first.allIncluded || first.indices != std::vector<std::uint32_t>{0u, 1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u} ||
        !all.allIncluded || !all.indices.empty() || none.allIncluded || !none.indices.empty()) return false;
    positions.assign(32769u, {{-8.0f, 16.0f, -32.0f}});
    tree.Build(positions);
    const auto &wide = tree.EncodedBytes();
    if (!tree.UsesWideIndices() || wide.size() != 28u + 32769u * 4u ||
        wide[wide.size() - 4u] != 0u || wide[wide.size() - 3u] != 0u ||
        wide[wide.size() - 2u] != 1u || wide.back() != 0u) return false;
    tree.Build({});
    const auto empty = tree.Query({{0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f}});
    return tree.EncodedBytes().empty() && !empty.allIncluded && empty.indices.empty();
}

bool TestNativeAuthoredSplitTraversal() {
    using forevervalidator::experimental::PhysicsSandboxRenderVisualSplit;
    using foreverviewer::NativeWorldPrelightSplitSpotVertices;
    using foreverviewer::NativeWorldPrelightSplitRangesValid;
    std::vector<PhysicsSandboxRenderVisualSplit> splits{
            {97u, 5u, {0.0f, 0.0f, 0.0f}, {1.0f, 1.0f, 1.0f}},
            {13u, 9u, {0.0f, 0.0f, 0.0f}, {1.0f, 1.0f, 1.0f}},
            {41u, 7u, {0.0f, 0.0f, 0.0f}, {1.0f, 1.0f, 1.0f}},
            {23u, 11u, {8.0f, 0.0f, 0.0f}, {1.0f, 1.0f, 1.0f}}};
    const std::array<float, 6u> point{{0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f}};
    if (!NativeWorldPrelightSplitRangesValid(201u, splits) ||
        NativeWorldPrelightSplitSpotVertices(201u, splits, point) !=
                std::vector<std::uint32_t>{5u, 6u, 7u, 8u, 7u, 8u, 9u, 10u}) return false;
    const auto direct = NativeWorldPrelightSplitSpotVertices(200u, splits, point);
    if (direct.size() != 200u || direct.front() != 0u || direct.back() != 199u) return false;
    splits.back().vertexStart = 202u;
    return !NativeWorldPrelightSplitRangesValid(201u, splits);
}

int main() {
    return TestNativeRuntimeAmbientProducer() && TestCubeFaceProjectionAndRawRows() &&
                           TestGradientClampAndDefault() &&
                           TestNativeRallyTraceFixture() &&
                           TestNativeBallPrelight() &&
                           TestNativeMaterialAlphaPacking() &&
                           TestNativeSpotPrelight() &&
                           TestNativeRallySpotExactBits() &&
                           TestNativeOctreeLightOrderAndFiltering() &&
                           TestNativeSpotTraversalDispatch() &&
                           TestNativeVertexOctree() &&
                           TestNativeAuthoredSplitTraversal()
                   ? 0
                   : 1;
}
