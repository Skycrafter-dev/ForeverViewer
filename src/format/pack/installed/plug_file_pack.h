#ifndef TMNF_PLUG_FILE_PACK_H
#define TMNF_PLUG_FILE_PACK_H

#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "format/pack/installed/byte_buffer.h"
#include "engine/core/engine_types.h"

class InstalledPackKeyCatalog;

int CommitArchiveFeedbackExtraction(
        ByteBuffer &&decoded,
        int readerError,
        ByteBuffer *out);

struct CPlugFilePackFolderDesc {
    u32 parent = 0xffffffffu;
    std::string name;
};

struct CPlugFileFidContainer_SFileDesc {
    static constexpr std::uint64_t CompressionFlagsMask = UINT64_C(0x3c);
    static constexpr std::uint64_t PublicFileFlag =
            UINT64_C(0x2000000000000);
    static constexpr std::uint64_t ForceNoCryptFlag =
            UINT64_C(0x4000000000000);

    u32 folderIndex = 0u;
    std::string name;
    u32 uncompressedSize = 0u;
    u32 compressedSize = 0u;
    u32 offsetRel = 0u;
    u32 classId = 0u;
    std::uint64_t flags = 0u;

    int IsCompressed() const;
    int IsPublicFile() const;
    int ForceNoCrypt() const;
    int IsEncryptedPayload() const;
    u32 PackedPayloadByteCount() const;
    int IsDefaultVehicleTuningsPath(const char *selectedPath) const;
    int ShouldTryStreamFeedbackExtraction(const char *selectedPath) const;
};

// A pack's archive bytes: its own copy, or bytes shared with their owner
// (a pack file is tens of MB; every reader of one file can share them).
class PackBytes {
public:
    const unsigned char *Data() const { return data_; }
    std::size_t Size() const { return size_; }
    bool Empty() const { return size_ == 0u; }
    void Clear() {
        owner_.reset();
        data_ = nullptr;
        size_ = 0u;
    }
    bool Copy(const void *bytes, std::size_t byteCount);
    // A new owned copy holding these bytes followed by `bytes`.
    bool Append(const void *bytes, std::size_t byteCount);
    void Share(std::shared_ptr<const void> owner, const void *bytes, std::size_t byteCount) {
        owner_ = std::move(owner);
        data_ = static_cast<const unsigned char *>(bytes);
        size_ = byteCount;
    }

private:
    std::shared_ptr<const void> owner_;
    const unsigned char *data_ = nullptr;
    std::size_t size_ = 0u;
};

// Installed-pack reader over its archive bytes, with format-local path routing.
struct CPlugFilePack {
    PackBytes bytes;
    SNat128 key;
    u32 dataStart = 0u;
    std::vector<CPlugFilePackFolderDesc> folders;
    std::vector<CPlugFileFidContainer_SFileDesc> files;

private:
    int PayloadOffset(
            const CPlugFileFidContainer_SFileDesc &file,
            std::size_t *payloadOffsetOut) const;
    int ReadPackedPayload(
            const CPlugFileFidContainer_SFileDesc &file,
            std::size_t payloadOffset,
            u32 payloadByteCount,
            unsigned char *payloadOut) const;
    int ExtractPathWithPackedPayload(
            const CPlugFileFidContainer_SFileDesc &file,
            ByteBuffer *out) const;
    int ExtractPathWithPackedPayloadUncached(
            const CPlugFileFidContainer_SFileDesc &file,
            ByteBuffer *out) const;
    int ExtractPathWithStreamFeedback(
            const CPlugFileFidContainer_SFileDesc *file,
            const char *selectedPath,
            ByteBuffer *out) const;

public:
    CPlugFilePack();
    virtual ~CPlugFilePack();
    CPlugFilePack(const CPlugFilePack &) = delete;
    CPlugFilePack &operator=(const CPlugFilePack &) = delete;
    int IsCrypted(void) const;
    const std::string &PackName(void) const;
    static int ComputeKey(const char *keyString, SNat128 &keyOut);
    int LoadHeadersFromMemory();
    int OpenFromMemory(
            const void *pakBytes,
            std::size_t pakByteCount,
            const void *packlistBytes,
            std::size_t packlistByteCount);
    int OpenFromMemory(
            const void *pakBytes,
            std::size_t pakByteCount,
            const void *packlistBytes,
            std::size_t packlistByteCount,
            const char *packName);
    int OpenFromMemory(
            const void *pakBytes,
            std::size_t pakByteCount,
            const InstalledPackKeyCatalog &keyCatalog,
            const char *packName);
    // As OpenFromMemory, reading the bytes in place: `owner` keeps them alive.
    int OpenShared(
            std::shared_ptr<const void> owner,
            const void *pakBytes,
            std::size_t pakByteCount,
            const InstalledPackKeyCatalog &keyCatalog,
            const char *packName);
    void FreeLoadedPack();
    int FolderPathRecursive(
            u32 folderIndex, char *out, std::size_t outSize) const;
    int FileDescPlainPath(
            const CPlugFileFidContainer_SFileDesc *file,
            char *out,
            std::size_t outSize) const;
    int FileDescPathMatches(
            const CPlugFileFidContainer_SFileDesc *file,
            const char *selectedPath) const;
    const CPlugFileFidContainer_SFileDesc *FindFileDescByPath(
            const char *selectedPath) const;
    int SelectedPathForPlainRef(
            const char *plainPath,
            char *out,
            std::size_t outSize) const;
    int ExtractPath(const char *selectedPath, ByteBuffer *out) const;
    int ExtractPathWithStreamFeedbackStrict(
            const char *selectedPath,
            ByteBuffer *out) const;
    int ExtractReferenceTablePrefix(
            const char *selectedPath,
            ByteBuffer *out) const;

private:
    // Maps each file's plain path to its index in files, so path lookups do
    // not rebuild every path in the pack.
    int BuildPathIndex();

    std::string packName_;
    std::unordered_map<std::string, u32> pathIndex_;
    std::size_t indexedFileCount_ = 0u;
    // Files extracted already (decrypted and inflated), by their entry in
    // files: a scene load reads the same few hundred files thousands of
    // times. Up to ExtractedCacheBytes; cleared when the pack is freed.
    static constexpr std::size_t ExtractedCacheBytes = 256u << 20u;
    mutable std::mutex extractedMutex_;
    mutable std::unordered_map<const CPlugFileFidContainer_SFileDesc *, std::vector<unsigned char>> extracted_;
    mutable std::size_t extractedBytes_ = 0u;
};

#endif
