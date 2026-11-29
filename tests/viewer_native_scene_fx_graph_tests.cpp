#include "app/viewer/native_scene_fx_graph.h"

#include <cstdint>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <utility>
#include <vector>

namespace {

using forevervalidator::effects::SceneFxGraph;
using forevervalidator::effects::SceneFxGraphNode;
using foreverviewer::NativeSceneFxActivityInput;
using foreverviewer::NativeSceneFxBuildRuntimeGraph;
using foreverviewer::NativeSceneFxEffectKind;
using foreverviewer::NativeSceneFxGraphBridgeStatus;

void Check(bool condition, const char *message) {
  if (!condition) {
    throw std::runtime_error(message);
  }
}

SceneFxGraph InstalledArchiveShape() {
  SceneFxGraph graph;
  graph.rootArchiveNodeIndex = 100u;
  // Deliberately sparse and out of traversal order. Dense indices must follow
  // this decoded order while every edge is resolved by archive ID.
  graph.nodes = {
      {500u, 9u, "Colors.SceneFx.Gbx", 0x0a034000u,
       {700u, 900u}, 0u, 0u},
      {100u, 1u, "HeadTrack.SceneFx.Gbx", 0x0a044000u,
       {250u}, 0u, 0u},
      {900u, 13u, "MotionBlur.SceneFx.Gbx", 0x0a078000u,
       {}, 0u, 0u},
      {300u, 7u, "Bloom.SceneFx.Gbx", 0x0a03b000u,
       {500u}, 0u, 0u},
      {250u, 3u, "SSAA.SceneFx.Gbx", 0x0a035000u,
       {275u}, 0u, 0u},
      {700u, 11u, "DepthOfField.SceneFx.Gbx", 0x0a077000u,
       {}, 0u, 0u},
      {275u, 5u, "Stereoscopy.SceneFx.Gbx", 0x0a043000u,
       {300u}, 0u, 0u},
  };
  return graph;
}

std::vector<NativeSceneFxActivityInput> InstalledActivityByDenseIndex() {
  return {
      {true, true},   // Colors 500
      {false, true},  // HeadTrack 100
      {false, true},  // MotionBlur 900
      {true, true},   // Bloom 300
      {false, true},  // SSAA 250
      {false, true},  // DepthOfField 700
      {false, true},  // Stereoscopy 275
  };
}

void TestSparseArchiveBridgeAndLifecycle() {
  auto result = NativeSceneFxBuildRuntimeGraph(InstalledArchiveShape());
  Check(result.Complete() &&
            result.denseArchiveNodeIndices ==
                std::vector<std::uint32_t>(
                    {500u, 100u, 900u, 300u, 250u, 700u, 275u}) &&
            result.runtime.NodeCount() == 7u,
        "sparse SceneFx archive IDs changed dense ordering");

  const auto *colors = result.runtime.Node(0u);
  const auto *root = result.runtime.Node(1u);
  const auto *unknown = result.runtime.Node(2u);
  Check(colors != nullptr && root != nullptr && unknown != nullptr &&
            colors->effectKind == NativeSceneFxEffectKind::Colors &&
            colors->orderedInputs == std::vector<std::size_t>({5u, 2u}) &&
            colors->selectedInput == 0u && !colors->active &&
            root->effectKind == NativeSceneFxEffectKind::HeadTrack &&
            root->orderedInputs == std::vector<std::size_t>({4u}) &&
            !root->active &&
            unknown->effectKind == NativeSceneFxEffectKind::MotionBlur &&
            !unknown->active,
        "SceneFx effect class, edge order, selection, or initial state changed");

  Check(result.runtime.BindSceneAllInputs().Complete() &&
            !result.runtime.CallbackNode().has_value(),
        "inactive SceneFx archive unexpectedly installed a callback");
  const auto activity = InstalledActivityByDenseIndex();
  Check(result.runtime.UpdateAllActivity(true, activity).Complete() &&
            result.runtime.Node(3u)->active && result.runtime.Node(0u)->active &&
            result.runtime.CallbackNode() == 3u &&
            result.runtime.BuildRenderRouteFromCallback() ==
                std::vector<std::size_t>({0u, 3u}),
        "explicit startup activity did not select Bloom over Colors");

  result.runtime.CleanPreservingActivity();
  Check(result.runtime.Node(3u)->active && result.runtime.Node(0u)->active &&
            !result.runtime.CallbackNode().has_value() &&
            result.runtime.BindSceneAllInputs().Complete() &&
            result.runtime.CallbackNode() == 0u &&
            result.runtime.UpdateAllActivity(true, activity).Complete() &&
            result.runtime.CallbackNode() == 0u &&
            result.runtime.BuildRenderRouteFromCallback() ==
                std::vector<std::size_t>({0u}),
        "SceneFx Clean/Bind/Update did not preserve the proven Colors callback");
}

void TestUnknownEffectClass() {
  SceneFxGraph graph;
  graph.rootArchiveNodeIndex = 41u;
  graph.nodes.push_back(
      {41u, 1u, "Unknown.SceneFx.Gbx", std::nullopt, {}, 0u, 0u});
  auto result = NativeSceneFxBuildRuntimeGraph(graph);
  Check(result.Complete() &&
            result.runtime.Node(0u)->effectKind ==
                NativeSceneFxEffectKind::Unsupported,
        "missing SceneFx effect class was inferred");
  graph.nodes[0].effectClassId = 0x12345678u;
  result = NativeSceneFxBuildRuntimeGraph(graph);
  Check(result.Complete() &&
            result.runtime.Node(0u)->effectKind ==
                NativeSceneFxEffectKind::Unsupported,
        "unknown SceneFx effect class was inferred");
}

void TestBindingExistingActivity() {
  const auto graph = InstalledArchiveShape();
  for (unsigned flags = 0u; flags != 4u; ++flags) {
    std::vector<bool> activity(graph.nodes.size(), false);
    activity[0] = (flags & 1u) != 0u;
    activity[3] = (flags & 2u) != 0u;
    auto result = NativeSceneFxBuildRuntimeGraph(graph, activity);
    Check(result.Complete() && result.runtime.BindSceneAllInputs().Complete(),
          "existing activity failed to bind");
    const auto route = result.runtime.BuildRenderRouteFromCallback();
    const auto expected = activity[0] ? std::vector<std::size_t>{0u}
        : activity[3] ? std::vector<std::size_t>{3u}
                      : std::vector<std::size_t>{};
    Check(route == expected &&
              result.runtime.Node(0u)->active == activity[0] &&
              result.runtime.Node(3u)->active == activity[3],
          "binding confused stored activity with callback ownership");
    result.runtime.CleanPreservingActivity();
    Check(result.runtime.BindSceneAllInputs().Complete() &&
              result.runtime.BuildRenderRouteFromCallback() == expected,
          "repeated binding changed stored activity or callback route");
  }

  std::vector<bool> activity(graph.nodes.size(), false);
  activity[0] = true;
  activity[2] = true;
  auto result = NativeSceneFxBuildRuntimeGraph(graph, activity);
  Check(result.Complete() && result.runtime.BindSceneAllInputs().Complete() &&
            result.runtime.Node(0u)->selectedInput == 0u &&
            result.runtime.BuildRenderRouteFromCallback() ==
                std::vector<std::size_t>{2u},
        "binding ignored the later active nonselected input");

  activity.pop_back();
  result = NativeSceneFxBuildRuntimeGraph(graph, activity);
  Check(result.status == NativeSceneFxGraphBridgeStatus::InvalidActivity &&
            !result.runtime.IsValid(),
        "mismatched existing activity count was accepted");
}

void TestIdentifierFailures() {
  SceneFxGraph duplicate;
  duplicate.rootArchiveNodeIndex = 8u;
  duplicate.nodes = {
      {8u, 1u, "A", 0x0a034000u, {}, 0u, 0u},
      {8u, 3u, "B", 0x0a03b000u, {}, 0u, 0u},
  };
  auto result = NativeSceneFxBuildRuntimeGraph(duplicate);
  Check(result.status == NativeSceneFxGraphBridgeStatus::DuplicateArchiveNode &&
            result.archiveNodeIndex == 8u && !result.runtime.IsValid(),
        "duplicate SceneFx archive node ID was accepted");

  SceneFxGraph missingRoot;
  missingRoot.rootArchiveNodeIndex = 99u;
  missingRoot.nodes.push_back(
      {8u, 1u, "A", 0x0a034000u, {}, 0u, 0u});
  result = NativeSceneFxBuildRuntimeGraph(missingRoot);
  Check(result.status == NativeSceneFxGraphBridgeStatus::MissingRoot &&
            result.archiveNodeIndex == 99u && !result.runtime.IsValid(),
        "missing SceneFx root archive ID was accepted");

  SceneFxGraph missingInput;
  missingInput.rootArchiveNodeIndex = 8u;
  missingInput.nodes.push_back(
      {8u, 1u, "A", 0x0a034000u, {1234u}, 0u, 0u});
  result = NativeSceneFxBuildRuntimeGraph(missingInput);
  Check(result.status == NativeSceneFxGraphBridgeStatus::MissingInput &&
            result.archiveNodeIndex == 1234u && !result.runtime.IsValid(),
        "missing SceneFx input archive ID was accepted");
}

void TestRuntimeTopologyValidation() {
  SceneFxGraph invalidSelection;
  invalidSelection.rootArchiveNodeIndex = 1u;
  invalidSelection.nodes = {
      {1u, 1u, "Root", 0x0a034000u, {2u}, 0u, 1u},
      {2u, 3u, "Child", 0x0a03b000u, {}, 0u, 0u},
  };
  auto result = NativeSceneFxBuildRuntimeGraph(invalidSelection);
  Check(result.status == NativeSceneFxGraphBridgeStatus::InvalidTopology &&
            !result.runtime.IsValid(),
        "SceneFx bridge replaced an invalid effective selection");

  SceneFxGraph cycle;
  cycle.rootArchiveNodeIndex = 10u;
  cycle.nodes = {
      {10u, 1u, "A", 0x0a034000u, {20u}, 0u, 0u},
      {20u, 3u, "B", 0x0a03b000u, {10u}, 0u, 0u},
  };
  result = NativeSceneFxBuildRuntimeGraph(cycle);
  Check(result.status == NativeSceneFxGraphBridgeStatus::InvalidTopology &&
            !result.runtime.IsValid(),
        "SceneFx bridge bypassed runtime cycle validation");

  SceneFxGraph unreachable;
  unreachable.rootArchiveNodeIndex = 10u;
  unreachable.nodes = {
      {10u, 1u, "Root", 0x0a034000u, {}, 0u, 0u},
      {20u, 3u, "Orphan", 0x0a03b000u, {}, 0u, 0u},
  };
  result = NativeSceneFxBuildRuntimeGraph(unreachable);
  Check(result.status == NativeSceneFxGraphBridgeStatus::InvalidTopology &&
            !result.runtime.IsValid(),
        "SceneFx bridge bypassed runtime reachability validation");
}

} // namespace

int main() {
  try {
    TestSparseArchiveBridgeAndLifecycle();
    TestUnknownEffectClass();
    TestBindingExistingActivity();
    TestIdentifierFailures();
    TestRuntimeTopologyValidation();
    std::cout << "Native SceneFx graph bridge tests passed\n";
    return 0;
  } catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
