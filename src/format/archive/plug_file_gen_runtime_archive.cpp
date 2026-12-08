#include <cstdio>
#include <cstdlib>
#include "engine/resources/plug_file_img.h"

#include "engine/core/classic_buffer.h"
#include "format/archive/classic_archive.h"
#include "format/archive/plug_file_gen_archive_codec.h"

#include <cstring>

namespace {
bool SupportedGenerator(u32 kind, std::size_t count) {
    // Do not admit native generators whose runtime implementation is still missing.
    switch (kind) {
    case 0u: case 11u: case 14u: case 17u: case 19u: return count >= 1u;
    case 1u: case 6u: case 7u: case 10u: case 31u: return count >= 2u;
    case 2u: case 5u: case 9u: case 12u: return count >= 3u;
    case 23u: return count >= 4u;
    case 29u: return count >= 5u;
    default: return kind > 32u;
    }
}
struct Reader {
    CClassicArchive &archive;
    unsigned long Remaining() const {
        const auto *buffer = archive.ArchiveBuffer();
        return buffer != nullptr && buffer->GetCurOffset() <= buffer->GetActualSize()
                ? buffer->GetActualSize() - buffer->GetCurOffset() : 0ul;
    }
    bool ReadU32(u32 *out) {
        unsigned long value = 0ul; archive.ReadNatural(&value, 1ul, 0);
        if (!archive.Good()) return false;
        *out = static_cast<u32>(value); return true;
    }
    bool ReadF32(float *out) {
        u32 bits = 0u; if (!ReadU32(&bits)) return false;
        std::memcpy(out, &bits, sizeof(bits)); return true;
    }
    bool Skip(u32 size) { archive.SkipData(size); return archive.Good(); }
};
}

bool CPlugFileGen::Archive(CClassicArchive &archive) {
    try {
        if (!archive.IsWriting()) {
            Reader reader{archive};
            TmnfFormat::FileGenArchiveData data;
            if (!TmnfFormat::ReadFileGenArchiveParameters(reader, data) ||
                !SupportedGenerator(data.kind, data.integerParameters.size())) {
                if (std::getenv("FOREVERVIEWER_TRACE_ARCHIVE_LOAD") != nullptr)
                    std::fprintf(stderr, "archive-filegen kind=%u integers=%zu vectors=%zu floats=%zu\n", data.kind,
                            data.integerParameters.size(), data.vectorParameters.size(), data.floatParameters.size());
                archive.Fail(); return false;
            }
            generatorKind_ = data.kind;
            integerParameters_ = std::move(data.integerParameters);
            vectorParameters_ = std::move(data.vectorParameters);
            if ((data.archivedVersion & 0x80000000u) != 0u)
                floatParameters_ = std::move(data.floatParameters);
            if ((generatorKind_ == 2u && vectorParameters_.empty()) ||
                (generatorKind_ == 7u && vectorParameters_.size() == 1u) ||
                ((generatorKind_ == 14u || generatorKind_ == 17u) && floatParameters_.empty())) {
                archive.Fail(); return false;
            }
            ReGenerate();
            // Virtual regeneration may replace both the generator and its layout.
            if (generatorKind_ == 9u) {
                u32 size = 0u;
                if (!nativeLayout_.ByteCount(true, &size) || size > PixelBytes().size()) {
                    archive.Fail(); return false;
                }
                if (size != 0u) archive.DoData(PixelData(), size);
            }
        } else {
            if (!generatorKind_) { archive.Fail(); return false; }
            const unsigned long header[]{0x80000002ul, *generatorKind_};
            archive.WriteNatural(header, 2ul, 0);
            const auto array = [&archive](const auto &values, u32 stride) {
                const unsigned long count = values.size();
                if (count > UINT32_MAX / stride) { archive.Fail(); return; }
                archive.WriteNatural(&count, 1ul, 0);
                if (count != 0ul) archive.WriteData(values.data(), count * stride);
            };
            array(integerParameters_, 4u); array(vectorParameters_, 16u); array(floatParameters_, 4u);
            if (generatorKind_ == 9u) {
                const u32 oldLevels = nativeLayout_.flags & 0xf8000u;
                nativeLayout_.flags = (nativeLayout_.flags & ~0xf8000u) | 0x8000u;
                u32 size = 0u;
                if (!nativeLayout_.ByteCount(true, &size) || size > PixelBytes().size()) archive.Fail();
                else if (size != 0u) archive.WriteData(PixelData(), size);
                nativeLayout_.flags = (nativeLayout_.flags & ~0xf8000u) | oldLevels;
            }
        }
    } catch (const std::bad_alloc &) {
        archive.Fail();
    } catch (const std::length_error &) {
        archive.Fail();
    }
    return archive.Good();
}
