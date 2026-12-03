#pragma once

// The SceneFx Colors effect's shader values: its grayscale, hue, saturation,
// brightness and contrast parameters as the color matrix and terms the
// Colors program applies.

#include <array>

namespace foreverviewer {

struct ColorsShaderValues {
    std::array<float, 12> linearRows{{
            1.0f, 0.0f, 0.0f, 0.0f,
            0.0f, 1.0f, 0.0f, 0.0f,
            0.0f, 0.0f, 1.0f, 0.0f}};
    std::array<float, 3> contrast{{1.0f, 1.0f, 1.0f}};
};

std::array<float, 9> MultiplyColorMatrices(
        const std::array<float, 9> &left,
        const std::array<float, 9> &right);
ColorsShaderValues ComputeColorsShaderValues(
        const std::array<float, 12> &parameter);

}  // namespace foreverviewer
