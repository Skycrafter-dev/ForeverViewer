#include "app/viewer/renderer_internals.h"
#include "app/viewer/vehicle/vehicle_particle_types.h"
#include "app/viewer/vehicle_particle_random.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>

// The falling leaves of a CSceneMobilLeaves (Rally's trees): its update
// (0x007da2b0), spawn (0x007d9760) and motion (0x007d9590). They draw from the
// same CRT random stream as the vehicle particles, right after their births.

namespace foreverviewer {

namespace {

// rand() / 32767.0, as the archive's x87 code divides by its double 32767.
double RandomUnit(std::uint32_t &state) {
    return static_cast<double>(NativeVehicleParticleRandomAdvance(state)) / 32767.0;
}

// mean +- spread: -spread + unit * (spread - -spread) + mean.
float RandomAround(std::uint32_t &state, float mean, float spread) {
    const double unit = RandomUnit(state);
    return static_cast<float>(-static_cast<double>(spread) +
                              unit * (static_cast<double>(spread) + spread) + mean);
}

}  // namespace

void Renderer::UpdateFallingLeaves(std::int64_t nowMs, const glm::vec3 &cameraRight, const glm::vec3 &cameraUp,
                                   const glm::vec3 &cameraPosition) {
    if (!scene_ || scene_->leaves.empty()) return;
    auto &sets = vehicleParticle_.fallingLeaves;
    if (sets.size() != scene_->leaves.size()) {
        sets.assign(scene_->leaves.size(), {});
        for (std::size_t i = 0; i < sets.size(); ++i) {
            sets[i].leaves.assign(scene_->leaves[i].leafCount, {});
            sets[i].emitterCounts.assign(scene_->leaves[i].emitters.size(), 0u);
        }
    }
    std::uint32_t &random = vehicleParticle_.randomState;
    // The camera's frame: the game's camera space is (left, up, forward).
    const glm::vec3 forward = glm::cross(cameraRight, cameraUp);
    const auto toCamera = [&](const std::array<float, 3> &point) {
        const glm::vec3 offset = glm::vec3(point[0], point[1], point[2]) - cameraPosition;
        return glm::vec3(-glm::dot(offset, cameraRight), glm::dot(offset, cameraUp), glm::dot(offset, forward));
    };
    for (std::size_t setIndex = 0; setIndex < sets.size(); ++setIndex) {
        const auto &model = scene_->leaves[setIndex];
        auto &set = sets[setIndex];
        // The box the camera keeps leaves in: a fixed 75 degree frustum's
        // extents at the leaves' radius, from the eye to that distance.
        const float radius = model.radius;
        const float tangent = static_cast<float>(std::tan(0.6544984579086304));
        const float halfY = radius * tangent;
        const float halfX = halfY * vehicleParticle_.viewAspect;
        const auto inBox = [&](const glm::vec3 &c) {
            return std::abs(c.x) <= halfX && std::abs(c.y) <= halfY && std::abs(c.z - radius * 0.5f) <= radius * 0.5f;
        };
        set.visibleEmitters.clear();
        for (std::uint32_t i = 0; i < model.emitters.size(); ++i) {
            const auto &position = model.emitters[i].position;
            if (inBox(toCamera({position.x, position.y, position.z}))) set.visibleEmitters.push_back(i);
        }
        set.vertices.clear();
        // No emitter in view: the update stops here (0x7da578), the leaves
        // left as they are and none drawn.
        if (set.visibleEmitters.empty()) continue;
        const auto spawn = [&](VehicleParticleState::FallingLeaf &leaf) {
            const std::size_t visible = set.visibleEmitters.size();
            if (visible == 0u) return false;
            const double pick = static_cast<double>(NativeVehicleParticleRandomAdvance(random)) *
                    3.0517578125e-05 * static_cast<double>(visible);
            const std::uint32_t emitterIndex = set.visibleEmitters[static_cast<std::size_t>(pick)];
            const auto &emitter = model.emitters[emitterIndex];
            const float count = static_cast<float>(set.emitterCounts[emitterIndex]);
            const float capacity = static_cast<float>(model.emitterCapacity) * 1.0f;
            if (capacity <= count) return false;
            leaf.emitter = static_cast<std::int32_t>(emitterIndex);
            ++set.emitterCounts[emitterIndex];
            float x = 0.0f, y = 0.0f, z = 0.0f;
            do {
                z = RandomAround(random, 0.0f, emitter.radii.z);
                y = RandomAround(random, 0.0f, emitter.radii.y);
                x = RandomAround(random, 0.0f, emitter.radii.x);
            } while ((z / emitter.radii.z) * (z / emitter.radii.z) + (x / emitter.radii.x) * (x / emitter.radii.x) +
                     (y / emitter.radii.y) * (y / emitter.radii.y) >= 1.0f);
            leaf.base = {emitter.position.x + x, emitter.position.y + y, emitter.position.z + z};
            leaf.swingRadius = RandomAround(random, model.swingRadiusMean, model.swingRadiusSpread);
            leaf.swingFrequency = RandomAround(random, model.swingFrequencyMean, model.swingFrequencySpread);
            leaf.spinPhase = static_cast<float>(RandomUnit(random) * 6.2831854820251465 - 3.1415927410125732);
            leaf.spinRateA = RandomAround(random, 0.0f, model.spinRateA);
            leaf.spinRateB = RandomAround(random, 0.0f, model.spinRateB);
            leaf.size = RandomAround(random, model.sizeMean, model.sizeSpread);
            leaf.deathMs = nowMs + static_cast<std::int64_t>(RandomUnit(random) * model.lifetimeMs);
            leaf.fallSpeed = RandomAround(random, model.fallSpeedMean, model.fallSpeedSpread);
            return true;
        };
        const std::int64_t lifetime = static_cast<std::int64_t>(model.lifetimeMs);
        for (auto &leaf : set.leaves) {
            if (leaf.deathMs < nowMs || !inBox(toCamera(leaf.base))) {
                if (leaf.emitter >= 0 && static_cast<std::size_t>(leaf.emitter) < set.emitterCounts.size()) {
                    auto &count = set.emitterCounts[static_cast<std::size_t>(leaf.emitter)];
                    if (count != 0u) --count;
                    leaf.emitter = -1;
                }
                if (!spawn(leaf)) continue;
            }
            // Its motion at its age: a swing around its fall, two spins.
            const float age = static_cast<float>(static_cast<double>(lifetime - leaf.deathMs + nowMs) *
                                                 0.0010000000474974513);
            const float swingZ = static_cast<float>(std::sin(static_cast<double>(age * leaf.swingRadius))) * leaf.swingRadius;
            const float swingX = static_cast<float>(std::cos(static_cast<double>(leaf.swingFrequency * age))) * leaf.swingRadius;
            const glm::vec3 position(swingX + leaf.base[0], -age * leaf.fallSpeed + leaf.base[1],
                                     swingZ + leaf.base[2]);
            const float a = age * leaf.spinRateA;
            const float b = age * leaf.spinRateB + leaf.spinPhase;
            const float cosA = static_cast<float>(std::cos(static_cast<double>(a)));
            const float sinA = static_cast<float>(std::sin(static_cast<double>(a)));
            const float cosB = static_cast<float>(std::cos(static_cast<double>(b)));
            const float sinB = static_cast<float>(std::sin(static_cast<double>(b)));
            const glm::vec3 axis0(sinA * cosB, -cosA, sinB * sinA);
            const glm::vec3 axis2(cosA * cosB, sinA, sinB * cosA);
            const glm::vec3 axis1(axis0.z * axis2.y - axis2.z * axis0.y, axis0.x * axis2.z - axis2.x * axis0.z,
                                  axis0.y * axis2.x - axis0.x * axis2.y);
            const glm::vec3 x = axis0 * leaf.size, y = axis1 * leaf.size, bend = axis2 * model.bend;
            float alpha = 1.0f;
            const glm::vec3 toEye = position - cameraPosition;
            const float distance = toEye.z * toEye.z + toEye.y * toEye.y + toEye.x * toEye.x;
            const float fadeStart = 0.5f * radius * radius;
            if (fadeStart < distance) alpha = ((radius * radius - distance) / fadeStart) * alpha;
            const glm::vec4 color(1.0f, 1.0f, 1.0f, alpha);
            const glm::vec3 normal = -axis2;
            set.vertices.push_back({position + x - y, {0.0f, 0.0f}, color, normal});
            set.vertices.push_back({position - x - y + bend, {1.0f, 0.0f}, color, normal});
            set.vertices.push_back({position + x + y + bend, {0.0f, 1.0f}, color, normal});
            set.vertices.push_back({position - x + y, {1.0f, 1.0f}, color, normal});
        }
    }
}

void Renderer::RunFallingLeafUpdates(bool frameEnd) {
    auto &leafFrame = vehicleParticle_.fallingLeafFrame;
    if (leafFrame.doneFrame == leafFrame.frame || leafFrame.wantedFrame != leafFrame.frame) return;
    if (!frameEnd && leafFrame.birthsFrame != leafFrame.frame) return;
    leafFrame.doneFrame = leafFrame.frame;
    for (std::uint32_t update = 0u; update < leafFrame.updates; ++update)
        UpdateFallingLeaves(leafFrame.nowMs, leafFrame.right, leafFrame.up, leafFrame.position);
    // FOREVERVIEWER_LEAF_TRACE (diagnostic): each frame's updates and the
    // random state after them.
    static const bool trace = std::getenv("FOREVERVIEWER_LEAF_TRACE") != nullptr;
    if (trace) std::fprintf(stderr, "dbg leafn now=%lld updates=%u state=%08x eye=%.4f,%.4f,%.4f\n",
            static_cast<long long>(leafFrame.nowMs), leafFrame.updates, vehicleParticle_.randomState,
            leafFrame.position.x, leafFrame.position.y, leafFrame.position.z);
}

void Renderer::AppendFallingLeafVertices(std::vector<std::vector<VehicleParticleVertex>> &batches) const {
    if (!scene_) return;
    for (std::size_t setIndex = 0; setIndex < vehicleParticle_.fallingLeaves.size() &&
                                   setIndex < scene_->leaves.size(); ++setIndex) {
        const std::uint32_t material = scene_->leaves[setIndex].materialIndex;
        if (material >= batches.size()) continue;
        const auto &quads = vehicleParticle_.fallingLeaves[setIndex].vertices;
        for (std::size_t q = 0; q + 3 < quads.size(); q += 4) {
            for (const std::size_t corner : {0u, 1u, 2u, 2u, 1u, 3u}) {
                const auto &v = quads[q + corner];
                batches[material].push_back({v.position, v.uv, v.color, v.normal});
            }
        }
    }
}

}  // namespace foreverviewer
