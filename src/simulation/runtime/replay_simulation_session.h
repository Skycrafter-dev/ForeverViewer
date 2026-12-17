#ifndef TMNF_REPLAY_SIMULATION_SESSION_H
#define TMNF_REPLAY_SIMULATION_SESSION_H

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <forevervalidator/experimental/physics_sandbox_types.h>
#include "engine/game/game_ctn_types.h"
#include "engine/game/replay_vehicle_solid_definition.h"
#include "engine/game/replay_vehicle_source_definition.h"
#include "scene/replay_challenge_construction.h"
#include "simulation/control/replay_control_timeline.h"
#include "simulation/runtime/replay_simulation_definition.h"
#include "simulation/runtime/replay_simulation_result.h"
#include "simulation/runtime/replay_simulation_runtime.h"
#include "simulation/runtime/replay_trajectory_observation.h"
#include "simulation/runtime/replay_dyna_frame_state.h"
#include "simulation/backends/cuda/cuda_scene_storage.h"
#include "simulation/backends/cuda/cuda_static_configuration_storage.h"
#include "simulation/backends/cuda/cuda_timeline_executor.h"
#include "simulation/backends/cuda/cuda_search_executor.h"
#include "engine/scene/static_scene_model.h"
#include "engine/game/trackmania_race.h"
#include "scene/map_scene_preload.h"
#include "scene/static_render_scene.h"
struct ReplaySimulationTimelineResult {
    ReplaySimulationRunResult result =
            ReplaySimulationRunResult::InvalidControlTimeline;
    std::vector<ReplayTrajectoryObservation> observations;
    bool raceCompleted = false;
    std::optional<std::uint32_t> finishTimeMs;
    std::optional<forevervalidator::FinishTimeEstimate> finishTime;
    std::optional<std::uint32_t> stuntsScore;
    std::uint32_t executedRespawnCount = 0u;
};

struct ReplaySimulationStateView {
    ReplayDynaFrameState frame{};
    ReplayVehicleControlState controls{};
    ReplayRaceProgress race{};
    std::optional<std::uint32_t> finishTimeMs;
    std::optional<forevervalidator::FinishTimeEstimate> finishTime;
    std::optional<std::uint32_t> stuntsScore;
    // The race's latest figure message.
    std::optional<ReplayStuntEvent> lastStuntEvent;
    std::uint32_t respawnCount = 0u;
    GmVec3 raceHudLinearSpeed{};
    float signedSpeed = 0.0f;
    float sideSpeed = 0.0f;
    bool wheelSpeedOverrideActive = false;
    float turbo = 0.0f;
    float turboProgressRatio = 0.0f;
    float dirtIntensity = 0.0f;
    float cameraFlightTransition = 0.0f;
    float pilotHeadRotateX = 0.0f;
    float pilotHeadRotateZ = 0.0f;
    bool burning = false;
    bool gearChanged = false;
    std::uint32_t waterSplashEventCounter = 1u;
    GmVec3 waterSplashLocalSpeed{};
    GmVec3 visualLocalLinearSpeed{};
    GmVec3 waterSplashEventPosition{};
    bool waterSplashEventPositionValid = false;
    float waterSplashVisualIntensity = 0.0f;
    bool continuousWaterSplashActive = false;
    GmVec3 continuousWaterSplashPosition{};
    std::array<bool, 4> wheelContact{{true, true, true, true}};
    std::array<bool, 4> wheelHasSurface{{true, true, true, true}};
    bool lateralContact = false;
    CSceneVehicleCar::SConditionState condition{};
    std::array<ReplayWheelVisualState, 4> wheelVisuals{};
    std::array<float, 4> wheelCorpusOffsetY{};
    GmVec3 cameraSupportUp{0.0f, 1.0f, 0.0f};
};

struct ReplayCudaVehiclePrefixDifferential {
    bool success = false;
    std::size_t checkedBytes = 0u;
    std::size_t firstMismatchByte = SIZE_MAX;
    std::uint8_t cpuByte = 0u;
    std::uint8_t gpuByte = 0u;
    std::string diagnostic;
};

struct ReplaySimulationInstanceClone {
    CTrackManiaRace::RuntimeClone race;
    ReplaySimulationRuntime::RuntimeClone runtime;
    std::uint32_t incrementalRespawnCount = 0u;
    std::uint32_t randomState = 1u;
};

std::uint64_t ReplaySimulationInstanceSemanticHash(
        const ReplaySimulationInstanceClone &clone);

class ReplaySimulationSession : public MapSceneSink {
public:
    // `readGameData` reads the loose GameData files render scenes use;
    // empty: none.
    explicit ReplaySimulationSession(
            forevervalidator::SimulationBackend backend,
            GameDataReader readGameData = {});
    ~ReplaySimulationSession() override;

    ReplaySimulationSession(const ReplaySimulationSession &) = delete;
    ReplaySimulationSession &operator=(const ReplaySimulationSession &) = delete;

    std::unique_ptr<ReplaySimulationSession> ClonePrepared() const;

    void Reset();
    void ConfigureMaterialMood(bool isNight) override;
    bool PreloadChallenge(CGameCtnChallengeConstruction &construction) override;
    bool InstallStaticScene(StaticSceneModelCollection models) override;
    bool InstallUndergroundProbe(
            forevervalidator::experimental::PhysicsSandboxUndergroundProbe probe) override;
    bool InstallCloudVisuals(
            const std::vector<StaticSolidPrototype> &prototypes) override;
    bool InstallVehicleVisual(
            const ReplayVehicleSolidDefinition &definition,
            const ReplayVehicleSourceDefinition &source) override;
    void ActivateStaticScene();
    void ConfigureReplayRace(EChallengePlayMode playMode,
                             bool isLapRace,
                             std::uint32_t lapCount,
                             bool retainStuntEvents = true,
                             bool detectStuntFigures = false);

    ReplaySimulationTimelineResult SimulateTimeline(
            const ReplaySimulationDefinition &simulationDefinition,
            const std::vector<ReplayControlTick> &controlTicks,
            std::uint32_t validationSeed);
    ReplaySimulationRunResult StartIncremental(
            const ReplaySimulationDefinition &simulationDefinition,
            const ReplayControlTick &firstTick,
            std::uint32_t validationSeed);
    ReplaySimulationTimelineResult AdvanceIncremental(
            const std::vector<ReplayControlTick> &controlTicks,
            std::size_t begin,
            std::size_t count);
    std::optional<ReplaySimulationStateView> CurrentState() const;
    std::optional<float> IntersectStaticSegment(
            const GmVec3 &start, const GmVec3 &delta) const;
    ReplayWaterSplashState EvaluateContinuousWaterSplash(
            const GmIso4 &location, const GmVec3 &linearSpeed) const;
    std::optional<OptimizedCpuStaticSceneFingerprint>
            CaptureOptimizedCpuStaticSceneFingerprintForTesting(
                    void) const noexcept;
    std::optional<
            forevervalidator::simulation::CudaSceneTransferMetrics>
            CudaSceneTransferMetricsForTesting(void) const;
    std::optional<forevervalidator::simulation::
                          CudaStaticConfigurationTransferMetrics>
            CudaStaticConfigurationTransferMetricsForTesting(void) const;
    const std::string &CudaInitializationDiagnostic() const noexcept;
    std::optional<forevervalidator::simulation::
                          CudaTimelineExecutionMetrics>
            CudaTimelineMetricsForTesting(void) const;
    // One timeline per candidate from the current state (crowds of runs).
    forevervalidator::simulation::CudaTimelineBatchResult
            ExecuteCudaTimelines(
                    const std::vector<std::vector<ReplayControlTick>> &ticks,
                    std::uint64_t initialControlCursor);
    forevervalidator::simulation::CudaTimelineBatchResult
            ExecuteCudaCandidateBatchForTesting(
                    const std::vector<ReplayControlTick> &ticks,
                    std::uint32_t candidateCount,
                    bool mutateControls,
                    std::uint64_t initialControlCursor,
                    bool cancellationRequested = false);
    ReplayCudaVehiclePrefixDifferential
            RunCudaCandidateBatchDifferentialForTesting(
                    const std::vector<ReplayControlTick> &ticks,
                    std::uint32_t candidateCount,
                    bool mutateControls,
                    std::uint64_t initialControlCursor);
    ReplayCudaVehiclePrefixDifferential
            RunCudaVehiclePrefixDifferentialForTesting(float dt);
    ReplayCudaVehiclePrefixDifferential
            RunCudaVehicleForceDifferentialForTesting(float dt);
    ReplayCudaVehiclePrefixDifferential
            RunCudaCollisionDifferentialForTesting(void);
    ReplayCudaVehiclePrefixDifferential
            RunCudaPhysicsStepDifferentialForTesting(void);
    ReplayCudaVehiclePrefixDifferential
            RunCudaCollisionSubstepDifferentialForTesting(float dt);
    ReplayCudaVehiclePrefixDifferential
            RunCudaPreCollisionDifferentialForTesting(float dt);
    ReplayCudaVehiclePrefixDifferential
            RunCudaTimelineTickDifferentialForTesting(
                    const ReplayControlTick &tick);
    bool StageCudaTimelinePrefixForTesting(
            const ReplayControlTick &tick);
    bool StageCollisionSubstepForTesting(float dt);
    bool StageCudaPreCollisionForTesting(float dt = 0.0f);
    const std::vector<ReplayStaticCollisionTriangle> &
            StaticCollisionTriangles() const noexcept;
    const std::vector<ReplayCheckpointTrigger> &
            CheckpointTriggers() const noexcept;
    forevervalidator::experimental::PhysicsSandboxRenderSceneHandle
            StaticRenderScene() const noexcept;
    // Drops the session's reference, so that a caller holding the last
    // handle may take the scene over instead of copying it.
    void ReleaseStaticRenderScene() noexcept;
    std::optional<std::uint32_t> ApplyReplayStuntTimePenalty(
            std::uint32_t overtimeMs);
    std::shared_ptr<const ReplaySimulationInstanceClone>
            CaptureRuntimeClone() const;
    bool PrepareCudaSearchSpecialization(std::string *diagnostic);
    std::shared_ptr<const forevervalidator::simulation::cuda::specialization::
                            SessionModule>
            CudaSearchSpecialization() const noexcept;
    const std::string &CudaSearchSpecializationDiagnostic() const noexcept;
    std::unique_ptr<forevervalidator::simulation::CudaSearchExecutor>
            CreateCudaSearchExecutor(
                    forevervalidator::simulation::
                            CudaSearchExecutorConfiguration configuration,
                    std::uint64_t initialControlCursor,
                    std::string *diagnostic) const;
    bool PrepareRuntimeCloneRestore(
            const ReplaySimulationInstanceClone &clone);
    void RestoreRuntimeClone(ReplaySimulationInstanceClone clone) noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};

#endif
