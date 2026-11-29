#pragma once

#include "engine/rendering/native_shader_transform.h"

#include <cmath>
#include <glm/glm.hpp>

namespace foreverviewer {

inline glm::mat3 NativeWorldSpecularLightRotation(
        const glm::vec3 &directionToLight) {
    // CMotionManagerWeathers uses SetDOV(..., 0), unlike the shadow camera's
    // stable-axis variant. Preserve SetDOVandUpV's normalization order.
    constexpr float threshold = 9.99999944e-11f;
    glm::vec3 forward = -directionToLight;
    glm::vec3 up(0.0f, 1.0f, 0.0f);
    glm::vec3 side = glm::cross(up, forward);
    const auto sideSquared = [](const glm::vec3 &v) {
        return (v.y * v.y + v.x * v.x) + v.z * v.z;
    };
    if (sideSquared(side) < threshold) {
        up = glm::vec3(1.0f, 0.0f, 0.0f);
        side = glm::cross(up, forward);
    }
    const float sideLengthSquared = sideSquared(side);
    if (sideLengthSquared > threshold)
        side *= 1.0f / std::sqrt(sideLengthSquared);
    const float forwardLengthSquared =
            (forward.x * forward.x + forward.y * forward.y) +
            forward.z * forward.z;
    if (forwardLengthSquared > threshold)
        forward *= 1.0f / std::sqrt(forwardLengthSquared);
    return glm::mat3(side, glm::cross(forward, side), forward);
}

struct NativeWorldSpecularContext {
    glm::vec3 eyeInVisual;
    glm::mat3 visualToLight;
    glm::vec3 lightDirectionInVisual;
};

// The part of the context that depends only on the visual's pose and the
// light, which callers may keep while both hold still.
struct NativeWorldSpecularFrame {
    NativeVisualTransform::Pose inverse{};
    glm::mat3 visualToLight{1.0f};
    glm::vec3 lightDirectionInVisual{0.0f};
};

inline NativeWorldSpecularFrame MakeNativeWorldSpecularFrame(
        const glm::mat4 &model, const glm::mat3 &lightRotation) {
    NativeWorldSpecularFrame result;
    NativeVisualTransform::Pose world{}, light{};
    for (int row = 0; row < 3; ++row) {
        world[9 + row] = model[3][row];
        for (int column = 0; column < 3; ++column) {
            world[row * 3 + column] = model[column][row];
            light[row * 3 + column] = lightRotation[column][row];
        }
    }
    result.inverse = NativeShaderTransform::Inverse(world);
    const auto direction = NativeShaderTransform::Normalize(NativeShaderTransform::Transform(
            result.inverse, {light[2], light[5], light[8]}, false));
    const auto projection = NativeShaderTransform::LightProjection(world, light);
    for (int row = 0; row < 3; ++row) {
        result.lightDirectionInVisual[row] = direction[row];
        for (int column = 0; column < 3; ++column)
            result.visualToLight[column][row] = projection[row * 3 + column];
    }
    return result;
}

inline glm::vec3 NativeWorldSpecularEye(const NativeWorldSpecularFrame &frame,
                                        const glm::vec3 &eye) {
    const auto localEye = NativeShaderTransform::Transform(frame.inverse, {eye.x, eye.y, eye.z}, true);
    return {localEye[0], localEye[1], localEye[2]};
}

inline NativeWorldSpecularContext MakeNativeWorldSpecularContext(
        const glm::mat4 &model, const glm::vec3 &eye,
        const glm::mat3 &lightRotation) {
    const NativeWorldSpecularFrame frame = MakeNativeWorldSpecularFrame(model, lightRotation);
    return {NativeWorldSpecularEye(frame, eye), frame.visualToLight,
            frame.lightDirectionInVisual};
}

} // namespace foreverviewer
