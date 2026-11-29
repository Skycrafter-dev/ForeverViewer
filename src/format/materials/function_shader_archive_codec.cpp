#include "format/materials/function_shader_archive_codec.h"

#include "engine/core/classic_buffer.h"
#include "engine/core/fast_string.h"
#include "engine/resources/system_fid.h"
#include "engine/rendering/plug_bitmap.h"
#include "format/archive/archive_class_ids.h"
#include "format/archive/system_archive_nod.h"

namespace TmnfFormat {
namespace {
u32 Natural(CSystemArchiveNod &archive) {
    unsigned long value = 0u;
    archive.ReadNatural(&value, 1u, 0);
    return static_cast<u32>(value);
}
void Flag(u32 &word, u32 mask, bool enabled) {
    word = (word & ~mask) | (enabled ? mask : 0u);
}
bool RejectNode(CMwNod *node) {
    if (node != nullptr && node->fid == nullptr && dynamic_cast<CSystemFid *>(node) == nullptr) {
        CMwNodRef<CMwNod> abandoned(node);
    }
    return false;
}
}

bool FunctionShaderArchiveCodec::IsChunk(const CFuncPlug &function, u32 chunk) {
    return (chunk >= TMNF_CLASS_CFuncPlug && chunk <= TMNF_CLASS_CFuncPlug + 5u) ||
            (dynamic_cast<const CFuncShaders *>(&function) != nullptr && chunk == TMNF_CLASS_CFuncShaders) ||
            (dynamic_cast<const CFuncShaderLayerUV *>(&function) != nullptr &&
             chunk >= TMNF_CLASS_CFuncShaderLayerUV && chunk <= TMNF_CLASS_CFuncShaderLayerUV + 0x16u);
}

bool FunctionShaderArchiveCodec::ReadChunk(CSystemArchiveNod &archive, CFuncPlug &function, u32 chunk) {
    if (archive.IsWriting() || archive.IsTextMode() || !archive.Good() || !IsChunk(function, chunk)) return false;
    if (chunk >= TMNF_CLASS_CFuncPlug && chunk <= TMNF_CLASS_CFuncPlug + 5u) {
        const u32 version = chunk - TMNF_CLASS_CFuncPlug;
        // Archive reads bypass the public setters, including their clamps and NaN stores.
        archive.DoData(&function.period_, sizeof(float));
        if (version >= 2u) archive.DoData(&function.phase_, sizeof(float));
        if (version >= 3u) function.archivedControlWords_[0] = Natural(archive);
        if (version >= 4u) function.archivedControlWords_[1] = Natural(archive);
        if (version == 1u) { CMwId discarded; archive.DoId(discarded); }
        if (version == 5u) archive.DoId(function.input_);
        return archive.Good();
    }
    if (chunk == TMNF_CLASS_CFuncShaders) {
        auto &group = static_cast<CFuncShaders &>(function);
        // Native overwrites a nonempty array without releasing its old references.
        // Reject in-place rearchives rather than reproduce that ownership leak.
        if (!group.functions_.empty()) return false;
        const u32 count = Natural(archive);
        const auto *buffer = archive.ArchiveBuffer();
        if (!archive.Good() || buffer == nullptr || buffer->GetCurOffset() > buffer->GetActualSize() ||
            count > 0x10000000u || count > (buffer->GetActualSize() - buffer->GetCurOffset()) / 4u) return false;
        group.functions_.resize(count);
        bool retained = false;
        const auto abandon = [&group, &retained](void *) {
            if (!retained) group.functions_.clear();
        };
        std::unique_ptr<void, decltype(abandon)> readScope(&group, abandon);
        for (auto &child : group.functions_) {
            CMwNod *raw = nullptr;
            archive.DoNodPtr(raw);
            if (!archive.Good()) return false;
            child = dynamic_cast<CFuncShader *>(raw);
            if (raw != nullptr && child == nullptr) return RejectNode(raw);
        }
        // ArchiveCountAndNods retains every slot after reading, including aliases.
        for (auto *child : group.functions_) if (child != nullptr) child->MwAddRef();
        retained = true;
        return true;
    }
    auto &uv = static_cast<CFuncShaderLayerUV &>(function);
    auto &words = uv.parameters_;
    const u32 version = chunk - TMNF_CLASS_CFuncShaderLayerUV;
    if (version == 2u) {
        const u32 layer = Natural(archive);
        archive.DoData(&uv.period_, sizeof(float));
        const u32 signal = Natural(archive);
        if (!archive.Good()) return false;
        uv.SetSignalType(signal);
        uv.legacyLayerIndex_ = layer;
    } else if (version == 3u || version == 4u) {
        const u32 packed = Natural(archive);
        if (version == 3u) archive.DoData(&uv.period_, sizeof(float));
        if (!archive.Good()) return false;
        uv.SetSignalType(packed & 0xffu);
        uv.legacyLayerIndex_ = (packed >> 8u) & 0xffu;
    } else if (version == 5u) {
        CFastString name;
        archive.DoString(&name, 1u);
        const u32 flags = Natural(archive);
        if (!archive.Good()) return false;
        uv.layerName_ = name.String();
        uv.SetSignalModifiers(flags);
        uv.SetSignalType(flags & 0xffu);
        uv.legacyLayerIndex_ = 0xffffffffu;
    } else if (version == 9u || version == 0x14u) {
        archive.DoData(words.data(), 4u * sizeof(u32));
    } else if (version == 0xau || version == 0xdu || version == 0x13u) {
        archive.DoData(words.data(), 6u * sizeof(u32));
    } else if (version == 0xbu) {
        archive.DoData(words.data(), 2u * sizeof(u32));
    } else if (version == 0x16u) {
        archive.DoData(words.data(), sizeof(u32));
    } else if (version == 0xcu || version == 0x12u || version == 0x15u) {
        words[0] = Natural(archive);
        words[1] = Natural(archive);
        words[2] = version == 0x15u ? Natural(archive) : 0u;
        if (version == 0xcu) Flag(uv.signalFlags_, 0x100u, Natural(archive) != 0u);
        const bool flip = version == 0x15u && Natural(archive) != 0u;
        Flag(words[5], 1u, flip);
        if (!archive.Good()) return false;
        uv.PreComputeWhenDirty();
    } else if (version >= 0xeu && version <= 0x11u) {
        words[0] = Natural(archive);
        words[1] = Natural(archive);
        const bool triangle = version != 0x11u && Natural(archive) != 0u;
        const bool bit0 = version >= 0x10u && Natural(archive) != 0u;
        const bool bit1 = Natural(archive) != 0u;
        const bool bit2 = version >= 0xfu && Natural(archive) != 0u;
        CMwNod *bitmap = nullptr;
        archive.DoNodPtr(bitmap);
        if (!archive.Good()) return false;
        // Non-null animated bitmap copying is not yet a qualified renderer path.
        if (bitmap != nullptr) return RejectNode(bitmap);
        if (version != 0x11u) Flag(uv.signalFlags_, 0x100u, triangle);
        if (version >= 0x10u) Flag(words[4], 1u, bit0);
        Flag(words[4], 2u, bit1);
        if (version >= 0xfu) Flag(words[4], 4u, bit2);
        uv.PreComputeWhenDirty();
        uv.SetBitmapToCopy(nullptr);
    }
    return archive.Good();
}
std::vector<u32> FunctionShaderArchiveCodec::CurrentChunks(const CFuncPlug &function) {
    std::vector<u32> chunks{TMNF_CLASS_CFuncPlug + 5u};
    if (dynamic_cast<const CFuncShaders *>(&function) != nullptr) chunks.push_back(TMNF_CLASS_CFuncShaders);
    if (auto *uv = dynamic_cast<const CFuncShaderLayerUV *>(&function)) {
        chunks.push_back(TMNF_CLASS_CFuncShaderLayerUV + 5u);
        constexpr u32 parameters[]{9u, 10u, 20u, 21u, 13u, 17u, 19u, 0u, 0u, 22u};
        const u32 signal = uv->SignalFlags() & 0xffu;
        if (signal < std::size(parameters) && parameters[signal] != 0u)
            chunks.push_back(TMNF_CLASS_CFuncShaderLayerUV + parameters[signal]);
    }
    return chunks;
}
CPlugBitmap *FunctionShaderArchiveCodec::BitmapToCopy(const CFuncShaderLayerUV &function) {
    return function.bitmapToCopy_.Get();
}
bool FunctionShaderArchiveCodec::WriteChunk(CSystemArchiveNod &archive, CFuncPlug &function, u32 chunk) {
    if (!archive.IsWriting() || archive.IsTextMode() || !archive.Good() || !IsChunk(function, chunk)) return false;
    const auto natural = [&archive](u32 value) {
        const unsigned long wire = value;
        archive.WriteNatural(&wire, 1u, 0);
    };
    if (chunk == TMNF_CLASS_CFuncPlug + 5u) {
        archive.DoData(&function.period_, sizeof(float));
        archive.DoData(&function.phase_, sizeof(float));
        for (u32 word : function.archivedControlWords_) natural(word);
        archive.DoId(function.input_);
    } else if (chunk == TMNF_CLASS_CFuncShaders) {
        auto &group = static_cast<CFuncShaders &>(function);
        natural(group.Count());
        for (auto *child : group.functions_) { CMwNod *node = child; archive.DoNodPtr(node); }
    } else if (auto *uv = dynamic_cast<CFuncShaderLayerUV *>(&function)) {
        auto &words = uv->parameters_;
        const u32 version = chunk - TMNF_CLASS_CFuncShaderLayerUV;
        if (version == 5u) {
            CFastString name(uv->layerName_.c_str());
            archive.DoString(&name, 1u);
            natural(uv->signalFlags_);
            uv->legacyLayerIndex_ = 0xffffffffu;
        } else if (version == 9u || version == 20u) archive.DoData(words.data(), 4u * sizeof(u32));
        else if (version == 10u || version == 13u || version == 19u) archive.DoData(words.data(), 6u * sizeof(u32));
        else if (version == 22u) archive.DoData(words.data(), sizeof(u32));
        else if (version == 21u) {
            for (u32 i = 0u; i < 3u; ++i) natural(words[i]);
            // The native signed one-bit field is promoted with SHL/SAR.
            natural((words[5] & 1u) != 0u ? UINT32_MAX : 0u);
        } else if (version == 17u) {
            natural(words[0]); natural(words[1]);
            for (u32 i = 0u; i < 3u; ++i) natural((words[4] >> i) & 1u);
            CMwNod *bitmap = uv->bitmapToCopy_.Get();
            archive.DoNodPtr(bitmap);
        } else return false;
    } else return false;
    return archive.Good();
}
}  // namespace TmnfFormat
