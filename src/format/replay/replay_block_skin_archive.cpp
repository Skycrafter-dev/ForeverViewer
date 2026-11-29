#include "format/replay/replay_block_skin_archive.h"

#include <new>

#include "engine/core/fast_string.h"
#include "engine/resources/system_file_name.h"
#include "format/archive/mw_deprecated.h"

namespace {

constexpr std::uint32_t BlockSkinChunk = 0x03059002u;
constexpr std::uint32_t ArchiveFacade = 0xfacade01u;
constexpr std::uint32_t MaximumStringBytes = 0x00200000u;

class Cursor {
public:
    Cursor(const std::uint8_t *bytes, std::size_t size)
        : bytes_(bytes), size_(size) {}

    bool ReadU8(std::uint8_t *out) {
        if (out == nullptr || offset_ >= size_) return false;
        *out = bytes_[offset_++];
        return true;
    }

    bool ReadU32(std::uint32_t *out) {
        if (out == nullptr || size_ - offset_ < 4u) return false;
        *out = static_cast<std::uint32_t>(bytes_[offset_]) |
                (static_cast<std::uint32_t>(bytes_[offset_ + 1u]) << 8u) |
                (static_cast<std::uint32_t>(bytes_[offset_ + 2u]) << 16u) |
                (static_cast<std::uint32_t>(bytes_[offset_ + 3u]) << 24u);
        offset_ += 4u;
        return true;
    }

    bool ReadString(std::string *out) {
        std::uint32_t length = 0u;
        if (out == nullptr || !ReadU32(&length) ||
            length > MaximumStringBytes || length > size_ - offset_) {
            return false;
        }
        try {
            out->assign(reinterpret_cast<const char *>(bytes_ + offset_), length);
        } catch (const std::bad_alloc &) {
            return false;
        }
        offset_ += length;
        return true;
    }

    std::size_t Offset() const { return offset_; }

private:
    const std::uint8_t *bytes_ = nullptr;
    std::size_t size_ = 0u;
    std::size_t offset_ = 0u;
};

std::uint32_t WrapChunkId(std::uint32_t chunkId) {
    constexpr std::uint32_t ClassMask = 0xfffff000u;
    constexpr std::uint32_t ChunkMask = 0x00000fffu;
    return CMwDeprecated::WrapClassId(chunkId & ClassMask) |
           (chunkId & ChunkMask);
}

bool ReadPackDesc(Cursor *cursor, GameSkinPackDescriptor *descriptor) {
    std::uint8_t version = 0u;
    std::string name;
    if (cursor == nullptr || descriptor == nullptr ||
        !cursor->ReadU8(&version) || version > 2u ||
        !cursor->ReadString(&name)) {
        return false;
    }
    CFastStringInt normalized;
    normalized.SetUtf8(SStringParam(name));
    if (normalized.Empty()) return true;
    CSystemFileName::Normalize(normalized, 0);
    CFastString encoded;
    normalized.GetUtf8(encoded, 0);
    descriptor->name.assign(encoded.View());
    if (version != 0u && !cursor->ReadString(&descriptor->url)) return false;
    // ArchivePackDesc normalizes first, then adds the pre-version-2 root.
    if (version < 2u) descriptor->name.insert(0u, "Skins\\");
    return true;
}

}  // namespace

std::optional<ReplayBlockSkinArchivePaths> DecodeReplayBlockSkinArchive(
        const std::uint8_t *bytes,
        std::size_t size) {
    if (bytes == nullptr || size < 4u) return std::nullopt;
    Cursor cursor(bytes, size);
    std::uint32_t chunkId = 0u;
    std::uint32_t facade = 0u;
    std::string label;
    ReplayBlockSkinArchivePaths result;
    if (!cursor.ReadU32(&chunkId) || WrapChunkId(chunkId) != BlockSkinChunk ||
        !cursor.ReadString(&label) ||
        !ReadPackDesc(&cursor, &result.packDescriptors[0u]) ||
        !ReadPackDesc(&cursor, &result.packDescriptors[1u]) ||
        !cursor.ReadU32(&facade) || facade != ArchiveFacade) {
        return std::nullopt;
    }
    result.primary = result.packDescriptors[0u].name;
    result.secondary = result.packDescriptors[1u].name;
    result.bytesConsumed = cursor.Offset();
    return result;
}
