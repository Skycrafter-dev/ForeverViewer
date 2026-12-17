// Car skins: the player's profile choice, the installed ones, and a skin
// set on a loaded scene or race.

#include <foreverviewer/embed.h>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "app/assets/game_files.h"
#include "app/embed/embed_internal.h"
#include "app/viewer/renderer.h"
#include "format/config/player_profile_gbx_reader.h"
#include "format/config/system_config_display_gbx_reader.h"

namespace foreverviewer::embed {

namespace {

// The car's name in profiles and under Skins\Vehicles.
const char *SkinModelName(Vehicle vehicle) {
    switch (vehicle) {
    case Vehicle::SnowCar: return "SnowCar";
    case Vehicle::DesertCar: return "American";
    case Vehicle::RallyCar: return "Rally";
    case Vehicle::IslandCar: return "SportCar";
    case Vehicle::CoastCar: return "CoastCar";
    case Vehicle::BayCar: return "BayCar";
    case Vehicle::StadiumCar: return "StadiumCar";
    }
    return "StadiumCar";
}

bool Fail(std::string *error, std::string message) {
    if (error != nullptr) *error = std::move(message);
    return false;
}

}  // namespace

bool ProfileVehicleSkin(const Options &options, Vehicle vehicle, std::string *skin, std::string *error) {
    skin->clear();
    std::shared_ptr<const assets::Provider> files;
    std::string gameData;
    if (!detail::OpenGameFiles(options, &files, &gameData, error)) return false;
    std::vector<std::uint8_t> bytes;
    const assets::GameFile config = assets::FindUserContent(*files, "Config\\Default.SystemConfig.Gbx");
    // Without a display profile (the game never ran) there is no player.
    if (config.empty() || !config.Read(&bytes)) return true;
    forevervalidator::config::SystemConfigDisplay display;
    std::string decodeError;
    if (!forevervalidator::config::DecodeSystemConfigDisplayGbx(bytes.data(), bytes.size(), &display, &decodeError))
        return Fail(error, "the player's display config could not be decoded");
    if (display.activeProfileName.empty()) return true;
    const assets::GameFile profile =
            assets::FindUserContent(*files, "Profiles\\" + display.activeProfileName + ".Profile.Gbx");
    if (profile.empty() || !profile.Read(&bytes)) return true;
    std::vector<forevervalidator::config::PlayerVehicleProfile> vehicles;
    if (!forevervalidator::config::DecodePlayerVehicleProfilesGbx(bytes.data(), bytes.size(), &vehicles, &decodeError))
        return Fail(error, "the player's profile could not be decoded: " + decodeError);
    const char *model = SkinModelName(vehicle);
    for (const auto &entry : vehicles) {
        if (entry.vehicleModel == model) {
            *skin = entry.skinPath;
            break;
        }
    }
    return true;
}

bool InstalledVehicleSkins(const Options &options, Vehicle vehicle, std::vector<std::string> *skins,
                           std::string *error) {
    skins->clear();
    std::shared_ptr<const assets::Provider> files;
    std::string gameData;
    if (!detail::OpenGameFiles(options, &files, &gameData, error)) return false;
    const std::string folder = std::string("Skins/Vehicles/") + SkinModelName(vehicle);
    for (const assets::Area area : {assets::Area::GameData, assets::Area::User, assets::Area::Downloads}) {
        std::vector<assets::FileInfo> listed;
        files->List(area, folder, &listed);
        for (const assets::FileInfo &file : listed) {
            std::string path = file.path;
            if (path.size() < 4u) continue;
            std::string extension = path.substr(path.size() - 4u);
            std::transform(extension.begin(), extension.end(), extension.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (extension != ".zip") continue;
            std::replace(path.begin(), path.end(), '/', '\\');
            skins->push_back(std::move(path));
        }
    }
    std::sort(skins->begin(), skins->end());
    skins->erase(std::unique(skins->begin(), skins->end()), skins->end());
    return true;
}

bool Renderer::SetVehicleSkinBytes(const std::vector<std::uint8_t> &zip, std::string *error) {
    if (!impl_->renderer) return Fail(error, "no scene or race is loaded");
    if (!impl_->renderer->SetVehicleSkin(zip)) return Fail(error, "the skin has no car image (Diffuse.dds)");
    return true;
}

std::string DefaultSkinPath(Vehicle vehicle) {
    return std::string("Skins\\Vehicles\\") + SkinModelName(vehicle) + "\\Default.zip";
}

bool ReadSkinZip(const assets::Provider *files, const std::string &skin, std::vector<std::uint8_t> *zip,
                 std::string *error) {
    const assets::GameFile file = files ? assets::FindUserContent(*files, skin) : assets::GameFile{};
    if (!file.empty() && file.Read(zip)) return true;
    // Else a zip on the local disk.
    std::ifstream local(std::filesystem::u8path(skin), std::ios::binary);
    if (!local) return Fail(error, "no skin " + skin + " in the game's files or on disk");
    zip->assign(std::istreambuf_iterator<char>(local), std::istreambuf_iterator<char>());
    return true;
}

bool Renderer::SetGhostSkin(const std::string &skin, std::string *error) {
    if (!impl_->renderer) return Fail(error, "no scene or race is loaded");
    std::vector<std::uint8_t> zip;
    if (!skin.empty() && !ReadSkinZip(impl_->files.get(), skin, &zip, error)) return false;
    if (!impl_->renderer->SetGhostSkin(zip)) return Fail(error, "the skin has no car image (Diffuse.dds)");
    return true;
}

bool Renderer::SetVehicleSkin(const std::string &skin, std::string *error) {
    std::vector<std::uint8_t> zip;
    if (!skin.empty() && !ReadSkinZip(impl_->files.get(), skin, &zip, error)) return false;
    return SetVehicleSkinBytes(zip, error);
}

}  // namespace foreverviewer::embed
