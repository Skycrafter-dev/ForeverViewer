#pragma once

#include "native_deferred_prepass_draw.h"
#include "native_shadow_caster_shader.h"
#include "native_shadow_caster_submission.h"

namespace foreverviewer {

struct NativeShadowCasterParameters {
    bool alphaTest = false;
    std::array<std::array<float, 4>, 5> vertex{};
    float slopeCoordinateScale = 0.0f;
    vk::TextureId slopeTexture = 0;
    vk::SamplerDesc slopeSampler;
    vk::TextureId alphaTexture = 0;
    vk::SamplerDesc alphaSampler;
    NativeShadowCasterExport exportMode = NativeShadowCasterExport::Float32;
};

// Scene submissions supply resources, never precomputed shader registers.
struct NativeShadowCasterResources {
    bool alphaTest = false;
    vk::TextureId slopeTexture = 0;
    vk::SamplerDesc slopeSampler;
    vk::TextureId alphaTexture = 0;
    vk::SamplerDesc alphaSampler;
    NativeShadowCasterExport exportMode = NativeShadowCasterExport::Float32;
};

struct NativeShadowCasterBias {
    // Resolved depth-bias units, NOT D3D9 normalized bias. The caller must
    // qualify the physical depth format and driver mapping.
    bool enabled = false;
    float slope = 0.0f, units = 0.0f, clamp = 0.0f;
};

// Prepared floating shadow casters share the prepass geometry/raster contract.
// Caller owns collection, mipmapped slope/alpha resources, target allocation,
// white/depth clears and the one-pixel viewport border. Draw takes registers;
// DrawScene derives them from the retained scene and computed projection. This
// neither uploads captured targets nor enables the displayed shadow renderer.
// Draw state changes are not restored.
class NativeShadowCasterRenderer {
public:
    explicit NativeShadowCasterRenderer(vk::Gpu &gpu) : gpu_(gpu) {}
    NativeShadowCasterRenderer(const NativeShadowCasterRenderer &) = delete;
    NativeShadowCasterRenderer &operator=(const NativeShadowCasterRenderer &) = delete;
    static bool Supported(bool) { return true; }
    // Reject unsupported scene providers before changing any state.
    bool DrawScene(const NativePrepassGeometry &geometry,
            const NativeWorldObjectVisual &visual, std::uint32_t sourceShaderFlags,
            const NativeDirectionalShadowCasterPass &pass, const NativeShadowCasterResources &resources,
            const NativePrepassRaster &raster, const NativeShadowCasterBias &bias) {
        const auto constants = BuildNativeShadowCasterSceneConstants(visual, sourceShaderFlags, pass);
        if (!constants) return false;
        NativeShadowCasterParameters parameters;
        parameters.alphaTest = resources.alphaTest;
        parameters.vertex = constants->vertex;
        parameters.slopeCoordinateScale = constants->slopeCoordinateScale;
        parameters.slopeTexture = resources.slopeTexture; parameters.slopeSampler = resources.slopeSampler;
        parameters.alphaTexture = resources.alphaTexture; parameters.alphaSampler = resources.alphaSampler;
        parameters.exportMode = resources.exportMode;
        Draw(geometry, parameters, raster, bias);
        return true;
    }
    void Draw(const NativePrepassGeometry &geometry,
            const NativeShadowCasterParameters &parameters,
            const NativePrepassRaster &raster,
            const NativeShadowCasterBias &bias) {
        if (!geometry.vertices ||
                (geometry.primitive != VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST &&
                 geometry.primitive != VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP) ||
                (!geometry.indexed && geometry.baseVertex) || raster.colorMask > 15u ||
                raster.scissor[2] < 0 || raster.scissor[3] < 0 || !parameters.slopeTexture ||
                (parameters.alphaTest && !parameters.alphaTexture) ||
                (parameters.exportMode != NativeShadowCasterExport::Float32 &&
                 parameters.exportMode != NativeShadowCasterExport::FusedBiasRtzHalf))
            throw std::invalid_argument("Unsupported prepared native shadow caster");
        if (bias.enabled && bias.clamp != 0.0f && !gpu_.GetDevice().Capabilities().depthBiasClamp)
            throw std::runtime_error("Native shadow bias clamp unavailable");
        auto &program = ProgramFor(parameters.alphaTest, parameters.exportMode);
        vk::DrawState &state = gpu_.Main();
        state.TopOrigin(true);
        state.ZeroToOneDepth(true);
        state.ProvokingFirst(true);
        // Native DXVK enables near/far clipping independently of depth clamp.
        state.DepthClamp(false);
        state.PolygonOffset(bias.enabled, bias.slope, bias.units, bias.clamp);
        state.PolygonMode(VK_POLYGON_MODE_FILL);
        state.Blend(false);
        state.Stencil(false);
        state.AlphaToCoverage(false);
        state.ClipPlanes(0u);
        state.Cull(raster.cullFace, VK_FRONT_FACE_CLOCKWISE);
        state.Depth(raster.depthTest, raster.depthWrite, raster.depthFunction);
        state.ColorMask(raster.colorMask & 1u, raster.colorMask & 2u, raster.colorMask & 4u, raster.colorMask & 8u);
        state.Viewport(raster.viewport[0], raster.viewport[1], raster.viewport[2], raster.viewport[3]);
        state.DepthRange(static_cast<float>(raster.depthRange[0]), static_cast<float>(raster.depthRange[1]));
        state.Scissor(true, raster.scissor[0], raster.scissor[1], raster.scissor[2], raster.scissor[3]);
        state.UseProgram(program.program.get());
        state.SetFloats(program.vertex, parameters.vertex[0].data(), 4u, 5u);
        state.Set(program.slopeScale, parameters.slopeCoordinateScale);
        state.SetTexture(program.slopeMap, parameters.slopeTexture, parameters.slopeSampler);
        if (parameters.alphaTest) state.SetTexture(program.alphaMap, parameters.alphaTexture, parameters.alphaSampler);
        state.Vertices() = *geometry.vertices;
        state.Topology(geometry.primitive);
        if (geometry.indexed) state.DrawIndexed(geometry.count, geometry.first, geometry.baseVertex);
        else state.Draw(geometry.count, geometry.first);
        state.ProvokingFirst(false);
    }

private:
    struct Program {
        std::unique_ptr<vk::Program> program;
        vk::Constant vertex, slopeScale, slopeMap, alphaMap;
    };
    vk::Gpu &gpu_;
    std::array<Program, 4> programs_{};

    Program &ProgramFor(bool alphaTest, NativeShadowCasterExport exportMode) {
        auto &program = programs_[unsigned(alphaTest) + 2u * unsigned(exportMode)];
        if (program.program) return program;
        vk::ProgramSources sources;
        sources.name = "native shadow caster";
        sources.vertex = NativeShadowCasterVertexShader(alphaTest);
        sources.fragment = NativeShadowCasterFragmentShader(alphaTest, exportMode);
        std::string error;
        program.program = vk::Program::Build(gpu_.GetDevice(), sources, &error);
        if (!program.program) throw std::runtime_error("Native shadow caster shader: " + error);
        program.vertex = program.program->Uniform("nativeVertex");
        program.slopeScale = program.program->Uniform("slopeCoordinateScale");
        program.slopeMap = program.program->Sampler("slopeMap");
        program.alphaMap = program.program->Sampler("alphaMap");
        return program;
    }
};

}  // namespace foreverviewer
