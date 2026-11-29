#ifndef FOREVERVALIDATOR_NATIVE_SCENE_FX_CAPABILITIES_H
#define FOREVERVALIDATOR_NATIVE_SCENE_FX_CAPABILITIES_H

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <vector>

#include "app/viewer/native_scene_fx_runtime.h"

namespace foreverviewer {

struct NativeSceneFxDisplayActivityFlags {
  std::optional<bool> colorEffects;
  std::optional<bool> motionBlur;
  std::optional<bool> bloom;
};

inline std::optional<bool> NativeSceneFxIsAlwaysActive(
    NativeSceneFxEffectKind effect,
    const NativeSceneFxDisplayActivityFlags &display) {
  switch (effect) {
  case NativeSceneFxEffectKind::HeadTrack:
  case NativeSceneFxEffectKind::SuperSample:
  case NativeSceneFxEffectKind::Stereoscopy:
  case NativeSceneFxEffectKind::DepthOfField:
    return false;
  case NativeSceneFxEffectKind::Bloom:
    return display.bloom;
  case NativeSceneFxEffectKind::Colors:
    return display.colorEffects;
  case NativeSceneFxEffectKind::MotionBlur:
    return display.motionBlur;
  case NativeSceneFxEffectKind::Unsupported:
    return std::nullopt;
  }
  return std::nullopt;
}

struct NativeSceneFxDeviceCapability {
  std::uint16_t graphicsMemoryMiB = 0u;
  std::uint8_t subDevice = 0u;
  std::uint16_t device = 0u;
};

inline std::uint32_t NativeSceneFxProjectedDeviceKey(
    std::uint32_t rawDeviceWord) {
  // SDeviceMat byte 0 is quality and is deliberately absent from the native
  // hardware comparison. Byte 1 is sub-device; bytes 2..3 are device.
  return ((rawDeviceWord >> 8u) & 0xffu) |
         (rawDeviceWord & 0xffff0000u);
}

inline std::uint32_t NativeSceneFxProjectedDeviceKey(
    const NativeSceneFxDeviceCapability &device) {
  return static_cast<std::uint32_t>(device.subDevice) |
         (static_cast<std::uint32_t>(device.device) << 16u);
}

inline std::optional<std::size_t> NativeSceneFxLastCompatibleDeviceIndex(
    const std::vector<std::uint32_t> &rawDeviceWords,
    const NativeSceneFxDeviceCapability &device) {
  const std::uint32_t current = NativeSceneFxProjectedDeviceKey(device);
  for (std::size_t index = rawDeviceWords.size(); index != 0u; --index) {
    if (NativeSceneFxProjectedDeviceKey(rawDeviceWords[index - 1u]) <=
        current) {
      return index - 1u;
    }
  }
  return std::nullopt;
}

struct NativeSceneFxColorsMemoryEvaluation {
  std::uint32_t pixelProductLow32 = 0u;
  float requiredBytes = 0.0f;
  float availableBytes = 0.0f;
  bool accepted = false;
};

inline float NativeSceneFxRoundPc24(double value) {
  // Captured native CW=0x007f selects the x87 24-bit significand and nearest
  // rounding. A volatile binary32 store prevents the host from carrying an
  // intermediate through this native instruction boundary or contracting it.
  volatile float rounded = static_cast<float>(value);
  return rounded;
}

inline NativeSceneFxColorsMemoryEvaluation NativeSceneFxColorsMemoryGate(
    std::uint32_t width, std::uint32_t height,
    std::uint16_t graphicsMemoryMiB) {
  NativeSceneFxColorsMemoryEvaluation result;
  result.pixelProductLow32 = width * height;

  std::int32_t signedProduct = 0;
  static_assert(sizeof(signedProduct) == sizeof(result.pixelProductLow32),
                "native area words must remain 32-bit");
  std::memcpy(&signedProduct, &result.pixelProductLow32,
              sizeof(signedProduct));

  // FILD dword is exact. For a negative low word native FADDs the binary32
  // 2^32 constant, rounding that addition at PC24 before the FMUL by the
  // binary64 92 constant. Positive products have no pre-multiply rounding.
  double area = static_cast<double>(signedProduct);
  if (signedProduct < 0) {
    constexpr float TwoTo32 = 4294967296.0f;
    area = static_cast<double>(NativeSceneFxRoundPc24(
        area + static_cast<double>(TwoTo32)));
  }
  result.requiredBytes = NativeSceneFxRoundPc24(area * 92.0);

  // The uint16 memory count is FILD-loaded, then multiplied separately by
  // binary64 1024 and 768. Preserve both x87 PC24 instruction boundaries.
  const float times1024 = NativeSceneFxRoundPc24(
      static_cast<double>(graphicsMemoryMiB) * 1024.0);
  result.availableBytes = NativeSceneFxRoundPc24(
      static_cast<double>(times1024) * 768.0);
  result.accepted = result.requiredBytes <= result.availableBytes;
  return result;
}

struct NativeSceneFxColorsResources {
  std::optional<bool> materialPresent;
  std::optional<std::vector<std::uint32_t>> rawDeviceWords;
  std::optional<std::uint32_t> width;
  std::optional<std::uint32_t> height;
};

inline std::optional<bool> NativeSceneFxColorsCanActivate(
    std::optional<bool> postProcessEffects,
    const std::optional<NativeSceneFxDeviceCapability> &device,
    const NativeSceneFxColorsResources &resources) {
  // Ordinary CSceneFxColors has a structurally null base requirements buffer,
  // so CSceneFx::CanActive returns true without a selected-technique or
  // viewport-capability comparison. Do not invent those inputs here.
  if (!postProcessEffects.has_value()) {
    return std::nullopt;
  }
  if (!*postProcessEffects) {
    return false;
  }
  if (!resources.materialPresent.has_value()) {
    return std::nullopt;
  }
  if (!*resources.materialPresent) {
    return false;
  }
  if (!device.has_value() || !resources.rawDeviceWords.has_value()) {
    return std::nullopt;
  }
  if (!NativeSceneFxLastCompatibleDeviceIndex(*resources.rawDeviceWords,
                                               *device)
           .has_value()) {
    return false;
  }
  if (!resources.width.has_value() || !resources.height.has_value()) {
    return std::nullopt;
  }
  return NativeSceneFxColorsMemoryGate(*resources.width, *resources.height,
                                       device->graphicsMemoryMiB)
      .accepted;
}

} // namespace foreverviewer

#endif
