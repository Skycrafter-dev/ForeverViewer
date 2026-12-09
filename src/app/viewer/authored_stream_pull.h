#pragma once

// A vertex program that reads its inputs from its streams by address (their
// elements at gl_VertexIndex) instead of vertex attributes: draws of
// different streams then share their vertex input state (and go as one
// multi-draw). Each input's stream is a uvec4 uniform naming its buffer in
// the GPU's buffer table (see VertexFetchFunction), as AuthoredShaderGeometry
// would bind it.

#include "app/viewer/authored_shader_compiler.h"
#include "app/viewer/authored_shader_geometry.h"

#include <array>
#include <optional>
#include <string>
#include <vector>

namespace foreverviewer {

struct PulledVertexInput {
    std::uint32_t location = 0u;
    EPlugVDcl declaration = EPlugVDcl_Position;
    std::uint32_t usedMask = 0u;
    // Its stream's uniform.
    std::string uniform;
};

// The vertex program's text with its inputs pulled (its main renamed and
// called by a main that fetches them first); the inputs, in `inputs`.
// Throws when an input has no declaration it can be pulled from.
std::string PullVertexInputs(const std::string &glsl, const CompiledAuthoredShader &vertex,
                             std::vector<PulledVertexInput> *inputs);

// The fetch function (`vec4 fvFetch(uvec4 stream, uint vertex)`) and the
// extensions it needs, for texts that pull their own way.
const char *VertexFetchExtensions();
const char *VertexFetchFunction();

// Whether a stream of `type` can be pulled for an input reading `usedMask`.
bool PullableVertexType(EPlugVDclType type, std::uint32_t usedMask);
// A stream's uniform words (see VertexFetchFunction), from its buffer's
// table index and its offset there; none when it cannot be pulled.
std::optional<std::array<std::uint32_t, 4>> PulledStream(std::uint32_t tableIndex, VkDeviceSize offset,
                                                         std::uint32_t stride, EPlugVDclType type,
                                                         std::uint32_t usedMask);
// The storage block of the buffer table the fetch reads (bound to
// vk::Gpu::BufferTable).
constexpr const char *VertexFetchTableBlock = "FvBuffers";

// The declaration an input semantic is bound from (AuthoredShaderGeometry's).
std::optional<EPlugVDcl> VertexInputDeclaration(const AuthoredShaderSemantic &input);

// The program's unbounded loops (vkd3d's `for (;;)` / `while (true)` of
// D3D9 rep and loop, whose counts the game's hardware caps at 255) bounded
// at 256 iterations: a wrong count register cannot hang the GPU.
std::string GuardLoops(const std::string &glsl);

// Inserts `declarations` after the #version and #extension lines.
std::string InsertAfterVersion(const std::string &text, const std::string &declarations);

}  // namespace foreverviewer
