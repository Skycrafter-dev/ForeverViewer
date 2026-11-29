#include "engine/resources/system_manager_file.h"
#include "engine/resources/system_file_operations.h"
#include "engine/resources/system_fid_file.h"
#include "engine/resources/system_fid_memory.h"
#include "engine/resources/system_fids.h"
#include <algorithm>
CSystemManagerFile::CSystemManagerFile(void) = default;

CSystemManagerFile::~CSystemManagerFile(void) = default;

CSystemFidsFolder *CSystemManagerFile::CreateFidsFolder(void) const {
    return DoCreateFidsFolder();
}

CSystemFidFile *CSystemManagerFile::CreateFidFile(void) const {
    CSystemFidFile *fid = DoCreateFidFile();
    if (fid != nullptr) fid->archiveFlags = 1u;
    return fid;
}

CSystemFidFile *CSystemManagerFile::CreateFidResourceFile(void) const {
    CSystemFidFile *fid = DoCreateFidFile();
    if (fid != nullptr) {
        fid->archiveFlags = 5u;
    }
    return fid;
}

CSystemFidMemory *CSystemManagerFile::CreateFidMemory(void) const {
    return new CSystemFidMemory();
}

CSystemFid *CSystemManagerFile::CreateFidFromType(
        CSystemFid::EFidType type) const {
    switch (type) {
        case CSystemFid::FidType_File:
            return CreateFidFile();
        case CSystemFid::FidType_Memory:
            return CreateFidMemory();
        case CSystemFid::FidType_ResourceFile:
            return CreateFidResourceFile();
    }
    return nullptr;
}

CSystemFid *CSystemManagerFile::CreateFidFromArchiveFlags(u32 flags) const {
    if ((flags & 1u) == 0u) return CreateFidMemory();
    CSystemFidFile *fid = DoCreateFidFile();
    if (fid != nullptr) fid->archiveFlags = flags;
    return fid;
}

CSystemFidsFolder *CSystemManagerFile::DoCreateFidsFolder(void) const {
    return new CSystemFidsFolder();
}

CSystemFidFile *CSystemManagerFile::DoCreateFidFile(void) const {
    return new CSystemFidFile();
}

bool CSystemManagerFile::IsFileExists(const CFastStringInt &fullName) {
    const auto *operations = tmnf::platform::GetSystemFileOperations();
    if (operations == nullptr) return false;
    const auto attributes = operations->ReadAttributes(fullName);
    return attributes.exists && !attributes.directory;
}

bool CSystemManagerFile::IsFolderExists(const CFastStringInt &fullName) {
    const auto *operations = tmnf::platform::GetSystemFileOperations();
    if (operations == nullptr) return false;
    // 00433b20: cap first, then subtract for the ORIGINAL trailing backslash.
    auto length = std::min(fullName.Length(), 259u);
    if (!fullName.Empty() && fullName.View().back() == u'\\') --length;
    CFastStringInt prepared;
    prepared.SetString(SStringParamInt(fullName.View().substr(0, length)));
    const auto attributes = operations->ReadAttributes(prepared);
    return attributes.exists && attributes.directory;
}

int CSystemManagerFile::UpdateFidProps(
        CSystemFidFile *fid,
        const CFastStringInt &fullName) {
    if (fid == nullptr) {
        return 1;
    }
    const tmnf::platform::SystemFileOperations *operations =
            tmnf::platform::GetSystemFileOperations();
    const tmnf::platform::SystemFileMetadata metadata = operations != nullptr
            ? operations->ReadMetadata(fullName)
            : tmnf::platform::SystemFileMetadata{};
    fid->StoreFileMetadata(
            metadata.exists, metadata.readOnly, metadata.byteSize);
    return 1;
}

int CSystemManagerFile::GetTimeWrite(
        const CFastStringInt &fullName,
        std::uint64_t &outTime) {
    const auto *operations = tmnf::platform::GetSystemFileOperations();
    if (operations == nullptr) {
        return 0;
    }
    const auto time = operations->ReadWriteTime(fullName);
    if (!time) {
        return 0;
    }
    outTime = *time;
    return 1;
}
