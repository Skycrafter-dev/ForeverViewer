#pragma once

// Keep just the triangles that may cover a light sample. The hardware
// still clips and rasterizes their original vertices and applies depth bias.
// Casters k[0..5] keep their usual meaning. The spare words ahead of the
// poses hold k[6,7] survivor counts (one- and two-sided), [8..10] and
// [12..14] indirect dispatches, [15] projection slots and [16..23] the
// filtered indirect draws. Zero dispatch X means to keep the original draws.
namespace foreverviewer::crowd_caster_filter {

constexpr const char *Start = R"glsl(
layout(std430, binding = 5) buffer Casters { uint k[]; };
uniform uvec4 uSample;  // slot cap, parts, groups per car (zero for clusters), group limit
void main() {
    if (Id() != 0u) return;
    bool clusters = uSample.z == 0u;
    uint n = clusters ? k[6] : k[2];
    if (clusters) {
        if (n > uSample.x || k[3] > uSample.w / 2u || k[3] == 0u || n != k[4]) n = 0u;
    } else if (n > uSample.x || n > uSample.w / uSample.z) n = 0u;
    k[6] = 0u; k[7] = 0u;
    k[8] = (n + 63u) / 64u; k[9] = uSample.y; k[10] = 1u;
    k[12] = clusters && n > 0u ? min(65535u, k[3]) : n;
    k[13] = clusters ? (n > 0u ? (k[3] + 65534u) / 65535u : 1u) : uSample.z;
    k[14] = clusters ? 2u : 1u; k[15] = n;
}
)glsl";

constexpr const char *Project = R"glsl(
layout(std430, binding = 5) readonly buffer Casters { uint k[]; };
layout(std430, binding = 7) writeonly buffer Proj { vec4 proj[]; };
uniform uvec4 uSample;  // slot cap, transform word, cluster lists
vec4 Mesh4(uint o) {
    return uintBitsToFloat(uvec4(m[o], m[o + 1u], m[o + 2u], m[o + 3u]));
}
mat4 Mesh16(uint o) {
    return mat4(Mesh4(o), Mesh4(o + 4u), Mesh4(o + 8u), Mesh4(o + 12u));
}
void main() {
    uint slot = gl_GlobalInvocationID.x, part = gl_WorkGroupID.y;
    if (slot >= k[15]) return;
    uint o = 328u + (k[0] + slot) * 8u;
    if (uSample.z != 0u) o = 328u + k[o] * 8u;
    vec3 position = uintBitsToFloat(uvec3(k[o], k[o + 1u], k[o + 2u]));
    vec4 rotation = uintBitsToFloat(uvec4(k[o + 3u], k[o + 4u], k[o + 5u], k[o + 6u]));
    uint info = uSample.y + part * 84u;
    mat4 rest = Mesh16(info + 4u);
    uint kind = m[info];
    if (kind != 0u) {
        uint wheel = m[info + 1u], spin = uWheelWords.x + k[o + 7u] * 8u;
        rest = fvAnimatedRest(rest, kind, wheel, m[info + 2u] != 0u,
                              uintBitsToFloat(bits[spin + wheel]), uintBitsToFloat(bits[spin + 4u]),
                              Mesh16(info + 20u), Mesh16(info + 36u), Mesh16(info + 52u), Mesh16(info + 68u));
    }
    mat4 clip = transpose(uClip * fvCarModel(position, rotation, rest));
    uint dst = (part * uSample.x + slot) * 3u;
    proj[dst] = clip[0]; proj[dst + 1u] = clip[1]; proj[dst + 2u] = clip[2];
}
)glsl";

constexpr const char *Select = R"glsl(
layout(std430, binding = 5) buffer Casters { uint k[]; };
layout(std430, binding = 7) readonly buffer Proj { vec4 proj[]; };
uniform uvec4 uSample;  // slot cap, group word, lists, list cap
uniform uvec4 uParts[64];  // w: 0 not drawn, 1 culled, 2 two-sided
uniform uvec4 uCluster;  // end of the cluster list, zero for whole cars
uniform vec4 uHalf;  // half viewport in pixels, snapping margin
vec2 Screen(uint o, vec4 X, vec4 Y) {
    vec4 v = vec4(uintBitsToFloat(uvec3(m[o], m[o + 64u], m[o + 128u])), 1.0);
    return vec2(dot(X, v), dot(Y, v));
}
void main() {
    uint slot = gl_WorkGroupID.x, block = gl_WorkGroupID.y, lane = gl_LocalInvocationID.x;
    if (uCluster.x != 0u) {
        uint at = slot + block * 65535u;
        if (at >= k[3]) return;
        uint key = k[uCluster.x - 1u - at];
        slot = key >> 18u;
        block = (key & 262143u) + gl_WorkGroupID.z;
    }
    uint o = uSample.y + 608u * block;
    uint part = m[o], n = m[o + 1u];
    uint which = uParts[part].w;
    if (which == 0u || n == 0u) return;
    uint matrix = (part * uSample.x + slot) * 3u;
    // Even-sized orthographic viewport: move the sample centers to
    // integer coordinates. The rasterizer rounds to at least 8 subpixel
    // bits here. Leave two of those steps for snapping and float error.
    vec4 X = proj[matrix] * uHalf.x, Y = proj[matrix + 1u] * uHalf.y;
    X.w -= 0.5; Y.w -= 0.5;
    uint first = o + 32u + lane;
    vec2 a = Screen(first, X, Y);
    vec2 b = Screen(first + 192u, X, Y);
    vec2 c_ = Screen(first + 384u, X, Y);
    vec2 lo = ceil(min(a, min(b, c_)) - uHalf.z);
    vec2 hi = floor(max(a, max(b, c_)) + uHalf.z);
    bool keep = lane < n && all(lessThanEqual(lo, hi));
    vec2 ab = b - a, ac = c_ - a;
    float area = ab.x * ac.y - ab.y * ac.x;
    // Each edge component can change by twice that error. Only cull a
    // front face if even the worst allowed area perturbation keeps its sign.
    float margin = 2.0 * uHalf.z * (abs(ab.x) + abs(ab.y) + abs(ac.x) + abs(ac.y) + 4.0 * uHalf.z);
    keep = keep && (which == 2u || area <= margin);
    if (keep) {
        // Separating-axis test: the candidate sample centers' bounding
        // rectangle must intersect the triangle expanded for snapping.
        // Test the rectangle against all edges, admitting either winding.
        vec2 center = (lo + hi) * 0.5;
        vec2 radius = (hi - lo) * 0.5 + uHalf.z;
        vec2 bc = c_ - b;
        vec3 ex = vec3(ab.x, bc.x, -ac.x), ey = vec3(ab.y, bc.y, -ac.y);
        vec3 edge = ex * (center.y - vec3(a.y, b.y, c_.y)) - ey * (center.x - vec3(a.x, b.x, c_.x));
        vec3 extent = abs(ex) * radius.y + abs(ey) * radius.x;
        keep = all(lessThanEqual(edge, extent)) || all(greaterThanEqual(edge, -extent));
    }
    if (keep) {
        uint dest = atomicAdd(k[5u + which], 1u);
        if (dest < uSample.w)
            table[uSample.z + (which - 1u) * uSample.w + dest] = (slot << 18u) | (block * 64u + lane);
    }
}
)glsl";

constexpr const char *Vertex = R"glsl(
layout(std430) readonly buffer FvCulled { uint pp[]; };
layout(std430) readonly buffer FvProjected { vec4 proj[]; };
layout(std430) readonly buffer FvSource { uint ss[]; };
uniform uvec4 uSample;  // slot cap, group word, list
void main() {
    uint v = uint(gl_VertexIndex);
    uint id = pp[uSample.z + v / 3u];
    uint slot = id >> 18u, t = id & 262143u;
    uint o = uSample.y + 608u * (t >> 6u);
    uint matrix = (ss[o] * uSample.x + slot) * 3u;
    uint first = o + 32u + (t & 63u) + (v % 3u) * 192u;
    vec4 p = vec4(uintBitsToFloat(uvec3(ss[first], ss[first + 64u], ss[first + 128u])), 1.0);
    mat4 rows = mat4(proj[matrix], proj[matrix + 1u], proj[matrix + 2u], vec4(0.0, 0.0, 0.0, 1.0));
#ifdef FV_GAME_PROGRAM
    for (int i = 0; i < 4; ++i) FV_GAME_CONSTANTS[FV_GAME_PR_REGISTER + i] = rows[i];
    FV_GAME_POSITION = p;
    fvGameMain();
#else
    gl_Position = transpose(rows) * p;
#endif
}
)glsl";
}  // namespace foreverviewer::crowd_caster_filter
