#pragma once

#include <cstdlib>
#include <cstring>
#include <string>

namespace foreverviewer {

// The world, vehicles and sprites draw through the game's own programs.
inline bool GamePrograms() { return true; }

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
// FOREVERVIEWER_GAME_EXCLUDE=world,vehicles,sprites,prepass,fog,flares,particles,
// background (the background lists), multipass, unlit (the
// non-prelit copies; useunlit: made but unused), useprojector).
inline bool GameProgramsExclude(const char *part) {
    static const char *list = std::getenv("FOREVERVIEWER_GAME_EXCLUDE");
    if (list == nullptr) return false;
    const char *found = std::strstr(list, part);
    return found != nullptr;
}

// Whether the VDep capture draws through the game's programs (not yet by
// default: its grass comes out brighter and sharper than the game's;
// FOREVERVIEWER_GAME_VDEP=1 turns it on).
inline bool GameVdepCapture() {
    static const bool enabled = std::getenv("FOREVERVIEWER_GAME_VDEP") != nullptr;
    return enabled;
}

}  // namespace foreverviewer
