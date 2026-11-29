#pragma once

#include "engine/rendering/plug_bitmap.h"
#include "format/archive/classic_archive.h"
struct CClassicBufferMemory;

namespace TmnfFormat {
struct BitmapArchiveCodec {
    static bool IsChunk(u32 chunk);
    static bool ArchiveChunk(CClassicArchive &archive, CPlugBitmap &bitmap, u32 chunk);
    static bool OnNodLoaded(CClassicArchive &archive, CPlugBitmap &bitmap);
    static bool IsShaderChunk(u32 chunk);
    static bool ArchiveShaderChunk(CClassicArchive &archive, CPlugBitmapShader &shader, u32 chunk);
    // Native flags-8 temporary GBX. This export has no process-local pointer
    // context, so foreign-drive FIDs fail closed; Duplicate supplies that context.
    // Unported inline render/video bodies and owning cycles also fail closed.
    static bool WriteMemory(CClassicBufferMemory &buffer, CPlugBitmap &bitmap);
    static std::unique_ptr<CPlugBitmap> Duplicate(CPlugBitmap &bitmap);

private:
    static bool Image(CClassicArchive &archive, CPlugBitmap &bitmap, u32 version);
    static bool PixelUpdate(CClassicArchive &archive, CPlugBitmap &bitmap, u32 version);
    static bool ShaderBody(CClassicArchive &archive, CPlugBitmapShader &shader);
};
}  // namespace TmnfFormat
