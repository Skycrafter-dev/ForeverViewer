#include "app/viewer/native_world_render_state.h"

#include <cmath>
#include <cstdint>
#include <iostream>

namespace {

using foreverviewer::NativeEGxBlendFactor;
using foreverviewer::NativeEGxBlendOperation;
using foreverviewer::NativeWorldAutomaticRenderState;
using foreverviewer::NativeWorldDepthCompare;
using foreverviewer::NativeWorldDepthWritePolicy;
using foreverviewer::NativeWorldMainDelayedBuffer;
using foreverviewer::NativeWorldRenderState;
using foreverviewer::NativeWorldRenderStateInput;
using foreverviewer::NativeWorldRenderStateStatus;

bool Near(float left, float right) {
  return std::fabs(left - right) <= 1.0e-7f;
}

bool Check(bool condition, const char *message) {
  if (!condition)
    std::cerr << message << '\n';
  return condition;
}

bool CheckAlpha(const NativeWorldRenderState &state, bool enabled,
                std::int32_t compare, std::uint32_t reference) {
  return Check(
      state.alphaTestEnabled == enabled && state.alpha.compare == compare &&
          Near(state.alpha.reference, static_cast<float>(reference) / 255.0f),
      "native alpha state mismatch");
}

bool TestRallyHighQ() {
  NativeWorldRenderStateInput input{
      0x30039080u, 0x0e0000a4u, true, 128u};
  const auto withoutViewportQuality = NativeWorldAutomaticRenderState(input);
  input.viewportShadowQuality = 5u;
  const auto state = NativeWorldAutomaticRenderState(input);
  return Check(withoutViewportQuality.IsSupported(),
               "Rally's cleared bit 31 unnecessarily required viewport quality") &&
         Check(state.IsSupported(), "Rally HighQ state became unsupported") &&
         Check(state.delayedBuffer ==
                   NativeWorldMainDelayedBuffer::OutputAlpha415,
               "Rally HighQ left +415") &&
         Check(state.depthWrite == NativeWorldDepthWritePolicy::Enabled &&
                   state.depthTestEnabled &&
                   state.depthCompare == NativeWorldDepthCompare::LessEqual,
               "+415 main-camera depth state changed") &&
         Check(!state.blendingEnabled,
               "Rally HighQ unexpectedly enabled blending") &&
         Check(state.sourceFactor == NativeEGxBlendFactor::SourceAlpha &&
                   state.destinationFactor ==
                       NativeEGxBlendFactor::InverseSourceAlpha &&
                   state.blendOperation == NativeEGxBlendOperation::Add,
               "Rally HighQ apply factors changed") &&
         CheckAlpha(state, true, 3, 128);
}

bool TestIndexedOutputAlpha() {
  using foreverviewer::NativeIndexedWorldOutputAlphaShader;
  static_assert(NativeIndexedWorldOutputAlphaShader(
      "Techno\\Media\\Shader\\TDiff PX2 Trans PC3.Shader.Gbx"));
  static_assert(NativeIndexedWorldOutputAlphaShader(
      "Techno\\Media\\Shader\\TDiff PX2 Trans 2Sided PC3.Shader.Gbx"));
  static_assert(!NativeIndexedWorldOutputAlphaShader(
      "Techno\\Media\\Shader\\TDiff PX2 Sprite LowQ PC3.Shader.Gbx"));
  static_assert(!NativeIndexedWorldOutputAlphaShader(
      "Techno\\Media\\Shader\\VDep Fence PC3.Shader.Gbx"));
  static_assert(!NativeIndexedWorldOutputAlphaShader(
      "Techno\\Media\\Shader\\TDiffG PX2 CSpecL Trans PC3.Shader.Gbx"));
  // Transported maximum-quality inputs from all seven environment controls.
  // Original RenderVisual/Prepare execute all seven words into packed +415.
  for (const auto requirements : {0x30039880u, 0xb0039480u, 0xb0039680u,
                                  0xb0039880u, 0xb0039c80u, 0xb003b480u,
                                  0xb003b880u}) {
    for (const auto apply : {0x060000a4u, 0x0e0000a4u}) {
      NativeWorldRenderStateInput input{requirements, apply, true, 128u};
      input.viewportShadowQuality = 5u;
      input.passRenderState = 1u;
      input.passRenderStateAvailable = true;
      const auto state = NativeWorldAutomaticRenderState(input);
      if (!Check(state.IsSupported() && !state.blendingEnabled &&
                     state.delayedBuffer == NativeWorldMainDelayedBuffer::OutputAlpha415 &&
                     state.depthTestEnabled &&
                     state.depthWrite == NativeWorldDepthWritePolicy::Enabled &&
                     state.depthCompare == NativeWorldDepthCompare::LessEqual,
                 "indexed output alpha retained late transparent state") ||
          !CheckAlpha(state, true, 3, 128)) return false;
      input.effectiveRequirementFlags |= 0x100u;
      const auto distance = NativeWorldAutomaticRenderState(input);
      if (!Check(distance.IsSupported() && distance.blendingEnabled &&
                     distance.delayedBuffer == NativeWorldMainDelayedBuffer::Distance424 &&
                     distance.depthWrite == NativeWorldDepthWritePolicy::ForcedDisabled,
                 "indexed shader name overrode native distance requirement")) return false;
    }
  }
  return true;
}

bool TestLegacyViewportFallbackGate() {
  NativeWorldRenderStateInput input{
      0xb0039080u, 0x060000a4u, true, 128u};
  const auto unknown = NativeWorldAutomaticRenderState(input);
  input.viewportShadowQuality = 3u;
  const auto low = NativeWorldAutomaticRenderState(input);
  input.viewportShadowQuality = 4u;
  const auto high = NativeWorldAutomaticRenderState(input);
  input.viewportShadowQuality = 5u;
  const auto veryHigh = NativeWorldAutomaticRenderState(input);
  input.provenOutputAlphaAvailable = false;
  input.viewportShadowQuality.reset();
  const auto noAutomaticAlpha = NativeWorldAutomaticRenderState(input);
  return Check(unknown.status == NativeWorldRenderStateStatus::
                                     UnsupportedLegacyViewportBlend &&
                   low.status == NativeWorldRenderStateStatus::
                                     UnsupportedLegacyViewportBlend,
               "unknown/low Shadows guessed the legacy viewport branch") &&
         Check(high.IsSupported() && veryHigh.IsSupported(),
               "Shadows >=4 did not disprove the legacy viewport branch") &&
         Check(noAutomaticAlpha.IsSupported(),
               "sign bit affected a non-automatic-alpha state");
}

bool TestStadiumDirtGrid() {
  using foreverviewer::NativeIndexedWorldOpacityShader;
  static_assert(NativeIndexedWorldOpacityShader(
      "Techno2\\Media\\Shader\\TDiff_Spec_Nrm TOcc CSpecSoft PC3.Shader.Gbx"));
  static_assert(!NativeIndexedWorldOpacityShader(
      "Techno2\\Media\\Shader\\TDiff_Spec_Nrm TOcc CSpecSoftBlend PC3.Shader.Gbx"));
  static_assert(!NativeIndexedWorldOpacityShader(
      "Techno\\Media\\Shader\\TDiff_Spec_Nrm TOcc CSpecSoft PC3.Shader.Gbx"));
  static_assert(!NativeIndexedWorldOpacityShader(
      "Techno\\Media\\Shader\\TDiff PX2 Trans PC3.Shader.Gbx"));
  NativeWorldRenderStateInput input{0xb003f980u, 0x064000a4u, false, 128u};
  input.viewportShadowQuality = 5u;
  input.passRenderState = 1u;
  input.passRenderStateAvailable = true;
  const auto state = NativeWorldAutomaticRenderState(input);
  return Check(state.IsSupported() && state.blendingEnabled &&
                   state.delayedBuffer == NativeWorldMainDelayedBuffer::Distance424 &&
                   state.depthWrite == NativeWorldDepthWritePolicy::ForcedDisabled &&
                   state.depthTestEnabled &&
                   state.depthCompare == NativeWorldDepthCompare::LessEqual &&
                   state.sourceFactor == NativeEGxBlendFactor::SourceAlpha &&
                   state.destinationFactor == NativeEGxBlendFactor::InverseSourceAlpha &&
                   state.blendOperation == NativeEGxBlendOperation::Add,
               "Stadium dirt grid retained opaque or premultiplied state") &&
         CheckAlpha(state, true, 4, 0);
}

bool TestDistanceAutomaticAlpha() {
  const auto available =
      NativeWorldAutomaticRenderState({0x100u, 0x060000a4u, true, 128u});
  const auto unavailable =
      NativeWorldAutomaticRenderState({0x100u, 0x060000a4u, false, 128u});
  const auto forcedFallback =
      NativeWorldAutomaticRenderState({0x100u, 0x160000a4u, true, 128u});
  return Check(available.IsSupported() && unavailable.IsSupported() &&
                   forcedFallback.IsSupported(),
               "+424 automatic states became unsupported") &&
         Check(available.delayedBuffer ==
                       NativeWorldMainDelayedBuffer::Distance424 &&
                   available.depthWrite ==
                       NativeWorldDepthWritePolicy::ForcedDisabled &&
                   available.depthTestEnabled &&
                   available.depthCompare ==
                       NativeWorldDepthCompare::LessEqual &&
                   available.blendingEnabled,
               "+424 phase state changed") &&
         Check(available.sourceFactor == NativeEGxBlendFactor::One &&
                   available.destinationFactor ==
                       NativeEGxBlendFactor::InverseSourceAlpha,
               "available output alpha lost native source-factor rewrite") &&
         CheckAlpha(available, true, 3, 128) &&
         Check(unavailable.sourceFactor == NativeEGxBlendFactor::SourceAlpha,
               "unavailable output alpha rewrote source factor") &&
         CheckAlpha(unavailable, true, 4, 0) &&
         CheckAlpha(forcedFallback, true, 4, 0);
}

bool TestFixedFunctionAdditive() {
  using foreverviewer::NativeFixedFunctionWorldAdditiveShader;
  static_assert(NativeFixedFunctionWorldAdditiveShader(
      "Techno2\\Media\\Shader\\TSelfI Add PC0.Shader.Gbx"));
  static_assert(!NativeFixedFunctionWorldAdditiveShader(
      "Techno\\Media\\Shader\\TSelfI Add PC0.Shader.Gbx"));
  static_assert(NativeFixedFunctionWorldAdditiveShader(
      "Vehicles\\Media\\Shader\\SportCarBrakeDiscPC0.Shader.Gbx"));
  static_assert(NativeFixedFunctionWorldAdditiveShader(
      "Island\\Media\\Shader\\IslandBeachFoamPC3.Shader.Gbx"));
  static_assert(NativeFixedFunctionWorldAdditiveShader(
      "Alpine\\Media\\Shader\\AlpineSignsSelfIllumPC0.Shader.Gbx"));
  static_assert(NativeFixedFunctionWorldAdditiveShader(
      "Island\\Media\\Shader\\IslandLightSignsPC0.Shader.Gbx"));
  for (const auto requirements : {0xb0008980u, 0x80108980u, 0xb0008984u}) {
    for (const bool alpha : {false, true}) {
      const auto additive = NativeWorldAutomaticRenderState(
          {requirements, 0x06000021u, alpha, 128u});
      if (!Check(additive.IsSupported() && additive.blendingEnabled &&
                     additive.delayedBuffer == NativeWorldMainDelayedBuffer::Distance424 &&
                     additive.depthWrite == NativeWorldDepthWritePolicy::ForcedDisabled &&
                     additive.sourceFactor == NativeEGxBlendFactor::One &&
                     additive.destinationFactor == NativeEGxBlendFactor::One &&
                     additive.blendOperation == NativeEGxBlendOperation::Add,
                 "zero-pass foam/sign/brake state lost native ONE/ONE distance blending") ||
          !CheckAlpha(additive, false, 6, 0)) return false;
    }
  }
  // R12 glow has no archived programmable pass. Undirty still builds its
  // first state block, without consuming a later-pass render-state override.
  const NativeWorldRenderStateInput input{0xb0038180u, 0x06000021u, false, 128u};
  const auto state = NativeWorldAutomaticRenderState(input);
  return Check(state.IsSupported() && !input.passRenderStateAvailable &&
                   state.delayedBuffer == NativeWorldMainDelayedBuffer::Distance424 &&
                   state.depthWrite == NativeWorldDepthWritePolicy::ForcedDisabled &&
                   state.depthTestEnabled && state.depthCompare == NativeWorldDepthCompare::LessEqual &&
                   state.blendingEnabled && state.sourceFactor == NativeEGxBlendFactor::One &&
                   state.destinationFactor == NativeEGxBlendFactor::One &&
                   state.blendOperation == NativeEGxBlendOperation::Add,
               "zero-pass glow lost its ordinary additive distance state") &&
         CheckAlpha(state, false, 6, 0);
}

bool TestAuthoredDepthBias() {
  using foreverviewer::NativeWorldAuthoredDepthBias;
  using foreverviewer::NativeWorldD24DepthBiasUnitsScale;
  const auto direct = NativeWorldD24DepthBiasUnitsScale(
      "NVIDIA Corporation", "NVIDIA GeForce RTX 5060/PCIe/SSE2");
  const auto zink = NativeWorldD24DepthBiasUnitsScale(
      "Mesa", "zink Vulkan 1.4(NVIDIA GeForce RTX 5060 (NVIDIA_PROPRIETARY))");
  if (!Check(direct == 8388608.0f && zink == 4194304.0f &&
                 !NativeWorldD24DepthBiasUnitsScale("Mesa", "llvmpipe") &&
                 !NativeWorldD24DepthBiasUnitsScale("Mesa", "zink Vulkan 1.4(NVK)") &&
                 !NativeWorldD24DepthBiasUnitsScale("NVIDIA Corporation", "") &&
                 !NativeWorldD24DepthBiasUnitsScale("", ""),
             "unknown backend guessed the D24 polygon-offset conversion")) return false;
  for (std::uint32_t selector = 0u; selector != 32u; ++selector) {
    const auto requirements = 0xb0008980u | (selector << 2u);
    const auto bias = NativeWorldAuthoredDepthBias(requirements);
    const auto state = NativeWorldAutomaticRenderState(
        {requirements, 0x06000021u, false, 128u});
    if (!Check(state.IsSupported() &&
                   state.depthBias.slope == bias.slope &&
                   state.depthBias.constant == bias.constant &&
                   bias.Enabled() == (selector != 0u && selector <= 16u),
               "prepared bias selector or zero-bias reset changed")) return false;
    if (selector <= 16u) {
      if (!Check(bias.slope == -static_cast<float>(selector) &&
                     bias.constant == static_cast<float>(selector) * -5.0e-6f &&
                     bias.constant * *direct == (bias.constant * *zink) * 2.0f,
                 "native slope/constant or backend power-of-two transport changed")) return false;
    } else if (!Check(bias.slope == 0.0f && bias.constant == 0.0f,
                      "native selector >16 did not reset bias")) return false;
  }
  const auto zero = NativeWorldAuthoredDepthBias(0u);
  return Check(std::signbit(zero.slope) && std::signbit(zero.constant),
               "selector zero lost native negative-zero recording");
}

bool TestSourceAlphaAdditive() {
  const auto available =
      NativeWorldAutomaticRenderState({0x100u, 0x06000024u, true, 128u});
  const auto unavailable =
      NativeWorldAutomaticRenderState({0x100u, 0x06000024u, false, 128u});
  return Check(available.IsSupported() && unavailable.IsSupported(),
               "source-alpha additive state became unsupported") &&
         Check(available.blendingEnabled &&
                   available.sourceFactor ==
                       NativeEGxBlendFactor::SourceAlpha &&
                   available.destinationFactor == NativeEGxBlendFactor::One,
               "source-alpha additive blend factors changed") &&
         CheckAlpha(available, false, 6, 0) &&
         CheckAlpha(unavailable, true, 4, 0);
}

bool TestPreShadowWithoutOutputAlpha() {
  const auto state =
      NativeWorldAutomaticRenderState({0x80u, 0x060000a4u, false, 128u});
  return Check(state.IsSupported(),
               "+415 unavailable-output state became unsupported") &&
         Check(!state.blendingEnabled,
               "+415 blend began depending on output-alpha availability") &&
         Check(!state.alphaTestEnabled,
               "+415 unavailable output alpha gained an automatic cutoff") &&
         Check(state.depthWrite == NativeWorldDepthWritePolicy::Enabled &&
                   state.depthTestEnabled &&
                   state.depthCompare == NativeWorldDepthCompare::LessEqual,
               "+415 unavailable-output depth state changed");
}

bool TestAuthoredAlphaOverride() {
  constexpr std::uint32_t apply = (5u << 24u) | (127u << 14u) | 0xa4u;
  const auto state =
      NativeWorldAutomaticRenderState({0x100u, apply, true, 128u});
  const auto invalid = NativeWorldAutomaticRenderState(
      {0x100u, (7u << 24u) | (9u << 14u) | 0xa4u, true, 128u});
  return Check(state.IsSupported(),
               "authored alpha state became unsupported") &&
         Check(state.sourceFactor == NativeEGxBlendFactor::SourceAlpha,
               "authored compare incorrectly used automatic source rewrite") &&
         CheckAlpha(state, true, 5, 127) &&
         Check(invalid.status == NativeWorldRenderStateStatus::
                                     UnsupportedAuthoredAlphaCompare &&
                   invalid.alphaTestEnabled && invalid.alpha.compare == 7,
               "selector 7 was guessed as a valid Never/Always state");
}

bool TestPassAndBlendOperation() {
  NativeWorldRenderStateInput input{
      0x100u, 0x060010a4u, true, 128u, 1u, (1u << 8u) | (8u << 4u) | 2u, true};
  const auto state = NativeWorldAutomaticRenderState(input);
  input.passRenderStateAvailable = false;
  const auto missing = NativeWorldAutomaticRenderState(input);
  input.passRenderStateAvailable = true;
  input.passRenderState = 11u;
  const auto invalidFactor = NativeWorldAutomaticRenderState(input);
  input.passIndex = 0u;
  input.shaderApplyField = 0x060014a4u;
  const auto invalidOperation = NativeWorldAutomaticRenderState(input);
  return Check(state.IsSupported(), "valid later pass became unsupported") &&
         Check(state.sourceFactor == NativeEGxBlendFactor::SourceColor &&
                   state.destinationFactor ==
                       NativeEGxBlendFactor::DestinationAlpha &&
                   state.blendOperation == NativeEGxBlendOperation::Maximum &&
                   state.depthCompare == NativeWorldDepthCompare::Less,
               "later-pass factor, operation, or depth override changed") &&
         Check(missing.status == NativeWorldRenderStateStatus::
                                     UnsupportedMissingPassRenderState,
               "missing later-pass state was accepted") &&
         Check(invalidFactor.status ==
                   NativeWorldRenderStateStatus::UnsupportedBlendFactor,
               "unknown EGx blend factor was accepted") &&
         Check(invalidOperation.status ==
                   NativeWorldRenderStateStatus::UnsupportedBlendOperation,
               "unknown EGx blend operation was accepted");
}

bool TestFirstPassIgnoresPassDepthOverride() {
  const auto first = NativeWorldAutomaticRenderState(
      {0x80u, 0x060000a4u, true, 128u, 0u, 1u << 8u, true});
  const auto laterInherited = NativeWorldAutomaticRenderState(
      {0x80u, 0x060000a4u, true, 128u, 1u, 2u << 8u, true});
  return Check(first.IsSupported() && laterInherited.IsSupported(),
               "depth pass fixtures became unsupported") &&
         Check(first.depthCompare == NativeWorldDepthCompare::LessEqual,
               "first pass consumed CPlugShaderPass depth override") &&
         Check(laterInherited.depthCompare ==
                   NativeWorldDepthCompare::LessEqual,
               "later non-mode-1 pass changed inherited depth function");
}

bool TestExplicitUnsupportedStates() {
  const auto opaque = NativeWorldAutomaticRenderState({0u});
  const auto legacy =
      NativeWorldAutomaticRenderState({0x80000080u, 0x060000a4u, true, 51u});
  return Check(opaque.status ==
                       NativeWorldRenderStateStatus::UnsupportedDelayedPhase,
               "unmodeled delayed phases were accepted") &&
         Check(legacy.status ==
                   NativeWorldRenderStateStatus::UnsupportedLegacyViewportBlend,
               "legacy viewport-dependent blend was guessed") &&
         CheckAlpha(legacy, true, 3, 51);
}

bool TestSpecialShaderQueues() {
  using namespace foreverviewer;
  for (unsigned selector = 0; selector < 4; ++selector) {
    for (unsigned flags = 0; flags < 4; ++flags) {
      for (unsigned field = 0; field < 128; ++field) {
        const auto req = 0x40000u | (selector << 26u) | (flags << 28u) |
                         (field << 19u) | 0x180u;
        const auto state = NativeWorldAutomaticRenderState({req});
        const int priority = field < 64 ? int(field) : int(field) - 128;
        if (!Check(state.IsSupported() && state.specialDelayedPhase ==
                       static_cast<NativeSpecialShaderPhase>(selector) &&
                       state.depthTestEnabled && state.blendingEnabled &&
                       state.depthCompare == ((flags & 1u) ?
                           NativeWorldDepthCompare::LessEqual : NativeWorldDepthCompare::Always) &&
                       state.depthWrite == ((flags & 2u) ? NativeWorldDepthWritePolicy::Enabled :
                           NativeWorldDepthWritePolicy::ForcedDisabled) &&
                       NativeSpecialShaderSortKey(req, 65537u) ==
                           (32768u | (std::uint32_t(priority + 63) & 32767u)),
                   "native special queue key or depth state mismatch")) return false;
      }
    }
  }
  const auto sky = NativeWorldAutomaticRenderState({0x94f489f8u, 0x06000081u});
  std::vector<NativeSpecialShaderQueueEntry> ties{
      {(3u << 15u) | 63u, 0}, {(2u << 15u) | 63u, 1},
      {(1u << 15u) | 63u, 2}, {63u, 3}};
  SortNativeSpecialShaderQueue(ties);
  const auto cameraA = NativeSpecialShaderQueueForView(ties,
          [](std::size_t index) { return index != 1; });
  const auto cameraB = NativeSpecialShaderQueueForView(ties,
          [](std::size_t index) { return index == 1; });
  if (!Check(cameraA.size() == 3 && cameraB.size() == 1 &&
             cameraB[0].instanceIndex == 1 && ties.size() == 4 &&
             NativeSpecialShaderQueueForView(ties, [](auto) { return false; }).empty(),
             "custom capture queues must not inherit another camera's admission")) return false;
  return Check(!NativeSpecialShaderDelayedPhase(0x30000180u) &&
                   sky.specialDelayedPhase == NativeSpecialShaderPhase::BeforeOutputAlpha412 &&
                   sky.depthCompare == NativeWorldDepthCompare::LessEqual &&
                   sky.depthWrite == NativeWorldDepthWritePolicy::ForcedDisabled &&
                   sky.sourceFactor == NativeEGxBlendFactor::One &&
                   sky.destinationFactor == NativeEGxBlendFactor::SourceAlpha &&
                   ties[0].instanceIndex == 1 && ties[1].instanceIndex == 2 &&
                   ties[2].instanceIndex == 3 && ties[3].instanceIndex == 0,
               "SkyDay state or native equal-priority permutation changed");
}

bool TestNativeFactorCodes() {
  return Check(
      static_cast<std::uint8_t>(NativeEGxBlendFactor::Zero) == 0u &&
          static_cast<std::uint8_t>(NativeEGxBlendFactor::One) == 1u &&
          static_cast<std::uint8_t>(NativeEGxBlendFactor::SourceColor) == 2u &&
          static_cast<std::uint8_t>(NativeEGxBlendFactor::InverseSourceColor) ==
              3u &&
          static_cast<std::uint8_t>(NativeEGxBlendFactor::SourceAlpha) == 4u &&
          static_cast<std::uint8_t>(NativeEGxBlendFactor::InverseSourceAlpha) ==
              5u &&
          static_cast<std::uint8_t>(NativeEGxBlendFactor::DestinationColor) ==
              6u &&
          static_cast<std::uint8_t>(
              NativeEGxBlendFactor::InverseDestinationColor) == 7u &&
          static_cast<std::uint8_t>(NativeEGxBlendFactor::DestinationAlpha) ==
              8u &&
          static_cast<std::uint8_t>(
              NativeEGxBlendFactor::InverseDestinationAlpha) == 9u &&
          static_cast<std::uint8_t>(
              NativeEGxBlendFactor::SourceAlphaSaturate) == 10u,
      "native EGx blend-factor codes changed");
}

} // namespace

int main() {
  return TestRallyHighQ() && TestIndexedOutputAlpha() && TestStadiumDirtGrid() &&
                 TestFixedFunctionAdditive() && TestAuthoredDepthBias() &&
                 TestLegacyViewportFallbackGate() &&
                 TestDistanceAutomaticAlpha() &&
                 TestSourceAlphaAdditive() &&
                 TestPreShadowWithoutOutputAlpha() &&
                 TestAuthoredAlphaOverride() && TestPassAndBlendOperation() &&
                 TestFirstPassIgnoresPassDepthOverride() &&
                 TestSpecialShaderQueues() &&
                 TestExplicitUnsupportedStates() && TestNativeFactorCodes()
             ? 0
             : 1;
}
