#pragma once

// GLSL of the GPU light-map bake's receiver raster (Vulkan); the arithmetic
// helpers (nativeDivide, nativeSqrt) come from lightmap_gpu_shaders.h.

namespace foreverviewer::lightmap_gpu {

// Receiver raster: the light-map atlas raster of every receiver triangle,
// as the reference rasterizes it (llvmpipe's fixed-point coverage, its
// plane setup and evaluation, triangle pairs as rectangles). PHASE 0 finds
// each texel's last covering triangle in scene order; PHASES 1-3 number
// the covered texels in texel order (block counts, their scan, slots);
// PHASE 4 writes the winners' records. RGB maps keep every overwritten
// fragment too: PHASE 0 also counts each texel's fragments, PHASES 1-3 give
// each covered texel a range of the overlap list (its end cursor per
// receiver), PHASE 4 appends the fragments to their texel's range and
// PHASE 5 orders each range by scene order (the reference's overlap order).
inline constexpr const char *ReceiverRaster = R"glsl(#version 450
layout(local_size_x = 64) in;
struct Instance {
    vec4 basisX;
    vec4 basisY;
    vec4 basisZ;
    vec4 translation;
    vec4 mapping;
    uvec4 mesh;   // x first vertex, y first index, z vertex count, w triangle count
    uvec4 info;   // x ordinal base, y chart, z flags (1 packed, 2 ambient eligible), w first work item
};
layout(std430, set = 0, binding = 0) readonly buffer Instances { Instance instances[]; };
layout(std430, set = 0, binding = 1) readonly buffer Vertices { float vertexData[]; };  // position, raster normal, uv
layout(std430, set = 0, binding = 2) readonly buffer Indices { uint indexData[]; };
layout(std430, set = 0, binding = 3) buffer Winners { uint winners[]; };
layout(std430, set = 0, binding = 4) buffer Slots { uint slots[]; };  // receiver index + 1 per texel (RGB phase 0: fragment count)
layout(std430, set = 0, binding = 5) buffer Receivers { vec4 receiverData[]; };
layout(std430, set = 0, binding = 6) buffer References { uvec2 references[]; };
layout(std430, set = 0, binding = 7) buffer Atlas { uint atlas[]; };
// 0 covered, 1 overlaps, 2.. covered per block, 2 + blocks.. overlaps per block
layout(std430, set = 0, binding = 8) buffer Counters { uint counters[]; };
// texel, ordinal, chart, 0, then position, normal, direct position, direct normal (w ambient) as bits
layout(std430, set = 0, binding = 9) buffer Overlaps { uvec4 overlapData[]; };
layout(std430, set = 0, binding = 10) buffer Cursors { uint cursors[]; };  // per receiver: end of its overlap range
layout(push_constant) uniform Constants {
    uint workItems;
    uint instanceCount;
    uint atlasSize;
    uint receiverCount;
    uint opaqueZero;  // always 0: see keep()
};
float nativeDivide(float a, float b);
float nativeSqrt(float a);
)glsl";

inline constexpr const char *ReceiverRasterBody = R"glsl(
// `precise` only forbids fusing; drivers still reassociate chains such as
// a * (b * c). keep() hides a rounded intermediate behind a value the
// compiler cannot know (a zero push constant), so each operation rounds
// where the reference rounds.
float keep(float value) { return uintBitsToFloat(floatBitsToUint(value) ^ opaqueZero); }
vec3 keep(vec3 value) { return uintBitsToFloat(floatBitsToUint(value) ^ uvec3(opaqueZero)); }
float shaderDp4(vec3 p, vec3 row, float w) {
    precise vec3 products = keep(p * row);
    precise float zAndW = keep(products.z + w);
    precise float zWy = keep(zAndW + products.y);
    precise float result = zWy + products.x;
    return result;
}
vec2 rasterPosition(vec2 sourceUv, vec4 mapping, bool packed) {
    float atlasF = float(atlasSize);
    float inverseAtlas = nativeDivide(1.0, atlasF);
    float halfAtlas = atlasF * 0.5;
    vec3 uv = vec3(sourceUv, 0.0);
    vec4 shaderMapping = mapping;
    if (packed) {
        uv.x = shaderDp4(uv, vec3(mapping.x, 0.0, 0.0), mapping.z);
        uv.y = shaderDp4(uv, vec3(0.0, mapping.y, 0.0), mapping.w);
        shaderMapping = vec4(1.0, 1.0, 0.0, 0.0);
    }
    precise float wx = keep(keep(shaderMapping.z * 2.0) - 1.0) - inverseAtlas;
    precise float wy = keep(1.0 - keep(shaderMapping.w * 2.0)) + inverseAtlas;
    float clipX = shaderDp4(uv, vec3(shaderMapping.x * 2.0, 0.0, 0.0), wx);
    float clipY = shaderDp4(uv, vec3(0.0, shaderMapping.y * -2.0, 0.0), wy);
    precise float sx = keep(clipX + inverseAtlas);
    precise float sy = keep(-clipY + inverseAtlas);
    return vec2(fma(sx, halfAtlas, halfAtlas), fma(sy, halfAtlas, halfAtlas));
}
vec3 shaderTransform(Instance instance, vec3 value, bool position) {
    vec3 t = position ? instance.translation.xyz : vec3(0.0);
    return vec3(shaderDp4(value, vec3(instance.basisX.x, instance.basisY.x, instance.basisZ.x), t.x),
                shaderDp4(value, vec3(instance.basisX.y, instance.basisY.y, instance.basisZ.y), t.y),
                shaderDp4(value, vec3(instance.basisX.z, instance.basisY.z, instance.basisZ.z), t.z));
}
// 64-bit orientation sign from 32-bit halves: (b - a) x (p - a).
int orientSign(ivec2 a, ivec2 b, ivec2 p) {
    int hi0, lo0, hi1, lo1;
    imulExtended(b.x - a.x, p.y - a.y, hi0, lo0);
    imulExtended(b.y - a.y, p.x - a.x, hi1, lo1);
    uint borrow;
    uint lo = usubBorrow(uint(lo0), uint(lo1), borrow);
    int hi = hi0 - hi1 - int(borrow);
    if (hi < 0) return -1;
    if (hi > 0 || lo != 0u) return 1;
    return 0;
}
ivec2 fixedPoint(vec2 v) { return ivec2(roundEven(v * 256.0)); }
bool coversTexel(ivec2 v0, ivec2 v1, ivec2 v2, bool positive, int x, int y) {
    ivec2 sample_ = ivec2(x * 256 + 128, y * 256 + 128);
    ivec2 from[3] = ivec2[3](v1, v2, v0);
    ivec2 to[3] = ivec2[3](v2, v0, v1);
    for (int edge = 0; edge < 3; ++edge) {
        ivec2 edgeFrom = positive ? from[edge] : to[edge];
        ivec2 edgeTo = positive ? to[edge] : from[edge];
        int value = orientSign(edgeFrom, edgeTo, sample_);
        if (value < 0) return false;
        if (value == 0) {
            ivec2 d = edgeTo - edgeFrom;
            if (!(d.y < 0 || (d.y == 0 && d.x > 0))) return false;
        }
    }
    return true;
}
bool planeCoefficients(vec2 a, vec2 b, vec2 c, vec3 values, out vec3 plane) {
    precise float dx01 = a.x - b.x;
    precise float dy01 = a.y - b.y;
    precise float dx20 = c.x - a.x;
    precise float dy20 = c.y - a.y;
    precise float area = keep(dx01 * dy20) - keep(dy01 * dx20);
    plane = vec3(0.0);
    if (area == 0.0 || isinf(area) || isnan(area)) return false;
    float inverseArea = nativeDivide(1.0, area);
    inverseArea = keep(inverseArea);
    precise float dx01i = keep(dx01 * inverseArea);
    precise float dy01i = keep(dy01 * inverseArea);
    precise float dx20i = keep(dx20 * inverseArea);
    precise float dy20i = keep(dy20 * inverseArea);
    precise float delta01 = keep(values.x - values.y);
    precise float delta20 = keep(values.z - values.x);
    precise float dx = keep(keep(delta01 * dy20i) - keep(delta20 * dy01i));
    precise float dy = keep(keep(delta20 * dx01i) - keep(delta01 * dx20i));
    precise float originX = keep(a.x - 0.5);
    precise float originY = keep(a.y - 0.5);
    precise float originTerm = keep(keep(dx * originX) + keep(dy * originY));
    precise float intercept = values.x - originTerm;
    plane = vec3(intercept, dx, dy);
    return true;
}
struct Planes { vec3 p[3]; };
bool vec3Planes(vec2 w0, vec2 w1, vec2 w2, vec3 v0, vec3 v1, vec3 v2, out Planes planes) {
    bool ok = planeCoefficients(w0, w1, w2, vec3(v0.x, v1.x, v2.x), planes.p[0]);
    ok = ok && planeCoefficients(w0, w1, w2, vec3(v0.y, v1.y, v2.y), planes.p[1]);
    ok = ok && planeCoefficients(w0, w1, w2, vec3(v0.z, v1.z, v2.z), planes.p[2]);
    return ok;
}
float evaluatePlane(vec3 plane, float x, float y) {
    precise float xValue = fma(plane.y, x, plane.x);
    precise float result = fma(plane.z, y, xValue);
    return result;
}
vec3 evaluatePlanes(Planes planes, int x, int y) {
    return vec3(evaluatePlane(planes.p[0], float(x), float(y)), evaluatePlane(planes.p[1], float(x), float(y)),
                evaluatePlane(planes.p[2], float(x), float(y)));
}
struct Corner { vec2 uv; vec3 position; vec3 normal; };
Corner corner(Instance instance, uint vertex) {
    uint base = (instance.mesh.x + vertex) * 8u;
    vec3 position = vec3(vertexData[base], vertexData[base + 1u], vertexData[base + 2u]);
    vec3 normal = vec3(vertexData[base + 3u], vertexData[base + 4u], vertexData[base + 5u]);
    vec2 uv = vec2(vertexData[base + 6u], vertexData[base + 7u]);
    Corner c;
    c.uv = rasterPosition(uv, instance.mapping, (instance.info.z & 1u) != 0u);
    c.position = shaderTransform(instance, position, true);
    c.normal = shaderTransform(instance, normal, false);
    return c;
}
int winding(vec2 a, vec2 b, vec2 c) {
    precise float ex = a.x - c.x;
    precise float ey = a.y - c.y;
    precise float fx = b.x - c.x;
    precise float fy = b.y - c.y;
    precise float determinant = keep(ex * fy) - keep(ey * fx);
    return determinant < 0.0 ? -1 : determinant > 0.0 ? 1 : 0;
}
// lp_setup's rectangle path for a triangle pair; true with the three plane
// vertices (indices into the pair) when the pair forms an axis-aligned
// rectangle with coplanar values.
bool rectangleVertices(Corner pair[6], out uvec3 selected) {
    selected = uvec3(0u);
    int firstWinding = winding(pair[0].uv, pair[1].uv, pair[2].uv);
    int secondWinding = winding(pair[3].uv, pair[4].uv, pair[5].uv);
    if (firstWinding == 0 || firstWinding != secondWinding) return false;
    uint v[6] = uint[6](0u, 1u, 2u, 3u, 4u, 5u);
    if (firstWinding > 0) {
        v[1] = 2u; v[2] = 1u; v[4] = 5u; v[5] = 4u;
    }
#define SAME(l, r) (pair[l].uv == pair[r].uv)
    uvec4 rect;
    if (SAME(v[0], v[3])) {
        if (SAME(v[2], v[4])) rect = uvec4(v[5], v[0], v[1], v[2]);
        else if (SAME(v[1], v[5])) rect = uvec4(v[4], v[1], v[2], v[0]);
        else return false;
    } else if (SAME(v[0], v[5])) {
        if (SAME(v[2], v[3])) rect = uvec4(v[4], v[0], v[1], v[2]);
        else if (SAME(v[1], v[4])) rect = uvec4(v[3], v[1], v[2], v[0]);
        else return false;
    } else if (SAME(v[0], v[4])) {
        if (SAME(v[2], v[5])) rect = uvec4(v[3], v[0], v[1], v[2]);
        else if (SAME(v[1], v[3])) rect = uvec4(v[5], v[1], v[2], v[0]);
        else return false;
    } else if (SAME(v[2], v[3]) && SAME(v[1], v[4])) {
        rect = uvec4(v[5], v[2], v[0], v[1]);
    } else if (SAME(v[2], v[5]) && SAME(v[1], v[3])) {
        rect = uvec4(v[4], v[2], v[0], v[1]);
    } else if (SAME(v[2], v[4]) && SAME(v[1], v[5])) {
        rect = uvec4(v[3], v[2], v[0], v[1]);
    } else {
        return false;
    }
#undef SAME
    if (pair[rect.x].uv.y == pair[rect.y].uv.y) rect = rect.yzwx;
    if (pair[rect.x].uv.x != pair[rect.y].uv.x || pair[rect.z].uv.x != pair[rect.w].uv.x ||
        pair[rect.x].uv.y != pair[rect.w].uv.y || pair[rect.y].uv.y != pair[rect.z].uv.y) {
        return false;
    }
    for (int set = 0; set < 2; ++set) {
        for (int component = 0; component < 3; ++component) {
            float a = set == 0 ? pair[rect.x].position[component] : pair[rect.x].normal[component];
            float b = set == 0 ? pair[rect.y].position[component] : pair[rect.y].normal[component];
            float c = set == 0 ? pair[rect.z].position[component] : pair[rect.z].normal[component];
            float d = set == 0 ? pair[rect.w].position[component] : pair[rect.w].normal[component];
            precise float ad = a - d;
            precise float bc = b - c;
            precise float ab = a - b;
            precise float dc = d - c;
            if (ad != bc || ab != dc) return false;
        }
    }
    selected = uvec3(rect.x, rect.z, rect.y);
    return true;
}
uint findInstance(uint item) {
    uint low = 0u, high = instanceCount;
    while (high - low > 1u) {
        uint middle = (low + high) / 2u;
        if (instances[middle].info.w <= item) low = middle;
        else high = middle;
    }
    return low;
}
float lengthSquared(vec3 v) {
    precise float result = keep(keep(v.x * v.x) + keep(v.y * v.y)) + keep(v.z * v.z);
    return result;
}
void main() {
    uint item = gl_GlobalInvocationID.x + gl_GlobalInvocationID.y * gl_NumWorkGroups.x * 64u;
#if PHASE == 1 || PHASE == 3
    // One invocation per block of 256 texels.
    uint texelCount = atlasSize * atlasSize;
    uint first = item * 256u;
    if (first >= texelCount) return;
    uint blocks = (texelCount + 255u) / 256u;
#if PHASE == 1
    uint count = 0u, overlaps = 0u;
    for (uint texel = first; texel < min(first + 256u, texelCount); ++texel) {
        if (winners[texel] == 0u) continue;
        ++count;
#if RGB
        overlaps += slots[texel] - 1u;
#endif
    }
    counters[2u + item] = count;
    counters[2u + blocks + item] = overlaps;
#else
    uint base = counters[2u + item];
    uint overlapBase = counters[2u + blocks + item];
    for (uint texel = first; texel < min(first + 256u, texelCount); ++texel) {
        if (winners[texel] != 0u) {
#if RGB
            overlapBase += slots[texel] - 1u;
            cursors[base] = overlapBase - (slots[texel] - 1u);
#endif
            slots[texel] = ++base;
            references[base - 1u] = uvec2(base - 1u, 0u);
            atlas[texel] = 0xff000000u;
        } else {
            slots[texel] = 0u;
        }
    }
#endif
#elif PHASE == 2
    // Exclusive scan of the block counts; counters[0] = covered texels.
    if (item != 0u) return;
    uint blocks = (atlasSize * atlasSize + 255u) / 256u;
    for (uint list = 0u; list < 2u; ++list) {
        uint sum = 0u;
        for (uint block = 0u; block < blocks; ++block) {
            uint count = counters[2u + list * blocks + block];
            counters[2u + list * blocks + block] = sum;
            sum += count;
        }
        counters[list] = sum;
    }
#elif PHASE == 5
    // Insertion sort of one receiver's overlap range by ordinal.
    if (item >= receiverCount) return;
    uint begin = item == 0u ? 0u : cursors[item - 1u];
    uint end = cursors[item];
    for (uint i = begin + 1u; i < end; ++i) {
        uvec4 entry[5];
        for (uint k = 0u; k < 5u; ++k) entry[k] = overlapData[i * 5u + k];
        uint j = i;
        while (j > begin && overlapData[(j - 1u) * 5u].y > entry[0].y) {
            for (uint k = 0u; k < 5u; ++k) overlapData[j * 5u + k] = overlapData[(j - 1u) * 5u + k];
            --j;
        }
        for (uint k = 0u; k < 5u; ++k) overlapData[j * 5u + k] = entry[k];
    }
#else
    if (item >= workItems) return;
    Instance instance = instances[findInstance(item)];
    uint triangle = item - instance.info.w;
    uvec4 mesh = instance.mesh;
    uvec3 index = uvec3(indexData[mesh.y + triangle * 3u], indexData[mesh.y + triangle * 3u + 1u],
                        indexData[mesh.y + triangle * 3u + 2u]);
    if (any(greaterThanEqual(index, uvec3(mesh.z)))) return;
    Corner c0 = corner(instance, index.x);
    Corner c1 = corner(instance, index.y);
    Corner c2 = corner(instance, index.z);
    precise float denominator = keep(keep(c1.uv.y - c2.uv.y) * keep(c0.uv.x - c2.uv.x)) +
            keep(keep(c2.uv.x - c1.uv.x) * keep(c0.uv.y - c2.uv.y));
    if (abs(denominator) < 1.0e-12) return;
    int minimumX = max(0, int(floor(min(min(c0.uv.x, c1.uv.x), c2.uv.x) - 0.5)));
    int maximumX = min(int(atlasSize) - 1, int(ceil(max(max(c0.uv.x, c1.uv.x), c2.uv.x) - 0.5)));
    int minimumY = max(0, int(floor(min(min(c0.uv.y, c1.uv.y), c2.uv.y) - 0.5)));
    int maximumY = min(int(atlasSize) - 1, int(ceil(max(max(c0.uv.y, c1.uv.y), c2.uv.y) - 0.5)));
    if (minimumX > maximumX || minimumY > maximumY) return;
    ivec2 f0 = fixedPoint(c0.uv), f1 = fixedPoint(c1.uv), f2 = fixedPoint(c2.uv);
    int areaSign = orientSign(f0, f1, f2);
    if (areaSign == 0) return;
    bool positive = areaSign > 0;
    uint ordinal = instance.info.x + triangle + 1u;
#if PHASE == 0
    for (int y = minimumY; y <= maximumY; ++y) {
        for (int x = minimumX; x <= maximumX; ++x) {
            if (!coversTexel(f0, f1, f2, positive, x, y)) continue;
            uint texel = uint(y) * atlasSize + uint(x);
            atomicMax(winners[texel], ordinal);
#if RGB
            atomicAdd(slots[texel], 1u);
#endif
        }
    }
#else
    Planes positionPlanes, normalPlanes;
    bool hasPositionPlanes = vec3Planes(c0.uv, c1.uv, c2.uv, c0.position, c1.position, c2.position, positionPlanes);
    bool hasNormalPlanes = vec3Planes(c0.uv, c1.uv, c2.uv, c0.normal, c1.normal, c2.normal, normalPlanes);
    // Rectangle pairs (even triangle count): the even triangle sets the
    // pair, which an odd triangle uses only when its even neighbour got
    // that far in the reference's loop.
    bool rectangle = false;
    Planes rectanglePositions, rectangleNormals;
    if ((mesh.w & 1u) == 0u) {
        uint even = triangle & ~1u;
        Corner pair[6];
        bool valid = true;
        for (uint k = 0u; k < 6u; ++k) {
            uint vertex = indexData[mesh.y + even * 3u + k];
            if (vertex >= mesh.z) { valid = false; break; }
            pair[k] = corner(instance, vertex);
        }
        if (valid && triangle != even) {
            precise float evenDenominator = keep(keep(pair[1].uv.y - pair[2].uv.y) * keep(pair[0].uv.x - pair[2].uv.x)) +
                    keep(keep(pair[2].uv.x - pair[1].uv.x) * keep(pair[0].uv.y - pair[2].uv.y));
            valid = !(abs(evenDenominator) < 1.0e-12);
        }
        uvec3 selected;
        if (valid && rectangleVertices(pair, selected)) {
            rectangle = vec3Planes(pair[selected.x].uv, pair[selected.y].uv, pair[selected.z].uv,
                                   pair[selected.x].position, pair[selected.y].position, pair[selected.z].position,
                                   rectanglePositions) &&
                    vec3Planes(pair[selected.x].uv, pair[selected.y].uv, pair[selected.z].uv,
                               pair[selected.x].normal, pair[selected.y].normal, pair[selected.z].normal,
                               rectangleNormals);
        }
    }
    vec3 faceNormal;
    {
        precise vec3 e1 = c1.position - c0.position;
        precise vec3 e2 = c2.position - c0.position;
        precise vec3 first = keep(e1.yzx * e2.zxy);
        precise vec3 second = keep(e1.zxy * e2.yzx);
        precise vec3 crossed = first - second;
        float length = nativeSqrt(lengthSquared(crossed));
        faceNormal = length > 1.0e-20
                ? vec3(nativeDivide(crossed.x, length), nativeDivide(crossed.y, length), nativeDivide(crossed.z, length))
                : vec3(0.0, 1.0, 0.0);
    }
    for (int y = minimumY; y <= maximumY; ++y) {
        precise float py = float(y) + 0.5;
        for (int x = minimumX; x <= maximumX; ++x) {
            if (!coversTexel(f0, f1, f2, positive, x, y)) continue;
            uint texel = uint(y) * atlasSize + uint(x);
            bool winner = winners[texel] == ordinal;
#if RGB == 0
            if (!winner) continue;
#endif
            precise float px = float(x) + 0.5;
            vec3 position, normal;
            if (!hasPositionPlanes || !hasNormalPlanes) {
                precise float n0 = keep(keep(c1.uv.y - c2.uv.y) * keep(px - c2.uv.x)) +
                        keep(keep(c2.uv.x - c1.uv.x) * keep(py - c2.uv.y));
                precise float n1 = keep(keep(c2.uv.y - c0.uv.y) * keep(px - c2.uv.x)) +
                        keep(keep(c0.uv.x - c2.uv.x) * keep(py - c2.uv.y));
                float w0 = nativeDivide(n0, denominator);
                float w1 = nativeDivide(n1, denominator);
                precise float w2 = keep(1.0 - w0) - w1;
                precise vec3 barycentricPosition = keep(keep(c0.position * w0) + keep(c1.position * w1)) +
                        keep(c2.position * w2);
                precise vec3 barycentricNormal = keep(keep(c0.normal * w0) + keep(c1.normal * w1)) +
                        keep(c2.normal * w2);
                position = hasPositionPlanes ? evaluatePlanes(positionPlanes, x, y) : barycentricPosition;
                normal = hasNormalPlanes ? evaluatePlanes(normalPlanes, x, y) : barycentricNormal;
            } else {
                position = evaluatePlanes(positionPlanes, x, y);
                normal = evaluatePlanes(normalPlanes, x, y);
            }
            normal = lengthSquared(normal) > 1.0e-12 ? normal : faceNormal;
            vec3 directPosition = position, directNormal = normal;
            if (rectangle) {
                directPosition = evaluatePlanes(rectanglePositions, x, y);
                vec3 n = evaluatePlanes(rectangleNormals, x, y);
                directNormal = lengthSquared(n) > 1.0e-12 ? n : faceNormal;
            }
            float ambient = (instance.info.z & 2u) != 0u ? 1.0 : 0.0;
            if (winner) {
                uint receiver = slots[texel] - 1u;
                receiverData[receiver * 4u] = vec4(position, uintBitsToFloat(texel));
                receiverData[receiver * 4u + 1u] = vec4(normal, 1.0);
                receiverData[receiver * 4u + 2u] = vec4(directPosition, uintBitsToFloat(instance.info.y));
                receiverData[receiver * 4u + 3u] = vec4(directNormal, ambient);
            } else {
                uint slot = atomicAdd(cursors[slots[texel] - 1u], 1u);
                overlapData[slot * 5u] = uvec4(texel, ordinal, instance.info.y, 0u);
                overlapData[slot * 5u + 1u] = floatBitsToUint(vec4(position, 0.0));
                overlapData[slot * 5u + 2u] = floatBitsToUint(vec4(normal, 0.0));
                overlapData[slot * 5u + 3u] = floatBitsToUint(vec4(directPosition, 0.0));
                overlapData[slot * 5u + 4u] = floatBitsToUint(vec4(directNormal, ambient));
            }
        }
    }
#endif
#endif
}
)glsl";

}  // namespace foreverviewer::lightmap_gpu
