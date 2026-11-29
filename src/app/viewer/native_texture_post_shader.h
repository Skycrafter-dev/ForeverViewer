#pragma once

#include "app/viewer/native_deferred_unit_half_export.h"

namespace foreverviewer {

inline const char *NativeTexturePostVertexShader() {
    return R"glsl(#version 400 core
layout(location=0) in vec4 position;
layout(location=1) in vec2 uv0;
layout(location=2) in vec2 uv1;
layout(location=3) in vec2 uv2;
layout(location=4) in vec2 uv3;
layout(location=5) in vec2 uv4;
out vec2 coords[5];
void main() {
    gl_Position = vec4(position.x, -position.y, position.zw);
    coords[0] = uv0; coords[1] = uv1; coords[2] = uv2;
    coords[3] = uv3; coords[4] = uv4;
}
)glsl";
}

// StdShader36 and the BlurHV 1..4-sample programs. The audited native GPU
// graph contracts each multiply-add and exports through binary16 RTZ before
// attachment conversion/blending. Sources are finite nonnegative RGBA8.
inline std::string NativeTexturePostFragmentShader(bool gutter) {
    std::string source = "#version 400 core\n" + NativeDeferredUnitHalfExportShader() + R"glsl(
in vec2 coords[5];
uniform sampler2D uSource;
uniform vec4 uWeights;
out vec4 color;
void main() {
    vec4 value;
)glsl";
    if (gutter) source += R"glsl(
    vec4 down = texture(uSource, coords[2]);
    vec4 right = texture(uSource, coords[1]);
    vec4 left = texture(uSource, coords[3]);
    vec4 up = texture(uSource, coords[4]);
    vec4 center = texture(uSource, coords[0]);
    precise float weight = ((down.a + right.a) + left.a) + up.a;
    vec3 sum = down.rgb * down.a;
    sum = fma(right.rgb, vec3(right.a), sum);
    sum = fma(left.rgb, vec3(left.a), sum);
    sum = fma(up.rgb, vec3(up.a), sum);
    value = center;
    if (center.a < 0.9 && weight > 0.9)
        value = vec4(sum * (1.0 / weight), 1.0);
)glsl";
    else source += R"glsl(
    value = texture(uSource, coords[0]) * uWeights.x;
    value = fma(texture(uSource, coords[1]), vec4(uWeights.y), value);
    value = fma(texture(uSource, coords[2]), vec4(uWeights.z), value);
    value = fma(texture(uSource, coords[3]), vec4(uWeights.w), value);
)glsl";
    source += R"glsl(
    value = clamp(value, 0.0, 1.0);
    color = vec4(nativeHalfUnitRtz(value.r, 0.0), nativeHalfUnitRtz(value.g, 0.0),
            nativeHalfUnitRtz(value.b, 0.0), nativeHalfUnitRtz(value.a, 0.0));
}
)glsl";
    return source;
}

} // namespace foreverviewer
