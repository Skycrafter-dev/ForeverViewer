#include "engine/resources/plug_file.h"

#include "engine/core/classic_buffer.h"
#include "engine/resources/system_fid.h"

int CPlugFile::ImportFromBuffer(CClassicBuffer &) { return 0; }
int CPlugFile::CreateDefaultWhenImportFailed(void) { return 0; }

int CPlugFile::Import(CSystemFid *source) {
    if (source == nullptr) return 0;
    auto *buffer = source->BufferOpen(CClassicBuffer::EMode::Read, false);
    int imported = 0;
    try {
        if (buffer != nullptr) {
            imported = ImportFromBuffer(*buffer);
            if (!imported) imported = CreateDefaultWhenImportFailed();
        }
    } catch (...) {
        source->BufferClose(buffer);
        throw;
    }
    // 00839ca0 closes even a null open result. An in-buffer failure generates
    // its fallback before close; an open failure generates it after close.
    source->BufferClose(buffer);
    return imported ? 1 : CreateDefaultWhenImportFailed();
}
