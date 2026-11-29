#pragma once

#include "native_shadow_caster_export.h"

#include <string>

namespace foreverviewer {

// StdGpuV GeomToDepthRange and StdGpuP GeomToDepthBias[_Alpha01], recovered from
// the native generator and qualified AMD graphics programs. Position sums
// are invariant/unfused; the separate depth varying follows fused Y/X/Z.
inline std::string NativeShadowCasterVertexShader(bool alphaTest) {
    std::string source = R"glsl(#version 450 core
invariant gl_Position;
layout(location=0) in vec4 position;
uniform vec4 nativeVertex[5];
out float shadowDepth;
vec4 nativeProduct(vec4 a, vec4 b) {
    precise vec4 value = mix(a, vec4(0.0), equal(b, vec4(0.0))) *
                        mix(b, vec4(0.0), equal(a, vec4(0.0)));
    return value;
}
float nativePosition(vec4 row) {
    precise vec4 product = nativeProduct(position, row);
    precise float xy = product.x + product.y;
    precise float xyz = xy + product.z;
    precise float result = xyz + product.w;
    return result;
}
float nativeDepth(vec4 row) {
    vec4 a = mix(position, vec4(0.0), equal(row, vec4(0.0)));
    vec4 b = mix(row, vec4(0.0), equal(position, vec4(0.0)));
    precise float offset = a.w * b.w;
    precise float y = fma(a.y, b.y, offset);
    precise float x = fma(a.x, b.x, y);
    precise float z = fma(a.z, b.z, x);
    return z;
}
)glsl";
    if (alphaTest) source += "layout(location=1) in vec2 texcoord;\nout vec2 alphaCoord;\n";
    source += R"glsl(void main() {
    gl_Position = vec4(nativePosition(nativeVertex[0]), nativePosition(nativeVertex[1]),
                       nativePosition(nativeVertex[2]), nativePosition(nativeVertex[3]));
    shadowDepth = nativeDepth(nativeVertex[4]);
)glsl";
    if (alphaTest) source += "    alphaCoord = texcoord;\n";
    return source + "}\n";
}

inline std::string NativeShadowCasterFragmentShader(bool alphaTest,
        NativeShadowCasterExport exportMode = NativeShadowCasterExport::Float32) {
    std::string source = "#version 450 core\n";
    if (alphaTest) source += R"glsl(in vec2 alphaCoord;
uniform sampler2D alphaMap;
)glsl";
    if (exportMode == NativeShadowCasterExport::FusedBiasRtzHalf)
        source += NativeShadowCasterHalfExportShader();
    source += R"glsl(in float shadowDepth;
uniform sampler2D slopeMap;
uniform float slopeCoordinateScale;
layout(location=0) out vec4 color;
void main() {
)glsl";
    // clip(alpha - DAlphaClipRef) lowers to a strict ordered comparison.
    // Retain rejected lanes for the subsequent implicit-LOD lookup. The
    // original shader has no memory side effects or helper-state queries.
    if (alphaTest) source += "    bool rejectAlpha = texture(alphaMap, alphaCoord).a < 0.2;\n";
    source += R"glsl(    precise float coordinate =
        (slopeCoordinateScale == 0.0 ? 0.0 : shadowDepth) *
        (shadowDepth == 0.0 ? 0.0 : slopeCoordinateScale);
)glsl";
    if (exportMode == NativeShadowCasterExport::FusedBiasRtzHalf)
        source += "    float depth = nativeShadowBiasRtz(texture(slopeMap, vec2(coordinate)).r, shadowDepth);\n";
    else source += "    precise float depth = texture(slopeMap, vec2(coordinate)).r + shadowDepth;\n";
    if (alphaTest) source += "    if (rejectAlpha) discard;\n";
    source += "    color = vec4(depth, 0.0, 0.0, 0.0);\n}\n";
    return source;
}

} // namespace foreverviewer
