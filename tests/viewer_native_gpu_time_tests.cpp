#include "app/viewer/scene_adapter_time.h"
#include <array>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>

namespace {

std::uint32_t Bits(float value) {
    std::uint32_t result;
    std::memcpy(&result, &value, sizeof(result));
    return result;
}

void Check(bool condition, const char *message) {
    if (!condition) throw std::runtime_error(message);
}

void TestConversion() {
    using foreverviewer::NativeGpuTimeSeconds;
    constexpr std::array<std::array<std::uint32_t, 2>, 10> Native{{
            {{0u, 0x00000000u}}, {{1u, 0x3a83126fu}},
            {{5u, 0x3ba3d70bu}}, {{2600u, 0x40266667u}},
            {{16777217u, 0x46831270u}}, {{1400075121u, 0x49aae859u}},
            {{2147483647u, 0x4a03126fu}},
            {{2147483648u, 0x4a03126fu}}, {{2147483776u, 0x4a03126fu}},
            {{4294967295u, 0x4a83126fu}},
    }};
    for (const auto &row : Native) {
        Check(Bits(NativeGpuTimeSeconds(row[0])) == row[1],
              "GPU time differs from the original PC24 producer");
    }
    Check(Bits(NativeGpuTimeSeconds(2600u)) !=
                  Bits(foreverviewer::NativeSceneAdapterTimeSeconds(2600u)),
          "GPU time must not reuse the Colors division conversion");
    Check(Bits(NativeGpuTimeSeconds(16777217u)) !=
                  Bits(static_cast<float>(16777217u) * 0.001f),
          "signed-positive milliseconds must not round before the multiply");
}

void TestAdapterClock() {
    const auto explicitAdapter = foreverviewer::ResolveLocalSceneAdapterTimeMs(
            2616u, 100000, 0u);
    const auto sceneAdapter = foreverviewer::ResolveLocalSceneAdapterTimeMs(
            std::nullopt, 0, 2600u);
    Check(explicitAdapter == 2616u && sceneAdapter == 2600u,
          "presentation override and countdown origin must remain independent");
}

}  // namespace

int main() {
    try {
        TestConversion();
        TestAdapterClock();
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    return 0;
}
