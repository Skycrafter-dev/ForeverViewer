#pragma once

// GLSL of the GPU light-map bake (Vulkan). The arithmetic mirrors the CPU
// reference baker operation by operation: `precise` keeps every rounding,
// nativeDivide/nativeSqrt are correctly rounded, and the shadow raster
// derives its depth, colour depth and alpha from the clipped polygon's own
// planes rather than from the GPU's varying interpolation.

namespace foreverviewer::lightmap_gpu {

// Set 0 (push descriptors), shared by every bake pipeline.
//   0 draw records   1 global caster triangles   2 alpha bytes
//   3 alpha textures 4 alpha levels              5 shadow map (r32f)
//   6 receivers      7 receiver references       8 accumulation
//   9 atlas (rgba8 packed in uint)               10 pass record
//   11 auxiliary table (power curve / ambient cube)
inline constexpr const char *Arithmetic = R"glsl(
bool correctionRange(float value) {
    float magnitude = abs(value);
    return magnitude >= 2.3283064365386963e-10 && magnitude <= 4294967296.0;
}
// Correctly rounded a / b and sqrt(a) in single precision: refine to a
// faithful result, then pick between it and the neighbour on the other side
// of the exact value using residuals that FMA computes exactly. Division
// never lands exactly on a rounding midpoint; for the square root the
// midpoint test reduces to the sign of an exact multiple. Operands outside
// the safe exponent range are scaled by powers of two first (only quotients
// below the normal range can then differ, by double rounding).
// a - p * q exactly: one fused multiply-add where the driver is known to
// fuse (FUSED_FMA), else without one (drivers may split fma): the product's
// rounding error by Dekker's splitting, then a - p (exact when p is close
// to a) minus that error.
float residual(float a, float p, float q) {
#ifdef FUSED_FMA
    precise float fused = fma(-p, q, a);
    return fused;
#endif
    precise float product = p * q;
    precise float splitP = 4097.0 * p;
    precise float pHigh = splitP - (splitP - p);
    precise float pLow = p - pHigh;
    precise float splitQ = 4097.0 * q;
    precise float qHigh = splitQ - (splitQ - q);
    precise float qLow = q - qHigh;
    precise float error = ((pHigh * qHigh - product) + pHigh * qLow + pLow * qHigh) + pLow * qLow;
    precise float result = (a - product) - error;
    return result;
}
float divideInRange(float a, float b) {
    precise float q = a / b;
    precise float refined = q + residual(a, q, b) * (1.0 / b);
    float remaining = residual(a, refined, b);
    if (remaining == 0.0) return refined;
    bool up = (remaining > 0.0) == (b > 0.0);
    uint bits = floatBitsToUint(refined);
    float neighbor = uintBitsToFloat(((refined > 0.0) == up) ? bits + 1u : bits - 1u);
    float neighborRemaining = residual(a, neighbor, b);
    return abs(neighborRemaining) < abs(remaining) ? neighbor : refined;
}
float nativeDivide(float a, float b) {
    if (correctionRange(a) && correctionRange(b) && correctionRange(a / b)) return divideInRange(a, b);
    if (a == 0.0 || b == 0.0 || isinf(a) || isinf(b) || isnan(a) || isnan(b)) return a / b;
    int exponentA, exponentB;
    float mantissaA = frexp(a, exponentA);
    float mantissaB = frexp(b, exponentB);
    return ldexp(divideInRange(mantissaA, mantissaB), exponentA - exponentB);
}
float sqrtInRange(float a) {
    precise float q = sqrt(a);
    precise float refined = q + residual(a, q, q) * (0.5 / q);
    float remaining = residual(a, refined, refined);
    if (remaining == 0.0) return refined;
    uint bits = floatBitsToUint(refined);
    float neighbor = uintBitsToFloat(remaining > 0.0 ? bits + 1u : bits - 1u);
    // a - midpoint^2 = remaining - step * refined - step^2 / 4; step *
    // refined is exact (step is a power of two).
    precise float step = neighbor - refined;
    precise float above = remaining - step * refined;
    return (step > 0.0 ? above > 0.0 : above <= 0.0) ? neighbor : refined;
}
float nativeSqrt(float a) {
    if (correctionRange(a)) return sqrtInRange(a);
    if (!(a > 0.0) || isinf(a)) return sqrt(a);
    int exponent;
    float mantissa = frexp(a, exponent);
    if ((exponent & 1) != 0) {
        mantissa *= 2.0;
        exponent -= 1;
    }
    return ldexp(sqrtInRange(mantissa), exponent / 2);
}
)glsl";

inline constexpr const char *Common = R"glsl(
struct Draw {
    vec4 rows[5];
    vec4 colorYRow;
    uvec4 ref;      // x caster record
};
struct Caster {
    vec4 bias;      // x constant depth bias, y slope depth bias
    uvec4 info;     // x unused, y double sided, z alpha compare, w alpha texture
    vec4 alpha;     // x reference (0..255), y lod bias, z anisotropic, w maximum level
    ivec4 address;  // xy address modes
    vec4 sourceSize;
    uvec4 mesh;     // x first vertex, y first index, z vertex count, w triangle count
    vec4 basisX;    // instance transform (columns) and translation
    vec4 basisY;
    vec4 basisZ;
    vec4 translation;
    vec4 caster;    // x shadow depth offset, y local transform (rows act on mesh positions)
};
struct Pass {
    vec4 textureRows[3];
    vec4 receiverDepthRow;
    vec4 center;
    vec4 side;
    vec4 up;
    vec4 direction;
    vec4 pixelParameters;
    vec4 depth;           // near, range, inverse range
    vec4 pixelsPerWorld;
    vec4 lightPositionRadius;
    vec4 lightDirectionInner;
    vec4 lightColorOuter;
    vec4 sampleDirectionScale;
    vec4 directionalColor;
    uvec4 flags;          // x bits, y sample index, z reference count, w channel
    uvec4 sizes;          // x shadow size, y atlas size, z query mask
    ivec4 cubeFaces[6];
};
layout(std430, set = 0, binding = 0) readonly buffer DrawBuffer { Draw draws[]; };
layout(std430, set = 0, binding = 1) readonly buffer CasterBuffer { vec4 casterData[]; };
layout(std430, set = 0, binding = 2) readonly buffer AlphaBytes { uint alphaBytes[]; };
layout(std430, set = 0, binding = 3) readonly buffer AlphaTextures { uvec4 alphaTextures[]; };
layout(std430, set = 0, binding = 4) readonly buffer AlphaLevels { uvec4 alphaLevels[]; };
#ifdef INTERLOCK
layout(set = 0, binding = 5, r32f) coherent uniform image2D shadowMap;
#else
layout(set = 0, binding = 5, r32f) uniform image2D shadowMap;
#endif
layout(std430, set = 0, binding = 6) readonly buffer ReceiverBuffer { vec4 receiverData[]; };
layout(std430, set = 0, binding = 7) readonly buffer ReferenceBuffer { uvec2 references[]; };
layout(std430, set = 0, binding = 8) buffer AccumulationBuffer { uint accumulation[]; };
layout(std430, set = 0, binding = 9) buffer AtlasBuffer { uint atlas[]; };
layout(std430, set = 0, binding = 10) readonly buffer PassBuffer { Pass P; };
layout(std430, set = 0, binding = 11) readonly buffer AuxBuffer { uint aux[]; };
layout(std430, set = 0, binding = 12) readonly buffer VertexBuffer { float vertexData[]; };
layout(std430, set = 0, binding = 13) readonly buffer IndexBuffer { uint indexData[]; };
#ifdef INTERLOCK
layout(std430, set = 0, binding = 14) coherent buffer CounterBuffer { uint counterData[]; };
#else
layout(std430, set = 0, binding = 14) buffer CounterBuffer { uint counterData[]; };
#endif
layout(std430, set = 0, binding = 15) readonly buffer CasterBuffer2 { Caster casterRecords[]; };
#define FLAG_SPOT 1u
#define FLAG_SHADOWED 2u
#define FLAG_DIRECT 4u
#define FLAG_AMBIENT 8u
#define FLAG_DIRECTIONAL_MASK 16u
#define FLAG_ISOLATE_LOCAL 32u
#define FLAG_FILTER_CONTRIBUTORS 64u
#define FLAG_GENERATED 128u
bool flag(uint bit) { return (P.flags.x & bit) != 0u; }
#define shadowSize float(P.sizes.x)
#define globalCenter P.center.xyz
#define globalSide P.side.xyz
#define globalUp P.up.xyz
#define globalDirection P.direction.xyz
#define globalPixelParameters P.pixelParameters
#define globalDepth P.depth.xyz
#define globalPixelsPerWorld P.pixelsPerWorld.xy
float cpuDot(vec3 a, vec3 b) {
    precise vec3 products = a * b;
    precise float xy = products.x + products.y;
    precise float result = xy + products.z;
    return result;
}
vec3 cpuCross(vec3 a, vec3 b) {
    precise vec3 first = a.yzx * b.zxy;
    precise vec3 second = a.zxy * b.yzx;
    precise vec3 result = first - second;
    return result;
}
vec3 globalRayOrigin(vec2 pixel) {
    precise vec2 sampleUv = (pixel + 0.5) * nativeDivide(1.0, shadowSize);
    precise float x = nativeDivide(sampleUv.x - globalPixelParameters.y, globalPixelParameters.x);
    precise float y = nativeDivide(sampleUv.y - globalPixelParameters.y, globalPixelParameters.x);
    precise float lightX = x * globalPixelParameters.z;
    precise float lightY = y * globalPixelParameters.w;
    precise vec3 result = globalCenter + globalSide * lightX;
    result = result + globalUp * lightY;
    result = result + globalDirection * globalDepth.x;
    return result;
}
// A caster triangle as the reference builds it from its mesh: world corner
// a and edges (TransformPoint), uv corners, and the positions the shadow
// rows act on (mesh space for local transforms, world otherwise), each
// rebuilt as corner + edge like the reference's vertex stream.
struct CasterTriangle {
    vec3 a;
    vec3 edge1;
    vec3 edge2;
    vec2 uv[3];
    vec3 drawn[3];
    bool valid;
};
vec3 meshPosition(uint vertex) {
    uint base = vertex * 5u;
    return vec3(vertexData[base], vertexData[base + 1u], vertexData[base + 2u]);
}
vec2 meshUv(uint vertex) {
    uint base = vertex * 5u;
    return vec2(vertexData[base + 3u], vertexData[base + 4u]);
}
// Caster draws go out in runs, one draw per run whose first instance is the
// run's first draw record: a record's ref.y is its first vertex in the run,
// the first record's ref.z the run's end. The record a vertex belongs to is
// the last one starting at or before it (empty records start where the next
// one does).
uint shadowRunDraw(uint first, uint vertex) {
    uint low = first;
    uint high = draws[first].ref.z;
    while (high - low > 1u) {
        uint middle = (low + high) >> 1u;
        if (draws[middle].ref.y <= vertex) low = middle;
        else high = middle;
    }
    return low;
}
vec3 transformPoint(uint drawIndex, vec3 p) {
    precise vec3 result = casterRecords[draws[drawIndex].ref.x].translation.xyz + casterRecords[draws[drawIndex].ref.x].basisX.xyz * p.x;
    result = result + casterRecords[draws[drawIndex].ref.x].basisY.xyz * p.y;
    result = result + casterRecords[draws[drawIndex].ref.x].basisZ.xyz * p.z;
    return result;
}
CasterTriangle casterTriangle(uint drawIndex, uint triangle) {
    CasterTriangle t;
    t.valid = false;
    uvec4 mesh = casterRecords[draws[drawIndex].ref.x].mesh;
    if (triangle >= mesh.w) return t;
    uvec3 index = uvec3(indexData[mesh.y + triangle * 3u], indexData[mesh.y + triangle * 3u + 1u],
                        indexData[mesh.y + triangle * 3u + 2u]);
    if (any(greaterThanEqual(index, uvec3(mesh.z)))) return t;
    vec3 local0 = meshPosition(mesh.x + index.x);
    vec3 local1 = meshPosition(mesh.x + index.y);
    vec3 local2 = meshPosition(mesh.x + index.z);
    t.a = transformPoint(drawIndex, local0);
    precise vec3 b = transformPoint(drawIndex, local1);
    precise vec3 c = transformPoint(drawIndex, local2);
    t.edge1 = b - t.a;
    t.edge2 = c - t.a;
    vec3 normal = cpuCross(t.edge1, t.edge2);
    if (cpuDot(normal, normal) < 1.0e-16) return t;
    t.uv[0] = meshUv(mesh.x + index.x);
    t.uv[1] = meshUv(mesh.x + index.y);
    t.uv[2] = meshUv(mesh.x + index.z);
    if (casterRecords[draws[drawIndex].ref.x].caster.y != 0.0) {
        precise vec3 localEdge1 = local1 - local0;
        precise vec3 localEdge2 = local2 - local0;
        t.drawn[0] = local0;
        t.drawn[1] = local0 + localEdge1;
        t.drawn[2] = local0 + localEdge2;
    } else {
        t.drawn[0] = t.a;
        t.drawn[1] = t.a + t.edge1;
        t.drawn[2] = t.a + t.edge2;
    }
    t.valid = true;
    return t;
}
)glsl";

inline constexpr const char *ShadowVertex = R"glsl(
#ifndef EXPANDED_SHADOW
layout(location = 0) out vec2 vertexUv;
layout(location = 1) out float vertexDepth;
layout(location = 2) out vec2 colorWindow;
layout(location = 3) flat out uint vertexDraw;
invariant gl_Position;
#define SHADOW_VERTEX_MAIN main
#define SHADOW_POSITION gl_Position
#else
// Without geometry shaders (ShadowExpandedMain): this part computes one
// corner of the caster triangle for the geometry part below.
#define vertexUv shadowCornerUv
#define vertexDepth shadowCornerDepth
#define colorWindow shadowCornerWindow
#define vertexDraw shadowCornerDraw
vec2 vertexUv;
float vertexDepth;
vec2 colorWindow;
uint vertexDraw;
vec4 shadowCornerPosition;
uint shadowCornerRecord;
uint shadowCornerIndex;
invariant gl_Position;
#define SHADOW_VERTEX_MAIN shadowVertexMain
#define SHADOW_POSITION shadowCornerPosition
#endif
vec3 position;
float dp4(vec4 row) {
    precise vec4 product = vec4(position, 1.0) * row;
    precise float zw = product.z + product.w;
    precise float yzw = product.y + zw;
    precise float result = product.x + yzw;
    return result;
}
void SHADOW_VERTEX_MAIN() {
#ifndef EXPANDED_SHADOW
    uint drawIndex = shadowRunDraw(uint(gl_InstanceIndex), uint(gl_VertexIndex));
    uint vertexIndex = uint(gl_VertexIndex) - draws[drawIndex].ref.y;
#else
    uint drawIndex = shadowCornerRecord;
    uint vertexIndex = shadowCornerIndex;
#endif
    vertexDraw = drawIndex;
    uint triangle = vertexIndex / 3u;
    uint corner = vertexIndex - triangle * 3u;
    // Pulled from the mesh; the geometry shader drops invalid triangles.
    vec2 uv = vec2(0.0);
    position = vec3(0.0);
    uvec4 mesh = casterRecords[draws[drawIndex].ref.x].mesh;
    if (triangle < mesh.w && mesh.z > 0u) {
        uint first = min(indexData[mesh.y + triangle * 3u], mesh.z - 1u);
        uint vertex = min(indexData[mesh.y + triangle * 3u + corner], mesh.z - 1u);
        vec3 local0 = meshPosition(mesh.x + first);
        vec3 local = meshPosition(mesh.x + vertex);
        uv = meshUv(mesh.x + vertex);
        if (casterRecords[draws[drawIndex].ref.x].caster.y != 0.0) {
            precise vec3 edge = local - local0;
            position = corner == 0u ? local0 : local0 + edge;
        } else {
            vec3 a = transformPoint(drawIndex, local0);
            precise vec3 world = transformPoint(drawIndex, local);
            precise vec3 edge = world - a;
            position = corner == 0u ? a : a + edge;
        }
    }
    precise float x = dp4(draws[drawIndex].rows[0]);
    precise float y = dp4(draws[drawIndex].rows[1]);
    precise float z = dp4(draws[drawIndex].rows[2]);
    precise float w = dp4(draws[drawIndex].rows[3]);
    precise float fixup = w * nativeDivide(1.0, shadowSize - 2.0);
    precise float clipX = x + fixup;
    precise float clipY = -y + fixup;
    precise float clipZ = 2.0 * z - w;
    SHADOW_POSITION = vec4(clipX, clipY, clipZ, w);
    vertexDepth = dp4(draws[drawIndex].rows[4]);
    vertexUv = uv;
#ifdef ORTHOGRAPHIC_SHADOW
    precise vec4 product = vec4(position, 1.0) * draws[drawIndex].colorYRow;
    precise float zw = product.z + product.w;
    precise float yzw = product.y + zw;
    precise float colorY = product.x + yzw;
    precise vec2 colorClip = vec2(clipX, -colorY + fixup);
    colorWindow = fma(colorClip, vec2(shadowSize * 0.5 - 1.0), vec2(shadowSize * 0.5));
#else
    colorWindow = vec2(0.0);
#endif
}
)glsl";

// Ordered spot passes: one point per queried texel (MODE 7's list), which
// sets its stencil; casters shade only where it is set.
inline constexpr const char *MaskPointVertex = R"glsl(
void main() {
    uint size = P.sizes.x;
    uint words = (size * size + 31u) / 32u;
    uint bit = counterData[words + 12u + uint(gl_VertexIndex)];
    vec2 center = (vec2(bit % size, bit / size) + 0.5) / float(size);
    gl_Position = vec4(center * 2.0 - 1.0, 1.0, 1.0);
    gl_PointSize = 1.0;
}
)glsl";

// Orthographic (global) casters without a geometry shader: each vertex
// pulls its whole triangle and derives the per-triangle values the
// fragment shader needs. Every value but coverage comes from the caster
// triangle itself, not from the clipped polygon, so hardware clipping to
// the viewport plus the fragment shader's depth-range test stand in for
// the reference's polygon clipping.
inline constexpr const char *GlobalShadowVertex = R"glsl(
layout(location = 1) flat out vec4 colorPlaneBias;
layout(location = 5) flat out vec4 casterPositionDeterminant;
layout(location = 6) flat out vec4 casterEdge1Offset;
layout(location = 7) flat out vec4 casterEdge2Level;
layout(location = 8) flat out vec4 casterGradientUv;
#ifndef OPAQUE_SHADOW
layout(location = 9) flat out vec4 casterUvEdgesOut;
#endif
layout(location = 10) flat out uint fragmentDraw;
invariant gl_Position;
float dp4(vec3 position, vec4 row) {
    precise vec4 product = vec4(position, 1.0) * row;
    precise float zw = product.z + product.w;
    precise float yzw = product.y + zw;
    precise float result = product.x + yzw;
    return result;
}
vec3 planeFor(vec2 a, vec2 b, vec2 c, vec3 values) {
    precise vec2 d01 = a - b;
    precise vec2 d20 = c - a;
    precise float area = d01.x * d20.y - d01.y * d20.x;
    precise float inverseArea = nativeDivide(1.0, area);
    precise vec2 e01 = d01 * inverseArea;
    precise vec2 e20 = d20 * inverseArea;
    precise float delta01 = values.x - values.y;
    precise float delta20 = values.z - values.x;
    precise float dx = delta01 * e20.y - delta20 * e01.y;
    precise float dy = delta20 * e01.x - delta01 * e20.x;
    precise vec2 origin = a - 0.5;
    precise float term = dx * origin.x + dy * origin.y;
    precise float intercept = values.x - term;
    return vec3(intercept, dx, dy);
}
vec3 globalProjectedEdge(vec3 edge) {
    precise float x = cpuDot(edge, globalSide) * globalPixelsPerWorld.x;
    precise float y = cpuDot(edge, globalUp) * globalPixelsPerWorld.y;
    precise float z = cpuDot(edge, globalDirection) * globalDepth.z;
    return vec3(x, y, z);
}
vec2 globalDepthGradient(vec3 a, vec3 b) {
    precise float determinant = a.x * b.y - a.y * b.x;
    if (abs(determinant) < 1.0e-12) return vec2(0.0);
    precise float x = nativeDivide(a.z * b.y - a.y * b.z, determinant);
    precise float y = nativeDivide(a.x * b.z - a.z * b.x, determinant);
    return vec2(x, y);
}
#ifndef OPAQUE_SHADOW
float globalAlphaLevel(vec3 a, vec3 b, vec4 uvEdges, vec2 alphaSourceSize) {
    precise float determinant = a.x * b.y - a.y * b.x;
    if (!(abs(determinant) > 1.0e-12)) return 0.0;
    precise float inverse = nativeDivide(1.0, determinant);
    precise vec2 dx = (uvEdges.xy * b.y - a.y * uvEdges.zw) * inverse;
    precise vec2 dy = (a.x * uvEdges.zw - uvEdges.xy * b.x) * inverse;
    precise float x = dx.x * dx.x * alphaSourceSize.x * alphaSourceSize.x +
                      dx.y * dx.y * alphaSourceSize.y * alphaSourceSize.y;
    precise float y = dy.x * dy.x * alphaSourceSize.x * alphaSourceSize.x +
                      dy.y * dy.y * alphaSourceSize.y * alphaSourceSize.y;
    float rho = max(nativeSqrt(x), nativeSqrt(y));
    if (!(rho > 1.0)) return 0.0;
    uint bits = floatBitsToUint(rho);
    int exponent = int((bits >> 23u) & 255u) - 127;
    float mantissa = uintBitsToFloat((bits & 0x007fffffu) | 0x3f800000u);
    precise float squared = mantissa * mantissa;
    precise float fraction = squared < 2.0 ? 0.5 * (squared - 1.0) : 0.25 * squared;
    return max(0.0, float(exponent) + fraction);
}
#endif
void main() {
    uint drawIndex = shadowRunDraw(uint(gl_InstanceIndex), uint(gl_VertexIndex));
    uint vertexIndex = uint(gl_VertexIndex) - draws[drawIndex].ref.y;
    fragmentDraw = drawIndex;
    uint triangle = vertexIndex / 3u;
    uint corner = vertexIndex - triangle * 3u;
    CasterTriangle caster = casterTriangle(drawIndex, triangle);
    if (!caster.valid) {
        gl_Position = vec4(0.0, 0.0, 0.0, 1.0);  // all three corners agree: no area
        return;
    }
    vec4 a = vec4(caster.a, casterRecords[draws[drawIndex].ref.x].caster.x);
    vec4 e1 = vec4(caster.edge1, caster.uv[0].x);
    vec4 e2 = vec4(caster.edge2, caster.uv[0].y);
    precise float determinant = cpuDot(e1.xyz, cpuCross(globalDirection, e2.xyz));
    bool doubleSided = casterRecords[draws[drawIndex].ref.x].info.y != 0u;
    if (doubleSided ? abs(determinant) < 1.0e-9 : determinant <= 1.0e-9) {
        gl_Position = vec4(0.0, 0.0, 0.0, 1.0);  // all three corners agree: no area
        return;
    }
    vec4 rows0 = draws[drawIndex].rows[0];
    vec4 rows1 = draws[drawIndex].rows[1];
    vec4 rows2 = draws[drawIndex].rows[2];
    vec4 rows3 = draws[drawIndex].rows[3];
    vec4 rows4 = draws[drawIndex].rows[4];
    vec4 colorYRow = draws[drawIndex].colorYRow;
    vec4 clip[3];
    vec2 colorWindow[3];
    vec3 vertexDepth;
    // Every corner places itself; only the provoking (first) corner's flat
    // outputs reach the fragments, so only it builds the triangle's values.
    // Triangles wholly outside the viewport are culled by the hardware.
    for (uint k = 0u; k < 3u; ++k) {
        uint i = (corner + k) % 3u;
        vec3 position = caster.drawn[i];
        precise float x = dp4(position, rows0);
        precise float y = dp4(position, rows1);
        precise float z = dp4(position, rows2);
        precise float w = dp4(position, rows3);
        precise float fixup = w * nativeDivide(1.0, shadowSize - 2.0);
        precise float clipX = x + fixup;
        precise float clipY = -y + fixup;
        precise float clipZ = 2.0 * z - w;
        clip[i] = vec4(clipX, clipY, clipZ, w);
        if (k == 0u) {
#ifdef EARLY_DEPTH
            // The rasterized depth stays below the depth the fragment shader
            // writes (raster depth plus a bias of at least the constant
            // term): with depth_greater the hardware may reject occluded
            // fragments early, exactly as the late test would. Depth clamp
            // keeps the fragment shader's distance test the only clip.
            float early = z - 0.5 * max(casterRecords[draws[drawIndex].ref.x].bias.x, 0.0);
            gl_Position = vec4(clip[i].xy, early * clip[i].w, clip[i].w);
#else
            // Hardware never clips depth here: the fragment shader's
            // distance test is the depth range, and it writes the depth.
            gl_Position = vec4(clip[i].xy, 0.5 * clip[i].w, clip[i].w);
#endif
            if (corner != 0u) return;
        }
        vertexDepth[i] = dp4(position, rows4);
        precise float colorY = dp4(position, colorYRow);
        precise vec2 colorClip = vec2(clipX, -colorY + fixup);
        colorWindow[i] = fma(colorClip, vec2(shadowSize * 0.5 - 1.0), vec2(shadowSize * 0.5));
    }
    precise float inverseDeterminant = nativeDivide(1.0, determinant);
    vec3 projectedEdge1 = globalProjectedEdge(e1.xyz);
    vec3 projectedEdge2 = globalProjectedEdge(e2.xyz);
    vec2 depthGradient = globalDepthGradient(projectedEdge1, projectedEdge2);
    vec2 polygonBias = casterRecords[draws[drawIndex].ref.x].bias.xy;
    precise float bias = polygonBias.x + polygonBias.y * max(abs(depthGradient.x), abs(depthGradient.y));
    vec3 cp = planeFor(colorWindow[0], colorWindow[1], colorWindow[2], vertexDepth);
#ifndef OPAQUE_SHADOW
    precise vec2 uvEdge1 = caster.uv[1] - caster.uv[0];
    precise vec2 uvEdge2 = caster.uv[2] - caster.uv[0];
    vec4 uvEdges = vec4(uvEdge1, uvEdge2);
    float alphaLevel = globalAlphaLevel(projectedEdge1, projectedEdge2, uvEdges, casterRecords[draws[drawIndex].ref.x].sourceSize.xy);
    casterUvEdgesOut = uvEdges;
#else
    float alphaLevel = 0.0;
#endif
    colorPlaneBias = vec4(cp, bias);
    casterPositionDeterminant = vec4(a.xyz, inverseDeterminant);
    casterEdge1Offset = vec4(e1.xyz, a.w);
    casterEdge2Level = vec4(e2.xyz, alphaLevel);
    casterGradientUv = vec4(depthGradient, e1.w, e2.w);
}
)glsl";

// Outputs (flat): local: 0 inverse plane + raster bias, 1 colour plane,
// 2 u plane, 3 v plane, 4 raster plane; global: 1 colour plane + raster
// bias, 5 position + inverse determinant, 6 edge1 + depth offset, 7 edge2 +
// alpha level, 8 depth gradient + uv, 9 uv edges. 10 draw index.
inline constexpr const char *ShadowGeometry = R"glsl(
#ifndef EXPANDED_SHADOW
layout(triangles) in;
layout(triangle_strip, max_vertices = 21) out;
layout(location = 0) in vec2 vertexUv[];
layout(location = 1) in float vertexDepth[];
layout(location = 2) in vec2 colorWindow[];
layout(location = 3) flat in uint vertexDraw[];
#define SHADOW_IN_POSITION(i) gl_in[i].gl_Position
// Primitive ids count from the run's start; the caster's from its own.
#define SHADOW_PRIMITIVE_IN (gl_PrimitiveIDIn - int(draws[drawIndex].ref.y / 3u))
#define SHADOW_GEOMETRY_MAIN main
#define SHADOW_FIRST_FAN 1
#define SHADOW_FAN_END count
#else
// The triangle's three corners (ShadowExpandedMain fills them); one fan
// triangle (shadowFan) and one of its corners (shadowCorner) is emitted.
#undef vertexUv
#undef vertexDepth
#undef colorWindow
#undef vertexDraw
vec2 vertexUv[3];
float vertexDepth[3];
vec2 colorWindow[3];
uint vertexDraw[3];
vec4 shadowInPosition[3];
int shadowPrimitive;
int shadowFan;
int shadowCorner;
int shadowEmitted = 0;
#define SHADOW_IN_POSITION(i) shadowInPosition[i]
#define SHADOW_PRIMITIVE_IN shadowPrimitive
#define SHADOW_GEOMETRY_MAIN shadowGeometryMain
#define SHADOW_FIRST_FAN shadowFan
#define SHADOW_FAN_END min(count, shadowFan + 2)
#endif
#ifndef ORTHOGRAPHIC_SHADOW
layout(location = 0) flat out vec4 inversePlaneBias;
layout(location = 1) flat out vec4 colorPlaneOut;
#ifndef OPAQUE_SHADOW
layout(location = 2) flat out vec4 uPlaneOut;
layout(location = 3) flat out vec4 vPlaneOut;
#endif
layout(location = 4) flat out vec4 rasterPlaneOut;
#else
layout(location = 1) flat out vec4 colorPlaneBias;
layout(location = 5) flat out vec4 casterPositionDeterminant;
layout(location = 6) flat out vec4 casterEdge1Offset;
layout(location = 7) flat out vec4 casterEdge2Level;
layout(location = 8) flat out vec4 casterGradientUv;
#ifndef OPAQUE_SHADOW
layout(location = 9) flat out vec4 casterUvEdgesOut;
#endif
#endif
layout(location = 10) flat out uint fragmentDraw;
struct Point { vec4 p; vec3 value; };
float distanceToPlane(vec4 p, int plane) {
    if (plane == 0) return -p.x + p.w;
    if (plane == 1) return p.x + p.w;
    if (plane == 2) return -p.y + p.w;
    if (plane == 3) return p.y + p.w;
    if (plane == 4) return p.z + p.w;
    return -p.z + p.w;
}
Point interpolatePoint(Point a, Point b, float t) {
    precise vec4 p = a.p + t * (b.p - a.p);
    precise vec3 value = a.value + t * (b.value - a.value);
    return Point(p, value);
}
vec3 planeFor(vec2 a, vec2 b, vec2 c, vec3 values) {
    precise vec2 d01 = a - b;
    precise vec2 d20 = c - a;
    precise float area = d01.x * d20.y - d01.y * d20.x;
    precise float inverseArea = nativeDivide(1.0, area);
    precise vec2 e01 = d01 * inverseArea;
    precise vec2 e20 = d20 * inverseArea;
    precise float delta01 = values.x - values.y;
    precise float delta20 = values.z - values.x;
    precise float dx = delta01 * e20.y - delta20 * e01.y;
    precise float dy = delta20 * e01.x - delta01 * e20.x;
    precise vec2 origin = a - 0.5;
    precise float term = dx * origin.x + dy * origin.y;
    precise float intercept = values.x - term;
    return vec3(intercept, dx, dy);
}
struct PlaneBasis { vec2 e01; vec2 e20; vec2 origin; };
PlaneBasis preparePlane(vec2 a, vec2 b, vec2 c) {
    precise vec2 d01 = a - b;
    precise vec2 d20 = c - a;
    precise float area = d01.x * d20.y - d01.y * d20.x;
    precise float inverseArea = nativeDivide(1.0, area);
    precise vec2 e01 = d01 * inverseArea;
    precise vec2 e20 = d20 * inverseArea;
    precise vec2 origin = a - 0.5;
    return PlaneBasis(e01, e20, origin);
}
vec3 planeFromBasis(PlaneBasis basis, vec3 values) {
    precise float delta01 = values.x - values.y;
    precise float delta20 = values.z - values.x;
    precise float dx = delta01 * basis.e20.y - delta20 * basis.e01.y;
    precise float dy = delta20 * basis.e01.x - delta01 * basis.e20.x;
    precise float term = dx * basis.origin.x + dy * basis.origin.y;
    precise float intercept = values.x - term;
    return vec3(intercept, dx, dy);
}
vec2 windowFor(vec4 p) {
    precise float inverseW = nativeDivide(1.0, p.w);
    precise vec2 ndc = p.xy * inverseW;
    return fma(ndc, vec2(shadowSize * 0.5 - 1.0), vec2(shadowSize * 0.5));
}
float depthFor(vec4 p) {
    precise float z = p.z * nativeDivide(1.0, p.w);
    return fma(z, 0.5, 0.5);
}
vec2 polygonBias;
float depthOffset(vec2 a, vec2 b, vec2 c, vec3 depth) {
    precise vec2 d01 = a - b;
    precise vec2 d20 = c - a;
    precise float dz01 = depth.x - depth.y;
    precise float dz20 = depth.z - depth.x;
    precise float area = d01.x * d20.y - d01.y * d20.x;
    if (area == 0.0 || isinf(area) || isnan(area)) return polygonBias.x;
    precise float inverseArea = nativeDivide(1.0, area);
    precise float dx = abs((dz20 * d01.y - d20.y * dz01) * inverseArea);
    precise float dy = abs((d20.x * dz01 - dz20 * d01.x) * inverseArea);
    precise float slope = max(dx, dy) * polygonBias.y;
    precise float units = polygonBias.x * 16777216.0;
    precise float adjusted = units + (units > 0.0 ? 0.5 : (units < 0.0 ? -0.5 : 0.0));
    precise float constantOffset = nativeDivide(adjusted, 16777215.0);
    return constantOffset + slope;
}
#ifdef ORTHOGRAPHIC_SHADOW
vec3 globalProjectedEdge(vec3 edge) {
    precise float x = cpuDot(edge, globalSide) * globalPixelsPerWorld.x;
    precise float y = cpuDot(edge, globalUp) * globalPixelsPerWorld.y;
    precise float z = cpuDot(edge, globalDirection) * globalDepth.z;
    return vec3(x, y, z);
}
vec2 globalDepthGradient(vec3 a, vec3 b) {
    precise float determinant = a.x * b.y - a.y * b.x;
    if (abs(determinant) < 1.0e-12) return vec2(0.0);
    precise float x = nativeDivide(a.z * b.y - a.y * b.z, determinant);
    precise float y = nativeDivide(a.x * b.z - a.z * b.x, determinant);
    return vec2(x, y);
}
#ifndef OPAQUE_SHADOW
float globalAlphaLevel(vec3 a, vec3 b, vec4 uvEdges, vec2 alphaSourceSize) {
    precise float determinant = a.x * b.y - a.y * b.x;
    if (!(abs(determinant) > 1.0e-12)) return 0.0;
    precise float inverse = nativeDivide(1.0, determinant);
    precise vec2 dx = (uvEdges.xy * b.y - a.y * uvEdges.zw) * inverse;
    precise vec2 dy = (a.x * uvEdges.zw - uvEdges.xy * b.x) * inverse;
    precise float x = dx.x * dx.x * alphaSourceSize.x * alphaSourceSize.x +
                      dx.y * dx.y * alphaSourceSize.y * alphaSourceSize.y;
    precise float y = dy.x * dy.x * alphaSourceSize.x * alphaSourceSize.x +
                      dy.y * dy.y * alphaSourceSize.y * alphaSourceSize.y;
    float rho = max(nativeSqrt(x), nativeSqrt(y));
    if (!(rho > 1.0)) return 0.0;
    uint bits = floatBitsToUint(rho);
    int exponent = int((bits >> 23u) & 255u) - 127;
    float mantissa = uintBitsToFloat((bits & 0x007fffffu) | 0x3f800000u);
    precise float squared = mantissa * mantissa;
    precise float fraction = squared < 2.0 ? 0.5 * (squared - 1.0) : 0.25 * squared;
    return max(0.0, float(exponent) + fraction);
}
#endif
#endif
void emitVertex(vec4 p) {
    // The clip polygon is already inside GL's -w..w depth range; Vulkan
    // clips depth to 0..w, and the fragment shader writes its own depth.
#ifndef EXPANDED_SHADOW
    gl_Position = vec4(p.xy, (p.z + p.w) * 0.5, p.w);
    EmitVertex();
#else
    if (shadowEmitted++ == shadowCorner) gl_Position = vec4(p.xy, (p.z + p.w) * 0.5, p.w);
#endif
}
void SHADOW_GEOMETRY_MAIN() {
    uint drawIndex = vertexDraw[0];
    polygonBias = casterRecords[draws[drawIndex].ref.x].bias.xy;
    Point polygon[9];
    Point clipped[9];
    int count = 3;
    for (int i = 0; i < 3; ++i) {
#if defined(OPAQUE_SHADOW) || defined(ORTHOGRAPHIC_SHADOW)
        polygon[i] = Point(SHADOW_IN_POSITION(i), vec3(0.0, 0.0, vertexDepth[i]));
#else
        polygon[i] = Point(SHADOW_IN_POSITION(i), vec3(vertexUv[i], vertexDepth[i]));
#endif
    }
    bool requiresClipping = false;
    for (int plane = 0; plane < 6; ++plane) {
        bool outside = true;
        for (int i = 0; i < 3; ++i) {
            bool rejected = distanceToPlane(polygon[i].p, plane) < 0.0;
            outside = outside && rejected;
            requiresClipping = requiresClipping || rejected;
        }
        if (outside) return;
    }
    // After the cheap frustum test, which rejects most triangles: whether
    // the reference builds this triangle at all.
    if (!casterTriangle(drawIndex, uint(SHADOW_PRIMITIVE_IN)).valid) return;
    for (int plane = 0; requiresClipping && plane < 6; ++plane) {
        if (count < 3) return;
        int nextCount = 0;
        Point previous = polygon[0];
        float previousDistance = distanceToPlane(previous.p, plane);
        for (int i = 1; i <= count; ++i) {
            Point current = polygon[i % count];
            float currentDistance = distanceToPlane(current.p, plane);
            if (previousDistance >= 0.0) clipped[nextCount++] = previous;
            if ((previousDistance >= 0.0) != (currentDistance >= 0.0)) {
                precise float denominator = currentDistance - previousDistance;
                if ((currentDistance < 0.0 && -currentDistance < previousDistance) ||
                    (currentDistance >= 0.0 && !(-previousDistance < currentDistance))) {
                    float t = nativeDivide(currentDistance, denominator);
                    clipped[nextCount++] = interpolatePoint(current, previous, t);
                } else {
                    float t = nativeDivide(-previousDistance, denominator);
                    clipped[nextCount++] = interpolatePoint(previous, current, t);
                }
            }
            previous = current;
            previousDistance = currentDistance;
        }
        count = nextCount;
        for (int i = 0; i < count; ++i) polygon[i] = clipped[i];
    }
    if (count < 3) return;
#ifdef ORTHOGRAPHIC_SHADOW
    int base = int((casterRecords[draws[drawIndex].ref.x].info.x + uint(SHADOW_PRIMITIVE_IN)) * 4u);
    vec4 a = casterData[base];
    vec4 e1 = casterData[base + 1];
    vec4 e2 = casterData[base + 2];
    precise float determinant = cpuDot(e1.xyz, cpuCross(globalDirection, e2.xyz));
    bool doubleSided = casterRecords[draws[drawIndex].ref.x].info.y != 0u;
    if (doubleSided ? abs(determinant) < 1.0e-9 : determinant <= 1.0e-9) return;
    precise float inverseDeterminant = nativeDivide(1.0, determinant);
    vec3 projectedEdge1 = globalProjectedEdge(e1.xyz);
    vec3 projectedEdge2 = globalProjectedEdge(e2.xyz);
    vec2 depthGradient = globalDepthGradient(projectedEdge1, projectedEdge2);
    precise float bias = polygonBias.x + polygonBias.y * max(abs(depthGradient.x), abs(depthGradient.y));
    vec3 globalColorPlane = planeFor(colorWindow[0], colorWindow[1], colorWindow[2],
                                    vec3(vertexDepth[0], vertexDepth[1], vertexDepth[2]));
#ifndef OPAQUE_SHADOW
    vec4 uvEdges = casterData[base + 3];
    float alphaLevel = globalAlphaLevel(projectedEdge1, projectedEdge2, uvEdges,
                                        casterRecords[draws[drawIndex].ref.x].sourceSize.xy);
#else
    float alphaLevel = 0.0;
#endif
#else
    float bias = depthOffset(windowFor(SHADOW_IN_POSITION(0)), windowFor(SHADOW_IN_POSITION(1)),
            windowFor(SHADOW_IN_POSITION(2)), vec3(depthFor(SHADOW_IN_POSITION(0)),
            depthFor(SHADOW_IN_POSITION(1)), depthFor(SHADOW_IN_POSITION(2))));
#endif
    for (int fan = SHADOW_FIRST_FAN; fan + 1 < SHADOW_FAN_END; ++fan) {
        Point points[3] = Point[3](polygon[0], polygon[fan], polygon[fan + 1]);
#ifdef ORTHOGRAPHIC_SHADOW
        vec3 cp = globalColorPlane;
#else
        vec2 window[3];
        precise vec3 inverseW;
        precise vec3 colors;
#ifndef OPAQUE_SHADOW
        precise vec3 us;
        precise vec3 vs;
#endif
        precise vec3 rasterDepth;
        for (int i = 0; i < 3; ++i) {
            inverseW[i] = nativeDivide(1.0, points[i].p.w);
            precise vec2 ndc = points[i].p.xy * inverseW[i];
            window[i] = fma(ndc, vec2(shadowSize * 0.5 - 1.0), vec2(shadowSize * 0.5));
            colors[i] = points[i].value.z * inverseW[i];
#ifndef OPAQUE_SHADOW
            us[i] = points[i].value.x * inverseW[i];
            vs[i] = points[i].value.y * inverseW[i];
#endif
            rasterDepth[i] = depthFor(points[i].p);
        }
        PlaneBasis basis = preparePlane(window[0], window[1], window[2]);
        vec3 ip = planeFromBasis(basis, inverseW);
        vec3 cp = planeFromBasis(basis, colors);
#ifndef OPAQUE_SHADOW
        vec3 up = planeFromBasis(basis, us);
        vec3 vp = planeFromBasis(basis, vs);
#endif
        vec3 rp = planeFromBasis(basis, rasterDepth);
#endif
        for (int i = 0; i < 3; ++i) {
            // Every output is flat: only the provoking (first) vertex's
            // values reach the fragments.
            if (i == 0) {
#ifndef ORTHOGRAPHIC_SHADOW
            inversePlaneBias = vec4(ip, bias);
            colorPlaneOut = vec4(cp, 0.0);
#ifndef OPAQUE_SHADOW
            uPlaneOut = vec4(up, 0.0);
            vPlaneOut = vec4(vp, 0.0);
#endif
            rasterPlaneOut = vec4(rp, 0.0);
#else
            colorPlaneBias = vec4(cp, bias);
            casterPositionDeterminant = vec4(a.xyz, inverseDeterminant);
            casterEdge1Offset = vec4(e1.xyz, a.w);
            casterEdge2Level = vec4(e2.xyz, alphaLevel);
            casterGradientUv = vec4(depthGradient, e1.w, e2.w);
#ifndef OPAQUE_SHADOW
            casterUvEdgesOut = uvEdges;
#endif
#endif
            fragmentDraw = drawIndex;
            }
            emitVertex(points[i].p);
        }
#ifndef EXPANDED_SHADOW
        EndPrimitive();
#endif
    }
}
)glsl";

// The spot shadow passes without geometry shaders: ShadowVertex and
// ShadowGeometry (built with EXPANDED_SHADOW) in one vertex shader. A caster
// triangle draws 21 vertices, its seven possible fan triangles: each vertex
// clips the whole triangle again and keeps its own fan corner; the fan
// triangles the clip did not make collapse outside the view.
inline constexpr const char *ShadowExpandedMain = R"glsl(
void main() {
    uint drawIndex = shadowRunDraw(uint(gl_InstanceIndex), uint(gl_VertexIndex));
    uint vertexIndex = uint(gl_VertexIndex) - draws[drawIndex].ref.y;
    uint triangle = vertexIndex / 21u;
    uint slot = vertexIndex - triangle * 21u;
    shadowFan = int(slot / 3u) + 1;
    shadowCorner = int(slot - (slot / 3u) * 3u);
    for (int i = 0; i < 3; ++i) {
        shadowCornerRecord = drawIndex;
        shadowCornerIndex = triangle * 3u + uint(i);
        shadowVertexMain();
        shadowInPosition[i] = shadowCornerPosition;
        vertexUv[i] = shadowCornerUv;
        vertexDepth[i] = shadowCornerDepth;
        colorWindow[i] = shadowCornerWindow;
        vertexDraw[i] = shadowCornerDraw;
    }
    shadowPrimitive = int(triangle);
    gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
    shadowGeometryMain();
}
)glsl";

inline constexpr const char *ShadowFragment = R"glsl(
#ifndef ORTHOGRAPHIC_SHADOW
layout(location = 0) flat in vec4 inversePlaneBias;
layout(location = 1) flat in vec4 colorPlaneIn;
#ifndef OPAQUE_SHADOW
layout(location = 2) flat in vec4 uPlaneIn;
layout(location = 3) flat in vec4 vPlaneIn;
#endif
layout(location = 4) flat in vec4 rasterPlaneIn;
#define inversePlane inversePlaneBias.xyz
#define rasterBias inversePlaneBias.w
#define colorPlane colorPlaneIn.xyz
#define uPlane uPlaneIn.xyz
#define vPlane vPlaneIn.xyz
#define rasterPlane rasterPlaneIn.xyz
#else
layout(location = 1) flat in vec4 colorPlaneBias;
layout(location = 5) flat in vec4 casterPositionDeterminant;
layout(location = 6) flat in vec4 casterEdge1Offset;
layout(location = 7) flat in vec4 casterEdge2Level;
layout(location = 8) flat in vec4 casterGradientUv;
#ifndef OPAQUE_SHADOW
layout(location = 9) flat in vec4 casterUvEdgesIn;
#endif
#define colorPlane colorPlaneBias.xyz
#define rasterBias colorPlaneBias.w
#define casterPosition casterPositionDeterminant.xyz
#define casterInverseDeterminant casterPositionDeterminant.w
#define casterEdge1 casterEdge1Offset.xyz
#define casterDepthOffset casterEdge1Offset.w
#define casterEdge2 casterEdge2Level.xyz
#define casterAlphaLevel casterEdge2Level.w
#define casterDepthGradient casterGradientUv.xy
#define casterUv casterGradientUv.zw
#define casterUvEdges casterUvEdgesIn
#endif
layout(location = 10) flat in uint fragmentDraw;
#ifdef INTERLOCK
// Ordered spot passes: the stencil (queried texels) is tested before
// shading, and the depth test and colour write run here in primitive
// order: the D24 units in counterData after the point list, the colour in
// the shadow map.
layout(early_fragment_tests) in;
layout(pixel_interlock_ordered) in;
#else
layout(location = 0) out float depth;
#endif
#ifdef EARLY_DEPTH
layout(depth_greater) out float gl_FragDepth;
#endif
#ifndef OPAQUE_SHADOW
#define alphaCompare int(casterRecords[draws[fragmentDraw].ref.x].info.z)
#define alphaReference casterRecords[draws[fragmentDraw].ref.x].alpha.x
#define alphaLodBias casterRecords[draws[fragmentDraw].ref.x].alpha.y
#define alphaAnisotropic (casterRecords[draws[fragmentDraw].ref.x].alpha.z != 0.0)
#define alphaMaximumLevel int(casterRecords[draws[fragmentDraw].ref.x].alpha.w)
#define alphaAddress casterRecords[draws[fragmentDraw].ref.x].address.xy
#define alphaSourceSize casterRecords[draws[fragmentDraw].ref.x].sourceSize.xy
bool passes(float a) {
    if (alphaCompare == 0) return a < alphaReference;
    if (alphaCompare == 1) return a == alphaReference;
    if (alphaCompare == 2) return a <= alphaReference;
    if (alphaCompare == 3) return a > alphaReference;
    if (alphaCompare == 4) return a != alphaReference;
    if (alphaCompare == 5) return a >= alphaReference;
    return true;
}
#endif
float evaluate(vec3 plane, vec2 pixel) {
    return fma(plane.z, pixel.y, fma(plane.y, pixel.x, plane.x));
}
float depthAt(vec2 pixel) {
#ifdef ORTHOGRAPHIC_SHADOW
    return evaluate(colorPlane, pixel);
#else
    precise float w = nativeDivide(1.0, evaluate(inversePlane, pixel));
    precise float result = evaluate(colorPlane, pixel) * w;
    return result;
#endif
}
#ifdef ORTHOGRAPHIC_SHADOW
float distanceAt(vec2 pixel) {
    precise vec3 relative = globalRayOrigin(pixel) - casterPosition;
    precise vec3 q = cpuCross(relative, casterEdge1);
    precise float result = cpuDot(casterEdge2, q) * casterInverseDeterminant + casterDepthOffset;
    return result;
}
#endif
#ifndef OPAQUE_SHADOW
vec2 uvAt(vec2 pixel) {
#ifdef ORTHOGRAPHIC_SHADOW
    precise vec3 relative = globalRayOrigin(pixel) - casterPosition;
    precise float u = cpuDot(relative, cpuCross(globalDirection, casterEdge2)) * casterInverseDeterminant;
    precise float v = cpuDot(globalDirection, cpuCross(relative, casterEdge1)) * casterInverseDeterminant;
    precise vec2 result = casterUv + casterUvEdges.xy * u;
    result = result + casterUvEdges.zw * v;
    return result;
#else
    precise float w = nativeDivide(1.0, evaluate(inversePlane, pixel));
    precise vec2 result = vec2(evaluate(uPlane, pixel), evaluate(vPlane, pixel)) * w;
    return result;
#endif
}
float hardwareLod(float rho) {
    if (!(rho > 1.0)) return 0.0;
    uint bits = floatBitsToUint(rho);
    int exponent = int((bits >> 23u) & 255u) - 127;
    float mantissa = uintBitsToFloat((bits & 0x007fffffu) | 0x3f800000u);
    precise float squared = mantissa * mantissa;
    precise float fraction = squared < 2.0 ? 0.5 * (squared - 1.0) : 0.25 * squared;
    return max(0.0, float(exponent) + fraction);
}
ivec2 levelSize(int level) {
    uvec4 texture = alphaTextures[casterRecords[draws[fragmentDraw].ref.x].info.w];
    return ivec2(alphaLevels[texture.x + uint(level)].yz);
}
int addressTexel(int coordinate, int size, int mode) {
    if (mode == 2) return clamp(coordinate, 0, size - 1);
    if (mode == 3) return coordinate >= 0 && coordinate < size ? coordinate : -1;
    int period = mode == 1 ? size * 2 : size;
    int addressed = coordinate % period;
    if (addressed < 0) addressed += period;
    return mode == 1 && addressed >= size ? period - 1 - addressed : addressed;
}
uint alphaTexel(ivec2 coordinate, int level) {
    uvec4 texture = alphaTextures[casterRecords[draws[fragmentDraw].ref.x].info.w];
    uvec4 entry = alphaLevels[texture.x + uint(level)];
    ivec2 size = ivec2(entry.yz);
    ivec2 addressed = ivec2(addressTexel(coordinate.x, size.x, alphaAddress.x),
                            addressTexel(coordinate.y, size.y, alphaAddress.y));
    if (any(lessThan(addressed, ivec2(0)))) return 0u;
    // Rows are stored as the GL texture the reference read (source rows
    // reversed at upload), so texel row y is stored row y.
    uint index = entry.x + uint(addressed.y) * uint(size.x) + uint(addressed.x);
    return (alphaBytes[index >> 2u] >> ((index & 3u) * 8u)) & 255u;
}
uint lerpByte(uint a, uint b, uint weight) {
    uint product = (weight * ((b - a) & 65535u)) & 65535u;
    product = (product + 127u + ((product & 256u) >> 8u)) & 65535u;
    return (a + (product >> 8u)) & 255u;
}
uint alphaLevel(vec2 uv, int level) {
    ivec2 size = levelSize(level);
    precise vec2 scaled = uv * vec2(size * 256);
    ivec2 fixedCoordinate = ivec2(roundEven(scaled)) - 128;
    ivec2 base = fixedCoordinate >> 8;
    uvec2 weight = uvec2(fixedCoordinate & 255);
    uint top = lerpByte(alphaTexel(base, level), alphaTexel(base + ivec2(1, 0), level), weight.x);
    uint bottom = lerpByte(alphaTexel(base + ivec2(0, 1), level), alphaTexel(base + ivec2(1, 1), level), weight.x);
    return lerpByte(top, bottom, weight.y);
}
float alphaSample(vec2 uv, float mipLevel) {
    float lod = clamp(mipLevel, 0.0, float(alphaMaximumLevel));
    int lower = int(floor(lod));
    int upper = min(lower + 1, alphaMaximumLevel);
    uint weight = min(255u, uint((lod - float(lower)) * 256.0));
    uint a = alphaLevel(uv, lower);
    return float(weight == 0u || lower == upper ? a : lerpByte(a, alphaLevel(uv, upper), weight));
}
float alphaFilteredLevel(vec2 uv, int level) {
    precise vec2 coordinate = uv * vec2(levelSize(level)) - 0.5;
    ivec2 base = ivec2(floor(coordinate));
    precise vec2 weight = coordinate - floor(coordinate);
    precise float weights[4] = float[4]((1.0 - weight.x) * (1.0 - weight.y),
            weight.x * (1.0 - weight.y), (1.0 - weight.x) * weight.y, weight.x * weight.y);
    precise float result = 0.0;
    for (int i = 0; i < 4; ++i)
        result += weights[i] * float(alphaTexel(base + ivec2(i & 1, i >> 1), level));
    return result;
}
float alphaFiltered(vec2 uv, float mipLevel) {
    float lod = clamp(mipLevel, 0.0, float(alphaMaximumLevel));
    int lower = int(floor(lod));
    int upper = min(lower + 1, alphaMaximumLevel);
    precise float fraction = lod - float(lower);
    precise float result = alphaFilteredLevel(uv, lower) * (1.0 - fraction) +
                           alphaFilteredLevel(uv, upper) * fraction;
    return result;
}
float alphaValue(vec2 pixel, vec2 quad) {
    precise vec2 uv = uvAt(pixel);
    precise vec2 topLeft = uvAt(quad);
    precise vec2 dx = uvAt(quad + vec2(1.0, 0.0)) - topLeft;
    precise vec2 dy = uvAt(quad + vec2(0.0, 1.0)) - topLeft;
    vec2 size = alphaSourceSize;
    if (!alphaAnisotropic) {
        precise float x = dx.x * dx.x * size.x * size.x + dx.y * dx.y * size.y * size.y;
        precise float y = dy.x * dy.x * size.x * size.x + dy.y * dy.y * size.y * size.y;
        return alphaSample(uv, hardwareLod(max(nativeSqrt(x), nativeSqrt(y))) + alphaLodBias);
    }
    precise vec2 texelX = dx * size;
    precise vec2 texelY = dy * size;
    precise float dsDx2 = texelX.x * texelX.x;
    precise float dsDy2 = texelY.x * texelY.x;
    precise float dtDx2 = texelX.y * texelX.y;
    precise float dtDy2 = texelY.y * texelY.y;
    precise float rhoX2 = dsDx2 + dtDx2;
    precise float rhoY2 = dsDy2 + dtDy2;
    precise float determinant = texelX.x * texelY.y - texelY.x * texelX.y;
    precise float product = texelX.x * texelY.x + texelX.y * texelY.y;
    if (rhoX2 >= 1.0e-12 && rhoY2 >= 1.0e-12 && determinant * determinant >= 1.0e-12 &&
        abs(product) >= 1.0e-6 && !isinf(rhoX2) && !isinf(rhoY2)) {
        precise float a = dtDx2 + dtDy2;
        precise float c = dsDx2 + dsDy2;
        precise float b = -2.0 * (texelX.x * texelX.y + texelY.x * texelY.y);
        precise float f = determinant * determinant;
        precise float p = a - c;
        precise float q = a + c;
        precise float t = nativeSqrt(p * p + b * b);
        precise float fp = f * (t + p);
        precise float fm = f * (t - p);
        precise float tp = t * (q + t);
        precise float tm = t * (q - t);
        precise float transformedX2 = nativeDivide(fp, tp) + nativeDivide(fm, tp);
        precise float transformedY2 = nativeDivide(fm, tm) + nativeDivide(fp, tm);
        if (!isinf(transformedX2) && !isnan(transformedX2) &&
            !isinf(transformedY2) && !isnan(transformedY2)) {
            rhoX2 = transformedX2;
            rhoY2 = transformedY2;
        }
    }
    float maximum = max(rhoX2, rhoY2);
    float minimum = min(rhoX2, rhoY2);
    float eta2 = clamp(nativeDivide(maximum, minimum), 1.0, 16.0);
    int count = int(ceil(nativeSqrt(eta2)));
    vec2 scan = rhoX2 > rhoY2 ? dx : dy;
    precise float footprint = nativeSqrt(nativeDivide(maximum, eta2));
    precise float scanLength = footprint * float(count);
    precise float lod = hardwareLod(nativeDivide(scanLength, float(count))) + alphaLodBias;
    precise float inverseCount = nativeDivide(1.0, float(count));
    precise float inverseCountPlusOne = nativeDivide(1.0, float(count + 1));
    precise float baseTap = -0.5 * float(count) + 0.5;
    precise float result = 0.0;
    for (int i = 0; i < count; ++i) {
        precise float offset = (float(i) + baseTap) * inverseCountPlusOne;
        precise vec2 tap = uv + scan * offset;
        result += alphaFiltered(tap, lod);
    }
    return result * inverseCount;
}
#endif
float slopeTexel(int level) {
    // BitmapStdInitAll's SlopeInMip: level 0 is zero, then 0xffff >> (11 - level).
    return level <= 0 ? 0.0 : float(0xffffu >> uint(11 - min(level, 11)));
}
float slopeAtLod(float lod) {
    int lower = int(floor(lod));
    int upper = min(lower + 1, 11);
    precise float a = nativeDivide(slopeTexel(lower), 65535.0);
    precise float b = nativeDivide(slopeTexel(upper), 65535.0);
    return fma(lod - float(lower), b - a, a);
}
float slopeSample(vec2 quad) {
    precise float coordinate = depthAt(quad) * 1.0499999523162842;
    precise float coordinateX = depthAt(quad + vec2(1.0, 0.0)) * 1.0499999523162842;
    precise float coordinateY = depthAt(quad + vec2(0.0, 1.0)) * 1.0499999523162842;
    precise float dx = coordinateX - coordinate;
    precise float dy = coordinateY - coordinate;
    precise float xx = dx * 2048.0;
    precise float yy = dy * 2048.0;
    precise float rhoX = xx * xx + dx * dx;
    precise float rhoY = yy * yy + dy * dy;
    precise float footprint = max(rhoX, rhoY);
    float lod = 0.0;
    if (footprint > 1.0) {
        uint bits = floatBitsToUint(footprint);
        int exponent = int((bits >> 23u) & 255u) - 128;
        float mantissa = uintBitsToFloat((bits & 0x007fffffu) | 0x3f800000u);
        lod = clamp((float(exponent) + mantissa) * 0.5, 0.0, 11.0);
    }
    return slopeAtLod(lod);
}
#ifdef ORTHOGRAPHIC_SHADOW
float fallbackSlope() {
    // hypot(2048 c, c), only for triangles whose colour plane is not finite.
    precise vec2 coordinate = casterDepthGradient * 1.0499999523162842;
    precise vec2 a = coordinate * 2048.0;
    precise vec2 squares = fma(a, a, coordinate * coordinate);
    vec2 rho = vec2(nativeSqrt(squares.x), nativeSqrt(squares.y));
    float maximum = max(rho.x, rho.y);
    if (!(maximum > 1.0)) return slopeAtLod(0.0);
    uint bits = floatBitsToUint(maximum);
    int exponent = int((bits >> 23u) & 255u) - 127;
    float mantissa = uintBitsToFloat((bits & 0x007fffffu) | 0x3f800000u);
    precise float squared = mantissa * mantissa;
    precise float fraction = squared < 2.0 ? 0.5 * (squared - 1.0) : 0.25 * squared;
    return slopeAtLod(clamp(float(exponent) + fraction, 0.0, 11.0));
}
#endif
void main() {
#ifdef INTERLOCK
    vec2 pixel = floor(gl_FragCoord.xy);
    vec2 quad = floor(pixel * 0.5) * 2.0;
    precise float raster = evaluate(rasterPlane, pixel) + rasterBias;
    uint units = uint(roundEven(clamp(raster, 0.0, 1.0) * 16777215.0));
    uint size = P.sizes.x;
    uint slot = (size * size + 31u) / 32u + 12u + size * size + uint(pixel.y) * size + uint(pixel.x);
    // The stored depth only falls, so a fragment already behind it stays
    // behind: only the others sample alpha and compute their colour.
    bool write = units < counterData[slot];
    float value = 1.0;
    if (write) {
#ifndef OPAQUE_SHADOW
        write = passes(alphaValue(pixel, quad));
#endif
        precise float bias = slopeSample(quad);
        precise float result = depthAt(pixel) + bias;
        value = min(1.0, result);
    }
    beginInvocationInterlockARB();
    if (write && units < counterData[slot]) {
        counterData[slot] = units;
        imageStore(shadowMap, ivec2(pixel), vec4(value));
    }
    endInvocationInterlockARB();
#else
#ifdef EXPERIMENT_DISCARD
    discard;
#endif
    vec2 pixel = floor(gl_FragCoord.xy);
#ifndef ORTHOGRAPHIC_SHADOW
    // Spot shadows shade only the texels some receiver of the light reads.
    if (P.sizes.z != 0u) {
        uint bit = uint(pixel.y) * P.sizes.x + uint(pixel.x);
        if ((counterData[bit >> 5u] & (1u << (bit & 31u))) == 0u) discard;
    }
#endif
    vec2 quad = floor(pixel * 0.5) * 2.0;
#if defined(OPAQUE_SHADOW)
    bool reject = false;
#elif defined(ORTHOGRAPHIC_SHADOW)
    bool reject = !passes(alphaSample(uvAt(pixel), casterAlphaLevel + alphaLodBias));
#else
    bool reject = !passes(alphaValue(pixel, quad));
#endif
#ifdef ORTHOGRAPHIC_SHADOW
    precise float distance = distanceAt(pixel);
    if (!(distance > 0.0 && distance < globalDepth.y)) discard;
    precise float raw = depthAt(pixel);
    bool finite = !isnan(raw) && !isinf(raw);
    precise float colorDepth = clamp(finite ? raw : distance * globalDepth.z, 0.0, 1.0);
    precise float bias = finite ? slopeSample(quad) : fallbackSlope();
    precise float result = colorDepth + bias;
#else
    precise float bias = slopeSample(quad);
    precise float result = depthAt(pixel) + bias;
#endif
    if (reject) discard;
    depth = min(1.0, result);
#ifdef ORTHOGRAPHIC_SHADOW
    precise float raster = distance * globalDepth.z + rasterBias;
#else
    precise float raster = evaluate(rasterPlane, pixel) + rasterBias;
#endif
    precise float units = roundEven(clamp(raster, 0.0, 1.0) * 16777215.0);
    gl_FragDepth = nativeDivide(units, 16777215.0);
#endif
}
)glsl";

// One invocation per receiver reference; MODE selects the pass.
inline constexpr const char *ReceiverCompute = R"glsl(
layout(local_size_x = 64) in;
uint unormUnits(float value, uint maximum, float bias) {
    precise float scale = float(maximum) / float(maximum + 1u);
    precise float scaled = clamp(value, 0.0, 1.0) * scale;
    precise float rounded = scaled + bias;
    return floatBitsToUint(rounded) & maximum;
}
float dp3(vec3 a, vec3 b) {
    precise vec3 p = a * b;
    precise float yz = p.y + p.z;
    precise float result = yz + p.x;
    return result;
}
float dp4(vec3 p, vec4 row) {
    precise vec4 product = vec4(p, 1.0) * row;
    precise float zw = product.z + product.w;
    precise float yzw = product.y + zw;
    precise float result = product.x + yzw;
    return result;
}
#define lightPosition P.lightPositionRadius.xyz
#define lightDirection P.lightDirectionInner.xyz
#define lightColor P.lightColorOuter.xyz
#define radius P.lightPositionRadius.w
#define innerCosine P.lightDirectionInner.w
#define outerCosine P.lightColorOuter.w
#define sampleScale P.sampleDirectionScale.w
#define sampleDirection P.sampleDirectionScale.xyz
#define textureRows P.textureRows
#define receiverDepthRow P.receiverDepthRow
vec3 unshadowedContribution(vec3 worldPosition, vec3 worldNormal) {
    precise vec3 delta = lightPosition - worldPosition;
    precise float distanceSquared = dp3(delta, delta);
    if (!(distanceSquared > 1.0e-12) || distanceSquared >= radius * radius) return vec3(0.0);
    precise float distance = nativeSqrt(distanceSquared);
    precise float inverseDistance = nativeDivide(1.0, distance);
    precise vec3 incoming = delta * inverseDistance;
    precise float lambert = max(0.0, dp3(worldNormal, incoming));
    precise float inverseRadiusSquared = nativeDivide(1.0, radius * radius);
    precise float falloff = distanceSquared * -inverseRadiusSquared;
    precise float attenuation = max(falloff + 1.0, 0.0);
    precise float base = lambert * attenuation;
    precise float cone = 1.0;
    if (flag(FLAG_SPOT)) {
        precise float cosine = dp3(incoming, -lightDirection);
        precise float range = innerCosine - outerCosine;
        cone = range > 0.0 ? clamp((cosine - outerCosine) * nativeDivide(1.0, range), 0.0, 1.0)
                           : (cosine >= outerCosine ? 1.0 : 0.0);
    }
    return vec3(base, cone, base * cone);
}
vec3 contribution(vec3 worldPosition, vec3 worldNormal) {
    vec3 value = unshadowedContribution(worldPosition, worldNormal);
    if (flag(FLAG_SHADOWED) && value.z > 0.0) {
        precise float w = dp4(worldPosition, textureRows[2]);
        precise float inverseW = nativeDivide(1.0, w);
        precise float u = dp4(worldPosition, textureRows[0]) * inverseW;
        precise float v = dp4(worldPosition, textureRows[1]) * inverseW;
        ivec2 size = imageSize(shadowMap);
        ivec2 pixel = clamp(ivec2(floor(vec2(u, v) * vec2(size))), ivec2(0), size - 1);
        float depth = imageLoad(shadowMap, pixel).r;
        if (!(dp4(worldPosition, receiverDepthRow) < depth)) return vec3(0.0);
    }
    return value;
}
void addAtlas(uint pixel, uvec3 add) {
    uint old = atlas[pixel];
    for (;;) {
        uvec3 current = uvec3(old & 255u, (old >> 8u) & 255u, (old >> 16u) & 255u);
        uvec3 sum = min(current + add, uvec3(255u));
        uint value = sum.x | (sum.y << 8u) | (sum.z << 16u) | (old & 0xff000000u);
        uint previous = atomicCompSwap(atlas[pixel], old, value);
        if (previous == old) return;
        old = previous;
    }
}
#if MODE == 5
vec3 cubeTexel(ivec3 face, ivec2 pixel) {
    ivec2 p = clamp(pixel, ivec2(0), face.yz - 1);
    uint bytes = aux[face.x + p.y * face.y + p.x];
    return vec3(nativeDivide(float(bytes & 255u), 255.0), nativeDivide(float((bytes >> 8u) & 255u), 255.0),
                nativeDivide(float((bytes >> 16u) & 255u), 255.0));
}
vec3 cubeSample(vec3 direction) {
    vec3 magnitude = abs(direction);
    int face = 0;
    float major = magnitude.x;
    float x = direction.x >= 0.0 ? -direction.z : direction.z;
    float y = -direction.y;
    if (magnitude.y > major) {
        major = magnitude.y;
        face = direction.y >= 0.0 ? 2 : 3;
        x = direction.x;
        y = direction.y >= 0.0 ? direction.z : -direction.z;
    }
    if (magnitude.z > major) {
        major = magnitude.z;
        face = direction.z >= 0.0 ? 4 : 5;
        x = direction.z >= 0.0 ? direction.x : -direction.x;
        y = -direction.y;
    } else if (face == 0) {
        face = direction.x >= 0.0 ? 0 : 1;
    }
    ivec3 meta = P.cubeFaces[face].xyz;
    if (!(major > 1.0e-20) || meta.y <= 0 || meta.z <= 0) return vec3(0.0);
    precise vec2 uv = vec2(nativeDivide(x, major) + 1.0, nativeDivide(y, major) + 1.0) * 0.5;
    precise vec2 texel = uv * vec2(meta.yz) - 0.5;
    ivec2 base = ivec2(floor(texel));
    precise vec2 fraction = texel - vec2(base);
    precise vec3 top = cubeTexel(meta, base) * (1.0 - fraction.x) +
                       cubeTexel(meta, base + ivec2(1, 0)) * fraction.x;
    precise vec3 bottom = cubeTexel(meta, base + ivec2(0, 1)) * (1.0 - fraction.x) +
                          cubeTexel(meta, base + ivec2(1, 1)) * fraction.x;
    precise vec3 result = top * (1.0 - fraction.y) + bottom * fraction.y;
    return result;
}
#endif
#if MODE == 2
float powOne(float value) {
    if (value == 0.0) return 0.0;
    uint bits = floatBitsToUint(value);
    float exponent = float(int((bits >> 23u) & 255u) - 127);
    float mantissa = uintBitsToFloat((bits & 0x007fffffu) | 0x3f800000u);
    precise float y = nativeDivide(mantissa - 1.0, mantissa + 1.0);
    precise float z = y * y;
    precise float squared = z * z;
    precise float even = fma(squared, 0.406718052498846252698, 0.577440339438736392009);
    even = fma(squared, even, 2.88539009343309178325);
    precise float odd = fma(squared, 0.403343858251329912514, 0.961791550404184197881);
    precise float logarithm = fma(y, fma(odd, z, even), exponent);
    int integerPart = int(floor(logarithm));
    precise float fraction = logarithm - float(integerPart);
    precise float f2 = fraction * fraction;
    precise float expEven = fma(f2, 0.00898934009049466391101, 0.240153617044375388211);
    expEven = fma(f2, expEven, 1.0);
    precise float expOdd = fma(f2, 0.00187757667519147912699, 0.0558263180532956664775);
    expOdd = fma(f2, expOdd, 0.693153073200168932794);
    precise float result = uintBitsToFloat(uint(integerPart + 127) << 23u) * fma(expOdd, fraction, expEven);
    return result;
}
#endif
void main() {
    uint invocation = gl_GlobalInvocationID.x + gl_GlobalInvocationID.y * gl_NumWorkGroups.x * 64u;
    if (invocation >= P.flags.z) return;
#if MODE == 6
    // One gutter pass (StdShader 36): an empty texel takes the rounded mean
    // of its covered four-neighbours. Reads `accumulation`, writes `atlas`.
    uint size = P.sizes.y;
    uint x = invocation % size, y = invocation / size;
    uint center = accumulation[invocation];
    if ((center >> 24u) != 0u) {
        atlas[invocation] = center;
        return;
    }
    uvec3 sum = uvec3(0u);
    uint count = 0u;
    uint neighbours[4] = uint[4](x > 0u ? invocation - 1u : invocation, x + 1u < size ? invocation + 1u : invocation,
                                 y > 0u ? invocation - size : invocation, y + 1u < size ? invocation + size : invocation);
    for (int i = 0; i < 4; ++i) {
        if (neighbours[i] == invocation) continue;
        uint value = accumulation[neighbours[i]];
        if ((value >> 24u) == 0u) continue;
        sum += uvec3(value & 255u, (value >> 8u) & 255u, (value >> 16u) & 255u);
        ++count;
    }
    if (count == 0u) {
        atlas[invocation] = center;
        return;
    }
    uvec3 average = (sum + (count - 1u) / 2u) / count;
    atlas[invocation] = average.x | (average.y << 8u) | (average.z << 16u) | 0xff000000u;
    atomicAdd(counterData[0], 1u);
    return;
#else
    uvec2 reference = references[invocation];
    if (flag(FLAG_GENERATED)) {
        // A light over every primary receiver: y holds the receiver's chart,
        // whose first sample comes from the light's table (spots only).
        uint chart = reference.y;
        uint first = flag(FLAG_SPOT) && chart < P.sizes.w ? aux[chart] : 0u;
        if (first == 0xffffffffu) return;
        reference.y = first;
    }
    int base = int(reference.x) * 4;
    vec4 p = receiverData[base];
    vec4 n = receiverData[base + 1];
    bool direct = flag(FLAG_DIRECT);
    if (!(reference.y <= P.flags.y && (direct || n.w != 0.0))) return;
    vec3 worldPosition = direct ? receiverData[base + 2].xyz : p.xyz;
    vec3 worldNormal = direct ? receiverData[base + 3].xyz : n.xyz;
    uint pixel = floatBitsToUint(p.w);
#if MODE == 7
    // Spot-shadow query mask: the texel this receiver will read, with a
    // one-texel guard ring (floor boundaries between stages).
    if (!(unshadowedContribution(worldPosition, worldNormal).z > 0.0)) return;
    precise float inverseW = nativeDivide(1.0, dp4(worldPosition, textureRows[2]));
    precise float u = dp4(worldPosition, textureRows[0]) * inverseW;
    precise float v = dp4(worldPosition, textureRows[1]) * inverseW;
    int size = int(P.sizes.x);
    ivec2 center = clamp(ivec2(floor(vec2(u, v) * float(size))), ivec2(0), ivec2(size - 1));
    for (int dy = -1; dy <= 1; ++dy) {
        for (int dx = -1; dx <= 1; ++dx) {
            ivec2 texel = center + ivec2(dx, dy);
            if (any(lessThan(texel, ivec2(0))) || any(greaterThanEqual(texel, ivec2(size)))) continue;
            uint bit = uint(texel.y) * uint(size) + uint(texel.x);
            uint before = atomicOr(counterData[bit >> 5u], 1u << (bit & 31u));
            if (P.sizes.z != 0u && (before & (1u << (bit & 31u))) == 0u) {
                // Ordered spot passes: the texel list the point pass marks
                // in stencil, and the texel's clear depth (D24 units) and
                // colour.
                uint texels = uint(size) * uint(size);
                uint words = (texels + 31u) / 32u;
                uint slot = atomicAdd(counterData[words + 8u], 1u);
                counterData[words + 12u + slot] = bit;
                counterData[words + 12u + texels + bit] = 16777215u;
                imageStore(shadowMap, texel, vec4(1.0));
            }
            if (P.flags.w != 0u && (before & (1u << (bit & 31u))) == 0u) {
                // Statistics: marked texels and their bounds after the mask.
                uint words = (uint(size) * uint(size) + 31u) / 32u;
                atomicAdd(counterData[words + 4u], 1u);
                atomicMin(counterData[words], uint(texel.x));
                atomicMin(counterData[words + 1u], uint(texel.y));
                atomicMax(counterData[words + 2u], uint(texel.x));
                atomicMax(counterData[words + 3u], uint(texel.y));
            }
        }
    }
#elif MODE == 8
    // Spot bounds: the rectangle of the texels MODE 7 would mark (centre
    // texel and guard ring), reduced per subgroup (where the device has
    // subgroup arithmetic), into slot flags.w, and
    // the tiles (64 x 64 over the map) holding them.
    bool lit = unshadowedContribution(worldPosition, worldNormal).z > 0.0;
    uvec2 low = uvec2(0xffffffffu), high = uvec2(0u);
    if (lit) {
        precise float inverseW = nativeDivide(1.0, dp4(worldPosition, textureRows[2]));
        precise float u = dp4(worldPosition, textureRows[0]) * inverseW;
        precise float v = dp4(worldPosition, textureRows[1]) * inverseW;
        int size = int(P.sizes.x);
        ivec2 center = clamp(ivec2(floor(vec2(u, v) * float(size))), ivec2(0), ivec2(size - 1));
        low = uvec2(max(center - 1, ivec2(0)));
        high = uvec2(min(center + 1, ivec2(size - 1)));
        uint tileSize = max(1u, uint(size) / 64u);
        uint tiles = P.sizes.z * 4u + P.flags.w * 128u;
        for (uint y = low.y / tileSize; y <= min(high.y / tileSize, 63u); ++y) {
            for (uint x = low.x / tileSize; x <= min(high.x / tileSize, 63u); ++x) {
                uint word = tiles + y * 2u + (x >> 5u), bit = 1u << (x & 31u);
                if ((counterData[word] & bit) == 0u) atomicOr(counterData[word], bit);
            }
        }
    }
#ifndef NO_SUBGROUPS
    low = uvec2(subgroupMin(low.x), subgroupMin(low.y));
    high = uvec2(subgroupMax(high.x), subgroupMax(high.y));
    if (subgroupElect() && low.x <= high.x) {
#else
    if (low.x <= high.x) {
#endif
        uint slot = P.flags.w * 2u, maxima = P.sizes.z * 2u;
        if (low.x < counterData[slot]) atomicMin(counterData[slot], low.x);
        if (low.y < counterData[slot + 1u]) atomicMin(counterData[slot + 1u], low.y);
        if (high.x > counterData[maxima + slot]) atomicMax(counterData[maxima + slot], high.x);
        if (high.y > counterData[maxima + slot + 1u]) atomicMax(counterData[maxima + slot + 1u], high.y);
    }
#elif MODE == 0
    // Local light sample into the G16 accumulation.
    precise float previous = float(accumulation[pixel]) * (1.0 / 65535.0);
    precise float scaled = contribution(worldPosition, worldNormal).z * sampleScale;
    precise float value = previous + scaled;
    accumulation[pixel] = unormUnits(value, 65535u, 128.0);
#elif MODE == 1
    // Single-sample light straight into the atlas (additive A8 blend).
    vec3 value = contribution(worldPosition, worldNormal);
    precise vec3 tinted = value.x * lightColor;
    precise vec3 source = tinted * value.y;
    addAtlas(pixel, uvec3(unormUnits(source.r, 255u, 32768.0), unormUnits(source.g, 255u, 32768.0),
                          unormUnits(source.b, 255u, 32768.0)));
#elif MODE == 2
    // Finished multisample light: pow(accumulation, 1) * colour, added.
    precise float sampled = float(accumulation[pixel]) * (1.0 / 65535.0);
    precise vec3 source = powOne(sampled) * lightColor;
    addAtlas(pixel, uvec3(unormUnits(source.r, 255u, 32768.0), unormUnits(source.g, 255u, 32768.0),
                          unormUnits(source.b, 255u, 32768.0)));
#elif MODE == 3
    // Global (ambient or directional) sample into the accumulation.
    uint previous = accumulation[pixel];
    bool ambientSample = flag(FLAG_AMBIENT);
    precise vec3 product = worldNormal * (ambientSample ? -sampleDirection : sampleDirection);
    precise float xy = product.x + product.y;
    precise float lambert = xy + product.z;
    float value = !ambientSample && flag(FLAG_DIRECTIONAL_MASK) ? 1.0 : max(0.0, lambert);
    if (value > 0.0) {
        ivec2 size = imageSize(shadowMap);
        precise float x = dp4(worldPosition, textureRows[0]) * float(size.x);
        precise float y = dp4(worldPosition, textureRows[1]) * float(size.y);
        ivec2 texel = clamp(ivec2(floor(vec2(x, y))), ivec2(0), size - 1);
        float depth = imageLoad(shadowMap, texel).r;
        if (!flag(FLAG_SHADOWED) || dp4(worldPosition, textureRows[2]) < depth) {
            precise float decoded = float(previous) * (1.0 / 65535.0);
            precise float scaled = value * sampleScale;
            precise float result = decoded + scaled;
            accumulation[pixel] = unormUnits(result, 65535u, 128.0);
        }
    }
#elif MODE == 4
    // Packed ambient/directional channel through the power curve.
    uint units = accumulation[pixel];
    uint mapped = (aux[units >> 2u] >> ((units & 3u) * 8u)) & 255u;
    uint shift = P.flags.w * 8u;
    atlas[pixel] = (atlas[pixel] & ~(255u << shift)) | (mapped << shift);
#elif MODE == 5
    // RGB base: ambient cube plus coloured directional light.
    uint units = accumulation[pixel];
    precise float directional = float(units) * (1.0 / 65535.0);
    bool ambientEligible = receiverData[base + 3].w != 0.0;
    precise vec3 ambient = ambientEligible ? cubeSample(worldNormal) : vec3(0.0);
    precise vec3 sunlight = directional * P.directionalColor.xyz;
    precise vec3 result = flag(FLAG_ISOLATE_LOCAL) ? vec3(0.0) : ambient + sunlight;
    precise vec3 scaled = result * 255.0;
    uvec3 bytes = uvec3(clamp(floor(scaled + 0.5), 0.0, 255.0));
    atlas[pixel] = bytes.x | (bytes.y << 8u) | (bytes.z << 16u) | (atlas[pixel] & 0xff000000u);
#endif
#endif
}
)glsl";

}  // namespace foreverviewer::lightmap_gpu
