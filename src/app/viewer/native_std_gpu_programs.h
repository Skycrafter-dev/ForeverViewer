#pragma once

#include <cstdint>

namespace foreverviewer {

// The game's generated "StdGpu" programs: the depth, face-normal, shadow,
// projector and raster programs its viewport builds from text it generates
// (pixel programs 00989dc0/009a6b70, vertex programs 00989b40/009a5230).
enum class NativeStdGpuStage { Vertex, Pixel };

struct NativeStdGpuProgram {
    NativeStdGpuStage stage;
    // The viewport table index and, for vertex programs, the variant flags
    // (1: the _Alpha01 variant with the alpha texture coordinate).
    std::uint32_t index;
    std::uint32_t flags;
    // Pixel programs' table names; the game files them as
    // Dx9\Media\Text\PHlsl\NAME.PHlsl.txt.
    const char *name;
    const char *text;
};

// The pixel table's order.
namespace NativeStdGpuPixel {
inline constexpr std::uint32_t TexelToDepth = 0u, GeomToDepthBias = 1u, GeomToDepth = 3u, GeomToDepthBlurF = 5u,
        GeomToMotionLenInvLen = 7u, GeomToDepthMotionMotionLen = 9u, GeomToDist2 = 11u, GeomToEyeLengthBias = 13u,
        GeomToFaceNormalInC = 14u, CopyConst = 16u, Projector2dBall = 17u, Projector2dBallNoDot = 19u,
        FlareCheckOccMap = 21u, ApplyShadowPssm1 = 22u, RasterGutter = 30u, RasterBlurHV1 = 31u,
        RasterCubeCopy = 35u, RasterCubeBlur15 = 36u;
// The _Alpha01 variant follows its base program in the table.
inline constexpr std::uint32_t Alpha01(std::uint32_t base) { return base + 1u; }
}

// The vertex programs the deferred pre-pass pairs with them (0099aa80).
namespace NativeStdGpuVertex {
inline constexpr std::uint32_t GeomToDepth = 3u, GeomToDepthMotionMotionLen = 4u, GeomToFaceNormalInC = 7u;
inline constexpr std::uint32_t Alpha01Flags = 1u;
}

const NativeStdGpuProgram *FindNativeStdGpuProgram(NativeStdGpuStage stage, std::uint32_t index,
                                                   std::uint32_t flags = 0u);

// The viewport's standard shaders (table +0x1294, built by 00998f40): the
// programs of each pass, by shader index (a pass without a vertex program
// takes the fixed-function vertex stage).
struct NativeStdShaderProgram {
    std::uint32_t shader;
    std::uint32_t pass;
    NativeStdGpuStage stage;
    const char *text;
};
namespace NativeStdShader {
// FogRender's water fog shaders: 26 + 4 * tiled + 2 * fixed-function vertex + alpha (NativeWaterFog::Shader).
inline constexpr std::uint32_t WaterFog = 26u;
}
const NativeStdShaderProgram *FindNativeStdShaderProgram(std::uint32_t shader, std::uint32_t pass,
                                                         NativeStdGpuStage stage);

} // namespace foreverviewer
