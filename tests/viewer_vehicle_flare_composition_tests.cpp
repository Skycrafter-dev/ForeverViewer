#include "app/viewer/vehicle_flare_composition.h"
#include "app/viewer/vehicle_flare_occlusion.h"

#include <cmath>
#include <iostream>

namespace {

bool Check(bool condition, const char *message) {
    if (!condition) std::cerr << message << '\n';
    return condition;
}

bool TestNativeFlareColorTarget() {
    using foreverviewer::NativeVehicleFlareColorTarget;
    using foreverviewer::VehicleFlareColorTarget;
    return Check(NativeVehicleFlareColorTarget(false, 0x06u) ==
                         VehicleFlareColorTarget::SceneColor,
                 "absent fog deferred the flare pass") &&
            Check(NativeVehicleFlareColorTarget(true, 0x00u) ==
                          VehicleFlareColorTarget::SceneColor,
                  "disabled fog deferred the flare pass") &&
            Check(NativeVehicleFlareColorTarget(true, 0x02u) ==
                          VehicleFlareColorTarget::FogResolvedColor,
                  "exponential fog did not precede the flare pass") &&
            Check(NativeVehicleFlareColorTarget(true, 0x04u) ==
                          VehicleFlareColorTarget::FogResolvedColor,
                  "squared fog did not precede the flare pass") &&
            Check(NativeVehicleFlareColorTarget(true, 0x0eu) ==
                          VehicleFlareColorTarget::FogResolvedColor,
                  "range fog did not precede the flare pass");
}

bool TestNativeVehicleFlareQueryOrder() {
    using foreverviewer::NativeVehicleFlareQueryOwnerForIndex;
    using foreverviewer::VehicleFlarePaintOwner;
    return Check(NativeVehicleFlareQueryOwnerForIndex(true, true, 0u) ==
                         VehicleFlarePaintOwner::LocalVehicle &&
                         NativeVehicleFlareQueryOwnerForIndex(true, true, 1u) ==
                                 VehicleFlarePaintOwner::GhostVehicle,
                 "flare queries inherited the reversed sprite-paint order") &&
            Check(NativeVehicleFlareQueryOwnerForIndex(true, false, 0u) ==
                          VehicleFlarePaintOwner::LocalVehicle &&
                          NativeVehicleFlareQueryOwnerForIndex(false, true, 0u) ==
                                  VehicleFlarePaintOwner::LocalVehicle,
                  "single-owner flare query acquired a ghost");
}

bool TestNativeFlareCameraSample() {
    using foreverviewer::NativeDirectionalFlareCameraDomain;
    using foreverviewer::VehicleFlareCameraDomain;
    const int sceneSample = 17;
    const int synchronousSample = 23;
    return Check(
                   &foreverviewer::NativeVehicleFlareCameraSample(
                           true, sceneSample, &synchronousSample) ==
                           &synchronousSample,
                   "flare did not use the synchronous Race camera") &&
            Check(&foreverviewer::NativeVehicleFlareCameraSample<int>(
                          true, sceneSample, nullptr) == &sceneSample,
                  "flare without a synchronous sample did not fall back") &&
            Check(&foreverviewer::NativeVehicleFlareCameraSample(
                          false, sceneSample, &synchronousSample) ==
                          &sceneSample,
                  "world flare inherited the local-vehicle camera") &&
            Check(NativeDirectionalFlareCameraDomain ==
                          VehicleFlareCameraDomain::Scene &&
                          &foreverviewer::NativeVehicleFlareCameraSample(
                                  NativeDirectionalFlareCameraDomain,
                                  sceneSample, &synchronousSample) ==
                                  &sceneSample,
                  "directional flare inherited the local-vehicle camera");
}

bool TestNativeFlareAffinePositionPreservesOwnerSeparation() {
    const std::array<float, 3> origin{
            649.6629639f, 45.64541245f, 696.0930176f};
    const std::array<float, 3> light{0.0f, 0.746259987f, -1.46459603f};
    const auto local = foreverviewer::NativeVehicleFlareWorldPosition(
            origin,
            {0.1639737487f, 0.4198370576f, 0.8926643729f,
             -0.04581207037f, 0.9071770906f, -0.4182474911f,
             -0.9854004979f, 0.02768686414f, 0.1679868102f}, light);
    const auto ghost = foreverviewer::NativeVehicleFlareWorldPosition(
            origin,
            {0.1640665531f, 0.4198576808f, 0.8926374912f,
             -0.04571156204f, 0.9071633816f, -0.4182882905f,
             -0.9853895903f, 0.02782328427f, 0.1680275202f}, light);
    return Check(local == std::array<float, 3>{
                          648.6688843f, 46.93496704f, 695.8676758f} &&
                         ghost == std::array<float, 3>{
                          648.6689453f, 46.93501663f, 695.8676758f},
                 "flare transform lost the decoded native owner positions");
}

bool TestFlareGhostClockFollowsTheVisualInterval() {
    using foreverviewer::NativeVehicleFlareGhostPresentationTime;
    return Check(NativeVehicleFlareGhostPresentationTime(9690.0, 9700.0, 0.0f) == 9690.0 &&
                         NativeVehicleFlareGhostPresentationTime(9690.0, 9700.0, 1.0f) == 9700.0,
                 "ghost flare skipped the native first or continued visual sample") &&
            Check(NativeVehicleFlareGhostPresentationTime(120.0, 140.0, 0.25f) == 125.0 &&
                          NativeVehicleFlareGhostPresentationTime(120.0, 140.0, -1.0f) == 120.0 &&
                          NativeVehicleFlareGhostPresentationTime(120.0, 140.0, 2.0f) == 140.0,
                  "ghost flare clock assumed a fixed tick or extrapolated its interval");
}

bool TestNativePointQueryWorldViewPrecedesProjection() {
    // Captured fixed-function WorldView translations for local and ghost
    // point vertices. Projection is a separate vertex-shader operation.
    const std::array<float, 3> translation{
            957.771240234375f, 69.75572204589844f, 493.036865234375f};
    const std::array<float, 9> rotation{
            -0.9989240765571594f, 0.0f, 0.046374525874853134f,
            -0.009007291868329048f, 0.9809561371803284f, -0.1940203309059143f,
            -0.045491378754377365f, -0.19422930479049683f, -0.9799007773399353f};
    const auto local = foreverviewer::NativeVehicleFlareWorldPosition(
            translation, rotation,
            {979.6767578125f, 25.07194709777832f, 449.1179504394531f});
    const auto ghost = foreverviewer::NativeVehicleFlareWorldPosition(
            translation, rotation,
            {979.6719360351562f, 25.071353912353516f, 449.1156311035156f});
    return Check(local == std::array<float, 3>{
                          -0.0238037109375f, -1.6120452880859375f, 3.50927734375f} &&
                         ghost == std::array<float, 3>{
                          -0.01910400390625f, -1.6121368408203125f, 3.51190185546875f},
                 "point query bypassed the native CPU WorldView rounding");
}

bool TestPublishedFlarePresentationIsRetained() {
    using Vector = std::array<float, 3>;
    foreverviewer::VehicleFlarePresentationHistory<Vector, Vector> history;
    if (!Check(!history.Value(), "flare publication started with stale state")) {
        return false;
    }
    Vector camera{249.5017548f, 144.6710205f, 177.7843018f};
    Vector vehicle{244.5018158f, 141.3710175f, 177.8097687f};
    history.Publish(camera, vehicle, 22490.0);
    const auto published = *history.Value();
    camera[0] -= 1.0f;
    vehicle[0] -= 1.0f;
    for (unsigned paint = 0; paint < 3; ++paint) {
        if (!Check(history.Value()->camera == published.camera &&
                           history.Value()->vehicle == published.vehicle &&
                           history.Value()->ghostRaceTimeMs == 22490.0,
                   "repeated paint advanced the published flare camera or pose")) {
            return false;
        }
    }
    history.Publish(camera, vehicle, 22500.0);
    if (!Check(history.Value()->camera == camera &&
                       history.Value()->vehicle == vehicle &&
                       history.Value()->ghostRaceTimeMs == 22500.0,
               "scene update did not publish one coherent flare sample")) {
        return false;
    }
    history.Reset();
    return Check(!history.Value(), "flare publication survived a scene reset");
}

bool TestFlareRegistrationAdvancesWithoutRepublishingViewport() {
    const std::array<float, 3> published{
            646.157104492f, 48.036319733f, 695.228881836f};
    const std::array<float, 3> following{
            646.184204102f, 48.036319733f, 695.072692871f};
    using foreverviewer::NativeVehicleFlareRegistrationCamera;
    return Check(&NativeVehicleFlareRegistrationCamera(0u, published, following) ==
                          &published &&
                         &NativeVehicleFlareRegistrationCamera(1u, published, following) ==
                                 &following &&
                         &NativeVehicleFlareRegistrationCamera(2u, published, following) ==
                                 &following,
                 "flare registration borrowed the retained viewport camera");
}

bool TestNativeLocalVehicleFlarePaints() {
    using foreverviewer::NativeVehicleFlarePaintCameraDomain;
    using foreverviewer::NativeVehicleFlarePaintCount;
    using foreverviewer::NativeVehicleFlarePaintOwnerForIndex;
    using foreverviewer::VehicleFlareCameraDomain;
    using foreverviewer::VehicleFlarePaintOwner;
    return Check(NativeVehicleFlarePaintCount(false, true) == 1u &&
                         NativeVehicleFlarePaintCameraDomain(false, 0u) ==
                                 VehicleFlareCameraDomain::Scene,
                 "world flare acquired a duplicate local paint") &&
            Check(NativeVehicleFlarePaintCount(true, false) == 1u &&
                          NativeVehicleFlarePaintCount(true, true) == 2u,
                  "vehicle flare count ignored ghost ownership") &&
            Check(NativeVehicleFlarePaintOwnerForIndex(true, true, 0u) ==
                          VehicleFlarePaintOwner::GhostVehicle &&
                          NativeVehicleFlarePaintOwnerForIndex(
                                  true, true, 1u) ==
                                  VehicleFlarePaintOwner::LocalVehicle &&
                          NativeVehicleFlarePaintOwnerForIndex(
                                  true, false, 0u) ==
                                  VehicleFlarePaintOwner::LocalVehicle,
                  "vehicle flare paints lost their decoded pose owners") &&
            Check(NativeVehicleFlarePaintCameraDomain(true, 0u) ==
                          VehicleFlareCameraDomain::LocalVehicle &&
                          NativeVehicleFlarePaintCameraDomain(true, 1u) ==
                                  VehicleFlareCameraDomain::LocalVehicle,
                  "local flare paint inherited the scene camera");
}

bool TestIndependentNativeVehicleFlareOwners() {
    struct State {
        foreverviewer::VehicleFlareOcclusionQueryWheel wheel;
        float intensity = 0.5f;
    } local, ghost;
    using foreverviewer::NativeVehicleFlareOwnerState;
    using foreverviewer::VehicleFlarePaintOwner;
    auto &localOwner = NativeVehicleFlareOwnerState(
            VehicleFlarePaintOwner::LocalVehicle, local, ghost);
    auto &ghostOwner = NativeVehicleFlareOwnerState(
            VehicleFlarePaintOwner::GhostVehicle, local, ghost);
    foreverviewer::NativeVehicleFlareQueryInitializeReadSlot(&localOwner.wheel);
    foreverviewer::NativeVehicleFlareQueryMarkIssued(&localOwner.wheel);
    // The native rear records diverge while sharing the same authored light:
    // two occluded presentations fade one owner, not its visible neighbour.
    for (int presentation = 0; presentation < 2; ++presentation) {
        localOwner.intensity = foreverviewer::NativeVehicleFlareAdvanceIntensity(
                localOwner.intensity, 0.5f, 0.076000005f, false);
        ghostOwner.intensity = foreverviewer::NativeVehicleFlareAdvanceIntensity(
                ghostOwner.intensity, 0.5f, 0.076000005f, true);
    }
    const State &constLocal = local;
    const State &constGhost = ghost;
    return Check(&localOwner == &local && &ghostOwner == &ghost,
                 "local and ghost flares shared one state") &&
            Check(local.wheel.pendingCount == 1u && ghost.wheel.pendingCount == 0u,
                  "local query issuance modified the ghost wheel") &&
            Check(std::abs(local.intensity - 0.04399997f) < 1.0e-7f &&
                          ghost.intensity == 0.5f,
                  "occlusion of one corpus faded both vehicle flares") &&
            Check(&NativeVehicleFlareOwnerState(
                          VehicleFlarePaintOwner::GhostVehicle,
                          constLocal, constGhost) == &constGhost,
                  "flare paint did not read its owner's visibility");
}

bool TestNativeDirectionalFlareOcclusionCameraHistory() {
    using foreverviewer::DirectionalFlareCameraPositionSample;
    const std::vector<DirectionalFlareCameraPositionSample> history{
            {0u, {1.0f, 2.0f, 3.0f}},
            {390u, {4.0f, 5.0f, 6.0f}},
            {2400u, {7.0f, 8.0f, 9.0f}},
            {7130u, {10.0f, 11.0f, 12.0f}},
            {9730u, {646.184265f, 48.0363159f, 695.072693f}}};
    return Check(
                   foreverviewer::
                           NativeDirectionalFlareOcclusionCameraPosition(
                                   history, 1000u, 2600u, {}) ==
                           history[0].position,
                   "prestart flare query did not retain the initial camera") &&
            Check(foreverviewer::
                          NativeDirectionalFlareOcclusionCameraPosition(
                                  history, 3000u, 2600u, {}) ==
                          history[1].position,
                  "flare query did not select the preceding camera sample") &&
            Check(foreverviewer::
                          NativeDirectionalFlareOcclusionCameraPosition(
                                  history, 5000u, 2600u, {}) ==
                          history[2].position,
                  "flare query lost the explicitly configured delay") &&
            Check(foreverviewer::
                          NativeDirectionalFlareOcclusionCameraPosition(
                                  history, 9730u, 2600u, {}) ==
                          history[3].position,
                  "flare query did not select the exact delayed sample") &&
            Check(foreverviewer::
                          NativeDirectionalFlareOcclusionCameraPosition(
                                  history, 9730u, 0u, {}) ==
                          history.back().position,
                  "native flare query camera was shifted by prestart time") &&
            Check(foreverviewer::
                          NativeDirectionalFlareOcclusionCameraPosition(
                                  {}, 9730u, 0u, history.back().position) ==
                          history.back().position,
                  "native flare query without history lost the live camera");
}

bool TestNativeDirectionalFlareTextureStage() {
    const std::array<float, 4> bitmap{{0.2f, 0.4f, 0.6f, 0.8f}};
    return Check(
                   foreverviewer::NativeDirectionalFlareTextureStage(
                           bitmap, 0.75855327f) == bitmap,
                   "visible directional flare lost its bitmap stage") &&
            Check(foreverviewer::NativeDirectionalFlareTextureStage(
                          bitmap, 0.5f) ==
                          std::array<float, 4>{1.0f, 1.0f, 1.0f, 1.0f},
                  "occluded directional flare lost constant-one fallback") &&
            Check(foreverviewer::NativeDirectionalFlareTextureStage(
                          bitmap, 1.0f, 0.6f) ==
                          std::array<float, 4>{1.0f, 1.0f, 1.0f, 1.0f},
                  "flare texture-disable constant was ignored");
}

bool TestNativeBrakeFlareIntensity() {
    using foreverviewer::NativeVehicleBrakeFlareIntensity;
    using foreverviewer::NativeVehicleFlareOwnerState;
    using foreverviewer::VehicleFlarePaintOwner;
    const float localBrake = 0.0f;
    const float ghostBrake = 0.6f;
    std::vector<float> brakeSamples(248u, 0.0f);
    brakeSamples.back() = 1.0f;
    using foreverviewer::NativeGhostBrakeInput;
    if (!Check(NativeGhostBrakeInput(brakeSamples, 100u, 24630.0) == 0.3f &&
                       NativeVehicleBrakeFlareIntensity(
                               NativeGhostBrakeInput(brakeSamples, 100u, 24630.0), true) == 0.5f &&
                       NativeVehicleBrakeFlareIntensity(
                               NativeGhostBrakeInput(brakeSamples, 100u, 24640.0), true) == 1.0f,
               "async ghost brake interpolation crossed the native threshold early") ||
        !Check(NativeGhostBrakeInput(brakeSamples, 100u, -10.0) == 0.0f &&
                       NativeGhostBrakeInput(brakeSamples, 100u, 30000.0) == 1.0f &&
                       NativeGhostBrakeInput({}, 100u, 10.0) == 0.0f &&
                       NativeGhostBrakeInput(brakeSamples, 0u, 10.0) == 0.0f,
               "ghost brake sampling did not clamp or reject missing samples")) return false;
    float ghostIntensity = 0.5f;
    for (const double stateTime : {24630.0, 24640.0, 24640.0}) {
        ghostIntensity = foreverviewer::NativeVehicleFlareAdvanceIntensity(
                ghostIntensity, NativeVehicleBrakeFlareIntensity(
                        NativeGhostBrakeInput(brakeSamples, 100u, stateTime), true),
                0.081f, true);
    }
    if (!Check(foreverviewer::NativeVehicleFlarePackedColor(
                       {1.0f, 0.0f, 0.0f}, ghostIntensity)[0] == 251.0f / 255.0f,
               "ghost brake onset lost the native two-presentation flare ramp")) return false;
    return Check(NativeVehicleBrakeFlareIntensity(0.0f, false) == 0.0f,
                 "neutral vehicle input lit the brake flare") &&
            Check(NativeVehicleBrakeFlareIntensity(0.3f, false) == 0.0f,
                  "brake threshold became inclusive") &&
            Check(NativeVehicleBrakeFlareIntensity(0.31f, false) == 0.5f,
                  "active brake did not supply its half intensity") &&
            Check(NativeVehicleBrakeFlareIntensity(0.0f, true) == 0.5f,
                  "rear running light did not supply its half intensity") &&
            Check(NativeVehicleBrakeFlareIntensity(1.0f, true) == 1.0f,
                  "combined brake and running light lost full intensity") &&
            Check(NativeVehicleBrakeFlareIntensity(NativeVehicleFlareOwnerState(
                          VehicleFlarePaintOwner::LocalVehicle, localBrake, ghostBrake), true) == 0.5f &&
                          NativeVehicleBrakeFlareIntensity(NativeVehicleFlareOwnerState(
                          VehicleFlarePaintOwner::GhostVehicle, localBrake, ghostBrake), true) == 1.0f,
                  "ghost brake input changed the local flare or used local controls");
}

bool TestNativePackedFlareColor() {
    const auto packed = foreverviewer::NativeVehicleFlarePackedColor(
            {1.0f, 0.56078434f, 0.22352941f}, 0.236f);
    return Check(std::abs(packed[0] - 60.0f / 255.0f) < 1.0e-7f &&
                         std::abs(packed[1] - 33.0f / 255.0f) < 1.0e-7f &&
                         std::abs(packed[2] - 13.0f / 255.0f) < 1.0e-7f,
                 "directional flare bypassed native D3DCOLOR packing") &&
            Check(foreverviewer::NativeVehicleFlarePackedColor(
                          {2.0f, -1.0f, 0.5f}, 1.0f) ==
                          std::array<float, 3>{1.0f, 0.0f, 127.0f / 255.0f},
                  "flare color packing escaped clamping or truncation");
}

} // namespace

int main() {
    return TestNativeFlareColorTarget() && TestNativeFlareCameraSample() &&
                    TestNativeVehicleFlareQueryOrder() &&
                    TestNativeFlareAffinePositionPreservesOwnerSeparation() &&
                    TestNativePointQueryWorldViewPrecedesProjection() &&
                    TestFlareGhostClockFollowsTheVisualInterval() &&
                    TestPublishedFlarePresentationIsRetained() &&
                    TestFlareRegistrationAdvancesWithoutRepublishingViewport() &&
                    TestNativeLocalVehicleFlarePaints() &&
                    TestIndependentNativeVehicleFlareOwners() &&
                    TestNativeDirectionalFlareOcclusionCameraHistory() &&
                    TestNativeDirectionalFlareTextureStage() &&
                    TestNativeBrakeFlareIntensity() &&
                    TestNativePackedFlareColor()
            ? 0
            : 1;
}
