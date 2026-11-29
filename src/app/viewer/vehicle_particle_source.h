#pragma once

#include <forevervalidator/experimental/physics_sandbox_types.h>
#include "engine/core/gm_types.h"

namespace foreverviewer {

inline GmIso4 VehicleParticleCorpusTransform(
        const forevervalidator::experimental::PhysicsSandboxCarState &car) {
    GmIso4 result;
    if (car.corpusRotation) {
        const auto &r = *car.corpusRotation;
        result.rotation.basisX = {r[0], r[1], r[2]};
        result.rotation.basisY = {r[3], r[4], r[5]};
        result.rotation.basisZ = {r[6], r[7], r[8]};
    } else result.rotation.Set(GmQuat{car.rotationW, car.rotationX, car.rotationY, car.rotationZ});
    result.translation = {car.position.x, car.position.y, car.position.z};
    return result;
}

inline void RetainVehicleParticleCorpusRotation(
        forevervalidator::experimental::PhysicsSandboxCarState &car,
        const GmMat3 &r) {
    car.corpusRotation = std::array<float, 9>{
            r.basisX.x, r.basisX.y, r.basisX.z,
            r.basisY.x, r.basisY.y, r.basisY.z,
            r.basisZ.x, r.basisZ.y, r.basisZ.z};
}

inline GmVec3 NativeVehicleParticleWheelEmitterPosition(
        const forevervalidator::experimental::PhysicsSandboxCarState &car,
        const forevervalidator::Vector3 &contact,
        const std::array<float, 3> &offset, bool usesOwner) {
    // VisualUpdateAsync adds the contact to the local SEmitParams frame;
    // EmitterGetEmitParamsAsync then multiplies that frame exactly once.
    GmVec3 result{contact.x + offset[0], contact.y + offset[1], contact.z + offset[2]};
    if (usesOwner) result.Mult(VehicleParticleCorpusTransform(car));
    return result;
}

} // namespace foreverviewer
