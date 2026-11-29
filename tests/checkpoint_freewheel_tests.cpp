#include "engine/game/game_ctn_block.h"
#include "engine/game/game_ctn_block_info.h"
#include "engine/game/trackmania_race.h"
#include "engine/scene/scene_vehicle_car.h"
#include "simulation/runtime/replay_simulation_runtime.h"
#include "simulation/runtime/replay_vehicle_simulation.h"

#include <iostream>

namespace {

bool Check(bool condition, const char *message) {
    if (!condition) {
        std::cerr << message << '\n';
    }
    return condition;
}

bool TestCurrentTransformCheckpointContactClearsFreewheel() {
    CTrackManiaRace race;
    CSceneVehicleCar vehicle;
    CMwNodRef<CGameCtnBlockInfo> currentTransformInfo =
            MakeMwNod<CGameCtnBlockInfo>();
    currentTransformInfo->SetRespawnUsesCurrentTransform(true);
    CGameCtnBlock currentTransformBlock;
    currentTransformBlock.SetBlockInfo(currentTransformInfo.Get());
    race.BindVehicle(&vehicle);
    race.SetCurrentTransformCheckpointFreewheelClearEnabled(true);

    vehicle.VehicleFreeWheelingSet(1);
    race.OnCheckpoint(nullptr, &currentTransformBlock);
    bool okay = Check(
            !vehicle.CaptureRuntimeClone()
                     .controls.forcedLowSpeedFriction,
            "current-transform checkpoint contact retained freewheel");
    okay &= Check(
            race.Progress().freewheelClearCount == 1u,
            "current-transform checkpoint contact was not counted");

    race.SetCurrentTransformCheckpointFreewheelClearEnabled(false);
    vehicle.VehicleFreeWheelingSet(1);
    race.OnCheckpoint(nullptr, &currentTransformBlock);
    okay &= Check(
            vehicle.CaptureRuntimeClone()
                    .controls.forcedLowSpeedFriction,
            "disabled Reference rule changed another backend");
    okay &= Check(
            race.Progress().freewheelClearCount == 1u,
            "disabled Reference rule changed the clear count");

    race.SetCurrentTransformCheckpointFreewheelClearEnabled(true);
    CMwNodRef<CGameCtnBlockInfo> ordinaryInfo =
            MakeMwNod<CGameCtnBlockInfo>();
    ordinaryInfo->SetRespawnUsesCurrentTransform(false);
    CGameCtnBlock ordinaryBlock;
    ordinaryBlock.SetBlockInfo(ordinaryInfo.Get());
    vehicle.VehicleFreeWheelingSet(1);
    race.OnCheckpoint(nullptr, &ordinaryBlock);
    okay &= Check(
            vehicle.CaptureRuntimeClone()
                    .controls.forcedLowSpeedFriction,
            "ordinary checkpoint contact cleared freewheel");
    okay &= Check(
            race.Progress().freewheelClearCount == 1u,
            "ordinary checkpoint contact changed the clear count");
    return okay;
}

bool TestCheckpointPreservesAcceptedRaceTime() {
    CTrackManiaRace race;
    CTrackManiaPlayerInfo playerInfo;
    race.PrepareCheckpoints();
    const bool accepted = race.InternalOnCheckpoint(
            12345u, 0u, 0u, 0u, &playerInfo, nullptr, nullptr, 0) != 0;
    return Check(accepted, "checkpoint timestamp fixture was rejected") &&
           Check(race.Progress().lastCheckpointTimeMs == 12345u,
                 "accepted checkpoint race time was not preserved") &&
           Check(race.Progress().checkpointCount == 0u &&
                         race.Progress().totalCheckpointEventCount == 1u,
                 "checkpoint-free lap line was counted as an ordinary checkpoint") &&
           Check(race.Progress().LastCheckpointTimeFromStart(2600u) == 9745u,
                 "checkpoint-free lap time was omitted from presentation") &&
           Check(race.Progress().LastCheckpointTimeFromStart(13000u) == 0u,
                 "checkpoint presentation prestart subtraction wrapped") &&
           Check(!ReplayRaceProgress{}.LastCheckpointTimeFromStart(2600u),
                 "an unvisited checkpoint produced a presentation time");
}

bool TestFinishTimeSurvivesLaterContacts() {
    for (const EChallengePlayMode mode :
         {EChallengePlayMode::Race, EChallengePlayMode::Shortcut}) {
        CTrackManiaRace race;
        ReplayVehicleSimulation vehicle(race);
        race.PrepareCheckpoints();
        auto initial = race.CaptureRuntimeClone();
        initial.replayPlayMode = mode;
        initial.preparedEventTimeMs = 12340u;
        initial.progress.lastPrepareTimeMs = 12340u;
        race.RestoreRuntimeClone(initial);
        if (!Check(!vehicle.FinishTimeMs(), "unfinished race has a finish time")) {
            return false;
        }
        race.OnFinishLine(nullptr, nullptr);
        const auto finished = race.CaptureRuntimeClone();
        auto later = finished;
        later.preparedEventTimeMs = 12360u;
        later.progress.lastPrepareTimeMs = 12360u;
        race.RestoreRuntimeClone(later);
        race.OnFinishLine(nullptr, nullptr);
        if (!Check(vehicle.FinishTimeMs() == 12340u,
                   "later finish contact changed the retained race time") ||
            !Check(race.Progress().lastPrepareTimeMs == 12360u,
                   "finish latch suppressed ordinary event preparation") ||
            !Check(race.Progress().finishCount == 1u,
                   "later finish contact completed the race twice")) {
            return false;
        }
        race.RestoreRuntimeClone(finished);
        if (!Check(vehicle.FinishTimeMs() == 12340u,
                   "runtime clone lost the retained finish time")) {
            return false;
        }
        race.ResetValidationSession();
        if (!Check(!vehicle.FinishTimeMs(), "race reset retained a finish time")) {
            return false;
        }
    }
    return true;
}

bool BackendClearsCurrentTransformCheckpointFreewheel(
        forevervalidator::SimulationBackend backend) {
    CMwNodRef<CGameCtnBlockInfo> info = MakeMwNod<CGameCtnBlockInfo>();
    info->SetRespawnUsesCurrentTransform(true);
    CGameCtnBlock block;
    block.SetBlockInfo(info.Get());

    CTrackManiaRace race;
    ReplaySimulationRuntime runtime(race, backend);
    CSceneVehicleCar vehicle;
    race.BindVehicle(&vehicle);
    vehicle.VehicleFreeWheelingSet(1);
    race.OnCheckpoint(nullptr, &block);
    return !vehicle.CaptureRuntimeClone()
                     .controls.forcedLowSpeedFriction;
}

bool TestParityBackendRouting() {
    bool okay = Check(
            BackendClearsCurrentTransformCheckpointFreewheel(
                    forevervalidator::SimulationBackend::Reference),
            "Reference backend did not enable the checkpoint rule");
    okay &= Check(
            BackendClearsCurrentTransformCheckpointFreewheel(
                    forevervalidator::SimulationBackend::OptimizedCpu),
            "Optimized CPU backend did not enable the checkpoint rule");
    okay &= Check(
            BackendClearsCurrentTransformCheckpointFreewheel(
                    forevervalidator::SimulationBackend::Cuda),
            "CUDA staging runtime did not enable the checkpoint rule");
    okay &= Check(
            !BackendClearsCurrentTransformCheckpointFreewheel(
                    forevervalidator::SimulationBackend::SpeculativeTicking),
            "unrelated speculative backend enabled the checkpoint rule");
    return okay;
}

}  // namespace

int main() {
    const bool contact = TestCurrentTransformCheckpointContactClearsFreewheel();
    const bool timestamp = TestCheckpointPreservesAcceptedRaceTime();
    const bool finishTimestamp = TestFinishTimeSurvivesLaterContacts();
    const bool routing = TestParityBackendRouting();
    return contact && timestamp && finishTimestamp && routing ? 0 : 1;
}
