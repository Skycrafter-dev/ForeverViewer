#pragma once

// Game-file lookups on top of an assets::Provider, as the game resolves
// them.

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <foreverviewer/assets.h>
#include <forevervalidator/validation.h>

namespace foreverviewer::assets {

// A file (or folder) of one area of a provider. It mirrors the parts of
// std::filesystem::path that file-lookup code uses (/, parent_path,
// filename, extension), so code that composed install paths reads the same
// with game paths. Components join with '\\' as the game writes them.
class GameFile {
public:
    GameFile() = default;
    GameFile(const Provider &files, Area area, std::string path = {})
            : files_(&files), area_(area), path_(std::move(path)) {}

    // "<area>:<path>" (packs, gamedata, user, downloads), the form scene
    // data stores a file in (material replacement images).
    std::string Text() const;
    static GameFile FromText(const Provider &files, std::string_view text);

    const Provider *Files() const { return files_; }
    Area GetArea() const { return area_; }
    const std::string &Path() const { return path_; }

    bool Read(std::vector<std::uint8_t> *bytes) const;
    bool Exists() const;
    // On the local disk, when the provider has it there.
    std::filesystem::path LocalPath() const;

    GameFile operator/(std::string_view child) const;
    GameFile parent_path() const;
    std::filesystem::path filename() const;
    std::filesystem::path extension() const;
    std::string string() const { return Text(); }
    const char *c_str() const { return path_.c_str(); }
    // No file at all (a failed lookup), not an area's root.
    bool empty() const { return files_ == nullptr; }

    friend bool operator==(const GameFile &a, const GameFile &b) {
        return a.files_ == b.files_ && a.area_ == b.area_ &&
               NormalizePath(a.path_) == NormalizePath(b.path_);
    }
    friend bool operator!=(const GameFile &a, const GameFile &b) {
        return !(a == b);
    }

private:
    const Provider *files_ = nullptr;
    Area area_ = Area::GameData;
    std::string path_;
};

// User content (skins, mods, signs, the profile's config): the player's
// folder first, then GameData, then a downloaded copy, as the game's
// CSystemFileName lookup does. Empty when none has it.
GameFile FindUserContent(const Provider &files, std::string_view logicalPath);

// Zip archive entries (skins and mods are zips).
bool ExtractZipEntry(const std::vector<std::uint8_t> &zip,
                     std::string_view wantedName,
                     std::vector<std::uint8_t> *output);
// The image whose path without extension is `baseName` (case-insensitive).
bool ExtractZipImageByBaseName(const std::vector<std::uint8_t> &zip,
                               std::string_view baseName,
                               std::vector<std::uint8_t> *output,
                               std::string *entryName);

// Reads a GameData file by game path from `files` (for the scene builder's
// loose files).
std::function<bool(std::string_view, std::vector<std::uint8_t> *)>
GameDataReaderOf(std::shared_ptr<const Provider> files);

// The simulation's view of the packs (packlist.dat and the *.pak files).
forevervalidator::AssetProvider PackReader(
        std::shared_ptr<const Provider> files);
forevervalidator::Result<forevervalidator::AssetSource> PackAssetSource(
        std::shared_ptr<const Provider> files);

// Names, sizes and stamps of the files directly in the packs folder, for
// cache keys.
std::vector<FileInfo> PackIdentity(const Provider &files);

}  // namespace foreverviewer::assets
