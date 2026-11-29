#include "engine/resources/system_pack_desc.h"
#include "engine/core/fast_algo.h"
#include "engine/resources/plug_file_zip.h"
#include "engine/resources/system_fid.h"
#include "engine/resources/system_fid_file.h"
#include "engine/resources/system_fids.h"
#include "engine/resources/system_file_name.h"
#include "engine/resources/system_pack_manager.h"
namespace {

constexpr SNat128 SpecialPackChecksum{{1u, 0u, 0u, 0u}};

void AvoidSpecialChecksum(SNat128 &checksum) {
    if (checksum == SpecialPackChecksum) {
        checksum.words[0] = 2u;
        checksum.words[1] = 0u;
    }
}

}

bool CSystemPackDesc::ComputeChecksum(
        const CSystemFid &fid, SNat128 &checksum) {
    const bool complete = fid.ComputeMd5(checksum, UINT32_MAX);
    AvoidSpecialChecksum(checksum);
    return complete;
}

bool CSystemPackDesc::ComputeChecksum(
        const void *bytes, u32 byteCount, SNat128 &checksum) {
    const bool complete = CFastAlgo::ComputeMD5_Digest(bytes, byteCount, checksum);
    AvoidSpecialChecksum(checksum);
    return complete;
}

CSystemPackDesc::CSystemPackDesc(
        const SNat128 &packChecksum,
        const CFastStringInt &packName,
        CSystemFidFile *packFid,
        SSystemTime *time)
        : checksum(packChecksum), name(packName) {
    (void)time;
    CSystemFileName::Normalize(name, 0);
    if (packFid != nullptr) {
        sourceFid = *packFid;
        defaultFolder = packFid->Location();
    }
}

CSystemPackDesc::~CSystemPackDesc(void) = default;

int CSystemPackDesc::IsChecksumSpecial(void) const {
    return checksum == SpecialPackChecksum;
}

int CSystemPackDesc::CanSetURL(void) const {
    if (defaultFolder == nullptr) {
        return 1;
    }
    if (manager == nullptr) {
        return 0;
    }
    if (manager->cacheDir && defaultFolder == &manager->cacheDir->get()) {
        return 1;
    }
    const CSystemFids *root = defaultFolder->GetRoot();
    if (root == manager->sharedRoot) {
        return 1;
    }
    if (root == manager->dataRoot) {
        return 0;
    }
    return root != manager->userRoot || locatorFid != nullptr;
}

void CSystemPackDesc::SetURL(const CFastString &value) {
    if (CanSetURL()) {
        url = value;
        CSystemPackManager::NormalizeUrl(url);
    }
}

void CSystemPackDesc::TouchLastTimeOfUse(void) {
    if (manager == nullptr) {
        ++lastUseSequence;
        return;
    }
    lastUseSequence = manager->NotePackUse();
    manager->MarkDirty();
}

bool CSystemPackDesc::HasSourceFid(void) const {
    return sourceFid.has_value();
}

bool CSystemPackDesc::ReferencesFid(const CSystemFid *candidate) const {
    return SourceFid() == candidate;
}

CSystemFids *CSystemPackDesc::CacheBase(void) const {
    if (CSystemFidFile *fid = SourceFid()) {
        return fid->Location();
    }
    return defaultFolder;
}

int CSystemPackDesc::PackFidIsZip(void) const {
    CSystemFidFile *fid = SourceFid();
    return fid != nullptr &&
           CSystemFileName::IsExtension(fid->FileName(), ".zip") != 0;
}

void CSystemPackDesc::GetContents(
        CSystemFids *&outFids,
        CSystemFid *&outFid) {
    outFids = nullptr;
    outFid = nullptr;
    CSystemFidFile *fid = SourceFid();
    if (fid == nullptr) {
        return;
    }
    if (contents) {
        outFids = contents->ContentsFolder();
        return;
    }
    if (!PackFidIsZip()) {
        outFid = fid;
        return;
    }

    CMwNod *loadedNod = nullptr;
    if (fid->LoadNode(loadedNod) == 0) {
        return;
    }
    (contents.MwSetNod((dynamic_cast<CPlugFileZip *>(loadedNod))));
    if (!contents) {
        return;
    }
    if (contents->ContentsMissing()) {
        contents->InstallFids(fid->Location(), 1);
    }
    outFids = contents->ContentsFolder();
}
