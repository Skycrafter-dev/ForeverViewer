#pragma once

#include <optional>
#include <cstddef>
#include <vector>

#include "engine/game/material_render_definition.h"

struct CPlugFilePack;

std::optional<MaterialRenderBitmapDefinition> DecodeBitmapRenderArchive(
        const unsigned char *bytes, u32 byteCount, const char *bitmapPlainPath);

std::optional<MaterialRenderDefinition> DecodeMaterialRenderArchive(
        const CPlugFilePack &pack,
        const char *materialPlainPath);

std::optional<MaterialRenderDefinition> DecodeShaderRenderArchive(
        const CPlugFilePack &pack,
        const char *shaderPlainPath);

bool DecodeShaderUvFunctionsGbx(
        const unsigned char *bytes,
        std::size_t byteCount,
        const char *sourcePlainPath,
        const char *selectedPath,
        std::vector<MaterialRenderShaderUvFunctionDefinition> *out);

bool DecodeShaderUvFunctionsArchive(
        const CPlugFilePack &pack,
        const char *functionPlainPath,
        std::vector<MaterialRenderShaderUvFunctionDefinition> *out);
