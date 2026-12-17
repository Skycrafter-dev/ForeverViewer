// The crowd's light from the map (see crowd.h's Crowd::Light): every listed
// car lit as the local car is, from its own LightFromMap capture.
//
// The local car's capture (RenderLightFromMap) draws, from the car's top
// down to the depth range below it, the map's instances under the car
// (lit by their prelight, white with distance) into its atlas cell, whose
// reductions its programs sample. A crowd car takes the same capture at
// its own pose: before the off-scene passes, each listed car gets a cell of the
// crowd's atlas (List); each pairs with the scene's candidates its column
// reaches (Pairs: those RenderLightFromMap's tests would keep, found
// through a grid over X/Z); one counted multi-draw per vertex layout draws
// the pairs, each into its car's cell (the cell's edges as the viewport's,
// clip planes); each cell is reduced as the atlas is (Reduce: the same
// byte rounding) to the level the programs sample (by day the cell itself:
// level 0; at night its 2x2 level 5), and laid into the car's block of the
// sampled texture with what the local car's atlas holds a texel around it
// (the clamp at its top and left edges, its white cells on the others).
// The car's draws sample that texture, their LightFromMap rows made per
// car (crowd_glsl.h's ValuesMain): the local rows (in the car's frame)
// through the car's pose into its block.
//
// A cell has the local car's 64 texels a side where the programs sample it
// whole or at its first level; else 16 (TMUF's own cell when its atlas
// holds many vehicles: a grid of 8), whose reductions average fewer
// samples.

#include "app/viewer/crowd/crowd.h"
#include "app/viewer/draw/glsl_program.h"
#include "app/viewer/draw/render_targets.h"
#include "app/viewer/passes/off_scene.h"
#include "app/viewer/renderer_mesh.h"
#include "app/viewer/renderer_texture.h"
#include "app/viewer/vehicle/light_from_map_camera.h"
#include "app/viewer/vehicle_light_from_map.h"
#include "format/archive/archive_class_ids.h"

#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace foreverviewer {

using namespace crowd;

namespace {

// Words per candidate in the scene buffer: its model's rows (12), its
// prelight scale and offset (4), its prelight coordinates' index | vertex
// layout << 16, its first index, index count and vertex offset in the
// shared geometry, its box (centre, half extent; half x < 0: none), the
// first grid cell its box covers (x, z).
constexpr std::uint32_t CandidateWords = 30u;
// A candidate's chunks: runs of this many of its triangles, in its order, each with its
// world box (8 words: centre, half extent, first triangle, triangles).
constexpr std::uint32_t ChunkTriangles = 64u;
// The finest level a cell is drawn at (16 texels), the captures' and the
// pairs' caps (the captures' also by their textures' bytes).
constexpr std::uint32_t CoarsestCellLevel = 2u;
constexpr std::uint32_t CaptureCap = 1u << 16, PairCap = 1u << 22;
constexpr std::uint64_t CaptureBytes = 768ull << 20u;
// The cells a batch draws at most (CrowdLight; its rows of the atlas's).
constexpr std::uint32_t BatchCells = 4096u;

// Each listed car's capture (0: none, the white block: when they are full).
constexpr const char *List = R"glsl(
layout(std430, binding = 5) buffer Light { uint l[]; };
uniform uvec4 uLight;  // captures' room, the captures' word, z: the cars seen only, the listed cars' word
void main() {
    uint slot = Id();
    if (slot >= w[0]) return;
    uint capture = 0u;
    // (After the visibility: a car with no cluster or group seen draws
    // nothing, takes no capture.)
    if (uLight.z != 0u) {
        bool seen = bits[uWheelWords.y + slot] != 0u;
        for (uint i = 0u; i < uBits.w && !seen; ++i) seen = bits[uBits.x + slot * uBits.w + i] != 0u;
        if (!seen) {
            l[uLight.w + slot] = 0u;
            return;
        }
    }
    uint made = atomicAdd(l[0], 1u) + 1u;
    if (made < uLight.x) {
        capture = made;
        l[uLight.y + made] = slot;
    } else {
        Overflowed(32u);
    }
    l[uLight.w + slot] = capture;
}
)glsl";

// Per capture, the candidates its column reaches (RenderLightFromMap's
// test, in the car's frame: its X/Z extents widened by the raster offset
// and a margin; and its depth range, which the depth clips), each a pair
// and the pair's draw command (its candidate's triangles, one instance:
// the pair).
constexpr const char *Pairs = R"glsl(
layout(std430, binding = 5) buffer Light { uint l[]; };
layout(std430, binding = 7) readonly buffer Scene { uint g[]; };
uniform uvec4 uLight;     // captures' room, the captures' word, pairs' room, the pairs' word
uniform uvec4 uCommands;  // per vertex layout its commands' word; the active bits' word; candidates
uniform uvec4 uGrid;      // columns, rows, the grid's word, the moving candidates' word
uniform uvec4 uMoving;    // moving candidates
uniform vec4 uGridOrigin; // x, z, cell size
uniform vec4 uColumn;     // the capture's centre (x, z), reach (x, z)
uniform vec4 uDepth;      // near, far
uniform uvec4 uBatch;     // the batch's first capture, its captures
vec3 Gv(uint at) { return vec3(uintBitsToFloat(g[at]), uintBitsToFloat(g[at + 1u]), uintBitsToFloat(g[at + 2u])); }
bool Active(uint candidate) { return (l[uCommands.z + (candidate >> 5u)] & (1u << (candidate & 31u))) != 0u; }
// A box reaches the column (none: always).
bool ReachesBox(vec3 center, vec3 half_, vec3 p, vec4 q) {
    if (half_.x < 0.0) return true;
    vec4 inverse_ = vec4(-q.xyz, q.w);
    vec3 local = Rotate(inverse_, center - p);
    vec3 axisX = abs(Rotate(q, vec3(1.0, 0.0, 0.0))), axisY = abs(Rotate(q, vec3(0.0, 1.0, 0.0))),
         axisZ = abs(Rotate(q, vec3(0.0, 0.0, 1.0)));
    vec3 reach = vec3(dot(axisX, half_), dot(axisY, half_), dot(axisZ, half_));
    if (abs(local.x - uColumn.x) - reach.x > uColumn.z || abs(local.z - uColumn.y) - reach.z > uColumn.w) return false;
    // (Wholly above the capture's near plane or below its far one.)
    return -(local.y - reach.y) >= uDepth.x && -(local.y + reach.y) <= uDepth.y;
}
bool Reaches(uint candidate, vec3 p, vec4 q) {
    uint t = candidate * 30u;
    return ReachesBox(Gv(t + 20u), Gv(t + 23u), p, q);
}
void Pair(uint capture, uint candidate, uint firstIndex, uint indices) {
    uint pair = atomicAdd(l[3], 1u);
    if (pair >= uLight.z) { Overflowed(64u); return; }
    l[uLight.w + pair * 2u] = capture;
    l[uLight.w + pair * 2u + 1u] = candidate;
    uint t = candidate * 30u;
    uint layout_ = (g[t + 16u] >> 16u) & 1u;
    uint command = atomicAdd(l[1u + layout_], 1u);
    uint o = (layout_ == 0u ? uCommands.x : uCommands.y) + command * 5u;
    l[o] = indices;
    l[o + 1u] = 1u;
    l[o + 2u] = firstIndex;
    l[o + 3u] = g[t + 19u];
    l[o + 4u] = pair;
}
// A candidate whose box reaches the column paired with its triangles from
// its first chunk that reaches it to its last (in its own order: what lies
// between draws too, the draws' order kept); none: not paired.
void PairChunks(uint capture, uint candidate, vec3 p, vec4 q) {
    uint t = candidate * 30u;
    uint chunks = g[t + 29u];
    if (chunks == 0u) { Pair(capture, candidate, g[t + 17u], g[t + 18u]); return; }
    uint first = 0xffffffffu, last = 0u;
    for (uint k = 0u; k < chunks; ++k) {
        uint e = g[t + 28u] + k * 8u;
        if (!ReachesBox(Gv(e), Gv(e + 3u), p, q)) continue;
        first = min(first, k);
        last = k;
    }
    if (first == 0xffffffffu) return;
    uint begin = g[g[t + 28u] + first * 8u + 6u], end = g[g[t + 28u] + last * 8u + 6u] + g[g[t + 28u] + last * 8u + 7u];
    Pair(capture, candidate, g[t + 17u] + begin * 3u, (end - begin) * 3u);
}
ivec2 CellOf(vec2 xz) {
    ivec2 cell = ivec2(floor((xz - uGridOrigin.xy) / uGridOrigin.z));
    return clamp(cell, ivec2(0), ivec2(int(uGrid.x) - 1, int(uGrid.y) - 1));
}
void main() {
    // (32 threads a capture, each a 32nd of its candidates.)
    uint lane = Id() & 31u, local = Id() >> 5u;
    uint capture = uBatch.x + local;
    if (local >= uBatch.y || capture == 0u || capture > l[0] || capture >= uLight.x) return;
    uint car, level; vec3 p; vec4 q;
    Listed(l[uLight.y + capture], car, level, p, q);
    // The column's box in the world, and its grid cells.
    vec3 lo = vec3(uColumn.x - uColumn.z, -uDepth.y, uColumn.y - uColumn.w);
    vec3 hi = vec3(uColumn.x + uColumn.z, -uDepth.x, uColumn.y + uColumn.w);
    vec3 center = p + Rotate(q, (lo + hi) * 0.5), half_ = (hi - lo) * 0.5;
    vec3 ax = abs(Rotate(q, vec3(1.0, 0.0, 0.0))), ay = abs(Rotate(q, vec3(0.0, 1.0, 0.0))),
         az = abs(Rotate(q, vec3(0.0, 0.0, 1.0)));
    vec3 reach = ax * half_.x + ay * half_.y + az * half_.z;
    ivec2 first = CellOf(center.xz - reach.xz), last = CellOf(center.xz + reach.xz);
    for (int z = first.y; z <= last.y; ++z) {
        for (int x = first.x; x <= last.x; ++x) {
            uint cell = uGrid.z + (uint(z) * uGrid.x + uint(x)) * 2u;
            uint list = g[cell], count = g[cell + 1u];
            for (uint i = lane; i < count; i += 32u) {
                uint candidate = g[list + i];
                // (Once: in the first cell both it and the column cover.)
                uint t = candidate * 30u;
                if (uint(x) != max(g[t + 26u], uint(first.x)) || uint(z) != max(g[t + 27u], uint(first.y))) continue;
                if (Active(candidate) && Reaches(candidate, p, q)) PairChunks(capture, candidate, p, q);
            }
        }
    }
    for (uint i = lane; i < uMoving.x; i += 32u) {
        uint candidate = g[uGrid.w + i];
        if (Active(candidate) && Reaches(candidate, p, q)) Pair(capture, candidate, g[candidate * 30u + 17u], g[candidate * 30u + 18u]);
    }
}
)glsl";

// Per texel of a block (block 0: white), as the local car's atlas holds
// it at the sampled level (NativeLightFromMapMipByte's levels from the
// cell's): around the car's cell (its first, top-left), the atlas's edge
// clamped on the top and left, its other (white) cells on the others.
constexpr const char *Reduce = R"glsl(
layout(std430, binding = 5) readonly buffer Light { uint l[]; };
layout(rgba8, binding = 0) writeonly uniform image2D uSampledImage;
uniform sampler2D uAtlas;
uniform uvec4 uReduce;   // cells a row, the cell's level, the sampled level, captures' room
uniform uvec4 uSampled;  // blocks a row, the cell's texels at the sampled level, the texture's width, the cell's texels
uniform uvec4 uBatch;    // the batch's first capture, its captures, its first row (of cells and of blocks)
uint MipByte(uint sum, uint sourceLevel) {
    uint quotient = sum / 4u, remainder = sum % 4u;
    if (sourceLevel == 4u) return remainder > 2u || (remainder == 2u && (quotient & 1u) != 0u) ? quotient + 1u : quotient;
    return remainder > 2u ? quotient + 1u : quotient;
}
void main() {
    uint n = uSampled.y, block = n + 2u;
    uint id = Id(), capture = uBatch.x + id / (block * block), at = id % (block * block);
    if (id / (block * block) >= uBatch.y || capture > min(l[0], uReduce.w - 1u)) return;
    uint bx = at % block, by = at / block;
    // (The atlas's texel, clamped to it: the car's cell is x < n, y >= n.)
    uint ax = uint(clamp(int(bx) - 1, 0, int(2u * n) - 1)), ay = uint(clamp(int(n + by) - 1, 0, int(2u * n) - 1));
    uvec4 value = uvec4(255u);
    if (capture != 0u && ax < n && ay >= n) {
        uint footprint = 1u << (uReduce.z - uReduce.y);
        ivec2 origin = ivec2(int((capture % uReduce.x) * uSampled.w + ax * footprint),
                             int((capture / uReduce.x - uBatch.z) * uSampled.w + (ay - n) * footprint));
        uvec4 texels[64];
        for (uint y = 0u; y < footprint; ++y)
            for (uint x = 0u; x < footprint; ++x)
                texels[y * footprint + x] = uvec4(round(texelFetch(uAtlas, origin + ivec2(int(x), int(y)), 0) * 255.0));
        uint side = footprint;
        for (uint level = uReduce.y; level < uReduce.z; ++level) {
            uint half_ = side / 2u;
            for (uint y = 0u; y < half_; ++y)
                for (uint x = 0u; x < half_; ++x) {
                    uvec4 sum = texels[(2u * y) * side + 2u * x] + texels[(2u * y) * side + 2u * x + 1u] +
                            texels[(2u * y + 1u) * side + 2u * x] + texels[(2u * y + 1u) * side + 2u * x + 1u];
                    texels[y * half_ + x] = uvec4(MipByte(sum.x, level), MipByte(sum.y, level), MipByte(sum.z, level),
                                                  MipByte(sum.w, level));
                }
            side = half_;
        }
        value = texels[0];
    }
    imageStore(uSampledImage, ivec2(int((capture % uSampled.x) * block + bx), int((capture / uSampled.x) * block + by)),
               vec4(value) / 255.0);
}
)glsl";

// A pair's candidate into its car's cell, as light_from_map.vert and .frag
// draw it into the local car's.
constexpr const char *CaptureVertex = R"glsl(#version 450
layout(location = 0) in vec3 aPosition;
layout(location = 3) in vec2 aUv;
layout(location = 5) in vec2 aUv1;
layout(location = 7) in vec2 aUv2;
layout(std430) readonly buffer Light { uint l[]; };
layout(std430) readonly buffer Scene { uint g[]; };
layout(std430) readonly buffer Work { uint w[]; };
uniform vec4 uCameraCenterHalf;
uniform vec2 uCameraDepthCenterHalf;
uniform vec2 uCameraToWhite;
uniform vec2 uRasterOffset;
uniform uvec4 uCapture;  // cells a row, the captures' word, the pairs' word
uniform uvec4 uBatch;    // the batch's first row, its rows
layout(location = 0) out vec2 vPreLightUv;
layout(location = 1) out float vToWhite;
vec3 Rotate(vec4 q, vec3 v) { return v + 2.0 * cross(q.xyz, cross(q.xyz, v) + q.w * v); }
vec4 Gv4(uint at) { return vec4(uintBitsToFloat(g[at]), uintBitsToFloat(g[at + 1u]), uintBitsToFloat(g[at + 2u]), uintBitsToFloat(g[at + 3u])); }
void main() {
    uint pair = uint(gl_InstanceIndex);
    uint capture = l[uCapture.z + pair * 2u], t = l[uCapture.z + pair * 2u + 1u] * 30u;
    uint o = 256u + l[uCapture.y + capture] * 12u;
    vec3 p = vec3(uintBitsToFloat(w[o]), uintBitsToFloat(w[o + 1u]), uintBitsToFloat(w[o + 2u]));
    vec4 q = vec4(uintBitsToFloat(w[o + 4u]), uintBitsToFloat(w[o + 5u]), uintBitsToFloat(w[o + 6u]), uintBitsToFloat(w[o + 7u]));
    vec4 r0 = Gv4(t), r1 = Gv4(t + 4u), r2 = Gv4(t + 8u);
    vec4 position = vec4(aPosition, 1.0);
    vec3 world = vec3(dot(r0, position), dot(r1, position), dot(r2, position));
    vec3 vehicleLocal = Rotate(vec4(-q.xyz, q.w), world - p);
    vec2 ndc = vec2(-(vehicleLocal.x - uCameraCenterHalf.x) / uCameraCenterHalf.z,
                    (vehicleLocal.z - uCameraCenterHalf.y) / uCameraCenterHalf.w);
    ndc += uRasterOffset;
    float cameraDepth = -vehicleLocal.y;
    float depth = (cameraDepth - uCameraDepthCenterHalf.x) / uCameraDepthCenterHalf.y;
    // (The cell's edges, as its viewport's.)
    gl_ClipDistance[0] = ndc.x + 1.0;
    gl_ClipDistance[1] = 1.0 - ndc.x;
    gl_ClipDistance[2] = ndc.y + 1.0;
    gl_ClipDistance[3] = 1.0 - ndc.y;
    vec2 cell = vec2(float(capture % uCapture.x), float(capture / uCapture.x - uBatch.x));
    gl_Position = vec4((cell * 2.0 + 1.0 + ndc) / vec2(float(uCapture.x), float(uBatch.y)) - 1.0, depth, 1.0);
    uint uvIndex = g[t + 16u] & 0xffffu;
    vec2 preLightSource = uvIndex == 1u ? aUv1 : (uvIndex == 2u ? aUv2 : aUv);
    vec4 scaleOffset = Gv4(t + 12u);
    vec2 nativePreLightUv = preLightSource * scaleOffset.xy + scaleOffset.zw;
    vPreLightUv = vec2(nativePreLightUv.x, 1.0 - nativePreLightUv.y);
    vToWhite = cameraDepth * uCameraToWhite.x + uCameraToWhite.y;
}
)glsl";
constexpr const char *CaptureFragment = R"glsl(#version 450
uniform sampler2D uPreLightTexture;
layout(location = 0) in vec2 vPreLightUv;
layout(location = 1) in float vToWhite;
layout(location = 0) out vec4 fragColor;
void main() {
    vec3 preLight = texture(uPreLightTexture, vPreLightUv).rgb;
    float toWhite = clamp(vToWhite, 0.0, 1.0);
    fragColor = vec4(mix(preLight, vec3(1.0), toWhite), 1.0);
}
)glsl";

}  // namespace

void Renderer::CrowdLightRelease() {
    if (!crowd_ || !crowd_->light) return;
    Crowd::Light &light = *crowd_->light;
    if (gpu_ != nullptr) {
        for (const vk::BufferId buffer : {light.table, light.words, light.staging})
            if (buffer != 0u) gpu_->DestroyBuffer(buffer);
        for (const vk::TextureId texture : {light.atlas, light.depth, light.sampled})
            if (texture != 0u) gpu_->DestroyTexture(texture);
    }
    crowd_->light.reset();
}

// The scene's candidates and grid, the programs, the atlas and the sampled
// texture (once per scene, and again when the captures or pairs grow).
bool Renderer::CrowdLightPrepare(const OffSceneFrame &frame) {
    Crowd &c = *crowd_;
    if (c.light && c.light->scene == scene_.get() && c.light->made) return true;
    if (c.light && c.light->scene == scene_.get() && c.light->said) return false;
    CrowdLightRelease();
    c.light = std::make_shared<Crowd::Light>();
    Crowd::Light &light = *c.light;
    light.scene = scene_.get();
    const auto refuse = [&](const std::string &why) {
        std::fprintf(stderr, "crowd: not drawn: the cars' light from the map: %s\n", why.c_str());
        light.said = true;
        c.failed = true;
        return false;
    };
    // Which of the car's draws sample the atlas, and the level they read
    // (as instance_draw.cpp binds the sampler).
    std::optional<std::uint32_t> level;
    const auto samples = [&](std::uint32_t instanceIndex) {
        const auto &bitmaps = scene_->materials[scene_->instances[instanceIndex].materialIndex].bitmaps;
        const auto bitmap = std::find_if(bitmaps.begin(), bitmaps.end(),
                                         [](const auto &candidate) { return candidate.samplerName == "LightFromMap"; });
        if (bitmap == bitmaps.end()) return false;
        const std::uint32_t at = static_cast<std::uint32_t>(NativeLightFromMapSamplerMinLod(
                bitmap->archivedSamplerFlags, !mood_.vehicleRgbLightFromMap,
                VehicleLightFromMapAtlasSize / frame.lightFromMapAtlasGrid));
        if (level && *level != at) light.said = true;
        level = at;
        return true;
    };
    for (const std::uint32_t instance : c.partInstances) light.opaque = samples(instance) || light.opaque;
    for (const Crowd::GlassPart &part : c.glass) light.glass = samples(part.instance) || light.glass;
    if (light.said) return refuse("its parts sample different levels of the atlas");
    if (!light.opaque && !light.glass) {
        // (Nothing samples it: no capture.)
        light.made = true;
        return true;
    }
    if (*level > 5u) return refuse("its programs sample the atlas coarser than a cell's 2x2 level");
    light.level = *level;
    light.cellLevel = std::min(light.level, CoarsestCellLevel);
    light.cell = 64u >> light.cellLevel;
    light.texels = 64u >> light.level;
    if (!gpu_->GetDevice().Capabilities().drawIndirectCount) return refuse("the device has no counted draws");
    // The candidates (RenderLightFromMap's), each drawn as it draws one.
    UpdateLightFromMapCandidates();
    std::vector<std::uint32_t> table;
    std::vector<std::array<float, 6>> boxes;
    std::vector<std::pair<std::uint32_t, std::array<std::uint32_t, 8>>> chunks;
    for (const std::uint32_t index : lightFromMap_.candidates) {
        const auto &instance = scene_->instances[index];
        const Mesh &mesh = geometry_.meshes[instance.meshIndex];
        const std::array<float, 4> identity{1.0f, 1.0f, 0.0f, 0.0f};
        const std::array<float, 4> &mapping = index < preLightMappings_.size() ? preLightMappings_[index] : identity;
        int uvIndex = materials_.preLightUvIndices[instance.materialIndex];
        if (uvIndex < 0 || uvIndex > 2 || (uvIndex == 1 && !mesh.hasUv1) || (uvIndex == 2 && !mesh.hasUv2)) uvIndex = 0;
        const bool generated = lightMap_.texture != 0u && materials_.hasPreLightGen[instance.materialIndex] &&
                mapping[0] > 0.0f && mapping[1] > 0.0f;
        const std::int32_t archived = materials_.lightingTextureIndices[instance.materialIndex];
        const bool archivedDraws = !generated && archived >= 0 && static_cast<std::size_t>(archived) < textures_.size() &&
                textures_[static_cast<std::size_t>(archived)].name != 0u && mesh.hasUv1;
        if (!generated && !archivedDraws) continue;  // (RenderLightFromMap draws neither.)
        if (!generated) return refuse("an instance's prelight is an archived image");
        if (!mesh.shared || mesh.sprite || mesh.spritePositionStream) return refuse("an instance is not in the shared geometry");
        if (materials_.modes[instance.materialIndex] == 37 && mesh.subVisualCount > 1u)
            return refuse("an instance's sub-visuals are animated");
        // (Its model: static where it has a box.)
        const glm::mat4 model = frame.poses.Model(instance);
        const std::uint32_t first = static_cast<std::uint32_t>(table.size());
        table.resize(table.size() + CandidateWords, 0u);
        float *words = reinterpret_cast<float *>(&table[first]);
        for (int row = 0; row < 3; ++row)
            for (int column = 0; column < 4; ++column) words[row * 4 + column] = model[column][row];
        std::memcpy(&words[12], mapping.data(), sizeof mapping);
        table[first + 16u] = static_cast<std::uint32_t>(uvIndex) | (mesh.packedColor ? 1u : 0u) << 16u;
        table[first + 17u] = mesh.sharedFirstIndex;
        table[first + 18u] = mesh.indexCount;
        table[first + 19u] = mesh.sharedFirstVertex;
        const auto &box = instanceWorldBoxes_[index];
        if (box[3] >= 0.0f) {
            for (int k = 0; k < 6; ++k) words[20 + k] = box[static_cast<std::size_t>(k)];
        } else {
            words[23] = -1.0f;
            light.movingCandidates.push_back(static_cast<std::uint32_t>(light.instances.size()));
        }
        boxes.push_back(box);
        // (Its chunks, where it is static and has more than two.)
        const auto &source = scene_->meshes[instance.meshIndex];
        const std::size_t triangles = source.indices.size() / 3u;
        if (box[3] >= 0.0f && triangles > 2u * ChunkTriangles && source.indices.size() == mesh.indexCount) {
            const std::uint32_t candidate = static_cast<std::uint32_t>(light.instances.size());
            for (std::size_t from = 0u; from < triangles; from += ChunkTriangles) {
                const std::size_t to = std::min(triangles, from + ChunkTriangles);
                glm::vec3 lo(1.0e30f), hi(-1.0e30f);
                for (std::size_t i = from * 3u; i < to * 3u; ++i) {
                    const std::uint32_t v = source.indices[i];
                    if (v >= source.vertices.size()) continue;
                    const glm::vec3 world = glm::vec3(model * glm::vec4(source.vertices[v].position.x, source.vertices[v].position.y, source.vertices[v].position.z, 1.0f));
                    lo = glm::min(lo, world);
                    hi = glm::max(hi, world);
                }
                // (A millimetre more: the GPU's rounding.)
                const glm::vec3 center = (lo + hi) * 0.5f, half = (hi - lo) * 0.5f + 0.001f;
                std::array<std::uint32_t, 8> entry{};
                std::memcpy(&entry[0], &center.x, 12u);
                std::memcpy(&entry[3], &half.x, 12u);
                entry[6] = static_cast<std::uint32_t>(from);
                entry[7] = static_cast<std::uint32_t>(to - from);
                chunks.push_back({candidate, entry});
            }
        }
        light.instances.push_back(index);
    }
    light.candidates = static_cast<std::uint32_t>(light.instances.size());
    if (light.candidates == 0u) {
        // (No instance draws into a capture: every car's is the local
        // car's, white.)
        light.opaque = light.glass = false;
        light.made = true;
        return true;
    }
    // The grid over X/Z: per cell the candidates whose box covers it.
    glm::vec2 low(1.0e30f), high(-1.0e30f);
    for (const auto &box : boxes) {
        if (box[3] < 0.0f) continue;
        low = glm::min(low, glm::vec2(box[0] - box[3], box[2] - box[5]));
        high = glm::max(high, glm::vec2(box[0] + box[3], box[2] + box[5]));
    }
    if (low.x > high.x) low = high = glm::vec2(0.0f);
    light.gridCell = 32.0f;
    light.gridOrigin = glm::vec3(low.x, 0.0f, low.y);
    light.gridColumns = std::clamp(static_cast<std::uint32_t>(std::floor((high.x - low.x) / light.gridCell)) + 1u, 1u, 1024u);
    light.gridRows = std::clamp(static_cast<std::uint32_t>(std::floor((high.y - low.y) / light.gridCell)) + 1u, 1u, 1024u);
    const auto cellOf = [&](float x, float z) {
        return glm::ivec2(std::clamp(static_cast<int>(std::floor((x - low.x) / light.gridCell)), 0,
                                     static_cast<int>(light.gridColumns) - 1),
                          std::clamp(static_cast<int>(std::floor((z - low.y) / light.gridCell)), 0,
                                     static_cast<int>(light.gridRows) - 1));
    };
    std::vector<std::vector<std::uint32_t>> cells(static_cast<std::size_t>(light.gridColumns) * light.gridRows);
    for (std::uint32_t candidate = 0u; candidate < light.candidates; ++candidate) {
        const auto &box = boxes[candidate];
        if (box[3] < 0.0f) continue;
        // (As the GPU finds a box's cells: from the same floats.)
        const float *words = reinterpret_cast<const float *>(&table[candidate * CandidateWords]);
        const glm::ivec2 first = cellOf(words[20] - words[23], words[22] - words[25]);
        const glm::ivec2 last = cellOf(words[20] + words[23], words[22] + words[25]);
        table[candidate * CandidateWords + 26u] = static_cast<std::uint32_t>(first.x);
        table[candidate * CandidateWords + 27u] = static_cast<std::uint32_t>(first.y);
        for (int z = first.y; z <= last.y; ++z)
            for (int x = first.x; x <= last.x; ++x)
                cells[static_cast<std::size_t>(z) * light.gridColumns + static_cast<std::size_t>(x)].push_back(candidate);
    }
    light.gridWord = static_cast<std::uint32_t>(table.size());
    table.resize(table.size() + cells.size() * 2u, 0u);
    for (std::size_t cell = 0u; cell < cells.size(); ++cell) {
        table[light.gridWord + cell * 2u] = static_cast<std::uint32_t>(table.size());
        table[light.gridWord + cell * 2u + 1u] = static_cast<std::uint32_t>(cells[cell].size());
        table.insert(table.end(), cells[cell].begin(), cells[cell].end());
    }
    light.movingWord = static_cast<std::uint32_t>(table.size());
    light.moving = static_cast<std::uint32_t>(light.movingCandidates.size());
    table.insert(table.end(), light.movingCandidates.begin(), light.movingCandidates.end());
    // The chunks, each candidate's consecutive; its words 28, 29: the first's
    // word and their count.
    for (std::size_t i = 0u; i < chunks.size(); ++i) {
        const std::uint32_t candidate = chunks[i].first;
        if (table[candidate * CandidateWords + 29u] == 0u) table[candidate * CandidateWords + 28u] = static_cast<std::uint32_t>(table.size());
        ++table[candidate * CandidateWords + 29u];
        table.insert(table.end(), chunks[i].second.begin(), chunks[i].second.end());
    }
    const std::uint64_t range = gpu_->GetDevice().Capabilities().maxStorageBufferRange;
    if (table.size() * 4u > range) return refuse("its scene's instances are more than the device's storage buffers hold");
    light.table = gpu_->CreateBuffer(std::max<std::size_t>(table.size(), 1u) * 4u,
                                     VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                     vk::MemoryUse::Device, table.data());
    // (A capture's bytes: its block's; a batch's cells (colour and depth) and
    // staging aside. And the sampled texture's side within the device's.)
    const std::uint64_t blockBytes = static_cast<std::uint64_t>(light.texels + 2u) * (light.texels + 2u) * 4u;
    const std::uint64_t batchBytes = static_cast<std::uint64_t>(BatchCells) * (light.cell * light.cell * 8u + blockBytes);
    const std::uint32_t sideBlocks = gpu_->GetDevice().Capabilities().maxImageDimension2D / (light.texels + 2u);
    light.captureCap = static_cast<std::uint32_t>(std::min<std::uint64_t>(
            {CaptureCap, (CaptureBytes - std::min(CaptureBytes, batchBytes)) / blockBytes,
             static_cast<std::uint64_t>(sideBlocks) * sideBlocks}));
    if (light.captureLimit == 0u) light.captureLimit = std::min({c.carCount + 1u, 1024u, light.captureCap});
    if (light.pairLimit == 0u) light.pairLimit = 1u << 18;
    // The programs.
    std::string error;
    light.list = BuildKernel(*gpu_, "crowd light list", List);
    light.pairs = BuildKernel(*gpu_, "crowd light pairs", Pairs);
    light.reduce = BuildKernel(*gpu_, "crowd light reduce", Reduce);
    light.capture = BuildGlslProgram(*gpu_, CaptureVertex, CaptureFragment, "crowd light capture", &error);
    if (!light.list || !light.pairs || !light.reduce || !light.capture)
        return refuse("its programs: " + error);
    light.made = true;
    return true;
}

// The captures' room: the words, the atlas and the sampled texture for
// light.captureLimit captures and light.pairLimit pairs.
bool Renderer::CrowdLightRoom() {
    vk::Gpu &gpu = *gpu_;
    Crowd &c = *crowd_;
    Crowd::Light &light = *c.light;
    for (const vk::BufferId buffer : {light.words, light.staging})
        if (buffer != 0u) gpu.DestroyBuffer(buffer);
    for (const vk::TextureId texture : {light.atlas, light.depth, light.sampled})
        if (texture != 0u) gpu.DestroyTexture(texture);
    light.columns = 1u;
    while (light.columns * light.columns < light.captureLimit) ++light.columns;
    light.blocks = light.columns;
    light.slotWord = 4u;
    light.captureWord = light.slotWord + c.carCount;
    light.pairWord = light.captureWord + light.captureLimit;
    light.commandWord = {light.pairWord + light.pairLimit * 2u, light.pairWord + light.pairLimit * 7u};
    light.activeWord = light.pairWord + light.pairLimit * 12u;
    const std::uint64_t words = static_cast<std::uint64_t>(light.activeWord) + (light.candidates + 31u) / 32u;
    if (words * 4u > gpu.GetDevice().Capabilities().maxStorageBufferRange) return false;
    light.words = gpu.CreateBuffer(words * 4u,
                                   VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT |
                                           VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                   vk::MemoryUse::Device, nullptr);
    // (The atlas holds a batch of rows of cells, reused per batch: CrowdLight.)
    light.batchRows = std::clamp(BatchCells / light.columns, 1u, light.columns);
    const std::uint32_t side = light.columns * light.cell, batchSide = light.batchRows * light.cell;
    light.atlas = CreateRenderTexture(gpu, VK_FORMAT_R8G8B8A8_UNORM, side, batchSide, VK_FILTER_NEAREST,
                                      VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, "crowd light atlas");
    light.depth = CreateRenderTexture(gpu, Depth24Format(gpu.GetDevice()), side, batchSide, VK_FILTER_NEAREST,
                                      VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, "crowd light depth");
    const std::uint32_t sampledSide = light.blocks * (light.texels + 2u);
    vk::ImageDesc desc;
    desc.format = VK_FORMAT_R8G8B8A8_UNORM;
    desc.width = desc.height = sampledSide;
    desc.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT;
    light.sampled = gpu.CreateTexture(desc, "crowd light");
    // (The reduction writes the blocks into it: no staging.)
    light.staging = 0u;
    return true;
}

// The texture index the cars' draws sample their blocks by (their
// LightFromMap samplers'): bilinear, clamped, one level.
std::uint32_t Renderer::CrowdLightIndex(vk::DrawState &ds) const {
    const Crowd::Light &light = *crowd_->light;
    vk::SamplerDesc sampler;
    sampler.minFilter = sampler.magFilter = VK_FILTER_LINEAR;
    sampler.mipmaps = false;
    sampler.addressU = sampler.addressV = sampler.addressW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    return ds.BindlessIndex(light.sampled, &sampler, 0u);
}

// Once the cars are listed, before the off-scene passes start (they may
// record on their own thread, while nothing the frame thread makes or
// drops may change: textures, buffers, programs): every listed car's
// capture made and reduced into its block (the draw state and target left
// as they were).
// Before the off-scene passes: the captures noted for after the crowd's
// visibility (CrowdVisibility; FOREVERVIEWER_CROWD_LIGHT_EARLY: now, every
// listed car's).
void Renderer::CrowdLightLater(vk::DrawState &ds, const OffSceneFrame &frame) {
    // (And whether the crowd's shadows wait for the camera's rays too:
    // CrowdShadowsLate.)
    crowd_->sunLate = CrowdSunLatePlanned();
    crowd_->sunLateBaseEarly = crowd_->sunLate && !lists_.classifiedLists.water.empty();
    crowd_->sunFrame = &frame;
    static const bool early = std::getenv("FOREVERVIEWER_CROWD_LIGHT_EARLY") != nullptr;
    if (early) {
        CrowdLight(ds, frame);
        return;
    }
    if (crowd_->light) crowd_->light->ready = false;
    crowd_->lightFrame = &frame;
}

void Renderer::CrowdLight(vk::DrawState &ds, const OffSceneFrame &frame) {
    Crowd &c = *crowd_;
    if (c.light) c.light->ready = false;
    if (!crowdOptions_.ownLightFromMap) {
        CrowdLightRelease();
        return;
    }
    if (!c.culled || c.failed || !frame.hasLightFromMap || !CrowdLightPrepare(frame)) return;
    Crowd::Light &light = *c.light;
    if (!light.opaque && !light.glass) return;
    struct Kept {
        vk::DrawState &ds;
        const vk::DrawState::Saved saved;
        const vk::VertexInputState input;
        ~Kept() {
            ds.Vertices() = input;
            ds.Restore(saved);
        }
    } kept{ds, ds.Save(), ds.Vertices()};
    // (The captures or pairs that overflowed a few frames ago grow:
    // CrowdCull notes it.)
    if (light.words != 0u && light.overflow != 0u) {
        const std::uint32_t captures = std::min(light.captureLimit * ((light.overflow & 32u) ? 2u : 1u), light.captureCap);
        const std::uint32_t pairs = std::min(light.pairLimit * ((light.overflow & 64u) ? 2u : 1u), PairCap);
        light.overflow = 0u;
        if (captures != light.captureLimit || pairs != light.pairLimit) {
            light.captureLimit = captures;
            light.pairLimit = pairs;
            if (std::getenv("FOREVERVIEWER_CROWD_MEMORY") != nullptr)
                std::fprintf(stderr, "crowd: the light's lists grow to %u captures, %u pairs\n", captures, pairs);
            if (!CrowdLightRoom()) light.words = 0u;
        } else if (!light.said) {
            std::fprintf(stderr, "crowd: the cars' light from the map is incomplete: more cars or pairs than it holds\n");
            light.said = true;
        }
    }
    if (light.words == 0u && !CrowdLightRoom()) {
        if (!light.said) std::fprintf(stderr, "crowd: the cars' light from the map: its lists are more than the device's storage buffers hold\n");
        light.said = true;
        return;
    }
    if (!light.values) light.values = std::make_unique<vk::DrawState>(*gpu_);
    vk::DrawState &values = *light.values;
    VkCommandBuffer commands = gpu_->Outside();
    // (Last frame's draws and reductions read the words.)
    Barrier(commands, DrawStages | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, DrawAccess,
            VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
    vkCmdFillBuffer(commands, gpu_->Handle(light.words), 0u, 16u, 0u);
    // The candidates that may draw this frame, and the moving ones' models
    // (they have no box: every column reaches them).
    {
        std::vector<std::uint32_t> active((light.candidates + 31u) / 32u, 0u);
        for (std::uint32_t candidate = 0u; candidate < light.candidates; ++candidate)
            if (frame.visibility.VisibleMipsActive(scene_->instances[light.instances[candidate]]))
                active[candidate >> 5u] |= 1u << (candidate & 31u);
        if (!active.empty())
            vkCmdUpdateBuffer(commands, gpu_->Handle(light.words), static_cast<VkDeviceSize>(light.activeWord) * 4u,
                              active.size() * 4u, active.data());
        for (const std::uint32_t candidate : light.movingCandidates) {
            const glm::mat4 model = frame.poses.Model(scene_->instances[light.instances[candidate]]);
            float rows[12];
            for (int row = 0; row < 3; ++row)
                for (int column = 0; column < 4; ++column) rows[row * 4 + column] = model[column][row];
            vkCmdUpdateBuffer(commands, gpu_->Handle(light.table),
                              static_cast<VkDeviceSize>(candidate) * CandidateWords * 4u, sizeof rows, rows);
        }
    }
    Barrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, ComputeStages | DrawStages,
            ComputeAccess | DrawAccess);
    // The captures.
    CrowdValues(*light.list, 0u, &values);
    values.StorageBuffer(5u, light.words);
    static const bool early = std::getenv("FOREVERVIEWER_CROWD_LIGHT_EARLY") != nullptr;
    values.Set(light.list->Uniform("uLight"), static_cast<int>(light.captureLimit), static_cast<int>(light.captureWord),
               early ? 0 : 1, static_cast<int>(light.slotWord));
    CrowdDispatch(*light.list, c.carCount, 0u, true, &values);
    Barrier(gpu_->Outside(), VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, ShaderAccess, ComputeStages, ComputeAccess);
    CrowdSubmit();
    // Per batch of `batchRows` rows of cells (the atlas's, reused): its
    // captures' pairs, their cells drawn, reduced into their blocks.
    const LightFromMapCamera camera = MakeLightFromMapCamera(frame.vehicle, frame.lightFromMapAtlasGrid,
                                                             lightFromMap_.objectYRange);
    const auto offset = NativeLightFromMapRasterOffset(light.cell);
    const vk::PassTarget scene = gpu_->CurrentTarget();
    const auto viewport = ds.CurrentViewport();
    const std::uint32_t block = light.texels + 2u;
    const std::uint32_t rowsUsed = (light.captureLimit + light.columns - 1u) / light.columns;
    for (std::uint32_t firstRow = 0u; firstRow < rowsUsed; firstRow += light.batchRows) {
        const std::uint32_t rows = std::min(light.batchRows, rowsUsed - firstRow);
        const std::uint32_t firstCapture = firstRow * light.columns, captures = rows * light.columns;
        commands = gpu_->Outside();
        if (firstRow != 0u) {
            // (The last batch's draws read the pairs and commands; its copy
            // the staging.)
            Barrier(commands, DrawStages | ComputeStages | VK_PIPELINE_STAGE_TRANSFER_BIT,
                    DrawAccess | ComputeAccess | VK_ACCESS_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                    VK_ACCESS_TRANSFER_WRITE_BIT);
            vkCmdFillBuffer(commands, gpu_->Handle(light.words), 4u, 12u, 0u);
            Barrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, ComputeStages, ComputeAccess);
        }
        // The pairs.
        {
            vk::Program &program = *light.pairs;
            CrowdValues(program, 0u, &values);
            values.StorageBuffer(5u, light.words);
            values.StorageBuffer(7u, light.table);
            values.Set(program.Uniform("uLight"), static_cast<int>(light.captureLimit), static_cast<int>(light.captureWord),
                       static_cast<int>(light.pairLimit), static_cast<int>(light.pairWord));
            values.Set(program.Uniform("uCommands"), static_cast<int>(light.commandWord[0]),
                       static_cast<int>(light.commandWord[1]), static_cast<int>(light.activeWord),
                       static_cast<int>(light.candidates));
            values.Set(program.Uniform("uGrid"), static_cast<int>(light.gridColumns), static_cast<int>(light.gridRows),
                       static_cast<int>(light.gridWord), static_cast<int>(light.movingWord));
            values.Set(program.Uniform("uMoving"), static_cast<int>(light.moving), 0, 0, 0);
            values.Set(program.Uniform("uGridOrigin"), light.gridOrigin.x, light.gridOrigin.z, light.gridCell, 0.0f);
            // (RenderLightFromMap's column test: its extents widened.)
            const float reachX = camera.centerHalf.z * (1.0f + std::abs(offset[0]) + 0.01f) + 0.05f;
            const float reachZ = camera.centerHalf.w * (1.0f + std::abs(offset[1]) + 0.01f) + 0.05f;
            values.Set(program.Uniform("uColumn"), camera.centerHalf.x, camera.centerHalf.y, reachX, reachZ);
            values.Set(program.Uniform("uDepth"), camera.nearDistance, camera.farDistance, 0.0f, 0.0f);
            values.Set(program.Uniform("uBatch"), static_cast<int>(firstCapture), static_cast<int>(captures), 0, 0);
            CrowdDispatch(program, captures * 32u, 0u, true, &values);
        }
        Barrier(gpu_->Outside(), VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, DrawStages, DrawAccess);
        // The cells drawn.
        gpu_->SetTarget(TextureTarget(*gpu_, light.atlas, light.depth));
        ds.Viewport(0.0f, 0.0f, static_cast<float>(light.columns * light.cell), static_cast<float>(rows * light.cell));
        ds.Scissor(false);
        ds.ClearColor(1.0f, 1.0f, 1.0f, 1.0f);
        ds.ClearDepthStencil(true, 1.0f);
        ds.UseProgram(light.capture.get());
        const vk::Program &program = *light.capture;
        ds.SetFloats(program.Uniform("uCameraCenterHalf"), glm::value_ptr(camera.centerHalf), 4u, 1);
        ds.SetFloats(program.Uniform("uCameraDepthCenterHalf"), glm::value_ptr(camera.depthCenterHalf), 2u, 1);
        ds.SetFloats(program.Uniform("uCameraToWhite"), glm::value_ptr(camera.cameraToWhite), 2u, 1);
        ds.SetFloats(program.Uniform("uRasterOffset"), offset.data(), 2u, 1);
        ds.Set(program.Uniform("uCapture"), static_cast<int>(light.columns), static_cast<int>(light.captureWord),
               static_cast<int>(light.pairWord), 0);
        ds.Set(program.Uniform("uBatch"), static_cast<int>(firstRow), static_cast<int>(rows), 0, 0);
        ds.SetTexture(program.Uniform("uPreLightTexture"), lightMap_.texture);
        ds.StorageBuffer(static_cast<std::uint32_t>(program.BlockBinding("Light")), light.words);
        ds.StorageBuffer(static_cast<std::uint32_t>(program.BlockBinding("Scene")), light.table);
        ds.StorageBuffer(static_cast<std::uint32_t>(program.BlockBinding("Work")), c.work);
        // (As RenderLightFromMap's state: depth tested and written, LEQUAL,
        // back faces culled, no blending; the cell's edges as clip planes.)
        ds.DepthTest(true);
        ds.DepthWrite(true);
        ds.DepthCompare(VK_COMPARE_OP_LESS_OR_EQUAL);
        ds.BlendEnable(false);
        ds.CullEnable(true);
        ds.CullFace(VK_CULL_MODE_BACK_BIT);
        ds.ClipPlanes(15u);
        ds.Topology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
        for (std::uint32_t layout = 0u; layout < 2u; ++layout) {
            ds.Vertices() = geometry_.sharedVertexInputs[layout];
            if (ds.Vertices().indexBuffer == VK_NULL_HANDLE) continue;
            ds.DrawIndexedIndirectCount(gpu_->Handle(light.words), static_cast<VkDeviceSize>(light.commandWord[layout]) * 4u,
                                        gpu_->Handle(light.words), (1u + layout) * 4u, light.pairLimit, 20u);
        }
        ds.ClipPlanes(0u);
        // The cells reduced into their blocks.
        gpu_->Outside();
        gpu_->Outside();
        commands = gpu_->Outside();
        Barrier(commands, DrawStages, DrawAccess, ComputeStages, ComputeAccess);
        gpu_->ImageOf(light.atlas).Transition(commands, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        {
            vk::Program &reduce = *light.reduce;
            CrowdValues(reduce, 0u, &values);
            vk::SamplerDesc point;
            point.magFilter = point.minFilter = VK_FILTER_NEAREST;
            point.mipmaps = false;
            values.SetTexture(reduce.Sampler("uAtlas"), light.atlas, point);
            values.StorageBuffer(5u, light.words);
            values.Set(reduce.Uniform("uReduce"), static_cast<int>(light.columns), static_cast<int>(light.cellLevel),
                       static_cast<int>(light.level), static_cast<int>(light.captureLimit));
            values.Set(reduce.Uniform("uSampled"), static_cast<int>(light.blocks), static_cast<int>(light.texels),
                       static_cast<int>(light.blocks * block), static_cast<int>(light.cell));
            values.Set(reduce.Uniform("uBatch"), static_cast<int>(firstCapture), static_cast<int>(captures),
                       static_cast<int>(firstRow), 0);
            const std::uint32_t groups = std::max(1u, (captures * block * block + 63u) / 64u);
            const std::uint32_t groupsX = std::min<std::uint32_t>(groups, 65535u);
            gpu_->Dispatch(reduce, values, {vk::Gpu::StorageImageBinding{reduce.StorageImage("uSampledImage"), &gpu_->ImageOf(light.sampled), 0u}},
                           groupsX, (groups + groupsX - 1u) / groupsX);
            Barrier(gpu_->Outside(), VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, ShaderAccess, ComputeStages, ComputeAccess);
        }
        gpu_->Outside();
    }
    gpu_->ImageOf(light.sampled).Transition(gpu_->Outside(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    gpu_->SetTarget(scene);
    ds.Viewport(viewport.x, viewport.y, viewport.width, viewport.height);
    light.ready = true;
}

}  // namespace foreverviewer
