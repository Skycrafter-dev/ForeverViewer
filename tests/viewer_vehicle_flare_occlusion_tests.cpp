#include "app/viewer/vehicle_flare_occlusion.h"

#include <cmath>
#include <iostream>

namespace {

bool Check(bool condition, const char *message) {
    if (!condition) std::cerr << message << '\n';
    return condition;
}

bool TestNativeOcclusionDepthState() {
    using foreverviewer::NativeVehicleFlareOcclusionDepthState;
    using foreverviewer::VehicleFlareOcclusionDepthCompare;
    const auto state = NativeVehicleFlareOcclusionDepthState();
    return Check(state.test, "native flare query disabled depth testing") &&
            Check(state.write, "native flare query disabled depth writes") &&
            Check(state.compare == VehicleFlareOcclusionDepthCompare::LessEqual,
                  "native flare query changed its depth comparison");
}

bool TestNativeIntensityStep() {
    using foreverviewer::NativeVehicleFlareAdvanceIntensity;
    using foreverviewer::NativeVehicleFlareFrameDelta;
    // Native presentations 5468..5470: two paints of race time 14810,
    // followed by 14820. The command buffer advances while RaceTime repeats.
    constexpr float repeatedNativeDelta = 0.09400000423192978f;
    constexpr float nextNativeDelta = 0.0950000062584877f;
    float nativeTransient = NativeVehicleFlareAdvanceIntensity(
            0.5f, 0.5f,
            NativeVehicleFlareFrameDelta(repeatedNativeDelta, 0.01f), false);
    if (!Check(std::abs(nativeTransient - 0.218f) < 1.0e-7f,
               "native presentation fade-out did not use the host delta")) {
        return false;
    }
    nativeTransient = NativeVehicleFlareAdvanceIntensity(
            nativeTransient, 0.5f,
            NativeVehicleFlareFrameDelta(repeatedNativeDelta, 0.0f), true);
    if (!Check(std::abs(nativeTransient - 0.359f) < 1.0e-7f,
               "repeated race-time paint did not advance the native fade") ||
        !Check(NativeVehicleFlareAdvanceIntensity(
                       nativeTransient, 0.5f,
                       NativeVehicleFlareFrameDelta(nextNativeDelta, 0.01f),
                       true) == 0.5f,
               "next native presentation did not reach the source intensity")) {
        return false;
    }
    float repeatedPaintIntensity = 0.0f;
    for (unsigned paint = 0u; paint < 4u; ++paint) {
        repeatedPaintIntensity = NativeVehicleFlareAdvanceIntensity(
                repeatedPaintIntensity, 0.05f,
                NativeVehicleFlareFrameDelta(0.09f, 0.0f), true);
    }
    if (!Check(repeatedPaintIntensity == 0.05f,
               "paused race paints did not retain the native frame delta") ||
        !Check(NativeVehicleFlareFrameDelta(std::nullopt, 0.01f) == 0.01f &&
                       NativeVehicleFlareFrameDelta(0.0f, 0.01f) == 0.0f &&
                       NativeVehicleFlareFrameDelta(-1.0f, 0.01f) == 0.01f &&
                       NativeVehicleFlareFrameDelta(
                               std::numeric_limits<float>::infinity(),
                               0.01f) == 0.01f,
               "presentation delta changed fallback or invalid-clock behavior")) {
        return false;
    }
    return Check(std::abs(NativeVehicleFlareAdvanceIntensity(
                                  0.0f, 1.0f, 1.0f / 60.0f, true) -
                          0.05f) < 1.0e-6f,
                 "first visible flare frame skipped the native fade") &&
            Check(std::abs(NativeVehicleFlareAdvanceIntensity(
                                   0.0f, 0.5f, 1.0f / 60.0f, true) -
                           0.025f) < 1.0e-6f,
                  "first rear-running flare frame snapped to its target") &&
            Check(std::abs(NativeVehicleFlareAdvanceIntensity(
                                   0.2f, 0.5f, 0.1f, true) -
                           0.35f) < 1.0e-6f,
                  "visible flare rise escaped its target scale") &&
            Check(std::abs(NativeVehicleFlareAdvanceIntensity(
                                   0.2f, 1.0f, 0.1f, false)) < 1.0e-6f,
                  "hidden flare fall escaped zero clamping");
}

bool TestPrestartHistoryElapsed() {
    using foreverviewer::NativeVehicleFlareHistoryElapsedSeconds;
    return Check(std::abs(NativeVehicleFlareHistoryElapsedSeconds(
                                  1000, 1550, true) - 0.55f) < 1.0e-6f,
                 "prestart flare history lost interface-clock time") &&
            Check(NativeVehicleFlareHistoryElapsedSeconds(
                          1000, 1550, false) == 0.0f,
                  "later flare frame consumed history twice") &&
            Check(NativeVehicleFlareHistoryElapsedSeconds(
                          1550, 1000, true) == 0.0f,
                  "backward interface history produced negative time");
}

bool TestNegativePresentationClock() {
    using foreverviewer::NativeVehicleFlareFallbackFrameDelta;
    return Check(std::abs(NativeVehicleFlareFallbackFrameDelta(
                                  -3.0, -2.96) - 0.04f) < 1.0e-7f,
                 "negative prestart clock was mistaken for an uninitialized frame") &&
            Check(std::abs(NativeVehicleFlareFallbackFrameDelta(
                                   -0.01, 0.0) - 0.01f) < 1.0e-7f,
                  "flare clock lost its countdown-to-race interval") &&
            Check(NativeVehicleFlareFallbackFrameDelta(-1.0, -1.0) == 0.0f &&
                          NativeVehicleFlareFallbackFrameDelta(1.0, 0.0) == 0.0f &&
                          NativeVehicleFlareFallbackFrameDelta(-3.0, -2.0) == 0.25f,
                  "fallback clock changed repeat, rewind, or maximum delta") &&
            Check(NativeVehicleFlareFallbackFrameDelta(std::nullopt, -3.0) ==
                          1.0f / 60.0f,
                  "first flare frame lost its no-history fallback");
}

bool TestDirectionalPresentationDelta() {
    using foreverviewer::NativeDirectionalFlarePresentationDelta;
    return Check(std::abs(NativeDirectionalFlarePresentationDelta(
                                  9.710, 9700u, true, 1.0f / 60.0f) -
                          0.01f) < 1.0e-6f,
                 "directional flare ignored the preceding presentation") &&
            Check(std::abs(NativeDirectionalFlarePresentationDelta(
                                   9.710, 0u, false, 1.0f / 60.0f) -
                           1.0f / 60.0f) < 1.0e-6f,
                  "directional flare lost its no-history fallback");
}

bool TestInitialQuerySynchronizationPolicy() {
    using foreverviewer::NativeVehicleFlareSynchronizeInitialQuery;
    return Check(NativeVehicleFlareSynchronizeInitialQuery(true, true),
                 "direct capture did not synchronize its initial query") &&
            Check(!NativeVehicleFlareSynchronizeInitialQuery(true, false),
                  "presentation history synchronized its initial query") &&
            Check(!NativeVehicleFlareSynchronizeInitialQuery(false, true),
                  "later flare frame synchronized its query");
}

bool TestNativeQueryWheelOrder() {
    using foreverviewer::NativeVehicleFlareQueryHasReadSlot;
    using foreverviewer::NativeVehicleFlareQueryInitializeReadSlot;
    using foreverviewer::NativeVehicleFlareQueryIssueSlotIsPending;
    using foreverviewer::NativeVehicleFlareQueryMarkConsumed;
    using foreverviewer::NativeVehicleFlareQueryMarkIssued;
    foreverviewer::VehicleFlareOcclusionQueryWheel wheel;

    if (!Check(!NativeVehicleFlareQueryHasReadSlot(wheel),
               "native flare wheel did not start with read index -1")) {
        return false;
    }
    NativeVehicleFlareQueryInitializeReadSlot(&wheel);
    NativeVehicleFlareQueryMarkIssued(&wheel);
    if (!Check(wheel.readIndex == 0u && wheel.issueIndex == 1u &&
                       wheel.pendingCount == 1u && wheel.pending[0],
               "native flare wheel did not retain its first pending query")) {
        return false;
    }
    NativeVehicleFlareQueryMarkConsumed(&wheel);
    NativeVehicleFlareQueryMarkIssued(&wheel);
    if (!Check(wheel.readIndex == 1u && wheel.issueIndex == 2u &&
                       wheel.pendingCount == 1u && wheel.pending[1],
               "native flare wheel did not consume one oldest result")) {
        return false;
    }
    NativeVehicleFlareQueryMarkIssued(&wheel);
    NativeVehicleFlareQueryMarkIssued(&wheel);
    NativeVehicleFlareQueryMarkIssued(&wheel);
    if (!Check(wheel.pendingCount == 4u && wheel.issueIndex == 1u &&
                       NativeVehicleFlareQueryIssueSlotIsPending(wheel),
               "native flare wheel did not wrap onto its occupied issue slot")) {
        return false;
    }
    NativeVehicleFlareQueryMarkConsumed(&wheel);
    if (!Check(wheel.pendingCount == 3u && wheel.readIndex == 2u &&
                         !NativeVehicleFlareQueryIssueSlotIsPending(wheel),
                 "native flare wheel did not free the blocking issue slot")) {
        return false;
    }

    // Guarded run 46 advances this exact steady-state tuple between its two
    // target presentations: (issue, read, pending) 3,2,1 -> 0,3,1.
    wheel = {};
    wheel.issueIndex = 3u;
    wheel.readIndex = 2u;
    wheel.pendingCount = 1u;
    wheel.pending[2] = true;
    NativeVehicleFlareQueryMarkConsumed(&wheel);
    NativeVehicleFlareQueryMarkIssued(&wheel);
    return Check(wheel.issueIndex == 0u && wheel.readIndex == 3u &&
                         wheel.pendingCount == 1u && wheel.pending[3],
                 "viewer wheel diverged from the captured native transition");
}

} // namespace

int main() {
    return TestNativeOcclusionDepthState() && TestNativeIntensityStep() &&
                    TestPrestartHistoryElapsed() &&
                    TestNegativePresentationClock() &&
                    TestDirectionalPresentationDelta() &&
                    TestInitialQuerySynchronizationPolicy() &&
                    TestNativeQueryWheelOrder()
            ? 0
            : 1;
}
