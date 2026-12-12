#include "app/viewer/renderer_internals.h"
#include "app/viewer/vehicle/vehicle_particle_types.h"
#include "app/viewer/vehicle_particle_random.h"
#include "app/viewer/vehicle_particle_sprite.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

// The falling leaves of a CSceneMobilLeaves (Rally's trees): its update
// (0x007da2b0), spawn (0x007d9760) and motion (0x007d9590). They draw from the
// same CRT random stream as the vehicle particles, right after their births.

namespace foreverviewer {

namespace sandbox = forevervalidator::experimental;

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

// The box the camera keeps a set's leaves in: a fixed 75 degree frustum's
// extents at the leaves' radius, from the eye to that distance, in the game's
// camera space (left, up, forward).
struct LeafBox {
    glm::vec3 right, up, forward, eye;
    float radius, halfX, halfY;
    LeafBox(const forevervalidator::experimental::PhysicsSandboxLeaves &model, float aspect, const glm::vec3 &cameraRight,
            const glm::vec3 &cameraUp, const glm::vec3 &cameraPosition)
        : right(cameraRight), up(cameraUp), forward(glm::cross(cameraRight, cameraUp)), eye(cameraPosition),
          radius(model.radius), halfX(0.0f), halfY(model.radius * static_cast<float>(std::tan(0.6544984579086304))) {
        halfX = halfY * aspect;
    }
    bool Contains(const std::array<float, 3> &point) const {
        const glm::vec3 offset = glm::vec3(point[0], point[1], point[2]) - eye;
        const glm::vec3 c(-glm::dot(offset, right), glm::dot(offset, up), glm::dot(offset, forward));
        return std::abs(c.x) <= halfX && std::abs(c.y) <= halfY && std::abs(c.z - radius * 0.5f) <= radius * 0.5f;
    }
};

// A leaf's quad at `nowMs` (0x007d9590 and the update's corners): a swing
// around its fall, two spins, faded out beyond half the radius from the eye.
template <typename Vertex, typename Leaf>
void AppendLeafQuad(std::vector<Vertex> &vertices, const forevervalidator::experimental::PhysicsSandboxLeaves &model,
                    const Leaf &leaf, std::int64_t nowMs, const glm::vec3 &cameraPosition) {
    const std::int64_t lifetime = static_cast<std::int64_t>(model.lifetimeMs);
    const float age = static_cast<float>(static_cast<double>(lifetime - leaf.deathMs + nowMs) *
                                         0.0010000000474974513);
    const float swingZ = static_cast<float>(std::sin(static_cast<double>(age * leaf.swingRadius))) * leaf.swingRadius;
    const float swingX = static_cast<float>(std::cos(static_cast<double>(leaf.swingFrequency * age))) * leaf.swingRadius;
    const glm::vec3 position(swingX + leaf.base[0], -age * leaf.fallSpeed + leaf.base[1], swingZ + leaf.base[2]);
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
    const float radius = model.radius;
    const glm::vec3 toEye = position - cameraPosition;
    const float distance = toEye.z * toEye.z + toEye.y * toEye.y + toEye.x * toEye.x;
    const float fadeStart = 0.5f * radius * radius;
    if (fadeStart < distance) alpha = ((radius * radius - distance) / fadeStart) * alpha;
    const glm::vec4 color(1.0f, 1.0f, 1.0f, alpha);
    const glm::vec3 normal = -axis2;
    vertices.push_back({position + x - y, {0.0f, 0.0f}, color, normal});
    vertices.push_back({position - x - y + bend, {1.0f, 0.0f}, color, normal});
    vertices.push_back({position + x + y + bend, {0.0f, 1.0f}, color, normal});
    vertices.push_back({position - x + y, {1.0f, 1.0f}, color, normal});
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
    for (std::size_t setIndex = 0; setIndex < sets.size(); ++setIndex) {
        const auto &model = scene_->leaves[setIndex];
        auto &set = sets[setIndex];
        const LeafBox box(model, vehicleParticle_.viewAspect, cameraRight, cameraUp, cameraPosition);
        set.visibleEmitters.clear();
        for (std::uint32_t i = 0; i < model.emitters.size(); ++i) {
            const auto &position = model.emitters[i].position;
            if (box.Contains({position.x, position.y, position.z})) set.visibleEmitters.push_back(i);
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
        for (auto &leaf : set.leaves) {
            if (leaf.deathMs < nowMs || !box.Contains(leaf.base)) {
                if (leaf.emitter >= 0 && static_cast<std::size_t>(leaf.emitter) < set.emitterCounts.size()) {
                    auto &count = set.emitterCounts[static_cast<std::size_t>(leaf.emitter)];
                    if (count != 0u) --count;
                    leaf.emitter = -1;
                }
                if (!spawn(leaf)) continue;
            }
            AppendLeafQuad(set.vertices, model, leaf, nowMs, cameraPosition);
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

bool Renderer::FallingLeavesDrawn() const {
    return std::any_of(vehicleParticle_.fallingLeaves.begin(), vehicleParticle_.fallingLeaves.end(),
                       [](const auto &set) { return !set.vertices.empty(); });
}

// The quads a scene render draws: those of the frame's last update, or for a
// water capture (drawn before the frame's births and updates) the leaves as
// those updates find them, at the frame's clock and from its camera (the
// game's capture draws the set its own update leaves, the leaves this frame
// respawns aside).
void Renderer::DrawFallingLeaves(const sandbox::PhysicsSandboxStateView &state, const float *viewProjection,
                                 const float *cameraRight, const float *cameraUp, const float *cameraPosition,
                                 bool fixedFog, const float *fogColor, const std::array<float, 4> *clipPlane,
                                 const FallingLeafCapture *capture) {
    if (!scene_ || scene_->leaves.empty()) return;
    static thread_local std::vector<std::vector<VehicleParticleVertex>> batches;
    static thread_local std::vector<VehicleParticleTextureAddress> textureAddresses;
    static thread_local std::vector<VehicleParticleState::FallingLeaves::Vertex> captured;
    batches.resize(scene_->materials.size() + 1u);
    for (auto &batch : batches) batch.clear();
    textureAddresses.assign(batches.size(), {});
    bool any = false;
    for (std::size_t setIndex = 0; setIndex < vehicleParticle_.fallingLeaves.size() &&
                                   setIndex < scene_->leaves.size(); ++setIndex) {
        const auto &model = scene_->leaves[setIndex];
        const auto &set = vehicleParticle_.fallingLeaves[setIndex];
        const std::vector<VehicleParticleState::FallingLeaves::Vertex> *quads = &set.vertices;
        if (capture != nullptr) {
            captured.clear();
            const LeafBox box(model, vehicleParticle_.viewAspect, capture->right, capture->up, capture->position);
            const bool anyEmitter = std::any_of(model.emitters.begin(), model.emitters.end(), [&](const auto &emitter) {
                return box.Contains({emitter.position.x, emitter.position.y, emitter.position.z});
            });
            if (anyEmitter)
                for (const auto &leaf : set.leaves)
                    if (!(leaf.deathMs < capture->nowMs) && box.Contains(leaf.base))
                        AppendLeafQuad(captured, model, leaf, capture->nowMs, capture->position);
            quads = &captured;
        }
        if (model.materialIndex >= scene_->materials.size()) continue;
        auto &batch = batches[model.materialIndex];
        for (std::size_t q = 0; q + 3 < quads->size(); q += 4)
            for (const std::size_t corner : {0u, 1u, 2u, 2u, 1u, 3u}) {
                const auto &v = (*quads)[q + corner];
                batch.push_back({v.position, v.uv, v.color, v.normal});
            }
        any = any || !batch.empty();
    }
    if (!any) return;
    DrawVehicleParticleBatches(state, viewProjection, cameraRight, cameraUp, cameraPosition, fixedFog, fogColor, batches,
                               textureAddresses, false, clipPlane);
}

}  // namespace foreverviewer
