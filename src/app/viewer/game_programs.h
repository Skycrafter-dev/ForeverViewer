#pragma once

#include <cstdlib>

namespace foreverviewer {

// The world, vehicles and sprites draw through the game's own programs
// (FOREVERVIEWER_AUTHORED_WORLD).
inline bool GamePrograms() {
    static const bool enabled = std::getenv("FOREVERVIEWER_AUTHORED_WORLD") != nullptr;
    return enabled;
}

}  // namespace foreverviewer
