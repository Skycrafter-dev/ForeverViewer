#include "app/viewer/vehicle_light_from_map.h"

#include <cmath>
#include <iostream>
#include <vector>

namespace {

bool TestLightFromMapRequiresSelectedShaderSource() {
    struct Bitmap { std::uint32_t renderClassId; };
    struct Material { std::vector<Bitmap> bitmaps; };
    struct Instance {
        bool dynamicVehicle;
        std::uint32_t dynamicVehicleIndex, lodLevel, materialIndex;
    };
    struct Scene { std::vector<Instance> instances; std::vector<Material> materials; };
    Scene scene;
    scene.instances.push_back({true,0,0,0});
    scene.materials.push_back({std::vector<Bitmap>{{0x09011000u}}});
    using foreverviewer::NativeVehicleHasLightFromMapSource;
    if (NativeVehicleHasLightFromMapSource(scene,0u)) return false;
    scene.materials[0].bitmaps.push_back({0x09021000u});
    if (!NativeVehicleHasLightFromMapSource(scene,0u)) return false;
    if (NativeVehicleHasLightFromMapSource(scene,1u)) return false;
    scene.instances[0].dynamicVehicleIndex = 1u;
    if (NativeVehicleHasLightFromMapSource(scene,0u)) return false;
    scene.instances[0].dynamicVehicleIndex = 0u;
    scene.instances[0].dynamicVehicle = false;
    return !NativeVehicleHasLightFromMapSource(scene,0u);
}

bool NearlyEqual(float left, float right) {
    return std::abs(left - right) <= 1e-6f;
}

bool Check(bool condition, const char *message) {
    if (!condition) std::cerr << message << '\n';
    return condition;
}

bool TestNativeScaleTransPacking() {
    const auto mapping = foreverviewer::BuildVehicleLightFromMapAdMapping(
            {-0.5f, 0.5f}, {-0.12f, 0.724f});
    return Check(NearlyEqual(mapping.ambientScale, 1.0f),
                 "ambient scale did not match GmVec2 min/max mapping") &&
            Check(NearlyEqual(mapping.directionalScale,
                              1.0f / 0.844f),
                  "directional scale did not match GmVec2 min/max mapping") &&
            Check(NearlyEqual(mapping.directionalTranslation,
                              0.12f / 0.844f),
                  "directional translation was not packed in z") &&
            Check(NearlyEqual(mapping.ambientTranslation, 0.5f),
                  "ambient translation was not packed in w");
}

bool TestDayShaderChannelEquations() {
    const auto mapping = foreverviewer::BuildVehicleLightFromMapAdMapping(
            {-0.5f, 0.5f}, {-0.12f, 0.724f});
    const auto light = foreverviewer::ApplyVehicleLightFromMapAdMapping(
            mapping, 0.25f, 0.5f);
    const float expectedAmbient = 0.25f + 0.5f;
    const float expectedDirectional = (0.5f + 0.12f) / 0.844f;
    return Check(NearlyEqual(light.ambient, expectedAmbient),
                 "details/skin/glass ambient channel skipped AD remapping") &&
            Check(NearlyEqual(light.directional, expectedDirectional),
                  "details/skin directional and sparkle channel skipped AD remapping");
}

bool TestVehicleRearRunningLightMood() {
    return Check(foreverviewer::VehicleRearRunningLightEnabled("Sunset"),
                 "Sunset did not enable the native rear running light") &&
            Check(foreverviewer::VehicleRearRunningLightEnabled("Night"),
                  "Night did not enable the native rear running light") &&
            Check(!foreverviewer::VehicleRearRunningLightEnabled("Day"),
                  "Day incorrectly enabled the rear running light");
}

bool TestNativeLightFromMapRasterOffset() {
    const auto offset = foreverviewer::NativeLightFromMapRasterOffset(64u);
    return Check(NearlyEqual(offset[0], 1.0f / 64.0f),
                 "LightFromMap half-pixel X offset changed") &&
            Check(NearlyEqual(offset[1], -1.0f / 64.0f),
                  "negative-height native viewport did not flip Y offset");
}

bool TestNativeLightFromMapVisualToWhite() {
    const std::array<float, 3> preLight{0.25f, 0.5f, 0.75f};
    const auto unchanged =
            foreverviewer::ApplyVehicleLightFromMapVisualToWhite(
                    preLight, 0.0f);
    const auto faded = foreverviewer::ApplyVehicleLightFromMapVisualToWhite(
            preLight, 0.4f);
    // FS_d07d5af interpolates the raw VS value before saturating it. Clamping
    // these three vertices first would incorrectly produce 0.5 here.
    const float rawInterpolated =
            -1.0f * 0.5f + 1.0f * 0.25f + 1.0f * 0.25f;
    const auto fragmentClamped =
            foreverviewer::ApplyVehicleLightFromMapVisualToWhite(
                    preLight, rawInterpolated);
    const auto belowRange =
            foreverviewer::ApplyVehicleLightFromMapVisualToWhite(
                    preLight, -0.25f);
    const auto aboveRange =
            foreverviewer::ApplyVehicleLightFromMapVisualToWhite(
                    preLight, 1.25f);
    return Check(unchanged == preLight,
                 "zero VisualToWhite changed the sampled prelight") &&
            Check(NearlyEqual(faded[0], 0.55f) &&
                          NearlyEqual(faded[1], 0.7f) &&
                          NearlyEqual(faded[2], 0.85f),
                  "LightFromMap VisualToWhite equation changed") &&
            Check(fragmentClamped == preLight && belowRange == preLight,
                  "VisualToWhite saturated before fragment interpolation") &&
            Check(NearlyEqual(aboveRange[0], 1.0f) &&
                          NearlyEqual(aboveRange[1], 1.0f) &&
                          NearlyEqual(aboveRange[2], 1.0f),
                  "VisualToWhite upper saturation changed");
}

bool TestNativeVehicleShaderSunDirection() {
    const auto sunset = foreverviewer::NativeVehicleShaderSunDirection(
            {0.9914449f, 0.08390055f, -0.09998878f});
    const auto day = foreverviewer::NativeVehicleShaderSunDirection(
            {0.284015536f, 0.641575575f, -0.712541938f});
    // Captured A01 draw 1041 uses c44..46 / c51; B05 draw 3959 uses
    // c48..50 / c55. Transforming the negated light axis back to world space
    // yields the weather direction in both permutations, without a Y/Z swap.
    return Check(NearlyEqual(sunset[0], 0.991444925f) &&
                         NearlyEqual(sunset[1], 0.0839005594f) &&
                         NearlyEqual(sunset[2], -0.099988794f),
                 "Sunset vehicle shader direction differs from native constants") &&
            Check(NearlyEqual(day[0], 0.284015536f) &&
                          NearlyEqual(day[1], 0.641575575f) &&
                          NearlyEqual(day[2], -0.712541938f),
                  "Day vehicle shader direction differs from native constants");
}

bool TestLightFromMapUsesCompleteTargetSolidBox() {
    const auto box = foreverviewer::BuildVehicleLightFromMapBox(
            true, {-1.25f, -0.2f, -2.5f}, {1.5f, 1.4f, 2.75f},
            {-1.0f, 0.0f, -2.0f}, {1.0f, 1.0f, 2.0f});
    return Check(NearlyEqual(box.center[0], 0.125f) &&
                         NearlyEqual(box.center[1], 0.6f) &&
                         NearlyEqual(box.center[2], 0.125f),
                 "LightFromMap target solid center changed") &&
            Check(NearlyEqual(box.half[0], 1.375f) &&
                          NearlyEqual(box.half[1], 0.8f) &&
                          NearlyEqual(box.half[2], 2.625f),
                  "LightFromMap target solid half extents changed");
}

bool TestNativeForcedMipRounding() {
    return Check(foreverviewer::NativeLightFromMapMipByte(402u, 3u) == 100u,
                 "intermediate mip did not round a half byte down") &&
            Check(foreverviewer::NativeLightFromMapMipByte(406u, 4u) == 102u,
                  "forced mip 5 did not round an odd half byte to even") &&
            Check(foreverviewer::NativeLightFromMapMipByte(402u, 4u) == 100u,
                  "forced mip 5 did not retain an even half byte");
}

bool TestNativeSamplerMipClamp() {
    for (std::uint32_t level = 0; level < 16u; ++level) {
        const std::uint32_t flags = (0x1755u & ~0x1e000u) | (level << 13u);
        if (!Check(foreverviewer::NativeLightFromMapSamplerMinLod(flags, true, 64u) ==
                           static_cast<float>(level),
                   "LightFromMap lost the sampler's MaxMipLevel")) {
            return false;
        }
    }
    for (std::uint32_t grid = 1u, expected = 6u; grid <= 128u;
         grid *= 2u, expected -= expected != 0u ? 1u : 0u) {
        if (!Check(foreverviewer::NativeLightFromMapSamplerMinLod(
                           0x1755u, false, 128u / grid) == static_cast<float>(expected),
                   "base shader did not receive the object's computed mip clamp")) {
            return false;
        }
    }
    return Check(foreverviewer::NativeLightFromMapSamplerMinLod(0x1755u, true, 64u) == 0.0f,
                 "shadow-context skin/details sampler must retain level zero") &&
            Check(foreverviewer::NativeLightFromMapSamplerMinLod(0x1655u, true, 64u) == 0.0f,
                  "shadow-context glass sampler must retain level zero") &&
            Check(foreverviewer::NativeLightFromMapSamplerMinLod(0xb755u, true, 64u) == 5.0f,
                  "explicit archived mip-five sampler clamp was lost") &&
            Check(foreverviewer::NativeLightFromMapSamplerMinLod(0x1755u, false, 64u) == 5.0f,
                  "base RGB shader's native runtime mip-five clamp was lost") &&
            Check(foreverviewer::VehicleLightFromMapMipCount == 8u &&
                          (foreverviewer::VehicleLightFromMapAtlasSize >> 7u) == 1u,
                  "LightFromMap must retain the entire 128-to-1 atlas chain");
}

} // namespace

int main() {
    return TestLightFromMapRequiresSelectedShaderSource() &&
                    TestNativeScaleTransPacking() && TestDayShaderChannelEquations() &&
                    TestNativeLightFromMapRasterOffset() &&
                    TestNativeLightFromMapVisualToWhite() &&
                    TestNativeVehicleShaderSunDirection() &&
                    TestNativeForcedMipRounding() &&
                    TestNativeSamplerMipClamp() &&
                    TestLightFromMapUsesCompleteTargetSolidBox() &&
                    TestVehicleRearRunningLightMood()
            ? 0 : 1;
}
