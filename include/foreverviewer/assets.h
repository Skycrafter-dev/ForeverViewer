#ifndef FOREVERVIEWER_ASSETS_H
#define FOREVERVIEWER_ASSETS_H

// Where ForeverViewer reads game files from.
//
// Everything the renderer reads (packs, loose GameData files, the player's
// skins and profile, files the game downloaded) comes through a Provider. A
// host can hand over an installed game (OpenInstall), its own files or bytes
// (MemoryProvider, or any Provider subclass), or several of them stacked
// (Layer). Nothing reads a hard-coded path.
//
// Paths are relative to their area, with '\\' or '/' separators, as the game
// names them ("Stadium\\Media\\Texture\\Image\\Road.dds"). Letter case does
// not matter: the game runs on case-insensitive file systems and its files
// name each other with whatever case their authors typed.

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <foreverviewer/export.h>

namespace foreverviewer::assets {

enum class Area : std::uint8_t {
    // Packs/: packlist.dat and the encrypted *.pak archives.
    Packs,
    // GameData/: loose game files (vehicles, skins, moods, interface).
    GameData,
    // The player's folder (Documents/TrackMania for TMUF): profile config,
    // custom skins and mods, downloaded tracks' media.
    User,
    // Files a track names with a download address (custom signs, skins,
    // mods, videos), by their game path ("Skins\\Stadium\\Mod\\X.zip"). A
    // folder of the game's own download cache (ProgramData/TrackMania/Cache,
    // files named <hash>_<game path with %5c for '\\'>) serves too.
    Downloads,
};

struct FileInfo {
    // Relative to the area, '/' separators, as stored.
    std::string path;
    std::uint64_t size = 0u;
    // Changes when the file changes (modification time on disk). Used in
    // cache keys only.
    std::uint64_t stamp = 0u;
};

// Implementations must allow concurrent calls from several threads.
class FOREVERVIEWER_API Provider {
public:
    virtual ~Provider() = default;

    // Reads a whole file. False when it is absent or unreadable.
    virtual bool Read(Area area, std::string_view path,
                      std::vector<std::uint8_t> *bytes) const = 0;

    // Appends the files under `directory` (all of them, recursively; empty
    // is the whole area). Directories are not listed.
    virtual void List(Area area, std::string_view directory,
                      std::vector<FileInfo> *files) const = 0;

    // The file's size and stamp, without reading it.
    virtual std::optional<FileInfo> Stat(Area area,
                                         std::string_view path) const = 0;

    // The file's location on the local disk for readers that stream it
    // (videos). Empty when the file has none; such files are read whole.
    virtual std::filesystem::path LocalPath(Area, std::string_view) const {
        return {};
    }

    bool Exists(Area area, std::string_view path) const {
        return Stat(area, path).has_value();
    }
};

enum class Game : std::uint8_t {
    // TrackMania Nations Forever: Stadium only.
    NationsForever,
    // TrackMania United Forever: all seven environments.
    UnitedForever,
};

// An installed game's folders. Only packs and gameData are required.
struct Install {
    Game game = Game::UnitedForever;
    std::filesystem::path packs;
    std::filesystem::path gameData;
    // Documents/<Nadeo.ini UserSubDir> (TrackMania for TMUF, TmForever for
    // TMNF), when it exists.
    std::filesystem::path user;
    // Downloaded track files: ProgramData/TrackMania/Cache when it exists,
    // or a folder of files by game path.
    std::filesystem::path downloads;
};

// Finds an installed TMNF or TMUF from its folder, its Packs folder, or its
// GameData folder (Packs and GameData are siblings). The user folder is
// looked up the way the game does: Nadeo.ini's UserSubDir under the user's
// Documents (on Windows), or under any user of the Wine prefix the install
// sits in (GameData's, when the packs are a copy elsewhere). Folders set in
// `overrides` replace what was found.
FOREVERVIEWER_API std::optional<Install> FindInstall(const std::filesystem::path &directory,
                                   std::string *error,
                                   const Install *overrides = nullptr);

// The first install found in the usual places: $FOREVERVIEWER_GAME_DIR,
// then TMUF before TMNF in Program Files (Windows), Wine prefixes under
// ~/Games and ~/.wine, and Steam libraries.
FOREVERVIEWER_API std::optional<Install> FindDefaultInstall(std::string *error);

// Reads an install's folders on disk.
FOREVERVIEWER_API std::shared_ptr<const Provider> OpenInstall(const Install &install);

// Files the host supplies as bytes.
class FOREVERVIEWER_API MemoryProvider final : public Provider {
public:
    MemoryProvider();
    ~MemoryProvider() override;
    // Replaces any file of the same path (case-insensitive).
    void Add(Area area, std::string_view path, std::vector<std::uint8_t> bytes,
             std::uint64_t stamp = 0u);

    bool Read(Area area, std::string_view path,
              std::vector<std::uint8_t> *bytes) const override;
    void List(Area area, std::string_view directory,
              std::vector<FileInfo> *files) const override;
    std::optional<FileInfo> Stat(Area area,
                                 std::string_view path) const override;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Stacks providers: reads take the first layer that has the file, so a
// host's files in front of an install override or add to it.
FOREVERVIEWER_API std::shared_ptr<const Provider> Layer(
        std::vector<std::shared_ptr<const Provider>> layers);

// A zip's files as files of `area` under `folder` ("Image/X.dds" in a
// Stadium mod mounted at "Stadium\\Media\\Texture" reads as
// "Stadium\\Media\\Texture\\Image\\X.dds"). Null when `zip` is not a zip.
FOREVERVIEWER_API std::shared_ptr<const Provider> MountZip(std::vector<std::uint8_t> zip,
                                         Area area, std::string_view folder);

// A track's mod in front of `files`: the zip at the game path `modPath`
// (user content or a download) mounted over the environment's media, as
// the game does: its Image folder over Media\\Texture\\Image, its Moods
// folder over Media\\Moods. `files` itself when the mod is not available.
FOREVERVIEWER_API std::shared_ptr<const Provider> WithTrackMod(
        std::shared_ptr<const Provider> files, std::string_view environment,
        std::string_view modPath);

// Lower-case, '/'-separated form of a game path: the key paths compare by.
FOREVERVIEWER_API std::string NormalizePath(std::string_view path);

}  // namespace foreverviewer::assets

#endif
