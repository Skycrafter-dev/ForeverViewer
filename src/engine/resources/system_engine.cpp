#include "engine/resources/system_engine.h"
#include <algorithm>
#include <stdexcept>

#include "engine/resources/system_fid.h"
#include "engine/resources/system_fid_file.h"
#include "engine/resources/system_fid_memory.h"
#include "engine/resources/system_fid_parameters.h"
#include "engine/resources/system_fids.h"
#include "engine/resources/system_manager_file.h"
CSystemPackManager *CSystemEngine::s_PackManager = nullptr;

namespace {
thread_local CSystemEngine *currentSystemEngine = nullptr;
}

CSystemEngine::Scope::Scope(CSystemEngine &engine)
        : previous(currentSystemEngine) {
    currentSystemEngine = &engine;
}

CSystemEngine::Scope::~Scope() {
    currentSystemEngine = previous;
}

CSystemEngine *CSystemEngine::GetCurrent(void) {
    return currentSystemEngine;
}

CSystemManagerFile &CSystemEngine::GetManagerFile(void) {
    return *managerFile;
}

void CSystemEngine::RegisterOnFidConnectedCallback(void *owner, FidConnectedCallback callback) {
    if (callback == nullptr) throw std::invalid_argument("FID callback must be callable");
    UnregisterOnFidConnectedCallback(owner, callback);
    fidConnectedCallbacks.push_back({owner, callback});
}

void CSystemEngine::UnregisterOnFidConnectedCallback(void *owner, FidConnectedCallback callback) {
    const auto found = std::find_if(fidConnectedCallbacks.begin(), fidConnectedCallbacks.end(),
            [&](const auto &entry) { return entry.owner == owner && entry.callback == callback; });
    if (found != fidConnectedCallbacks.end()) fidConnectedCallbacks.erase(found);
}

void CSystemEngine::OnFidConnected(CSystemFid *fid) {
    // 0041c240: the newest registration that accepts the FID wins.
    for (std::size_t index = fidConnectedCallbacks.size(); index != 0u;) {
        --index;
        if (index >= fidConnectedCallbacks.size()) continue;
        const auto entry = fidConnectedCallbacks[index];
        if (entry.callback(entry.owner, fid)) break;
    }
}

CMwEngine::CMwEngine(void) = default;
CMwEngine::~CMwEngine(void) = default;

CSystemEngine::CSystemEngine(void)
        : managerFile(std::make_unique<CSystemManagerFile>()),
          locationBuffer(std::make_unique<CSystemFids>()) {
    for (std::unique_ptr<CSystemFidsDrive> &drive : drives) {
        drive = std::make_unique<CSystemFidsDrive>();
    }
    for (std::unique_ptr<CSystemFidsDrive> &drive : drives) {
        drive->SetLogicalPrefix(GetDriveName(drive.get()));
    }
}

CSystemEngine::~CSystemEngine(void) = default;

void CSystemEngine::UnbindFidNod(CMwNod *nod, CSystemFid *fid) {
    if (nod != nullptr && fid != nullptr) {
        fid->DetachNod(nod);
    }
}

void CSystemEngine::UnbindFid(CMwNod *nod) {
    if (nod != nullptr && nod->fid != nullptr) {
        UnbindFidNod(nod, nod->fid);
    }
}

void CSystemEngine::BindFidNod(CMwNod *nod, CSystemFid *fid) {
    if (nod == nullptr || fid == nullptr) {
        return;
    }
    if (nod->fid != nullptr) {
        UnbindFidNod(nod, nod->fid);
    }
    fid->SetNod(nod);
}

CSystemFids *CSystemEngine::GetLocationBuffer(void) {
    return locationBuffer.get();
}

CSystemFids *CSystemEngine::GetLocationData(void) {
    return locationData;
}

void CSystemEngine::SetLocationDataShortName(const CFastStringInt &name) {
    locationData = drives[2]->FindOrAddLocationDown(name, nullptr, 0);
}

CSystemFidFile *CSystemEngine::FindOrAddFidAt(
        CSystemFids *location,
        const CFastStringInt &filename,
        int *created) {
    std::unique_ptr<CSystemFidFile> candidate(managerFile->CreateFidFile());
    if (location != nullptr) {
        candidate->SetFileName(filename);
        location->ConnectLeave(candidate.get());
        candidate->ConcatLocation(0);
    } else {
        CSystemFidsDrive *drive = nullptr;
        CFastStringInt relative;
        if (FindDriveAndRelName(filename, drive, relative)) {
            candidate->SetFileName(relative);
            drive->ConnectLeave(candidate.get());
            candidate->ConcatLocation(0);
        } else {
            if (locationData == nullptr) {
                throw std::logic_error("relative FID admission requires a data location");
            }
            candidate->SetFileName(filename);
            locationData->ConnectLeave(candidate.get());
            candidate->MergeLocation(0);
        }
    }
    CSystemFidFile *existing = FindFidFile(candidate.get());
    if (created != nullptr) *created = existing == nullptr;
    if (existing != nullptr) return existing;
    candidate->ConcatLocation(1);
    CSystemFidFile *result = candidate.get();
    result->Location()->AdoptRegisteredLeave(std::move(candidate));
    return result;
}

void CSystemEngine::DetachBuffer(CClassicBufferMemory *memoryBuffer) {
    CSystemFids *bufferLocation = GetLocationBuffer();
    if (bufferLocation == nullptr) {
        return;
    }
    CSystemFidMemory *matchingFid = nullptr;
    for (const auto &entry : bufferLocation->leaves) {
        CSystemFid *candidate = entry.Get();
        auto *memoryFid = dynamic_cast<CSystemFidMemory *>(candidate);
        if (memoryFid != nullptr &&
            memoryFid->MemoryBuffer() == memoryBuffer) {
            matchingFid = memoryFid;
            break;
        }
    }
    if (matchingFid == nullptr) {
        return;
    }
    std::unique_ptr<CSystemFid> ownedFid =
            bufferLocation->ReleaseOwnedLeave(matchingFid);
    if (ownedFid == nullptr) {
        bufferLocation->RemoveLeaveSafe(matchingFid);
    }
    if (matchingFid->nod != nullptr) {
        UnbindFidNod(matchingFid->nod, matchingFid);
    }
    if (ownedFid == nullptr) {
        delete matchingFid;
    }
}

void CSystemEngine::AddFidNod(
        CMwNod *nod,
        CSystemFid *fid,
        const CSystemFidParameters &params) {
    if (fid == nullptr || fid->GetNod(params) != nullptr) {
        return;
    }
    BindFidNod(nod, fid);
    fid->parameters = params;
    if (fid->location != nullptr) {
        fid->location->AddLeaveIfNot(fid);
    }
}

CSystemFidFile *CSystemEngine::FindMatchingFileFid(
        CSystemFids *location,
        CSystemFidFile *fid) {
    if (location == nullptr) {
        return nullptr;
    }
    const auto found = std::find_if(
            location->leaves.begin(), location->leaves.end(),
            [fid](const auto &entry) {
                CSystemFid *candidate = entry.Get();
                return candidate != nullptr && candidate->IsEqualFid(fid);
            });
    return found != location->leaves.end()
            ? dynamic_cast<CSystemFidFile *>(found->Get())
            : nullptr;
}

CSystemFid *CSystemEngine::FindMatchingFid(
        CSystemFids *location,
        CSystemFid *fid) {
    if (location == nullptr) {
        return nullptr;
    }
    const auto found = std::find_if(
            location->leaves.begin(), location->leaves.end(),
            [fid](const auto &entry) {
                CSystemFid *candidate = entry.Get();
                return candidate != nullptr && candidate->IsEqualFid(fid);
            });
    return found != location->leaves.end() ? found->Get() : nullptr;
}

void CSystemEngine::RemoveFid(CSystemFid *fid) {
    if (fid == nullptr) {
        return;
    }
    if (fid->location != nullptr) {
        fid->location->RemoveLeaveSafe(fid);
    }
    UnbindFid(fid->nod);
}

CSystemFidFile *CSystemEngine::FindFidFile(CSystemFidFile *fid) {
    return fid != nullptr ? FindMatchingFileFid(fid->location, fid) : nullptr;
}

CSystemFid *CSystemEngine::FindFid(CSystemFid *fid) {
    if (fid == nullptr) {
        return nullptr;
    }
    if (auto *fileFid = dynamic_cast<CSystemFidFile *>(fid)) {
        return fileFid->IsResourceFile()
                ? FindFidResource(fileFid)
                : FindFidFile(fileFid);
    }
    return FindMatchingFid(fid->location, fid);
}

CSystemFidFile *CSystemEngine::FindFid(
        CSystemFids *location,
        const CFastStringInt &filename,
        int findWay) {
    (void)findWay;
    if (location != nullptr) {
        return dynamic_cast<CSystemFidFile *>(
                location->FindFid(
                        filename,
                        findWay,
                        CSystemFids::FindWay_ChildrenOnly));
    }
    CFastStringInt relativeName;
    CSystemFidsDrive *drive = nullptr;
    return FindDriveAndRelName(filename, drive, relativeName) != 0
            ? dynamic_cast<CSystemFidFile *>(
                      drive->FindFid(
                              relativeName,
                              findWay,
                              CSystemFids::FindWay_ChildrenOnly))
            : nullptr;
}

CSystemFidFile *CSystemEngine::FindFidFromBaseName(
        CSystemFids *location,
        const CFastStringInt &filename,
        const AssetAudience &audience) {
    if (location != nullptr) {
        return dynamic_cast<CSystemFidFile *>(
                location->FindFidFromBaseName(filename, audience));
    }
    CFastStringInt relativeName;
    CSystemFidsDrive *drive = nullptr;
    return FindDriveAndRelName(filename, drive, relativeName) != 0
            ? dynamic_cast<CSystemFidFile *>(
                      drive->FindFidFromBaseName(
                              relativeName, audience))
            : nullptr;
}
