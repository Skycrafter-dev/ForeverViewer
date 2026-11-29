#pragma once

#include "engine/rendering/plug_shader.h"
struct CSystemArchiveNod;

namespace TmnfFormat {
struct ShaderPassArchiveCodec {
    static bool WriteChunk(CSystemArchiveNod &archive, CPlugShaderPass &pass, u32 chunk);
    static bool IsChunk(u32 chunk);
    static bool ReadChunk(CSystemArchiveNod &archive, CPlugShaderPass &pass, u32 chunk);
    static bool OnNodLoaded(CSystemArchiveNod &archive, CPlugShaderPass &pass);
    static u32 RenderState(const CPlugShaderPass &pass);
    static const std::array<CPlugShaderPass::SArchivedPipeline, 2u> &Pipelines(const CPlugShaderPass &pass);
    static const std::vector<CMwId> &SamplerSkips(const CPlugShaderPass &pass);
};
}  // namespace TmnfFormat
