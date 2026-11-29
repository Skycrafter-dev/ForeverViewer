#include "app/viewer/native_colors_tile.h"
#include "app/viewer/scene_adapter_time.h"
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>

namespace {

std::uint32_t Bits(float value) {
    std::uint32_t bits = 0u;
    std::memcpy(&bits, &value, sizeof(bits));
    return bits;
}

void Check(bool condition, const char *message) {
    if (!condition) throw std::runtime_error(message);
}

void TestCoordinates() {
    using foreverviewer::NativeColorsTileUv;
    const std::array<float, 2> scales{{0.0f, 0.0f}};
    const std::array<float, 2> divisors{{19.0f, 34.0f}};
    for (const float time : {0.0f, 2.6f, 19.0f, 34.0f, 57.25f}) {
        const auto origin = NativeColorsTileUv({{0.0f, 0.0f}}, scales, divisors, time);
        for (const auto position : {std::array<float, 2>{{624.5379f, 510.5845f}},
                                   std::array<float, 2>{{-10000.0f, 4500.0f}}}) {
            const auto moved = NativeColorsTileUv(position, scales, divisors, time);
            Check(Bits(origin[0]) == Bits(moved[0]) &&
                          Bits(origin[1]) == Bits(moved[1]),
                  "zero archived scale must remove camera-position dependence");
        }
        Check(origin[0] == time * (1.0f / 19.0f) &&
                      origin[1] == time * (1.0f / 34.0f),
              "separate archived time divisors were not applied");
    }
    const auto authored = NativeColorsTileUv(
            {{8.0f, -12.0f}}, {{0.25f, -0.5f}}, {{4.0f, 8.0f}}, 2.0f);
    Check(authored[0] == 2.5f && authored[1] == 6.25f,
          "spatial scaling must precede temporal addition independently per axis");
    const auto nativeDefaults = NativeColorsTileUv(
            {{200.0f, -400.0f}}, {{0.01f, 0.01f}}, {{30.0f, 30.0f}}, 0.0f);
    Check(nativeDefaults[0] == 2.0f && nativeDefaults[1] == -4.0f,
          "constructor scale must not collapse to a unit spatial multiplier");
    const auto reciprocal = NativeColorsTileUv(
            {{0.0f, 0.0f}}, scales, {{19.0f, 34.0f}}, 2.6f);
    Check(Bits(reciprocal[0]) == 0x3e0c2056u &&
                  Bits(reciprocal[1]) == 0x3d9c9c9cu,
          "native reciprocal-then-product binary32 intermediates changed");
    const auto reciprocalBoundary = NativeColorsTileUv(
            {{0.0f, 0.0f}}, scales, divisors, 0.3f);
    Check(Bits(reciprocalBoundary[0]) == 0x3c8158eeu &&
                  Bits(0.3f / 19.0f) == 0x3c8158edu,
          "native reciprocal was folded into a direct division");
}

void TestSceneAdapterClock() {
    using foreverviewer::LocalSceneAdapterTimeMs;
    using foreverviewer::NativeSceneAdapterTimeSeconds;
    using foreverviewer::ResolveLocalSceneAdapterTimeMs;
    constexpr std::uint32_t PrestartMs = 2600u;
    constexpr std::uint32_t Maximum =
            std::numeric_limits<std::uint32_t>::max();

    Check(LocalSceneAdapterTimeMs(-2601, PrestartMs) == 0u &&
                  LocalSceneAdapterTimeMs(-2600, PrestartMs) == 0u &&
                  LocalSceneAdapterTimeMs(-2599, PrestartMs) == 1u &&
                  LocalSceneAdapterTimeMs(0, PrestartMs) == PrestartMs,
          "local scene adapter countdown clamp changed");
    Check(LocalSceneAdapterTimeMs(
                  static_cast<std::int64_t>(Maximum) - PrestartMs - 1,
                  PrestartMs) == Maximum - 1 &&
                  LocalSceneAdapterTimeMs(
                          static_cast<std::int64_t>(Maximum) - PrestartMs,
                          PrestartMs) == Maximum &&
                  LocalSceneAdapterTimeMs(
                          static_cast<std::int64_t>(Maximum) - PrestartMs + 1,
                          PrestartMs) == Maximum,
          "local scene adapter upper saturation changed");

    const std::uint32_t fallback = ResolveLocalSceneAdapterTimeMs(
            std::nullopt, 17, PrestartMs);
    const std::uint32_t explicitFrame = ResolveLocalSceneAdapterTimeMs(
            2616u, 17, PrestartMs);
    Check(fallback == 2617u && explicitFrame == 2616u,
          "explicit off-grid presentation adapter did not override fallback");
    Check(ResolveLocalSceneAdapterTimeMs(2616u, -2600, PrestartMs) == 2616u &&
                  ResolveLocalSceneAdapterTimeMs(2616u, 100000, 0u) == 2616u,
          "explicit presentation adapter became coupled to fallback clock state");

    Check(Bits(NativeSceneAdapterTimeSeconds(2600u)) == 0x40266666u,
          "native binary64 millisecond conversion changed at race start");
    Check(Bits(NativeSceneAdapterTimeSeconds(Maximum)) == 0x4a83126fu,
          "native binary64 millisecond conversion changed at uint32 maximum");
    Check(Bits(NativeSceneAdapterTimeSeconds(3469475705u)) == 0x4a53c28eu &&
                  Bits(static_cast<float>(3469475705.0 / 1000.0)) == 0x4a53c28fu,
          "native unsigned correction must round before dividing milliseconds");
    Check(Bits(NativeSceneAdapterTimeSeconds(2600u)) !=
                  Bits(static_cast<float>(2600u) * 0.001f),
          "native millisecond conversion collapsed to binary32 multiplication");
}

void TestBindings(const std::string &source) {
    Check(source.find("ResolveLocalSceneAdapterTimeMs(\n"
                      "            presentationAdapterTimeMs_, state.racePresentationTimeMs,\n"
                      "            scenePrestartDurationMs_)") != std::string::npos &&
                  source.find("const float colorsTime = NativeSceneAdapterTimeSeconds("
                              "presentationAdapterTimeMs);") != std::string::npos,
          "Colors must use integer presentation current, not material cache or physics time");
    Check(source.find("colorsTileSpatialScale_ = colors.cameraVerticalInput;") !=
                  std::string::npos &&
                  source.find("colorsTileWeightRange_ = colors.tileWeightRange;") !=
                          std::string::npos,
          "decoded legacy fields must reach the two native UV inputs");
    const auto begin = source.find("const auto tileUv = NativeColorsTileUv(");
    const auto end = source.find("FilterWrappedPixel(", begin);
    Check(begin != std::string::npos && end != std::string::npos,
          "production tile lookup no longer uses native coordinates");
    const auto binding = source.substr(begin, end - begin);
    Check(binding.find("colorsTileSpatialScale_, colorsTileWeightRange_, colorsTime") !=
                  std::string::npos && binding.find("tileUv[0]") != std::string::npos &&
                  binding.find("tileUv[1]") != std::string::npos,
          "production sampling bypasses an archived coordinate input");
}

}  // namespace

int main(int argc, char **argv) {
    try {
        Check(argc == 2, "renderer source path required");
        std::ifstream input(argv[1]);
        Check(static_cast<bool>(input), "renderer source unreadable");
        const std::string source((std::istreambuf_iterator<char>(input)), {});
        TestCoordinates();
        TestSceneAdapterClock();
        TestBindings(source);
        std::cout << "Native Colors tile coordinate and production binding tests passed\n";
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
