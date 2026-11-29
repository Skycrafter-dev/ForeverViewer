#include "app/viewer/native_world_clipping.h"

#include <cstring>
#include <iostream>

namespace {

struct PlaneFixture {
    std::array<std::uint32_t, 7> frustum;
    std::array<std::uint32_t, 12> location;
    std::array<std::uint32_t, 42> planes;
};

// Original SClippingFrustum::Set outputs from Island RACE shadow and main passes.
constexpr PlaneFixture NativeFixtures[]{
    {{0x00000001u, 0x44765c52u, 0xc412b666u, 0x4400e67bu, 0x43215510u, 0x42a95fb4u, 0x4420fb77u},
     {0x3ecfab82u, 0xbf5e69ebu, 0x3e916a6au, 0x3f40f70fu, 0x3e119475u, 0xbf243e4eu,
      0x3f045bc8u, 0x3ef2d890u, 0x3f366928u, 0x00000000u, 0x00000000u, 0x80000000u},
     {0xbe916a6au, 0x3f243e4eu, 0xbf366928u, 0xc30053f0u, 0x3e916a6au, 0x3f243e4eu, 0x3f366928u,
      0xbecfab82u, 0xbf40f70fu, 0xbf045bc8u, 0x444e070eu, 0x3ecfab82u, 0x3f40f70fu, 0x3f045bc8u,
      0x3ecfab82u, 0x3f40f70fu, 0x3f045bc8u, 0xc48f58cbu, 0x3ecfab82u, 0x3f40f70fu, 0x3f045bc8u,
      0x3f5e69ebu, 0xbe119475u, 0xbef2d890u, 0xc427e25cu, 0x3f5e69ebu, 0x3e119475u, 0x3ef2d890u,
      0xbf5e69ebu, 0x3e119475u, 0x3ef2d890u, 0x43fb14dfu, 0x3f5e69ebu, 0x3e119475u, 0x3ef2d890u,
      0x3e916a6au, 0xbf243e4eu, 0x3f366928u, 0xc490f0f9u, 0x3e916a6au, 0x3f243e4eu, 0x3f366928u}},
    {{0x00000000u, 0xbf82f508u, 0xbf446f8cu, 0x3e4ccccdu, 0x3f82f508u, 0x3f446f8cu, 0x47435000u},
     {0x00000000u, 0x3e255d42u, 0x3f7ca3d1u, 0x00000000u, 0x3f7ca3d0u, 0xbe255d43u,
      0xbf7fffffu, 0x00000000u, 0x00000000u, 0x44855000u, 0x42346666u, 0x44680000u},
     {0xbf7ca3d1u, 0x3e255d43u, 0x00000000u, 0x4482ad66u, 0x3f7ca3d1u, 0x3e255d43u, 0x00000000u,
      0xbf34abf0u, 0x3dec83feu, 0x3f32f0c6u, 0x42c5a048u, 0x3f34abf0u, 0x3dec83feu, 0x3f32f0c6u,
      0xbf34abf0u, 0x3dec83feu, 0xbf32f0c6u, 0x44ae8438u, 0x3f34abf0u, 0x3dec83feu, 0x3f32f0c6u,
      0xbf3a9872u, 0xbf2f440du, 0x80000000u, 0x444a0f25u, 0x3f3a9872u, 0x3f2f440du, 0x00000000u,
      0xbef1ffabu, 0x3f61997bu, 0x00000000u, 0x43e82ba2u, 0x3ef1ffabu, 0x3f61997bu, 0x00000000u,
      0x3f7ca3d1u, 0xbe255d43u, 0x00000000u, 0xc7476538u, 0x3f7ca3d1u, 0x3e255d43u, 0x00000000u}},
};

} // namespace

int main() {
    using namespace foreverviewer;
    for (const auto &fixture : NativeFixtures) {
        NativeWorldFrustum frustum;
        frustum.orthographic = fixture.frustum[0] != 0u;
        std::memcpy(frustum.values.data(), fixture.frustum.data() + 1u, 24u);
        std::array<float, 12> location{};
        std::memcpy(location.data(), fixture.location.data(), 48u);
        const auto actual = NativeWorldFrustumPlanes(frustum, &location);
        if (std::memcmp(actual.data(), fixture.planes.data(), 168u) != 0) return 5;
    }
    const std::array<float, 12> camera{{1,0,0,0,1,0,0,0,1,10,20,30}};
    const NativeWorldFrustum box{true, {{0,0,5,2,3,4}}};
    const auto planes = NativeWorldFrustumPlanes(box, &camera);
    if (planes[0] != NativeWorldCullPlane{{0,0,-1,31,0,0,1}} ||
        planes[1] != NativeWorldCullPlane{{-1,0,0,8,1,0,0}} ||
        planes[5] != NativeWorldCullPlane{{0,0,1,-39,0,0,1}}) return 1;
    auto inputs = BuildNativeWorldClipInputs(box, planes, false, {{{0,1,0,-4}}});
    if (inputs.basePlaneCount != 0u || inputs.userPlaneMask != 1u || inputs.planes.size() != 1u ||
        inputs.planes[0] != NativeWorldCullPlane{{0,-1,0,4,0,1,0}} ||
        inputs.nearPlane != std::array<float,4>{{0,0,-1,31}} || inputs.projectionFactor != 0) return 2;
    const NativeWorldFrustum perspective{false, {{-2,-1,0.25f,3,2,100}}};
    const auto perspectivePlanes = NativeWorldFrustumPlanes(perspective);
    const std::array<float,4> custom{{1,2,3,4}};
    const float factor = 7;
    inputs = BuildNativeWorldClipInputs(perspective, perspectivePlanes, true, {}, &custom);
    if (inputs.projectionFactor != 1.5f || inputs.nearPlane[2] != -1 ||
        inputs.basePlaneCount != 6u || inputs.userPlaneMask != 0u) return 3;
    inputs = BuildNativeWorldClipInputs(perspective, perspectivePlanes, false, {}, nullptr, &factor);
    if (inputs.projectionFactor != 1.5f || inputs.nearPlane[2] != -1 || !inputs.planes.empty()) return 6;
    inputs = BuildNativeWorldClipInputs(perspective, perspectivePlanes, true, {}, &custom, &factor);
    if (inputs.nearPlane != custom || inputs.projectionFactor != factor) return 4;
    std::cout << "Native world frustum planes and cull input assembly passed.\n";
}
