#pragma once

namespace foreverviewer::WorldTextureUnits {

inline constexpr int ShadowFirst = 23;
inline constexpr int ShadowCount = 6;
inline constexpr int WaterFog = ShadowFirst + ShadowCount;
inline constexpr int BackgroundDepth = 30;

static_assert(WaterFog < BackgroundDepth);

} // namespace foreverviewer::WorldTextureUnits
