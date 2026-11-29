#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace forevervalidator::config {

struct CloudHeightPoint {
    float distance = 0.0f;
    float height = 0.0f;
};

struct CloudFunction {
    bool centered = false;
    float centerX = 0.0f;
    float centerZ = 0.0f;
    float baseHeight = 1000.0f;
    float farHeight = 1000.0f;
    float speed = 97.192001f;
    std::vector<CloudHeightPoint> heightPoints;
};

bool DecodeCloudFunctionGbx(
        const std::uint8_t *bytes, std::size_t byteCount, CloudFunction *out);

float CloudFunctionHeight(
        const CloudFunction &function, float x, float z, float cameraFarDistance);

} // namespace forevervalidator::config
