#include "format/materials/bitmap_sampler_archive_codec.h"

#include "engine/core/classic_buffer.h"
#include "engine/core/fast_string.h"
#include "engine/rendering/native_bitmap_uv.h"
#include "engine/rendering/plug_bitmap.h"
#include "engine/resources/system_fid.h"
#include "format/archive/archive_class_ids.h"
#include "format/archive/system_archive_nod.h"

namespace TmnfFormat {
namespace {
u32 Natural(CSystemArchiveNod &archive) {
    unsigned long value = 0u;
    archive.ReadNatural(&value, 1u, 0);
    return static_cast<u32>(value);
}
bool Bitmap(CSystemArchiveNod &archive, CPlugBitmap *&bitmap) {
    CMwNod *node = bitmap;
    archive.DoNodPtr(node);
    if (!archive.Good()) return false;
    bitmap = dynamic_cast<CPlugBitmap *>(node);
    if (node == nullptr || bitmap != nullptr) return true;
    if (node->fid == nullptr && dynamic_cast<CSystemFid *>(node) == nullptr) {
        CMwNodRef<CMwNod> abandoned(node);
    }
    return false;
}
bool DiscardElements(CSystemArchiveNod &archive) {
    const u32 count = Natural(archive);
    const auto *buffer = archive.ArchiveBuffer();
    if (!archive.Good() || buffer == nullptr || buffer->GetCurOffset() > buffer->GetActualSize() ||
        count > 0x10000000u || count > (buffer->GetActualSize() - buffer->GetCurOffset()) / 20u) return false;
    archive.SkipData(count * 20u);
    return archive.Good();
}
}

bool BitmapSamplerArchiveCodec::IsChunk(const CPlugBitmapSampler &sampler, u32 chunk) {
    return (chunk >= TMNF_CLASS_CPlugBitmapSampler && chunk <= TMNF_CLASS_CPlugBitmapSampler + 8u) ||
            (dynamic_cast<const CPlugBitmapAddress *>(&sampler) != nullptr &&
             chunk >= TMNF_CLASS_CPlugBitmapAddress && chunk <= TMNF_CLASS_CPlugBitmapAddress + 9u) ||
            (dynamic_cast<const CPlugBitmapApply *>(&sampler) != nullptr &&
             chunk >= TMNF_CLASS_CPlugBitmapApply && chunk <= TMNF_CLASS_CPlugBitmapApply + 4u);
}

bool BitmapSamplerArchiveCodec::Sampler(CSystemArchiveNod &archive, CPlugBitmapSampler &sampler, u32 version) {
    if (version >= 2u) archive.DoId(sampler.samplerName_);
    CPlugBitmap *bitmap = sampler.Bitmap();
    if (!Bitmap(archive, bitmap)) return false;
    // MwDoNodRef, not SetBitmap: no defaults or owner notification during this read.
    sampler.bitmap_.MwSetNod(bitmap);
    auto &flags = sampler.samplerFlags_;
    if (version == 0u) {
        const u32 filter = Natural(archive), u = Natural(archive), v = Natural(archive);
        archive.DoData(&sampler.mipMapLodBias_, sizeof(float));
        flags = (flags & 0xfffe0600u) | ((filter & 3u) << 1u) |
                ((u & 3u) << 3u) | ((v & 3u) << 5u) | 0x600u;
    } else {
        archive.DoData(&flags, sizeof flags);
        archive.DoData(&sampler.mipMapLodBias_, sizeof(float));
        if (version <= 2u) flags = (flags & 0xfffe007fu) | 0x600u;
        else if (version == 3u) flags = (flags & 0xfffe00ffu) | 0x600u;
        else if (version == 4u) flags = (flags & 0xfffe03ffu) | 0x400u;
        else if (version == 5u) flags &= 0xfffe07ffu;
        else if (version == 6u) flags &= 0xfffe1fffu;
        if (version == 8u && sampler.IsBorderColorUsed()) sampler.borderColor_.value = Natural(archive);
    }
    return archive.Good();
}

bool BitmapSamplerArchiveCodec::Address(CSystemArchiveNod &archive, CPlugBitmapAddress &address, u32 version) {
    if (version == 0u) {
        CPlugBitmap *bitmap = nullptr;
        if (!Bitmap(archive, bitmap)) return false;
        address.SetBitmap(bitmap);
        return true;
    }
    if (version == 2u || version == 8u) {
        if (!DiscardElements(archive)) return false;
        if (version == 2u) return true;
    }
    if (version == 8u || version == 9u) {
        archive.DoData(&address.bumpEnvironmentScale_, sizeof(float));
        return archive.Good();
    }
    auto &uv = address.uvState_;
    if (version >= 6u) archive.DoData(&uv, sizeof uv);
    NativeBitmapUv::SetTexCoordIndex(uv, Natural(archive));
    if (version == 1u) {
        const bool enabled = Natural(archive) != 0u;
        if (!archive.Good()) return false;
        // Unlike the later mask, old true preserves an existing 3D matrix.
        address.EnableTexCoordTransfo(enabled, true);
    } else {
        unsigned char mask = 0u;
        archive.DoNat8(&mask, 1u, 0);
        if (!archive.Good()) return false;
        address.EnableTexCoordTransfo(false, true);
        if ((mask & 1u) != 0u) address.EnableTexCoordTransfo(true, true);
        if ((mask & 2u) != 0u) address.EnableTexCoordTransfo(true, false);
    }
    if (version <= 5u) {
        const bool legacySampler = version == 1u || version == 3u;
        const u32 filter = legacySampler ? Natural(archive) : 0u;
        const u32 mode = Natural(archive), local = Natural(archive);
        const u32 u = legacySampler ? Natural(archive) : 0u;
        const u32 v = legacySampler ? Natural(archive) : 0u;
        Natural(archive); Natural(archive);
        if (legacySampler) {
            archive.DoData(&address.mipMapLodBias_, sizeof(float));
            address.samplerFlags_ = (address.samplerFlags_ & 0xffffff81u) |
                    ((filter & 3u) << 1u) | ((u & 3u) << 3u) | ((v & 3u) << 5u);
        }
        // Native indexes the source table with the full old mode value.
        if (!archive.Good() || mode >= 24u) return false;
        uv = (uv & ~0x21ffu) | mode | ((local & 1u) << 8u);
    }
    if (!archive.Good() || (uv & 0xffu) >= 24u) return false;
    if (NativeBitmapUv::IsGeneratedSource(uv)) uv |= 0xf8000u;
    if (version >= 5u) {
        if (address.texCoordTransfo_) archive.DoData(address.texCoordTransfo_->data(), 6u * sizeof(float));
        if (address.texCoordMatrix_) archive.DoData(address.texCoordMatrix_->data(), 16u * sizeof(float));
        if (version <= 6u) uv &= ~0x2000u;
    }
    return archive.Good();
}

bool BitmapSamplerArchiveCodec::ReadChunk(CSystemArchiveNod &archive, CPlugBitmapSampler &sampler, u32 chunk) {
    if (archive.IsWriting() || archive.IsTextMode() || !archive.Good() || !IsChunk(sampler, chunk)) return false;
    if (chunk >= TMNF_CLASS_CPlugBitmapSampler) return Sampler(archive, sampler, chunk - TMNF_CLASS_CPlugBitmapSampler);
    if (chunk >= TMNF_CLASS_CPlugBitmapAddress)
        return Address(archive, static_cast<CPlugBitmapAddress &>(sampler), chunk - TMNF_CLASS_CPlugBitmapAddress);
    auto &apply = static_cast<CPlugBitmapApply &>(sampler);
    const u32 version = chunk - TMNF_CLASS_CPlugBitmapApply;
    if (version == 0u) {
        Natural(archive);
        apply.samplerName_.SetLocalName("Layer ?");
    } else if (version <= 2u) {
        CFastString name;
        archive.DoString(&name, 1u);
        Natural(archive);
        if (!archive.Good()) return false;
        apply.samplerName_.SetLocalName(name.Data());
        if (version == 2u) Natural(archive);
    } else if (version == 3u) {
        const u32 operation = Natural(archive), argument = Natural(archive);
        apply.textureOperation_ = (apply.textureOperation_ & ~0x38ffu) |
                (operation & 0xffu) | ((argument & 7u) << 11u);
    } else {
        archive.DoData(&apply.textureOperation_, sizeof(u32));
    }
    return archive.Good();
}
bool BitmapSamplerArchiveCodec::WriteChunk(CSystemArchiveNod &archive, CPlugBitmapSampler &sampler, u32 chunk) {
    if (!archive.IsWriting() || archive.IsTextMode() || !archive.Good() || !IsChunk(sampler, chunk)) return false;
    if (chunk == TMNF_CLASS_CPlugBitmapSampler + 8u) {
        archive.DoId(sampler.samplerName_);
        CMwNod *bitmap = sampler.Bitmap();
        archive.DoNodPtr(bitmap);
        archive.DoData(&sampler.samplerFlags_, sizeof(u32));
        archive.DoData(&sampler.mipMapLodBias_, sizeof(float));
        if (sampler.IsBorderColorUsed()) archive.DoData(&sampler.borderColor_.value, sizeof(u32));
    } else if (chunk == TMNF_CLASS_CPlugBitmapAddress + 7u) {
        auto &address = static_cast<CPlugBitmapAddress &>(sampler);
        if ((address.uvState_ & 0xffu) >= 24u) return false;
        archive.DoData(&address.uvState_, sizeof(u32));
        const unsigned long coordinate = static_cast<u32>(NativeBitmapUv::TexCoordIndex(address.uvState_));
        archive.WriteNatural(&coordinate, 1u, 0);
        unsigned char mask = (address.texCoordTransfo_ ? 1u : 0u) | (address.texCoordMatrix_ ? 2u : 0u);
        archive.DoNat8(&mask, 1u, 0);
        // 00897650 applies this even on save, after both UV words are emitted.
        if (NativeBitmapUv::IsGeneratedSource(address.uvState_)) address.uvState_ |= 0xf8000u;
        if (address.texCoordTransfo_) archive.DoData(address.texCoordTransfo_->data(), 6u * sizeof(float));
        if (address.texCoordMatrix_) archive.DoData(address.texCoordMatrix_->data(), 16u * sizeof(float));
    } else if (chunk == TMNF_CLASS_CPlugBitmapAddress + 9u) {
        auto &address = static_cast<CPlugBitmapAddress &>(sampler);
        archive.DoData(&address.bumpEnvironmentScale_, sizeof(float));
    } else if (chunk == TMNF_CLASS_CPlugBitmapApply + 4u) {
        auto &apply = static_cast<CPlugBitmapApply &>(sampler);
        archive.DoData(&apply.textureOperation_, sizeof(u32));
    } else return false;
    return archive.Good();
}
}  // namespace TmnfFormat
