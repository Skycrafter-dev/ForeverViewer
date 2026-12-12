#pragma once

#include <cstdint>
#include <optional>

namespace foreverviewer {

// Legacy boundary-only capture fallbacks, not a native clock oracle. PC3
// records contain distinct manager clocks such as 4940, 4949, 4950 within
// repeated UI race-time observations. Those substep clocks/source windows
// must be transported explicitly before certifying capture birth parity.
inline constexpr std::uint32_t NativeVehicleParticleEnginePhaseMs = 1u;

constexpr std::optional<std::uint32_t>
NativeVehicleParticleCaptureEnginePhase(
        bool hasDeclaredPresentationHistory,
        std::optional<std::uint32_t> explicitPhase) {
    // VehicleStateComputeBlendVal observes engine clock 12171 at race clock
    // 9570. Declared capture histories reproduce that native one-millisecond
    // phase unless their captured run supplies a more specific phase.
    if (explicitPhase.has_value()) return explicitPhase;
    return hasDeclaredPresentationHistory
            ? std::optional<std::uint32_t>(
                      NativeVehicleParticleEnginePhaseMs)
            : std::nullopt;
}

constexpr bool NativeVehicleParticlePresentationPublishesCurrentBoundary(
        bool previousPaintHasSameRaceTime,
        bool nextPaintHasSameRaceTime) {
    // The gate fields belong to the current physics boundary throughout a
    // duplicated native visual-clock pair.
    return previousPaintHasSameRaceTime || nextPaintHasSameRaceTime;
}

constexpr bool NativeVehicleParticlePresentationUsesPreviousGateSample(
        bool previousPaintHasSameRaceTime,
        bool nextPaintHasSameRaceTime) {
    // The first VisualUpdateAsync at a shared visual clock samples the
    // preceding physics window; the second samples the current window.
    return !previousPaintHasSameRaceTime && nextPaintHasSameRaceTime;
}

constexpr bool NativeVehicleParticlePresentationUsesPreviousEmitterBoundary(
        bool previousPaintHasSameRaceTime,
        bool nextPaintHasSameRaceTime) {
    // The first VisualUpdateAsync at a shared visual clock still reads the
    // emitter transform cached before the physics boundary. The repeated
    // paint reads the transform published at the boundary itself.
    return !previousPaintHasSameRaceTime && nextPaintHasSameRaceTime;
}

constexpr bool NativeVehicleParticlePresentationRunsManagerUpdate(
        bool previousPaintHasSameRaceTime) {
    // Legacy coalescing for boundary-only histories. Repeated UI race times
    // do not in general imply the same native particle-manager clock.
    return !previousPaintHasSameRaceTime;
}

constexpr bool
NativeVehicleParticlePresentationDefersDistanceReactivation(
        bool previousPaintHasSameRaceTime,
        bool nextPaintHasSameRaceTime) {
    // A coalesced duplicated-paint group can publish a previously used
    // AtDistance emitter as active before its activation birth becomes
    // visible to GroupEmitParticles. Retain that reactivation for the next
    // manager publication; an initial activation still emits immediately.
    return !previousPaintHasSameRaceTime && nextPaintHasSameRaceTime;
}

constexpr std::uint32_t NativeVehicleParticlePresentationClockAdvanceMs(
        bool previousPaintHasSameRaceTime,
        bool nextPaintHasSameRaceTime,
        std::uint32_t simulationPeriodMs = 10u) {
    // The repeated VisualUpdateAsync consumes the next particle-manager clock
    // while retaining the visual clock shared with the first paint. The first
    // paint of the following pair consequently becomes a zero-time repeat.
    return previousPaintHasSameRaceTime && !nextPaintHasSameRaceTime
            ? simulationPeriodMs : 0u;
}

constexpr bool NativeVehicleParticleTerminalPresentationRetainsPreviousClock(
        bool finalPaint, bool hasExplicitEngineTime,
        bool hasExplicitEnginePhase) {
    // The terminal VisualUpdateAsync consumes the preceding particle-manager
    // clock. Explicit engine timing replaces this captured default.
    return finalPaint && !hasExplicitEngineTime && !hasExplicitEnginePhase;
}

class VehicleParticlePresentationTimeline {
public:
    void Reset() {
        initialized_ = false;
        observed_ = false;
        presented_ = false;
        lastPresentationTimeMs_ = 0u;
        renderPreparationInitialized_ = false;
        lastRenderPreparationTimeMs_ = 0u;
    }

    bool Observed() const { return observed_; }

    bool Observe(std::uint64_t simulationTimeMs) {
        const bool reset = !observed_ || simulationTimeMs < lastObservedTimeMs_;
        observed_ = true;
        lastObservedTimeMs_ = simulationTimeMs;
        if (reset) {
            presented_ = false;
            initialized_ = true;
            lastPresentationTimeMs_ = simulationTimeMs;
            return true;
        }
        return false;
    }

    bool BeginPresentation(std::uint64_t simulationTimeMs) {
        if (!initialized_ || simulationTimeMs < lastPresentationTimeMs_) {
            initialized_ = true;
            lastPresentationTimeMs_ = simulationTimeMs;
            return false;
        }
        lastPresentationTimeMs_ = simulationTimeMs;
        return true;
    }

    bool HasPresentationAt(std::uint64_t timeMs) const {
        return presented_ && initialized_ && timeMs == lastPresentationTimeMs_;
    }

    void MarkPresented() { presented_ = true; }

    bool BeginRenderPreparation(std::uint64_t simulationTimeMs) {
        if (renderPreparationInitialized_ &&
            simulationTimeMs == lastRenderPreparationTimeMs_) {
            return false;
        }
        renderPreparationInitialized_ = true;
        lastRenderPreparationTimeMs_ = simulationTimeMs;
        return true;
    }

    std::uint64_t PresentationTimeMs(std::uint64_t fallbackTimeMs) const {
        // Particle evaluation follows the manager's last published clock,
        // which can trail the concurrently rendered vehicle presentation.
        return initialized_ ? lastPresentationTimeMs_ : fallbackTimeMs;
    }

    std::uint64_t RenderPreparationTimeMs(std::uint64_t fallbackTimeMs) const {
        return renderPreparationInitialized_ ? lastRenderPreparationTimeMs_
                                             : PresentationTimeMs(fallbackTimeMs);
    }

private:
    std::uint64_t lastPresentationTimeMs_ = 0u;
    std::uint64_t lastObservedTimeMs_ = 0u;
    std::uint64_t lastRenderPreparationTimeMs_ = 0u;
    bool initialized_ = false;
    bool observed_ = false;
    bool presented_ = false;
    bool renderPreparationInitialized_ = false;
};

}  // namespace foreverviewer
