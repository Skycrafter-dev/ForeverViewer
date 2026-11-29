#pragma once

#include <array>
#include <cstddef>

namespace foreverviewer {

// Captured Stadium Grass PC3 cF4-cF9 and cF12-cF13 projection rows.
constexpr std::array<float, 32u> NativeStadiumGrassUvRows{{
        0.200000003f, 0.0f, 0.0f, -129.0f,
        0.0f, 0.0f, 0.200000003f, -139.0f,
        -0.200000003f, 0.0f, -1.7484556e-08f, 129.472015f,
        1.7484556e-08f, 0.0f, -0.200000003f, 139.729172f,
        0.00999999978f, 0.0f, 0.0f, -5.5f,
        0.0f, 0.0f, -0.00999999978f, 7.0f,
        0.00195299997f, 0.0f, 0.0f, -1.0f,
        0.0f, 0.0f, -0.00195299997f, 2.0f,
}};

struct StadiumGrassUv {
    float u = 0.0f;
    float v = 0.0f;
};

constexpr StadiumGrassUv NativeStadiumGrassUv(
        std::size_t layer, float worldX, float worldY, float worldZ) {
    const std::size_t row = layer * 8u;
    return {
            worldX * NativeStadiumGrassUvRows[row] +
                    worldY * NativeStadiumGrassUvRows[row + 1u] +
                    worldZ * NativeStadiumGrassUvRows[row + 2u] +
                    NativeStadiumGrassUvRows[row + 3u],
            worldX * NativeStadiumGrassUvRows[row + 4u] +
                    worldY * NativeStadiumGrassUvRows[row + 5u] +
                    worldZ * NativeStadiumGrassUvRows[row + 6u] +
                    NativeStadiumGrassUvRows[row + 7u]};
}

// The native vertex shader emits this generated-light coordinate. Packed-AD
// Grass TOcc samples it directly; RGB atlas sampling also accounts for the
// DDS row conversion, separately from this native coordinate calculation.
constexpr StadiumGrassUv NativeStadiumGrassTOccPreLightUv(
        StadiumGrassUv authoredUv,
        const std::array<float, 4u> &scaleOffset) {
    return {
            authoredUv.u * scaleOffset[0] + scaleOffset[2],
            authoredUv.v * scaleOffset[1] + scaleOffset[3]};
}

} // namespace foreverviewer
