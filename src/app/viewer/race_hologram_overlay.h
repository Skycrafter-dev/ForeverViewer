#pragma once

// Holograms a host shows in a race's world: meshes it makes (targets,
// fences, markers, gizmos) and copies of the car, drawn over the final
// picture as light rather than matter. They test themselves against the
// scene's depth and stay faint where the track hides them. Cars, real or
// hologram, hide everything of the overlays behind them completely: a mask
// of the nearest car surface per pixel, drawn first, tells them where.

#include "app/vk/gpu.h"

#include <memory>

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <optional>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace foreverviewer {

class RaceHologramOverlay {
public:
    struct Vertex {
        float position[3];
        float normal[3];
        float uv[2];
    };

    enum class Look : std::uint8_t {
        // A light shell, bright at its rim.
        Shell,
        // A solid object, lit, nearly opaque.
        Solid,
        // An energy panel with a frame and moving stripes.
        Panel,
        // A car of light, with scan lines.
        Car,
        // A beam of light fading along its height.
        Glow,
    };

    struct Instance {
        // A mesh made with CreateMesh, or CarMesh for the race's car.
        std::uint32_t mesh = 0u;
        glm::vec3 position{0.0f};
        glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
        glm::vec3 scale{1.0f};
        glm::vec4 color{1.0f};
        Look look = Look::Shell;
        // From 0 to 1: brighter, with a breathing rim, as when picked.
        float emphasis = 0.0f;
        // Over everything, never hidden: handles a player grabs.
        bool onTop = false;
    };

    static constexpr std::uint32_t CarMesh = 0u;

    bool Build(vk::Gpu &gpu, std::string *error) {
        gpu_ = &gpu;
        program_ = Link(VertexShader, FragmentShader, "race hologram", error);
        if (!program_) return false;
        maskProgram_ = Link(VertexShader, MaskFragmentShader, "race hologram mask", error);
        if (!maskProgram_) return false;
        viewProjection_ = program_->Uniform("uViewProjection");
        model_ = program_->Uniform("uModel");
        camera_ = program_->Uniform("uCameraPosition");
        sceneDepth_ = program_->Sampler("uSceneDepth");
        carMask_ = program_->Sampler("uCarMask");
        nearFar_ = program_->Uniform("uNearFar");
        viewport_ = program_->Uniform("uViewport");
        seconds_ = program_->Uniform("uSeconds");
        color_ = program_->Uniform("uColor");
        look_ = program_->Uniform("uLook");
        emphasis_ = program_->Uniform("uEmphasis");
        onTop_ = program_->Uniform("uOnTop");
        scale_ = program_->Uniform("uScale");
        maskViewProjection_ = maskProgram_->Uniform("uViewProjection");
        maskModel_ = maskProgram_->Uniform("uModel");
        return true;
    }

    void Release() {
        for (auto &[id, mesh] : meshes_) Free(mesh);
        meshes_.clear();
        Free(car_);
        program_.reset();
        maskProgram_.reset();
        if (gpu_ != nullptr && maskTexture_ != 0u) gpu_->DestroyTexture(maskTexture_);
        maskTexture_ = 0u;
        maskWidth_ = maskHeight_ = 0;
    }

    std::uint32_t CreateMesh(const std::vector<Vertex> &vertices,
                             const std::vector<std::uint32_t> &indices) {
        if (vertices.empty() || indices.size() < 3u) return 0u;
        Mesh mesh = Upload(vertices, indices);
        const std::uint32_t id = nextId_++;
        meshes_.emplace(id, mesh);
        return id;
    }

    void DestroyMesh(std::uint32_t id) {
        const auto found = meshes_.find(id);
        if (found == meshes_.end()) return;
        Free(found->second);
        meshes_.erase(found);
        instances_.erase(std::remove_if(instances_.begin(), instances_.end(),
                                        [id](const Instance &instance) {
                                            return instance.mesh == id;
                                        }),
                         instances_.end());
    }

    // The race's car in its own frame, at rest.
    void SetCarMesh(const std::vector<Vertex> &vertices,
                    const std::vector<std::uint32_t> &indices) {
        Free(car_);
        if (!vertices.empty() && indices.size() >= 3u) {
            car_ = Upload(vertices, indices);
        }
    }

    void SetInstances(std::vector<Instance> instances) {
        instances_ = std::move(instances);
    }

    // The cars this frame shows outside the holograms (the driven car, a
    // ghost): with the hologram cars, they hide what lies behind them.
    struct CarPose {
        glm::vec3 position{0.0f};
        glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
    };

    // Draws the nearest car surface per pixel into the mask, which Draw and
    // the other overlays read. Call once per frame, before them.
    void DrawCarMask(const glm::mat4 &viewProjection,
                     const std::vector<CarPose> &cars, int width, int height) {
        if (!maskProgram_) return;
        if (width != maskWidth_ || height != maskHeight_) {
            maskWidth_ = width;
            maskHeight_ = height;
            if (maskTexture_ != 0u) gpu_->DestroyTexture(maskTexture_);
            vk::ImageDesc desc;
            desc.format = VK_FORMAT_R32_SFLOAT;
            desc.swizzle = {VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_ZERO, VK_COMPONENT_SWIZZLE_ZERO,
                            VK_COMPONENT_SWIZZLE_ONE};
            desc.width = static_cast<std::uint32_t>(width);
            desc.height = static_cast<std::uint32_t>(height);
            desc.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
            maskTexture_ = gpu_->CreateTexture(desc, "car mask");
            vk::SamplerDesc &sampling = gpu_->Sampling(maskTexture_);
            sampling.minFilter = sampling.magFilter = VK_FILTER_NEAREST;
            sampling.addressU = sampling.addressV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
            sampling.mipmaps = false;
        }
        vk::DrawState &state = gpu_->Main();
        const vk::PassTarget previousTarget = gpu_->CurrentTarget();
        const auto previousViewport = state.CurrentViewport();
        vk::PassTarget target;
        target.colors[0] = &gpu_->ImageOf(maskTexture_);
        target.colorCount = 1u;
        gpu_->SetTarget(target);
        state.Viewport(0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height));
        const bool scissor = state.ScissorEnabled();
        const auto box = state.ScissorBox();
        state.Scissor(false);
        state.ClearColor(1.0e9f, 0.0f, 0.0f, 0.0f);
        if (car_.indexCount != 0u) {
            state.UseProgram(maskProgram_.get());
            state.SetMatrix4(maskViewProjection_, glm::value_ptr(viewProjection));
            state.DepthTest(false);
            state.Cull(VK_CULL_MODE_NONE);
            state.Blend(true, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ONE, VK_BLEND_OP_MIN);
            Bind(state, car_);
            const auto draw = [&](const glm::mat4 &model) {
                state.SetMatrix4(maskModel_, glm::value_ptr(model));
                state.DrawIndexed(car_.indexCount);
            };
            for (const CarPose &car : cars) {
                draw(glm::translate(glm::mat4(1.0f), car.position) *
                     glm::mat4_cast(car.rotation));
            }
            for (const Instance &instance : instances_) {
                if (instance.look == Look::Car && instance.mesh == CarMesh) {
                    draw(Model(instance));
                }
            }
            state.Blend(false);
        }
        state.Scissor(scissor, box[0], box[1], box[2], box[3]);
        gpu_->SetTarget(previousTarget);
        state.Viewport(previousViewport.x, previousViewport.y, previousViewport.width, previousViewport.height);
    }

    // Animates on this clock (seconds) instead of wall time, for frames
    // that must repeat exactly; nothing returns to wall time.
    void SetClock(std::optional<double> seconds) { clockSeconds_ = seconds; }

    vk::TextureId CarMaskTexture() const { return maskTexture_; }

    void Draw(const glm::mat4 &view, const glm::mat4 &projection,
              vk::TextureId sceneDepthTexture, float nearDistance, float farDistance,
              int width, int height) {
        if (!program_ || instances_.empty()) return;
        const glm::vec3 camera = glm::vec3(glm::inverse(view)[3]);
        const float seconds = static_cast<float>(std::fmod(
                clockSeconds_ ? *clockSeconds_
                              : std::chrono::duration<double>(
                                        std::chrono::steady_clock::now() - start_)
                                        .count(),
                3600.0));
        std::vector<const Instance *> order;
        order.reserve(instances_.size());
        for (const Instance &instance : instances_) order.push_back(&instance);
        std::stable_sort(order.begin(), order.end(),
                         [&](const Instance *a, const Instance *b) {
                             if (a->onTop != b->onTop) return !a->onTop;
                             return glm::length(a->position - camera) >
                                    glm::length(b->position - camera);
                         });
        vk::DrawState &state = gpu_->Main();
        state.UseProgram(program_.get());
        state.SetMatrix4(viewProjection_, glm::value_ptr(projection * view));
        state.Set(camera_, camera.x, camera.y, camera.z);
        state.SetTexture(sceneDepth_, sceneDepthTexture);
        state.SetTexture(carMask_, maskTexture_);
        state.Set(nearFar_, nearDistance, farDistance);
        state.Set(viewport_, static_cast<float>(width), static_cast<float>(height));
        state.Set(seconds_, seconds);
        state.Blend(true, VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA);
        state.DepthTest(false);
        state.Cull(VK_CULL_MODE_NONE);
        for (const Instance *instance : order) {
            const Mesh *mesh = Find(instance->mesh);
            if (mesh == nullptr) continue;
            state.SetMatrix4(model_, glm::value_ptr(Model(*instance)));
            state.SetFloats(color_, glm::value_ptr(instance->color), 4u);
            state.Set(look_, static_cast<int>(instance->look));
            state.Set(emphasis_, instance->emphasis);
            state.Set(onTop_, instance->onTop ? 1 : 0);
            state.SetFloats(scale_, glm::value_ptr(instance->scale), 3u);
            Bind(state, *mesh);
            state.DrawIndexed(mesh->indexCount);
        }
        state.Blend(false);
    }

private:
    struct Mesh {
        vk::BufferId vertexBuffer = 0u;
        vk::BufferId indexBuffer = 0u;
        std::uint32_t indexCount = 0;
    };

    void Bind(vk::DrawState &state, const Mesh &mesh) const {
        vk::VertexInputState &input = state.Vertices();
        input.Clear();
        input.Binding(0u, gpu_->Handle(mesh.vertexBuffer), 0u, sizeof(Vertex));
        input.Attribute(0u, 0u, VK_FORMAT_R32G32B32_SFLOAT, 0u);
        input.Attribute(1u, 0u, VK_FORMAT_R32G32B32_SFLOAT, 3u * sizeof(float));
        input.Attribute(2u, 0u, VK_FORMAT_R32G32_SFLOAT, 6u * sizeof(float));
        input.indexBuffer = gpu_->Handle(mesh.indexBuffer);
        input.indexType = VK_INDEX_TYPE_UINT32;
        state.Topology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
    }

    static glm::mat4 Model(const Instance &instance) {
        return glm::translate(glm::mat4(1.0f), instance.position) *
               glm::mat4_cast(instance.rotation) *
               glm::scale(glm::mat4(1.0f), instance.scale);
    }

    const Mesh *Find(std::uint32_t id) const {
        if (id == CarMesh) return car_.indexCount != 0u ? &car_ : nullptr;
        const auto found = meshes_.find(id);
        return found != meshes_.end() ? &found->second : nullptr;
    }

    Mesh Upload(const std::vector<Vertex> &vertices, const std::vector<std::uint32_t> &indices) {
        Mesh mesh;
        mesh.vertexBuffer = gpu_->CreateBuffer(vertices.size() * sizeof(Vertex), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                                               vk::MemoryUse::Device, vertices.data());
        mesh.indexBuffer = gpu_->CreateBuffer(indices.size() * sizeof(std::uint32_t),
                                              VK_BUFFER_USAGE_INDEX_BUFFER_BIT, vk::MemoryUse::Device, indices.data());
        mesh.indexCount = static_cast<std::uint32_t>(indices.size());
        return mesh;
    }

    void Free(Mesh &mesh) {
        if (gpu_ != nullptr) {
            gpu_->DestroyBuffer(mesh.vertexBuffer);
            gpu_->DestroyBuffer(mesh.indexBuffer);
        }
        mesh = {};
    }

    std::unique_ptr<vk::Program> Link(const char *vertexSource, const char *fragmentSource,
                                      const char *name, std::string *error) {
        vk::ProgramSources sources;
        sources.name = name;
        sources.vertex = vertexSource;
        sources.fragment = fragmentSource;
        return vk::Program::Build(gpu_->GetDevice(), sources, error);
    }

    static constexpr const char *VertexShader = R"glsl(
#version 330 core
layout(location = 0) in vec3 aPosition;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec2 aUv;
uniform mat4 uViewProjection;
uniform mat4 uModel;
out vec3 vWorld;
out vec3 vNormal;
out vec3 vLocal;
out vec2 vUv;
out float vDistance;
void main() {
    vec4 world = uModel * vec4(aPosition, 1.0);
    vWorld = world.xyz;
    vNormal = mat3(uModel) * aNormal;
    vLocal = aPosition;
    vUv = aUv;
    gl_Position = uViewProjection * world;
    vDistance = gl_Position.w;
}
)glsl";

    static constexpr const char *MaskFragmentShader = R"glsl(
#version 330 core
in float vDistance;
layout(location = 0) out vec4 fragColor;
void main() {
    fragColor = vec4(vDistance, 0.0, 0.0, 1.0);
}
)glsl";

    static constexpr const char *FragmentShader = R"glsl(
#version 330 core
in vec3 vWorld;
in vec3 vNormal;
in vec3 vLocal;
in vec2 vUv;
in float vDistance;
uniform vec3 uCameraPosition;
uniform sampler2D uSceneDepth;
uniform sampler2D uCarMask;
uniform vec2 uNearFar;
uniform vec2 uViewport;
uniform float uSeconds;
uniform vec4 uColor;
uniform int uLook;
uniform float uEmphasis;
uniform int uOnTop;
uniform vec3 uScale;
layout(location = 0) out vec4 fragColor;

float SceneDistance(vec2 uv) {
    float z = texture(uSceneDepth, uv).r * 2.0 - 1.0;
    return (2.0 * uNearFar.x * uNearFar.y) /
            (uNearFar.y + uNearFar.x - z * (uNearFar.y - uNearFar.x));
}

void main() {
    vec2 screen = gl_FragCoord.xy / uViewport;
    float hidden = 0.0;
    if (uOnTop == 0) {
        // A car in front hides it completely; a car's own surface passes.
        float car = texture(uCarMask, screen).r;
        float slack = uLook == 3 ? 0.03 : 0.08;
        if (vDistance > car + slack) discard;
        hidden = step(SceneDistance(screen) + 0.3 + vDistance * 0.004,
                      vDistance);
    }
    vec3 n = normalize(vNormal);
    vec3 toEye = normalize(uCameraPosition - vWorld);
    // Holograms draw without depth testing: a solid one shows only the
    // faces turned towards the eye, so its far side never covers its near.
    if (uLook == 1 && dot(n, toEye) < -0.02) discard;
    float facing = abs(dot(n, toEye));
    float rim = pow(1.0 - facing, 2.4);
    float breathe = 0.5 + 0.5 * sin(uSeconds * 3.2);
    vec3 color = uColor.rgb;
    float alpha;
    if (uLook == 0) {
        // Shell: a faint body, a bright rim, and slow bands of light
        // sliding up it.
        float band = smoothstep(0.85, 1.0,
                0.5 + 0.5 * sin(vWorld.y * 3.0 - uSeconds * 2.2));
        alpha = 0.07 + 0.62 * rim + 0.10 * band;
        color = mix(color, vec3(1.0), 0.2 * rim);
    } else if (uLook == 1) {
        // Solid: lit from above and from the eye.
        float light = 0.55 + 0.45 * max(dot(n, normalize(vec3(0.3, 1.0, 0.2))), 0.0);
        color = color * (light + 0.25 * rim);
        alpha = uColor.a;
    } else if (uLook == 2) {
        // Panel: an energy fence in metres along it: a frame, posts, and
        // warning stripes drifting along.
        vec2 metres = vUv * uScale.xy;
        vec2 size = uScale.xy;
        float frame = 1.0 - smoothstep(0.05, 0.12,
                min(min(metres.x, size.x - metres.x),
                    min(metres.y, size.y - metres.y)));
        float post = 1.0 - smoothstep(0.03, 0.07,
                abs(fract(metres.x / 2.0 + 0.5) - 0.5) * 2.0);
        float stripe = step(0.55, fract((metres.x + metres.y) * 0.9 - uSeconds * 0.35));
        float scan = smoothstep(0.92, 1.0,
                0.5 + 0.5 * sin(metres.y * 9.0 - uSeconds * 4.0));
        alpha = 0.10 + 0.16 * stripe + 0.85 * frame + 0.45 * post + 0.12 * scan;
        color = mix(color, vec3(1.0), 0.45 * frame + 0.25 * post);
    } else if (uLook == 3) {
        // Car: light along its silhouette and scan lines up its body.
        float scan = smoothstep(0.75, 1.0,
                0.5 + 0.5 * sin(vWorld.y * 38.0 - uSeconds * 5.0));
        alpha = 0.13 + 0.7 * rim + 0.12 * scan;
        color = mix(color, vec3(1.0), 0.3 * rim);
    } else {
        // Glow: a beam, strongest at its base.
        float fade = 1.0 - clamp(vUv.y, 0.0, 1.0);
        float core = 1.0 - smoothstep(0.0, 0.5, abs(vUv.x - 0.5) * 2.0);
        alpha = uColor.a * fade * fade * (0.35 + 0.65 * core);
        color = mix(color, vec3(1.0), 0.4 * core * fade);
    }
    if (uLook != 1 && uLook != 4) alpha *= uColor.a;
    if (uEmphasis > 0.0) {
        color = mix(color, vec3(1.0), 0.2 * uEmphasis);
        alpha = min(1.0, alpha + uEmphasis * (0.25 * rim * (0.6 + 0.4 * breathe) + 0.08));
    }
    if (hidden > 0.5) {
        // Behind the track: a ghost of itself, enough to find it.
        alpha *= 0.3;
        color = mix(color, vec3(dot(color, vec3(0.33))), 0.35);
    }
    fragColor = vec4(min(color, vec3(1.0)), clamp(alpha, 0.0, 1.0));
}
)glsl";

    vk::Gpu *gpu_ = nullptr;
    std::unique_ptr<vk::Program> program_, maskProgram_;
    vk::Constant viewProjection_, model_, camera_, sceneDepth_, carMask_, nearFar_, viewport_, seconds_, color_,
            look_, emphasis_, onTop_, scale_, maskViewProjection_, maskModel_;
    vk::TextureId maskTexture_ = 0u;
    int maskWidth_ = 0;
    int maskHeight_ = 0;
    Mesh car_;
    std::unordered_map<std::uint32_t, Mesh> meshes_;
    std::uint32_t nextId_ = 1u;
    std::vector<Instance> instances_;
    std::chrono::steady_clock::time_point start_ =
            std::chrono::steady_clock::now();
    std::optional<double> clockSeconds_;
};

}  // namespace foreverviewer
