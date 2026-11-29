#include "format/static_solid/static_solid_archive_tree_reader.h"
#include <cstdio>
#include <cstdlib>
#include "format/archive/gm_wire_conversion.h"
#include "format/static_solid/static_scene_archive_loader.h"
#include "format/static_solid/static_solid_archive_byte_stream.h"
#include "format/static_solid/static_solid_archive_chunk_dispatcher.h"
#include "format/static_solid/static_solid_archive_cmwid_state.h"
#include "format/static_solid/static_solid_archive_decode_progress.h"
#include "format/static_solid/static_solid_external_node_paths.h"
#include "format/static_solid/static_solid_archive_graph_writer.h"
#include "format/static_solid/static_solid_archive_node_graph.h"
#include "format/static_solid/static_solid_material_definition_resolver.h"
#include "format/static_solid/static_solid_light_gbx_decoder.h"
#include "format/pack/installed/plug_file_pack.h"
#include "format/static_solid/static_solid_archive_primitive_reader.h"
#include "format/static_solid/static_solid_archive_tree_chunk_ids.h"
#include "format/static_solid/static_solid_archive_tree_state_flags.h"
namespace {

int TryPayloadRootLightPath(
    StaticSolidArchiveLoadSession *store,
    StaticSolidArchiveId payload,
    const CGameCtnReplayStaticSolidExternalNodeRef &nodeRef,
    CGameCtnReplayStaticSolidExternalNodePathResult *path) {
  if (store == nullptr || path == nullptr ||
      !nodeRef.IsExternal() || nodeRef.Name().empty()) {
    return 0;
  }
  const CPlugFilePack *pack = store->ExternalPack();
  const char *payloadPath = store->PayloadPlainPath(payload);
  if (pack == nullptr || payloadPath == nullptr) {
    return 0;
  }
  const std::string payloadName(payloadPath);
  const std::size_t separator = payloadName.find('\\');
  if (separator == std::string::npos || separator == 0u) {
    return 0;
  }
  const std::string plainPath = payloadName.substr(0u, separator) +
      "\\Media\\Light\\" + nodeRef.Name();
  char selectedPath[CGameCtnReplayStaticSolidDescriptorPathCapacity]{};
  if (!pack->SelectedPathForPlainRef(
          plainPath.c_str(), selectedPath, sizeof(selectedPath))) {
    return 0;
  }
  path->Clear();
  return path->InstallPlainPath(
             plainPath.c_str(), nodeRef.Name().c_str()) &&
      path->InstallSelectedPath(selectedPath);
}

CPlugTree::SFlags DecodeTreeState(u32 encodedStateFlags) {
  CPlugTree::SFlags state;
  state.groupingBoundary = (encodedStateFlags & 0x0001u) != 0u;
  state.visible = (encodedStateFlags & 0x0008u) != 0u;
  state.requiresMatchingShaderState = (encodedStateFlags & 0x0010u) != 0u;
  state.requiresMatchingMaterialState = (encodedStateFlags & 0x0020u) != 0u;
  state.modelInstance = (encodedStateFlags & 0x0040u) != 0u;
  state.collisionEnabled = (encodedStateFlags & 0x0080u) != 0u;
  state.groupingMarker = (encodedStateFlags & 0x0100u) != 0u;
  state.pickableVisual = (encodedStateFlags & 0x0800u) != 0u;
  state.renderBeforeFidParametrization = (encodedStateFlags & 0x1000u) != 0u;
  state.castsShadows = (encodedStateFlags & 0x4000u) != 0u;
  state.rooted = (encodedStateFlags & 0x8000u) != 0u;
  state.locationDirty = (encodedStateFlags & 0x10000u) != 0u;
  state.usesLocation = (encodedStateFlags & 0x0004u) != 0u;
  return state;
}

} // namespace

void CPlugTreeStateArchivePayload::Reset(StaticSolidArchiveId newPayload,
                                         u32 newTreeNodeIndex, u32 newChunkId) {
  payload = newPayload;
  treeNodeIndex = newTreeNodeIndex;
  chunkId = newChunkId;
  stateScope =
      CGameCtnReplayStaticSolidArchiveTreeStateDefinition::Scope::Complete;
  state = CPlugTree::SFlags{};
  hasLocalIso = 0u;
  ClearLocalIso();
}

void CPlugTreeStateArchivePayload::ClearLocalIso() {
  for (u32 i = 0u; i < 12u; i++) {
    localIso[i] = 0.0f;
  }
}

int CPlugTreeStateArchivePayload::ReadLocalIsoIfPresent(
    CGameCtnReplayStaticSolidArchiveByteStream *byteStream) {
  if (hasLocalIso == 0u) {
    return 1;
  }
  return CGameCtnReplayStaticSolidArchivePrimitiveReader::ReadIso4(byteStream,
                                                                   localIso);
}

int CPlugTreeStateArchivePayload::ReadStateAndTransform(
    CGameCtnReplayStaticSolidArchiveByteStream *byteStream,
    u32 encodedStateFlags) {
  if (byteStream == nullptr) {
    return 0;
  }
  stateScope =
      CGameCtnReplayStaticSolidArchiveTreeStateDefinition::Scope::Complete;
  state = DecodeTreeState(encodedStateFlags);
  hasLocalIso = (encodedStateFlags & HasLocalIsoFlag) != 0u;
  ClearLocalIso();
  return ReadLocalIsoIfPresent(byteStream);
}

int CPlugTreeStateArchivePayload::ReadHasIsoBool(
    CGameCtnReplayStaticSolidArchiveByteStream *byteStream, int withParentRefs,
    CGameCtnReplayStaticSolidArchiveNodeRefReader *nodeRefs) {
  if (byteStream == nullptr || nodeRefs == nullptr) {
    return 0;
  }
  u32 hasIso = 0u;
  if (!byteStream->ReadBool(&hasIso)) {
    return 0;
  }
  stateScope = CGameCtnReplayStaticSolidArchiveTreeStateDefinition::Scope::
      LocalTransform;
  state = CPlugTree::SFlags{};
  state.usesLocation = hasIso != 0u;
  hasLocalIso = hasIso;
  ClearLocalIso();
  if (!ReadLocalIsoIfPresent(byteStream)) {
    return 0;
  }
  if (withParentRefs &&
      (!nodeRefs->ReadNodPtr(nullptr) || !nodeRefs->ReadNodPtr(nullptr))) {
    return 0;
  }
  return 1;
}

int CPlugTreeStateArchivePayload::Install(
    StaticSolidArchiveLoadSession *store) const {
  if (store == nullptr) {
    return 1;
  }
  const GmIso4 loadedLocation = GmWire::DecodeIso4(localIso);
  CGameCtnReplayStaticSolidArchiveTreeStateDefinition definition = {};
  definition.Install(
      CGameCtnReplayStaticSolidArchiveNodeIdentity::FromPayloadAndArchiveIndex(
          payload, treeNodeIndex),
      chunkId, stateScope, state, hasLocalIso, &loadedLocation);
  return store->MutableArchiveGraph().TreeGraph().AddTreeState(definition);
}

void CPlugTreeVisualArchivePayload::Reset(StaticSolidArchiveId newPayload,
                                          u32 newTreeNodeIndex,
                                          u32 newChunkId) {
  payload = newPayload;
  treeNode = ArchiveNodeReference::FromIndex(newTreeNodeIndex);
  chunkId = newChunkId;
  treeSourceRefs.Clear();
}

int CPlugTreeVisualArchivePayload::ReadSurfaceRefs(
    CGameCtnReplayStaticSolidArchiveNodeRefReader *nodeRefs) {
  ArchiveNodeReference visualNode = ArchiveNodeReference::Invalid();
  ArchiveNodeReference shaderNode = ArchiveNodeReference::Invalid();
  ArchiveNodeReference surfaceSourceNode = ArchiveNodeReference::Invalid();
  if (nodeRefs == nullptr || !nodeRefs->ReadNodeRef(&visualNode) ||
      !nodeRefs->ReadNodeRef(&shaderNode) ||
      !nodeRefs->ReadNodeRef(&surfaceSourceNode)) {
    return 0;
  }
  treeSourceRefs.SetSurfaceRefs(visualNode, shaderNode, surfaceSourceNode);
  return 1;
}

int CPlugTreeVisualArchivePayload::ReadSurfaceGeneratorRefs(
    CGameCtnReplayStaticSolidArchiveNodeRefReader *nodeRefs) {
  ArchiveNodeReference visualNode = ArchiveNodeReference::Invalid();
  ArchiveNodeReference shaderNode = ArchiveNodeReference::Invalid();
  ArchiveNodeReference surfaceSourceNode = ArchiveNodeReference::Invalid();
  ArchiveNodeReference generatorNode = ArchiveNodeReference::Invalid();
  if (nodeRefs == nullptr || !nodeRefs->ReadNodeRef(&visualNode) ||
      !nodeRefs->ReadNodeRef(&shaderNode) ||
      !nodeRefs->ReadNodeRef(&surfaceSourceNode) ||
      !nodeRefs->ReadNodeRef(&generatorNode)) {
    return 0;
  }
  treeSourceRefs.SetSurfaceRefsAndGenerator(visualNode, shaderNode,
                                            surfaceSourceNode, generatorNode);
  return 1;
}

int CPlugTreeVisualArchivePayload::ReadMaterialSurfaceGeneratorRefs(
    CGameCtnReplayStaticSolidArchiveNodeRefReader *nodeRefs) {
  ArchiveNodeReference visualNode = ArchiveNodeReference::Invalid();
  ArchiveNodeReference shaderNode = ArchiveNodeReference::Invalid();
  ArchiveNodeReference materialNode = ArchiveNodeReference::Invalid();
  ArchiveNodeReference surfaceSourceNode = ArchiveNodeReference::Invalid();
  ArchiveNodeReference generatorNode = ArchiveNodeReference::Invalid();
  if (nodeRefs == nullptr || !nodeRefs->ReadNodeRef(&visualNode) ||
      !nodeRefs->ReadNodeRef(&shaderNode) ||
      !nodeRefs->ReadNodeRef(&materialNode) ||
      !nodeRefs->ReadNodeRef(&surfaceSourceNode) ||
      !nodeRefs->ReadNodeRef(&generatorNode)) {
    return 0;
  }
  treeSourceRefs.SetMaterialSurfaceGenerator(
      visualNode, shaderNode, materialNode, surfaceSourceNode, generatorNode);
  return 1;
}

int CPlugTreeVisualArchivePayload::ReadSurfaceOnly(
    CGameCtnReplayStaticSolidArchiveNodeRefReader *nodeRefs) {
  ArchiveNodeReference surfaceSourceNode = ArchiveNodeReference::Invalid();
  if (nodeRefs == nullptr || !nodeRefs->ReadNodeRef(&surfaceSourceNode)) {
    return 0;
  }
  treeSourceRefs.SetSurfaceSource(surfaceSourceNode);
  return 1;
}

int CPlugTreeVisualArchivePayload::Install(
    StaticSolidArchiveLoadSession *store,
    CGameCtnReplayStaticSolidArchiveNodeGraph *nodes,
    const SceneDescriptorFolderPaths *externalFolders) const {
  if (store != nullptr) {
    for (ArchiveNodeReference material : {
             treeSourceRefs.MaterialNode(), treeSourceRefs.ShaderNode()}) {
      if (material.IsValid() &&
          !StaticSolidMaterialAssetLinker::ResolveAndAppend(
              nodes, externalFolders, store, payload, material.Index())) {
        return 0;
      }
    }
  }
  CGameCtnReplayStaticSolidArchiveGraphWriter writer(
      store != nullptr ? &store->MutableArchiveGraph() : nullptr, payload);
  return writer.AddTreeSourceLink(treeNode, treeSourceRefs, chunkId) &&
         writer.AddTreeSurfaceLink(treeNode,
                                   treeSourceRefs.SurfaceSourceNode());
}

void CPlugTreeVisualArchivePayload::Diagnose(
    const CGameCtnReplayStaticSolidArchiveNodeGraph *nodes) const {
  if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") == nullptr || nodes == nullptr) {
    return;
  }
  const auto printNode = [&](const char *role, ArchiveNodeReference reference) {
    const auto *node = nodes->FindNode(reference);
    std::fprintf(stderr,
                 "tree source %s ref=%u class=0x%08x external=%d name=%s\n",
                 role, reference.Index(),
                 node != nullptr ? node->ClassId() : 0u,
                 node != nullptr ? node->IsExternal() : 0,
                 node != nullptr ? node->Name().c_str() : "");
  };
  printNode("visual", treeSourceRefs.VisualNode());
  printNode("shader", treeSourceRefs.ShaderNode());
  printNode("material", treeSourceRefs.MaterialNode());
}

void CPlugTreeChildLinksArchivePayload::Reset(StaticSolidArchiveId newPayload,
                                              u32 newParentTreeNodeIndex,
                                              u32 newLinkKind) {
  payload = newPayload;
  parentTreeNode = ArchiveNodeReference::FromIndex(newParentTreeNodeIndex);
  linkKind = newLinkKind;
  progressLinkCount = 0u;
  childLinks.clear();
}

int CPlugTreeChildLinksArchivePayload::AppendChildLink(
    ArchiveNodeReference childNode, float farZ) {
  if (childNode.IsInvalid()) {
    return 1;
  }
  childLinks.push_back(ChildLink{childNode, farZ});
  return 1;
}

int CPlugTreeChildLinksArchivePayload::ReadTreeChildFastBuffer(
    CGameCtnReplayStaticSolidArchiveByteStream *byteStream,
    CGameCtnReplayStaticSolidArchiveNodeRefReader *nodeRefs) {
  if (byteStream == nullptr || nodeRefs == nullptr) {
    return 0;
  }
  u32 ignoredReservedWord = 0u;
  u32 count = 0u;
  if (!byteStream->ReadU32(&ignoredReservedWord) ||
      !byteStream->ReadU32(&count) || count > MaxChildLinkCount) {
    return 0;
  }
  progressLinkCount = count;
  childLinks.clear();
  childLinks.reserve(count);
  for (u32 i = 0u; i < count; i++) {
    ArchiveNodeReference childNode = ArchiveNodeReference::Invalid();
    if (!nodeRefs->ReadNodeRef(&childNode)) {
      return 0;
    }
    if (!AppendChildLink(childNode)) {
      return 0;
    }
  }
  return 1;
}

int CPlugTreeChildLinksArchivePayload::ReadVisualMipChildLinks(
    CGameCtnReplayStaticSolidArchiveByteStream *byteStream,
    CGameCtnReplayStaticSolidArchiveNodeRefReader *nodeRefs) {
  if (byteStream == nullptr || nodeRefs == nullptr) {
    return 0;
  }
  u32 count = 0u;
  if (!byteStream->ReadU32(&count) || count > MaxChildLinkCount) {
    return 0;
  }
  progressLinkCount = 0u;
  childLinks.clear();
  childLinks.reserve(count);
  for (u32 i = 0u; i < count; i++) {
    float farZ = 0.0f;
    ArchiveNodeReference childNode = ArchiveNodeReference::Invalid();
    if (!byteStream->ReadF32(&farZ) || !nodeRefs->ReadNodeRef(&childNode)) {
      return 0;
    }
    if (!childNode.IsInvalid()) {
      progressLinkCount++;
    }
    if (!AppendChildLink(childNode, farZ)) {
      return 0;
    }
  }
  return 1;
}

int CPlugTreeChildLinksArchivePayload::Install(
    CGameCtnReplayStaticSolidArchiveDecodeProgress *decodeProgress,
    StaticSolidArchiveLoadSession *store) const {
  if (decodeProgress != nullptr) {
    decodeProgress->RecordArchiveTreeChildLinks(progressLinkCount);
  }
  CGameCtnReplayStaticSolidArchiveGraphWriter writer(
      store != nullptr ? &store->MutableArchiveGraph() : nullptr, payload);
  for (const ChildLink &childLink : childLinks) {
    if (!writer.AddTreeChildLink(parentTreeNode, childLink.node, linkKind,
                                 childLink.farZ)) {
      return 0;
    }
  }
  return 1;
}

void CPlugTreeIdArchivePayload::Reset(StaticSolidArchiveId newPayload,
                                      u32 newTreeNodeIndex) {
  payload = newPayload;
  treeNode = ArchiveNodeReference::FromIndex(newTreeNodeIndex);
  treeId.SetInvalid();
  objectNode = ArchiveNodeReference::Invalid();
  treeIdName.clear();
}

int CPlugTreeIdArchivePayload::Read(
    CGameCtnReplayStaticSolidArchiveByteStream *byteStream,
    CGameCtnReplayStaticSolidArchiveCMwIdState *cmwIdState,
    CGameCtnReplayStaticSolidArchiveNodeRefReader *nodeRefs) {
  if (byteStream == nullptr || cmwIdState == nullptr || nodeRefs == nullptr) {
    return 0;
  }
  if (!cmwIdState->ReadId(*byteStream, &treeId)) {
    return 0;
  }
  const char *lastTreeIdText = cmwIdState->LastTextOrNull();
  treeIdName = lastTreeIdText != nullptr ? lastTreeIdText : "";
  if (!nodeRefs->ReadNodeRef(&objectNode)) {
    return 0;
  }
  if (objectNode.IsInvalid()) {
    return 1;
  }
  return cmwIdState->ReadSkip(*byteStream);
}

int CPlugTreeIdArchivePayload::Install(
    StaticSolidArchiveLoadSession *store) const {
  CGameCtnReplayStaticSolidArchiveGraphWriter writer(
      store != nullptr ? &store->MutableArchiveGraph() : nullptr, payload);
  writer.SetTreeId(treeNode, treeId,
                   treeIdName.empty() ? nullptr : treeIdName.c_str());
  return 1;
}

int CPlugTreeDiscardedRefArchivePayload::ReadSingleNodRef(
    CGameCtnReplayStaticSolidArchiveNodeRefReader *nodeRefs) {
  return nodeRefs != nullptr && nodeRefs->ReadNodPtr(nullptr);
}

int CGameCtnReplayStaticSolidArchiveTreeReader::ParseTreeChunk(
    const CGameCtnReplayStaticSolidArchiveChunkDispatchContext &context,
    u32 classId, u32 chunkId) {
  if (context.byteStream == nullptr || context.cmwIdState == nullptr ||
      context.nodeRefs == nullptr) {
    return 0;
  }

  const u32 treeNodeIndex = context.currentArchiveNode.Index();
  CGameCtnReplayStaticSolidArchiveByteStream *byteStream = context.byteStream;
  StaticSolidArchiveLoadSession *store = context.materialStore;
  const StaticSolidArchiveId selectedPayload = context.payload;
  CGameCtnReplayStaticSolidArchiveNodeRefReader *nodeRefs = context.nodeRefs;

  if (classId == TMNF_CLASS_CPlugTreeLight) {
    if (IsCPlugTreeLightBaseArchiveChunk(chunkId)) {
      return 1;
    }
    if (chunkId ==
        ArchiveChunkIdValue(CPlugTreeLightArchiveChunkId::LightRef)) {
      ArchiveNodeReference lightNode = ArchiveNodeReference::Invalid();
      if (!context.nodeRefs->ReadNodeRef(&lightNode)) {
        return 0;
      }
      const auto *node = context.archiveNodeGraph != nullptr
          ? context.archiveNodeGraph->FindNode(lightNode) : nullptr;
      const CPlugFilePack *pack = store != nullptr
          ? store->ExternalPack() : nullptr;
      CGameCtnReplayStaticSolidExternalNodePathResult path;
      int hasPath = node != nullptr &&
          CGameCtnReplayStaticSolidExternalNodePathResolver::
              BuildPlainAndTrySelectedPath(
                  context.externalFolders, pack,
                  node->ExternalNodeRef(), 1, &path);
      if ((!hasPath || !path.HasSelectedPath()) &&
          node != nullptr &&
          TryPayloadRootLightPath(
              store, selectedPayload, node->ExternalNodeRef(), &path)) {
        hasPath = 1;
      }
      CPlugLightDefinition light;
      bool decoded = false;
      if (hasPath && path.HasSelectedPath() && pack != nullptr) {
        ByteBuffer bytes;
        decoded = pack->ExtractPath(path.SelectedPath(), &bytes) &&
            DecodeStaticSolidLightGbx(
                bytes.Data(), bytes.Size(), path.PlainPath(),
                path.SelectedPath(), &light);
      }
      if (decoded && store != nullptr) {
        CGameCtnReplayStaticSolidArchiveGraphWriter writer(
            &store->MutableArchiveGraph(), selectedPayload);
        if (!writer.AddTreeLightLink(
                ArchiveNodeReference::FromIndex(treeNodeIndex), light)) {
          return 0;
        }
      }
      if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
        const char *payloadPath = store != nullptr
            ? store->PayloadPlainPath(selectedPayload) : nullptr;
        std::fprintf(stderr,
                     "tree light ref payload=%u payloadPath=%s tree=%u "
                     "light=%u present=%d external=%d "
                     "class=0x%08x folder=%u name=%s path=%s selected=%s "
                     "decoded=%d radius=%.3f color=%.3f,%.3f,%.3f\n",
                     selectedPayload.IsValid() ? selectedPayload.Index()
                                               : 0xffffffffu,
                     payloadPath != nullptr ? payloadPath : "",
                     treeNodeIndex, lightNode.Index(), node != nullptr,
                     node != nullptr && node->IsExternal(),
                     node != nullptr ? node->ClassId() : 0u,
                     node != nullptr ? node->FolderIndex() : 0xffffffffu,
                     node != nullptr ? node->Name().c_str() : "",
                     hasPath ? path.PlainPath() : "",
                     hasPath && path.HasSelectedPath()
                         ? path.SelectedPath() : "",
                     decoded, decoded ? light.radius : 0.0f,
                     decoded ? light.color.x : 0.0f,
                     decoded ? light.color.y : 0.0f,
                     decoded ? light.color.z : 0.0f);
      }
      return 1;
    }
  }

  if (classId == TMNF_CLASS_CPlugTreeVisualMip) {
    if (IsCPlugTreeVisualMipBaseArchiveChunk(chunkId)) {
      return 1;
    }
    if (chunkId ==
        ArchiveChunkIdValue(CPlugTreeVisualMipArchiveChunkId::ChildLinks)) {
      CPlugTreeChildLinksArchivePayload payload;
      payload.Reset(context.payload, treeNodeIndex, 1u);
      return payload.ReadVisualMipChildLinks(context.byteStream,
                                             context.nodeRefs) &&
             payload.Install(context.decodeProgress, context.materialStore);
    }
  }

  if (chunkId ==
      ArchiveChunkIdValue(CPlugTreeArchiveChunkId::SourceSurfaceRefs)) {
    CPlugTreeVisualArchivePayload payload;
    payload.Reset(context.payload, treeNodeIndex, chunkId);
    const int read = payload.ReadSurfaceRefs(context.nodeRefs);
    payload.Diagnose(context.archiveNodeGraph);
    return read && payload.Install(context.materialStore,
                                   context.archiveNodeGraph,
                                   context.externalFolders);
  }
  if (chunkId == ArchiveChunkIdValue(CPlugTreeArchiveChunkId::ChildBuffer)) {
    CPlugTreeChildLinksArchivePayload payload;
    payload.Reset(context.payload, treeNodeIndex, 0u);
    return payload.ReadTreeChildFastBuffer(context.byteStream,
                                           context.nodeRefs) &&
           payload.Install(context.decodeProgress, context.materialStore);
  }
  if (chunkId ==
      ArchiveChunkIdValue(CPlugTreeArchiveChunkId::TreeIdAndObject)) {
    CPlugTreeIdArchivePayload payload;
    payload.Reset(context.payload, treeNodeIndex);
    const int read = payload.Read(context.byteStream, context.cmwIdState,
                                  context.nodeRefs);
    return read && payload.Install(context.materialStore);
  }
  if (chunkId == ArchiveChunkIdValue(CPlugTreeArchiveChunkId::FuncTreeRef)) {
    ArchiveNodeReference funcNode = ArchiveNodeReference::Invalid();
    const int read = nodeRefs != nullptr && nodeRefs->ReadNodeRef(&funcNode);
    if (read && funcNode.IsValid() && context.materialStore != nullptr &&
        !context.materialStore->MutableArchiveGraph().TreeGraph().AddTreeFuncLink(
            CGameCtnReplayStaticSolidArchiveNodeIdentity::FromPayloadAndArchiveIndex(
                selectedPayload, treeNodeIndex),
            CGameCtnReplayStaticSolidArchiveNodeIdentity::FromPayloadAndArchiveIndex(
                selectedPayload, funcNode.Index()))) {
      return 0;
    }
    if (read && std::getenv("FOREVERVIEWER_SUBVISUAL_SEQUENCE")) {
      std::fprintf(stderr,
                   "tree func payload=%u tree=%u func=%u\n",
                   selectedPayload.IsValid() ? selectedPayload.Index()
                                             : 0xffffffffu,
                   treeNodeIndex,
                   funcNode.IsValid() ? funcNode.Index() : 0xffffffffu);
    }
    return read;
  }
  if (chunkId == ArchiveChunkIdValue(
                     CPlugTreeArchiveChunkId::SourceSurfaceGeneratorRefs)) {
    CPlugTreeVisualArchivePayload payload;
    payload.Reset(selectedPayload, treeNodeIndex, chunkId);
    const int read = payload.ReadSurfaceGeneratorRefs(nodeRefs);
    payload.Diagnose(context.archiveNodeGraph);
    return read && payload.Install(store, context.archiveNodeGraph,
                                   context.externalFolders);
  }
  if (chunkId ==
      ArchiveChunkIdValue(
          CPlugTreeArchiveChunkId::SourceMaterialSurfaceGeneratorRefs)) {
    CPlugTreeVisualArchivePayload payload;
    payload.Reset(selectedPayload, treeNodeIndex, chunkId);
    const int read = payload.ReadMaterialSurfaceGeneratorRefs(nodeRefs);
    payload.Diagnose(context.archiveNodeGraph);
    return read && payload.Install(store, context.archiveNodeGraph,
                                   context.externalFolders);
  }
  if (chunkId ==
      ArchiveChunkIdValue(CPlugTreeArchiveChunkId::StateAndTransformA)) {
    u32 encodedFlags = 0u;
    CPlugTreeStateArchivePayload payload;
    payload.Reset(selectedPayload, treeNodeIndex, chunkId);
    return byteStream->ReadU32(&encodedFlags) &&
           payload.ReadStateAndTransform(
               byteStream,
               StaticSolidArchiveTreeStateFlags::FromCPlugTreeChunk0904f010(
                   encodedFlags)) &&
           payload.Install(store);
  }
  if (chunkId ==
      ArchiveChunkIdValue(CPlugTreeArchiveChunkId::StateAndTransformB)) {
    u32 encodedFlags = 0u;
    if (!byteStream->ReadU32(&encodedFlags) || !byteStream->Skip(4u)) {
      return 0;
    }
    CPlugTreeStateArchivePayload payload;
    payload.Reset(selectedPayload, treeNodeIndex, chunkId);
    return payload.ReadStateAndTransform(
               byteStream,
               StaticSolidArchiveTreeStateFlags::Low17Or2800(encodedFlags)) &&
           payload.Install(store);
  }
  if (chunkId ==
      ArchiveChunkIdValue(CPlugTreeArchiveChunkId::StateAndTransformC)) {
    u32 encodedFlags = 0u;
    CPlugTreeStateArchivePayload payload;
    payload.Reset(selectedPayload, treeNodeIndex, chunkId);
    return byteStream->ReadU32(&encodedFlags) &&
           payload.ReadStateAndTransform(
               byteStream,
               StaticSolidArchiveTreeStateFlags::FullOr2800(encodedFlags)) &&
           payload.Install(store);
  }
  if (chunkId == ArchiveChunkIdValue(
                     CPlugTreeArchiveChunkId::SourceSurfaceGeneratorRefs2)) {
    CPlugTreeVisualArchivePayload payload;
    payload.Reset(selectedPayload, treeNodeIndex, chunkId);
    const int read = payload.ReadSurfaceGeneratorRefs(nodeRefs);
    payload.Diagnose(context.archiveNodeGraph);
    return read && payload.Install(store, context.archiveNodeGraph,
                                   context.externalFolders);
  }
  if (chunkId ==
      ArchiveChunkIdValue(CPlugTreeArchiveChunkId::StateAndTransformD)) {
    u32 encodedFlags = 0u;
    CPlugTreeStateArchivePayload payload;
    payload.Reset(selectedPayload, treeNodeIndex, chunkId);
    return byteStream->ReadU32(&encodedFlags) &&
           payload.ReadStateAndTransform(
               byteStream,
               StaticSolidArchiveTreeStateFlags::FullOr2000(encodedFlags)) &&
           payload.Install(store);
  }
  if (IsCPlugTreeIgnoredStandaloneChunk(chunkId)) {
    return 1;
  }
  if (chunkId == ArchiveChunkIdValue(
                     CPlugTreeGeneratedArchiveChunkId::LocalBoxProviderRef)) {
    CPlugTreeDiscardedRefArchivePayload payload;
    return payload.ReadSingleNodRef(nodeRefs);
  }
  if (chunkId ==
      ArchiveChunkIdValue(
          CPlugTreeGeneratedArchiveChunkId::IsoBoolParentSolidRefs)) {
    CPlugTreeStateArchivePayload payload;
    payload.Reset(selectedPayload, treeNodeIndex, chunkId);
    return payload.ReadHasIsoBool(byteStream, 1, nodeRefs) &&
           payload.Install(store);
  }
  if (chunkId ==
      ArchiveChunkIdValue(CPlugTreeGeneratedArchiveChunkId::IsoBoolOnly)) {
    CPlugTreeStateArchivePayload payload;
    payload.Reset(selectedPayload, treeNodeIndex, chunkId);
    return payload.ReadHasIsoBool(byteStream, 0, nodeRefs) &&
           payload.Install(store);
  }
  if (chunkId == ArchiveChunkIdValue(
                     CPlugTreeGeneratedArchiveChunkId::SurfaceOnlySource)) {
    CPlugTreeVisualArchivePayload payload;
    payload.Reset(selectedPayload, treeNodeIndex, chunkId);
    return payload.ReadSurfaceOnly(nodeRefs) && payload.Install(store);
  }
  return 0;
}
