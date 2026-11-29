#include "format/materials/material_custom_node_archive_codec.h"

#include "engine/core/classic_buffer.h"
#include "engine/resources/system_fid_file.h"
#include "format/archive/system_archive_nod.h"
#include "format/materials/material_custom_gpu_parameter_archive_codec.h"
#include "format/materials/material_custom_shader_parameter_archive_codec.h"

namespace TmnfFormat {
namespace {
u32 Natural(CSystemArchiveNod &archive) {
    unsigned long value = 0;
    archive.ReadNatural(&value, 1u, 0);
    return static_cast<u32>(value);
}
u32 Count(CSystemArchiveNod &archive, u32 minimumBytes) {
    const u32 count = Natural(archive);
    const auto *buffer = archive.ArchiveBuffer();
    if (!archive.Good() || buffer == nullptr || buffer->GetCurOffset() > buffer->GetActualSize() ||
        count > (buffer->GetActualSize() - buffer->GetCurOffset()) / minimumBytes) {
        archive.Fail(); return 0;
    }
    return count;
}
u32 Nat16(CSystemArchiveNod &archive) {
    unsigned short value = 0;
    archive.DoNat16(&value, 1u, 0);
    return value;
}
}

bool MaterialCustomNodeArchiveCodec::IsChunk(u32 chunk) {
    return chunk >= 0x0903a000u && chunk <= 0x0903a00du;
}

std::vector<CSystemFid *> MaterialCustomNodeArchiveCodec::FunctionFids(const CPlugMaterialCustom &custom) {
    return custom.ArchivedFuncShaderFids();
}

std::array<u32, 5> MaterialCustomNodeArchiveCodec::StateWords(const CPlugMaterialCustom &custom) {
    const CPlugMaterialCustom::SParamShaderFlags parameter(custom.ShaderFlags(), custom.VisibleFilter(),
            custom.ShaderRequirement(), ShaderFlagsParameterAudience(), 0);
    auto words = MaterialCustomShaderParameterArchiveCodec::Encode(parameter);
    words[0] |= custom.archiveFlag31_ ? 0x80000000u : 0u;
    return words;
}

bool MaterialCustomNodeArchiveCodec::ReadChunk(CSystemArchiveNod &archive,
        CPlugMaterialCustom &custom, u32 chunk) {
    if (archive.IsWriting() || !archive.Good() || !IsChunk(chunk)) return false;
    const u32 version = chunk - 0x0903a000u;
    if (version == 5u || version == 9u || version == 11u || version == 13u) {
        auto words = StateWords(custom);
        words[0] = Natural(archive);
        if (version == 13u) words[1] = Natural(archive);
        if (version != 5u) { words[3] = Natural(archive); words[4] = Natural(archive); }
        if ((words[0] & 1u) != 0u) {
            const u32 tested = version <= 9u ? 0xffffu : Nat16(archive);
            words[2] = tested | (Nat16(archive) << 16u);
        }
        if (!archive.Good()) return false;
        const auto decoded = MaterialCustomShaderParameterArchiveCodec::Decode(words);
        custom.ShaderFlags() = decoded.shaderFlags;
        custom.VisibleFilter() = decoded.visibleFilter;
        custom.ShaderRequirement() = decoded.requirement;
        custom.archiveFlag31_ = (words[0] & 0x80000000u) != 0u;
    } else if (version == 0u || version == 3u || version == 6u) {
        const u32 count = Count(archive, 12u);
        if (!archive.Good()) return false;
        auto &bitmaps = custom.BitmapParameters(); bitmaps.resize(count);
        for (auto &bitmap : bitmaps) {
            archive.DoId(bitmap.samplerId);
            if (version == 3u) { CMwId ignored; archive.DoId(ignored); }
            Natural(archive);
            CSystemFid *fid = nullptr; archive.DoFid(fid);
            auto *file = dynamic_cast<CSystemFidFile *>(fid);
            if (!archive.Good() || (fid != nullptr && file == nullptr)) return false;
            bitmap.bitmapFid = file;
        }
    } else if (version == 12u) {
        const u32 count = Count(archive, 8u);
        if (!archive.Good()) return false;
        auto &skips = custom.SkipSamplerParameters(); skips.resize(count);
        for (auto &skip : skips) { archive.DoId(skip.samplerId); skip.skip = Natural(archive) != 0u; }
    } else if (version == 2u) {
        CMwNod *raw = nullptr; archive.DoNodPtr(raw);
        if (!archive.Good() || dynamic_cast<CSystemFid *>(raw) != nullptr) return false;
        CMwNodRef<CMwNod> node(raw);
        std::vector<CSystemFid *> functions;
        if (node != nullptr && node->fid != nullptr) functions.push_back(node->fid);
        custom.SetArchivedFuncShaderFids(std::move(functions));
    } else if (version == 4u) {
        const u32 count = Count(archive, 4u);
        if (!archive.Good()) return false;
        std::vector<CSystemFid *> functions(count);
        for (auto &fid : functions) archive.DoFid(fid);
        if (!archive.Good()) return false;
        custom.SetArchivedFuncShaderFids(std::move(functions));
    } else {
        const bool legacy = version == 1u || version == 7u;
        for (auto *parameters : {&custom.VertexGpuFxParameters(), &custom.PixelGpuFxParameters()}) {
            const u32 count = Count(archive, legacy ? 20u : version == 8u ? 12u : 16u);
            if (!archive.Good()) return false;
            parameters->resize(count);
            for (auto &parameter : *parameters) {
                CMwId id; archive.DoId(id); parameter.SetId(id);
                if (version == 1u) Natural(archive);
                const u32 components = legacy ? 1u : Natural(archive);
                const u32 registers = version == 10u ? Natural(archive) : 1u;
                const bool bit1 = !legacy && Natural(archive) != 0u;
                if (!archive.Good() || (version != 10u && parameter.RegisterCount() != 1u) ||
                    !MaterialCustomGpuParameterArchiveCodec::DecodeShape({components, registers, bit1}, parameter)) return false;
                const u32 columns = legacy ? 4u : components;
                for (u32 row = 0u; row < registers; ++row) {
                    archive.DoData(parameter.RegisterAt(row).data(), columns * sizeof(float));
                }
                parameter.SetDefault(version == 1u);
            }
        }
    }
    return archive.Good();
}
}  // namespace TmnfFormat
