#include "app/assets/game_files.h"

#include <algorithm>
#include <cctype>
#include <limits>
#include <functional>
#include <map>
#include <new>

#include <zlib.h>

namespace foreverviewer::assets {
namespace {

constexpr std::pair<Area, std::string_view> AreaNames[] = {
    {Area::Packs, "packs"},
    {Area::GameData, "gamedata"},
    {Area::User, "user"},
    {Area::Downloads, "downloads"},
};

std::uint32_t U32(const std::vector<std::uint8_t> &bytes, std::size_t offset) {
    return static_cast<std::uint32_t>(bytes[offset]) |
           (static_cast<std::uint32_t>(bytes[offset + 1u]) << 8u) |
           (static_cast<std::uint32_t>(bytes[offset + 2u]) << 16u) |
           (static_cast<std::uint32_t>(bytes[offset + 3u]) << 24u);
}

std::uint16_t U16(const std::vector<std::uint8_t> &bytes, std::size_t offset) {
    return static_cast<std::uint16_t>(bytes[offset] |
                                      (bytes[offset + 1u] << 8u));
}

bool ExtractZip(const std::vector<std::uint8_t> &zip,
                std::string_view wantedName, bool imageBaseName,
                std::vector<std::uint8_t> *output, std::string *entryName) {
    if (output == nullptr || zip.size() < 22u) return false;
    const std::size_t searchBegin = zip.size() > 65557u ? zip.size() - 65557u : 0u;
    std::size_t endRecord = std::string::npos;
    for (std::size_t cursor = zip.size() - 22u;; --cursor) {
        if (U32(zip, cursor) == 0x06054b50u) {
            endRecord = cursor;
            break;
        }
        if (cursor == searchBegin) break;
    }
    if (endRecord == std::string::npos) return false;
    const std::uint16_t entryCount = U16(zip, endRecord + 10u);
    std::size_t cursor = U32(zip, endRecord + 16u);
    const std::string wanted = NormalizePath(wantedName);
    for (std::uint16_t entry = 0u; entry < entryCount; ++entry) {
        if (cursor + 46u > zip.size() || U32(zip, cursor) != 0x02014b50u) {
            return false;
        }
        const std::uint16_t method = U16(zip, cursor + 10u);
        const std::uint32_t compressedSize = U32(zip, cursor + 20u);
        const std::uint32_t uncompressedSize = U32(zip, cursor + 24u);
        const std::uint16_t nameLength = U16(zip, cursor + 28u);
        const std::size_t next = cursor + 46u + nameLength +
                U16(zip, cursor + 30u) + U16(zip, cursor + 32u);
        const std::uint32_t localOffset = U32(zip, cursor + 42u);
        if (next > zip.size()) return false;
        const std::string originalName(
                reinterpret_cast<const char *>(zip.data() + cursor + 46u),
                nameLength);
        const std::string name = NormalizePath(originalName);
        bool matches = name == wanted;
        if (imageBaseName) {
            const std::size_t dot = name.rfind('.');
            const std::size_t slash = name.rfind('/');
            const bool hasExtension =
                    dot != std::string::npos &&
                    (slash == std::string::npos || dot > slash);
            const std::string extension =
                    hasExtension ? name.substr(dot) : std::string{};
            matches = (extension == ".dds" || extension == ".tga" ||
                       extension == ".png" || extension == ".jpg" ||
                       extension == ".jpeg" || extension == ".bmp") &&
                      name.substr(0u, dot) == wanted;
        }
        if (!matches) {
            cursor = next;
            continue;
        }
        if (static_cast<std::size_t>(localOffset) + 30u > zip.size() ||
            U32(zip, localOffset) != 0x04034b50u) {
            return false;
        }
        const std::size_t dataOffset = static_cast<std::size_t>(localOffset) + 30u +
                U16(zip, localOffset + 26u) + U16(zip, localOffset + 28u);
        if (dataOffset > zip.size() || compressedSize > zip.size() - dataOffset) {
            return false;
        }
        if (method == 0u) {
            output->assign(zip.begin() + dataOffset,
                           zip.begin() + dataOffset + compressedSize);
            if (output->size() != uncompressedSize) return false;
        } else {
            if (method != 8u) return false;
            // Deflate expands at most 1032:1; a larger size is a bad header.
            if (uncompressedSize > static_cast<std::size_t>(compressedSize) * 1032u + 1024u) {
                return false;
            }
            output->resize(uncompressedSize);
            z_stream stream{};
            stream.next_in = const_cast<Bytef *>(zip.data() + dataOffset);
            stream.avail_in = compressedSize;
            stream.next_out = output->data();
            stream.avail_out = uncompressedSize;
            if (inflateInit2(&stream, -MAX_WBITS) != Z_OK) return false;
            const int result = inflate(&stream, Z_FINISH);
            inflateEnd(&stream);
            if (result != Z_STREAM_END || stream.total_out != uncompressedSize) {
                return false;
            }
        }
        if (entryName != nullptr) *entryName = originalName;
        return true;
    }
    return false;
}

}  // namespace

std::string GameFile::Text() const {
    for (const auto &[value, name] : AreaNames) {
        if (value == area_) return std::string(name) + ':' + path_;
    }
    return path_;
}

GameFile GameFile::FromText(const Provider &files, std::string_view text) {
    const std::size_t colon = text.find(':');
    if (colon != std::string_view::npos) {
        for (const auto &[value, name] : AreaNames) {
            if (text.substr(0u, colon) == name) {
                return GameFile(files, value,
                                std::string(text.substr(colon + 1u)));
            }
        }
    }
    return GameFile(files, Area::GameData, std::string(text));
}

bool GameFile::Read(std::vector<std::uint8_t> *bytes) const {
    return files_ != nullptr && files_->Read(area_, path_, bytes);
}

bool GameFile::Exists() const {
    return files_ != nullptr && files_->Exists(area_, path_);
}

std::filesystem::path GameFile::LocalPath() const {
    return files_ != nullptr ? files_->LocalPath(area_, path_)
                             : std::filesystem::path{};
}

GameFile GameFile::operator/(std::string_view child) const {
    GameFile result = *this;
    while (!child.empty() && (child.front() == '\\' || child.front() == '/')) {
        child.remove_prefix(1u);
    }
    if (!result.path_.empty() && result.path_.back() != '\\' &&
        result.path_.back() != '/') {
        result.path_.push_back('\\');
    }
    result.path_.append(child.data(), child.size());
    return result;
}

GameFile GameFile::parent_path() const {
    GameFile result = *this;
    const std::size_t separator = result.path_.find_last_of("\\/");
    result.path_.erase(separator == std::string::npos ? 0u : separator);
    return result;
}

std::filesystem::path GameFile::filename() const {
    const std::size_t separator = path_.find_last_of("\\/");
    return std::filesystem::path(
            separator == std::string::npos ? path_ : path_.substr(separator + 1u));
}

std::filesystem::path GameFile::extension() const {
    return filename().extension();
}

GameFile FindUserContent(const Provider &files, std::string_view logicalPath) {
    for (const Area area : {Area::User, Area::GameData, Area::Downloads}) {
        if (files.Exists(area, logicalPath)) {
            return GameFile(files, area, std::string(logicalPath));
        }
    }
    return {};
}

bool ExtractZipEntry(const std::vector<std::uint8_t> &zip,
                     std::string_view wantedName,
                     std::vector<std::uint8_t> *output) {
    return ExtractZip(zip, wantedName, false, output, nullptr);
}

bool ExtractZipImageByBaseName(const std::vector<std::uint8_t> &zip,
                               std::string_view baseName,
                               std::vector<std::uint8_t> *output,
                               std::string *entryName) {
    return ExtractZip(zip, baseName, true, output, entryName);
}

namespace {

// The zip's central directory, by normalized path under the mount folder.
class ZipProvider final : public Provider {
public:
    struct Entry {
        std::string path;
        std::uint32_t uncompressedSize = 0u;
    };

    // `place` maps an entry's normalized name to its normalized path in
    // the area; empty leaves the entry out.
    ZipProvider(std::vector<std::uint8_t> zip, Area area,
                std::function<std::string(const std::string &)> place)
            : zip_(std::move(zip)), area_(area), place_(std::move(place)) {}

    bool Index() {
        if (zip_.size() < 22u) return false;
        const std::size_t searchBegin =
                zip_.size() > 65557u ? zip_.size() - 65557u : 0u;
        std::size_t endRecord = std::string::npos;
        for (std::size_t cursor = zip_.size() - 22u;; --cursor) {
            if (U32(zip_, cursor) == 0x06054b50u) {
                endRecord = cursor;
                break;
            }
            if (cursor == searchBegin) break;
        }
        if (endRecord == std::string::npos) return false;
        const std::uint16_t count = U16(zip_, endRecord + 10u);
        std::size_t cursor = U32(zip_, endRecord + 16u);
        for (std::uint16_t index = 0u; index < count; ++index) {
            if (cursor + 46u > zip_.size() || U32(zip_, cursor) != 0x02014b50u) {
                return false;
            }
            const std::uint16_t nameLength = U16(zip_, cursor + 28u);
            const std::size_t next = cursor + 46u + nameLength +
                    U16(zip_, cursor + 30u) + U16(zip_, cursor + 32u);
            if (next > zip_.size()) return false;
            const std::string name(
                    reinterpret_cast<const char *>(zip_.data() + cursor + 46u),
                    nameLength);
            if (!name.empty() && name.back() != '/' && name.back() != '\\') {
                const std::string key = place_(NormalizePath(name));
                if (!key.empty()) entries_[key] = {name, U32(zip_, cursor + 24u)};
            }
            cursor = next;
        }
        return true;
    }

    bool Read(Area area, std::string_view path,
              std::vector<std::uint8_t> *bytes) const override {
        const Entry *entry = Find(area, path);
        return entry != nullptr && ExtractZipEntry(zip_, entry->path, bytes);
    }

    void List(Area area, std::string_view directory,
              std::vector<FileInfo> *files) const override {
        if (area != area_ || files == nullptr) return;
        std::string prefix = NormalizePath(directory);
        if (!prefix.empty()) prefix.push_back('/');
        for (const auto &[key, entry] : entries_) {
            if (key.compare(0u, prefix.size(), prefix) == 0) {
                files->push_back({key, entry.uncompressedSize, 0u});
            }
        }
    }

    std::optional<FileInfo> Stat(Area area,
                                 std::string_view path) const override {
        const Entry *entry = Find(area, path);
        if (entry == nullptr) return std::nullopt;
        return FileInfo{NormalizePath(path), entry->uncompressedSize, 0u};
    }

private:
    const Entry *Find(Area area, std::string_view path) const {
        if (area != area_) return nullptr;
        const auto found = entries_.find(NormalizePath(path));
        return found == entries_.end() ? nullptr : &found->second;
    }

    std::vector<std::uint8_t> zip_;
    Area area_;
    std::function<std::string(const std::string &)> place_;
    std::map<std::string, Entry> entries_;
};

}  // namespace

std::shared_ptr<const Provider> MountZip(std::vector<std::uint8_t> zip,
                                         Area area, std::string_view folder) {
    const std::string mount = NormalizePath(folder);
    auto provider = std::make_shared<ZipProvider>(
            std::move(zip), area, [mount](const std::string &name) {
                return mount.empty() ? name : mount + '/' + name;
            });
    if (!provider->Index()) return nullptr;
    return provider;
}

std::shared_ptr<const Provider> WithTrackMod(
        std::shared_ptr<const Provider> files, std::string_view environment,
        std::string_view modPath) {
    if (!files || modPath.empty() || environment.empty()) return files;
    const GameFile mod = FindUserContent(*files, modPath);
    std::vector<std::uint8_t> zip;
    if (mod.empty() || !mod.Read(&zip)) return files;
    // A mod's Image folder replaces the environment's texture images
    // (Media\\Texture\\Image), its Moods folder the mood files
    // (Media\\Moods); the rest sits beside the images.
    const std::string media = NormalizePath(environment) + "/media/";
    auto mounted = std::make_shared<ZipProvider>(
            std::move(zip), Area::GameData, [media](const std::string &name) {
                if (name.compare(0u, 6u, "moods/") == 0) return media + name;
                return media + "texture/" + name;
            });
    if (!mounted->Index()) return files;
    return Layer({std::move(mounted), std::move(files)});
}

std::function<bool(std::string_view, std::vector<std::uint8_t> *)>
GameDataReaderOf(std::shared_ptr<const Provider> files) {
    return [files = std::move(files)](std::string_view path,
                                      std::vector<std::uint8_t> *bytes) {
        return files->Read(Area::GameData, path, bytes);
    };
}

std::vector<FileInfo> PackIdentity(const Provider &files) {
    std::vector<FileInfo> packs;
    files.List(Area::Packs, {}, &packs);
    // The packs folder's own files only, as the cache keys always took them.
    packs.erase(std::remove_if(packs.begin(), packs.end(),
                               [](const FileInfo &info) {
                                   return info.path.find_first_of("/\\") !=
                                          std::string::npos;
                               }),
                packs.end());
    std::sort(packs.begin(), packs.end(),
              [](const FileInfo &a, const FileInfo &b) { return a.path < b.path; });
    return packs;
}

}  // namespace foreverviewer::assets
