#include "format/static_solid/static_solid_archive_shader_reader.h"
#include <cstdio>
#include <cstdlib>

#include "format/archive/archive_class_ids.h"
#include "format/static_solid/static_solid_archive_byte_stream.h"
#include "format/static_solid/static_solid_archive_cmwid_state.h"
#include "format/static_solid/static_solid_archive_control_model.h"
#include "format/static_solid/static_solid_archive_node_ref_reader.h"
#include "format/static_solid/static_solid_archive_shader_chunk_ids.h"
#include "format/static_solid/static_scene_archive_loader.h"

namespace {

constexpr u32 ShaderArchiveReferenceCountLimit = 0x10000000u;

int ReadNodeReferenceArray(
        CGameCtnReplayStaticSolidArchiveByteStream *byteStream,
        CGameCtnReplayStaticSolidArchiveNodeRefReader *nodeRefs) {
    if (byteStream == nullptr || nodeRefs == nullptr) {
        return 0;
    }
    u32 count = 0u;
    if (!byteStream->ReadU32(&count) ||
        count > ShaderArchiveReferenceCountLimit) {
        if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr)
            std::fprintf(stderr, "shader ref array invalid count=%u\n", count);
        return 0;
    }
    for (u32 index = 0u; index < count; ++index) {
        ArchiveNodeReference reference = ArchiveNodeReference::Invalid();
        int isInternal = 0;
        if (!nodeRefs->ReadNodeRefWithInlineState(
                    &reference, &isInternal)) {
            if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr)
                std::fprintf(stderr,
                             "shader ref array failed index=%u count=%u\n",
                             index, count);
            return 0;
        }
        if (std::getenv("FOREVERVIEWER_MATERIAL_ARCHIVE") != nullptr) {
            std::fprintf(stderr,
                         "shader node ref index=%u node=%u internal=%d\n",
                         index, reference.Index(), isInternal);
        }
    }
    return 1;
}

int ReadLegacyCustomShader(
        CGameCtnReplayStaticSolidArchiveByteStream *byteStream,
        CGameCtnReplayStaticSolidArchiveNodeRefReader *nodeRefs) {
    if (byteStream == nullptr || nodeRefs == nullptr) {
        return 0;
    }
    ArchiveNodeReference functionNode = ArchiveNodeReference::Invalid();
    int functionNodeIsInternal = 0;
    if (!nodeRefs->ReadNodeRefWithInlineState(
                &functionNode, &functionNodeIsInternal)) {
        if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr)
            std::fprintf(stderr, "legacy shader failed function ref\n");
        return 0;
    }
    if (std::getenv("FOREVERVIEWER_MATERIAL_ARCHIVE") != nullptr) {
        std::fprintf(stderr,
                     "legacy shader function node=%u internal=%d\n",
                     functionNode.Index(), functionNodeIsInternal);
    }
    if (!ReadNodeReferenceArray(byteStream, nodeRefs)) {
        if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr)
            std::fprintf(stderr, "legacy shader failed pass array\n");
        return 0;
    }
    if (!nodeRefs->ReadNodPtr(nullptr)) {
        if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr)
            std::fprintf(stderr, "legacy shader failed device ref\n");
        return 0;
    }
    const int ok = ReadNodeReferenceArray(byteStream, nodeRefs);
    if (!ok && std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr)
        std::fprintf(stderr, "legacy shader failed trailing array\n");
    return ok;
}

int ReadGpuLoadFxArray(
        CGameCtnReplayStaticSolidArchiveByteStream *byteStream,
        CGameCtnReplayStaticSolidArchiveCMwIdState *cmwIdState) {
    u32 count = 0u;
    if (byteStream == nullptr || cmwIdState == nullptr ||
        !byteStream->ReadU32(&count) ||
        count > ShaderArchiveReferenceCountLimit) {
        return 0;
    }
    for (u32 index = 0u; index < count; ++index) {
        if (!cmwIdState->ReadSkip(*byteStream) ||
            !byteStream->Skip(16u)) {
            return 0;
        }
    }
    return 1;
}

int ReadShaderPassGpuPipeline(
        CGameCtnReplayStaticSolidArchiveByteStream *byteStream,
        CGameCtnReplayStaticSolidArchiveCMwIdState *cmwIdState,
        CGameCtnReplayStaticSolidArchiveNodeRefReader *nodeRefs) {
    u32 useFile = 0u;
    ArchiveNodeReference program = ArchiveNodeReference::Invalid();
    if (byteStream == nullptr || cmwIdState == nullptr ||
        nodeRefs == nullptr || !byteStream->ReadBool(&useFile) || useFile > 1u ||
        !(useFile ? nodeRefs->ReadFidRef(&program) : nodeRefs->ReadNodeRef(&program)) ||
        program.IsDeferred()) {
        return 0;
    }
    // Native Old2 writes these arrays for either a node or a file, but not null.
    if (program.IsInvalid()) {
        return 1;
    }
    u32 vec4Count = 0u;
    return ReadGpuLoadFxArray(byteStream, cmwIdState) &&
           byteStream->ReadU32(&vec4Count) &&
           vec4Count <= ShaderArchiveReferenceCountLimit &&
           byteStream->SkipCounted(vec4Count, 16u);
}

int ReadShaderPassPipelines(
        CGameCtnReplayStaticSolidArchiveByteStream *byteStream,
        CGameCtnReplayStaticSolidArchiveCMwIdState *cmwIdState,
        CGameCtnReplayStaticSolidArchiveNodeRefReader *nodeRefs) {
    u32 idCount = 0u;
    if (byteStream == nullptr || cmwIdState == nullptr ||
        nodeRefs == nullptr || !byteStream->ReadU32(&idCount) ||
        idCount > ShaderArchiveReferenceCountLimit) {
        return 0;
    }
    for (u32 index = 0u; index < idCount; ++index) {
        if (!cmwIdState->ReadSkip(*byteStream)) {
            return 0;
        }
    }
    return ReadShaderPassGpuPipeline(byteStream, cmwIdState, nodeRefs) &&
           ReadShaderPassGpuPipeline(byteStream, cmwIdState, nodeRefs);
}

int ReadBitmapSampler(
        CGameCtnReplayStaticSolidArchiveByteStream *byteStream,
        CGameCtnReplayStaticSolidArchiveCMwIdState *cmwIdState,
        CGameCtnReplayStaticSolidArchiveNodeRefReader *nodeRefs,
        StaticSolidArchiveControlNode *node) {
    ArchiveNodeReference bitmap = ArchiveNodeReference::Invalid();
    int bitmapIsInternal = 0;
    u32 flags = 0u;
    const int ok = byteStream != nullptr && cmwIdState != nullptr &&
           nodeRefs != nullptr && cmwIdState->ReadSkip(*byteStream) &&
           nodeRefs->ReadNodeRefWithInlineState(
                   &bitmap, &bitmapIsInternal) &&
           byteStream->ReadU32(&flags) && byteStream->Skip(4u) &&
           // Native 0907E008 includes BGRA when any U/V/W address is Border.
           (((flags & 0x18u) != 0x18u && (flags & 0x60u) != 0x60u &&
             (flags & 0x1800u) != 0x1800u) || byteStream->Skip(4u));
    if (ok && node != nullptr) node->bitmapApplyBitmap = bitmap;
    return ok;
}

int ReadBitmapAddressTransform(
        CGameCtnReplayStaticSolidArchiveByteStream *byteStream,
        CGameCtnReplayStaticSolidArchiveNodeRefReader *nodeRefs,
        StaticSolidArchiveControlNode *node) {
    (void)nodeRefs;
    unsigned char hasTransform = 0u;
    if (byteStream == nullptr || !byteStream->Skip(8u) ||
        !byteStream->Read(&hasTransform, 1u) || hasTransform > 3u) return 0;
    std::array<float, 6> transform{};
    if ((hasTransform & 1u) != 0u) {
        for (float &value : transform) {
            if (!byteStream->ReadF32(&value)) return 0;
        }
        if (node != nullptr) {
            node->bitmapApplyTransform = transform;
            node->hasBitmapApplyTransform = true;
        }
        if (std::getenv("FOREVERVIEWER_CAPTURE_EMBEDDED_CONTROLS") != nullptr) {
            std::fprintf(stderr,
                         "bitmap apply transform=%g,%g,%g,%g,%g,%g\n",
                         transform[0], transform[1], transform[2],
                         transform[3], transform[4], transform[5]);
        }
    }
    return (hasTransform & 2u) == 0u || byteStream->Skip(64u);
}

}  // namespace

int CGameCtnReplayStaticSolidArchiveShaderReader::ParseCPlugShaderChunk(
        CGameCtnReplayStaticSolidArchiveByteStream *byteStream,
            CGameCtnReplayStaticSolidArchiveCMwIdState *cmwIdState,
            u32 classId,
            u32 chunkId,
            StaticSolidArchiveId payload,
            ArchiveNodeReference node,
            StaticSolidArchiveLoadSession *store,
            CGameCtnReplayStaticSolidArchiveNodeRefReader *nodeRefs) {
    if (byteStream == nullptr || cmwIdState == nullptr ||
        nodeRefs == nullptr) {
        return 0;
    }
    if (std::getenv("FOREVERVIEWER_MATERIAL_ARCHIVE") != nullptr) {
        std::fprintf(stderr,
                     "shader archive payload=%u node=%u class=0x%08x "
                     "chunk=0x%08x offset=%u\n",
                     payload.Index(), node.Index(), classId, chunkId,
                     byteStream->Offset());
    }
    CGameCtnReplayStaticSolidArchiveShaderDefinition *shaderDefinition =
            nullptr;
    if (classId == TMNF_CLASS_CPlugShaderApply && store != nullptr &&
        payload.IsValid() && node.IsValid()) {
        shaderDefinition = store->MutableArchiveGraph().SurfaceGraph()
                .FindOrAddShaderDefinition(
                        CGameCtnReplayStaticSolidArchiveNodeIdentity::
                                FromPayloadAndArchiveIndex(payload,
                                                           node.Index()));
        if (shaderDefinition == nullptr) {
            return 0;
        }
        shaderDefinition->MutableRender().SetShaderClassId(classId);
    }
    if (classId == TMNF_CLASS_CPlugShaderPass) {
        switch (chunkId) {
        case ArchiveChunkIdValue(
                CPlugShaderPassArchiveChunkId::BitmapSamplers):
            return ReadNodeReferenceArray(byteStream, nodeRefs);
        case ArchiveChunkIdValue(
                CPlugShaderPassArchiveChunkId::RenderState):
            return byteStream->Skip(4u);
        case ArchiveChunkIdValue(
                CPlugShaderPassArchiveChunkId::Pipelines):
            return ReadShaderPassPipelines(
                    byteStream, cmwIdState, nodeRefs);
        default:
            return 0;
        }
    }
    if (classId == TMNF_CLASS_CPlugBitmapApply) {
        const StaticSolidArchiveId controlPayload =
                payload.IsValid()
                ? payload
                : (std::getenv("FOREVERVIEWER_CAPTURE_EMBEDDED_CONTROLS") != nullptr
                       ? StaticSolidArchiveId::FromIndex(0xfffffffeu)
                       : StaticSolidArchiveId::Invalid());
        StaticSolidArchiveControlNode *controlNode =
                store != nullptr
                ? store->MutableControlModel().TouchNode(
                      {controlPayload, node}, classId)
                : nullptr;
        switch (chunkId) {
        case ArchiveChunkIdValue(CPlugBitmapSamplerArchiveChunkId::Bitmap):
            return ReadBitmapSampler(
                    byteStream, cmwIdState, nodeRefs, controlNode);
        case ArchiveChunkIdValue(
                CPlugBitmapAddressArchiveChunkId::Transform):
            return ReadBitmapAddressTransform(
                    byteStream, nodeRefs, controlNode);
        case ArchiveChunkIdValue(
                CPlugBitmapAddressArchiveChunkId::BumpEnvScale):
        case ArchiveChunkIdValue(CPlugBitmapApplyArchiveChunkId::ApplyFlags):
            return byteStream->Skip(4u);
        default:
            return 0;
        }
    }
    if (classId != TMNF_CLASS_CPlugShaderApply) {
        return 0;
    }
    switch (chunkId) {
    case ArchiveChunkIdValue(CPlugShaderArchiveChunkId::LegacyCustomShader):
        return ReadLegacyCustomShader(byteStream, nodeRefs);
    case ArchiveChunkIdValue(
            CPlugShaderArchiveChunkId::RequirementsWithNat16):
        {
            u32 requirementFlags = 0u;
            u32 archiveFlags = 0u;
            u32 ignored = 0u;
            u32 requirementNode = ArchiveNodeReference::InvalidIndex;
            u32 visibleId = 0u;
            const int ok = byteStream->ReadU32(&requirementFlags) &&
                    byteStream->ReadU32(&archiveFlags) &&
                    byteStream->ReadU32(&ignored) &&
                    nodeRefs->ReadNodPtr(&requirementNode) &&
                    byteStream->ReadU16(&visibleId);
            if (ok && std::getenv("FOREVERVIEWER_MATERIAL_ARCHIVE") != nullptr) {
                std::fprintf(stderr,
                             "shader requirements flags=0x%08x "
                             "archive=0x%08x ignored=0x%08x node=%u "
                             "visible=0x%04x\n",
                             requirementFlags, archiveFlags, ignored,
                             requirementNode, visibleId);
            }
            if (ok && shaderDefinition != nullptr) {
                shaderDefinition->MutableRender().SetShaderRequirementFlags(
                        requirementFlags);
                shaderDefinition->MutableRender().SetShaderFlags(
                        archiveFlags);
                shaderDefinition->MutableRender().SetShaderVisibleId(
                        visibleId);
            }
            return ok;
        }
    case ArchiveChunkIdValue(CPlugShaderGenericArchiveChunkId::Material):
        {
            float values[21]{};
            u32 flags = 0u;
            for (float &value : values) {
                if (!byteStream->ReadF32(&value)) return 0;
            }
            const int ok = byteStream->ReadU32(&flags);
            if (ok && std::getenv("FOREVERVIEWER_MATERIAL_ARCHIVE") != nullptr) {
                std::fprintf(stderr,
                             "shader generic diffuse=%g,%g,%g,%g "
                             "ambient=%g,%g,%g,%g flags=0x%08x\n",
                             values[0], values[1], values[2], values[3],
                             values[4], values[5], values[6], values[7],
                             flags);
            }
            if (ok && shaderDefinition != nullptr) {
                MaterialRenderGenericMaterialDefinition material;
                for (size_t i = 0u; i < material.values.size(); ++i) {
                    material.values[i] = values[i];
                }
                material.flags = flags;
                shaderDefinition->MutableRender().SetGenericMaterial(
                        material);
            }
            return ok;
        }
    case ArchiveChunkIdValue(
            CPlugShaderApplyArchiveChunkId::TextureApplyRefs):
        return ReadNodeReferenceArray(byteStream, nodeRefs);
    case ArchiveChunkIdValue(CPlugShaderApplyArchiveChunkId::ApplyField):
        {
            u32 value = 0u;
            const int ok = byteStream->ReadU32(&value);
            if (ok && std::getenv("FOREVERVIEWER_MATERIAL_ARCHIVE") != nullptr) {
                std::fprintf(stderr,
                             "shader texture operation=0x%08x\n", value);
            }
            if (ok && shaderDefinition != nullptr) {
                MaterialRenderDefinition &render =
                        shaderDefinition->MutableRender();
                render.SetShaderApplyState(render.ShaderApplyField(),
                                           render.ShaderApplyField2(),
                                           value);
            }
            return ok;
        }
    case ArchiveChunkIdValue(CPlugShaderApplyArchiveChunkId::ApplyFields):
        {
            u32 field = 0u;
            u32 field2 = 0u;
            const int ok = byteStream->ReadU32(&field) &&
                    byteStream->ReadU32(&field2);
            if (ok && std::getenv("FOREVERVIEWER_MATERIAL_ARCHIVE") != nullptr) {
                std::fprintf(stderr,
                             "shader apply fields=0x%08x,0x%08x\n",
                             field, field2);
            }
            if (ok && shaderDefinition != nullptr) {
                MaterialRenderDefinition &render =
                        shaderDefinition->MutableRender();
                render.SetShaderApplyState(
                        field, field2,
                        render.ShaderTextureOperationConstant());
            }
            return ok;
        }
    default:
        return 0;
    }
}
