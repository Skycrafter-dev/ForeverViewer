#include "app/viewer/authored_shader_geometry.h"
#include "engine/resources/plug_gpu_geometry.h"

#include <algorithm>
#include <stdexcept>

namespace foreverviewer {
namespace {
void Require(bool condition, const char *message) {
    if (!condition) throw std::runtime_error(message);
}
void Require(bool condition, const std::string &message) {
    if (!condition) throw std::runtime_error(message);
}

std::optional<VkFormat> VertexFormat(EPlugVDclType type, std::uint32_t usedMask) {
    // Types emitted by GetPlugRegType (00972cc0) / AddDeclarationStream
    // (0097dcf0), including the UBYTE4 -> D3DCOLOR device-capability fallback.
    switch (type) {
    case EPlugVDclType_Float1: return VK_FORMAT_R32_SFLOAT;
    case EPlugVDclType_Float2: return VK_FORMAT_R32G32_SFLOAT;
    case EPlugVDclType_Float3: return VK_FORMAT_R32G32B32_SFLOAT;
    case EPlugVDclType_Float4: return VK_FORMAT_R32G32B32A32_SFLOAT;
    case EPlugVDclType_ColorD3D: return VK_FORMAT_B8G8R8A8_UNORM;
    case EPlugVDclType_UByte4: return VK_FORMAT_R8G8B8A8_USCALED;
    case EPlugVDclType_Short4N: return VK_FORMAT_R16G16B16A16_SNORM;
    case EPlugVDclType_Dec3N:
        // The packed high two bits read as W. Native DEC3N supplies W=1;
        // this binding is exact only when the compiled program does not read W.
        if ((usedMask & 8u) == 0u) return VK_FORMAT_A2B10G10R10_SNORM_PACK32;
        return {};
    default: return {};
    }
}

std::optional<EPlugVDcl> Declaration(const AuthoredShaderSemantic &input) {
    std::string name = input.name;
    for (auto &c : name) if (c >= 'a' && c <= 'z') c = static_cast<char>(c - ('a' - 'A'));
    const auto packed = ReflectPlugGpuGeometry(true, {{PlugGpuSemanticUsage(name), input.index}}, {}).inputs;
    for (unsigned index = 0; index < 22; ++index) {
        const auto declaration = static_cast<EPlugVDcl>(index);
        if (packed == PlugVDclDefaultMask(declaration)) return declaration;
    }
    return {};
}
} // namespace

struct AuthoredShaderGeometry::State {
    struct Input { EPlugVDcl declaration; std::uint32_t location; std::uint32_t usedMask; };
    vk::Gpu *gpu = nullptr;
    std::vector<Input> inputs;
    bool active = false;
};

struct AuthoredGeometryScope::State {
    std::shared_ptr<AuthoredShaderGeometry::State> geometry;
    vk::VertexInputState vertices;
    explicit State(std::shared_ptr<AuthoredShaderGeometry::State> owner)
        : geometry(std::move(owner)), vertices(geometry->gpu->Main().Vertices()) {
        geometry->active = true;
    }
    ~State() {
        geometry->gpu->Main().Vertices() = vertices;
        geometry->active = false;
    }
};

AuthoredGeometryScope::AuthoredGeometryScope(std::unique_ptr<State> state) : state_(std::move(state)) {}
AuthoredGeometryScope::~AuthoredGeometryScope() = default;
AuthoredShaderGeometry::AuthoredShaderGeometry(std::shared_ptr<State> state) : state_(std::move(state)) {}
AuthoredShaderGeometry::~AuthoredShaderGeometry() = default;

std::unique_ptr<AuthoredShaderGeometry> AuthoredShaderGeometry::Create(vk::Gpu &gpu,
        const CompiledAuthoredShader &vertex, std::string *error) {
    if (error) error->clear();
    try {
        Require(vertex.stage == AuthoredShaderStage::Vertex, "Geometry requires a vertex program");
        const auto maximum = std::min<std::uint32_t>(gpu.GetDevice().Properties().limits.maxVertexInputAttributes,
                                                     vk::MaxVertexAttributes);
        auto state = std::make_shared<State>();
        state->gpu = &gpu;
        for (const auto &input : vertex.inputs) {
            if (input.usedMask == 0) continue;
            const auto declaration = Declaration(input);
            Require(declaration && input.systemValue == 0 && (input.usedMask & ~15u) == 0u,
                    "Unsupported native vertex semantic");
            Require(input.location < maximum, "Vertex attribute exceeds device limit");
            Require(std::none_of(state->inputs.begin(), state->inputs.end(), [&](const auto &previous) {
                return previous.location == input.location;
            }), "Conflicting vertex attribute locations");
            state->inputs.push_back({*declaration, input.location, input.usedMask});
        }
        return std::unique_ptr<AuthoredShaderGeometry>(new AuthoredShaderGeometry(std::move(state)));
    } catch (const std::exception &failure) {
        if (error) *error = failure.what();
        return {};
    }
}

std::unique_ptr<AuthoredGeometryScope> AuthoredShaderGeometry::Bind(
        const AuthoredVertexStream *streams, std::size_t count, VkBuffer indices, std::string *error) {
    if (error) error->clear();
    try {
        Require(!state_->active, "Geometry already has an active draw scope");
        Require(indices != VK_NULL_HANDLE && (streams != nullptr || count == 0),
                "Incomplete vertex stream request");
        const auto source = [&](EPlugVDcl declaration) -> const AuthoredVertexStream * {
            const AuthoredVertexStream *result = nullptr;
            for (std::size_t i = 0; i < count; ++i) if (streams[i].declaration == declaration) {
                Require(result == nullptr, "Ambiguous vertex stream semantic");
                result = streams + i;
            }
            return result;
        };
        for (const auto &input : state_->inputs) {
            const auto *stream = source(input.declaration);
            Require(stream && stream->buffer != VK_NULL_HANDLE,
                    "Missing native vertex stream " + std::to_string(static_cast<unsigned>(input.declaration)));
            Require(VertexFormat(stream->type, input.usedMask).has_value(), "Unsupported native vertex format");
        }
        auto previous = std::make_unique<AuthoredGeometryScope::State>(state_);
        vk::VertexInputState &vertices = state_->gpu->Main().Vertices();
        vertices.Clear();
        // One binding per input: each stream starts at its own offset.
        std::uint32_t binding = 0u;
        for (const auto &input : state_->inputs) {
            const auto &stream = *source(input.declaration);
            vertices.Binding(binding, stream.buffer, stream.offset, stream.stride);
            vertices.Attribute(input.location, binding, *VertexFormat(stream.type, input.usedMask), 0u);
            ++binding;
        }
        vertices.indexBuffer = indices;
        vertices.indexType = VK_INDEX_TYPE_UINT32;
        return std::unique_ptr<AuthoredGeometryScope>(new AuthoredGeometryScope(std::move(previous)));
    } catch (const std::exception &failure) {
        if (error) *error = failure.what();
        return {};
    }
}

}  // namespace foreverviewer
