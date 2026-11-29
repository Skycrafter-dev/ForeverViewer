#pragma once

#include "app/viewer/native_deferred_unit_half_export.h"

namespace foreverviewer {

// The captured RADV meta_resolve_fs averages F32 samples, then exports through
// v_cvt_pk_rtz_f16_f32. A GL blit does not specify that intermediate precision.
inline std::string NativeWaterResolveShader() {
    return "#version 430 core\n" + NativeDeferredUnitHalfExportShader() + R"glsl(
layout(local_size_x=8, local_size_y=8) in;
layout(binding=0) uniform sampler2DMS uSource;
layout(rgba8, binding=0) writeonly uniform image2D uDestination;
uniform int uSamples;
void main() {
    ivec2 pixel = ivec2(gl_GlobalInvocationID.xy);
    if (any(greaterThanEqual(pixel, textureSize(uSource)))) return;
    precise vec4 sum = texelFetch(uSource, pixel, 0);
    for (int sampleIndex = 1; sampleIndex < uSamples; ++sampleIndex)
        sum += texelFetch(uSource, pixel, sampleIndex);
    precise vec4 average = sum / float(uSamples);
    imageStore(uDestination, pixel, vec4(
            nativeHalfUnitRtz(average.r, 0.0), nativeHalfUnitRtz(average.g, 0.0),
            nativeHalfUnitRtz(average.b, 0.0), nativeHalfUnitRtz(average.a, 0.0)));
}
)glsl";
}

} // namespace foreverviewer
