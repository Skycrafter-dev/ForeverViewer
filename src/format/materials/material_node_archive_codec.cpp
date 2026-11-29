#include "format/materials/material_node_archive_codec.h"

#include "format/archive/system_archive_nod.h"
#include "engine/core/classic_buffer.h"
#include "engine/resources/system_fid.h"
#include "format/materials/material_archive_schema.h"

namespace TmnfFormat {
namespace {
using Chunk = MaterialArchiveChunk;
u32 Natural(CSystemArchiveNod &archive) {
    unsigned long value = 0u;
    archive.ReadNatural(&value, 1u, 0);
    return static_cast<u32>(value);
}
u32 Count(CSystemArchiveNod &archive, u32 minimumBytes) {
    const u32 count = Natural(archive);
    const CClassicBuffer *buffer = archive.ArchiveBuffer();
    if (!archive.Good() || buffer == nullptr || buffer->GetCurOffset() > buffer->GetActualSize() ||
        count > (buffer->GetActualSize() - buffer->GetCurOffset()) / minimumBytes) {
        archive.Fail(); return 0u;
    }
    return count;
}
template <typename T>
bool Node(CSystemArchiveNod &archive, CMwNodRef<T> &reference) {
    CMwNod *raw = nullptr;
    archive.DoNodPtr(raw);
    if (!archive.Good() || dynamic_cast<CSystemFid *>(raw) != nullptr) {
        archive.Fail(); return false;
    }
    CMwNodRef<CMwNod> decoded(raw);
    T *typed = dynamic_cast<T *>(decoded.Get());
    if (!archive.Good() || (decoded != nullptr && typed == nullptr)) {
        archive.Fail(); return false;
    }
    reference.MwSetNod(typed);
    return true;
}
}

bool MaterialNodeArchiveCodec::ReadDevice(CSystemArchiveNod &archive,
        CPlugMaterial::SDeviceMat &record, u32 chunk) {
    if (archive.IsWriting() || !archive.Good()) return false;
    const auto kind = static_cast<Chunk>(chunk);
    if (!IsMaterialDeviceSetChunk(chunk) && kind != Chunk::Root &&
        kind != Chunk::DeviceSetsLegacyA && kind != Chunk::DeviceSetsLegacyB) return false;
    const bool modern = kind == Chunk::DeviceSetsWithShaderRefsAndFormats;
    unsigned short device = 0u, subdevice = 0u;
    unsigned char subbyte = 0u, quality = 0u;
    archive.DoNat16(&device, 1u, 0);
    if (modern) {
        archive.DoNat8(&subbyte, 1u, 0);
        archive.DoNat8(&quality, 1u, 0);
    } else {
        archive.DoNat16(&subdevice, 1u, 0);
        subbyte = static_cast<unsigned char>(subdevice);
    }
    if (!archive.Good() || device > PlugRenderDevice_PC3 || quality > PlugRenderQuality_VHigh) {
        archive.Fail(); return false;
    }
    record.renderDevice = {static_cast<EPlugRenderDevice>(device), subbyte,
                           static_cast<EPlugRenderQuality>(quality)};
    const bool isFid = kind == Chunk::DeviceSetsLegacyA ||
                      (kind != Chunk::Root && Natural(archive) != 0u);
    if (!archive.Good()) return false;
    if (isFid) {
        CSystemFid *fid = nullptr;
        archive.DoFid(fid);
        if (archive.Good()) record.SetActiveShaderSource(fid);
    } else {
        CMwNodRef<CPlugShader> shader;
        if (!Node(archive, shader)) return false;
        record.SetActiveShader(shader);
    }
    if (MaterialDeviceSetHasShaderRefs(chunk)) {
        for (u32 index = 0u; index < 2u; ++index) {
            CSystemFid *fid = nullptr;
            archive.DoFid(fid);
            if (archive.Good()) record.SetShaderSourceAt(index, fid);
        }
    } else if (kind != Chunk::Root) {
        record.SetShaderSourceAt(0u, record.ActiveShaderSource());
        record.SetShaderSourceAt(1u, record.ActiveShaderSource());
    }
    return archive.Good();
}

bool MaterialNodeArchiveCodec::ReadChunk(CSystemArchiveNod &archive,
        CPlugMaterial &material, u32 chunk) {
    if (archive.IsWriting() || !archive.Good() || !IsMaterialArchiveChunk(chunk)) return false;
    const auto kind = static_cast<Chunk>(chunk);
    if (IsMaterialSurfaceFlagsChunk(chunk)) {
        material.surfaceFlags_ = NormalizeMaterialSurfaceFlags(Natural(archive), chunk);
    } else if (kind == Chunk::FourByteLegacyPayload) {
        material.legacyArchiveField_ = Natural(archive);
    } else if (kind == Chunk::CustomMaterialRef) {
        CMwNodRef<CPlugMaterialCustom> custom;
        if (!Node(archive, custom)) return false;
        material.SetMaterialCustom(custom);
    } else if (kind == Chunk::MaterialFxRef || kind == Chunk::DiscardedCustomMaterialRef) {
        CMwNodRef<CMwNod> discarded;
        if (!Node(archive, discarded)) return false;
        // The native MaterialFX flag converters are not available yet. Never
        // accept a live FX graph and silently discard its render flags.
        if (kind == Chunk::MaterialFxRef && discarded != nullptr) return false;
    } else if (kind == Chunk::OldBitmapArray || kind == Chunk::OldGpuFxArrays) {
        const unsigned arrays = kind == Chunk::OldBitmapArray ? 1u : 2u;
        for (unsigned array = 0u; array < arrays; ++array) {
            const u32 count = Count(archive, 8u);
            for (u32 i = 0u; i < count && archive.Good(); ++i) {
                CMwId ignored;
                archive.DoId(ignored);
                Natural(archive);
                if (arrays == 1u) { CSystemFid *fid = nullptr; archive.DoFid(fid); }
                else archive.SkipData(16u);
            }
        }
    } else {
        if (IsMaterialDeviceSetChunk(chunk) && !Node(archive, material.materialModel)) return false;
        if (material.materialModel == nullptr || !IsMaterialDeviceSetChunk(chunk)) {
            const u32 count = Count(archive, 8u);
            if (!archive.Good()) return false;
            material.deviceMaterials.resize(count);
            for (auto &device : material.deviceMaterials) {
                if (!ReadDevice(archive, device, chunk)) return false;
            }
            if (MaterialDeviceSetHasFormats(chunk)) {
                const u32 formats = Count(archive, 4u);
                if (!archive.Good()) return false;
                material.archiveFormats_.resize(formats);
                for (u32 &format : material.archiveFormats_) format = Natural(archive);
            }
        }
    }
    return archive.Good();
}

const std::vector<CPlugMaterial::SDeviceMat> &MaterialNodeArchiveCodec::Devices(const CPlugMaterial &material) {
    return material.deviceMaterials;
}
u32 MaterialNodeArchiveCodec::SurfaceFlags(const CPlugMaterial &material) { return material.surfaceFlags_; }
u32 MaterialNodeArchiveCodec::LegacyField(const CPlugMaterial &material) { return material.legacyArchiveField_; }
const std::vector<u32> &MaterialNodeArchiveCodec::Formats(const CPlugMaterial &material) { return material.archiveFormats_; }
}  // namespace TmnfFormat
