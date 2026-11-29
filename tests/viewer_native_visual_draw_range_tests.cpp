#include "app/viewer/native_visual_draw_range.h"

#include <array>
#include <cstdint>
#include <iostream>
#include <vector>

namespace {

struct Split {
    std::uint32_t indexStart = 0u;
    std::uint32_t vertexStart = 0u;
};

bool Equal(foreverviewer::NativeVisualDrawRange actual,
           foreverviewer::NativeVisualDrawRange expected) {
    return actual.indexStart == expected.indexStart &&
            actual.indexCount == expected.indexCount &&
            actual.vertexMin == expected.vertexMin &&
            actual.vertexCount == expected.vertexCount;
}

} // namespace

int main() {
    using foreverviewer::NativePreparedVisualDrawRange;
    const std::array<Split, 3> splits{{{0u, 0u}, {9u, 5u}, {24u, 12u}}};
    const foreverviewer::NativeVisualDrawRange complete{100u, 36u, 0u, 20u};
    if (!Equal(NativePreparedVisualDrawRange<Split>(nullptr, 0u,
                    {65535u, 65535u}, complete), complete)) return 1;
    if (!Equal(NativePreparedVisualDrawRange(splits.data(), 3u, {0u, 1u}, complete),
               {100u, 9u, 0u, 5u})) return 2;
    if (!Equal(NativePreparedVisualDrawRange(splits.data(), 3u, {1u, 1u}, complete),
               {109u, 15u, 5u, 7u})) return 3;
    if (!Equal(NativePreparedVisualDrawRange(splits.data(), 3u, {2u, 65535u}, complete),
               {124u, 12u, 12u, 8u})) return 4;
    if (!Equal(NativePreparedVisualDrawRange(splits.data(), 3u, {1u, 0u}, complete),
               {109u, 0u, 5u, 0u})) return 5;
    auto nonzeroOrigin = splits;
    nonzeroOrigin[0] = {3u, 2u};
    if (!Equal(NativePreparedVisualDrawRange(nonzeroOrigin.data(), 3u,
                    {0u, 1u}, complete), {100u, 9u, 0u, 5u})) return 6;
    if (!Equal(NativePreparedVisualDrawRange(splits.data(), 3u, {1u, 1u},
                    {0xfffffffcu, 36u, 0u, 20u}), {5u, 15u, 5u, 7u})) return 7;

    // One packed Island visual feeds separate delayed records 71 and 72.
    // Only the boundaries read by their native ranges are needed here.
    std::array<Split, 28> island{};
    island[17] = {1944u, 466u};
    island[26] = {3003u, 728u};
    if (!Equal(NativePreparedVisualDrawRange(island.data(), 28u, {0u, 17u},
                    {0u, 3276u, 0u, 791u}), {0u, 1944u, 0u, 466u})) return 8;
    if (!Equal(NativePreparedVisualDrawRange(island.data(), 28u, {26u, 2u},
                    {0u, 3276u, 0u, 791u}), {3003u, 273u, 728u, 63u})) return 9;

    std::vector<Split> wide(65535u);
    for (std::uint32_t i = 0; i < wide.size(); ++i) wide[i] = {3u * i, i};
    if (!Equal(NativePreparedVisualDrawRange(wide.data(), 65535u, {65534u, 65535u},
                    {0u, 196605u, 0u, 65535u}), {196602u, 3u, 65534u, 1u})) return 10;
    std::cout << "Native prepared visual split ranges passed.\n";
    return 0;
}
