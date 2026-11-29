#include "engine/resources/plug_file_text.h"

#include <cstdint>
#include <memory>
#include "engine/core/classic_buffer.h"
#include "engine/resources/system_fid_file.h"
#include "engine/resources/system_file_name.h"

void CPlugFileText::FilterPrintableChars() {
    char *const value = text_.MutableData();
    std::size_t count = 0u;
    for (std::size_t i = 0u; i < text_.Length(); ++i) {
        const auto byte = static_cast<unsigned char>(value[i]);
        if (byte == 0u) break;
        if ((byte < 32u && byte != 9u && byte != 10u && byte != 13u) || byte == 127u) continue;
        value[count++] = static_cast<char>(byte);
    }
    text_.SetLength(static_cast<u32>(count));
}

int CPlugFileText::ImportFromBuffer(CClassicBuffer &buffer) {
    const auto size = buffer.GetActualSize();
    if (size > 0xffffffffu) return 0;
    text_.SetLength(static_cast<u32>(size));
    const int result = buffer.ReadAll(text_.MutableData(), size);
    FilterPrintableChars();
    return result;
}

int CPlugFileText::ImportFromBufferCry(CClassicBuffer &buffer) {
    std::unique_ptr<CClassicBuffer> decoded(buffer.CreateUncompressedBlock());
    if (!decoded) return 0;
    const auto size = decoded->GetActualSize();
    if (size > 0xffffffffu) return 0;
    text_.SetLength(static_cast<u32>(size));
    const int result = decoded->ReadAll(text_.MutableData(), size);
    if (size == 0u) return result;
    constexpr std::uint64_t seed = 0xcf08317c90460052ull;
    const unsigned rotation = static_cast<unsigned>(size & 63u);
    const std::uint64_t key = rotation == 0u ? seed :
            (seed << rotation) | (seed >> (64u - rotation));
    for (std::size_t i = 0u; i < size; ++i)
        text_.MutableData()[i] ^= static_cast<unsigned char>(key >> ((i & 7u) * 8u));
    FilterPrintableChars();
    return result;
}

int CPlugFileText::Import(CSystemFid *source) {
    if (source == nullptr) return 0;
    auto *file = dynamic_cast<CSystemFidFile *>(source);
    if (file == nullptr) return 0;
    const auto close = [source](CClassicBuffer *buffer) { source->BufferClose(buffer); };
    std::unique_ptr<CClassicBuffer, decltype(close)> buffer(
            source->BufferOpen(CClassicBuffer::EMode::Read, false), close);
    if (!buffer) return 0;
    // Native keeps the old text on an empty source. Close its buffer as well;
    // the original early return leaks that handle.
    if (buffer->GetActualSize() == 0u) return 1;
    return CSystemFileName::IsExtension(file->FileName(), ".cry")
            ? ImportFromBufferCry(*buffer) : ImportFromBuffer(*buffer);
}
