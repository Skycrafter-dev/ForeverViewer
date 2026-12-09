#pragma once

#include "app/viewer/authored_shader_geometry.h"
#include "app/viewer/authored_shader_pipeline.h"
#include "app/viewer/authored_shader_gpu.h"
#include "app/viewer/native_world_resources.h"
#include "app/viewer/native_world_shader_constants.h"
#include "engine/core/func_shader.h"

class CPlugBitmapAddress;

namespace foreverviewer {

// A linked pass keeps its material/FID owner, pass FX values and GPU identities.
// Raster state and the selected shader context remain the caller's responsibility.
class AuthoredWorldPass {
public:
    struct Contract {
        struct Stage {
            PlugGpuCompileState compilation;
            PlugGpuCompileMacros macros;
            std::string profile;
            NativeAuthoredBindings bindings;
            std::vector<AuthoredShaderSemantic> inputs;
        };
        struct Sampler {
            NativeAuthoredSampler reflected;
            std::uint32_t declaration = 0;
            std::uint32_t bitmapIndex = 0;
        };
        std::array<Stage, 2> stages;
        std::vector<Sampler> samplers;
        std::uint32_t precedingSamplers = 0;
    };
    using TextureProvider = std::function<std::optional<AuthoredShaderTextureBinding>(
            const NativeAuthoredSampler &, CPlugBitmapAddress &)>;
    static std::unique_ptr<AuthoredWorldPass> Create(vk::Gpu &gpu, NativeWorldResources::Material material,
            std::uint32_t passIndex, std::string *error);
    ~AuthoredWorldPass();
    AuthoredWorldPass(const AuthoredWorldPass &) = delete;
    AuthoredWorldPass &operator=(const AuthoredWorldPass &) = delete;

    struct Draw {
        NativeAuthoredValueProvider value;
        TextureProvider texture;
        const AuthoredVertexStream *streams = nullptr;
        std::size_t streamCount = 0;
        VkBuffer indices = VK_NULL_HANDLE;
        std::uint32_t count = 0;
        std::size_t indexByteOffset = 0;
        // Added to each index (an animated mesh's current frame).
        std::int32_t vertexOffset = 0;
        AuthoredShaderAlphaTest alphaTest;
    };
    bool DrawElements(const Draw &draw, std::string *error);
    // Only time-driven UV functions are admitted here. Bitmap-copy functions
    // and external input controllers require their own retained producers.
    bool UpdateUvFunctions(std::uint32_t selectedAdapterTimeMs, std::string *error);
    bool LoadUvConstants(const NativeAuthoredValueRequest &request,
                         NativeAuthoredWords *destination, std::size_t count) const;
    // Whether the layer a texture-coordinate builtin's usage names generates
    // projected-cloud coordinates (generation 12).
    bool ProjectsClouds(std::uint32_t usage) const;
    // Any builtin from the draw's retained state, with this pass's layers
    // (and, for a CPlugShaderGeneric, its material colours) added.
    bool LoadConstants(const NativeAuthoredValueRequest &request, const NativeWorldShaderInputs &draw,
                       NativeAuthoredWords *destination, std::size_t count) const;
    CPlugShader &Shader() const { return *shader_; }
    // The selected pass while it is still the shader's.
    const CPlugShaderPass *Pass() const { return HasCurrentPass() ? pass_ : nullptr; }
    const CompiledAuthoredShaderPair &Shaders() const { return pipeline_->Shaders(); }
    // Snapshot of the actual selected/compiled pass, not a material-mode preset.
    const Contract &Inputs() const { return contract_; }

private:
    AuthoredWorldPass() = default;
    vk::Gpu *gpu_ = nullptr;
    bool HasCurrentPass() const;
    NativeWorldResources::Material material_;
    CMwNodRef<CPlugShader> shader_;
    // Archive-owned passes use unique ownership, not Mw reference ownership.
    // Keep their shader alive and validate the list identity before each use.
    const CPlugShaderPass *pass_ = nullptr;
    std::uint32_t passIndex_ = 0;
    std::unique_ptr<AuthoredShaderPipeline> pipeline_;
    std::unique_ptr<AuthoredShaderGeometry> geometry_;
    Contract contract_;
    std::array<std::shared_ptr<const AuthoredShaderGpu::Program>, 2> publications_;
    CMwNodRef<CFuncShader> function_;
    std::unique_ptr<CFuncShader::CCache> functionCache_;
    // The current draw's inputs with this pass's layers and material, and
    // their constant producer: built at its first request (DrawElements
    // starts a new draw).
    struct DrawConstants {
        std::uint64_t draw = 0;
        bool valid = false;
        NativeWorldShaderInputs inputs;
        std::optional<NativeWorldShaderConstants> producer;
    };
    mutable std::uint64_t drawSerial_ = 0;
    mutable std::unique_ptr<DrawConstants> drawConstants_;
};

} // namespace foreverviewer
