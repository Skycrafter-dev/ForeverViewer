#pragma once

#include <array>
#include <cstdint>

namespace foreverviewer {

inline float NativeColorsByteToUnit(std::uint8_t channel) {
    // ComputeParamFromInputs multiplies an integer-loaded byte by the
    // binary64 promotion of the already-rounded binary32 reciprocal.
    constexpr float Reciprocal255 = 0x1.010102p-8f;
    return static_cast<float>(
            static_cast<double>(channel) * static_cast<double>(Reciprocal255));
}

inline float NativeColorsMapChannel(
        const std::array<float, 2> &range,
        std::uint8_t channel) {
    const float unit = NativeColorsByteToUnit(channel);
    // Native globally selects 24-bit x87 precision. Preserve the rounding at
    // each arithmetic instruction rather than evaluating a fused expression.
    const float span = static_cast<float>(
            static_cast<double>(range[1]) - static_cast<double>(range[0]));
    const float scaled = static_cast<float>(
            static_cast<double>(span) * static_cast<double>(unit));
    return static_cast<float>(
            static_cast<double>(scaled) + static_cast<double>(range[0]));
}

inline std::array<float, 9> NativeColorsNegativeSaturationRows(
        float saturation) {
    // These are the exact binary32 operands promoted by native's x87 path.
    // The diagonal value is one ULP below binary32(2 / 3).
    constexpr float OneThird = 0x1.555556p-2f;
    constexpr float TwoThird = 0x1.555554p-1f;

    const float retained = static_cast<float>(
            static_cast<double>(saturation) + 1.0);
    const float diagonalProduct = static_cast<float>(
            static_cast<double>(retained) * static_cast<double>(TwoThird));
    const float diagonal = static_cast<float>(
            static_cast<double>(diagonalProduct) +
            static_cast<double>(OneThird));
    const float offDiagonalProduct = static_cast<float>(
            static_cast<double>(retained) * -static_cast<double>(OneThird));
    const float offDiagonal = static_cast<float>(
            static_cast<double>(offDiagonalProduct) +
            static_cast<double>(OneThird));

    std::array<float, 9> result{{
            diagonal, offDiagonal, offDiagonal,
            offDiagonal, diagonal, offDiagonal,
            offDiagonal, offDiagonal, diagonal}};
    for (std::size_t row = 0u; row < 3u; ++row) {
        const std::size_t offset = row * 3u;
        const float firstSum = static_cast<float>(
                static_cast<double>(result[offset]) +
                static_cast<double>(result[offset + 1u]));
        const float sum = static_cast<float>(
                static_cast<double>(firstSum) +
                static_cast<double>(result[offset + 2u]));
        const float reciprocal = static_cast<float>(
                1.0 / static_cast<double>(sum));
        for (std::size_t column = 0u; column < 3u; ++column) {
            result[offset + column] = static_cast<float>(
                    static_cast<double>(result[offset + column]) *
                    static_cast<double>(reciprocal));
        }
    }
    return result;
}

}  // namespace foreverviewer
