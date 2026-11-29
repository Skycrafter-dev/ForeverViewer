#include "format/replay/replay_input_timeline.h"
#include "simulation/control/replay_control_plan.h"

#include <cstdint>
#include <cmath>
#include <iostream>
#include <vector>

namespace {

bool Check(bool condition, const char *message) {
    if (!condition) {
        std::cerr << message << '\n';
    }
    return condition;
}

bool TestFinishedRaceBraking() {
    for (float speed : {-100.0f, std::nextafter(-1.0f, -2.0f), -1.0f,
                        -0.0f, 0.0f, 1.0f, std::nextafter(1.0f, 2.0f),
                        100.0f}) {
        const auto controls = FinishedRaceControls(speed);
        if (!Check(controls.lowSpeedGateA == (speed < -1.0f ? 1.0f : 0.0f) &&
                   controls.lowSpeedGateB == (speed > 1.0f ? 1.0f : 0.0f) &&
                   controls.steering == 0.0f,
                   "finished race inputs do not match the native stop gate")) {
            return false;
        }
    }
    return true;
}

bool TestHeldInputsDoNotRepeatEvents() {
    ReplayControlTick previous;
    previous.periodMs = 10u;
    previous.timeMs = 27220u;
    previous.observe = true;
    previous.comparisonTarget = GmVec3{1.0f, 2.0f, 3.0f};
    previous.controls = {1.0f, 0.0f, -0.375f};
    previous.actions.establishRaceSpawn = true;
    previous.actions.resetAtRaceStart = true;
    previous.actions.finishRace = true;
    previous.actions.respawnAtCheckpointCount = 2u;
    previous.actions.enableRaceSimulation = true;
    previous.actions.enableStuntsSimulation = true;
    previous.actions.stuntsTimeLimitMs = 60000u;
    previous.stuntsInput.lastChangeTimeMs[0] = 27000u;
    for (unsigned index = 0u; index < 150u; ++index) {
        const auto tick = HeldReplayControlTick(previous, previous.timeMs + 10u);
        if (!Check(tick.timeMs == 27230u + index * 10u && tick.periodMs == 10u &&
                   tick.controls.lowSpeedGateA == 1.0f &&
                   tick.controls.lowSpeedGateB == 0.0f &&
                   tick.controls.steering == -0.375f &&
                   tick.actions.enableRaceSimulation && tick.actions.enableStuntsSimulation &&
                   tick.actions.stuntsTimeLimitMs == 60000u &&
                   tick.stuntsInput.lastChangeTimeMs[0] == 27000u,
                   "held-input continuation lost persistent state") ||
            !Check(!tick.observe && !tick.comparisonTarget &&
                   !tick.actions.establishRaceSpawn && !tick.actions.resetAtRaceStart &&
                   !tick.actions.finishRace && tick.actions.respawnAtCheckpointCount == 0u,
                   "held-input continuation replayed a one-shot event")) {
            return false;
        }
        previous = tick;
    }
    return true;
}

bool TestRaceValidationAppendsUnobservedTick() {
    ReplayInputMetadata metadata;
    metadata.durationMs = 20u;
    const ReplayInputActionValue press = ReplayInputActionValue::Switch(
            ReplayInputSwitchState::Pressed);
    std::vector<ReplayInputEvent> events = {
            {10u, ReplayInputActionKind::Respawn, press},
            {20u, ReplayInputActionKind::Accelerate, press},
            {20u, ReplayInputActionKind::RaceRunning, press},
            {20u, ReplayInputActionKind::FinishLine, press},
            {20u, ReplayInputActionKind::Respawn, press},
    };
    ReplayInputTimeline timeline;
    if (!Check(
                ReplayInputTimeline::Create(
                        metadata,
                        {ReplayInputActionKind::Accelerate,
                         ReplayInputActionKind::RaceRunning,
                         ReplayInputActionKind::FinishLine,
                         ReplayInputActionKind::Respawn},
                        std::move(events),
                        &timeline) ==
                        ReplayInputTimelineCreateResult::Success,
                "could not create test input timeline")) {
        return false;
    }

    ReplayControlPlanRequest request(timeline);
    request.controlTickMs = 10u;
    request.validationDurationMs = 20;
    request.validationPrestartMs = 10u;
    request.enableRaceSimulationAfterMs = 30;
    request.establishRaceSpawnAtMs = 30;

    ReplayControlPlan ordinary;
    bool okay = Check(
            BuildReplayControlPlan(request, &ordinary) ==
                    ReplayControlPlanBuildResult::Success,
            "could not build ordinary control plan");
    if (!okay || ordinary.ticks.empty()) {
        return false;
    }
    okay &= Check(
            ordinary.ticks.back().timeMs == 30u &&
                    ordinary.ticks.back().observe,
            "default control plan did not end at its observed horizon");

    request.appendUnobservedTrailingTick = true;
    ReplayControlPlan extended;
    okay &= Check(
            BuildReplayControlPlan(request, &extended) ==
                    ReplayControlPlanBuildResult::Success,
            "could not build trailing-tick control plan");
    if (!okay || extended.ticks.size() != ordinary.ticks.size() + 1u) {
        return false;
    }
    const ReplayControlTick &observation =
            extended.ticks[extended.ticks.size() - 2u];
    const ReplayControlTick &trailing = extended.ticks.back();
    okay &= Check(
            observation.timeMs == 30u && observation.observe &&
                    observation.actions.establishRaceSpawn &&
                    observation.actions.resetAtRaceStart &&
                    observation.actions.finishRace &&
                    observation.actions.respawnAtCheckpointCount == 1u,
            "recorded horizon tick lost its observations or transitions");
    okay &= Check(
            trailing.timeMs == 40u && !trailing.observe &&
                    !trailing.comparisonTarget.has_value(),
            "trailing physics tick was not appended without observation");
    okay &= Check(
            !trailing.actions.establishRaceSpawn &&
                    !trailing.actions.resetAtRaceStart &&
                    !trailing.actions.finishRace &&
                    trailing.actions.respawnAtCheckpointCount == 0u,
            "trailing physics tick repeated one-shot transitions");
    okay &= Check(
            trailing.actions.enableRaceSimulation &&
                    trailing.controls.lowSpeedGateA == 1.0f,
            "trailing physics tick did not preserve persistent final input");
    okay &= Check(
            extended.comparisonTargetCount ==
                    ordinary.comparisonTargetCount,
            "trailing physics tick changed the comparison target count");
    return okay;
}

}  // namespace

bool TestSparsePlans() {
    ReplayInputMetadata metadata;
    metadata.durationMs = 2400000u;
    const auto press = ReplayInputActionValue::Switch(ReplayInputSwitchState::Pressed);
    const auto release = ReplayInputActionValue::Switch(ReplayInputSwitchState::Released);
    ReplayInputTimeline timeline;
    if (!Check(ReplayInputTimeline::Create(metadata,
            {ReplayInputActionKind::RaceRunning, ReplayInputActionKind::Accelerate,
             ReplayInputActionKind::Steer, ReplayInputActionKind::Respawn,
             ReplayInputActionKind::FinishLine},
            {{100000u, ReplayInputActionKind::RaceRunning, press},
             {100020u, ReplayInputActionKind::Accelerate, press},
             {100051u, ReplayInputActionKind::Respawn, press},
             {100052u, ReplayInputActionKind::Respawn, release},
             {103500u, ReplayInputActionKind::Steer, ReplayInputActionValue::Analog(37047)},
             {106001u, ReplayInputActionKind::FinishLine, press}}, &timeline) ==
            ReplayInputTimelineCreateResult::Success, "sparse fixture failed")) return false;
    std::size_t minuteSize = 0u;
    for (int duration : {60000, 2400000}) {
        ReplayControlPlanRequest request(timeline);
        request.controlTickMs = 10u;
        request.validationDurationMs = duration;
        request.validationPrestartMs = 2600u;
        request.inputTimeBaseMs = 100000u;
        request.enableRaceSimulationAfterMs = 2603;
        request.establishRaceSpawnAtMs = 0;
        request.baseActions.enableStuntsSimulation = true;
        request.baseActions.stuntsTimeLimitMs = 60000u;
        request.appendUnobservedTrailingTick = true;
        ReplayControlPlan dense, sparse;
        if (!Check(BuildReplayControlPlan(request, &dense) == ReplayControlPlanBuildResult::Success,
                   "dense fixture failed")) return false;
        request.sparse = true;
        if (!Check(BuildReplayControlPlan(request, &sparse) == ReplayControlPlanBuildResult::Success,
                   "sparse build failed") || !Check(dense.Size() == sparse.Size(), "sparse size differs")) return false;
        for (std::size_t i = 0u; i < dense.Size(); ++i) {
            const auto a = dense.Tick(i), b = sparse.Tick(i);
            bool same = true;
#define EQUAL(field) same = same && a.field == b.field
            EQUAL(periodMs); EQUAL(timeMs); EQUAL(observe);
            EQUAL(actions.establishRaceSpawn); EQUAL(actions.suppressVehicleForceCallbacks);
            EQUAL(actions.enableRaceSimulation); EQUAL(actions.resetAtRaceStart);
            EQUAL(actions.enableStuntsSimulation); EQUAL(actions.finishRace);
            EQUAL(actions.stuntsTimeLimitMs); EQUAL(actions.respawnAtCheckpointCount);
            EQUAL(controls.lowSpeedGateA); EQUAL(controls.lowSpeedGateB); EQUAL(controls.steering);
            EQUAL(stuntsInput.lastChangeTimeMs);
#undef EQUAL
            same = same && !a.comparisonTarget && !b.comparisonTarget;
            if (!Check(same, "sparse tick differs from dense tick")) {
                std::cerr << "tick=" << i << '\n'; return false;
            }
        }
        if (duration == 60000) minuteSize = sparse.ticks.size();
        else if (!Check(sparse.ticks.size() == minuteSize, "sparse storage grew with duration")) return false;
    }
    return true;
}

int main() {
    return TestSparsePlans() && TestRaceValidationAppendsUnobservedTick() &&
                   TestFinishedRaceBraking() &&
                   TestHeldInputsDoNotRepeatEvents() ? 0 : 1;
}
