#pragma once

// The crowd's per-car built-ins in GLSL (crowd_shading.cpp makes the
// program that reads them): the arithmetic of the CPU's code that makes
// them for the ghost car, in its order (binary32, no fused operations:
// `precise`), so that a crowd car's registers are the ghost car's at its
// pose. Division and square root are correctly rounded, as the CPU's
// (NativeFloat's Divide, sqrt in double) are: GPUs' are not.
//
// Constants (uniform vec4 fvCrowd[CrowdConstantUnits], see CrowdConstant):
// the part's rest transform, the camera, the lights, fog, shadow, clouds
// and LightFromMap values of the draw the part was captured with.

namespace foreverviewer::crowd_glsl {

// fvCrowd's layout (vec4 units).
enum CrowdConstant : unsigned {
    RestUnit = 0u,           // the part's rest transform (glm columns)
    ViewUnit = 4u,           // the view pose (12 floats)
    ProjectionUnit = 7u,     // the projection with the depth requirement (rows)
    EyeUnit = 11u,           // eye xyz
    SunUnit = 12u,           // the sun's world pose (12 floats)
    FogUnit = 15u,           // x: 1 or 2 exponential (y: scale), 3 linear (y: inverse span, z: end)
    ScreenUnit = 16u,        // the screen projection (rows), when the mask uses one
    MaskUnit = 20u,          // x, y: the mask's row scales; z: 1 with the screen projection
    OwnShadowUnit = 21u,     // the base cascade's texture projection (glm columns)
    CloudUnit = 25u,         // the clouds' UV transform (6 floats)
    LightFromMapUnit = 27u,  // the LightFromMap rows (world)
    // (Units 29-52: unused.)
    CameraZUnit = 53u,       // the custom camera Z row
    UndergroundUnit = 54u,   // x: the scene's ambient, y: the Ambient parameter's default
    CloudsPoseUnit = 55u,    // the world to the clouds (12 floats)
    FogHeightUnit = 58u,     // x: the fog's height scale, y: its translation
    SkinUnit = 59u,          // the slot's units holding skin texture indices, as for skin 0 (two)
    AnimationUnit = 61u,     // the part's animation (crowd_wheels.cpp): kind, wheel, following its surface
    ParentUnit = 62u,        // its target's parent rest transform (4 units)
    LocalUnit = 66u,         // its target's local rest transform (4 units)
    InverseLocalUnit = 70u,  // their inverses (4 units each)
    InverseParentUnit = 74u,
    ConstantUnits = 78u,
};

// The native transforms (functions only).
constexpr const char *Math = R"glsl(

// a / b against the midpoint above q (a, b, q positive normals, q near a
// / b), exactly: -1 below, 0 on it, 1 above. With a = ma 2^ea, b = mb 2^eb,
// q = mq 2^eq (24-bit mantissas): a / b >= (2 mq + 1) 2^(eq - 1) when
// ma 2^(ea - eb - eq + 1) >= (2 mq + 1) mb.
int fvMidQuotient(uint ua, uint ub, float q) {
    uint uq = floatBitsToUint(q);
    uint ma = (ua & 0x7fffffu) | 0x800000u, mb = (ub & 0x7fffffu) | 0x800000u, mq = (uq & 0x7fffffu) | 0x800000u;
    // (Exponents unbiased and less 23 each.)
    int d = (int((ua >> 23u) & 0xffu) - 150) - (int((ub >> 23u) & 0xffu) - 150) - (int((uq >> 23u) & 0xffu) - 150) + 1;
    uint hi, lo;
    umulExtended(2u * mq + 1u, mb, hi, lo);
    if (d < 0 || d > 40) return d > 40 ? 1 : -1;
    uint ahi = d == 0 ? 0u : (d >= 32 ? ma << uint(d - 32) : ma >> uint(32 - d));
    uint alo = d >= 32 ? 0u : ma << uint(d);
    if (ahi != hi) return ahi > hi ? 1 : -1;
    if (alo != lo) return alo > lo ? 1 : -1;
    return 0;
}

// Correctly rounded binary32 a / b (nearest, ties to even) for finite
// normal operands with a normal quotient (else the GPU's division): the
// GPU's quotient, moved to the nearest by exact comparisons.
float fvDivRn(float a, float b) {
    precise float q0 = a / b;
    uint ua = floatBitsToUint(abs(a)), ub = floatBitsToUint(abs(b));
    uint uq = floatBitsToUint(abs(q0));
    uint ea = (ua >> 23u) & 0xffu, eb = (ub >> 23u) & 0xffu, eq = (uq >> 23u) & 0xffu;
    if (ea == 0u || eb == 0u || ea == 255u || eb == 255u || eq <= 1u || eq >= 254u) return q0;
    float q = abs(q0);
    for (int i = 0; i < 4; ++i) {
        int above = fvMidQuotient(ua, ub, q);
        float next = uintBitsToFloat(floatBitsToUint(q) + 1u);
        if (above > 0 || (above == 0 && (floatBitsToUint(q) & 1u) != 0u)) { q = next; continue; }
        float previous = uintBitsToFloat(floatBitsToUint(q) - 1u);
        int below = fvMidQuotient(ua, ub, previous);
        if (below < 0 || (below == 0 && (floatBitsToUint(q) & 1u) != 0u)) { q = previous; continue; }
        break;
    }
    return ((floatBitsToUint(a) ^ floatBitsToUint(b)) & 0x80000000u) != 0u ? -q : q;
}

// Whether x >= (c + ulp(c) / 2)^2, exactly (x, c positive normals, c near
// the square root of x).
bool fvAboveMidSquare(uint x, float c) {
    uint uc = floatBitsToUint(c);
    uint mc = (uc & 0x7fffffu) | 0x800000u, mx = (x & 0x7fffffu) | 0x800000u;
    int ec = int((uc >> 23u) & 0xffu) - 150, ex = int((x >> 23u) & 0xffu) - 150;
    // (2 mc + 1)^2 2^(2 ec - 2) against mx 2^ex: mx 2^d against (2 mc + 1)^2.
    int d = ex - 2 * ec + 2;
    uint m = 2u * mc + 1u, hi, lo;
    umulExtended(m, m, hi, lo);
    if (d < 0 || d > 40) return d > 40;
    uint xhi = d == 0 ? 0u : (d >= 32 ? mx << uint(d - 32) : mx >> uint(32 - d));
    uint xlo = d >= 32 ? 0u : mx << uint(d);
    return xhi > hi || (xhi == hi && xlo >= lo);
}

// Correctly rounded binary32 sqrt (x positive normal; else the GPU's).
float fvSqrtRn(float x) {
    uint ux = floatBitsToUint(x);
    uint ex = (ux >> 23u) & 0xffu;
    if (ex == 0u || ex == 255u || (ux >> 31u) != 0u) { precise float s = sqrt(x); return s; }
    float c = sqrt(x);
    // (No ties: the midpoints' squares have more bits than x.)
    for (int i = 0; i < 4; ++i) {
        if (fvAboveMidSquare(ux, c)) c = uintBitsToFloat(floatBitsToUint(c) + 1u);
        else if (!fvAboveMidSquare(ux, uintBitsToFloat(floatBitsToUint(c) - 1u))) c = uintBitsToFloat(floatBitsToUint(c) - 1u);
        else break;
    }
    return c;
}


// glm's mat4 product (each column: ((a0 b0 + a1 b1) + a2 b2) + a3 b3).
mat4 fvGlmMul(mat4 a, mat4 b) {
    mat4 r;
    for (int c = 0; c < 4; ++c) {
        precise vec4 v = ((a[0] * b[c][0] + a[1] * b[c][1]) + a[2] * b[c][2]) + a[3] * b[c][3];
        r[c] = v;
    }
    return r;
}

// The part's world model at the car's pose, as InstancePoses makes the
// ghost car's: translate(position) * mat4_cast(rotation) * rest (glm).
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

// glm::rotate(mat4(1), angle, axis) (an axis of unit length).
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

// An animated part's rest at its car's wheels (crowd_wheels.cpp), as
// VehiclePartModel composes a target's: parent x animated x local^-1 x
// parent^-1 x rest, the animated target local x (steering x) spin (a
// wheel) or local x steering (a guard), its suspension at rest. `kind`: 1
// a wheel, 2 a guard; steering only for the front wheels (0, 1) and parts
// that follow their surface.
mat4 fvAnimatedRest(mat4 rest, uint kind, uint wheel, bool follows, float spin, float steer, mat4 parent, mat4 local,
                    mat4 inverseLocal, mat4 inverseParent) {
    mat4 surface = follows && wheel < 2u ? fvGlmRotate(steer, vec3(0.0, 1.0, 0.0)) : mat4(1.0);
    mat4 animated = kind == 1u ? fvGlmRotate(spin, vec3(1.0, 0.0, 0.0)) : mat4(1.0);
    if (follows) animated = fvGlmMul(surface, animated);
    animated = fvGlmMul(local, animated);
    return fvGlmMul(fvGlmMul(fvGlmMul(fvGlmMul(parent, animated), inverseLocal), inverseParent), rest);
}

// GmFunc::Saturate (positive zero for -0 and unordered values).
float fvSaturate(float value) { return value > 0.0 ? (value >= 1.0 ? 1.0 : value) : 0.0; }

// NativeVisualWorldPose: the rotation's rows, then the translation.
void fvWorldPose(mat4 m, out float p[12]) {
    p = float[12](m[0][0], m[1][0], m[2][0], m[0][1], m[1][1], m[2][1], m[0][2], m[1][2], m[2][2], m[3][0], m[3][1], m[3][2]);
}

// NativeVisualTransform::Compose(local, parent).
void fvCompose(float l[12], float p[12], out float r[12]) {
    for (int row = 0; row < 3; ++row) {
        for (int column = 0; column < 3; ++column) {
            precise float v = (p[row * 3] * l[column] + p[row * 3 + 1] * l[3 + column]) + p[row * 3 + 2] * l[6 + column];
            r[row * 3 + column] = v;
        }
        precise float t = ((p[row * 3 + 1] * l[10] + p[row * 3] * l[9]) + p[row * 3 + 2] * l[11]) + p[9 + row];
        r[9 + row] = t;
    }
}

// NativeVisualTransform::Project(model-view, projection): rows.
void fvProject(float mv[12], float projection[16], out float r[16]) {
    float visual[16] = float[16](mv[0], mv[1], mv[2], mv[9], mv[3], mv[4], mv[5], mv[10], mv[6], mv[7], mv[8], mv[11],
                                 0.0, 0.0, 0.0, 1.0);
    for (int row = 0; row < 4; ++row)
        for (int column = 0; column < 4; ++column) {
            precise float v = ((projection[row * 4] * visual[column] + projection[row * 4 + 1] * visual[4 + column]) +
                               projection[row * 4 + 2] * visual[8 + column]) + projection[row * 4 + 3] * visual[12 + column];
            r[row * 4 + column] = v;
        }
}

// NativeShaderTransform::Inverse.
void fvInverse(float w[12], out float inv[12]) {
    for (int row = 0; row < 3; ++row) {
        float x = w[row], y = w[3 + row], z = w[6 + row];
        precise float squared = (y * y + x * x) + z * z;
        float scale = fvDivRn(1.0, squared);
        precise float ix = x * scale, iy = y * scale, iz = z * scale;
        inv[row * 3] = ix;
        inv[row * 3 + 1] = iy;
        inv[row * 3 + 2] = iz;
        precise float nx = -w[9], ny = -w[10], nz = -w[11];
        precise float t = row == 0 ? (iy * ny + ix * nx) + iz * nz : (ix * nx + iy * ny) + iz * nz;
        inv[9 + row] = t;
    }
}

// NativeShaderTransform::Transform.
vec3 fvTransform(float pose[12], vec3 p, bool translate) {
    vec3 r;
    for (int row = 0; row < 3; ++row) {
        precise float x = pose[row * 3] * p.x;
        precise float y = pose[row * 3 + 1] * p.y;
        precise float dot = (row == 0 ? y + x : x + y) + pose[row * 3 + 2] * p.z;
        precise float translated = dot + pose[9 + row];
        r[row] = translate ? translated : dot;
    }
    return r;
}

// NativeShaderTransform::Normalize.
vec3 fvNormalize(vec3 d) {
    precise float squared = (d.y * d.y + d.x * d.x) + d.z * d.z;
    if (!(squared > 9.99999944e-11)) return d;
    float scale = fvDivRn(1.0, fvSqrtRn(squared));
    precise vec3 r = d * scale;
    return r;
}

// NativeShaderUvCompose(a, b).
void fvUvCompose(float a[12], float b[12], out float r[12]) {
    precise float r0 = (b[0] * a[0] + a[3] * b[1]) + a[6] * b[2];
    precise float r1 = (b[0] * a[1] + a[4] * b[1]) + a[7] * b[2];
    precise float r2 = (b[0] * a[2] + a[5] * b[1]) + a[8] * b[2];
    precise float r3 = (b[4] * a[3] + b[3] * a[0]) + b[5] * a[6];
    precise float r4 = (b[4] * a[4] + a[1] * b[3]) + b[5] * a[7];
    precise float r5 = (b[4] * a[5] + b[3] * a[2]) + b[5] * a[8];
    precise float r6 = (a[6] * b[8] + a[0] * b[6]) + a[3] * b[7];
    precise float r7 = (a[1] * b[6] + a[4] * b[7]) + b[8] * a[7];
    precise float r8 = (b[7] * a[5] + b[6] * a[2]) + b[8] * a[8];
    precise float r9 = ((a[10] * b[1] + a[9] * b[0]) + a[11] * b[2]) + b[9];
    precise float r10 = ((b[4] * a[10] + b[3] * a[9]) + b[5] * a[11]) + b[10];
    precise float r11 = ((b[7] * a[10] + a[9] * b[6]) + b[8] * a[11]) + b[11];
    r = float[12](r0, r1, r2, r3, r4, r5, r6, r7, r8, r9, r10, r11);
}

// The visual-to-world matrix of a pose (glm columns), as the CPU makes it
// from the visual's world rows.
mat4 fvVisualToWorld(float w[12]) {
    return mat4(vec4(w[0], w[3], w[6], 0.0), vec4(w[1], w[4], w[7], 0.0), vec4(w[2], w[5], w[8], 0.0),
                vec4(w[9], w[10], w[11], 1.0));
}

// glm's row vector times matrix (each: ((m[i][0] v0 + m[i][1] v1) + m[i][2] v2) + m[i][3] v3).
vec4 fvGlmRowMul(vec4 v, mat4 m) {
    vec4 r;
    for (int i = 0; i < 4; ++i) {
        precise float value = ((m[i][0] * v[0] + m[i][1] * v[1]) + m[i][2] * v[2]) + m[i][3] * v[3];
        r[i] = value;
    }
    return r;
}

)glsl";

// The kinds of registers made per car (CarRegister in crowd_shading.cpp).
enum CarKind : unsigned {
    KindClip, KindModelView, KindWorld, KindEye, KindLightDirection, KindFog, KindMask, KindOwnShadow, KindClouds,
    KindLightFromMap, KindBallPosition, KindSpotPosition, KindSpotDirection, KindCameraRow, KindCameraZ, KindGameUnder,
    KindProjectorAdd, KindAmbient, KindTexGen, KindFogHeight, KindSkin, KindLightCount, KindBallColor, KindSpotColor,
    KindHemiRow, KindHemiPlace,
};
constexpr std::uint32_t SkinUnits = 2u;

// A local light's record (crowd_local_lights.cpp), in words: position,
// radius; direction, spot (1) or ball (0); colour, 1 / radius^2; position
// W (balls: radius^2; spots: 1 / (cos inner - cos outer)), cos outer, its
// square, the cone's sine, the box's radius over that sine, the light's
// radius plus the box's, its square; one unused.
constexpr unsigned LocalLightWords = 20u;

// A listed car's hemisphere words (crowd_hemi.cpp): its lights' count, its
// basis (right, up, forward), two unused, per light (32) its packed colour
// and attenuation, direction and one unused.
constexpr unsigned HemiCarWords = 268u;
// The hemisphere words' first car's: after the most lights a car took and
// a draw command per pass (33).
constexpr unsigned HemiFirstCarWord = 4u + 33u * 4u;

// Values per block (a visible car's part): room for at most this many
// registers (a block takes the crowd's blockUnits: crowd.h).
constexpr unsigned BlockUnits = 128u;

// The per-car registers of one pass (crowd_shading.cpp's CrowdShade): per
// block (a listed car's part that draws clusters), for each of the part's
// draws in the pass, its registers in its program's order. The pass's
// table: per part its draws and first entry (2 words), then per entry its
// constants' word, registers, plan's word and first register in the block
// (4 words), then the constants (54 vec4 each), then the plans (per
// register its kind and index: kind | index << 8).
constexpr const char *ValuesKernel = R"glsl(#version 450
layout(local_size_x = 64) in;
layout(std430, binding = 1) readonly buffer Work { uint w[]; };
layout(std430, binding = 2) writeonly buffer Values { vec4 values[]; };
layout(std430, binding = 3) readonly buffer Pass { uint t[]; };
layout(std430, binding = 4) readonly buffer Bits { uint bits[]; };
layout(std430, binding = 7) readonly buffer Shade { uint shade[]; };
uniform uvec4 uValues;  // the blocks' owners' word (in Shade), blocks' room, parts, the cars' underground state's word (in Bits)
uniform uvec4 uSkins;   // the skins' texture indices' word (in Pass), skins
uniform uvec4 uBlocks;  // the blocks' count's word in Shade (0: the work's word 46), the first register, the range's first, a block's registers
uniform uvec4 uWheels;  // the cars' wheels' word (in Bits)
// The cars' light from the map (crowd_light.cpp): per listed car its
// capture (its block); made (1), the listed cars' captures' word, blocks a
// row; the sampled level's side (the local car's atlas's), the block's side,
// the sampled texture's inverse side, the car's cell's side at that level.
layout(std430, binding = 5) readonly buffer Light { uint light[]; };
uniform uvec4 uLight;
uniform vec4 uLightBlock;
// The local lights (crowd_local_lights.cpp): the lights' records, then the
// grid's cells' starts, then their lists. The lights (0: none), the
// cells' and lists' words, the active lights' bits' word (in Pass); the
// cells across X and Z; the grid's origin (X, Z) and inverse cell side;
// the car's light box: its center (the car's frame) and radius, its half
// extents.
layout(std430, binding = 6) readonly buffer LocalLights { uint ll[]; };
uniform uvec4 uLocalLights;
uniform uvec4 uLocalGrid;
uniform vec4 uLocalGridFrame;
uniform vec4 uLocalBox;
uniform vec4 uLocalHalf;
// The cars' hemispheres (crowd_hemi.cpp): made (1), the blocks' first word,
// blocks a row, the listed cars with a block (listed car k's: block k + 1;
// the others take block 0, the local car's); the cell's side, the
// texture's width and height.
layout(std430, binding = 0) readonly buffer Hemi { uint hh[]; };
uniform uvec4 uHemi;
uniform vec4 uHemiAtlas;
)glsl";

constexpr const char *ValuesMain = R"glsl(
vec4 fvC(uint base, uint unit) {
    uint o = base + unit * 4u;
    return vec4(uintBitsToFloat(t[o]), uintBitsToFloat(t[o + 1u]), uintBitsToFloat(t[o + 2u]), uintBitsToFloat(t[o + 3u]));
}
float fvF(uint base, uint i) { return uintBitsToFloat(t[base + i]); }

// A local light's record's float (LocalLightWords).
float fvLL(uint record, uint i) { return uintBitsToFloat(ll[record + i]); }
vec3 fvLL3(uint record, uint i) { return vec3(fvLL(record, i), fvLL(record, i + 1u), fvLL(record, i + 2u)); }

// NativeSphereIntersectsSpotCapCone: whether a spot's cap cone reaches the
// car's light box's sphere (center, the box's radius).
bool fvSpotReaches(uint record, vec3 center, float sphereRadius) {
    float cosine = fvLL(record, 13u), cosineSquared = fvLL(record, 14u), sine = fvLL(record, 15u);
    if (!(sine > 0.0)) return false;
    vec3 position = fvLL3(record, 0u), direction = fvLL3(record, 4u);
    precise vec3 relative = center - position;
    precise vec3 expanded = relative + direction * fvLL(record, 16u);
    precise float expandedSquared = (expanded.x * expanded.x + expanded.y * expanded.y) + expanded.z * expanded.z;
    precise float distanceSquared = (relative.x * relative.x + relative.y * relative.y) + relative.z * relative.z;
    precise float along = (direction.x * expanded.x + direction.y * expanded.y) + direction.z * expanded.z;
    precise float spread = expandedSquared * cosineSquared;
    if (cosine > 0.0) {
        precise float axialSquared = along * along;
        if (!(along > 0.0) || spread > axialSquared) return false;
        precise float behind = -((relative.x * direction.x + relative.y * direction.y) + relative.z * direction.z);
        precise float sineSquared = sine * sine;
        precise float side = sineSquared * distanceSquared;
        precise float behindSquared = behind * behind;
        if (behind > 0.0 && side <= behindSquared) {
            precise float sphereSquared = sphereRadius * sphereRadius;
            return sphereSquared >= distanceSquared;
        }
        return fvLL(record, 18u) >= distanceSquared;
    }
    precise float behindExpanded = -along;
    precise float behindSquared = behindExpanded * behindExpanded;
    if (behindExpanded > 0.0 && spread <= behindSquared) return false;
    return fvLL(record, 18u) >= distanceSquared;
}

// A fade's quotient (the CPU's, correctly rounded): 1 for equal operands,
// both scaled by 2^-64 when both are huge (a spot that misses scores the
// largest float).
float fvFadeQuotient(float a, float b) {
    if (a == b) return 1.0;
    if (abs(a) >= 1e30 && abs(b) >= 1e30) {
        precise float sa = a * uintBitsToFloat(0x1f800000u), sb = b * uintBitsToFloat(0x1f800000u);
        return fvDivRn(sa, sb);
    }
    return fvDivRn(a, b);
}

// A draw's local lights (fvSelectLights): per kind (0 balls, 1 spots) how
// many, and per slot its record and fade.
uint fvLightCount[2];
uint fvLightRecord[16];
float fvLightFade[16];

// SetInstanceLights for a car's part (its world pose W) around the car's
// light box (center: through the car's pose): the lights in the part's
// box test (the box's half through the part's rotation, and the light's
// radius), active this frame, scored by center distance over radius (a
// spot whose cap cone misses the box's sphere: the largest float),
// stable sorted; as many as reach the box (8 at most) are kept, each but
// the first faded by its neighbours' scores.
void fvSelectLights(vec3 center, float W[12]) {
    fvLightCount[0] = 0u;
    fvLightCount[1] = 0u;
    if (uLocalLights.x == 0u) return;
    precise vec3 half_ = vec3((abs(W[0]) * uLocalHalf.x + abs(W[1]) * uLocalHalf.y) + abs(W[2]) * uLocalHalf.z,
                              (abs(W[3]) * uLocalHalf.x + abs(W[4]) * uLocalHalf.y) + abs(W[5]) * uLocalHalf.z,
                              (abs(W[6]) * uLocalHalf.x + abs(W[7]) * uLocalHalf.y) + abs(W[8]) * uLocalHalf.z);
    float gx = (center.x - uLocalGridFrame.x) * uLocalGridFrame.z, gz = (center.z - uLocalGridFrame.y) * uLocalGridFrame.z;
    if (!(gx >= 0.0) || !(gz >= 0.0)) return;
    uint cx = uint(gx), cz = uint(gz);
    if (cx >= uLocalGrid.x || cz >= uLocalGrid.y) return;
    uint cell = uLocalLights.y + cz * uLocalGrid.x + cx;
    // Per kind its first nine (sorted): scores and records; how many were
    // tested, and how many reach.
    float scores[18];
    uint records[18];
    uint kept[2] = uint[2](0u, 0u), sizes[2] = uint[2](0u, 0u), hits[2] = uint[2](0u, 0u);
    for (uint e = ll[cell]; e < ll[cell + 1u]; ++e) {
        uint k = ll[uLocalLights.z + e];
        if (((t[uLocalLights.w + k / 32u] >> (k % 32u)) & 1u) == 0u) continue;
        uint record = k * 20u;
        vec3 position = fvLL3(record, 0u);
        float radius = fvLL(record, 3u);
        precise vec3 delta = abs(position - center);
        precise vec3 box = half_ + vec3(radius);
        if (delta.x > box.x || delta.y > box.y || delta.z > box.z) continue;
        bool spot = ll[record + 7u] != 0u;
        precise vec3 d = position - center;
        precise float squared = (d.x * d.x + d.y * d.y) + d.z * d.z;
        float distance = fvSqrtRn(squared);
        bool reaches = distance < fvLL(record, 17u);
        if (reaches && spot) reaches = fvSpotReaches(record, center, uLocalBox.w);
        float score = spot && !reaches ? uintBitsToFloat(0x7f7fffffu) : fvDivRn(distance, radius);
        uint kind = spot ? 1u : 0u;
        ++sizes[kind];
        if (reaches) ++hits[kind];
        uint n = kept[kind], at = n;
        while (at > 0u && score < scores[kind * 9u + at - 1u]) --at;
        if (at < 9u) {
            for (uint i = min(n, 8u); i > at; --i) {
                scores[kind * 9u + i] = scores[kind * 9u + i - 1u];
                records[kind * 9u + i] = records[kind * 9u + i - 1u];
            }
            scores[kind * 9u + at] = score;
            records[kind * 9u + at] = record;
            kept[kind] = min(n + 1u, 9u);
        }
    }
    for (uint kind = 0u; kind < 2u; ++kind) {
        uint selected = min(8u, hits[kind]);
        fvLightCount[kind] = selected;
        for (uint i = 0u; i < selected; ++i) {
            uint s = kind * 9u + i;
            float fade = 1.0;
            if (i >= 1u && i + 1u < sizes[kind]) {
                precise float range = scores[s + 1u] - scores[s - 1u];
                precise float above = scores[s + 1u] - scores[s];
                fade = range <= 1e-5 ? 0.0 : fvFadeQuotient(above, range);
            }
            fvLightRecord[kind * 8u + i] = records[s];
            fvLightFade[kind * 8u + i] = fade;
        }
    }
}

void main() {
    uint block = gl_GlobalInvocationID.x + gl_GlobalInvocationID.y * gl_NumWorkGroups.x * 64u + uBlocks.z;
    if (block >= min(uBlocks.x == 0u ? w[46] : shade[uBlocks.x], uValues.y)) return;
    uint owner = shade[uValues.x + block];
    uint slot = owner >> 6u, part = owner & 63u;
    uint o = 256u + slot * 12u;
    vec3 position = vec3(uintBitsToFloat(w[o]), uintBitsToFloat(w[o + 1u]), uintBitsToFloat(w[o + 2u]));
    vec4 rotation = vec4(uintBitsToFloat(w[o + 4u]), uintBitsToFloat(w[o + 5u]), uintBitsToFloat(w[o + 6u]),
                         uintBitsToFloat(w[o + 7u]));
    // (The car's underground blend: its state kept each frame.)
    float blend = uintBitsToFloat(bits[uValues.w + (w[o + 3u] & 0xffffffu) * 2u + 1u]);
    // (The car's light box's center through its pose, as VehicleFrame's:
    // glm's matrix times a point, columns added in pairs.)
    mat4 pose = fvCarModel(position, rotation, mat4(1.0));
    precise vec4 boxCenter = (pose[0] * uLocalBox.x + pose[1] * uLocalBox.y) + (pose[2] * uLocalBox.z + pose[3]);
    uint draws = t[part * 2u], firstEntry = t[part * 2u + 1u];
    for (uint k = 0u; k < draws; ++k) {
        uint e = uValues.z * 2u + (firstEntry + k) * 4u;
        uint c = t[e], units = t[e + 1u], plan = t[e + 2u], offset = t[e + 3u];
        mat4 rest = mat4(fvC(c, 0u), fvC(c, 1u), fvC(c, 2u), fvC(c, 3u));
        vec4 animation = fvC(c, 61u);
        if (animation.x != 0.0) {
            uint car = w[o + 3u] & 0xffffffu, wheel = uint(animation.y);
            float spin = uintBitsToFloat(bits[uWheels.x + car * 8u + wheel]);
            float steer = uintBitsToFloat(bits[uWheels.x + car * 8u + 4u]);
            rest = fvAnimatedRest(rest, uint(animation.x), wheel, animation.z != 0.0, spin, steer,
                                  mat4(fvC(c, 62u), fvC(c, 63u), fvC(c, 64u), fvC(c, 65u)),
                                  mat4(fvC(c, 66u), fvC(c, 67u), fvC(c, 68u), fvC(c, 69u)),
                                  mat4(fvC(c, 70u), fvC(c, 71u), fvC(c, 72u), fvC(c, 73u)),
                                  mat4(fvC(c, 74u), fvC(c, 75u), fvC(c, 76u), fvC(c, 77u)));
        }
        float W[12];
        fvWorldPose(fvCarModel(position, rotation, rest), W);
        float V[12], P[16], S[16];
        for (uint i = 0u; i < 12u; ++i) V[i] = fvF(c, 16u + i);
        for (uint i = 0u; i < 16u; ++i) P[i] = fvF(c, 28u + i);
        for (uint i = 0u; i < 16u; ++i) S[i] = fvF(c, 64u + i);
        float MV[12], CLIP[16], INV[12], PR[16], CLOUDS[12];
        fvCompose(W, V, MV);
        fvProject(MV, P, CLIP);
        fvInverse(W, INV);
        if (fvF(c, 82u) != 0.0) fvProject(MV, S, PR);
        else PR = CLIP;
        {
            // CDx9ShaderKeeper::StaticCreate's cloud basis (NativeCloudUvGenerated).
            float basis[12] = float[12](0.0, -CLOUD_IS2, CLOUD_IS2, CLOUD_IS6X2, CLOUD_IS6, -CLOUD_IS6, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0);
            float generated[12];
            fvUvCompose(W, basis, generated);
            vec4 a = fvC(c, 25u), b = fvC(c, 26u);
            float transform[12] = float[12](a.x, a.y, 0.0, a.z, a.w, 0.0, 0.0, 0.0, 1.0, b.x, b.y, 0.0);
            fvUvCompose(generated, transform, CLOUDS);
        }
        bool lit = false;
        for (uint i = 0u; i < units; ++i) {
            uint entry = t[plan + i];
            uint kind = entry & 0xffu, r = (entry >> 8u) & 0xffu;
            vec4 v = vec4(0.0);
            if (kind == 0u) {
                v = vec4(CLIP[r * 4u], CLIP[r * 4u + 1u], CLIP[r * 4u + 2u], CLIP[r * 4u + 3u]);
            } else if (kind == 1u) {
                v = vec4(MV[r * 3u], MV[r * 3u + 1u], MV[r * 3u + 2u], MV[9u + r]);
            } else if (kind == 2u) {
                v = vec4(W[r * 3u], W[r * 3u + 1u], W[r * 3u + 2u], W[9u + r]);
            } else if (kind == 3u) {
                v = vec4(fvTransform(INV, fvC(c, 11u).xyz, true), 1.0);
            } else if (kind == 4u) {
                // (The light's pose's Z axis: its rows' third entries.)
                v = vec4(fvNormalize(fvTransform(INV, vec3(fvF(c, 50u), fvF(c, 53u), fvF(c, 56u)), false)), 1.0);
            } else if (kind == 5u) {
                vec4 fog = fvC(c, 15u);
                if (fog.x == 3.0) {
                    precise float a = -fog.y;
                    precise float far_ = fog.z + (-MV[11]);
                    precise vec4 f = vec4(a * MV[6], a * MV[7], a * MV[8], fog.y * far_);
                    v = f;
                } else {
                    precise vec4 f = vec4(fog.y * MV[6], fog.y * MV[7], fog.y * MV[8], fog.y * MV[11]);
                    v = f;
                }
            } else if (kind == 6u) {
                if (r < 2u) {
                    float scale = fvF(c, 80u + r);
                    for (uint column = 0u; column < 4u; ++column) {
                        precise float w_ = scale * PR[12u + column];
                        precise float shifted = w_ + (r == 1u ? -PR[4u + column] : PR[column]);
                        precise float value = shifted * 0.5;
                        v[column] = value;
                    }
                } else if (r == 3u) {
                    v = vec4(PR[12], PR[13], PR[14], PR[15]);
                }
            } else if (kind == 7u) {
                mat4 projection = fvGlmMul(mat4(fvC(c, 21u), fvC(c, 22u), fvC(c, 23u), fvC(c, 24u)), fvVisualToWorld(W));
                v = vec4(projection[0][r], projection[1][r], projection[2][r], projection[3][r]);
            } else if (kind == 8u) {
                v = r == 0u ? vec4(CLOUDS[0], CLOUDS[1], CLOUDS[2], CLOUDS[9]) : vec4(CLOUDS[3], CLOUDS[4], CLOUDS[5], CLOUDS[10]);
            } else if (kind == 9u) {
                vec4 row = fvC(c, 27u + r);
                if (uLight.x != 0u) {
                    // The car's own capture: its rows in the car's frame
                    // through its pose to the world, then into its block
                    // (a texel in: the clamp's).
                    uint capture = light[uLight.y + slot];
                    vec3 axis = row.xyz + 2.0 * cross(rotation.xyz, cross(rotation.xyz, row.xyz) + rotation.w * row.xyz);
                    row = vec4(axis, row.w - dot(axis, position));
                    // (The block holds the atlas's texels from the cell's
                    // first column and last row of the level's, less one.)
                    float origin = r == 0u ? float((capture % uLight.z) * uint(uLightBlock.y) + 1u)
                                           : float((capture / uLight.z) * uint(uLightBlock.y) + 1u) - uLightBlock.w;
                    row = row * (uLightBlock.x * uLightBlock.z) + vec4(0.0, 0.0, 0.0, origin * uLightBlock.z);
                }
                v = fvGlmRowMul(row, fvVisualToWorld(W));
            } else if (kind == 10u || kind == 11u || kind == 12u || (kind >= 21u && kind <= 23u)) {
                // The car's own local lights (LocalLights): the count, and
                // per slot its colour (the program's last slot faded), its
                // position (and W) and direction (and cos outer) in the
                // visual; slots past the lights as the CPU's empty ones.
                if (!lit) {
                    fvSelectLights(boxCenter.xyz, W);
                    lit = true;
                }
                uint slots = (entry >> 16u) & 0xffu;
                if (kind == 21u) {
                    v = uintBitsToFloat(uvec4(min(fvLightCount[r], slots), 0u, 1u, 0u));
                } else {
                    uint type = kind == 10u || kind == 22u ? 0u : 1u;
                    bool shown = r < fvLightCount[type];
                    uint record = shown ? fvLightRecord[type * 8u + r] : 0u;
                    if (kind >= 22u) {
                        vec4 color = shown ? vec4(fvLL3(record, 8u), fvLL(record, 11u)) : vec4(0.0);
                        if (r + 1u == slots) {
                            precise vec4 faded = (shown ? fvLightFade[type * 8u + r] : 1.0) * color;
                            color = faded;
                        }
                        v = color;
                    } else if (kind == 12u) {
                        v = vec4(fvTransform(INV, shown ? fvLL3(record, 4u) : vec3(0.0), false), shown ? fvLL(record, 13u) : 0.0);
                    } else {
                        v = vec4(fvTransform(INV, shown ? fvLL3(record, 0u) : vec3(0.0), true), shown ? fvLL(record, 12u) : 0.0);
                    }
                }
            } else if (kind == 24u) {
                // GbxHemiWorldToEye: the car's basis's row r (right, up,
                // forward).
                uint at = uHemi.y + hh[uHemi.x + slot] * 268u + 1u + r * 3u;
                v = vec4(uintBitsToFloat(hh[at]), uintBitsToFloat(hh[at + 1u]), uintBitsToFloat(hh[at + 2u]), 0.0);
            } else if (kind == 25u) {
                // GbxHemiWorldToEye_MapHemiSpec (TcHemiSpec = uv * xy + wz):
                // the local car's cell's (0.5, -0.5, 0.5, 0) moved to the
                // car's block's cell.
                float block = uHemiAtlas.x + 2.0;
                uint index = hh[uHemi.x + slot];
                float x = float(index % uHemi.z) * block + 1.0, y = float(index / uHemi.z) * block + 1.0;
                v = vec4(uHemiAtlas.x / uHemiAtlas.y, -uHemiAtlas.x / uHemiAtlas.z, (y + uHemiAtlas.x) / uHemiAtlas.z,
                         x / uHemiAtlas.y);
            } else if (kind == 13u) {
                v = vec4(MV[6], MV[7], MV[8], MV[11]);
            } else if (kind == 14u) {
                // (LeftMultiply: three products, then the translation.)
                vec4 z = fvC(c, 53u);
                precise float z0 = (MV[0] * z.x + MV[3] * z.y) + MV[6] * z.z;
                precise float z1 = (MV[1] * z.x + MV[4] * z.y) + MV[7] * z.z;
                precise float z2 = (MV[2] * z.x + MV[5] * z.y) + MV[8] * z.z;
                precise float z3 = ((MV[10] * z.y + MV[9] * z.x) + MV[11] * z.z) + z.w;
                v = vec4(z0, z1, z2, z3);
            } else if (kind == 15u) {
                // GameUnder (173, 174) from the car's blend.
                precise float doubled = blend + blend;
                precise float shifted = doubled + -1.0;
                precise float opened = 1.0 + -doubled;
                float fade = fvSaturate(abs(shifted));
                v = r == 0u ? vec4(fvSaturate(blend), fade, fvSaturate(opened), fvSaturate(shifted))
                            : vec4(fade, fade, fade, fvSaturate(blend));
            } else if (kind == 16u) {
                // The underground parts' ProjectorAdd: 1 - blend.
                precise float add = 1.0 - blend;
                v = vec4(0.0, 0.0, 0.0, add);
            } else if (kind == 17u) {
                // Their Ambient: the scene's toward the program's over the blend.
                vec4 under = fvC(c, 54u);
                precise float ambient = under.x + (under.y - under.x) * blend;
                v = vec4(ambient, ambient, ambient, 1.0);
            } else if (kind == 18u) {
                // A layer's generated coordinates (TextureProjection): its
                // generation in bits 16-23, the half transform in bit 24.
                uint generation = (entry >> 16u) & 0xffu;
                float projection[12];
                if (generation == 3u) {
                    fvCompose(W, float[12](1.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0), projection);
                } else if (generation == 4u) {
                    fvCompose(W, float[12](1.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0), projection);
                } else if (generation == 17u) {
                    // LightProjection(world, the sun's pose, flipped depth):
                    // no translation.
                    for (uint row = 0u; row < 3u; ++row)
                        for (uint column = 0u; column < 3u; ++column) {
                            float l0 = fvF(c, 48u + row), l1 = fvF(c, 51u + row), l2 = fvF(c, 54u + row);
                            if (row == 2u) { l0 = -l0; l1 = -l1; l2 = -l2; }
                            precise float value = (l0 * W[column] + l1 * W[3u + column]) + l2 * W[6u + column];
                            projection[row * 3u + column] = value;
                        }
                    projection[9] = 0.0;
                    projection[10] = 0.0;
                    projection[11] = 0.0;
                } else if (generation == 12u) {
                    float clouds[12];
                    for (uint k = 0u; k < 12u; ++k) clouds[k] = fvF(c, 220u + k);
                    fvCompose(W, clouds, projection);
                } else {
                    float rotation[12] = W;
                    rotation[9] = 0.0;
                    rotation[10] = 0.0;
                    rotation[11] = 0.0;
                    if (((entry >> 24u) & 1u) != 0u)
                        fvCompose(rotation, float[12](0.5, 0.0, 0.0, 0.0, 0.5, 0.0, 0.0, 0.0, 1.0, 0.5, 0.5, 0.0), projection);
                    else
                        projection = rotation;
                }
                v = vec4(projection[r * 3u], projection[r * 3u + 1u], projection[r * 3u + 2u], projection[9u + r]);
            } else if (kind == 19u) {
                // Fog_VisualToHeight: the visual's second row and Y, scaled, translated.
                vec4 height = fvC(c, 58u);
                precise vec4 scaled = vec4(W[3], W[4], W[5], W[10]) * height.x;
                precise float translated = height.y + scaled.w;
                v = vec4(scaled.xyz, translated);
            } else if (kind == 20u) {
                // A unit holding the skin's texture index (the words in
                // bits 16-19): the car's skin's in place of the own's.
                uint skin = w[o + 11u] >> 8u;
                uint mask = (entry >> 16u) & 0xfu;
                uint unit = c + (59u + r) * 4u;
                uvec4 words = uvec4(t[unit], t[unit + 1u], t[unit + 2u], t[unit + 3u]);
                if (skin != 0u && skin <= uSkins.y) {
                    uint index = t[uSkins.x + skin - 1u];
                    for (uint k = 0u; k < 4u; ++k)
                        if ((mask & (1u << k)) != 0u) words[k] = index;
                }
                v = uintBitsToFloat(words);
            }
            values[uBlocks.y + block * uBlocks.w + offset + i] = v;
        }
    }
}
)glsl";

// The crowd variant's declarations (both programs): the blocks the values
// kernel filled.
constexpr const char *Declarations = R"glsl(
layout(std430) readonly buffer FvCrowdValues { vec4 fvCrowdValues[]; };
)glsl";

// The crowd variant's vertex functions: the instance's block, found from
// its car and the draw's part.
constexpr const char *Loader = R"glsl(
uniform uvec4 fvCrowdPart;  // the part's slot (units), the draw lists' first word, the part, its first register | a block's registers << 16
layout(std430) readonly buffer FvCrowdWork { uint fvCrowdWork[]; };
layout(std430) readonly buffer FvCrowdLists { uint fvCrowdLists[]; };
// The instance's registers' first value (none: the frame had no room for
// the car's block; its clip rows are then zero and nothing draws).
uint fvCrowdValueBase() {
    uint slot = fvCrowdLists[fvCrowdPart.y + uint(gl_BaseInstanceARB + gl_InstanceID)];
    uint o = 256u + slot * 12u;
    uint low = fvCrowdWork[o + 8u], high = fvCrowdWork[o + 9u], base = fvCrowdWork[o + 10u];
    if (base == 0xffffffffu) return 0xffffffffu;
    uint part = fvCrowdPart.z;
    uint below = part < 32u ? bitCount(low & ((1u << part) - 1u)) : bitCount(low) + bitCount(high & ((1u << (part - 32u)) - 1u));
    return (base + below) * (fvCrowdPart.w >> 16u) + (fvCrowdPart.w & 0xffffu);
}
)glsl";

// The crowd glass variant's vertex functions (crowd_glass.cpp): each
// instance a sorted glass entry, its part's slot and its block its own.
constexpr const char *GlassLoader = R"glsl(
uvec4 fvCrowdPart;  // the entry's part's slot (units), -, -, its first register
uniform uvec4 fvCrowdGlass[8];  // per glass part: its slot, -, -, its first register | a block's registers << 16
uniform uvec4 fvCrowdGlassAt;   // the sorted entries' word (in the lists), the entries' first register
layout(std430) readonly buffer FvCrowdWork { uint fvCrowdWork[]; };
layout(std430) readonly buffer FvCrowdLists { uint fvCrowdLists[]; };
uint fvCrowdValueBase() {
    uint entry = uint(gl_BaseInstanceARB + gl_InstanceID);
    fvCrowdPart = fvCrowdGlass[fvCrowdLists[fvCrowdGlassAt.x + entry * 3u + 1u] & 7u];
    return fvCrowdGlassAt.y + entry * (fvCrowdPart.w >> 16u) + (fvCrowdPart.w & 0xffffu);
}
)glsl";

}  // namespace foreverviewer::crowd_glsl
