#pragma once

#include "native_deferred_prepass.h"
#include "native_deferred_prepass_scene.h"
#include "native_deferred_prepass_shader.h"
#include "native_plug_sampler_desc.h"
#include "app/vk/gpu.h"

#include <array>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>

namespace foreverviewer {

// Resolved device state, not material flags. The viewport is the positive-
// height, top-row equivalent of DXVK's negative-height Vulkan viewport.
struct NativePrepassRaster {
    std::array<float, 4> viewport{};
    std::array<std::int32_t, 4> scissor{};
    std::array<double, 2> depthRange{0.0, 1.0};
    // VK_CULL_MODE_* in GL's winding sense (front = clockwise here).
    VkCullModeFlags cullFace = VK_CULL_MODE_FRONT_BIT;
    VkCompareOp depthFunction = VK_COMPARE_OP_LESS_OR_EQUAL;
    bool depthTest = true, depthWrite = true;
    std::uint32_t colorMask = 15u;
};

struct NativePrepassGeometry {
    // Location 0 is position (float3 with implicit w=1 or float4); location 1
    // is the alpha UV. Face normals come from camera-position derivatives.
    const vk::VertexInputState *vertices = nullptr;
    VkPrimitiveTopology primitive = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    std::uint32_t count = 0;
    // Indexed draws read the vertices' index buffer from `first` (indices);
    // array draws start at vertex `first`. The base vertex may be negative.
    bool indexed = false;
    std::uint32_t first = 0;
    std::int32_t baseVertex = 0;
};

struct NativePrepassParameters {
    bool faceNormals = false, outputAlpha = false;
    std::array<std::array<float, 4>, 8> vertex{};
    NativeDeferredPrepassPixelConstants pixel;
    vk::TextureId alphaTexture = 0;
    vk::SamplerDesc alphaSampler;
};

struct NativePrepassResources {
    bool faceNormals = false, outputAlpha = false;
    std::uint32_t alphaReference = 0;
    vk::TextureId alphaTexture = 0;
    vk::SamplerDesc alphaSampler;
    std::optional<NativePlugSamplerBinding> plugSampler;
};

// Draws already-prepared native geometry into the current target. Collection,
// keeper pass selection, texture ownership and target-stack ownership remain
// with the caller. DrawScene can derive the constants and plug sampler state
// from their semantic inputs. A depth texture is NOT allocated, cleared,
// copied or read back between depth and normal draws. This path has no user
// clip planes, depth bias, blending or multisampling. It leaves its state
// in the draw state.
class NativePrepassRenderer {
public:
    NativePrepassRenderer(vk::Gpu &gpu, NativeDeferredPrepassCameraArithmetic arithmetic,
            NativeDeferredPrepassNormalExport normalExport = NativeDeferredPrepassNormalExport::ShaderDefined)
        : gpu_(gpu), arithmetic_(arithmetic), normalExport_(normalExport) {
        if (arithmetic != NativeDeferredPrepassCameraArithmetic::ShaderDefined &&
                arithmetic != NativeDeferredPrepassCameraArithmetic::FusedYXZ)
            throw std::invalid_argument("Unknown native prepass arithmetic contract");
        if (normalExport != NativeDeferredPrepassNormalExport::ShaderDefined &&
                normalExport != NativeDeferredPrepassNormalExport::FusedRgBiasRtzHalf)
            throw std::invalid_argument("Unknown native prepass normal export contract");
    }
    NativePrepassRenderer(const NativePrepassRenderer &) = delete;
    NativePrepassRenderer &operator=(const NativePrepassRenderer &) = delete;
    static bool Supported(bool) { return true; }
    // The lifecycle supplies the opaque keeper even for Basic queues. The
    // caller resolves recordIndex to geometry/location and supplies the
    // forced keeper's raster state (viewport default culling for general
    // queues). Only the consumer's explicit overrides are applied here.
    bool DrawCollected(const NativeDeferredPrepassDraw &draw,
            const NativePrepassGeometry &geometry,
            const NativeWorldObjectVisual &visual, const NativeDeferredPrepassScenePass &pass,
            NativePrepassResources resources, NativePrepassRaster raster) {
        if (draw.shader != NativeDeferredPrepassShader::Basic &&
                draw.shader != NativeDeferredPrepassShader::Opaque &&
                draw.shader != NativeDeferredPrepassShader::OutputAlpha)
            throw std::invalid_argument("Unknown native prepass consumer");
        resources.outputAlpha = draw.shader == NativeDeferredPrepassShader::OutputAlpha;
        if (draw.depthState) {
            raster.depthFunction = draw.depthState->lessEqual ? VK_COMPARE_OP_LESS_OR_EQUAL : VK_COMPARE_OP_ALWAYS;
            raster.depthWrite = draw.depthState->write;
        }
        if (draw.disableFaceCulling.value_or(false)) raster.cullFace = VK_CULL_MODE_NONE;
        return DrawScene(geometry, visual, pass, resources, raster);
    }
    bool DrawScene(const NativePrepassGeometry &geometry,
            const NativeWorldObjectVisual &visual, const NativeDeferredPrepassScenePass &pass,
            NativePrepassResources resources,
            const NativePrepassRaster &raster) {
        const auto constants = BuildNativeDeferredPrepassSceneConstants(visual, pass,
                resources.faceNormals, resources.outputAlpha, resources.alphaReference);
        if (!constants) return false;
        if (resources.outputAlpha && resources.plugSampler) {
            const auto &binding = *resources.plugSampler;
            resources.alphaSampler = NativePlugSampler(BuildNativePlugSamplerState(binding),
                    binding.hasMips && std::max(binding.width, binding.height) > 1u,
                    gpu_.GetDevice().Capabilities());
        }
        Draw(geometry, {resources.faceNormals, resources.outputAlpha, constants->vertex,
                constants->pixel, resources.alphaTexture, resources.alphaSampler}, raster);
        return true;
    }
    void Draw(const NativePrepassGeometry &geometry,
            const NativePrepassParameters &parameters,
            const NativePrepassRaster &raster) {
        const unsigned pixelCount = unsigned(!parameters.faceNormals) + unsigned(parameters.outputAlpha);
        if (!geometry.vertices ||
                (geometry.primitive != VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST &&
                 geometry.primitive != VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP) ||
                parameters.pixel.count != pixelCount || raster.colorMask > 15u ||
                raster.scissor[2] < 0 || raster.scissor[3] < 0 ||
                (!geometry.indexed && geometry.baseVertex) ||
                (parameters.outputAlpha && !parameters.alphaTexture))
            throw std::invalid_argument("Unsupported prepared native prepass draw");
        auto &program = ProgramFor(parameters.faceNormals, parameters.outputAlpha);
        vk::DrawState &state = gpu_.Main();
        // D3D9DeviceEx::BindRasterizerState at the audited DXVK revision
        // enables depth clipping independently of Vulkan depth clamping.
        state.TopOrigin(true);
        state.ZeroToOneDepth(true);
        state.ProvokingFirst(true);
        state.DepthClamp(false);
        state.PolygonOffset(false);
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
        state.SetFloats(program.vertex, parameters.vertex[0].data(), 4u, 8u);
        if (pixelCount) state.SetFloats(program.pixel, parameters.pixel.registers[0].data(), 4u, pixelCount);
        if (parameters.outputAlpha) state.SetTexture(program.alphaMap, parameters.alphaTexture, parameters.alphaSampler);
        state.Vertices() = *geometry.vertices;
        state.Topology(geometry.primitive);
        if (geometry.indexed) state.DrawIndexed(geometry.count, geometry.first, geometry.baseVertex);
        else state.Draw(geometry.count, geometry.first);
        state.ProvokingFirst(false);
    }

private:
    struct Program {
        std::unique_ptr<vk::Program> program;
        vk::Constant vertex, pixel, alphaMap;
    };
    vk::Gpu &gpu_;
    std::array<Program, 4> programs_{};
    NativeDeferredPrepassCameraArithmetic arithmetic_;
    NativeDeferredPrepassNormalExport normalExport_;

    Program &ProgramFor(bool faceNormals, bool outputAlpha) {
        auto &program = programs_[unsigned(faceNormals) * 2u + unsigned(outputAlpha)];
        if (program.program) return program;
        vk::ProgramSources sources;
        sources.name = "native deferred prepass";
        sources.vertex = NativeDeferredPrepassVertexShaderForDevice(faceNormals, outputAlpha, arithmetic_);
        sources.fragment = NativeDeferredPrepassFragmentShaderForDevice(faceNormals, outputAlpha, normalExport_);
        std::string error;
        program.program = vk::Program::Build(gpu_.GetDevice(), sources, &error);
        if (!program.program) throw std::runtime_error("Native prepass shader: " + error);
        program.program->SetDefault(program.program->Uniform("upperLeftOrigin"), 1);
        program.vertex = program.program->Uniform("nativeVertex");
        program.pixel = program.program->Uniform("nativePixel");
        program.alphaMap = program.program->Sampler("alphaMap");
        return program;
    }
};

}  // namespace foreverviewer
