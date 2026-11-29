#pragma once

#include "engine/core/gm_types.h"

namespace forevervalidator::simulation {

inline GmMat3 BuildReplayWheelVisualRotation(
        const GmMat3 &surfaceRotation, float visualSteerAngle) {
    GmMat3 result = surfaceRotation;
    result.RotateY(visualSteerAngle);
    return result;
}

}  // namespace forevervalidator::simulation
