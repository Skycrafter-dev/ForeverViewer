#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "engine/game/game_skin_image_remap.h"

struct CPlugFilePack;

enum class GameSkinRemapSourceKind {
    // Native emits SParam_Fid for a loadable target and SParam_Fids for its
    // folder counterpart; the latter matches every descendant source FID.
    Fid,
    FidsFolder,
};

struct GameSkinRemapRule {
    std::uint32_t audienceClassId = 0u;
    GameSkinRemapSourceKind sourceKind = GameSkinRemapSourceKind::Fid;
    std::string sourcePath;
    std::string replacementFolder;
    std::string replacementPrefix;
};

bool DecodeGameSkinRemaps(
        const unsigned char *bytes,
        std::size_t byteCount,
        std::uint32_t audienceClassId,
        std::string_view replacementFolder,
        std::vector<GameSkinRemapRule> *remaps);

// resolvedSourcePlainPath is the canonical logical FID path already selected
// by the caller. Native remapping compares that FID identity; this format-side
// equivalent applies the same case-insensitive backslash path semantics without
// requiring the source asset to exist in destinationPack.
std::optional<std::string> ResolveGameSkinRemapPath(
        const CPlugFilePack &destinationPack,
        std::string_view resolvedSourcePlainPath,
        const std::vector<GameSkinRemapRule> &rules);

bool DecodeGameSkinImageRemaps(
        const unsigned char *bytes,
        std::size_t byteCount,
        std::vector<GameSkinImageRemap> *remaps);

bool DecodeCollectorSkinImageRemaps(
        const unsigned char *bytes,
        std::size_t byteCount,
        std::vector<GameSkinImageRemap> *remaps);

struct DecorationTerrainModifierRemapPath {
    std::string target;
};

class SkinMaterialRemapCatalog {
public:
    SkinMaterialRemapCatalog();
    ~SkinMaterialRemapCatalog();

    SkinMaterialRemapCatalog(const SkinMaterialRemapCatalog &) = delete;
    SkinMaterialRemapCatalog &operator=(
            const SkinMaterialRemapCatalog &) = delete;

    bool Load(const CPlugFilePack &pack);
    bool LoadDecoration(const CPlugFilePack &pack,
                        const std::string &decorationPath);
    std::optional<DecorationTerrainModifierRemapPath>
    FindDecorationTerrainModifier(
            const std::string &sourceMaterialPath) const;
    std::optional<DecorationTerrainModifierRemapPath>
    FindDecorationSkin(const std::string &sourceMaterialPath) const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
