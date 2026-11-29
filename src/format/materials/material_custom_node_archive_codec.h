#pragma once

#include <array>
#include "engine/rendering/plug_material.h"
struct CSystemArchiveNod;

namespace TmnfFormat {
struct MaterialCustomNodeArchiveCodec {
    static bool IsChunk(u32 chunk);
    static bool ReadChunk(CSystemArchiveNod &archive, CPlugMaterialCustom &custom, u32 chunk);
    static std::array<u32, 5> StateWords(const CPlugMaterialCustom &custom);
    static std::vector<CSystemFid *> FunctionFids(const CPlugMaterialCustom &custom);
};
}  // namespace TmnfFormat
