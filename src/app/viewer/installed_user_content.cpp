#include "app/viewer/installed_user_content.h"

#include <fstream>

#include "engine/core/fast_string.h"
#include "engine/resources/system_file_name.h"

namespace foreverviewer {

std::string RaceBestReplayFileName(
        const std::string &profileLogin, const std::string &mapName) {
    // CTrackMania::GetQuickFileName uses the profile login, not its nickname.
    CFastStringInt source;
    source.SetUtf8(SStringParam(profileLogin + "_" + mapName + ".Replay.gbx"));
    CFastStringInt filtered;
    CSystemFileName::FilterFileName(filtered, source, 0, 0);
    CFastString encoded;
    filtered.GetUtf8(encoded, 0);
    return std::string(encoded.View());
}

bool ReadFileBytes(const std::filesystem::path &path,
                   std::vector<unsigned char> *bytes) {
    if (bytes == nullptr) return false;
    std::ifstream input(path, std::ios::binary);
    if (!input) return false;
    input.seekg(0, std::ios::end);
    const std::streamoff size = input.tellg();
    if (size < 0) return false;
    input.seekg(0, std::ios::beg);
    bytes->resize(static_cast<std::size_t>(size));
    return input.read(reinterpret_cast<char *>(bytes->data()), size).good();
}

bool ExtractZipFile(const assets::GameFile &zip,
                    const std::string &wantedName,
                    std::vector<unsigned char> *output) {
    std::vector<unsigned char> bytes;
    return output != nullptr && zip.Read(&bytes) &&
           assets::ExtractZipEntry(bytes, wantedName, output);
}

bool ExtractZipImageByBaseName(const assets::GameFile &zip,
                               const std::string &baseName,
                               std::vector<unsigned char> *output,
                               std::string *entryName) {
    std::vector<unsigned char> bytes;
    return output != nullptr && zip.Read(&bytes) &&
           assets::ExtractZipImageByBaseName(bytes, baseName, output,
                                             entryName);
}

}  // namespace foreverviewer
