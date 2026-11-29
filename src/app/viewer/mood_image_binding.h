#ifndef FOREVERVIEWER_MOOD_IMAGE_BINDING_H
#define FOREVERVIEWER_MOOD_IMAGE_BINDING_H

#include "app/assets/game_files.h"
#include "format/materials/skin_material_remap_catalog.h"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace foreverviewer {

inline std::array<float, 3> NativeWeatherImageRgb(
        const std::array<std::uint8_t, 4> &rgba) {
    // UpdateAsync (00573149) and GxLight_SetColorFromImage (00572010)
    // multiply by the binary32 reciprocal, promoted to double in x87.
    // These byte products round identically in binary32; division does not.
    constexpr float inverse255 = 1.0f / 255.0f;
    return {rgba[0] * inverse255, rgba[1] * inverse255, rgba[2] * inverse255};
}

// The mood's own copy of an installed image when it has one (by file name,
// or by the decoration's remap of that image).
inline assets::GameFile ResolveMoodImagePath(
        const std::string &sourcePath,
        const assets::GameFile &installedPath,
        const assets::GameFile &moodDirectory,
        const std::vector<GameSkinImageRemap> &remaps,
        bool filenameFallback = true) {
    assets::GameFile candidate = filenameFallback
            ? moodDirectory / installedPath.filename().string() : installedPath;
    for (const auto &remap : remaps) {
        if (remap.sourcePath != sourcePath) continue;
        const assets::GameFile aliasedImage = moodDirectory /
                (remap.replacementPrefix + installedPath.extension().string());
        if (aliasedImage.Exists()) candidate = aliasedImage;
        break;
    }
    return candidate.Exists() ? candidate : installedPath;
}

}  // namespace foreverviewer

#endif
