#include "app/viewer/native_visual_projection.h"
#include "engine/rendering/native_sprite_geometry.h"
#include "fixtures/native_sprite_geometry_fixtures.h"
#include "fixtures/native_sprite_color_fixtures.h"

#include <cstring>
#include <iostream>

std::uint32_t Bits(float value) {
    std::uint32_t result;
    std::memcpy(&result, &value, sizeof result);
    return result;
}

template<std::size_t N>
std::array<float, N> Floats(const std::array<std::uint32_t, N> &bits) {
    std::array<float, N> result;
    std::memcpy(result.data(), bits.data(), sizeof result);
    return result;
}

int main() {
    using namespace NativeSpriteGeometry;
    for (const auto &fixture : NativeSpriteColorFixtures) {
        const auto axes = Initialize(Floats(fixture.modelView), fixture.flags[0], fixture.flags[1]);
        if (LowQualityColors(axes, Floats(fixture.world)) != fixture.expected) return 6;
    }
    for (const auto &fixture : NativeSpriteGeometryFixtures) {
        const auto point = Floats(fixture.point);
        const auto axes = Initialize(Floats(fixture.modelView), fixture.flags[0], fixture.flags[1]);
        const auto corners = Expand(axes, {point[0],point[1],point[2]}, point[3], point[4]);
        std::array<std::uint32_t, 18> actual{};
        for (unsigned axis = 0; axis < 3; ++axis) {
            actual[axis] = Bits(axes.height[axis]);
            actual[axis + 3] = Bits(axes.width[axis]);
            for (unsigned corner = 0; corner < 4; ++corner) {
                actual[6 + corner * 3 + axis] = Bits(corners[corner][axis]);
            }
        }
        if (actual != fixture.expected) return 5;
    }
    const Pose identity{{1,0,0, 0,1,0, 0,0,1, 0,0,0}};
    const auto ordinary = Initialize(identity, 1, 1);
    const auto reflected = Initialize(identity, 1, 0);
    const auto quad = Expand(ordinary, {3,5,7}, 4, 2);
    const Quad expected{{{7,3,7}, {-1,3,7}, {7,7,7}, {-1,7,7}}};
    if (std::memcmp(&quad, &expected, sizeof quad) != 0) return 1;
    const auto mirror = Expand(reflected, {3,5,7}, 4, 2);
    for (unsigned i = 0; i < 4; ++i) if (mirror[i] != expected[i ^ 1u]) return 2;
    if (Bits(Detail::Store(Detail::Add(1.0, -0x1p-100))) != 0x3f7fffffu ||
        Bits(Detail::Store(Detail::Add(-1.0, 0x1p-100))) != 0xbf7fffffu ||
        Bits(Detail::Store(0x1.8p-149)) != 1u ||
        Bits(Detail::Store(-0x1.8p-149)) != 0x80000001u ||
        Bits(Detail::Store(0x1p128)) != 0x7f7fffffu ||
        Bits(Detail::Store(-0x1p128)) != 0xff7fffffu ||
        Bits(Detail::Store(-0.0)) != 0x80000000u) return 3;
    using foreverviewer::NativeVisualProjectionCoordinates;
    if (NativeVisualProjectionCoordinates(true, true, false, false, false, true) != 1 ||
        NativeVisualProjectionCoordinates(true, true, false, false, false) != 0 ||
        NativeVisualProjectionCoordinates(false, true, false, false, false, true) != 0 ||
        NativeVisualProjectionCoordinates(true, true, true, false, false, true) != 0) return 4;
    std::cout << "Native ordinary sprite RTZ arithmetic, reflection, corners and projection routing passed.\n";
}
