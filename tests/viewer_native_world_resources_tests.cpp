#include "app/viewer/native_world_resources.h"
#include <foreverviewer/assets.h>
#include "engine/resources/system_engine.h"
#include "engine/resources/system_fid_file.h"
#include "engine/resources/system_fids.h"
#include "engine/resources/plug_file_img.h"
#include "engine/rendering/plug_bitmap.h"
#include "engine/rendering/plug_bitmap_render.h"
#include "format/archive/system_archive_nod.h"
#include "format/pack/installed/installed_pack_fid_source.h"
#include "format/pack/installed/plug_file_pack.h"
#include "platform/native/native_system_file_operations.h"

#include <chrono>
#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>

namespace {
std::size_t checks = 0;
void Check(bool condition, const char *message) {
    ++checks;
    if (!condition) throw std::runtime_error(message);
}
CFastStringInt Wide(std::istringstream &row) {
    std::string word;
    Check(bool(row >> word), "Missing native string");
    CFastStringInt result;
    if (word == "-") return result;
    Check(word.size() % 4 == 0, "Invalid native UTF-16");
    for (std::size_t i = 0; i < word.size(); i += 4)
        result.Concat(std::stoul(word.substr(i, 4), nullptr, 16));
    return result;
}
void Paths(CSystemEngine &engine, const CFastStringInt &name,
           const CFastStringInt &physical, const CFastStringInt &logical) {
    auto *fid = engine.FindOrAddFidAt(engine.GetLocationData(), name);
    Check(fid != nullptr && fid->UsesDefaultFileLoader(), "Unmapped file must retain the disk loader");
    CFastStringInt actual;
    fid->GetFullName(actual, 0, 0);
    Check(actual.View() == physical.View(), "Native physical data path");
    fid->GetFullName(actual, 1, 0);
    Check(actual.View() == logical.View(), "Native logical data identity");
}
void NativePaths(const char *path) {
    std::ifstream input(path);
    Check(bool(input), "Missing native path fixture");
    std::string line;
    unsigned rows = 0;
    while (std::getline(input, line)) {
        if (line.empty() || line[0] == '#') continue;
        std::istringstream row(line);
        char kind; unsigned rootId, nameId;
        Check(bool(row >> kind >> rootId >> nameId) && kind == 'P', "Native path record");
        const auto root = Wide(row), name = Wide(row), physical = Wide(row), logical = Wide(row);
        CSystemEngine engine;
        CSystemEngine::Scope scope(engine);
        CSystemFidsDrive *drive = nullptr;
        CFastStringInt relative;
        Check(engine.FindDriveAndRelName(CFastStringInt(":data:\\"), drive, relative) && drive,
              "Data drive selection");
        drive->SetDriveName(root);
        engine.SetLocationDataShortName(CFastStringInt("GameData\\"));
        Paths(engine, name, physical, logical);
        if (rootId >= 3 && rootId != 6 &&
                std::filesystem::path(root.String()).is_absolute()) {
            CFastString utf8;
            root.GetUtf8(utf8, 0);
            foreverviewer::NativeWorldResources::Options options;
            options.installationDirectory = std::filesystem::u8path(utf8.String());
            foreverviewer::NativeWorldResources owner({}, options);
            auto retained = owner.Enter();
            Paths(*CSystemEngine::GetCurrent(), name, physical, logical);
        }
        ++rows;
    }
    Check(rows == 48, "Complete native path corpus");
}
struct Directory {
    std::filesystem::path path;
    Directory() {
        const auto serial = std::chrono::steady_clock::now().time_since_epoch().count();
        path = std::filesystem::temp_directory_path() /
                std::filesystem::u8path("fv loose data \xc3\xa9 " + std::to_string(serial));
        Check(std::filesystem::create_directory(path), "Private test directory");
    }
    ~Directory() { std::error_code error; std::filesystem::remove_all(path, error); }
};
std::vector<unsigned char> Tga(unsigned seed) {
    std::vector<unsigned char> bytes(18 + 8 * 4 * 4);
    bytes[2] = 2; bytes[12] = 8; bytes[14] = 4; bytes[16] = 32; bytes[17] = 8;
    for (std::size_t i = 18; i < bytes.size(); ++i) bytes[i] = static_cast<unsigned char>(seed + 17 * i);
    return bytes;
}
void Save(const std::filesystem::path &path, const std::vector<unsigned char> &bytes) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream output(path, std::ios::binary);
    output.write(reinterpret_cast<const char *>(bytes.data()), bytes.size());
    Check(bool(output), "Disk fixture write");
}
CMwNodRef<CPlugFileImg> Load(CSystemEngine &engine, const char *name, bool disk) {
    auto *fid = engine.FindOrAddFidAt(engine.GetLocationData(), CFastStringInt(name));
    Check(fid && bool(fid->UsesDefaultFileLoader()) == disk, "Disk versus pack provider");
    CMwNod *raw = nullptr;
    Check(CSystemArchiveNod::LoadFromFid(raw, fid, CSystemArchiveNod::Archive_Default), "Image resource admission");
    CMwNodRef<CMwNod> loaded(raw);
    auto *image = dynamic_cast<CPlugFileImg *>(raw);
    Check(image != nullptr && image->fid == fid, "Image FID ownership");
    return CMwNodRef<CPlugFileImg>(image);
}
void Pixels(CPlugFileImg &image, const std::vector<unsigned char> &bytes) {
    Check(image.Width() == 8 && image.Height() == 4 && image.IsInSystemMemory(), "Loose image dimensions and residency");
    for (unsigned y = 0; y < 4; ++y) for (unsigned x = 0; x < 8; ++x)
        Check(std::memcmp(image.GetPixel(x, y), bytes.data() + 18 + (y * 8 + x) * 4, 4) == 0,
              "Imported image bytes");
}
void DiskAndPack() {
    Directory directory;
    const auto loose = Tga(7), packed = Tga(91);
    Save(directory.path / "GameData/Collection/Loose.tga", loose);
    Save(directory.path / "GameData/Collection/Override.tga", loose);
    Save(directory.path / "GameData/Collection/Hashed.tga", loose);
    auto pack = std::make_shared<CPlugFilePack>();
    pack->folders = {{UINT32_MAX, "Collection\\"}};
    for (unsigned hashed = 0; hashed < 2; ++hashed) {
        CPlugFileFidContainer_SFileDesc file;
        file.folderIndex = 0; file.name = hashed ? "Hashed.tga" : "Override.tga";
        if (hashed) {
            CFastString encoded;
            InstalledPackFidSource::HashFileName(CFastStringInt(file.name.c_str())).GetUtf8(encoded, 0);
            file.name = encoded.String();
        }
        file.classId = 0x09023000u;
        file.flags = CPlugFileFidContainer_SFileDesc::ForceNoCryptFlag | hashed;
        file.offsetRel = static_cast<u32>(pack->bytes.Size());
        file.uncompressedSize = file.compressedSize = static_cast<u32>(packed.size());
        Check(pack->bytes.Append(packed.data(), packed.size()), "Pack fixture bytes");
        pack->files.push_back(std::move(file));
    }
    foreverviewer::NativeWorldResources::Options options;
    options.installationDirectory = directory.path;
    foreverviewer::NativeWorldResources owner({{pack, false}}, options);
    auto scope = owner.Enter();
    auto &engine = *CSystemEngine::GetCurrent();
    const auto previousTexels = CPlugFileImg::s_EnableLoadTexels;
    CPlugFileImg::s_EnableLoadTexels = 1;
    auto image = Load(engine, "Collection\\Loose.tga", true);
    Pixels(*image, loose);
    Check(Load(engine, "Collection\\Loose.tga", true).Get() == image.Get(), "Loose FID cache identity");
    for (const char *path : {"Collection\\Override.tga", "Collection\\Hashed.tga"}) {
        auto overrideImage = Load(engine, path, false);
        Pixels(*overrideImage, packed);
    }
    auto missing = Load(engine, "Collection\\Missing.tga", true);
    Check(missing->Width() == 8 && missing->Height() == 8, "Native missing-file fallback retained");
    CPlugFileImg::s_EnableLoadTexels = previousTexels;
}
void Installed(const char *packsPath, const char *proofPath) {
    std::string error;
    const auto install = foreverviewer::assets::FindInstall(packsPath, &error);
    Check(bool(install), error.c_str());
    const auto files = foreverviewer::assets::OpenInstall(*install);
    auto owner = foreverviewer::NativeWorldResources::OpenInstalled(*files, {"Rally", "Speed"}, {}, &error);
    Check(bool(owner), error.c_str());
    auto scope = owner->Enter();
    auto &engine = *CSystemEngine::GetCurrent();
    CPlugFileImg::s_EnableLoadTexels = 1;
    for (const char *collection : {"Rally", "Speed"}) {
        const auto path = std::string(collection) + "\\Media\\Texture\\Image\\WaterFog.tga";
        auto image = Load(engine, path.c_str(), true);
        const auto proof = std::filesystem::path(proofPath) / (std::string("O2-") + collection);
        std::ifstream input(proof.string() + "-pixels.bin", std::ios::binary);
        u32 expected[4]{};
        input.read(reinterpret_cast<char *>(expected), sizeof expected);
        Check(bool(input) && image->Width() == expected[0] && image->Height() == expected[1] &&
              image->Depth() == expected[2] && image->NativeLayout().flags == expected[3], "Native installed image metadata");
        for (unsigned y = 0; y < image->Height(); ++y) for (unsigned x = 0; x < image->Width(); ++x) {
            unsigned char pixel[4]{};
            input.read(reinterpret_cast<char *>(pixel), 4);
            if (input && std::memcmp(image->GetPixel(x, y), pixel, 4) != 0) {
                u32 actual = 0, native = 0;
                std::memcpy(&actual, image->GetPixel(x, y), 4);
                std::memcpy(&native, pixel, 4);
                std::cerr << collection << " pixel " << x << ',' << y << " actual=" << std::hex
                          << actual << " native=" << native << std::dec << '\n';
            }
            Check(bool(input) && std::memcmp(image->GetPixel(x, y), pixel, 4) == 0, "Native installed texels");
        }
        auto *bitmap = new CPlugBitmap;
        bitmap->SetImage(image.Get());
        CPlugBitmapRenderWater render;
        render.BitmapClearSet(bitmap, {0, 0});
        std::ifstream samples(proof.string() + "-samples.tsv");
        u32 u, v, color;
        unsigned count = 0;
        while (samples >> std::hex >> u >> v >> color) {
            GmVec2 uv;
            std::memcpy(&uv.x, &u, 4); std::memcpy(&uv.y, &v, 4);
            Check(render.BitmapClearSetUV(uv) && render.ClearColor() == color, "Native installed clear sampling");
            ++count;
        }
        Check(count == 65536, "Full installed sampling corpus");
    }
}
}
int main(int argc, char **argv) {
    try {
        Check(argc == 2 || argc == 4, "Expected native path fixture and optional installed corpus");
        tmnf::platform::InstallNativeSystemFileOperations();
        NativePaths(argv[1]);
        DiskAndPack();
        if (argc == 4) Installed(argv[2], argv[3]);
        std::cout << checks << " native resource checks passed\n";
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
