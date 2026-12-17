// The crowd's visible clusters found by rays (crowd.h, step 2).
//
// The car's finest level is one bottom-level structure; per frame each car
// writes its top-level instance (crowd_kernels.h's ListCars: active when
// listed, its listed slot as its index) and the top level is built. After
// the scene's opaque world a ray per pixel, bounded by the world's depth,
// meets the nearest car surface and marks its cluster visible for its
// listed car. Rays and the raster both sample the pixels' centres, so the
// clusters marked are the ones the raster shows.

#include "app/viewer/crowd/crowd.h"

#include "app/viewer/renderer_internals.h"
#include "app/viewer/renderer_shared.h"
#include "app/viewer/native_directional_shadow.h"
#include "app/viewer/shadows/shadow_cascades.h"
#include "app/vk/program.h"

#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <numeric>
#include <string>

namespace foreverviewer {

namespace {

using namespace crowd;

struct TraceParams {
    float inverseViewProjection[16];
    float eye[4];
    std::uint32_t size[4];  // width, height, depth texture (bindless), flip y
    std::uint64_t top, triangleClusters, bits;
    std::uint32_t bitWords, visibleWord, groupWord;
    std::uint32_t oneStructure;  // the one top level: mask 1, custom index the car (its slot + 1 from carSlots)
    std::uint64_t carSlots;
    // The shadow texels the visible surfaces read: per cascade (needCount)
    // its clip, its trace's grid (width, height, rows flipped, -); tiles of
    // 8x8 texels marked (512 a row, 8192 words a cascade) at needTiles.
    std::uint64_t needTiles;
    std::uint32_t needCount, needPad;
    float needClips[8][16];
    std::uint32_t needGrids[8][4];
    // The near cars drawn (CrowdRaysNear): their cluster target (bindless),
    // on; their lists (slots, then clusters' indices) and room.
    std::uint32_t nearIds, nearOn;
    std::uint64_t nearList;
    std::uint32_t nearRoom, nearPad;
    // Which cascades the receivers read (the deferred shadow's rule): per
    // cascade its weight's scale and offset by the camera's Z, and 1 where
    // a weight decides (0: always read, 2: never); the camera's forward.
    float needWeights[8][4];
    float needForward[4];
};

constexpr const char *TraceSource = R"glsl(#version 460
#extension GL_EXT_ray_query : require
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference2 : require
#extension GL_EXT_buffer_reference_uvec2 : require
#extension GL_EXT_nonuniform_qualifier : require
#extension GL_EXT_scalar_block_layout : require
layout(local_size_x = 8, local_size_y = 8) in;
layout(set = 0, binding = 0) uniform sampler2D fvTex2D[];
layout(buffer_reference, scalar) readonly buffer Uints { uint v[]; };
layout(buffer_reference, scalar) buffer Marks { uint v[]; };
// (Addresses as two words: no 64-bit integers needed.)
layout(buffer_reference, scalar) readonly buffer ParamsRef {
    mat4 inverseViewProjection;
    vec4 eye;
    uvec4 size;
    uvec2 top, triangleClusters, bits;
    uint bitWords, visibleWord, groupWord;
    uint oneStructure;
    uvec2 carSlots;
    uvec2 needTiles;
    uint needCount, needPad;
    mat4 needClips[8];
    uvec4 needGrids[8];
    uint nearIds, nearOn;
    uvec2 nearList;
    uint nearRoom, nearPad;
    vec4 needWeights[8];
    vec4 needForward;
};
layout(buffer_reference, scalar) buffer Tiles { uint v[]; };
// The shadow tiles a visible surface's lookups read (its texel, 2 around).
void MarkNeeded(ParamsRef P, vec3 point) {
    // (The camera's Z, widened: the deferred shadow's comes from the depth.)
    float cameraZ = dot(point - P.eye.xyz, P.needForward.xyz);
    float margin = abs(cameraZ) * 0.01 + 0.01;
    // (The last cascade read at a weight of 1 over the whole margin replaces
    // what the ones before it gave: light = (its - light) + light. Theirs
    // then change the result by a rounding at most, never the mask's byte.)
    uint first = 0u;
    for (uint k = 1u; k < P.needCount; ++k) {
        vec4 weight = P.needWeights[k];
        if (weight.z == 1.0 && min(weight.x * (cameraZ - margin), weight.x * (cameraZ + margin)) + weight.y >= 1.0) first = k;
    }
    for (uint k = first; k < P.needCount; ++k) {
        // (A cascade the receivers never read here, its weight 0 over the
        // whole margin: they add exactly nothing from it.)
        vec4 weight = P.needWeights[k];
        if (weight.z == 2.0) continue;
        if (weight.z == 1.0 && max(weight.x * (cameraZ - margin), weight.x * (cameraZ + margin)) + weight.y <= 0.0) continue;
        vec4 clip = P.needClips[k] * vec4(point, 1.0);
        vec2 ndc = clip.xy / clip.w;
        if ((P.needGrids[k].z & 1u) != 0u) ndc.y = -ndc.y;
        vec2 size = vec2(P.needGrids[k].xy);
        vec2 texel = (ndc * 0.5 + 0.5) * size - 0.5;
        // (Outside the cascade, or not a number: no tile; a texel and two
        // around span at most 2x2 tiles.)
        if (!(all(greaterThan(texel, vec2(-3.0))) && all(lessThan(texel, size + 2.0)))) continue;
        ivec2 low = ivec2(floor(texel - 2.0)) >> 3, high = ivec2(ceil(texel + 2.0)) >> 3;
        ivec2 last = (ivec2(P.needGrids[k].xy) - 1) >> 3;
        low = max(low, ivec2(0));
        high = min(high, last);
        for (int y = low.y; y <= high.y; ++y)
            for (int x = low.x; x <= high.x; ++x) {
                uint tile = k * 262144u + uint(y) * 512u + uint(x);
                Tiles tiles = Tiles(P.needTiles);
                uint mask = 1u << (tile & 31u);
                if ((tiles.v[tile >> 5u] & mask) == 0u) atomicOr(tiles.v[tile >> 5u], mask);
            }
    }
}
// (The params' address; the band's first row.)
layout(push_constant) uniform Push { uvec2 params; uint firstRow; uint unused; } push;

vec3 Ray(ParamsRef P, vec2 ndc) {
    vec4 far_ = P.inverseViewProjection * vec4(ndc, 1.0, 1.0);
    return normalize(far_.xyz / far_.w - P.eye.xyz);
}

void main() {
    ParamsRef P = ParamsRef(push.params);
    uvec2 pixel = gl_GlobalInvocationID.xy + uvec2(0u, push.firstRow);
    if (any(greaterThanEqual(pixel, P.size.xy))) return;
    vec2 ndc = (vec2(pixel) + 0.5) / vec2(P.size.xy) * 2.0 - 1.0;
    if (P.size.w != 0u) ndc.y = -ndc.y;
    vec3 origin = P.eye.xyz;
    vec3 direction = Ray(P, ndc);
    // The world's depth here bounds the ray.
    float sceneDepth = texelFetch(fvTex2D[nonuniformEXT(P.size.z)], ivec2(pixel), 0).r;
    float far_ = 1.0e6;
    if (sceneDepth < 1.0) {
        vec4 world = P.inverseViewProjection * vec4(ndc, sceneDepth * 2.0 - 1.0, 1.0);
        far_ = dot(world.xyz / world.w - origin, direction);
    }
    // (From the near plane, as the raster clips: a surface nearer than it is
    // not drawn, and must not hide what lies behind it.)
    vec4 nearPoint = P.inverseViewProjection * vec4(ndc, -1.0, 1.0);
    float nearest_ = max(0.0, dot(nearPoint.xyz / nearPoint.w - origin, direction));
    rayQueryEXT q;
    // (Back faces culled but where an instance's flag lets both through.
    // The cars' triangles are opaque; the groups' boxes (non-opaque) are
    // met as candidates: each noted with where, kept where nothing nearer
    // hides it.)
    rayQueryInitializeEXT(q, accelerationStructureEXT(P.top), gl_RayFlagsCullBackFacingTrianglesEXT,
                          P.oneStructure != 0u ? 1u : 0xffu, origin, nearest_, direction, far_);
    Marks bits = Marks(P.bits);
    uint boxSlots[8];
    uint boxGroups[8];
    float boxDistances[8];
    uint boxes = 0u;
    while (rayQueryProceedEXT(q)) {
        if (rayQueryGetIntersectionTypeEXT(q, false) != gl_RayQueryCandidateIntersectionTriangleEXT) continue;
        uint slot = rayQueryGetIntersectionInstanceCustomIndexEXT(q, false);
        if (P.oneStructure != 0u) slot = Uints(P.carSlots).v[slot] - 1u;
        uint triangle = rayQueryGetIntersectionPrimitiveIndexEXT(q, false) +
                rayQueryGetIntersectionInstanceShaderBindingTableRecordOffsetEXT(q, false);
        uint group = Uints(P.triangleClusters).v[triangle] & 0xffu;
        if (boxes < 8u) {
            boxSlots[boxes] = slot;
            boxGroups[boxes] = group;
            boxDistances[boxes] = rayQueryGetIntersectionTEXT(q, false);
            ++boxes;
        } else {
            // (More than it notes: shown.)
            atomicOr(bits.v[P.groupWord + slot], 1u << group);
        }
    }
    bool met = rayQueryGetIntersectionTypeEXT(q, true) != gl_RayQueryCommittedIntersectionNoneEXT;
    float nearest = met ? rayQueryGetIntersectionTEXT(q, true) : far_;
    if (P.needCount != 0u && (met || sceneDepth < 1.0)) MarkNeeded(P, origin + direction * nearest);
    for (uint k = 0u; k < boxes; ++k) {
        uint word = P.groupWord + boxSlots[k], mask = 1u << boxGroups[k];
        if (boxDistances[k] <= nearest && (bits.v[word] & mask) == 0u) atomicOr(bits.v[word], mask);
    }
    if (!met) {
        // (A near car's cluster drawn here, nothing traced nearer: shown.)
        if (P.nearOn != 0u) {
            float id = texelFetch(fvTex2D[nonuniformEXT(P.nearIds)], ivec2(pixel), 0).r;
            if (id > 0.5) {
                uint entry = uint(id) - 1u;
                Uints list = Uints(P.nearList);
                uint nearSlot = list.v[entry], local = list.v[P.nearRoom + entry];
                uint word = P.visibleWord + nearSlot * P.bitWords + (local >> 5u), mask = 1u << (local & 31u);
                if ((bits.v[word] & mask) == 0u) atomicOr(bits.v[word], mask);
            }
        }
        return;
    }
    uint slot = rayQueryGetIntersectionInstanceCustomIndexEXT(q, true);
    if (P.oneStructure != 0u) slot = Uints(P.carSlots).v[slot] - 1u;
    uint triangle = rayQueryGetIntersectionPrimitiveIndexEXT(q, true) +
            rayQueryGetIntersectionInstanceShaderBindingTableRecordOffsetEXT(q, true);
    uint local = Uints(P.triangleClusters).v[triangle];
    // (An animated part met: its group shown.)
    if ((local & 0x80000000u) != 0u) {
        uint groupWordAt = P.groupWord + slot, groupMask = 1u << (local & 0xffu);
        if ((bits.v[groupWordAt] & groupMask) == 0u) atomicOr(bits.v[groupWordAt], groupMask);
        return;
    }
    uint word = P.visibleWord + slot * P.bitWords + (local >> 5u), mask = 1u << (local & 31u);
    if ((bits.v[word] & mask) == 0u) atomicOr(bits.v[word], mask);
}
)glsl";

// The casters' rays (CrowdRaysLightCasters): one per texel of a shadow
// cascade, from its near plane to its far, through the cascade's casters'
// own top level; the record of the first surface the cascade's raster keeps
// (its faces culled as the casters cull them) marked.
struct LightPush {
    float inverseClip[16];
    float viewport[4];  // x, y, width, height
    std::uint32_t top[2], marks[2], triangleClusters[2];
    std::uint32_t firstRow, flags;  // flags: 1 rows flipped, 2 front faces culled (else back), 4 depth
    std::uint32_t wordsPerCar;
    float biasUnits, biasSlope;  // depth: the casters' constant bias (in units of 2^-16), slope factor
};
static_assert(sizeof(LightPush) <= 128u, "push constants");

constexpr const char *LightTraceSource = R"glsl(#version 460
#extension GL_EXT_ray_query : require
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference_uvec2 : require
#extension GL_EXT_scalar_block_layout : require
layout(local_size_x = 8, local_size_y = 8) in;
layout(buffer_reference, scalar) buffer Marks { uint v[]; };
layout(buffer_reference, scalar) readonly buffer Uints { uint v[]; };
layout(buffer_reference, scalar) readonly buffer Floats { float v[]; };
layout(buffer_reference, scalar) readonly buffer NeedTiles { uint v[]; };
// (Depth: the car's ray triangles and positions.)
layout(buffer_reference, scalar) readonly buffer Geometry { uvec2 positions, indices; };
layout(push_constant, scalar) uniform Push {
    mat4 inverseClip;
    vec4 viewport;
    uvec2 top, marks, triangleClusters;
    uint firstRow, flags;
    uint wordsPerCar;
    float biasUnits, biasSlope;
} push;
void main() {
    uvec2 g = gl_GlobalInvocationID.xy + uvec2(0u, push.firstRow);
    uint w = uint(push.viewport.z), h = uint(push.viewport.w);
    if (g.x >= w || g.y >= h) return;
    // (16: only the tiles marked; viewport.xy their words' address.)
    vec2 offset = push.viewport.xy;
    if ((push.flags & 16u) != 0u) {
        offset = vec2(0.0);
        uint tile = (g.y >> 3u) * 512u + (g.x >> 3u);
        if ((NeedTiles(uvec2(floatBitsToUint(push.viewport.x), floatBitsToUint(push.viewport.y))).v[tile >> 5u] &
             (1u << (tile & 31u))) == 0u)
            return;
    }
    // (viewport.xy: an offset of the samples in texels; 0.)
    vec2 ndc = (vec2(g) + 0.5 + offset) / vec2(w, h) * 2.0 - 1.0;
    if ((push.flags & 1u) != 0u) ndc.y = -ndc.y;
    vec4 a = push.inverseClip * vec4(ndc, -1.0, 1.0), b = push.inverseClip * vec4(ndc, 1.0, 1.0);
    vec3 origin = a.xyz / a.w, end = b.xyz / b.w;
    uint rayFlags = gl_RayFlagsOpaqueEXT |
            ((push.flags & 2u) != 0u ? gl_RayFlagsCullFrontFacingTrianglesEXT : gl_RayFlagsCullBackFacingTrianglesEXT);
    rayQueryEXT q;
    // (8: the one top level: the light's instances, mask 2.)
    rayQueryInitializeEXT(q, accelerationStructureEXT(push.top), rayFlags, (push.flags & 8u) != 0u ? 2u : 0xffu, origin, 0.0,
                          end - origin, 1.0);
    while (rayQueryProceedEXT(q)) {}
    bool met = rayQueryGetIntersectionTypeEXT(q, true) == gl_RayQueryCommittedIntersectionTriangleEXT;
    if ((push.flags & 4u) != 0u) {
        // Depth: the window depth of the surface met (the ray runs the
        // clip depth -1..1 as t 0..1: its window depth is t), the casters'
        // depth bias added as the raster adds it: the triangle's largest
        // window depth slope times the slope factor, the constant in units.
        float depth = 1.0;
        if (met) {
            uint triangle = rayQueryGetIntersectionPrimitiveIndexEXT(q, true) +
                    rayQueryGetIntersectionInstanceShaderBindingTableRecordOffsetEXT(q, true);
            Geometry geometry = Geometry(push.triangleClusters);
            Uints indices = Uints(geometry.indices);
            Floats positions = Floats(geometry.positions);
            mat4x3 toWorld = rayQueryGetIntersectionObjectToWorldEXT(q, true);
            mat4 clip = inverse(push.inverseClip);
            vec3 window[3];
            for (uint k = 0u; k < 3u; ++k) {
                uint v = indices.v[triangle * 3u + k];
                vec3 world = toWorld * vec4(positions.v[v * 3u], positions.v[v * 3u + 1u], positions.v[v * 3u + 2u], 1.0);
                vec4 c_ = clip * vec4(world, 1.0);
                vec3 n_ = c_.xyz / c_.w;
                if ((push.flags & 1u) != 0u) n_.y = -n_.y;
                window[k] = vec3((n_.x + 1.0) * 0.5 * push.viewport.z, (n_.y + 1.0) * 0.5 * push.viewport.w, (n_.z + 1.0) * 0.5);
            }
            vec3 normal = cross(window[1] - window[0], window[2] - window[0]);
            float slope = abs(normal.z) > 1.0e-30 ? max(abs(normal.x), abs(normal.y)) / abs(normal.z) : 0.0;
            depth = clamp(rayQueryGetIntersectionTEXT(q, true) + push.biasSlope * slope + push.biasUnits * (1.0 / 65536.0), 0.0, 1.0);
        }
        Marks(push.marks).v[g.y * w + g.x] = floatBitsToUint(depth);
        return;
    }
    if (!met) return;
    uint car = rayQueryGetIntersectionInstanceCustomIndexEXT(q, true);
    if (push.wordsPerCar == 0u) {
        Marks(push.marks).v[1u + car] = 1u;
        return;
    }
    // (Per car its finest clusters met, the last word its groups met.)
    uint triangle = rayQueryGetIntersectionPrimitiveIndexEXT(q, true) +
            rayQueryGetIntersectionInstanceShaderBindingTableRecordOffsetEXT(q, true);
    uint local = Uints(push.triangleClusters).v[triangle];
    uint word = car * push.wordsPerCar, mask;
    if ((local & 0x80000000u) != 0u) {
        word += push.wordsPerCar - 1u;
        mask = 1u << (local & 0xffu);
    } else {
        word += local >> 5u;
        mask = 1u << (local & 31u);
    }
    Marks m_ = Marks(push.marks);
    if ((m_.v[word] & mask) == 0u) atomicOr(m_.v[word], mask);
}
)glsl";

// The device-local heap's room left within its budget (VK_EXT_memory_budget;
// without it: unknown, the most).
VkDeviceSize DeviceLocalRoom(vk::Gpu &gpu) {
    if (!gpu.GetDevice().Capabilities().memoryBudget) return ~VkDeviceSize{0};
    VkPhysicalDeviceMemoryBudgetPropertiesEXT budget{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_BUDGET_PROPERTIES_EXT};
    VkPhysicalDeviceMemoryProperties2 properties{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_PROPERTIES_2};
    properties.pNext = &budget;
    vkGetPhysicalDeviceMemoryProperties2(gpu.GetDevice().Physical(), &properties);
    VkDeviceSize room = 0u, largest = 0u;
    for (std::uint32_t heap = 0u; heap < properties.memoryProperties.memoryHeapCount; ++heap) {
        const VkMemoryHeap &h = properties.memoryProperties.memoryHeaps[heap];
        if ((h.flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) == 0u || h.size <= largest) continue;
        largest = h.size;
        room = budget.heapBudget[heap] > budget.heapUsage[heap] ? budget.heapBudget[heap] - budget.heapUsage[heap] : 0u;
    }
    return room;
}

// The instances the rays' rooms may still grow by: what the device-local
// budget leaves past a reserve for the crowd's other growing buffers (the
// blocks' values, the light from the map's captures: 1.5 GB), at ~400
// bytes an instance with its top level and scratch.
std::uint64_t AffordableInstances(vk::Gpu &gpu) {
    const VkDeviceSize left = DeviceLocalRoom(gpu);
    if (left == ~VkDeviceSize{0}) return ~0ull;
    constexpr VkDeviceSize Reserve = 1536ull << 20;
    return left > Reserve ? (left - Reserve) / 400u : 0u;
}

// The largest cascade the casters' rays take (texels):
// FOREVERVIEWER_CROWD_CASTER_RAYS_TEXELS, every cascade (the base map's
// 4096^2 too) by default.
double LightRaysMostTexels() {
    static const double most = [] {
        const char *value = std::getenv("FOREVERVIEWER_CROWD_CASTER_RAYS_TEXELS");
        return value != nullptr ? std::atof(value) : 17.0e6;
    }();
    return most;
}

VkDeviceAddress AlignUp(VkDeviceAddress value, VkDeviceAddress alignment) {
    return (value + alignment - 1u) / alignment * alignment;
}

// Partial re-braiding (Benthin, Woop, Wald, Afra: "Improved Two-Level BVHs
// using Partial Re-Braiding", HPG 2017), as the hardware allows it: a car
// whose instances overlap many others' (near the eye, where cars pile up)
// enters the top level as several smaller instances instead of one, so a
// ray meets only the pieces near it. The hardware cannot point an instance
// at a node inside a bottom level, so each class's triangles are split
// once into a tree of pieces (contiguous runs of its triangles), each
// node its own bottom level; per frame each listed car opens its tree's
// nodes while a node's sphere looks larger than the threshold from the eye
// (FOREVERVIEWER_CROWD_REBRAID: radius / distance; unset or 0: off) and
// enters with the nodes it stopped at.
struct RayNode {
    std::uint32_t first = 0u, count = 0u;
    std::uint32_t children = 0xffffffffu;  // first | second << 16 (none: ~0)
    glm::vec3 center{0.0f};
    float radius = 0.0f;
};

// Splits a class's triangles [first, first + count) (their order in
// `triangles` and `clusters` changed so every node's are consecutive) into
// a tree of at most `depth` levels below the root, appended to `nodes`
// (children before parents' siblings are fine: indices are absolute).
std::uint32_t SplitRayClass(const std::vector<float> &positions, std::vector<std::uint32_t> &triangles,
                            std::vector<std::uint32_t> &clusters, std::uint32_t first, std::uint32_t count,
                            std::uint32_t depth, std::uint32_t leastTriangles, std::vector<RayNode> &nodes) {
    const auto vertex = [&](std::uint32_t index) {
        return glm::vec3(positions[index * 3u], positions[index * 3u + 1u], positions[index * 3u + 2u]);
    };
    const auto centroid = [&](std::uint32_t triangle) {
        return (vertex(triangles[triangle * 3u]) + vertex(triangles[triangle * 3u + 1u]) + vertex(triangles[triangle * 3u + 2u])) /
                3.0f;
    };
    const std::uint32_t index = static_cast<std::uint32_t>(nodes.size());
    nodes.push_back({});
    RayNode node;
    node.first = first;
    node.count = count;
    glm::vec3 low(1.0e30f), high(-1.0e30f);
    for (std::uint32_t t = first; t < first + count; ++t)
        for (int k = 0; k < 3; ++k) {
            const glm::vec3 v = vertex(triangles[t * 3u + k]);
            low = glm::min(low, v);
            high = glm::max(high, v);
        }
    node.center = (low + high) * 0.5f;
    for (std::uint32_t t = first; t < first + count; ++t)
        for (int k = 0; k < 3; ++k) node.radius = std::max(node.radius, glm::length(vertex(triangles[t * 3u + k]) - node.center));
    // (A millimetre more: the sphere holds every vertex as the GPU rounds.)
    node.radius += 0.001f;
    if (depth > 0u && count >= 2u * leastTriangles) {
        // The split of least surface area cost (a box's area times its
        // triangles, both sides) over the three axes' centroid orders, each
        // side at least `leastTriangles`: a ray skimming the cars meets only
        // the pieces whose boxes reach it (the roofs' apart from the body
        // below where that pays). FOREVERVIEWER_CROWD_PIECES_MEDIAN: the
        // longest axis's median.
        static const bool median = std::getenv("FOREVERVIEWER_CROWD_PIECES_MEDIAN") != nullptr;
        const auto area = [](const glm::vec3 &lo, const glm::vec3 &hi) {
            const glm::vec3 e = glm::max(hi - lo, glm::vec3(0.0f));
            return e.x * e.y + e.y * e.z + e.z * e.x;
        };
        std::vector<glm::vec3> centroids(count);
        std::vector<std::array<glm::vec3, 2>> bounds(count);
        glm::vec3 cLow(1.0e30f), cHigh(-1.0e30f);
        for (std::uint32_t i = 0u; i < count; ++i) {
            centroids[i] = centroid(first + i);
            cLow = glm::min(cLow, centroids[i]);
            cHigh = glm::max(cHigh, centroids[i]);
            glm::vec3 lo(1.0e30f), hi(-1.0e30f);
            for (int k = 0; k < 3; ++k) {
                const glm::vec3 v = vertex(triangles[(first + i) * 3u + k]);
                lo = glm::min(lo, v);
                hi = glm::max(hi, v);
            }
            bounds[i] = {lo, hi};
        }
        const glm::vec3 extent = cHigh - cLow;
        int bestAxis = extent.x >= extent.y && extent.x >= extent.z ? 0 : (extent.y >= extent.z ? 1 : 2);
        std::uint32_t bestHalf = count / 2u;
        std::vector<std::uint32_t> bestOrder;
        double bestCost = 1.0e300;
        for (int axis = 0; axis < 3; ++axis) {
            if (median && axis != bestAxis) continue;
            std::vector<std::uint32_t> order(count);
            std::iota(order.begin(), order.end(), 0u);
            std::stable_sort(order.begin(), order.end(),
                             [&](std::uint32_t a, std::uint32_t b) { return centroids[a][axis] < centroids[b][axis]; });
            if (median) {
                bestOrder = std::move(order);
                break;
            }
            std::vector<double> leftArea(count);
            glm::vec3 lo(1.0e30f), hi(-1.0e30f);
            for (std::uint32_t i = 0u; i < count; ++i) {
                lo = glm::min(lo, bounds[order[i]][0]);
                hi = glm::max(hi, bounds[order[i]][1]);
                leftArea[i] = area(lo, hi);
            }
            lo = glm::vec3(1.0e30f);
            hi = glm::vec3(-1.0e30f);
            for (std::uint32_t i = count - 1u; i >= leastTriangles; --i) {
                lo = glm::min(lo, bounds[order[i]][0]);
                hi = glm::max(hi, bounds[order[i]][1]);
                // (Left: [0, i), right: [i, count).)
                if (count - i >= leastTriangles) {
                    const double cost = leftArea[i - 1u] * i + area(lo, hi) * (count - i);
                    if (cost < bestCost) {
                        bestCost = cost;
                        bestAxis = axis;
                        bestHalf = i;
                        bestOrder = order;
                    }
                }
            }
        }
        const std::uint32_t half = bestHalf;
        std::vector<std::uint32_t> movedTriangles(static_cast<std::size_t>(count) * 3u), movedClusters(count);
        for (std::uint32_t i = 0u; i < count; ++i) {
            for (int k = 0; k < 3; ++k) movedTriangles[i * 3u + k] = triangles[(first + bestOrder[i]) * 3u + k];
            movedClusters[i] = clusters[first + bestOrder[i]];
        }
        std::copy(movedTriangles.begin(), movedTriangles.end(), triangles.begin() + first * 3u);
        std::copy(movedClusters.begin(), movedClusters.end(), clusters.begin() + first);
        const std::uint32_t a = SplitRayClass(positions, triangles, clusters, first, half, depth - 1u, leastTriangles, nodes);
        const std::uint32_t b = SplitRayClass(positions, triangles, clusters, first + half, count - half, depth - 1u, leastTriangles,
                                              nodes);
        node.children = a | b << 16u;
    }
    nodes[index] = node;
    return index;
}

}  // namespace

// The cars near the eye drawn rather than traced (CrowdRaysNear): where the
// camera stands among many cars at once (a swarm on the racing line, the
// cars millimetres apart), a ray's first centimetres cross hundreds of
// their pieces, while the raster's depth test resolves them per pixel.
// Each listed car whose position lies nearer the eye than the near distance
// (a hair more than the light's placement leaves out of the camera's
// rays: every car it leaves out is drawn here) draws its clusters in view
// (all of its level's, its animated parts' groups shown) into a cluster
// target over the world's depth; the camera's rays then stop at that depth
// and a pixel no ray hit nearer shows the drawn cluster.
// Near buffer: per cluster its count, its list's start, its fill; the
// commands (as the shade lists' commands, at the cluster's command index);
// the lists: the slots, then the clusters' indices within their level.
constexpr const char *NearLists = R"glsl(
layout(std430, binding = 7) buffer Near { uint nr[]; };
uniform uvec4 uNear;  // clusters, the lists' room, the lists' word, the near distance (float bits)
void main() {
    uint slot = Group();
    if (slot >= w[0]) return;
    uint car, level; vec3 position; vec4 rotation;
    Listed(slot, car, level, position, rotation);
    if (!(distance(position, uEyeTime.xyz) < uintBitsToFloat(uNear.w) * 1.001)) return;
#ifdef COUNT
    // (Its animated parts: every group shown, drawn where their depth lets them.)
    if (gl_LocalInvocationID.x == 0u) bits[uWheelWords.y + slot] = 0xffffffffu;
#endif
    uint first = LevelFirst(level), count = LevelCount(level);
    uint environment = ListedEnvironment(slot);
    for (uint i = gl_LocalInvocationID.x; i < count; i += 64u) {
        uint cluster = first + i;
        if (!PartDraws(cluster, environment) || ClusterGroup(cluster) != 0u) continue;
        vec4 corners[8];
        if (!InView(position, rotation, ClusterCenter(cluster), ClusterHalf(cluster), corners)) continue;
#ifdef COUNT
        atomicAdd(nr[cluster], 1u);
#else
        uint at = nr[uNear.x + cluster] + atomicAdd(nr[2u * uNear.x + cluster], 1u);
        if (at < uNear.y) {
            nr[uNear.z + at] = slot;
            nr[uNear.z + uNear.y + at] = i;
        }
#endif
    }
}
)glsl";

// Per cluster: its list's start and its draw command (its triangles, its
// near cars as instances, part-relative vertices); the counts zeroed.
constexpr const char *NearCommands = R"glsl(
layout(std430, binding = 7) buffer Near { uint nr[]; };
uniform uvec4 uNear;
shared uint partial[64];
void main() {
    uint clusters = uNear.x;
    uint thread = gl_LocalInvocationID.x;
    uint per = (clusters + 63u) / 64u;
    uint begin = min(thread * per, clusters), end = min(begin + per, clusters);
    uint sum = 0u;
    for (uint i = begin; i < end; ++i) sum += nr[i];
    partial[thread] = sum;
    barrier();
    if (thread == 0u) {
        uint total = 0u;
        for (uint i = 0u; i < 64u; ++i) { uint v = partial[i]; partial[i] = total; total += v; }
        w[62] = total;
        if (total > uNear.y) Overflowed(128u);
    }
    barrier();
    uint offset = partial[thread];
    for (uint i = begin; i < end; ++i) {
        uint count = nr[i];
        uint o = ClusterWord(i);
        uint command = 3u * clusters + m[o + 15u] * 5u;
        uint drawn = offset >= uNear.y ? 0u : min(count, uNear.y - offset);
        nr[command] = m[o + 3u] * 3u;
        nr[command + 1u] = drawn;
        nr[command + 2u] = m[o + 14u];
        nr[command + 3u] = 0u;
        nr[command + 4u] = offset;
        nr[clusters + i] = offset;
        nr[2u * clusters + i] = 0u;
        nr[i] = 0u;
        offset += count;
    }
}
)glsl";

// The near cars' clusters: depth and list entry (+1, as a float: exact
// below 2^24 entries).
constexpr const char *NearVertex = R"glsl(
#version 450
layout(std430, binding = 1) readonly buffer Work { uint w[]; };
layout(std430, binding = 6) readonly buffer Mesh { uint m[]; };
layout(std430, binding = 7) readonly buffer Near { uint nr[]; };
uniform mat4 uViewProjection;
uniform uvec4 uNearDraw;  // the lists' word, the part's first vertex, the lists' room
layout(location = 0) flat out uint vId;
vec3 Rotate(vec4 q, vec3 v) { return v + 2.0 * cross(q.xyz, cross(q.xyz, v) + q.w * v); }
void main() {
    uint entry = min(uint(gl_InstanceIndex), uNearDraw.z - 1u);
    uint slot = nr[uNearDraw.x + entry];
    uint c = 256u + slot * 12u;
    vec3 position = vec3(uintBitsToFloat(w[c]), uintBitsToFloat(w[c + 1u]), uintBitsToFloat(w[c + 2u]));
    vec4 rotation = vec4(uintBitsToFloat(w[c + 4u]), uintBitsToFloat(w[c + 5u]), uintBitsToFloat(w[c + 6u]), uintBitsToFloat(w[c + 7u]));
    uint vertex = (uNearDraw.y + uint(gl_VertexIndex)) * 8u;
    vec3 local = vec3(uintBitsToFloat(m[vertex]), uintBitsToFloat(m[vertex + 1u]), uintBitsToFloat(m[vertex + 2u]));
    vId = entry + 1u;
    gl_Position = uViewProjection * vec4(Rotate(rotation, local) + position, 1.0);
}
)glsl";

constexpr const char *NearFragment = R"glsl(
#version 450
// (Back faces culled by the pipeline where the part culls them: the depth
// test early, the hidden cars' fragments rejected before they run.)
layout(early_fragment_tests) in;
layout(location = 0) flat in uint vId;
layout(location = 0) out float fragId;
void main() {
    fragId = float(vId);
}
)glsl";

struct Renderer::Crowd::Rays {
    PFN_vkCreateAccelerationStructureKHR create = nullptr;
    PFN_vkDestroyAccelerationStructureKHR destroy = nullptr;
    PFN_vkGetAccelerationStructureBuildSizesKHR sizes = nullptr;
    PFN_vkGetAccelerationStructureDeviceAddressKHR address = nullptr;
    PFN_vkCmdBuildAccelerationStructuresKHR build = nullptr;
    // Bottom levels, one per node of each class's tree (re-braiding off:
    // the class's root only); per car an instance of each class's root,
    // or of the nodes it opened its tree to.
    std::vector<VkAccelerationStructureKHR> bottom;
    std::vector<vk::BufferId> bottomBuffer;
    std::vector<VkDeviceAddress> bottomAddress;
    std::vector<RayNode> nodes;
    std::vector<std::uint32_t> classRoot;
    // The classes each car enters whole or re-braided (the body's, the
    // groups' boxes), in the listing's order; the animated parts' classes,
    // placed per car at its wheels (their table: after the node table, 72
    // words each).
    std::vector<std::uint32_t> ownClasses, animatedClasses;
    std::uint32_t perCar = 0u;
    // The instances: the cars' own (per car and class), then the opened
    // cars' nodes (re-braiding) and the animated parts (appended; the ones
    // last frame wrote cleared first: crowd_kernels.h's ClearInstances),
    // then the tables (the nodes', 8 words each; the animated
    // classes', 72 words each).
    // Re-braiding: its threshold (radius / distance; 0: off; raised while
    // the opened cars ask for more than the room, back to `rebraidLeast`).
    float rebraid = 0.0f, rebraidLeast = 0.0f;
    std::uint32_t rebraidRoom = 0u, wheelRoom = 0u, ownInstances = 0u, tableWord = 0u, half = 0u;
    // The listed cars' own instances (by listed slot): their room (cars),
    // grown with the most listed lately; re-braiding's room's most.
    std::uint32_t ownRoom = 0u, rebraidRoomMost = 0u;
    std::array<std::uint32_t, 8> listedLately{}, nodesLately{};
    std::uint32_t lately = 0u;
    std::vector<std::uint32_t> tables;
    // The counts read back (crowd.cpp): nodes and animated parts asked for.
    std::uint32_t askedNodes = 0u, askedWheels = 0u;
    VkDeviceSize scratchAlign = 256u;
    bool stats = false;
    std::uint32_t RebraidBase() const { return ownInstances; }
    std::uint32_t WheelBase() const { return ownInstances + rebraidRoom; }
    std::uint32_t Total() const { return WheelBase() + wheelRoom; }
    // (Re)makes the instances (zeroed, the tables after them), the top
    // level and its scratch at the present rooms; the old ones released
    // once the frames using them retired.
    bool MakeTop(vk::Gpu &gpu);
    VkAccelerationStructureKHR top = VK_NULL_HANDLE;
    vk::BufferId topBuffer = 0u, topScratch = 0u, bottomScratch = 0u, instances = 0u;
    vk::BufferId positions = 0u, indices = 0u, triangleClusters = 0u;
    std::array<vk::BufferId, 3> params{};
    std::uint32_t paramsSlot = 0u;
    VkDeviceAddress topAddress = 0u, topScratchAddress = 0u;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkPipeline trace = VK_NULL_HANDLE;
    // The trace's bands of rows (crowd_slices.h).
    CrowdSlicing traceSlicing{64u};
    // The casters' rays (CrowdRaysLightFrame, CrowdRaysLightCasters): the
    // light's instances (room for `lightRoom`), the node table after them
    // (from lightNodeWord), the animated parts' (lightAnimationWord); their
    // top level, built once a frame; the counters' word in casterDeferred;
    // the cascades placed for (their clip matrices) this frame; the body's
    // opening threshold (raised while the cars ask for more than the room,
    // back to lightRebraidLeast) and what they asked for (read back).
    std::uint32_t lightRoom = 0u, lightNodeWord = 0u, lightAnimationWord = 0u, lightCounterWord = 0u;
    vk::BufferId lightInstances = 0u, lightTopBuffer = 0u, lightScratch = 0u;
    VkAccelerationStructureKHR lightTop = VK_NULL_HANDLE;
    VkDeviceAddress lightTopAddress = 0u, lightScratchAddress = 0u;
    VkPipelineLayout lightLayout = VK_NULL_HANDLE;
    VkPipeline lightTrace = VK_NULL_HANDLE;
    bool lightCullFront = true;
    // One top level for the camera's rays and the light's (the light's,
    // placed by CrowdRaysLightFrame: the camera's listed cars mask 1, the
    // light's mask 2); FOREVERVIEWER_CROWD_ONE_STRUCTURE=0: a top level each.
    bool oneStructure = false;
    // The shadow tiles the visible surfaces read (CrowdRaysVisibility marks
    // them for CrowdShadowsLate's rays): 8x8 texels a bit, 512 a row.
    vk::BufferId needTiles = 0u;
    std::array<glm::mat4, 8> needClip{};
    // (The deferred shadow's split weights and first split: MarkNeeded.)
    std::array<glm::vec2, 8> needSplitWeights{};
    std::int32_t needFirstSplit = 0;
    std::array<glm::uvec4, 8> needGrid{};
    std::array<bool, 8> lightCascades{};
    // The cars near the eye drawn rather than traced (CrowdRaysNear): the
    // distance (FOREVERVIEWER_CROWD_NEAR, metres; 0: none), the lists'
    // room, their kernels and program, buffer, cluster target and depth.
    float near = 0.0f;
    std::uint32_t nearRoom = 0u;
    std::unique_ptr<vk::Program> nearCount, nearList, nearCommands, nearDraw;
    vk::BufferId nearBuffer = 0u;
    vk::TextureId nearIds = 0u, nearDepth = 0u;
    std::uint32_t nearWidth = 0u, nearHeight = 0u;
    std::array<glm::mat4, 8> lightClips{};
    float lightRebraid = 0.0f, lightRebraidLeast = 0.0f;
    std::uint32_t lightAsked = 0u, lightSeen = 0u;
    // Per cascade its cars lately (read back), the cars placed and the
    // instances they asked for (the instances a car takes), the cascades
    // placed for then (their order in the counts).
    std::array<std::uint32_t, 8> lightCascadeCars{};
    std::array<std::uint32_t, 8> lightCountedOrder{};
    std::uint32_t lightPlaced = 0u, lightPlacedAsked = 0u;
    // (What the cars asked for, the last frames read back: cascades drawn
    // every other frame ask for different cars.)
    std::array<std::uint32_t, 8> lightAskedLately{};
    // (This frame's instances: the pieces' room, then the whole cars' reserve.)
    std::uint32_t lightPieces = 0u, lightReserve = 0u;
    std::uint32_t lightAskedNext = 0u;
    // The instances built this frame (what the cars asked for lately, a
    // quarter more, within the room): more placed than that, all draw.
    std::uint32_t lightBuilt = 0u, lightRoomMost = 0u;
    // The top levels' build scratch, one for both (built one after the
    // other on the frame thread): as large as the larger needs.
    vk::BufferId scratch = 0u;
    VkDeviceSize scratchSize = 0u;
    VkDeviceAddress scratchAddress = 0u;
    void NeedScratch(vk::Gpu &gpu, VkDeviceSize size) {
        if (size <= scratchSize) return;
        if (scratch != 0u) gpu.DestroyBuffer(scratch);
        scratch = gpu.CreateBuffer(size + scratchAlign, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT);
        scratchSize = size;
        scratchAddress = AlignUp(gpu.BufferAddress(gpu.Handle(scratch)), scratchAlign);
    }
    // (Re)makes the light's instances (zeroed, the tables after them), top
    // level and scratch at `lightRoom`; the old ones released once retired.
    bool MakeLight(vk::Gpu &gpu);
    // (FOREVERVIEWER_CROWD_REBRAID_STATS: the casters' rays' times.)
    std::array<CrowdSlicing, 8> lightTraceTiming;
    CrowdSlicing lightFrameTiming;
    // (Depth from the rays: per texel of a cascade its depth; the geometry's
    // addresses.)
    vk::BufferId lightDepth = 0u, geometry = 0u;
};

bool Renderer::Crowd::Rays::MakeTop(vk::Gpu &gpu) {
    const VkDevice device = gpu.GetDevice().Handle();
    // (The old ones: released once the frames that use them retired.)
    if (top != VK_NULL_HANDLE) {
        const VkAccelerationStructureKHR old = top;
        const PFN_vkDestroyAccelerationStructureKHR release = destroy;
        gpu.Vulkan().Retire([device, old, release] { release(device, old, nullptr); });
        top = VK_NULL_HANDLE;
    }
    for (vk::BufferId *buffer : {&instances, &topBuffer})
        if (*buffer != 0u) {
            gpu.DestroyBuffer(*buffer);
            *buffer = 0u;
        }
    const VkBufferUsageFlags input = VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR |
            VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    const VkBufferUsageFlags table = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
    const std::uint32_t instanceCount = Total();
    tableWord = instanceCount * 16u;
    {
        // (Zeroed on the GPU: no copy of the whole on the host; the tables
        // uploaded after.)
        const VkDeviceSize bytes = (static_cast<VkDeviceSize>(instanceCount) * 16u + tables.size()) * 4u;
        instances = gpu.CreateBuffer(bytes, input | VK_BUFFER_USAGE_TRANSFER_DST_BIT, vk::MemoryUse::Device, nullptr);
        const VkBuffer handle = gpu.Handle(instances);
        // (The instances only: the tables' upload must not meet the fill.)
        const VkDeviceSize zeroed = static_cast<VkDeviceSize>(instanceCount) * 64u;
        if (zeroed != 0u) gpu.Record([&](VkCommandBuffer commands) { vkCmdFillBuffer(commands, handle, 0u, zeroed, 0u); });
        if (!tables.empty()) gpu.UpdateBuffer(instances, static_cast<VkDeviceSize>(tableWord) * 4u, tables.data(), tables.size() * 4u);
    }
    VkAccelerationStructureGeometryKHR topGeometry{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};
    topGeometry.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
    topGeometry.geometry.instances = {VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR};
    topGeometry.geometry.instances.data.deviceAddress = gpu.BufferAddress(gpu.Handle(instances));
    VkAccelerationStructureBuildGeometryInfoKHR topBuild{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR};
    topBuild.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
    topBuild.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
    topBuild.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    topBuild.geometryCount = 1u;
    topBuild.pGeometries = &topGeometry;
    VkAccelerationStructureBuildSizesInfoKHR topSize{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR};
    sizes(device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &topBuild, &instanceCount, &topSize);
    topBuffer = gpu.CreateBuffer(topSize.accelerationStructureSize,
                                 VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT);
    VkAccelerationStructureCreateInfoKHR info{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR};
    info.buffer = gpu.Handle(topBuffer);
    info.size = topSize.accelerationStructureSize;
    info.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
    if (create(device, &info, nullptr, &top) != VK_SUCCESS) return false;
    VkAccelerationStructureDeviceAddressInfoKHR where{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR};
    where.accelerationStructure = top;
    topAddress = address(device, &where);
    NeedScratch(gpu, topSize.buildScratchSize);
    half = 0u;
    return true;
}

// (The light's top level is built once a frame and its rays run only in the
// tiles visible surfaces read: built fast rather than for the fastest traces.)
static VkBuildAccelerationStructureFlagsKHR LightBuildFlags() {
    return VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR;
}

bool Renderer::Crowd::Rays::MakeLight(vk::Gpu &gpu) {
    const VkDevice device = gpu.GetDevice().Handle();
    if (lightTop != VK_NULL_HANDLE) {
        const VkAccelerationStructureKHR old = lightTop;
        const PFN_vkDestroyAccelerationStructureKHR release = destroy;
        gpu.Vulkan().Retire([device, old, release] { release(device, old, nullptr); });
        lightTop = VK_NULL_HANDLE;
    }
    for (vk::BufferId *buffer : {&lightInstances, &lightTopBuffer})
        if (*buffer != 0u) {
            gpu.DestroyBuffer(*buffer);
            *buffer = 0u;
        }
    const VkBufferUsageFlags input = VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR |
            VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    const VkBufferUsageFlags table = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
    lightNodeWord = lightRoom * 16u;
    lightAnimationWord = lightNodeWord + static_cast<std::uint32_t>(nodes.size()) * 8u;
    {
        const VkDeviceSize bytes = (static_cast<VkDeviceSize>(lightNodeWord) + tables.size()) * 4u;
        lightInstances = gpu.CreateBuffer(bytes, input | VK_BUFFER_USAGE_TRANSFER_DST_BIT, vk::MemoryUse::Device, nullptr);
        const VkBuffer handle = gpu.Handle(lightInstances);
        const VkDeviceSize zeroed = static_cast<VkDeviceSize>(lightNodeWord) * 4u;
        gpu.Record([&](VkCommandBuffer commands) { vkCmdFillBuffer(commands, handle, 0u, zeroed, 0u); });
        if (!tables.empty())
            gpu.UpdateBuffer(lightInstances, static_cast<VkDeviceSize>(lightNodeWord) * 4u, tables.data(), tables.size() * 4u);
    }
    VkAccelerationStructureGeometryKHR geometry{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};
    geometry.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
    geometry.geometry.instances = {VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR};
    geometry.geometry.instances.data.deviceAddress = gpu.BufferAddress(gpu.Handle(lightInstances));
    VkAccelerationStructureBuildGeometryInfoKHR build{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR};
    build.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
    build.flags = LightBuildFlags();
    build.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    build.geometryCount = 1u;
    build.pGeometries = &geometry;
    VkAccelerationStructureBuildSizesInfoKHR size{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR};
    sizes(device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &build, &lightRoom, &size);
    lightTopBuffer = gpu.CreateBuffer(size.accelerationStructureSize,
                                      VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT);
    VkAccelerationStructureCreateInfoKHR info{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR};
    info.buffer = gpu.Handle(lightTopBuffer);
    info.size = size.accelerationStructureSize;
    info.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
    if (create(device, &info, nullptr, &lightTop) != VK_SUCCESS) return false;
    VkAccelerationStructureDeviceAddressInfoKHR where{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR};
    where.accelerationStructure = lightTop;
    lightTopAddress = address(device, &where);
    NeedScratch(gpu, size.buildScratchSize);
    lightSeen = 0u;
    return true;
}

void Renderer::CrowdRaysRelease() {
    if (!crowd_ || !crowd_->rayState) return;
    Crowd::Rays &rt = *crowd_->rayState;
    if (gpu_ != nullptr) {
        const VkDevice device = gpu_->GetDevice().Handle();
        if (rt.destroy != nullptr) {
            for (const VkAccelerationStructureKHR bottom : rt.bottom)
                if (bottom != VK_NULL_HANDLE) rt.destroy(device, bottom, nullptr);
            if (rt.top != VK_NULL_HANDLE) rt.destroy(device, rt.top, nullptr);
        }
        if (rt.trace != VK_NULL_HANDLE) vkDestroyPipeline(device, rt.trace, nullptr);
        if (rt.lightTrace != VK_NULL_HANDLE) vkDestroyPipeline(device, rt.lightTrace, nullptr);
        if (rt.lightLayout != VK_NULL_HANDLE) vkDestroyPipelineLayout(device, rt.lightLayout, nullptr);
        if (rt.destroy != nullptr && rt.lightTop != VK_NULL_HANDLE) rt.destroy(device, rt.lightTop, nullptr);
        for (const vk::BufferId id : {rt.lightInstances, rt.lightTopBuffer, rt.scratch, rt.lightDepth, rt.geometry})
            if (id != 0u) gpu_->DestroyBuffer(id);
        if (rt.layout != VK_NULL_HANDLE) vkDestroyPipelineLayout(device, rt.layout, nullptr);
        for (const vk::BufferId id : {rt.topBuffer, rt.bottomScratch, rt.instances, rt.positions, rt.indices,
                                      rt.triangleClusters})
            if (id != 0u) gpu_->DestroyBuffer(id);
        for (const vk::BufferId id : rt.bottomBuffer)
            if (id != 0u) gpu_->DestroyBuffer(id);
        for (const vk::BufferId id : rt.params)
            if (id != 0u) gpu_->DestroyBuffer(id);
        if (rt.nearBuffer != 0u) gpu_->DestroyBuffer(rt.nearBuffer);
        for (const vk::TextureId id : {rt.nearIds, rt.nearDepth})
            if (id != 0u) gpu_->DestroyTexture(id);
    }
    crowd_->rayState.reset();
}

// The structures and the trace kernel, once the car is made.
bool Renderer::CrowdRaysPrepare() {
    Crowd &c = *crowd_;
    c.rayState = std::make_shared<Crowd::Rays>();
    Crowd::Rays &rt = *c.rayState;
    const auto fail = [&](const char *why) {
        std::fprintf(stderr, "crowd: not drawn: rays: %s\n", why);
        return false;
    };
    const VkDevice device = gpu_->GetDevice().Handle();
    rt.create = reinterpret_cast<PFN_vkCreateAccelerationStructureKHR>(vkGetDeviceProcAddr(device, "vkCreateAccelerationStructureKHR"));
    rt.destroy = reinterpret_cast<PFN_vkDestroyAccelerationStructureKHR>(vkGetDeviceProcAddr(device, "vkDestroyAccelerationStructureKHR"));
    rt.sizes = reinterpret_cast<PFN_vkGetAccelerationStructureBuildSizesKHR>(vkGetDeviceProcAddr(device, "vkGetAccelerationStructureBuildSizesKHR"));
    rt.address = reinterpret_cast<PFN_vkGetAccelerationStructureDeviceAddressKHR>(vkGetDeviceProcAddr(device, "vkGetAccelerationStructureDeviceAddressKHR"));
    rt.build = reinterpret_cast<PFN_vkCmdBuildAccelerationStructuresKHR>(vkGetDeviceProcAddr(device, "vkCmdBuildAccelerationStructuresKHR"));
    if (!rt.create || !rt.destroy || !rt.sizes || !rt.address || !rt.build) return fail("no structure functions");
    VkPhysicalDeviceAccelerationStructurePropertiesKHR limits{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR};
    VkPhysicalDeviceProperties2 properties{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
    properties.pNext = &limits;
    vkGetPhysicalDeviceProperties2(gpu_->GetDevice().Physical(), &properties);
    const VkDeviceSize scratchAlign = std::max<VkDeviceSize>(limits.minAccelerationStructureScratchOffsetAlignment, 256u);
    const VkBufferUsageFlags input = VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR |
            VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    const VkBufferUsageFlags table = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
    const auto &mesh = c.mesh;
    const std::uint32_t vertexCount = static_cast<std::uint32_t>(mesh.positions.size() / 3u);
    const std::uint32_t triangleCount = static_cast<std::uint32_t>(mesh.rayTriangles.size() / 3u);
    if (triangleCount == 0u) return fail("no triangles");
    const auto makeStructure = [&](VkAccelerationStructureTypeKHR type, VkDeviceSize size, vk::BufferId *buffer,
                                   VkAccelerationStructureKHR *handle, VkDeviceAddress *address) {
        *buffer = gpu_->CreateBuffer(size, VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT);
        VkAccelerationStructureCreateInfoKHR info{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR};
        info.buffer = gpu_->Handle(*buffer);
        info.size = size;
        info.type = type;
        if (rt.create(device, &info, nullptr, handle) != VK_SUCCESS) return false;
        VkAccelerationStructureDeviceAddressInfoKHR where{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR};
        where.accelerationStructure = *handle;
        *address = rt.address(device, &where);
        return true;
    };
    // The car's bottom levels, one per class: rays cull the back faces of
    // the parts that cull them and meet both faces of the others. With
    // re-braiding each class's triangles are split into a tree of pieces,
    // each node its own bottom level (the root: the class's).
    const std::size_t classes = mesh.rayClasses.size();
    if (const char *value = std::getenv("FOREVERVIEWER_CROWD_REBRAID")) rt.rebraid = std::max(0.0f, static_cast<float>(std::atof(value)));
    // (The trees: for the camera's re-braiding and the casters' rays.)
    std::uint32_t treeDepth = 6u;
    if (const char *value = std::getenv("FOREVERVIEWER_CROWD_REBRAID_DEPTH")) treeDepth = std::min(10u, static_cast<std::uint32_t>(std::atoi(value)));
    rt.stats = std::getenv("FOREVERVIEWER_CROWD_REBRAID_STATS") != nullptr;
    std::vector<std::uint32_t> rayTriangles = mesh.rayTriangles, rayTriangleClusters = mesh.rayTriangleClusters;
    rt.classRoot.assign(classes, 0u);
    // (With the groups' boxes the animated parts' classes go unused.)
    const bool boxes = std::any_of(mesh.rayClasses.begin(), mesh.rayClasses.end(), [](const auto &k) { return k.boxes; });
    for (std::size_t kind = 0u; kind < classes; ++kind) {
        const CrowdMesh::RayClass &rayClass = mesh.rayClasses[kind];
        if (rayClass.animatedPart >= 0) {
            if (boxes || static_cast<std::size_t>(rayClass.animatedPart) >= c.animations.size() ||
                c.animations[rayClass.animatedPart].kind == 0u)
                continue;
            rt.animatedClasses.push_back(static_cast<std::uint32_t>(kind));
        } else {
            rt.ownClasses.push_back(static_cast<std::uint32_t>(kind));
        }
        // (The groups' boxes and the animated parts stay whole.)
        rt.classRoot[kind] = SplitRayClass(mesh.positions, rayTriangles, rayTriangleClusters, rayClass.first, rayClass.count,
                                           rayClass.boxes || rayClass.animatedPart >= 0 ? 0u : treeDepth, 64u, rt.nodes);
    }
    if (rt.ownClasses.size() > 8u) return fail("too many classes of the car's triangles");
    const std::size_t nodeCount = rt.nodes.size();
    if (nodeCount > 0xffffu) return fail("too many pieces of the car");
    rt.positions = gpu_->CreateBuffer(mesh.positions.size() * 4u, input, vk::MemoryUse::Device, mesh.positions.data());
    rt.indices = gpu_->CreateBuffer(rayTriangles.size() * 4u, input, vk::MemoryUse::Device, rayTriangles.data());
    rt.triangleClusters = gpu_->CreateBuffer(rayTriangleClusters.size() * 4u, table, vk::MemoryUse::Device, rayTriangleClusters.data());
    std::vector<VkAccelerationStructureGeometryKHR> geometries(nodeCount);
    std::vector<VkAccelerationStructureBuildGeometryInfoKHR> bottomBuilds(nodeCount);
    std::vector<VkDeviceSize> scratchOffsets(nodeCount);
    rt.bottom.assign(nodeCount, VK_NULL_HANDLE);
    rt.bottomBuffer.assign(nodeCount, 0u);
    rt.bottomAddress.assign(nodeCount, 0u);
    VkDeviceSize scratchTotal = 0u;
    for (std::size_t node = 0u; node < nodeCount; ++node) {
        const RayNode &piece = rt.nodes[node];
        VkAccelerationStructureGeometryKHR &geometry = geometries[node];
        geometry = {VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};
        geometry.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
        geometry.flags = VK_GEOMETRY_OPAQUE_BIT_KHR;
        auto &triangles = geometry.geometry.triangles;
        triangles = {VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR};
        triangles.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
        triangles.vertexData.deviceAddress = gpu_->BufferAddress(gpu_->Handle(rt.positions));
        triangles.vertexStride = 12u;
        triangles.maxVertex = vertexCount - 1u;
        triangles.indexType = VK_INDEX_TYPE_UINT32;
        triangles.indexData.deviceAddress = gpu_->BufferAddress(gpu_->Handle(rt.indices)) + piece.first * 12ull;
        VkAccelerationStructureBuildGeometryInfoKHR &bottomBuild = bottomBuilds[node];
        bottomBuild = {VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR};
        bottomBuild.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
        bottomBuild.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
        bottomBuild.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
        bottomBuild.geometryCount = 1u;
        bottomBuild.pGeometries = &geometry;
        VkAccelerationStructureBuildSizesInfoKHR bottomSize{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR};
        rt.sizes(device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &bottomBuild, &piece.count, &bottomSize);
        if (!makeStructure(VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR, bottomSize.accelerationStructureSize,
                           &rt.bottomBuffer[node], &rt.bottom[node], &rt.bottomAddress[node]))
            return fail("the car's structure could not be made");
        bottomBuild.dstAccelerationStructure = rt.bottom[node];
        scratchOffsets[node] = scratchTotal;
        scratchTotal += (bottomSize.buildScratchSize + scratchAlign - 1u) / scratchAlign * scratchAlign;
    }
    rt.perCar = static_cast<std::uint32_t>(rt.ownClasses.size());
    rt.bottomScratch = gpu_->CreateBuffer(scratchTotal + scratchAlign, table);
    const VkDeviceAddress scratchBase = AlignUp(gpu_->BufferAddress(gpu_->Handle(rt.bottomScratch)), scratchAlign);
    for (std::size_t node = 0u; node < nodeCount; ++node)
        bottomBuilds[node].scratchData.deviceAddress = scratchBase + scratchOffsets[node];
    // The top level (see Rays): the tables first.
    // (The listed cars' own by listed slot, their room growing with them;
    // re-braiding's room growing with what the opened cars ask for, to
    // FOREVERVIEWER_CROWD_REBRAID_ROOM, 4M by default.)
    {
        const char *one = std::getenv("FOREVERVIEWER_CROWD_ONE_STRUCTURE");
        const char *light = std::getenv("FOREVERVIEWER_CROWD_CASTER_RAYS");
        rt.oneStructure = (one == nullptr || std::atoi(one) != 0) && (light == nullptr || std::atoi(light) != 0) && !boxes;
    }
    // (The cars near the eye drawn, not traced: CrowdRaysNear; with the one
    // structure, whose placement leaves them out of the camera's rays.)
    {
        const char *value = std::getenv("FOREVERVIEWER_CROWD_NEAR");
        rt.near = value != nullptr ? std::max(0.0f, static_cast<float>(std::atof(value))) : 2.5f;
        if (!rt.oneStructure) rt.near = 0.0f;
        if (rt.near > 0.0f) {
            rt.nearCount = BuildKernel(*gpu_, "crowd near count", NearLists, "#define COUNT 1\n");
            rt.nearList = BuildKernel(*gpu_, "crowd near list", NearLists);
            rt.nearCommands = BuildKernel(*gpu_, "crowd near commands", NearCommands);
            vk::ProgramSources sources;
            sources.name = "crowd near clusters";
            sources.vertex = NearVertex;
            sources.fragment = NearFragment;
            std::string nearError;
            rt.nearDraw = vk::Program::Build(gpu_->GetDevice(), sources, &nearError);
            if (!rt.nearDraw) std::fprintf(stderr, "crowd: near program: %s\n", nearError.c_str());
            if (!rt.nearCount || !rt.nearList || !rt.nearCommands || !rt.nearDraw) rt.near = 0.0f;
            rt.nearRoom = 1u << 20;
        }
    }
    rt.ownRoom = rt.oneStructure ? 0u : std::min<std::uint32_t>(c.carCount, 1u << 16);
    rt.ownInstances = rt.ownRoom * rt.perCar;
    rt.rebraidLeast = rt.rebraid;
    if (rt.rebraid > 0.0f) {
        rt.rebraidRoomMost = 1u << 22;
        if (const char *value = std::getenv("FOREVERVIEWER_CROWD_REBRAID_ROOM"))
            rt.rebraidRoomMost = std::max(1024u, static_cast<std::uint32_t>(std::atoi(value)));
        rt.rebraidRoom = rt.oneStructure ? 0u : std::min(rt.rebraidRoomMost, 1u << 19);
    }
    // (The animated parts' room grows with the cars listed.)
    if (!rt.animatedClasses.empty() && !rt.oneStructure)
        rt.wheelRoom = static_cast<std::uint32_t>(std::min<std::uint64_t>(c.carCount, 16384u) * rt.animatedClasses.size());
    rt.tables.assign(nodeCount * 8u + rt.animatedClasses.size() * 72u, 0u);
    for (std::size_t node = 0u; node < nodeCount; ++node) {
        const RayNode &piece = rt.nodes[node];
        std::uint32_t *at = rt.tables.data() + node * 8u;
        at[0] = static_cast<std::uint32_t>(rt.bottomAddress[node] & 0xffffffffu);
        at[1] = static_cast<std::uint32_t>(rt.bottomAddress[node] >> 32u);
        at[2] = piece.first;
        at[3] = piece.children;
        std::memcpy(at + 4, &piece.center.x, 12u);
        std::memcpy(at + 7, &piece.radius, 4u);
    }
    // Per animated class: its bottom level, first triangle, both faces met |
    // environment << 1, its animation (kind, wheel, follows) and its
    // target's parent, local and their inverses (crowd_wheels.cpp); its
    // parts must move alike.
    const auto same = [](const Crowd::PartAnimation &a, const Crowd::PartAnimation &b) {
        return a.kind == b.kind && a.wheel == b.wheel && a.follows == b.follows && a.parent == b.parent && a.local == b.local;
    };
    for (std::size_t k = 0u; k < rt.animatedClasses.size(); ++k) {
        const CrowdMesh::RayClass &rayClass = mesh.rayClasses[rt.animatedClasses[k]];
        const Crowd::PartAnimation &animation = c.animations[rayClass.animatedPart];
        for (const std::uint32_t part : rayClass.parts)
            if (part >= c.animations.size() || !same(c.animations[part], animation))
                return fail("the parts of a group of animated parts move differently");
        const std::uint32_t root = rt.classRoot[rt.animatedClasses[k]];
        std::uint32_t *at = rt.tables.data() + nodeCount * 8u + k * 72u;
        at[0] = static_cast<std::uint32_t>(rt.bottomAddress[root] & 0xffffffffu);
        at[1] = static_cast<std::uint32_t>(rt.bottomAddress[root] >> 32u);
        at[2] = rayClass.first;
        at[3] = (rayClass.cullBack ? 0u : 1u) | static_cast<std::uint32_t>(rayClass.environment) << 1u;
        at[4] = animation.kind;
        at[5] = animation.wheel;
        at[6] = animation.follows ? 1u : 0u;
        std::memcpy(at + 8, glm::value_ptr(animation.parent), 64u);
        std::memcpy(at + 24, glm::value_ptr(animation.local), 64u);
        std::memcpy(at + 40, glm::value_ptr(animation.inverseLocal), 64u);
        std::memcpy(at + 56, glm::value_ptr(animation.inverseParent), 64u);
        const float determinant =
                glm::determinant(glm::mat3(animation.parent * animation.local * animation.inverseLocal * animation.inverseParent));
        if (determinant < 0.0f)
            std::fprintf(stderr, "crowd: rays: animated part %d is mirrored (its facing may differ)\n", rayClass.animatedPart);
    }
    rt.scratchAlign = scratchAlign;
    if (!rt.MakeTop(*gpu_)) return fail("the crowd's structure could not be made");
    if (!rt.animatedClasses.empty())
        std::fprintf(stderr, "crowd: rays: %zu groups of animated parts placed per car (no boxes)\n", rt.animatedClasses.size());
    if (rt.rebraid > 0.0f)
        std::fprintf(stderr, "crowd: re-braiding: %zu pieces of the car (tree depth %u), threshold %.4f, room %u instances\n",
                     nodeCount, treeDepth, rt.rebraid, rt.rebraidRoom);
    // (The car's builds run now.)
    auto build = rt.build;
    gpu_->Record([&, build](VkCommandBuffer commands) {
        // Vertex and index data are build inputs, not acceleration structures.
        Barrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
                VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_SHADER_READ_BIT);
        for (std::size_t node = 0u; node < nodeCount; ++node) {
            const VkAccelerationStructureBuildRangeInfoKHR range{rt.nodes[node].count, 0u, 0u, 0u};
            const VkAccelerationStructureBuildRangeInfoKHR *ranges = &range;
            build(commands, 1u, &bottomBuilds[node], &ranges);
        }
        Barrier(commands, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
                VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR);
    });
    // The trace kernel (its own pipeline: the bindless table, a pushed
    // parameters address).
    std::vector<std::uint32_t> spirv;
    std::string error;
    if (!vk::CompileComputeGlsl(TraceSource, &spirv, &error)) {
        std::fprintf(stderr, "crowd: trace kernel: %s\n", error.c_str());
        return fail("the trace kernel does not compile");
    }
    VkShaderModuleCreateInfo moduleInfo{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    moduleInfo.codeSize = spirv.size() * 4u;
    moduleInfo.pCode = spirv.data();
    VkShaderModule module = VK_NULL_HANDLE;
    if (vkCreateShaderModule(device, &moduleInfo, nullptr, &module) != VK_SUCCESS) return fail("trace module");
    const VkDescriptorSetLayout textureSet = gpu_->Vulkan().Textures().Layout();
    VkPushConstantRange push{VK_SHADER_STAGE_COMPUTE_BIT, 0u, 16u};
    VkPipelineLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    layoutInfo.setLayoutCount = 1u;
    layoutInfo.pSetLayouts = &textureSet;
    layoutInfo.pushConstantRangeCount = 1u;
    layoutInfo.pPushConstantRanges = &push;
    if (vkCreatePipelineLayout(device, &layoutInfo, nullptr, &rt.layout) != VK_SUCCESS) {
        vkDestroyShaderModule(device, module, nullptr);
        return fail("trace layout");
    }
    VkComputePipelineCreateInfo info{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    info.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
    info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    info.stage.module = module;
    info.stage.pName = "main";
    info.layout = rt.layout;
    const VkResult made = vkCreateComputePipelines(device, VK_NULL_HANDLE, 1u, &info, nullptr, &rt.trace);
    vkDestroyShaderModule(device, module, nullptr);
    if (made != VK_SUCCESS) return fail("trace pipeline");
    for (vk::BufferId &id : rt.params) id = gpu_->CreateBuffer(sizeof(TraceParams), table, vk::MemoryUse::Upload);
    rt.needTiles = gpu_->CreateBuffer(8ull * 262144u / 8u,
                                          VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                                                  VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                          vk::MemoryUse::Device, nullptr);
    // The casters' rays (FOREVERVIEWER_CROWD_CASTER_RAYS=0: none): room
    // for FOREVERVIEWER_CROWD_CASTER_RAYS_ROOM light instances (4M by
    // default; built as many as the cars ask for lately); the body opened from FOREVERVIEWER_CROWD_CASTER_RAYS_REBRAID
    // (radius / distance, 0.05 by default; 0: whole); the faces the
    // cascades' raster keeps (FOREVERVIEWER_CROWD_CASTER_RAYS_CULL=back:
    // the front ones culled by the rays instead of the back ones).
    const char *lightSwitch = std::getenv("FOREVERVIEWER_CROWD_CASTER_RAYS");
    if ((lightSwitch == nullptr || std::atoi(lightSwitch) != 0) && !boxes) {
        rt.lightRoom = 1u << 22;
        if (const char *value = std::getenv("FOREVERVIEWER_CROWD_CASTER_RAYS_ROOM"))
            rt.lightRoom = static_cast<std::uint32_t>(std::max(4096, std::atoi(value)));
        if (const char *value = std::getenv("FOREVERVIEWER_CROWD_CASTER_RAYS_CULL")) rt.lightCullFront = std::string(value) != "back";
        rt.lightRebraidLeast = 0.05f;
        if (const char *value = std::getenv("FOREVERVIEWER_CROWD_CASTER_RAYS_REBRAID"))
            rt.lightRebraidLeast = std::max(0.0f, static_cast<float>(std::atof(value)));
        rt.lightRebraid = rt.lightRebraidLeast;
        rt.lightCounterWord = 1u + c.carCount;
        // (The room grows with what the cars ask for, to the most set.)
        rt.lightRoomMost = rt.lightRoom;
        rt.lightRoom = std::min<std::uint32_t>(rt.lightRoomMost, 1u << 20);
        {
            rt.lightRoom = static_cast<std::uint32_t>(std::min<std::uint64_t>(rt.lightRoom, AffordableInstances(*gpu_)));
            if (rt.lightRoom < 65536u) {
                std::fprintf(stderr, "crowd: casters' rays: none (%llu MB of device memory left)\n",
                             static_cast<unsigned long long>(DeviceLocalRoom(*gpu_) >> 20u));
                rt.lightRoom = 0u;
            }
        }
        if (rt.lightRoom != 0u && !rt.MakeLight(*gpu_)) return fail("the casters' structure could not be made");
        std::vector<std::uint32_t> lightSpirv;
        if (!vk::CompileComputeGlsl(LightTraceSource, &lightSpirv, &error)) {
            std::fprintf(stderr, "crowd: casters' trace kernel: %s\n", error.c_str());
            return fail("the casters' trace kernel does not compile");
        }
        VkShaderModuleCreateInfo lightModuleInfo{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        lightModuleInfo.codeSize = lightSpirv.size() * 4u;
        lightModuleInfo.pCode = lightSpirv.data();
        VkShaderModule lightModule = VK_NULL_HANDLE;
        if (vkCreateShaderModule(device, &lightModuleInfo, nullptr, &lightModule) != VK_SUCCESS) return fail("casters' trace module");
        VkPushConstantRange lightPush{VK_SHADER_STAGE_COMPUTE_BIT, 0u, sizeof(LightPush)};
        VkPipelineLayoutCreateInfo lightLayoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        lightLayoutInfo.pushConstantRangeCount = 1u;
        lightLayoutInfo.pPushConstantRanges = &lightPush;
        if (vkCreatePipelineLayout(device, &lightLayoutInfo, nullptr, &rt.lightLayout) != VK_SUCCESS) {
            vkDestroyShaderModule(device, lightModule, nullptr);
            return fail("casters' trace layout");
        }
        VkComputePipelineCreateInfo lightInfo{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        lightInfo.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
        lightInfo.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        lightInfo.stage.module = lightModule;
        lightInfo.stage.pName = "main";
        lightInfo.layout = rt.lightLayout;
        const VkResult lightMade = vkCreateComputePipelines(device, VK_NULL_HANDLE, 1u, &lightInfo, nullptr, &rt.lightTrace);
        vkDestroyShaderModule(device, lightModule, nullptr);
        if (lightMade != VK_SUCCESS) return fail("casters' trace pipeline");
        // (Depth from the rays: a cascade's texels' depths; the geometry.)
        // (Its depths' buffer is made on demand: CrowdRaysLightFrame.)
        {
            const VkDeviceAddress positions = gpu_->BufferAddress(gpu_->Handle(rt.positions));
            const VkDeviceAddress indices = gpu_->BufferAddress(gpu_->Handle(rt.indices));
            const std::array<std::uint32_t, 4> words{static_cast<std::uint32_t>(positions), static_cast<std::uint32_t>(positions >> 32u),
                                                     static_cast<std::uint32_t>(indices), static_cast<std::uint32_t>(indices >> 32u)};
            rt.geometry = gpu_->CreateBuffer(16u, table, vk::MemoryUse::Device, words.data());
        }
        std::fprintf(stderr, "crowd: casters' rays: room for %u light instances, opened from %.3f, %s faces culled\n", rt.lightRoom,
                     rt.lightRebraidLeast, rt.lightCullFront ? "front" : "back");
    }
    // (No light's top level: a top level each after all.)
    if (rt.oneStructure && rt.lightRoom == 0u) {
        rt.oneStructure = false;
        rt.ownRoom = std::min<std::uint32_t>(c.carCount, 1u << 16);
        rt.ownInstances = rt.ownRoom * rt.perCar;
        if (rt.rebraid > 0.0f) rt.rebraidRoom = std::min(rt.rebraidRoomMost, 1u << 19);
        if (!rt.animatedClasses.empty())
            rt.wheelRoom = static_cast<std::uint32_t>(std::min<std::uint64_t>(c.carCount, 16384u) * rt.animatedClasses.size());
        if (!rt.MakeTop(*gpu_)) return fail("the crowd's structure could not be made");
    }
    if (rt.oneStructure) std::fprintf(stderr, "crowd: rays: one top level for the camera and the light\n");
    return true;
}

// Whether the casters' rays take a cascade: placed for this frame with
// this clip matrix.
bool Renderer::CrowdRaysLightTakes(std::size_t cascade, const glm::mat4 &lightViewProjection) const {
    if (!crowd_ || !crowd_->rayState || cascade >= 8u) return false;
    const Crowd::Rays &rt = *crowd_->rayState;
    if (rt.stats && rt.lightCascades[cascade] && rt.lightClips[cascade] != lightViewProjection) {
        float most = 0.0f;
        for (int i = 0; i < 4; ++i)
            for (int j = 0; j < 4; ++j) most = std::max(most, std::abs(rt.lightClips[cascade][i][j] - lightViewProjection[i][j]));
        std::fprintf(stderr, "crowd: cascade %zu: the casters' matrix differs from the planned one by %g\n", cascade, most);
    }
    return rt.lightTrace != VK_NULL_HANDLE && rt.lightCascades[cascade] && rt.lightClips[cascade] == lightViewProjection;
}

// Once a frame, on the frame thread before the off-scene passes: every car
// some cascade the rays take holds, in the light's top level.
void Renderer::CrowdRaysLightFrame(const ShadowCascades &cascades) {
    if (!crowd_ || !crowd_->rayState || !crowd_->culled || crowd_->failed) return;
    Crowd &c = *crowd_;
    Crowd::Rays &rt = *c.rayState;
    rt.lightCascades = {};
    rt.needFirstSplit = cascades.firstSplit;
    for (std::size_t i = 0u; i < rt.needSplitWeights.size() && i < cascades.splitWeights.size(); ++i)
        rt.needSplitWeights[i] = cascades.splitWeights[i];
    if (!CrowdShadowsRead() && !rt.oneStructure) return;
    if (rt.lightTrace == VK_NULL_HANDLE || rt.lightRoom == 0u || !c.kernels->casterLightPlace || !c.kernels->casterLightClear) return;
    // (The cascades of at most 2.5M texels: CrowdShadows' rays; of those,
    // a cascade whose cars lately, at the instances a car took, would not
    // fit the room's most keeps the occlusion test.)
    std::array<float, 6u * 16u> clips{};
    int count = 0;
    const double perCar = rt.lightPlaced != 0u ? static_cast<double>(rt.lightPlacedAsked) / rt.lightPlaced : 8.0;
    for (std::size_t cascade = 0u; CrowdShadowsRead() && cascade < cascades.active.size() && cascade < shadow_.depthTextures.size();
         ++cascade) {
        if (!cascades.active[cascade] || shadow_.depthTextures[cascade] == 0u) continue;
        const vk::Image &depth = gpu_->ImageOf(shadow_.depthTextures[cascade]);
        if (static_cast<double>(depth.Width()) * static_cast<double>(depth.Height()) > LightRaysMostTexels()) continue;
        // (Too many even whole, a class each, in the reserve the cars whose
        // pieces would not fit take: the casters' occlusion test instead.)
        (void)perCar;
        if (static_cast<double>(rt.lightCascadeCars[cascade]) * static_cast<double>(rt.ownClasses.size() + rt.animatedClasses.size()) >
            0.9 * (rt.lightRoomMost / 4u)) {
            if (rt.stats && c.frames % 30u == 0u)
                std::fprintf(stderr, "crowd: cascade %zu: %u cars: too many for the casters' rays\n", cascade,
                             rt.lightCascadeCars[cascade]);
            continue;
        }
        rt.lightCountedOrder[static_cast<std::size_t>(count)] = static_cast<std::uint32_t>(cascade);
        // (Depth from the rays: room for the cascade's texels.)
        if (crowdOptions_.shadowDepthFromRays) {
            const VkDeviceSize texels = static_cast<VkDeviceSize>(depth.Width()) * depth.Height();
            if (rt.lightDepth == 0u || gpu_->Buf(rt.lightDepth).buffer.Size() < texels * 4u) {
                if (rt.lightDepth != 0u) gpu_->DestroyBuffer(rt.lightDepth);
                rt.lightDepth = gpu_->CreateBuffer(texels * 4u, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                                   vk::MemoryUse::Device, nullptr);
            }
        }
        // (As the cascade's pass makes its casters' matrix.)
        const float shadowSize = static_cast<float>(cascade == 0u ? baseWorldShadowMapSize_ : 1280u);
        rt.lightCascades[cascade] = true;
        rt.lightClips[cascade] = NativeDirectionalShadowRasterProjection(cascades.lightViewProjections[cascade], shadowSize);
        std::memcpy(&clips[static_cast<std::size_t>(count) * 16u], glm::value_ptr(rt.lightClips[cascade]), 64u);
        if (rt.stats && c.frames < 2u) {
            const glm::mat4 &m = rt.lightClips[cascade];
            const float sx = glm::length(glm::vec3(m[0][0], m[1][0], m[2][0])), sy = glm::length(glm::vec3(m[0][1], m[1][1], m[2][1]));
            std::fprintf(stderr, "crowd: cascade %zu: %.1f x %.1f m, texel %.3f m\n", cascade, 2.0f / sx, 2.0f / sy, 2.0f / sx / shadowSize);
        }
        ++count;
    }
    if (count == 0 && !rt.oneStructure) return;
    // (The threshold: raised while the cars ask for more than the room.)
    if (rt.lightRebraidLeast > 0.0f) {
        // (Gently both ways: a jump to half the instances and back made the
        // frames swing between too many and too few.)
        if (rt.lightAsked * 5ull > rt.lightRoomMost * 4ull) rt.lightRebraid *= 1.1f;
        else if (rt.lightAsked * 2ull < rt.lightRoomMost) rt.lightRebraid = std::max(rt.lightRebraidLeast, rt.lightRebraid / 1.05f);
    }
    if (rt.lightAsked != 0u) {
        rt.lightAskedLately[rt.lightAskedNext] = rt.lightAsked;
        rt.lightAskedNext = (rt.lightAskedNext + 1u) % static_cast<std::uint32_t>(rt.lightAskedLately.size());
        rt.lightSeen = *std::max_element(rt.lightAskedLately.begin(), rt.lightAskedLately.end());
    }
    rt.lightAsked = 0u;
    // (The room grows to what the cars asked for, a quarter more.)
    if (rt.lightSeen != 0u && rt.lightSeen + rt.lightSeen / 4u > rt.lightRoom && rt.lightRoom < rt.lightRoomMost) {
        // (Only as far as the device's memory leaves room past a reserve:
        // AffordableInstances; else the casters whole where it has no room.)
        std::uint64_t wanted = std::min<std::uint64_t>(rt.lightRoomMost, static_cast<std::uint64_t>(rt.lightSeen) * 3u / 2u);
        const std::uint64_t affordable = AffordableInstances(*gpu_);
        wanted = std::min<std::uint64_t>(wanted, affordable == ~0ull ? wanted : rt.lightRoom + affordable);
        if (wanted <= rt.lightRoom) {
            if (rt.stats) std::fprintf(stderr, "crowd: the light's room cannot grow: %llu MB of device memory left\n",
                                       static_cast<unsigned long long>(DeviceLocalRoom(*gpu_) >> 20u));
            rt.lightRoomMost = rt.lightRoom;
            goto built;
        }
        rt.lightRoom = static_cast<std::uint32_t>(wanted);
        if (rt.stats) std::fprintf(stderr, "crowd: the light's room grows to %u instances\n", rt.lightRoom);
        const std::uint32_t seen = rt.lightSeen;
        if (!rt.MakeLight(*gpu_)) {
            std::fprintf(stderr, "crowd: the casters' structure could not be remade\n");
            rt.lightCascades = {};
            rt.lightRoom = rt.lightRoomMost = 0u;
            return;
        }
        rt.lightSeen = seen;
    }
built:
    // (The pieces' room as before, then the reserve the cars whose pieces
    // would not fit take whole: one instance a class, every car at most.)
    // (The reserve only where the pieces lately asked for more than their
    // room could take: inactive instances cost the build nearly as much.)
    {
        const std::uint32_t full = std::min<std::uint32_t>(rt.lightRoom / 4u, c.carCount * 4u);
        const std::uint64_t wanted = static_cast<std::uint64_t>(rt.lightSeen) + rt.lightSeen / 4u + 4096u;
        // (Below its most the room grows instead.)
        const bool most = rt.lightRoom >= rt.lightRoomMost;
        rt.lightReserve = rt.lightSeen == 0u || (most && wanted > rt.lightRoom - full) ? full : std::min<std::uint32_t>(full, 16384u);
        rt.lightPieces = rt.lightSeen == 0u
                ? rt.lightRoom - rt.lightReserve
                : static_cast<std::uint32_t>(std::clamp<std::uint64_t>(wanted, 65536u, rt.lightRoom - rt.lightReserve));
        rt.lightBuilt = rt.lightPieces + rt.lightReserve;
    }
    vk::Frame &frame = *gpu_->CurrentFrame();
    rt.lightFrameTiming.Measure(gpu_->Vulkan(), frame.Number(), gpu_->GetDevice().Capabilities().timestampPeriodNs, nullptr, 1u);
    if (rt.stats) std::fprintf(stderr, "crowd: the light's instances placed and built in %.2f ms\n", rt.lightFrameTiming.lastMs);
    CrowdSlicing::Pending timing;
    timing.frame = frame.Number();
    timing.total = 1u;
    std::array<std::uint32_t, 2> queries{frame.SpareTimestamp(), ~0u};
    // The counters: last frame's count kept, this frame's and no-room cleared.
    {
        VkCommandBuffer commands = gpu_->Outside();
        if (queries[0] != ~0u) frame.WriteTimestamp(queries[0], VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT);
        Barrier(commands, ComputeStages | VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR | VK_PIPELINE_STAGE_TRANSFER_BIT,
                ComputeAccess | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT);
        const VkBufferCopy keep{rt.lightCounterWord * 4ull, (rt.lightCounterWord + 1u) * 4ull, 4u};
        vkCmdCopyBuffer(commands, gpu_->Handle(c.casterDeferred), gpu_->Handle(c.casterDeferred), 1u, &keep);
        Barrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT,
                VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
        vkCmdFillBuffer(commands, gpu_->Handle(c.casterDeferred), rt.lightCounterWord * 4ull, 4u, 0u);
        vkCmdFillBuffer(commands, gpu_->Handle(c.casterDeferred), (rt.lightCounterWord + 2u) * 4ull, 8u, 0u);
        Barrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, ComputeStages, ComputeAccess);
    }
    vk::DrawState &values = *c.kernels->values;
    vk::Program &clear = *c.kernels->casterLightClear;
    CrowdValues(clear, 0u);
    values.Set(clear.Uniform("uLightRoom"), static_cast<int>(rt.lightRoom), static_cast<int>(rt.lightNodeWord),
               static_cast<int>(rt.lightAnimationWord), static_cast<int>(rt.lightCounterWord));
    values.StorageBuffer(5u, rt.lightInstances);
    values.StorageBuffer(7u, c.casterDeferred);
    CrowdDispatch(clear, rt.lightRoom, 0u, true);
    vk::Program &place = *c.kernels->casterLightPlace;
    CrowdValues(place, 0u);
    std::array<std::int32_t, 32> classes{}, roots{};
    for (std::size_t kind = 0u; kind < rt.perCar; ++kind) {
        const CrowdMesh::RayClass &rayClass = c.mesh.rayClasses[rt.ownClasses[kind]];
        const std::uint32_t root = rt.classRoot[rt.ownClasses[kind]];
        classes[kind * 4u] = static_cast<std::int32_t>(rt.bottomAddress[root] & 0xffffffffu);
        classes[kind * 4u + 1u] = static_cast<std::int32_t>(rt.bottomAddress[root] >> 32u);
        classes[kind * 4u + 2u] = static_cast<std::int32_t>(rayClass.first);
        classes[kind * 4u + 3u] = (rayClass.cullBack ? 0 : 1) | rayClass.environment << 1;
        roots[kind * 4u] = static_cast<std::int32_t>(root);
        roots[kind * 4u + 1u] = rt.nodes[root].children != 0xffffffffu ? 1 : 0;
    }
    values.SetMatrix4(place.Uniform("uCascades"), clips.data(), count);
    values.Set(place.Uniform("uCascadeCount"), count, 0, 0, 0);
    values.SetInts(place.Uniform("uRayClasses"), classes.data(), 4u, 8u);
    values.SetInts(place.Uniform("uRayRoots"), roots.data(), 4u, 8u);
    values.Set(place.Uniform("uLight"), static_cast<int>(rt.perCar), static_cast<int>(rt.animatedClasses.size()), 0, 0);
    values.Set(place.Uniform("uLightRoom"), static_cast<int>(rt.lightPieces), static_cast<int>(rt.lightNodeWord),
               static_cast<int>(rt.lightAnimationWord), static_cast<int>(rt.lightCounterWord));
    values.Set(place.Uniform("uLightReserve"), static_cast<int>(rt.lightPieces), static_cast<int>(rt.lightReserve), 0, 0);
    // (FOREVERVIEWER_CROWD_CASTER_RAYS_REBRAID_UNLISTED: the threshold of the cars
    // only the light's rays meet, never below the listed cars'.)
    static const float unlisted = [] {
        const char *value = std::getenv("FOREVERVIEWER_CROWD_CASTER_RAYS_REBRAID_UNLISTED");
        return value != nullptr ? static_cast<float>(std::atof(value)) : 0.5f;
    }();
    values.Set(place.Uniform("uLightRebraid"), rt.lightRebraid, std::max(rt.lightRebraid, unlisted), 0.0f, 0.0f);
    // (z: the near distance: those cars drawn, left out of the camera's rays.)
    int nearBits = 0;
    const float nearDistance = rt.oneStructure && rt.nearDraw ? rt.near : 0.0f;
    std::memcpy(&nearBits, &nearDistance, 4u);
    values.Set(place.Uniform("uLightCamera"), rt.oneStructure ? 1 : 0, static_cast<int>(c.carSlotWord), nearBits, 0);
    // (The cars whose shadow can fall in the view only, where only the
    // view's surfaces read the cascades these rays fill: CrowdSunLatePlanned;
    // the water's captures read the base cascade, never filled by rays.)
    {
        std::array<float, 6u * 4u> planes{};
        glm::vec4 away(0.0f);
        if (count > 0 && CrowdSunLatePlanned()) {
            const glm::mat4 &v = c.viewProjection;
            const glm::vec4 r0(v[0][0], v[1][0], v[2][0], v[3][0]), r1(v[0][1], v[1][1], v[2][1], v[3][1]),
                    r2(v[0][2], v[1][2], v[2][2], v[3][2]), r3(v[0][3], v[1][3], v[2][3], v[3][3]);
            // (Near and far as wide as any depth convention takes them.)
            const std::array<glm::vec4, 6> sides{r3 + r0, r3 - r0, r3 + r1, r3 - r1, r3 + r2, r3 - r2};
            for (std::size_t i = 0u; i < 6u; ++i) std::memcpy(&planes[i * 4u], glm::value_ptr(sides[i]), 16u);
            // (Away from the sun: along which the light's clip keeps x and
            // y, downward. The reach: a lookup reads its texel and two
            // around (MarkNeeded's), four texels of the coarsest cascade.)
            float reach = 0.0f;
            glm::vec3 along(0.0f);
            for (int i = 0; i < count; ++i) {
                const std::size_t cascade = rt.lightCountedOrder[static_cast<std::size_t>(i)];
                const glm::mat4 &m = rt.lightClips[cascade];
                const glm::vec3 a(m[0][0], m[1][0], m[2][0]), b(m[0][1], m[1][1], m[2][1]);
                if (i == 0) along = glm::normalize(glm::cross(a, b));
                const float size = static_cast<float>(cascade == 0u ? baseWorldShadowMapSize_ : 1280u);
                reach = std::max(reach, 2.0f / std::min(glm::length(a), glm::length(b)) / size);
            }
            if (along.y > 0.0f) along = -along;
            if (std::isfinite(reach) && std::isfinite(along.x) && along.y < -0.01f) away = glm::vec4(along, 4.0f * reach + 0.1f);
            if (rt.stats && c.frames % 30u == 0u)
                std::fprintf(stderr, "crowd: the light's cars: those whose shadow can fall in the view (away %.3f %.3f %.3f, reach %.2f m; sun %.3f %.3f %.3f)\n",
                             away.x, away.y, away.z, away.w, mood_.sunDirection[0], mood_.sunDirection[1], mood_.sunDirection[2]);
        }
        values.SetFloats(place.Uniform("uViewPlanes"), planes.data(), 4u, 6u);
        values.Set(place.Uniform("uViewAway"), away.x, away.y, away.z, away.w);
    }
    values.StorageBuffer(5u, rt.lightInstances);
    values.StorageBuffer(7u, c.casterDeferred);
    CrowdDispatch(place, c.carCount, 0u, true);
    VkCommandBuffer commands = gpu_->Outside();
    Barrier(commands, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT,
            VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_SHADER_READ_BIT);
    VkAccelerationStructureGeometryKHR geometry{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};
    geometry.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
    geometry.geometry.instances = {VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR};
    geometry.geometry.instances.data.deviceAddress = gpu_->BufferAddress(gpu_->Handle(rt.lightInstances));
    VkAccelerationStructureBuildGeometryInfoKHR build{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR};
    build.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
    build.flags = LightBuildFlags();
    build.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    build.geometryCount = 1u;
    build.pGeometries = &geometry;
    build.dstAccelerationStructure = rt.lightTop;
    build.scratchData.deviceAddress = rt.scratchAddress;
    const VkAccelerationStructureBuildRangeInfoKHR range{rt.lightBuilt, 0u, 0u, 0u};
    const VkAccelerationStructureBuildRangeInfoKHR *ranges = &range;
    // (Last frame's rays read the top level; the camera's build used the scratch.)
    Barrier(commands, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR,
            VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR);
    Barrier(commands, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
            VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
            VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
            VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR);
    rt.build(commands, 1u, &build, &ranges);
    Barrier(commands, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR);
    if (queries[0] != ~0u) {
        queries[1] = frame.SpareTimestamp();
        if (queries[1] != ~0u) {
            frame.WriteTimestamp(queries[1], VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
            timing.queries.push_back(queries);
            if (rt.lightFrameTiming.pending.size() < 16u) rt.lightFrameTiming.pending.push_back(std::move(timing));
        }
    }
    CrowdSubmit();
}

// In a cascade the rays take (outside its pass; its marks cleared): one ray
// per texel through the light's top level; the cars met marked (1 + car).
vk::BufferId Renderer::CrowdRaysLightDepth() const {
    return crowd_ && crowd_->rayState ? crowd_->rayState->lightDepth : 0u;
}

void Renderer::CrowdRaysLightCasters(std::size_t cascade, const glm::mat4 &lightViewProjection, const glm::vec4 &viewport,
                                     bool flipRows, vk::BufferId marksBuffer, std::uint32_t wordsPerCar, bool depth,
                                     float biasUnits, float biasSlope) {
    Crowd &c = *crowd_;
    Crowd::Rays &rt = *c.rayState;
    vk::Frame &frame = *gpu_->CurrentFrame();
    const double period = gpu_->GetDevice().Capabilities().timestampPeriodNs;
    CrowdSlicing &traceTiming = rt.lightTraceTiming[std::min<std::size_t>(cascade, 7u)];
    traceTiming.Measure(gpu_->Vulkan(), frame.Number(), period, nullptr, 1u);
    if (rt.stats) std::fprintf(stderr, "crowd: cascade %zu: casters' rays: tracing %.2f ms\n", cascade, traceTiming.lastMs);
    CrowdSlicing::Pending tracing;
    tracing.frame = frame.Number();
    tracing.total = 1u;
    LightPush push{};
    const glm::mat4 inverse = glm::inverse(lightViewProjection);
    std::memcpy(push.inverseClip, glm::value_ptr(inverse), 64u);
    push.viewport[0] = viewport.x;
    push.viewport[1] = viewport.y;
    push.viewport[2] = viewport.z;
    push.viewport[3] = viewport.w;
    push.top[0] = static_cast<std::uint32_t>(rt.lightTopAddress);
    push.top[1] = static_cast<std::uint32_t>(rt.lightTopAddress >> 32u);
    const VkDeviceAddress marks = gpu_->BufferAddress(gpu_->Handle(marksBuffer));
    push.marks[0] = static_cast<std::uint32_t>(marks);
    push.marks[1] = static_cast<std::uint32_t>(marks >> 32u);
    const VkDeviceAddress triangleClusters = gpu_->BufferAddress(gpu_->Handle(rt.triangleClusters));
    push.triangleClusters[0] = static_cast<std::uint32_t>(triangleClusters);
    push.triangleClusters[1] = static_cast<std::uint32_t>(triangleClusters >> 32u);
    push.wordsPerCar = wordsPerCar;
    push.flags = (flipRows ? 1u : 0u) | (rt.lightCullFront ? 2u : 0u) | (depth ? 4u : 0u) | (rt.oneStructure ? 8u : 0u);
    // (After the camera's rays: only the tiles its visible surfaces read.)
    const bool needed = c.sunLate && rt.needTiles != 0u && cascade < 8u && rt.needGrid[cascade].x != 0u;
    push.biasUnits = biasUnits;
    push.biasSlope = biasSlope;
    // (The samples at the texels' centres: checked against frames.)
    push.viewport[0] = 0.0f;
    push.viewport[1] = 0.0f;
    // (16: only the tiles marked; their words' address in the offset's place.)
    if (needed) {
        const VkDeviceAddress tiles = gpu_->BufferAddress(gpu_->Handle(rt.needTiles)) + cascade * 262144ull / 8u;
        const std::uint32_t low = static_cast<std::uint32_t>(tiles), high = static_cast<std::uint32_t>(tiles >> 32u);
        std::memcpy(&push.viewport[0], &low, 4u);
        std::memcpy(&push.viewport[1], &high, 4u);
        push.flags |= 16u;
    }
    if (depth) {
        const VkDeviceAddress geometry = gpu_->BufferAddress(gpu_->Handle(rt.geometry));
        push.triangleClusters[0] = static_cast<std::uint32_t>(geometry);
        push.triangleClusters[1] = static_cast<std::uint32_t>(geometry >> 32u);
    }
    Barrier(gpu_->Outside(), VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, ComputeStages, ComputeAccess);
    // (In bands of rows, each submitted on its own, timed.)
    const std::uint32_t width = static_cast<std::uint32_t>(viewport.z), height = static_cast<std::uint32_t>(viewport.w);
    constexpr std::uint32_t BandRows = 64u;
    for (std::uint32_t first = 0u; first < height; first += BandRows) {
        VkCommandBuffer commands = gpu_->Outside();
        std::array<std::uint32_t, 2> queries{frame.SpareTimestamp(), ~0u};
        if (queries[0] != ~0u) frame.WriteTimestamp(queries[0], VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT);
        push.firstRow = first;
        vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_COMPUTE, rt.lightTrace);
        vkCmdPushConstants(commands, rt.lightLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0u, sizeof push, &push);
        vkCmdDispatch(commands, (width + 7u) / 8u, (std::min(BandRows, height - first) + 7u) / 8u, 1u);
        if (queries[0] != ~0u) {
            queries[1] = frame.SpareTimestamp();
            if (queries[1] != ~0u) {
                frame.WriteTimestamp(queries[1], VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
                tracing.queries.push_back(queries);
            }
        }
        gpu_->Vulkan().Kick();
    }
    if (!tracing.queries.empty() && traceTiming.pending.size() < 64u) traceTiming.pending.push_back(std::move(tracing));
    Barrier(gpu_->Outside(), VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, ComputeStages, ComputeAccess);
}

// The listing's ray values: the instances it writes and the car's bottom level.
void Renderer::CrowdRaysListValues() {
    Crowd &c = *crowd_;
    Crowd::Rays &rt = *c.rayState;
    const auto prepareInstanceWrites = [&] {
        // Either room may be new (including deferred fills), or have been
        // read by the previous frame's top-level build.
        Barrier(gpu_->Outside(), VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT,
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
    };
    vk::DrawState &values = *c.kernels->values;
    // Per class: its bottom level's address, its first triangle, whether
    // rays meet both faces and its environment.
    std::array<std::int32_t, 32> classes{};
    std::array<std::int32_t, 32> roots{};
    for (std::size_t kind = 0u; kind < rt.perCar; ++kind) {
        const CrowdMesh::RayClass &rayClass = c.mesh.rayClasses[rt.ownClasses[kind]];
        const std::uint32_t root = rt.classRoot[rt.ownClasses[kind]];
        classes[kind * 4u] = static_cast<std::int32_t>(rt.bottomAddress[root] & 0xffffffffu);
        classes[kind * 4u + 1u] = static_cast<std::int32_t>(rt.bottomAddress[root] >> 32u);
        classes[kind * 4u + 2u] = static_cast<std::int32_t>(rayClass.first);
        classes[kind * 4u + 3u] = (rayClass.cullBack ? 0 : 1) | rayClass.environment << 1 | (rayClass.boxes ? 8 : 0);
        roots[kind * 4u] = static_cast<std::int32_t>(root);
        roots[kind * 4u + 1u] = rt.nodes[root].children != 0xffffffffu ? 1 : 0;
    }
    const vk::Program &program = *c.kernels->listCars;
    values.SetInts(program.Uniform("uRayClasses"), classes.data(), 4u, 8u);
    values.SetInts(program.Uniform("uRayRoots"), roots.data(), 4u, 8u);
    values.Set(program.Uniform("uOneStructure"), rt.oneStructure ? 1 : 0, static_cast<int>(c.carSlotWord), 0, 0);
    if (rt.oneStructure) {
        prepareInstanceWrites();
        values.StorageBuffer(5u, rt.instances);
        return;
    }
    // The rooms grow to what the cars asked for lately, half as much again,
    // as far as the device's memory leaves (~400 bytes an instance with the
    // top level, half of what is left): the listed cars' own, the animated
    // parts', re-braiding's (else its threshold rises while the opened cars
    // ask for more than its room; it falls back while they ask for little).
    {
        const std::uint32_t listed = *std::max_element(rt.listedLately.begin(), rt.listedLately.end());
        const std::uint32_t nodes = *std::max_element(rt.nodesLately.begin(), rt.nodesLately.end());
        std::uint64_t affordable = AffordableInstances(*gpu_);
        bool remake = false;
        const auto grow = [&](std::uint32_t &room, std::uint64_t asked, std::uint64_t most, std::uint32_t per) {
            if (asked * per <= static_cast<std::uint64_t>(room) * per || room >= most) return;
            std::uint64_t wanted = std::min<std::uint64_t>(most, asked + asked / 2u);
            wanted = std::min<std::uint64_t>(wanted, room + affordable / std::max(per, 1u));
            if (wanted <= room) return;
            affordable -= (wanted - room) * per;
            room = static_cast<std::uint32_t>(wanted);
            remake = true;
        };
        grow(rt.ownRoom, listed, c.carCount, rt.perCar);
        if (rt.askedWheels > rt.wheelRoom)
            grow(rt.wheelRoom, rt.askedWheels, static_cast<std::uint64_t>(c.carCount) * rt.animatedClasses.size(), 1u);
        rt.askedWheels = 0u;
        if (rt.rebraid > 0.0f) grow(rt.rebraidRoom, nodes, rt.rebraidRoomMost, 1u);
        if (remake) {
            rt.ownInstances = rt.ownRoom * rt.perCar;
            if (rt.stats)
                std::fprintf(stderr, "crowd: rays: rooms grow: %u listed cars, %u animated parts, %u nodes\n", rt.ownRoom,
                             rt.wheelRoom, rt.rebraidRoom);
            if (!rt.MakeTop(*gpu_)) std::fprintf(stderr, "crowd: rays: the crowd's structure could not be remade\n");
        }
    }
    values.Set(program.Uniform("uBottomInfo"), static_cast<int>(rt.perCar), static_cast<int>(rt.ownRoom), 0, 0);
    if (rt.rebraid > 0.0f) {
        if (rt.askedNodes > rt.rebraidRoom) rt.rebraid *= 1.5f;
        else if (rt.askedNodes * 3ull < rt.rebraidRoom) rt.rebraid = std::max(rt.rebraidLeast, rt.rebraid / 1.25f);
        rt.askedNodes = 0u;
    }
    const auto setRegions = [&](const vk::Program &to) {
        values.Set(to.Uniform("uRebraidWords"), static_cast<int>(rt.tableWord), static_cast<int>(rt.RebraidBase()),
                   static_cast<int>(rt.rebraidRoom), 0);
        values.Set(to.Uniform("uAnimatedRays"), static_cast<int>(rt.animatedClasses.size()),
                   static_cast<int>(rt.tableWord + rt.nodes.size() * 8u), static_cast<int>(rt.WheelBase()),
                   static_cast<int>(rt.wheelRoom));
    };
    prepareInstanceWrites();
    // The appended instances last frame wrote made inactive (then the
    // listing's values again).
    {
        vk::Program &clear = *c.kernels->clearInstances;
        CrowdValues(clear, 0u);
        setRegions(clear);
        values.Set(clear.Uniform("uBottomInfo"), static_cast<int>(rt.perCar), static_cast<int>(rt.ownRoom), 0, 0);
        values.StorageBuffer(5u, rt.instances);
        CrowdDispatch(clear, std::max({rt.rebraidRoom, rt.wheelRoom, rt.ownInstances}), 0u, true);
        CrowdValues(*c.kernels->listCars, 0u);
        values.SetInts(program.Uniform("uRayClasses"), classes.data(), 4u, 8u);
        values.SetInts(program.Uniform("uRayRoots"), roots.data(), 4u, 8u);
        values.Set(program.Uniform("uBottomInfo"), static_cast<int>(rt.perCar), static_cast<int>(rt.ownRoom), 0, 0);
    }
    setRegions(program);
    values.Set(program.Uniform("uRebraid"), rt.rebraid, 0.0f, 0.0f, 0.0f);
    values.StorageBuffer(5u, rt.instances);
}

// The rays' buffers by name and size (FOREVERVIEWER_CROWD_MEMORY).
void Renderer::CrowdRaysMemory(std::vector<std::pair<std::string, VkDeviceSize>> *out) {
    if (!crowd_ || !crowd_->rayState) return;
    const Crowd::Rays &rt = *crowd_->rayState;
    const auto add = [&](const char *name, vk::BufferId id) {
        if (id != 0u) out->push_back({name, gpu_->Buf(id).buffer.Size()});
    };
    VkDeviceSize bottoms = 0u;
    for (const vk::BufferId id : rt.bottomBuffer)
        if (id != 0u) bottoms += gpu_->Buf(id).buffer.Size();
    out->push_back({"rays: bottom levels", bottoms});
    add("rays: bottom scratch", rt.bottomScratch);
    add("rays: camera instances", rt.instances);
    add("rays: camera top level", rt.topBuffer);
    add("rays: top levels' scratch", rt.scratch);
    add("rays: light instances", rt.lightInstances);
    add("rays: light top level", rt.lightTopBuffer);
    add("rays: positions", rt.positions);
    add("rays: indices", rt.indices);
}

// A frame's counts read back (crowd.cpp): what the cars asked for.
void Renderer::CrowdRaysCounts(const std::uint32_t *counts) {
    if (!crowd_ || !crowd_->rayState) return;
    Crowd::Rays &rt = *crowd_->rayState;
    // (The near cars' lists overflowed: twice the room, made anew.)
    if ((counts[37] & 128u) != 0u && rt.near > 0.0f && rt.nearRoom < (1u << 23) && rt.nearBuffer != 0u) {
        rt.nearRoom *= 2u;
        gpu_->DestroyBuffer(rt.nearBuffer);
        rt.nearBuffer = 0u;
    }
    rt.askedNodes = std::max(rt.askedNodes, counts[48]);
    rt.askedWheels = std::max(rt.askedWheels, counts[51]);
    rt.listedLately[rt.lately] = counts[0];
    rt.nodesLately[rt.lately] = counts[48];
    rt.lately = (rt.lately + 1u) % static_cast<std::uint32_t>(rt.listedLately.size());
    rt.lightAsked = std::max(rt.lightAsked, counts[58]);
    if (counts[39] != 0u) {
        rt.lightPlaced = counts[39];
        rt.lightPlacedAsked = counts[58];
    }
    // (The counts are of the cascades placed for three frames ago: their
    // order then is close enough; a cascade not placed for keeps its last.)
    for (std::uint32_t i = 0u; i < 6u; ++i)
        if (counts[40u + i] != 0u) rt.lightCascadeCars[rt.lightCountedOrder[i]] = counts[40u + i];
    if (rt.stats)
        std::fprintf(stderr, "crowd: listed %u; re-braiding (threshold %.4f): %u cars opened into %u nodes, %u refused; "
                     "animated parts: %u placed, %u cars refused\n",
                     counts[0], rt.rebraid, counts[49], counts[48], counts[50], counts[51], counts[52]);
    if (rt.stats && rt.lightTrace != VK_NULL_HANDLE)
        std::fprintf(stderr, "crowd: the light's instances: %u asked for (built %u, room %u%s), opened from %.4f\n", counts[58],
                     rt.lightBuilt, rt.lightRoom, counts[59] != 0u ? ", too few" : "", rt.lightRebraid);
}

// Before the frame's passes, once the cars are listed: the top level.
void Renderer::CrowdRaysCull() {
    Crowd &c = *crowd_;
    Crowd::Rays &rt = *c.rayState;
    // (The one top level: built with the light's, CrowdRaysLightFrame.)
    if (rt.oneStructure) return;
    VkCommandBuffer commands = gpu_->Outside();
    // The instance list is read as buffer data, not as the referenced BLASes.
    Barrier(commands, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT,
            VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_SHADER_READ_BIT);
    VkAccelerationStructureGeometryKHR topGeometry{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};
    topGeometry.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
    topGeometry.geometry.instances = {VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR};
    topGeometry.geometry.instances.data.deviceAddress = gpu_->BufferAddress(gpu_->Handle(rt.instances));
    VkAccelerationStructureBuildGeometryInfoKHR topBuild{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR};
    topBuild.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
    topBuild.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
    topBuild.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    topBuild.geometryCount = 1u;
    topBuild.pGeometries = &topGeometry;
    topBuild.dstAccelerationStructure = rt.top;
    topBuild.scratchData.deviceAddress = rt.scratchAddress;
    const VkAccelerationStructureBuildRangeInfoKHR range{rt.Total(), 0u, 0u, 0u};
    const VkAccelerationStructureBuildRangeInfoKHR *ranges = &range;
    // (Last frame's trace read the top level; the light's build used the scratch.)
    Barrier(commands, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR,
            VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR);
    Barrier(commands, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
            VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
            VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
            VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR);
    rt.build(commands, 1u, &topBuild, &ranges);
    Barrier(commands, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR);
}

// In the scene's colour pass (ending it: the depth becomes readable): a
// ray per pixel marks the cluster it meets.
// The listed cars near the eye (Rays::near) drawn into the cluster target
// over a copy of the world's depth (see NearLists); false where there are
// none to draw (the rays then take every car).
bool Renderer::CrowdRaysNear(vk::DrawState &ds, vk::TextureId sceneDepth) {
    Crowd &c = *crowd_;
    Crowd::Rays &rt = *c.rayState;
    if (rt.near <= 0.0f || !rt.oneStructure || !rt.nearDraw) return false;
    const std::uint32_t clusters = c.mesh.clusterCount, listWord = 8u * clusters;
    if (rt.nearBuffer == 0u) {
        const std::vector<std::uint32_t> zeros(static_cast<std::size_t>(listWord) + 2u * rt.nearRoom, 0u);
        rt.nearBuffer = gpu_->CreateBuffer(zeros.size() * 4u,
                                           VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT |
                                                   VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                           vk::MemoryUse::Device, zeros.data());
    }
    const vk::PassTarget scene = gpu_->CurrentTarget();
    const auto viewport = ds.CurrentViewport();
    const vk::Image &depthImage = gpu_->ImageOf(sceneDepth);
    const std::uint32_t width = depthImage.Desc().width, height = depthImage.Desc().height;
    if (rt.nearWidth != width || rt.nearHeight != height) {
        if (rt.nearIds != 0u) gpu_->DestroyTexture(rt.nearIds);
        if (rt.nearDepth != 0u) gpu_->DestroyTexture(rt.nearDepth);
        vk::ImageDesc desc;
        desc.format = VK_FORMAT_R32_SFLOAT;
        desc.width = width;
        desc.height = height;
        desc.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        rt.nearIds = gpu_->CreateTexture(desc, "crowd near clusters");
        desc.format = depthImage.Desc().format;
        desc.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        rt.nearDepth = gpu_->CreateTexture(desc, "crowd near depth");
        rt.nearWidth = width;
        rt.nearHeight = height;
    }
    // The lists: per cluster the near cars that draw it.
    vk::DrawState &values = *c.kernels->values;
    float nearDistance = rt.near;
    int nearBits = 0;
    std::memcpy(&nearBits, &nearDistance, 4u);
    const auto set = [&](vk::Program &program) {
        CrowdValues(program, 0u);
        values.Set(program.Uniform("uNear"), static_cast<int>(clusters), static_cast<int>(rt.nearRoom), static_cast<int>(listWord),
                   nearBits);
        values.StorageBuffer(7u, rt.nearBuffer);
    };
    Barrier(gpu_->Outside(), DrawStages | ComputeStages, DrawAccess | ComputeAccess, ComputeStages, ComputeAccess);
    set(*rt.nearCount);
    CrowdDispatchIndirect(*rt.nearCount, 4u, 0u, true);
    set(*rt.nearCommands);
    gpu_->Dispatch(*rt.nearCommands, values, {}, 1u, 1u);
    Barrier(gpu_->Outside(), VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, ShaderAccess, ComputeStages, ComputeAccess);
    set(*rt.nearList);
    CrowdDispatchIndirect(*rt.nearList, 4u, 0u, true);
    Barrier(gpu_->Outside(), VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, DrawStages, DrawAccess);
    CrowdSubmit();
    // Their clusters over the world's depth.
    gpu_->CopyImage(gpu_->ImageOf(sceneDepth), 0u, 0u, 0, 0, gpu_->ImageOf(rt.nearDepth), 0u, 0u, 0, 0, width, height,
                    VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT);
    gpu_->SetTarget(TextureTarget(*gpu_, rt.nearIds, rt.nearDepth));
    ds.Viewport(viewport.x, viewport.y, viewport.width, viewport.height);
    ds.ClearColor(0.0f, 0.0f, 0.0f, 0.0f, 0u);
    const vk::Program &program = *rt.nearDraw;
    ds.UseProgram(&program);
    ds.SetMatrix4(program.Uniform("uViewProjection"), glm::value_ptr(c.viewProjection));
    ds.StorageBuffer(1u, c.work);
    ds.StorageBuffer(6u, c.meshWords);
    ds.StorageBuffer(7u, rt.nearBuffer);
    ds.Blend(false);
    ds.DepthTest(true);
    ds.DepthWrite(true);
    ds.DepthCompare(VK_COMPARE_OP_LESS);
    vk::VertexInputState &input = ds.Vertices();
    input.Clear();
    input.indexBuffer = gpu_->Handle(c.drawIndices);
    input.indexOffset = 0u;
    input.indexType = VK_INDEX_TYPE_UINT32;
    ds.Topology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
    for (std::size_t part = 0u; part < c.mesh.parts.size(); ++part) {
        const CrowdMesh::Part &meshPart = c.mesh.parts[part];
        if (meshPart.commands == 0u || meshPart.group != 0u) continue;
        ds.Set(program.Uniform("uNearDraw"), static_cast<int>(listWord), static_cast<int>(meshPart.firstVertex),
               static_cast<int>(rt.nearRoom), 0);
        ds.Cull(meshPart.cullBack ? VK_CULL_MODE_BACK_BIT : VK_CULL_MODE_NONE, VK_FRONT_FACE_COUNTER_CLOCKWISE);
        ds.DrawIndexedIndirect(gpu_->Handle(rt.nearBuffer), (3ull * clusters + meshPart.firstCommand * 5ull) * 4u, meshPart.commands,
                               20u);
    }
    ds.Cull(VK_CULL_MODE_NONE, VK_FRONT_FACE_COUNTER_CLOCKWISE);
    CrowdSubmit();
    Barrier(gpu_->Outside(), DrawStages, DrawAccess, ComputeStages, ComputeAccess);
    gpu_->SetTarget(scene);
    ds.Viewport(viewport.x, viewport.y, viewport.width, viewport.height);
    return true;
}

void Renderer::CrowdRaysVisibility(vk::DrawState &ds, const glm::mat4 &viewProjection, vk::TextureId sceneDepth) {
    Crowd &c = *crowd_;
    Crowd::Rays &rt = *c.rayState;
    const auto viewport = ds.CurrentViewport();
    const std::uint32_t width = static_cast<std::uint32_t>(viewport.width), height = static_cast<std::uint32_t>(viewport.height);
    if (width == 0u || height == 0u) return;
    TraceParams params{};
    const glm::mat4 inverse = glm::inverse(viewProjection);
    std::memcpy(params.inverseViewProjection, glm::value_ptr(inverse), 64u);
    params.eye[0] = c.eye.x;
    params.eye[1] = c.eye.y;
    params.eye[2] = c.eye.z;
    {
        // (The camera's forward: its view's axis.)
        const glm::vec4 nearCenter = inverse * glm::vec4(0.0f, 0.0f, -1.0f, 1.0f);
        const glm::vec4 farCenter = inverse * glm::vec4(0.0f, 0.0f, 1.0f, 1.0f);
        const glm::vec3 forward = glm::normalize(glm::vec3(farCenter) / farCenter.w - glm::vec3(nearCenter) / nearCenter.w);
        params.needForward[0] = forward.x;
        params.needForward[1] = forward.y;
        params.needForward[2] = forward.z;
    }
    vk::SamplerDesc point;
    point.magFilter = point.minFilter = VK_FILTER_NEAREST;
    point.compare = false;
    params.size[0] = width;
    params.size[1] = height;
    // (The near cars drawn first: the rays stop at their depth.)
    const bool near = CrowdRaysNear(ds, sceneDepth);
    const vk::TextureId traceDepth = near ? rt.nearDepth : sceneDepth;
    params.size[2] = ds.BindlessIndex(traceDepth, &point, vk::Tex2D);
    params.size[3] = ds.IsTopOrigin() ? 1u : 0u;
    if (near) {
        params.nearOn = 1u;
        params.nearIds = ds.BindlessIndex(rt.nearIds, &point, vk::Tex2D);
        params.nearList = gpu_->BufferAddress(gpu_->Handle(rt.nearBuffer)) + static_cast<VkDeviceAddress>(8u * c.mesh.clusterCount) * 4u;
        params.nearRoom = rt.nearRoom;
    }
    params.top = rt.oneStructure ? rt.lightTopAddress : rt.topAddress;
    params.oneStructure = rt.oneStructure ? 1u : 0u;
    params.carSlots = gpu_->BufferAddress(gpu_->Handle(c.work)) + static_cast<VkDeviceAddress>(c.carSlotWord) * 4u;
    params.triangleClusters = gpu_->BufferAddress(gpu_->Handle(rt.triangleClusters));
    params.bits = gpu_->BufferAddress(gpu_->Handle(c.bits));
    params.bitWords = c.bitWords;
    params.visibleWord = c.visibleWord;
    params.groupWord = c.groupWord;
    // (The crowd's shadows after these rays, CrowdShadowsLate: the shadow
    // tiles the visible surfaces read marked, per cascade the casters' rays
    // take, their grid as CrowdShadows traces it: the caster viewport's.)
    rt.needGrid = {};
    if (c.sunLate && rt.needTiles != 0u) {
        static const bool rowsFlipped = [] {
            const char *value = std::getenv("FOREVERVIEWER_CROWD_CASTER_ROWS");
            return value == nullptr || std::atoi(value) == 1;
        }();
        VkCommandBuffer commands = gpu_->Outside();
        Barrier(commands, ComputeStages, ComputeAccess, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
        vkCmdFillBuffer(commands, gpu_->Handle(rt.needTiles), 0u, VK_WHOLE_SIZE, 0u);
        Barrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, ComputeStages, ComputeAccess);
        params.needTiles = gpu_->BufferAddress(gpu_->Handle(rt.needTiles));
        params.needCount = 0u;
        for (std::size_t k = 0u; k < 8u && k < shadow_.depthTextures.size(); ++k) {
            if (!rt.lightCascades[k]) continue;
            const std::uint32_t size = k == 0u ? baseWorldShadowMapSize_ : 1280u;
            rt.needClip[k] = rt.lightClips[k];
            rt.needGrid[k] = glm::uvec4(size - 2u, size - 2u, ds.IsTopOrigin() != rowsFlipped ? 1u : 0u, 0u);
            std::memcpy(params.needClips[k], glm::value_ptr(rt.needClip[k]), 64u);
            params.needGrids[k][0] = rt.needGrid[k].x;
            params.needGrids[k][1] = rt.needGrid[k].y;
            params.needGrids[k][2] = rt.needGrid[k].z;
            // (The deferred shadow reads the base map, then the splits from
            // 1 + firstSplit, each by its weight: deferred_occlusion.cpp.)
            if (k == 0u) params.needWeights[k][2] = 0.0f;
            else if (static_cast<std::int32_t>(k) < 1 + rt.needFirstSplit) params.needWeights[k][2] = 2.0f;
            else {
                params.needWeights[k][0] = rt.needSplitWeights[k - 1u].x;
                params.needWeights[k][1] = rt.needSplitWeights[k - 1u].y;
                params.needWeights[k][2] = 1.0f;
            }
            params.needCount = static_cast<std::uint32_t>(k + 1u);
        }
    }
    const vk::BufferId slot = rt.params[rt.paramsSlot];
    rt.paramsSlot = (rt.paramsSlot + 1u) % rt.params.size();
    gpu_->UpdateBuffer(slot, 0u, &params, sizeof params);
    const std::uint64_t address = gpu_->BufferAddress(gpu_->Handle(slot));
    gpu_->ImageOf(traceDepth).Transition(gpu_->Outside(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    if (near) gpu_->ImageOf(rt.nearIds).Transition(gpu_->Outside(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    // (What came before goes on its own.)
    CrowdSubmit();
    // In bands of rows (crowd_slices.h), each submitted on its own and timed.
    vk::Frame &frame = *gpu_->CurrentFrame();
    rt.traceSlicing.Measure(gpu_->Vulkan(), frame.Number(), gpu_->GetDevice().Capabilities().timestampPeriodNs, nullptr,
                            height, 8u);
    if (rt.stats) std::fprintf(stderr, "crowd: trace %.2f ms\n", rt.traceSlicing.lastMs);
    std::uint32_t rows = 0u;
    const std::uint32_t bands = rt.traceSlicing.Exact(height, 8u, &rows);
    CrowdSlicing::Pending measured;
    measured.frame = frame.Number();
    measured.cars = rows;
    measured.total = height;
    const VkDescriptorSet textures = gpu_->Vulkan().Textures().Set();
    for (std::uint32_t band = 0u; band < bands; ++band) {
        const std::uint32_t first = band * rows, count = std::min(rows, height - first);
        VkCommandBuffer commands = gpu_->Outside();
        std::array<std::uint32_t, 2> queries{frame.SpareTimestamp(), ~0u};
        if (queries[0] != ~0u) frame.WriteTimestamp(queries[0], VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT);
        vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_COMPUTE, rt.trace);
        vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_COMPUTE, rt.layout, 0u, 1u, &textures, 0u, nullptr);
        const std::array<std::uint32_t, 4> push{static_cast<std::uint32_t>(address), static_cast<std::uint32_t>(address >> 32u),
                                               first, 0u};
        vkCmdPushConstants(commands, rt.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0u, 16u, push.data());
        vkCmdDispatch(commands, (width + 7u) / 8u, (count + 7u) / 8u, 1u);
        Barrier(commands, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, ComputeStages, ComputeAccess);
        if (queries[0] != ~0u) {
            queries[1] = frame.SpareTimestamp();
            if (queries[1] != ~0u) {
                frame.WriteTimestamp(queries[1], VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
                measured.queries.push_back(queries);
            }
        }
        gpu_->Vulkan().Kick();
    }
    if (rt.traceSlicing.pending.size() < 32u) rt.traceSlicing.pending.push_back(std::move(measured));
}

}  // namespace foreverviewer
