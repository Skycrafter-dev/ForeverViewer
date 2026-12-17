#pragma once

// The crowd's compute kernels (GLSL), see crowd.h for the buffers they use.

namespace foreverviewer::crowd_kernels {

// Storage buffer bindings (the programs' layout holds 0-7): 0 runs, 1 work,
// 2 cars, 3 bits, 4 pose table, 5 the rays' instances or the raster's
// indices, 6 mesh, 7 draw lists.
//
// Work buffer words (crowd.h's Work): counters, dispatch and draw arguments.
// 0 listed cars; 1, 2 records of the early and late phases; 3 triangles
// appended; 4-6 the listed cars' groups; 8-10, 12-14 the phases' index
// writers' groups; 16-20, 24-28 the phases' draws; 32 the early phase's
// triangles; 36 the draw lists' entries; 37 what overflowed this frame
// (bit 0 records, 1 triangles, 2 draw lists, 3 blocks); 38 every frame's
// (never reset); 46 the blocks; 48-50 re-braiding: the opened cars' instances, cars
// opened, cars refused (no room); 51, 52 the animated parts' instances, cars refused;
// 39 the light's cars placed, 40-45 the cars of each cascade the light's rays take;
// 53, 54, 55 last frame's 48, 51 and 0 (Reset keeps them); 58 the light's instances asked for, 59 more
// than their room (crowd_rays.cpp's CrowdRaysLightFrame).
// Overflow bit 4: the glass entries.
//
// A listed car (12 words): its position, car | level << 24, rotation (x, y,
// z, w), the parts it draws clusters of (a 64-bit mask), its first block
// (its parts' values, one block each, in part order; none: ~0).
constexpr unsigned ListedWord = 256u;  // listed cars: 12 words each (ListedWords)
constexpr unsigned ListedWords = 12u;

constexpr const char *Common = R"glsl(#version 450
layout(local_size_x = 64) in;
layout(std430, binding = 0) readonly buffer Samples { uint s[]; };
layout(std430, binding = 1) buffer Work { uint w[]; };
layout(std430, binding = 2) readonly buffer Cars { uint c[]; };
layout(std430, binding = 3) buffer Bits { uint bits[]; };
// Cars by pose (open addressing): per slot the pose's key (0: empty) and
// the lowest car with that pose.
layout(std430, binding = 4) buffer Table { uint table[]; };
layout(std430, binding = 6) readonly buffer Mesh { uint m[]; };
uniform mat4 uClip;        // world -> clip
uniform vec4 uEyeTime;     // eye, race time ms
uniform uvec4 uCounts;     // cars, runs, samples per run, step ms
uniform uvec4 uLimits;     // listed cars, records per phase, index triangles, phase
uniform uvec4 uMesh;       // cluster word, level word, clusters, part word
uniform uvec4 uBits;       // visible bits word, early bits word, seen bits word, words per car
uniform uvec4 uTable;      // table mask, shade buffer's list word, list entries, -
uniform uvec4 uBlocks;     // the blocks' owners' word (in the shade buffer), blocks' room
uniform uvec4 uUnder;      // the probe's word (in the mesh; 0: none), the cars' underground state's word (in the bits)
uniform vec4 uLodA;        // the distances from which levels 1-4 stand in
uniform vec4 uLodB;        // levels 5-8
uniform vec4 uBoxCenter;   // the car's box (its own frame), w: levels
uniform vec4 uBoxHalf;
uniform vec4 uPack;        // the runs' frame: origin, scale
uniform uvec4 uPackWords;  // the run table's word, the base run's rolled distances' word, -, the cars' poses' word (in the work)
uniform vec4 uWheelRadius; // per wheel its radius (crowd_wheels.cpp)
uniform vec4 uWheelBase;   // x: the axles' distance
uniform uvec4 uWheelWords; // in the bits: the cars' wheels' word, the listed cars' groups' word; z: every group shown
uint Id() { return gl_GlobalInvocationID.x + gl_GlobalInvocationID.y * gl_NumWorkGroups.x * 64u; }
uint Group() { return gl_WorkGroupID.x + gl_WorkGroupID.y * gl_NumWorkGroups.x; }
// The runs' words as crowd_runs.h's CrowdRunsCompact lays them out (and
// CrowdCompactSample decodes them): a field of a block's bits (signed).
uint Field(uint stream, uint bit, uint width) {
    if (width == 0u) return 0u;
    uint at = stream + (bit >> 5u), off = bit & 31u;
    uint lo = s[at] >> off;
    uint v = off == 0u ? lo : lo | (s[at + 1u] << (32u - off));
    return uint(bitfieldExtract(int(v), 0, int(width)));
}
void Components(uint at, out uint k[7]) {
    uvec4 x = uvec4(s[at], s[at + 1u], s[at + 2u], s[at + 3u]);
    k[0] = x.x & 0x1fffffu;
    k[1] = x.y & 0x1fffffu;
    k[2] = x.z & 0x1fffffu;
    k[3] = ((x.x >> 23u) & 0x1ffu) | ((x.y >> 21u) << 9u);
    k[4] = ((x.z >> 21u) & 0x7ffu) | ((x.w & 0x1ffu) << 11u);
    k[5] = (x.w >> 9u) & 0xfffffu;
    k[6] = s[at + 4u];
}
// Sample i of a run (clamped to the run's samples) and its rolled distance's bits.
void Decoded(uint run, int i, out uvec4 sample_, out uint rolled) {
    uint index = uint(clamp(i, 0, int(uCounts.z) - 1));
    uint own = s[uPackWords.x + run * 2u];
    if (index < own) {
        sample_ = uvec4(s[index * 4u], s[index * 4u + 1u], s[index * 4u + 2u], s[index * 4u + 3u]);
        rolled = s[uPackWords.y + index];
        return;
    }
    uint j = index - own, m = j % 16u;
    uint block = s[s[uPackWords.x + run * 2u + 1u] + j / 16u];
    uint h0 = s[block], h1 = s[block + 1u];
    if ((h0 >> 31u) != 0u || m < 2u) {
        uint at = block + 2u + m * 5u;
        sample_ = uvec4(s[at], s[at + 1u], s[at + 2u], s[at + 3u]);
        rolled = s[at + 4u];
        return;
    }
    uint a[7], b[7];
    Components(block + 2u, a);
    Components(block + 7u, b);
    uint largest = (s[block + 2u] >> 21u) & 3u, brake = s[block + 5u] >> 29u;
    bool varies = ((h0 >> 30u) & 1u) != 0u;
    uint stream = block + 12u, bit = 0u;
    for (uint step = 2u; step <= m; ++step) {
        for (uint k = 0u; k < 7u; ++k) {
            uint width = k < 6u ? (h0 >> (5u * k)) & 31u : h1 & 31u;
            uint next = 2u * b[k] - a[k] + Field(stream, bit, width);
            bit += width;
            a[k] = b[k];
            b[k] = next;
        }
        if (varies) {
            brake = Field(stream, bit, 3u) & 7u;
            bit += 3u;
        }
    }
    sample_ = uvec4(b[0] | (largest << 21u) | ((b[3] & 0x1ffu) << 23u), b[1] | ((b[3] >> 9u) << 21u),
                    b[2] | ((b[4] & 0x7ffu) << 21u), (b[4] >> 11u) | (b[5] << 9u) | (brake << 29u));
    rolled = b[6];
}
uvec4 Sample(uint run, int i) {
    uvec4 sample_;
    uint rolled;
    Decoded(run, i, sample_, rolled);
    return sample_;
}
vec3 SamplePosition(uvec4 w4) {
    return uPack.xyz + vec3(float(w4.x & 0x1fffffu), float(w4.y & 0x1fffffu), float(w4.z & 0x1fffffu)) * uPack.w;
}
vec4 SampleRotation(uvec4 w4) {
    uint largest = (w4.x >> 21u) & 3u;
    vec3 small = vec3(float(((w4.x >> 23u) & 0x1ffu) | ((w4.y >> 21u) << 9u)),
                      float(((w4.z >> 21u) & 0x7ffu) | ((w4.w & 0x1ffu) << 11u)),
                      float((w4.w >> 9u) & 0xfffffu)) / 1048575.0 * 2.0 - 1.0;
    small *= 0.70710678;
    float big = sqrt(max(0.0, 1.0 - dot(small, small)));
    if (largest == 0u) return vec4(big, small.x, small.y, small.z);
    if (largest == 1u) return vec4(small.x, big, small.y, small.z);
    if (largest == 2u) return vec4(small.x, small.y, big, small.z);
    return vec4(small.x, small.y, small.z, big);
}
vec3 Rotate(vec4 q, vec3 v) { return v + 2.0 * cross(q.xyz, cross(q.xyz, v) + q.w * v); }
// A car's pose at a race time: its position on a Catmull-Rom curve
// through the samples around it, its rotation between the two (blended,
// normalized). Its run starts at its start (race ms).
void PoseAt(uint car, float timeMs, out vec3 position, out vec4 rotation) {
    uint run = min(c[car * 4u], uCounts.y - 1u);
    float t = max(0.0, timeMs - float(int(c[car * 4u + 1u]))) / float(uCounts.w);
    int i = int(t);
    float k = clamp(t - float(i), 0.0, 1.0);
    uvec4 s0 = Sample(run, i - 1), s1 = Sample(run, i), s2 = Sample(run, i + 1), s3 = Sample(run, i + 2);
    vec3 p0 = SamplePosition(s0), p1 = SamplePosition(s1), p2 = SamplePosition(s2), p3 = SamplePosition(s3);
    position = 0.5 * (2.0 * p1 + (p2 - p0) * k + (2.0 * p0 - 5.0 * p1 + 4.0 * p2 - p3) * k * k +
                      (3.0 * p1 - p0 - 3.0 * p2 + p3) * k * k * k);
    vec4 qa = SampleRotation(s1), qb = SampleRotation(s2);
    if (dot(qa, qb) < 0.0) qb = -qb;
    rotation = normalize(mix(qa, qb, k));
}
// A car's pose this frame: as Insert kept it (the work's poses, 8 words a car).
void Pose(uint car, out vec3 position, out vec4 rotation) {
    uint at = uPackWords.w + car * 8u;
    position = uintBitsToFloat(uvec3(w[at], w[at + 1u], w[at + 2u]));
    rotation = uintBitsToFloat(uvec4(w[at + 4u], w[at + 5u], w[at + 6u], w[at + 7u]));
}
// The distance a run's car has rolled by sample i (crowd_wheels.cpp).
float Rolled(uint run, int i) {
    uvec4 sample_;
    uint rolled;
    Decoded(run, i, sample_, rolled);
    return uintBitsToFloat(rolled);
}
// A cluster's part's group of animated parts (its number + 1; 0: none).
uint ClusterGroup(uint cluster) { return (m[uMesh.w + m[uMesh.x + cluster * 16u + 4u] * 4u + 3u] >> 4u) & 15u; }
// A car's brake input at the race time: its samples' around it blended (as
// NativeGhostBrakeInput blends a ghost's), each in sevenths.
float Brake(uint car) {
    uint run = min(c[car * 4u], uCounts.y - 1u);
    float t = max(0.0, uEyeTime.w - float(int(c[car * 4u + 1u]))) / float(uCounts.w);
    int i = int(t);
    float k = clamp(t - float(i), 0.0, 1.0);
    float a = float(Sample(run, i).w >> 29u) / 7.0, b = float(Sample(run, i + 1).w >> 29u) / 7.0;
    return a * (1.0 - k) + b * k;
}
// A box's corners in clip space; false when wholly outside one side.
bool InView(vec3 position, vec4 rotation, vec3 center, vec3 half_, out vec4 corners[8]) {
    bool outX0 = true, outX1 = true, outY0 = true, outY1 = true, outZ0 = true, outZ1 = true;
    for (int k = 0; k < 8; ++k) {
        vec3 sign_ = vec3((k & 1) != 0 ? 1.0 : -1.0, (k & 2) != 0 ? 1.0 : -1.0, (k & 4) != 0 ? 1.0 : -1.0);
        vec3 world = position + Rotate(rotation, center + sign_ * half_);
        vec4 c_ = uClip * vec4(world, 1.0);
        corners[k] = c_;
        outX0 = outX0 && c_.x < -c_.w; outX1 = outX1 && c_.x > c_.w;
        outY0 = outY0 && c_.y < -c_.w; outY1 = outY1 && c_.y > c_.w;
        outZ0 = outZ0 && c_.z < -c_.w; outZ1 = outZ1 && c_.z > c_.w;
    }
    return !(outX0 || outX1 || outY0 || outY1 || outZ0 || outZ1);
}
uint Hash(uint h, uint v) { v *= 0xcc9e2d51u; v = (v << 15u) | (v >> 17u); v *= 0x1b873593u; h ^= v; h = (h << 13u) | (h >> 19u); return h * 5u + 0xe6546b64u; }
// (Of a car's pose and skin.)
uint PoseHash(vec3 p, vec4 q, uint skin, uint seed) {
    uint h = Hash(seed, skin);
    h = Hash(h, floatBitsToUint(p.x)); h = Hash(h, floatBitsToUint(p.y)); h = Hash(h, floatBitsToUint(p.z));
    h = Hash(h, floatBitsToUint(q.x)); h = Hash(h, floatBitsToUint(q.y)); h = Hash(h, floatBitsToUint(q.z));
    h = Hash(h, floatBitsToUint(q.w));
    h ^= h >> 16u; h *= 0x85ebca6bu; h ^= h >> 13u; h *= 0xc2b2ae35u; h ^= h >> 16u;
    return h;
}
const uint Probes = 16u;
// Another car of lower number has exactly this pose (and so draws the same
// pixels: cars of one pose differ by nothing the drawing reads).
bool Duplicate(uint car, vec3 p, vec4 q) {
    uint skin = c[car * 4u + 2u];
    uint key = PoseHash(p, q, skin, 0x9747b28cu) | 1u;
    uint slot = PoseHash(p, q, skin, 0x1234567u) & uTable.x;
    for (uint i = 0u; i < Probes; ++i) {
        uint at = ((slot + i) & uTable.x) * 2u;
        uint k = table[at];
        if (k == 0u) return false;
        if (k != key) continue;
        uint owner = table[at + 1u];
        if (owner >= car) return false;
        vec3 op; vec4 oq;
        Pose(owner, op, oq);
        return all(equal(floatBitsToUint(op), floatBitsToUint(p))) && all(equal(floatBitsToUint(oq), floatBitsToUint(q))) &&
               c[owner * 4u + 2u] == skin;
    }
    return false;
}
// A listed car: its car, level, pose.
void Listed(uint slot, out uint car, out uint level, out vec3 position, out vec4 rotation) {
    uint o = 256u + slot * 12u;
    position = vec3(uintBitsToFloat(w[o]), uintBitsToFloat(w[o + 1u]), uintBitsToFloat(w[o + 2u]));
    car = w[o + 3u] & 0xffffffu;
    level = w[o + 3u] >> 24u;
    rotation = vec4(uintBitsToFloat(w[o + 4u]), uintBitsToFloat(w[o + 5u]), uintBitsToFloat(w[o + 6u]), uintBitsToFloat(w[o + 7u]));
}
// A cluster (16 words): vertex list, vertices, triangle list, triangles,
// part, level, adjacency list, adjacent clusters, box center, box half
// extent, its triangles' first index (draws), its draw command.
uint ClusterWord(uint cluster) { return uMesh.x + cluster * 16u; }
vec3 ClusterCenter(uint cluster) { uint o = ClusterWord(cluster); return vec3(uintBitsToFloat(m[o + 8u]), uintBitsToFloat(m[o + 9u]), uintBitsToFloat(m[o + 10u])); }
vec3 ClusterHalf(uint cluster) { uint o = ClusterWord(cluster); return vec3(uintBitsToFloat(m[o + 11u]), uintBitsToFloat(m[o + 12u]), uintBitsToFloat(m[o + 13u])); }
uint ClusterTriangles(uint cluster) { return m[ClusterWord(cluster) + 3u]; }
uint LevelFirst(uint level) { return m[uMesh.y + level * 2u]; }
uint LevelCount(uint level) { return m[uMesh.y + level * 2u + 1u]; }
// A bit of a listed car's (or a car's) clusters of its level.
uint BitWord(uint base, uint owner, uint local) { return base + owner * uBits.w + (local >> 5u); }
uint BitMask(uint local) { return 1u << (local & 31u); }
bool Visible(uint slot, uint local) { return (bits[BitWord(uBits.x, slot, local)] & BitMask(local)) != 0u; }
void Overflowed(uint bit) { atomicOr(w[37], bit); }
// Whether a cluster's part draws in a car's environment (0 open air, 1
// underground): parts of either (0) or that one (its number + 1).
bool PartDraws(uint cluster, uint environment) {
    uint part = m[ClusterWord(cluster) + 4u];
    uint drawn = (m[uMesh.w + part * 4u + 3u] >> 1u) & 3u;
    return drawn == 0u || drawn == environment + 1u;
}
// A listed car's environment.
uint ListedEnvironment(uint slot) { return w[256u + slot * 12u + 11u] & 0x3fu; }
)glsl";

// Zeroes the frame's counters.
constexpr const char *Reset = R"glsl(
void main() {
    uint id = Id();
    // (Last frame's counts of the rays' appended instances kept: 53, 54;
    // its listed cars: 55.)
    uint kept = id == 53u ? w[48] : (id == 54u ? w[51] : (id == 55u ? w[0] : 0u));
    memoryBarrierBuffer();
    barrier();
    if (id < 64u && id != 38u) w[id] = kept;
}
)glsl";

// The rays' appended instances last frame wrote (re-braiding's nodes, the
// animated parts': crowd_rays.cpp) made inactive before this frame's.
constexpr const char *ClearInstances = R"glsl(
layout(std430, binding = 5) buffer Instances { uint instances[]; };
uniform uvec4 uRebraidWords;
uniform uvec4 uAnimatedRays;
uniform uvec4 uBottomInfo;  // classes, the listed cars' room
void main() {
    uint i = Id();
    // (The listed cars' own: by listed slot, last frame's.)
    if (i < min(w[55], uBottomInfo.y) * uBottomInfo.x) {
        instances[i * 16u + 14u] = 0u;
        instances[i * 16u + 15u] = 0u;
    }
    if (i < min(w[53], uRebraidWords.z)) {
        uint o = (uRebraidWords.y + i) * 16u;
        instances[o + 14u] = 0u;
        instances[o + 15u] = 0u;
    }
    if (i < min(w[54], uAnimatedRays.w)) {
        uint o = (uAnimatedRays.z + i) * 16u;
        instances[o + 14u] = 0u;
        instances[o + 15u] = 0u;
    }
}
)glsl";

constexpr const char *ClearTable = R"glsl(
void main() {
    uint slot = Id();
    if (slot > uTable.x) return;
    table[slot * 2u] = 0u;
    table[slot * 2u + 1u] = 0xffffffffu;
}
)glsl";

// Every car in view by its pose and skin (the lowest numbered car of each kept).
constexpr const char *Insert = R"glsl(
void main() {
    uint car = Id();
    if (car >= uCounts.x) return;
    vec3 p; vec4 q; vec4 corners[8];
    // (Each car's pose kept for this frame's other kernels: Pose.)
    PoseAt(car, uEyeTime.w, p, q);
    uint at = uPackWords.w + car * 8u;
    w[at] = floatBitsToUint(p.x);
    w[at + 1u] = floatBitsToUint(p.y);
    w[at + 2u] = floatBitsToUint(p.z);
    w[at + 4u] = floatBitsToUint(q.x);
    w[at + 5u] = floatBitsToUint(q.y);
    w[at + 6u] = floatBitsToUint(q.z);
    w[at + 7u] = floatBitsToUint(q.w);
    // (Every car, in view or not: the light's rays and the casters skip the
    // copies too; cars waiting at the start share one pose by thousands.)
    uint skin = c[car * 4u + 2u];
    uint key = PoseHash(p, q, skin, 0x9747b28cu) | 1u;
    uint slot = PoseHash(p, q, skin, 0x1234567u) & uTable.x;
    for (uint i = 0u; i < Probes; ++i) {
        uint at = ((slot + i) & uTable.x) * 2u;
        uint old = atomicCompSwap(table[at], 0u, key);
        if (old == 0u || old == key) { atomicMin(table[at + 1u], car); return; }
    }
}
)glsl";

// The cars in view, but for those whose pose and skin a lower numbered car
// has, each at the coarsest level whose measured deviation projects below
// the threshold at its nearest point (rays: the finest). RAYS: also the
// car's top-level instance (inactive when not listed: reference 0).
constexpr const char *ListCars = R"glsl(
#ifdef RAYS
layout(std430, binding = 5) buffer Instances { uint instances[]; };
// Per class of the car's triangles (crowd_mesh.h): its bottom level's
// address (low, high), first triangle, both faces met | environment << 1.
uniform uvec4 uRayClasses[8];
uniform uvec4 uBottomInfo;  // classes, the listed cars' room (their own instances by listed slot)
// Re-braiding (crowd_rays.cpp): per class its tree's root node and whether
// it has children; the node table's word (in the instances), the opened
// cars' instances' first and room; x: open a node while its radius /
// distance is above.
uniform uvec4 uRayRoots[8];
uniform uvec4 uRebraidWords;
uniform vec4 uRebraid;
// The animated parts' classes (crowd_rays.cpp): their count, table's word
// (in the instances: 72 words each), their instances' first and room.
uniform uvec4 uAnimatedRays;
uniform uvec4 uOneStructure;  // on, the cars' slots' word (in the work)
// As crowd_glsl.h's (the shading's): glm's product, rotation, the car's
// model and an animated part's rest at its car's wheels.
mat4 fvGlmMul(mat4 a, mat4 b) {
    mat4 r;
    for (int c = 0; c < 4; ++c) {
        precise vec4 v = ((a[0] * b[c][0] + a[1] * b[c][1]) + a[2] * b[c][2]) + a[3] * b[c][3];
        r[c] = v;
    }
    return r;
}
mat4 fvCarModel(vec3 position, vec4 q, mat4 rest) {
    precise float qxx = q.x * q.x, qyy = q.y * q.y, qzz = q.z * q.z;
    precise float qxz = q.x * q.z, qxy = q.x * q.y, qyz = q.y * q.z;
    precise float qwx = q.w * q.x, qwy = q.w * q.y, qwz = q.w * q.z;
    mat4 rotation = mat4(1.0);
    precise float r00 = 1.0 - 2.0 * (qyy + qzz), r01 = 2.0 * (qxy + qwz), r02 = 2.0 * (qxz - qwy);
    precise float r10 = 2.0 * (qxy - qwz), r11 = 1.0 - 2.0 * (qxx + qzz), r12 = 2.0 * (qyz + qwx);
    precise float r20 = 2.0 * (qxz + qwy), r21 = 2.0 * (qyz - qwx), r22 = 1.0 - 2.0 * (qxx + qyy);
    rotation[0] = vec4(r00, r01, r02, 0.0);
    rotation[1] = vec4(r10, r11, r12, 0.0);
    rotation[2] = vec4(r20, r21, r22, 0.0);
    mat4 identity = mat4(1.0);
    mat4 translation = identity;
    precise vec4 t = ((identity[0] * position.x + identity[1] * position.y) + identity[2] * position.z) + identity[3];
    translation[3] = t;
    return fvGlmMul(fvGlmMul(translation, rotation), rest);
}
mat4 fvGlmRotate(float angle, vec3 axis) {
    float c = cos(angle), s = sin(angle);
    precise vec3 temp = (1.0 - c) * axis;
    mat4 r = mat4(1.0);
    precise float r00 = c + temp[0] * axis[0], r01 = temp[0] * axis[1] + s * axis[2], r02 = temp[0] * axis[2] - s * axis[1];
    precise float r10 = temp[1] * axis[0] - s * axis[2], r11 = c + temp[1] * axis[1], r12 = temp[1] * axis[2] + s * axis[0];
    precise float r20 = temp[2] * axis[0] + s * axis[1], r21 = temp[2] * axis[1] - s * axis[0], r22 = c + temp[2] * axis[2];
    r[0] = vec4(r00, r01, r02, 0.0);
    r[1] = vec4(r10, r11, r12, 0.0);
    r[2] = vec4(r20, r21, r22, 0.0);
    return r;
}
mat4 fvAnimatedRest(mat4 rest, uint kind, uint wheel, bool follows, float spin, float steer, mat4 parent, mat4 local,
                    mat4 inverseLocal, mat4 inverseParent) {
    mat4 surface = follows && wheel < 2u ? fvGlmRotate(steer, vec3(0.0, 1.0, 0.0)) : mat4(1.0);
    mat4 animated = kind == 1u ? fvGlmRotate(spin, vec3(1.0, 0.0, 0.0)) : mat4(1.0);
    if (follows) animated = fvGlmMul(surface, animated);
    animated = fvGlmMul(local, animated);
    return fvGlmMul(fvGlmMul(fvGlmMul(fvGlmMul(parent, animated), inverseLocal), inverseParent), rest);
}
mat4 AnimationMatrix(uint t) {
    mat4 m;
    for (uint column = 0u; column < 4u; ++column)
        m[column] = vec4(uintBitsToFloat(instances[t + column * 4u]), uintBitsToFloat(instances[t + column * 4u + 1u]),
                         uintBitsToFloat(instances[t + column * 4u + 2u]), uintBitsToFloat(instances[t + column * 4u + 3u]));
    return m;
}
// An instance (16 words at o): rows of the rotation with the translation,
// custom index, record offset | flags, bottom level address (0: inactive).
void WriteInstance(uint o, mat3 r, vec3 position, uint index, uint record, uvec2 bottom) {
    for (uint row = 0u; row < 3u; ++row) {
        instances[o + row * 4u] = floatBitsToUint(r[0][row]);
        instances[o + row * 4u + 1u] = floatBitsToUint(r[1][row]);
        instances[o + row * 4u + 2u] = floatBitsToUint(r[2][row]);
        instances[o + row * 4u + 3u] = floatBitsToUint(position[row]);
    }
    instances[o + 12u] = index | (0xffu << 24u);
    instances[o + 13u] = record;
    instances[o + 14u] = bottom.x;
    instances[o + 15u] = bottom.y;
}
// Whether a node of the car's tree opens: it has children and its sphere
// looks larger than the threshold from the eye (or holds the eye).
bool Opens(uint node, vec3 position, vec4 rotation) {
    uint t = uRebraidWords.x + node * 8u;
    if (instances[t + 3u] == 0xffffffffu) return false;
    vec3 center = position + Rotate(rotation, vec3(uintBitsToFloat(instances[t + 4u]), uintBitsToFloat(instances[t + 5u]),
                                                   uintBitsToFloat(instances[t + 6u])));
    float radius = uintBitsToFloat(instances[t + 7u]);
    float d = distance(center, uEyeTime.xyz);
    return d <= radius || radius > uRebraid.x * d;
}
#endif
void main() {
    uint car = Id();
    if (car >= uCounts.x) return;
    vec3 position; vec4 rotation; vec4 corners[8];
    Pose(car, position, rotation);
    bool listed = InView(position, rotation, uBoxCenter.xyz, uBoxHalf.xyz, corners) && !Duplicate(car, position, rotation);
    uint slot = 0xffffffffu;
    uint level = 0u;
    if (listed) {
#ifndef RAYS
        float d = max(distance(position + Rotate(rotation, uBoxCenter.xyz), uEyeTime.xyz) - length(uBoxHalf.xyz), 0.0);
        for (int k = 0; k < 4; ++k) { if (d >= uLodA[k]) level = uint(k) + 1u; }
        for (int k = 0; k < 4; ++k) { if (d >= uLodB[k]) level = uint(k) + 5u; }
        level = min(level, uint(uBoxCenter.w) - 1u);
#endif
        slot = atomicAdd(w[0], 1u);
        uint o = 256u + slot * 12u;
        w[o] = floatBitsToUint(position.x);
        w[o + 1u] = floatBitsToUint(position.y);
        w[o + 2u] = floatBitsToUint(position.z);
        w[o + 3u] = car | (level << 24u);
        w[o + 4u] = floatBitsToUint(rotation.x);
        w[o + 5u] = floatBitsToUint(rotation.y);
        w[o + 6u] = floatBitsToUint(rotation.z);
        w[o + 7u] = floatBitsToUint(rotation.w);
        // (Its environment: underground with a blend over one half; its skin.)
        uint state = uUnder.y + car * 2u;
        uint environment = uUnder.x != 0u && bits[state] != 0u && uintBitsToFloat(bits[state + 1u]) > 0.5 ? 1u : 0u;
        w[o + 11u] = environment | (c[car * 4u + 2u] << 8u);
    }
    uint environment = listed ? w[256u + slot * 12u + 11u] & 0x3fu : 0u;
#ifdef RAYS
    // (One ray structure for the camera and the light: crowd_rays.cpp's
    // CrowdRaysLightFrame places the cars; here each car's slot + 1.)
    if (uOneStructure.x != 0u) {
        w[uOneStructure.y + car] = listed ? slot + 1u : 0u;
        return;
    }
    // Rows of the car's rotation and its translation; the listed slot as
    // its custom index, its level's first triangle as its record offset.
    float x = rotation.x, y = rotation.y, z = rotation.z, w_ = rotation.w;
    mat3 r = mat3(1.0 - 2.0 * (y * y + z * z), 2.0 * (x * y + z * w_), 2.0 * (x * z - y * w_),
                  2.0 * (x * y - z * w_), 1.0 - 2.0 * (x * x + z * z), 2.0 * (y * z + x * w_),
                  2.0 * (x * z + y * w_), 2.0 * (y * z - x * w_), 1.0 - 2.0 * (x * x + y * y));
    for (uint kind = 0u; kind < uBottomInfo.x; ++kind) {
        uvec4 rayClass = uRayClasses[kind];
        uint drawn = (rayClass.w >> 1u) & 3u;
        bool shown = listed && (drawn == 0u || drawn == environment + 1u);
        if (!listed) break;
        // (Past the listed cars' room, a car not opened is not in the rays:
        // its record's bit 6, every cluster of it then shown: ClearVisible.)
        bool roomed = slot < uBottomInfo.y;
        uint o = (slot * uBottomInfo.x + kind) * 16u;
        // (Facing cull off where rays meet both faces; opaque, but for the
        // groups' boxes: their meetings are only noted.)
        uint flags = ((rayClass.w & 1u) | ((rayClass.w & 8u) != 0u ? 8u : 4u)) << 24u;
        // Re-braiding: the nodes of the class's tree it opens to, in the
        // opened cars' instances (when there is room), its own inactive.
        uint root = uRayRoots[kind].x;
        if (shown && uRebraidWords.z != 0u && uRayRoots[kind].y != 0u && Opens(root, position, rotation)) {
            uint stack[24];
            uint depth = 0u, count = 0u;
            stack[depth++] = root;
            while (depth > 0u) {
                uint node = stack[--depth];
                if (depth + 2u <= 24u && Opens(node, position, rotation)) {
                    uint children = instances[uRebraidWords.x + node * 8u + 3u];
                    stack[depth++] = children >> 16u;
                    stack[depth++] = children & 0xffffu;
                } else {
                    ++count;
                }
            }
            uint first = atomicAdd(w[48], count);
            if (first + count <= uRebraidWords.z) {
                atomicAdd(w[49], 1u);
                uint base = uRebraidWords.y + first;
                depth = 0u;
                stack[depth++] = root;
                while (depth > 0u) {
                    uint node = stack[--depth];
                    if (depth + 2u <= 24u && Opens(node, position, rotation)) {
                        uint children = instances[uRebraidWords.x + node * 8u + 3u];
                        stack[depth++] = children >> 16u;
                        stack[depth++] = children & 0xffffu;
                    } else {
                        uint t = uRebraidWords.x + node * 8u;
                        WriteInstance(base * 16u, r, position, slot, instances[t + 2u] | flags,
                                      uvec2(instances[t], instances[t + 1u]));
                        ++base;
                    }
                }
                if (roomed) WriteInstance(o, r, position, 0u, rayClass.z | flags, uvec2(0u));
                continue;
            }
            // (No room: the car whole.)
            atomicAdd(w[50], 1u);
        }
        if (roomed) WriteInstance(o, r, position, shown ? slot : 0u, rayClass.z | flags, shown ? rayClass.xy : uvec2(0u));
        else if (shown) atomicOr(w[256u + slot * 12u + 11u], 0x40u);
    }
    // Its animated parts, each placed at its wheels (as the shading places
    // them), in the opened cars' instances; no room: its record's bit 7
    // (all its groups then shown, ClearVisible).
    if (listed && uAnimatedRays.x != 0u) {
        uint wanted = 0u;
        for (uint k = 0u; k < uAnimatedRays.x; ++k) {
            uint drawn = (instances[uAnimatedRays.y + k * 72u + 3u] >> 1u) & 3u;
            if (drawn == 0u || drawn == environment + 1u) ++wanted;
        }
        uint first = wanted == 0u ? 0u : atomicAdd(w[51], wanted);
        if (wanted != 0u && first + wanted > uAnimatedRays.w) {
            atomicAdd(w[52], 1u);
            atomicOr(w[256u + slot * 12u + 11u], 0x80u);
        } else {
            uint at = uAnimatedRays.z + first;
            for (uint k = 0u; k < uAnimatedRays.x; ++k) {
                uint t = uAnimatedRays.y + k * 72u;
                uint drawn = (instances[t + 3u] >> 1u) & 3u;
                if (drawn != 0u && drawn != environment + 1u) continue;
                uint kindOf = instances[t + 4u], wheel = instances[t + 5u];
                float spin = uintBitsToFloat(bits[uWheelWords.x + car * 8u + wheel]);
                float steer = uintBitsToFloat(bits[uWheelWords.x + car * 8u + 4u]);
                mat4 rest = fvAnimatedRest(mat4(1.0), kindOf, wheel, instances[t + 6u] != 0u, spin, steer, AnimationMatrix(t + 8u),
                                           AnimationMatrix(t + 24u), AnimationMatrix(t + 40u), AnimationMatrix(t + 56u));
                mat4 model = fvCarModel(position, rotation, rest);
                uint o = at * 16u;
                for (uint row = 0u; row < 3u; ++row) {
                    instances[o + row * 4u] = floatBitsToUint(model[0][row]);
                    instances[o + row * 4u + 1u] = floatBitsToUint(model[1][row]);
                    instances[o + row * 4u + 2u] = floatBitsToUint(model[2][row]);
                    instances[o + row * 4u + 3u] = floatBitsToUint(model[3][row]);
                }
                instances[o + 12u] = slot | (0xffu << 24u);
                instances[o + 13u] = instances[t + 2u] | (((instances[t + 3u] & 1u) | 4u) << 24u);
                instances[o + 14u] = instances[t];
                instances[o + 15u] = instances[t + 1u];
                ++at;
            }
        }
    }
#endif
}
)glsl";

// Per car: its underground state (UndergroundVehicleState: underground,
// blend), as the ghost car's is kept each frame from the map's underground
// probe (UndergroundProbeQuery) at its position, in the CPU's arithmetic.
// The probe: grid origin cell x, z, cells x, z, -, zones' word, triangles'
// word, cells' word; per cell its first list entry and count (the lists
// after the cells; a cell of many triangles: its count's top bit, its first
// word 16 x 16 columns' entries, each its list); triangles (a, b, c, zone: 10
// words); zones (transition, outside, inside: 7 words).
constexpr const char *Underground = R"glsl(
const float CellSize = 32.0;
const float RayLength = 40.0;
float Dv(float a, float b) { return fvDivRn(a, b); }
vec3 ProbePoint(uint at) { return vec3(uintBitsToFloat(m[at]), uintBitsToFloat(m[at + 1u]), uintBitsToFloat(m[at + 2u])); }
// UndergroundProbeQuery::Cast.
bool Cast(float x, float z, float bottom, float top, bool down, out int zone, out vec3 point) {
    uint p = uUnder.x;
    int cx = int(floor(x / CellSize)) - int(m[p]), cz = int(floor(z / CellSize)) - int(m[p + 1u]);
    zone = -1;
    point = vec3(0.0);
    if (cx < 0 || cz < 0 || cx >= int(m[p + 2u]) || cz >= int(m[p + 3u])) return false;
    uint cell = m[p + 7u] + (uint(cz) * m[p + 2u] + uint(cx)) * 2u;
    uint list = m[cell], count = m[cell + 1u];
    // (A cell split in 16 x 16 columns of 2 m: the point's column's list.)
    if ((count & 0x80000000u) != 0u) {
        float originX = float(cx + int(m[p])) * CellSize, originZ = float(cz + int(m[p + 1u])) * CellSize;
        int fx = clamp(int(floor((x - originX) / 2.0)), 0, 15), fz = clamp(int(floor((z - originZ) / 2.0)), 0, 15);
        uint column = list + uint(fz * 16 + fx) * 2u;
        list = m[column];
        count = m[column + 1u];
    }
    bool found = false;
    float best = 0.0;
    for (uint i = 0u; i < count; ++i) {
        uint t = m[p + 6u] + m[list + i] * 10u;
        vec3 a = ProbePoint(t), b = ProbePoint(t + 3u), c = ProbePoint(t + 6u);
        precise float e1x = b.x - a.x, e1z = b.z - a.z;
        precise float e2x = c.x - a.x, e2z = c.z - a.z;
        precise float determinant = e1x * e2z - e1z * e2x;
        if (abs(determinant) < 1e-12) continue;
        precise float px = x - a.x, pz = z - a.z;
        precise float un = px * e2z - pz * e2x;
        precise float vn = e1x * pz - e1z * px;
        // (A coordinate negative without its division: its numerator's sign
        // against the determinant's, the quotient too large to round to zero.)
        if (un != 0.0 && (un < 0.0) != (determinant < 0.0) && abs(un) >= abs(determinant) * 1.0e-30) continue;
        if (vn != 0.0 && (vn < 0.0) != (determinant < 0.0) && abs(vn) >= abs(determinant) * 1.0e-30) continue;
        float u = Dv(un, determinant), v = Dv(vn, determinant);
        precise float uv = u + v;
        if (u < 0.0 || v < 0.0 || uv > 1.0) continue;
        precise float y = (a.y + u * (b.y - a.y)) + v * (c.y - a.y);
        if (y < bottom || y > top) continue;
        precise float distance = down ? top - y : y - bottom;
        if (found && distance >= best) continue;
        found = true;
        best = distance;
        zone = int(m[t + 9u]);
        point = vec3(x, y, z);
    }
    return found;
}
// UndergroundProbeQuery::Classify: (underground, blend).
vec2 Classify(int zone, vec3 point) {
    if (zone < 0) return vec2(0.0);
    uint at = m[uUnder.x + 5u] + uint(zone) * 7u;
    if (m[at] == 0u) return vec2(1.0, 1.0);
    vec3 outside = ProbePoint(at + 1u), inside = ProbePoint(at + 4u);
    precise float dx = inside.x - outside.x, dy = inside.y - outside.y, dz = inside.z - outside.z;
    precise float length_ = (dx * dx + dy * dy) + dz * dz;
    precise float along = ((point.x - outside.x) * dx + (point.y - outside.y) * dy) + (point.z - outside.z) * dz;
    float blend = length_ > 0.0 ? Dv(along, length_) : 0.0;
    return vec2(1.0, clamp(blend, 0.0, 1.0));
}
void main() {
    uint car = Id();
    if (car >= uCounts.x || uUnder.x == 0u) return;
    vec3 position; vec4 rotation;
    Pose(car, position, rotation);
    // UndergroundProbeQuery::Sample.
    vec2 sample_ = vec2(0.0);
    int zone; vec3 point;
    precise float top = position.y + 1.0;
    precise float bottom = top - RayLength;
    if (Cast(position.x, position.z, bottom, top, true, zone, point)) {
        vec2 ground = Classify(zone, point);
        if (ground.x != 0.0) {
            precise float up = position.y + RayLength;
            sample_ = vec2(0.0, ground.y);
            if (Cast(position.x, position.z, position.y, up, false, zone, point)) {
                vec2 ceiling = Classify(zone, point);
                if (ceiling.x != 0.0) sample_ = ceiling;
            }
        }
    }
    // UndergroundVehicleState::Apply.
    uint state = uUnder.y + car * 2u;
    if (sample_.x == 0.0 && bits[state] == 0u) return;
    bits[state] = sample_.x != 0.0 ? 1u : 0u;
    bits[state + 1u] = floatBitsToUint(sample_.y);
}
)glsl";

// One group per listed car: the arguments of kernels run per listed car.
constexpr const char *ListedArgs = R"glsl(
void main() {
    if (Id() != 0u) return;
    uint cars = w[0];
    w[4] = min(cars, 65535u); w[5] = max(1u, (cars + 65534u) / 65535u); w[6] = 1u;
}
)glsl";

// Per listed car: its visible bits cleared.
constexpr const char *ClearVisible = R"glsl(
void main() {
    uint slot = Group();
    if (slot >= w[0]) return;
    // (Every cluster shown where the rays do not hold the car: its record's bit 6.)
    uint shownAll = (w[256u + slot * 12u + 11u] & 0x40u) != 0u ? 0xffffffffu : 0u;
    for (uint i = gl_LocalInvocationID.x; i < uBits.w; i += 64u) bits[uBits.x + slot * uBits.w + i] = shownAll;
    // (Its groups: none found yet; every one shown where the visibility cannot tell.)
    // (Also where the rays could not place its animated parts: its record's
    // bit 7, crowd_kernels.h's ListCars.)
    if (gl_LocalInvocationID.x == 0u)
        bits[uWheelWords.y + slot] = uWheelWords.z != 0u || (w[256u + slot * 12u + 11u] & 0xc0u) != 0u ? 0xffffffffu : 0u;
}
)glsl";

// Each car's wheels at the race time (crowd_wheels.cpp): per wheel its spin
// (the distance rolled over its radius, within a turn), then its front
// wheels' steering (from its turning rate and speed a step either side).
constexpr const char *WheelStates = R"glsl(
void main() {
    uint car = Id();
    if (car >= uCounts.x) return;
    uint run = min(c[car * 4u], uCounts.y - 1u);
    float stepMs = float(uCounts.w);
    float t = max(0.0, uEyeTime.w - float(int(c[car * 4u + 1u]))) / stepMs;
    int i = int(t);
    float k = clamp(t - float(i), 0.0, 1.0);
    float rolled = mix(Rolled(run, i), Rolled(run, i + 1), k);
    float behind = mix(Rolled(run, i - 1), Rolled(run, i), k), ahead = mix(Rolled(run, i + 1), Rolled(run, i + 2), k);
    float seconds = 2.0 * stepMs / 1000.0;
    float speed = (ahead - behind) / seconds;
    vec3 p0, p1, p2; vec4 q0, q1, q2;
    PoseAt(car, uEyeTime.w - stepMs, p0, q0);
    PoseAt(car, uEyeTime.w, p1, q1);
    PoseAt(car, uEyeTime.w + stepMs, p2, q2);
    vec3 f0 = Rotate(q0, vec3(0.0, 0.0, 1.0)), f2 = Rotate(q2, vec3(0.0, 0.0, 1.0)), up = Rotate(q1, vec3(0.0, 1.0, 0.0));
    float turn = atan(dot(cross(f0, f2), up), dot(f0, f2)) / seconds;
    float steer = abs(speed) > 1.0 && uWheelBase.x > 0.0 ? clamp(atan(uWheelBase.x * turn / speed), -0.5235988, 0.5235988) : 0.0;
    uint o = uWheelWords.x + car * 8u;
    for (uint wheel = 0u; wheel < 4u; ++wheel)
        bits[o + wheel] = floatBitsToUint(uWheelRadius[wheel] > 0.0 ? mod(rolled / uWheelRadius[wheel], 6.2831853) : 0.0);
    bits[o + 4u] = floatBitsToUint(steer);
}
)glsl";

// The draw lists: per listed car, its clusters of its level drawn (visible
// or next to a visible one of the same car: the raster's coverage of an
// edge may differ from the visibility's), counted per cluster and the parts
// they belong to marked (COUNT); else listed, and the car's blocks (one per
// part marked) taken. A cluster's list holds the listed slots that draw it.
constexpr const char *ShadeLists = R"glsl(
layout(std430, binding = 7) buffer Shade { uint shade[]; };
shared uint parts[2];
void main() {
    uint slot = Group();
    if (slot >= w[0]) return;
    uint car, level; vec3 position; vec4 rotation;
    Listed(slot, car, level, position, rotation);
    uint record = 256u + slot * 12u;
#ifdef COUNT
    if (gl_LocalInvocationID.x < 2u) parts[gl_LocalInvocationID.x] = 0u;
    barrier();
#else
    if (gl_LocalInvocationID.x == 0u) {
        uint low = w[record + 8u], high = w[record + 9u];
        uint blocks = bitCount(low) + bitCount(high);
        uint base = blocks == 0u ? 0u : atomicAdd(w[46], blocks);
        if (base + blocks > uBlocks.y) { Overflowed(8u); base = 0xffffffffu; }
        w[record + 10u] = base;
        uint next = base;
        for (uint part = 0u; base != 0xffffffffu && part < 64u; ++part)
            if ((((part < 32u ? low : high) >> (part & 31u)) & 1u) != 0u) shade[uBlocks.x + next++] = slot << 6u | part;
    }
#endif
    uint first = LevelFirst(level), count = LevelCount(level);
    uint environment = ListedEnvironment(slot);
    for (uint i = gl_LocalInvocationID.x; i < count; i += 64u) {
        uint cluster = first + i;
        if (!PartDraws(cluster, environment)) continue;
        // (An animated part's clusters: all of them where its group is shown.)
        uint group = ClusterGroup(cluster);
        bool drawn = group != 0u ? ((bits[uWheelWords.y + slot] >> (group - 1u)) & 1u) != 0u : Visible(slot, i);
        if (!drawn && group == 0u) {
            uint o = ClusterWord(cluster);
            uint list = m[o + 6u], adjacent = m[o + 7u];
            for (uint k = 0u; k < adjacent && !drawn; ++k) drawn = Visible(slot, m[list + k] - first);
        }
        if (!drawn) continue;
#ifdef COUNT
        atomicAdd(shade[cluster], 1u);
        uint part = m[ClusterWord(cluster) + 4u];
        atomicOr(parts[part >> 5u], 1u << (part & 31u));
#else
        uint at = shade[uMesh.z + cluster] + atomicAdd(shade[2u * uMesh.z + cluster], 1u);
        if (at < uTable.z) shade[uTable.y + at] = slot;
#endif
    }
#ifdef COUNT
    barrier();
    if (gl_LocalInvocationID.x == 0u) {
        w[record + 8u] = parts[0];
        w[record + 9u] = parts[1];
    }
#endif
}
)glsl";

// Per cluster (one group of 64 threads, each a run of clusters): where its
// list starts, its draw command (indexed: its triangles, its listed cars as
// instances); the counts are left zero for the next frame. Commands at the
// cluster's command index.
constexpr const char *ShadeCommands = R"glsl(
layout(std430, binding = 7) buffer Shade { uint shade[]; };
shared uint partial[64];
void main() {
    uint clusters = uMesh.z;
    uint thread = gl_LocalInvocationID.x;
    uint per = (clusters + 63u) / 64u;
    uint begin = min(thread * per, clusters), end = min(begin + per, clusters);
    uint sum = 0u;
    for (uint i = begin; i < end; ++i) sum += shade[i];
    partial[thread] = sum;
    barrier();
    if (thread == 0u) {
        uint total = 0u;
        for (uint i = 0u; i < 64u; ++i) { uint v = partial[i]; partial[i] = total; total += v; }
        w[36] = total;
        if (total > uTable.z) Overflowed(4u);
    }
    barrier();
    uint offset = partial[thread];
    for (uint i = begin; i < end; ++i) {
        uint count = shade[i];
        uint o = ClusterWord(i);
        uint command = 3u * clusters + m[o + 15u] * 5u;
        // (Past the lists' room: not drawn, this frame incomplete.)
        uint drawn = offset >= uTable.z ? 0u : min(count, uTable.z - offset);
        shade[command] = m[o + 3u] * 3u;
        shade[command + 1u] = drawn;
        shade[command + 2u] = m[o + 14u];
        shade[command + 3u] = m[uMesh.w + m[o + 4u] * 4u];
        shade[command + 4u] = offset;
        shade[uMesh.z + i] = offset;
        shade[2u * uMesh.z + i] = 0u;
        shade[i] = 0u;
        offset += count;
    }
}
)glsl";

// The shadow casters of a cascade (crowd_shadows.cpp): every car whose box
// the cascade's light volume (uClip) holds, but for those whose pose and
// skin a lower numbered car has; the box also offset by uShift.xyz when
// uShift.w (the delayed casters' offset). Casters buffer (binding 5): the
// count at word 0, the parts' draws (5 words each) from word 8, the cars'
// poses (position, rotation, the car: 8 words each) from CasterRecordWord.
constexpr unsigned CasterArgsWord = 8u, CasterRecordWord = 8u + 64u * 5u;
// The casters' occlusion in the light's view (crowd_shadows.cpp): a car is
// hidden when its box, wherever it draws (and moved by the delayed casters'
// offset where some part is delayed: uShift.w), lies strictly behind the
// largest depth of every texel of a max-depth pyramid its rectangle
// touches (the casters' depth bias only adds depth; the test is strict
// LESS, no depth clamp): then none of its fragments passes.
constexpr const char *CasterOcclusion = R"glsl(
layout(std430, binding = 5) buffer Casters { uint k[]; };
layout(std430, binding = 7) buffer Deferred { uint d[]; };
uniform vec4 uShift;
uniform sampler2D uHiz;
uniform ivec4 uHizInfo;   // source width, height, levels; w: test (0: none)
uniform vec4 uViewport;   // x, y, width, height
uniform vec4 uDepth;      // margin, flip y, clip z 0..w (else -w..w)
uniform mat4 uTestClip;   // the pyramid's clip matrix
bool HiddenBoxAs(vec3 position, vec4 rotation, bool flip) {
    float minX = 3.0e38, minY = 3.0e38, maxX = -3.0e38, maxY = -3.0e38, nearest = 3.0e38;
    for (int k_ = 0; k_ < 8; ++k_) {
        vec3 sign_ = vec3((k_ & 1) != 0 ? 1.0 : -1.0, (k_ & 2) != 0 ? 1.0 : -1.0, (k_ & 4) != 0 ? 1.0 : -1.0);
        vec4 c_ = uTestClip * vec4(position + Rotate(rotation, uBoxCenter.xyz + sign_ * uBoxHalf.xyz), 1.0);
        if (!(c_.w > 1.0e-6)) return false;
        vec3 ndc = c_.xyz / c_.w;
        float x = uViewport.x + (ndc.x + 1.0) * 0.5 * uViewport.z;
        float y = uViewport.y + ((flip ? -ndc.y : ndc.y) + 1.0) * 0.5 * uViewport.w;
        float z = uDepth.z != 0.0 ? ndc.z : (ndc.z + 1.0) * 0.5;
        minX = min(minX, x); maxX = max(maxX, x);
        minY = min(minY, y); maxY = max(maxY, y);
        nearest = min(nearest, z);
    }
    ivec2 size = uHizInfo.xy;
    if (maxX < -1.0 || maxY < -1.0 || minX > float(size.x) + 1.0 || minY > float(size.y) + 1.0) return false;
    ivec2 low = clamp(ivec2(floor(vec2(minX, minY))) - 1, ivec2(0), size - 1);
    ivec2 high = clamp(ivec2(floor(vec2(maxX, maxY))) + 1, ivec2(0), size - 1);
    int level = 0;
    while (level + 1 < uHizInfo.z && any(greaterThan((high >> (level + 1)) - (low >> (level + 1)), ivec2(3)))) ++level;
    ivec2 first = low >> (level + 1), last = high >> (level + 1);
    float deepest = 0.0;
    for (int y = first.y; y <= last.y; ++y)
        for (int x = first.x; x <= last.x; ++x)
            deepest = max(deepest, texelFetch(uHiz, ivec2(x, y), level).r);
    return nearest - uDepth.x > deepest;
}
// (uDepth.w: 1 rows flipped against the pass's origin, 2 hidden either way.)
bool HiddenBox(vec3 position, vec4 rotation) {
    bool flip = (uDepth.y != 0.0) != (uDepth.w == 1.0);
    if (uDepth.w == 2.0) return HiddenBoxAs(position, rotation, false) && HiddenBoxAs(position, rotation, true);
    return HiddenBoxAs(position, rotation, flip);
}
bool Hidden(vec3 p, vec4 q) {
    if (uHizInfo.w == 0) return false;
    return HiddenBox(p, q) && (uShift.w == 0.0 || HiddenBox(p + uShift.xyz, q));
}
void Append(uint at, uint car, vec3 p, vec4 q) {
    uint o = 328u + at * 8u;
    k[o] = floatBitsToUint(p.x);
    k[o + 1u] = floatBitsToUint(p.y);
    k[o + 2u] = floatBitsToUint(p.z);
    k[o + 3u] = floatBitsToUint(q.x);
    k[o + 4u] = floatBitsToUint(q.y);
    k[o + 5u] = floatBitsToUint(q.z);
    k[o + 6u] = floatBitsToUint(q.w);
    k[o + 7u] = car;
}
)glsl";

// The views whose surfaces read the cascades (the main view's, the drawn
// water captures'), 6 planes each (inside where >= 0), how many; the
// direction away from the sun and the lookups' reach (m; 0: every car).
// A car's shadow can fall in one of them when its box, grown by the reach
// and swept away from the sun, lies outside no plane of that view.
constexpr const char *CasterViews = R"glsl(
uniform vec4 uViews[24];
uniform vec4 uViewAway;
uniform uvec4 uViewCount;
bool ShadowReachesViews(vec3 p, vec4 q) {
    if (uViewAway.w <= 0.0) return true;
    vec3 half_ = uBoxHalf.xyz + uViewAway.w;
    vec3 away = uViewAway.xyz * 100000.0;
    vec3 corners_[8];
    for (int k_ = 0; k_ < 8; ++k_) {
        vec3 sign_ = vec3((k_ & 1) != 0 ? 1.0 : -1.0, (k_ & 2) != 0 ? 1.0 : -1.0, (k_ & 4) != 0 ? 1.0 : -1.0);
        corners_[k_] = p + Rotate(q, uBoxCenter.xyz + sign_ * half_);
    }
    for (uint v = 0u; v < uViewCount.x && v < 4u; ++v) {
        bool outside = false;
        for (uint i = 0u; i < 6u && !outside; ++i) {
            vec4 plane = uViews[v * 6u + i];
            bool out_ = true;
            for (int k_ = 0; k_ < 8 && out_; ++k_)
                out_ = dot(plane.xyz, corners_[k_]) + plane.w < 0.0 && dot(plane.xyz, corners_[k_] + away) + plane.w < 0.0;
            outside = out_;
        }
        if (!outside) return true;
    }
    return false;
}
)glsl";

// The cascade's cars (in its light volume, but for duplicates; whose
// shadow can fall in a view that reads the cascades: CasterViews).
constexpr const char *CasterList = R"glsl(
layout(std430, binding = 5) buffer Casters { uint k[]; };
uniform vec4 uShift;
void main() {
    uint car = Id();
    if (car >= uCounts.x) return;
    vec3 p; vec4 q; vec4 corners[8];
    Pose(car, p, q);
    bool shown = InView(p, q, uBoxCenter.xyz, uBoxHalf.xyz, corners);
    if (!shown && uShift.w != 0.0) shown = InView(p + uShift.xyz, q, uBoxCenter.xyz, uBoxHalf.xyz, corners);
    if (!shown || Duplicate(car, p, q) || !ShadowReachesViews(p, q)) return;
    uint o = 328u + atomicAdd(k[0], 1u) * 8u;
    k[o] = floatBitsToUint(p.x);
    k[o + 1u] = floatBitsToUint(p.y);
    k[o + 2u] = floatBitsToUint(p.z);
    k[o + 3u] = floatBitsToUint(q.x);
    k[o + 4u] = floatBitsToUint(q.y);
    k[o + 5u] = floatBitsToUint(q.z);
    k[o + 6u] = floatBitsToUint(q.w);
    k[o + 7u] = car;
}
)glsl";

// With occlusion (CasterOcclusion first): the cascade's cars that last
// frame's pyramid does not hide drawn first (from k[0]); the others left
// for the second test (d).
constexpr const char *CasterListOccluded = R"glsl(
void main() {
    uint car = Id();
    if (car >= uCounts.x) return;
    vec3 p; vec4 q; vec4 corners[8];
    Pose(car, p, q);
    bool shown = InView(p, q, uBoxCenter.xyz, uBoxHalf.xyz, corners);
    if (!shown && uShift.w != 0.0) shown = InView(p + uShift.xyz, q, uBoxCenter.xyz, uBoxHalf.xyz, corners);
    if (!shown || Duplicate(car, p, q) || !ShadowReachesViews(p, q)) return;
    if (Hidden(p, q)) {
        d[1u + atomicAdd(d[0], 1u)] = car;
        return;
    }
    Append(atomicAdd(k[0], 1u), car, p, q);
}
)glsl";

// The second test: each car left, against this frame's pyramid (after the
// first casters); those it does not hide drawn second (from k[0], counted
// in k[2]).
constexpr const char *CasterLate = R"glsl(
void main() {
    uint i = Id();
    if (i >= d[0]) return;
    uint car = d[1u + i];
    vec3 p; vec4 q;
    Pose(car, p, q);
    if (Hidden(p, q)) return;
    Append(k[0] + atomicAdd(k[2], 1u), car, p, q);
}
)glsl";

// The casters' rays (crowd_rays.cpp's CrowdRaysLightFrame): once a frame,
// every car whose box some active cascade's light volume holds (but for
// duplicates) appended to the light's instances (binding 5: room uLightRoom.x,
// then the node table from uLightRoom.y, the animated parts' table from
// uLightRoom.z): its body's classes, each whole or, while a node's sphere
// looks larger than uLightRebraid.x from the eye, as the nodes it opens to,
// then its animated parts placed at its wheels; the car its custom index.
// Binding 7, from word uLightRoom.w: the instances appended, those last frame
// appended, no room this frame (every caster then drawn).
constexpr const char *CasterLightPlace = R"glsl(
layout(std430, binding = 5) buffer LightInstances { uint li[]; };
layout(std430, binding = 7) buffer Deferred { uint d[]; };
uniform mat4 uCascades[6];
uniform uvec4 uCascadeCount;  // x: cascades
uniform uvec4 uRayClasses[8];
uniform uvec4 uRayRoots[8];   // root node, has children
uniform uvec4 uLight;         // classes, animated classes
uniform uvec4 uLightRoom;     // instances' room (the pieces'), node table's word, animated table's word, counters' word
uniform uvec4 uLightReserve;  // the whole cars' reserve: its first instance, its instances
uniform vec4 uLightRebraid;   // x: open while radius / distance is above (0: never); y: the same for the cars the camera has not listed
uniform uvec4 uLightCamera;   // the one structure: on, the cars' slots' word (in the work); the near distance (float bits: CrowdRaysNear)
// The view's frustum (its planes, inside where >= 0), the direction away
// from the sun and the shadow lookups' reach (m; 0: every car placed).
uniform vec4 uViewPlanes[6];
uniform vec4 uViewAway;
// Whether a car's shadow can fall in the view: its box, grown by the
// lookups' reach, swept away from the sun, outside no plane of the view.
// Every surface that reads the shadows lies in the view (CrowdSunLatePlanned:
// no water), so a car whose swept box misses it darkens no lookup.
bool ShadowInView(vec3 p, vec4 q) {
    if (uViewAway.w <= 0.0) return true;
    vec3 half_ = uBoxHalf.xyz + uViewAway.w;
    vec3 away = uViewAway.xyz * 100000.0;
    vec3 corners[8];
    for (int k_ = 0; k_ < 8; ++k_) {
        vec3 sign_ = vec3((k_ & 1) != 0 ? 1.0 : -1.0, (k_ & 2) != 0 ? 1.0 : -1.0, (k_ & 4) != 0 ? 1.0 : -1.0);
        corners[k_] = p + Rotate(q, uBoxCenter.xyz + sign_ * half_);
    }
    for (int i = 0; i < 6; ++i) {
        bool out_ = true;
        for (int k_ = 0; k_ < 8 && out_; ++k_)
            out_ = dot(uViewPlanes[i].xyz, corners[k_]) + uViewPlanes[i].w < 0.0 &&
                   dot(uViewPlanes[i].xyz, corners[k_] + away) + uViewPlanes[i].w < 0.0;
        if (out_) return false;
    }
    return true;
}
mat4 fvGlmMul(mat4 a, mat4 b) {
    mat4 r;
    for (int c = 0; c < 4; ++c) {
        precise vec4 v = ((a[0] * b[c][0] + a[1] * b[c][1]) + a[2] * b[c][2]) + a[3] * b[c][3];
        r[c] = v;
    }
    return r;
}
mat4 fvCarModel(vec3 position, vec4 q, mat4 rest) {
    precise float qxx = q.x * q.x, qyy = q.y * q.y, qzz = q.z * q.z;
    precise float qxz = q.x * q.z, qxy = q.x * q.y, qyz = q.y * q.z;
    precise float qwx = q.w * q.x, qwy = q.w * q.y, qwz = q.w * q.z;
    mat4 rotation = mat4(1.0);
    precise float r00 = 1.0 - 2.0 * (qyy + qzz), r01 = 2.0 * (qxy + qwz), r02 = 2.0 * (qxz - qwy);
    precise float r10 = 2.0 * (qxy - qwz), r11 = 1.0 - 2.0 * (qxx + qzz), r12 = 2.0 * (qyz + qwx);
    precise float r20 = 2.0 * (qxz + qwy), r21 = 2.0 * (qyz - qwx), r22 = 1.0 - 2.0 * (qxx + qyy);
    rotation[0] = vec4(r00, r01, r02, 0.0);
    rotation[1] = vec4(r10, r11, r12, 0.0);
    rotation[2] = vec4(r20, r21, r22, 0.0);
    mat4 identity = mat4(1.0);
    mat4 translation = identity;
    precise vec4 t = ((identity[0] * position.x + identity[1] * position.y) + identity[2] * position.z) + identity[3];
    translation[3] = t;
    return fvGlmMul(fvGlmMul(translation, rotation), rest);
}
mat4 fvGlmRotate(float angle, vec3 axis) {
    float c = cos(angle), s = sin(angle);
    precise vec3 temp = (1.0 - c) * axis;
    mat4 r = mat4(1.0);
    precise float r00 = c + temp[0] * axis[0], r01 = temp[0] * axis[1] + s * axis[2], r02 = temp[0] * axis[2] - s * axis[1];
    precise float r10 = temp[1] * axis[0] - s * axis[2], r11 = c + temp[1] * axis[1], r12 = temp[1] * axis[2] + s * axis[0];
    precise float r20 = temp[2] * axis[0] + s * axis[1], r21 = temp[2] * axis[1] - s * axis[0], r22 = c + temp[2] * axis[2];
    r[0] = vec4(r00, r01, r02, 0.0);
    r[1] = vec4(r10, r11, r12, 0.0);
    r[2] = vec4(r20, r21, r22, 0.0);
    return r;
}
mat4 fvAnimatedRest(mat4 rest, uint kind, uint wheel, bool follows, float spin, float steer, mat4 parent, mat4 local,
                    mat4 inverseLocal, mat4 inverseParent) {
    mat4 surface = follows && wheel < 2u ? fvGlmRotate(steer, vec3(0.0, 1.0, 0.0)) : mat4(1.0);
    mat4 animated = kind == 1u ? fvGlmRotate(spin, vec3(1.0, 0.0, 0.0)) : mat4(1.0);
    if (follows) animated = fvGlmMul(surface, animated);
    animated = fvGlmMul(local, animated);
    return fvGlmMul(fvGlmMul(fvGlmMul(fvGlmMul(parent, animated), inverseLocal), inverseParent), rest);
}
mat4 TableMatrix(uint t) {
    mat4 m;
    for (uint column = 0u; column < 4u; ++column)
        m[column] = vec4(uintBitsToFloat(li[t + column * 4u]), uintBitsToFloat(li[t + column * 4u + 1u]),
                         uintBitsToFloat(li[t + column * 4u + 2u]), uintBitsToFloat(li[t + column * 4u + 3u]));
    return m;
}
bool InVolume(mat4 clip, vec3 position, vec4 rotation) {
    bool outX0 = true, outX1 = true, outY0 = true, outY1 = true, outZ0 = true, outZ1 = true;
    for (int k_ = 0; k_ < 8; ++k_) {
        vec3 sign_ = vec3((k_ & 1) != 0 ? 1.0 : -1.0, (k_ & 2) != 0 ? 1.0 : -1.0, (k_ & 4) != 0 ? 1.0 : -1.0);
        vec4 c_ = clip * vec4(position + Rotate(rotation, uBoxCenter.xyz + sign_ * uBoxHalf.xyz), 1.0);
        outX0 = outX0 && c_.x < -c_.w; outX1 = outX1 && c_.x > c_.w;
        outY0 = outY0 && c_.y < -c_.w; outY1 = outY1 && c_.y > c_.w;
        outZ0 = outZ0 && c_.z < -c_.w; outZ1 = outZ1 && c_.z > c_.w;
    }
    return !(outX0 || outX1 || outY0 || outY1 || outZ0 || outZ1);
}
bool LightOpens(uint node, vec3 position, vec4 rotation, float open_) {
    uint t = uLightRoom.y + node * 8u;
    if (open_ <= 0.0 || li[t + 3u] == 0xffffffffu) return false;
    vec3 center = position + Rotate(rotation, vec3(uintBitsToFloat(li[t + 4u]), uintBitsToFloat(li[t + 5u]), uintBitsToFloat(li[t + 6u])));
    float radius = uintBitsToFloat(li[t + 7u]);
    float distance_ = distance(center, uEyeTime.xyz);
    return distance_ <= radius || radius > open_ * distance_;
}
void WriteLight(uint o, mat4 model, uint car, uint record, uvec2 bottom, uint mask) {
    for (uint row = 0u; row < 3u; ++row) {
        li[o + row * 4u] = floatBitsToUint(model[0][row]);
        li[o + row * 4u + 1u] = floatBitsToUint(model[1][row]);
        li[o + row * 4u + 2u] = floatBitsToUint(model[2][row]);
        li[o + row * 4u + 3u] = floatBitsToUint(model[3][row]);
    }
    li[o + 12u] = car | (mask << 24u);
    li[o + 13u] = record;
    li[o + 14u] = bottom.x;
    li[o + 15u] = bottom.y;
}
void main() {
    uint car = Id();
    if (car >= uCounts.x) return;
    vec3 p; vec4 q;
    Pose(car, p, q);
    // (Each cascade's cars counted: work words 40-45; those placed: 39.)
    bool inside = false;
    bool duplicate = Duplicate(car, p, q) || !ShadowInView(p, q);
    for (uint i = 0u; i < uCascadeCount.x; ++i)
        if (InVolume(uCascades[i], p, q)) {
            inside = true;
            if (!duplicate) atomicAdd(w[40u + i], 1u);
        }
    // (The one structure: the camera's listed cars too, mask 1 where the
    // class draws in the car's environment, as ListCars lists them; the
    // light's, mask 2.)
    uint slot = uLightCamera.x != 0u ? w[uLightCamera.y + car] : 0u;
    bool listed = slot != 0u;
    uint environment = 0u;
    if (listed) {
        slot -= 1u;
        environment = w[256u + slot * 12u + 11u] & 0x3fu;
    }
    uint lightMask = inside && !duplicate ? 2u : 0u;
    if (uLightCamera.x == 0u) lightMask = inside && !duplicate ? 0xffu : 0u;
    if (lightMask == 0u && !listed) return;
    if (lightMask != 0u) atomicAdd(w[39], 1u);
    // (A car the camera listed opens as the camera's rays want it; one only
    // the light's rays meet, from its own threshold.)
    float open_ = listed || uLightCamera.x == 0u ? uLightRebraid.x : uLightRebraid.y;
    // (Its instances counted, then written.)
    uint wanted = 0u;
    for (uint k_ = 0u; k_ < uLight.y; ++k_) {
        uint drawn = (li[uLightRoom.z + k_ * 72u + 3u] >> 1u) & 3u;
        if (lightMask != 0u || (drawn == 0u || drawn == environment + 1u)) ++wanted;
    }
    uint stack[24];
    uint whole = wanted;
    for (uint kind = 0u; kind < uLight.x; ++kind) {
        uint drawn = (uRayClasses[kind].w >> 1u) & 3u;
        if (lightMask == 0u && drawn != 0u && drawn != environment + 1u) continue;
        ++whole;
        if (uRayRoots[kind].y == 0u || !LightOpens(uRayRoots[kind].x, p, q, open_)) { ++wanted; continue; }
        uint depth = 0u;
        stack[depth++] = uRayRoots[kind].x;
        while (depth > 0u) {
            uint node = stack[--depth];
            if (depth + 2u <= 24u && LightOpens(node, p, q, open_)) {
                uint children = li[uLightRoom.y + node * 8u + 3u];
                stack[depth++] = children >> 16u;
                stack[depth++] = children & 0xffffu;
            } else {
                ++wanted;
            }
        }
    }
    atomicAdd(w[58], wanted);
    uint at = atomicAdd(d[uLightRoom.w], wanted);
    // (Its pieces past their room: the car whole, from the reserve; rays
    // through it slower, meeting the same triangles. Past the reserve too:
    // not placed, the casters drawn whole instead.)
    bool closed = false;
    if (at + wanted > uLightRoom.x && uLightReserve.y != 0u) {
        uint from = atomicAdd(d[uLightRoom.w + 3u], whole);
        if (from + whole <= uLightReserve.y) {
            at = uLightReserve.x + from;
            closed = true;
        }
    }
    if (!closed && at + wanted > uLightRoom.x) {
        if (lightMask != 0u) { d[uLightRoom.w + 2u] = 1u; w[59] = 1u; }
        // (A listed car not placed: every cluster and group of it shown.)
        if (listed) {
            for (uint i = 0u; i < uBits.w; ++i) bits[uBits.x + slot * uBits.w + i] = 0xffffffffu;
            bits[uWheelWords.y + slot] = 0xffffffffu;
        }
        return;
    }
    mat4 model = fvCarModel(p, q, mat4(1.0));
    // (A car near the eye is drawn: CrowdRaysNear.)
    bool near = uLightCamera.z != 0u && distance(p, uEyeTime.xyz) < uintBitsToFloat(uLightCamera.z);
    for (uint kind = 0u; kind < uLight.x; ++kind) {
        uint flags = ((uRayClasses[kind].w & 1u) | 4u) << 24u;
        uint drawn = (uRayClasses[kind].w >> 1u) & 3u;
        uint mask = lightMask | (listed && !near && (drawn == 0u || drawn == environment + 1u) ? 1u : 0u);
        if (mask == 0u) continue;
        if (closed || uRayRoots[kind].y == 0u || !LightOpens(uRayRoots[kind].x, p, q, open_)) {
            WriteLight(at * 16u, model, car, uRayClasses[kind].z | flags, uRayClasses[kind].xy, mask);
            ++at;
            continue;
        }
        uint depth = 0u;
        stack[depth++] = uRayRoots[kind].x;
        while (depth > 0u) {
            uint node = stack[--depth];
            uint t = uLightRoom.y + node * 8u;
            if (depth + 2u <= 24u && LightOpens(node, p, q, open_)) {
                uint children = li[t + 3u];
                stack[depth++] = children >> 16u;
                stack[depth++] = children & 0xffffu;
            } else {
                WriteLight(at * 16u, model, car, li[t + 2u] | flags, uvec2(li[t], li[t + 1u]), mask);
                ++at;
            }
        }
    }
    for (uint k_ = 0u; k_ < uLight.y; ++k_) {
        uint t = uLightRoom.z + k_ * 72u;
        uint drawn = (li[t + 3u] >> 1u) & 3u;
        uint mask = lightMask | (listed && !near && (drawn == 0u || drawn == environment + 1u) ? 1u : 0u);
        if (mask == 0u) continue;
        uint wheel = li[t + 5u];
        float spin = uintBitsToFloat(bits[uWheelWords.x + car * 8u + wheel]);
        float steer = uintBitsToFloat(bits[uWheelWords.x + car * 8u + 4u]);
        mat4 placed = fvCarModel(p, q, fvAnimatedRest(mat4(1.0), li[t + 4u], wheel, li[t + 6u] != 0u, spin, steer, TableMatrix(t + 8u),
                                                      TableMatrix(t + 24u), TableMatrix(t + 40u), TableMatrix(t + 56u)));
        WriteLight(at * 16u, placed, car, li[t + 2u] | (((li[t + 3u] & 1u) | 4u) << 24u), uvec2(li[t], li[t + 1u]), mask);
        ++at;
    }
}
)glsl";

// Last frame's light instances (d[uLightRoom.w + 1] of them) made inactive.
constexpr const char *CasterLightClear = R"glsl(
layout(std430, binding = 5) buffer LightInstances { uint li[]; };
layout(std430, binding = 7) buffer Deferred { uint d[]; };
uniform uvec4 uLightRoom;
void main() {
    // (Every instance of the room: the reserve's lie past last frame's count.)
    uint i = Id();
    if (i >= uLightRoom.x) return;
    li[i * 16u + 14u] = 0u;
    li[i * 16u + 15u] = 0u;
}
)glsl";

// The cascade's casters the rays met (d[1 + car] set; all of them where the
// light's instances had no room: d[uLightRoom.w + 2]) appended after k[0],
// counted in k[2].
constexpr const char *CasterCompact = R"glsl(
layout(std430, binding = 5) buffer Casters { uint k[]; };
layout(std430, binding = 7) buffer Deferred { uint d[]; };
uniform uvec4 uLightRoom;  // x: 0 the cars marked (d), 1 only where the light's instances had no room, 2 the cars whose
                           // clusters the rays met (binding 7: their bits, y words a car); w: the light's counters' word
void main() {
    uint r = Id(), n = k[0];
    if (r >= n || (uLightRoom.x == 1u && w[59] == 0u)) return;
    uint from = 328u + r * 8u;
    if (uLightRoom.x == 0u) {
        if (d[uLightRoom.w + 2u] == 0u && d[1u + k[from + 7u]] == 0u) return;
    } else if (uLightRoom.x == 2u && w[59] == 0u) {
        uint car = k[from + 7u], any_ = 0u;
        for (uint i = 0u; i < uLightRoom.y; ++i) any_ |= d[car * uLightRoom.y + i];
        if (any_ == 0u) return;
    }
    uint to = 328u + (n + atomicAdd(k[2], 1u)) * 8u;
    for (uint i = 0u; i < 8u; ++i) k[to + i] = k[from + i];
}
)glsl";

// The casters' clusters (crowd_shadows.cpp): per record of the cascade's
// casters whose car the rays met (binding 7: per car uLightBits.y words of
// its finest level's clusters met, the last its groups met, from word 0),
// each finest cluster of it met, or next to one met, or of a group met;
// COUNT counts them per cluster (binding 5's "casters" buffer words from
// uLightBits.z: per cluster count, offset, cursor), else lists the record
// (from uLightBits.w).
constexpr const char *CasterClusters = R"glsl(
layout(std430, binding = 5) buffer Casters { uint k[]; };
layout(std430, binding = 7) buffer LightBits { uint lb[]; };
uniform uvec4 uLightBits;  // x: 1 no neighbours taken, 2 (COUNT) only the cars and triangles; words per car, the clusters' counters' word, the list's word
#ifndef COUNT
uniform uvec4 uSample;  // list room, projection slot cap (zero for ordinary draws)
#endif
bool Met(uint car, uint local) { return (lb[car * uLightBits.y + (local >> 5u)] & (1u << (local & 31u))) != 0u; }
void main() {
    uint r = Id();
    // (Where the light's instances had no room, the cars drawn whole: CasterCompact.)
    if (r >= k[0] || w[59] != 0u) return;
    uint car = k[328u + r * 8u + 7u];
    uint any_ = 0u;
    for (uint i = 0u; i < uLightBits.y; ++i) any_ |= lb[car * uLightBits.y + i];
    if (any_ == 0u) return;
#ifdef COUNT
    atomicAdd(k[4], 1u);
    uint triangles = 0u;
#else
    // Keep the original hardware lists at the front for overflow fallback.
    // The sample test's (projection slot, first block) go at the other end.
    bool test = uSample.y != 0u && k[4] <= uSample.y && k[3] <= (uSample.x >> 1u);
    uint slot = 0u;
    if (test) {
        slot = atomicAdd(k[6], 1u);
        k[328u + (k[0] + slot) * 8u] = r;
    }
#endif
    uint groups = lb[car * uLightBits.y + uLightBits.y - 1u];
    uint first = LevelFirst(0u), count = LevelCount(0u);
    for (uint local = 0u; local < count; ++local) {
        uint cluster = first + local;
        uint group = ClusterGroup(cluster);
        bool drawn = group != 0u ? ((groups >> (group - 1u)) & 1u) != 0u : Met(car, local);
        if (!drawn && group == 0u && (uLightBits.x & 1u) == 0u) {
            uint o = ClusterWord(cluster);
            uint list = m[o + 6u], adjacent = m[o + 7u];
            for (uint a = 0u; a < adjacent && !drawn; ++a) drawn = Met(car, m[list + a] - first);
        }
        if (!drawn) continue;
#ifdef COUNT
        triangles += ClusterTriangles(cluster);
        if ((uLightBits.x & 2u) == 0u) atomicAdd(k[uLightBits.z + cluster * 3u], 1u);
#else
        uint at = k[uLightBits.z + cluster * 3u + 1u] + atomicAdd(k[uLightBits.z + cluster * 3u + 2u], 1u);
        if (at < uSample.x) k[uLightBits.w + at] = r;
        if (test && at < (uSample.x >> 1u))
            k[uLightBits.w + uSample.x - 1u - at] = (slot << 18u) | (local * 2u);
#endif
    }
#ifdef COUNT
    atomicAdd(k[5], triangles);
#endif
}
)glsl";

// The casters' clusters' draws (one workgroup): per cluster its list's
// offset and its command (in the parts' command order: per part the
// cluster's part's vertex offset from uParts) with its listed records its
// instances; the commands from uLightBits.x of binding 7's "ranges"; the
// counters cleared for the next cascade. Past uLightBits.y entries: no
// more drawn (k[3]: the entries asked for).
constexpr const char *CasterClusterCommands = R"glsl(
layout(std430, binding = 5) buffer Casters { uint k[]; };
layout(std430, binding = 7) writeonly buffer Ranges { uint r[]; };
uniform uvec4 uParts[64];
uniform uvec4 uLightBits;  // the commands' word, the list's room, the clusters' counters' word
shared uint partial[64];
void main() {
    uint clusters = uMesh.z;
    uint thread = gl_LocalInvocationID.x;
    uint per = (clusters + 63u) / 64u;
    uint begin = min(thread * per, clusters), end = min(begin + per, clusters);
    uint sum = 0u;
    for (uint i = begin; i < end; ++i) sum += k[uLightBits.z + i * 3u];
    partial[thread] = sum;
    barrier();
    if (thread == 0u) {
        uint total = 0u;
        for (uint i = 0u; i < 64u; ++i) { uint v = partial[i]; partial[i] = total; total += v; }
        k[3] = total;
    }
    barrier();
    uint offset = partial[thread];
    for (uint i = begin; i < end; ++i) {
        uint c3 = uLightBits.z + i * 3u;
        uint count = k[c3];
        uint o = ClusterWord(i);
        uint part = m[o + 4u];
        uint command = uLightBits.x + m[o + 15u] * 5u;
        uint drawn = offset >= uLightBits.y ? 0u : min(count, uLightBits.y - offset);
        r[command] = uParts[part].x == 0u ? 0u : m[o + 3u] * 3u;
        r[command + 1u] = uParts[part].x == 0u ? 0u : drawn;
        r[command + 2u] = m[o + 14u];
        r[command + 3u] = uParts[part].z;
        r[command + 4u] = offset;
        k[c3] = 0u;
        k[c3 + 1u] = offset;
        k[c3 + 2u] = 0u;
        offset += count;
    }
}
)glsl";

// The parts' draws of the cascade's casters, per range of them (uRanges.x
// ranges of uRanges.y cars, the last taking the rest; binding 7: per range,
// per part, 5 words): per part (uLimits.x of them) its level's triangles
// (uParts: index count, first index, vertex offset), the range's cars its
// instances.
constexpr const char *CasterArgs = R"glsl(
layout(std430, binding = 5) buffer Casters { uint k[]; };
layout(std430, binding = 7) writeonly buffer Ranges { uint r[]; };
uniform uvec4 uParts[64];
uniform uvec4 uRanges;  // ranges, cars per range, second list, sample filter room per list (zero if disabled)
void main() {
    uint id = Id(), part = id % 64u, range = id / 64u;
    // The filter and the original draws are mutually exclusive. If any
    // list overflows, keep every original draw (cluster commands from
    // uLimits.y); no CPU readback or partial shadow map.
    bool filtered = false;
    if (uRanges.w != 0u) {
        filtered = k[12] != 0u && k[6] <= uRanges.w && k[7] <= uRanges.w;
        if (filtered && uLimits.y != 0u && id < uMesh.z) r[uLimits.y + id * 5u + 1u] = 0u;
        if (id == 0u) {
            k[16] = filtered ? 3u * k[6] : 0u; k[17] = 1u; k[18] = 0u; k[19] = 0u;
            k[20] = filtered ? 3u * k[7] : 0u; k[21] = 1u; k[22] = 0u; k[23] = 0u;
        }
    }
    if (part >= uLimits.x || range >= uRanges.x) return;
    uint base = uRanges.z != 0u ? k[0] : 0u, n = uRanges.z != 0u ? k[2] : k[0], first = range * uRanges.y;
    uint cars = first >= n ? 0u : (range + 1u == uRanges.x ? n - first : min(n - first, uRanges.y));
    first += base;
    uint o = (range * 64u + part) * 5u;
    r[o] = uParts[part].x;
    r[o + 1u] = filtered || uParts[part].x == 0u ? 0u : cars;
    r[o + 2u] = uParts[part].y;
    r[o + 3u] = uParts[part].z;
    r[o + 4u] = first;
}
)glsl";

// The glass (crowd_glass.cpp), in its buffer (binding 5): word 0 the
// entries made, 1 the entries drawn; the sort's per-tile digit counts from
// GlassCountWord; then the entries (3 words: key, car << 3 | part, listed
// slot) twice (the sort's two sides), the draws (5 words each, per group
// of parts) and the blocks' owners (listed slot << 6 | glass part),
// uGlassInfo naming where.
constexpr unsigned GlassCountWord = 8u, GlassTile = 4096u;

// Every listed car's glass parts of its environment (uGlass: the part's
// centre in the car's frame, the environment it draws in), each an entry
// keyed far first by its centre's squared distance to the eye, then by
// car and part.
constexpr const char *GlassList = R"glsl(
layout(std430, binding = 5) buffer Glass { uint glassWords[]; };
uniform vec4 uGlass[8];
uniform vec4 uGlassBox[16];  // per part its box (the car's frame): centre, half extent
uniform uvec4 uGlassInfo;  // parts, entries' room, entries' word, w: the parts whose boxes lie behind the opaque depth left out
// (After the opaque draws: a Hi-Z of their depth, as crowd_raster.cpp's Late tests it.)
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
    uint slot = Id();
    if (slot >= min(w[0], uLimits.x)) return;
    uint o = 256u + slot * 12u;
    vec3 p = vec3(uintBitsToFloat(w[o]), uintBitsToFloat(w[o + 1u]), uintBitsToFloat(w[o + 2u]));
    vec4 q = vec4(uintBitsToFloat(w[o + 4u]), uintBitsToFloat(w[o + 5u]), uintBitsToFloat(w[o + 6u]), uintBitsToFloat(w[o + 7u]));
    uint car = w[o + 3u] & 0xffffffu;
    uint environment = w[o + 11u] & 0x3fu;
    for (uint part = 0u; part < uGlassInfo.x; ++part) {
        uint drawn = uint(uGlass[part].w);
        if (drawn != 0u && drawn != environment + 1u) continue;
        // (w: a part whose box is out of view, or wholly behind the opaque
        // depth there, draws no fragment: its depth test fails everywhere.)
        if (uGlassInfo.w != 0u) {
            vec4 corners[8];
            if (!InView(p, q, uGlassBox[part * 2u].xyz, uGlassBox[part * 2u + 1u].xyz, corners) || Hidden(corners)) continue;
        }
        vec3 d = p + Rotate(q, uGlass[part].xyz) - uEyeTime.xyz;
        uint e = atomicAdd(glassWords[0], 1u);
        if (e >= uGlassInfo.y) {
            Overflowed(16u);
            continue;
        }
        uint at = uGlassInfo.z + e * 3u;
        glassWords[at] = ~floatBitsToUint(dot(d, d));
        glassWords[at + 1u] = car << 3u | part;
        glassWords[at + 2u] = slot;
    }
}
)glsl";

// A stable radix sort of the entries, four bits a pass (uSort: the source
// side's word, the destination's, the key word (0, 1) | the digit's shift
// << 8, -; uSortInfo: the entries' room), in tiles of 4096 entries (64
// threads of 64): per tile its digits' counts, then their first places,
// then the entries moved in order.
constexpr const char *SortCount = R"glsl(
layout(std430, binding = 5) buffer Glass { uint glassWords[]; };
uniform uvec4 uSort;
uniform uvec4 uSortInfo;
shared uint counts[16];
void main() {
    uint n = min(glassWords[0], uSortInfo.x), tile = Group(), t = gl_LocalInvocationID.x;
    if (t < 16u) counts[t] = 0u;
    barrier();
    uint first = tile * 4096u + t * 64u, word = uSort.z & 0xffu, shift = uSort.z >> 8u;
    for (uint i = 0u; i < 64u && first + i < n; ++i)
        atomicAdd(counts[(glassWords[uSort.x + (first + i) * 3u + word] >> shift) & 15u], 1u);
    barrier();
    if (t < 16u && tile * 4096u < n) glassWords[8u + tile * 16u + t] = counts[t];
}
)glsl";
constexpr const char *SortPlaces = R"glsl(
layout(std430, binding = 5) buffer Glass { uint glassWords[]; };
uniform uvec4 uSortInfo;
void main() {
    if (Id() != 0u) return;
    uint n = min(glassWords[0], uSortInfo.x), tiles = (n + 4095u) / 4096u, sum = 0u;
    for (uint digit = 0u; digit < 16u; ++digit)
        for (uint tile = 0u; tile < tiles; ++tile) {
            uint at = 8u + tile * 16u + digit;
            uint count = glassWords[at];
            glassWords[at] = sum;
            sum += count;
        }
}
)glsl";
constexpr const char *SortMove = R"glsl(
layout(std430, binding = 5) buffer Glass { uint glassWords[]; };
uniform uvec4 uSort;
uniform uvec4 uSortInfo;
shared uint places[16 * 64];
void main() {
    uint n = min(glassWords[0], uSortInfo.x), tile = Group(), t = gl_LocalInvocationID.x;
    uint first = tile * 4096u + t * 64u, word = uSort.z & 0xffu, shift = uSort.z >> 8u;
    uint mine[16];
    for (uint digit = 0u; digit < 16u; ++digit) mine[digit] = 0u;
    for (uint i = 0u; i < 64u && first + i < n; ++i) mine[(glassWords[uSort.x + (first + i) * 3u + word] >> shift) & 15u] += 1u;
    for (uint digit = 0u; digit < 16u; ++digit) places[digit * 64u + t] = mine[digit];
    barrier();
    if (t < 16u && tile * 4096u < n) {
        uint place = glassWords[8u + tile * 16u + t];
        for (uint k = 0u; k < 64u; ++k) {
            uint count = places[t * 64u + k];
            places[t * 64u + k] = place;
            place += count;
        }
    }
    barrier();
    for (uint digit = 0u; digit < 16u; ++digit) mine[digit] = places[digit * 64u + t];
    for (uint i = 0u; i < 64u && first + i < n; ++i) {
        uint from = uSort.x + (first + i) * 3u;
        uint to = uSort.y + (mine[(glassWords[from + word] >> shift) & 15u]++) * 3u;
        glassWords[to] = glassWords[from];
        glassWords[to + 1u] = glassWords[from + 1u];
        glassWords[to + 2u] = glassWords[from + 2u];
    }
}
)glsl";

// Per sorted entry its draw in each group of parts (uGlassRanges: index
// count, first index, group; its instance the entry; none in the groups
// but its part's) and its block's owner; word 1 the entries drawn.
// The glass's draws in ranges of entries (crowd_slices.h): per range its
// draws' count (binding 7), uGlassRanges.x ranges of uGlassRanges.y
// entries, the last taking the rest of the entries drawn (word 1).
constexpr const char *GlassRangeCounts = R"glsl(
layout(std430, binding = 5) readonly buffer Glass { uint glassWords[]; };
layout(std430, binding = 7) writeonly buffer Counts { uint rangeCounts[]; };
uniform uvec4 uGlassRanges;
void main() {
    uint range = Id();
    if (range >= uGlassRanges.x) return;
    uint n = glassWords[1], first = range * uGlassRanges.y;
    rangeCounts[range] = first >= n ? 0u : (range + 1u == uGlassRanges.x ? n - first : min(n - first, uGlassRanges.y));
}
)glsl";

constexpr const char *GlassDraws = R"glsl(
layout(std430, binding = 5) buffer Glass { uint glassWords[]; };
uniform uvec4 uGlassRanges[8];
uniform uvec4 uGlassInfo;  // parts, entries' room, entries' word, draws' word
uniform uvec4 uGlassMore;  // owners' word, groups
void main() {
    uint e = Id();
    uint n = min(glassWords[0], uGlassInfo.y);
    if (e == 0u) glassWords[1] = n;
    if (e >= n) return;
    uint at = uGlassInfo.z + e * 3u;
    uint part = glassWords[at + 1u] & 7u;
    for (uint group = 0u; group < uGlassMore.y; ++group) {
        uint o = uGlassInfo.w + (group * uGlassInfo.y + e) * 5u;
        glassWords[o] = uGlassRanges[part].x;
        glassWords[o + 1u] = uGlassRanges[part].z == group ? 1u : 0u;
        glassWords[o + 2u] = uGlassRanges[part].y;
        glassWords[o + 3u] = 0u;
        glassWords[o + 4u] = e;
    }
    glassWords[uGlassMore.x + e] = glassWords[at + 2u] << 6u | part;
}
)glsl";

// The cars' lens flares (crowd_flares.cpp), per entry (car * lights +
// light) in the flare buffer (binding 5): from word 0 its state (2 words:
// bit 0 visible, bit 1 a query made this frame; its intensity), from
// uFlare.y its query (5 words: the point in the query's view, the source
// intensity, a query made), from uFlare.z its paint (4 words: centre, D3D
// colour; none: colour 0), from uFlare.w the queries' results (a bit each).
constexpr const char *FlareCommon = R"glsl(
layout(std430, binding = 5) buffer Flares { uint f[]; };
uniform vec4 uFlarePosition[8];   // in the car's frame; w: 1 a spot, 2 a brake light
uniform vec4 uFlareDirection[8];  // a spot's, in the car's frame; w: the facing cosine
uniform vec4 uFlareLimit[8];      // the greatest distance (0: none), the Z bias, the source intensity, the size
uniform vec4 uFlareColor[8];      // the base colour
uniform mat4 uFlareClip;          // the light's view-projection (registration)
uniform mat4 uFlareView;          // the query's view
uniform vec4 uFlareEye;           // the registration camera; w: 1 with the rear running lights
uniform uvec4 uFlare;             // lights, queries' word, paints' word, results' word
// (NativeVehicleFlareWorldPosition: the offset rotated, then translated;
// the rows of the car's mat4_cast.)
vec3 FlareWorld(mat4 m, vec3 local) {
    vec3 result;
    for (int axis = 0; axis < 3; ++axis) {
        precise float rotated = (m[0][axis] * local.x + m[1][axis] * local.y) + m[2][axis] * local.z;
        precise float moved = rotated + m[3][axis];
        result[axis] = moved;
    }
    return result;
}
mat4 CarRotation(vec4 q) {
    precise float qxx = q.x * q.x, qyy = q.y * q.y, qzz = q.z * q.z;
    precise float qxz = q.x * q.z, qxy = q.x * q.y, qyz = q.y * q.z;
    precise float qwx = q.w * q.x, qwy = q.w * q.y, qwz = q.w * q.z;
    mat4 r = mat4(1.0);
    precise float r00 = 1.0 - 2.0 * (qyy + qzz), r01 = 2.0 * (qxy + qwz), r02 = 2.0 * (qxz - qwy);
    precise float r10 = 2.0 * (qxy - qwz), r11 = 1.0 - 2.0 * (qxx + qzz), r12 = 2.0 * (qyz + qwx);
    precise float r20 = 2.0 * (qxz + qwy), r21 = 2.0 * (qyz - qwx), r22 = 1.0 - 2.0 * (qxx + qyy);
    r[0] = vec4(r00, r01, r02, 0.0);
    r[1] = vec4(r10, r11, r12, 0.0);
    r[2] = vec4(r20, r21, r22, 0.0);
    return r;
}
)glsl";

// Before the queries: each entry's last query read (visible: it passed),
// its tests at the car's pose (as UpdateFlares'), and its query made or
// its flare put out (out of range: its intensity gone).
constexpr const char *FlareStep = R"glsl(
void main() {
    uint e = Id();
    uint lights = uFlare.x;
    if (e >= uCounts.x * lights) return;
    uint car = e / lights, light = e % lights;
    uint state = f[e * 2u];
    bool visible = (state & 1u) != 0u;
    if ((state & 2u) != 0u) visible = ((f[uFlare.w + (e >> 5u)] >> (e & 31u)) & 1u) != 0u;
    vec3 p; vec4 q;
    Pose(car, p, q);
    mat4 m = CarRotation(q);
    m[3] = vec4(p, 1.0);
    vec4 at = uFlarePosition[light];
    vec3 world = FlareWorld(m, at.xyz);
    vec4 limit = uFlareLimit[light];
    float source = limit.z;
    if ((uint(at.w) & 2u) != 0u) source = ((Brake(car) > 0.3 ? 1.0 : 0.0) + uFlareEye.w) * 0.5;
    vec3 toCamera = uFlareEye.xyz - world;
    float d2 = dot(toCamera, toCamera);
    bool inRange = d2 > 1.0e-8 && (!(limit.x > 0.0) || d2 <= limit.x * limit.x);
    bool facing = true;
    if (inRange && (uint(at.w) & 1u) != 0u) {
        vec3 direction = normalize(mat3(m) * uFlareDirection[light].xyz);
        facing = dot(direction, toCamera / sqrt(d2)) >= uFlareDirection[light].w;
    }
    vec4 clip = uFlareClip * vec4(world, 1.0);
    bool inFrustum = clip.w > 0.0 && abs(clip.x) <= clip.w && abs(clip.y) <= clip.w && abs(clip.z) <= clip.w;
    bool issue = inRange && facing && inFrustum && source > 0.01;
    uint o = uFlare.y + e * 5u;
    f[o + 3u] = floatBitsToUint(source);
    f[o + 4u] = issue ? 1u : 0u;
    if (!inRange) {
        visible = false;
        f[e * 2u + 1u] = 0u;
    } else if (!issue) {
        visible = false;
    } else {
        vec3 queryPosition = world + toCamera / sqrt(d2) * limit.y;
        vec3 view = FlareWorld(uFlareView, queryPosition);
        f[o] = floatBitsToUint(view.x);
        f[o + 1u] = floatBitsToUint(view.y);
        f[o + 2u] = floatBitsToUint(view.z);
    }
    f[e * 2u] = (visible ? 1u : 0u) | (issue ? 2u : 0u);
}
)glsl";

// After the queries: on the first flare frame a query's own result; each
// entry's intensity risen toward its source while visible and queried
// (then faded with its view depth), else fallen; its paint.
constexpr const char *FlareFinish = R"glsl(
uniform vec4 uFlareTime;   // the frame's delta, the first frame (1), the far distance
uniform mat4 uFlareDepthView;
uniform vec4 uFlarePaintEye;  // the paint camera
void main() {
    uint e = Id();
    uint lights = uFlare.x;
    if (e >= uCounts.x * lights) return;
    uint car = e / lights, light = e % lights;
    uint state = f[e * 2u];
    bool visible = (state & 1u) != 0u, issue = (state & 2u) != 0u;
    if (issue && uFlareTime.y != 0.0) {
        visible = ((f[uFlare.w + (e >> 5u)] >> (e & 31u)) & 1u) != 0u;
        state &= ~2u;
    }
    float source = uintBitsToFloat(f[uFlare.y + e * 5u + 3u]);
    float intensity = uintBitsToFloat(f[e * 2u + 1u]);
    vec3 p; vec4 q;
    Pose(car, p, q);
    mat4 m = CarRotation(q);
    m[3] = vec4(p, 1.0);
    vec4 at = uFlarePosition[light];
    vec3 world = FlareWorld(m, at.xyz);
    if (visible && issue) {
        precise float risen = min(intensity + 3.0 * uFlareTime.x * source, source);
        // (NativePointFlareViewDepth of the view's pose, its Z row negated;
        // NativePointFlareDepthIntensity.)
        precise float z = ((uFlareDepthView[1][2] * world.y + uFlareDepthView[0][2] * world.x) +
                           uFlareDepthView[2][2] * world.z) + uFlareDepthView[3][2];
        float depth = -z;
        precise float normalized = depth / uFlareTime.z;
        precise float fade = 1.0 - (normalized - 0.8) / (1.0 - 0.8);
        precise float faded = risen * clamp(fade, 0.0, 1.0);
        intensity = faded;
    } else {
        precise float fallen = max(intensity - uFlareTime.x * 3.0, 0.0);
        intensity = fallen;
    }
    f[e * 2u] = (visible ? 1u : 0u) | (state & 2u);
    f[e * 2u + 1u] = floatBitsToUint(intensity);
    // Its paint: the paint camera's range and facing tests (as DrawFlares').
    uint paint = uFlare.z + e * 4u;
    f[paint + 3u] = 0u;
    if (!(intensity > 0.0)) return;
    vec4 limit = uFlareLimit[light];
    vec3 toCamera = uFlarePaintEye.xyz - world;
    float d2 = dot(toCamera, toCamera);
    if (!(d2 > 1.0e-8) || (limit.x > 0.0 && d2 > limit.x * limit.x)) return;
    if ((uint(at.w) & 1u) != 0u) {
        vec3 direction = normalize(mat3(m) * uFlareDirection[light].xyz);
        if (dot(direction, toCamera / sqrt(d2)) < uFlareDirection[light].w) return;
    }
    vec3 color = floor(clamp(uFlareColor[light].xyz * intensity, vec3(0.0), vec3(1.0)) * 255.0) / 255.0;
    uvec3 bytes = uvec3(round(clamp(color, 0.0, 1.0) * 255.0));
    f[paint] = floatBitsToUint(world.x);
    f[paint + 1u] = floatBitsToUint(world.y);
    f[paint + 2u] = floatBitsToUint(world.z);
    f[paint + 3u] = 0xff000000u | (bytes.r << 16u) | (bytes.g << 8u) | bytes.b;
}
)glsl";

}  // namespace foreverviewer::crowd_kernels
