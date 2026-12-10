#pragma once
#include "app/viewer/authored_shader_geometry.h"
#include "app/viewer/authored_shader_gpu.h"
#include "app/viewer/authored_shader_pipeline.h"
#include "app/viewer/native_world_resources.h"
#include "app/viewer/native_world_shader_constants.h"
#include "engine/core/func_shader.h"
#include "engine/rendering/plug_shader_fixed_pixel.h"
#include <atomic>
#include <unordered_map>
class CPlugBitmapAddress;
class CPlugShaderGeneric;
namespace foreverviewer {
// A fixed-function pass's compiled program pair, shared by the passes with
// the same generated texts.
struct AuthoredFixedPassPrograms {
    std::unique_ptr<AuthoredShaderGpu> vertex, pixel;
    // A pass's own vertex program over the fixed-function pixel stages
    // (its shader's, not owned): drawn with it instead of the generated one.
    const AuthoredShaderGpu *passVertex = nullptr;
    const AuthoredShaderGpu &Vertex() const { return passVertex != nullptr ? *passVertex : *vertex; }
    std::unique_ptr<AuthoredShaderPipeline> pipeline;
    std::unique_ptr<AuthoredShaderGeometry> geometry;
};
// A pass without programs, drawn as the game draws it: the vertex program the
// engine generates for it (GetFixedVHlsl) and its recorded fixed-function
// pixel stages, both compiled like the installed programs.
class AuthoredFixedPass {
public:
    struct Sampler {
        NativeAuthoredSampler reflected;
        std::uint32_t stage = 0, layer = 0;
    };
    // The texture of a stage's layer (by layer index).
    using TextureProvider = std::function<std::optional<AuthoredShaderTextureBinding>(
            const NativeAuthoredSampler &, std::uint32_t layer, CPlugBitmapAddress &)>;
    using Programs = AuthoredFixedPassPrograms;
    using ProgramCache = std::unordered_map<std::string, std::shared_ptr<Programs>>;
    static std::unique_ptr<AuthoredFixedPass> Create(vk::Gpu &gpu, const NativeWorldResources &resources,
            NativeWorldResources::Material material, ProgramCache *cache, std::string *error);
    ~AuthoredFixedPass();
    AuthoredFixedPass(const AuthoredFixedPass &) = delete;
    AuthoredFixedPass &operator=(const AuthoredFixedPass &) = delete;
    struct Draw {
        // Values the caller owns (the camera rows); asked first.
        NativeAuthoredValueProvider value;
        // The draw's retained state; the pass adds its layers and material.
        const NativeWorldShaderInputs *inputs = nullptr;
        // The material's projected-cloud transform (texture generation 12).
        std::optional<std::array<float, 6>> cloudXy;
        TextureProvider texture;
        // Whether a layer's uploaded texture stores its rows flipped from the
        // device's (the renderer's GL row order).
        std::function<bool(std::uint32_t layer)> flippedRows;
        const AuthoredVertexStream *streams = nullptr;
        std::size_t streamCount = 0;
        VkBuffer indices = VK_NULL_HANDLE;
        std::uint32_t count = 0;
        std::size_t indexByteOffset = 0;
        AuthoredShaderAlphaTest alphaTest;
        // Into the target's game batch (its draws kept, see GameSlotAdd).
        bool batchable = false;
    };
    bool UpdateUvFunctions(std::uint32_t selectedAdapterTimeMs, std::string *error);
    // Whether its layers move with time (its shader has a function).
    bool TimeDriven() const;
    bool DrawElements(const Draw &draw, std::string *error);
    const PlugShaderFixedPixel &Stages() const { return stages_; }
    const std::vector<Sampler> &Samplers() const { return samplers_; }
    const std::string &VertexText() const { return vertexText_; }
    CPlugShader *Shader() const { return shader_.Get(); }
    const std::string &PixelText() const { return pixelText_; }
    // A kept draw's value of this frame (its inputs and the material's cloud
    // transform; the pass's layers brought to the time first).
    bool LoadKept(const NativeAuthoredValueRequest &request, const NativeWorldShaderInputs &inputs,
                  const std::optional<std::array<float, 6>> &cloudXy, NativeAuthoredWords *destination,
                  std::size_t count) const;
private:
    AuthoredFixedPass() = default;
    bool Load(const NativeAuthoredValueRequest &request, const Draw &draw,
              NativeAuthoredWords *destination, std::size_t count) const;
    vk::Gpu *gpu_ = nullptr;
    NativeWorldResources::Material material_;
    CMwNodRef<CPlugShader> shader_;
    CPlugShaderGeneric *generic_ = nullptr;
    PlugShaderFixedPixel stages_;
    std::string vertexText_, pixelText_;
    std::shared_ptr<Programs> programs_;
    std::vector<Sampler> samplers_;
    CMwNodRef<CFuncShader> function_;
    std::unique_ptr<CFuncShader::CCache> functionCache_;
    std::uint32_t uvTime_ = UINT32_MAX;
    std::atomic<std::uint64_t> uvCurrent_{0u};
};
} // namespace foreverviewer
