#pragma once

#include <array>
#include <cstdint>
#include <optional>

namespace foreverviewer {

struct NativeTextureStage {
    std::uint32_t color, alpha, argument1, argument2, result;
};

// RecordStageTexOp, TMUF 0096b160. Entries are D3DTOP/D3DTA, not a combined
// RGBA operation. Both tables and argument substitutions were matched in UF.
inline std::optional<NativeTextureStage> NativeTextureStageDecode(
        std::uint32_t operation) {
    constexpr std::array<std::uint32_t, 23> color{
        2,4,5,7,13,18,18,22,23,24,8,9,10,11,12,2,3,4,3,3,3,2,5};
    constexpr std::array<std::uint32_t, 23> alpha{
        2,4,3,3,3,2,2,3,3,3,3,3,3,3,3,3,2,3,4,7,5,4,2};
    const auto index = operation & 255u;
    if (index >= color.size()) return {};
    NativeTextureStage stage{color[index], alpha[index], index == 6u ? 1u : 2u,
            index == 6u ? 2u : 1u, (operation >> 14u) & 7u ? 5u : 1u};
    const auto current = (operation >> 8u) & 7u;
    const auto texture = (operation >> 11u) & 7u;
    for (auto *argument : {&stage.argument1, &stage.argument2}) {
        if (*argument == 1u && current == 1u) *argument = 3u;
        if (*argument == 2u && texture != 0u)
            *argument = texture == 1u ? 0u : texture == 3u ? 4u : 5u;
    }
    return stage;
}

} // namespace foreverviewer
