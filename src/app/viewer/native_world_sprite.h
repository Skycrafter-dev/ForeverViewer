#pragma once

#include <cstdint>
#include <string_view>

namespace foreverviewer {

inline constexpr bool NativeHighQualityWorldSpriteShader(std::string_view path) {
    return path == "Techno\\Media\\Shader\\TDiff PX2 Sprite HighQ PC3.Shader.Gbx";
}

inline constexpr bool NativeLowQualityWorldSpriteShader(std::string_view path) {
    return path == "Techno\\Media\\Shader\\TDiff PX2 Sprite LowQ PC3.Shader.Gbx";
}

inline constexpr bool NativeWorldSpriteShader(std::string_view path) {
    return NativeHighQualityWorldSpriteShader(path) || NativeLowQualityWorldSpriteShader(path);
}

inline constexpr std::uint32_t NativeWorldSpriteColorMode(std::uint32_t shaderFlags) {
    // PrepareSprite (0097d624) reads shader byte 0x23, bits 0..2.
    return (shaderFlags >> 24u) & 7u;
}

inline constexpr bool NativeOrdinaryWorldSpriteParameters(
        std::uint32_t flags, float pivotX, float pivotY) {
    // CLoadGeomDynaSprite::LoadSprite (00978d80): ordinary render mode 1,
    // without screen-radius, sorting, global-direction or pivot branches.
    // Atlas (0x40) and the retained, unconsumed 0x80 and 0x100 bits do not
    // change axes.
    return (flags & ~0x1c0u) == 1u && pivotX == 0.0f && pivotY == 0.0f;
}

} // namespace foreverviewer
