#include "app/viewer/hud_split.h"
#include "format/replay/replay_ghost_checkpoints.h"

#include <iostream>
#include <string_view>

bool TestComparison() {
    using namespace foreverviewer;
    const std::optional<RaceHudComparison> comparison =
            RaceHudComparison{24620u, {9800u, 17430u, 24620u}};
    if (RaceHudCheckpointDelta(9800u, std::nullopt, 1u) ||
        RaceHudCheckpointDelta(9800u, comparison, 0u) ||
        RaceHudCheckpointDelta(9799u, comparison, 1u) ||
        RaceHudCheckpointDelta(9800u, comparison, 1u) != 0 ||
        RaceHudCheckpointDelta(17540u, comparison, 2u) != 110 ||
        RaceHudCheckpointDelta(17300u, comparison, 2u) != -130 ||
        RaceHudCheckpointDelta(24700u, comparison, 3u) != 80 ||
        RaceHudCheckpointDelta(24700u, comparison, 4u) != 80 ||
        std::string_view(RaceHudCheckpointDeltaColor(0)) != "$00d" ||
        std::string_view(RaceHudCheckpointDeltaColor(-130)) != "$00d" ||
        std::string_view(RaceHudCheckpointDeltaColor(110)) != "$d00") {
        std::cerr << "checkpoint comparison rules diverged from native\n";
        return false;
    }
    return true;
}

bool TestCheckpointArchive() {
    std::vector<std::uint8_t> payload;
    const auto append = [&payload](std::uint32_t value) {
        for (unsigned shift = 0; shift < 32; shift += 8)
            payload.push_back(static_cast<std::uint8_t>(value >> shift));
    };
    append(3u);
    for (const std::uint32_t time : {24620u, 9800u, 17430u}) {
        append(time);
        append(0x3f800000u);
    }
    std::vector<std::uint32_t> times;
    if (!DecodeReplayGhostCheckpointTimes(payload.data(), payload.size(), &times) ||
        times != std::vector<std::uint32_t>{9800u, 17430u, 24620u}) {
        std::cerr << "native checkpoint time/score pairs were not decoded and sorted\n";
        return false;
    }
    const auto original = times;
    if (DecodeReplayGhostCheckpointTimes(payload.data(), payload.size() - 1u, &times) ||
        times != original || DecodeReplayGhostCheckpointTimes(nullptr, 4u, &times)) {
        std::cerr << "malformed checkpoint payload mutated the decoded reference\n";
        return false;
    }
    payload.assign(4u, 0u);
    return DecodeReplayGhostCheckpointTimes(payload.data(), payload.size(), &times) &&
            times.empty();
}

bool TestLapCheckpointPresentation() {
    foreverviewer::RaceHudSplitState split;
    if (split.ObserveCheckpoint(0u, std::nullopt, 0u) ||
        !split.ObserveCheckpoint(1u, 15980u, 15990u) ||
        split.timeMs != 15980u || split.observedAtMs != 15990u ||
        split.ObserveCheckpoint(1u, 15980u, 16000u) ||
        split.observedAtMs != 15990u ||
        !split.ObserveCheckpoint(2u, 20170u, 20180u) ||
        !split.ObserveCheckpoint(3u, 24620u, 24640u) ||
        split.timeMs != 24620u || split.observedAtMs != 24640u || split.isFinish) {
        std::cerr << "lap line did not publish an ordinary timed checkpoint split\n";
        return false;
    }
    split.ClearOnPlayerReset();
    if (split.ObserveCheckpoint(3u, 24620u, 26000u) || split.timeMs ||
        !split.ObserveCheckpoint(4u, 31000u, 31010u) || split.timeMs != 31000u) {
        std::cerr << "respawn replayed a lap split or suppressed the next checkpoint\n";
        return false;
    }
    split.isFinish = true;
    if (split.ObserveCheckpoint(4u, 31000u, 31020u) || !split.isFinish) {
        std::cerr << "repeated presentation cleared the finish split\n";
        return false;
    }
    split = {};
    if (!split.ObserveCheckpoint(1u, 12340u, 12360u) ||
        split.timeMs != 12340u || split.isFinish) {
        std::cerr << "first lap on a checkpoint-free course was not published\n";
        return false;
    }
    return true;
}

int main() {
    foreverviewer::RaceHudSplitState split;
    split.timeMs = 12340u;
    split.deltaMs = -130;
    split.observedAtMs = 5000u;
    split.isFinish = true;
    split.ClearOnPlayerReset();
    if (split.timeMs.has_value() || split.deltaMs.has_value() || split.observedAtMs != 0u ||
        split.isFinish) {
        std::cerr << "player reset did not clear checkpoint split state\n";
        return 1;
    }
    return TestComparison() && TestCheckpointArchive() &&
            TestLapCheckpointPresentation() ? 0 : 1;
}
