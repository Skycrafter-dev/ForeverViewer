#include "app/viewer/native_cloud_light_occ.h"
#include "engine/rendering/native_sprite_geometry.h"
#include "engine/rendering/native_visual_transform.h"
#include "fixtures/native_cloud_light_occ_fixtures.h"

#include <cstring>
#include <iostream>

template<std::size_t N>
std::array<float, N> Floats(const std::array<std::uint32_t, N> &bits) {
    std::array<float, N> result;
    std::memcpy(result.data(), bits.data(), sizeof result);
    return result;
}

int main() {
    using namespace foreverviewer::NativeCloudLightOcc;
    for (const auto &fixture : NativeLightOccCameraFixtures) {
        const auto input = Floats(fixture.input);
        const auto output = Floats(fixture.output);
        Rotation light;
        std::memcpy(light.data(), input.data() + 7, sizeof light);
        const auto orientation = LightOrientation({input[1], input[2], input[3]});
        const auto view = View(light, {input[4], input[5], input[6]});
        const auto frustum = NativeFrustumMath::Perspective(input[16], 1.0f, input[17], input[18]);
        const auto projection = NativeFrustumMath::Projection(false, frustum, true, fixture.input[19]);
        if (std::memcmp(orientation.data(), output.data() + 1, sizeof orientation) ||
            std::memcmp(view.data(), output.data() + 10, sizeof view) ||
            std::memcmp(frustum.data(), output.data() + 22, sizeof frustum) ||
            std::memcmp(projection.data(), output.data() + 28, sizeof projection)) return 1;
        const auto camera = MakeCamera(light, {input[4], input[5], input[6]}, input[16],
                {-1, -1, input[17], 1, 1, input[18]});
        const auto flipped = NativeFrustumMath::Projection(false, frustum, true, 3u);
        if (camera.view != view || camera.frustum != frustum ||
            std::memcmp(camera.projection.data(), flipped.data(), sizeof flipped)) return 2;
    }
    for (const auto &fixture : NativeLightOccSpriteFixtures) {
        const auto input = Floats(fixture.input);
        const auto expected = Floats(fixture.output);
        NativeVisualTransform::Pose retained;
        NativeVisualTransform::Matrix projection;
        std::memcpy(retained.data(), input.data() + 55, sizeof retained);
        std::memcpy(projection.data(), input.data() + 25, sizeof projection);
        const auto clip = NativeVisualTransform::Project(retained, projection);
        const auto quad = NativeSpriteGeometry::Expand(
                NativeSpriteGeometry::Initialize(retained, fixture.input[51], fixture.input[52]),
                {input[41], input[42], input[43]}, input[44], input[46]);
        if (std::memcmp(clip.data(), expected.data() + 13, sizeof clip) ||
            std::memcmp(quad.data(), expected.data() + 29, sizeof quad)) return 3;
    }
    std::cout << "Native LightOcc camera, source depth range, retained projection and RTZ sprites passed.\n";
}
