// Coloured triangles a host draws over the race: in the world (hidden behind the scene) or on the
// screen, each vertex with its own colour and opacity, as MediaTracker Triangles3D / Triangles2D
// blocks show them.
#pragma once

#include "app/vk/gpu.h"

#include <glm/glm.hpp>
#include <glm/gtc/type_ptr.hpp>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace foreverviewer {

class MediaTriangles {
public:
    struct Vertex {
        float position[3];  // world, or screen (-1..1, x to the left, y up)
        float color[4];
    };
    struct Batch {
        bool screen = false;
        std::vector<Vertex> vertices;
        std::vector<std::uint32_t> indices;  // three a triangle
    };

    bool Build(vk::Gpu &gpu, std::string *error) {
        gpu_ = &gpu;
        vk::ProgramSources sources;
        sources.name = "media triangles";
        sources.vertex = VertexShader;
        sources.fragment = FragmentShader;
        program_ = vk::Program::Build(gpu.GetDevice(), sources, error);
        if (!program_) return false;
        viewProjection_ = program_->Uniform("uViewProjection");
        sceneDepth_ = program_->Sampler("uSceneDepth");
        nearFar_ = program_->Uniform("uNearFar");
        viewport_ = program_->Uniform("uViewport");
        screen_ = program_->Uniform("uScreen");
        return true;
    }
    void Release() { program_.reset(); }
    void Set(std::vector<Batch> batches) { batches_ = std::move(batches); }
    bool Empty() const { return batches_.empty(); }

    // screenPass false: the world batches, tested against the scene's depth; true: the screen batches.
    void Draw(bool screenPass, const glm::mat4 &viewProjection, vk::TextureId sceneDepth, float nearDistance,
              float farDistance, int width, int height) {
        if (!program_ || batches_.empty()) return;
        vk::DrawState &state = gpu_->Main();
        state.UseProgram(program_.get());
        state.SetMatrix4(viewProjection_, glm::value_ptr(viewProjection));
        state.SetTexture(sceneDepth_, sceneDepth);
        state.Set(nearFar_, nearDistance, farDistance);
        state.Set(viewport_, static_cast<float>(width), static_cast<float>(height));
        state.Set(screen_, screenPass ? 1 : 0);
        state.Blend(true, VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA);
        state.DepthTest(false);
        state.Cull(VK_CULL_MODE_NONE);
        for (const Batch &batch : batches_) {
            if (batch.screen != screenPass || batch.indices.empty()) continue;
            // (Indexed triangles unrolled: the ring takes plain vertex streams.)
            std::vector<Vertex> unrolled;
            unrolled.reserve(batch.indices.size());
            for (std::uint32_t index : batch.indices)
                if (index < batch.vertices.size()) unrolled.push_back(batch.vertices[index]);
            if (unrolled.empty()) continue;
            const vk::RingSpan stream = state.Stream(unrolled.data(), unrolled.size() * sizeof(Vertex));
            vk::VertexInputState &input = state.Vertices();
            input.Clear();
            input.Binding(0u, stream.buffer, stream.offset, sizeof(Vertex));
            input.Attribute(0u, 0u, VK_FORMAT_R32G32B32_SFLOAT, 0u);
            input.Attribute(1u, 0u, VK_FORMAT_R32G32B32A32_SFLOAT, 3u * sizeof(float));
            state.Topology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
            state.Draw(static_cast<std::uint32_t>(unrolled.size()));
        }
        state.Blend(false);
    }

private:
    static constexpr const char *VertexShader = R"glsl(
#version 330 core
layout(location = 0) in vec3 aPosition;
layout(location = 1) in vec4 aColor;
uniform mat4 uViewProjection;
uniform int uScreen;
out vec4 vColor;
out float vDistance;
void main() {
    vColor = aColor;
    if (uScreen != 0) {
        // Screen units: x to the left, y up (the game's interface).
        gl_Position = vec4(-aPosition.x, aPosition.y, 0.0, 1.0);
        vDistance = 0.0;
    } else {
        gl_Position = uViewProjection * vec4(aPosition, 1.0);
        vDistance = gl_Position.w;
    }
}
)glsl";

    static constexpr const char *FragmentShader = R"glsl(
#version 330 core
in vec4 vColor;
in float vDistance;
uniform sampler2D uSceneDepth;
uniform vec2 uNearFar;
uniform vec2 uViewport;
uniform int uScreen;
layout(location = 0) out vec4 fragColor;
float SceneDistance(vec2 uv) {
    float z = texture(uSceneDepth, uv).r * 2.0 - 1.0;
    return (2.0 * uNearFar.x * uNearFar.y) / (uNearFar.y + uNearFar.x - z * (uNearFar.y - uNearFar.x));
}
void main() {
    if (uScreen == 0 && vDistance > SceneDistance(gl_FragCoord.xy / uViewport) + 0.02 + vDistance * 0.001) discard;
    fragColor = vColor;
}
)glsl";

    vk::Gpu *gpu_ = nullptr;
    std::unique_ptr<vk::Program> program_;
    std::vector<Batch> batches_;
    vk::Constant viewProjection_, sceneDepth_, nearFar_, viewport_, screen_;
};

}  // namespace foreverviewer
