#include "format/materials/skin_material_remap_catalog.h"

#include <cstring>
#include <new>
#include <utility>
#include <vector>

#include "format/archive/archive_binary.h"
#include "format/archive/archive_class_ids.h"
#include "format/archive/archive_node_reference.h"
#include "format/archive/classic_archive_reader.h"
#include "format/pack/block_info_catalog/blockinfo_archive_stream.h"
#include "format/pack/block_info_catalog/blockinfo_descriptor_external_refs.h"
#include "format/pack/block_info_catalog/replay_collection_archive.h"
#include "format/pack/block_info_catalog/replay_collection_archive_chunk_ids.h"
#include "format/pack/installed/byte_buffer.h"
#include "format/pack/installed/plug_file_pack.h"
#include "format/replay/replay_static_descriptor_limits.h"
#include "format/static_solid/static_solid_archive_class_info.h"

namespace {

enum class SkinArchiveChunk : u32 {
    Metadata = 0x03031003u,
    MaterialRemaps = 0x03031004u,
};

constexpr u32 DecorationTerrainModifierChunk = 0x0303c000u;
constexpr u32 BayCryptedCollectionSurfaceReplacements = 0x5601d808u;
constexpr u32 FastBufferArchiveVersion = 10u;
constexpr u32 MaxTerrainModifierCount = 128u;

bool IsUnderFolder(const std::string &path, const std::string &folder) {
    if (folder.empty() || path.size() < folder.size() ||
        path.compare(0u, folder.size(), folder) != 0) {
        return false;
    }
    return folder.back() == '\\' || path.size() == folder.size() ||
           path[folder.size()] == '\\';
}

bool Matches(const GameSkinRemapRule &rule, const std::string &sourcePath) {
    return sourcePath == rule.sourcePath ||
           (rule.sourceKind == GameSkinRemapSourceKind::FidsFolder &&
            IsUnderFolder(sourcePath, rule.sourcePath));
}

std::string NormalizeLogicalFidPath(std::string_view path) {
    std::string normalized;
    normalized.reserve(path.size());
    bool previousWasSeparator = false;
    for (const unsigned char character : path) {
        if (character == '\\') {
            if (!previousWasSeparator) normalized.push_back('\\');
            previousWasSeparator = true;
            continue;
        }
        previousWasSeparator = false;
        normalized.push_back(character >= 'A' && character <= 'Z'
                ? static_cast<char>(character + ('a' - 'A'))
                : static_cast<char>(character));
    }
    return normalized;
}

std::string_view TrimTrailingSeparators(std::string_view path) {
    while (!path.empty() && path.back() == '\\') {
        path.remove_suffix(1u);
    }
    return path;
}

std::optional<std::string_view> RelativePathUnderFolder(
        std::string_view source,
        std::string_view folder) {
    folder = TrimTrailingSeparators(folder);
    if (folder.empty() || source.size() <= folder.size() ||
        source.compare(0u, folder.size(), folder) != 0 ||
        source[folder.size()] != '\\') {
        return std::nullopt;
    }
    source.remove_prefix(folder.size() + 1u);
    return source.empty() ? std::nullopt
                          : std::optional<std::string_view>(source);
}

void StripCompleteExtension(std::string &path) {
    const std::size_t leaf = path.rfind('\\');
    const std::size_t extension = path.find(
            '.', leaf == std::string::npos ? 0u : leaf + 1u);
    if (extension != std::string::npos) path.resize(extension);
}

bool ArchiveClassIsKindOf(u32 candidateClassId, u32 audienceClassId) {
    for (u32 depth = 0u; depth != 32u && candidateClassId != 0u; ++depth) {
        if (candidateClassId == audienceClassId) return true;
        // Native class initializers 00b0c1a0 / 00b0d3d0 derive DDS/TGA
        // from CPlugFileImg. Raw image files have no GBX feedback walker.
        const u32 parent = candidateClassId == TMNF_CLASS_CPlugFileTga ||
                                   candidateClassId == TMNF_CLASS_CPlugFileDds
                ? TMNF_CLASS_CPlugFileImg
                : CGameCtnReplayStaticSolidArchiveClassInfo::FeedbackClassId(candidateClassId);
        if (parent == candidateClassId) return false;
        candidateClassId = parent;
    }
    return false;
}

std::optional<std::string> RemapTargetLookupPath(
        const GameSkinRemapRule &rule,
        std::string_view relativeSource) {
    if (rule.replacementPrefix.empty()) return std::nullopt;
    try {
        std::string target = rule.replacementFolder;
        target += rule.replacementPrefix;
        if (rule.sourceKind == GameSkinRemapSourceKind::FidsFolder) {
            if (target.empty() || target.back() != '\\') {
                target.push_back('\\');
            }
            std::string stem(relativeSource);
            StripCompleteExtension(stem);
            if (stem.empty()) return std::nullopt;
            target += stem;
        }
        if (!target.empty() && target.front() == '*') {
            target.erase(0u, 1u);
        }
        return NormalizeLogicalFidPath(target);
    } catch (const std::bad_alloc &) {
        return std::nullopt;
    }
}

std::optional<std::string> FindPackPathFromBaseNameAndClass(
        const CPlugFilePack &pack,
        std::string_view normalizedLookupPath,
        u32 audienceClassId) {
    const std::size_t separator = normalizedLookupPath.rfind('\\');
    const std::string_view directory = separator == std::string_view::npos
            ? std::string_view{}
            : normalizedLookupPath.substr(0u, separator + 1u);
    const std::string_view requestedBase = separator == std::string_view::npos
            ? normalizedLookupPath
            : normalizedLookupPath.substr(separator + 1u);
    if (requestedBase.empty()) return std::nullopt;

    char plainPath[CGameCtnReplayStaticSolidDescriptorPathCapacity]{};
    for (const CPlugFileFidContainer_SFileDesc &file : pack.files) {
        if (!ArchiveClassIsKindOf(file.classId, audienceClassId) ||
            !pack.FileDescPlainPath(&file, plainPath, sizeof(plainPath))) {
            continue;
        }
        std::string candidate = NormalizeLogicalFidPath(plainPath);
        const std::size_t candidateSeparator = candidate.rfind('\\');
        const std::string_view candidateDirectory =
                candidateSeparator == std::string::npos
                        ? std::string_view{}
                        : std::string_view(candidate).substr(
                                  0u, candidateSeparator + 1u);
        std::string_view candidateBase = candidateSeparator == std::string::npos
                ? std::string_view(candidate)
                : std::string_view(candidate).substr(candidateSeparator + 1u);
        const std::size_t extension = candidateBase.find('.');
        if (extension != std::string_view::npos) {
            candidateBase = candidateBase.substr(0u, extension);
        }
        if (candidateDirectory == directory &&
            candidateBase == requestedBase) {
            return std::string(plainPath);
        }
    }
    return std::nullopt;
}

std::optional<std::string> ExternalPath(
        const BlockInfoDescriptorExternalRefs &refs,
        ArchiveNodeReference node,
        bool &loadable) {
    loadable = false;
    const BlockInfoDescriptorExternalRef *reference =
            refs.FindReference(node);
    if (reference == nullptr || !reference->HasName()) {
        return std::nullopt;
    }
    char path[CGameCtnReplayStaticSolidDescriptorPathCapacity]{};
    if (!refs.PlainPathForReference(reference, path, sizeof(path))) {
        return std::nullopt;
    }
    loadable = reference->IsLoadable() != 0;
    return std::string(path);
}

bool ParseCollectionTerrainModifierRefs(
        const CatalogCollectionArchive &collection,
        std::vector<ArchiveNodeReference> &refsOut) {
    const unsigned char *bytes = collection.Bytes();
    const u32 byteCount = collection.ByteCount();
    const u32 bodyOffset =
            collection.ExternalRefs().BodyOffsetForFormatParser();
    if (bytes == nullptr || bodyOffset > byteCount || byteCount < 4u) {
        return false;
    }

    u32 chunkOffset = UINT32_MAX;
    for (u32 offset = bodyOffset; offset <= byteCount - 4u; ++offset) {
        const u32 chunk = TmnfFormat::ArchiveBinary::ReadU32LE(
                bytes + offset);
        if (chunk == ArchiveChunkIdValue(
                             CGameCtnCollectionArchiveChunkId::
                                     SurfaceReplacementPairs) ||
            chunk == BayCryptedCollectionSurfaceReplacements) {
            chunkOffset = offset;
            break;
        }
    }
    if (chunkOffset == UINT32_MAX) {
        return true;
    }

    BlockInfoSizeParseStream stream{};
    stream.bytes = bytes;
    stream.byteCount = byteCount;
    stream.offset = chunkOffset + 4u;

    u32 replacementPairCount = 0u;
    if (!stream.ReadU32(&replacementPairCount) ||
        replacementPairCount > 0x100000u) {
        return false;
    }
    for (u32 index = 0u; index < replacementPairCount; ++index) {
        if (!stream.ReadCMwIdText(nullptr, 0u) ||
            !stream.ReadCMwIdText(nullptr, 0u)) {
            return false;
        }
    }

    // CFastBuffer::ArchiveFastBuffer stores its version, then its count,
    // after the replacement-pair array. The following node refs are the
    // CGameCtnDecorationTerrainModifier entries in that buffer.
    u32 archiveVersion = 0u;
    u32 modifierCount = 0u;
    if (!stream.ReadU32(&archiveVersion) ||
        archiveVersion != FastBufferArchiveVersion ||
        !stream.ReadU32(&modifierCount) ||
        modifierCount > MaxTerrainModifierCount) {
        return false;
    }
    try {
        refsOut.reserve(modifierCount);
        for (u32 index = 0u; index < modifierCount; ++index) {
            ArchiveNodeReference reference = ArchiveNodeReference::Invalid();
            if (!stream.ReadArchiveNodeRef(&reference) ||
                !reference.IsValid()) {
                return false;
            }
            refsOut.push_back(reference);
        }
    } catch (const std::bad_alloc &) {
        return false;
    }
    return true;
}

bool ExtractPackPath(const CPlugFilePack &pack,
                     const std::string &plainPath,
                     ByteBuffer &bytes) {
    char selected[CGameCtnReplayStaticSelectedPathCapacity]{};
    return (pack.SelectedPathForPlainRef(
                    plainPath.c_str(), selected, sizeof(selected)) &&
            pack.ExtractPathWithStreamFeedbackStrict(selected, &bytes)) ||
           pack.ExtractPathWithStreamFeedbackStrict(
                   plainPath.c_str(), &bytes);
}

std::string PackQualifiedPath(const CPlugFilePack &pack,
                              const std::string &path) {
    const std::string prefix = pack.PackName() + "\\";
    if (path.compare(0u, prefix.size(), prefix) == 0) {
        return path;
    }
    return prefix + path;
}

bool ParseSkinRemaps(
        const CPlugFilePack *pack,
        const unsigned char *bytes,
        u32 byteCount,
        u32 selectedAudienceClass,
        std::string_view replacementFolder,
        std::vector<GameSkinRemapRule> &rules) {
    BlockInfoDescriptorExternalRefs refs;
    if (bytes == nullptr || !refs.ParseGbx(bytes, byteCount) ||
        refs.ClassId() != TMNF_CLASS_CGameSkin) {
        return false;
    }
    if (pack != nullptr) refs.AttachInstalledPack(pack);

    BlockInfoSizeParseStream stream{};
    stream.bytes = bytes;
    stream.byteCount = byteCount;
    stream.offset = refs.BodyOffsetForFormatParser();

    u32 chunk = 0u;
    if (!stream.ReadU32(&chunk) ||
        chunk != static_cast<u32>(SkinArchiveChunk::Metadata) ||
        !stream.SkipString() || !stream.SkipString() ||
        !stream.ReadU32(&chunk) ||
        chunk != static_cast<u32>(SkinArchiveChunk::MaterialRemaps)) {
        return false;
    }
    u32 version = 0u;
    u32 ruleCount = 0u;
    if (!stream.ReadU8(&version) || version != 4u ||
        !stream.SkipString() || !stream.SkipString() ||
        !stream.SkipString() || !stream.ReadU8(&ruleCount) ||
        ruleCount > 128u) {
        return false;
    }

    for (u32 index = 0u; index < ruleCount; ++index) {
        u32 audienceClassId = 0u;
        u32 hasTarget = 0u;
        u32 packElementIndex = 0u;
        ArchiveNodeReference target = ArchiveNodeReference::Invalid();
        char replacementPrefix[96]{};
        if (!stream.ReadU32(&audienceClassId) ||
            !stream.ReadStringFixed(replacementPrefix,
                                    sizeof(replacementPrefix)) ||
            !stream.ReadU32(&hasTarget) ||
            !stream.ReadArchiveNodeRef(&target) ||
            !stream.ReadU32(&packElementIndex)) {
            return false;
        }
        if (packElementIndex != 0u) {
            return false;
        }
        if (hasTarget == 0u || audienceClassId != selectedAudienceClass) {
            continue;
        }
        bool loadable = false;
        std::optional<std::string> targetPath =
                ExternalPath(refs, target, loadable);
        if (!targetPath || targetPath->empty() ||
            replacementPrefix[0] == '\0') {
            continue;
        }
        try {
            rules.push_back({
                    audienceClassId,
                    loadable ? GameSkinRemapSourceKind::Fid
                             : GameSkinRemapSourceKind::FidsFolder,
                    std::move(*targetPath),
                    std::string(replacementFolder),
                    replacementPrefix});
        } catch (const std::bad_alloc &) {
            return false;
        }
    }
    return true;
}

bool LoadTerrainModifierRules(
        const CPlugFilePack &pack,
        const BlockInfoDescriptorExternalRefs &references,
        ArchiveNodeReference modifier,
        std::vector<GameSkinRemapRule> &rules) {
    char descriptorPath[CGameCtnReplayStaticSolidDescriptorPathCapacity]{};
    if (!references.PlainPathForReference(
                modifier, descriptorPath, sizeof(descriptorPath)) ||
        descriptorPath[0] == '\0') {
        return false;
    }

    ByteBuffer descriptorBytes;
    if (!ExtractPackPath(pack, descriptorPath, descriptorBytes) ||
        descriptorBytes.Empty() || descriptorBytes.Size() > UINT32_MAX) {
        return false;
    }
    BlockInfoDescriptorExternalRefs descriptorRefs;
    if (!descriptorRefs.ParseGbx(
                descriptorBytes.Data(),
                static_cast<u32>(descriptorBytes.Size())) ||
        descriptorRefs.ClassId() !=
                TMNF_CLASS_CGameCtnDecorationTerrainModifier ||
        !descriptorRefs.AttachInstalledPackRelativeTo(&pack,
                                                      descriptorPath)) {
        return false;
    }

    BlockInfoSizeParseStream stream{};
    stream.bytes = descriptorBytes.Data();
    stream.byteCount = static_cast<u32>(descriptorBytes.Size());
    stream.offset = descriptorRefs.BodyOffsetForFormatParser();
    u32 chunk = 0u;
    ArchiveNodeReference skin = ArchiveNodeReference::Invalid();
    char replacementFolder[CGameCtnReplayStaticSolidDescriptorPathCapacity]{};
    if (!stream.ReadU32(&chunk) ||
        chunk != DecorationTerrainModifierChunk ||
        !stream.ReadArchiveNodeRef(&skin) || !skin.IsValid() ||
        !stream.ReadStringFixed(replacementFolder,
                                sizeof(replacementFolder)) ||
        replacementFolder[0] == '\0') {
        return false;
    }

    char relativeSkinPath[CGameCtnReplayStaticSolidDescriptorPathCapacity]{};
    if (!descriptorRefs.PlainPathForReference(
                skin, relativeSkinPath, sizeof(relativeSkinPath)) ||
        relativeSkinPath[0] == '\0') {
        return false;
    }
    std::string skinPath;
    try {
        skinPath = PackQualifiedPath(pack, relativeSkinPath);
    } catch (const std::bad_alloc &) {
        return false;
    }
    ByteBuffer skinBytes;
    return ExtractPackPath(pack, skinPath, skinBytes) &&
           !skinBytes.Empty() && skinBytes.Size() <= UINT32_MAX &&
           ParseSkinRemaps(
                   &pack,
                   skinBytes.Data(),
                   static_cast<u32>(skinBytes.Size()),
                   TMNF_CLASS_CPlugMaterial,
                   replacementFolder,
                   rules);
}

std::optional<std::string> ReplacementMaterialPath(
        const GameSkinRemapRule &rule) {
    if (rule.replacementFolder.empty() ||
        rule.replacementPrefix.empty()) {
        return std::nullopt;
    }
    try {
        std::string path = rule.replacementFolder;
        if (path.back() != '\\') {
            path.push_back('\\');
        }
        path += rule.replacementPrefix;
        if (path.find(".Material.Gbx") == std::string::npos) {
            path += ".Material.Gbx";
        }
        return path;
    } catch (const std::bad_alloc &) {
        return std::nullopt;
    }
}

}  // namespace

bool DecodeGameSkinRemaps(
        const unsigned char *bytes,
        std::size_t byteCount,
        std::uint32_t audienceClassId,
        std::string_view replacementFolder,
        std::vector<GameSkinRemapRule> *remaps) {
    if (remaps == nullptr || byteCount > UINT32_MAX) return false;
    std::vector<GameSkinRemapRule> decoded;
    if (!ParseSkinRemaps(
                nullptr, bytes, static_cast<u32>(byteCount),
                audienceClassId, replacementFolder, decoded)) {
        return false;
    }
    *remaps = std::move(decoded);
    return true;
}

std::optional<std::string> ResolveGameSkinRemapPath(
        const CPlugFilePack &destinationPack,
        std::string_view resolvedSourcePlainPath,
        const std::vector<GameSkinRemapRule> &rules) {
    try {
        const std::string source =
                NormalizeLogicalFidPath(resolvedSourcePlainPath);
        if (source.empty()) return std::nullopt;

        // CSystemFidParameters::DoOneRemap, VA00429740: category 1 exact
        // FID rules are exhausted before category 9 folder rules.
        for (const GameSkinRemapRule &rule : rules) {
            if (rule.sourceKind != GameSkinRemapSourceKind::Fid ||
                rule.replacementPrefix.empty() ||
                NormalizeLogicalFidPath(rule.sourcePath) != source) {
                continue;
            }
            const auto target = RemapTargetLookupPath(rule, {});
            return target ? FindPackPathFromBaseNameAndClass(
                                    destinationPack, *target,
                                    rule.audienceClassId)
                          : std::nullopt;
        }
        for (const GameSkinRemapRule &rule : rules) {
            if (rule.sourceKind != GameSkinRemapSourceKind::FidsFolder ||
                rule.replacementPrefix.empty()) {
                continue;
            }
            const std::string folder = NormalizeLogicalFidPath(rule.sourcePath);
            const auto relative = RelativePathUnderFolder(source, folder);
            if (!relative) continue;
            const auto target = RemapTargetLookupPath(rule, *relative);
            return target ? FindPackPathFromBaseNameAndClass(
                                    destinationPack, *target,
                                    rule.audienceClassId)
                          : std::nullopt;
        }
    } catch (const std::bad_alloc &) {
        return std::nullopt;
    }
    return std::nullopt;
}

bool DecodeGameSkinImageRemaps(
        const unsigned char *bytes,
        std::size_t byteCount,
        std::vector<GameSkinImageRemap> *remaps) {
    if (remaps == nullptr || byteCount > UINT32_MAX) return false;
    std::vector<GameSkinRemapRule> rules;
    if (!DecodeGameSkinRemaps(
                bytes, byteCount, TMNF_CLASS_CPlugFileImg, {}, &rules)) {
        return false;
    }
    std::vector<GameSkinImageRemap> decoded;
    for (auto &rule : rules) {
        if (rule.sourceKind == GameSkinRemapSourceKind::Fid) {
            decoded.push_back({std::move(rule.sourcePath),
                               std::move(rule.replacementPrefix)});
        }
    }
    *remaps = std::move(decoded);
    return true;
}

bool DecodeCollectorSkinImageRemaps(
        const unsigned char *bytes,
        std::size_t byteCount,
        std::vector<GameSkinImageRemap> *remaps) {
    using TmnfFormat::ArchiveBinary::ReadU32LE;
    if (bytes == nullptr || remaps == nullptr || byteCount < 17u ||
        std::memcmp(bytes, "GBX", 3u) != 0 || bytes[3] != 6u ||
        bytes[4] != 0u || bytes[5] != 'B') {
        return false;
    }
    const std::size_t headerSize = ReadU32LE(bytes + 13u);
    if (headerSize == 0u) {
        remaps->clear();
        return true;
    }
    if (headerSize < 4u || headerSize > byteCount - 17u) return false;
    const std::size_t headerEnd = 17u + headerSize;
    const std::size_t count = ReadU32LE(bytes + 17u);
    if (count > (headerSize - 4u) / 8u) return false;
    std::size_t offset = 21u + count * 8u;
    const unsigned char *skin = nullptr;
    std::size_t skinSize = 0u;
    for (std::size_t index = 0u; index < count; ++index) {
        const auto *record = bytes + 21u + index * 8u;
        const std::size_t size = ReadU32LE(record + 4u) & 0x7fffffffu;
        if (size > headerEnd - offset) return false;
        if (ReadU32LE(record) == TMNF_CLASS_CGameSkin) {
            if (skin != nullptr) return false;
            skin = bytes + offset;
            skinSize = size;
        }
        offset += size;
    }
    if (offset != headerEnd) return false;
    std::vector<GameSkinImageRemap> decoded;
    if (skin != nullptr) {
        // CGameCtnArticle::Build reads 0x03031000 through
        // CGameSkin::SHeader::Archive. Header targets are full path strings,
        // unlike the external node references in the GameSkin body chunk.
        TmnfFormat::ClassicArchiveReader reader;
        std::uint8_t version = 0u, ruleCount = 0u;
        std::string metadata;
        if (!reader.Open(skin, skinSize, 0u) ||
            !reader.ReadU8(version) || version > 4u ||
            !reader.ReadString(metadata) ||
            (version != 0u &&
             (!reader.ReadString(metadata) || !reader.ReadString(metadata))) ||
            !reader.ReadU8(ruleCount)) {
            return false;
        }
        for (std::uint32_t index = 0u; index < ruleCount; ++index) {
            std::uint32_t audience = 0u, packElementIndex = 0u;
            GameSkinImageRemap rule;
            if (!reader.ReadU32(audience) ||
                !reader.ReadString(rule.replacementPrefix) ||
                !reader.ReadString(rule.sourcePath) ||
                (version >= 2u && !reader.ReadU32(packElementIndex))) {
                return false;
            }
            if (ruleCount == 1u && !rule.replacementPrefix.empty() &&
                rule.replacementPrefix.front() != '*' &&
                rule.replacementPrefix.back() != '\\') {
                rule.replacementPrefix.insert(rule.replacementPrefix.begin(), '*');
            }
            if (audience == TMNF_CLASS_CPlugFileImg && packElementIndex == 0u &&
                !rule.sourcePath.empty() && rule.sourcePath.back() != '\\' &&
                !rule.replacementPrefix.empty()) {
                decoded.push_back(std::move(rule));
            }
        }
        if ((version >= 4u && !reader.ReadString(metadata)) ||
            reader.Remaining() != 0u) {
            return false;
        }
    }
    *remaps = std::move(decoded);
    return true;
}

struct SkinMaterialRemapCatalog::Impl {
    std::vector<GameSkinRemapRule> rules;
    std::vector<GameSkinRemapRule> decorationRules;
};

SkinMaterialRemapCatalog::SkinMaterialRemapCatalog()
        : impl_(std::make_unique<Impl>()) {}

SkinMaterialRemapCatalog::~SkinMaterialRemapCatalog() = default;

bool SkinMaterialRemapCatalog::Load(const CPlugFilePack &pack) {
    CatalogCollectionArchive collection;
    if (!collection.Load(&pack, pack.PackName().c_str())) {
        impl_->rules.clear();
        return true;
    }
    std::vector<ArchiveNodeReference> modifiers;
    if (!ParseCollectionTerrainModifierRefs(collection, modifiers)) {
        return false;
    }
    std::vector<GameSkinRemapRule> rules;
    for (ArchiveNodeReference modifier : modifiers) {
        if (!LoadTerrainModifierRules(pack, collection.ExternalRefs(),
                                      modifier, rules)) {
            return false;
        }
    }
    impl_->rules = std::move(rules);
    return true;
}

bool SkinMaterialRemapCatalog::LoadDecoration(
        const CPlugFilePack &pack, const std::string &decorationPath) {
    ByteBuffer bytes;
    BlockInfoDescriptorExternalRefs references;
    if (!ExtractPackPath(pack, decorationPath, bytes) ||
        bytes.Size() > UINT32_MAX ||
        !references.ParseGbx(bytes.Data(), static_cast<u32>(bytes.Size())) ||
        references.ClassId() != TMNF_CLASS_CGameCtnDecoration ||
        !references.AttachInstalledPackRelativeTo(&pack,
                                                  decorationPath.c_str())) {
        return false;
    }
    std::vector<GameSkinRemapRule> rules;
    bool found = false;
    // CGameCtnDecoration::Chunk 0x03038015 stores the modified-terrain
    // skin (+108), independently of the collection's surface replacements.
    for (u32 offset = references.BodyOffsetForFormatParser();
         bytes.Size() >= 8u && offset <= bytes.Size() - 8u; ++offset) {
        if (TmnfFormat::ArchiveBinary::ReadU32LE(bytes.Data() + offset) !=
                0x03038015u) continue;
        BlockInfoSizeParseStream stream{};
        stream.bytes = bytes.Data();
        stream.byteCount = static_cast<u32>(bytes.Size());
        stream.offset = offset + 4u;
        ArchiveNodeReference modifier = ArchiveNodeReference::Invalid();
        if (!stream.ReadArchiveNodeRef(&modifier) || found) return false;
        found = true;
        if (modifier.IsValid() &&
            !LoadTerrainModifierRules(pack, references, modifier, rules)) {
            return false;
        }
    }
    impl_->decorationRules = std::move(rules);
    return true;
}

std::optional<DecorationTerrainModifierRemapPath>
SkinMaterialRemapCatalog::FindDecorationSkin(
        const std::string &sourceMaterialPath) const {
    for (const GameSkinRemapRule &rule : impl_->decorationRules) {
        if (!Matches(rule, sourceMaterialPath)) continue;
        auto target = ReplacementMaterialPath(rule);
        return target ? std::optional<DecorationTerrainModifierRemapPath>(
                                DecorationTerrainModifierRemapPath{
                                        std::move(*target)})
                      : std::nullopt;
    }
    return std::nullopt;
}

std::optional<DecorationTerrainModifierRemapPath>
SkinMaterialRemapCatalog::FindDecorationTerrainModifier(
        const std::string &sourceMaterialPath) const {
    for (const GameSkinRemapRule &rule : impl_->rules) {
        if (!Matches(rule, sourceMaterialPath)) {
            continue;
        }
        std::optional<std::string> target = ReplacementMaterialPath(rule);
        if (!target) {
            return std::nullopt;
        }
        return DecorationTerrainModifierRemapPath{std::move(*target)};
    }
    return std::nullopt;
}
