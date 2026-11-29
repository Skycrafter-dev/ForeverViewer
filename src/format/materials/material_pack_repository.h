#pragma once

#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include "engine/game/material_definition.h"
struct CPlugFilePack;

class MaterialPackRepository {
public:
    explicit MaterialPackRepository(CPlugFilePack &pack);
    ~MaterialPackRepository();
    bool SetDecoration(const CPlugFilePack &pack,
                       const std::string &decorationPath);

    MaterialPackRepository(const MaterialPackRepository &) = delete;
    MaterialPackRepository &operator=(const MaterialPackRepository &) = delete;

    std::optional<ResolvedMaterialDefinition> Resolve(
            std::string_view identifier);
    std::optional<ResolvedMaterialDefinition> ResolvePath(
            std::string_view plainPath);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
