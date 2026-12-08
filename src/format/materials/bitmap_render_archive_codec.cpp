#include "format/materials/bitmap_render_archive_codec.h"

#include <algorithm>

#include "engine/core/classic_buffer.h"
#include "engine/rendering/plug_bitmap.h"
#include "engine/resources/system_fid.h"
#include "format/archive/archive_class_ids.h"

namespace TmnfFormat {
namespace {
u32 Natural(CClassicArchive &archive, u32 value = 0u) {
    unsigned long wire = value;
    archive.DoNatural(&wire, 1u, 0);
    return static_cast<u32>(wire);
}
void Reference(CClassicArchive &archive, CMwNodRef<CMwNod> &reference) {
    CMwNod *node = reference.Get();
    archive.DoNodPtr(node);
    if (archive.Good() && !archive.IsWriting()) reference.MwSetNod(node);
}
bool Skippable(u32 chunk) {
    return chunk == 0x09086008u || chunk == 0x09089001u ||
            (chunk >= 0x09087005u && chunk <= 0x09087007u);
}
}

bool BitmapRenderArchiveCodec::IsChunk(const CPlugBitmapRender &render, u32 chunk) {
    return (chunk >= TMNF_CLASS_CPlugBitmapRender && chunk <= TMNF_CLASS_CPlugBitmapRender + 14u) ||
            (dynamic_cast<const CPlugBitmapRenderWater *>(&render) != nullptr &&
             chunk >= TMNF_CLASS_CPlugBitmapRenderWater && chunk <= TMNF_CLASS_CPlugBitmapRenderWater + 7u) ||
            (dynamic_cast<const CPlugBitmapRenderCubeMap *>(&render) != nullptr &&
             chunk >= TMNF_CLASS_CPlugBitmapRenderCubeMap && chunk <= TMNF_CLASS_CPlugBitmapRenderCubeMap + 4u) ||
            (dynamic_cast<const CPlugBitmapRenderCamera *>(&render) != nullptr &&
             chunk >= TMNF_CLASS_CPlugBitmapRenderCamera && chunk <= TMNF_CLASS_CPlugBitmapRenderCamera + 1u) ||
            (dynamic_cast<const CPlugBitmapRenderHemisphere *>(&render) != nullptr &&
             chunk >= TMNF_CLASS_CPlugBitmapRenderHemisphere && chunk <= TMNF_CLASS_CPlugBitmapRenderHemisphere + 1u) ||
            (dynamic_cast<const CPlugBitmapRenderLightOcc *>(&render) != nullptr &&
             chunk == TMNF_CLASS_CPlugBitmapRenderLightOcc) ||
            (dynamic_cast<const CPlugBitmapRenderLightFromMap *>(&render) != nullptr &&
             chunk >= TMNF_CLASS_CPlugBitmapRenderLightFromMap && chunk <= TMNF_CLASS_CPlugBitmapRenderLightFromMap + 1u) ||
            (dynamic_cast<const CPlugBitmapRenderSub *>(&render) != nullptr &&
             chunk == TMNF_CLASS_CPlugBitmapRenderSub);
}

std::vector<u32> BitmapRenderArchiveCodec::CurrentChunks(const CPlugBitmapRender &render) {
    std::vector<u32> chunks{0x09086003u, 0x09086008u, 0x0908600au, 0x0908600bu, 0x0908600cu, 0x0908600eu};
    if (dynamic_cast<const CPlugBitmapRenderWater *>(&render)) {
        chunks.push_back(0x09087005u); chunks.push_back(0x09087006u);
    } else if (dynamic_cast<const CPlugBitmapRenderCubeMap *>(&render)) {
        chunks.push_back(0x09088001u); chunks.push_back(0x09088002u); chunks.push_back(0x09088004u);
    } else if (dynamic_cast<const CPlugBitmapRenderCamera *>(&render)) {
        chunks.push_back(0x09089001u);
    } else if (dynamic_cast<const CPlugBitmapRenderHemisphere *>(&render)) {
        chunks.push_back(0x09058001u);
    } else if (dynamic_cast<const CPlugBitmapRenderLightOcc *>(&render)) {
        chunks.push_back(0x0909f000u);
    } else if (dynamic_cast<const CPlugBitmapRenderLightFromMap *>(&render)) {
        chunks.push_back(0x09021000u); chunks.push_back(0x09021001u);
    } else if (dynamic_cast<const CPlugBitmapRenderSub *>(&render)) {
        chunks.push_back(0x09091000u);
    }
    return chunks;
}

std::array<CMwNod *, 4> BitmapRenderArchiveCodec::References(const CPlugBitmapRender &render) {
    std::array<CMwNod *, 4> refs{render.reference_.Get(), render.clearBitmap_.Get(), nullptr, nullptr};
    if (auto *water = dynamic_cast<const CPlugBitmapRenderWater *>(&render)) {
        refs[2] = water->references_[0].Get(); refs[3] = water->references_[1].Get();
    } else if (auto *cube = dynamic_cast<const CPlugBitmapRenderCubeMap *>(&render)) refs[2] = cube->reference_.Get();
    else if (auto *occ = dynamic_cast<const CPlugBitmapRenderLightOcc *>(&render)) refs[2] = occ->source_.Get();
    else if (auto *sub = dynamic_cast<const CPlugBitmapRenderSub *>(&render)) refs[2] = sub->source_.Get();
    return refs;
}

void BitmapRenderArchiveCodec::Filter(CClassicArchive &archive, SPlugVisibleFilter &filter) {
    unsigned short tested = static_cast<unsigned short>(filter.testedCategories_);
    unsigned short selected = static_cast<unsigned short>(filter.selectedCategories_);
    archive.DoNat16(&tested, 1u, 0); archive.DoNat16(&selected, 1u, 0);
    if (!archive.IsWriting()) { filter.testedCategories_ = tested; filter.selectedCategories_ = selected; }
}

bool BitmapRenderArchiveCodec::Base(CClassicArchive &archive, CPlugBitmapRender &render, u32 version) {
    if (version == 2u || version == 3u) {
        if (version == 3u) Filter(archive, render.primaryFilter_);
        Filter(archive, render.secondaryFilter_);
    } else if (version == 8u) {
        render.archiveControl_ = Natural(archive, render.archiveControl_);
        render.sampleCount_ = Natural(archive, render.sampleCount_);
    } else if (version == 10u) archive.DoData(&render.renderDistance_, 4u);
    else if (version == 12u) Reference(archive, render.reference_);
    else if (version >= 13u) {
        archive.DoData(&render.nativeFlags_[1], 4u);
        if (version == 13u) render.nativeFlags_[1] |= 0x7800u;
    } else {
        render.clearColor_ = Natural(archive, render.clearColor_);
        u32 flags = render.nativeFlags_[0]; archive.DoData(&flags, 4u);
        CMwNod *node = render.clearBitmap_.Get();
        if (version != 0u) {
            archive.DoNodPtr(node);
            archive.DoData(&render.clearUV_.x, 4u); archive.DoData(&render.clearUV_.y, 4u);
        }
        if (!archive.Good()) return false;
        if (version <= 1u) {
            render.nativeFlags_[0] = (flags & 0xefc03fffu) | 0x28000780u;
            render.primaryFilter_.testedCategories_ = (flags >> 7u) & 255u;
            render.primaryFilter_.selectedCategories_ = (flags >> 15u) & 255u;
        } else if (version != 11u) {
            const u32 mode = (flags & 1u) ? 2u : (flags >> 1u) & 1u;
            render.nativeFlags_[0] = (flags & 0xff803ffcu) | ((flags >> 1u) & 0x003fc000u) | mode;
        } else render.nativeFlags_[0] = flags;
        if (version != 0u && !archive.IsWriting()) {
            auto *bitmap = dynamic_cast<CPlugBitmap *>(node);
            if (node != nullptr && bitmap == nullptr) {
                if (node->fid == nullptr && dynamic_cast<CSystemFid *>(node) == nullptr) {
                    CMwNodRef<CMwNod> abandoned(node);
                }
                return false;
            }
            render.BitmapClearSet(bitmap, render.clearUV_);
        }
        if (version >= 4u && version <= 6u) {
            render.nativeFlags_[0] &= 0xefc03fffu;
            render.nativeFlags_[0] |= version == 4u ? 0x28000780u : version == 5u ? 0x20000780u : 0x20000000u;
        } else if (version == 7u) render.nativeFlags_[0] |= 0x20000000u;
    }
    return archive.Good();
}

bool BitmapRenderArchiveCodec::Water(CClassicArchive &archive, CPlugBitmapRenderWater &render, u32 version) {
    const auto boolean = [&](u32 bit) {
        const bool enabled = Natural(archive, (render.waterFlags_ >> bit) & 1u) != 0u;
        if (!archive.IsWriting()) render.waterFlags_ = (render.waterFlags_ & ~(1u << bit)) | (static_cast<u32>(enabled) << bit);
    };
    if (version <= 5u) {
        // ArchiveFrustum preserves the raw 32-bit boolean, including non-1 true.
        archive.DoData(&render.frustum_.orthographic_, 4u);
        for (float &value : render.frustum_.values_) archive.DoData(&value, 4u);
        auto &iso = render.cameraTransform_;
        for (auto *vector : {&iso.rotation.basisX, &iso.rotation.basisY, &iso.rotation.basisZ, &iso.translation}) {
            archive.DoData(&vector->x, 4u); archive.DoData(&vector->y, 4u); archive.DoData(&vector->z, 4u);
        }
        if (version == 5u) archive.DoData(&render.waterFlags_, 4u);
        else { boolean(1u); if (!archive.IsWriting()) render.waterFlags_ |= 1u; }
        if (version >= 1u) {
            if (version != 5u) boolean(2u);
            archive.DoData(&render.minimumHeight_, 4u);
            if (version != 5u) boolean(3u);
            archive.DoData(&render.waveStep_, 4u);
        }
        if (version >= 2u && version != 5u) boolean(4u);
        if (version >= 3u) archive.DoData(&render.normalScaleX_, 4u);
        if (version == 4u) boolean(5u);
    } else if (version == 6u) archive.DoData(&render.normalScaleY_, 4u);
    else { Reference(archive, render.references_[0]); Reference(archive, render.references_[1]); }
    return archive.Good();
}

bool BitmapRenderArchiveCodec::CubeMap(CClassicArchive &archive, CPlugBitmapRenderCubeMap &render, u32 version) {
    if (version == 1u) archive.DoData(&render.cubeFlags_, 4u);
    else if (version == 0u || version == 2u) {
        render.faceCount_ = Natural(archive, render.faceCount_);
        archive.DoData(&render.nearPlane_, 4u); archive.DoData(&render.farPlane_, 4u);
        if (version == 2u) archive.DoData(&render.upAxis_, 4u);
    } else {
        Reference(archive, render.reference_);
        archive.DoData(&render.minimumExposure_, 4u);
        if (version == 4u) archive.DoData(&render.maximumExposure_, 4u);
    }
    return archive.Good();
}

bool BitmapRenderArchiveCodec::ArchiveChunk(CClassicArchive &archive, CPlugBitmapRender &render, u32 chunk) {
    if (!archive.Good() || archive.IsTextMode() || !IsChunk(render, chunk)) return false;
    if (archive.IsWriting()) {
        const auto chunks = CurrentChunks(render);
        if (std::find(chunks.begin(), chunks.end(), chunk) == chunks.end()) return false;
    }
    switch (chunk & 0xfffff000u) {
    case TMNF_CLASS_CPlugBitmapRender: return Base(archive, render, chunk - TMNF_CLASS_CPlugBitmapRender);
    case TMNF_CLASS_CPlugBitmapRenderWater: return Water(archive, static_cast<CPlugBitmapRenderWater &>(render), chunk - TMNF_CLASS_CPlugBitmapRenderWater);
    case TMNF_CLASS_CPlugBitmapRenderCubeMap: return CubeMap(archive, static_cast<CPlugBitmapRenderCubeMap &>(render), chunk - TMNF_CLASS_CPlugBitmapRenderCubeMap);
    case TMNF_CLASS_CPlugBitmapRenderCamera: return Camera(archive, static_cast<CPlugBitmapRenderCamera &>(render), chunk - TMNF_CLASS_CPlugBitmapRenderCamera);
    case TMNF_CLASS_CPlugBitmapRenderHemisphere: return Hemisphere(archive, static_cast<CPlugBitmapRenderHemisphere &>(render), chunk - TMNF_CLASS_CPlugBitmapRenderHemisphere);
    case TMNF_CLASS_CPlugBitmapRenderLightOcc: return LightOcc(archive, static_cast<CPlugBitmapRenderLightOcc &>(render));
    case TMNF_CLASS_CPlugBitmapRenderLightFromMap: {
        // Chunk 00 has no payload.
        if (chunk == TMNF_CLASS_CPlugBitmapRenderLightFromMap) return archive.Good();
        auto &light = static_cast<CPlugBitmapRenderLightFromMap &>(render);
        light.minimumAtlasGrid_ = Natural(archive, light.minimumAtlasGrid_);
        light.maximumAtlasGrid_ = Natural(archive, light.maximumAtlasGrid_);
        for (auto *range : {&light.objectYRange_, &light.rgbRange_, &light.ambientDiffuseRange_, &light.dynamicRange_})
            archive.DoData(range->data(), 8u);
        return archive.Good();
    }
    case TMNF_CLASS_CPlugBitmapRenderSub:
        Reference(archive, static_cast<CPlugBitmapRenderSub &>(render).source_);
        return archive.Good();
    default: return false;
    }
}

bool BitmapRenderArchiveCodec::Camera(CClassicArchive &archive, CPlugBitmapRenderCamera &render, u32 version) {
    // Legacy chunk 00 targets the base control word, not the camera flags.
    if (version == 0u) render.archiveControl_ = Natural(archive, render.archiveControl_);
    else archive.DoData(&render.cameraFlags_, 4u);
    return archive.Good();
}

bool BitmapRenderArchiveCodec::Hemisphere(CClassicArchive &archive, CPlugBitmapRenderHemisphere &render, u32 version) {
    const u32 layout = Natural(archive, render.layout_);
    archive.DoData(&render.radius_, 4u);
    if (version == 0u) render.layout_ = layout;
    else {
        archive.DoData(&render.underBlend_, 4u);
        // 008ccdd0 consumes six obsolete reals but always saves zeroes.
        std::array<float, 6> unused{};
        for (auto &value : unused) archive.DoData(&value, 4u);
        if (!archive.IsWriting()) {
            // Only layouts 0/1 are proven; native SetHemiLayout indexes an unchecked table.
            if (!archive.Good() || layout > 1u) return false;
            render.layout_ = layout;
        }
    }
    return archive.Good();
}

bool BitmapRenderArchiveCodec::LightOcc(CClassicArchive &archive, CPlugBitmapRenderLightOcc &render) {
    archive.DoData(&render.projectionExtent_, 4u);
    archive.DoData(&render.underBlend_, 4u);
    Reference(archive, render.source_);
    return archive.Good();
}

bool BitmapRenderArchiveCodec::FramedChunk(CClassicArchive &archive, CPlugBitmapRender &render, u32 chunk) {
    if (!Skippable(chunk)) return ArchiveChunk(archive, render, chunk);
    auto *buffer = archive.ArchiveBuffer();
    if (buffer == nullptr) return false;
    const u32 marker = Natural(archive, 0x534b4950u);
    const auto lengthOffset = buffer->GetCurOffset();
    const u32 size = Natural(archive);
    const auto start = buffer->GetCurOffset();
    if (!archive.Good() || marker != 0x534b4950u) return false;
    if (!archive.IsWriting() && (start > buffer->GetActualSize() || size > buffer->GetActualSize() - start)) return false;
    if (!ArchiveChunk(archive, render, chunk)) return false;
    const auto end = buffer->GetCurOffset();
    if (!archive.IsWriting()) return end - start == size;
    if (!buffer->IsSeekable()) return false;
    buffer->SetCurOffset(lengthOffset); Natural(archive, static_cast<u32>(end - start)); buffer->SetCurOffset(end);
    return archive.Good();
}
} // namespace TmnfFormat
