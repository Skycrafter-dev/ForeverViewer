#ifndef FOREVERVALIDATOR_EXPERIMENTAL_PHYSICS_SANDBOX_H
#define FOREVERVALIDATOR_EXPERIMENTAL_PHYSICS_SANDBOX_H

// This API is experimental. It may change without compatibility guarantees.

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include <forevervalidator/experimental/physics_sandbox_types.h>
#include <forevervalidator/input_state.h>
#include <forevervalidator/validation.h>

namespace forevervalidator::experimental {

namespace static_scene_test {
struct PhysicsSandboxStaticSceneTestAccess;
}
namespace batch_poses {
struct PhysicsSandboxBatchPoses;
}
namespace cuda_test {
struct PhysicsSandboxCudaTestAccess;
}

class PhysicsSandboxCudaSearchSession;

struct PhysicsSandboxCudaModifierWindow {
    std::int64_t minimumTimeMs = 0;
    std::int64_t maximumTimeMs = 0;
    std::uint32_t seed = 0u;
};

struct PhysicsSandboxCudaRandomSteeringModifier {
    PhysicsSandboxCudaModifierWindow window{};
};

struct PhysicsSandboxCudaExistingEventModifier {
    PhysicsSandboxCudaModifierWindow window{};
    std::uint32_t minimumCount = 0u;
    std::uint32_t maximumCount = 0u;
    std::int64_t maximumTimeShiftMs = 0;
    bool absoluteSteering = false;
    AnalogInputState steeringDeltaMinimum = 0;
    AnalogInputState steeringDeltaMaximum = 0;
    AnalogInputState steeringAbsoluteMinimum = kAnalogInputMinimum;
    AnalogInputState steeringAbsoluteMaximum = kAnalogInputMaximum;
    bool toggleAccelerate = false;
    bool toggleBrake = false;
};

struct PhysicsSandboxCudaSmoothSteeringModifier {
    PhysicsSandboxCudaModifierWindow window{};
    std::uint32_t deformationCount = 0u;
    std::int64_t radiusMs = 0;
    AnalogInputState amplitudeMinimum = 0;
    AnalogInputState amplitudeMaximum = 0;
};

struct PhysicsSandboxCudaInsertionChannel {
    bool enabled = false;
    std::uint32_t minimumCount = 0u;
    std::uint32_t maximumCount = 0u;
    std::int64_t maximumHoldMs = 0;
};

struct PhysicsSandboxCudaInputInsertionModifier {
    PhysicsSandboxCudaModifierWindow window{};
    PhysicsSandboxCudaInsertionChannel steering{};
    PhysicsSandboxCudaInsertionChannel accelerate{};
    PhysicsSandboxCudaInsertionChannel brake{};
    bool steeringOffset = false;
    AnalogInputState steeringAbsoluteMinimum = kAnalogInputMinimum;
    AnalogInputState steeringAbsoluteMaximum = kAnalogInputMaximum;
    AnalogInputState steeringOffsetMinimum = 0;
    AnalogInputState steeringOffsetMaximum = 0;
};

struct PhysicsSandboxCudaDeletionChannel {
    bool enabled = false;
    std::uint32_t maximumCount = 0u;
};

struct PhysicsSandboxCudaInputDeletionModifier {
    PhysicsSandboxCudaModifierWindow window{};
    PhysicsSandboxCudaDeletionChannel steering{};
    PhysicsSandboxCudaDeletionChannel accelerate{};
    PhysicsSandboxCudaDeletionChannel brake{};
};

using PhysicsSandboxCudaModifier = std::variant<
        PhysicsSandboxCudaRandomSteeringModifier,
        PhysicsSandboxCudaExistingEventModifier,
        PhysicsSandboxCudaSmoothSteeringModifier,
        PhysicsSandboxCudaInputInsertionModifier,
        PhysicsSandboxCudaInputDeletionModifier>;

struct PhysicsSandboxCudaVector3 {
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;
};

struct PhysicsSandboxCudaVelocityEvaluator {
    bool projected = false;
    bool alignmentEnabled = false;
    PhysicsSandboxCudaVector3 direction{};
    double minimumAlignment = -1.0;
};

struct PhysicsSandboxCudaPointEvaluator {
    PhysicsSandboxCudaVector3 target{};
};

struct PhysicsSandboxCudaPoseEvaluator {
    PhysicsSandboxCudaVector3 targetPosition{};
    double targetRotationX = 0.0;
    double targetRotationY = 0.0;
    double targetRotationZ = 0.0;
    double targetRotationW = 1.0;
    double rotationWeight = 0.5;
};

struct PhysicsSandboxCudaVolumeEntryEvaluator {
    PhysicsSandboxCudaVector3 minimum{};
    PhysicsSandboxCudaVector3 maximum{};
};

struct PhysicsSandboxCudaStuntPointsEvaluator {};

struct PhysicsSandboxCudaFinishTimeEvaluator {};

using PhysicsSandboxCudaEvaluator = std::variant<
        PhysicsSandboxCudaVelocityEvaluator,
        PhysicsSandboxCudaPointEvaluator,
        PhysicsSandboxCudaPoseEvaluator,
        PhysicsSandboxCudaVolumeEntryEvaluator,
        PhysicsSandboxCudaStuntPointsEvaluator,
        PhysicsSandboxCudaFinishTimeEvaluator>;

struct PhysicsSandboxCudaSearchConfiguration {
    std::uint32_t maximumBatchSize = 1u;
    std::int64_t earliestMutationTimeMs = 0;
    std::int64_t evaluationStartTimeMs = 0;
    std::int64_t evaluationEndTimeMs = 0;
    std::vector<PhysicsSandboxCudaModifier> modifiers;
    PhysicsSandboxCudaEvaluator evaluator =
            PhysicsSandboxCudaFinishTimeEvaluator{};
    // Use the map-specific CUDA module, preparing it on demand if needed.
    bool useSessionSpecialization = false;
    // Retains the original materialization path for exact differential tests.
    bool useLegacyMutationPipelineForTesting = false;
};

// An opaque in-process runtime clone. States are not serializable and are not
// compatible across ForeverValidator builds.
class PhysicsSandboxState {
public:
    PhysicsSandboxState(const PhysicsSandboxState &);
    PhysicsSandboxState &operator=(const PhysicsSandboxState &);
    PhysicsSandboxState(PhysicsSandboxState &&) noexcept;
    PhysicsSandboxState &operator=(PhysicsSandboxState &&) noexcept;
    ~PhysicsSandboxState();

    const PhysicsSandboxStateView &View() const noexcept;

private:
    struct Impl;
    explicit PhysicsSandboxState(std::shared_ptr<const Impl> impl);
    std::shared_ptr<const Impl> impl_;
    friend class PhysicsSandbox;
    friend class PhysicsSandboxCudaSearchSession;
};

struct PhysicsSandboxCudaSearchMetrics {
    std::uint64_t residentDeviceBytes = 0u;
    std::uint64_t mutationDeviceBytes = 0u;
    std::uint64_t candidateInputDeviceBytes = 0u;
    std::uint64_t mutationScratchDeviceBytes = 0u;
    // Winner-selection storage only; independent of the evaluation window.
    std::uint64_t winnerSelectionDeviceBytes = 0u;
    std::uint64_t hostToDeviceBytes = 0u;
    std::uint64_t deviceToHostBytes = 0u;
    double kernelMilliseconds = 0.0;
    double scoreInitializationKernelMilliseconds = 0.0;
    double mutationKernelMilliseconds = 0.0;
    double simulationKernelMilliseconds = 0.0;
    double finishRefinementKernelMilliseconds = 0.0;
    double winnerKernelMilliseconds = 0.0;
    double winnerReductionKernelMilliseconds = 0.0;
    double winnerStateCaptureKernelMilliseconds = 0.0;
    double finalizationKernelMilliseconds = 0.0;
    std::uint32_t simulationThreadsPerBlock = 0u;
    std::uint32_t simulationRegistersPerThread = 0u;
    std::uint64_t simulationLocalBytesPerThread = 0u;
    std::uint32_t simulationActiveBlocksPerMultiprocessor = 0u;
    double simulationTheoreticalOccupancy = 0.0;
};

struct PhysicsSandboxCudaSearchBatch {
    std::uint64_t firstCandidateId = 0u;
    std::uint32_t candidateCount = 0u;
    std::uint32_t evaluatedCandidateCount = 0u;
    std::uint64_t evaluatorCalls = 0u;
    std::uint64_t totalMutationCount = 0u;
    // Candidate-level incumbent improvements in logical candidate order.
    std::uint64_t mutationImprovementCount = 0u;
    bool cancelled = false;
    bool bestChanged = false;
    bool bestIsMutation = false;
    std::optional<std::uint64_t> bestCandidateId;
    std::size_t bestMutationCount = 0u;
    std::uint32_t bestEvaluationTick = 0u;
    double bestScore = 0.0;
    double bestTimeMs = 0.0;
    double bestDetail0 = 0.0;
    double bestDetail1 = 0.0;
    PhysicsSandboxStateView bestState{};
    std::vector<PhysicsSandboxInputEvent> bestInputs;
    std::optional<PhysicsSandboxState> bestSnapshot;
    PhysicsSandboxCudaSearchMetrics metrics{};
};

class PhysicsSandbox {
public:
    PhysicsSandbox(PhysicsSandbox &&) noexcept;
    PhysicsSandbox &operator=(PhysicsSandbox &&) noexcept;
    ~PhysicsSandbox();
    PhysicsSandbox(const PhysicsSandbox &) = delete;
    PhysicsSandbox &operator=(const PhysicsSandbox &) = delete;

    SimulationBackend Backend() const noexcept;
    PhysicsSandboxResult<PhysicsSandboxStateView> LoadReplay(
            ByteView replayBytes,
            const ReplayIdentity &identity) noexcept;
    // Loads either a replay or a standalone Challenge.Gbx as a scenario.
    // Standalone challenges are valid only with the canonical timeline mode.
    PhysicsSandboxResult<PhysicsSandboxStateView> LoadScenario(
            ByteView scenarioBytes,
            const ReplayIdentity &identity) noexcept;
    // Builds a presentation-only scene from caller-authored blocks. The view
    // holds the vehicle at rest at the origin; callers pose it themselves.
    // ReadRenderScene succeeds afterwards; simulation calls do not.
    PhysicsSandboxResult<PhysicsSandboxStateView> LoadAuthoredScene(
            const PhysicsSandboxAuthoredScene &scene) noexcept;
    PhysicsSandboxResult<std::string> ReadMapName()
            const noexcept;
    PhysicsSandboxResult<std::vector<PhysicsSandboxInputEvent>> ReadInputs()
            const noexcept;
    PhysicsSandboxResult<std::size_t> ReplaceInputs(
            std::vector<PhysicsSandboxInputEvent> events) noexcept;
    PhysicsSandboxResult<std::size_t> ReplaceInputWindow(
            std::int64_t minimumTimeMs,
            std::int64_t maximumTimeMs,
            std::vector<PhysicsSandboxInputEvent> events) noexcept;
    PhysicsSandboxResult<PhysicsSandboxStateView> SetSimulationHorizonMs(
            std::uint32_t simulationHorizonMs) noexcept;
    PhysicsSandboxResult<PhysicsSandboxStateView> AdvanceTicks(
            std::uint32_t count) noexcept;
    // Continue an unfinished local race after its control plan is exhausted.
    // Held inputs persist, but one-shot transitions and validation observations
    // do not repeat. AdvanceTicks retains its ordinary bounded semantics.
    PhysicsSandboxResult<PhysicsSandboxStateView> AdvanceHeldInputTicks(
            std::uint32_t count) noexcept;
    // Continue a finished local race with native automatic braking, including
    // beyond the recorded input duration. Ordinary replay advancement remains
    // bounded by its control plan and does not opt into this presentation tail.
    PhysicsSandboxResult<PhysicsSandboxStateView> AdvanceFinishedTicks(
            std::uint32_t count) noexcept;
    PhysicsSandboxResult<PhysicsSandboxState> CaptureState() const noexcept;
    // Evaluate the loaded vehicle with neutral controls while preserving the
    // replay cursor and inputs. Used by presentation code to settle the local
    // race vehicle before the countdown becomes visible.
    PhysicsSandboxResult<PhysicsSandboxStateView> EvaluateUncontrolledState(
            std::uint32_t durationMs) noexcept;
    PhysicsSandboxResult<PhysicsSandboxStateView> RestoreState(
            const PhysicsSandboxState &state) noexcept;
    PhysicsSandboxResult<PhysicsSandboxStateView> ReadState() const noexcept;
    PhysicsSandboxResult<PhysicsSandboxRenderSceneHandle> ReadRenderScene()
            const noexcept;
    // Hands the loaded render scene over: the sandbox keeps no reference,
    // so a caller holding the only handle may adjust it in place instead of
    // copying it. ReadRenderScene fails until the next load.
    PhysicsSandboxResult<PhysicsSandboxRenderSceneHandle> TakeRenderScene()
            noexcept;
    // Drops what loads keep for the next one (the installed packs, their
    // asset indexes and decoded materials, the vehicles' sources): a loaded
    // race needs none of it. The next load reads them again.
    void ReleaseLoadCaches() noexcept;
    PhysicsSandboxResult<PhysicsSandboxSceneView> ReadScene() const noexcept;
    // Read-only native static-group segment query, including primitive
    // collision surfaces and one-sided meshes. No hit without a loaded race.
    std::optional<float> IntersectStaticSegment(
            const Vector3 &start, const Vector3 &end) const noexcept;
    // VisualUpdateAsync water query: row-major rotation, then translation.
    // Uses the loaded vehicle's bounds, tuning and native static collision zone.
    PhysicsSandboxWaterSplashState EvaluateContinuousWaterSplash(
            const std::array<float, 12> &frame,
            const Vector3 &linearSpeed) const noexcept;

private:
    struct Impl;
    PhysicsSandboxResult<PhysicsSandboxStateView> LoadScenarioFile(
            ByteView scenarioBytes,
            const ReplayIdentity &identity,
            bool acceptStandaloneChallenge) noexcept;
    explicit PhysicsSandbox(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
    friend PhysicsSandboxResult<PhysicsSandbox> CreatePhysicsSandbox(
            AssetSource source,
            const PhysicsSandboxOptions &options) noexcept;
    friend PhysicsSandboxResult<PhysicsSandbox> ClonePhysicsSandbox(
            const PhysicsSandbox &source) noexcept;
    friend std::vector<PhysicsSandboxResult<PhysicsSandboxStateView>>
            AdvancePhysicsSandboxes(
                    const std::vector<PhysicsSandbox *> &sandboxes,
                    std::uint32_t count) noexcept;
    friend struct static_scene_test::PhysicsSandboxStaticSceneTestAccess;
    friend struct cuda_test::PhysicsSandboxCudaTestAccess;
    friend struct batch_poses::PhysicsSandboxBatchPoses;
    friend class PhysicsSandboxCudaSearchSession;
    friend PhysicsSandboxResult<PhysicsSandboxCudaSearchSession>
            CreatePhysicsSandboxCudaSearchSession(
                    PhysicsSandbox &sandbox,
                    const PhysicsSandboxCudaSearchConfiguration
                            &configuration) noexcept;
};

class PhysicsSandboxCudaSearchSession {
public:
    PhysicsSandboxCudaSearchSession(
            PhysicsSandboxCudaSearchSession &&) noexcept;
    PhysicsSandboxCudaSearchSession &operator=(
            PhysicsSandboxCudaSearchSession &&) noexcept;
    ~PhysicsSandboxCudaSearchSession();
    PhysicsSandboxCudaSearchSession(
            const PhysicsSandboxCudaSearchSession &) = delete;
    PhysicsSandboxCudaSearchSession &operator=(
            const PhysicsSandboxCudaSearchSession &) = delete;

    PhysicsSandboxResult<PhysicsSandboxCudaSearchBatch> EvaluateBaseline()
            noexcept;
    PhysicsSandboxResult<PhysicsSandboxCudaSearchBatch> EvaluateBaseline(
            const std::function<bool()> &cancellationRequested) noexcept;
    PhysicsSandboxResult<PhysicsSandboxCudaSearchBatch> RunBatch(
            std::uint64_t firstCandidateId,
            std::uint32_t candidateCount,
            bool cancellationRequested = false) noexcept;
    PhysicsSandboxResult<PhysicsSandboxCudaSearchBatch> RunBatch(
            std::uint64_t firstCandidateId,
            std::uint32_t candidateCount,
            const std::function<bool()> &cancellationRequested) noexcept;
    PhysicsSandboxResult<std::uint32_t> ReserveBatchCapacity(
            std::uint32_t candidateCount) noexcept;

private:
    struct Impl;
    explicit PhysicsSandboxCudaSearchSession(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
    friend PhysicsSandboxResult<PhysicsSandboxCudaSearchSession>
            CreatePhysicsSandboxCudaSearchSession(
                    PhysicsSandbox &sandbox,
                    const PhysicsSandboxCudaSearchConfiguration
                            &configuration) noexcept;
};

PhysicsSandboxResult<PhysicsSandbox> CreatePhysicsSandbox(
        AssetSource source,
        const PhysicsSandboxOptions &options = {}) noexcept;

PhysicsSandboxResult<PhysicsSandbox> ClonePhysicsSandbox(
        const PhysicsSandbox &source) noexcept;

PhysicsSandboxResult<PhysicsSandboxCudaSearchSession>
CreatePhysicsSandboxCudaSearchSession(
        PhysicsSandbox &sandbox,
        const PhysicsSandboxCudaSearchConfiguration &configuration) noexcept;

std::vector<PhysicsSandboxResult<PhysicsSandboxStateView>>
AdvancePhysicsSandboxes(
        const std::vector<PhysicsSandbox *> &sandboxes,
        std::uint32_t count) noexcept;

}  // namespace forevervalidator::experimental

#endif
