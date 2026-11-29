#include "engine/resources/system_pack_manager.h"
#include <algorithm>
#include <cstring>
#include <stdexcept>
#include <utility>

#include "engine/resources/system_fid_file.h"
#include "engine/resources/system_fids.h"
#include "engine/resources/system_file_name.h"
#include "engine/resources/system_manager_file.h"
CSystemPackManager::SQueueElem::SQueueElem(void) = default;
CSystemPackManager::SQueueElem::~SQueueElem(void) = default;

CSystemPackManager::CSystemPackManager(void) = default;

CSystemPackManager::~CSystemPackManager(void) {
    for (CMwNodRef<CSystemPackDesc> &descriptor : packDescs) {
        if (descriptor) {
            descriptor->manager = nullptr;
        }
    }
}

int CSystemPackManager::IsPackDescInCache(
        const CSystemPackDesc *packDesc) const {
    return packDesc != nullptr && CacheContainsBase(packDesc->CacheBase());
}

CSystemFidFile *CSystemPackManager::GetPackElem(
        CSystemPackDesc *packDesc,
        const CFastString &packElemName,
        unsigned long packElemIndex,
        CSystemFid *sourceFid,
        CMwNod *owner) {
    const bool special =
            packDesc != nullptr && packDesc->IsChecksumSpecial() != 0;
    const AssetType sourceType = sourceFid != nullptr
            ? sourceFid->GetAssetType()
            : AssetType::Unknown;
    const AssetAudience audience = sourceType == AssetType::Unknown
            ? AnyAssetAudience()
            : AssetAudience(sourceType);
    int missing = 0;
    CSystemFidFile *packElem = SimpleGetPackElem(
            packDesc, packElemName, audience, missing, 1);

    if (special && packDesc != nullptr && specialPackElementHandler) {
        packElem = specialPackElementHandler(*packDesc, owner, packElem);
    }

    CSystemFid *queuedFid = sourceFid;
    CSystemFidFile *retryResolvedFid = nullptr;
    if (packElem != nullptr) {
        return packElem;
    }
    if (sourceFid == nullptr) {
        queuedFid = nullptr;
    } else {
        int retryMissing = 0;
        retryResolvedFid = SimpleGetPackElem(
                packDesc, packElemName, audience,
                retryMissing, 0);
        if (retryResolvedFid != nullptr) {
            queuedFid = retryResolvedFid;
        }
    }

    if (missing == 0 && owner != nullptr && queuedFid != nullptr) {
        expectedPackElemsQueue.emplace();
        SQueueElem &entry = expectedPackElemsQueue.back();
        entry.packDesc.MwSetNod(packDesc);
        entry.packElemName = packElemName;
        entry.packElemIndex = packElemIndex;
        entry.fid.MwSetNod(queuedFid);
        entry.owner.MwSetNod(owner);
        entry.retryResolved = retryResolvedFid != nullptr;
    }
    return dynamic_cast<CSystemFidFile *>(queuedFid);
}

CSystemFidFile *CSystemPackManager::SimpleGetPackElem(
        CSystemPackDesc *packDesc,
        const CFastString &packElemName,
        const AssetAudience &audience,
        int &outMissing,
        int loadNow) {
    const char *rawName = packElemName.Data();
    const bool starName = rawName != nullptr && rawName[0] == '*';
    const SStringParam dot = {".", 1u};
    const bool dotName =
            packElemName.Length() == 1u &&
            packElemName.Compare(dot, 0u) == 0;
    const char *lookupName = starName ? rawName + 1 : rawName;
    CFastStringInt lookupWide;
    lookupWide.SetString({
        lookupName,
        lookupName != nullptr ? static_cast<u32>(std::strlen(lookupName)) : 0u,
    });

    if (packDesc == nullptr) {
        if (!looseFileResolver) {
            outMissing = 1;
            return nullptr;
        }
        CSystemFidFile *resolved = looseFileResolver(lookupWide, audience);
        outMissing = resolved == nullptr;
        return resolved;
    }

    (void)loadNow;

    CSystemFids *contentsFids = nullptr;
    CSystemFid *contentsFid = nullptr;
    packDesc->GetContents(contentsFids, contentsFid);
    if (contentsFids != nullptr) {
        auto *resolved = dynamic_cast<CSystemFidFile *>(
                contentsFids->FindFidFromBaseName(
                        lookupWide, audience));
        outMissing = resolved == nullptr;
        if (resolved != nullptr) {
            packDesc->TouchLastTimeOfUse();
        }
        return resolved;
    }
    if (contentsFid == nullptr) {
        outMissing = 1;
        return nullptr;
    }
    if ((!starName && !dotName) ||
        !contentsFid->MatchesAudience(audience)) {
        outMissing = 1;
        return nullptr;
    }
    outMissing = 0;
    packDesc->TouchLastTimeOfUse();
    return dynamic_cast<CSystemFidFile *>(contentsFid);
}

CSystemPackDesc *CSystemPackManager::AddPackDesc(
        const SNat128 &checksum,
        const CFastStringInt &name,
        CSystemFidFile *fid,
        SSystemTime *time,
        int flags) {
    if (checksum.IsNull()) {
        if (flags != 0) {
            for (const CMwNodRef<CSystemPackDesc> &descriptor : packDescs) {
                if (descriptor->checksum.IsNull() &&
                    descriptor->name.Length() == name.Length() &&
                    descriptor->name.CompareNoCase(name.Param(), 0u) == 0) {
                    return descriptor.Get();
                }
            }
        }
    } else {
        for (const CMwNodRef<CSystemPackDesc> &descriptor : packDescs) {
            if (descriptor->checksum == checksum) {
                if (descriptor->SourceFid() == fid) {
                    return descriptor.Get();
                }
                // Native 0x0043d670 tests only the first checksum match.
                break;
            }
        }
    }
    CMwNodRef<CSystemPackDesc> descriptor(
            new CSystemPackDesc(checksum, name, fid, time));
    CSystemPackDesc *result = descriptor.Get();
    result->manager = this;
    packDescs.push_back(std::move(descriptor));
    MarkDirty();
    return result;
}

CSystemPackDesc *CSystemPackManager::FindPackDesc(CSystemFidFile *fid) const {
    if (fid != nullptr) {
        for (const auto &descriptor : packDescs) {
            if (descriptor->ReferencesFid(fid)) return descriptor.Get();
        }
    }
    return nullptr;
}

int CSystemPackManager::CanComputeChecksum(const CFastStringInt &filename) {
    return !CSystemFileName::IsExtension(filename, ".LightMap.zip");
}

void CSystemPackManager::GetPackNameFromFid(
        CSystemFidFile *fid, CFastStringInt &name) const {
    name.Clear();
    if (fid == nullptr || fid->Location() == nullptr) return;
    for (CSystemFids *base : {userRoot, dataRoot}) {
        if (base != nullptr && fid->Location()->GetRoot() == base->GetRoot() &&
            fid->GetFullNameUpTo(name, base)) {
            return;
        }
        name.Clear();
    }
}

void CSystemPackManager::ExtractNameFromFileNameInCache(
        const CFastStringInt &filename, CFastStringInt &name) {
    if (filename.Length() <= 33u) {
        name.Clear();
        return;
    }
    CFastString ascii;
    filename.GetAscii(ascii);
    const u32 length = filename.Length() - 33u;
    if (length < ascii.Length()) {
        ascii.Assign(ascii.View().substr(ascii.Length() - length));
    }
    name.SetEscaped(ascii);
}

CSystemPackDesc *CSystemPackManager::AddPackDesc(
        CSystemFidFile *fid, const SNat128 *suppliedChecksum) {
    if (fid == nullptr) return nullptr;
    if (CSystemPackDesc *existing = FindPackDesc(fid)) return existing;
    SNat128 checksum;
    if (suppliedChecksum != nullptr) {
        checksum = *suppliedChecksum;
    } else if (CanComputeChecksum(fid->FileName()) &&
               !CSystemPackDesc::ComputeChecksum(*fid, checksum)) {
        // Native leaves an indeterminate checksum on read failure. Reject
        // registration rather than inventing a descriptor identity from it.
        throw std::runtime_error("Cannot read source-file checksum for pack registration");
    }
    CFastStringInt name;
    if (cacheDir && fid->Location() == &cacheDir->get()) {
        ExtractNameFromFileNameInCache(fid->FileName(), name);
    } else {
        GetPackNameFromFid(fid, name);
    }
    return AddPackDesc(checksum, name, fid, nullptr, 1);
}

CSystemPackDesc *CSystemPackManager::FindOrAddPackDesc(
        const SNat128 &checksum,
        const CFastStringInt &name) {
    if (checksum.IsNull()) {
        if (CSystemPackDesc *descriptor = FindPackDesc(name, 1)) {
            return descriptor;
        }
    } else if (CSystemPackDesc *descriptor = FindPackDesc(checksum, name)) {
        return descriptor;
    }
    return AddPackDesc(checksum, name, nullptr, nullptr, 0);
}

CSystemPackDesc *CSystemPackManager::FindPackDesc(
        const SNat128 &checksum) const {
    return FindPackDesc(checksum, CFastStringInt{});
}

CSystemPackDesc *CSystemPackManager::FindPackDesc(
        const SNat128 &checksum,
        const CFastStringInt &name) const {
    if (checksum.IsNull()) {
        return nullptr;
    }
    CSystemPackDesc *fallback = nullptr;
    for (const CMwNodRef<CSystemPackDesc> &descriptor : packDescs) {
        if (!(descriptor->checksum == checksum) ||
            (!name.Empty() &&
             (descriptor->name.Length() != name.Length() ||
              descriptor->name.CompareNoCase(name.Param(), 0u) != 0))) {
            continue;
        }
        // Native 0x0043c6d0 prefers non-cache, then cached, then unresolved FIDs.
        if (descriptor->HasSourceFid()) {
            if (!IsPackDescInCache(descriptor.Get())) {
                return descriptor.Get();
            }
            if (fallback == nullptr || !fallback->HasSourceFid()) {
                fallback = descriptor.Get();
            }
        } else if (fallback == nullptr) {
            fallback = descriptor.Get();
        }
    }
    return fallback;
}

void CSystemPackManager::NormalizeUrl(CFastString &url) {
    std::string normalized(url.View());
    const auto first = normalized.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) {
        url.Assign({});
        return;
    }
    normalized = normalized.substr(first,
            normalized.find_last_not_of(" \t\r\n") - first + 1u);
    normalized.erase(std::remove(normalized.begin(), normalized.end(), '\r'), normalized.end());
    normalized.erase(std::remove(normalized.begin(), normalized.end(), '\n'), normalized.end());
    url.Assign(normalized);
}

CSystemPackDesc *CSystemPackManager::FindPackDesc(
        const CFastStringInt &name,
        int allowUnresolved) const {
    return FindPackDescFromNameAndUrl(name, CFastString::s_Null, allowUnresolved);
}

CSystemPackDesc *CSystemPackManager::FindPackDescFromNameAndUrl(
        const CFastStringInt &name,
        const CFastString &queryUrl,
        int allowUnresolved) const {
    if (name.Empty()) {
        return nullptr;
    }
    CFastString url(queryUrl);
    NormalizeUrl(url);
    CSystemPackDesc *priority = nullptr;
    std::vector<CSystemPackDesc *> matching, withoutUrl;
    for (const CMwNodRef<CSystemPackDesc> &descriptor : packDescs) {
        if ((!allowUnresolved && !descriptor->HasSourceFid()) ||
            descriptor->name.Length() != name.Length() ||
            descriptor->name.CompareNoCase(name.Param(), 0u) != 0) {
            continue;
        }
        if (descriptor->IsChecksumSpecial()) {
            return descriptor.Get();
        }
        if (descriptor->nameSelectionPriority != 0u) {
            priority = descriptor.Get();
        }
        if (url.Empty() || url.View() == descriptor->url.View()) {
            matching.push_back(descriptor.Get());
        } else if (descriptor->url.Empty()) {
            withoutUrl.push_back(descriptor.Get());
        }
    }
    if (priority != nullptr) {
        return priority;
    }
    const auto &candidates = matching.empty() ? withoutUrl : matching;
    if (candidates.empty()) {
        return nullptr;
    }
    CSystemPackDesc *selected = candidates.front();
    if (candidates.size() == 1u) {
        return selected;
    }
    CFastStringInt shortName;
    CSystemFileName::ExtractShortName(name, shortName);
    std::uint64_t newest = 0u;
    for (CSystemPackDesc *descriptor : candidates) {
        CSystemFidFile *fid = descriptor->SourceFid();
        if (fid == nullptr) {
            continue;
        }
        if (shortName.Length() == fid->FileName().Length() &&
            shortName.CompareNoCase(fid->FileName().Param(), 0u) == 0) {
            return descriptor;
        }
        CFastStringInt fullName;
        fid->GetFullName(fullName, 0, 0);
        std::uint64_t time;
        if (!CSystemManagerFile::GetTimeWrite(fullName, time)) {
            // Native leaves an indeterminate time on failure. Do not invent one.
            throw std::runtime_error("Cannot read source-file time for pack selection");
        }
        if (newest < time) {
            newest = time;
            selected = descriptor;
        }
    }
    return selected;
}

void CSystemPackManager::SetCacheDir(CSystemFidsFolder *directory) {
    if (directory == nullptr) {
        cacheDir.reset();
    } else {
        cacheDir = *directory;
    }
}

void CSystemPackManager::SetStorageRoots(
        CSystemFids *user,
        CSystemFids *data,
        CSystemFids *shared) {
    userRoot = user;
    dataRoot = data;
    sharedRoot = shared;
}

void CSystemPackManager::SetSpecialPackElementHandler(
        std::function<CSystemFidFile *(
                CSystemPackDesc &, CMwNod *, CSystemFidFile *)> handler) {
    specialPackElementHandler = std::move(handler);
}

void CSystemPackManager::SetLooseFileResolver(
        std::function<CSystemFidFile *(
                const CFastStringInt &,
                const AssetAudience &)> resolver) {
    looseFileResolver = std::move(resolver);
}

bool CSystemPackManager::IsDirty(void) const {
    return dirty;
}

std::uint64_t CSystemPackManager::UseSequence(void) const {
    return useSequence;
}
