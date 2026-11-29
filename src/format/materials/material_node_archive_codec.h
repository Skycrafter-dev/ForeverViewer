#pragma once

#include "engine/rendering/plug_material.h"
struct CSystemArchiveNod;

namespace TmnfFormat {
struct MaterialNodeArchiveCodec {
    static bool ReadChunk(CSystemArchiveNod &archive, CPlugMaterial &material, u32 chunk);
    static bool ReadDevice(CSystemArchiveNod &archive,
                           CPlugMaterial::SDeviceMat &device, u32 chunk);
    static const std::vector<CPlugMaterial::SDeviceMat> &Devices(const CPlugMaterial &material);
    static u32 SurfaceFlags(const CPlugMaterial &material);
    static u32 LegacyField(const CPlugMaterial &material);
    static const std::vector<u32> &Formats(const CPlugMaterial &material);
};
}  // namespace TmnfFormat
