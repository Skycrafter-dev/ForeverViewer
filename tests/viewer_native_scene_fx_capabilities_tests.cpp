#include "app/viewer/native_scene_fx_capabilities.h"

#include <cstdint>
#include <cstring>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <vector>

namespace {

using foreverviewer::NativeSceneFxColorsCanActivate;
using foreverviewer::NativeSceneFxColorsMemoryGate;
using foreverviewer::NativeSceneFxColorsResources;
using foreverviewer::NativeSceneFxDeviceCapability;
using foreverviewer::NativeSceneFxDisplayActivityFlags;
using foreverviewer::NativeSceneFxEffectKind;

void Check(bool condition, const char *message) {
  if (!condition) {
    throw std::runtime_error(message);
  }
}

std::uint32_t Bits(float value) {
  std::uint32_t bits = 0u;
  std::memcpy(&bits, &value, sizeof(bits));
  return bits;
}

void TestAlwaysActivePredicates() {
  using foreverviewer::NativeSceneFxIsAlwaysActive;
  NativeSceneFxDisplayActivityFlags display;
  display.colorEffects = true;
  display.motionBlur = false;
  display.bloom = true;
  Check(NativeSceneFxIsAlwaysActive(NativeSceneFxEffectKind::HeadTrack,
                                    display) == false &&
            NativeSceneFxIsAlwaysActive(NativeSceneFxEffectKind::SuperSample,
                                        display) == false &&
            NativeSceneFxIsAlwaysActive(NativeSceneFxEffectKind::Stereoscopy,
                                        display) == false &&
            NativeSceneFxIsAlwaysActive(NativeSceneFxEffectKind::DepthOfField,
                                        display) == false &&
            NativeSceneFxIsAlwaysActive(NativeSceneFxEffectKind::Colors,
                                        display) == true &&
            NativeSceneFxIsAlwaysActive(NativeSceneFxEffectKind::Bloom,
                                        display) == true &&
            NativeSceneFxIsAlwaysActive(NativeSceneFxEffectKind::MotionBlur,
                                        display) == false,
        "native SceneFx always-active classification changed");
  display.colorEffects.reset();
  Check(!NativeSceneFxIsAlwaysActive(NativeSceneFxEffectKind::Colors,
                                     display)
             .has_value() &&
            !NativeSceneFxIsAlwaysActive(NativeSceneFxEffectKind::Unsupported,
                                         display)
                 .has_value(),
        "missing or unsupported always-active input became a default");
}

void TestDeviceSelection() {
  using foreverviewer::NativeSceneFxLastCompatibleDeviceIndex;
  using foreverviewer::NativeSceneFxProjectedDeviceKey;
  const NativeSceneFxDeviceCapability device{2047u, 0x10u, 3u};
  Check(NativeSceneFxProjectedDeviceKey(0x00030000u) == 0x00030000u &&
            NativeSceneFxProjectedDeviceKey(0x000300ffu) == 0x00030000u &&
            NativeSceneFxProjectedDeviceKey(0x0003105au) == 0x00030010u &&
            NativeSceneFxProjectedDeviceKey(device) == 0x00030010u,
        "native material device projection included quality or lost sub-device");

  const std::vector<std::uint32_t> words{
      0x00040000u, 0x000200a5u, 0x00030000u, 0x000300f0u};
  const auto selected = NativeSceneFxLastCompatibleDeviceIndex(words, device);
  Check(selected.has_value() && *selected == 3u,
        "native reverse-last material device selection changed");
  const NativeSceneFxDeviceCapability tooOld{1u, 0u, 1u};
  Check(!NativeSceneFxLastCompatibleDeviceIndex(words, tooOld).has_value(),
        "native material device selection accepted an unsupported record");
}

void CheckMemory(std::uint32_t width, std::uint32_t height,
                 std::uint16_t gfxMiB, std::uint32_t area,
                 std::uint32_t required, std::uint32_t available,
                 bool accepted, const char *message) {
  const auto result = NativeSceneFxColorsMemoryGate(width, height, gfxMiB);
  Check(result.pixelProductLow32 == area &&
            Bits(result.requiredBytes) == required &&
            Bits(result.availableBytes) == available &&
            result.accepted == accepted,
        message);
}

void TestMemoryPredicate() {
  CheckMemory(1280u, 960u, 2047u, 0x0012c000u, 0x4cd7a000u,
              0x4ebfe800u, true,
              "captured Colors memory predicate changed");
  CheckMemory(384u, 512u, 23u, 0x00030000u, 0x4b8a0000u,
              0x4b8a0000u, true,
              "native Colors memory equality was rejected");
  CheckMemory(196607u, 1u, 23u, 0x0002ffffu, 0x4b89ffd2u,
              0x4b8a0000u, true,
              "native Colors memory lower boundary changed");
  CheckMemory(196609u, 1u, 23u, 0x00030001u, 0x4b8a002eu,
              0x4b8a0000u, false,
              "native Colors memory upper boundary changed");
  CheckMemory(65536u, 65536u, 0u, 0x00000000u, 0x00000000u,
              0x00000000u, true,
              "native Colors dimension multiplication stopped wrapping");
  CheckMemory(0x8000005au, 1u, 65535u, 0x8000005au, 0x52380000u,
              0x513fff40u, false,
              "native negative-area PC24 correction changed");

  const float direct = static_cast<float>(
      static_cast<double>(0x8000005au) * 92.0);
  Check(Bits(direct) == 0x52380001u,
        "negative-area fixture no longer distinguishes stored PC24 correction");
}

void TestColorsCapability() {
  const NativeSceneFxDeviceCapability capturedDevice{2047u, 0x10u, 3u};
  NativeSceneFxColorsResources captured;
  captured.materialPresent = true;
  captured.rawDeviceWords = std::vector<std::uint32_t>{0x00030000u};
  captured.width = 1280u;
  captured.height = 960u;
  Check(NativeSceneFxColorsCanActivate(true, capturedDevice, captured) == true,
        "captured Colors capability operands did not activate");

  NativeSceneFxColorsResources missing;
  Check(NativeSceneFxColorsCanActivate(false, std::nullopt, missing) == false,
        "post-process off did not short-circuit missing capability facts");
  Check(!NativeSceneFxColorsCanActivate(std::nullopt, capturedDevice, captured)
             .has_value(),
        "missing post-process fact became a default");
  missing.materialPresent = false;
  Check(NativeSceneFxColorsCanActivate(true, std::nullopt, missing) == false,
        "known missing Colors material did not reject activation");
  missing.materialPresent.reset();
  Check(!NativeSceneFxColorsCanActivate(true, capturedDevice, missing)
             .has_value(),
        "unknown Colors material presence became a default");

  NativeSceneFxColorsResources incomplete = captured;
  incomplete.rawDeviceWords.reset();
  Check(!NativeSceneFxColorsCanActivate(true, capturedDevice, incomplete)
             .has_value(),
        "missing material device records became a default");
  incomplete = captured;
  incomplete.width.reset();
  Check(!NativeSceneFxColorsCanActivate(true, capturedDevice, incomplete)
             .has_value(),
        "missing viewport extent became a default");
  Check(!NativeSceneFxColorsCanActivate(true, std::nullopt, captured)
             .has_value(),
        "missing native device capability became a default");

  NativeSceneFxColorsResources incompatible = captured;
  incompatible.rawDeviceWords =
      std::vector<std::uint32_t>{0x00040000u};
  Check(NativeSceneFxColorsCanActivate(true, capturedDevice, incompatible) ==
            false,
        "incompatible Colors material device record was accepted");
}

} // namespace

int main() {
  try {
    TestAlwaysActivePredicates();
    TestDeviceSelection();
    TestMemoryPredicate();
    TestColorsCapability();
    std::cout << "Native SceneFx capability tests passed\n";
    return 0;
  } catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
