#ifndef FOREVERVALIDATOR_NATIVE_SCENE_FX_RUNTIME_H
#define FOREVERVALIDATOR_NATIVE_SCENE_FX_RUNTIME_H

#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <utility>
#include <vector>

namespace foreverviewer {

enum class NativeSceneFxEffectKind {
  Unsupported,
  HeadTrack,
  SuperSample,
  Stereoscopy,
  Bloom,
  Colors,
  DepthOfField,
  MotionBlur,
};

inline NativeSceneFxEffectKind
NativeSceneFxEffectKindFromClassId(std::uint32_t classId) {
  switch (classId) {
  case 0x0a044000u:
    return NativeSceneFxEffectKind::HeadTrack;
  case 0x0a035000u:
    return NativeSceneFxEffectKind::SuperSample;
  case 0x0a043000u:
    return NativeSceneFxEffectKind::Stereoscopy;
  case 0x0a03b000u:
    return NativeSceneFxEffectKind::Bloom;
  case 0x0a034000u:
    return NativeSceneFxEffectKind::Colors;
  case 0x0a077000u:
    return NativeSceneFxEffectKind::DepthOfField;
  case 0x0a078000u:
    return NativeSceneFxEffectKind::MotionBlur;
  default:
    return NativeSceneFxEffectKind::Unsupported;
  }
}

struct NativeSceneFxNodeDefinition {
  NativeSceneFxEffectKind effectKind = NativeSceneFxEffectKind::Unsupported;
  std::vector<std::size_t> orderedInputs;
  std::size_t selectedInput = 0u;
  bool active = false;
};

// These values are the effect-specific native virtual results after the
// caller has evaluated hardware, material, display, and capacity inputs.
// The runtime still applies CSceneFxNod's selected-branch conflict rule.
struct NativeSceneFxActivityInput {
  std::optional<bool> isAlwaysActive;
  std::optional<bool> effectCanActivate;
};

enum class NativeSceneFxStatus {
  Applied,
  InvalidGraph,
  UnsupportedPredicate,
  ActivationRejected,
};

struct NativeSceneFxOperationResult {
  NativeSceneFxStatus status = NativeSceneFxStatus::Applied;
  std::size_t nodeIndex = std::numeric_limits<std::size_t>::max();

  bool Complete() const { return status == NativeSceneFxStatus::Applied; }
};

class NativeSceneFxRuntime {
public:
  bool Initialize(std::vector<NativeSceneFxNodeDefinition> nodes,
                  std::size_t rootNode) {
    nodes_ = std::move(nodes);
    rootNode_ = rootNode;
    parents_.assign(nodes_.size(), NoNode);
    callbackNode_.reset();
    bound_ = false;
    valid_ = ValidateGraph();
    if (!valid_) {
      nodes_.clear();
      parents_.clear();
      rootNode_ = NoNode;
    }
    return valid_;
  }

  bool IsValid() const { return valid_; }
  bool IsBound() const { return bound_; }
  std::size_t NodeCount() const { return nodes_.size(); }
  std::optional<std::size_t> CallbackNode() const { return callbackNode_; }

  const NativeSceneFxNodeDefinition *Node(std::size_t nodeIndex) const {
    return nodeIndex < nodes_.size() ? &nodes_[nodeIndex] : nullptr;
  }

  void CleanPreservingActivity() {
    callbackNode_.reset();
    bound_ = false;
  }

  NativeSceneFxOperationResult BindSceneAllInputs() {
    if (!valid_) {
      return {NativeSceneFxStatus::InvalidGraph, NoNode};
    }
    callbackNode_.reset();
    bound_ = true;
    BindNode(rootNode_);
    return {};
  }

  NativeSceneFxOperationResult
  UpdateAllActivity(bool sceneEffectsEnabled,
                    const std::vector<NativeSceneFxActivityInput> &activity) {
    if (!valid_ || activity.size() != nodes_.size()) {
      return {NativeSceneFxStatus::InvalidGraph, NoNode};
    }
    const std::vector<std::size_t> order = AllInputOrder();
    if (bound_ && sceneEffectsEnabled) {
      for (std::size_t nodeIndex : order) {
        const NativeSceneFxActivityInput &input = activity[nodeIndex];
        if (!input.isAlwaysActive.has_value() ||
            (*input.isAlwaysActive && !nodes_[nodeIndex].active &&
             !input.effectCanActivate.has_value())) {
          return {NativeSceneFxStatus::UnsupportedPredicate, nodeIndex};
        }
      }
    }

    NativeSceneFxOperationResult result;
    // StartStopSafe sees no enabled scene after Clean, even if the external
    // display setting remains enabled.
    const bool effectiveSceneEnabled = bound_ && sceneEffectsEnabled;
    for (std::size_t nodeIndex : order) {
      UpdateNode(nodeIndex, effectiveSceneEnabled, activity, &result);
    }
    return result;
  }

  NativeSceneFxOperationResult
  StartStop(std::size_t nodeIndex, bool start, bool sceneEffectsEnabled,
            std::optional<bool> effectCanActivate) {
    if (!valid_ || nodeIndex >= nodes_.size()) {
      return {NativeSceneFxStatus::InvalidGraph, nodeIndex};
    }
    if (start) {
      if (!effectCanActivate.has_value()) {
        return {NativeSceneFxStatus::UnsupportedPredicate, nodeIndex};
      }
      if (!*effectCanActivate || !sceneEffectsEnabled || !bound_ ||
          !FirstMismatchedBranchAllowsActivation(nodeIndex)) {
        return {NativeSceneFxStatus::ActivationRejected, nodeIndex};
      }
    }

    bool activeAncestor = false;
    std::size_t child = nodeIndex;
    for (std::size_t parent = parents_[child]; parent != NoNode;
         child = parent, parent = parents_[parent]) {
      NativeSceneFxNodeDefinition &parentNode = nodes_[parent];
      if (parentNode.orderedInputs[parentNode.selectedInput] != child) {
        if (IsActiveThisOrSelectedChild(
                parentNode.orderedInputs[parentNode.selectedInput])) {
          return {NativeSceneFxStatus::ActivationRejected, nodeIndex};
        }
        const auto found = FindInput(parentNode, child);
        if (!found.has_value()) {
          return {NativeSceneFxStatus::InvalidGraph, nodeIndex};
        }
        parentNode.selectedInput = *found;
      }
      if (parentNode.active) {
        activeAncestor = true;
        break;
      }
    }

    nodes_[nodeIndex].active = start;
    if (!activeAncestor) {
      if (start) {
        callbackNode_ = nodeIndex;
      } else if (bound_) {
        InstallStoppedNodeFallback(nodeIndex);
      }
    }
    return {};
  }

  std::vector<std::size_t> BuildRenderRouteFromCallback() const {
    std::vector<std::size_t> route;
    if (!valid_ || !bound_ || !callbackNode_.has_value() ||
        *callbackNode_ >= nodes_.size()) {
      return route;
    }
    std::vector<std::size_t> outerToInner;
    std::size_t current = *callbackNode_;
    while (current != NoNode) {
      outerToInner.push_back(current);
      current = SelectedChild(current);
      while (current != NoNode && !nodes_[current].active) {
        current = SelectedChild(current);
      }
    }
    route.assign(outerToInner.rbegin(), outerToInner.rend());
    return route;
  }

private:
  static constexpr std::size_t NoNode = std::numeric_limits<std::size_t>::max();

  bool ValidateGraph() {
    if (nodes_.empty() || rootNode_ >= nodes_.size()) {
      return false;
    }
    std::vector<unsigned char> state(nodes_.size(), 0u);
    struct Frame {
      std::size_t nodeIndex;
      std::size_t nextChild;
    };
    std::vector<Frame> stack;
    state[rootNode_] = 1u;
    stack.push_back({rootNode_, 0u});
    while (!stack.empty()) {
      Frame &frame = stack.back();
      NativeSceneFxNodeDefinition &node = nodes_[frame.nodeIndex];
      if ((!node.orderedInputs.empty() &&
           node.selectedInput >= node.orderedInputs.size()) ||
          (node.orderedInputs.empty() && node.selectedInput != 0u)) {
        return false;
      }
      if (frame.nextChild == node.orderedInputs.size()) {
        state[frame.nodeIndex] = 2u;
        stack.pop_back();
        continue;
      }
      const std::size_t child = node.orderedInputs[frame.nextChild++];
      if (child >= nodes_.size() || child == rootNode_ ||
          parents_[child] != NoNode || state[child] != 0u) {
        return false;
      }
      parents_[child] = frame.nodeIndex;
      state[child] = 1u;
      stack.push_back({child, 0u});
    }
    for (unsigned char nodeState : state) {
      if (nodeState != 2u) {
        return false;
      }
    }
    return parents_[rootNode_] == NoNode;
  }

  void BindNode(std::size_t nodeIndex) {
    std::vector<std::size_t> stack{nodeIndex};
    while (!stack.empty()) {
      const std::size_t current = stack.back();
      stack.pop_back();
      const NativeSceneFxNodeDefinition &node = nodes_[current];
      if (node.active) {
        callbackNode_ = current;
      }
      for (auto input = node.orderedInputs.rbegin();
           input != node.orderedInputs.rend(); ++input) {
        stack.push_back(*input);
      }
    }
  }

  std::vector<std::size_t> AllInputOrder() const {
    std::vector<std::size_t> order;
    order.reserve(nodes_.size());
    std::vector<std::size_t> stack{rootNode_};
    while (!stack.empty()) {
      const std::size_t current = stack.back();
      stack.pop_back();
      order.push_back(current);
      const NativeSceneFxNodeDefinition &node = nodes_[current];
      for (auto input = node.orderedInputs.rbegin();
           input != node.orderedInputs.rend(); ++input) {
        stack.push_back(*input);
      }
    }
    return order;
  }

  void SetFirstIssue(NativeSceneFxStatus status, std::size_t nodeIndex,
                     NativeSceneFxOperationResult *result) const {
    if (result->status == NativeSceneFxStatus::Applied) {
      result->status = status;
      result->nodeIndex = nodeIndex;
    }
  }

  void UpdateNode(std::size_t nodeIndex, bool sceneEffectsEnabled,
                  const std::vector<NativeSceneFxActivityInput> &activity,
                  NativeSceneFxOperationResult *result) {
    const NativeSceneFxActivityInput &input = activity[nodeIndex];
    if (!sceneEffectsEnabled) {
      if (nodes_[nodeIndex].active) {
        const NativeSceneFxOperationResult stopped =
            StartStop(nodeIndex, false, sceneEffectsEnabled, std::nullopt);
        if (!stopped.Complete()) {
          SetFirstIssue(stopped.status, nodeIndex, result);
        }
      }
    } else {
      // Unknown predicates were rejected transactionally before traversal.
      const bool desired = *input.isAlwaysActive;
      if (desired != nodes_[nodeIndex].active) {
        const NativeSceneFxOperationResult changed = StartStop(
            nodeIndex, desired, sceneEffectsEnabled, input.effectCanActivate);
        if (!changed.Complete()) {
          SetFirstIssue(changed.status, nodeIndex, result);
        }
      }
    }
  }

  void InstallStoppedNodeFallback(std::size_t nodeIndex) {
    if (callbackNode_ == nodeIndex) {
      callbackNode_.reset();
    }
    std::size_t fallback = SelectedChild(nodeIndex);
    while (fallback != NoNode && !nodes_[fallback].active) {
      fallback = SelectedChild(fallback);
    }
    if (fallback != NoNode) {
      callbackNode_ = fallback;
    }
  }

  bool FirstMismatchedBranchAllowsActivation(std::size_t nodeIndex) const {
    std::size_t child = nodeIndex;
    for (std::size_t parent = parents_[child]; parent != NoNode;
         child = parent, parent = parents_[parent]) {
      const std::size_t selected = SelectedChild(parent);
      if (selected != child) {
        return selected == NoNode || !IsActiveThisOrSelectedChild(selected);
      }
    }
    return true;
  }

  bool IsActiveThisOrSelectedChild(std::size_t nodeIndex) const {
    for (std::size_t current = nodeIndex; current != NoNode;
         current = SelectedChild(current)) {
      if (nodes_[current].active) {
        return true;
      }
    }
    return false;
  }

  std::size_t SelectedChild(std::size_t nodeIndex) const {
    const NativeSceneFxNodeDefinition &node = nodes_[nodeIndex];
    return node.orderedInputs.empty() ? NoNode
                                      : node.orderedInputs[node.selectedInput];
  }

  static std::optional<std::size_t>
  FindInput(const NativeSceneFxNodeDefinition &node, std::size_t child) {
    for (std::size_t index = 0u; index < node.orderedInputs.size(); ++index) {
      if (node.orderedInputs[index] == child) {
        return index;
      }
    }
    return std::nullopt;
  }

  std::vector<NativeSceneFxNodeDefinition> nodes_;
  std::vector<std::size_t> parents_;
  std::size_t rootNode_ = NoNode;
  std::optional<std::size_t> callbackNode_;
  bool bound_ = false;
  bool valid_ = false;
};

} // namespace foreverviewer

#endif
