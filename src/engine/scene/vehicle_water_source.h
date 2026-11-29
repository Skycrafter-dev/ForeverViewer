#pragma once

#include "engine/core/gm_types.h"

// VisualUpdateAsync reads CPlugSolid+50h, the physical COM, not a tree box.
inline GmVec3 VehicleWaterSourceOrigin(const GmVec3 &localCenterOfMass,
        const GmIso4 &asyncLocation, float surfaceHeight) {
    GmVec3 origin;
    origin.SetMult(localCenterOfMass, asyncLocation);
    origin.y = surfaceHeight + 0.1f;
    return origin;
}
