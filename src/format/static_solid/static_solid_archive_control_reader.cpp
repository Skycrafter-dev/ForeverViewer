#include "format/static_solid/static_solid_archive_control_reader.h"

#include "format/archive/archive_class_ids.h"
#include "format/archive/tmnf_archive_ids.h"
#include "format/archive/archive_node_reference.h"
#include "format/static_solid/static_solid_archive_byte_stream.h"
#include "format/static_solid/static_solid_archive_chunk_dispatcher.h"
#include "format/static_solid/static_solid_archive_class_info.h"
#include "format/static_solid/static_solid_archive_cmwid_state.h"
#include "format/static_solid/static_solid_archive_node_ref_reader.h"
#include "format/static_solid/static_solid_archive_node_graph.h"
#include "format/static_solid/static_solid_archive_stream_roles.h"
#include "format/static_solid/static_solid_archive_control_model.h"
#include "format/static_solid/static_scene_archive_loader.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {

int ReadControlChild(
        const CGameCtnReplayStaticSolidArchiveChunkDispatchContext &context,
        int frameChild);

int ReadNodeRef(CGameCtnReplayStaticSolidArchiveNodeRefReader *nodeRefs,
                ArchiveNodeReference *nodeOut = nullptr) {
    ArchiveNodeReference node = ArchiveNodeReference::Invalid();
    if (nodeRefs == nullptr || !nodeRefs->ReadNodeRef(&node)) return 0;
    if (nodeOut != nullptr) *nodeOut = node;
    return 1;
}

StaticSolidArchiveControlNodeKey CurrentNodeKey(
        const CGameCtnReplayStaticSolidArchiveChunkDispatchContext &context) {
    return {context.payload, context.currentArchiveNode};
}

StaticSolidArchiveControlModel *ControlModel(
        const CGameCtnReplayStaticSolidArchiveChunkDispatchContext &context) {
    return context.materialStore != nullptr
            ? &context.materialStore->MutableControlModel()
            : nullptr;
}

StaticSolidArchiveControlNode *CurrentNode(
        const CGameCtnReplayStaticSolidArchiveChunkDispatchContext &context,
        u32 classId) {
    StaticSolidArchiveControlModel *model = ControlModel(context);
    return model != nullptr
            ? model->TouchNode(CurrentNodeKey(context), classId)
            : nullptr;
}

int ReadTransform(CGameCtnReplayStaticSolidArchiveByteStream &stream,
                  std::array<float, 12> *transformOut) {
    std::array<float, 12> transform{};
    for (float &value : transform) {
        if (!stream.ReadF32(&value)) return 0;
    }
    if (transformOut != nullptr) *transformOut = transform;
    return 1;
}

void StoreId(StaticSolidArchiveControlNode *node, const CMwId &id) {
    if (node == nullptr || id.IsInvalid()) return;
    if (const char *text = id.GetString()) node->id = text;
}

int ReadControlChildArray(
        const CGameCtnReplayStaticSolidArchiveChunkDispatchContext &context,
        int frameChildren) {
    u32 version = 0u;
    u32 childCount = 0u;
    if (!context.byteStream->ReadU32(&version) ||
        !context.byteStream->ReadU32(&childCount) ||
        childCount > 0x100000u) {
        return 0;
    }
    for (u32 index = 0u; index < childCount; ++index) {
        if (!ReadControlChild(context, frameChildren)) return 0;
    }
    return 1;
}

int ReadControlModelInstance(
        const CGameCtnReplayStaticSolidArchiveChunkDispatchContext &context,
        u32 internalRef,
        ArchiveNodeReference *modelNodeOut,
        std::array<float, 12> *instanceTransformOut,
        bool *hasInstanceTransformOut,
        bool *frameTransformFollowsOut,
        std::string *instanceIdOut) {
    if (hasInstanceTransformOut != nullptr) *hasInstanceTransformOut = false;
    if (frameTransformFollowsOut != nullptr) *frameTransformFollowsOut = true;
    if (instanceIdOut != nullptr) instanceIdOut->clear();
    if (context.archiveNodeGraph == nullptr || context.cmwIdState == nullptr ||
        context.nodeRefs == nullptr) {
        return 0;
    }
    using InternalRefKey = CGameCtnReplayStaticSolidArchiveNodeGraph::
            SceneMobilInternalRefKey;
    const InternalRefKey key =
            InternalRefKey::FromSceneObjectRef(internalRef);
    u32 nextNodeRef = 0u;
    const ArchiveNodeReference remembered =
            context.archiveNodeGraph->SceneMobilRefNode(key);
    if (remembered.IsValid() &&
        (!context.byteStream->PeekU32(&nextNodeRef) ||
         nextNodeRef != ArchiveNodeReference::DeferredIndex)) {
        if (modelNodeOut != nullptr) *modelNodeOut = remembered;
        return 1;
    }

    ArchiveNodeReference modelNode = ArchiveNodeReference::Invalid();
    int modelNodeIsInternal = 0;
    if (!context.nodeRefs->ReadNodeRefWithInlineState(
            &modelNode, &modelNodeIsInternal)) {
        return 0;
    }
    if (modelNode.IsDeferred()) {
        ArchiveNodeReference mobilNode = ArchiveNodeReference::Invalid();
        int isInternal = 0;
        if (!context.nodeRefs->ReadNodeRefWithInlineState(
                &mobilNode, &isInternal) ||
            !mobilNode.IsValid() || !isInternal ||
            !ReadTransform(*context.byteStream, instanceTransformOut) ||
            !context.archiveNodeGraph->RememberSceneMobilRef(key, mobilNode)) {
            return 0;
        }
        if (hasInstanceTransformOut != nullptr) *hasInstanceTransformOut = true;
        if (modelNodeOut != nullptr) *modelNodeOut = mobilNode;
        return 1;
    }
    if (!modelNode.IsValid()) return 0;
    u32 mobilRefWord = 0u;
    u32 mobilClassWord = 0u;
    if (context.byteStream->PeekU32(&mobilRefWord) &&
        context.byteStream->PeekU32At(
            context.byteStream->Offset() + 4u, &mobilClassWord) &&
        ArchiveNodeReference::FromIndex(mobilRefWord).IsValid() &&
        (TMNF_CPlugTreeCanonicalChunkIdFromArchiveWord(mobilClassWord) ==
                 TMNF_CLASS_CGameControlCardGeneric ||
         CGameCtnReplayStaticSolidArchiveClassInfo::IsKnownNodeClass(
             TMNF_CPlugTreeCanonicalChunkIdFromArchiveWord(mobilClassWord)))) {
        const u32 mobilClass =
            TMNF_CPlugTreeCanonicalChunkIdFromArchiveWord(mobilClassWord);
        if (mobilClass == TMNF_CLASS_CGameControlCardGeneric) {
            u32 mobilIndex = 0u;
            u32 rawClass = 0u;
            u32 genericVersion = 0u;
            u32 containerVersion = 0u;
            unsigned char containerLocalVersion = 0u;
            CMwId firstOverride;
            u32 hasValues = 0u;
            if (!context.byteStream->ReadU32(&mobilIndex) ||
                !context.byteStream->ReadU32(&rawClass) ||
                !context.byteStream->ReadU32(&genericVersion) ||
                !context.byteStream->ReadU32(&containerVersion) ||
                !context.byteStream->Read(&containerLocalVersion, 1u) ||
                context.cmwIdState == nullptr ||
                !context.cmwIdState->ReadId(
                    *context.byteStream, &firstOverride) ||
                !firstOverride.IsInvalid() ||
                !context.byteStream->ReadU32(&hasValues) ||
                genericVersion != 5u || containerVersion != 2u ||
                containerLocalVersion != 0u) {
                return 0;
            }
            std::vector<std::string> values;
            if (hasValues != 0u) {
                values.resize(1u);
                // The card instance stores its concrete control id first.
                // The following compact null SParamsValue record uses the
                // I18n-comment encoding rather than ordinary GBX strings.
                if (!context.byteStream->ReadStringOwned(&values.front()) ||
                    !context.byteStream->Skip(16u)) return 0;
            }
            const ArchiveNodeReference mobilNode =
                ArchiveNodeReference::FromIndex(mobilIndex);
            if (!mobilNode.IsValid() ||
                !context.archiveNodeGraph->EnsureNodeCapacity(mobilNode.Index())) {
                return 0;
            }
            context.archiveNodeGraph->MarkInlineNode(mobilNode, mobilClass);
            if (StaticSolidArchiveControlNode *node =
                    ControlModel(context)->TouchNode(
                        {context.payload, mobilNode}, mobilClass)) {
                node->genericCardValues = std::move(values);
                if (!node->genericCardValues.empty()) {
                    node->id = node->genericCardValues.front();
                    if (instanceIdOut != nullptr) {
                        *instanceIdOut = node->id;
                    }
                }
            }
            if (!context.archiveNodeGraph->RememberSceneMobilRef(
                    key, mobilNode)) return 0;
            if (modelNodeOut != nullptr) *modelNodeOut = mobilNode;
            return 1;
        }
        ArchiveNodeReference mobilNode = ArchiveNodeReference::Invalid();
        int isInternal = 0;
        if (!context.nodeRefs->ReadNodeRefWithInlineState(
                &mobilNode, &isInternal) ||
            !mobilNode.IsValid() || !isInternal ||
            !ReadTransform(*context.byteStream, instanceTransformOut) ||
            !context.archiveNodeGraph->RememberSceneMobilRef(key, mobilNode)) {
            return 0;
        }
        if (hasInstanceTransformOut != nullptr) *hasInstanceTransformOut = true;
        if (modelNodeOut != nullptr) *modelNodeOut = mobilNode;
        return 1;
    }

    if (!modelNodeIsInternal) {
        u32 legacySceneVersion = 0u;
        const int hasLegacySceneVersion =
                context.byteStream->PeekU32(&legacySceneVersion);
        if (!hasLegacySceneVersion || legacySceneVersion > 2u) {
            if (!context.archiveNodeGraph->RememberSceneMobilRef(
                    key, modelNode)) return 0;
            if (modelNodeOut != nullptr) *modelNodeOut = modelNode;
            return 1;
        }
    }

    // CSceneMobil::ArchiveOwnDataOld.
    u32 sceneVersion = 0u;
    if (!context.byteStream->ReadU32(&sceneVersion) || sceneVersion > 2u) {
        return 0;
    }
    if (context.byteStream->PayloadUncompressedSize() -
                context.byteStream->Offset() < 8u) {
        if (!context.archiveNodeGraph->RememberSceneMobilRef(key, modelNode)) {
            return 0;
        }
        if (modelNodeOut != nullptr) *modelNodeOut = modelNode;
        if (frameTransformFollowsOut != nullptr) {
            *frameTransformFollowsOut = false;
        }
        return 1;
    }
    if (sceneVersion == 2u) {
        u32 ownerClass = 0u;
        if (!context.byteStream->ReadU32(&ownerClass)) return 0;
        // The installed race HUD models use their authored model state and do
        // not carry legacy ArchiveOwnData overrides here.
        if (ownerClass != 0xffffffffu) return 0;
    }
    if (!context.cmwIdState->ReadSkip(*context.byteStream)) return 0;
    u32 objectCount = 0u;
    if (!context.byteStream->ReadU32(&objectCount) ||
        objectCount > 0x100000u) return 0;
    for (u32 index = 0u; index < objectCount; ++index) {
        if (!ReadNodeRef(context.nodeRefs)) return 0;
    }
    u32 controlVersionWord = 0u;
    if (!modelNodeIsInternal &&
        context.byteStream->PeekU32(&controlVersionWord) &&
        controlVersionWord > 3u) {
        if (!context.archiveNodeGraph->RememberSceneMobilRef(key, modelNode)) {
            return 0;
        }
        if (modelNodeOut != nullptr) *modelNodeOut = modelNode;
        return 1;
    }
    if (context.byteStream->PayloadUncompressedSize() -
                context.byteStream->Offset() < 8u) {
        if (!context.archiveNodeGraph->RememberSceneMobilRef(key, modelNode)) {
            return 0;
        }
        if (modelNodeOut != nullptr) *modelNodeOut = modelNode;
        if (frameTransformFollowsOut != nullptr) {
            *frameTransformFollowsOut = false;
        }
        return 1;
    }

    // CControlContainer::ArchiveOwnDataOld. Anchor-point containers in the
    // race HUD are frames, so their virtual ArchiveChild includes the frame
    // version and trailing 3x4 transform.
    u32 controlVersion = 0u;
    u32 anchorCount = 0u;
    const int hasControlVersion =
            context.byteStream->ReadU32(&controlVersion);
    const int hasAnchorCount = hasControlVersion && controlVersion <= 3u
            ? context.byteStream->ReadU32(&anchorCount) : 0;
    if (!hasControlVersion || controlVersion > 3u ||
        !hasAnchorCount || anchorCount > 0x100000u) {
        return 0;
    }
    for (u32 index = 0u; index < anchorCount; ++index) {
        if (!context.cmwIdState->ReadSkip(*context.byteStream) ||
            !ReadControlChildArray(context, 1)) {
            return 0;
        }
    }

    if (controlVersion >= 3u) {
        for (;;) {
            CMwId childId;
            if (!context.cmwIdState->ReadId(*context.byteStream, &childId)) {
                return 0;
            }
            if (childId.IsInvalid()) break;
            u32 payloadSize = 0u;
            if (!context.byteStream->Skip(1u) ||
                !context.byteStream->ReadU32(&payloadSize) ||
                !context.byteStream->Skip(payloadSize)) {
                return 0;
            }
        }
    }
    if (!context.archiveNodeGraph->RememberSceneMobilRef(key, modelNode)) {
        return 0;
    }
    if (modelNodeOut != nullptr) *modelNodeOut = modelNode;
    return 1;
}

int ReadControlChild(
        const CGameCtnReplayStaticSolidArchiveChunkDispatchContext &context,
        int frameChild) {
    u32 frameVersion = 0u;
    if (frameChild) {
        if (!context.byteStream->ReadU32(&frameVersion)) return 0;
    }
    u32 archiveKind = 0u;
    if (!context.byteStream->ReadU32(&archiveKind)) return 0;
    if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
        std::fprintf(stderr,
                     "control child frame=%d version=%u kind=%u offset=%u\n",
                     frameChild, frameVersion, archiveKind,
                     context.byteStream->Offset());
    }
    ArchiveNodeReference childNode = ArchiveNodeReference::Invalid();
    std::array<float, 12> mobilInstanceTransform{};
    bool hasMobilInstanceTransform = false;
    bool frameTransformFollows = true;
    std::string instanceId;
    if (archiveKind == 1u) {
        if (!ReadNodeRef(context.nodeRefs, &childNode)) return 0;
    } else {
        u32 mobilRef = 0u;
        if (!context.byteStream->ReadU32(&mobilRef)) return 0;
        if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
            std::fprintf(stderr, "control child mobil-ref=0x%08x offset=%u\n",
                         mobilRef, context.byteStream->Offset());
        }
        if (mobilRef == 0xfffffffeu &&
            !ReadNodeRef(context.nodeRefs, &childNode)) return 0;
        if (mobilRef != 0xffffffffu && mobilRef != 0xfffffffeu &&
            !ReadControlModelInstance(context, mobilRef, &childNode,
                                      &mobilInstanceTransform,
                                      &hasMobilInstanceTransform,
                                      &frameTransformFollows,
                                      &instanceId)) return 0;
    }
    StaticSolidArchiveControlChild child;
    child.parent = CurrentNodeKey(context);
    child.child = {context.payload, childNode};
    child.instanceId = std::move(instanceId);
    if (hasMobilInstanceTransform) {
        child.archiveTransform = mobilInstanceTransform;
        child.hasArchiveTransform = true;
    }
    if (frameChild && frameTransformFollows) {
        if (!ReadTransform(*context.byteStream, &child.archiveTransform)) {
            return 0;
        }
        child.hasArchiveTransform = true;
    }
    StaticSolidArchiveControlModel *model = ControlModel(context);
    return model == nullptr || !childNode.IsValid() || model->AddChild(child);
}

int ReadInheritedSceneChunk(
        const CGameCtnReplayStaticSolidArchiveChunkDispatchContext &context,
        u32 chunkId) {
    if (chunkId == 0x0a004423u) {
        // CardPosition's legacy BaseNod1 button carries this retired
        // four-byte scene chunk between its object id and mobil chunks. The
        // native archive consumes its payload even though the current
        // CSceneSector registry no longer advertises the uid.
        return context.byteStream->Skip(4u);
    }
    if (chunkId == 0x0a005000u || chunkId == 0x0a011000u ||
        chunkId == 0x0a011001u || chunkId == 0x0a011002u ||
        chunkId == 0x0a011004u) {
        return 1;
    }
    if (chunkId == 0x0a005001u) {
        if (context.cmwIdState == nullptr) return 0;
        CMwId id;
        if (!context.cmwIdState->ReadId(*context.byteStream, &id)) return 0;
        StoreId(CurrentNode(context, 0u), id);
        return 1;
    }
    if (chunkId == 0x0a005002u || chunkId == 0x0a005004u) {
        return context.byteStream->Skip(4u);
    }
    if (chunkId == 0x0a005003u || chunkId == 0x0a011006u) {
        return ReadNodeRef(context.nodeRefs);
    }
    if (chunkId == 0x0a011003u) {
        u32 count = 0u;
        if (!context.byteStream->ReadU32(&count) || count > 0x100000u) {
            return 0;
        }
        for (u32 index = 0u; index < count; ++index) {
            if (!ReadNodeRef(context.nodeRefs)) return 0;
        }
        return 1;
    }
    if (chunkId == 0x0a011005u) {
        // CSceneMobil archives the already-owned CHmsItem here. For controls
        // its serialized state is the zero version word, not an inline node
        // chunk stream.
        return context.byteStream->Skip(4u);
    }
    return 0;
}

}  // namespace

int CGameCtnReplayStaticSolidArchiveControlReader::ParseControlChunk(
        const CGameCtnReplayStaticSolidArchiveChunkDispatchContext &context,
        u32 classId,
        u32 chunkId) {
    if (context.byteStream == nullptr) return 0;
    CurrentNode(context, classId);

    if (classId == TMNF_CLASS_CGameControlCardGeneric) {
        // CGameControlCardGeneric::Chunk +0 stores only GenericType. The
        // remaining card geometry is inherited from CControlContainer and
        // the scene-object classes below.
        if (chunkId == classId) return context.byteStream->Skip(4u);
        if (chunkId >= 0x0309a000u && chunkId <= 0x0309a002u) {
            return context.byteStream->Skip(
                4u * (chunkId - 0x0309a000u + 1u));
        }
        if (chunkId == classId + 4u) {
            unsigned char version = 0u;
            u32 hasValues = 0u;
            if (!context.byteStream->Read(&version, 1u) ||
                !context.byteStream->ReadBool(&hasValues)) return 0;
            if (hasValues == 0u) return 1;
            for (u32 index = 0u; index < 10u; ++index) {
                if (!context.byteStream->ReadStringSkip()) return 0;
            }
            return context.byteStream->Skip(24u);
        }
        u32 rootEncoding = 0u;
        u32 rootId = 0u;
        if (chunkId == 0x0a005001u &&
            context.byteStream->PeekU32(&rootEncoding) &&
            context.byteStream->PeekU32At(
                context.byteStream->Offset() + 4u, &rootId) &&
            rootEncoding == 3u && rootId == 0u) {
            // Standalone card templates begin their root node with the
            // shared-name encoding marker followed by an invalid object id.
            // This prefix establishes the root archive's identifier encoding;
            // it is not an identifier encoded with the nested-node state.
            return context.byteStream->Skip(8u);
        }
    }

    const auto readNodeReferences = [&](u32 count) {
        for (u32 index = 0u; index < count; ++index) {
            if (!ReadNodeRef(context.nodeRefs)) return 0;
        }
        return 1;
    };
    if (classId == TMNF_CLASS_CControlLayout) {
        std::array<u32, 2> modes{};
        std::array<float, 4> padding{};
        if (!context.byteStream->ReadU32(&modes[0]) ||
            !context.byteStream->ReadU32(&modes[1]) ||
            !context.byteStream->ReadF32(&padding[0]) ||
            !context.byteStream->ReadF32(&padding[1])) return 0;
        if (chunkId == classId + 1u &&
            (!context.byteStream->ReadF32(&padding[2]) ||
             !context.byteStream->ReadF32(&padding[3]))) return 0;
        if (StaticSolidArchiveControlNode *node = CurrentNode(context, classId)) {
            node->controlLayoutModes = modes;
            node->controlLayoutPadding = padding;
            node->hasControlLayout = true;
        }
        return chunkId == classId || chunkId == classId + 1u;
    }
    if (classId == TMNF_CLASS_CGameControlCardManager &&
        (chunkId == classId || chunkId == classId + 1u)) {
        u32 version = 0u;
        u32 count = 0u;
        return context.byteStream->ReadU32(&version) &&
               context.byteStream->ReadU32(&count) &&
               count <= 0x100000u && readNodeReferences(count);
    }
    if (classId == TMNF_CLASS_CGameControlDataType &&
        (chunkId == classId || chunkId == classId + 1u)) {
        std::string typeName;
        if (!context.byteStream->ReadStringOwned(&typeName)) return 0;
        if (chunkId == classId + 1u && !context.byteStream->Skip(4u)) {
            return 0;
        }
        ArchiveNodeReference cardTemplate = ArchiveNodeReference::Invalid();
        if (!ReadNodeRef(context.nodeRefs, &cardTemplate)) return 0;
        if (StaticSolidArchiveControlNode *node = CurrentNode(context, classId)) {
            node->text = std::move(typeName);
            node->style = {context.payload, cardTemplate};
            node->hasStyle = cardTemplate.IsValid();
        }
        return 1;
    }
    if (classId == TMNF_CLASS_CGameControlGridCard) {
        if (chunkId == classId) {
            u32 version = 0u;
            u32 count = 0u;
            return context.byteStream->ReadU32(&version) &&
                   context.byteStream->ReadU32(&count) &&
                   count <= 0x100000u && readNodeReferences(count);
        }
        if (chunkId == classId + 1u) return ReadNodeRef(context.nodeRefs);
        if (chunkId >= classId + 2u && chunkId <= classId + 4u) {
            u32 ignored = 0u;
            if (!ReadNodeRef(context.nodeRefs) ||
                !context.byteStream->ReadBool(&ignored) ||
                !context.byteStream->ReadStringSkip() ||
                !context.byteStream->ReadU32(&ignored)) return 0;
            if (chunkId >= classId + 3u &&
                !context.byteStream->ReadBool(&ignored)) return 0;
            return chunkId < classId + 4u ||
                   context.byteStream->ReadBool(&ignored);
        }
    }
    if (classId == TMNF_CLASS_CGameControlGrid ||
        classId == TMNF_CLASS_CGameControlGridCard) {
        if (chunkId == TMNF_CLASS_CGameControlGrid) {
            std::array<u32, 4> layout{};
            for (u32 &value : layout) {
                if (!context.byteStream->ReadU32(&value)) return 0;
            }
            if (!readNodeReferences(5u)) return 0;
            if (StaticSolidArchiveControlNode *node =
                        CurrentNode(context, classId)) {
                node->gameGridPageLayout = layout;
                node->hasGameGridPageLayout = true;
            }
            return 1;
        }
        if (chunkId == TMNF_CLASS_CGameControlGrid + 1u) {
            return readNodeReferences(2u);
        }
        if (chunkId == TMNF_CLASS_CGameControlGrid + 2u ||
            chunkId == TMNF_CLASS_CGameControlGrid + 3u) {
            u32 ignored = 0u;
            return context.byteStream->ReadBool(&ignored);
        }
        if (chunkId == TMNF_CLASS_CGameControlGrid + 4u ||
            chunkId == TMNF_CLASS_CGameControlGrid + 5u) {
            u32 ignored = 0u;
            return ReadNodeRef(context.nodeRefs) &&
                   context.byteStream->ReadBool(&ignored) &&
                   context.byteStream->ReadBool(&ignored);
        }
    }
    if (classId == TMNF_CLASS_CControlGrid ||
        classId == TMNF_CLASS_CGameControlGrid ||
        classId == TMNF_CLASS_CGameControlGridCard) {
        if (chunkId == TMNF_CLASS_CControlGrid) {
            const StaticSolidArchiveControlNode *node =
                    CurrentNode(context, classId);
            return context.byteStream->SkipCounted(
                    node != nullptr ? node->childCount : 0u, 8u);
        }
        if (chunkId == TMNF_CLASS_CControlGrid + 1u) {
            u32 ignored = 0u;
            return ReadNodeRef(context.nodeRefs) &&
                   context.byteStream->ReadBool(&ignored) &&
                   context.byteStream->ReadBool(&ignored) &&
                   context.byteStream->Skip(8u);
        }
        if (chunkId == TMNF_CLASS_CControlGrid + 2u ||
            chunkId == TMNF_CLASS_CControlGrid + 3u) {
            u32 count = 0u;
            if (!context.byteStream->ReadU32(&count) ||
                !context.byteStream->SkipCounted(count, 4u)) return 0;
            if (chunkId == TMNF_CLASS_CControlGrid + 3u) {
                u32 ignored = 0u;
                return context.byteStream->ReadBool(&ignored);
            }
            return 1;
        }
        if (chunkId == TMNF_CLASS_CControlGrid + 4u ||
            chunkId == TMNF_CLASS_CControlGrid + 5u) {
            return context.byteStream->Skip(8u);
        }
    }

    if (classId == TMNF_CLASS_CControlUiRange && chunkId == classId) {
        CMwId styleId;
        if (context.cmwIdState == nullptr ||
            !context.cmwIdState->ReadId(*context.byteStream, &styleId)) {
            return 0;
        }
        if (StaticSolidArchiveControlNode *node = CurrentNode(context, classId)) {
            if (const char *text = styleId.GetString()) node->rangeStyleId = text;
        }
        return 1;
    }

    if (classId == TMNF_CLASS_CControlButton) {
        if (chunkId == classId + 5u) {
            std::string label;
            u32 mode = 0u;
            if (!context.byteStream->ReadStringOwned(&label) ||
                !context.byteStream->ReadU32(&mode) ||
                !ReadNodeRef(context.nodeRefs)) return 0;
            if (StaticSolidArchiveControlNode *node = CurrentNode(context, classId)) {
                node->secondaryText = std::move(label);
            }
            return 1;
        }
        if (chunkId == classId + 8u) return ReadNodeRef(context.nodeRefs);
        if (chunkId == classId + 11u) {
            return context.cmwIdState != nullptr &&
                   context.cmwIdState->ReadSkip(*context.byteStream) &&
                   ReadNodeRef(context.nodeRefs) &&
                   context.byteStream->Skip(8u);
        }
        if (chunkId == classId + 12u) {
            return context.cmwIdState != nullptr &&
                   context.cmwIdState->ReadSkip(*context.byteStream);
        }
    }

    if (classId == TMNF_CLASS_CFuncEnum) {
        const auto readNodeArray = [&](std::vector<ArchiveNodeReference> *out) {
            u32 count = 0u;
            if (!context.byteStream->ReadU32(&count) ||
                count > 0x100000u) return 0;
            for (u32 index = 0u; index < count; ++index) {
                ArchiveNodeReference reference = ArchiveNodeReference::Invalid();
                if (!ReadNodeRef(context.nodeRefs, &reference)) return 0;
                if (out != nullptr) out->push_back(reference);
            }
            return 1;
        };
        if (chunkId == classId) return readNodeArray(nullptr);
        if (chunkId == classId + 1u) {
            return context.byteStream->Skip(4u) && readNodeArray(nullptr);
        }
        if (chunkId == classId + 2u) {
            return context.cmwIdState != nullptr &&
                   context.cmwIdState->ReadSkip(*context.byteStream);
        }
        if (chunkId == classId + 3u) return context.byteStream->Skip(4u);
        if (chunkId == classId + 4u || chunkId == classId + 5u) {
            StaticSolidArchiveControlNode *node = CurrentNode(context, classId);
            u32 wantedCount = 0u;
            std::vector<ArchiveNodeReference> values;
            if (!context.byteStream->ReadU32(&wantedCount) ||
                !readNodeArray(&values) ||
                context.cmwIdState == nullptr ||
                !context.cmwIdState->ReadSkip(*context.byteStream)) return 0;
            std::array<u32, 2> grid{};
            if (!context.byteStream->ReadU32(&grid[0]) ||
                !context.byteStream->ReadU32(&grid[1])) return 0;
            u32 valueCount = 0u;
            if (!context.byteStream->ReadU32(&valueCount) ||
                valueCount > 0x100000u) return 0;
            std::vector<std::int32_t> offsets(valueCount);
            for (std::int32_t &offset : offsets) {
                u32 encoded = 0u;
                if (!context.byteStream->ReadU32(&encoded)) return 0;
                offset = static_cast<std::int32_t>(encoded);
            }
            if (node != nullptr) {
                node->funcEnumValues = std::move(values);
                node->funcEnumValueOffsets = std::move(offsets);
                node->funcEnumLayout = {{wantedCount, grid[0], grid[1]}};
                node->hasFuncEnumLayout = true;
            }
            if (chunkId == classId + 4u) return 1;
            std::array<float, 2> textureMin{};
            std::array<float, 2> textureMax{};
            if (!context.byteStream->ReadF32(&textureMin[0]) ||
                !context.byteStream->ReadF32(&textureMin[1]) ||
                !context.byteStream->ReadF32(&textureMax[0]) ||
                !context.byteStream->ReadF32(&textureMax[1])) return 0;
            if (node != nullptr) {
                node->funcEnumTextureMin = textureMin;
                node->funcEnumTextureMax = textureMax;
            }
            return 1;
        }
        if (chunkId == classId + 6u) return ReadNodeRef(context.nodeRefs);
        if (chunkId == classId + 7u) return context.byteStream->Skip(8u);
        return 0;
    }

    if (classId == TMNF_CLASS_CMwRefBuffer &&
        chunkId == TMNF_CLASS_CMwRefBuffer) {
        u32 expectedClass = 0u;
        u32 ownsReferences = 0u;
        u32 count = 0u;
        if (!context.byteStream->ReadU32(&expectedClass) ||
            !context.byteStream->ReadBool(&ownsReferences) ||
            !context.byteStream->ReadU32(&count) || count > 0x100000u) {
            return 0;
        }
        for (u32 index = 0u; index < count; ++index) {
            if (!ReadNodeRef(context.nodeRefs)) return 0;
        }
        return 1;
    }

    if (classId == TMNF_CLASS_CControlIconIndex) {
        StaticSolidArchiveControlNode *node = CurrentNode(context, classId);
        const auto readBase = [&]() {
            CMwId id;
            std::array<u32, 6> archived{};
            if (context.cmwIdState == nullptr ||
                !context.cmwIdState->ReadId(*context.byteStream, &id)) {
                return 0;
            }
            for (u32 &value : archived) {
                if (!context.byteStream->ReadU32(&value)) return 0;
            }
            if (node != nullptr) {
                StoreId(node, id);
                node->controlIconStateIndices = {{
                    archived[0], archived[3], archived[1],
                    archived[4], archived[2], archived[5]}};
                node->hasControlIconIndex = true;
            }
            return 1;
        };
        if (chunkId == classId) {
            return readBase();
        }
        if (chunkId == classId + 1u) {
            u32 textureX = 0u;
            if (!readBase() ||
                !context.byteStream->ReadU32(&textureX)) return 0;
            if (node != nullptr) {
                node->controlIconTextureRect[0] =
                        static_cast<float>(textureX);
            }
            return 1;
        }
        if (chunkId == classId + 2u) {
            u32 textureX = 0u;
            u32 textureY = 0u;
            std::array<float, 2> size{};
            if (!readBase() ||
                !context.byteStream->ReadU32(&textureX) ||
                !context.byteStream->ReadU32(&textureY) ||
                !context.byteStream->ReadF32(&size[0]) ||
                !context.byteStream->ReadF32(&size[1])) return 0;
            if (node != nullptr) {
                node->controlIconTextureRect[0] =
                        static_cast<float>(textureX);
                node->controlIconTextureRect[1] =
                        static_cast<float>(textureY);
                node->controlIconTextureRect[2] = size[0];
                node->controlIconTextureRect[3] = size[1];
                node->hasControlIconIndex = true;
            }
            return 1;
        }
        return 0;
    }

    if (classId == TMNF_CLASS_CControlStyleSheet) {
        if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
            std::fprintf(stderr,
                         "control style sheet node=%u chunk=%08x offset=%u\n",
                         context.currentArchiveNode.Index(), chunkId,
                         context.byteStream->Offset());
        }
        if (chunkId == classId) {
            ArchiveNodeReference buffer = ArchiveNodeReference::Invalid();
            if (!context.nodeRefs->ReadFidRef(&buffer)) return 0;
            if (StaticSolidArchiveControlNode *node =
                        CurrentNode(context, classId)) {
                node->styleSheetBuffer = buffer;
            }
            return 1;
        }
        if (chunkId == classId + 1u) {
            ArchiveNodeReference first = ArchiveNodeReference::Invalid();
            ArchiveNodeReference second = ArchiveNodeReference::Invalid();
            if (!context.nodeRefs->ReadFidRef(&first) ||
                !context.nodeRefs->ReadFidRef(&second)) return 0;
            if (StaticSolidArchiveControlNode *node =
                        CurrentNode(context, classId)) {
                node->styleSheetDefaultStyle = first;
                node->styleSheetBuffer = second;
            }
            return 1;
        }
        if (chunkId == classId + 2u || chunkId == classId + 3u) {
            ArchiveNodeReference reference = ArchiveNodeReference::Invalid();
            if (!ReadNodeRef(context.nodeRefs, &reference)) return 0;
            if (StaticSolidArchiveControlNode *node =
                        CurrentNode(context, classId)) {
                if (chunkId == classId + 2u) {
                    node->styleSheetDefaultStyle = reference;
                } else {
                    node->styleSheetBuffer = reference;
                }
            }
            if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
                std::fprintf(stderr,
                             "control style sheet direct ref chunk=%08x node=%u\n",
                             chunkId, reference.Index());
            }
            return 1;
        }
        if (chunkId == classId + 4u) {
            u32 count = 0u;
            return context.byteStream->ReadU32(&count) &&
                   context.byteStream->SkipCounted(count, 16u);
        }
        if (chunkId == classId + 5u) {
            u32 colorCount = 0u;
            u32 alphaCount = 0u;
            return context.byteStream->ReadU32(&colorCount) &&
                   context.byteStream->SkipCounted(colorCount, 12u) &&
                   context.byteStream->ReadU32(&alphaCount) &&
                   context.byteStream->SkipCounted(alphaCount, 4u);
        }
        return 0;
    }

    if (classId == TMNF_CLASS_CPlugFontBitmap) {
        if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
            std::fprintf(stderr,
                         "font bitmap node=%u chunk=%08x offset=%u\n",
                         context.currentArchiveNode.Index(), chunkId,
                         context.byteStream->Offset());
        }
        if (chunkId == TMNF_CLASS_CPlugFontBitmap + 7u) {
            u32 base = 0u;
            u32 ascentBits = 0u;
            u32 glyphCount = 0u;
            if (!context.byteStream->ReadU32(&base) ||
                !context.byteStream->ReadU32(&ascentBits) ||
                !context.byteStream->ReadU32(&glyphCount) ||
                glyphCount > 0x100000u) return 0;
            std::vector<StaticSolidArchiveFontGlyph> glyphs(glyphCount);
            for (StaticSolidArchiveFontGlyph &glyph : glyphs) {
                std::array<unsigned char, 32> bytes{};
                if (!context.byteStream->Read(bytes.data(), bytes.size())) {
                    return 0;
                }
                const auto readU32 = [&](u32 offset) {
                    return static_cast<u32>(bytes[offset]) |
                           (static_cast<u32>(bytes[offset + 1u]) << 8u) |
                           (static_cast<u32>(bytes[offset + 2u]) << 16u) |
                           (static_cast<u32>(bytes[offset + 3u]) << 24u);
                };
                const auto readI16 = [&](u32 offset) {
                    return static_cast<std::int16_t>(
                            static_cast<u32>(bytes[offset]) |
                            (static_cast<u32>(bytes[offset + 1u]) << 8u));
                };
                glyph.character = readU32(0u);
                for (u32 coordinate = 0u; coordinate < 4u; ++coordinate) {
                    const u32 bits = readU32(4u + coordinate * 4u);
                    std::memcpy(&glyph.textureRect[coordinate], &bits,
                                sizeof(float));
                }
                for (u32 metric = 0u; metric < 5u; ++metric) {
                    glyph.metrics[metric] = readI16(20u + metric * 2u);
                }
                glyph.page = static_cast<u32>(
                        static_cast<unsigned char>(bytes[30])) |
                        (static_cast<u32>(bytes[31]) << 8u);
            }
            ArchiveNodeReference material = ArchiveNodeReference::Invalid();
            if (!ReadNodeRef(context.nodeRefs, &material)) return 0;
            u32 pageCount = 0u;
            if (!context.byteStream->ReadU32(&pageCount) ||
                pageCount > 0x100000u) return 0;
            for (u32 page = 0u; page < pageCount; ++page) {
                if (material.IsValid()) {
                    if (!context.nodeRefs->ReadFidRef(nullptr)) return 0;
                } else {
                    u32 isFid = 0u;
                    if (!context.byteStream->ReadBool(&isFid) ||
                        !(isFid ? context.nodeRefs->ReadFidRef(nullptr)
                               : ReadNodeRef(context.nodeRefs))) return 0;
                }
            }
            if (StaticSolidArchiveControlNode *node =
                        CurrentNode(context, classId)) {
                node->fontBase = base;
                node->fontAscent = static_cast<std::int32_t>(ascentBits);
                node->fontGlyphs = std::move(glyphs);
                node->hasFontMetrics = true;
            }
            return 1;
        }
        if (chunkId == TMNF_CLASS_CPlugFontBitmap + 4u) {
            u32 count = 0u;
            if (!context.byteStream->ReadU32(&count)) return 0;
            if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
                std::fprintf(stderr, "font bitmap remap ranges=%u\n", count);
            }
            if (!context.byteStream->SkipCounted(count, 16u)) {
                if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
                    std::fprintf(stderr, "font bitmap remap range skip failed offset=%u\n",
                                 context.byteStream->Offset());
                }
                return 0;
            }
            if (!context.byteStream->ReadU32(&count)) {
                if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
                    std::fprintf(stderr, "font bitmap remap count read failed offset=%u\n",
                                 context.byteStream->Offset());
                }
                return 0;
            }
            if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
                std::fprintf(stderr, "font bitmap remap entries=%u\n", count);
            }
            return context.byteStream->SkipCounted(count, 2u);
        }
        if (chunkId == TMNF_CLASS_CPlugFontBitmap + 5u) {
            u32 count = 0u;
            if (!context.byteStream->ReadU32(&count)) return 0;
            if (count == 0u) return 1;
            u32 allocated = 0u;
            if (!context.byteStream->ReadU32(&allocated) ||
                count > 0x100000u) return 0;
            std::vector<StaticSolidArchiveFontKerning> kerning(count);
            for (StaticSolidArchiveFontKerning &entry : kerning) {
                u32 adjustment = 0u;
                if (!context.byteStream->ReadU32(&entry.pair) ||
                    !context.byteStream->ReadU32(&adjustment)) return 0;
                entry.adjustment = static_cast<std::int16_t>(adjustment);
            }
            if (StaticSolidArchiveControlNode *node =
                        CurrentNode(context, classId)) {
                node->fontKerning = std::move(kerning);
            }
            return 1;
        }
        if (chunkId == TMNF_CLASS_CPlugFontBitmap + 6u) {
            std::array<float, 4> alignmentRect{};
            for (float &value : alignmentRect) {
                if (!context.byteStream->ReadF32(&value)) return 0;
            }
            if (StaticSolidArchiveControlNode *node =
                        CurrentNode(context, classId)) {
                node->fontAlignmentRect = alignmentRect;
                node->hasFontAlignmentRect = true;
            }
            return 1;
        }
        return 0;
    }

    if (classId == TMNF_CLASS_CControlStyle) {
        if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
            std::fprintf(stderr,
                         "control style node=%u chunk=%08x offset=%u\n",
                         context.currentArchiveNode.Index(), chunkId,
                         context.byteStream->Offset());
        }
        if (chunkId == TMNF_CLASS_CControlStyle) {
            return ReadNodeRef(context.nodeRefs) &&
                   ReadNodeRef(context.nodeRefs) &&
                   ReadNodeRef(context.nodeRefs) &&
                   ReadNodeRef(context.nodeRefs) &&
                   ReadNodeRef(context.nodeRefs);
        }
        if (chunkId == TMNF_CLASS_CControlStyle + 4u ||
            chunkId == TMNF_CLASS_CControlStyle + 9u ||
            chunkId == TMNF_CLASS_CControlStyle + 22u) {
            return ReadNodeRef(context.nodeRefs);
        }
        if (chunkId == TMNF_CLASS_CControlStyle + 0x0bu) {
            return context.byteStream->Skip(12u);
        }
        if (chunkId == TMNF_CLASS_CControlStyle + 0x0cu) {
            if (context.cmwIdState == nullptr) return 0;
            CMwId id;
            if (!context.cmwIdState->ReadId(*context.byteStream, &id)) {
                return 0;
            }
            StoreId(CurrentNode(context, classId), id);
            return 1;
        }
        if (chunkId == TMNF_CLASS_CControlStyle + 0x0du) {
            return ReadNodeRef(context.nodeRefs) &&
                   ReadNodeRef(context.nodeRefs) &&
                   context.byteStream->Skip(12u);
        }
        if (chunkId == TMNF_CLASS_CControlStyle + 0x0eu) {
            return ReadNodeRef(context.nodeRefs) &&
                   context.byteStream->Skip(8u) &&
                   ReadNodeRef(context.nodeRefs);
        }
        if (chunkId == TMNF_CLASS_CControlStyle + 0x10u) {
            return ReadNodeRef(context.nodeRefs) &&
                   ReadNodeRef(context.nodeRefs) &&
                   context.byteStream->Skip(16u) &&
                   ReadNodeRef(context.nodeRefs);
        }
        if (chunkId == TMNF_CLASS_CControlStyle + 0x14u ||
            chunkId == TMNF_CLASS_CControlStyle + 0x15u) {
            return context.byteStream->Skip(64u);
        }
        if (chunkId == TMNF_CLASS_CControlStyle + 0x17u) {
            return context.byteStream->Skip(68u);
        }
        if (chunkId == TMNF_CLASS_CControlStyle + 0x18u) {
            return context.byteStream->Skip(32u);
        }
        if (chunkId == TMNF_CLASS_CControlStyle + 0x1au) {
            return context.byteStream->Skip(4u) &&
                   ReadNodeRef(context.nodeRefs) &&
                   ReadNodeRef(context.nodeRefs) &&
                   ReadNodeRef(context.nodeRefs) &&
                   ReadNodeRef(context.nodeRefs) &&
                   context.byteStream->Skip(20u);
        }
        if (chunkId == TMNF_CLASS_CControlStyle + 0x1bu) {
            ArchiveNodeReference font = ArchiveNodeReference::Invalid();
            std::array<float, 2> scale{};
            std::array<u32, 3> modes{};
            std::array<std::array<float, 4>, 3> colors{};
            std::array<std::string, 3> characters{};
            if (!ReadNodeRef(context.nodeRefs, &font) ||
                !context.byteStream->ReadF32(&scale[0]) ||
                !context.byteStream->ReadF32(&scale[1])) return 0;
            for (u32 index = 0u; index < 3u; ++index) {
                u32 version = 0u;
                if (!context.byteStream->ReadU32(&version) ||
                    !context.byteStream->ReadU32(&modes[index])) return 0;
                for (float &component : colors[index]) {
                    if (!context.byteStream->ReadF32(&component)) return 0;
                }
                if (!context.byteStream->ReadStringOwned(
                            &characters[index])) return 0;
            }
            if (StaticSolidArchiveControlNode *node =
                        CurrentNode(context, classId)) {
                node->styleFont = font;
                node->styleTextScale = scale;
                node->styleTextMode = modes;
                node->styleTextColor = colors;
                node->styleTextCharacters = std::move(characters);
                node->hasStyleTextSettings = true;
            }
            return 1;
        }
        if (chunkId == TMNF_CLASS_CControlStyle + 0x1cu) {
            return context.byteStream->Skip(16u) &&
                   ReadNodeRef(context.nodeRefs) &&
                   ReadNodeRef(context.nodeRefs) &&
                   ReadNodeRef(context.nodeRefs);
        }
        if (chunkId == TMNF_CLASS_CControlStyle + 0x1du) {
            return context.byteStream->Skip(4u) &&
                   ReadNodeRef(context.nodeRefs) &&
                   ReadNodeRef(context.nodeRefs) &&
                   ReadNodeRef(context.nodeRefs) &&
                   ReadNodeRef(context.nodeRefs) &&
                   context.byteStream->Skip(16u) &&
                   ReadNodeRef(context.nodeRefs) &&
                   context.byteStream->Skip(4u);
        }
        if (chunkId == TMNF_CLASS_CControlStyle + 0x1eu) {
            return context.cmwIdState != nullptr &&
                   context.cmwIdState->ReadSkip(*context.byteStream);
        }
        return 0;
    }
    if (classId == TMNF_CLASS_CControlEntry &&
        std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
        std::fprintf(stderr,
                     "control entry node=%u chunk=%08x offset=%u\n",
                     context.currentArchiveNode.Index(), chunkId,
                     context.byteStream->Offset());
    }

    if (classId == TMNF_CLASS_CControlLabel) {
        if (chunkId == TMNF_CLASS_CControlText) {
            return context.byteStream->Skip(12u);
        }
        if (chunkId == TMNF_CLASS_CControlLabel) {
            return ReadNodeRef(context.nodeRefs) &&
                   context.byteStream->Skip(24u);
        }
        if (chunkId == TMNF_CLASS_CControlLabel + 1u) {
            std::string text;
            if (!context.byteStream->ReadStringOwned(&text)) return 0;
            if (StaticSolidArchiveControlNode *node =
                        CurrentNode(context, classId)) {
                node->text = std::move(text);
            }
            return 1;
        }
        if (chunkId == TMNF_CLASS_CControlLabel + 2u) {
            std::string text;
            if (!context.byteStream->ReadStringOwned(&text) ||
                !context.byteStream->Skip(4u)) return 0;
            if (StaticSolidArchiveControlNode *node =
                        CurrentNode(context, classId)) {
                node->secondaryText = std::move(text);
            }
            return 1;
        }
        if (chunkId == TMNF_CLASS_CControlLabel + 3u) {
            return context.byteStream->Skip(4u);
        }
        if (chunkId == TMNF_CLASS_CControlLabel + 4u) {
            return context.byteStream->Skip(8u);
        }
        if (chunkId >= TMNF_CLASS_CControlLabel + 5u &&
            chunkId <= TMNF_CLASS_CControlLabel + 7u) {
            std::string text;
            if (!context.byteStream->ReadStringOwned(&text) ||
                !ReadNodeRef(context.nodeRefs) ||
                !context.byteStream->Skip(4u)) return 0;
            if (chunkId <= TMNF_CLASS_CControlLabel + 6u &&
                !context.byteStream->Skip(8u)) return 0;
            if (chunkId == TMNF_CLASS_CControlLabel + 6u &&
                !context.byteStream->Skip(4u)) return 0;
            if (StaticSolidArchiveControlNode *node =
                        CurrentNode(context, classId)) {
                node->text = std::move(text);
            }
            return 1;
        }
    }

    if (classId == TMNF_CLASS_CControlQuad) {
        if (chunkId == TMNF_CLASS_CControlQuad) {
            std::array<float, 2> size{};
            if (!context.byteStream->ReadF32(&size[0]) ||
                !context.byteStream->ReadF32(&size[1])) return 0;
            if (StaticSolidArchiveControlNode *node =
                        CurrentNode(context, classId)) {
                node->size = size;
                node->hasSize = true;
            }
            return 1;
        }
        if (chunkId == TMNF_CLASS_CControlQuad + 1u) {
            return context.byteStream->Skip(20u);
        }
        if (chunkId == TMNF_CLASS_CControlQuad + 2u) {
            return context.byteStream->Skip(12u);
        }
        if (chunkId == TMNF_CLASS_CControlQuad + 3u) {
            return context.byteStream->Skip(20u);
        }
        if (chunkId == TMNF_CLASS_CControlQuad + 4u) {
            u32 mode = 0u;
            u32 first = 0u;
            u32 second = 0u;
            if (!context.byteStream->ReadU32(&mode) ||
                !context.byteStream->ReadBool(&first) ||
                !context.byteStream->ReadBool(&second)) return 0;
            if (StaticSolidArchiveControlNode *node =
                        CurrentNode(context, classId)) {
                node->quadMode = mode;
                node->quadBlend = (first != 0u ? 1u : 0u) |
                        (second != 0u ? 2u : 0u);
            }
            return 1;
        }
        if (chunkId == TMNF_CLASS_CControlQuad + 5u) {
            std::array<float, 2> size{};
            if (!context.byteStream->ReadF32(&size[0]) ||
                !context.byteStream->ReadF32(&size[1])) return 0;
            if (StaticSolidArchiveControlNode *node =
                        CurrentNode(context, classId)) {
                node->size = size;
                node->hasSize = true;
            }
            return 1;
        }
        if (chunkId == TMNF_CLASS_CControlQuad + 6u) {
            if (context.cmwIdState == nullptr) return 0;
            CMwId icon;
            if (!context.cmwIdState->ReadId(*context.byteStream, &icon)) {
                return 0;
            }
            if (StaticSolidArchiveControlNode *node =
                        CurrentNode(context, classId)) {
                if (const char *text = icon.GetString()) node->iconId = text;
            }
            return 1;
        }
    }

    if ((chunkId & 0xffff0000u) == 0x0a000000u ||
        (chunkId & 0xffff0000u) == 0x0a010000u) {
        return ReadInheritedSceneChunk(context, chunkId);
    }
    if (chunkId >= 0x07001000u && chunkId <= 0x07001008u) return 1;
    if (chunkId == 0x07001009u) {
        return 0;
    }
    if (chunkId == 0x0700100au) {
        std::array<float, 2> size{};
        if (!context.byteStream->ReadF32(&size[0]) ||
            !context.byteStream->ReadF32(&size[1])) return 0;
        if (StaticSolidArchiveControlNode *node =
                    CurrentNode(context, classId)) {
            node->size = size;
            node->hasSize = true;
        }
        return 1;
    }
    if (chunkId == 0x0700100bu) {
        return context.byteStream->Skip(8u) && ReadNodeRef(context.nodeRefs);
    }
    if (chunkId == 0x0700100cu) {
        u32 flags = 0u;
        ArchiveNodeReference style = ArchiveNodeReference::Invalid();
        if (!context.byteStream->ReadU32(&flags)) return 0;
        if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
            std::fprintf(stderr, "control flags raw=0x%08x offset=%u\n",
                         flags, context.byteStream->Offset());
        }
        if (StaticSolidArchiveControlNode *node =
                    CurrentNode(context, classId)) {
            node->flags = flags;
            node->hasFlags = true;
        }
        const int hasUserData = classId != TMNF_CLASS_CControlFrame &&
                                classId != TMNF_CLASS_CControlContainer &&
                                classId != TMNF_CLASS_CControlGrid &&
                                classId != TMNF_CLASS_CGameControlGrid &&
                                classId != TMNF_CLASS_CGameControlGridCard &&
                                classId != TMNF_CLASS_CControlLabel &&
                                classId != TMNF_CLASS_CControlQuad;
        if (classId == TMNF_CLASS_CGameControlGridCard) {
            // The legacy frame wrapper stores its two absent CControlBase
            // links with the retired flagged-null encoding rather than the
            // modern 0xffffffff node reference.
            u32 ignoredStyle = 0u;
            u32 ignoredUser = 0u;
            return context.byteStream->ReadU32(&ignoredStyle) &&
                   context.byteStream->ReadU32(&ignoredUser);
        }
        if (!ReadNodeRef(context.nodeRefs, &style)) return 0;
        if (StaticSolidArchiveControlNode *node =
                    CurrentNode(context, classId)) {
            node->style = {context.payload, style};
            node->hasStyle = style.IsValid();
        }
        return
               ReadNodeRef(context.nodeRefs) &&
               (!hasUserData ||
                (ReadNodeRef(context.nodeRefs) &&
                 context.byteStream->ReadStringSkip()));
    }
    if (chunkId == 0x0700100du) {
        std::array<float, 6> bounds{};
        for (float &value : bounds) {
            if (!context.byteStream->ReadF32(&value)) return 0;
        }
        if (!ReadNodeRef(context.nodeRefs)) return 0;
        if (StaticSolidArchiveControlNode *node =
                    CurrentNode(context, classId)) {
            node->bounds = bounds;
            node->hasBounds = true;
        }
        return 1;
    }
    if (chunkId == 0x0700100eu) {
        std::array<float, 6> bounds{};
        u32 verticalAlign = 0u;
        u32 horizontalAlign = 0u;
        for (float &value : bounds) {
            if (!context.byteStream->ReadF32(&value)) return 0;
        }
        if (!ReadNodeRef(context.nodeRefs) ||
            !context.byteStream->ReadU32(&verticalAlign) ||
            !context.byteStream->ReadU32(&horizontalAlign)) return 0;
        if (StaticSolidArchiveControlNode *node =
                    CurrentNode(context, classId)) {
            node->bounds = bounds;
            node->hasBounds = true;
            node->verticalAlign = verticalAlign;
            node->horizontalAlign = horizontalAlign;
            node->hasAlignment = true;
        }
        return 1;
    }
    if (chunkId == 0x0700100fu) {
        std::string text;
        if (!context.byteStream->ReadStringOwned(&text)) return 0;
        if (StaticSolidArchiveControlNode *node =
                    CurrentNode(context, classId)) {
            node->text = std::move(text);
        }
        return 1;
    }
    if (chunkId == 0x07001010u) {
        if (context.cmwIdState == nullptr) return 0;
        CMwId id;
        if (!context.cmwIdState->ReadId(*context.byteStream, &id)) return 0;
        if (!id.IsInvalid()) {
            if (StaticSolidArchiveControlNode *node =
                        CurrentNode(context, classId)) {
                if (const char *text = id.GetString()) node->styleId = text;
            }
            return 1;
        }
        ArchiveNodeReference inlineStyle = ArchiveNodeReference::Invalid();
        if (!ReadNodeRef(context.nodeRefs, &inlineStyle)) return 0;
        if (StaticSolidArchiveControlNode *node =
                    CurrentNode(context, classId)) {
            node->style = {context.payload, inlineStyle};
            node->hasStyle = inlineStyle.IsValid();
        }
        return 1;
    }

    if ((classId == TMNF_CLASS_CControlText ||
         classId == TMNF_CLASS_CControlButton ||
         classId == TMNF_CLASS_CControlEntry) &&
        chunkId == TMNF_CLASS_CControlText) {
        return context.byteStream->Skip(12u);
    }
    if (classId == TMNF_CLASS_CControlEntry &&
        chunkId >= TMNF_CLASS_CControlEntry &&
        chunkId <= TMNF_CLASS_CControlEntry + 2u) return 1;
    if (classId == TMNF_CLASS_CControlEntry &&
        chunkId == TMNF_CLASS_CControlEntry + 3u) {
        return ReadNodeRef(context.nodeRefs) && context.byteStream->Skip(24u) &&
               ReadNodeRef(context.nodeRefs) && context.byteStream->Skip(12u);
    }
    if (classId == TMNF_CLASS_CControlEntry &&
        (chunkId == TMNF_CLASS_CControlEntry + 4u ||
         chunkId == TMNF_CLASS_CControlEntry + 5u)) {
        return context.byteStream->Skip(16u);
    }
    if (classId == TMNF_CLASS_CControlEntry &&
        chunkId == TMNF_CLASS_CControlEntry + 6u) {
        return context.byteStream->Skip(20u);
    }
    if (classId == TMNF_CLASS_CControlEntry &&
        chunkId == TMNF_CLASS_CControlEntry + 7u) {
        return context.byteStream->Skip(4u);
    }
    if (classId == TMNF_CLASS_CControlEntry &&
        chunkId == TMNF_CLASS_CControlEntry + 8u) {
        return context.byteStream->Skip(28u);
    }
    if (classId == TMNF_CLASS_CControlEntry &&
        chunkId == TMNF_CLASS_CControlEntry + 9u) {
        return context.byteStream->Skip(12u);
    }
    if (classId == TMNF_CLASS_CControlEntry &&
        chunkId == TMNF_CLASS_CControlEntry + 10u) {
        u32 format = 0u;
        u32 maxCharacters = 0u;
        if (!context.byteStream->ReadU32(&format) ||
            !context.byteStream->ReadU32(&maxCharacters)) return 0;
        if (StaticSolidArchiveControlNode *node =
                    CurrentNode(context, classId)) {
            node->entryFormat = format;
            node->entryMaxCharacters = maxCharacters;
            node->hasEntryFormat = true;
        }
        return 1;
    }

    if (classId != TMNF_CLASS_CControlBase &&
        chunkId >= 0x07002000u && chunkId <= 0x07002004u) {
        return 1;
    }
    if (classId != TMNF_CLASS_CControlBase && chunkId == 0x07002006u) {
        u32 version = 0u;
        return context.byteStream->ReadU32(&version) &&
               (version != 0u || context.byteStream->Skip(4u));
    }
    if (classId != TMNF_CLASS_CControlBase && chunkId == 0x07002005u) {
        u32 createFromScript = 0u;
        u32 unknownBool = 0u;
        if (!context.byteStream->ReadBool(&createFromScript) ||
            !context.byteStream->ReadBool(&unknownBool) ||
            !ReadNodeRef(context.nodeRefs)) {
            return 0;
        }
        if (createFromScript != 0u) return 1;
        u32 version = 0u;
        u32 childCount = 0u;
        if (!context.byteStream->ReadU32(&version) ||
            !context.byteStream->ReadU32(&childCount) ||
            childCount > 0x100000u) {
            return 0;
        }
        if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
            std::fprintf(stderr,
                         "control container script=%u bool=%u version=%u children=%u offset=%u\n",
                         createFromScript, unknownBool, version, childCount,
                         context.byteStream->Offset());
        }
        if (context.controlChildCount != nullptr) {
            *context.controlChildCount = childCount;
        }
        if (StaticSolidArchiveControlNode *node =
                    CurrentNode(context, classId)) {
            node->childCount = childCount;
        }
        const int frameChildren = classId == TMNF_CLASS_CControlFrame;
        for (u32 index = 0u; index < childCount; ++index) {
            if (!ReadControlChild(context, frameChildren)) return 0;
        }
        return 1;
    }
    if (classId == TMNF_CLASS_CControlFrame &&
        chunkId == TMNF_CLASS_CControlFrame) {
        StaticSolidArchiveControlNode *node = CurrentNode(context, classId);
        const u32 childCount = node != nullptr
                ? node->childCount
                : (context.controlChildCount != nullptr
                           ? *context.controlChildCount
                           : 0u);
        StaticSolidArchiveControlModel *model = ControlModel(context);
        for (u32 index = 0u; index < childCount; ++index) {
            StaticSolidArchiveControlChild *child = model != nullptr
                    ? model->LastChildFor(CurrentNodeKey(context))
                    : nullptr;
            std::array<float, 12> transform{};
            if (!ReadTransform(*context.byteStream, &transform)) return 0;
            if (child != nullptr) {
                child->frameTransform = transform;
                child->hasFrameTransform = true;
            }
        }
        return 1;
    }
    return 0;
}
