#pragma once

#include <cstdint>
#include <optional>
#include <string>

namespace foreverviewer {

class NativeWorldResources;

// A shadow caster's vertex program as the game generates it (standard
// shaders 1 to 4: POSITION times GbxVisualPrCamera, TEXCOORD0 passed on for
// alpha-tested casters), compiled as the game compiles it, as GLSL a caster
// program calls: its inputs, constants and outputs are plain globals.
// Defines, for the caller's program:
//   FV_GAME_POSITION       the POSITION input (vec4)
//   FV_GAME_TEXCOORD       the TEXCOORD0 input (vec4), if the program reads one
//   FV_GAME_CONSTANTS      the float constant registers (vec4 array)
//   FV_GAME_PR_REGISTER    GbxVisualPrCamera's first register (four, one per
//                          column of the row-vector matrix)
//   FV_GAME_TEXCOORD_OUT   the TEXCOORD0 output (vec4), if written
// and fvGameMain(), which runs the program (gl_Position is its oPos).
std::optional<std::string> NativeGameCasterVertexGlsl(const NativeWorldResources &resources,
                                                      std::uint32_t standardShader, std::string *error);

}  // namespace foreverviewer
