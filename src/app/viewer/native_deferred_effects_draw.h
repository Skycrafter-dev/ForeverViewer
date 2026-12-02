#pragma once

#include "native_deferred_blur_shader.h"
#include "native_deferred_manual_shadow_shader.h"
#include "native_deferred_occlusion_shader.h"
#include "native_deferred_shadow.h"
#include "native_deferred_shadow_shader.h"
#include "app/vk/gpu.h"

#include <array>
#include <cstdint>
#include <stdexcept>
#include <string>

namespace foreverviewer {

enum class NativeDeferredEffect { Occlusion, Blur15, Blur21 };

struct NativeDeferredEffectGeometry {
    // Location 0: float3 position; location 1: float2 texture coordinates.
    const vk::VertexInputState *vertices = nullptr;
    VkPrimitiveTopology primitive = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    std::uint32_t count = 0;
    bool indexed = false;
    std::uint32_t first = 0;
    std::int32_t baseVertex = 0;
};

struct NativeDeferredEffectRaster {
    // Positive-height viewport in native-top-row texture storage. The shader
    // already converts clip Y/Z; this is not the prepass clip-control mode.
    std::array<float, 4> viewport{};
    std::array<std::int32_t, 4> scissor{};
    std::array<double, 2> depthRange{0.0, 1.0};
    VkCullModeFlags cullFace = VK_CULL_MODE_NONE;
    std::uint32_t colorMask = 15u;
};

struct NativeDeferredEffectTexture {
    vk::TextureId texture = 0;
    vk::SamplerDesc sampler;
};

struct NativeDeferredEffectParameters {
    NativeDeferredEffect effect = NativeDeferredEffect::Occlusion;
    std::array<std::array<float, 4>, 13> vertex{};
    std::array<std::array<float, 4>, 12> pixel{};
    // AO: linear depth, packed normals, random field. Blur: linear depth,
    // previous color; the third slot is unused. All are caller-owned 2D views.
    std::array<NativeDeferredEffectTexture, 3> textures{};
};

struct NativeDeferredManualShadowParameters {
    unsigned shadowCount = 0;
    std::array<NativeDeferredShadowVector, 4> projection{};
    std::array<NativeDeferredShadowVector, 2> depthTexCoord{};
    NativeDeferredShadowConstants constants{};
    // Two packed rows per map: top.xy/top.wz, bottom.xy/bottom.wz.
    std::array<NativeDeferredShadowVector, 12> corners{};
    // XY: texel scales; Z: fractional-weight offset; W is unused.
    std::array<NativeDeferredShadowVector, 6> dimensions{};
    NativeDeferredEffectTexture depth{};
    std::array<NativeDeferredEffectTexture, 6> shadows{};
};

// DeferredShadowPssmPC3 with hardware comparison: the D16 maps sampled
// through their comparison samplers (the world's own shadow maps).
struct NativeDeferredHardwareShadowParameters {
    unsigned shadowCount = 0;
    std::array<NativeDeferredShadowVector, 4> projection{};
    std::array<NativeDeferredShadowVector, 2> depthTexCoord{};
    NativeDeferredShadowConstants constants{};
    NativeDeferredEffectTexture depth{};
    std::array<NativeDeferredEffectTexture, 6> shadows{};
};

// Executes prepared manual shadow resolve, OccZCmp and BlurHV_Depth draws
// against the current single-sample, single-color target. The target stack
// and keeper layer own target selection, constants, geometry, samplers and
// write masks. In particular, horizontal blur writes a separate scratch
// texture and vertical blur returns to the original target; never sample the
// current color target. No image allocation, copy, clear or readback occurs
// here. Draw state is changed, not restored. This does not activate the
// incomplete scene-owned pipeline.
class NativeDeferredEffectsRenderer {
public:
    NativeDeferredEffectsRenderer(vk::Gpu &gpu, NativeDeferredOcclusionArithmetic occlusion,
            NativeDeferredBlurArithmetic blur) : gpu_(gpu), occlusion_(occlusion), blur_(blur) {
        if ((occlusion != NativeDeferredOcclusionArithmetic::ShaderDefined &&
             occlusion != NativeDeferredOcclusionArithmetic::FusedProjectionRtzExport) ||
            (blur != NativeDeferredBlurArithmetic::ShaderDefined &&
             blur != NativeDeferredBlurArithmetic::FusedCenterPrediction))
            throw std::invalid_argument("Unknown native deferred effect arithmetic contract");
    }
    NativeDeferredEffectsRenderer(const NativeDeferredEffectsRenderer &) = delete;
    NativeDeferredEffectsRenderer &operator=(const NativeDeferredEffectsRenderer &) = delete;
    static bool Supported() { return true; }

    void Draw(const NativeDeferredEffectGeometry &geometry,
            const NativeDeferredEffectParameters &parameters,
            const NativeDeferredEffectRaster &raster) {
        unsigned index = 0;
        switch (parameters.effect) {
        case NativeDeferredEffect::Occlusion: index = 0; break;
        case NativeDeferredEffect::Blur15: index = 1; break;
        case NativeDeferredEffect::Blur21: index = 2; break;
        default: throw std::invalid_argument("Unsupported native deferred effect");
        }
        const unsigned textureCount = index == 0 ? 3u : 2u;
        Validate(geometry, raster);
        for (unsigned unit = 0; unit < textureCount; ++unit) ValidateTexture(parameters.textures[unit]);
        auto &program = ProgramFor(index);
        vk::DrawState &state = gpu_.Main();
        ApplyRaster(state, raster);
        state.UseProgram(program.program.get());
        // Bounded prepared register extents, not the GLSL array declaration
        // size. The blur vertex graph leaves its final two rows unused.
        state.SetFloats(program.vertex, parameters.vertex[0].data(), 4u, index == 0 ? 13u : 8u);
        state.SetFloats(program.pixel, parameters.pixel[0].data(), 4u, index == 0 ? 12u : index == 1 ? 9u : 11u);
        for (unsigned unit = 0; unit < textureCount; ++unit) {
            state.SetTexture(program.textures[unit], parameters.textures[unit].texture,
                             parameters.textures[unit].sampler);
        }
        DrawGeometry(state, geometry);
    }

    // DShadow_NeedCmp with the audited fused/half-RTZ graphics contract.
    // Textures are ordinary R16F/R32F maps with prepared non-comparison
    // samplers. This is deliberately separate from the D16 hardware path.
    void DrawManualShadow(const NativeDeferredEffectGeometry &geometry,
            const NativeDeferredManualShadowParameters &parameters,
            const NativeDeferredEffectRaster &raster) {
        if (parameters.shadowCount < 1u || parameters.shadowCount > 6u)
            throw std::invalid_argument("Unsupported native manual shadow count");
        Validate(geometry, raster);
        ValidateTexture(parameters.depth);
        for (unsigned i = 0; i < parameters.shadowCount; ++i) ValidateTexture(parameters.shadows[i]);
        auto &program = ShadowProgramFor(parameters.shadowCount);
        vk::DrawState &state = gpu_.Main();
        ApplyRaster(state, raster);
        state.UseProgram(program.program.get());
        const auto count = parameters.shadowCount;
        const auto &c = parameters.constants;
        state.SetFloats(program.projection, parameters.projection[0].data(), 4u, 4u);
        state.SetFloats(program.depthTexCoord, parameters.depthTexCoord[0].data(), 4u, 2u);
        state.SetFloats(program.origin, c.origin[0].data(), 4u, count);
        state.SetFloats(program.u, c.u[0].data(), 4u, count);
        state.SetFloats(program.v, c.v[0].data(), 4u, count);
        state.SetFloats(program.translation, c.translation[0].data(), 4u, count);
        state.SetFloats(program.depthRange, c.depthRange.data(), 4u, 1u);
        if (count > 1) state.SetFloats(program.weights, c.weights[0].data(), 4u, count / 2u);
        state.SetFloats(program.corners, parameters.corners[0].data(), 4u, count * 2u);
        state.SetFloats(program.dimensions, parameters.dimensions[0].data(), 4u, count);
        state.SetTexture(program.depth, parameters.depth.texture, parameters.depth.sampler);
        for (unsigned i = 0; i < count; ++i) {
            state.SetTexture(program.shadows, parameters.shadows[i].texture, parameters.shadows[i].sampler, i);
        }
        DrawGeometry(state, geometry);
    }

    void DrawHardwareShadow(const NativeDeferredEffectGeometry &geometry,
            const NativeDeferredHardwareShadowParameters &parameters,
            const NativeDeferredEffectRaster &raster) {
        if (parameters.shadowCount < 1u || parameters.shadowCount > 6u)
            throw std::invalid_argument("Unsupported native shadow count");
        Validate(geometry, raster);
        ValidateTexture(parameters.depth);
        for (unsigned i = 0; i < parameters.shadowCount; ++i) ValidateTexture(parameters.shadows[i]);
        auto &program = HardwareShadowProgramFor(parameters.shadowCount);
        vk::DrawState &state = gpu_.Main();
        ApplyRaster(state, raster);
        state.UseProgram(program.program.get());
        const auto count = parameters.shadowCount;
        const auto &c = parameters.constants;
        state.SetFloats(program.projection, parameters.projection[0].data(), 4u, 4u);
        state.SetFloats(program.depthTexCoord, parameters.depthTexCoord[0].data(), 4u, 2u);
        state.SetFloats(program.origin, c.origin[0].data(), 4u, count);
        state.SetFloats(program.u, c.u[0].data(), 4u, count);
        state.SetFloats(program.v, c.v[0].data(), 4u, count);
        state.SetFloats(program.translation, c.translation[0].data(), 4u, count);
        state.SetFloats(program.depthRange, c.depthRange.data(), 4u, 1u);
        if (count > 1) state.SetFloats(program.weights, c.weights[0].data(), 4u, (count + 0u) / 2u);
        state.SetTexture(program.depth, parameters.depth.texture, parameters.depth.sampler);
        for (unsigned i = 0; i < count; ++i) {
            state.SetTexture(program.shadows, parameters.shadows[i].texture, parameters.shadows[i].sampler, i);
        }
        DrawGeometry(state, geometry);
    }

private:
    struct Program {
        std::unique_ptr<vk::Program> program;
        vk::Constant vertex, pixel;
        std::array<vk::Constant, 3> textures{};
    };
    struct ShadowProgram {
        std::unique_ptr<vk::Program> program;
        vk::Constant projection, depthTexCoord, origin, u, v, translation, depthRange, weights, corners,
                dimensions, depth, shadows;
    };
    vk::Gpu &gpu_;
    std::array<Program, 3> programs_{};
    std::array<ShadowProgram, 6> shadowPrograms_{};
    std::array<ShadowProgram, 6> hardwareShadowPrograms_{};
    NativeDeferredOcclusionArithmetic occlusion_;
    NativeDeferredBlurArithmetic blur_;

    static void Validate(const NativeDeferredEffectGeometry &geometry, const NativeDeferredEffectRaster &raster) {
        if (!geometry.vertices ||
                (geometry.primitive != VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST &&
                 geometry.primitive != VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP) ||
                (!geometry.indexed && geometry.baseVertex) ||
                raster.colorMask > 15u || raster.scissor[2] < 0 || raster.scissor[3] < 0)
            throw std::invalid_argument("Unsupported prepared native effect draw");
    }
    static void ValidateTexture(const NativeDeferredEffectTexture &texture) {
        if (!texture.texture) throw std::invalid_argument("Missing prepared native effect texture");
    }
    static void ApplyRaster(vk::DrawState &state, const NativeDeferredEffectRaster &raster) {
        // Unlike the prepass, these audited vertex factories already negate Y
        // and convert Z to [-W,W]. A bottom-origin raster therefore needs the
        // opposite front-face sense to the native upper-left prepass mapping.
        state.TopOrigin(false);
        state.ZeroToOneDepth(false);
        state.ProvokingFirst(true);
        state.DepthClamp(false);
        state.PolygonOffset(false);
        state.PolygonMode(VK_POLYGON_MODE_FILL);
        state.Depth(false, false);
        state.Stencil(false);
        state.Blend(false);
        state.AlphaToCoverage(false);
        state.ClipPlanes(0u);
        state.Cull(raster.cullFace, VK_FRONT_FACE_COUNTER_CLOCKWISE);
        state.ColorMask(raster.colorMask & 1u, raster.colorMask & 2u, raster.colorMask & 4u, raster.colorMask & 8u);
        state.Viewport(raster.viewport[0], raster.viewport[1], raster.viewport[2], raster.viewport[3]);
        state.DepthRange(static_cast<float>(raster.depthRange[0]), static_cast<float>(raster.depthRange[1]));
        state.Scissor(true, raster.scissor[0], raster.scissor[1], raster.scissor[2], raster.scissor[3]);
    }
    static void DrawGeometry(vk::DrawState &state, const NativeDeferredEffectGeometry &geometry) {
        state.Vertices() = *geometry.vertices;
        state.Topology(geometry.primitive);
        if (geometry.indexed) state.DrawIndexed(geometry.count, geometry.first, geometry.baseVertex);
        else state.Draw(geometry.count, geometry.first);
        state.ProvokingFirst(false);
    }
    std::unique_ptr<vk::Program> Build(const std::string &vertex, const std::string &fragment) {
        vk::ProgramSources sources;
        sources.name = "native deferred effect";
        sources.vertex = vertex;
        sources.fragment = fragment;
        std::string error;
        auto program = vk::Program::Build(gpu_.GetDevice(), sources, &error);
        if (!program) throw std::runtime_error("Native effect shader: " + error);
        return program;
    }
    // The blur's color channels are the shadow resolve's, which the world
    // never reads (the vertical pass writes alpha only): every channel
    // reads the mask's alpha, so the per-channel arithmetic folds into one
    // and alpha stays the same bits.
    static std::string AlphaOnlyBlur(std::string source) {
        const std::string call = "texture(colorMap,";
        std::size_t at = 0u, count = 0u;
        while ((at = source.find(call, at)) != std::string::npos) {
            const std::size_t end = source.find(';', at);
            if (end == std::string::npos) throw std::runtime_error("Native blur shader: unterminated colorMap read");
            source.insert(end, ".aaaa");
            at = end;
            ++count;
        }
        if (count == 0u) throw std::runtime_error("Native blur shader: no colorMap read");
        return source;
    }
    Program &ProgramFor(unsigned index) {
        auto &program = programs_[index];
        if (program.program) return program;
        program.program = Build(index == 0 ? NativeDeferredOcclusionVertexShader() : NativeDeferredBlurVertexShader(),
                index == 0 ? NativeDeferredOcclusionFragmentShaderForDevice(occlusion_)
                           : AlphaOnlyBlur(NativeDeferredBlurFragmentShaderForDevice(index == 1 ? 15 : 21, blur_)));
        program.vertex = program.program->Uniform("nativeVertex");
        program.pixel = program.program->Uniform("nativePixel");
        program.textures[0] = program.program->Sampler("depthMap");
        if (index == 0) {
            program.textures[1] = program.program->Sampler("normalMap");
            program.textures[2] = program.program->Sampler("randomMap");
        } else {
            program.textures[1] = program.program->Sampler("colorMap");
        }
        return program;
    }
    ShadowProgram &HardwareShadowProgramFor(unsigned count) {
        auto &program = hardwareShadowPrograms_[count - 1];
        if (program.program) return program;
        program.program = Build(NativeDeferredShadowVertexShader(count), NativeDeferredShadowFragmentShader(count));
        const auto &p = *program.program;
        program.projection = p.Uniform("uProjection");
        program.depthTexCoord = p.Uniform("uDepthTexCoord");
        program.origin = p.Uniform("uShadowOrigin");
        program.u = p.Uniform("uShadowU");
        program.v = p.Uniform("uShadowV");
        program.translation = p.Uniform("uShadowTranslation");
        program.depthRange = p.Uniform("uDepthRange");
        program.weights = p.Uniform("uShadowWeights");
        program.depth = p.Sampler("uDepth");
        program.shadows = p.Sampler("uShadows");
        return program;
    }
    ShadowProgram &ShadowProgramFor(unsigned count) {
        auto &program = shadowPrograms_[count - 1];
        if (program.program) return program;
        program.program = Build(NativeDeferredManualShadowVertexShader(count),
                                NativeDeferredManualShadowFragmentShader(count));
        const auto &p = *program.program;
        program.projection = p.Uniform("uProjection");
        program.depthTexCoord = p.Uniform("uDepthTexCoord");
        program.origin = p.Uniform("uShadowOrigin");
        program.u = p.Uniform("uShadowU");
        program.v = p.Uniform("uShadowV");
        program.translation = p.Uniform("uShadowTranslation");
        program.depthRange = p.Uniform("uDepthRange");
        program.weights = p.Uniform("uShadowWeights");
        program.corners = p.Uniform("uShadowCorners");
        program.dimensions = p.Uniform("uShadowDimensions");
        program.depth = p.Sampler("uDepth");
        program.shadows = p.Sampler("uShadows");
        return program;
    }
};

}  // namespace foreverviewer
