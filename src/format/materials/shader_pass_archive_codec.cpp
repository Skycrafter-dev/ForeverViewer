#include "format/materials/shader_pass_archive_codec.h"

#include <string_view>
#include "engine/core/classic_buffer.h"
#include "engine/core/fast_string.h"
#include "engine/resources/system_fid.h"
#include "engine/resources/plug_file_gpu.h"
#include "engine/resources/system_fid_file.h"
#include "format/archive/system_archive_nod.h"

namespace TmnfFormat {
namespace {
u32 Natural(CSystemArchiveNod &archive) {
    unsigned long value = 0u;
    archive.ReadNatural(&value, 1u, 0);
    return static_cast<u32>(value);
}
u32 Count(CSystemArchiveNod &archive, u32 minimumBytes) {
    const u32 count = Natural(archive);
    const auto *buffer = archive.ArchiveBuffer();
    if (!archive.Good() || buffer == nullptr || buffer->GetCurOffset() > buffer->GetActualSize() ||
        count > (buffer->GetActualSize() - buffer->GetCurOffset()) / minimumBytes) {
        archive.Fail(); return 0u;
    }
    return count;
}
bool Node(CSystemArchiveNod &archive, bool mustBeNull) {
    CMwNod *raw = nullptr;
    archive.DoNodPtr(raw);
    if (!archive.Good() || dynamic_cast<CSystemFid *>(raw) != nullptr) return false;
    if (raw == nullptr) return true;
    if (raw->fid != nullptr) return !mustBeNull;
    // Inline discarded objects have no owner. Until their graph lifetime is
    // supported, reject them before another non-owning archive slot can reuse
    // the temporary after its destruction. Cached external nodes stay owned
    // by their caller; an ignored legacy field must not release that owner.
    CMwNodRef<CMwNod> node(raw);
    return false;
}
bool ReadProgram(CSystemArchiveNod &archive, CMwNodRef<CPlugFileGPU> &owned) {
    CMwNod *raw = nullptr;
    archive.DoNodPtr(raw);
    if (!archive.Good() || dynamic_cast<CSystemFid *>(raw) != nullptr) return false;
    auto *gpu = dynamic_cast<CPlugFileGPU *>(raw);
    if (raw != nullptr && gpu == nullptr) {
        if (raw->fid == nullptr) { CMwNodRef<CMwNod> abandoned(raw); }
        return false;
    }
    owned.MwSetNod(gpu);
    return true;
}
bool Program(CSystemArchiveNod &archive, CPlugShaderPass &pass, unsigned long stage, bool &present) {
    CMwNodRef<CPlugFileGPU> gpu;
    if (!ReadProgram(archive, gpu)) return false;
    present = gpu != nullptr;
    pass.SetFileGpu(stage, gpu.Get());
    return true;
}
bool Values(CSystemArchiveNod &archive, PlugGpuFxState &pipeline) {
    const u32 values = Count(archive, 16u);
    if (!archive.Good()) return false;
    pipeline.values.resize(values);
    for (auto &value : pipeline.values) archive.DoData(value.data(), sizeof value);
    return archive.Good();
}
bool Metadata(CSystemArchiveNod &archive, PlugGpuFxState &pipeline) {
    const u32 loads = Count(archive, 20u);
    if (!archive.Good()) return false;
    pipeline.loads.resize(loads);
    for (auto &load : pipeline.loads) {
        archive.DoId(load.name);
        const u32 components = Natural(archive), vectors = Natural(archive);
        const u32 elements = Natural(archive), start = Natural(archive);
        // SPlugGpuLoadFx::Archive leaves the three non-archived bits intact.
        load.fields = (load.fields & 0x1c0u) | (components & 7u) | ((vectors & 7u) << 3u) |
                ((elements & 0x3ffu) << 9u) | (start << 19u);
    }
    return Values(archive, pipeline);
}
bool FilePipeline(CSystemArchiveNod &archive, CPlugShaderPass &pass, unsigned long stage,
                  CPlugShaderPass::SArchivedPipeline &pipeline) {
    pipeline.source = nullptr;
    bool present = pass.FileGpu(stage) != nullptr;
    if (Natural(archive) != 0u) {
        archive.DoFid(pipeline.source);
        if (pipeline.source == nullptr) {
            pass.SetFileGpu(stage, nullptr);
            present = false;
        }
    } else if (!Program(archive, pass, stage, present)) return false;
    return (present || pipeline.source != nullptr) ? Metadata(archive, pipeline) : archive.Good();
}
}

bool ShaderPassArchiveCodec::IsChunk(u32 chunk) {
    return chunk >= 0x09067000u && chunk <= 0x0906700au;
}
bool ShaderPassArchiveCodec::ReadChunk(CSystemArchiveNod &archive, CPlugShaderPass &pass, u32 chunk) {
    if (archive.IsWriting() || !archive.Good() || !IsChunk(chunk)) return false;
    const u32 version = chunk - 0x09067000u;
    if (version <= 5u || version == 8u) {
        if (version >= 2u && version != 8u) {
            const u32 source = Natural(archive), destination = Natural(archive);
            const u32 cull = version >= 3u ? Natural(archive) : 0u;
            const u32 mask = version == 2u ? 0xffu : 0x3ffu;
            pass.archivedRenderState_ = (pass.archivedRenderState_ & ~mask) |
                    (source & 15u) | ((destination & 15u) << 4u) | ((cull & 3u) << 8u);
        }
        bool present = false;
        if (version == 5u || version == 8u) {
            for (unsigned long stage = 0; stage < 2; ++stage) {
                if (!Program(archive, pass, stage, present)) return false;
                if (present && !Metadata(archive, pass.archivedPipelines_[stage])) return false;
            }
        } else {
            CMwNodRef<CPlugFileGPU> vertex, pixel;
            if (!ReadProgram(archive, vertex)) return false;
            if (version >= 1u && version <= 4u && !Node(archive, false)) return false;
            if (!ReadProgram(archive, pixel)) return false;
            pass.SetFileGpu(0u, vertex.Get());
            pass.SetFileGpu(1u, pixel.Get());
            if (pass.FileGpu(0u) != nullptr && !Values(archive, pass.archivedPipelines_[0u])) return false;
            if (version == 4u && pass.FileGpu(1u) != nullptr) {
                if (!Values(archive, pass.archivedPipelines_[1u])) return false;
                if (pass.FileGpu(1u)->IsReady())
                    pass.archivedPipelines_[1u].loads = pass.FileGpu(1u)->FxState().loads;
            }
        }
    } else if (version == 6u) {
        const u32 count = Count(archive, 4u);
        for (u32 i = 0u; i < count && archive.Good(); ++i)
            if (!Node(archive, false)) return false;
    } else if (version == 7u) {
        pass.archivedRenderState_ = Natural(archive);
    } else {
        const u32 count = Count(archive, 4u);
        if (!archive.Good()) return false;
        if (version == 10u) {
            pass.archivedSamplerSkips_.resize(count);
            for (auto &id : pass.archivedSamplerSkips_) archive.DoId(id);
        } else {
            constexpr std::string_view prefix = "DTwkVSkipMap_";
            for (u32 i = 0u; i < count && archive.Good(); ++i) {
                CMwId id; archive.DoId(id);
                const CFastString text = id.GetName();
                const std::string_view name(text.Data());
                if (name.substr(0u, prefix.size()) == prefix) {
                    CMwId sampler; sampler.SetLocalName(text.Data() + prefix.size());
                    pass.archivedSamplerSkips_.push_back(std::move(sampler));
                }
                // The native old-9 pixel-prefix branch interns its suffix but
                // does not append it to the pass's sampler-skip array.
            }
        }
        for (unsigned long stage = 0; stage < 2; ++stage)
            if (!FilePipeline(archive, pass, stage, pass.archivedPipelines_[stage])) return false;
    }
    return archive.Good();
}
bool ShaderPassArchiveCodec::OnNodLoaded(CSystemArchiveNod &archive, CPlugShaderPass &pass) {
    if (!archive.Good()) return false;
    pass.OnNodLoaded();
    return true;
}
u32 ShaderPassArchiveCodec::RenderState(const CPlugShaderPass &pass) { return pass.archivedRenderState_; }
const std::array<CPlugShaderPass::SArchivedPipeline, 2u> &ShaderPassArchiveCodec::Pipelines(const CPlugShaderPass &pass) {
    return pass.archivedPipelines_;
}
const std::vector<CMwId> &ShaderPassArchiveCodec::SamplerSkips(const CPlugShaderPass &pass) {
    return pass.archivedSamplerSkips_;
}
bool ShaderPassArchiveCodec::WriteChunk(CSystemArchiveNod &archive, CPlugShaderPass &pass, u32 chunk) {
    if (!archive.IsWriting() || !archive.Good()) return false;
    const auto natural = [&archive](u32 value) {
        const unsigned long wire = value;
        archive.WriteNatural(&wire, 1u, 0);
    };
    if (chunk == 0x09067006u) natural(0u);
    else if (chunk == 0x09067007u) natural(pass.archivedRenderState_);
    else if (chunk == 0x0906700au) {
        natural(static_cast<u32>(pass.archivedSamplerSkips_.size()));
        for (auto &id : pass.archivedSamplerSkips_) archive.DoId(id);
        for (u32 stage = 0u; stage < 2u; ++stage) {
            auto &pipeline = pass.archivedPipelines_[stage];
            auto *gpu = pass.FileGpu(stage);
            if (gpu != nullptr && gpu->IsRuntimeGenerated()) gpu = nullptr;
            // 008c9550 recomputes this field on save; a stale source FID is
            // not a fallback for an absent or transient program.
            pipeline.source = gpu != nullptr ? dynamic_cast<CSystemFidFile *>(gpu->fid) : nullptr;
            natural(pipeline.source != nullptr);
            if (pipeline.source != nullptr) archive.DoFid(pipeline.source);
            else { CMwNod *node = gpu; archive.DoNodPtr(node); }
            if (gpu == nullptr && pipeline.source == nullptr) continue;
            natural(static_cast<u32>(pipeline.loads.size()));
            for (auto &load : pipeline.loads) {
                archive.DoId(load.name);
                natural(load.fields & 7u);
                natural((load.fields >> 3u) & 7u);
                natural((load.fields >> 9u) & 0x3ffu);
                natural(load.fields >> 19u);
            }
            natural(static_cast<u32>(pipeline.values.size()));
            for (auto &value : pipeline.values) archive.DoData(value.data(), sizeof value);
        }
    } else return false;
    return archive.Good();
}
}  // namespace TmnfFormat
