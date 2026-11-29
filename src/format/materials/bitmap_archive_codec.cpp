#include "format/materials/bitmap_archive_codec.h"

#include "engine/core/classic_buffer.h"
#include "engine/core/fast_string.h"
#include "engine/rendering/plug_shader.h"
#include "engine/resources/system_fid.h"
#include "format/archive/archive_class_ids.h"

namespace TmnfFormat {
namespace {
constexpr u32 NodeEnd = 0xfacade01u;

u32 Natural(CClassicArchive &archive, u32 value = 0u, int mask = 0) {
    unsigned long wire = value;
    archive.DoNatural(&wire, 1u, mask);
    return static_cast<u32>(wire);
}

bool CountFits(CClassicArchive &archive, u32 count, u32 stride) {
    if (!archive.Good() || count > 0x10000000u) return false;
    if (archive.IsWriting()) return true;
    const auto *buffer = archive.ArchiveBuffer();
    return buffer != nullptr && buffer->GetCurOffset() <= buffer->GetActualSize() &&
            count <= (buffer->GetActualSize() - buffer->GetCurOffset()) / stride;
}

template<class T> bool Node(CClassicArchive &archive, T *&value) {
    CMwNod *node = value;
    archive.DoNodPtr(node);
    if (!archive.Good()) return false;
    value = dynamic_cast<T *>(node);
    if (node == nullptr || value != nullptr) return true;
    if (!archive.IsWriting() && node->fid == nullptr && dynamic_cast<CSystemFid *>(node) == nullptr) {
        CMwNodRef<CMwNod> abandoned(node);
    }
    return false;
}

u32 LegacyAddressFlags(u32 value) {
    // SetField 00840650/00840760: two old boolean pairs become U/V modes.
    return (value & 0xc1ffffffu) | ((value & 0x12000000u) != 0u ? 0x04000000u : 0u) |
            ((value & 0x24000000u) != 0u ? 0x10000000u : 0u) | ((value << 2u) & 0x20000000u);
}

bool SkipUnknown(CClassicArchive &archive, u32 chunk) {
    if (chunk == TMNF_CLASS_CMwNod) {
        CFastString ignored;
        archive.DoString(&ignored, 1u);
    } else {
        const u32 marker = Natural(archive), size = Natural(archive);
        if (!archive.Good() || marker != 0x534b4950u) return false;
        archive.SkipData(size);
    }
    return archive.Good();
}
}

bool BitmapArchiveCodec::IsChunk(u32 chunk) {
    return chunk >= TMNF_CLASS_CPlugBitmap && chunk <= TMNF_CLASS_CPlugBitmap + 0x24u;
}

bool BitmapArchiveCodec::IsShaderChunk(u32 chunk) {
    return chunk >= TMNF_CLASS_CPlugBitmapShader && chunk <= TMNF_CLASS_CPlugBitmapShader + 3u;
}

bool BitmapArchiveCodec::ArchiveShaderChunk(CClassicArchive &archive, CPlugBitmapShader &shader, u32 chunk) {
    if (!archive.Good() || archive.IsTextMode() || !IsShaderChunk(chunk)) return false;
    const u32 version = chunk - TMNF_CLASS_CPlugBitmapShader;
    if (version == 3u) return true;
    if (archive.IsWriting() && version != 2u) return false;
    if (version <= 1u) {
        CPlugShader *value = nullptr;
        if (!Node(archive, value)) return false;
        shader.SetShader(value);
        const u32 count = Natural(archive);
        if (!CountFits(archive, count, 4u)) return false;
        std::vector<CMwNodRef<CMwNod>> discarded;
        discarded.reserve(count);
        for (u32 i = 0u; i < count; ++i) {
            CMwNod *node = nullptr;
            archive.DoNodPtr(node);
            if (!archive.Good()) return false;
            discarded.emplace_back(node);
        }
        if (version == 0u) return archive.Good();
    } else {
        // 00589940 archives the FID, not the lazily cached shader node.
        archive.DoFid(shader.shaderFid_);
        if (!archive.Good()) return false;
        if (!archive.IsWriting() && shader.shader_ && shader.shader_->fid != shader.shaderFid_)
            shader.shader_.MwSetNod(nullptr);
    }
    CPlugBitmap *swap = shader.bitmapToSwap_.Get();
    if (!Node(archive, swap)) return false;
    // MwDoNodRef does not apply SetBitmapToSwap's image-dimension check.
    if (!archive.IsWriting()) shader.bitmapToSwap_.MwSetNod(swap);
    return archive.Good();
}

bool BitmapArchiveCodec::ShaderBody(CClassicArchive &archive, CPlugBitmapShader &shader) {
    if (archive.IsWriting()) {
        Natural(archive, TMNF_CLASS_CPlugBitmapShader + 2u, 1);
        if (!ArchiveShaderChunk(archive, shader, TMNF_CLASS_CPlugBitmapShader + 2u)) return false;
        Natural(archive, NodeEnd, 1);
        return archive.Good();
    }
    while (archive.Good()) {
        const u32 chunk = Natural(archive, 0u, 1);
        if (!archive.Good()) return false;
        if (chunk == NodeEnd) { shader.OnNodLoaded(); return true; }
        if (IsShaderChunk(chunk)) {
            if (!ArchiveShaderChunk(archive, shader, chunk)) return false;
        } else if (!SkipUnknown(archive, chunk)) return false;
    }
    return false;
}

bool BitmapArchiveCodec::PixelUpdate(CClassicArchive &archive, CPlugBitmap &bitmap, u32 version) {
    const auto kind = bitmap.PixelUpdateKind();
    if (kind == CPlugBitmap::PixelUpdate_Shader && version != 8u) {
        if (!bitmap.pixelUpdate_) return false;
        auto *payload = std::get_if<CMwNodRef<CPlugBitmapShader>>(&bitmap.pixelUpdate_->payload);
        if (payload == nullptr || !*payload) return false;
        if (version <= 0xau) {
            // The old path resolves an uncached FID through GetNod first.
            // Do not silently omit that load until its archive contract is ported.
            if (!(*payload)->shader_ && (*payload)->shaderFid_ != nullptr) return false;
            CPlugShader *shader = (*payload)->shader_.Get();
            if (!Node(archive, shader)) return false;
            // SetPixUpShader(null) retains the previous cached shader.
            if (!archive.IsWriting() && shader != nullptr) (*payload)->SetShader(shader);
        } else if (!ShaderBody(archive, **payload)) return false;
    } else if (kind == CPlugBitmap::PixelUpdate_Specular &&
               ((version >= 2u && version <= 5u) || version >= 0xbu)) {
        if (!bitmap.pixelUpdate_) return false;
        auto *payload = std::get_if<CPlugBitmap::CDynaSpecular>(&bitmap.pixelUpdate_->payload);
        if (payload == nullptr) return false;
        const u32 count = Natural(archive, static_cast<u32>(payload->subMaps.size()));
        if (!CountFits(archive, count, 16u)) return false;
        if (!archive.IsWriting()) payload->subMaps.resize(count);
        for (auto &category : payload->subMaps) {
            archive.DoData(&category.specularScaleR, 4u);
            archive.DoData(&category.specularScaleG, 4u);
            archive.DoData(&category.specularScaleB, 4u);
            archive.DoData(&category.shininess, 4u);
        }
    } else if (kind == CPlugBitmap::PixelUpdate_Unused && version >= 0x10u) {
        bitmap.opaquePixelUpdate_ = Natural(archive, bitmap.opaquePixelUpdate_, 1);
    }
    return archive.Good();
}

bool BitmapArchiveCodec::Image(CClassicArchive &archive, CPlugBitmap &bitmap, u32 version) {
    auto &flags = bitmap.nativeFlags_;
    const u32 oldKind = static_cast<u32>(bitmap.PixelUpdateKind());
    CPlugFileImg *image = bitmap.Image();
    if (!Node(archive, image)) return false;
    // Native does not pin inline references. Clean up an unadopted zero-ref
    // node on failure without changing refcounts during archive callbacks.
    const auto abandon = [&archive](CPlugFileImg *node) {
        if (node != nullptr && !archive.IsWriting() && node->fid == nullptr) {
            CMwNodRef<CPlugFileImg> abandoned(node);
        }
    };
    std::unique_ptr<CPlugFileImg, decltype(abandon)> incoming(image, abandon);
    if (dynamic_cast<CPlugFileVideo *>(image) != nullptr) return false;
    if (version == 7u) {
        const u32 usage = Natural(archive), cube = Natural(archive), update = Natural(archive);
        const u32 depth = Natural(archive), mip = Natural(archive);
        std::array<u32, 7> booleans;
        for (auto &value : booleans) value = Natural(archive);
        archive.DoData(&bitmap.mipMapLowerAlpha_, 4u);
        archive.DoData(&bitmap.bumpScaleFactor_, 4u);
        if (usage == 3u) Natural(archive);
        if (!archive.Good()) return false;
        bitmap.SetImage(incoming.release());
        bitmap.SetUsage(static_cast<CPlugBitmap::EUsage>(usage));
        if (update == 1u) bitmap.SetPixelUpdate(static_cast<CPlugBitmap::EPixelUpdate>(6u), nullptr);
        else if (update == 2u) bitmap.SetPixelUpdate(CPlugBitmap::PixelUpdate_Specular, nullptr);
        bitmap.SetWantedColorDepth(static_cast<CPlugBitmap::EColorDepth>(depth));
        bitmap.SetMipMapping(mip != 0u);
        constexpr u32 bits[]{21u, 22u, 23u, 24u, 26u, 28u, 29u};
        u32 legacy = 0x40000000u | (cube != 0u ? 0x80000u : 0u);
        for (unsigned i = 0u; i < booleans.size(); ++i) if (booleans[i] != 0u) legacy |= 1u << bits[i];
        flags[0] = (flags[0] & 0xc017ffffu) | legacy;
        return true;
    }
    const bool oldFlags = version <= 0xcu;
    if (oldFlags) {
        std::array<u32, 2> input{};
        const bool twoWords = (version >= 4u && version <= 5u) || version >= 0xbu;
        archive.DoData(input.data(), twoWords ? 8u : 4u);
        flags[0] = version == 0xcu ? input[0] : LegacyAddressFlags(input[0]);
        flags[1] = 0x1e440001u | (twoWords ? input[1] & 0x3000u : 0u);
    } else archive.DoData(flags.data(), 8u);
    archive.DoData(&bitmap.mipMapLowerAlpha_, 4u);
    archive.DoData(&bitmap.bumpScaleFactor_, 4u);
    if (version >= 0x12u) archive.DoData(&bitmap.mipMapLodBiasDefault_, 4u);
    if (version >= 0xfu) bitmap.borderColor_.value = Natural(archive, bitmap.borderColor_.value, 1);
    if (!archive.Good()) return false;
    switch (version) {
    case 0xdu: flags[1] = (flags[1] & 0x0183fffeu) | 0x1e440001u; break;
    case 0xeu: flags[1] = (flags[1] & 0x0187fffeu) | 0x1e400001u; break;
    case 0xfu: case 0x10u: case 0x11u: flags[1] = (flags[1] & 0x019ffffeu) | 0x1e400001u; break;
    case 0x12u: flags[1] = (flags[1] & 0x81fffffeu) | 0x1e000001u; break;
    case 0x13u: flags[1] = (flags[1] & 0x1ffffffeu) | 1u; break;
    case 0x14u: flags[1] = (flags[1] & 0x7ffffffeu) | 1u; break;
    case 0x15u: flags[1] |= 1u; break;
    default: break;
    }
    auto kind = bitmap.PixelUpdateKind();
    const auto restoreKind = [&]() { flags[0] = (flags[0] & ~0xff00u) | (oldKind << 8u); };
    if (!archive.IsWriting()) {
        if (version == 0u || (version >= 8u && version <= 0xau)) {
            flags[0] |= 0x40000000u;
            bitmap.SetImage(incoming.release());
            kind = bitmap.PixelUpdateKind();
            restoreKind();
            bitmap.SetPixelUpdate(kind, nullptr);
            return PixelUpdate(archive, bitmap, version);
        }
        if ((version >= 0x10u || kind == CPlugBitmap::PixelUpdate_Specular) && image == nullptr) return false;
        restoreKind();
        bitmap.SetImage(incoming.release());
        bitmap.SetPixelUpdate(kind, nullptr);
        if (version <= 0xfu) bitmap.SetImage(image);
    }
    if (version >= 0x10u && kind == CPlugBitmap::PixelUpdate_Render) {
        CPlugBitmapRender *render = bitmap.RenderPayload();
        if (!Node(archive, render)) return false;
        if (!archive.IsWriting()) bitmap.SetPixelUpdate(CPlugBitmap::PixelUpdate_Render, render);
    } else {
        if (version >= 0x10u) bitmap.SetPixelUpdate(kind, nullptr);
        if (!PixelUpdate(archive, bitmap, version)) return false;
    }
    if (!archive.IsWriting() && version >= 0x10u) bitmap.SetImage(image);
    return archive.Good();
}

bool BitmapArchiveCodec::ArchiveChunk(CClassicArchive &archive, CPlugBitmap &bitmap, u32 chunk) {
    if (!archive.Good() || archive.IsTextMode() || !IsChunk(chunk)) return false;
    const u32 version = chunk - TMNF_CLASS_CPlugBitmap;
    if (archive.IsWriting() && version != 0x19u && version != 0x1cu && version != 0x1eu &&
        version != 0x20u && version != 0x22u && version != 0x24u) return false;
    bitmap.nativeFlags_ = bitmap.NativeFlags();
    if ((version <= 0x15u && version != 6u) || version == 0x18u || version == 0x22u)
        return Image(archive, bitmap, version);
    auto &coord = bitmap.defaultTexCoord_;
    auto &flags = bitmap.nativeFlags_[2];
    switch (version) {
    case 6u: case 0x23u: break;
    case 0x16u: case 0x17u: case 0x1au: case 0x1bu: case 0x1fu: case 0x21u: case 0x24u:
        flags &= 0x0fffffffu;
        archive.DoData(&flags, 4u);
        if (version == 0x17u || version == 0x1au) {
            flags &= 0x0fffffffu;
            archive.DoData(&coord.scale.x, 4u); archive.DoData(&coord.scale.y, 4u);
            if (version == 0x1au) {
                archive.DoData(&coord.translation.x, 4u); archive.DoData(&coord.translation.y, 4u);
            }
            flags = (flags & 0xf1fffcffu) | 0x02000200u;
        } else if (version == 0x16u || version == 0x1bu) flags = (flags & 0x01fffcffu) | 0x02000200u;
        else if (version == 0x1fu) flags = (flags & 0x01ffdfffu) | 0x02000000u;
        else if (version == 0x21u) flags = (flags & 0x01ffffffu) | 0x02000000u;
        else flags &= 0x0fffffffu;
        bitmap.SetNativeFlags(bitmap.nativeFlags_);
        break;
    case 0x19u: archive.DoData(&bitmap.bumpScaleMipLevel_, 4u); break;
    case 0x1cu:
        archive.DoData(&coord.scale.x, 4u); archive.DoData(&coord.scale.y, 4u);
        archive.DoData(&coord.translation.x, 4u); archive.DoData(&coord.translation.y, 4u);
        archive.DoData(&coord.rotation, 4u);
        break;
    case 0x1du: {
        std::array<unsigned short, 2> size{};
        archive.DoNat16(size.data(), 2u, 0);
        if (size == std::array<unsigned short, 2>{1u, 1u}) bitmap.mipSizes_.clear();
        else bitmap.mipSizes_.assign(1u, size);
        break;
    }
    case 0x1eu: {
        const u32 count = Natural(archive, static_cast<u32>(bitmap.mipSizes_.size()));
        if (!CountFits(archive, count, 4u)) return false;
        if (!archive.IsWriting()) bitmap.mipSizes_.resize(count);
        for (auto &size : bitmap.mipSizes_) archive.DoNat16(size.data(), 2u, 0);
        break;
    }
    case 0x20u: {
        const u32 count = Natural(archive, static_cast<u32>(bitmap.mipAlphaFadeFactors_.size()));
        if (!CountFits(archive, count, 4u)) return false;
        if (!archive.IsWriting()) bitmap.mipAlphaFadeFactors_.resize(count);
        if (count != 0u) archive.DoData(bitmap.mipAlphaFadeFactors_.data(), count * 4u);
        break;
    }
    default: return false;
    }
    return archive.Good();
}

bool BitmapArchiveCodec::OnNodLoaded(CClassicArchive &archive, CPlugBitmap &bitmap) {
    // Video post-load also rewinds its selected native clock; not yet ported.
    if (!archive.Good() || dynamic_cast<CPlugFileVideo *>(bitmap.Image()) != nullptr) return false;
    bitmap.OnNodLoaded();
    auto flags = bitmap.NativeFlags();
    flags[2] = (flags[2] & ~0xc00u) | 0x800u;
    bitmap.SetNativeFlags(flags);
    return true;
}
}  // namespace TmnfFormat
