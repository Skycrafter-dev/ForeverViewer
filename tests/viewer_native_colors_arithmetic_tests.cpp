#include "app/viewer/native_colors_arithmetic.h"
#include <array>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <stdexcept>

namespace {

std::uint32_t Bits(float value) {
    std::uint32_t bits = 0u;
    std::memcpy(&bits, &value, sizeof(bits));
    return bits;
}

float FromBits(std::uint32_t bits) {
    float value = 0.0f;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

void Check(bool condition, const char *message) {
    if (!condition) throw std::runtime_error(message);
}

void CheckRows(
        const std::array<float, 9> &rows,
        const std::array<std::uint32_t, 9> &expected,
        const char *message) {
    for (std::size_t index = 0u; index < rows.size(); ++index) {
        Check(Bits(rows[index]) == expected[index], message);
    }
}

void TestChannelMapping() {
    using foreverviewer::NativeColorsByteToUnit;
    using foreverviewer::NativeColorsMapChannel;

    Check(Bits(NativeColorsByteToUnit(0u)) == 0x00000000u &&
                  Bits(NativeColorsByteToUnit(255u)) == 0x3f800000u,
          "native byte normalization endpoints changed");
    Check(Bits(NativeColorsByteToUnit(97u)) == 0x3ec2c2c4u &&
                  Bits(NativeColorsByteToUnit(111u)) == 0x3ededee0u &&
                  Bits(NativeColorsByteToUnit(242u)) == 0x3f72f2f4u,
          "native promoted-reciprocal normalization changed");
    Check(Bits(NativeColorsByteToUnit(97u)) !=
                  Bits(static_cast<float>(97u) / 255.0f),
          "native byte normalization collapsed to binary32 division");

    const std::array<float, 2> range{{-2.0f, -0.9f}};
    Check(Bits(NativeColorsMapChannel(range, 29u)) == 0xbfeffccau,
          "native 24-bit range mapping changed");
    const float nativeUnit = NativeColorsByteToUnit(29u);
    const float extendedUntilStore = static_cast<float>(
            (static_cast<double>(range[1]) - static_cast<double>(range[0])) *
                            static_cast<double>(nativeUnit) +
                    static_cast<double>(range[0]));
    Check(Bits(extendedUntilStore) == 0xbfeffcc9u,
          "range fixture no longer distinguishes native precision control");
}

void TestNegativeSaturation() {
    using foreverviewer::NativeColorsNegativeSaturationRows;

    CheckRows(
            NativeColorsNegativeSaturationRows(-0.5f),
            {{0x3f2aaaaau, 0x3e2aaaabu, 0x3e2aaaabu,
              0x3e2aaaabu, 0x3f2aaaaau, 0x3e2aaaabu,
              0x3e2aaaabu, 0x3e2aaaabu, 0x3f2aaaaau}},
            "native half-saturation rows changed");
    CheckRows(
            NativeColorsNegativeSaturationRows(-0.1f),
            {{0x3f6eeef0u, 0x3d088889u, 0x3d088889u,
              0x3d088889u, 0x3f6eeef0u, 0x3d088889u,
              0x3d088889u, 0x3d088889u, 0x3f6eeef0u}},
            "native decimal saturation rows changed");
    CheckRows(
            NativeColorsNegativeSaturationRows(-0.0625f),
            {{0x3f755554u, 0x3caaaab0u, 0x3caaaab0u,
              0x3caaaab0u, 0x3f755554u, 0x3caaaab0u,
              0x3caaaab1u, 0x3caaaab1u, 0x3f755556u}},
            "native stored-intermediate normalization changed");
    CheckRows(
            NativeColorsNegativeSaturationRows(-1.0f),
            {{0x3eaaaaabu, 0x3eaaaaabu, 0x3eaaaaabu,
              0x3eaaaaabu, 0x3eaaaaabu, 0x3eaaaaabu,
              0x3eaaaaabu, 0x3eaaaaabu, 0x3eaaaaabu}},
            "native full desaturation rows changed");
    CheckRows(
            NativeColorsNegativeSaturationRows(0.0f),
            {{0x3f800000u, 0x00000000u, 0x00000000u,
              0x00000000u, 0x3f800000u, 0x00000000u,
              0x00000000u, 0x00000000u, 0x3f800000u}},
            "native zero-saturation identity changed");

    CheckRows(
            NativeColorsNegativeSaturationRows(FromBits(0xbd92f95eu)),
            {{0x3f73c08cu, 0x3cc3f730u, 0x3cc3f730u,
              0x3cc3f730u, 0x3f73c08cu, 0x3cc3f730u,
              0x3cc3f732u, 0x3cc3f732u, 0x3f73c08eu}},
            "captured negative-saturation rows changed");

    const auto nativeHalf = NativeColorsNegativeSaturationRows(-0.5f);
    const float directTwoThirds = 2.0f / 3.0f;
    Check(Bits(nativeHalf[0]) == 0x3f2aaaaau &&
                  Bits(directTwoThirds) == 0x3f2aaaabu,
          "negative saturation diagonal lost its proven lower operand");
}

}  // namespace

int main() {
    try {
        TestChannelMapping();
        TestNegativeSaturation();
        std::cout << "Native Colors arithmetic tests passed\n";
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
