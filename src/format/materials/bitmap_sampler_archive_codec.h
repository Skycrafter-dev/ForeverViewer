#pragma once

#include "engine/rendering/plug_shader.h"

struct CSystemArchiveNod;

namespace TmnfFormat {
struct BitmapSamplerArchiveCodec {
    static bool WriteChunk(CSystemArchiveNod &archive, CPlugBitmapSampler &sampler, u32 chunk);
    static bool IsChunk(const CPlugBitmapSampler &sampler, u32 chunk);
    static bool ReadChunk(CSystemArchiveNod &archive, CPlugBitmapSampler &sampler, u32 chunk);

private:
    static bool Sampler(CSystemArchiveNod &archive, CPlugBitmapSampler &sampler, u32 version);
    static bool Address(CSystemArchiveNod &archive, CPlugBitmapAddress &address, u32 version);
};
}  // namespace TmnfFormat
