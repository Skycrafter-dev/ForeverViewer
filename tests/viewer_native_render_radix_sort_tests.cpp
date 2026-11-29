#include "app/viewer/native_render_radix_sort.h"
#include "fixtures/native_cloud_distance_fixtures.h"

#include <array>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <iostream>

namespace {

bool Check(const foreverviewer::NativeRenderRadixSort &sort,
           std::initializer_list<std::uint32_t> expected) {
    if (sort.LastCount() != expected.size()) return false;
    unsigned index = 0;
    for (auto rank : expected)
        if (sort.Indices()[index++] != rank) return false;
    return true;
}

float FromBits(std::uint32_t bits) {
    float value;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

} // namespace

int main() {
    using foreverviewer::NativeRenderRadixSort;
    NativeRenderRadixSort sort;
    const float positive[]{3.0f, 1.0f, 2.0f, 1.0f};
    sort.SortFloat(positive, 4u);
    if (!Check(sort, {1u, 3u, 2u, 0u})) return 1;
    const float ties[]{1.0f, 1.0f, 1.0f, 1.0f};
    sort.SortFloat(ties, 4u);
    if (!Check(sort, {1u, 3u, 2u, 0u}) || sort.CoherentCalls() != 1u) return 2;
    sort.SortFloat(ties, 3u);
    if (!Check(sort, {0u, 1u, 2u}) || sort.Capacity() != 4u) return 3;
    sort.SortFloat(nullptr, 4u);
    sort.SortFloat(positive, 0u);
    if (!Check(sort, {0u, 1u, 2u}) || sort.SortCalls() != 3u) return 4;

    const std::uint32_t integers[]{0xffffffffu, 0u, 0x80000000u, 0x7fffffffu};
    sort.SortInteger(integers, 4u);
    if (!Check(sort, {1u, 3u, 2u, 0u})) return 5;
    sort.SortInteger(integers, 4u, true);
    if (!Check(sort, {2u, 0u, 1u, 3u})) return 6;
    sort.SortFloat(ties, 4u);
    if (!Check(sort, {2u, 0u, 1u, 3u})) return 7;

    NativeRenderRadixSort negative;
    const float negatives[]{-1.0f, -2.0f, -1.0f, 0.0f};
    negative.SortFloat(negatives, 4u);
    if (!Check(negative, {1u, 2u, 0u, 3u})) return 8;
    negative.SortFloat(negatives, 4u);
    if (!Check(negative, {1u, 2u, 0u, 3u}) || negative.CoherentCalls() != 1u) return 9;

    NativeRenderRadixSort exceptional;
    const float zeros[]{1.0f, 0.0f, -0.0f};
    exceptional.SortFloat(zeros, 3u);
    if (!Check(exceptional, {2u, 1u, 0u})) return 10;
    exceptional = {};
    const float unordered[]{1.0f, FromBits(0x7fc00001u), 0.0f};
    exceptional.SortFloat(unordered, 3u);
    if (!Check(exceptional, {0u, 1u, 2u}) || exceptional.CoherentCalls() != 1u) return 11;
    const std::array<float, 12> identity{{1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0}};
    if (foreverviewer::NativeDeferredSortDistanceSquared({1, 2, 3}, identity) != 14.0f) return 12;
    const float tiny = FromBits(0x1a000000u); // 2^-75: each square is half a subnormal.
    if (foreverviewer::NativeDeferredSortDistanceSquared({tiny, tiny, tiny}, identity) != FromBits(2u)) return 13;
    auto cancel = identity;
    const float large = FromBits(0x71800000u); // 2^100.
    cancel[0] = large; cancel[1] = -large; cancel[9] = 1;
    cancel[4] = 0; cancel[8] = 0;
    if (foreverviewer::NativeDeferredSortDistanceSquared({large, large, 0}, cancel) != 1.0f) return 14;
    if (foreverviewer::NativeRenderTransformPoint({large, large, 0}, cancel) !=
            std::array<float, 3>{{1.0f, 0.0f, 0.0f}}) return 16;
    auto halfSubnormal = identity;
    halfSubnormal[0] = halfSubnormal[1] = FromBits(1u);
    if (foreverviewer::NativeRenderTransformPoint({0.5f, 0.5f, 0.0f}, halfSubnormal)[0] !=
            FromBits(1u)) return 17;
    auto translationLast = identity;
    translationLast[0] = translationLast[1] = 1.0f;
    translationLast[9] = 16777216.0f;
    if (foreverviewer::NativeRenderTransformPoint({1.0f, -16777216.0f, 0.0f}, translationLast)[0] !=
            1.0f) return 18;

    // Island RACE records 0, 26 and 126: captured centers/camera locations,
    // followed by the original deferred consumer's binary32 distance key.
    const std::array<std::array<std::uint32_t, 16>, 3> captured{{
            {{0x45d0e800u, 0x42780002u, 0xc428a001u,
              0u, 0u, 0xbf7fffffu, 0x3e255d42u, 0x3f7ca3d0u, 0u,
              0x3f7ca3d1u, 0xbe255d43u, 0u, 0x4467ffffu, 0xc348f213u,
              0xc482f9afu, 0x4c02388eu}},
            {{0x44980000u, 0x42800000u, 0x44400000u,
              0u, 0u, 0xbf7fffffu, 0x3e255d42u, 0x3f7ca3d0u, 0u,
              0x3f7ca3d1u, 0xbe255d43u, 0u, 0x4467ffffu, 0xc358bc50u,
              0xc482a700u, 0x473cb36cu}},
            {{0x41fff5c2u, 0x41c40a3eu, 0x41d2a458u,
              0x3f7fffffu, 0u, 0u, 0u, 0x3f7ca3d0u, 0x3e255d42u,
              0u, 0xbe255d43u, 0x3f7ca3d1u, 0x4427ffffu, 0x4304cc24u,
              0x4452c7beu, 0x499b0a34u}},
    }};
    for (const auto &row : captured) {
        std::array<float, 3> center;
        std::array<float, 12> camera;
        for (unsigned i = 0; i < center.size(); ++i) center[i] = FromBits(row[i]);
        for (unsigned i = 0; i < camera.size(); ++i) camera[i] = FromBits(row[3u + i]);
        if (foreverviewer::NativeDeferredSortDistanceSquared(center, camera) !=
                FromBits(row[15])) return 15;
    }
    for (const auto &row : NativeCloudDistanceFixtures::Cases) {
        std::array<float, 3> center;
        std::array<float, 12> camera;
        for (unsigned i = 0; i < center.size(); ++i) center[i] = FromBits(row[i]);
        for (unsigned i = 0; i < camera.size(); ++i) camera[i] = FromBits(row[3u + i]);
        const float distance = foreverviewer::NativeDeferredSortDistanceSquared(center, camera);
        std::uint32_t bits;
        std::memcpy(&bits, &distance, sizeof bits);
        if (bits != row[15]) return 19;
    }
    std::cout << "Native radix ordering, shared history, resets and distance keys passed.\n";
    return 0;
}
