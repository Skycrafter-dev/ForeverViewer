#include "app/viewer/crowd/crowd.h"

#include "app/viewer/crowd/crowd_kernels.h"
#include "app/viewer/crowd/crowd_mesh_cache.h"
#include "app/viewer/crowd/crowd_caster_filter.h"
#include "app/vk/program_cache.h"
#include "app/viewer/renderer_internals.h"
#include "app/viewer/renderer_mesh.h"
#include "app/viewer/renderer_shared.h"
#include "app/viewer/renderer_texture.h"

#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <limits>
#include <map>
#include <string>

namespace foreverviewer {

namespace crowd {

void Barrier(VkCommandBuffer commands, VkPipelineStageFlags from, VkAccessFlags fromAccess, VkPipelineStageFlags to,
             VkAccessFlags toAccess) {
    VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    barrier.srcAccessMask = fromAccess;
    barrier.dstAccessMask = toAccess;
    vkCmdPipelineBarrier(commands, from, to, 0u, 1u, &barrier, 0u, nullptr, 0u, nullptr);
}

std::unique_ptr<vk::Program> BuildKernel(vk::Gpu &gpu, const char *name, const char *body, const char *defines) {
    std::string common = crowd_kernels::Common;
    const std::size_t line = common.find('\n') + 1u;
    common.insert(line, defines);
    vk::ProgramSources sources;
    sources.name = name;
    sources.compute = common + body;
    std::string error;
    auto program = vk::Program::Build(gpu.GetDevice(), sources, &error);
    if (!program) std::fprintf(stderr, "crowd: %s: %s\n", name, error.c_str());
    return program;
}

}  // namespace crowd

namespace {

using namespace crowd;

}  // namespace


struct Renderer::CrowdCarMade {
    std::uint64_t shape = 0u;
    std::vector<std::uint32_t> partInstances;
    CrowdMesh mesh;
};

void Renderer::SetCrowd(CrowdRuns runs, std::vector<std::uint32_t> cars, std::vector<std::vector<std::uint8_t>> skins) {
    CrowdRelease();
    crowd_.reset();
    if (cars.empty()) return;
    std::string error;
    if (!CrowdRunsValid(runs, &error) || cars.size() % 4u != 0u || cars.size() / 4u > 0xffffffu) {
        std::fprintf(stderr, "crowd: not drawn: %s\n", error.empty() ? "malformed cars" : error.c_str());
        return;
    }
    for (std::size_t car = 0u; car < cars.size(); car += 4u) {
        if (cars[car] >= runs.runs) {
            std::fprintf(stderr, "crowd: not drawn: car %zu follows run %u of %u\n", car / 4u, cars[car], runs.runs);
            return;
        }
        if (cars[car + 2u] > skins.size() || cars[car + 2u] > 0xffffffu) {
            std::fprintf(stderr, "crowd: not drawn: car %zu has skin %u of %zu\n", car / 4u, cars[car + 2u], skins.size());
            return;
        }
    }
    crowd_ = std::make_shared<Crowd>();
    crowd_->runs = std::move(runs);
    crowd_->uploadCars = std::move(cars);
    crowd_->skinImages = std::move(skins);
    crowd_->carCount = static_cast<std::uint32_t>(crowd_->uploadCars.size() / 4u);
    crowd_->pending = true;
}

bool Renderer::MoveCrowd(CrowdRuns runs, const std::vector<float> &rolled) {
    if (!crowd_ || runs.runs != crowd_->runs.runs || runs.samples != 1u || rolled.size() != runs.runs) return false;
    Crowd &c = *crowd_;
    std::string error;
    if (!CrowdRunsValid(runs, &error)) return false;
    c.runs = std::move(runs);
    // Not made yet: the runs are taken when it is.
    if (c.pending || c.samples == 0u) return true;
    // (The runs' words, then their rolled distances: the host's, as the
    // runs hold one sample each.)
    std::vector<std::uint32_t> samples = c.runs.words;
    const std::uint32_t first = static_cast<std::uint32_t>(samples.size());
    std::vector<std::uint32_t> distances = CrowdRolledDistances(first);
    const auto put = [&](std::size_t word, float value) {
        if (word < distances.size()) std::memcpy(&distances[word], &value, 4u);
    };
    put(0u, rolled[0]);
    for (std::uint32_t run = 0u; run < c.runs.runs; ++run) {
        const std::uint32_t own = c.runs.words[c.runs.tableWord + run * 2u];
        if (own >= c.runs.samples) continue;
        const std::uint32_t at = distances[c.runs.samples + run];
        if (at >= first) put(at - first, rolled[run]);
    }
    samples.insert(samples.end(), distances.begin(), distances.end());
    const VkDeviceSize bytes = samples.size() * 4u;
    if (gpu_->Buf(c.samples).buffer.Size() < bytes) gpu_->ResizeBuffer(c.samples, bytes, samples.data());
    else gpu_->UpdateBuffer(c.samples, 0u, samples.data(), bytes);
    return true;
}

std::vector<vk::TextureId> Renderer::CrowdSkinTextures() const {
    return crowd_ ? crowd_->skins : std::vector<vk::TextureId>{};
}

// The GPU's objects (the runs and cars kept: they are made again when
// needed).
void Renderer::CrowdRelease() {
    if (!crowd_) return;
    Crowd &c = *crowd_;
    CrowdRaysRelease();
    CrowdRasterRelease();
    CrowdLightRelease();
    CrowdHemiRelease();
    c.kernels.reset();
    if (gpu_ != nullptr) {
        for (const vk::BufferId buffer : {c.samples, c.cars, c.work, c.bits, c.table, c.meshWords, c.shade, c.drawIndices,
                                          c.values})
            if (buffer != 0u) gpu_->DestroyBuffer(buffer);
        for (const vk::BufferId buffer : c.readback)
            if (buffer != 0u) gpu_->DestroyBuffer(buffer);
    }
    if (gpu_ != nullptr && c.casters != 0u) gpu_->DestroyBuffer(c.casters);
    for (vk::BufferId *buffer : {&c.casterRanges, &c.sliceCounts, &c.glassRangeCounts, &c.casterDeferred, &c.casterLightBits,
                                 &c.casterModeCounts, &c.casterSamples}) {
        if (gpu_ != nullptr && *buffer != 0u) gpu_->DestroyBuffer(*buffer);
        *buffer = 0u;
    }
    c.samples = c.cars = c.work = c.bits = c.table = c.meshWords = c.shade = c.drawIndices = c.values = c.casters = 0u;
    c.valueStrides = {};
    c.valuesRetryAt = 0u;
    c.valuesSaid = false;
    c.casterPartsMade = false;
    c.casterParts.clear();
    if (gpu_ != nullptr && c.glassWords != 0u) gpu_->DestroyBuffer(c.glassWords);
    c.glassWords = 0u;
    c.glass.clear();
    c.glassDraws.clear();
    c.glassListed = false;
    if (gpu_ != nullptr && c.localLights.words != 0u) gpu_->DestroyBuffer(c.localLights.words);
    c.localLights = {};
    if (gpu_ != nullptr && c.flareWords != 0u) gpu_->DestroyBuffer(c.flareWords);
    c.flareWords = 0u;
    c.flareEntries = 0u;
    c.flareFrames = 0u;
    c.flareQuery.reset();
    c.flarePaint.reset();
    c.flarePainted = false;
    c.casterPrograms = {};
    c.casterSampleProgram.reset();
    c.casterGame = {};
    c.casterFailed = false;
    if (gpu_ != nullptr)
        for (const vk::TextureId skin : c.skins)
            if (skin != 0u) gpu_->DestroyTexture(skin);
    c.skins.clear();
    c.readback = {};
    c.mesh = {};
    c.partInstances.clear();
    c.partRests.clear();
    c.captured.clear();
    c.programs.clear();
    c.failed = false;
    c.culled = false;
    c.pending = c.carCount != 0u;
}

// The car: the ghost car's visual as it draws (the vehicle quality's), its
// opaque parts in car space (the visual's own transform applied).
bool Renderer::CrowdMakeCar() {
    Crowd &c = *crowd_;
    const auto ghostPart = [&](const forevervalidator::experimental::PhysicsSandboxRenderInstance &instance) {
        return instance.dynamicVehicle && instance.dynamicVehicleIndex == 1u && instance.visible &&
                instance.vehicleEnvironment <= 2u && instance.meshIndex < scene_->meshes.size() &&
                instance.materialIndex < scene_->materials.size();
    };
    const std::uint32_t visual = vehicle_.activeVehicleVisualIndex;
    if (std::none_of(scene_->instances.begin(), scene_->instances.end(), [&](const auto &instance) {
            return ghostPart(instance) && instance.lodLevel == visual;
        })) {
        std::fprintf(stderr, "crowd: not drawn: the scene has no ghost car\n");
        return false;
    }
    std::vector<CrowdPartSource> parts;
    std::vector<std::uint32_t> glassInstances;
    for (std::size_t index = 0u; index < scene_->instances.size(); ++index) {
        const auto &instance = scene_->instances[index];
        if (!ghostPart(instance) || instance.lodLevel != visual) continue;
        const auto &mesh = scene_->meshes[instance.meshIndex];
        if (mesh.indices.size() < 3u || mesh.vertices.empty()) continue;
        if (instance.meshIndex < geometry_.meshes.size() && geometry_.meshes[instance.meshIndex].sprite) continue;
        if (scene_->materials[instance.materialIndex].transparent) {
            glassInstances.push_back(static_cast<std::uint32_t>(index));
            continue;
        }
        CrowdPartSource part;
        const glm::mat4 rest = ToMatrix(instance.worldTransform);
        const glm::mat3 turn(rest);
        for (const auto &vertex : mesh.vertices) {
            const glm::vec3 p = glm::vec3(rest * glm::vec4(vertex.position.x, vertex.position.y, vertex.position.z, 1.0f));
            glm::vec3 n = turn * glm::vec3(vertex.normal.x, vertex.normal.y, vertex.normal.z);
            if (glm::length(n) > 0.0f) n = glm::normalize(n);
            part.vertices.insert(part.vertices.end(), {p.x, p.y, p.z, n.x, n.y, n.z, vertex.uv0.x, vertex.uv0.y});
        }
        const std::uint32_t count = static_cast<std::uint32_t>(mesh.vertices.size());
        for (std::size_t t = 0u; t + 2u < mesh.indices.size(); t += 3u) {
            if (mesh.indices[t] >= count || mesh.indices[t + 1u] >= count || mesh.indices[t + 2u] >= count) continue;
            part.indices.insert(part.indices.end(), {mesh.indices[t], mesh.indices[t + 1u], mesh.indices[t + 2u]});
        }
        // (As DrawInstance sets it for the part's draws; each frame's
        // captures check it, see CrowdCaptureParts.)
        part.cullBack = !(instance.materialIndex < materials_.doubleSided.size() && materials_.doubleSided[instance.materialIndex]);
        part.environment = instance.vehicleEnvironment;
        parts.push_back(std::move(part));
        c.partInstances.push_back(static_cast<std::uint32_t>(index));
        c.partRests.push_back(rest);
    }
    CrowdMakeWheels(parts);
    const auto start = std::chrono::steady_clock::now();
    std::string error;
    const std::uint64_t shape = crowd::CrowdMeshShape(parts);
    // (Made before: in this run, or kept in the program cache from an earlier one.)
    vk::ProgramKeyHasher keyHasher;
    keyHasher.Text("crowd-car");
    keyHasher.Bytes(&crowd::CrowdMeshCacheVersion, sizeof crowd::CrowdMeshCacheVersion);
    keyHasher.Bytes(&shape, sizeof shape);
    keyHasher.Bytes(c.partInstances.data(), c.partInstances.size() * sizeof(c.partInstances[0]));
    const vk::ProgramKey key = keyHasher.Value();
    if (crowdCarMade_ && crowdCarMade_->shape == shape && crowdCarMade_->partInstances == c.partInstances) {
        c.mesh = crowdCarMade_->mesh;  // the same car: made already
    } else if (const auto kept = vk::program_cache::Find(key); kept && crowd::LoadCrowdMesh(*kept, c.mesh)) {
        std::fprintf(stderr, "crowd: car mesh cache hit\n");
        crowdCarMade_ = std::make_shared<CrowdCarMade>(CrowdCarMade{shape, c.partInstances, c.mesh});
    } else if (!BuildCrowdMesh(parts, &c.mesh, &error)) {
        std::fprintf(stderr, "crowd: not drawn: %s\n", error.c_str());
        return false;
    } else {
        crowdCarMade_ = std::make_shared<CrowdCarMade>(CrowdCarMade{shape, c.partInstances, c.mesh});
        vk::program_cache::Store(key, crowd::SaveCrowdMesh(c.mesh));
    }
    if (parts.size() > 64u) {
        std::fprintf(stderr, "crowd: not drawn: the car has %zu parts (crowds draw cars of 64 at most)\n", parts.size());
        return false;
    }
    std::fprintf(stderr, "crowd: car of %zu parts made in %.1f s:", parts.size(),
                 std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count());
    for (std::uint32_t level = 0u; level < c.mesh.levels; ++level)
        std::fprintf(stderr, " level %u %llu triangles (%.1f mm)", level,
                     static_cast<unsigned long long>(c.mesh.levelTriangles[level]), c.mesh.levelError[level] * 1000.0f);
    std::fprintf(stderr, "; %u clusters; as a caster also", c.mesh.clusterCount);
    for (const CrowdMesh::CasterLevel &level : c.mesh.casterLevels)
        if (!level.shading)
            std::fprintf(stderr, " %llu triangles (%.1f mm)", static_cast<unsigned long long>(level.triangles), level.error * 1000.0f);
    std::fprintf(stderr, "\n");
    // (The parts draw their own vertices: no offset, as the ghost car's.)
    for (std::size_t part = 0u; part < c.mesh.parts.size(); ++part) c.mesh.words[c.mesh.partWord + part * 4u] = 0u;
    // The glass: its parts' triangles after the others' (as the meshes
    // hold them), its centre as the queue keys a provider's (the mesh's
    // bounds' centre), the car's box widened to hold it.
    c.glass.clear();
    if (glassInstances.size() > 8u) {
        std::fprintf(stderr, "crowd: the car's glass is not drawn: it has %zu parts (8 at most)\n", glassInstances.size());
        glassInstances.clear();
    }
    glm::vec3 low = c.mesh.boxCenter - c.mesh.boxHalf, high = c.mesh.boxCenter + c.mesh.boxHalf;
    for (const std::uint32_t index : glassInstances) {
        const auto &instance = scene_->instances[index];
        const auto &mesh = scene_->meshes[instance.meshIndex];
        Crowd::GlassPart part;
        part.instance = index;
        part.rest = ToMatrix(instance.worldTransform);
        part.environment = instance.vehicleEnvironment;
        const glm::vec3 meshCenter = mesh.boundsCenter
                ? glm::vec3(mesh.boundsCenter->x, mesh.boundsCenter->y, mesh.boundsCenter->z)
                : 0.5f * (glm::vec3(mesh.boundsMin.x, mesh.boundsMin.y, mesh.boundsMin.z) +
                          glm::vec3(mesh.boundsMax.x, mesh.boundsMax.y, mesh.boundsMax.z));
        part.center = glm::vec3(part.rest * glm::vec4(meshCenter, 1.0f));
        part.firstIndex = static_cast<std::uint32_t>(c.mesh.drawIndices.size());
        const std::uint32_t count = static_cast<std::uint32_t>(mesh.vertices.size());
        for (std::size_t t = 0u; t + 2u < mesh.indices.size(); t += 3u) {
            if (mesh.indices[t] >= count || mesh.indices[t + 1u] >= count || mesh.indices[t + 2u] >= count) continue;
            c.mesh.drawIndices.insert(c.mesh.drawIndices.end(), {mesh.indices[t], mesh.indices[t + 1u], mesh.indices[t + 2u]});
        }
        part.indexCount = static_cast<std::uint32_t>(c.mesh.drawIndices.size()) - part.firstIndex;
        glm::vec3 partLow(std::numeric_limits<float>::max()), partHigh(std::numeric_limits<float>::lowest());
        for (const auto &vertex : mesh.vertices) {
            const glm::vec3 p = glm::vec3(part.rest * glm::vec4(vertex.position.x, vertex.position.y, vertex.position.z, 1.0f));
            low = glm::min(low, p);
            high = glm::max(high, p);
            partLow = glm::min(partLow, p);
            partHigh = glm::max(partHigh, p);
        }
        part.boxCenter = 0.5f * (partLow + partHigh);
        part.boxHalf = 0.5f * (partHigh - partLow) + glm::vec3(0.01f);
        c.glass.push_back(part);
    }
    // (The groups: the parts' environments, in order.)
    c.glassGroups = 0u;
    for (std::uint8_t environment = 0u; environment < 3u; ++environment) {
        bool any = false;
        for (Crowd::GlassPart &part : c.glass)
            if (part.environment == environment) {
                part.group = c.glassGroups;
                any = true;
            }
        if (any) ++c.glassGroups;
    }
    c.mesh.boxCenter = 0.5f * (low + high);
    c.mesh.boxHalf = 0.5f * (high - low);
    CrowdWheelBoxes();
    // The map's underground probe (crowd_kernels.h's Underground), after
    // the car's words: its cells as UndergroundProbeQuery bins them (32 m
    // columns, the triangles in their order).
    c.probeWord = 0u;
    const auto &probe = scene_->undergroundProbe;
    if (!probe.zones.empty() && !probe.triangles.empty()) {
        const auto cellOf = [](float value) { return static_cast<std::int32_t>(std::floor(value / 32.0f)); };
        std::int32_t lowX = std::numeric_limits<std::int32_t>::max(), lowZ = lowX;
        std::int32_t highX = std::numeric_limits<std::int32_t>::min(), highZ = highX;
        for (const auto &triangle : probe.triangles) {
            lowX = std::min(lowX, cellOf(std::min({triangle.a.x, triangle.b.x, triangle.c.x})));
            highX = std::max(highX, cellOf(std::max({triangle.a.x, triangle.b.x, triangle.c.x})));
            lowZ = std::min(lowZ, cellOf(std::min({triangle.a.z, triangle.b.z, triangle.c.z})));
            highZ = std::max(highZ, cellOf(std::max({triangle.a.z, triangle.b.z, triangle.c.z})));
        }
        const std::uint32_t nx = static_cast<std::uint32_t>(highX - lowX + 1), nz = static_cast<std::uint32_t>(highZ - lowZ + 1);
        if (static_cast<std::uint64_t>(nx) * nz > (1u << 22)) {
            std::fprintf(stderr, "crowd: not drawn: the map's underground probe spans too many cells\n");
            return false;
        }
        std::vector<std::vector<std::uint32_t>> cells(static_cast<std::size_t>(nx) * nz);
        for (std::uint32_t index = 0u; index < probe.triangles.size(); ++index) {
            const auto &triangle = probe.triangles[index];
            for (std::int32_t x = cellOf(std::min({triangle.a.x, triangle.b.x, triangle.c.x}));
                 x <= cellOf(std::max({triangle.a.x, triangle.b.x, triangle.c.x})); ++x)
                for (std::int32_t z = cellOf(std::min({triangle.a.z, triangle.b.z, triangle.c.z}));
                     z <= cellOf(std::max({triangle.a.z, triangle.b.z, triangle.c.z})); ++z)
                    cells[static_cast<std::size_t>(z - lowZ) * nx + static_cast<std::size_t>(x - lowX)].push_back(index);
        }
        auto &words = c.mesh.words;
        const auto bitsOf = [](float value) {
            std::uint32_t word;
            std::memcpy(&word, &value, 4u);
            return word;
        };
        c.probeWord = static_cast<std::uint32_t>(words.size());
        words.resize(words.size() + 8u, 0u);
        words[c.probeWord] = static_cast<std::uint32_t>(lowX);
        words[c.probeWord + 1u] = static_cast<std::uint32_t>(lowZ);
        words[c.probeWord + 2u] = nx;
        words[c.probeWord + 3u] = nz;
        words[c.probeWord + 5u] = static_cast<std::uint32_t>(words.size());
        for (const auto &zone : probe.zones)
            words.insert(words.end(), {zone.transition ? 1u : 0u, bitsOf(zone.outside.x), bitsOf(zone.outside.y),
                                       bitsOf(zone.outside.z), bitsOf(zone.inside.x), bitsOf(zone.inside.y),
                                       bitsOf(zone.inside.z)});
        words[c.probeWord + 6u] = static_cast<std::uint32_t>(words.size());
        for (const auto &triangle : probe.triangles)
            words.insert(words.end(), {bitsOf(triangle.a.x), bitsOf(triangle.a.y), bitsOf(triangle.a.z), bitsOf(triangle.b.x),
                                       bitsOf(triangle.b.y), bitsOf(triangle.b.z), bitsOf(triangle.c.x), bitsOf(triangle.c.y),
                                       bitsOf(triangle.c.z), static_cast<std::uint32_t>(triangle.zone)});
        const std::uint32_t cellWord = static_cast<std::uint32_t>(words.size());
        words[c.probeWord + 7u] = cellWord;
        words.resize(words.size() + cells.size() * 2u, 0u);
        // (A cell of many triangles split in 16 x 16 columns of 2 m, each
        // the cell's triangles, in their order, whose box, widened far past
        // the test's rounding, reaches it: no other can hold the point. A
        // sliver, whose test may round true anywhere, in every column. Its
        // count's top bit marks it, its first word the columns' entries.)
        constexpr std::uint32_t Columns = 16u;
        constexpr float ColumnSize = 32.0f / Columns;
        for (std::size_t cell = 0u; cell < cells.size(); ++cell) {
            const std::vector<std::uint32_t> &list = cells[cell];
            if (list.size() <= 16u) {
                words[cellWord + cell * 2u] = static_cast<std::uint32_t>(words.size());
                words[cellWord + cell * 2u + 1u] = static_cast<std::uint32_t>(list.size());
                words.insert(words.end(), list.begin(), list.end());
                continue;
            }
            const float originX = static_cast<float>(lowX + static_cast<std::int32_t>(cell % nx)) * 32.0f;
            const float originZ = static_cast<float>(lowZ + static_cast<std::int32_t>(cell / nx)) * 32.0f;
            std::vector<std::vector<std::uint32_t>> columns(Columns * Columns);
            for (const std::uint32_t index : list) {
                const auto &t = probe.triangles[index];
                const float x0 = std::min({t.a.x, t.b.x, t.c.x}), x1 = std::max({t.a.x, t.b.x, t.c.x});
                const float z0 = std::min({t.a.z, t.b.z, t.c.z}), z1 = std::max({t.a.z, t.b.z, t.c.z});
                const double determinant = (static_cast<double>(t.b.x) - t.a.x) * (static_cast<double>(t.c.z) - t.a.z) -
                        (static_cast<double>(t.b.z) - t.a.z) * (static_cast<double>(t.c.x) - t.a.x);
                const bool sliver = !(std::abs(determinant) >= 0.01 * (static_cast<double>(x1) - x0) * (static_cast<double>(z1) - z0)) ||
                        !(x1 - x0 > 1.0e-3f) || !(z1 - z0 > 1.0e-3f);
                const float margin = 0.05f + 1.0e-4f * std::max({x1 - x0, z1 - z0, std::abs(x0), std::abs(x1), std::abs(z0), std::abs(z1)});
                const auto column = [&](float value, float origin) {
                    return std::clamp(static_cast<std::int32_t>(std::floor((value - origin) / ColumnSize)), 0,
                                      static_cast<std::int32_t>(Columns) - 1);
                };
                const std::int32_t fx0 = sliver ? 0 : column(x0 - margin, originX), fx1 = sliver ? Columns - 1 : column(x1 + margin, originX);
                const std::int32_t fz0 = sliver ? 0 : column(z0 - margin, originZ), fz1 = sliver ? Columns - 1 : column(z1 + margin, originZ);
                for (std::int32_t fz = fz0; fz <= fz1; ++fz)
                    for (std::int32_t fx = fx0; fx <= fx1; ++fx) columns[static_cast<std::size_t>(fz) * Columns + fx].push_back(index);
            }
            const std::uint32_t table = static_cast<std::uint32_t>(words.size());
            words[cellWord + cell * 2u] = table;
            words[cellWord + cell * 2u + 1u] = 0x80000000u;
            words.resize(words.size() + columns.size() * 2u, 0u);
            for (std::size_t column = 0u; column < columns.size(); ++column) {
                words[table + column * 2u] = static_cast<std::uint32_t>(words.size());
                words[table + column * 2u + 1u] = static_cast<std::uint32_t>(columns[column].size());
                words.insert(words.end(), columns[column].begin(), columns[column].end());
            }
        }
        if (words.size() > 0xffffffffull) return false;
    }
    return true;
}

// The buffers a frame's lists fill, at their present room.
void Renderer::CrowdMakeLists() {
    Crowd &c = *crowd_;
    if (!c.valueStrides.active.Fits(c.blockLimit, c.glassLimit, gpu_->GetDevice().Capabilities().maxStorageBufferRange))
        throw std::runtime_error("crowd: frames drawn incompletely: material blocks exceed the storage range");
    for (vk::BufferId *buffer : {&c.work, &c.shade, &c.values})
        if (*buffer != 0u) {
            gpu_->DestroyBuffer(*buffer);
            *buffer = 0u;
        }
    // Work: counters, listed cars, the raster's records of both phases.
    c.recordWord = crowd_kernels::ListedWord + c.carCount * crowd_kernels::ListedWords;
    // (Rays: per car its listed slot + 1, 0 not listed: the one ray
    // structure's camera rays find a car's slot so: crowd_rays.cpp.)
    c.carSlotWord = c.recordWord;
    // (Then each car's pose this frame, 8 words: Insert keeps them.)
    c.poseWord = static_cast<std::uint32_t>(c.recordWord + (c.rays ? static_cast<VkDeviceSize>(c.carCount) : 2ull * c.recordLimit * 4u));
    const VkDeviceSize workWords = c.poseWord + static_cast<VkDeviceSize>(c.carCount) * 8u;
    std::vector<std::uint32_t> zeros(static_cast<std::size_t>(workWords), 0u);
    c.work = gpu_->CreateBuffer(workWords * 4u, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT |
                                        VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                vk::MemoryUse::Device, zeros.data());
    // Draw lists: per cluster its count, list start and cursor, then the
    // commands (5 words each), then the lists, then the blocks' owners.
    c.listWord = 8u * c.mesh.clusterCount;
    c.ownerWord = c.listWord + c.listLimit;
    zeros.assign(static_cast<std::size_t>(c.ownerWord) + c.blockLimit, 0u);
    c.shade = gpu_->CreateBuffer(zeros.size() * 4u, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT,
                                 vk::MemoryUse::Device, zeros.data());
    // The blocks' values (BlockUnits registers each), the glass entries'
    // after the others'.
    c.values = gpu_->CreateBuffer(c.valueStrides.active.Bytes(c.blockLimit, c.glassLimit),
                                  VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    // The glass words (crowd_kernels.h's GlassList).
    if (c.glassWords != 0u) gpu_->DestroyBuffer(c.glassWords);
    c.glassWords = 0u;
    if (c.glassLimit != 0u) {
        const std::uint32_t tiles = (c.glassLimit + crowd_kernels::GlassTile - 1u) / crowd_kernels::GlassTile;
        c.glassEntryWord = crowd_kernels::GlassCountWord + tiles * 16u;
        c.glassSortWord = c.glassEntryWord + c.glassLimit * 3u;
        c.glassDrawWord = c.glassSortWord + c.glassLimit * 3u;
        c.glassOwnerWord = c.glassDrawWord + c.glassLimit * 5u * c.glassGroups;
        c.glassWords = gpu_->CreateBuffer((static_cast<VkDeviceSize>(c.glassOwnerWord) + c.glassLimit) * 4u,
                                          VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT |
                                                  VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                          vk::MemoryUse::Device, nullptr);
    }
}

void Renderer::SetCrowdOptions(const CrowdOptions &options) {
    const bool remake = options.wheels != crowdOptions_.wheels || options.rays != crowdOptions_.rays;
    crowdOptions_ = options;
    // (The wheels and the visibility are the car's and its buffers': made
    // again for the next frame.)
    if (remake && crowd_) CrowdRelease();
    if (!options.ownReflections) CrowdHemiRelease();
    if (!options.ownLightFromMap) CrowdLightRelease();
}

// The buffers and programs, once the crowd and the scene are in.
bool Renderer::CrowdPrepare() {
    if (!crowd_ || scene_ == nullptr || gpu_ == nullptr) return false;
    Crowd &c = *crowd_;
    // (Another scene: its car is made again.)
    if (c.scene != scene_.get()) {
        CrowdRelease();
        c.scene = scene_.get();
    }
    if (c.failed) return false;
    if (!c.pending) return c.work != 0u;
    c.pending = false;
    c.failed = true;
    if (!CrowdMakeCar()) return false;
    for (std::size_t skin = 0u; skin < c.skinImages.size(); ++skin) {
        c.skins.push_back(UploadSkinRows(c.skinImages[skin]));
        if (c.skins.back() == 0u) {
            std::fprintf(stderr, "crowd: not drawn: skin %zu's car image cannot be read\n", skin + 1u);
            return false;
        }
    }
    if (!c.skins.empty()) ApplyInstalledTextureFiltering();
    // Rays where the GPU has ray queries, the raster elsewhere: both exact.
    // (Not on a CPU device: lavapipe's ray queries fault in its compiled
    // traversal once the top level holds several cars.)
    c.rays = crowdOptions_.rays && gpu_->GetDevice().Capabilities().rayQuery && !gpu_->GetDevice().Software();
    c.listLimit = 1u << 20;
    c.blockLimit = 1u << 15;
    c.recordLimit = c.rays ? 0u : 1u << 20;
    c.glassLimit = static_cast<std::uint32_t>(std::min<std::uint64_t>(static_cast<std::uint64_t>(c.carCount) * c.glass.size(), 1u << 16));
    c.triangleLimit = c.rays ? 0u : 1u << 22;
    const auto words = [&](const std::vector<std::uint32_t> &data, VkBufferUsageFlags usage) {
        return gpu_->CreateBuffer(std::max<std::size_t>(data.size(), 1u) * 4u, usage, vk::MemoryUse::Device, data.data());
    };
    // (Every buffer a kernel reads whole within the device's storage range.)
    const std::uint64_t range = gpu_->GetDevice().Capabilities().maxStorageBufferRange;
    const auto fits = [&](std::uint64_t wordCount, const char *what) {
        if (wordCount * 4u <= range) return true;
        std::fprintf(stderr, "crowd: not drawn: its %s needs %llu MB, more than the device's storage buffers hold (%llu MB)\n",
                     what, static_cast<unsigned long long>(wordCount * 4u >> 20u), static_cast<unsigned long long>(range >> 20u));
        return false;
    };
    // (The runs and their rolled distances packed: crowd_runs.h's CrowdRunsCompact.)
    CrowdCompactRuns compact;
    {
        const auto started = std::chrono::steady_clock::now();
        const std::vector<std::uint32_t> distances = CrowdRolledDistances(0u);
        const std::uint32_t samples = c.runs.samples;
        compact = CrowdRunsCompact(c.runs, [&](std::uint32_t run, std::uint32_t i) {
            const std::uint32_t own = c.runs.words[c.runs.tableWord + run * 2u];
            return i < own ? distances[i] : distances[distances[samples + run] + (i - own)];
        });
        // (FOREVERVIEWER_CROWD_PACK_CHECK: every sample decoded and compared.)
        if (std::getenv("FOREVERVIEWER_CROWD_PACK_CHECK") != nullptr) {
            std::uint64_t wrong = 0u;
            for (std::uint32_t run = 0u; run < c.runs.runs; ++run) {
                const std::uint32_t own = c.runs.words[c.runs.tableWord + run * 2u];
                for (std::uint32_t i = 0u; i < samples; ++i) {
                    std::uint32_t got[4], rolledBits = 0u;
                    CrowdCompactSample(compact, samples, run, i, got, &rolledBits);
                    const std::uint32_t *want = &c.runs.words[i < own ? i * 4u : c.runs.words[c.runs.tableWord + run * 2u + 1u] + (i - own) * 4u];
                    const std::uint32_t wantRolled = i < own ? distances[i] : distances[distances[samples + run] + (i - own)];
                    if (std::memcmp(got, want, sizeof got) != 0 || rolledBits != wantRolled) ++wrong;
                }
            }
            std::fprintf(stderr, "crowd: runs packed: %llu samples decode wrong\n", static_cast<unsigned long long>(wrong));
        }
        std::fprintf(stderr, "crowd: runs packed: %llu MB (from %llu MB) in %.2f s\n",
                     static_cast<unsigned long long>(compact.words.size() * 4u >> 20u),
                     static_cast<unsigned long long>((c.runs.words.size() + distances.size()) * 4u >> 20u),
                     std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count());
    }
    if (!fits(compact.words.size(), "runs") || !fits(c.mesh.words.size(), "car") ||
        !fits(static_cast<std::uint64_t>(c.carCount) * 4u, "cars"))
        return false;
    c.runTableWord = compact.runTableWord;
    c.baseRolledWord = compact.baseRolledWord;
    c.samples = words(compact.words, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    compact = {};
    c.cars = words(c.uploadCars, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    // Per part its rest and animation followed by the caster triangles,
    // transposed in 64-triangle groups. Use the same part-local positions
    // as shadow.vert (not the rounded car-space positions used by the rays).
    VkPhysicalDeviceProperties properties{};
    if (c.rays) vkGetPhysicalDeviceProperties(gpu_->GetDevice().Physical(), &properties);
    if (c.rays && crowdOptions_.shadows && !crowdOptions_.shadowDepthFromRays && properties.limits.subPixelPrecisionBits >= 8u &&
        c.animations.size() == c.partInstances.size()) {
        auto &data = c.mesh.words;
        c.casterTransformWord = static_cast<std::uint32_t>(data.size());
        for (std::size_t p = 0; p < c.partInstances.size(); ++p) {
            const Crowd::PartAnimation &a = c.animations[p];
            data.insert(data.end(), {a.kind, a.wheel, a.follows ? 1u : 0u, 0u});
            const glm::mat4 *matrices[] = {&c.partRests[p], &a.parent, &a.local, &a.inverseLocal, &a.inverseParent};
            for (const auto *matrix : matrices) {
                const auto off = data.size();
                data.resize(off + 16u);
                std::memcpy(&data[off], glm::value_ptr(*matrix), 64u);
            }
        }
        // The metadata occupies one 128-byte row, then the nine streams
        // each start on their own row. IDs: 14 bits of slot, 18 of triangle.
        data.resize((data.size() + 31u) & ~std::size_t(31u));
        const auto append = [&](std::uint32_t p, std::uint32_t first, std::uint32_t n) {
            const auto &mesh = scene_->meshes[scene_->instances[c.partInstances[p]].meshIndex];
            const auto off = data.size();
            data.resize(off + 32u + 9u * 64u);
            data[off] = p;
            data[off + 1u] = n;
            for (std::uint32_t t = 0u; t < n; ++t)
                for (std::uint32_t i = 0u; i < 3u; ++i) {
                    const auto &pos = mesh.vertices[c.mesh.drawIndices[first + t * 3u + i]].position;
                    const std::size_t at = off + 32u + i * 192u + t;
                    const float xyz[] = {pos.x, pos.y, pos.z};
                    for (std::size_t k = 0u; k < 3u; ++k)
                        std::memcpy(&data[at + k * 64u], &xyz[k], 4u);
                }
        };
        for (auto &level : c.mesh.casterLevels) {
            std::uint32_t groups = 0u;
            for (const auto &part : level.ranges) groups += (part[1] / 3u + 63u) / 64u;
            if (groups == 0u || groups > 4096u) continue;
            level.samples.groups = groups;
            level.samples.word = static_cast<std::uint32_t>(data.size());
            for (std::uint32_t p = 0u; p < level.ranges.size(); ++p) {
                const auto [first, count] = level.ranges[p];
                for (std::uint32_t start = 0u; start < count / 3u; start += 64u)
                    append(p, first + start * 3u, std::min(64u, count / 3u - start));
            }
        }
        // Two groups per finest cluster (the same indices as its draw command).
        static_assert(CrowdClusterTriangles <= 128u);
        const auto clusters = data[c.mesh.levelWord + 1u];
        if (clusters != 0u && clusters <= 2048u) {
            c.mesh.clusterSamples.word = static_cast<std::uint32_t>(data.size());
            c.mesh.clusterSamples.groups = 2u * clusters;
            for (std::uint32_t i = 0u; i < clusters; ++i) {
                const auto o = c.mesh.clusterWord + (data[c.mesh.levelWord] + i) * 16u;
                const auto p = data[o + 4u], n = data[o + 3u], first = data[o + 14u];
                append(p, first, std::min(n, 64u));
                append(p, first + 192u, n > 64u ? n - 64u : 0u);
            }
        }
        c.casterSlots = std::min(c.carCount, 16384u);
        c.casterSampleWord = c.casterSlots * static_cast<std::uint32_t>(c.partInstances.size()) * 12u;
        // A fixed memory ceiling, even for a million cars. If either the
        // work or a list is too large, CasterArgs uses the original draws.
        // At most 2^18 triangles per slot, capped at 8M entries (32 MiB).
        c.casterSampleRoom = std::min(c.casterSlots, 32u) << 18u;
        const auto capacity = c.casterSampleWord + c.casterSampleRoom;
        if (4ull * capacity <= range && data.size() * 4ull <= range) {
            c.casterSamples = gpu_->CreateBuffer(capacity * 4ull, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                                                  vk::MemoryUse::Device, nullptr);
        } else data.resize(c.casterTransformWord);
    }
    c.meshWords = words(c.mesh.words, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    c.drawIndices = words(c.mesh.drawIndices, VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
    // (The casters: their count, the parts' draws, every car's pose at most.)
    // (Twice: the casters' rays append the records they met after them;
    // then the clusters' counters and lists: FOREVERVIEWER_CROWD_CASTER_
    // LIST_ROOM entries, 4M by default.)
    c.casterClusterWord = crowd_kernels::CasterRecordWord + 2u * c.carCount * 8u;
    c.casterListWord = c.casterClusterWord + c.mesh.clusterCount * 3u;
    c.casterListRoom = 1u << 22;
    if (const char *value = std::getenv("FOREVERVIEWER_CROWD_CASTER_LIST_ROOM"))
        c.casterListRoom = static_cast<std::uint32_t>(std::max(65536, std::atoi(value)));
    {
        c.casters = gpu_->CreateBuffer((static_cast<VkDeviceSize>(c.casterListWord) + c.casterListRoom) * 4u,
                                       VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT |
                                               VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                       vk::MemoryUse::Device, nullptr);
        const VkBuffer handle = gpu_->Handle(c.casters);
        gpu_->Record([&](VkCommandBuffer commands) { vkCmdFillBuffer(commands, handle, 0u, VK_WHOLE_SIZE, 0u); });
    }
    // (Per car its finest clusters' words and a word of its groups.)
    c.casterBitWords = (c.mesh.words[c.mesh.levelWord + 1u] + 31u) / 32u + 1u;
    if (c.rays)
        c.casterLightBits = gpu_->CreateBuffer(static_cast<VkDeviceSize>(c.carCount) * c.casterBitWords * 4u,
                                               VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                               vk::MemoryUse::Device, nullptr);
    // (Then the light's counters: crowd_rays.cpp's CrowdRaysLightFrame.)
    // (Per cascade, per frame of four, the cars the casters' rays met and
    // their clusters' triangles: crowd_shadows.cpp.)
    c.casterModeCounts = gpu_->CreateBuffer(8u * 4u * 2u * 4u, VK_BUFFER_USAGE_TRANSFER_DST_BIT, vk::MemoryUse::Readback);
    std::memset(gpu_->Buf(c.casterModeCounts).buffer.Mapped(), 0, 8u * 4u * 2u * 4u);
    c.casterDeferred = gpu_->CreateBuffer((8u + static_cast<std::size_t>(c.carCount)) * 4u,
                                          VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                          vk::MemoryUse::Device, nullptr);
    // (Then the casters' clusters' commands: crowd_shadows.cpp.)
    c.casterCommandWord = CrowdSliceCap * 64u * 5u;
    c.casterRanges = gpu_->CreateBuffer((static_cast<VkDeviceSize>(c.casterCommandWord) + c.mesh.clusterCount * 5ull) * 4u,
                                        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT,
                                        vk::MemoryUse::Device, nullptr);
    c.sliceCounts = gpu_->CreateBuffer(static_cast<VkDeviceSize>(CrowdSliceStages) * CrowdSliceCounts * 4u,
                                       VK_BUFFER_USAGE_TRANSFER_DST_BIT, vk::MemoryUse::Readback);
    std::memset(gpu_->Buf(c.sliceCounts).buffer.Mapped(), 0, static_cast<std::size_t>(CrowdSliceStages) * CrowdSliceCounts * 4u);
    c.glassRangeCounts = gpu_->CreateBuffer(static_cast<VkDeviceSize>(CrowdSliceCap) * 4u,
                                            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT,
                                            vk::MemoryUse::Device, nullptr);
    c.casterSlicing = {};
    c.valuesSlicing = c.glassValuesSlicing = c.glassSlicing = {};
    c.tableSlots = 1u;
    while (c.tableSlots < 2u * c.carCount) c.tableSlots <<= 1u;
    {
        const std::vector<std::uint32_t> zeros(static_cast<std::size_t>(c.tableSlots) * 2u, 0u);
        c.table = words(zeros, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    }
    // Bits: per listed car its visible clusters; the raster's early (per
    // listed car) and seen (per car) marks.
    c.bitWords = (c.mesh.levelSpan + 31u) / 32u;
    const std::uint64_t perSet = static_cast<std::uint64_t>(c.carCount) * c.bitWords;
    c.visibleWord = 0u;
    c.earlyWord = static_cast<std::uint32_t>(perSet);
    c.seenWord = static_cast<std::uint32_t>(perSet * 2u);
    // (The raster's early and seen marks; every car's underground state.)
    c.undergroundWord = static_cast<std::uint32_t>(c.rays ? perSet : perSet * 3u);
    // (Then every car's wheels, every listed car's groups shown.)
    c.wheelWord = static_cast<std::uint32_t>(std::min<std::uint64_t>(c.undergroundWord + c.carCount * 2ull, 0xffffffffull));
    c.groupWord = static_cast<std::uint32_t>(std::min<std::uint64_t>(c.wheelWord + c.carCount * 8ull, 0xffffffffull));
    const std::uint64_t bitTotal = static_cast<std::uint64_t>(c.undergroundWord) + c.carCount * 11ull;
    if (!fits(bitTotal, "marks")) return false;
    if (bitTotal > 0xffffffffull) {
        std::fprintf(stderr, "crowd: not drawn: %u cars are more than the marks can hold\n", c.carCount);
        return false;
    }
    {
        const std::vector<std::uint32_t> zeros(static_cast<std::size_t>(bitTotal), 0u);
        c.bits = words(zeros, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    }
    for (vk::BufferId &buffer : c.readback)
        buffer = gpu_->CreateBuffer(256u, VK_BUFFER_USAGE_TRANSFER_DST_BIT, vk::MemoryUse::Readback);
    CrowdMakeLists();
    if (!c.kernels) {
        auto kernels = std::make_shared<Crowd::Kernels>();
        namespace K = crowd_kernels;
        kernels->reset = BuildKernel(*gpu_, "crowd reset", K::Reset);
        kernels->clearTable = BuildKernel(*gpu_, "crowd clear table", K::ClearTable);
        kernels->insert = BuildKernel(*gpu_, "crowd insert", K::Insert);
        kernels->listCars = BuildKernel(*gpu_, "crowd list cars", K::ListCars, c.rays ? "#define RAYS 1\n" : "");
        if (c.rays) kernels->clearInstances = BuildKernel(*gpu_, "crowd clear instances", K::ClearInstances);
        if (c.casterSamples != 0u) {
            kernels->casterSampleStart = BuildKernel(*gpu_, "caster sample start", crowd_caster_filter::Start);
            const std::string project = std::string(crowd_glsl::Math) + crowd_caster_filter::Project;
            kernels->casterProject = BuildKernel(*gpu_, "caster projection", project.c_str());
            kernels->casterSelect = BuildKernel(*gpu_, "caster sample test", crowd_caster_filter::Select);
        }
        if (c.rays) kernels->casterLightPlace = BuildKernel(*gpu_, "crowd caster light place", K::CasterLightPlace);
        if (c.rays) kernels->casterLightClear = BuildKernel(*gpu_, "crowd caster light clear", K::CasterLightClear);
        if (c.rays) kernels->casterCompact = BuildKernel(*gpu_, "crowd caster compact", K::CasterCompact);
        if (c.rays) kernels->casterClusterCount = BuildKernel(*gpu_, "crowd caster cluster count", K::CasterClusters, "#define COUNT 1\n");
        if (c.rays) kernels->casterClusterList = BuildKernel(*gpu_, "crowd caster cluster list", K::CasterClusters);
        if (c.rays) kernels->casterClusterCommands = BuildKernel(*gpu_, "crowd caster cluster commands", K::CasterClusterCommands);
        kernels->listedArgs = BuildKernel(*gpu_, "crowd listed args", K::ListedArgs);
        kernels->clearVisible = BuildKernel(*gpu_, "crowd clear visible", K::ClearVisible);
        kernels->shadeCount = BuildKernel(*gpu_, "crowd shade count", K::ShadeLists, "#define COUNT 1\n");
        kernels->shadeLists = BuildKernel(*gpu_, "crowd shade lists", K::ShadeLists);
        kernels->shadeCommands = BuildKernel(*gpu_, "crowd shade commands", K::ShadeCommands);
        static const std::string casterList = std::string(K::CasterViews) + K::CasterList;
        static const std::string casterListOccluded = std::string(K::CasterOcclusion) + K::CasterViews + K::CasterListOccluded;
        static const std::string casterLate = std::string(K::CasterOcclusion) + K::CasterLate;
        kernels->casterList = BuildKernel(*gpu_, "crowd caster list", casterList.c_str());
        kernels->casterListOccluded = BuildKernel(*gpu_, "crowd caster list occluded", casterListOccluded.c_str());
        kernels->casterArgs = BuildKernel(*gpu_, "crowd caster args", K::CasterArgs);
        kernels->casterLate = BuildKernel(*gpu_, "crowd caster late", casterLate.c_str());
        kernels->glassList = BuildKernel(*gpu_, "crowd glass list", K::GlassList);
        kernels->sortCount = BuildKernel(*gpu_, "crowd sort count", K::SortCount);
        kernels->sortPlaces = BuildKernel(*gpu_, "crowd sort places", K::SortPlaces);
        kernels->sortMove = BuildKernel(*gpu_, "crowd sort move", K::SortMove);
        kernels->glassDraws = BuildKernel(*gpu_, "crowd glass draws", K::GlassDraws);
        kernels->glassRangeCounts = BuildKernel(*gpu_, "crowd glass range counts", K::GlassRangeCounts);
        kernels->wheelStates = BuildKernel(*gpu_, "crowd wheel states", K::WheelStates);
        kernels->flareStep = BuildKernel(*gpu_, "crowd flare step", (std::string(K::FlareCommon) + K::FlareStep).c_str());
        kernels->flareFinish = BuildKernel(*gpu_, "crowd flare finish", (std::string(K::FlareCommon) + K::FlareFinish).c_str());
        kernels->underground = BuildKernel(*gpu_, "crowd underground",
                                           (std::string(crowd_glsl::Math) + K::Underground).c_str());
        {
            // (The clouds' basis as CDx9ShaderKeeper::StaticCreate stores it.)
            const auto bits = [](float value) {
                std::uint32_t word;
                std::memcpy(&word, &value, 4u);
                char text[40];
                std::snprintf(text, sizeof text, "uintBitsToFloat(0x%08xu)", word);
                return std::string(text);
            };
            const float inverseSqrt2 = 1.0f / std::sqrt(2.0f), inverseSqrt6 = 1.0f / std::sqrt(6.0f);
            vk::ProgramSources sources;
            sources.name = "crowd values";
            sources.compute = std::string(crowd_glsl::ValuesKernel) + "#define CLOUD_IS2 " + bits(inverseSqrt2) +
                    "\n#define CLOUD_IS6 " + bits(inverseSqrt6) + "\n#define CLOUD_IS6X2 " + bits(inverseSqrt6 + inverseSqrt6) +
                    "\n" + crowd_glsl::Math + crowd_glsl::ValuesMain;
            std::string error;
            kernels->blockValues = vk::Program::Build(gpu_->GetDevice(), sources, &error);
            if (!kernels->blockValues) std::fprintf(stderr, "crowd: values kernel: %s\n", error.c_str());
        }
        for (const auto *program : {&kernels->reset, &kernels->clearTable, &kernels->insert, &kernels->listCars,
                                    &kernels->listedArgs, &kernels->clearVisible, &kernels->shadeCount,
                                    &kernels->shadeLists, &kernels->shadeCommands, &kernels->blockValues,
                                    &kernels->underground, &kernels->casterList, &kernels->casterArgs, &kernels->glassList,
                                    &kernels->sortCount, &kernels->sortPlaces, &kernels->sortMove, &kernels->glassDraws, &kernels->glassRangeCounts,
                                    &kernels->flareStep, &kernels->flareFinish, &kernels->wheelStates})
            if (!*program) return false;
        kernels->values = std::make_unique<vk::DrawState>(*gpu_);
        kernels->casterValues = std::make_unique<vk::DrawState>(*gpu_);
        c.kernels = std::move(kernels);
    }
    if (c.rays ? !CrowdRaysPrepare() : !CrowdRasterPrepare()) return false;
    std::fprintf(stderr, "crowd: %u cars, %u runs x %u samples (%u ms); %s\n", c.carCount, c.runs.runs, c.runs.samples,
                 c.runs.stepMs, c.rays ? "rays" : "raster");
    c.failed = false;
    return true;
}

// The values every crowd kernel reads, set for `program`.
void Renderer::CrowdValues(vk::Program &program, std::uint32_t phase, vk::DrawState *state) {
    Crowd &c = *crowd_;
    vk::DrawState &values = state != nullptr ? *state : *c.kernels->values;
    values.UseProgram(&program);
    values.SetMatrix4(program.Uniform("uClip"), glm::value_ptr(c.viewProjection));
    values.Set(program.Uniform("uEyeTime"), c.eye.x, c.eye.y, c.eye.z, static_cast<float>(c.timeMs));
    values.Set(program.Uniform("uCounts"), static_cast<int>(c.carCount), static_cast<int>(c.runs.runs),
               static_cast<int>(c.runs.samples), static_cast<int>(c.runs.stepMs));
    values.Set(program.Uniform("uLimits"), static_cast<int>(c.carCount), static_cast<int>(c.recordLimit),
               static_cast<int>(c.triangleLimit), static_cast<int>(phase));
    values.Set(program.Uniform("uMesh"), static_cast<int>(c.mesh.clusterWord), static_cast<int>(c.mesh.levelWord),
               static_cast<int>(c.mesh.clusterCount), static_cast<int>(c.mesh.partWord));
    values.Set(program.Uniform("uBits"), static_cast<int>(c.visibleWord), static_cast<int>(c.earlyWord),
               static_cast<int>(c.seenWord), static_cast<int>(c.bitWords));
    values.Set(program.Uniform("uTable"), static_cast<int>(c.tableSlots - 1u), static_cast<int>(c.listWord),
               static_cast<int>(c.listLimit), 0);
    values.Set(program.Uniform("uBlocks"), static_cast<int>(c.ownerWord), static_cast<int>(c.blockLimit), 0, 0);
    values.Set(program.Uniform("uUnder"), static_cast<int>(c.probeWord), static_cast<int>(c.undergroundWord), 0, 0);
    values.Set(program.Uniform("uLodA"), c.lodFrom[0], c.lodFrom[1], c.lodFrom[2], c.lodFrom[3]);
    values.Set(program.Uniform("uLodB"), c.lodFrom[4], c.lodFrom[5], c.lodFrom[6], c.lodFrom[7]);
    values.Set(program.Uniform("uBoxCenter"), c.mesh.boxCenter.x, c.mesh.boxCenter.y, c.mesh.boxCenter.z,
               static_cast<float>(c.mesh.levels));
    values.Set(program.Uniform("uBoxHalf"), c.mesh.boxHalf.x, c.mesh.boxHalf.y, c.mesh.boxHalf.z, 0.0f);
    values.Set(program.Uniform("uPack"), c.runs.origin.x, c.runs.origin.y, c.runs.origin.z, c.runs.scale);
    values.Set(program.Uniform("uPackWords"), static_cast<int>(c.runTableWord), static_cast<int>(c.baseRolledWord), 0,
               static_cast<int>(c.poseWord));
    values.Set(program.Uniform("uWheelRadius"), c.wheelRadius[0], c.wheelRadius[1], c.wheelRadius[2], c.wheelRadius[3]);
    values.Set(program.Uniform("uWheelBase"), c.wheelBase, 0.0f, 0.0f, 0.0f);
    // (The raster cannot tell a group's visibility: every one is shown.)
    values.Set(program.Uniform("uWheelWords"), static_cast<int>(c.wheelWord), static_cast<int>(c.groupWord), c.rays ? 0 : 1, 0);
    values.StorageBuffer(0u, c.samples);
    values.StorageBuffer(1u, c.work);
    values.StorageBuffer(2u, c.cars);
    values.StorageBuffer(3u, c.bits);
    values.StorageBuffer(4u, c.table);
    values.StorageBuffer(6u, c.meshWords);
    values.StorageBuffer(7u, c.shade);
}

// The crowd's work so far to the GPU on its own (crowd_slices.h): its
// stages end with it, so that none rides with the next in one submission.
void Renderer::CrowdSubmit() {
    gpu_->Outside();
    gpu_->Vulkan().Kick();
}

void Renderer::CrowdDispatch(vk::Program &program, std::uint32_t threads, std::uint32_t phase, bool valuesSet,
                             vk::DrawState *state) {
    if (!valuesSet) CrowdValues(program, phase, state);
    const std::uint32_t groups = std::max(1u, (threads + 63u) / 64u);
    const std::uint32_t groupsX = std::min<std::uint32_t>(groups, 65535u);
    gpu_->Dispatch(program, state != nullptr ? *state : *crowd_->kernels->values, {}, groupsX,
                   (groups + groupsX - 1u) / groupsX);
    Barrier(gpu_->Outside(), VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, ShaderAccess, ComputeStages, ComputeAccess);
}

void Renderer::CrowdDispatchIndirect(vk::Program &program, std::uint32_t argumentsWord, std::uint32_t phase,
                                     bool valuesSet) {
    if (!valuesSet) CrowdValues(program, phase);
    gpu_->DispatchIndirect(program, *crowd_->kernels->values, gpu_->Handle(crowd_->work), argumentsWord * 4u);
    Barrier(gpu_->Outside(), VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, ShaderAccess, ComputeStages, ComputeAccess);
}

// Before the frame's passes: the cars posed and listed.
void Renderer::CrowdCull(const glm::mat4 &viewProjection, const glm::vec3 &eye, double raceTimeMs, float pixelScale) {
    if (!CrowdPrepare()) return;
    Crowd &c = *crowd_;
    // A frame's overflow (three frames ago, its readback done): the lists
    // that overflowed grow (that frame drew incompletely).
    // A capture can ask for more registers mid-frame. The opaque and
    // glass values share one allocation, so publishing even one new
    // stride before replacing it would move the other's write range.
    if (c.valueStrides.NeedsAllocation() && c.frames >= c.valuesRetryAt) {
        const auto &wanted = c.valueStrides.pending;
        const std::uint64_t range = gpu_->GetDevice().Capabilities().maxStorageBufferRange;
        vk::BufferId replacement = 0u;
        if (wanted.Fits(c.blockLimit, c.glassLimit, range)) {
            try {
                replacement = gpu_->CreateBuffer(wanted.Bytes(c.blockLimit, c.glassLimit), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
            } catch (const vk::DeviceLost &) {
                throw;
            } catch (const std::exception &error) {
                if (!c.valuesSaid) std::fprintf(stderr, "crowd: frames drawn incompletely: material buffer growth failed: %s\n",
                                               error.what());
                c.valuesSaid = true;
            }
        } else {
            if (!c.valuesSaid) std::fprintf(stderr, "crowd: frames drawn incompletely: material buffer growth exceeds the storage range\n");
            c.valuesSaid = true;
        }
        if (replacement != 0u) {
            const vk::BufferId old = c.values;
            c.values = replacement;
            c.valueStrides.CommitAllocation();
            if (old != 0u) gpu_->DestroyBuffer(old);
            c.valuesSaid = false;
            if (std::getenv("FOREVERVIEWER_CROWD_MEMORY") != nullptr)
                std::fprintf(stderr, "crowd: committed material buffer strides %u / %u, %llu bytes\n",
                             c.valueStrides.active.opaque, c.valueStrides.active.glass,
                             static_cast<unsigned long long>(gpu_->Buf(c.values).buffer.Size()));
        } else {
            // Nothing changed: retry when older allocations can retire.
            c.valuesRetryAt = c.frames + 8u;
        }
    }
    if (c.frames >= c.readback.size()) {
        const auto *counts = reinterpret_cast<const std::uint32_t *>(gpu_->Buf(c.readback[c.readbackSlot]).buffer.Mapped());
        const std::uint32_t overflow = counts != nullptr ? counts[37] : 0u;
        if (c.light) c.light->overflow |= overflow & 96u;
        if (counts != nullptr) c.listedSeen = counts[0];
        // (The rays' counts: re-braiding's, the animated parts'.)
        if (counts != nullptr && c.rays) CrowdRaysCounts(counts);
        // (FOREVERVIEWER_CROWD_MEMORY: the crowd's buffers and images by size, once.)
        static const bool memory = std::getenv("FOREVERVIEWER_CROWD_MEMORY") != nullptr;
        if (memory && c.frames == 12u) {
            std::vector<std::pair<std::string, VkDeviceSize>> sizes;
            const auto add = [&](const char *name, vk::BufferId id) {
                if (id != 0u) sizes.push_back({name, gpu_->Buf(id).buffer.Size()});
            };
            const auto image = [&](const char *name, vk::TextureId id) {
                if (id == 0u) return;
                const vk::Image &i = gpu_->ImageOf(id);
                sizes.push_back({name, static_cast<VkDeviceSize>(i.Width()) * i.Height() * 4u});
            };
            add("runs", c.samples);
            add("cars", c.cars);
            add("work", c.work);
            add("bits", c.bits);
            add("pose table", c.table);
            add("mesh", c.meshWords);
            add("shade lists", c.shade);
            add("block values", c.values);
            add("draw indices", c.drawIndices);
            add("glass words", c.glassWords);
            add("casters", c.casters);
            add("casters' sample filter", c.casterSamples);
            add("casters' light bits", c.casterLightBits);
            add("casters deferred", c.casterDeferred);
            add("caster ranges", c.casterRanges);
            if (c.light) {
                add("light from map: table", c.light->table);
                add("light from map: words", c.light->words);
                add("light from map: staging", c.light->staging);
                image("light from map: atlas (approx 4 B/texel)", c.light->atlas);
                image("light from map: depth (approx 4 B/texel)", c.light->depth);
                image("light from map: sampled (approx 4 B/texel)", c.light->sampled);
            }
            if (c.hemi) {
                add("hemispheres: table", c.hemi->table);
                add("hemispheres: words", c.hemi->words);
                image("hemispheres: atlas (approx 4 B/texel)", c.hemi->atlas);
            }
            if (c.rays) CrowdRaysMemory(&sizes);
            std::sort(sizes.begin(), sizes.end(), [](const auto &a, const auto &b) { return a.second > b.second; });
            VkDeviceSize total = 0u;
            for (const auto &[name, size] : sizes) total += size;
            std::fprintf(stderr, "crowd memory: %.0f MB in all\n", static_cast<double>(total) / 1048576.0);
            for (const auto &[name, size] : sizes)
                if (size >= (1u << 20)) std::fprintf(stderr, "crowd memory: %8.1f MB %s\n", static_cast<double>(size) / 1048576.0, name.c_str());
        }
        // (Each list grows to a cap: the records the raster's cluster
        // target can name, 384 MB of triangles, 64 MB of list entries.)
        // (Blocks: 1M, 1 GB of values.)
        constexpr std::uint32_t RecordCap = 1u << 23, TriangleCap = 1u << 25, ListCap = 1u << 24, BlockCap = 1u << 20;
        // (And within the device's storage range: the work's records, the
        // lists' entries and the blocks' values each.)
        const std::uint64_t rangeWords = gpu_->GetDevice().Capabilities().maxStorageBufferRange / 4u;
        const auto within = [&](std::uint32_t wanted, std::uint32_t now, std::uint64_t room) {
            return wanted > now && wanted > room ? now : wanted;
        };
        const std::uint32_t records = std::min(c.recordLimit * ((overflow & 1u) ? 2u : 1u), RecordCap);
        const std::uint32_t triangles = std::min(c.triangleLimit * ((overflow & 2u) ? 2u : 1u), TriangleCap);
        const std::uint32_t lists = std::min(c.listLimit * ((overflow & 4u) ? 2u : 1u), ListCap);
        const std::uint32_t blocks = std::min(c.blockLimit * ((overflow & 8u) ? 2u : 1u), BlockCap);
        // (Glass entries: every car's parts at most, 2M.)
        const std::uint32_t glass = static_cast<std::uint32_t>(std::min<std::uint64_t>(
                {static_cast<std::uint64_t>(c.glassLimit) * ((overflow & 16u) ? 2u : 1u),
                 static_cast<std::uint64_t>(c.carCount) * c.glass.size(), 1u << 21}));
        const std::uint32_t keptRecords = within(records, c.recordLimit, (rangeWords - c.recordWord) / 8u);
        const std::uint32_t keptLists =
                within(lists, c.listLimit, rangeWords - 8ull * c.mesh.clusterCount - std::max(blocks, c.blockLimit));
        // Both caps share one allocation. Preserve each current cap before
        // lending available space to the other, so accepting glass growth
        // can never accidentally overflow the existing opaque region.
        const auto &strides = c.valueStrides.active;
        const std::uint64_t valueRoom = rangeWords / 4u;
        const std::uint64_t currentOpaque = static_cast<std::uint64_t>(c.blockLimit) * strides.opaque;
        const std::uint32_t keptGlass = static_cast<std::uint32_t>(std::min<std::uint64_t>(glass,
            (valueRoom - std::min(valueRoom, currentOpaque)) / strides.glass));
        const std::uint64_t keptGlassUnits = static_cast<std::uint64_t>(keptGlass) * strides.glass;
        const std::uint32_t keptBlocks = static_cast<std::uint32_t>(std::min<std::uint64_t>(blocks,
            (valueRoom - std::min(valueRoom, keptGlassUnits)) / strides.opaque));
        if (keptRecords != records || keptLists != lists || keptBlocks != blocks || keptGlass != glass) {
            if (!c.overflowSaid) std::fprintf(stderr, "crowd: frames are drawn incompletely: the lists are as large as the device allows\n");
            c.overflowSaid = true;
        }
        const std::uint32_t grownRecords = keptRecords, grownLists = keptLists, grownBlocks = keptBlocks;
        if (grownRecords != c.recordLimit || triangles != c.triangleLimit || grownLists != c.listLimit ||
            grownBlocks != c.blockLimit || keptGlass != c.glassLimit) {
            c.recordLimit = grownRecords;
            c.triangleLimit = triangles;
            c.listLimit = grownLists;
            c.blockLimit = grownBlocks;
            c.glassLimit = keptGlass;
            CrowdMakeLists();
            if (!c.rays) CrowdRasterResize();
        } else if ((overflow & 31u) != 0u && !c.overflowSaid) {
            c.overflowSaid = true;
            std::fprintf(stderr, "crowd: frames are drawn incompletely: the lists are full (%x)\n", overflow & 31u);
        }
    }
    c.flarePainted = false;
    c.viewProjection = viewProjection;
    c.eye = eye;
    c.timeMs = raceTimeMs;
    c.pixelScale = pixelScale;
    // A level stands in from the distance where its deviation projects
    // below the options' detail (half a pixel by default).
    for (std::uint32_t level = 1u; level <= 8u; ++level)
        c.lodFrom[level - 1u] = level < c.mesh.levels
                ? c.mesh.levelError[level] * pixelScale / std::max(crowdOptions_.detailPixels, 1.0e-3f) : 1.0e9f;
    auto &k = *c.kernels;
    // (Last frame's draws read the work and draw lists.)
    Barrier(gpu_->Outside(), DrawStages, DrawAccess, ComputeStages, ComputeAccess);
    CrowdDispatch(*k.reset, 64u);
    CrowdDispatch(*k.clearTable, c.tableSlots);
    CrowdDispatch(*k.insert, c.carCount);
    // Each car's underground state, kept each frame (as the ghost car's).
    if (c.probeWord != 0u) CrowdDispatch(*k.underground, c.carCount);
    // Each car's wheels (crowd_wheels.cpp).
    if (!c.groups.empty()) CrowdDispatch(*k.wheelStates, c.carCount);
    CrowdValues(*k.listCars, 0u);
    if (c.rays) CrowdRaysListValues();
    CrowdDispatch(*k.listCars, c.carCount, 0u, true);
    CrowdDispatch(*k.listedArgs, 1u);
    CrowdSubmit();
    CrowdDispatchIndirect(*k.clearVisible, 4u);
    if (c.rays) CrowdRaysCull();
    else CrowdRasterCull();
    c.culled = true;
    c.visible = false;
}

// After the visibility: per cluster, the listed cars that draw it, and the
// clusters' draw commands.
void Renderer::CrowdShadeLists() {
    Crowd &c = *crowd_;
    auto &k = *c.kernels;
    Barrier(gpu_->Outside(), DrawStages, DrawAccess, ComputeStages, ComputeAccess);
    CrowdDispatchIndirect(*k.shadeCount, 4u);
    CrowdValues(*k.shadeCommands, 0u);
    gpu_->Dispatch(*k.shadeCommands, *k.values, {}, 1u, 1u);
    Barrier(gpu_->Outside(), VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, ShaderAccess, ComputeStages, ComputeAccess);
    CrowdDispatchIndirect(*k.shadeLists, 4u);
    // (The glass's lists a submission of their own.)
    CrowdSubmit();
    // The counters, read back a few frames later (the lists' room).
    VkCommandBuffer commands = gpu_->Outside();
    Barrier(commands, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
            VK_PIPELINE_STAGE_TRANSFER_BIT | DrawStages, VK_ACCESS_TRANSFER_READ_BIT | DrawAccess);
    const VkBufferCopy copy{0u, 0u, 256u};
    vkCmdCopyBuffer(commands, gpu_->Handle(c.work), gpu_->Handle(c.readback[c.readbackSlot]), 1u, &copy);
    c.readbackFrameSlot = c.readbackSlot;
    c.readbackSlot = (c.readbackSlot + 1u) % static_cast<std::uint32_t>(c.readback.size());
    ++c.frames;
    CrowdSubmit();
}

// The overflow word again, into this frame's counters, after the lists made
// later than they (the light's captures and pairs, the glass's entries):
// read before, those lists would never grow.
void Renderer::CrowdOverflowBack() {
    Crowd &c = *crowd_;
    if (c.readback.empty()) return;
    VkCommandBuffer commands = gpu_->Outside();
    // This word replaces part of the full counters copy earlier in the frame.
    Barrier(commands, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT);
    const VkBufferCopy copy{37u * 4u, 37u * 4u, 4u};
    vkCmdCopyBuffer(commands, gpu_->Handle(c.work), gpu_->Handle(c.readback[c.readbackFrameSlot]), 1u, &copy);
}

// Once the world's depth is drawn (the depth pre-pass's, else the colour
// pass's): the visible clusters found and listed per cluster.
void Renderer::CrowdVisibility(vk::DrawState &ds, const FrameContext &frame, vk::TextureId depth) {
    if (!crowd_ || !crowd_->culled || crowd_->visible) return;
    Crowd &c = *crowd_;
    const vk::DrawState::Saved saved = ds.Save();
    const vk::VertexInputState savedInput = ds.Vertices();
    if (c.rays) CrowdRaysVisibility(ds, frame.camera.viewProjection, depth);
    else CrowdRasterVisibility(ds, depth);
    CrowdShadeLists();
    // The hemispheres, the cars seen only (crowd_hemi.cpp).
    if (c.hemiFrame != nullptr) {
        CrowdHemi(ds, *c.hemiFrame, c.hemiCamera, c.hemiUp, c.hemiSun);
        c.hemiFrame = nullptr;
    }
    // The light from the map's captures, the cars seen only (crowd_light.cpp).
    if (c.lightFrame != nullptr) {
        CrowdLight(ds, *c.lightFrame);
        c.lightFrame = nullptr;
        CrowdOverflowBack();
    }
    // The crowd's shadows, its casters' rays where the surfaces found read
    // (crowd_shadows.cpp).
    if (c.sunLate) {
        if (c.sunLateOffScene != nullptr) FinishOffScene(*c.sunLateOffScene, c.sunLateProfile, "crowd-shadows");
        c.sunLateOffScene = nullptr;
        CrowdShadowsLate(ds);
    }
    ds.Restore(saved);
    ds.Vertices() = savedInput;
    c.visible = true;
}

// Where the ghost car draws in a pass (the pre-pass's depth and normals,
// the colour pass's cars): the visible clusters drawn as it draws there.
void Renderer::CrowdDraw(vk::DrawState &ds, const FrameContext &frame) {
    if (!crowd_ || !crowd_->culled) return;
    Crowd &c = *crowd_;
    if (!c.visible) CrowdVisibility(ds, frame, frame.pass.mainSceneColor && !deferred_.prepassActive
                                                    ? targets_.sceneDepthTexture : deferred_.depthStencil);
    if (!c.visible) return;
    const vk::DrawState::Saved saved = ds.Save();
    const vk::VertexInputState savedInput = ds.Vertices();
    // As the cars draw: in the colour pass (DrawQueuesAndTranslucents) with
    // the vehicle camera, depth tests inclusive; in the pre-pass as it is.
    if (!deferred_.prepassActive) ds.DepthCompare(VK_COMPARE_OP_LESS_OR_EQUAL);
    const bool vehicleCamera = frame.pass.localVehicleCamera;
    frame.pass.localVehicleCamera = !deferred_.prepassActive;
    if (CrowdCaptureParts(ds, frame)) CrowdShade(ds);
    frame.pass.localVehicleCamera = vehicleCamera;
    ds.Vertices() = savedInput;
    ds.Restore(saved);
}

}  // namespace foreverviewer
