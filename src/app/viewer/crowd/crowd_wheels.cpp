// A crowd's wheels (see crowd.h): the ghost car's wheel parts spin with the
// distance each car has rolled and its front wheels steer with its turning,
// both from its run's poses (the runs keep no wheel state): each car's
// rolled distance (its forward motion, summed over its samples) over each
// wheel's radius, and the steering the car's turning rate asks of its axles'
// distance at its speed (atan(base x turn / speed), within 30 degrees, the
// game's own wheel's default; none below 1 m/s). Its parts move as
// VehiclePartModel moves a target's (its suspension, pilot head and arms
// stay at rest). Animated parts hide nothing from the rays: each group's box
// (its parts' reach about their pivot, whatever their turn) stands in.

#include "app/viewer/crowd/crowd.h"
#include "app/viewer/crowd/crowd_runs.h"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>

namespace foreverviewer {

namespace sandbox = forevervalidator::experimental;

// Per part its animation and group (the parts in c.partInstances' order).
void Renderer::CrowdMakeWheels(std::vector<CrowdPartSource> &parts) {
    Crowd &c = *crowd_;
    c.animations.assign(parts.size(), {});
    c.groups.clear();
    c.wheelRadius = {};
    c.wheelBase = 0.0f;
    // (Without the wheels' motion every part is rigid, at rest.)
    if (!crowdOptions_.wheels) return;
    std::vector<std::pair<std::uint8_t, std::uint32_t>> keys;  // (kind, wheel) per group
    std::array<glm::vec3, 4> wheelCenters{};
    std::array<bool, 4> wheelFound{};
    for (std::size_t part = 0u; part < parts.size(); ++part) {
        const auto &instance = scene_->instances[c.partInstances[part]];
        const auto target = instance.vehicleVisualTarget;
        const bool wheel = target == sandbox::PhysicsSandboxVehicleVisualTarget::Wheel;
        const bool guard = target == sandbox::PhysicsSandboxVehicleVisualTarget::Guard;
        if ((!wheel && !guard) || instance.vehicleTargetAbsolute || instance.vehicleWheelIndex >= 4u) continue;
        // (A guard turns only with the front wheels' steering.)
        if (guard && (!instance.vehicleTargetFollowsSurfaceRotation || instance.vehicleWheelIndex >= 2u)) continue;
        Crowd::PartAnimation &animation = c.animations[part];
        animation.kind = wheel ? 1u : 2u;
        animation.wheel = instance.vehicleWheelIndex;
        animation.follows = instance.vehicleTargetFollowsSurfaceRotation;
        animation.parent = ToMatrix(instance.vehicleTargetParentRestTransform);
        animation.local = ToMatrix(instance.vehicleTargetLocalRestTransform);
        animation.inverseLocal = glm::inverse(animation.local);
        animation.inverseParent = glm::inverse(animation.parent);
        const std::pair<std::uint8_t, std::uint32_t> key{animation.kind, animation.wheel};
        auto found = std::find(keys.begin(), keys.end(), key);
        if (found == keys.end()) {
            if (keys.size() >= 15u) {
                c.animations[part] = {};
                continue;
            }
            keys.push_back(key);
            found = keys.end() - 1;
        }
        parts[part].group = static_cast<std::uint8_t>(found - keys.begin() + 1);
    }
    // Per group its pivot (its target's rest origin in the car's frame) and
    // reach; per wheel its centre and radius (about its axle: the target's
    // X axis).
    c.groups.assign(keys.size(), {});
    std::vector<bool> pivoted(keys.size(), false);
    for (std::size_t part = 0u; part < parts.size(); ++part) {
        if (parts[part].group == 0u) continue;
        const Crowd::PartAnimation &animation = c.animations[part];
        const glm::mat4 pivot = animation.parent * animation.local;
        const glm::vec3 center(pivot[3]);
        const glm::vec3 axle = glm::normalize(glm::vec3(pivot[0]));
        Crowd::GroupBox &box = c.groups[parts[part].group - 1u];
        if (!pivoted[parts[part].group - 1u]) {
            box.center = center;
            pivoted[parts[part].group - 1u] = true;
        }
        for (std::size_t v = 0u; v + 7u < parts[part].vertices.size(); v += 8u) {
            const glm::vec3 point(parts[part].vertices[v], parts[part].vertices[v + 1u], parts[part].vertices[v + 2u]);
            box.half = std::max(box.half, glm::length(point - box.center));
            if (animation.kind == 1u) {
                const glm::vec3 offset = point - center;
                c.wheelRadius[animation.wheel] =
                        std::max(c.wheelRadius[animation.wheel], glm::length(offset - axle * glm::dot(offset, axle)));
            }
        }
        if (animation.kind == 1u) {
            wheelCenters[animation.wheel] = center;
            wheelFound[animation.wheel] = true;
        }
    }
    // (A millimetre more: the boxes' corners and the draws round differently.)
    for (Crowd::GroupBox &box : c.groups) box.half += 0.001f;
    if (wheelFound[0] && wheelFound[1] && wheelFound[2] && wheelFound[3])
        c.wheelBase = std::abs(0.5f * (wheelCenters[0].z + wheelCenters[1].z) - 0.5f * (wheelCenters[2].z + wheelCenters[3].z));
}

// Each group's box as a ray class of its own (after the mesh is built).
void Renderer::CrowdWheelBoxes() {
    Crowd &c = *crowd_;
    if (c.groups.empty()) return;
    // (Experiment: the rays meet the animated parts themselves, placed per
    // car (crowd_rays.cpp); FOREVERVIEWER_CROWD_WHEEL_BOXES: the boxes.)
    if (std::getenv("FOREVERVIEWER_CROWD_WHEEL_BOXES") == nullptr) return;
    CrowdMesh &mesh = c.mesh;
    CrowdMesh::RayClass boxes;
    boxes.cullBack = false;
    boxes.boxes = true;
    boxes.first = static_cast<std::uint32_t>(mesh.rayTriangleClusters.size());
    constexpr std::uint32_t faces[12][3] = {{0, 2, 1}, {1, 2, 3}, {4, 5, 6}, {5, 7, 6}, {0, 1, 4}, {1, 5, 4},
                                            {2, 6, 3}, {3, 6, 7}, {0, 4, 2}, {2, 4, 6}, {1, 3, 5}, {3, 7, 5}};
    for (std::size_t group = 0u; group < c.groups.size(); ++group) {
        const Crowd::GroupBox &box = c.groups[group];
        const std::uint32_t first = static_cast<std::uint32_t>(mesh.positions.size() / 3u);
        for (std::uint32_t corner = 0u; corner < 8u; ++corner) {
            const glm::vec3 point = box.center + glm::vec3((corner & 1u) ? box.half : -box.half,
                                                           (corner & 2u) ? box.half : -box.half,
                                                           (corner & 4u) ? box.half : -box.half);
            mesh.positions.insert(mesh.positions.end(), {point.x, point.y, point.z});
        }
        for (const auto &face : faces) {
            for (const std::uint32_t corner : face) mesh.rayTriangles.push_back(first + corner);
            mesh.rayTriangleClusters.push_back(static_cast<std::uint32_t>(group) | 1u << 31u);
        }
    }
    boxes.count = static_cast<std::uint32_t>(mesh.rayTriangleClusters.size()) - boxes.first;
    mesh.rayClasses.push_back(boxes);
}

// Per run and sample the distance its car has rolled since its start: its
// forward motion (along the mean of its headings at both ends) summed over
// its samples; laid out as the samples are (the base run's, then per run its
// own from its first own sample, their first after the distances).
std::vector<std::uint32_t> Renderer::CrowdRolledDistances(std::uint32_t firstWord) {
    Crowd &c = *crowd_;
    const CrowdRuns &runs = c.runs;
    const auto sampleAt = [&](std::uint32_t run, std::uint32_t i) {
        const std::uint32_t first = runs.words[runs.tableWord + run * 2u];
        return i < first ? i * 4u : runs.words[runs.tableWord + run * 2u + 1u] + (i - first) * 4u;
    };
    const auto rolled = [&](std::uint32_t run, std::vector<float> *out) {
        out->assign(runs.samples, 0.0f);
        glm::vec3 lastPosition(0.0f), lastForward(0.0f);
        double distance = 0.0;
        for (std::uint32_t i = 0u; i < runs.samples; ++i) {
            glm::vec3 position;
            glm::quat rotation;
            CrowdRunsDecode(runs, &runs.words[sampleAt(run, i)], &position, &rotation);
            const glm::vec3 forward = rotation * glm::vec3(0.0f, 0.0f, 1.0f);
            if (i != 0u) {
                const glm::vec3 heading = lastForward + forward;
                const float length = glm::length(heading);
                if (length > 1.0e-6f) distance += glm::dot(position - lastPosition, heading / length);
            }
            (*out)[i] = static_cast<float>(distance);
            lastPosition = position;
            lastForward = forward;
        }
    };
    // (Words: the base run's distances, a table of each run's own's word,
    // then the runs' own.)
    std::vector<std::uint32_t> words(runs.samples + runs.runs, 0u);
    c.distanceWord = firstWord;
    c.distanceTableWord = firstWord + runs.samples;
    std::vector<float> distances;
    rolled(0u, &distances);
    std::memcpy(words.data(), distances.data(), runs.samples * sizeof(float));
    // (Runs a share per thread, laid after one another.)
    const std::uint32_t threads = std::max(1u, std::min(16u, std::thread::hardware_concurrency()));
    const std::uint32_t per = (runs.runs + threads - 1u) / threads;
    std::vector<std::vector<std::uint32_t>> shares(threads);
    {
        std::vector<std::thread> workers;
        for (std::uint32_t share = 0u; share < threads; ++share)
            workers.emplace_back([&, share] {
                std::vector<float> own;
                const std::uint32_t from = std::min(runs.runs, share * per), to = std::min(runs.runs, from + per);
                for (std::uint32_t run = from; run < to; ++run) {
                    const std::uint32_t first = runs.words[runs.tableWord + run * 2u];
                    if (first >= runs.samples) continue;
                    rolled(run, &own);
                    for (std::uint32_t i = first; i < runs.samples; ++i) {
                        std::uint32_t word = 0u;
                        std::memcpy(&word, &own[i], sizeof word);
                        shares[share].push_back(word);
                    }
                }
            });
        for (std::thread &worker : workers) worker.join();
    }
    for (std::uint32_t share = 0u; share < threads; ++share) {
        const std::uint32_t from = std::min(runs.runs, share * per), to = std::min(runs.runs, from + per);
        std::uint32_t at = static_cast<std::uint32_t>(words.size());
        for (std::uint32_t run = from; run < to; ++run) {
            const std::uint32_t first = runs.words[runs.tableWord + run * 2u];
            words[runs.samples + run] = firstWord + at;
            if (first < runs.samples) at += runs.samples - first;
        }
        words.insert(words.end(), shares[share].begin(), shares[share].end());
        shares[share] = {};
    }
    return words;
}

}  // namespace foreverviewer
