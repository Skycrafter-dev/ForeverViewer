#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include "app/assets/game_files.h"

namespace foreverviewer {

bool ReadFileBytes(const std::filesystem::path &path,
                   std::vector<unsigned char> *bytes);

inline bool ReadFileBytes(const assets::GameFile &file,
                          std::vector<unsigned char> *bytes) {
    return bytes != nullptr && file.Read(bytes);
}

bool ExtractZipFile(const assets::GameFile &zip,
                    const std::string &wantedName,
                    std::vector<unsigned char> *output);

bool ExtractZipImageByBaseName(const assets::GameFile &zip,
                               const std::string &baseName,
                               std::vector<unsigned char> *output,
                               std::string *entryName);

// The player's file, else GameData's, else a downloaded copy; empty when
// none has it.
inline assets::GameFile ResolveUserContent(const assets::Provider &files,
                                           const std::string &logicalPath) {
    return assets::FindUserContent(files, logicalPath);
}

std::string RaceBestReplayFileName(
        const std::string &profileLogin, const std::string &mapName);

}  // namespace foreverviewer
