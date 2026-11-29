#pragma once

#include <memory>

#include "engine/resources/asset_type.h"
#include "engine/core/engine_types.h"
#include "engine/core/fast_string.h"
#include "engine/core/mw_id.h"
#include "engine/rendering/plug.h"
struct CSystemFidFile;
struct CSystemFid;
struct CClassicBuffer;

struct CPlugFile : CPlug {
    struct SPlugFileType {
        CFastString extension;

        SPlugFileType(void);
        ~SPlugFileType(void);
    };

    CPlugFile(void);
    ~CPlugFile(void) override;
    virtual int Import(CSystemFid *source);
    virtual int ImportFromBuffer(CClassicBuffer &buffer);
    virtual int CreateDefaultWhenImportFailed(void);
    static u32 GetClassIdFromFileName(const CFastStringInt &filename);
    static const char *GetFileFullExtFromClassId(u32 classId);
    static std::unique_ptr<CPlugFile> CreateFromFid(CSystemFidFile *fid);
    static AssetType GetAssetTypeFromFileName(
            const CFastStringInt &filename);
    static AssetType GetAssetTypeFromFid(CSystemFidFile *fid);
};

struct CPlugFileSnd : CPlugFile {
};
