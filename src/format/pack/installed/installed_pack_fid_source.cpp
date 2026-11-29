#include "format/pack/installed/installed_pack_fid_source.h"

#include <stdexcept>
#include <vector>

#include "engine/core/fast_algo.h"
#include "engine/core/fast_string.h"
#include "engine/resources/system_engine.h"
#include "engine/resources/system_fid_file.h"
#include "engine/resources/system_fids.h"
#include "format/archive/asset_type_archive_codec.h"
#include "format/pack/installed/plug_file_pack.h"

CFastStringInt InstalledPackFidSource::HashFileName(const CFastStringInt &logicalName) {
    CFastString utf8;
    logicalName.GetUtf8(utf8, 0);
    for (u32 i = 0; i < utf8.Length(); ++i) {
        char &byte = utf8.MutableData()[i];
        if (byte >= 'A' && byte <= 'Z') byte = static_cast<char>(byte + ('a' - 'A'));
    }
    SNat128 digest;
    if (!CFastAlgo::ComputeMD5_Digest(utf8.Data(), utf8.Length(), digest))
        throw std::runtime_error("Cannot hash installed resource name");
    CFastStringInt result;
    constexpr char16_t hex[] = u"0123456789ABCDEF";
    const auto append = [&](u32 byte) { result.Concat(hex[byte & 15u]); result.Concat(hex[(byte >> 4u) & 15u]); };
    append(logicalName.Length());
    for (u32 word : digest.words)
        for (unsigned shift = 0u; shift < 32u; shift += 8u) append(word >> shift);
    return result;
}

struct InstalledPackFidSource::Impl final : CMwNod, CSystemFid::CLoader {
    CSystemEngine &engine;
    const CPlugFilePack &pack;
    CSystemFids *base;
    std::vector<CSystemFids *> folders;
    std::vector<CSystemFidFile *> files;
    bool changingLoader = false;

    Impl(CSystemEngine &engine, const CPlugFilePack &pack, CSystemFids *location)
        : engine(engine), pack(pack), base(location != nullptr ? location : engine.GetLocationData()),
          folders(pack.folders.size()), files(pack.files.size()) {
        if (base == nullptr) throw std::invalid_argument("Installed resources require a data location");
        for (const auto &folder : pack.folders)
            if (folder.parent != UINT32_MAX && folder.parent >= folders.size())
                throw std::invalid_argument("Invalid installed resource folder parent");
        for (const auto &file : pack.files)
            if (file.folderIndex != UINT32_MAX && file.folderIndex >= folders.size())
                throw std::invalid_argument("Invalid installed resource file folder");
    }

    static bool Connected(void *owner, CSystemFid *fid) {
        return static_cast<Impl *>(owner)->Connect(fid);
    }

    void Install() {
        CSystemEngine::Scope scope(engine);
        for (std::size_t i = 0; i < folders.size(); ++i) {
            const auto &entry = pack.folders[i];
            auto *parent = entry.parent == UINT32_MAX ? base : folders[entry.parent];
            if (parent == nullptr) continue;
            folders[i] = parent->FindOrAddLocationDown(CFastStringInt(entry.name.c_str()), nullptr, 0);
            folders[i]->MwAddDependant(this);
            folders[i]->RefreshVirtualRecursive(1);
        }
        changingLoader = true;
        bool lazy = false;
        for (std::size_t i = 0; i < files.size(); ++i) {
            const auto &entry = pack.files[i];
            if ((entry.flags & 2u) == 0u) { lazy = true; continue; }
            if ((entry.flags & 1u) != 0u) continue;
            auto *folder = entry.folderIndex == UINT32_MAX ? base : folders[entry.folderIndex];
            if (folder == nullptr) continue;
            auto *fid = engine.FindOrAddFidAt(folder, CFastStringInt(entry.name.c_str()));
            const auto previous = BoundIndex(fid);
            if (previous != UINT32_MAX) Dissociate(previous, fid);
            Associate(static_cast<u32>(i), fid);
        }
        changingLoader = false;
        if (lazy) engine.RegisterOnFidConnectedCallback(this, Connected);
    }

    ~Impl() override {
        CSystemEngine::Scope scope(engine);
        engine.UnregisterOnFidConnectedCallback(this, Connected);
        for (auto *folder : folders) if (folder != nullptr) folder->MwSubDependantSafe(this);
        changingLoader = true;
        for (u32 i = 0; i < files.size(); ++i) {
            auto *fid = files[i];
            if (fid == nullptr) continue;
            Dissociate(i, fid);
            engine.RemoveAndDeleteFid(fid);
        }
    }

    void MwIsKilled(CMwNod *node) override {
        for (auto &folder : folders) {
            if (folder == node) { folder = nullptr; return; }
        }
        CMwNod::MwIsKilled(node);
    }

    u32 BoundIndex(const CSystemFid *fid) const {
        if (fid == nullptr || fid->VirtualLoader() != this || fid->VirtualLoaderArgument() == 0u) return UINT32_MAX;
        const u32 index = fid->VirtualLoaderArgument() - 1u;
        return index < files.size() ? index : UINT32_MAX;
    }

    u32 Find(const CSystemFidFile &fid) const {
        if (fid.Location() == nullptr) return UINT32_MAX;
        CSystemFids::FolderChain chain;
        if (!fid.Location()->ComputeFolderChainToBase(base, chain)) return UINT32_MAX;
        u32 folder = UINT32_MAX;
        std::size_t depth = chain.size();
        for (u32 i = 0; i < folders.size() && depth != 0u; ++i) {
            if (folders[i] == chain[depth - 1u]) { folder = i; --depth; }
        }
        CFastStringInt relative;
        if (!fid.GetFullNameUpTo(relative, folder == UINT32_MAX ? base : folders[folder])) return UINT32_MAX;
        CFastStringInt hashed;
        for (u32 i = 0; i < pack.files.size(); ++i) {
            const auto &entry = pack.files[i];
            if (entry.folderIndex != folder) continue;
            const CFastStringInt name(entry.name.c_str());
            if ((entry.flags & 1u) != 0u) {
                if (hashed.Empty()) hashed = InstalledPackFidSource::HashFileName(relative);
                if (hashed.Length() == name.Length() && hashed.Compare(name.Param(), 0u) == 0) return i;
            } else if (relative.Length() == name.Length() && relative.CompareNoCase(name.Param(), 0u) == 0) return i;
        }
        return UINT32_MAX;
    }

    bool Connect(CSystemFid *fid) {
        auto *file = dynamic_cast<CSystemFidFile *>(fid);
        if (file == nullptr) return false;
        const u32 index = Find(*file);
        if (index == UINT32_MAX) return false;
        const u32 folder = pack.files[index].folderIndex;
        // Native lazy admission dereferences the folder descriptor. Root-only
        // lazy entries have no valid native descriptor and are not admitted.
        if (folder == UINT32_MAX || folders[folder] == nullptr) return false;
        Associate(index, file);
        return true;
    }

    void Associate(u32 index, CSystemFidFile *fid) {
        files[index] = fid;
        const auto &entry = pack.files[index];
        if (entry.uncompressedSize != 0u)
            fid->StoreFileMetadata(fid->FileExists(), fid->IsReadOnly() != 0, entry.uncompressedSize);
        fid->SetVirtualLoader(this, index + 1u);
        if (entry.classId != UINT32_MAX) fid->SetAssetType(TmnfFormat::AssetTypeArchiveCodec::Decode(entry.classId));
    }

    void Dissociate(u32 index, CSystemFidFile *fid) {
        files[index] = nullptr;
        fid->SetVirtualLoader(nullptr, 0u);
    }

    void OnLoaderOverriden(const CSystemFid *fid, CSystemFid::CLoader *) override {
        if (changingLoader) return;
        const u32 index = BoundIndex(fid);
        if (index == UINT32_MAX) return;
        changingLoader = true;
        Dissociate(index, const_cast<CSystemFidFile *>(static_cast<const CSystemFidFile *>(fid)));
        changingLoader = false;
    }

    void UpdateFidProps(CSystemFid *fid) const override {
        const u32 index = BoundIndex(fid);
        if (index != UINT32_MAX) {
            auto &file = *static_cast<CSystemFidFile *>(fid);
            file.StoreFileMetadata(file.FileExists(), true, pack.files[index].uncompressedSize);
        }
    }

    CSystemFid *GetRealFileOnDisk(CSystemFid *) const override { return nullptr; }

    CClassicBuffer *OpenBuffer(const CSystemFid *fid, CClassicBuffer::EMode mode, int) const override {
        const u32 index = BoundIndex(fid);
        if (index == UINT32_MAX || mode != CClassicBuffer::EMode::Read) return nullptr;
        char selected[4096];
        if (!pack.FileDescPlainPath(&pack.files[index], selected, sizeof(selected))) return nullptr;
        ByteBuffer bytes;
        if (!pack.ExtractPath(selected, &bytes) || bytes.Size() > UINT32_MAX) return nullptr;
        auto buffer = std::make_unique<CClassicBufferMemory>();
        if (!bytes.Empty() && !buffer->WriteAll(bytes.Data(), static_cast<u32>(bytes.Size()))) return nullptr;
        buffer->Reset();
        return buffer.release();
    }

    void CloseBuffer(const CSystemFid *, CClassicBuffer *buffer) const override { delete buffer; }
};

InstalledPackFidSource::InstalledPackFidSource(CSystemEngine &engine, const CPlugFilePack &pack, CSystemFids *location)
    : impl_(std::make_unique<Impl>(engine, pack, location)) { impl_->Install(); }
InstalledPackFidSource::~InstalledPackFidSource() = default;
bool InstalledPackFidSource::IsSelectedSource(const CSystemFid *fid, const char *selectedPath) const {
    const u32 index = impl_->BoundIndex(fid);
    return index != UINT32_MAX &&
            impl_->pack.FindFileDescByPath(selectedPath) == &impl_->pack.files[index];
}
CSystemFidFile *InstalledPackFidSource::Resolve(const CFastStringInt &logicalName) {
    CSystemEngine::Scope scope(impl_->engine);
    return impl_->engine.FindOrAddFidAt(impl_->base, logicalName);
}
