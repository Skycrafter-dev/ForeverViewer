#ifndef FOREVERVALIDATOR_NATIVE_SCENE_FX_GRAPH_H
#define FOREVERVALIDATOR_NATIVE_SCENE_FX_GRAPH_H

#include <cstddef>
#include <cstdint>
#include <limits>
#include <unordered_map>
#include <utility>
#include <vector>

#include "app/viewer/native_scene_fx_runtime.h"
#include "format/effects/scene_fx_graph_gbx_reader.h"

namespace foreverviewer {

enum class NativeSceneFxGraphBridgeStatus {
  Applied,
  DuplicateArchiveNode,
  MissingRoot,
  MissingInput,
  InvalidTopology,
  InvalidActivity,
};

struct NativeSceneFxGraphBridgeResult {
  NativeSceneFxGraphBridgeStatus status =
      NativeSceneFxGraphBridgeStatus::InvalidTopology;
  std::uint32_t archiveNodeIndex = std::numeric_limits<std::uint32_t>::max();
  std::vector<std::uint32_t> denseArchiveNodeIndices;
  NativeSceneFxRuntime runtime;

  bool Complete() const {
    return status == NativeSceneFxGraphBridgeStatus::Applied;
  }
};

inline NativeSceneFxGraphBridgeResult NativeSceneFxBuildRuntimeGraph(
    const forevervalidator::effects::SceneFxGraph &archive,
    const std::vector<bool> &initialActivity) {
  NativeSceneFxGraphBridgeResult result;
  if (!initialActivity.empty() &&
      initialActivity.size() != archive.nodes.size()) {
    result.status = NativeSceneFxGraphBridgeStatus::InvalidActivity;
    return result;
  }
  std::unordered_map<std::uint32_t, std::size_t> denseIndex;
  denseIndex.reserve(archive.nodes.size());
  result.denseArchiveNodeIndices.reserve(archive.nodes.size());

  for (std::size_t index = 0u; index < archive.nodes.size(); ++index) {
    const std::uint32_t archiveNodeIndex =
        archive.nodes[index].archiveNodeIndex;
    if (!denseIndex.emplace(archiveNodeIndex, index).second) {
      result.status = NativeSceneFxGraphBridgeStatus::DuplicateArchiveNode;
      result.archiveNodeIndex = archiveNodeIndex;
      return result;
    }
    result.denseArchiveNodeIndices.push_back(archiveNodeIndex);
  }

  const auto root = denseIndex.find(archive.rootArchiveNodeIndex);
  if (root == denseIndex.end()) {
    result.status = NativeSceneFxGraphBridgeStatus::MissingRoot;
    result.archiveNodeIndex = archive.rootArchiveNodeIndex;
    return result;
  }

  std::vector<NativeSceneFxNodeDefinition> nodes;
  nodes.reserve(archive.nodes.size());
  for (const forevervalidator::effects::SceneFxGraphNode &archiveNode :
       archive.nodes) {
    NativeSceneFxNodeDefinition node;
    node.effectKind = NativeSceneFxEffectKindFromClassId(
        archiveNode.effectClassId.value_or(0u));
    node.selectedInput = archiveNode.selectedInput;
    // Binding existing activity is distinct from deciding CanActive. A
    // persistent native graph retains these bits when its scene changes.
    node.active = !initialActivity.empty() && initialActivity[nodes.size()];
    node.orderedInputs.reserve(archiveNode.inputArchiveNodeIndices.size());
    for (std::uint32_t childArchiveIndex :
         archiveNode.inputArchiveNodeIndices) {
      const auto child = denseIndex.find(childArchiveIndex);
      if (child == denseIndex.end()) {
        result.status = NativeSceneFxGraphBridgeStatus::MissingInput;
        result.archiveNodeIndex = childArchiveIndex;
        return result;
      }
      node.orderedInputs.push_back(child->second);
    }
    nodes.push_back(std::move(node));
  }

  // NativeSceneFxRuntime is the single authority for topology, selection,
  // reachability and parent ownership. The archive bridge only resolves IDs.
  if (!result.runtime.Initialize(std::move(nodes), root->second)) {
    result.status = NativeSceneFxGraphBridgeStatus::InvalidTopology;
    result.archiveNodeIndex = archive.rootArchiveNodeIndex;
    return result;
  }
  result.status = NativeSceneFxGraphBridgeStatus::Applied;
  result.archiveNodeIndex = archive.rootArchiveNodeIndex;
  return result;
}

inline NativeSceneFxGraphBridgeResult NativeSceneFxBuildRuntimeGraph(
    const forevervalidator::effects::SceneFxGraph &archive) {
  return NativeSceneFxBuildRuntimeGraph(archive, {});
}

} // namespace foreverviewer

#endif
