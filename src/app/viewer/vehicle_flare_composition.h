#ifndef FOREVERVIEWER_VEHICLE_FLARE_COMPOSITION_H
#define FOREVERVIEWER_VEHICLE_FLARE_COMPOSITION_H

#include "engine/rendering/native_directional_flare.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <optional>
#include <vector>

namespace foreverviewer {

inline std::array<float, 3> NativeVehicleFlareWorldPosition(
        const std::array<float, 3> &translation,
        const std::array<float, 9> &rotation,
        const std::array<float, 3> &localPosition) {
    // Native corpus lights rotate the local offset before adding translation.
    // Adding translation early can erase the local/ghost depth separation.
    std::array<float, 3> result{};
    for (std::size_t axis = 0; axis < result.size(); ++axis) {
        const float rotated =
                (rotation[axis * 3] * localPosition[0] +
                 rotation[axis * 3 + 1] * localPosition[1]) +
                rotation[axis * 3 + 2] * localPosition[2];
        result[axis] = rotated + translation[axis];
    }
    return result;
}

inline double NativeVehicleFlareGhostPresentationTime(
        double synchronizedTimeMs, double currentTimeMs, float blend) {
    return synchronizedTimeMs + (currentTimeMs - synchronizedTimeMs) *
            static_cast<double>(std::clamp(blend, 0.0f, 1.0f));
}

template <typename Camera>
inline const Camera &NativeVehicleFlareRegistrationCamera(
        std::size_t presentationIndex, const Camera &published,
        const Camera &followingReset) {
    return presentationIndex == 0u ? published : followingReset;
}

template <typename Camera, typename Vehicle>
class VehicleFlarePresentationHistory {
public:
    struct Sample {
        Camera camera;
        Vehicle vehicle;
        double ghostRaceTimeMs = 0.0;
    };

    void Publish(const Camera &camera, const Vehicle &vehicle,
                 double ghostRaceTimeMs) {
        sample_ = Sample{camera, vehicle, ghostRaceTimeMs};
    }

    const std::optional<Sample> &Value() const { return sample_; }
    void Reset() { sample_.reset(); }

private:
    std::optional<Sample> sample_;
};

enum class VehicleFlareColorTarget {
    SceneColor,
    FogResolvedColor,
};

enum class VehicleFlareCameraDomain {
    Scene,
    LocalVehicle,
};

enum class VehicleFlarePaintOwner {
    LocalVehicle,
    GhostVehicle,
};

template <typename State>
inline State &NativeVehicleFlareOwnerState(
        VehicleFlarePaintOwner owner, State &local, State &ghost) {
    return owner == VehicleFlarePaintOwner::GhostVehicle ? ghost : local;
}

inline constexpr std::size_t NativeVehicleFlarePaintCount(
        bool localVehicleEffect, bool hasGhostVehicle) {
    // Native event 2911 contains one six-vertex paint for each overlapping
    // vehicle. World lights and local races without a ghost have one paint.
    return localVehicleEffect && hasGhostVehicle ? 2u : 1u;
}

inline constexpr VehicleFlarePaintOwner NativeVehicleFlarePaintOwnerForIndex(
        bool localVehicleEffect, bool hasGhostVehicle,
        std::size_t paintIndex) {
    return localVehicleEffect && hasGhostVehicle && paintIndex == 0u
            ? VehicleFlarePaintOwner::GhostVehicle
            : VehicleFlarePaintOwner::LocalVehicle;
}

inline constexpr VehicleFlareCameraDomain NativeVehicleFlarePaintCameraDomain(
        bool localVehicleEffect, std::size_t) {
    return localVehicleEffect ? VehicleFlareCameraDomain::LocalVehicle
                              : VehicleFlareCameraDomain::Scene;
}

inline constexpr VehicleFlarePaintOwner NativeVehicleFlareQueryOwnerForIndex(
        bool localVehicleEffect, bool hasGhostVehicle,
        std::size_t queryIndex) {
    // Native query commands visit the local light before the ghost light;
    // the later sprite batch has its own record order. Queries write depth.
    return localVehicleEffect && hasGhostVehicle && queryIndex == 1u
            ? VehicleFlarePaintOwner::GhostVehicle
            : VehicleFlarePaintOwner::LocalVehicle;
}

struct DirectionalFlareCameraPositionSample {
    std::uint64_t raceTimeMs = 0u;
    std::array<float, 3> position{};
};

inline std::array<float, 3> NativeDirectionalFlareOcclusionCameraPosition(
        const std::vector<DirectionalFlareCameraPositionSample> &history,
        std::uint64_t raceTimeMs, std::uint32_t prestartDurationMs,
        const std::array<float, 3> &fallback) {
    if (history.empty()) return fallback;
    const std::uint64_t sourceTimeMs = raceTimeMs > prestartDurationMs
            ? raceTimeMs - prestartDurationMs : 0u;
    auto sample = std::upper_bound(
            history.begin(), history.end(), sourceTimeMs,
            [](std::uint64_t time,
               const DirectionalFlareCameraPositionSample &candidate) {
                return time < candidate.raceTimeMs;
            });
    return sample == history.begin() ? sample->position
                                     : std::prev(sample)->position;
}

inline constexpr VehicleFlareCameraDomain NativeDirectionalFlareCameraDomain =
        VehicleFlareCameraDomain::Scene;

inline std::array<float, 4> NativeDirectionalFlareTextureStage(
        const std::array<float, 4> &flareSample, float lightOccBlue,
        float textureDisableConstant = 0.0f) {
    // The captured fixed-function fragment permutation selects the bitmap
    // only when t1.b - c0.a is greater than 0.5; otherwise stage zero is the
    // D3D constant-one fallback.
    return lightOccBlue - std::clamp(
                   textureDisableConstant, -1.0f, 1.0f) > 0.5f
            ? flareSample : std::array<float, 4>{1.0f, 1.0f, 1.0f, 1.0f};
}

template <typename Sample>
inline const Sample &NativeVehicleFlareCameraSample(
        VehicleFlareCameraDomain domain, const Sample &sceneSample,
        const Sample *synchronousSample) {
    return domain == VehicleFlareCameraDomain::LocalVehicle &&
                    synchronousSample != nullptr
            ? *synchronousSample : sceneSample;
}

template <typename Sample>
inline const Sample &NativeVehicleFlareCameraSample(
        bool localVehicleEffect, const Sample &sceneSample,
        const Sample *synchronousSample) {
    return NativeVehicleFlareCameraSample(
            localVehicleEffect ? VehicleFlareCameraDomain::LocalVehicle
                               : VehicleFlareCameraDomain::Scene,
            sceneSample, synchronousSample);
}

inline VehicleFlareColorTarget NativeVehicleFlareColorTarget(
        bool hasFog, std::uint32_t fogFlags) {
    const std::uint32_t fogMode = (fogFlags >> 1u) & 3u;
    return hasFog && fogMode != 0u
            ? VehicleFlareColorTarget::FogResolvedColor
            : VehicleFlareColorTarget::SceneColor;
}

inline float NativeGhostBrakeInput(
        const std::vector<float> &samples, std::uint32_t stepMs,
        double visualStateTimeMs) {
    if (samples.empty() || stepMs == 0u || !std::isfinite(visualStateTimeMs)) {
        return 0.0f;
    }
    const double time = std::clamp(visualStateTimeMs, 0.0,
            static_cast<double>(samples.size() - 1u) * stepMs);
    const auto first = static_cast<std::size_t>(time / stepMs);
    const auto second = std::min(first + 1u, samples.size() - 1u);
    // Subtract sample timestamps before converting to float. Subtracting
    // rounded sample indices can spuriously cross the strict brake threshold.
    const float blend = static_cast<float>(
            (time - static_cast<double>(first) * stepMs) / stepMs);
    return samples[first] * (1.0f - blend) + samples[second] * blend;
}

inline float NativeVehicleBrakeFlareIntensity(
        float brakeInput, bool rearRunningLightEnabled) {
    // The race start hold does not rewrite the vehicle's visual brake input.
    // Brake and rear-running-light contributions each supply half intensity.
    return ((brakeInput > 0.3f ? 1.0f : 0.0f) +
            (rearRunningLightEnabled ? 1.0f : 0.0f)) * 0.5f;
}

inline std::array<float, 3> NativeVehicleFlarePackedColor(
        const std::array<float, 3> &color, float intensity) {
    std::array<float, 3> packed{};
    for (std::size_t channel = 0; channel < packed.size(); ++channel) {
        const float scaled = std::clamp(
                color[channel] * intensity, 0.0f, 1.0f);
        packed[channel] = std::floor(scaled * 255.0f) / 255.0f;
    }
    return packed;
}

inline std::array<float, 3> NativeDirectionalFlarePackedColor(
        const std::array<float, 3> &baseColor, float parameter, float intensity) {
    // LensFlareAdd (00959260) computes directional RGB with the retained
    // intensity as its factor, then clamps and packs through GxBGRAColor::Set.
    return NativeVehicleFlarePackedColor(
            NativeDirectionalFlare::Color(baseColor, parameter, intensity), 1.0f);
}

} // namespace foreverviewer

#endif
