#pragma once

#include "engine/rendering/plug_shader.h"
struct CSystemArchiveNod;
struct CClassicArchive;
struct CClassicBufferMemory;

namespace TmnfFormat {
struct ShaderNodeArchiveCodec {
    using State = std::array<u32, 30>;
    static bool IsChunk(u32 chunk);
    static bool ReadChunk(CSystemArchiveNod &archive, CPlugShaderApply &shader, u32 chunk);
    static bool OnNodLoaded(CSystemArchiveNod &archive, CPlugShaderApply &shader);
    static State StateWords(const CPlugShaderApply &shader);
    static bool WriteChunk(CClassicArchive &archive, CPlugShaderApply &shader, u32 chunk);
    static bool WritesPasses(const CPlugShaderApply &shader);
    static bool WriteMemory(CClassicBufferMemory &buffer, CPlugShaderApply &shader);
    static std::unique_ptr<CPlugShaderApply> Duplicate(CPlugShaderApply &shader);

private:
    static bool ReadGraph(CSystemArchiveNod &archive, CPlugShaderApply &shader, u32 version);
    static bool ReadLayers(CSystemArchiveNod &archive, CPlugShaderApply &shader, u32 version);
    static bool RejectNode(CSystemArchiveNod &archive, CMwNod *node);
    static void Store(CPlugShaderApply &shader, const State &words);
};
}  // namespace TmnfFormat
