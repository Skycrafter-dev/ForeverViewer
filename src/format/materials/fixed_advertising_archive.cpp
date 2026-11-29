#include "format/materials/fixed_advertising_archive.h"

#include <algorithm>
#include <limits>

#include "format/archive/archive_class_ids.h"
#include "format/archive/classic_archive_reader.h"
#include "format/archive/tmnf_gbx_body_reader.h"

std::optional<FixedAdvertisingDefinition> DecodeFixedAdvertisingArchive(
        const std::uint8_t *bytes, std::size_t size, std::string_view logicalPath) {
    u32 classId = 0u;
    GbxBodyReferenceTable references;
    if (bytes == nullptr || size > std::numeric_limits<u32>::max() ||
        !GbxBodyOffsetReader::TryParseWithReferences(bytes, size, &classId, &references) ||
        classId != TMNF_CLASS_CGameAdvertising || bytes[7] != 'U') return std::nullopt;
    TmnfFormat::ClassicArchiveReader reader;
    if (!reader.Open(bytes + references.bodyOffset, size - references.bodyOffset, 128u)) {
        return std::nullopt;
    }
    FixedAdvertisingDefinition result;
    bool hasRegistry = false;
    for (;;) {
        u32 chunk = 0u;
        if (!reader.ReadU32(chunk)) return std::nullopt;
        if (chunk == 0xfacade01u) {
            return hasRegistry && reader.Remaining() == 0u
                    ? std::optional<FixedAdvertisingDefinition>(std::move(result)) : std::nullopt;
        }
        if (chunk == 0x03008000u) {
            TmnfFormat::ClassicArchiveIdentifier id;
            if (!reader.ReadIdentifier(id)) return std::nullopt;
        } else if (chunk == 0x0303d000u || chunk == 0x0303d004u) {
            std::string ignored;
            if (!reader.ReadString(ignored) ||
                (chunk == 0x0303d000u && !reader.ReadString(ignored))) return std::nullopt;
        } else if (chunk == 0x0303d001u || chunk == 0x0303d002u) {
            u32 count = 0u;
            if (!reader.ReadU32(count) || count > reader.Remaining() / 4u ||
                (chunk == 0x0303d001u && hasRegistry)) return std::nullopt;
            std::vector<std::string> paths;
            for (u32 i = 0u; i < count; ++i) {
                u32 index = 0u;
                if (!reader.ReadU32(index)) return std::nullopt;
                std::string path;
                if (index != 0xffffffffu) {
                    const auto ref = std::find_if(references.externalReferences.begin(),
                            references.externalReferences.end(),
                            [&](const auto &value) { return value.nodeIndex == index; });
                    if (ref == references.externalReferences.end() ||
                        !references.ResolvePlainPathForReference(logicalPath, *ref, &path)) {
                        return std::nullopt;
                    }
                }
                paths.push_back(std::move(path));
            }
            // Chunk 2 is discarded legacy data, not another active registry.
            if (chunk == 0x0303d001u) {
                result.imagePaths = std::move(paths);
                hasRegistry = true;
            }
        } else if (chunk == 0x0303d003u || chunk == 0x0303d005u) {
            u32 ignored = 0u;
            if (!reader.ReadU32(ignored)) return std::nullopt;
        } else {
            return std::nullopt;
        }
    }
}
