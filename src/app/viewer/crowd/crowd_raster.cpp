// The crowd's visible clusters found by the raster (crowd.h, step 2).
//
// Over a copy of the world's depth, each listed car's clusters it showed
// last frame (and in view) are drawn first, writing their record into a
// cluster target; a max-depth pyramid (Hi-Z) of that depth is built; then
// each listed car not wholly behind it draws its other clusters in view
// that are not wholly behind it. A cluster is left out only when this
// frame's own depth hides all of it. Every pixel of the cluster target
// then marks the cluster it shows: visible this frame and seen for the
// next.

#include "app/viewer/crowd/crowd.h"

#include "app/viewer/crowd/crowd_kernels.h"
#include "app/viewer/native_scene_target.h"
#include "app/viewer/renderer_internals.h"
#include "app/viewer/renderer_shared.h"

#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <cstdio>
#include <string>

namespace foreverviewer {

namespace {

using namespace crowd;

constexpr const char *RecordsCommon = R"glsl(
layout(std430, binding = 5) writeonly buffer Indices { uint indices[]; };
uniform uvec4 uRecords;  // record word
// A record (4 words): listed car, cluster, its first triangle, triangles.
void Append(uint phase, uint slot, uint cluster) {
    uint record = atomicAdd(w[1u + phase], 1u);
    if (record >= uLimits.y) { Overflowed(1u); return; }
    uint triangles = ClusterTriangles(cluster);
    uint first = atomicAdd(w[3], triangles);
    if (first + triangles > uLimits.z) { Overflowed(2u); triangles = 0u; }
    uint o = uRecords.x + (phase * uLimits.y + record) * 4u;
    w[o] = slot;
    w[o + 1u] = cluster;
    w[o + 2u] = first;
    w[o + 3u] = triangles;
}
)glsl";

// Early: per listed car (a group), its clusters in view it showed last
// frame. Its seen marks are cleared for this frame's pixels; its early
// marks tell the late phase what is drawn.
constexpr const char *Early = R"glsl(
void main() {
    uint slot = Group();
    if (slot >= w[0]) return;
    uint car, level; vec3 position; vec4 rotation;
    Listed(slot, car, level, position, rotation);
    uint first = LevelFirst(level), count = LevelCount(level);
    uint environment = ListedEnvironment(slot);
    for (uint i = gl_LocalInvocationID.x; i < count; i += 64u) {
        uint cluster = first + i;
        uint mask = BitMask(i);
        bool seen = (atomicAnd(bits[BitWord(uBits.z, car, i)], ~mask) & mask) != 0u;
        // (A part of the other environment: not drawn, never early.)
        if (!PartDraws(cluster, environment) || ClusterGroup(cluster) != 0u) seen = false;
        vec4 corners[8];
        bool early = seen && InView(position, rotation, ClusterCenter(cluster), ClusterHalf(cluster), corners);
        if (early) {
            atomicOr(bits[BitWord(uBits.y, slot, i)], mask);
            Append(0u, slot, cluster);
        } else {
            atomicAnd(bits[BitWord(uBits.y, slot, i)], ~mask);
        }
    }
}
)glsl";

// Late: per listed car not wholly behind the Hi-Z, its other clusters in
// view not wholly behind it, as the culler's test (cull.cpp) does it.
constexpr const char *Late = R"glsl(
uniform sampler2D uHiz;
uniform ivec4 uHizInfo;   // source width, height, levels
uniform vec4 uViewport;   // x, y, width, height
uniform vec4 uDepth;      // range min, max, margin, flip y
bool Hidden(vec4 corners[8]) {
    float minX = 3.0e38, minY = 3.0e38, maxX = -3.0e38, maxY = -3.0e38, nearest = 3.0e38;
    for (int k = 0; k < 8; ++k) {
        vec4 c_ = corners[k];
        if (!(c_.w > 1.0e-6)) return false;
        vec3 ndc = c_.xyz / c_.w;
        float x = uViewport.x + (ndc.x + 1.0) * 0.5 * uViewport.z;
        float y = uViewport.y + ((uDepth.w != 0.0 ? -ndc.y : ndc.y) + 1.0) * 0.5 * uViewport.w;
        float z = uDepth.x + (uDepth.y - uDepth.x) * ((ndc.z + 1.0) * 0.5);
        minX = min(minX, x); maxX = max(maxX, x);
        minY = min(minY, y); maxY = max(maxY, y);
        nearest = min(nearest, z);
    }
    ivec2 size = uHizInfo.xy;
    if (maxX < -1.0 || maxY < -1.0 || minX > float(size.x) + 1.0 || minY > float(size.y) + 1.0) return false;
    ivec2 low = clamp(ivec2(floor(vec2(minX, minY))) - 1, ivec2(0), size - 1);
    ivec2 high = clamp(ivec2(floor(vec2(maxX, maxY))) + 1, ivec2(0), size - 1);
    // (The level where the box spans at most 4 texels a side.)
    int level = 0;
    while (level + 1 < uHizInfo.z && any(greaterThan((high >> (level + 1)) - (low >> (level + 1)), ivec2(3)))) ++level;
    ivec2 first = low >> (level + 1), last = high >> (level + 1);
    float deepest = 0.0;
    for (int y = first.y; y <= last.y; ++y)
        for (int x = first.x; x <= last.x; ++x)
            deepest = max(deepest, texelFetch(uHiz, ivec2(x, y), level).r);
    return nearest - uDepth.z > deepest;
}
void main() {
    uint slot = Group();
    if (slot >= w[0]) return;
    uint car, level; vec3 position; vec4 rotation;
    Listed(slot, car, level, position, rotation);
    vec4 corners[8];
    InView(position, rotation, uBoxCenter.xyz, uBoxHalf.xyz, corners);
    if (Hidden(corners)) return;
    uint first = LevelFirst(level), count = LevelCount(level);
    uint environment = ListedEnvironment(slot);
    for (uint i = gl_LocalInvocationID.x; i < count; i += 64u) {
        uint cluster = first + i;
        if ((bits[BitWord(uBits.y, slot, i)] & BitMask(i)) != 0u) continue;
        if (!PartDraws(cluster, environment) || ClusterGroup(cluster) != 0u) continue;
        if (!InView(position, rotation, ClusterCenter(cluster), ClusterHalf(cluster), corners)) continue;
        if (Hidden(corners)) continue;
        Append(1u, slot, cluster);
    }
}
)glsl";

// A phase's index writer groups and its draw: its records and triangles.
constexpr const char *PhaseArgs = R"glsl(
void main() {
    if (Id() != 0u) return;
    uint phase = uLimits.w;
    uint records = min(w[1u + phase], uLimits.y);
    uint o = 8u + phase * 4u;
    w[o] = min(records, 65535u); w[o + 1u] = max(1u, (records + 65534u) / 65535u); w[o + 2u] = 1u;
    uint total = min(w[3], uLimits.z);
    uint start = phase == 0u ? 0u : w[32];
    if (phase == 0u) w[32] = total;
    uint d = 16u + phase * 8u;
    w[d] = (total - start) * 3u; w[d + 1u] = 1u; w[d + 2u] = start * 3u; w[d + 3u] = 0u; w[d + 4u] = 0u;
}
)glsl";

// One group per record: its cluster's triangles as indices (record << 7 |
// vertex in the cluster).
constexpr const char *Indices = R"glsl(
void main() {
    uint phase = uLimits.w;
    uint record = Group();
    if (record >= min(w[1u + phase], uLimits.y)) return;
    uint o = uRecords.x + (phase * uLimits.y + record) * 4u;
    uint cluster = w[o + 1u], first = w[o + 2u], triangles = w[o + 3u];
    uint list = m[ClusterWord(cluster) + 2u];
    uint id = (phase * uLimits.y + record) << 7u;
    for (uint t = gl_LocalInvocationID.x; t < triangles; t += 64u) {
        uint packed = m[list + t];
        uint at = (first + t) * 3u;
        indices[at] = id | (packed & 0xffu);
        indices[at + 1u] = id | ((packed >> 8u) & 0xffu);
        indices[at + 2u] = id | ((packed >> 16u) & 0xffu);
    }
}
)glsl";

// Per pixel of the cluster target: the cluster it shows marked visible
// (for its listed car) and seen (for its car, next frame).
constexpr const char *Resolve = R"glsl(
uniform sampler2D uIds;  // records + 1 as floats (exact below 2^24)
uniform uvec4 uRecords;  // record word
uniform uvec4 uSize;     // width, height
void main() {
    uvec2 pixel = uvec2(gl_GlobalInvocationID.x % uSize.x, gl_GlobalInvocationID.x / uSize.x);
    if (gl_GlobalInvocationID.x >= uSize.x * uSize.y) return;
    uint id = uint(texelFetch(uIds, ivec2(pixel), 0).r);
    if (id == 0u) return;
    uint o = uRecords.x + (id - 1u) * 4u;
    uint slot = w[o], cluster = w[o + 1u];
    uint car, level; vec3 position; vec4 rotation;
    Listed(slot, car, level, position, rotation);
    uint i = cluster - LevelFirst(level);
    uint mask = BitMask(i);
    uint word = BitWord(uBits.x, slot, i);
    if ((bits[word] & mask) == 0u) atomicOr(bits[word], mask);
    word = BitWord(uBits.z, car, i);
    if ((bits[word] & mask) == 0u) atomicOr(bits[word], mask);
}
)glsl";

// The clusters' depth and record (+1, as a float: exact, the records being
// fewer than 2^24).
constexpr const char *IdVertex = R"glsl(
#version 450
layout(std430, binding = 1) readonly buffer Work { uint w[]; };
layout(std430, binding = 6) readonly buffer Mesh { uint m[]; };
uniform mat4 uViewProjection;
uniform uvec4 uWords;   // record word, cluster word, records in all, clusters
uniform uvec4 uLimits;  // listed cars, the parts' word
layout(location = 0) flat out uint vId;
layout(location = 1) flat out uint vCull;
vec3 Rotate(vec4 q, vec3 v) { return v + 2.0 * cross(q.xyz, cross(q.xyz, v) + q.w * v); }
void main() {
    uint index = uint(gl_VertexID);
    // (Every index read is kept in range, whatever the buffers hold.)
    uint record = min(index >> 7u, uWords.z - 1u);
    uint o = uWords.x + record * 4u;
    uint slot = min(w[o], uLimits.x - 1u), cluster = min(w[o + 1u], uWords.w - 1u);
    uint c = 256u + slot * 12u;
    vec3 position = vec3(uintBitsToFloat(w[c]), uintBitsToFloat(w[c + 1u]), uintBitsToFloat(w[c + 2u]));
    vec4 rotation = vec4(uintBitsToFloat(w[c + 4u]), uintBitsToFloat(w[c + 5u]), uintBitsToFloat(w[c + 6u]), uintBitsToFloat(w[c + 7u]));
    uint k = uWords.y + cluster * 16u;
    uint vertex = m[m[k] + min(index & 127u, m[k + 1u] - 1u)] * 8u;
    vec3 local = vec3(uintBitsToFloat(m[vertex]), uintBitsToFloat(m[vertex + 1u]), uintBitsToFloat(m[vertex + 2u]));
    vId = record + 1u;
    vCull = m[uLimits.y + m[k + 4u] * 4u + 3u];
    gl_Position = uViewProjection * vec4(Rotate(rotation, local) + position, 1.0);
}
)glsl";

// (A part whose draws cull back faces has none here: the cluster behind
// shows. No early tests: a face left out writes no depth.)
constexpr const char *IdFragment = R"glsl(
#version 450
layout(location = 0) flat in uint vId;
layout(location = 1) flat in uint vCull;
layout(location = 0) out float fragId;
void main() {
    if (vCull != 0u && !gl_FrontFacing) discard;
    fragId = float(vId);
}
)glsl";

}  // namespace

struct Renderer::Crowd::Raster {
    std::unique_ptr<vk::Program> early, late, phaseArgs, indices, resolve, ids;
    std::unique_ptr<vk::HiZ> hiz;
    vk::BufferId indexBuffer = 0u;
    vk::TextureId idTexture = 0u, depthTexture = 0u;
    std::uint32_t width = 0u, height = 0u;
};

void Renderer::CrowdRasterRelease() {
    if (!crowd_ || !crowd_->rasterState) return;
    Crowd::Raster &r = *crowd_->rasterState;
    if (gpu_ != nullptr) {
        if (r.indexBuffer != 0u) gpu_->DestroyBuffer(r.indexBuffer);
        if (r.idTexture != 0u) gpu_->DestroyTexture(r.idTexture);
        if (r.depthTexture != 0u) gpu_->DestroyTexture(r.depthTexture);
    }
    crowd_->rasterState.reset();
}

// The index buffer at the triangles' present room.
void Renderer::CrowdRasterResize() {
    Crowd &c = *crowd_;
    Crowd::Raster &r = *c.rasterState;
    if (r.indexBuffer != 0u) gpu_->DestroyBuffer(r.indexBuffer);
    // (Zeros: whatever a draw reads before it is written is in range.)
    const std::vector<std::uint32_t> zeros(static_cast<std::size_t>(c.triangleLimit) * 3u, 0u);
    r.indexBuffer = gpu_->CreateBuffer(zeros.size() * 4u, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
                                       vk::MemoryUse::Device, zeros.data());
}

bool Renderer::CrowdRasterPrepare() {
    Crowd &c = *crowd_;
    c.rasterState = std::make_shared<Crowd::Raster>();
    Crowd::Raster &r = *c.rasterState;
    const std::string records = RecordsCommon;
    r.early = BuildKernel(*gpu_, "crowd early", (records + Early).c_str());
    r.late = BuildKernel(*gpu_, "crowd late", (records + Late).c_str());
    r.phaseArgs = BuildKernel(*gpu_, "crowd phase args", PhaseArgs);
    r.indices = BuildKernel(*gpu_, "crowd indices", (records + Indices).c_str());
    r.resolve = BuildKernel(*gpu_, "crowd resolve", Resolve);
    if (!r.early || !r.late || !r.phaseArgs || !r.indices || !r.resolve) return false;
    vk::ProgramSources sources;
    sources.name = "crowd clusters";
    sources.vertex = IdVertex;
    sources.fragment = IdFragment;
    std::string error;
    r.ids = vk::Program::Build(gpu_->GetDevice(), sources, &error);
    if (!r.ids) {
        std::fprintf(stderr, "crowd: cluster program: %s\n", error.c_str());
        return false;
    }
    r.hiz = std::make_unique<vk::HiZ>(*gpu_);
    CrowdRasterResize();
    return true;
}

// Before the frame's passes: the early clusters' records and indices.
void Renderer::CrowdRasterCull() {
    Crowd &c = *crowd_;
    Crowd::Raster &r = *c.rasterState;
    vk::DrawState &values = *c.kernels->values;
    const auto records = [&](vk::Program &program, std::uint32_t phase) {
        CrowdValues(program, phase);
        values.Set(program.Uniform("uRecords"), static_cast<int>(c.recordWord), 0, 0, 0);
        values.StorageBuffer(5u, r.indexBuffer);
    };
    records(*r.early, 0u);
    CrowdDispatchIndirect(*r.early, 4u, 0u, true);
    CrowdDispatch(*r.phaseArgs, 1u, 0u);
    records(*r.indices, 0u);
    CrowdDispatchIndirect(*r.indices, 8u, 0u, true);
}

namespace {

// A phase's clusters, depth and record.
void DrawPhase(vk::Gpu &gpu, vk::DrawState &ds, const vk::Program &program, const Renderer::Crowd &c, vk::BufferId work,
               vk::BufferId mesh, vk::BufferId indices, std::uint32_t phase) {
    ds.UseProgram(&program);
    ds.SetMatrix4(program.Uniform("uViewProjection"), glm::value_ptr(c.viewProjection));
    ds.Set(program.Uniform("uWords"), static_cast<int>(c.recordWord), static_cast<int>(c.mesh.clusterWord),
           static_cast<int>(2u * c.recordLimit), static_cast<int>(c.mesh.clusterCount));
    ds.Set(program.Uniform("uLimits"), static_cast<int>(c.carCount), static_cast<int>(c.mesh.partWord), 0, 0);
    ds.StorageBuffer(1u, work);
    ds.StorageBuffer(6u, mesh);
    ds.Blend(false);
    ds.DepthTest(true);
    ds.DepthWrite(true);
    ds.DepthCompare(VK_COMPARE_OP_LESS);
    // (Faces as the parts' draws take them: counter-clockwise front.)
    ds.Cull(VK_CULL_MODE_NONE, VK_FRONT_FACE_COUNTER_CLOCKWISE);
    vk::VertexInputState &input = ds.Vertices();
    input.Clear();
    input.indexBuffer = gpu.Handle(indices);
    input.indexOffset = 0u;
    input.indexType = VK_INDEX_TYPE_UINT32;
    ds.Topology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
    ds.DrawIndexedIndirect(gpu.Handle(work), (16u + phase * 8u) * 4u, 1u, 20u);
}

}  // namespace

// In the scene's colour pass: the clusters drawn into the cluster target
// (early, Hi-Z, late), then each pixel's cluster marked.
void Renderer::CrowdRasterVisibility(vk::DrawState &ds, vk::TextureId sceneDepth) {
    Crowd &c = *crowd_;
    Crowd::Raster &r = *c.rasterState;
    const vk::PassTarget scene = gpu_->CurrentTarget();
    const auto viewport = ds.CurrentViewport();
    const bool topOrigin = ds.IsTopOrigin();
    const vk::Image &depthImage = gpu_->ImageOf(sceneDepth);
    const std::uint32_t width = depthImage.Desc().width, height = depthImage.Desc().height;
    if (r.width != width || r.height != height) {
        if (r.idTexture != 0u) gpu_->DestroyTexture(r.idTexture);
        if (r.depthTexture != 0u) gpu_->DestroyTexture(r.depthTexture);
        vk::ImageDesc desc;
        desc.format = VK_FORMAT_R32_SFLOAT;
        desc.width = width;
        desc.height = height;
        desc.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        r.idTexture = gpu_->CreateTexture(desc, "crowd clusters");
        vk::SamplerDesc &sampling = gpu_->Sampling(r.idTexture);
        sampling.minFilter = sampling.magFilter = VK_FILTER_NEAREST;
        desc.format = depthImage.Desc().format;
        desc.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        r.depthTexture = gpu_->CreateTexture(desc, "crowd depth");
        vk::SamplerDesc &depthSampling = gpu_->Sampling(r.depthTexture);
        depthSampling.minFilter = depthSampling.magFilter = VK_FILTER_NEAREST;
        r.width = width;
        r.height = height;
    }
    // The world's depth, and no cluster yet.
    gpu_->CopyImage(gpu_->ImageOf(sceneDepth), 0u, 0u, 0, 0, gpu_->ImageOf(r.depthTexture), 0u, 0u, 0, 0, width, height,
                    VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT);
    gpu_->SetTarget(TextureTarget(*gpu_, r.idTexture, r.depthTexture));
    ds.Viewport(viewport.x, viewport.y, viewport.width, viewport.height);
    ds.ClearColor(0.0f, 0.0f, 0.0f, 0.0f, 0u);
    DrawPhase(*gpu_, ds, *r.ids, c, c.work, c.meshWords, r.indexBuffer, 0u);
    // The Hi-Z of the world and the early clusters; the late clusters.
    r.hiz->Build(r.depthTexture);
    Barrier(gpu_->Outside(), DrawStages, DrawAccess, ComputeStages, ComputeAccess);
    vk::DrawState &values = *c.kernels->values;
    CrowdValues(*r.late, 1u);
    vk::SamplerDesc point;
    point.magFilter = point.minFilter = VK_FILTER_NEAREST;
    point.compare = false;
    values.SetTexture(r.late->Sampler("uHiz"), r.hiz->Texture(), point);
    values.Set(r.late->Uniform("uHizInfo"), static_cast<int>(r.hiz->SourceWidth()), static_cast<int>(r.hiz->SourceHeight()),
               static_cast<int>(r.hiz->Levels()), 0);
    values.Set(r.late->Uniform("uViewport"), viewport.x, viewport.y, viewport.width, viewport.height);
    values.Set(r.late->Uniform("uDepth"), 0.0f, 1.0f, r.hiz->DepthMargin(), topOrigin ? 1.0f : 0.0f);
    values.Set(r.late->Uniform("uRecords"), static_cast<int>(c.recordWord), 0, 0, 0);
    values.StorageBuffer(5u, r.indexBuffer);
    CrowdDispatchIndirect(*r.late, 4u, 1u, true);
    CrowdDispatch(*r.phaseArgs, 1u, 1u);
    CrowdValues(*r.indices, 1u);
    values.Set(r.indices->Uniform("uRecords"), static_cast<int>(c.recordWord), 0, 0, 0);
    values.StorageBuffer(5u, r.indexBuffer);
    CrowdDispatchIndirect(*r.indices, 12u, 1u, true);
    Barrier(gpu_->Outside(), VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, DrawStages, DrawAccess);
    gpu_->SetTarget(TextureTarget(*gpu_, r.idTexture, r.depthTexture));
    ds.Viewport(viewport.x, viewport.y, viewport.width, viewport.height);
    DrawPhase(*gpu_, ds, *r.ids, c, c.work, c.meshWords, r.indexBuffer, 1u);
    // Each pixel's cluster.
    VkCommandBuffer commands = gpu_->Outside();
    Barrier(commands, DrawStages, DrawAccess, ComputeStages, ComputeAccess);
    gpu_->ImageOf(r.idTexture).Transition(commands, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    CrowdValues(*r.resolve, 0u);
    values.SetTexture(r.resolve->Sampler("uIds"), r.idTexture, point);
    values.Set(r.resolve->Uniform("uRecords"), static_cast<int>(c.recordWord), 0, 0, 0);
    values.Set(r.resolve->Uniform("uSize"), static_cast<int>(width), static_cast<int>(height), 0, 0);
    CrowdDispatch(*r.resolve, width * height, 0u, true);
    gpu_->SetTarget(scene);
}

}  // namespace foreverviewer
