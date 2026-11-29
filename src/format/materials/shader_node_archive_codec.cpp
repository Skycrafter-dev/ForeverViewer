#include "format/materials/shader_node_archive_codec.h"

#include <algorithm>
#include <cstring>
#include <type_traits>

#include "engine/resources/system_fid.h"
#include "engine/resources/plug_file_gpu.h"
#include "engine/core/func_shader.h"
#include "format/archive/system_archive_nod.h"
#include "format/materials/shader_requirement_archive_codec.h"

namespace TmnfFormat {
namespace {
using State = ShaderNodeArchiveCodec::State;
u32 Natural(CSystemArchiveNod &archive) {
    unsigned long value = 0; archive.ReadNatural(&value, 1u, 0); return value;
}
u32 Nat16(CSystemArchiveNod &archive) {
    unsigned short value = 0; archive.DoNat16(&value, 1u, 0); return value;
}
void Replace(u32 &target, u32 mask, u32 source) {
    target = (target & ~mask) | (source & mask);
}
void SortOld14(u32 &flags) {
    if ((flags & 0x40000u) == 0u) return;
    const u32 sort = (flags >> 26u) & 3u;
    Replace(flags, 0x0c000000u, (sort == 0u ? 0u : sort == 1u ? 2u : 3u) << 26u);
}
void ShadowReceiver(State &state, bool receive, bool groupOne) {
    Replace(state[1], 0xfff0u, receive ? groupOne ? 0x10u : 0xfff0u : 0u);
    SortOld14(state[0]);
}
bool Node(CSystemArchiveNod &archive, bool mustBeNull) {
    CMwNod *raw = nullptr; archive.DoNodPtr(raw);
    if (!archive.Good() || dynamic_cast<CSystemFid *>(raw) != nullptr) return false;
    CMwNodRef<CMwNod> node(raw);
    return !mustBeNull || node == nullptr;
}
void AscendOld8Or10(State &state, u32 a, u32 b, bool old10) {
    auto &flags = state[0]; auto &geometry = state[2];
    Replace(flags, 0x7fu, a);
    Replace(flags, 0x78100u, a << 1u);
    Replace(flags, 0x1400u, a >> 1u);
    Replace(flags, 0x03f80000u, (a & 0x00fc0000u) << 1u);
    Replace(flags, 0x3c000000u, a << 2u);
    Replace(flags, 0x6000u, a >> 15u);
    Replace(flags, 0x200u, a >> 22u);
    Replace(geometry, 0x200u, a << 1u);
    Replace(geometry, 0x08000000u, a << 18u);
    Replace(geometry, 0x100u, a >> 2u);
    Replace(geometry, 0x40u, a >> 24u);
    Replace(geometry, 0x20000000u, b << 29u);
    Replace(flags, 0x80u, old10 ? b << 6u : b >> 10u);
    if (old10) {
        Replace(state[1], 0xfu, b >> 2u);
        flags = (flags & 0x3ffff7ffu) | ((b & 0xffffff80u) << 23u);
    } else state[3] = (b >> 1u) & 0xffffu;
    flags |= 0x80000800u;
    ShadowReceiver(state, (a & 0x1000u) != 0u, old10 && (b & 0x40u) != 0u);
}
void AscendOld11To13(State &state, u32 a, u32 b) {
    Replace(state[0], 0xfc0077ffu, a);
    Replace(state[0], 0x03ff8000u, (a >> 1u) & 0x01ff8000u);
    Replace(state[1], 0xfu, b);
    Replace(state[0], 0x800u, b << 7u);
    ShadowReceiver(state, (a & 0x800u) != 0u, (a & 0x8000u) != 0u);
}
bool ReadRequirements(CSystemArchiveNod &archive, State &state, u32 version) {
    if (version == 1u || version == 2u || version == 3u || version == 4u || version == 6u) return true;
    u32 a = Natural(archive), b = 0;
    if (version == 5u || version == 11u || version >= 13u) b = Natural(archive);
    auto &flags = state[0]; auto &geometry = state[2];
    if (version == 0u || version == 10u) {
        geometry = (geometry & 0xf7fffcffu) | ((a >> 2u) & 0x100u) |
            (2u * ((a & 0x100u) | ((a & 0x200u) << 17u)));
        const u32 packed = (a & 0x0f000000u) | (((a >> 18u) & 0x3fu) << 17u) |
            (version == 10u ? 0xe0000200u : 0u);
        flags = (a & 0x7fu) | ((a >> 15u) & 0x6000u) | ((a >> 1u) & 0x1400u) |
            (flags & (version == 0u ? 0xc0000a80u : 0xc0000880u)) |
            (2u * ((a & 0x3c080u) | (2u * packed)));
        if (version == 0u) flags = (flags & 0x7ffff5ffu) | 0x80000800u;
        state[3] = 0; ShadowReceiver(state, (a & 0x1000u) != 0u, false);
    } else if (version == 5u) {
        b &= 0x3ffffu;
        geometry = (geometry & 0xf7fffcffu) | (b & 0x200u) | ((b >> 3u) & 0x100u) | ((b & 0x400u) << 17u);
        const u32 inverted = (~(b >> 8u)) & 1u;
        flags = (a & 3u) | (b & 0x38100u) | (flags & 0xfffc0880u) | ((b >> 2u) & 0x1400u) |
            (4u * ((b & 0x1fu) | ((3u * inverted) << 11u) | 0xe0000200u));
        state[3] = 0; ShadowReceiver(state, (b & 0x2000u) != 0u, false);
    } else if (version == 8u) {
        a &= 0x3fffffffu;
        const u32 count = (a >> 2u) & 0xffu;
        const u32 converted = count == 255u ? 31u : std::min(count, 16u);
        const u32 inverted = (~(a >> 10u)) & 1u;
        geometry = (geometry & 0xf7fffcffu) | ((a >> 2u) & 0x200u) |
            ((a >> 5u) & 0x100u) | ((a & 0x1000u) << 15u);
        flags = (flags & 0xf0000880u) | (a & 3u) | ((a >> 2u) & 0x38100u) |
            ((a >> 4u) & 0x1400u) | ((a >> 3u) & 0x4000000u) | ((~a >> 2u) & 0x40000u) |
            (4u * (converted | ((3u * inverted | (((a >> 21u) & 0x7fu) << 6u)) << 11u) | 0xe0000200u));
        state[3] = 0; ShadowReceiver(state, (a & 0x8000u) != 0u, false);
    } else if (version == 9u) {
        a &= 0x1fffffffu;
        const u32 count = std::min((a >> 2u) & 0x1fu, 16u);
        geometry = (geometry & 0xf7fffcffu) | ((a >> 2u) & 0x100u) |
            (2u * ((a & 0x100u) | ((a & 0x200u) << 17u)));
        flags = (flags & 0xf0000880u) | (a & 3u) | (a & 0x4000000u) |
            ((a >> 14u) & 0x6000u) | ((a >> 1u) & 0x1400u) | ((~a << 1u) & 0x40000u) |
            (2u * ((a & 0x1c080u) | (2u * (count | (((a >> 18u) & 0x7fu) << 17u) | 0xe0000200u))));
        state[3] = 0; ShadowReceiver(state, (a & 0x1000u) != 0u, false);
    } else if (version == 11u) {
        flags = (a & 0xfffff5ffu) | 0x800u; SortOld14(flags); state[3] = 0;
    } else if (version == 12u) {
        // The audited executable initializes D12C94 to one: this legacy chunk
        // reads only the first requirement word, unlike the newer formats.
        flags = a | 0x800u; state[3] = 0; SortOld14(flags);
    } else if (version == 13u || version == 15u || version == 16u) {
        AscendOld8Or10(state, a, b, version == 16u);
        if (version == 13u) state[3] = 0;
    } else if (version == 17u || version == 18u || version == 19u) {
        AscendOld11To13(state, a, b);
    } else {
        flags = a; state[1] = b;
        if (version == 20u) SortOld14(flags);
        if (version == 21u && (b & 0x100000u) != 0u) state[1] = (b & 0xff7fffffu) | 0x400000u;
    }
    if (version == 0u || version >= 11u) Natural(archive);
    if (version >= 12u && !Node(archive, false)) return false;
    if (version >= 16u) state[3] = Nat16(archive);
    if (version == 17u) flags |= 0x80000800u;
    if (version == 18u) flags |= 0x800u;
    return archive.Good();
}
}

ShaderNodeArchiveCodec::State ShaderNodeArchiveCodec::StateWords(const CPlugShaderApply &shader) {
    const auto requirements = ShaderRequirementArchiveCodec::Encode(shader.Requirement());
    State words{requirements[0], requirements[1], shader.Requirement().GeometryDeclarations(), shader.VisibleId()};
    static_assert(sizeof(CPlugShaderGeneric::SMaterial) == 21u * sizeof(u32));
    static_assert(std::is_trivially_copyable_v<CPlugShaderGeneric::SMaterial>);
    std::memcpy(words.data()+4, &shader.material_, sizeof shader.material_);
    words[25] = shader.archivedMaterialFlags_;
    words[26] = shader.archivedApplyFields_[0]; words[27] = shader.archivedApplyFields_[1];
    words[28] = shader.TextureOperationConstant().value; words[29] = shader.HasCustomShaders();
    return words;
}
void ShaderNodeArchiveCodec::Store(CPlugShaderApply &shader, const State &words) {
    shader.requirement_ = ShaderRequirementArchiveCodec::Decode({words[0], words[1]});
    shader.requirement_.SetGeometryDeclarations(words[2]);
    shader.archiveFlags_ = words[1]; shader.SetVisibleId(words[3]);
    std::memcpy(&shader.material_, words.data()+4, sizeof shader.material_);
    shader.archivedMaterialFlags_ = words[25]; shader.archivedApplyFields_ = {words[26], words[27]};
    shader.textureOperationConstant_.value = words[28];
    if (words[29] == 0u) shader.ClearCustomShaders();
    else if (!shader.customShaders_) shader.customShaders_ = std::make_unique<CPlugShader::SShaderCustom>();
}
bool ShaderNodeArchiveCodec::IsChunk(u32 chunk) {
    return (chunk >= 0x09002000u && chunk <= 0x09002016u) ||
        (chunk >= 0x09004000u && chunk <= 0x09004003u) ||
        (chunk >= 0x09026000u && chunk <= 0x09026008u);
}
bool ShaderNodeArchiveCodec::RejectNode(CSystemArchiveNod &archive, CMwNod *node) {
    // Reject malformed ownership without releasing an already adopted child.
    if (auto *pass = dynamic_cast<CPlugShaderPass *>(node); pass != nullptr && pass->Shader() != nullptr) return false;
    if (auto *layer = dynamic_cast<CPlugBitmapSampler *>(node); layer != nullptr && layer->Shader() != nullptr) return false;
    if (!archive.shaderChildren.Contains(node) && dynamic_cast<CSystemFid *>(node) == nullptr) {
        CMwNodRef<CMwNod> rejected(node);
    }
    return false;
}
bool ShaderNodeArchiveCodec::ReadGraph(CSystemArchiveNod &archive, CPlugShaderApply &shader, u32 version) {
    CMwNod *raw = nullptr;
    archive.DoNodPtr(raw);
    if (!archive.Good()) return false;
    auto *function = dynamic_cast<CFuncShader *>(raw);
    if (raw != nullptr && function == nullptr) return RejectNode(archive, raw);
    shader.SetFuncShader(function);
    shader.ClearPasses(false);
    shader.archivePassOwnership_ = true;
    const u32 count = Natural(archive);
    if (!archive.Good() || count > 0x10000000u || archive.ArchiveBuffer() == nullptr ||
        count > (archive.ArchiveBuffer()->GetActualSize() - archive.ArchiveBuffer()->GetCurOffset()) / 4u) return false;
    shader.passes_.resize(count);
    for (u32 i = 0; i < count; ++i) {
        raw = nullptr; archive.DoNodPtr(raw);
        if (!archive.Good()) return false;
        auto *pass = dynamic_cast<CPlugShaderPass *>(raw);
        if (pass == nullptr || pass->Shader() != nullptr || !archive.shaderChildren.Claim(*pass))
            return RejectNode(archive, raw);
        shader.passes_[i].owned.reset(pass);
    }
    raw = nullptr; archive.DoShaderChildAlias(raw);
    if (!archive.Good()) return false;
    // This obsolete node is a raw DoNodPtr, not a temporary MwDoNodRef.
    // Unowned inline discarded objects are not a supported resource graph.
    if (raw != nullptr && !archive.shaderChildren.Contains(raw) &&
        raw != shader.GetFuncShader() && raw->fid == nullptr) return RejectNode(archive, raw);
    if (dynamic_cast<CSystemFid *>(raw) != nullptr) return false;
    if (version == 14u) {
        const u32 customCount = Natural(archive);
        if (!archive.Good() || customCount > 6u) return false;
        if (customCount == 0u) shader.ClearCustomShaders();
        else if (!shader.customShaders_) shader.customShaders_ = std::make_unique<CPlugShader::SShaderCustom>();
        for (u32 i = 0; i < customCount; ++i) {
            raw = nullptr; archive.DoNodPtr(raw);
            if (!archive.Good()) return false;
            auto *custom = dynamic_cast<CPlugShader *>(raw);
            if (raw != nullptr && custom == nullptr) return RejectNode(archive, raw);
            if (custom == &shader || archive.IsLoadingShader(custom)) return false;
            if (custom != nullptr && !archive.customShaderNodes.Contains(custom)) archive.customShaderNodes.Claim(*custom);
            auto *&slot = shader.customShaders_->shaders[i];
            // MwDoNodRef (004861c0): retain new, release old, then publish.
            if (custom != slot) {
                if (custom != nullptr) custom->MwAddRef();
                if (slot != nullptr) slot->MwRelease();
                slot = custom;
            }
        }
    }
    return archive.Good();
}
bool ShaderNodeArchiveCodec::ReadLayers(CSystemArchiveNod &archive, CPlugShaderApply &shader, u32 version) {
    u32 source = 0, destination = 0;
    if (version <= 1u) { source = Natural(archive); destination = Natural(archive); }
    const u32 count = Natural(archive);
    // Native overwrites existing raw slots without destroying them. Do not
    // admit that leaking rearchive operation into the portable owner model.
    if (!archive.Good() || !shader.layers_.empty() || count > 0x10000000u ||
        archive.ArchiveBuffer() == nullptr ||
        count > (archive.ArchiveBuffer()->GetActualSize() - archive.ArchiveBuffer()->GetCurOffset()) / 4u) return false;
    shader.layers_.resize(count);
    for (u32 i = 0; i < count; ++i) {
        CMwNod *raw = nullptr; archive.DoNodPtr(raw);
        if (!archive.Good()) return false;
        auto *layer = dynamic_cast<CPlugBitmapApply *>(raw);
        if (layer == nullptr || layer->Shader() != nullptr || !archive.shaderChildren.Claim(*layer))
            return RejectNode(archive, raw);
        shader.layers_[i].reset(layer);
    }
    if (version <= 1u)
        shader.archivedApplyFields_[0] = (shader.archivedApplyFields_[0] & 0xfffffc00u) |
            (source & 31u) | ((destination & 31u) << 5u);
    if (version == 1u) {
        const u32 value = Natural(archive);
        if (!archive.Good()) return false;
        shader.archivedApplyFields_[0] = (shader.archivedApplyFields_[0] & 0xf8c03fffu) |
            (((value & 0x1feu) | (((value & 1u) != 0u ? 3u : 6u) << 11u)) << 13u);
    }
    return archive.Good();
}
bool ShaderNodeArchiveCodec::ReadChunk(CSystemArchiveNod &archive, CPlugShaderApply &shader, u32 chunk) {
    if (archive.IsWriting() || !archive.Good() || !IsChunk(chunk)) return false;
    if (chunk == 0x09002007u || chunk == 0x0900200eu) return ReadGraph(archive, shader, chunk - 0x09002000u);
    if (chunk >= 0x09026000u && chunk <= 0x09026002u) return ReadLayers(archive, shader, chunk - 0x09026000u);
    State words = StateWords(shader);
    if (chunk < 0x09004000u) {
        const u32 version = chunk-0x09002000u;
        if (!ReadRequirements(archive, words, version)) return false;
    } else if (chunk < 0x09026000u) {
        const u32 version = chunk-0x09004000u;
        archive.DoData(words.data()+4, 22u*sizeof(u32));
        words[25] &= version <= 1u ? 0x4ffu : version == 2u ? 0x5ffu : 0x7ffu;
        if (version <= 2u) words[25] |= 0x200u;
    } else {
        const u32 version = chunk-0x09026000u;
        if (version == 4u) words[28] = Natural(archive);
        else {
            u32 value = Natural(archive);
            if (version == 3u || version == 5u || version == 6u)
                value = (value & 0xf8ffdfffu) | (((value & 0x2000u) != 0u ? 3u : 6u) << 24u);
            words[26] = value & (version == 3u ? 0x1f3fffffu : version == 5u ? 0x1f7fffffu : 0x1fffffffu);
            if (version == 8u) words[27] = Natural(archive) & 0x7fffffu;
        }
    }
    if (!archive.Good()) return false;
    Store(shader, words); return true;
}
bool ShaderNodeArchiveCodec::OnNodLoaded(CSystemArchiveNod &archive, CPlugShaderApply &shader) {
    if (!archive.Good()) return false;
    shader.OnNodLoaded();
    return true;
}
bool ShaderNodeArchiveCodec::WritesPasses(const CPlugShaderApply &shader) {
    for (u32 i = 0u; i < shader.GetPassToRenderCount(); ++i) {
        const auto *pass = shader.GetPassToRender(i);
        if (pass == nullptr) continue;
        for (u32 stage = 0u; stage < 2u; ++stage) {
            const auto *gpu = pass->FileGpu(stage);
            if (gpu != nullptr && !gpu->IsRuntimeGenerated()) return true;
        }
    }
    return false;
}
bool ShaderNodeArchiveCodec::WriteChunk(CClassicArchive &archive, CPlugShaderApply &shader, u32 chunk) {
    if (!archive.IsWriting() || !archive.Good()) return false;
    const auto natural = [&archive](u32 value) {
        const unsigned long wire = value;
        archive.WriteNatural(&wire, 1u, 0);
    };
    const auto node = [&archive](CMwNod *value) { archive.DoNodPtr(value); };
    if (chunk == 0x0900200eu) {
        node(shader.GetFuncShader());
        // 0086e470 archives either the entire pass array or an empty array:
        // a single non-transient GPU anywhere keeps all passes, not just its own.
        const bool passes = WritesPasses(shader);
        natural(passes ? static_cast<u32>(shader.passes_.size()) : 0u);
        if (passes) for (auto &pass : shader.passes_) node(pass.Get());
        node(nullptr);
        natural(shader.customShaders_ ? 6u : 0u);
        if (shader.customShaders_) for (auto *custom : shader.customShaders_->shaders) node(custom);
    } else if (chunk == 0x09002016u) {
        auto words = StateWords(shader);
        archive.DoData(words.data(), 2u * sizeof(u32));
        natural(0x3f800000u);
        node(nullptr);
        unsigned short visible = static_cast<unsigned short>(shader.visibleId_);
        archive.DoNat16(&visible, 1u, 0);
    } else if (chunk == 0x09004003u) {
        // 00857d20 masks before writing, unlike Apply's post-write masks.
        shader.archivedMaterialFlags_ &= 0x7ffu;
        auto words = StateWords(shader);
        archive.DoData(words.data() + 4u, 22u * sizeof(u32));
    } else if (chunk == 0x09026002u) {
        natural(static_cast<u32>(shader.layers_.size()));
        for (auto &layer : shader.layers_) node(layer.get());
    } else if (chunk == 0x09026004u) {
        natural(shader.textureOperationConstant_.value);
    } else if (chunk == 0x09026008u) {
        archive.DoData(shader.archivedApplyFields_.data(), 2u * sizeof(u32));
        shader.archivedApplyFields_[0] &= 0x1fffffffu;
        shader.archivedApplyFields_[1] &= 0x7fffffu;
    } else return false;
    return archive.Good();
}
}  // namespace TmnfFormat
