#include "app/viewer/stadium_grass_mapping.h"

#include <cmath>
#include <cstdio>

namespace {

bool Near(float actual, float expected, const char *message) {
    if (std::fabs(actual - expected) <= 2.0e-5f) return true;
    std::fprintf(stderr, "%s: got %.9g, expected %.9g\n",
                 message, actual, expected);
    return false;
}

} // namespace

int main() {
    constexpr auto blend1 =
            foreverviewer::NativeStadiumGrassUv(0u, 768.0f, 9.0f, 768.0f);
    constexpr auto blend2 =
            foreverviewer::NativeStadiumGrassUv(1u, 768.0f, 9.0f, 768.0f);
    constexpr auto mask =
            foreverviewer::NativeStadiumGrassUv(2u, 768.0f, 9.0f, 768.0f);
    constexpr auto stripe =
            foreverviewer::NativeStadiumGrassUv(3u, 768.0f, 9.0f, 768.0f);
    // Captured VS_406d484 cF14-cF15 span the complete 6x10 Warp rectangle;
    // the mesh's authored TEXCOORD1 already selects within that rectangle.
    constexpr auto warpPreLight =
            foreverviewer::NativeStadiumGrassTOccPreLightUv(
                    {0.591876f, 0.0257082f},
                    {0.125976562f, 0.211914062f,
                     0.000488281f, 0.000488281f});
    return Near(blend1.u, 24.6000061f,
                "captured blend-one U changed") &&
           Near(blend1.v, 14.6000061f,
                "captured blend-one V changed") &&
           Near(blend2.u, -24.1280193f,
                "captured blend-two U changed") &&
           Near(blend2.v, -13.870821f,
                "captured blend-two V changed") &&
           Near(mask.u, 2.17999983f, "captured mask U changed") &&
           Near(mask.v, -0.67999983f, "captured mask V changed") &&
           Near(stripe.u, 0.499903977f,
                "captured stripe center U changed") &&
           Near(stripe.v, 0.500096023f,
                "captured stripe center V changed") &&
           Near(warpPreLight.u, 0.0750507861f,
                "captured Warp prelight U changed") &&
           Near(warpPreLight.v, 0.00593621004f,
                "Grass TOcc prelight V was complemented") &&
           foreverviewer::NativeStadiumGrassUvRows[10] < 0.0f &&
           foreverviewer::NativeStadiumGrassUvRows[12] > 0.0f
            ? 0 : 1;
}
