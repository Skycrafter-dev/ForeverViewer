#pragma once

#include "engine/core/gm_types.h"
#include "engine/core/native_float.h"

namespace foreverviewer {

inline float NativeVehicleParticleBirthAngle(float mean, float spread, float unit) {
    const double range = NativeFloat::Add(spread, spread);
    const double offset = NativeFloat::Add(NativeFloat::Multiply(range, unit), -spread);
    const double degrees = NativeFloat::Add(offset, mean);
    return static_cast<float>(NativeFloat::Divide(
            NativeFloat::Multiply(degrees, 3.1415927410125732421875), 180.0));
}

inline GmMat3 NativeVehicleParticleBirthRotation(float x, float y, float z) {
    // PartBirthParamsInit: RotateX, RotateY, then LeftMult(RotateZ).
    GmMat3 rotation, aroundZ;
    rotation.SetIdentity();
    rotation.RotateX(x);
    rotation.RotateY(y);
    aroundZ.SetIdentity();
    aroundZ.RotateZ(z);
    rotation.LeftMult(aroundZ);
    return rotation;
}

}  // namespace foreverviewer
