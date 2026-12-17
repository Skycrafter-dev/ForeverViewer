// The crowd's local lights (see crowd.h's Crowd::LocalLights): each car
// selects the point and spot lights it is lit by as the ghost car does
// (SetInstanceLights over its own light box), on the GPU (crowd_glsl.h's
// ValuesMain).
//
// A car's parts share its light box: its center through the car's pose is
// both where a light's box test is centered and what its score (center
// distance over radius) and its reach (the box's radius) are measured
// from. A part takes the lights whose center is within its world half
// (the box's half through the part's rotation) and the light's radius on
// every axis; their scores sorted (a spot whose cap cone misses the box's
// sphere last), as many as reach it (8 at most) are its lights, the last
// faded by its neighbours' scores. What the selection reads of a light
// that depends only on it and the box (its cone's sine, the box's reach
// through it) is made here, as the CPU makes it.

#include "app/viewer/crowd/crowd.h"
#include "app/viewer/crowd/crowd_glsl.h"
#include "app/viewer/frame/frame_context.h"
#include "app/viewer/passes/off_scene.h"
#include "app/viewer/vehicle/vehicle_frame.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace foreverviewer {

namespace {

// The largest column length of a transform's rotation (with its scale).
float ColumnLength(const glm::mat4 &m) {
    float longest = 0.0f;
    for (int column = 0; column < 3; ++column) longest = std::max(longest, glm::length(glm::vec3(m[column])));
    return longest;
}

}  // namespace

void Renderer::CrowdLocalLights(const OffSceneFrame &frame) {
    using namespace crowd_glsl;
    Crowd &c = *crowd_;
    Crowd::LocalLights &l = c.localLights;
    const VehicleFrame &vehicle = frame.vehicle;
    const float radius = glm::length(vehicle.lightLocalHalf);
    // How far any part's world half reaches (it bounds the grid's cells): a
    // part's rotation's columns no longer than its rest's (an animated
    // part's: its parent's and local's), each axis of its half no more
    // than the column lengths times the half's sum; with room to spare.
    float longest = 0.0f;
    for (std::size_t part = 0u; part < c.partRests.size(); ++part) {
        longest = std::max(longest, ColumnLength(c.partRests[part]));
        if (part < c.animations.size() && c.animations[part].kind != 0u)
            longest = std::max(longest, std::sqrt(3.0f) * ColumnLength(c.animations[part].parent) *
                                                ColumnLength(c.animations[part].local));
    }
    for (const Crowd::GlassPart &glass : c.glass) longest = std::max(longest, ColumnLength(glass.rest));
    const glm::vec3 &half = vehicle.lightLocalHalf;
    const float spread = std::max(1.5f * radius, longest * (half.x + half.y + half.z)) * 1.01f + 0.5f;
    if (l.scene == scene_.get() && l.sceneLights == scene_->lights.size() && l.night == mood_.isNight &&
            l.center == vehicle.lightLocalCenter && l.half == half && l.spread >= spread)
        return;
    if (l.words != 0u) gpu_->DestroyBuffer(l.words);
    l = {};
    l.scene = scene_.get();
    l.sceneLights = scene_->lights.size();
    l.night = mood_.isNight;
    l.center = vehicle.lightLocalCenter;
    l.half = half;
    l.radius = radius;
    l.spread = spread;
    // (As SelectVehicleLights keeps them.)
    for (std::size_t index = 0u; index < scene_->lights.size(); ++index) {
        const auto &light = scene_->lights[index];
        if (light.dynamicVehicle || (light.nightOnly && !mood_.isNight) || (light.flags & 1u) == 0u ||
                !(light.radius > 0.0f) || !(light.interactionBoundsRadius > 0.0f))
            continue;
        l.lights.push_back(static_cast<std::uint32_t>(index));
    }
    if (l.lights.empty()) return;
    const std::uint32_t count = static_cast<std::uint32_t>(l.lights.size());
    std::vector<std::uint32_t> words(static_cast<std::size_t>(count) * LocalLightWords, 0u);
    glm::vec2 low(std::numeric_limits<float>::max()), high(-std::numeric_limits<float>::max());
    for (std::uint32_t k = 0u; k < count; ++k) {
        const auto &light = scene_->lights[l.lights[k]];
        const bool spot = light.type == forevervalidator::experimental::PhysicsSandboxRenderLightType::Spot;
        float *record = reinterpret_cast<float *>(&words[static_cast<std::size_t>(k) * LocalLightWords]);
        record[0] = light.position.x;
        record[1] = light.position.y;
        record[2] = light.position.z;
        record[3] = light.radius;
        record[4] = light.direction.x;
        record[5] = light.direction.y;
        record[6] = light.direction.z;
        words[static_cast<std::size_t>(k) * LocalLightWords + 7u] = spot ? 1u : 0u;
        // (GameDrawInputs' local light.)
        record[8] = light.color.x;
        record[9] = light.color.y;
        record[10] = light.color.z;
        record[11] = 1.0f / (light.radius * light.radius);
        record[12] = spot ? 1.0f / std::max(light.innerCosine - light.outerCosine, 1e-5f) : light.radius * light.radius;
        record[13] = light.outerCosine;
        // (NativeSphereIntersectsSpotCapCone's, with the box's radius.)
        const float cosineSquared = light.outerCosine * light.outerCosine;
        const float sine = std::sqrt(std::max(1.0f - cosineSquared, 0.0f));
        record[14] = cosineSquared;
        record[15] = sine;
        record[16] = sine > 0.0f ? radius / sine : 0.0f;
        const float reach = light.radius + radius;
        record[17] = reach;
        record[18] = reach * reach;
        const float extent = light.radius + spread;
        low = glm::min(low, glm::vec2(light.position.x, light.position.z) - extent);
        high = glm::max(high, glm::vec2(light.position.x, light.position.z) + extent);
    }
    // The grid: cells of 16 m (larger where they would be too many).
    float cell = 16.0f;
    std::uint64_t columns = 0u, rows = 0u, entries = 0u;
    const auto cellsOf = [&](std::uint32_t k, std::int64_t *x0, std::int64_t *x1, std::int64_t *z0, std::int64_t *z1) {
        const auto &light = scene_->lights[l.lights[k]];
        const float extent = light.radius + spread;
        *x0 = static_cast<std::int64_t>(std::floor((light.position.x - extent - low.x) / cell));
        *x1 = static_cast<std::int64_t>(std::floor((light.position.x + extent - low.x) / cell));
        *z0 = static_cast<std::int64_t>(std::floor((light.position.z - extent - low.y) / cell));
        *z1 = static_cast<std::int64_t>(std::floor((light.position.z + extent - low.y) / cell));
    };
    for (;;) {
        columns = static_cast<std::uint64_t>(std::floor((high.x - low.x) / cell)) + 1u;
        rows = static_cast<std::uint64_t>(std::floor((high.y - low.y) / cell)) + 1u;
        entries = 0u;
        for (std::uint32_t k = 0u; k < count; ++k) {
            std::int64_t x0, x1, z0, z1;
            cellsOf(k, &x0, &x1, &z0, &z1);
            entries += static_cast<std::uint64_t>(x1 - x0 + 1) * static_cast<std::uint64_t>(z1 - z0 + 1);
        }
        if (columns * rows <= (1u << 20u) && entries <= (1u << 23u)) break;
        cell *= 2.0f;
    }
    std::vector<std::uint32_t> starts(columns * rows + 1u, 0u);
    for (std::uint32_t k = 0u; k < count; ++k) {
        std::int64_t x0, x1, z0, z1;
        cellsOf(k, &x0, &x1, &z0, &z1);
        for (std::int64_t z = std::max<std::int64_t>(z0, 0); z <= std::min<std::int64_t>(z1, rows - 1); ++z)
            for (std::int64_t x = std::max<std::int64_t>(x0, 0); x <= std::min<std::int64_t>(x1, columns - 1); ++x)
                ++starts[static_cast<std::size_t>(z) * columns + static_cast<std::size_t>(x) + 1u];
    }
    for (std::size_t k = 1u; k < starts.size(); ++k) starts[k] += starts[k - 1u];
    std::vector<std::uint32_t> list(starts.back()), fill(starts.begin(), starts.end() - 1);
    // (Each cell's lights in scene order: they are listed in order.)
    for (std::uint32_t k = 0u; k < count; ++k) {
        std::int64_t x0, x1, z0, z1;
        cellsOf(k, &x0, &x1, &z0, &z1);
        for (std::int64_t z = std::max<std::int64_t>(z0, 0); z <= std::min<std::int64_t>(z1, rows - 1); ++z)
            for (std::int64_t x = std::max<std::int64_t>(x0, 0); x <= std::min<std::int64_t>(x1, columns - 1); ++x)
                list[fill[static_cast<std::size_t>(z) * columns + static_cast<std::size_t>(x)]++] = k;
    }
    l.columns = static_cast<std::uint32_t>(columns);
    l.rows = static_cast<std::uint32_t>(rows);
    l.origin = low;
    l.inverseCell = 1.0f / cell;
    l.gridWord = static_cast<std::uint32_t>(words.size());
    words.insert(words.end(), starts.begin(), starts.end());
    l.entryWord = static_cast<std::uint32_t>(words.size());
    words.insert(words.end(), list.begin(), list.end());
    l.words = gpu_->CreateBuffer(words.size() * sizeof(std::uint32_t), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                                 vk::MemoryUse::Device, words.data());
}

// This frame's lights whose mip bindings are active (as the ghost car's
// draws in this pass find them).
void Renderer::CrowdLocalLightsActive(const FrameContext &frame) {
    Crowd::LocalLights &l = crowd_->localLights;
    l.active.assign((l.lights.size() + 31u) / 32u, 0u);
    for (std::size_t k = 0u; k < l.lights.size(); ++k)
        if (frame.mips.BindingsActive(scene_->lights[l.lights[k]].mipBindings)) l.active[k / 32u] |= 1u << (k % 32u);
}

}  // namespace foreverviewer
