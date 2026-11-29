#pragma once

#include "engine/core/gm_types.h"
#include "forevervalidator/experimental/physics_sandbox_types.h"
#include "app/viewer/renderer_shared.h"

#include <cmath>
#include <cstdint>
#include <glm/glm.hpp>

// CFuncTree transforms on the CFuncPlug clock. The function's value is
// t = frac(time / period + phase); CFuncTreeRotate::Update (005962b0) sets
// the tree's rotation to the quaternion of lerp(angleStart, angleEnd, t)
// about the normalized axis, CFuncTreeTranslate::Update (0059a990) its
// translation to lerp(from, to, t) after an optional triangle (flag 1) and
// cosine ease (flag 2).
inline glm::mat4 NativeFuncTreeDelta(
        const forevervalidator::experimental::PhysicsSandboxRenderInstance::FuncTreeAnimation &func,
        std::uint32_t timeMs) {
    if (!(func.period > 0.0f)) return glm::mat4(1.0f);
    const double cycles = static_cast<double>(timeMs) / (1000.0 * func.period) + func.phase;
    float t = static_cast<float>(cycles - std::floor(cycles));
    forevervalidator::experimental::PhysicsSandboxTransform local = func.restLocalTransform;
    if (func.rotate) {
        float axisLength = std::sqrt(func.axis.x * func.axis.x + func.axis.y * func.axis.y +
                                     func.axis.z * func.axis.z);
        if (!(axisLength > 0.0f)) return glm::mat4(1.0f);
        const float half = (func.angleStart + (func.angleEnd - func.angleStart) * t) * 0.5f;
        const float s = std::sin(half) / axisLength;
        GmQuat quaternion{std::cos(half), func.axis.x * s, func.axis.y * s, func.axis.z * s};
        GmMat3 rotation;
        rotation.Set(quaternion);
        local.basisX = {rotation.basisX.x, rotation.basisX.y, rotation.basisX.z};
        local.basisY = {rotation.basisY.x, rotation.basisY.y, rotation.basisY.z};
        local.basisZ = {rotation.basisZ.x, rotation.basisZ.y, rotation.basisZ.z};
    } else {
        if ((func.translateFlags & 1u) != 0u) t = 1.0f - std::fabs((t + t) - 1.0f);
        if ((func.translateFlags & 2u) != 0u) t = 0.5f - std::cos(t * 3.14159265f) * 0.5f;
        const float u = 1.0f - t;
        local.translation = {u * func.translateFrom.x + t * func.translateTo.x,
                             u * func.translateFrom.y + t * func.translateTo.y,
                             u * func.translateFrom.z + t * func.translateTo.z};
    }
    const glm::mat4 parent = foreverviewer::ToMatrix(func.parentTransform);
    return parent * foreverviewer::ToMatrix(local) * glm::inverse(foreverviewer::ToMatrix(func.restLocalTransform)) * glm::inverse(parent);
}
