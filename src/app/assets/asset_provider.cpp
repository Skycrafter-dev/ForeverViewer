#include <foreverviewer/assets.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <map>
#include <mutex>
#include <system_error>
#include <unordered_map>
#include <utility>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shlobj.h>
#else
#include <sys/stat.h>
#endif

namespace foreverviewer::assets {

std::string NormalizePath(std::string_view path) {
    std::string result;
    result.reserve(path.size());
    for (const char character : path) {
        if (character == '\\' || character == '/') {
            if (!result.empty() && result.back() != '/') result.push_back('/');
        } else {
            result.push_back(static_cast<char>(
                    std::tolower(static_cast<unsigned char>(character))));
        }
    }
    while (!result.empty() && result.back() == '/') result.pop_back();
    return result;
}

namespace {

std::string Lower(std::string text) {
    for (char &character : text) {
        character = static_cast<char>(
                std::tolower(static_cast<unsigned char>(character)));
    }
    return text;
}

std::string Trim(std::string text) {
    const auto space = [](unsigned char c) { return std::isspace(c) != 0; };
    text.erase(text.begin(), std::find_if_not(text.begin(), text.end(), space));
    text.erase(std::find_if_not(text.rbegin(), text.rend(), space).base(),
               text.end());
    return text;
}

// Splits a game path into its components; empty when the path climbs out
// of its root or is absolute.
std::optional<std::vector<std::string>> Components(std::string_view path) {
    std::vector<std::string> parts;
    std::string part;
    const auto flush = [&]() -> bool {
        if (part.empty() || part == ".") {
            part.clear();
            return true;
        }
        if (part == "..") return false;
        parts.push_back(std::move(part));
        part.clear();
        return true;
    };
    for (std::size_t index = 0u; index < path.size(); ++index) {
        const char character = path[index];
        if (character == '\\' || character == '/') {
            if (index == 0u) return std::nullopt;
            if (!flush()) return std::nullopt;
        } else if (character == ':') {
            return std::nullopt;
        } else {
            part.push_back(character);
        }
    }
    if (!flush()) return std::nullopt;
    return parts;
}

// Modification time in nanoseconds since 2174-01-01 UTC (libstdc++'s file
// clock), whatever the platform's file clock: light-map cache keys hash it,
// and keys made on Linux stay valid.
std::uint64_t Stamp(const std::filesystem::path &path) {
    constexpr std::int64_t EpochFromUnixSeconds = 6437664000;
    std::int64_t unixNs = 0;
#if defined(_WIN32)
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data)) return 0u;
    // 100 ns ticks since 1601-01-01.
    const std::int64_t ticks = static_cast<std::int64_t>(
            (static_cast<std::uint64_t>(data.ftLastWriteTime.dwHighDateTime) << 32u) |
            data.ftLastWriteTime.dwLowDateTime);
    unixNs = (ticks - 116444736000000000) * 100;
#elif defined(__APPLE__)
    struct stat status{};
    if (stat(path.c_str(), &status) != 0) return 0u;
    unixNs = static_cast<std::int64_t>(status.st_mtimespec.tv_sec) * 1000000000 + status.st_mtimespec.tv_nsec;
#else
    struct stat status{};
    if (stat(path.c_str(), &status) != 0) return 0u;
    unixNs = static_cast<std::int64_t>(status.st_mtim.tv_sec) * 1000000000 + status.st_mtim.tv_nsec;
#endif
    return static_cast<std::uint64_t>(unixNs - EpochFromUnixSeconds * 1000000000);
}

bool ReadDiskFile(const std::filesystem::path &path,
                  std::vector<std::uint8_t> *bytes) {
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    if (!input) return false;
    const std::streamoff size = input.tellg();
    if (size < 0) return false;
    input.seekg(0, std::ios::beg);
    bytes->resize(static_cast<std::size_t>(size));
    return size == 0 ||
           input.read(reinterpret_cast<char *>(bytes->data()), size).good();
}

// One install folder on disk. Paths resolve case-insensitively: the exact
// spelling first (one stat), then component by component through cached
// directory listings.
class DirectoryRoot {
public:
    explicit DirectoryRoot(std::filesystem::path root)
            : root_(std::move(root)) {}

    bool Empty() const { return root_.empty(); }

    std::filesystem::path Resolve(std::string_view path,
                                  bool directory) const {
        if (root_.empty()) return {};
        const auto parts = Components(path);
        if (!parts) return {};
        std::filesystem::path exact = root_;
        for (const std::string &part : *parts) exact /= part;
        std::error_code error;
        if (directory ? std::filesystem::is_directory(exact, error)
                      : std::filesystem::is_regular_file(exact, error)) {
            return exact;
        }
        std::filesystem::path current = root_;
        for (std::size_t index = 0u; index < parts->size(); ++index) {
            const std::string actual = Child(current, (*parts)[index]);
            if (actual.empty()) return {};
            current /= actual;
        }
        error.clear();
        if (directory ? std::filesystem::is_directory(current, error)
                      : std::filesystem::is_regular_file(current, error)) {
            return current;
        }
        return {};
    }

    const std::filesystem::path &Root() const { return root_; }

private:
    struct Listing {
        std::uint64_t stamp = 0u;
        std::unordered_map<std::string, std::string> names;
    };

    // The entry of `directory` whose name matches `name` ignoring case.
    // Listings are kept while the directory is unchanged: a file added
    // later (a download) changes its stamp and the next miss lists it again.
    std::string Child(const std::filesystem::path &directory,
                      const std::string &name) const {
        const std::string key = directory.string();
        const std::string wanted = Lower(name);
        std::lock_guard<std::mutex> lock(mutex_);
        auto found = listings_.find(key);
        if (found != listings_.end()) {
            const auto match = found->second.names.find(wanted);
            if (match != found->second.names.end()) return match->second;
            if (found->second.stamp == Stamp(directory)) return {};
        }
        Listing listing;
        listing.stamp = Stamp(directory);
        std::error_code error;
        for (std::filesystem::directory_iterator iterator(directory, error), end;
             !error && iterator != end; iterator.increment(error)) {
            const std::string entry = iterator->path().filename().string();
            listing.names.emplace(Lower(entry), entry);
        }
        Listing &stored = listings_[key] = std::move(listing);
        const auto match = stored.names.find(wanted);
        return match == stored.names.end() ? std::string{} : match->second;
    }

    std::filesystem::path root_;
    mutable std::mutex mutex_;
    mutable std::unordered_map<std::string, Listing> listings_;
};

class InstallProvider final : public Provider {
public:
    explicit InstallProvider(const Install &install)
            : roots_{DirectoryRoot(install.packs),
                     DirectoryRoot(install.gameData),
                     DirectoryRoot(install.user),
                     DirectoryRoot(install.downloads)} {}

    bool Read(Area area, std::string_view path,
              std::vector<std::uint8_t> *bytes) const override {
        if (bytes == nullptr) return false;
        const std::filesystem::path file = Resolve(area, path);
        return !file.empty() && ReadDiskFile(file, bytes);
    }

    void List(Area area, std::string_view directory,
              std::vector<FileInfo> *files) const override {
        if (files == nullptr) return;
        const DirectoryRoot &root = Root(area);
        const std::filesystem::path base = directory.empty()
                ? root.Root() : root.Resolve(directory, true);
        if (base.empty()) return;
        std::error_code error;
        for (std::filesystem::recursive_directory_iterator iterator(base, error),
             end;
             !error && iterator != end; iterator.increment(error)) {
            std::error_code entryError;
            if (!iterator->is_regular_file(entryError)) continue;
            FileInfo info;
            info.path = iterator->path()
                                .lexically_relative(root.Root())
                                .generic_string();
            info.size = iterator->file_size(entryError);
            info.stamp = Stamp(iterator->path());
            files->push_back(std::move(info));
        }
    }

    std::optional<FileInfo> Stat(Area area,
                                 std::string_view path) const override {
        const DirectoryRoot &root = Root(area);
        const std::filesystem::path file = Resolve(area, path);
        if (file.empty()) return std::nullopt;
        std::error_code error;
        FileInfo info;
        info.path = file.lexically_relative(root.Root()).generic_string();
        info.size = std::filesystem::file_size(file, error);
        if (error) return std::nullopt;
        info.stamp = Stamp(file);
        return info;
    }

    std::filesystem::path LocalPath(Area area,
                                    std::string_view path) const override {
        return Resolve(area, path);
    }

private:
    const DirectoryRoot &Root(Area area) const {
        return roots_[static_cast<std::size_t>(area)];
    }

    std::filesystem::path Resolve(Area area, std::string_view path) const {
        std::filesystem::path file = Root(area).Resolve(path, false);
        if (file.empty() && area == Area::Downloads) file = GameCacheFile(path);
        return file;
    }

    // The game's download cache names a file <hash>_<game path>, the path
    // lower-case with its backslashes as %5c.
    std::filesystem::path GameCacheFile(std::string_view path) const {
        const DirectoryRoot &root = Root(Area::Downloads);
        if (root.Empty()) return {};
        std::string suffix = "_";
        for (const char character : NormalizePath(path)) {
            if (character == '/') {
                suffix += "%5c";
            } else {
                suffix.push_back(character);
            }
        }
        std::lock_guard<std::mutex> lock(cacheMutex_);
        // Listed again when the cache folder changed (the game downloaded a
        // file since).
        const std::uint64_t stamp = Stamp(root.Root());
        if (!cacheListed_ || stamp != cacheStamp_) {
            cacheListed_ = true;
            cacheStamp_ = stamp;
            cacheFiles_.clear();
            std::error_code error;
            for (std::filesystem::directory_iterator iterator(root.Root(), error),
                 end;
                 !error && iterator != end; iterator.increment(error)) {
                std::error_code entryError;
                if (!iterator->is_regular_file(entryError)) continue;
                cacheFiles_.emplace_back(
                        Lower(iterator->path().filename().string()),
                        iterator->path());
            }
            std::sort(cacheFiles_.begin(), cacheFiles_.end());
        }
        for (const auto &[name, file] : cacheFiles_) {
            if (name.size() >= suffix.size() &&
                name.compare(name.size() - suffix.size(), suffix.size(),
                             suffix) == 0) {
                return file;
            }
        }
        return {};
    }

    DirectoryRoot roots_[4];
    mutable std::mutex cacheMutex_;
    mutable bool cacheListed_ = false;
    mutable std::uint64_t cacheStamp_ = 0u;
    mutable std::vector<std::pair<std::string, std::filesystem::path>>
            cacheFiles_;
};

class LayeredProvider final : public Provider {
public:
    explicit LayeredProvider(std::vector<std::shared_ptr<const Provider>> layers)
            : layers_(std::move(layers)) {}

    bool Read(Area area, std::string_view path,
              std::vector<std::uint8_t> *bytes) const override {
        for (const auto &layer : layers_) {
            if (layer->Read(area, path, bytes)) return true;
        }
        return false;
    }

    void List(Area area, std::string_view directory,
              std::vector<FileInfo> *files) const override {
        if (files == nullptr) return;
        std::vector<std::string> seen;
        for (const auto &layer : layers_) {
            std::vector<FileInfo> found;
            layer->List(area, directory, &found);
            for (FileInfo &info : found) {
                std::string key = NormalizePath(info.path);
                if (std::find(seen.begin(), seen.end(), key) != seen.end()) {
                    continue;
                }
                seen.push_back(std::move(key));
                files->push_back(std::move(info));
            }
        }
    }

    std::optional<FileInfo> Stat(Area area,
                                 std::string_view path) const override {
        for (const auto &layer : layers_) {
            if (auto info = layer->Stat(area, path)) return info;
        }
        return std::nullopt;
    }

    std::filesystem::path LocalPath(Area area,
                                    std::string_view path) const override {
        for (const auto &layer : layers_) {
            if (layer->Stat(area, path)) return layer->LocalPath(area, path);
        }
        return {};
    }

private:
    std::vector<std::shared_ptr<const Provider>> layers_;
};

// The child of `directory` named `name` ignoring case; empty when absent.
std::filesystem::path ChildIgnoringCase(const std::filesystem::path &directory,
                                        const std::string &name,
                                        bool wantDirectory) {
    std::error_code error;
    const std::filesystem::path exact = directory / name;
    if (wantDirectory ? std::filesystem::is_directory(exact, error)
                      : std::filesystem::is_regular_file(exact, error)) {
        return exact;
    }
    const std::string wanted = Lower(name);
    for (std::filesystem::directory_iterator iterator(directory, error), end;
         !error && iterator != end; iterator.increment(error)) {
        if (Lower(iterator->path().filename().string()) != wanted) continue;
        std::error_code entryError;
        if (wantDirectory ? iterator->is_directory(entryError)
                          : iterator->is_regular_file(entryError)) {
            return iterator->path();
        }
    }
    return {};
}

// Nadeo.ini's [TmForever] values (keys lower-case).
std::map<std::string, std::string> ReadNadeoIni(
        const std::filesystem::path &installDirectory) {
    std::map<std::string, std::string> values;
    const std::filesystem::path ini =
            ChildIgnoringCase(installDirectory, "Nadeo.ini", false);
    if (ini.empty()) return values;
    std::ifstream input(ini);
    bool inSection = false;
    std::string line;
    while (std::getline(input, line)) {
        line = Trim(line);
        if (line.empty() || line.front() == ';' || line.front() == '#') continue;
        if (line.front() == '[' && line.back() == ']') {
            inSection = Lower(Trim(line.substr(1u, line.size() - 2u))) ==
                        "tmforever";
            continue;
        }
        const std::size_t equals = line.find('=');
        if (!inSection || equals == std::string::npos) continue;
        values[Lower(Trim(line.substr(0u, equals)))] =
                Trim(line.substr(equals + 1u));
    }
    return values;
}

// The Wine prefix's drive_c the install sits in; empty when none.
std::filesystem::path DriveC(const std::filesystem::path &directory) {
    for (std::filesystem::path current = directory; !current.empty();) {
        if (Lower(current.filename().string()) == "drive_c") return current;
        std::filesystem::path parent = current.parent_path();
        if (parent == current) break;
        current = std::move(parent);
    }
    return {};
}

#if defined(_WIN32)
std::filesystem::path KnownFolder(const KNOWNFOLDERID &id) {
    PWSTR path = nullptr;
    std::filesystem::path folder;
    if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &path))) folder = path;
    CoTaskMemFree(path);
    return folder;
}
#endif

// Documents folders the user folder may sit in, most likely first.
std::vector<std::filesystem::path> DocumentFolders(
        const std::filesystem::path &driveC) {
    std::vector<std::filesystem::path> folders;
#if defined(_WIN32)
    if (driveC.empty()) {
        const std::filesystem::path documents = KnownFolder(FOLDERID_Documents);
        if (!documents.empty()) folders.push_back(documents);
    }
#endif
    if (!driveC.empty()) {
        const std::filesystem::path users =
                ChildIgnoringCase(driveC, "users", true);
        std::error_code error;
        std::vector<std::filesystem::path> people;
        for (std::filesystem::directory_iterator iterator(users, error), end;
             !error && iterator != end; iterator.increment(error)) {
            people.push_back(iterator->path());
        }
        std::sort(people.begin(), people.end());
        for (const auto &person : people) {
            for (const char *name : {"Documents", "My Documents"}) {
                const std::filesystem::path documents =
                        ChildIgnoringCase(person, name, true);
                if (!documents.empty()) folders.push_back(documents);
            }
        }
    }
    return folders;
}

}  // namespace

std::optional<Install> FindInstall(const std::filesystem::path &directory,
                                   std::string *error,
                                   const Install *overrides) {
    const auto fail = [error](std::string message) -> std::optional<Install> {
        if (error != nullptr) *error = std::move(message);
        return std::nullopt;
    };
    std::error_code fsError;
    std::filesystem::path start = std::filesystem::absolute(directory, fsError);
    if (fsError) start = directory;
    start = start.lexically_normal();
    if (!start.has_filename()) start = start.parent_path();
    // The install folder: the folder itself, or the parent of its Packs or
    // GameData folder.
    std::filesystem::path installDirectory;
    for (const std::filesystem::path &candidate : {start, start.parent_path()}) {
        const std::filesystem::path packs =
                ChildIgnoringCase(candidate, "Packs", true);
        if (!packs.empty() &&
            !ChildIgnoringCase(packs, "packlist.dat", false).empty()) {
            installDirectory = candidate;
            break;
        }
    }
    Install install;
    if (!installDirectory.empty()) {
        install.packs = ChildIgnoringCase(installDirectory, "Packs", true);
        install.gameData = ChildIgnoringCase(installDirectory, "GameData", true);
    }
    if (overrides != nullptr) {
        if (!overrides->packs.empty()) install.packs = overrides->packs;
        if (!overrides->gameData.empty()) install.gameData = overrides->gameData;
    }
    if (install.packs.empty()) {
        return fail("no TrackMania install (a Packs folder with packlist.dat) "
                    "at or above " + start.string());
    }
    if (installDirectory.empty()) installDirectory = install.packs.parent_path();
    if (install.gameData.empty()) {
        install.gameData =
                ChildIgnoringCase(install.packs.parent_path(), "GameData", true);
    }
    if (install.gameData.empty()) {
        return fail("the install at " + installDirectory.string() +
                    " has no GameData folder");
    }

    // Packs may sit apart from the install (a copy of them): then GameData's
    // folder is the install, for Nadeo.ini and the Wine prefix.
    const std::filesystem::path settingsDirectory =
            !ChildIgnoringCase(installDirectory, "Nadeo.ini", false).empty()
            ? installDirectory : install.gameData.parent_path();
    const auto ini = ReadNadeoIni(settingsDirectory);
    // TMUF ships one pack per environment; TMNF only Stadium.
    bool united = false;
    for (const char *pack : {"Alpine.pak", "Speed.pak", "Rally.pak",
                             "Island.pak", "Coast.pak", "Bay.pak"}) {
        united = united || !ChildIgnoringCase(install.packs, pack, false).empty();
    }
    const auto title = ini.find("windowtitle");
    if (title != ini.end() &&
        Lower(title->second).find("united") != std::string::npos) {
        united = true;
    }
    install.game = united ? Game::UnitedForever : Game::NationsForever;

    std::string userSubDirectory;
    const auto subDirectory = ini.find("usersubdir");
    if (subDirectory != ini.end()) userSubDirectory = subDirectory->second;
    if (userSubDirectory.empty()) {
        userSubDirectory = united ? "TrackMania" : "TmForever";
    }
    std::filesystem::path driveC = DriveC(install.gameData);
    if (driveC.empty()) driveC = DriveC(installDirectory);
    if (const auto parts = Components(userSubDirectory)) {
        // Prefer the folder holding the player's display profile.
        std::filesystem::path firstFound;
        for (const auto &documents : DocumentFolders(driveC)) {
            std::filesystem::path user = documents;
            for (const std::string &part : *parts) {
                user = user.empty() ? user : ChildIgnoringCase(user, part, true);
            }
            if (user.empty()) continue;
            if (firstFound.empty()) firstFound = user;
            const std::filesystem::path config =
                    ChildIgnoringCase(user, "Config", true);
            if (!config.empty() &&
                !ChildIgnoringCase(config, "Default.SystemConfig.Gbx", false)
                         .empty()) {
                firstFound = user;
                break;
            }
        }
        install.user = firstFound;
    }

    std::filesystem::path programData;
    if (!driveC.empty()) {
        programData = ChildIgnoringCase(driveC, "ProgramData", true);
    }
#if defined(_WIN32)
    if (driveC.empty()) programData = KnownFolder(FOLDERID_ProgramData);
#endif
    if (!programData.empty()) {
        const std::filesystem::path trackMania =
                ChildIgnoringCase(programData, "TrackMania", true);
        if (!trackMania.empty()) {
            install.downloads = ChildIgnoringCase(trackMania, "Cache", true);
        }
    }
    if (overrides != nullptr) {
        if (!overrides->user.empty()) install.user = overrides->user;
        if (!overrides->downloads.empty()) {
            install.downloads = overrides->downloads;
        }
    }
    return install;
}

std::optional<Install> FindDefaultInstall(std::string *error) {
    std::vector<std::filesystem::path> candidates;
    if (const char *configured = std::getenv("FOREVERVIEWER_GAME_DIR")) {
        if (*configured != '\0') candidates.emplace_back(std::filesystem::u8path(configured));
    }
    const char *const names[] = {"TmUnitedForever", "TmNationsForever",
                                 "TrackMania United", "TrackMania Nations Forever"};
    std::vector<std::filesystem::path> programFolders;
#if defined(_WIN32)
    for (const KNOWNFOLDERID *id : {&FOLDERID_ProgramFilesX86, &FOLDERID_ProgramFiles}) {
        const std::filesystem::path folder = KnownFolder(*id);
        if (!folder.empty()) programFolders.push_back(folder);
    }
#else
    if (const char *home = std::getenv("HOME")) {
        const std::filesystem::path homePath(home);
        std::vector<std::filesystem::path> prefixes{homePath / ".wine"};
        std::error_code fsError;
        for (std::filesystem::directory_iterator iterator(homePath / "Games", fsError), end;
             !fsError && iterator != end; iterator.increment(fsError)) {
            prefixes.push_back(iterator->path());
        }
        for (const auto &prefix : prefixes) {
            for (const char *programs : {"Program Files (x86)", "Program Files"}) {
                programFolders.push_back(prefix / "drive_c" / programs);
            }
        }
        for (const char *steam : {".steam/steam", ".local/share/Steam"}) {
            programFolders.push_back(homePath / steam / "steamapps" / "common");
        }
    }
#endif
    for (const auto &folder : programFolders) {
        for (const char *name : names) candidates.push_back(folder / name);
    }
    for (const auto &candidate : candidates) {
        std::error_code fsError;
        if (!std::filesystem::is_directory(candidate, fsError)) continue;
        if (auto install = FindInstall(candidate, nullptr)) return install;
    }
    if (error != nullptr) {
        *error = "no TrackMania Forever install found; name one (its folder, "
                 "Packs or GameData) or set FOREVERVIEWER_GAME_DIR";
    }
    return std::nullopt;
}

std::shared_ptr<const Provider> OpenInstall(const Install &install) {
    return std::make_shared<InstallProvider>(install);
}

std::shared_ptr<const Provider> Layer(
        std::vector<std::shared_ptr<const Provider>> layers) {
    layers.erase(std::remove(layers.begin(), layers.end(), nullptr),
                 layers.end());
    if (layers.size() == 1u) return layers.front();
    return std::make_shared<LayeredProvider>(std::move(layers));
}

struct MemoryProvider::Impl {
    struct File {
        std::string path;
        std::vector<std::uint8_t> bytes;
        std::uint64_t stamp = 0u;
    };
    mutable std::mutex mutex;
    std::map<std::pair<Area, std::string>, File> files;
};

MemoryProvider::MemoryProvider() : impl_(std::make_unique<Impl>()) {}

MemoryProvider::~MemoryProvider() = default;

void MemoryProvider::Add(Area area, std::string_view path,
                         std::vector<std::uint8_t> bytes,
                         std::uint64_t stamp) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    std::string stored(path);
    std::replace(stored.begin(), stored.end(), '\\', '/');
    impl_->files[{area, NormalizePath(path)}] =
            Impl::File{std::move(stored), std::move(bytes), stamp};
}

bool MemoryProvider::Read(Area area, std::string_view path,
                          std::vector<std::uint8_t> *bytes) const {
    if (bytes == nullptr) return false;
    std::lock_guard<std::mutex> lock(impl_->mutex);
    const auto found = impl_->files.find({area, NormalizePath(path)});
    if (found == impl_->files.end()) return false;
    *bytes = found->second.bytes;
    return true;
}

void MemoryProvider::List(Area area, std::string_view directory,
                          std::vector<FileInfo> *files) const {
    if (files == nullptr) return;
    std::string prefix = NormalizePath(directory);
    if (!prefix.empty()) prefix.push_back('/');
    std::lock_guard<std::mutex> lock(impl_->mutex);
    for (const auto &[key, file] : impl_->files) {
        if (key.first != area || key.second.compare(0u, prefix.size(), prefix) != 0) {
            continue;
        }
        files->push_back({file.path, file.bytes.size(), file.stamp});
    }
}

std::optional<FileInfo> MemoryProvider::Stat(Area area,
                                             std::string_view path) const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    const auto found = impl_->files.find({area, NormalizePath(path)});
    if (found == impl_->files.end()) return std::nullopt;
    return FileInfo{found->second.path, found->second.bytes.size(),
                    found->second.stamp};
}

}  // namespace foreverviewer::assets
