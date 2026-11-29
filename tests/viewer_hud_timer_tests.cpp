#include "app/viewer/hud_timer.h"

#include <cmath>
#include <iostream>

namespace {

bool Check(bool condition, const char *message) {
    if (!condition) std::cerr << message << '\n';
    return condition;
}

bool TestModeFormatting() {
    forevervalidator::experimental::PhysicsSandboxStateView state;
    state.racePresentationTimeMs = 12340;
    bool okay = Check(
            foreverviewer::FormatEntryRaceTime(state, 60000u) ==
                    "0:12.34",
            "ordinary race did not retain elapsed chrono formatting");

    state.playMode = forevervalidator::PlayMode::Platform;
    state.respawnCount = 7u;
    okay &= Check(
            foreverviewer::FormatEntryRaceTime(state, 60000u) == "7",
            "platform timer did not display respawn count");

    state.playMode = forevervalidator::PlayMode::Stunts;
    okay &= Check(
            foreverviewer::FormatEntryRaceTime(state, 60000u) ==
                    "0:47.66",
            "stunts timer did not display remaining chrono");
    state.racePresentationTimeMs = 1;
    okay &= Check(
            foreverviewer::FormatEntryRaceTime(state, 60000u) ==
                    "1:00.00",
            "stunts timer advanced inside the first unpublished tick");
    state.racePresentationTimeMs = 9;
    okay &= Check(
            foreverviewer::FormatEntryRaceTime(state, 60000u) ==
                    "1:00.00",
            "stunts timer left its published value before ten milliseconds");
    state.racePresentationTimeMs = 10;
    okay &= Check(
            foreverviewer::FormatEntryRaceTime(state, 60000u) ==
                    "0:59.99",
            "stunts timer did not publish on the ten-millisecond tick");
    state.racePresentationTimeMs = 70000;
    okay &= Check(
            foreverviewer::FormatEntryRaceTime(state, 60000u) ==
                    "0:00.00",
            "stunts timer did not clamp after the time limit");
    return okay;
}

bool TestFinishedRaceRetainsPlayerTime() {
    forevervalidator::experimental::PhysicsSandboxStateView state;
    state.playMode = forevervalidator::PlayMode::Race;
    state.raceCompleted = true;
    state.finishTimeMs = 24628u;
    state.raceFinishTimeMs = 24620u;
    for (std::int32_t presentationTime : {24620, 24630, 25120, 26120}) {
        state.racePresentationTimeMs = presentationTime;
        if (!Check(foreverviewer::FormatEntryRaceTime(state, 60000u) ==
                           "0:24.62",
                   "finished race timer followed the presentation clock")) {
            return false;
        }
    }
    state.playMode = forevervalidator::PlayMode::Stunts;
    bool okay = Check(
            foreverviewer::FormatEntryRaceTime(state, 60000u) == "0:35.38",
            "finished stunts countdown did not retain the finish-time remainder");
    state.playMode = forevervalidator::PlayMode::Platform;
    state.respawnCount = 3u;
    okay &= Check(foreverviewer::FormatEntryRaceTime(state, 60000u) == "3",
                  "finished platform race stopped showing respawn count");
    state.playMode = forevervalidator::PlayMode::Race;
    state.raceCompleted = false;
    okay &= Check(foreverviewer::FormatEntryRaceTime(state, 60000u) == "0:26.12",
                  "uncompleted race consumed an unpublished finish estimate");
    state.raceCompleted = true;
    state.raceFinishTimeMs.reset();
    okay &= Check(foreverviewer::FormatEntryRaceTime(state, 60000u) == "0:26.12",
                  "missing finish time replaced the live chrono with zero");
    return okay;
}

bool TestCountdownFormatting() {
    forevervalidator::experimental::PhysicsSandboxStateView state;
    state.playMode = forevervalidator::PlayMode::Race;
    // Fresh actual Race footage shows the signed format-5 chrono throughout
    // the 2.5-second 3-2-1 prestart sequence.
    state.racePresentationTimeMs = -2600;
    bool okay = Check(
            foreverviewer::FormatEntryRaceTime(state, 60000u) ==
                    "-0:02.60",
            "race countdown chrono lost its signed lead-in");
    state.racePresentationTimeMs = -510;
    okay &= Check(
            foreverviewer::FormatEntryRaceTime(state, 60000u) ==
                    "-0:00.51",
            "race countdown chrono lost its signed digit phase");
    state.racePresentationTimeMs = -2599;
    okay &= Check(
            foreverviewer::FormatEntryRaceTime(state, 60000u) ==
                    "-0:02.60",
            "race countdown advanced inside an unpublished tick");
    state.racePresentationTimeMs = 0;
    okay &= Check(
            foreverviewer::FormatEntryRaceTime(state, 60000u) ==
                    "0:00.00",
            "race start instant did not clamp at zero");
    state.racePresentationTimeMs = 50;
    okay &= Check(
            foreverviewer::FormatEntryRaceTime(state, 60000u) ==
                    "0:00.05",
            "race chrono did not count up after the start");
    state.racePresentationTimeMs = 59;
    okay &= Check(
            foreverviewer::FormatEntryRaceTime(state, 60000u) ==
                    "0:00.05",
            "race chrono advanced inside a positive unpublished tick");
    state.racePresentationTimeMs = INT32_MIN;
    okay &= Check(
            foreverviewer::FormatEntryRaceTime(state, 60000u) ==
                    "-596:31:23.64",
            "chrono did not safely format the minimum presentation time");
    return okay;
}

bool TestStartLightPublicationBoundary() {
    return Check(
                   foreverviewer::NativeStadiumStartLightPhase(-2600) ==
                           0.0f,
                   "start lights lost green on the countdown launch frame") &&
            Check(foreverviewer::NativeStadiumStartLightPhase(-2591) ==
                          0.0f,
                  "start lights changed during an unpublished countdown tick") &&
            Check(foreverviewer::NativeStadiumStartLightPhase(-2590) ==
                          1.0f,
                  "start lights did not publish red on the next countdown tick") &&
            Check(
                   foreverviewer::NativeStadiumStartLightPhase(-801) ==
                           1.0f,
                   "start lights left red before the one cue") &&
            Check(foreverviewer::NativeStadiumStartLightPhase(-800) ==
                          0.5f,
                  "start lights did not publish yellow with the one cue") &&
            Check(foreverviewer::NativeStadiumStartLightPhase(0) == 0.5f,
                  "start lights published green on the zero-time frame") &&
            Check(foreverviewer::NativeStadiumStartLightPhase(1) == 0.5f,
                  "start lights advanced inside the first positive tick") &&
            Check(foreverviewer::NativeStadiumStartLightPhase(9) == 0.5f,
                  "start lights left yellow before the next publication") &&
            Check(foreverviewer::NativeStadiumStartLightPhase(10) == 0.0f,
                  "start lights did not publish green on the next tick");
}

bool TestLocalRaceScreenCountdownCue() {
    foreverviewer::NativeLocalRaceCountdownCueState state;
    const auto index = foreverviewer::NativeLocalRaceCountdownIndex;
    if (!Check(index(-2600) == -1 && index(-2599) == -1 &&
                       index(-2598) == 0 && index(-1733) == 0 &&
                       index(-1732) == 1 && index(-867) == 1 &&
                       index(-866) == 2 && index(-1) == 2 &&
                       index(0) == 3 && index(499) == 3 && index(500) == -1,
               "countdown did not divide the native asynchronous adapter span")) {
        return false;
    }
    // Ordinary presentations at a rate independent of the simulation ticks.
    const int launches[]{-2598, -1732, -866, 0};
    for (int digit = 0; digit < 4; ++digit) {
        const std::int64_t ui = 10000 + digit * 1000;
        state.Observe(launches[digit], ui);
        const auto full = state.Visual(ui + 400);
        const auto half = state.Visual(ui + 450);
        const auto nativeSample = state.Visual(ui + 449);
        const auto empty = state.Visual(ui + 500);
        if (!Check(full.index == digit && full.opacity == 1.0f &&
                           half.index == digit &&
                           std::fabs(half.opacity - 0.5f) < 0.000001f &&
                           nativeSample.opacity == 0.5099997520446777f &&
                           empty.index == -1 && empty.opacity == 0.0f,
                   "3/2/1/Go lost its authored 400+100 ms interface effect")) {
            return false;
        }
    }
    state.Observe(500, 14000);
    if (!Check(state.Visual(14000).index == -1,
               "Frame321go survived the native Go window")) return false;

    state.Observe(-2500, 15000);
    state.Observe(-2500, 15450); // Paused race; UI time still advances.
    if (!Check(std::fabs(state.Visual(15450).opacity - 0.5f) < 0.000001f,
               "paused countdown froze or restarted its interface fade")) return false;
    state.Observe(-2590, 15500); // Restart while 3 is still selected.
    if (!Check(state.Visual(15500).index == -1,
               "same-index restart invented a new Show edge")) return false;
    state.Observe(-2300, 16000); // Resume does not resurrect the expired 3.
    if (!Check(state.Visual(16000).index == -1,
               "resume resurrected an expired cue")) return false;
    state.Observe(-1600, 17000);
    state.Observe(-2590, 17100); // Restart from 2 selects 3 anew.
    if (!Check(state.Visual(17100).index == 0 &&
                       state.Visual(17100).opacity == 1.0f,
               "restart from a different digit did not show 3")) return false;
    state.Observe(-2590, 1000); // Independent capture clock epoch.
    return Check(state.Visual(1000).index == 0 &&
                         state.Visual(1000).opacity == 1.0f,
                 "new interface-clock epoch retained a stale effect start");
}

bool TestMetadataLimitPropagationValue() {
    forevervalidator::experimental::PhysicsSandboxStateView state;
    state.playMode = forevervalidator::PlayMode::Stunts;
    state.racePresentationTimeMs = 12500;
    return Check(
            foreverviewer::FormatEntryRaceTime(state, 90000u) ==
                    "1:17.50",
            "explicit stunts time limit was not used");
}

} // namespace

int main() {
    return TestModeFormatting() && TestFinishedRaceRetainsPlayerTime() &&
                    TestCountdownFormatting() &&
                    TestStartLightPublicationBoundary() &&
                    TestLocalRaceScreenCountdownCue() &&
                    TestMetadataLimitPropagationValue()
            ? 0 : 1;
}
