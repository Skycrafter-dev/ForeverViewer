#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace foreverviewer {

constexpr bool RaceHudSpeedDistanceValuesRemainLatched(
        std::uint32_t checkpointTickMs, std::uint32_t currentTickMs) {
    // CTrackManiaRace::UpdateAsync refreshes the cached values as soon as the
    // unsigned interface-tick delta reaches 1000 ms.
    return static_cast<std::uint32_t>(
                   currentTickMs - checkpointTickMs) < 1000u;
}

inline std::uint32_t RaceHudIntegerSpeed(float absoluteSpeedKmh) {
    return static_cast<std::uint32_t>(
            std::max(0.0f, absoluteSpeedKmh));
}

inline float RaceHudAbsoluteSpeedKmh(
        float linearSpeedX, float linearSpeedY, float linearSpeedZ) {
    // Raw velocity magnitude, also used by TMInterface's optional real-speed
    // override. This is not the vanilla HUD feed. Preserve the binary32
    // operation order of GmVec3::PhysicsStep2LinearSpeedLength.
    const float speedSquared =
            (linearSpeedY * linearSpeedY + linearSpeedX * linearSpeedX) +
            linearSpeedZ * linearSpeedZ;
    return std::sqrt(speedSquared) * 3.6f;
}

class RaceHudInputSpeedCache {
public:
    void Update(float absoluteSpeedKmh) {
        value_ = RaceHudIntegerSpeed(absoluteSpeedKmh);
    }

    void Reset() { value_ = 0u; }
    std::uint32_t Value() const { return value_; }

private:
    std::uint32_t value_ = 0u;
};

inline float AccumulateRaceHudDistance(
        float accumulator, std::uint32_t actualSizeMs,
        float absoluteSpeedKmh, bool raceFinished = false) {
    // InputRace stops integrating once PlayerInfo's finished flag is set,
    // even though the car and the finish camera continue moving.
    if (raceFinished) {
        return accumulator;
    }
    // InputRace multiplies two uint32 values, converts the low 32-bit product
    // to float, and stores the updated accumulator back to binary32.
    const std::uint32_t frameDistance = actualSizeMs *
            RaceHudIntegerSpeed(absoluteSpeedKmh);
    return static_cast<float>(
            accumulator + static_cast<float>(frameDistance));
}

class RaceHudDistanceAccumulator {
public:
    void Advance(std::uint32_t actualSizeMs, float absoluteSpeedKmh,
                 bool raceFinished = false) {
        beforeLatestAdvance_ = value_;
        value_ = AccumulateRaceHudDistance(
                value_, actualSizeMs, absoluteSpeedKmh, raceFinished);
    }

    void Reset() {
        value_ = 0.0f;
        beforeLatestAdvance_ = 0.0f;
    }

    float Value() const { return value_; }
    float BeforeLatestAdvance() const { return beforeLatestAdvance_; }

private:
    float value_ = 0.0f;
    float beforeLatestAdvance_ = 0.0f;
};

inline float SelectRaceHudDistancePublication(
        float retainedPublication, float currentAccumulator,
        bool latchActive) {
    // UpdateAsync follows the frame's InputRace batch. A checkpoint only
    // starts the hold; it does not replace the preceding async publication.
    return latchActive ? retainedPublication : currentAccumulator;
}

inline std::uint32_t RaceHudDistanceMeters(float accumulator) {
    // CTrackManiaRace::UpdateAsync divides by its binary64 3600 constant,
    // selects x87 round-toward-zero, and publishes the FISTP result at
    // TmForever.exe 0x47f6f3..0x47f71d.
    return static_cast<std::uint32_t>(
            std::max(0.0f, accumulator / 3600.0f));
}

} // namespace foreverviewer
