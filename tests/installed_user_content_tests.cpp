#include "app/viewer/installed_user_content.h"
#include "app/viewer/block_skin_images.h"
#include "format/config/player_profile_gbx_reader.h"
#include "format/compression/lzo1x.h"

#include <foreverviewer/assets.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <zlib.h>

namespace {

namespace assets = foreverviewer::assets;

// A minimal install: Packs/packlist.dat next to GameData.
std::shared_ptr<const assets::Provider> OpenTestInstall(
        const std::filesystem::path &gameData) {
    std::error_code error;
    std::filesystem::create_directories(gameData.parent_path() / "Packs", error);
    std::ofstream(gameData.parent_path() / "Packs" / "packlist.dat").put('p');
    const auto install = assets::FindInstall(gameData, nullptr);
    return install ? assets::OpenInstall(*install) : nullptr;
}

void AppendU32(std::vector<unsigned char> &bytes, std::uint32_t value) {
    for (unsigned shift = 0u; shift < 32u; shift += 8u)
        bytes.push_back(static_cast<unsigned char>(value >> shift));
}

void AppendString(std::vector<unsigned char> &bytes, const std::string &value) {
    AppendU32(bytes, static_cast<std::uint32_t>(value.size()));
    bytes.insert(bytes.end(), value.begin(), value.end());
}

void AppendU16(std::vector<unsigned char> &bytes, std::uint16_t value) {
    bytes.push_back(static_cast<unsigned char>(value));
    bytes.push_back(static_cast<unsigned char>(value >> 8u));
}

void WriteSkinZip(const std::filesystem::path &path) {
    std::vector<unsigned char> bytes, directory;
    const std::vector<std::string> names{
            "ImageOverlay.dds", "Folder/Image.dds", "Image.txt",
            "IMAGE.dds", "Aux/Normal.tga", "JpegImage.JPEG"};
    for (const auto &name : names) {
        const std::uint32_t offset = static_cast<std::uint32_t>(bytes.size());
        const std::string contents = "pixels:" + name;
        const auto size = static_cast<std::uint32_t>(contents.size());
        const auto crc = static_cast<std::uint32_t>(crc32(
                0u, reinterpret_cast<const Bytef *>(contents.data()), size));
        AppendU32(bytes, 0x04034b50u);
        AppendU16(bytes, 20u);
        for (unsigned index = 0u; index < 4u; ++index) AppendU16(bytes, 0u);
        AppendU32(bytes, crc);
        AppendU32(bytes, size);
        AppendU32(bytes, size);
        AppendU16(bytes, static_cast<std::uint16_t>(name.size()));
        AppendU16(bytes, 0u);
        bytes.insert(bytes.end(), name.begin(), name.end());
        bytes.insert(bytes.end(), contents.begin(), contents.end());
        AppendU32(directory, 0x02014b50u);
        AppendU16(directory, 20u);
        AppendU16(directory, 20u);
        for (unsigned index = 0u; index < 4u; ++index) AppendU16(directory, 0u);
        AppendU32(directory, crc);
        AppendU32(directory, size);
        AppendU32(directory, size);
        AppendU16(directory, static_cast<std::uint16_t>(name.size()));
        for (unsigned index = 0u; index < 4u; ++index) AppendU16(directory, 0u);
        AppendU32(directory, 0u);
        AppendU32(directory, offset);
        directory.insert(directory.end(), name.begin(), name.end());
    }
    const auto offset = static_cast<std::uint32_t>(bytes.size());
    bytes.insert(bytes.end(), directory.begin(), directory.end());
    AppendU32(bytes, 0x06054b50u);
    AppendU16(bytes, 0u);
    AppendU16(bytes, 0u);
    AppendU16(bytes, static_cast<std::uint16_t>(names.size()));
    AppendU16(bytes, static_cast<std::uint16_t>(names.size()));
    AppendU32(bytes, static_cast<std::uint32_t>(directory.size()));
    AppendU32(bytes, offset);
    AppendU16(bytes, 0u);
    std::ofstream output(path, std::ios::binary);
    output.write(reinterpret_cast<const char *>(bytes.data()), bytes.size());
}

bool TestBlockSkinImageBindings() {
    namespace sandbox = forevervalidator::experimental;
    const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto root = std::filesystem::temp_directory_path() /
            ("foreverviewer-block-skins-" + std::to_string(nonce));
    const auto gameData = root / "drive_c" / "GameData";
    const auto skin = gameData / "Skins" / "Paint.zip";
    const auto otherSkin = gameData / "Skins" / "Other.zip";
    const auto raceAd = gameData / "Interface" / "Advertising" /
            "Any+Advertisement#RaceAd2x1B.dds";
    std::filesystem::create_directories(skin.parent_path());
    std::filesystem::create_directories(raceAd.parent_path());
    WriteSkinZip(skin);
    WriteSkinZip(otherSkin);
    std::ofstream(raceAd, std::ios::binary) << "race-ad-b";
    const auto provider = OpenTestInstall(gameData);
    if (!provider) {
        std::cerr << "test install was not found\n";
        return false;
    }
    const assets::Provider &files = *provider;
    const assets::GameFile skinFile(files, assets::Area::GameData, "Skins\\Paint.zip");
    std::vector<unsigned char> image;
    std::string entry;
    bool okay = foreverviewer::ExtractZipImageByBaseName(
            skinFile, "Image", &image, &entry) && entry == "IMAGE.dds" &&
            std::string(image.begin(), image.end()) == "pixels:IMAGE.dds";
    okay &= foreverviewer::ExtractZipImageByBaseName(
            skinFile, "AUX\\normal", &image, &entry) && entry == "Aux/Normal.tga";
    okay &= !foreverviewer::ExtractZipImageByBaseName(
            skinFile, "Imag", &image, &entry);
    const std::string skinText = "gamedata:Skins\\Paint.zip";
    const std::string otherSkinText = "gamedata:Skins\\Other.zip";
    const std::string raceAdText =
            "gamedata:Interface\\Advertising\\Any+Advertisement#RaceAd2x1B.dds";
    sandbox::PhysicsSandboxRenderScene scene;
    sandbox::PhysicsSandboxRenderMaterial material;
    material.sourcePath = "Environment\\Fabric.Material.Gbx";
    material.shaderFlags = 0x1234u;
    sandbox::PhysicsSandboxMaterialBitmap diffuse;
    diffuse.samplerName = "Diffuse";
    diffuse.imageSourcePath = "Environment\\Images\\Fabric.dds";
    diffuse.archivedSamplerFlags = 0x121605u;
    sandbox::PhysicsSandboxMaterialBitmap normal = diffuse;
    normal.samplerName = "Normal";
    normal.imageSourcePath = "Environment\\Images\\Normal.dds";
    sandbox::PhysicsSandboxMaterialBitmap other = diffuse;
    other.samplerName = "Specular";
    other.imageSourcePath = "Environment\\Images\\Other.dds";
    material.bitmaps = {diffuse, normal, other};
    scene.materials.push_back(material);
    sandbox::PhysicsSandboxRenderInstance instance;
    instance.provenance.blockSkinPath = "Skins\\Paint.zip";
    instance.provenance.blockSkinImageRemaps = {
            {"environment/images/fabric.dds", "*Image"},
            {"Environment\\Images\\Normal.dds", "Aux\\Normal"}};
    scene.instances.assign(8u, instance);
    scene.instances[2].provenance.blockSkinPath = "Skins\\Other.zip";
    scene.instances[3].provenance.blockSkinImageRemaps.clear();
    scene.instances[4].provenance.blockSkinPath = "Skins\\Missing.zip";
    scene.instances[5].dynamicVehicle = true;
    scene.instances[6].provenance.blockSkinPath =
            "Skins\\Any\\Advertisement\\Advert2.zip";
    scene.instances[6].provenance.blockSkinImageRemaps.clear();
    scene.instances[6].materialIndex = 0u;
    scene.instances[7] = scene.instances[6];
    scene.instances[7].provenance.blockSkinPath =
            "Skins\\Any\\Advertisement\\Advert4.zip";
    scene.materials[0].bitmaps[2].imageSourcePath =
            "Interface\\Media\\Texture\\Image\\Advertisement.dds";
    foreverviewer::ApplyInstalledBlockSkinImages(&scene, files);
    okay &= scene.materials.size() == 4u &&
            scene.instances[0].materialIndex == 1u &&
            scene.instances[1].materialIndex == 1u &&
            scene.instances[2].materialIndex == 2u &&
            scene.instances[3].materialIndex == 0u &&
            scene.instances[4].materialIndex == 0u &&
            scene.instances[5].materialIndex == 0u &&
            scene.instances[6].materialIndex == 3u &&
            scene.instances[7].materialIndex == 0u;
    if (scene.materials.size() == 4u) {
        const auto &bound = scene.materials[1];
        okay &= bound.sourcePath == material.sourcePath &&
                bound.shaderFlags == material.shaderFlags &&
                bound.bitmaps[0].imageSourcePath == diffuse.imageSourcePath &&
                bound.bitmaps[0].archivedSamplerFlags == diffuse.archivedSamplerFlags &&
                bound.bitmaps[0].replacementImage &&
                bound.bitmaps[0].replacementImage->path == skinText &&
                bound.bitmaps[0].replacementImage->archiveEntry == "IMAGE.dds" &&
                bound.bitmaps[1].replacementImage &&
                bound.bitmaps[1].replacementImage->archiveEntry == "Aux/Normal.tga" &&
                !bound.bitmaps[2].replacementImage &&
                !scene.materials[0].bitmaps[0].replacementImage &&
                scene.materials[2].bitmaps[0].replacementImage &&
                scene.materials[2].bitmaps[0].replacementImage->path == otherSkinText;
        okay &= scene.materials[3].bitmaps[2].replacementImage &&
                scene.materials[3].bitmaps[2].replacementImage->path ==
                        raceAdText &&
                !scene.materials[3].bitmaps[0].replacementImage;
    }
    auto provenance = instance.provenance;
    auto projector = foreverviewer::ResolveInstalledBlockSkinImage(
            files, provenance, diffuse.imageSourcePath);
    okay &= projector && projector->path == skinText && projector->archiveEntry == "IMAGE.dds";
    okay &= !foreverviewer::ResolveInstalledBlockSkinImage(
            files, provenance, "Environment\\Images\\NotFabric.dds");
    {
        auto jpegScene = scene;
        jpegScene.materials = {material};
        jpegScene.instances = {instance};
        jpegScene.instances[0].provenance.blockSkinImageRemaps[0].replacementPrefix = "*JpegImage";
        foreverviewer::ApplyInstalledBlockSkinImages(&jpegScene, files);
        okay &= jpegScene.materials.size() == 2u && jpegScene.instances[0].materialIndex == 1u;
        if (jpegScene.materials.size() == 2u) {
            const auto &replacement = jpegScene.materials[1].bitmaps[0].replacementImage;
            okay &= replacement && replacement->path == skinText && replacement->archiveEntry == "JpegImage.JPEG";
        }
    }
    for (const auto extension : {".bik", ".jpg", ".jpeg", ".dds", ".tga"}) {
        const auto direct = gameData / "Skins" / (std::string("Direct") + extension);
        std::ofstream(direct, std::ios::binary) << "synthetic";
        provenance.blockSkinPath = std::string("Skins\\Direct") + extension;
        for (const auto prefix : {"*Image", "."}) {
            provenance.blockSkinImageRemaps[0].replacementPrefix = prefix;
            projector = foreverviewer::ResolveInstalledBlockSkinImage(files, provenance, diffuse.imageSourcePath);
            const std::string directText = "gamedata:" + provenance.blockSkinPath;
            okay &= projector && projector->path == directText && projector->archiveEntry.empty();
            if (std::string(extension) == ".jpg" || std::string(extension) == ".jpeg" ||
                std::string(extension) == ".bik") {
                auto directScene = scene;
                directScene.materials = {material};
                directScene.instances = {instance, instance};
                directScene.instances[0].provenance = provenance;
                directScene.instances[1].provenance = provenance;
                foreverviewer::ApplyInstalledBlockSkinImages(&directScene, files);
                okay &= directScene.materials.size() == 2u &&
                        directScene.instances[0].materialIndex == 1u &&
                        directScene.instances[1].materialIndex == 1u &&
                        !directScene.materials[0].bitmaps[0].replacementImage;
                if (directScene.materials.size() == 2u) {
                    const auto &replacement = directScene.materials[1].bitmaps[0].replacementImage;
                    okay &= replacement && replacement->path == directText && replacement->archiveEntry.empty();
                }
            }
        }
        provenance.blockSkinImageRemaps[0].replacementPrefix = "Image";
        okay &= !foreverviewer::ResolveInstalledBlockSkinImage(files, provenance, diffuse.imageSourcePath);
    }
    projector = foreverviewer::ResolveInstalledBlockSkinImage(files,
            scene.instances[6].provenance, "Interface\\Media\\Texture\\Image\\Advertisement.dds");
    okay &= projector && projector->path == raceAdText;
    std::error_code error;
    std::filesystem::remove_all(root, error);
    if (!okay) std::cerr << "block skin image targets, prefixes, or material isolation differ\n";
    return okay;
}

std::vector<unsigned char> ProfileGbx(const std::vector<unsigned char> &body) {
    std::vector<unsigned char> compressed(body.size() + body.size() / 16u + 67u);
    std::size_t size = compressed.size();
    Lzo1xDictionary dictionary;
    dictionary.Reset();
    if (lzo1x_1_compress(body.data(), body.size(), compressed.data(), &size,
                        dictionary) != LZO_E_OK) return {};
    compressed.resize(size);
    std::vector<unsigned char> bytes{'G', 'B', 'X', 6u, 0u, 'B', 'U', 'C', 'R'};
    AppendU32(bytes, 0x240b5000u);
    AppendU32(bytes, 0u);
    AppendU32(bytes, 1u);
    AppendU32(bytes, 0u);
    AppendU32(bytes, static_cast<std::uint32_t>(body.size()));
    AppendU32(bytes, static_cast<std::uint32_t>(compressed.size()));
    bytes.insert(bytes.end(), compressed.begin(), compressed.end());
    return bytes;
}

bool TestProfileLoginAndBestReplayName() {
    for (std::uint32_t chunk : {0x0308c000u, 0x0308c00fu, 0x0308c036u,
                                0x0308c03du, 0x0308c05bu}) {
        std::vector<unsigned char> body;
        AppendU32(body, chunk);
        AppendString(body, "driver");
        AppendString(body, "$f00Display Name");
        AppendU32(body, 0x80000000u);
        AppendU32(body, 0u);
        AppendU32(body, 0u);
        AppendU32(body, 0xfacade01u);
        auto bytes = ProfileGbx(body);
        std::string login, error;
        if (!forevervalidator::config::DecodePlayerProfileLoginGbx(
                    bytes.data(), bytes.size(), &login, &error) || login != "driver") {
            std::cerr << "profile login was confused with nickname or CMwId reference: " << error << '\n';
            return false;
        }
        bytes.pop_back();
        login = "unchanged";
        if (forevervalidator::config::DecodePlayerProfileLoginGbx(
                    bytes.data(), bytes.size(), &login, &error) || login != "unchanged") {
            std::cerr << "truncated profile mutated the selected login\n";
            return false;
        }
    }
    if (foreverviewer::RaceBestReplayFileName("driver", "$oCircuit: A/B?") !=
            "driver_$oCircuit_ A_B_.Replay.gbx" ||
        foreverviewer::RaceBestReplayFileName("driver", u8"Caf\u00e9") !=
            u8"driver_Caf\u00e9.Replay.gbx") {
        std::cerr << "saved-best filename differs from native filtering\n";
        return false;
    }
    return true;
}

bool TestNadeoUserSubDirectory() {
    const auto nonce = std::chrono::steady_clock::now()
                               .time_since_epoch()
                               .count();
    const std::filesystem::path root =
            std::filesystem::temp_directory_path() /
            ("foreverviewer-user-content-" + std::to_string(nonce));
    const std::filesystem::path install =
            root / "drive_c" / "Program Files (x86)" / "TmUnitedForever";
    const std::filesystem::path selected = root / "drive_c" / "users" /
            "driver" / "Documents" / "TmForever" / "Config" /
            "Default.SystemConfig.Gbx";
    const std::filesystem::path decoy = root / "drive_c" / "users" /
            "driver" / "Documents" / "TrackMania" / "Config" /
            "Default.SystemConfig.Gbx";
    std::error_code error;
    std::filesystem::create_directories(install / "GameData", error);
    std::filesystem::create_directories(selected.parent_path(), error);
    std::filesystem::create_directories(decoy.parent_path(), error);
    {
        std::ofstream nadeo(install / "Nadeo.ini");
        nadeo << "[TmForever]\r\nUserSubDir = TmForever\r\n";
        std::ofstream(selected).put('s');
        std::ofstream(decoy).put('d');
    }

    const auto provider = OpenTestInstall(install / "GameData");
    const std::filesystem::path resolved = provider
            ? foreverviewer::ResolveUserContent(
                      *provider, "Config\\Default.SystemConfig.Gbx").LocalPath()
            : std::filesystem::path{};
    std::filesystem::remove_all(root, error);
    if (resolved != selected) {
        std::cerr << "Nadeo.ini UserSubDir was not used: " << resolved
                  << '\n';
        return false;
    }
    return true;
}

bool TestTrackManiaCachePath() {
    const auto nonce = std::chrono::steady_clock::now()
                               .time_since_epoch()
                               .count();
    const std::filesystem::path root =
            std::filesystem::temp_directory_path() /
            ("foreverviewer-content-cache-" + std::to_string(nonce));
    const std::filesystem::path gameData = root / "drive_c" /
            "Program Files (x86)" / "TmUnitedForever" / "GameData";
    const std::filesystem::path cache = root / "drive_c" / "ProgramData" /
            "TrackMania" / "Cache";
    const std::filesystem::path cached = cache /
            "0F30BE81081C9BA0C7006CC705F147AD_"
            "Skins%5cAny%5cAdvertisement%5cTMX%5cBD-U_Turn_L.zip";
    std::error_code error;
    std::filesystem::create_directories(gameData, error);
    std::filesystem::create_directories(cache, error);
    std::ofstream(cached).put('z');

    const auto provider = OpenTestInstall(gameData);
    const std::filesystem::path resolved = provider
            ? foreverviewer::ResolveUserContent(
                      *provider, "Skins\\any\\advertisement\\TMX\\BD-U_Turn_L.zip").LocalPath()
            : std::filesystem::path{};
    std::filesystem::remove_all(root, error);
    if (resolved != cached) {
        std::cerr << "TrackMania cache path was not resolved: " << resolved
                  << '\n';
        return false;
    }
    return true;
}

// Game paths match files whatever their case or separators; downloads by
// game path, host bytes in front of an install, TMNF told from TMUF.
bool TestProviders() {
    const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::filesystem::path root = std::filesystem::temp_directory_path() /
            ("foreverviewer-providers-" + std::to_string(nonce));
    const std::filesystem::path install = root / "TmNationsForever";
    std::error_code error;
    std::filesystem::create_directories(install / "GameData" / "Stadium" / "Media", error);
    std::filesystem::create_directories(install / "Packs", error);
    std::filesystem::create_directories(root / "downloads" / "Skins" / "Stadium" / "Mod", error);
    std::ofstream(install / "Packs" / "packlist.dat").put('p');
    std::ofstream(install / "Packs" / "Stadium.pak").put('s');
    std::ofstream(install / "GameData" / "Stadium" / "Media" / "Grass.DDS") << "grass";
    std::ofstream(root / "downloads" / "Skins" / "Stadium" / "Mod" / "Mod.zip") << "mod";

    bool okay = true;
    const auto found = assets::FindInstall(install / "packs", nullptr);
    okay &= found && found->game == assets::Game::NationsForever &&
            found->gameData == install / "GameData";
    if (found) {
        assets::Install downloads;
        downloads.downloads = root / "downloads";
        auto memory = std::make_shared<assets::MemoryProvider>();
        memory->Add(assets::Area::GameData, "Stadium/Media/Grass.dds", {'h'});
        const auto files = assets::Layer(
                {memory, assets::OpenInstall(downloads), assets::OpenInstall(*found)});
        std::vector<std::uint8_t> bytes;
        okay &= files->Read(assets::Area::GameData, "STADIUM\\media\\grass.dds", &bytes) &&
                bytes == std::vector<std::uint8_t>{'h'};
        okay &= assets::OpenInstall(*found)->Read(
                        assets::Area::GameData, "STADIUM\\media\\grass.dds", &bytes) &&
                std::string(bytes.begin(), bytes.end()) == "grass";
        okay &= files->Read(assets::Area::Downloads, "skins\\STADIUM\\mod\\mod.zip", &bytes) &&
                std::string(bytes.begin(), bytes.end()) == "mod";
        okay &= foreverviewer::ResolveUserContent(*files, "Skins\\Stadium\\Mod\\Mod.zip")
                        .GetArea() == assets::Area::Downloads;
        okay &= !files->Read(assets::Area::GameData, "..\\Packs\\packlist.dat", &bytes);
        okay &= assets::PackIdentity(*files).size() == 2u;
        // A file that appears later (a download) is found on the next read.
        okay &= !files->Read(assets::Area::GameData, "STADIUM\\media\\later.dds", &bytes);
        std::ofstream(install / "GameData" / "Stadium" / "Media" / "Later.dds") << "later";
        okay &= files->Read(assets::Area::GameData, "STADIUM\\media\\later.dds", &bytes) &&
                std::string(bytes.begin(), bytes.end()) == "later";
    }
    std::filesystem::remove_all(root, error);
    if (!okay) std::cerr << "asset providers resolve differently\n";
    return okay;
}

}  // namespace

int main() {
    return TestProviders() && TestNadeoUserSubDirectory() && TestTrackManiaCachePath() &&
            TestProfileLoginAndBestReplayName() && TestBlockSkinImageBindings() ? 0 : 1;
}
