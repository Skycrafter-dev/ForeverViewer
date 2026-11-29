#pragma once

#include <vector>

#include "engine/rendering/plug_bitmap_render.h"
#include "format/archive/classic_archive.h"

namespace TmnfFormat {
struct BitmapRenderArchiveCodec {
    static bool IsChunk(const CPlugBitmapRender &render, u32 chunk);
    static bool ArchiveChunk(CClassicArchive &archive, CPlugBitmapRender &render, u32 chunk);
    static bool FramedChunk(CClassicArchive &archive, CPlugBitmapRender &render, u32 chunk);
    static std::vector<u32> CurrentChunks(const CPlugBitmapRender &render);
    static std::array<CMwNod *, 4> References(const CPlugBitmapRender &render);

private:
    static void Filter(CClassicArchive &archive, SPlugVisibleFilter &filter);
    static bool Base(CClassicArchive &archive, CPlugBitmapRender &render, u32 version);
    static bool Water(CClassicArchive &archive, CPlugBitmapRenderWater &render, u32 version);
    static bool CubeMap(CClassicArchive &archive, CPlugBitmapRenderCubeMap &render, u32 version);
    static bool Camera(CClassicArchive &archive, CPlugBitmapRenderCamera &render, u32 version);
    static bool Hemisphere(CClassicArchive &archive, CPlugBitmapRenderHemisphere &render, u32 version);
    static bool LightOcc(CClassicArchive &archive, CPlugBitmapRenderLightOcc &render);
};
} // namespace TmnfFormat
