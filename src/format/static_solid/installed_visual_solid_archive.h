#pragma once

#include <optional>

#include "engine/resources/static_solid_asset.h"

struct CPlugFilePack;
class MaterialAssetRepository;

class InstalledVisualSolidArchive {
public:
    static std::optional<StaticSolidPrototype> LoadFromPack(
            const CPlugFilePack &pack,
            const char *plainPath,
            MaterialAssetRepository *materialAssets = nullptr);
};
