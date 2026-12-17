#include "app/viewer/crowd/crowd_mesh.h"

#include <meshoptimizer.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <memory>
#include <unordered_map>

namespace foreverviewer {

namespace {

// The surface of a set of triangles, binned in a grid, for the distance of
// points to it.
class SurfaceIndex {
public:
    SurfaceIndex(const std::vector<float> &vertices, const std::vector<std::array<std::uint32_t, 3>> &triangles)
        : vertices_(vertices), triangles_(triangles) {
        for (std::uint32_t index = 0u; index < triangles.size(); ++index) {
            glm::vec3 low(std::numeric_limits<float>::max()), high(std::numeric_limits<float>::lowest());
            for (const std::uint32_t corner : triangles[index]) {
                low = glm::min(low, Point(corner));
                high = glm::max(high, Point(corner));
            }
            const glm::ivec3 first(glm::floor(low / Cell)), last(glm::floor(high / Cell));
            for (int x = first.x; x <= last.x; ++x)
                for (int y = first.y; y <= last.y; ++y)
                    for (int z = first.z; z <= last.z; ++z) grid_[Key(x, y, z)].push_back(index);
        }
    }
    // The largest distance of a vertex of `others` to this surface.
    float Deviation(const std::vector<std::array<std::uint32_t, 3>> &others) const {
        std::vector<char> done(vertices_.size() / 8u, 0);
        float worst = 0.0f;
        for (const auto &triangle : others)
            for (const std::uint32_t corner : triangle) {
                if (done[corner]) continue;
                done[corner] = 1;
                worst = std::max(worst, Distance(Point(corner)));
            }
        return worst;
    }

private:
    static constexpr float Cell = 0.05f;
    static std::uint64_t Key(int x, int y, int z) {
        return (static_cast<std::uint64_t>(x + 1048576) << 42) ^ (static_cast<std::uint64_t>(y + 1048576) << 21) ^
                static_cast<std::uint64_t>(z + 1048576);
    }
    glm::vec3 Point(std::uint32_t vertex) const {
        return glm::vec3(vertices_[vertex * 8u], vertices_[vertex * 8u + 1u], vertices_[vertex * 8u + 2u]);
    }
    // Closest point on a triangle (Ericson, Real-Time Collision Detection 5.1.5).
    static glm::vec3 Closest(const glm::vec3 &p, const glm::vec3 &a, const glm::vec3 &b, const glm::vec3 &c) {
        const glm::vec3 ab = b - a, ac = c - a, ap = p - a;
        const float d1 = glm::dot(ab, ap), d2 = glm::dot(ac, ap);
        if (d1 <= 0.0f && d2 <= 0.0f) return a;
        const glm::vec3 bp = p - b;
        const float d3 = glm::dot(ab, bp), d4 = glm::dot(ac, bp);
        if (d3 >= 0.0f && d4 <= d3) return b;
        const float vc = d1 * d4 - d3 * d2;
        if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f) return a + ab * (d1 / (d1 - d3));
        const glm::vec3 cp = p - c;
        const float d5 = glm::dot(ab, cp), d6 = glm::dot(ac, cp);
        if (d6 >= 0.0f && d5 <= d6) return c;
        const float vb = d5 * d2 - d1 * d6;
        if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f) return a + ac * (d2 / (d2 - d6));
        const float va = d3 * d6 - d5 * d4;
        if (va <= 0.0f && (d4 - d3) >= 0.0f && (d5 - d6) >= 0.0f) return b + (c - b) * ((d4 - d3) / ((d4 - d3) + (d5 - d6)));
        const float denominator = 1.0f / (va + vb + vc);
        return a + ab * (vb * denominator) + ac * (vc * denominator);
    }
    float Distance(const glm::vec3 &p) const {
        const glm::ivec3 at(glm::floor(p / Cell));
        float best = std::numeric_limits<float>::max();
        for (int radius = 0; radius <= 64; radius = radius == 0 ? 1 : radius * 2) {
            for (int x = -radius; x <= radius; ++x)
                for (int y = -radius; y <= radius; ++y)
                    for (int z = -radius; z <= radius; ++z) {
                        const auto found = grid_.find(Key(at.x + x, at.y + y, at.z + z));
                        if (found == grid_.end()) continue;
                        for (const std::uint32_t index : found->second) {
                            const auto &t = triangles_[index];
                            best = std::min(best, glm::length(p - Closest(p, Point(t[0]), Point(t[1]), Point(t[2]))));
                        }
                    }
            // Every triangle within `radius` cells has been seen.
            if (best <= static_cast<float>(radius) * Cell) break;
        }
        return best;
    }
    const std::vector<float> &vertices_;
    const std::vector<std::array<std::uint32_t, 3>> &triangles_;
    std::unordered_map<std::uint64_t, std::vector<std::uint32_t>> grid_;
};

// A cluster being made: consecutive triangles of one part while their
// vertices and count fit.
struct ClusterBuild {
    std::vector<std::uint32_t> vertices;   // all parts' vertex indices
    std::vector<std::uint32_t> triangles;  // corners in the cluster's vertices, 8 bits each
    std::uint32_t part = 0u, level = 0u;
    glm::vec3 low{std::numeric_limits<float>::max()}, high{std::numeric_limits<float>::lowest()};
};

}  // namespace

bool BuildCrowdMesh(const std::vector<CrowdPartSource> &sources, CrowdMesh *mesh, std::string *error) {
    *mesh = {};
    std::vector<float> vertices;
    mesh->parts.resize(sources.size());
    for (std::size_t p = 0u; p < sources.size(); ++p) {
        mesh->parts[p].firstVertex = static_cast<std::uint32_t>(vertices.size() / 8u);
        mesh->parts[p].vertexCount = static_cast<std::uint32_t>(sources[p].vertices.size() / 8u);
        mesh->parts[p].cullBack = sources[p].cullBack;
        mesh->parts[p].environment = sources[p].environment;
        mesh->parts[p].group = sources[p].group;
        vertices.insert(vertices.end(), sources[p].vertices.begin(), sources[p].vertices.end());
        for (const std::uint32_t index : sources[p].indices)
            if (index >= mesh->parts[p].vertexCount) {
                if (error) *error = "a part's triangle has a vertex it does not have";
                return false;
            }
    }
    if (vertices.empty()) {
        if (error) *error = "the car has no vertices";
        return false;
    }
    // Levels: [level][part] the part's triangles (its own vertex indices).
    std::vector<std::vector<std::vector<std::uint32_t>>> levels(1u);
    for (const auto &source : sources) levels[0].push_back(source.indices);
    const auto triangleCount = [](const std::vector<std::vector<std::uint32_t>> &lists) {
        std::uint64_t count = 0u;
        for (const auto &list : lists) count += list.size() / 3u;
        return count;
    };
    const auto allTriangles = [&](const std::vector<std::vector<std::uint32_t>> &lists) {
        std::vector<std::array<std::uint32_t, 3>> result;
        for (std::size_t p = 0u; p < lists.size(); ++p)
            for (std::size_t t = 0u; t + 2u < lists[p].size(); t += 3u)
                result.push_back({mesh->parts[p].firstVertex + lists[p][t], mesh->parts[p].firstVertex + lists[p][t + 1u],
                                  mesh->parts[p].firstVertex + lists[p][t + 2u]});
        return result;
    };
    std::vector<float> errors{0.0f};
    std::vector<std::uint64_t> counts{triangleCount(levels[0])};
    const auto finest = allTriangles(levels[0]);
    const SurfaceIndex finestSurface(vertices, finest);
    for (const float target : {0.0005f, 0.001f, 0.002f, 0.004f, 0.008f, 0.016f, 0.032f, 0.064f}) {
        if (levels.size() >= CrowdLevels) break;
        std::vector<std::vector<std::uint32_t>> lists;
        for (std::size_t p = 0u; p < sources.size(); ++p) {
            const std::uint32_t count = mesh->parts[p].vertexCount;
            std::vector<float> positions(count * 3u), attributes(count * 5u);
            for (std::uint32_t v = 0u; v < count; ++v) {
                const float *source = &sources[p].vertices[v * 8u];
                std::copy(source, source + 3, &positions[v * 3u]);
                std::copy(source + 3, source + 8, &attributes[v * 5u]);
            }
            const float weights[5] = {0.5f, 0.5f, 0.5f, 1.0f, 1.0f};
            const float scale = meshopt_simplifyScale(positions.data(), count, 12u);
            std::vector<std::uint32_t> simplified(sources[p].indices.size());
            float resultError = 0.0f;
            const std::size_t made = meshopt_simplifyWithAttributes(
                    simplified.data(), sources[p].indices.data(), sources[p].indices.size(), positions.data(), count, 12u,
                    attributes.data(), 20u, weights, 5u, nullptr, 0u, scale > 0.0f ? target / scale : 0.0f,
                    meshopt_SimplifyLockBorder, &resultError);
            simplified.resize(made);
            lists.push_back(std::move(simplified));
        }
        // (A level that barely lightens the car, or deviates no more than
        // the last, is left out.)
        const std::uint64_t count = triangleCount(lists);
        if (static_cast<double>(count) > 0.8 * static_cast<double>(counts.back())) continue;
        const auto levelTriangles = allTriangles(lists);
        const SurfaceIndex levelSurface(vertices, levelTriangles);
        const float deviation = std::max(finestSurface.Deviation(levelTriangles), levelSurface.Deviation(finest));
        if (deviation <= errors.back()) continue;
        levels.push_back(std::move(lists));
        errors.push_back(deviation);
        counts.push_back(count);
    }
    mesh->levels = static_cast<std::uint32_t>(levels.size());
    for (std::uint32_t level = 0u; level < mesh->levels; ++level) {
        mesh->levelError[level] = errors[level];
        mesh->levelTriangles[level] = counts[level];
    }
    // Clusters, level by level, part by part.
    std::vector<ClusterBuild> clusters;
    for (std::uint32_t level = 0u; level < mesh->levels; ++level)
        for (std::size_t p = 0u; p < sources.size(); ++p) {
            const auto &list = levels[level][p];
            ClusterBuild current;
            std::unordered_map<std::uint32_t, std::uint32_t> local;
            const auto close = [&] {
                if (!current.triangles.empty()) clusters.push_back(std::move(current));
                current = ClusterBuild{};
                local.clear();
            };
            for (std::size_t t = 0u; t + 2u < list.size(); t += 3u) {
                const std::uint32_t corners[3] = {mesh->parts[p].firstVertex + list[t], mesh->parts[p].firstVertex + list[t + 1u],
                                                  mesh->parts[p].firstVertex + list[t + 2u]};
                std::uint32_t added = 0u;
                for (const std::uint32_t corner : corners) added += local.count(corner) == 0u ? 1u : 0u;
                if (current.vertices.size() + added > CrowdClusterVertices ||
                    current.triangles.size() >= CrowdClusterTriangles)
                    close();
                current.part = static_cast<std::uint32_t>(p);
                current.level = level;
                std::uint32_t packed = 0u;
                for (int k = 0; k < 3; ++k) {
                    auto found = local.find(corners[k]);
                    if (found == local.end()) {
                        found = local.emplace(corners[k], static_cast<std::uint32_t>(current.vertices.size())).first;
                        current.vertices.push_back(corners[k]);
                        const glm::vec3 point(vertices[corners[k] * 8u], vertices[corners[k] * 8u + 1u],
                                              vertices[corners[k] * 8u + 2u]);
                        current.low = glm::min(current.low, point);
                        current.high = glm::max(current.high, point);
                    }
                    packed |= found->second << (8 * k);
                }
                current.triangles.push_back(packed);
            }
            close();
        }
    const std::uint32_t clusterCount = static_cast<std::uint32_t>(clusters.size());
    std::array<std::uint32_t, CrowdLevels> levelFirst{}, levelCount{};
    levelFirst.fill(clusterCount);
    for (std::uint32_t index = 0u; index < clusterCount; ++index) {
        levelFirst[clusters[index].level] = std::min(levelFirst[clusters[index].level], index);
        ++levelCount[clusters[index].level];
    }
    for (std::uint32_t level = 0u; level < CrowdLevels; ++level) {
        if (levelCount[level] == 0u) levelFirst[level] = 0u;
        mesh->levelSpan = std::max(mesh->levelSpan, levelCount[level]);
    }
    // Adjacency: clusters of a level whose vertices meet within a
    // millimetre (a grid of 1 mm cells, each point's cell and neighbours).
    std::vector<std::vector<std::uint32_t>> adjacent(clusterCount);
    for (std::uint32_t level = 0u; level < mesh->levels; ++level) {
        std::unordered_map<std::uint64_t, std::vector<std::uint32_t>> cells;
        const auto key = [](const glm::ivec3 &cell) {
            return (static_cast<std::uint64_t>(cell.x + 1048576) << 42) ^
                    (static_cast<std::uint64_t>(cell.y + 1048576) << 21) ^ static_cast<std::uint64_t>(cell.z + 1048576);
        };
        const auto cellOf = [&](std::uint32_t vertex) {
            return glm::ivec3(glm::floor(glm::vec3(vertices[vertex * 8u], vertices[vertex * 8u + 1u],
                                                   vertices[vertex * 8u + 2u]) / 0.001f));
        };
        for (std::uint32_t index = levelFirst[level]; index < levelFirst[level] + levelCount[level]; ++index)
            for (const std::uint32_t vertex : clusters[index].vertices) {
                auto &cell = cells[key(cellOf(vertex))];
                if (cell.empty() || cell.back() != index) cell.push_back(index);
            }
        for (std::uint32_t index = levelFirst[level]; index < levelFirst[level] + levelCount[level]; ++index) {
            auto &list = adjacent[index];
            for (const std::uint32_t vertex : clusters[index].vertices) {
                const glm::ivec3 at = cellOf(vertex);
                for (int x = -1; x <= 1; ++x)
                    for (int y = -1; y <= 1; ++y)
                        for (int z = -1; z <= 1; ++z) {
                            const auto found = cells.find(key(at + glm::ivec3(x, y, z)));
                            if (found == cells.end()) continue;
                            for (const std::uint32_t other : found->second)
                                if (other != index) list.push_back(other);
                        }
            }
            std::sort(list.begin(), list.end());
            list.erase(std::unique(list.begin(), list.end()), list.end());
        }
    }
    // Commands: each part's clusters (all levels) consecutive.
    std::vector<std::uint32_t> command(clusterCount);
    {
        std::uint32_t next = 0u;
        for (std::size_t p = 0u; p < sources.size(); ++p) {
            mesh->parts[p].firstCommand = next;
            for (std::uint32_t index = 0u; index < clusterCount; ++index)
                if (clusters[index].part == p) command[index] = next++;
            mesh->parts[p].commands = next - mesh->parts[p].firstCommand;
        }
    }
    // The words: vertices, clusters, levels, parts, then the lists.
    auto &words = mesh->words;
    words.resize(vertices.size());
    std::memcpy(words.data(), vertices.data(), vertices.size() * 4u);
    mesh->clusterWord = static_cast<std::uint32_t>(words.size());
    words.resize(words.size() + clusterCount * 16u, 0u);
    mesh->levelWord = static_cast<std::uint32_t>(words.size());
    words.resize(words.size() + CrowdLevels * 2u, 0u);
    mesh->partWord = static_cast<std::uint32_t>(words.size());
    words.resize(words.size() + sources.size() * 4u, 0u);
    glm::vec3 low(std::numeric_limits<float>::max()), high(std::numeric_limits<float>::lowest());
    for (std::uint32_t index = 0u; index < clusterCount; ++index) {
        const ClusterBuild &cluster = clusters[index];
        const std::uint32_t vertexList = static_cast<std::uint32_t>(words.size());
        words.insert(words.end(), cluster.vertices.begin(), cluster.vertices.end());
        const std::uint32_t triangleList = static_cast<std::uint32_t>(words.size());
        words.insert(words.end(), cluster.triangles.begin(), cluster.triangles.end());
        const std::uint32_t adjacencyList = static_cast<std::uint32_t>(words.size());
        words.insert(words.end(), adjacent[index].begin(), adjacent[index].end());
        const std::uint32_t firstIndex = static_cast<std::uint32_t>(mesh->drawIndices.size());
        const std::uint32_t partFirst = mesh->parts[cluster.part].firstVertex;
        for (const std::uint32_t packed : cluster.triangles)
            for (int k = 0; k < 3; ++k) mesh->drawIndices.push_back(cluster.vertices[(packed >> (8 * k)) & 0xffu] - partFirst);
        std::uint32_t *out = &words[mesh->clusterWord + index * 16u];
        out[0] = vertexList;
        out[1] = static_cast<std::uint32_t>(cluster.vertices.size());
        out[2] = triangleList;
        out[3] = static_cast<std::uint32_t>(cluster.triangles.size());
        out[4] = cluster.part;
        out[5] = cluster.level;
        out[6] = adjacencyList;
        out[7] = static_cast<std::uint32_t>(adjacent[index].size());
        const glm::vec3 center = (cluster.low + cluster.high) * 0.5f;
        // (A margin for the poses' rounding.)
        const glm::vec3 half = (cluster.high - cluster.low) * 0.5f + glm::vec3(0.01f);
        std::memcpy(&out[8], &center, 12u);
        std::memcpy(&out[11], &half, 12u);
        out[14] = firstIndex;
        out[15] = command[index];
        low = glm::min(low, cluster.low);
        high = glm::max(high, cluster.high);
    }
    for (std::uint32_t level = 0u; level < CrowdLevels; ++level) {
        words[mesh->levelWord + level * 2u] = levelFirst[level];
        words[mesh->levelWord + level * 2u + 1u] = levelCount[level];
    }
    for (std::size_t p = 0u; p < sources.size(); ++p) {
        words[mesh->partWord + p * 4u] = mesh->parts[p].firstVertex;
        words[mesh->partWord + p * 4u + 1u] = mesh->parts[p].firstCommand;
        words[mesh->partWord + p * 4u + 2u] = mesh->parts[p].commands;
        words[mesh->partWord + p * 4u + 3u] =
                (mesh->parts[p].cullBack ? 1u : 0u) | mesh->parts[p].environment << 1u | mesh->parts[p].group << 4u;
    }
    mesh->clusterCount = clusterCount;
    mesh->boxCenter = (low + high) * 0.5f;
    mesh->boxHalf = (high - low) * 0.5f + glm::vec3(0.05f);
    // The caster levels: the shading levels' (each part's clusters are
    // consecutive in a level), then coarser ones of each part simplified
    // from its finest by positions only, within growing deviations (each
    // part's from its own finest surface, measured as the shading levels').
    for (std::uint32_t level = 0u; level < mesh->levels; ++level) {
        CrowdMesh::CasterLevel caster;
        caster.error = errors[level];
        caster.triangles = counts[level];
        caster.ranges.assign(sources.size(), {0u, 0u});
        for (std::uint32_t index = levelFirst[level]; index < levelFirst[level] + levelCount[level]; ++index) {
            const std::uint32_t *out = &words[mesh->clusterWord + index * 16u];
            auto &range = caster.ranges[clusters[index].part];
            if (range[1] == 0u) range[0] = out[14];
            if (range[0] + range[1] != out[14]) {
                if (error) *error = "a part's clusters of a level are not consecutive";
                return false;
            }
            range[1] += out[3] * 3u;
        }
        mesh->casterLevels.push_back(std::move(caster));
    }
    // (Each part on its own: its vertices and finest triangles, its finest
    // surface; a list's deviation from it, both ways, none for no list.)
    struct PartSurface {
        std::vector<float> vertices;
        std::vector<std::array<std::uint32_t, 3>> finest;
        std::unique_ptr<SurfaceIndex> surface;
    };
    std::vector<PartSurface> partSurfaces(sources.size());
    const auto triples = [](const std::vector<std::uint32_t> &list) {
        std::vector<std::array<std::uint32_t, 3>> result;
        for (std::size_t t = 0u; t + 2u < list.size(); t += 3u) result.push_back({list[t], list[t + 1u], list[t + 2u]});
        return result;
    };
    for (std::size_t p = 0u; p < sources.size(); ++p) {
        partSurfaces[p].vertices = sources[p].vertices;
        partSurfaces[p].finest = triples(sources[p].indices);
        partSurfaces[p].surface = std::make_unique<SurfaceIndex>(partSurfaces[p].vertices, partSurfaces[p].finest);
    }
    const auto partDeviation = [&](std::size_t p, const std::vector<std::uint32_t> &list) {
        if (list.empty()) return sources[p].indices.empty() ? 0.0f : std::numeric_limits<float>::infinity();
        const auto triangles = triples(list);
        const SurfaceIndex surface(partSurfaces[p].vertices, triangles);
        return std::max(partSurfaces[p].surface->Deviation(triangles), surface.Deviation(partSurfaces[p].finest));
    };
    for (const float goal : {0.064f, 0.128f, 0.256f}) {
        // Per part, the fewest triangles of the simplifications (meshopt's,
        // else its sloppy one's) whose deviation is within the goal, over a
        // search of their targets.
        std::vector<std::vector<std::uint32_t>> lists;
        float deviation = 0.0f;
        for (std::size_t p = 0u; p < sources.size(); ++p) {
            const std::uint32_t count = mesh->parts[p].vertexCount;
            const float *positions = sources[p].vertices.data();
            const auto &indices = sources[p].indices;
            const float scale = meshopt_simplifyScale(positions, count, 32u);
            std::vector<std::uint32_t> best = indices;
            float bestDeviation = 0.0f;
            float low = 0.0f, high = 4.0f * goal;
            for (int step = 0; step < 6; ++step) {
                const float target = 0.5f * (low + high);
                std::vector<std::uint32_t> list(indices.size());
                list.resize(meshopt_simplify(list.data(), indices.data(), indices.size(), positions, count, 32u, 0u, target,
                                             meshopt_SimplifyErrorAbsolute, nullptr));
                float made = partDeviation(p, list);
                if (!(made <= goal)) {
                    list.assign(indices.size(), 0u);
                    list.resize(meshopt_simplifySloppy(list.data(), indices.data(), indices.size(), positions, count, 32u, 0u,
                                                       scale > 0.0f ? target / scale : 0.0f, nullptr));
                    made = partDeviation(p, list);
                }
                const bool within = made <= goal;
                if (within && list.size() < best.size()) {
                    best = std::move(list);
                    bestDeviation = made;
                }
                (within ? low : high) = target;
            }
            deviation = std::max(deviation, bestDeviation);
            lists.push_back(std::move(best));
        }
        const std::uint64_t count = triangleCount(lists);
        if (static_cast<double>(count) > 0.7 * static_cast<double>(mesh->casterLevels.back().triangles)) continue;
        // (Within each part's, the car's deviation; never below the last level's.)
        CrowdMesh::CasterLevel caster;
        caster.error = std::max(deviation, mesh->casterLevels.back().error);
        caster.triangles = count;
        caster.shading = false;
        for (std::size_t p = 0u; p < sources.size(); ++p) {
            caster.ranges.push_back({static_cast<std::uint32_t>(mesh->drawIndices.size()),
                                     static_cast<std::uint32_t>(lists[p].size())});
            mesh->drawIndices.insert(mesh->drawIndices.end(), lists[p].begin(), lists[p].end());
        }
        mesh->casterLevels.push_back(std::move(caster));
    }
    // The rays' car: the finest level's triangles in cluster order.
    mesh->positions.resize(vertices.size() / 8u * 3u);
    for (std::size_t v = 0u; v < vertices.size() / 8u; ++v)
        std::copy(&vertices[v * 8u], &vertices[v * 8u] + 3, &mesh->positions[v * 3u]);
    for (const bool culled : {true, false})
        for (std::uint8_t environment = 0u; environment < 3u; ++environment) {
            CrowdMesh::RayClass kind{culled, environment, static_cast<std::uint32_t>(mesh->rayTriangleClusters.size()), 0u};
            for (std::uint32_t index = levelFirst[0]; index < levelFirst[0] + levelCount[0]; ++index) {
                const CrowdMesh::Part &part = mesh->parts[clusters[index].part];
                if (part.cullBack != culled || part.environment != environment || part.group != 0u) continue;
                for (const std::uint32_t packed : clusters[index].triangles) {
                    for (int k = 0; k < 3; ++k) mesh->rayTriangles.push_back(clusters[index].vertices[(packed >> (8 * k)) & 0xffu]);
                    mesh->rayTriangleClusters.push_back(index - levelFirst[0]);
                }
            }
            kind.count = static_cast<std::uint32_t>(mesh->rayTriangleClusters.size()) - kind.first;
            if (kind.count != 0u) mesh->rayClasses.push_back(kind);
        }
    // Then per group of animated parts (that cull alike and draw in the
    // same environment) a class of its own: their triangles at rest (the
    // rays place them per car at its wheels: crowd_rays.cpp, which checks
    // that the parts of a class move alike).
    std::uint8_t groups = 0u;
    for (const CrowdMesh::Part &part : mesh->parts) groups = std::max(groups, part.group);
    for (std::uint8_t group = 1u; group <= groups; ++group)
        for (const bool culled : {true, false})
            for (std::uint8_t environment = 0u; environment < 3u; ++environment) {
                CrowdMesh::RayClass kind{culled, environment, static_cast<std::uint32_t>(mesh->rayTriangleClusters.size()), 0u};
                for (std::uint32_t index = levelFirst[0]; index < levelFirst[0] + levelCount[0]; ++index) {
                    const CrowdMesh::Part &part = mesh->parts[clusters[index].part];
                    if (part.group != group || part.cullBack != culled || part.environment != environment) continue;
                    if (kind.animatedPart < 0) kind.animatedPart = static_cast<std::int32_t>(clusters[index].part);
                    kind.parts.push_back(clusters[index].part);
                    for (const std::uint32_t packed : clusters[index].triangles) {
                        for (int k = 0; k < 3; ++k)
                            mesh->rayTriangles.push_back(clusters[index].vertices[(packed >> (8 * k)) & 0xffu]);
                        mesh->rayTriangleClusters.push_back(static_cast<std::uint32_t>(group - 1u) | 1u << 31u);
                    }
                }
                kind.count = static_cast<std::uint32_t>(mesh->rayTriangleClusters.size()) - kind.first;
                if (kind.count != 0u) mesh->rayClasses.push_back(kind);
            }
    return true;
}

}  // namespace foreverviewer
