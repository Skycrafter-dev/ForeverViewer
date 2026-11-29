#pragma once

#include "app/viewer/native_main_raster.h"
#include "engine/rendering/native_visual_transform.h"
#include "engine/rendering/native_water_geometry.h"
#include "app/vk/gpu.h"

#include <array>
#include <cstdint>
#include <stdexcept>
#include <string>

namespace foreverviewer {

// StdShader9 and the final alpha-only quad in TexRender_Water_PlaneR.
// The caller owns the target, clears, per-plane draws and stencil lifetime.
// These submissions change raster state, but keep the program and vertices.
class NativeWaterStencil {
public:
    explicit NativeWaterStencil(vk::Gpu &gpu) : gpu_(gpu) {}
    NativeWaterStencil(const NativeWaterStencil &) = delete;
    NativeWaterStencil &operator=(const NativeWaterStencil &) = delete;

    void DrawMask(VkBuffer positions, std::uint32_t stride, VkDeviceSize offset,
            VkBuffer indices, std::uint32_t count, const NativeVisualTransform::Matrix &projection,
            std::uint32_t reference, int width, int height, bool topOrigin) {
        Prepare();
        vk::DrawState &state = gpu_.Main();
        const Bindings bindings(state);
        const NativeMainRasterScope raster(state, true, width, height, topOrigin);
        state.UseProgram(programs_[0].get());
        vk::VertexInputState &input = state.Vertices();
        input.Clear();
        input.Binding(0u, positions, offset, stride);
        input.Attribute(0u, 0u, VK_FORMAT_R32G32B32_SFLOAT, 0u);
        input.indexBuffer = indices;
        input.indexType = VK_INDEX_TYPE_UINT32;
        state.SetFloats(projection_, projection.data(), 4u, 4u);
        state.Cull(VK_CULL_MODE_NONE);
        state.Blend(false);
        state.PolygonOffset(false);
        state.ClipPlanes(0u);
        state.Depth(true, true, VK_COMPARE_OP_LESS_OR_EQUAL);
        state.Stencil(true);
        state.StencilWriteMask(0xffu);
        state.StencilFunction(VK_COMPARE_OP_ALWAYS, reference, 0xffu);
        state.StencilOperation(VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_REPLACE);
        state.ColorMask(false, false, false, false, 0u);
        state.Topology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
        state.DrawIndexed(count);
    }
    void FillAlpha(int width, int height, bool topOrigin) {
        Prepare();
        vk::DrawState &state = gpu_.Main();
        const Bindings bindings(state);
        const NativeMainRasterScope raster(state, true, width, height, topOrigin);
        state.UseProgram(programs_[1].get());
        state.Vertices().Clear();
        const auto rectangle = NativeWaterGeometry::CaptureFullRect(width, height);
        state.SetFloats(rectangle_, rectangle.data(), 4u);
        state.Cull(VK_CULL_MODE_NONE);
        state.Blend(false);
        state.PolygonOffset(false);
        state.ClipPlanes(0u);
        state.Depth(false, false);
        state.Stencil(true);
        state.StencilFunction(VK_COMPARE_OP_NOT_EQUAL, 0u, 0xffu);
        state.StencilWriteMask(0xffu);
        state.StencilOperation(VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_REPLACE);
        state.ColorMask(false, false, false, true, 0u);
        state.Topology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP);
        state.Draw(4u);
    }

private:
    // The caller's program, vertices and topology come back afterwards.
    struct Bindings {
        explicit Bindings(vk::DrawState &state)
            : state(state), program(state.CurrentProgram()), vertices(state.Vertices()),
              topology(state.Pipeline().topology) {}
        ~Bindings() {
            state.UseProgram(program);
            state.Vertices() = vertices;
            state.Topology(static_cast<VkPrimitiveTopology>(topology));
        }
        vk::DrawState &state;
        const vk::Program *program;
        vk::VertexInputState vertices;
        std::uint32_t topology;
    };
    vk::Gpu &gpu_;
    std::array<std::unique_ptr<vk::Program>, 2> programs_{};
    vk::Constant projection_, rectangle_;

    void Prepare() {
        if (programs_[0]) return;
        constexpr const char *mask = R"glsl(#version 400 core
layout(location=0) in vec3 aPosition;
uniform vec4 uProjection[4];
void main() {
    vec4 position = vec4(aPosition, 1.0);
    // A local first: NVIDIA drops dynamically indexed gl_Position writes.
    vec4 clip;
    for (int component=0; component<4; ++component) {
        vec4 a = mix(position, vec4(0.0), equal(uProjection[component], vec4(0.0)));
        vec4 b = mix(uProjection[component], vec4(0.0), equal(position, vec4(0.0)));
        precise float value = ((a.x*b.x + a.y*b.y) + a.z*b.z) + a.w*b.w;
        clip[component] = value;
    }
    gl_Position = clip;
})glsl";
        constexpr const char *quad = R"glsl(#version 400 core
uniform vec4 uRectangle;
void main() {
    gl_Position = vec4((gl_VertexID & 1) == 0 ? uRectangle.x : uRectangle.z,
            (gl_VertexID & 2) == 0 ? uRectangle.w : uRectangle.y, 0.0, 1.0);
})glsl";
        constexpr const char *fragment = "#version 400 core\nlayout(location=0) out vec4 color;void main(){color=vec4(1.0);}";
        for (unsigned index = 0; index < 2; ++index) {
            vk::ProgramSources sources;
            sources.name = "native water stencil";
            sources.vertex = index == 0 ? mask : quad;
            sources.fragment = fragment;
            std::string error;
            programs_[index] = vk::Program::Build(gpu_.GetDevice(), sources, &error);
            if (!programs_[index]) throw std::runtime_error("Native water stencil shader: " + error);
        }
        projection_ = programs_[0]->Uniform("uProjection");
        rectangle_ = programs_[1]->Uniform("uRectangle");
    }
};

// Water capture is nested inside the ordinary scene. Preserve front/back
// stencil state independently, including a caller's write masks.
class NativeWaterStencilScope {
public:
    explicit NativeWaterStencilScope(vk::DrawState &state) : state_(state), saved_(state.Save()) {}
    ~NativeWaterStencilScope() {
        auto now = state_.Save();
        now.desc.stencilTest = saved_.desc.stencilTest;
        now.desc.front = saved_.desc.front;
        now.desc.back = saved_.desc.back;
        now.stencil = saved_.stencil;
        now.desc.blend[0].writeMask = saved_.desc.blend[0].writeMask;
        state_.Restore(now);
    }
    NativeWaterStencilScope(const NativeWaterStencilScope &) = delete;
    NativeWaterStencilScope &operator=(const NativeWaterStencilScope &) = delete;

private:
    vk::DrawState &state_;
    vk::DrawState::Saved saved_;
};

}  // namespace foreverviewer
