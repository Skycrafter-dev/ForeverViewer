#pragma once

#include <cstdlib>
#include <cstring>

namespace foreverviewer {

// The world, vehicles and sprites draw through the game's own programs
// (FOREVERVIEWER_AUTHORED_WORLD).
inline bool GamePrograms() {
    static const bool enabled = std::getenv("FOREVERVIEWER_AUTHORED_WORLD") != nullptr;
    return enabled;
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
