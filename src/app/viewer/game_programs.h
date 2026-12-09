#pragma once

#include <cstdlib>
#include <cstring>
#include <string>

namespace foreverviewer {

// The world, vehicles and sprites draw through the game's own programs
// (FOREVERVIEWER_AUTHORED_WORLD).
inline bool GamePrograms() {
    static const bool enabled = std::getenv("FOREVERVIEWER_AUTHORED_WORLD") != nullptr;
    return enabled;
}

// FOREVERVIEWER_GAME_SKIP_MATERIAL=A;B (diagnostic): materials whose path
// holds one of the parts draw through the hand-written path.
inline bool GameProgramsSkipMaterial(const std::string &path) {
    static const char *list = std::getenv("FOREVERVIEWER_GAME_SKIP_MATERIAL");
    if (list == nullptr) return false;
    const std::string parts = std::string(list) + ";";
    for (std::size_t start = 0, end; (end = parts.find(';', start)) != std::string::npos; start = end + 1)
        if (end > start && path.find(parts.substr(start, end - start)) != std::string::npos) return true;
    return false;
}

// Whether a part is left to the hand-written path (diagnostics:
// FOREVERVIEWER_GAME_EXCLUDE=world,vehicles,sprites,prepass,fog,flares,particles).
inline bool GameProgramsExclude(const char *part) {
    static const char *list = std::getenv("FOREVERVIEWER_GAME_EXCLUDE");
    if (list == nullptr) return false;
    const char *found = std::strstr(list, part);
    return found != nullptr;
}

}  // namespace foreverviewer
