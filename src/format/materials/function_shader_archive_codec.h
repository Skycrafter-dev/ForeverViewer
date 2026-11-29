#pragma once

#include "engine/core/func_shader.h"
struct CSystemArchiveNod;

namespace TmnfFormat {
struct FunctionShaderArchiveCodec {
    static std::vector<u32> CurrentChunks(const CFuncPlug &function);
    static bool WriteChunk(CSystemArchiveNod &archive, CFuncPlug &function, u32 chunk);
    static CPlugBitmap *BitmapToCopy(const CFuncShaderLayerUV &function);
    static bool IsChunk(const CFuncPlug &function, u32 chunk);
    static bool ReadChunk(CSystemArchiveNod &archive, CFuncPlug &function, u32 chunk);
};
}  // namespace TmnfFormat
