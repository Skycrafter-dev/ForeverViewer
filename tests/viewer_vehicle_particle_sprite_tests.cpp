#include "app/viewer/vehicle_particle_sprite.h"

#include <cmath>
#include <cstdio>
#include <cstring>

namespace {

bool Near(float left, float right) {
    return std::fabs(left - right) <= 1.0e-5f;
}

std::uint32_t FloatBits(float value) {
    std::uint32_t bits = 0u;
    std::memcpy(&bits, &value, sizeof(bits));
    return bits;
}

}  // namespace

int main() {
    const auto authoredOrigin = foreverviewer::NativeVehicleParticleSpriteOriginOffset(
            {2.0f, 0.0f, 0.0f}, {0.0f, 3.0f, 0.0f}, {0.25f, -0.5f});
    if (authoredOrigin != std::array<float, 3u>{-0.5f, 1.5f, 0.0f}) {
        std::fprintf(stderr, "particle sprite origin was replaced by bottom anchoring\n");
        return 1;
    }
    if (!Near(foreverviewer::NativeVehicleParticleFrictionIntensity(2.0f, 0.25f),
              1.75f)) {
        std::fprintf(stderr, "friction intensity was clamped or lost its minimum\n");
        return 1;
    }
    using foreverviewer::NativeVehicleParticleAtlasBirthFrame;
    using foreverviewer::NativeVehicleParticleAtlasCoordinates;
    if (NativeVehicleParticleAtlasBirthFrame(0u, 4u, 4u, 7u, 0.5f) != UINT32_MAX ||
        NativeVehicleParticleAtlasBirthFrame(1u, 4u, 4u, 7u, 0.5f) != 7u ||
        NativeVehicleParticleAtlasBirthFrame(2u, 4u, 4u, 0u, 0.5f) != 8u ||
        NativeVehicleParticleAtlasBirthFrame(2u, 4u, 4u, 0u, 1.0f) != 16u) {
        std::fprintf(stderr, "particle atlas birth frame changed\n");
        return 1;
    }
    for (std::uint32_t frame = 0; frame < 16u; ++frame) {
        const auto uv = NativeVehicleParticleAtlasCoordinates(
                {1.0f, 0.0f}, 2u, 4u, 4u, frame);
        if (!Near(uv[0], static_cast<float>(frame % 4u + 1u) / 4.0f) ||
            !Near(uv[1], static_cast<float>(frame / 4u) / 4.0f)) {
            std::fprintf(stderr, "particle atlas row-major rectangle changed\n");
            return 1;
        }
    }
    if (NativeVehicleParticleAtlasCoordinates({1.0f, 1.0f}, 2u, 4u, 4u, 16u) !=
            std::array<float, 2u>{0.25f, 0.25f} ||
        NativeVehicleParticleAtlasCoordinates({1.0f, 1.0f}, 1u, 0u, 0u, 0u) !=
            std::array<float, 2u>{1.0f, 1.0f} ||
        NativeVehicleParticleAtlasCoordinates({0.75f, 0.5f}, 0u, 4u, 4u, 8u) !=
            std::array<float, 2u>{0.75f, 0.5f}) {
        std::fprintf(stderr, "particle atlas fallback or disabled mode changed\n");
        return 1;
    }
    if (!Near(foreverviewer::NativeVehicleParticleViewportOriginScale,
              63.0f / 64.0f) ||
        !foreverviewer::NativeVehicleParticleDepthClampEnabled ||
        !foreverviewer::NativeVehicleParticleCullFrontFaces) {
        std::fprintf(stderr,
                     "fixed-function particle raster state changed\n");
        return 1;
    }
    if (!Near(foreverviewer::NativeVehicleParticleFixedFogFactor(0.0f),
              1.0f) ||
        !Near(foreverviewer::NativeVehicleParticleFixedFogFactor(1250.0f),
              0.75f) ||
        !Near(foreverviewer::NativeVehicleParticleFixedFogFactor(6000.0f),
              0.0f)) {
        std::fprintf(stderr, "fixed-function particle fog state changed\n");
        return 1;
    }
    const auto fogged = foreverviewer::NativeVehicleParticleFixedFogColor(
            {1.0f, 1.0f, 1.0f},
            {183.0f / 255.0f, 101.0f / 255.0f, 104.0f / 255.0f},
            1250.0f);
    if (!Near(fogged[0], 0.92941177f) ||
        !Near(fogged[1], 0.84901959f) ||
        !Near(fogged[2], 0.85196078f)) {
        std::fprintf(stderr,
                     "fixed-function particle fog color changed\n");
        return 1;
    }
    const auto packedColor = foreverviewer::NativeVehicleParticleVertexColor(
            {0.8431373238563538f, 0.6235294342041016f,
             0.45098042488098145f, 0.9911895394325256f});
    if (FloatBits(packedColor[0]) != FloatBits(215.0f / 255.0f) ||
        FloatBits(packedColor[1]) != FloatBits(159.0f / 255.0f) ||
        FloatBits(packedColor[2]) != FloatBits(115.0f / 255.0f) ||
        FloatBits(packedColor[3]) != FloatBits(253.0f / 255.0f)) {
        std::fprintf(stderr,
                     "standard particle color escaped native D3DCOLOR "
                     "quantization\n");
        return 1;
    }
    if (foreverviewer::NativeD3D9FixedFunctionFogEnabled(
                foreverviewer::NativeVehicleSmokeFixedFunctionStateDword2) ||
        foreverviewer::NativeD3D9FixedFunctionFogEnabled(
                foreverviewer::NativeVehicleMarkFixedFunctionStateDword2) ||
        !foreverviewer::NativeD3D9FixedFunctionFogEnabled(1u << 25u)) {
        std::fprintf(stderr,
                     "disabled native particle fog specialization changed\n");
        return 1;
    }
    if (!foreverviewer::NativeVehicleParticleUsesFogResolvedTarget(
                true,
                foreverviewer::NativeVehicleSmokeFixedFunctionStateDword2) ||
        !foreverviewer::NativeVehicleParticleUsesFogResolvedTarget(
                true,
                foreverviewer::NativeVehicleMarkFixedFunctionStateDword2) ||
        foreverviewer::NativeVehicleParticleUsesFogResolvedTarget(
                false,
                foreverviewer::NativeVehicleMarkFixedFunctionStateDword2) ||
        foreverviewer::NativeVehicleParticleUsesFogResolvedTarget(
                true, 1u << 25u)) {
        std::fprintf(stderr,
                     "particle fog color-target selection changed\n");
        return 1;
    }
    if (foreverviewer::NativeVehicleParticleAlphaTestEnabled ||
        !foreverviewer::NativeVehicleParticleBeforeDirectionalReceiver(3u) ||
        foreverviewer::NativeVehicleParticleBeforeDirectionalReceiver(0u) ||
        foreverviewer::NativeVehicleParticleBeforeDirectionalReceiver(5u) ||
        !foreverviewer::NativeVehicleParticleSpriteUsesAuthoredOrigin(0u) ||
        foreverviewer::NativeVehicleParticleSpriteUsesAuthoredOrigin(3u) ||
        foreverviewer::NativeVehicleParticleSpriteUsesAuthoredOrigin(5u)) {
        std::fprintf(stderr,
                     "bottom anchor escaped the standard sprite path\n");
        return 1;
    }
    if (!Near(foreverviewer::NativeVehicleParticleSpriteRotation(
                      0u, 0.375f), 0.375f) ||
        !Near(foreverviewer::NativeVehicleParticleSpriteRotation(
                      3u, 0.375f), 0.375f)) {
        std::fprintf(stderr,
                     "standard sprite lost its native rotation sign\n");
        return 1;
    }
    const float quantizedLife = foreverviewer::NativeVehicleParticleLife(
            500u, 0u, 1.0005f);
    const float capturedLife = foreverviewer::NativeVehicleParticleLife(
            12160u, 12150u, 2.2698f);
    if (foreverviewer::NativeVehicleParticleLifetimeMilliseconds(2.2698f) !=
                2269u ||
        !Near(quantizedLife, 0.5f) ||
        FloatBits(capturedLife) != 0x3b906a82u ||
        foreverviewer::NativeVehicleParticleIsAlive(
                1000u, 0u, 1.0005f) ||
        foreverviewer::NativeVehicleParticleIsAlive(
                1001u, 0u, 1.0005f)) {
        std::fprintf(stderr,
                     "standard particle escaped its integer native life "
                     "clock\n");
        return 2;
    }
    if (!foreverviewer::
                 NativeVehicleParticleSpriteUsesCachedEmitterTransform(0u) ||
        !foreverviewer::
                 NativeVehicleParticleSpriteUsesCachedEmitterTransform(3u) ||
        foreverviewer::
                NativeVehicleParticleSpriteUsesCachedEmitterTransform(5u) ||
        !foreverviewer::
                 NativeVehicleParticleSpriteUsesCachedEmitterLighting(0u) ||
        !foreverviewer::
                 NativeVehicleParticleSpriteUsesCachedEmitterLighting(3u) ||
        foreverviewer::
                NativeVehicleParticleSpriteUsesCachedEmitterLighting(5u)) {
        std::fprintf(stderr,
                     "native particle emitter transform or lighting ownership "
                     "is wrong\n");
        return 1;
    }
    const auto evaluatedPosition =
            foreverviewer::NativeVehicleParticleDampedPosition(
                    {634.6879272460938f, 42.14414596557617f,
                     682.0908813476562f},
                    {-1.1923701763153076f, 1.5377986431121826f,
                     0.7192458510398865f},
                    1.6984726190567017f, 0.5777450799942017f,
                    2.9813084602355957f);
    if (FloatBits(evaluatedPosition[0]) != 0x441e9298u ||
        FloatBits(evaluatedPosition[1]) != 0x422baf5du ||
        FloatBits(evaluatedPosition[2]) != 0x442a9529u) {
        std::fprintf(stderr,
                     "standard particle motion lost native binary32 "
                     "storage boundaries\n");
        return 1;
    }
    const auto spriteAddress =
            foreverviewer::NativeVehicleParticleTextureAddress(0u);
    const auto lineAddress =
            foreverviewer::NativeVehicleParticleTextureAddress(3u);
    const auto trailAddress =
            foreverviewer::NativeVehicleParticleTextureAddress(5u);
    if (!spriteAddress.clampU || !spriteAddress.clampV ||
        !spriteAddress.transparentBorderU ||
        !spriteAddress.transparentBorderV ||
        !spriteAddress.d3dIsotropicLod || !lineAddress.clampU ||
        lineAddress.clampV || !lineAddress.transparentBorderU ||
        lineAddress.transparentBorderV || lineAddress.d3dIsotropicLod ||
        trailAddress.clampU || trailAddress.clampV ||
        trailAddress.transparentBorderU ||
        trailAddress.transparentBorderV ||
        trailAddress.d3dIsotropicLod) {
        std::fprintf(stderr,
                     "particle texture addressing escaped its native "
                     "render-kind mapping\n");
        return 1;
    }
    if (!Near(foreverviewer::NativeVehicleParticleD3dIsotropicFootprint(
                      0.002f, -0.003f, 0.001f, 0.006f, 256.0f, 128.0f),
              1.024f) ||
        !Near(foreverviewer::NativeVehicleParticleD3dIsotropicFootprint(
                      0.0001f, 0.0001f, 0.0001f, 0.0001f,
                      256.0f, 128.0f),
              1.0f)) {
        std::fprintf(stderr, "D3D9 particle L1 footprint changed\n");
        return 1;
    }
    constexpr auto nativeSample =
            foreverviewer::NativeVehicleParticleTextureSampleCoordinates(
                    {0.25f, 0.75f});
    if (nativeSample != std::array<float, 2u>{0.25f, 0.25f}) {
        std::fprintf(stderr,
                     "particle DDS sampling lost its native row order\n");
        return 1;
    }
    // RenderDoc event 2400, quad 0: the submitted point is the midpoint of
    // the bottom edge and the generated center is half one edge above it.
    const auto offset =
            foreverviewer::NativeVehicleParticleSpriteAnchorOffset(
                    {0.198123f, 0.979712f, -0.030080f}, 0.432218f);
    if (!Near(offset[0], 0.042816f) ||
        !Near(offset[1], 0.211725f) ||
        !Near(offset[2], -0.006500f)) {
        std::fprintf(stderr,
                     "standard particle sprite was not bottom-anchored\n");
        return 1;
    }
    constexpr auto standard =
            foreverviewer::NativeVehicleParticleSpriteTriangleCorners(0u);
    constexpr auto ground =
            foreverviewer::NativeVehicleParticleSpriteTriangleCorners(3u);
    constexpr auto standardUvs =
            foreverviewer::NativeVehicleParticleSpriteTextureCoordinates(0u);
    constexpr auto groundUvs =
            foreverviewer::NativeVehicleParticleSpriteTextureCoordinates(3u);
    if (standard != std::array<std::uint32_t, 6u>{
                            0u, 1u, 3u, 1u, 2u, 3u} ||
        ground != std::array<std::uint32_t, 6u>{
                          0u, 1u, 2u, 0u, 2u, 3u} ||
        standardUvs != std::array<std::array<float, 2u>, 4u>{
                               {{1.0f, 0.0f}, {0.0f, 0.0f},
                                {0.0f, 1.0f}, {1.0f, 1.0f}}} ||
        groundUvs != std::array<std::array<float, 2u>, 4u>{
                             {{0.0f, 1.0f}, {1.0f, 1.0f},
                              {1.0f, 0.0f}, {0.0f, 0.0f}}}) {
        std::fprintf(stderr,
                     "particle sprite triangles or UVs escaped native "
                     "writers\n");
        return 1;
    }
    return 0;
}
