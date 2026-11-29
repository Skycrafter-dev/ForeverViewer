#include "app/viewer/hud_speed_distance.h"

#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <string>

namespace {

bool Check(bool condition, const char *message) {
    if (!condition) std::cerr << message << '\n';
    return condition;
}

bool TestNativeCheckpointLatchBoundaries() {
    bool okay = Check(
            foreverviewer::RaceHudSpeedDistanceValuesRemainLatched(
                    5000u, 5999u),
            "speed/distance values did not remain latched at 999 ms");
    okay &= Check(
            !foreverviewer::RaceHudSpeedDistanceValuesRemainLatched(
                    5000u, 6000u),
            "speed/distance values remained latched at 1000 ms");
    okay &= Check(
            foreverviewer::RaceHudSpeedDistanceValuesRemainLatched(
                    std::numeric_limits<std::uint32_t>::max() - 499u,
                    499u),
            "speed/distance latch did not preserve native tick wrapping");
    return okay;
}

bool TestNativeIntegerSpeedDistanceAccumulation() {
    float accumulator = 0.0f;
    accumulator = foreverviewer::AccumulateRaceHudDistance(
            accumulator, 10000u, 100.9f);
    bool okay = Check(
            foreverviewer::RaceHudIntegerSpeed(100.9f) == 100u,
            "speed was not truncated before distance integration");
    okay &= Check(accumulator == 1000000.0f,
                  "distance accumulator retained fractional km/h");
    okay &= Check(
            foreverviewer::RaceHudDistanceMeters(accumulator) == 277u,
            "distance display did not use native truncation");
    okay &= Check(
            foreverviewer::RaceHudDistanceMeters(117610.0f) == 32u,
            "fractional native distance was rounded instead of truncated");
    okay &= Check(
            foreverviewer::RaceHudDistanceMeters(118800.0f) == 33u,
            "integral native distance changed during publication");
    return okay;
}

bool TestNativeHudDoesNotUseModdedRealSpeed() {
    // The old 306 km/h oracle had ingame_real_speed_display enabled.
    // Vanilla copies the same integer longitudinal cache used by InputRace.
    foreverviewer::RaceHudInputSpeedCache distanceSpeed;
    distanceSpeed.Update(296.9f);
    const float distance = foreverviewer::AccumulateRaceHudDistance(
            0.0f, 10u, static_cast<float>(distanceSpeed.Value()));
    const auto moddedSpeed = foreverviewer::RaceHudIntegerSpeed(
            foreverviewer::RaceHudAbsoluteSpeedKmh(
                    71.698287964f, -45.541465759f, -4.406043530f));
    return Check(distanceSpeed.Value() == 296u && distance == 2960.0f &&
                         moddedSpeed == 306u,
                 "vanilla speed was conflated with the modded magnitude feed");
}

bool TestNativeInputSpeedRemainsCachedBetweenPresentations() {
    foreverviewer::RaceHudInputSpeedCache speed;
    speed.Update(100.9f);
    float accumulator = foreverviewer::AccumulateRaceHudDistance(
            0.0f, 50u, static_cast<float>(speed.Value()));
    speed.Update(125.7f);
    accumulator = foreverviewer::AccumulateRaceHudDistance(
            accumulator, 10u, static_cast<float>(speed.Value()));
    return Check(accumulator == 6250.0f,
                 "distance did not consume the presentation-cached speed");
}

bool TestNativeDistanceRetainsSpeedAcrossPhysicsBatches() {
    // Ordinary SMF11 InputRace/UpdateAsync observations: four input ticks
    // retain 402 km/h, then three retain 401, then four retain 400.
    foreverviewer::RaceHudInputSpeedCache speed;
    float accumulator = 1231440.0f;
    const unsigned publications[]{402u, 401u, 400u};
    const unsigned ticks[]{4u, 3u, 4u};
    const float expected[]{1247520.0f, 1259550.0f, 1275550.0f};
    for (unsigned frame = 0; frame < 3u; ++frame) {
        speed.Update(static_cast<float>(publications[frame]));
        for (unsigned tick = 0; tick < ticks[frame]; ++tick) {
            accumulator = foreverviewer::AccumulateRaceHudDistance(
                    accumulator, 10u, static_cast<float>(speed.Value()));
        }
        if (!Check(accumulator == expected[frame],
                   "distance lost the native presentation-cached speed"))
            return false;
    }
    return true;
}

bool TestFinishedRaceDistanceRemainsFixed() {
    float accumulator = foreverviewer::AccumulateRaceHudDistance(
            1234000.0f, 10u, 374.0f, false);
    const float atFinish = accumulator;
    for (std::uint32_t tick = 0u; tick < 300u; ++tick) {
        accumulator = foreverviewer::AccumulateRaceHudDistance(
                accumulator, 10u, 374.0f - static_cast<float>(tick), true);
    }
    return Check(accumulator == atFinish && atFinish == 1237740.0f,
                 "post-finish vehicle motion changed the retained HUD distance");
}

bool TestNativeDistancePublishesCompletedInputBatch() {
    foreverviewer::RaceHudDistanceAccumulator accumulator;
    accumulator.Advance(1000u, 117.0f);
    accumulator.Advance(10u, 61.0f);
    accumulator.Advance(10u, 119.0f);
    return Check(
            accumulator.Value() == 118800.0f &&
                    accumulator.BeforeLatestAdvance() == 117610.0f &&
                    foreverviewer::RaceHudDistanceMeters(
                            accumulator.BeforeLatestAdvance()) == 32u &&
                    foreverviewer::RaceHudDistanceMeters(
                            accumulator.Value()) == 33u &&
                    foreverviewer::SelectRaceHudDistancePublication(
                            117610.0f, accumulator.Value(), false) ==
                            118800.0f,
            "distance did not publish the completed InputRace batch");
}

bool TestCheckpointRetainsLatestAsyncPublication() {
    // A01 two-lap native trace: 24610 publishes 7883140 / 2189 m, then
    // InternalOnCheckpoint starts its hold at 24620 after InputRace has
    // advanced to 7886890. The hold retains that actual 2189 publication,
    // without deriving a replacement from a different physics boundary.
    const float precedingPublication = 7879390.0f;
    const float checkpointPublication = 7883140.0f;
    const float afterCheckpointInput = 7886890.0f;
    bool okay = Check(
            foreverviewer::SelectRaceHudDistancePublication(
                    precedingPublication, checkpointPublication,
                    false) == checkpointPublication &&
                    foreverviewer::RaceHudDistanceMeters(
                            checkpointPublication) == 2189u &&
                    foreverviewer::RaceHudDistanceMeters(
                            afterCheckpointInput) == 2190u,
            "checkpoint latch retained the publication before its boundary");
    okay &= Check(
            foreverviewer::SelectRaceHudDistancePublication(
                    checkpointPublication, afterCheckpointInput,
                    true) == checkpointPublication,
            "active checkpoint latch published a later input boundary");
    okay &= Check(
            foreverviewer::SelectRaceHudDistancePublication(
                    360000.0f, 363600.0f, true) == 360000.0f,
            "checkpoint replaced the latest paint with a newer input value");
    // SMF11's native checkpoint occurs during the frame at engine time 7022,
    // not at the 4410 ms simulation event plus the 2600 ms countdown.
    okay &= Check(
            foreverviewer::RaceHudSpeedDistanceValuesRemainLatched(7022u, 8010u) &&
            !foreverviewer::RaceHudSpeedDistanceValuesRemainLatched(7022u, 8022u),
            "checkpoint hold used the physics clock instead of the host frame");
    return okay;
}

bool TestRendererUsesAsyncDistancePublication(const char *sourcePath) {
    std::ifstream input(sourcePath);
    if (!input) {
        return Check(false, "renderer source could not be read");
    }
    const std::string source(
            std::istreambuf_iterator<char>(input), {});
    return Check(
            source.find("hudDistance_.Value(), valuesLatched)") !=
                    std::string::npos &&
            source.find("hudDisplayedSpeed_ = static_cast<float>(hudInputSpeed_.Value());") !=
                    std::string::npos &&
            source.find("hudCheckpointValueLatchMs_ = hudPresentationTimeMs_;") !=
                    std::string::npos,
            "renderer lost native HUD feed or checkpoint frame-clock publication");
}

bool TestVideoDoesNotPublishHudDuringPhysicsCatchup(const char *rendererPath) {
    const std::string path(rendererPath);
    const auto slash = path.find_last_of("/\\");
    std::ifstream input(path.substr(0, slash + 1u) + "video_capture.cpp");
    if (!input) return Check(false, "video source could not be read");
    const std::string source(std::istreambuf_iterator<char>(input), {});
    const auto begin = source.find("while (static_cast<std::int64_t>(state.timeMs)");
    const auto end = source.find("const auto presentationTimeMs", begin);
    return Check(begin != std::string::npos && end != std::string::npos &&
                         source.substr(begin, end - begin).find(
                                 "ObservePresentationState") == std::string::npos,
                 "video publishes async HUD speed during physics catch-up");
}

} // namespace

int main(int argc, char **argv) {
    return argc == 2 && TestNativeCheckpointLatchBoundaries() &&
            TestNativeIntegerSpeedDistanceAccumulation() &&
            TestNativeHudDoesNotUseModdedRealSpeed() &&
            TestNativeInputSpeedRemainsCachedBetweenPresentations() &&
            TestNativeDistanceRetainsSpeedAcrossPhysicsBatches() &&
            TestFinishedRaceDistanceRemainsFixed() &&
            TestNativeDistancePublishesCompletedInputBatch() &&
            TestCheckpointRetainsLatestAsyncPublication() &&
            TestRendererUsesAsyncDistancePublication(argv[1]) &&
            TestVideoDoesNotPublishHudDuringPhysicsCatchup(argv[1]) ? 0 : 1;
}
