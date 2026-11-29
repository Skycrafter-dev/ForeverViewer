#ifndef FOREVERVIEWER_VEHICLE_FLARE_OCCLUSION_H
#define FOREVERVIEWER_VEHICLE_FLARE_OCCLUSION_H

#include "engine/core/native_float.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cmath>
#include <limits>
#include <optional>

namespace foreverviewer {

inline float NativeVehicleFlareFallbackFrameDelta(
        const std::optional<double> &previousFrameTime, double frameTime) {
    // Offline presentation clocks are negative during the countdown.
    // Only an absent sample denotes the first frame.
    return previousFrameTime.has_value()
            ? static_cast<float>(std::clamp(
                      frameTime - *previousFrameTime, 0.0, 0.25))
            : 1.0f / 60.0f;
}

inline float NativeVehicleFlareFrameDelta(
        const std::optional<float> &presentationDeltaSeconds,
        float fallbackSeconds) {
    // LensFlareAdd reads the command buffer's frame delta, not RaceTime.
    // Repeated paints of one simulation tick can each advance the fade.
    return presentationDeltaSeconds.has_value() &&
                    std::isfinite(*presentationDeltaSeconds) &&
                    *presentationDeltaSeconds >= 0.0f
            ? *presentationDeltaSeconds : fallbackSeconds;
}

enum class VehicleFlareOcclusionDepthCompare {
    LessEqual,
};

struct VehicleFlareOcclusionDepthState {
    bool test = false;
    bool write = false;
    VehicleFlareOcclusionDepthCompare compare =
            VehicleFlareOcclusionDepthCompare::LessEqual;
};

constexpr VehicleFlareOcclusionDepthState
NativeVehicleFlareOcclusionDepthState() {
    return {true, true, VehicleFlareOcclusionDepthCompare::LessEqual};
}

constexpr float NativeVehicleFlareAdvanceIntensity(
        float current, float target, float deltaSeconds, bool visible) {
    return visible
            ? std::min(current + 3.0f * deltaSeconds * target, target)
            : std::max(current - 3.0f * deltaSeconds, 0.0f);
}

inline float NativePointFlareViewDepth(
        const std::array<float, 12> &view, const std::array<float, 3> &position) {
    using namespace NativeFloat;
    // LensFlareAdd stores the unbiased source's view Z before projection.
    return static_cast<float>(Add(Add(Add(
            Multiply(view[7], position[1]), Multiply(view[6], position[0])),
            Multiply(view[8], position[2])), view[11]));
}

inline float NativePointFlareDepthIntensity(
        float intensity, float viewDepth, float farDepth) {
    using namespace NativeFloat;
    // LensFlareGetIntensityAtZ01 (00955c60), default decrease start D378C8.
    // LensFlareAdd applies this only after a successful point-light query and
    // retains the attenuated intensity, rather than fading only its draw color.
    const float normalized = static_cast<float>(Divide(viewDepth, farDepth));
    const float fade = static_cast<float>(Add(1.0, -Divide(
            Add(normalized, -0.8f), Add(1.0, -0.8f))));
    return static_cast<float>(Multiply(intensity, std::clamp(fade, 0.0f, 1.0f)));
}

constexpr float NativeVehicleFlareHistoryElapsedSeconds(
        std::int64_t firstInterfaceTimeMs,
        std::int64_t lastInterfaceTimeMs, bool applyHistory) {
    if (!applyHistory || lastInterfaceTimeMs <= firstInterfaceTimeMs) {
        return 0.0f;
    }
    return static_cast<float>(lastInterfaceTimeMs - firstInterfaceTimeMs) /
            1000.0f;
}

constexpr float NativeDirectionalFlarePresentationDelta(
        double frameTimeSeconds, std::uint64_t previousPresentationTimeMs,
        bool hasPreviousPresentation, float fallbackSeconds) {
    if (!hasPreviousPresentation) return fallbackSeconds;
    return static_cast<float>(std::clamp(
            frameTimeSeconds -
                    static_cast<double>(previousPresentationTimeMs) / 1000.0,
            0.0, 0.25));
}

constexpr bool NativeVehicleFlareSynchronizeInitialQuery(
        bool firstFlareFrame, bool synchronizeInitialQuery) {
    return firstFlareFrame && synchronizeInitialQuery;
}

struct VehicleFlareOcclusionQueryWheel {
    // CDx9FlareOcc 0x00984750..0x009848b3 uses four slots, initializes the
    // read index to -1, and advances both indices modulo four.
    static constexpr std::uint32_t SlotCount = 4u;
    static constexpr std::uint32_t NoReadSlot =
            std::numeric_limits<std::uint32_t>::max();

    std::array<bool, SlotCount> pending{};
    std::uint32_t issueIndex = 0u;
    std::uint32_t readIndex = NoReadSlot;
    std::uint32_t pendingCount = 0u;
};

constexpr bool NativeVehicleFlareQueryHasReadSlot(
        const VehicleFlareOcclusionQueryWheel &wheel) {
    return wheel.readIndex != VehicleFlareOcclusionQueryWheel::NoReadSlot;
}

constexpr void NativeVehicleFlareQueryInitializeReadSlot(
        VehicleFlareOcclusionQueryWheel *wheel) {
    if (!NativeVehicleFlareQueryHasReadSlot(*wheel)) {
        wheel->readIndex = wheel->issueIndex;
    }
}

constexpr bool NativeVehicleFlareQueryIssueSlotIsPending(
        const VehicleFlareOcclusionQueryWheel &wheel) {
    return wheel.pending[wheel.issueIndex];
}

constexpr void NativeVehicleFlareQueryMarkIssued(
        VehicleFlareOcclusionQueryWheel *wheel) {
    wheel->pending[wheel->issueIndex] = true;
    ++wheel->pendingCount;
    wheel->issueIndex = (wheel->issueIndex + 1u) &
            (VehicleFlareOcclusionQueryWheel::SlotCount - 1u);
}

constexpr void NativeVehicleFlareQueryMarkConsumed(
        VehicleFlareOcclusionQueryWheel *wheel) {
    wheel->pending[wheel->readIndex] = false;
    --wheel->pendingCount;
    wheel->readIndex = (wheel->readIndex + 1u) &
            (VehicleFlareOcclusionQueryWheel::SlotCount - 1u);
}

} // namespace foreverviewer

#endif
