#pragma once

#include "app/viewer/authored_shader_compiler.h"
#include "engine/rendering/plug_vertex_declaration.h"

#include "app/vk/gpu.h"
#include <cstddef>
#include <memory>

namespace foreverviewer {

struct AuthoredVertexStream {
    EPlugVDcl declaration = EPlugVDcl_Position;
    EPlugVDclType type = EPlugVDclType_Float3;
    VkBuffer buffer = VK_NULL_HANDLE;
    std::uint32_t stride = 0;
    std::size_t offset = 0;
};

class AuthoredGeometryScope {
public:
    ~AuthoredGeometryScope();
    AuthoredGeometryScope(const AuthoredGeometryScope &) = delete;
    AuthoredGeometryScope &operator=(const AuthoredGeometryScope &) = delete;
private:
    friend class AuthoredShaderGeometry;
    struct State;
    explicit AuthoredGeometryScope(std::unique_ptr<State> state);
    std::unique_ptr<State> state_;
};

// Semantic routing is independent of physical attribute locations and stream
// layout. Sources retain the native upload format, including packed COLOR and
// unit vectors; neither shader reflection nor update policy chooses a format.
class AuthoredShaderGeometry {
public:
    static std::unique_ptr<AuthoredShaderGeometry> Create(vk::Gpu &gpu,
            const CompiledAuthoredShader &vertex, std::string *error);
    ~AuthoredShaderGeometry();
    AuthoredShaderGeometry(const AuthoredShaderGeometry &) = delete;
    AuthoredShaderGeometry &operator=(const AuthoredShaderGeometry &) = delete;

    // Validates required semantics, formats and buffers before changing the
    // draw state's vertex input; the scope restores the previous input.
    std::unique_ptr<AuthoredGeometryScope> Bind(const AuthoredVertexStream *streams,
            std::size_t count, VkBuffer indices, std::string *error);

private:
    friend class AuthoredGeometryScope;
    struct State;
    explicit AuthoredShaderGeometry(std::shared_ptr<State> state);
    std::shared_ptr<State> state_;
};

} // namespace foreverviewer
