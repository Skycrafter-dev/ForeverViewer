#include "app/viewer/post/colors_effect.h"

#include "app/viewer/native_colors_arithmetic.h"

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace foreverviewer {

std::array<float, 9> MultiplyColorMatrices(
        const std::array<float, 9> &left,
        const std::array<float, 9> &right) {
    std::array<float, 9> result{};
    for (std::size_t row = 0u; row < 3u; ++row) {
        for (std::size_t column = 0u; column < 3u; ++column) {
            for (std::size_t inner = 0u; inner < 3u; ++inner) {
                result[row * 3u + column] +=
                        left[row * 3u + inner] *
                        right[inner * 3u + column];
            }
        }
    }
    return result;
}

ColorsShaderValues ComputeColorsShaderValues(
        const std::array<float, 12> &parameter) {
    const float grayscale = parameter[0];
    const float hue = parameter[1];
    const float saturation = parameter[2];
    const float balance = parameter[3];
    const float contrast = parameter[4];
    const float translationWeight = parameter[11];

    const glm::vec3 axis = glm::normalize(glm::vec3(1.0f));
    const glm::mat3 hueMatrix = glm::mat3_cast(glm::angleAxis(
            hue * glm::two_pi<float>(), axis));
    std::array<float, 9> hueRows{};
    for (std::size_t row = 0u; row < 3u; ++row) {
        for (std::size_t column = 0u; column < 3u; ++column) {
            hueRows[row * 3u + column] = hueMatrix[column][row];
        }
    }

    std::array<float, 9> saturationRows{};
    if (saturation > 0.0f) {
        const float diagonal = 1.0f + 2.0f * saturation;
        for (std::size_t row = 0u; row < 3u; ++row) {
            for (std::size_t column = 0u; column < 3u; ++column) {
                saturationRows[row * 3u + column] =
                        row == column ? diagonal : -saturation;
            }
        }
    } else {
        saturationRows = NativeColorsNegativeSaturationRows(saturation);
    }
    const std::array<float, 9> transform =
            MultiplyColorMatrices(hueRows, saturationRows);

    const float balanceScale = (1.0f - translationWeight) *
            (balance >= 0.0f ? 1.0f - balance : 1.0f + balance);
    const float balanceOffset = balance >= 0.0f ? balance : 0.0f;
    ColorsShaderValues values;
    for (std::size_t row = 0u; row < 3u; ++row) {
        const float rowScale = (parameter[5u + row] - 1.0f) + 1.0f;
        float sum = 0.0f;
        for (std::size_t column = 0u; column < 3u; ++column) {
            const float coefficient =
                    transform[row * 3u + column] *
                    rowScale * balanceScale;
            values.linearRows[row * 4u + column] = coefficient;
            sum += coefficient;
        }
        values.linearRows[row * 4u + 3u] =
                parameter[8u + row] * translationWeight + balanceOffset;
        if (grayscale != 0.0f) {
            const float grayscaleWeight = grayscale;
            const float retained = 1.0f - 2.0f * grayscaleWeight;
            for (std::size_t column = 0u; column < 3u; ++column) {
                values.linearRows[row * 4u + column] *= retained;
            }
            values.linearRows[row * 4u + 3u] +=
                    grayscaleWeight * sum;
        }
    }
    const float power = contrast < 0.0f
            ? 1.0f + contrast
            : (contrast == 1.0f ? 127.0f : 1.0f / (1.0f - contrast));
    values.contrast = {{power, power, power}};
    return values;
}

}  // namespace foreverviewer
