#include <forevervalidator/camera.h>

#include "engine/camera/race_camera_internal.h"
#include "race_camera_test_fixture.h"

#include <cmath>
#include <cstdint>
#include <iostream>
#include <optional>
#include <utility>
#include <cstring>

namespace {

using forevervalidator::camera::ProfileInfo;
using forevervalidator::camera::RaceCameraOutput;
using forevervalidator::camera::RaceCameraEnvironment;
using forevervalidator::camera::RaceCameraProfile;
using forevervalidator::camera::RaceCameraQuery;
using forevervalidator::camera::RaceCameraSession;
using forevervalidator::camera::RaceCameraVehicleState;
using forevervalidator::camera::SegmentHit;
using forevervalidator::camera::SegmentQuery;
using forevervalidator::camera::detail::ToInternal;

const RaceCameraEnvironment &FixtureEnvironment() {
    return race_camera_test_fixture::Environment();
}

bool Check(bool condition, const char *message) {
    if (!condition) {
        std::cerr << message << '\n';
    }
    return condition;
}

bool NearlyEqual(float lhs, float rhs, float tolerance = 1.0e-5f) {
    return std::fabs(lhs - rhs) <= tolerance;
}

bool NearlyEqual(const GmVec3 &lhs, const GmVec3 &rhs,
                 float tolerance = 1.0e-5f) {
    return NearlyEqual(lhs.x, rhs.x, tolerance) &&
           NearlyEqual(lhs.y, rhs.y, tolerance) &&
           NearlyEqual(lhs.z, rhs.z, tolerance);
}

GmVec3 Normalize(const GmVec3 &value) {
    const float inverse =
            1.0f / std::sqrt(value.x * value.x + value.y * value.y +
                             value.z * value.z);
    return {value.x * inverse, value.y * inverse, value.z * inverse};
}

RaceCameraVehicleState IdentityVehicle(std::uint32_t timeMs = 0u) {
    RaceCameraVehicleState vehicle;
    vehicle.targetId = 0x1234u;
    vehicle.timeMs = timeMs;
    vehicle.transform.rotation = {1.0f, 0.0f, 0.0f, 0.0f};
    vehicle.transform.position = {0.0f, 0.0f, 0.0f};
    vehicle.cameraSupportUp = {0.0f, 1.0f, 0.0f};
    return vehicle;
}

RaceCameraOutput Evaluate(RaceCameraSession &session,
                          const RaceCameraVehicleState &vehicle) {
    RaceCameraQuery query;
    query.vehicle = vehicle;
    return session.Evaluate(query);
}

bool CheckPose(const RaceCameraOutput &output, const GmVec3 &position,
               const GmVec3 &direction, const char *name) {
    const GmIso4 transform = ToInternal(output.transform);
    const GmVec3 actualDirection = transform.rotation.Row(GmAxis::Z);
    const bool okay = NearlyEqual(transform.translation, position, 2.0e-5f) &&
            NearlyEqual(actualDirection, Normalize(direction), 2.0e-5f);
    if (!okay) {
        std::cerr << name << ": position=" << transform.translation.x << ','
                  << transform.translation.y << ','
                  << transform.translation.z << " direction="
                  << actualDirection.x << ',' << actualDirection.y << ','
                  << actualDirection.z << '\n';
    }
    return okay;
}

bool TestProfileMetadata() {
    const auto &race = ProfileInfo(RaceCameraProfile::Race);
    const auto &race2 = ProfileInfo(RaceCameraProfile::Race2);
    const auto &race3 = ProfileInfo(RaceCameraProfile::Race3);
    const auto &internal = ProfileInfo(RaceCameraProfile::Internal);
    bool okay = true;
    okay &= Check(race.classId == 0x24085000u &&
                          race.className ==
                                  "CGameControlCameraTrackManiaRace" &&
                          !race.stadiumVehicleResourceIndex,
                  "Race profile metadata differs from the executable");
    okay &= Check(race2.classId == 0x24086000u &&
                          race2.stadiumVehicleResourceIndex == 1u,
                  "Race2 profile metadata differs from the executable");
    okay &= Check(race3.classId == 0x24087000u &&
                          race3.stadiumVehicleResourceIndex == 2u,
                  "Race3 profile metadata differs from the executable");
    okay &= Check(internal.classId == 0x0306b000u &&
                          internal.stadiumVehicleResourceIndex == 3u,
                  "internal profile metadata differs from the vehicle collector");
    return okay;
}

bool TestSyntheticIdentityFixtures() {
    const RaceCameraVehicleState vehicle = IdentityVehicle();
    bool okay = true;

    RaceCameraSession race(FixtureEnvironment(), RaceCameraProfile::Race);
    race.Reset(vehicle);
    const RaceCameraOutput raceOutput = Evaluate(race, vehicle);
    okay &= CheckPose(raceOutput, {0.0f, 30.0f, -15.0f}, {0.0f, -30.0f, 15.0f},
                      "Race identity pose differs from synthetic initialization");
    okay &= Check(NearlyEqual(raceOutput.lens.fieldOfViewDegrees, 80.0f) &&
                          NearlyEqual(raceOutput.lens.parameter1, 30.0f) &&
                          NearlyEqual(raceOutput.lens.parameter2, 3.0f),
                  "Race identity lens differs from synthetic initialization");

    RaceCameraSession race2(FixtureEnvironment(), RaceCameraProfile::Race2);
    race2.Reset(vehicle);
    const RaceCameraOutput race2Output = Evaluate(race2, vehicle);
    okay &= CheckPose(race2Output, {0.0f, 3.299999952316284f, -5.0f},
                      {0.0f, -0.9899999499320984f, 5.0f},
                      "Race2 identity pose differs from synthetic initialization");
    okay &= Check(NearlyEqual(race2Output.lens.fieldOfViewDegrees, 75.0f) &&
                          NearlyEqual(race2Output.lens.parameter1, 30.0f) &&
                          NearlyEqual(race2Output.lens.parameter2, 3.0f),
                  "Race2 identity lens differs from synthetic initialization");

    RaceCameraSession race3(FixtureEnvironment(), RaceCameraProfile::Race3);
    race3.Reset(vehicle);
    const RaceCameraOutput race3Output = Evaluate(race3, vehicle);
    okay &= CheckPose(race3Output, {0.0f, 2.200000047683716f, -4.5f},
                      {0.0f, -0.2640000581741333f, 4.5f},
                      "Race3 identity pose differs from synthetic initialization");
    okay &= Check(
            NearlyEqual(race3Output.lens.fieldOfViewDegrees, 75.0f) &&
                    NearlyEqual(race3Output.lens.parameter1,
                                5.008991718292236f) &&
                    NearlyEqual(race3Output.lens.parameter2, 1.0f),
            "Race3 identity lens differs from synthetic initialization");
    return okay;
}

bool TestSerializedFollowedOffset() {
    using forevervalidator::camera::detail::EnvironmentConfig;
    using forevervalidator::camera::detail::RaceCameraEnvironmentFactory;

    EnvironmentConfig config =
            RaceCameraEnvironmentFactory::Config(FixtureEnvironment());
    config.race->common.followedOffset = {{1.0f, 2.0f, 3.0f}};
    config.race2->common.followedOffset = {{1.0f, 2.0f, 3.0f}};
    config.race3->common.followedOffset = {{1.0f, 2.0f, 3.0f}};
    const RaceCameraEnvironment environment =
            RaceCameraEnvironmentFactory::Create(std::move(config));
    const RaceCameraVehicleState vehicle = IdentityVehicle();

    RaceCameraSession race(environment, RaceCameraProfile::Race);
    race.Reset(vehicle);
    RaceCameraSession race2(environment, RaceCameraProfile::Race2);
    race2.Reset(vehicle);
    RaceCameraSession race3(environment, RaceCameraProfile::Race3);
    race3.Reset(vehicle);

    bool okay = true;
    // Reset starts from the unshifted target mobil transform. Update then
    // applies FollowedOffset to the reference point before constraining the
    // retained horizontal camera vector, matching the native controllers.
    okay &= CheckPose(Evaluate(race, vehicle), {0.0f, 32.0f, -15.0f},
                      {1.0f, -30.0f, 18.0f},
                      "Race followed-offset reset semantics diverged");
    okay &= CheckPose(Evaluate(race2, vehicle),
                      {0.7226499f, 5.3f, -1.9923018f},
                      {0.2773501f, -0.99f, 4.9923018f},
                      "Race2 followed-offset reset semantics diverged");
    // Native 0045a660 follows the visual translation directly. It does not
    // consume the base class's FollowedOffset, unlike Race and Race2.
    okay &= CheckPose(Evaluate(race3, vehicle), {0.0f, 2.2f, -4.5f},
                      {0.0f, -0.264f, 4.5f},
                      "Race3 applied a followed offset absent from its native update");
    return okay;
}

bool TestRaceWorldAlignedCone() {
    RaceCameraVehicleState resetVehicle = IdentityVehicle();
    RaceCameraSession identityRotation(
            FixtureEnvironment(), RaceCameraProfile::Race);
    RaceCameraSession rotatedVehicle(
            FixtureEnvironment(), RaceCameraProfile::Race);
    identityRotation.Reset(resetVehicle);
    rotatedVehicle.Reset(resetVehicle);

    RaceCameraVehicleState identityQuery = resetVehicle;
    identityQuery.transform.position = {20.0f, 0.0f, 0.0f};
    identityQuery.signedSpeed = 60.0f;

    RaceCameraVehicleState rotatedQuery = identityQuery;
    constexpr float HalfSqrtTwo = 0.7071067690849304f;
    rotatedQuery.transform.rotation = {HalfSqrtTwo, 0.0f, HalfSqrtTwo, 0.0f};

    const GmIso4 identityOutput =
            ToInternal(Evaluate(identityRotation, identityQuery).transform);
    const GmIso4 rotatedOutput =
            ToInternal(Evaluate(rotatedVehicle, rotatedQuery).transform);

    bool okay = Check(NearlyEqual(identityOutput.translation,
                                  {20.0f, 30.0f, -25.0f}, 2.0e-5f),
                      "Race cone edge differs from the executable");
    okay &= Check(NearlyEqual(identityOutput.translation,
                              rotatedOutput.translation, 2.0e-5f),
                  "Race incorrectly followed target rotation");
    return okay;
}

bool TestRace2LoadedSteeringDisable() {
    RaceCameraSession neutral(FixtureEnvironment(), RaceCameraProfile::Race2);
    RaceCameraSession steering(FixtureEnvironment(), RaceCameraProfile::Race2);
    RaceCameraVehicleState neutralVehicle = IdentityVehicle();
    RaceCameraVehicleState steeringVehicle = neutralVehicle;
    neutral.Reset(neutralVehicle);
    steering.Reset(steeringVehicle);

    bool okay = true;
    for (const std::uint32_t timeMs : {0u, 100u, 300u, 700u, 1500u, 3000u}) {
        neutralVehicle.timeMs = timeMs;
        steeringVehicle.timeMs = timeMs;
        neutralVehicle.signedSpeed = 200.0f;
        steeringVehicle.signedSpeed = 200.0f;
        steeringVehicle.steering = 1.0f;
        const GmIso4 neutralTransform =
                ToInternal(Evaluate(neutral, neutralVehicle).transform);
        const GmIso4 steeringTransform =
                ToInternal(Evaluate(steering, steeringVehicle).transform);
        okay &= Check(
                NearlyEqual(neutralTransform.translation,
                            steeringTransform.translation) &&
                        NearlyEqual(neutralTransform.rotation.basisX,
                                    steeringTransform.rotation.basisX) &&
                        NearlyEqual(neutralTransform.rotation.basisY,
                                    steeringTransform.rotation.basisY) &&
                        NearlyEqual(neutralTransform.rotation.basisZ,
                                    steeringTransform.rotation.basisZ),
                "Race2 applied steering despite loaded isRollFromInput=false");
    }
    return okay;
}

bool TestTurboFovFixture() {
    bool okay = true;
    for (const RaceCameraProfile profile :
         {RaceCameraProfile::Race2, RaceCameraProfile::Race3}) {
        RaceCameraSession session(FixtureEnvironment(), profile);
        RaceCameraVehicleState vehicle = IdentityVehicle();
        vehicle.turbo = 1.0f;
        session.Reset(vehicle);
        (void)Evaluate(session, vehicle);
        vehicle.timeMs = 500u;
        const RaceCameraOutput output = Evaluate(session, vehicle);
        okay &= Check(
                NearlyEqual(output.lens.fieldOfViewDegrees, 80.26664733886719f,
                            2.0e-5f),
                "Turbo FOV inverse-cosine fixture differs from executable");
    }
    return okay;
}

bool TestRace3CollisionGate() {
    RaceCameraSession session(FixtureEnvironment(), RaceCameraProfile::Race3);
    RaceCameraVehicleState vehicle = IdentityVehicle();
    session.Reset(vehicle);

    int queryCount = 0;
    SegmentQuery lastQuery{};
    auto collision =
            [&](const SegmentQuery &query) -> std::optional<SegmentHit> {
        ++queryCount;
        lastQuery = query;
        return std::nullopt;
    };

    RaceCameraQuery query;
    query.vehicle = vehicle;
    query.segmentCollision = collision;
    (void)session.Evaluate(query);

    query.vehicle.timeMs = 1u;
    query.vehicle.wheelHasSurface = {{false, false, false, false}};
    (void)session.Evaluate(query);
    bool okay = Check(queryCount == 0,
                      "Race3 collision ran before the prior low-surface frame");

    query.vehicle.timeMs = 3u;
    (void)session.Evaluate(query);
    okay &= Check(queryCount == 1,
                  "Race3 collision did not run after two low-surface frames");
    okay &= Check(
            NearlyEqual(lastQuery.start.x, lastQuery.end.x) &&
                    NearlyEqual(lastQuery.start.z, lastQuery.end.z) &&
                    NearlyEqual(lastQuery.end.y - lastQuery.start.y, -4.0f),
            "Race3 collision segment differs from loaded radius 2.0");
    return okay;
}

bool TestRace3LowSpeedFlightTransition() {
    RaceCameraSession normal(FixtureEnvironment(), RaceCameraProfile::Race3);
    RaceCameraSession transitioned(
            FixtureEnvironment(), RaceCameraProfile::Race3);
    RaceCameraVehicleState normalVehicle = IdentityVehicle();
    RaceCameraVehicleState transitionedVehicle = normalVehicle;
    normal.Reset(normalVehicle);
    transitioned.Reset(transitionedVehicle);

    for (const std::uint32_t timeMs : {0u, 1u, 3u, 503u, 1003u}) {
        normalVehicle.timeMs = timeMs;
        transitionedVehicle.timeMs = timeMs;
        normalVehicle.wheelHasSurface =
                timeMs == 0u
                        ? std::array<bool, 4>{{true, true, true, true}}
                        : std::array<bool, 4>{{false, false, false, false}};
        transitionedVehicle.wheelHasSurface = normalVehicle.wheelHasSurface;
        transitionedVehicle.cameraFlightTransition = 1.0f;
        (void)Evaluate(normal, normalVehicle);
        (void)Evaluate(transitioned, transitionedVehicle);
    }

    const GmIso4 normalOutput =
            ToInternal(Evaluate(normal, normalVehicle).transform);
    const GmIso4 transitionedOutput =
            ToInternal(Evaluate(transitioned, transitionedVehicle).transform);
    return Check(
            !NearlyEqual(normalOutput.translation,
                         transitionedOutput.translation, 1.0e-4f),
            "Race3 ignored the low-speed airborne camera transition input");
}

bool TestDistinctWheelSignals() {
    RaceCameraVehicleState baseVehicle = IdentityVehicle();
    bool okay = true;

    RaceCameraSession race2Ground(
            FixtureEnvironment(), RaceCameraProfile::Race2);
    RaceCameraSession race2Airborne(
            FixtureEnvironment(), RaceCameraProfile::Race2);
    race2Ground.Reset(baseVehicle);
    race2Airborne.Reset(baseVehicle);
    RaceCameraVehicleState race2GroundVehicle = baseVehicle;
    RaceCameraVehicleState race2AirborneVehicle = baseVehicle;
    for (const std::uint32_t timeMs : {0u, 1u, 202u, 1000u, 2000u}) {
        race2GroundVehicle.timeMs = timeMs;
        race2AirborneVehicle.timeMs = timeMs;
        if (timeMs != 0u) {
            race2AirborneVehicle.wheelContact = {{false, false, false, false}};
        }
        race2AirborneVehicle.wheelHasSurface = {{true, true, true, true}};
        (void)Evaluate(race2Ground, race2GroundVehicle);
        (void)Evaluate(race2Airborne, race2AirborneVehicle);
    }
    const GmIso4 race2GroundOutput =
            ToInternal(Evaluate(race2Ground, race2GroundVehicle).transform);
    const GmIso4 race2AirborneOutput =
            ToInternal(Evaluate(race2Airborne, race2AirborneVehicle).transform);
    okay &= Check(!NearlyEqual(race2GroundOutput.translation,
                               race2AirborneOutput.translation, 1.0e-4f),
                  "Race2 ignored the wheel contact-present signal");

    RaceCameraSession race3ContactPresent(
            FixtureEnvironment(), RaceCameraProfile::Race3);
    RaceCameraSession race3ContactAbsent(
            FixtureEnvironment(), RaceCameraProfile::Race3);
    RaceCameraVehicleState contactPresentVehicle = baseVehicle;
    RaceCameraVehicleState contactAbsentVehicle = baseVehicle;
    contactAbsentVehicle.wheelContact = {{false, false, false, false}};
    race3ContactPresent.Reset(contactPresentVehicle);
    race3ContactAbsent.Reset(contactAbsentVehicle);
    for (const std::uint32_t timeMs : {0u, 3u, 500u}) {
        contactPresentVehicle.timeMs = timeMs;
        contactAbsentVehicle.timeMs = timeMs;
        const GmIso4 present = ToInternal(
                Evaluate(race3ContactPresent, contactPresentVehicle).transform);
        const GmIso4 absent = ToInternal(
                Evaluate(race3ContactAbsent, contactAbsentVehicle).transform);
        okay &= Check(
                NearlyEqual(present.translation, absent.translation, 2.0e-5f),
                "Race3 incorrectly used wheel contact-present state");
    }
    return okay;
}

bool TestRace3CollisionCorrection() {
    RaceCameraSession noHit(FixtureEnvironment(), RaceCameraProfile::Race3);
    RaceCameraSession hit(FixtureEnvironment(), RaceCameraProfile::Race3);
    RaceCameraQuery noHitQuery;
    RaceCameraQuery hitQuery;
    noHitQuery.vehicle = IdentityVehicle();
    hitQuery.vehicle = noHitQuery.vehicle;
    noHit.Reset(noHitQuery.vehicle);
    hit.Reset(hitQuery.vehicle);

    noHitQuery.segmentCollision =
            [](const SegmentQuery &) -> std::optional<SegmentHit> {
        return std::nullopt;
    };
    hitQuery.segmentCollision =
            [](const SegmentQuery &) -> std::optional<SegmentHit> {
        return SegmentHit{0.0f};
    };

    for (const std::uint32_t timeMs : {0u, 1u, 3u, 13u}) {
        noHitQuery.vehicle.timeMs = timeMs;
        hitQuery.vehicle.timeMs = timeMs;
        if (timeMs != 0u) {
            noHitQuery.vehicle.wheelHasSurface = {{false, false, false, false}};
            hitQuery.vehicle.wheelHasSurface =
                    noHitQuery.vehicle.wheelHasSurface;
        }
        (void)noHit.Evaluate(noHitQuery);
        (void)hit.Evaluate(hitQuery);
    }

    const RaceCameraOutput noHitOutput = noHit.Evaluate(noHitQuery);
    const RaceCameraOutput hitOutput = hit.Evaluate(hitQuery);
    return Check(hitOutput.transform.position.y >
                         noHitOutput.transform.position.y + 0.01f,
                 "Race3 did not apply the segment collision correction");
}


bool TestCompactState() {
    bool okay = true;
    auto config = forevervalidator::camera::detail::RaceCameraEnvironmentFactory::Config(FixtureEnvironment());
    config.internal = forevervalidator::camera::detail::CameraCommonConfig{};
    const auto environment = forevervalidator::camera::detail::RaceCameraEnvironmentFactory::Create(std::move(config));
    for (auto profile : {RaceCameraProfile::Race, RaceCameraProfile::Race2,
                         RaceCameraProfile::Race3, RaceCameraProfile::Internal}) {
        RaceCameraSession session(environment, profile);
        for (std::uint32_t step = 0u; step < 3000u; ++step) {
            RaceCameraQuery query;
            auto &v = query.vehicle;
            v = IdentityVehicle(step * 7u);
            v.transform.position = {std::sin(step * 0.03f) * 20.0f,
                                    std::cos(step * 0.01f), step * 0.4f};
            v.linearSpeed = {12.0f, -3.0f, 40.0f};
            v.signedSpeed = step % 170u;
            v.steering = step % 90u < 45u ? -1.0f : 1.0f;
            v.accelerate = step % 100u < 70u;
            v.brake = step % 100u >= 70u;
            v.turbo = step % 110u < 20u;
            v.burning = step % 190u < 50u;
            v.gearChanged = step % 30u == 0u;
            v.wheelContact.fill(step % 200u < 100u);
            v.wheelHasSurface.fill(step % 180u < 90u);
            v.targetId = step / 500u;
            query.segmentCollision = [](const SegmentQuery &) {
                return std::optional<SegmentHit>{SegmentHit{0.7f}};
            };
            auto expected = session.Clone();
            const auto saved = session.CaptureState();
            session.Reset(IdentityVehicle());
            session.RestoreState(saved);
            const auto a = session.Evaluate(query);
            const auto b = expected.Evaluate(query);
            okay &= Check(std::memcmp(&a, &b, sizeof(a)) == 0,
                          "compact state differs from exact controller clone");
        }
        const auto saved = session.CaptureState();
        auto invalid = saved;
        invalid.size = saved.size - 1u;
        bool rejected = false;
        try { session.RestoreState(invalid); }
        catch (const std::invalid_argument &) { rejected = true; }
        okay &= Check(rejected, "malformed controller state was accepted");
        auto query = IdentityVehicle(22000u);
        auto expected = session.Clone();
        session.RestoreState(saved);
        const auto a = Evaluate(session, query);
        const auto b = Evaluate(expected, query);
        okay &= Check(std::memcmp(&a, &b, sizeof(a)) == 0,
                      "malformed state partially modified the controller");
    }
    return okay;
}

bool TestNativeMatrixLineSemantics() {
    GmMat3 matrix{};
    matrix.SetLine(0u, {1.0f, 2.0f, 3.0f});
    matrix.SetLine(1u, {4.0f, 5.0f, 6.0f});
    matrix.SetLine(2u, {7.0f, 8.0f, 9.0f});

    GmVec3 line{};
    matrix.GetLine(1u, line);
    bool okay = Check(
            NearlyEqual(matrix.basisX, {1.0f, 4.0f, 7.0f}) &&
                    NearlyEqual(matrix.basisY, {2.0f, 5.0f, 8.0f}) &&
                    NearlyEqual(matrix.basisZ, {3.0f, 6.0f, 9.0f}) &&
                    NearlyEqual(line, {4.0f, 5.0f, 6.0f}),
            "GmMat3 line storage differs from native m[i+3*n] layout");

    GmMat3 tracking{};
    const GmVec3 direction = Normalize({1.0f, 0.0f, 1.0f});
    tracking.SetUpVandDOV({0.0f, 1.0f, 0.0f}, direction);
    const GmVec3 side = Normalize({1.0f, 0.0f, -1.0f});
    okay &= Check(
            NearlyEqual(tracking.Row(GmAxis::X), side) &&
                    NearlyEqual(tracking.Row(GmAxis::Y),
                                {0.0f, 1.0f, 0.0f}) &&
                    NearlyEqual(tracking.Row(GmAxis::Z), direction),
            "SetUpVandDOV differs from native line-oriented camera frame");
    return okay;
}

} // namespace

int main() {
    bool okay = true;
    okay &= TestCompactState();
    okay &= TestNativeMatrixLineSemantics();
    okay &= TestProfileMetadata();
    okay &= TestSyntheticIdentityFixtures();
    okay &= TestSerializedFollowedOffset();
    okay &= TestRaceWorldAlignedCone();
    okay &= TestRace2LoadedSteeringDisable();
    okay &= TestTurboFovFixture();
    okay &= TestRace3CollisionGate();
    okay &= TestRace3LowSpeedFlightTransition();
    okay &= TestDistinctWheelSignals();
    okay &= TestRace3CollisionCorrection();
    return okay ? 0 : 1;
}
