#pragma once

#include "app/viewer/world_light_binding.h"
#include "app/viewer/native_special_shader_queue.h"

#include <cstdint>
#include <optional>

namespace foreverviewer {

// Supported indexed TDiff permutations. This is a shader implementation
// boundary, not the native queue predicate, which uses effective requirements.
inline constexpr bool NativeIndexedWorldOutputAlphaShader(std::string_view path) {
  return path == "Techno\\Media\\Shader\\TDiff PX2 Trans PC3.Shader.Gbx" ||
         path == "Techno\\Media\\Shader\\TDiff PX2 Trans 2Sided PC3.Shader.Gbx" ||
         path == "Techno\\Media\\Shader\\TDiffG PX2 CSpecL Trans PC3.Shader.Gbx";
}

inline constexpr bool NativeIndexedWorldOpacityShader(std::string_view path) {
  // The RGB light-map moods' TLight sibling outputs the same diffuse alpha.
  return path ==
      "Techno2\\Media\\Shader\\TDiff_Spec_Nrm TOcc CSpecSoft PC3.Shader.Gbx" ||
         path ==
      "Techno2\\Media\\Shader\\TDiff_Spec_Nrm TLight CSpecSoft PC3.Shader.Gbx";
}

inline constexpr bool NativeIndexedWorldSpecialShader(std::string_view path) {
  return path == "Sky\\Media\\Shader\\SkyDayPC2.Shader.Gbx";
}

inline constexpr bool NativeFixedFunctionWorldAdditiveShader(std::string_view path) {
  return path == "Techno2\\Media\\Shader\\TSelfI Add PC0.Shader.Gbx" ||
         path == "Island\\Media\\Shader\\IslandBeachFoamPC3.Shader.Gbx" ||
         path == "Island\\Media\\Shader\\IslandLightSignsPC0.Shader.Gbx" ||
         path == "Alpine\\Media\\Shader\\AlpineSignsSelfIllumPC0.Shader.Gbx" ||
         path == "Vehicles\\Media\\Shader\\SportCarBrakeDiscPC0.Shader.Gbx";
}

struct NativeWorldDepthBias {
  float slope = 0.0f;
  float constant = 0.0f;

  constexpr bool Enabled() const { return slope != 0.0f || constant != 0.0f; }
};

// RecordSetBiasZ (00981390), with both D3D9 depth-bias capabilities present.
constexpr NativeWorldDepthBias
NativeWorldAuthoredDepthBias(std::uint32_t effectiveRequirementFlags) {
  const auto selector = (effectiveRequirementFlags >> 2u) & 31u;
  return selector <= 16u
             ? NativeWorldDepthBias{static_cast<float>(selector) * -1.0f,
                                    static_cast<float>(selector) * -5.0e-6f}
             : NativeWorldDepthBias{};
}

// The main world depth attachment is D24: D3D9 bias units are 2^-24. NVIDIA's
// Vulkan writer doubles non-exact units; other drivers apply the spec's r.
inline constexpr float
NativeWorldD24DepthBiasUnitsScale(std::uint32_t vendorId) {
  return vendorId == 0x10deu ? 8388608.0f : 16777216.0f;
}

// Native EGxBlendFactor codes. CDx9ShaderKeeper::BlendFactor maps these to
// D3DBLEND_ZERO, ONE, SRCCOLOR, INVSRCCOLOR, SRCALPHA, INVSRCALPHA,
// DESTCOLOR, INVDESTCOLOR, DESTALPHA, INVDESTALPHA, and SRCALPHASAT.
enum class NativeEGxBlendFactor : std::uint8_t {
  Zero = 0u,
  One = 1u,
  SourceColor = 2u,
  InverseSourceColor = 3u,
  SourceAlpha = 4u,
  InverseSourceAlpha = 5u,
  DestinationColor = 6u,
  InverseDestinationColor = 7u,
  DestinationAlpha = 8u,
  InverseDestinationAlpha = 9u,
  SourceAlphaSaturate = 10u,
};

// Native EGxBlendOperation codes map one-to-one to D3DBLENDOP 1..5.
enum class NativeEGxBlendOperation : std::uint8_t {
  Add = 0u,
  Subtract = 1u,
  ReverseSubtract = 2u,
  Minimum = 3u,
  Maximum = 4u,
};

enum class NativeWorldDepthWritePolicy : std::uint8_t {
  // RenderZoneElems reaches +415 with main-camera depth writes enabled.
  Enabled,
  // RenderZoneElems forces ZWRITEENABLE=0 around +424 and +427.
  ForcedDisabled,
  Unsupported,
};

// Native D3DCMP values used by the main-camera world route.
enum class NativeWorldDepthCompare : std::uint8_t {
  Less = 2u,
  LessEqual = 4u,
  Always = 8u,
};

enum class NativeWorldRenderStateStatus : std::uint8_t {
  Supported,
  UnsupportedDelayedPhase,
  UnsupportedBlendFactor,
  UnsupportedBlendOperation,
  UnsupportedAuthoredAlphaCompare,
  UnsupportedMissingPassRenderState,
  UnsupportedLegacyViewportBlend,
};

struct NativeWorldRenderStateInput {
  std::uint32_t effectiveRequirementFlags = 0u;
  std::uint32_t shaderApplyField = 0x06000001u;
  // This is a proved binary state, not "unknown". Callers that have not
  // joined the compiled output-alpha selection must not guess false.
  bool provenOutputAlphaAvailable = false;
  std::uint8_t viewportAlphaReference = 128u;
  std::uint32_t passIndex = 0u;
  std::uint32_t passRenderState = 0u;
  bool passRenderStateAvailable = false;
  // CHmsViewport::ApplySystemConfig copies SystemConfigDisplay.Shadows to
  // viewport +0x248 after clamping it to 5. A known value >=4 proves the
  // legacy bit-31 fallback inactive without assuming Alpha01BlendEdges.
  std::optional<std::uint32_t> viewportShadowQuality = std::nullopt;
};

struct NativeWorldRenderState {
  NativeWorldRenderStateStatus status = NativeWorldRenderStateStatus::Supported;
  NativeWorldMainDelayedBuffer delayedBuffer =
      NativeWorldMainDelayedBuffer::SeparateOrUnsupported;
  std::optional<NativeSpecialShaderPhase> specialDelayedPhase;
  NativeWorldDepthWritePolicy depthWrite =
      NativeWorldDepthWritePolicy::Unsupported;
  bool depthTestEnabled = false;
  NativeWorldDepthCompare depthCompare = NativeWorldDepthCompare::LessEqual;
  bool blendingEnabled = false;
  NativeEGxBlendFactor sourceFactor = NativeEGxBlendFactor::One;
  NativeEGxBlendFactor destinationFactor = NativeEGxBlendFactor::Zero;
  NativeEGxBlendOperation blendOperation = NativeEGxBlendOperation::Add;
  bool alphaTestEnabled = false;
  NativeWorldAlphaState alpha{};
  NativeWorldDepthBias depthBias{};
  // D3DCOLORWRITEENABLE bits (red 1, green 2, blue 4, alpha 8).
  std::uint8_t colorWriteMask = 0xfu;

  constexpr bool IsSupported() const {
    return status == NativeWorldRenderStateStatus::Supported;
  }
};

constexpr bool NativeEGxBlendFactorIsSupported(std::uint32_t factor) {
  return factor <=
         static_cast<std::uint32_t>(NativeEGxBlendFactor::SourceAlphaSaturate);
}

constexpr bool NativeEGxBlendOperationIsSupported(std::uint32_t operation) {
  return operation <=
         static_cast<std::uint32_t>(NativeEGxBlendOperation::Maximum);
}

// Main-camera ordinary +415/+424 and custom delayed state contracts. Other
// camera/projection routes are intentionally outside this helper.
constexpr NativeWorldRenderState
NativeWorldAutomaticRenderState(NativeWorldRenderStateInput input) {
  NativeWorldRenderState state;
  state.depthBias = NativeWorldAuthoredDepthBias(input.effectiveRequirementFlags);
  state.delayedBuffer = NativeWorldMainDelayedBufferForRequirementFlags(
      input.effectiveRequirementFlags);
  state.specialDelayedPhase = NativeSpecialShaderDelayedPhase(
      input.effectiveRequirementFlags);
  if (state.specialDelayedPhase) {
    // Custom RenderDelayeds (0099f170) sets these before UpdateAndRender;
    // even +427 can enable writes inside the enclosing no-write phase.
    state.depthWrite = (input.effectiveRequirementFlags & 0x20000000u) != 0u
        ? NativeWorldDepthWritePolicy::Enabled
        : NativeWorldDepthWritePolicy::ForcedDisabled;
    state.depthCompare = (input.effectiveRequirementFlags & 0x10000000u) != 0u
        ? NativeWorldDepthCompare::LessEqual : NativeWorldDepthCompare::Always;
  } else if (state.delayedBuffer == NativeWorldMainDelayedBuffer::OutputAlpha415) {
    state.depthWrite = NativeWorldDepthWritePolicy::Enabled;
  } else if (state.delayedBuffer == NativeWorldMainDelayedBuffer::Distance424) {
    state.depthWrite = NativeWorldDepthWritePolicy::ForcedDisabled;
  } else {
    state.status = NativeWorldRenderStateStatus::UnsupportedDelayedPhase;
    return state;
  }
  // CVisionViewportDx9 initializes the main-camera route with ZENABLE and
  // D3DCMP_LESSEQUAL. RenderZoneElems restores depth writes before +415,
  // forces them off only around +424/+427, and restores them afterward.
  state.depthTestEnabled = true;

  std::uint32_t source = input.shaderApplyField & 0x1fu;
  std::uint32_t destination = (input.shaderApplyField >> 5u) & 0x1fu;
  const std::uint32_t operation = (input.shaderApplyField >> 10u) & 7u;
  const std::uint32_t authoredCompare = (input.shaderApplyField >> 24u) & 7u;
  const bool distanceBlend = (input.effectiveRequirementFlags & 0x100u) != 0u;

  state.blendingEnabled = distanceBlend;
  if (distanceBlend) {
    if (!input.provenOutputAlphaAvailable ||
        (input.shaderApplyField & 0x10000000u) != 0u) {
      if ((source == 0u || source == 4u) &&
          (destination == 1u || destination == 5u)) {
        // Undirty writes D3DCMP_NOTEQUAL (6), represented by the
        // viewer/native shader compare encoding 4, with ALPHAREF 0.
        state.alpha = {4, 0.0f};
        state.alphaTestEnabled = true;
      }
    } else if (source == 4u && destination == 5u) {
      state.alpha = {3,
                     static_cast<float>(input.viewportAlphaReference) / 255.0f};
      state.alphaTestEnabled = true;
      if (authoredCompare == 6u) {
        // Native switches this automatic-alpha case to ONE,
        // INVSRCALPHA before recording the blend state.
        source = 1u;
      }
    }
  } else {
    const bool automaticAlpha =
        input.provenOutputAlphaAvailable && source == 4u;
    if (automaticAlpha) {
      state.alpha = {3,
                     static_cast<float>(input.viewportAlphaReference) / 255.0f};
      state.alphaTestEnabled = true;
    }
    // Undirty's legacy fallback requires bit 31, Alpha01BlendEdges, and
    // viewport Shadows <4. A known Shadows value >=4 disproves the
    // conjunction independently of Alpha01BlendEdges. Lower or unavailable
    // quality cannot do so without another exact viewport input.
    if (automaticAlpha &&
        (input.effectiveRequirementFlags & 0x80000000u) != 0u &&
        (!input.viewportShadowQuality ||
         *input.viewportShadowQuality < 4u)) {
      state.status =
          NativeWorldRenderStateStatus::UnsupportedLegacyViewportBlend;
    }
  }

  if (authoredCompare != 6u) {
    state.alpha = {static_cast<std::int32_t>(authoredCompare),
                   static_cast<float>((input.shaderApplyField >> 14u) & 0xffu) /
                       255.0f};
    state.alphaTestEnabled = true;
    // Undirty records D3DCMP value authoredCompare+2. Selector 7 would
    // write 9, outside D3DCMP_NEVER..D3DCMP_ALWAYS (1..8); it is neither
    // a proven Never nor Always state.
    if (authoredCompare == 7u) {
      state.status =
          NativeWorldRenderStateStatus::UnsupportedAuthoredAlphaCompare;
    }
  }

  if (input.passIndex != 0u) {
    if (!input.passRenderStateAvailable) {
      state.status =
          NativeWorldRenderStateStatus::UnsupportedMissingPassRenderState;
    } else {
      source = input.passRenderState & 0x0fu;
      destination = (input.passRenderState >> 4u) & 0x0fu;
      // Undirty records strict D3DCMP_LESS for later passes whose native
      // CPlugShaderPass render-state cull field (bits 8..9) is mode 1.
      if (((input.passRenderState >> 8u) & 3u) == 1u)
        state.depthCompare = NativeWorldDepthCompare::Less;
    }
  }

  // Undirty (00970930): apply bit 27 selects the alpha-only colour write
  // (GrassMarkFenceIntens into the VDep target).
  if ((input.shaderApplyField & 0x08000000u) != 0u) state.colorWriteMask = 0x8u;

  state.sourceFactor = static_cast<NativeEGxBlendFactor>(source);
  state.destinationFactor = static_cast<NativeEGxBlendFactor>(destination);
  state.blendOperation = static_cast<NativeEGxBlendOperation>(operation);
  if (!NativeEGxBlendFactorIsSupported(source) ||
      !NativeEGxBlendFactorIsSupported(destination)) {
    state.status = NativeWorldRenderStateStatus::UnsupportedBlendFactor;
  } else if (!NativeEGxBlendOperationIsSupported(operation)) {
    state.status = NativeWorldRenderStateStatus::UnsupportedBlendOperation;
  }
  return state;
}

} // namespace foreverviewer
