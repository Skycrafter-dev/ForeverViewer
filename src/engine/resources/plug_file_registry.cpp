#include "engine/resources/plug_file.h"
#include <array>

#include "engine/resources/system_fid_file.h"
#include "engine/resources/system_file_name.h"
#include "engine/resources/plug_file_gpu.h"
#include "engine/resources/plug_file_img.h"

namespace {
struct RegisteredFileType {
    u32 classId;
    const char *extension;
};
// CPlugFile::StaticInit, 0083a000: both lookups use the first registered match.
constexpr RegisteredFileType registeredTypes[]{
    {0x09022000u, ".jpg"}, {0x09022000u, ".jpeg"},
    {0x09023000u, ".tga"}, {0x09024000u, ".dds"},
    {0x0903d000u, ".png"}, {0x09032000u, ".avi"},
    {0x0905f000u, ".bik"}, {0x09031000u, ".wav"},
    {0x0905a000u, ".ogg"}, {0x0905a000u, ".mux"},
    {0x09042000u, ".vsh.txt"}, {0x09042000u, ".vsh.cry"},
    {0x09045000u, ".psh.txt"}, {0x09045000u, ".psh.cry"},
    {0x09041000u, ".text.txt"}, {0x09041000u, ".text.cry"},
    {0x09041000u, ".script.txt"}, {0x09041000u, ".script.cry"},
    {0x09041000u, ".vpp.txt"}, {0x09041000u, ".vpp.cry"},
    {0x09074000u, ".vhlsl.txt"}, {0x09074000u, ".vhlsl.cry"},
    {0x09077000u, ".phlsl.txt"}, {0x09077000u, ".phlsl.cry"},
    {0x09041000u, ".txt"}, {0x09041000u, ".cry"},
    {0x09041000u, ".mpj.txt"}, {0x09041000u, ".mpj.cry"},
    {0x09084000u, ".zip"}, {0x0902d000u, ".ttf"},
    {0x0902d000u, ".fnt"}, {0x0902d000u, ".ttc"},
    {0x09055000u, ".mo"}, {0x09094000u, ".fx"},
    {0x09099000u, ".obj"}, {0x0909b000u, ".3ds"},
    {0x09019000u, ".pak"},
};
}

CPlug::CPlug(void) = default;
CPlug::~CPlug(void) = default;
CPlugFile::CPlugFile(void) = default;
CPlugFile::~CPlugFile(void) = default;

CPlugFile::SPlugFileType::SPlugFileType(void) = default;

CPlugFile::SPlugFileType::~SPlugFileType(void) = default;

u32 CPlugFile::GetClassIdFromFileName(const CFastStringInt &filename) {
    for (const auto &type : registeredTypes)
        if (CSystemFileName::IsExtension(filename, type.extension)) return type.classId;
    return 0xffffffffu;
}

const char *CPlugFile::GetFileFullExtFromClassId(u32 classId) {
    for (const auto &type : registeredTypes)
        if (type.classId == classId) return type.extension;
    return ".unknown";
}

std::unique_ptr<CPlugFile> CPlugFile::CreateFromFid(CSystemFidFile *fid) {
    auto *loadable = fid != nullptr ? dynamic_cast<CSystemFidFile *>(fid->ParametrizedGetLoadableFid()) : nullptr;
    if (loadable == nullptr) return nullptr;
    const auto classId = GetClassIdFromFileName(loadable->FileName());
    if (classId == 0x09041000u) return std::make_unique<CPlugFileText>();
    if (classId == 0x09023000u) return std::make_unique<CPlugFileTga>();
    if (classId == 0x09024000u) return std::make_unique<CPlugFileDds>();
    return CPlugFileGPU::Create(classId, fid);
}

AssetType CPlugFile::GetAssetTypeFromFileName(
        const CFastStringInt &filename) {
    switch (GetClassIdFromFileName(filename)) {
    case 0x09041000u: return AssetType::PlugFileText;
    case 0x09045000u: return AssetType::PlugFilePsh;
    case 0x09074000u: return AssetType::PlugFileVHlsl;
    case 0x09077000u: return AssetType::PlugFilePHlsl;
    default: break;
    }
    struct RegisteredFileFormat {
        const char *extension;
        AssetType type;
    };
    static constexpr std::array<RegisteredFileFormat, 8> formats{{
        {".zip", AssetType::PlugFileZip},
        {".bik", AssetType::PlugFileBink},
        {".dds", AssetType::PlugFileImg},
        {".tga", AssetType::PlugFileImg},
        {".png", AssetType::PlugFileImg},
        {".jpg", AssetType::PlugFileImg},
        {".jpeg", AssetType::PlugFileImg},
        {".bmp", AssetType::PlugFileImg},
    }};
    for (const RegisteredFileFormat &format : formats) {
        if (CSystemFileName::IsExtension(
                    filename, format.extension) != 0) {
            return format.type;
        }
    }
    return AssetType::Unknown;
}

AssetType CPlugFile::GetAssetTypeFromFid(CSystemFidFile *fid) {
    if (fid == nullptr) {
        return AssetType::Unknown;
    }

    CSystemFidFile *loadableFid = dynamic_cast<CSystemFidFile *>(
            fid->ParametrizedGetLoadableFid());
    return loadableFid != nullptr
            ? GetAssetTypeFromFileName(loadableFid->FileName())
            : AssetType::Unknown;
}
