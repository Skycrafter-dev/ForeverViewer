#pragma once

// Routes drawn over a race: where the car goes, one point per 10 ms tick,
// as a band the car's width lying under it, marked every 0.1 s so the
// marks' spacing shows its speed, colored by how it moves there, with
// light beams where it crosses checkpoints and rings at the moments the
// host marks. A route is the one a player follows, a better one found for
// it (gold), one of many faint ones, or a thin line of a given color.
// Drawn over the final picture, it tests itself against the scene's depth
// so that the scene hides it, and shows hidden stretches faintly; cars hide
// it completely.

#include "app/vk/gpu.h"

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/gtc/type_ptr.hpp>

#include <cstddef>
#include <memory>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <optional>
#include <cstdint>
#include <string>
#include <vector>

namespace foreverviewer {

class RacePathOverlay {
public:
    // How the car moves at a point, which colors the band.
    enum class Motion : std::uint8_t { Ground, Sliding, Air, Wall };

    struct Point {
        glm::vec3 position{0.0f};
        // Car to world.
        glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
        Motion motion = Motion::Ground;
        // A checkpoint or the finish is crossed here.
        bool gate = false;
        // A ring on the road here.
        bool ring = false;
    };

    // The followed route, a better one found for it, a faint alternative,
    // or a thin line in a color of its own.
    enum class Style : std::uint8_t { Live, Best, Faint, Thin };

    struct Route {
        std::vector<Point> points;
        Style style = Style::Live;
        // A thin route's color.
        glm::vec3 color{1.0f};
    };

    bool Build(vk::Gpu &gpu, std::string *error) {
        gpu_ = &gpu;
        vk::ProgramSources sources;
        sources.name = "race path";
        sources.vertex = VertexShader;
        sources.fragment = FragmentShader;
        program_ = vk::Program::Build(gpu.GetDevice(), sources, error);
        if (!program_) return false;
        viewProjection_ = program_->Uniform("uViewProjection");
        cameraPosition_ = program_->Uniform("uCameraPosition");
        sceneDepth_ = program_->Sampler("uSceneDepth");
        nearFar_ = program_->Uniform("uNearFar");
        viewport_ = program_->Uniform("uViewport");
        duration_ = program_->Uniform("uDuration");
        style_ = program_->Uniform("uStyle");
        color_ = program_->Uniform("uColor");
        carMask_ = program_->Sampler("uCarMask");
        seconds_ = program_->Uniform("uSeconds");
        return true;
    }

    void Release() {
        if (gpu_ != nullptr && vertexBuffer_ != 0u) gpu_->DestroyBuffer(vertexBuffer_);
        vertexBuffer_ = 0u;
        program_.reset();
        ranges_.clear();
    }

    void SetRoutes(std::vector<Route> routes) {
        routes_ = std::move(routes);
        dirty_ = true;
    }

    bool Empty() const {
        return std::none_of(routes_.begin(), routes_.end(),
                            [](const Route &route) {
                                return route.points.size() >= 2u;
                            });
    }

    // Over the final picture, before the HUD. The depth texture is the
    // scene's, read with its near and far planes; the car mask holds the
    // distance to the nearest car per pixel.
    // Animates on this clock (seconds) instead of wall time, for frames
    // that must repeat exactly; nothing returns to wall time.
    void SetClock(std::optional<double> seconds) { clockSeconds_ = seconds; }

    void Draw(const glm::mat4 &view, const glm::mat4 &projection,
              vk::TextureId sceneDepthTexture, vk::TextureId carMaskTexture,
              float nearDistance, float farDistance, int width, int height) {
        if (!program_ || Empty()) return;
        if (dirty_) Upload();
        if (ranges_.empty()) return;
        const glm::vec3 camera = glm::vec3(glm::inverse(view)[3]);
        const float seconds = clockSeconds_
                ? static_cast<float>(std::fmod(*clockSeconds_, 3600.0))
                : static_cast<float>(
                          std::chrono::duration<double>(
                                  std::chrono::steady_clock::now() - start_)
                                  .count());
        vk::DrawState &state = gpu_->Main();
        state.UseProgram(program_.get());
        state.SetMatrix4(viewProjection_, glm::value_ptr(projection * view));
        state.Set(cameraPosition_, camera.x, camera.y, camera.z);
        state.SetTexture(sceneDepth_, sceneDepthTexture);
        state.SetTexture(carMask_, carMaskTexture);
        state.Set(nearFar_, nearDistance, farDistance);
        state.Set(viewport_, static_cast<float>(width), static_cast<float>(height));
        state.Set(seconds_, std::fmod(seconds, 3600.0f));
        state.Blend(true, VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA);
        state.DepthTest(false);
        state.Cull(VK_CULL_MODE_NONE);
        vk::VertexInputState &input = state.Vertices();
        input.Clear();
        input.Binding(0u, gpu_->Handle(vertexBuffer_), 0u, sizeof(Vertex));
        input.Attribute(0u, 0u, VK_FORMAT_R32G32B32_SFLOAT, offsetof(Vertex, position));
        input.Attribute(1u, 0u, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(Vertex, shape));
        input.Attribute(2u, 0u, VK_FORMAT_R32G32B32_SFLOAT, offsetof(Vertex, mark));
        state.Topology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
        // Faint and thin routes first, so the followed and best ones lie
        // over them.
        for (const Style style :
             {Style::Faint, Style::Thin, Style::Live, Style::Best}) {
            for (const Range &range : ranges_) {
                if (range.style != style) continue;
                state.Set(style_, static_cast<int>(range.style));
                state.Set(duration_, range.duration);
                state.Set(color_, range.color.r, range.color.g, range.color.b);
                state.Draw(range.count, range.first);
            }
        }
        state.Blend(false);
    }

private:
    struct Vertex {
        float position[3];
        // Across the band (-1 to 1), seconds from the car, motion, kind
        // (0 band, 1 beam, 2 ring).
        float shape[4];
        // Band: metres past the last 0.1 s mark, metres to the next, and
        // 1 on whole seconds. Beam: height from 0 to 1.
        float mark[3];
    };

    static constexpr float TickSeconds = 0.01f;
    static constexpr float HalfWidth = 0.9f;
    // The band's geometry reaches past its edge for a glow.
    static constexpr float GlowReach = 1.35f;
    // The band floats just over the points it is given, which lie on the
    // road under a car on its wheels.
    static constexpr float Lift = 0.03f;
    // Points further apart than this are a respawn, not a stretch of road.
    static constexpr float JumpMetres = 6.0f;

    static void Push(std::vector<Vertex> &vertices, const glm::vec3 &position,
                     float across, float time, float motion, float kind,
                     float mark0, float mark1 = 0.0f, float mark2 = 0.0f) {
        vertices.push_back({{position.x, position.y, position.z},
                            {across, time, motion, kind},
                            {mark0, mark1, mark2}});
    }

    struct Range {
        std::uint32_t first = 0;
        std::uint32_t count = 0;
        Style style = Style::Live;
        float duration = 0.0f;
        glm::vec3 color{1.0f};
    };

    void Upload() {
        dirty_ = false;
        std::vector<Vertex> vertices;
        ranges_.clear();
        for (const Route &route : routes_) {
            if (route.points.size() < 2u) continue;
            Range range;
            range.first = static_cast<std::uint32_t>(vertices.size());
            range.style = route.style;
            range.color = route.color;
            range.duration = Append(route, vertices);
            range.count = static_cast<std::uint32_t>(vertices.size()) - range.first;
            ranges_.push_back(range);
        }
        const VkDeviceSize bytes = vertices.size() * sizeof(Vertex);
        if (vertexBuffer_ == 0u) {
            vertexBuffer_ = gpu_->CreateBuffer(bytes, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, vk::MemoryUse::Device,
                                               vertices.data());
        } else {
            gpu_->ResizeBuffer(vertexBuffer_, bytes, vertices.data());
        }
    }

    // A route's band, beams and rings; returns its length in seconds.
    static float Append(const Route &route, std::vector<Vertex> &vertices) {
        const std::vector<Point> &points = route.points;
        const bool marks = route.style == Style::Live ||
                           route.style == Style::Best;
        const std::size_t count = points.size();
        std::vector<glm::vec3> centres(count);
        std::vector<glm::vec3> ups(count);
        std::vector<glm::vec3> sides(count);
        std::vector<float> distances(count, 0.0f);
        for (std::size_t index = 0u; index < count; ++index) {
            const Point &point = points[index];
            ups[index] = point.rotation * glm::vec3(0.0f, 1.0f, 0.0f);
            centres[index] = point.position + ups[index] * Lift;
        }
        glm::vec3 previousSide =
                points.front().rotation * glm::vec3(1.0f, 0.0f, 0.0f);
        for (std::size_t index = 0u; index < count; ++index) {
            const glm::vec3 travel =
                    centres[std::min(index + 1u, count - 1u)] -
                    centres[index > 0u ? index - 1u : 0u];
            glm::vec3 side = glm::cross(travel, ups[index]);
            const float length = glm::length(side);
            side = length > 1e-3f ? side / length : previousSide;
            sides[index] = side;
            previousSide = side;
            if (index > 0u) {
                distances[index] = distances[index - 1u] +
                        glm::length(centres[index] - centres[index - 1u]);
            }
        }
        const float duration = static_cast<float>(count - 1u) * TickSeconds;
        vertices.reserve(vertices.size() + count * 6u);
        for (std::size_t index = 0u; index + 1u < count; ++index) {
            const std::size_t next = index + 1u;
            if (glm::length(centres[next] - centres[index]) > JumpMetres) {
                continue;
            }
            // Each segment measures from the 0.1 s mark it starts after.
            const std::size_t markIndex = index / 10u * 10u;
            const std::size_t nextMark = std::min(markIndex + 10u, count - 1u);
            const float spacing = std::max(
                    distances[nextMark] - distances[markIndex], 0.05f);
            const float strength = markIndex % 100u == 0u ? 1.0f : 0.0f;
            const float motion = static_cast<float>(points[next].motion);
            const float t0 = static_cast<float>(index) * TickSeconds;
            const float t1 = static_cast<float>(next) * TickSeconds;
            const float m0 = distances[index] - distances[markIndex];
            const float m1 = distances[next] - distances[markIndex];
            const float reach = HalfWidth * GlowReach;
            const glm::vec3 a = centres[index] - sides[index] * reach;
            const glm::vec3 b = centres[index] + sides[index] * reach;
            const glm::vec3 c = centres[next] - sides[next] * reach;
            const glm::vec3 d = centres[next] + sides[next] * reach;
            const float edge = GlowReach;
            Push(vertices, a, -edge, t0, motion, 0.0f, m0, spacing, strength);
            Push(vertices, b, edge, t0, motion, 0.0f, m0, spacing, strength);
            Push(vertices, d, edge, t1, motion, 0.0f, m1, spacing, strength);
            Push(vertices, a, -edge, t0, motion, 0.0f, m0, spacing, strength);
            Push(vertices, d, edge, t1, motion, 0.0f, m1, spacing, strength);
            Push(vertices, c, -edge, t1, motion, 0.0f, m1, spacing, strength);
        }
        for (std::size_t index = 0u; index < count; ++index) {
            if (!marks || !points[index].gate) continue;
            const glm::vec3 base = centres[index];
            const float time = static_cast<float>(index) * TickSeconds;
            Push(vertices, base, -1.0f, time, 0.0f, 1.0f, 0.0f, 0.0f);
            Push(vertices, base, 1.0f, time, 0.0f, 1.0f, 0.0f, 0.0f);
            Push(vertices, base, 1.0f, time, 0.0f, 1.0f, 1.0f, 0.0f);
            Push(vertices, base, -1.0f, time, 0.0f, 1.0f, 0.0f, 0.0f);
            Push(vertices, base, 1.0f, time, 0.0f, 1.0f, 1.0f, 0.0f);
            Push(vertices, base, -1.0f, time, 0.0f, 1.0f, 1.0f, 0.0f);
        }
        for (std::size_t index = 0u; index < count; ++index) {
            if (!marks || !points[index].ring) continue;
            const glm::vec3 centre = centres[index];
            const glm::vec3 side = sides[index];
            const glm::vec3 forward = glm::normalize(glm::cross(ups[index], side));
            const float motion = static_cast<float>(points[index].motion);
            const float time = static_cast<float>(index) * TickSeconds;
            constexpr int Segments = 48;
            constexpr float Radius = 1.5f;
            constexpr float Thickness = 0.28f;
            for (int segment = 0; segment < Segments; ++segment) {
                const float a0 = 6.2831853f * static_cast<float>(segment) / Segments;
                const float a1 = 6.2831853f * static_cast<float>(segment + 1) / Segments;
                const glm::vec3 d0 = side * std::cos(a0) + forward * std::sin(a0);
                const glm::vec3 d1 = side * std::cos(a1) + forward * std::sin(a1);
                const glm::vec3 inner0 = centre + d0 * (Radius - Thickness);
                const glm::vec3 outer0 = centre + d0 * (Radius + Thickness);
                const glm::vec3 inner1 = centre + d1 * (Radius - Thickness);
                const glm::vec3 outer1 = centre + d1 * (Radius + Thickness);
                Push(vertices, inner0, -1.0f, time, motion, 2.0f, 0.0f, 0.0f);
                Push(vertices, outer0, 1.0f, time, motion, 2.0f, 0.0f, 0.0f);
                Push(vertices, outer1, 1.0f, time, motion, 2.0f, 0.0f, 0.0f);
                Push(vertices, inner0, -1.0f, time, motion, 2.0f, 0.0f, 0.0f);
                Push(vertices, outer1, 1.0f, time, motion, 2.0f, 0.0f, 0.0f);
                Push(vertices, inner1, -1.0f, time, motion, 2.0f, 0.0f, 0.0f);
            }
        }
        return duration;
    }

    static constexpr const char *VertexShader = R"glsl(
#version 330 core
layout(location = 0) in vec3 aPosition;
layout(location = 1) in vec4 aShape;
layout(location = 2) in vec3 aMark;
uniform mat4 uViewProjection;
uniform vec3 uCameraPosition;
out vec4 vShape;
out vec3 vMark;
out float vDistance;
void main() {
    vec3 position = aPosition;
    if (aShape.w > 0.5 && aShape.w < 1.5) {
        // Beams stand up from the road and turn to face the camera.
        vec3 toCamera = uCameraPosition - aPosition;
        vec3 side = cross(vec3(0.0, 1.0, 0.0), toCamera);
        side = length(side) > 1e-4 ? normalize(side) : vec3(1.0, 0.0, 0.0);
        position += side * aShape.x * 0.35 + vec3(0.0, aMark.x * 6.0, 0.0);
    }
    vShape = aShape;
    vMark = aMark;
    gl_Position = uViewProjection * vec4(position, 1.0);
    // Perspective w is the view depth the scene's depth buffer holds.
    vDistance = gl_Position.w;
}
)glsl";

    static constexpr const char *FragmentShader = R"glsl(
#version 330 core
in vec4 vShape;
in vec3 vMark;
in float vDistance;
uniform sampler2D uSceneDepth;
uniform sampler2D uCarMask;
uniform vec2 uNearFar;
uniform vec2 uViewport;
uniform float uDuration;
uniform float uSeconds;
// 0 the followed route, 1 a better one found (gold), 2 a faint
// alternative, 3 a thin line of its own color.
uniform int uStyle;
uniform vec3 uColor;
layout(location = 0) out vec4 fragColor;

float SceneDistance() {
    float z = texture(uSceneDepth, gl_FragCoord.xy / uViewport).r * 2.0 - 1.0;
    return (2.0 * uNearFar.x * uNearFar.y) /
            (uNearFar.y + uNearFar.x - z * (uNearFar.y - uNearFar.x));
}

vec3 MotionColor(float motion) {
    if (uStyle == 1) {
        // A better route found keeps the motions in gold tones.
        if (motion < 0.5) return vec3(1.00, 0.80, 0.30);
        if (motion < 1.5) return vec3(1.00, 0.58, 0.20);
        if (motion < 2.5) return vec3(1.00, 0.90, 0.62);
        return vec3(1.00, 0.28, 0.24);
    }
    if (motion < 0.5) return vec3(0.55, 0.95, 1.00);  // on the ground
    if (motion < 1.5) return vec3(1.00, 0.74, 0.25);  // sliding
    if (motion < 2.5) return vec3(0.80, 0.62, 1.00);  // in the air
    return vec3(1.00, 0.28, 0.24);                    // against a wall
}

void main() {
    float across = abs(vShape.x);
    float time = vShape.y;
    float kind = vShape.w;
    vec3 color;
    float alpha;
    // A car in front hides the route completely.
    if (vDistance > texture(uCarMask, gl_FragCoord.xy / uViewport).r + 0.08) {
        discard;
    }
    if (kind < 0.5 && uStyle == 3) {
        // A thin line of its color, ticked every 0.1 s, with a dark edge
        // and a soft glow, so that it reads over any ground.
        float fade = smoothstep(0.0, 0.12, time) *
                (1.0 - smoothstep(uDuration - 0.12, uDuration + 0.001, time));
        float core = 1.0 - smoothstep(0.13, 0.19, across);
        float edge = smoothstep(0.17, 0.2, across) *
                (1.0 - smoothstep(0.24, 0.28, across));
        float glow = 0.25 * (1.0 - smoothstep(0.2, 0.55, across));
        float tick = 1.0 - smoothstep(0.0, 0.12, vMark.x);
        color = mix(mix(uColor, vec3(1.0), 0.3 * tick), vec3(0.0, 0.02, 0.05),
                    edge);
        alpha = (0.85 * core + 0.55 * edge + glow) * fade;
    } else if (kind < 0.5 && uStyle == 2) {
        // A faint alternative: a thin line of its motion's color.
        color = MotionColor(vShape.z);
        float fade = 1.0 - smoothstep(uDuration * 0.75, uDuration + 0.001, time);
        alpha = 0.32 * (1.0 - smoothstep(0.05, 0.16, across)) * fade;
    } else if (kind < 0.5) {
        color = MotionColor(vShape.z);
        // A route that runs out where it was cut fades away; a proposed
        // one ends where it settles what it was for, which must show.
        float end = uStyle == 1 ? max(uDuration - 0.15, 0.0) : uDuration * 0.7;
        float fade = smoothstep(0.02, 0.2, time) *
                (1.0 - smoothstep(end, uDuration + 0.001, time));
        float inside = 1.0 - smoothstep(0.97, 1.0, across);
        float body = 0.42 * (1.0 - smoothstep(0.8, 0.9, across));
        float rail = 0.8 * smoothstep(0.72, 0.78, across) *
                (1.0 - smoothstep(0.84, 0.88, across));
        float core = 1.0 - smoothstep(0.07, 0.15, across);
        // A chevron after each 0.1 s mark, pointing the way the car goes,
        // sized to the marks' spacing; whole seconds stand out.
        float phase = vMark.x / vMark.y;
        float behind = phase - 0.4 * (1.0 - across);
        float chevron = smoothstep(-0.03, 0.0, behind) *
                (1.0 - smoothstep(0.16, 0.2, behind)) *
                (1.0 - smoothstep(0.8, 0.86, across));
        chevron *= mix(0.75, 1.0, vMark.z);
        // A light running out from the car.
        float lead = mod(uSeconds * 2.5, uDuration + 1.2) - 0.4;
        float pulse = 0.45 * exp(-pow((time - lead) * 4.0, 2.0)) *
                (1.0 - smoothstep(0.3, 0.9, across));
        // A dark outer edge keeps the band apart from bright ground.
        float outline = smoothstep(0.86, 0.9, across) *
                (1.0 - smoothstep(0.98, 1.02, across));
        // Past the edge, a soft glow of the band's color.
        float glow = 0.3 * (1.0 - smoothstep(1.0, 1.35, across)) *
                smoothstep(0.97, 1.0, across);
        alpha = ((body + rail + core + chevron + pulse) * inside +
                 0.7 * outline + glow) * fade;
        // Bright lines run towards white; the body keeps the color.
        float light = clamp(core + chevron + rail + pulse, 0.0, 1.0) * inside;
        color = mix(mix(color, vec3(1.0), 0.55 * light),
                    vec3(0.0, 0.03, 0.06), outline);
    } else if (kind < 1.5) {
        // A beam of light where a checkpoint or the finish is crossed.
        float height = vMark.x;
        color = vec3(1.00, 0.84, 0.40);
        alpha = (1.0 - across * across) * (1.0 - height) *
                (0.65 + 0.2 * sin(uSeconds * 3.0)) +
                0.5 * exp(-height * 10.0) * (1.0 - across);
    } else {
        // A ring at a moment the host marks.
        color = MotionColor(vShape.z) * 1.15;
        alpha = (1.0 - across * across) * (0.6 + 0.3 * sin(uSeconds * 3.5));
    }
    // The scene in front hides the route; hidden parts stay faint.
    float hidden = step(SceneDistance() + 0.3 + vDistance * 0.004, vDistance);
    alpha *= mix(1.0, 0.25, hidden);
    color = mix(color, vec3(dot(color, vec3(0.333))), 0.5 * hidden);
    fragColor = vec4(min(color, vec3(1.0)), clamp(alpha, 0.0, 1.0));
}
)glsl";

    std::vector<Route> routes_;
    std::vector<Range> ranges_;
    bool dirty_ = false;
    vk::Gpu *gpu_ = nullptr;
    std::unique_ptr<vk::Program> program_;
    vk::BufferId vertexBuffer_ = 0u;
    vk::Constant viewProjection_, cameraPosition_, sceneDepth_, nearFar_, viewport_, duration_, style_, color_,
            carMask_, seconds_;
    std::chrono::steady_clock::time_point start_ =
            std::chrono::steady_clock::now();
    std::optional<double> clockSeconds_;
};

}  // namespace foreverviewer
