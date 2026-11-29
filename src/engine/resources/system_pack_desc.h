#pragma once

#include <functional>
#include <optional>

#include "engine/core/cmw_nod.h"
#include "engine/core/engine_types.h"
#include "engine/core/fast_string.h"
#include "engine/resources/plug_file_zip.h"
#include "engine/resources/system_fid_file.h"
struct CSystemFid;
struct CSystemFids;
struct CSystemPackManager;
struct SSystemTime;

struct CSystemPackDesc : CMwNod {
    static bool ComputeChecksum(const CSystemFid &fid, SNat128 &checksum);
    static bool ComputeChecksum(const void *bytes, u32 byteCount, SNat128 &checksum);
    int IsChecksumSpecial(void) const;
    int CanSetURL(void) const;
    void SetURL(const CFastString &url);
    void TouchLastTimeOfUse(void);
    void GetContents(CSystemFids *&outFids, CSystemFid *&outFid);

    bool HasSourceFid(void) const;
    bool ReferencesFid(const CSystemFid *fid) const;

private:
    friend struct CSystemPackManager;

    CSystemPackDesc(
            const SNat128 &checksum,
            const CFastStringInt &name,
            CSystemFidFile *fid,
            SSystemTime *time);
    ~CSystemPackDesc(void) override;

    SNat128 checksum;
    CFastStringInt name;
    CFastString url;
    std::optional<std::reference_wrapper<CSystemFidFile>> sourceFid;
    CSystemFids *defaultFolder = nullptr;
    CSystemFidFile *locatorFid = nullptr;
    // Native +0x54 is a selector input; its lifecycle is not implemented yet.
    std::uint32_t nameSelectionPriority = 0u;
    CMwNodRef<CPlugFileZip> contents;
    std::uint64_t lastUseSequence = 0u;
    CSystemPackManager *manager = nullptr;

    CSystemFids *CacheBase(void) const;
    CSystemFidFile *SourceFid(void) const {
        return sourceFid.has_value() ? &sourceFid->get() : nullptr;
    }
    int PackFidIsZip(void) const;
};
