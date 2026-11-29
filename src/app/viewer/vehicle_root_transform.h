#ifndef FOREVERVIEWER_VEHICLE_ROOT_TRANSFORM_H
#define FOREVERVIEWER_VEHICLE_ROOT_TRANSFORM_H

#include <glm/glm.hpp>

namespace foreverviewer {

inline glm::mat4 NativeVehicleRootTransform(
        float rotationW, float rotationX, float rotationY, float rotationZ,
        float positionX, float positionY, float positionZ) {
    // GmMat3::Set(GmQuat) computes doubled terms first and subtracts the
    // diagonal products sequentially. Preserve that binary32 ordering rather
    // than using glm::mat4_cast, whose algebraically equivalent grouping
    // differs by an ULP for packed replay quaternions.
    const float twoX = rotationX * 2.0f;
    const float twoY = rotationY * 2.0f;
    const float twoZ = rotationZ * 2.0f;
    const float xw2 = rotationW * twoX;
    const float yw2 = rotationW * twoY;
    const float zw2 = rotationW * twoZ;
    const float xx2 = rotationX * twoX;
    const float xy2 = rotationX * twoY;
    const float xz2 = rotationX * twoZ;
    const float yy2 = rotationY * twoY;
    const float yz2 = rotationY * twoZ;
    const float zz2 = rotationZ * twoZ;

    glm::mat4 result(1.0f);
    result[0] = glm::vec4(
            (1.0f - yy2) - zz2, xy2 + zw2, xz2 - yw2, 0.0f);
    result[1] = glm::vec4(
            xy2 - zw2, (1.0f - xx2) - zz2, yz2 + xw2, 0.0f);
    result[2] = glm::vec4(
            xz2 + yw2, yz2 - xw2, (1.0f - xx2) - yy2, 0.0f);
    result[3] = glm::vec4(positionX, positionY, positionZ, 1.0f);
    return result;
}

}  // namespace foreverviewer

#endif
