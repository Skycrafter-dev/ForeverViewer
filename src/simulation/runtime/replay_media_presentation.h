#pragma once

#include <optional>
#include <vector>

#include "format/replay/replay_challenge_media.h"

// Native ordinary-block and RACE trigger rules. Timing commands remain
// separate: UpdateClipTime runs at priority 6, UpdateTracksCmd at priority 23.
bool ReplayMediaBlockActive(float time, ReplayMediaTimeRange range, std::uint32_t keepPlaying);
float ReplayMediaAdvanceClock(float time, float speed, float asyncPeriod);
std::optional<GmNat3> ReplayMediaTriggerCell(const GmVec3 &position, float square, float height);
bool ReplayMediaTriggerCondition(const ReplayMediaTriggerZone &zone, std::int32_t raceTimeMs,
        float mobilSpeed, const std::vector<std::uint32_t> &history);
std::uint32_t ReplayMediaFindTrigger(const ReplayMediaNode &group, const GmNat3 &cell);

struct ReplayMediaTriggerState {
    std::uint32_t last = ReplayMediaNullNode;
    std::vector<std::uint32_t> history;

    void ResetPlayer();
    void RespawnPlayer();
    // Consume before attempting MediaClipStart, even if starting fails.
    // No-match, failed condition and Stop do not clear the remembered trigger.
    std::optional<std::uint32_t> Check(const ReplayMediaNode &group,
            const GmNat3 &cell, std::int32_t raceTimeMs, float mobilSpeed);
};

// Triangle-only presentation of a decoded clip, not a camera/audio/ghost
// player. One generated object per node identity, in native install order.
class ReplayMediaTrianglePlayer {
public:
    struct Object {
        std::uint32_t node = ReplayMediaNullNode;
        std::uint32_t keepPlaying = 0u;
        ReplayMediaTimeRange range;
        std::optional<GmBoxAligned> bounds;
        CGameCtnMediaTriangles::Visual visual;
    };

    explicit ReplayMediaTrianglePlayer(const ReplayChallengeMedia &media) : media_(media) {}
    bool Start(std::uint32_t clip);
    void Stop();
    // End callbacks stop and destroy the clip before the later track command.
    bool UpdateClipTime(float asyncPeriod);
    bool UpdateTracks();
    bool IsPlaying() const { return playing_; }
    float Time() const { return time_; }
    float EndTime() const { return endTime_; }
    std::uint32_t Clip() const { return clip_; }
    const std::vector<Object> &Objects() const { return objects_; }

private:
    const ReplayChallengeMedia &media_;
    std::uint32_t clip_ = ReplayMediaNullNode;
    float time_ = 0.0f;
    float endTime_ = 0.0f;
    bool playing_ = false;
    std::vector<Object> objects_;
    std::vector<std::size_t> updateOrder_;
};
