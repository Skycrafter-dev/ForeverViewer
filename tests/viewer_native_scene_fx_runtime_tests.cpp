#include "app/viewer/native_scene_fx_runtime.h"

#include <iostream>
#include <optional>
#include <utility>
#include <vector>

namespace {

using foreverviewer::NativeSceneFxActivityInput;
using foreverviewer::NativeSceneFxEffectKind;
using foreverviewer::NativeSceneFxNodeDefinition;
using foreverviewer::NativeSceneFxRuntime;
using foreverviewer::NativeSceneFxStatus;

bool Check(bool value, const char *message) {
  if (!value) {
    std::cerr << message << '\n';
  }
  return value;
}

std::vector<NativeSceneFxNodeDefinition> InstalledShape(bool active = false) {
  return {
      {NativeSceneFxEffectKind::HeadTrack, {1u}, 0u, active},
      {NativeSceneFxEffectKind::SuperSample, {2u}, 0u, active},
      {NativeSceneFxEffectKind::Stereoscopy, {3u}, 0u, active},
      {NativeSceneFxEffectKind::Bloom, {4u}, 0u, active},
      {NativeSceneFxEffectKind::Colors, {5u, 6u}, 0u, active},
      {NativeSceneFxEffectKind::DepthOfField, {}, 0u, active},
      {NativeSceneFxEffectKind::MotionBlur, {}, 0u, active},
  };
}

std::vector<NativeSceneFxActivityInput> CapturedActivity() {
  return {
      {false, true}, {false, true}, {false, true}, {true, true},
      {true, true},  {false, true}, {false, true},
  };
}

} // namespace

int main() {
  using foreverviewer::NativeSceneFxEffectKindFromClassId;

  bool okay = Check(NativeSceneFxEffectKindFromClassId(0x0a03b000u) ==
                            NativeSceneFxEffectKind::Bloom &&
                        NativeSceneFxEffectKindFromClassId(0x0a034000u) ==
                            NativeSceneFxEffectKind::Colors &&
                        NativeSceneFxEffectKindFromClassId(0x12345678u) ==
                            NativeSceneFxEffectKind::Unsupported,
                    "SceneFx class mapping differs");

  NativeSceneFxRuntime runtime;
  okay &= Check(runtime.Initialize(InstalledShape(), 0u) &&
                    runtime.BindSceneAllInputs().Complete(),
                "installed SceneFx runtime graph was rejected");
  const auto activity = CapturedActivity();
  okay &= Check(runtime.UpdateAllActivity(true, activity).Complete() &&
                    runtime.Node(3u)->active && runtime.Node(4u)->active &&
                    runtime.CallbackNode() == 3u,
                "initial native Bloom/Colors activation differs");
  okay &= Check(runtime.BuildRenderRouteFromCallback() ==
                    std::vector<std::size_t>({4u, 3u}),
                "callback Bloom did not render selected Colors first");

  runtime.CleanPreservingActivity();
  okay &= Check(runtime.Node(3u)->active && runtime.Node(4u)->active &&
                    !runtime.CallbackNode().has_value() &&
                    runtime.BindSceneAllInputs().Complete() &&
                    runtime.CallbackNode() == 4u,
                "persistent all-input rebind did not end at Colors");
  okay &= Check(runtime.UpdateAllActivity(true, activity).Complete() &&
                    runtime.CallbackNode() == 4u &&
                    runtime.BuildRenderRouteFromCallback() ==
                        std::vector<std::size_t>({4u}),
                "unchanged activity replaced the rebound callback");

  auto disabled = activity;
  disabled[3u].isAlwaysActive = false;
  okay &= Check(runtime.UpdateAllActivity(true, disabled).Complete() &&
                    !runtime.Node(3u)->active && runtime.CallbackNode() == 4u,
                "inactive ancestor changed the selected descendant callback");
  okay &= Check(runtime.UpdateAllActivity(false, activity).Complete() &&
                    !runtime.Node(4u)->active,
                "scene disable did not stop active effects");

  NativeSceneFxRuntime cleanedUpdate;
  okay &= Check(cleanedUpdate.Initialize(InstalledShape(true), 0u) &&
                    cleanedUpdate.BindSceneAllInputs().Complete(),
                "active clean fixture was rejected");
  cleanedUpdate.CleanPreservingActivity();
  okay &= Check(
      cleanedUpdate.UpdateAllActivity(true, activity).Complete() &&
          !cleanedUpdate.Node(3u)->active && !cleanedUpdate.Node(4u)->active &&
          !cleanedUpdate.CallbackNode().has_value(),
      "activity update after Clean treated an absent scene as enabled");

  NativeSceneFxRuntime traversal;
  std::vector<NativeSceneFxNodeDefinition> traversalNodes{
      {NativeSceneFxEffectKind::Unsupported, {1u, 2u}, 0u, false},
      {NativeSceneFxEffectKind::Colors, {}, 0u, true},
      {NativeSceneFxEffectKind::MotionBlur, {}, 0u, true}};
  okay &= Check(traversal.Initialize(std::move(traversalNodes), 0u) &&
                    traversal.BindSceneAllInputs().Complete() &&
                    traversal.CallbackNode() == 2u,
                "later nonselected active input did not win all-input bind");
  okay &= Check(
      traversal.StartStop(2u, false, true, true).status ==
              NativeSceneFxStatus::ActivationRejected &&
          traversal.CallbackNode() == 2u && traversal.Node(2u)->active,
      "nonselected callback stop bypassed native ancestor selection");

  NativeSceneFxRuntime stopConflict;
  std::vector<NativeSceneFxNodeDefinition> stopConflictNodes{
      {NativeSceneFxEffectKind::Unsupported, {1u, 2u}, 0u, false},
      {NativeSceneFxEffectKind::Colors, {}, 0u, true},
      {NativeSceneFxEffectKind::Bloom, {}, 0u, true}};
  okay &= Check(
      stopConflict.Initialize(std::move(stopConflictNodes), 0u) &&
          stopConflict.BindSceneAllInputs().Complete() &&
          stopConflict.StartStop(2u, false, true, true).status ==
              NativeSceneFxStatus::ActivationRejected &&
          stopConflict.Node(0u)->selectedInput == 0u &&
          stopConflict.Node(2u)->active,
      "nonselected stop ignored the active selected branch");

  NativeSceneFxRuntime stopSelection;
  std::vector<NativeSceneFxNodeDefinition> stopSelectionNodes{
      {NativeSceneFxEffectKind::Unsupported, {1u, 2u}, 0u, false},
      {NativeSceneFxEffectKind::Colors, {}, 0u, false},
      {NativeSceneFxEffectKind::Bloom, {}, 0u, true}};
  okay &= Check(
      stopSelection.Initialize(std::move(stopSelectionNodes), 0u) &&
          stopSelection.BindSceneAllInputs().Complete() &&
          stopSelection.StartStop(2u, false, true, true).Complete() &&
          stopSelection.Node(0u)->selectedInput == 1u &&
          !stopSelection.Node(2u)->active &&
          !stopSelection.CallbackNode().has_value(),
      "successful nonselected stop did not select its ancestor path");

  NativeSceneFxRuntime selection;
  std::vector<NativeSceneFxNodeDefinition> selectionNodes{
      {NativeSceneFxEffectKind::Unsupported, {1u, 2u}, 0u, false},
      {NativeSceneFxEffectKind::Colors, {}, 0u, false},
      {NativeSceneFxEffectKind::Bloom, {}, 0u, false}};
  okay &= Check(selection.Initialize(std::move(selectionNodes), 0u) &&
                    selection.BindSceneAllInputs().Complete() &&
                    selection.StartStop(2u, true, true, true).Complete() &&
                    selection.Node(0u)->selectedInput == 1u &&
                    selection.CallbackNode() == 2u,
                "activation did not select its ancestor path");

  NativeSceneFxRuntime fallback;
  std::vector<NativeSceneFxNodeDefinition> fallbackNodes{
      {NativeSceneFxEffectKind::Bloom, {1u}, 0u, false},
      {NativeSceneFxEffectKind::Colors, {}, 0u, false}};
  okay &= Check(
      fallback.Initialize(std::move(fallbackNodes), 0u) &&
          fallback.BindSceneAllInputs().Complete() &&
          fallback.StartStop(0u, true, true, true).Complete() &&
          fallback.StartStop(1u, true, true, true).Complete() &&
          fallback.CallbackNode() == 0u &&
          fallback.StartStop(0u, false, true, true).Complete() &&
          fallback.CallbackNode() == 1u,
      "callback deactivation did not choose its first active selected child");

  NativeSceneFxRuntime conflict;
  std::vector<NativeSceneFxNodeDefinition> conflictNodes{
      {NativeSceneFxEffectKind::Unsupported, {1u, 2u}, 0u, false},
      {NativeSceneFxEffectKind::Colors, {}, 0u, true},
      {NativeSceneFxEffectKind::Bloom, {}, 0u, false}};
  okay &= Check(conflict.Initialize(std::move(conflictNodes), 0u) &&
                    conflict.BindSceneAllInputs().Complete() &&
                    conflict.StartStop(2u, true, true, true).status ==
                        NativeSceneFxStatus::ActivationRejected &&
                    conflict.Node(0u)->selectedInput == 0u,
                "selected active branch did not reject competing activation");

  NativeSceneFxRuntime partialSelection;
  std::vector<NativeSceneFxNodeDefinition> partialSelectionNodes{
      {NativeSceneFxEffectKind::Unsupported, {1u, 4u}, 1u, false},
      {NativeSceneFxEffectKind::Unsupported, {2u, 3u}, 0u, false},
      {NativeSceneFxEffectKind::DepthOfField, {}, 0u, false},
      {NativeSceneFxEffectKind::Colors, {}, 0u, false},
      {NativeSceneFxEffectKind::Bloom, {}, 0u, true}};
  okay &= Check(
      partialSelection.Initialize(std::move(partialSelectionNodes), 0u) &&
          partialSelection.BindSceneAllInputs().Complete() &&
          partialSelection.StartStop(3u, true, true, true).status ==
              NativeSceneFxStatus::ActivationRejected &&
          partialSelection.Node(0u)->selectedInput == 1u &&
          partialSelection.Node(1u)->selectedInput == 1u &&
          !partialSelection.Node(3u)->active,
      "higher rejection rolled back the native lower selection mutation");

  NativeSceneFxRuntime unsupported;
  auto unknown = CapturedActivity();
  unknown[3u].effectCanActivate.reset();
  okay &= Check(
      unsupported.Initialize(InstalledShape(), 0u) &&
          unsupported.BindSceneAllInputs().Complete() &&
          unsupported.UpdateAllActivity(true, unknown).status ==
              NativeSceneFxStatus::UnsupportedPredicate &&
          !unsupported.Node(3u)->active && !unsupported.Node(4u)->active &&
          !unsupported.CallbackNode().has_value(),
      "unsupported capability partially mutated later ordered inputs");
  unknown = CapturedActivity();
  unknown[0u].isAlwaysActive.reset();
  okay &= Check(unsupported.UpdateAllActivity(true, unknown).status ==
                        NativeSceneFxStatus::UnsupportedPredicate &&
                    !unsupported.Node(3u)->active &&
                    !unsupported.Node(4u)->active &&
                    !unsupported.CallbackNode().has_value(),
                "unsupported always-active predicate mutated runtime state");

  NativeSceneFxRuntime bloomOff;
  auto bloomOffActivity = CapturedActivity();
  bloomOffActivity[3u].isAlwaysActive = false;
  okay &=
      Check(bloomOff.Initialize(InstalledShape(), 0u) &&
                bloomOff.BindSceneAllInputs().Complete() &&
                bloomOff.UpdateAllActivity(true, bloomOffActivity).Complete() &&
                bloomOff.CallbackNode() == 4u,
            "Bloom display flag off did not leave Colors as callback");
  NativeSceneFxRuntime colorsOff;
  auto colorsOffActivity = CapturedActivity();
  colorsOffActivity[4u].isAlwaysActive = false;
  okay &= Check(
      colorsOff.Initialize(InstalledShape(), 0u) &&
          colorsOff.BindSceneAllInputs().Complete() &&
          colorsOff.UpdateAllActivity(true, colorsOffActivity).Complete() &&
          colorsOff.CallbackNode() == 3u &&
          colorsOff.BuildRenderRouteFromCallback() ==
              std::vector<std::size_t>({3u}),
      "Colors display flag off did not leave Bloom-only route");
  NativeSceneFxRuntime noBloomCapability;
  auto noBloomCapabilityActivity = CapturedActivity();
  noBloomCapabilityActivity[3u].effectCanActivate = false;
  okay &= Check(
      noBloomCapability.Initialize(InstalledShape(), 0u) &&
          noBloomCapability.BindSceneAllInputs().Complete() &&
          noBloomCapability.UpdateAllActivity(true, noBloomCapabilityActivity)
                  .status == NativeSceneFxStatus::ActivationRejected &&
          !noBloomCapability.Node(3u)->active &&
          noBloomCapability.CallbackNode() == 4u,
      "failed Bloom capability blocked supported Colors update");

  NativeSceneFxRuntime invalid;
  std::vector<NativeSceneFxNodeDefinition> invalidNodes{
      {NativeSceneFxEffectKind::Unsupported, {1u, 2u}, 0u, false},
      {NativeSceneFxEffectKind::Colors, {2u}, 0u, false},
      {NativeSceneFxEffectKind::Bloom, {1u}, 0u, false}};
  okay &= Check(!invalid.Initialize(std::move(invalidNodes), 0u),
                "cyclic SceneFx graph was accepted");

  constexpr std::size_t DeepNodeCount = 32768u;
  std::vector<NativeSceneFxNodeDefinition> deepNodes(DeepNodeCount);
  for (std::size_t index = 0u; index + 1u < deepNodes.size(); ++index) {
    deepNodes[index].orderedInputs.push_back(index + 1u);
  }
  deepNodes.back().active = true;
  NativeSceneFxRuntime deep;
  okay &= Check(
      deep.Initialize(std::move(deepNodes), 0u) &&
          deep.BindSceneAllInputs().Complete() &&
          deep.CallbackNode() == DeepNodeCount - 1u &&
          deep.BuildRenderRouteFromCallback() ==
              std::vector<std::size_t>({DeepNodeCount - 1u}),
      "deep valid SceneFx graph exhausted recursive traversal");
  return okay ? 0 : 1;
}
