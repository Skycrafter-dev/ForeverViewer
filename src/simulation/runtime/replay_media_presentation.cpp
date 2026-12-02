#include "simulation/runtime/replay_media_presentation.h"

#include <algorithm>
#include <cmath>
#include <map>

#include "engine/core/native_float.h"

namespace {

std::optional<std::uint32_t> TruncateIndex(double value) {
    // These native conversions use FISTP qword and retain its low dword.
    // Refuse unrepresentable inputs rather than invoke C++ conversion UB.
    if (!std::isfinite(value) || value < -9223372036854775808.0 ||
            value >= 9223372036854775808.0) return std::nullopt;
    return static_cast<std::uint32_t>(static_cast<std::int64_t>(value));
}

} // namespace

bool ReplayMediaBlockActive(float time, ReplayMediaTimeRange range, std::uint32_t keepPlaying) {
    return (time >= range.start && time <= range.end) ||
            (keepPlaying != 0u && !(range.end > time));
}

float ReplayMediaAdvanceClock(float time, float speed, float asyncPeriod) {
    return static_cast<float>(NativeFloat::Add(NativeFloat::Multiply(asyncPeriod, speed), time));
}

std::optional<GmNat3> ReplayMediaTriggerCell(const GmVec3 &position, float square, float height) {
    if (!(square > 0.0f) || !(height > 0.0f) ||
            !std::isfinite(square) || !std::isfinite(height)) return std::nullopt;
    const auto x = TruncateIndex(NativeFloat::Divide(position.x, square));
    const auto y = TruncateIndex(NativeFloat::Divide(position.y, height));
    const auto z = TruncateIndex(NativeFloat::Divide(position.z, square));
    if (!x || !y || !z) return std::nullopt;
    return GmNat3{*x, *y, *z};
}

bool ReplayMediaTriggerCondition(const ReplayMediaTriggerZone &zone, std::int32_t raceTimeMs,
        float mobilSpeed, const std::vector<std::uint32_t> &history) {
    const float time = static_cast<float>(NativeFloat::Multiply(raceTimeMs, 0.001f));
    switch (zone.condition) {
    case 0u: return true;
    case 1u: return time < zone.conditionValue;
    case 2u: return time > zone.conditionValue;
    case 3u:
    case 6u: {
        const auto index = TruncateIndex(zone.conditionValue);
        if (!index) return false;
        const bool found = std::find(history.begin(), history.end(), *index) != history.end();
        return zone.condition == 3u ? found : !found;
    }
    case 4u: return mobilSpeed < zone.conditionValue;
    case 5u: return mobilSpeed > zone.conditionValue;
    default: return false;
    }
}

std::uint32_t ReplayMediaFindTrigger(const ReplayMediaNode &group, const GmNat3 &cell) {
    for (std::size_t i = 0u; i < group.triggers.size(); ++i) {
        for (const auto &candidate : group.triggers[i].cells)
            if (candidate.x == cell.x && candidate.y == cell.y && candidate.z == cell.z)
                return static_cast<std::uint32_t>(i);
    }
    return ReplayMediaNullNode;
}

void ReplayMediaTriggerState::ResetPlayer() {
    last = ReplayMediaNullNode;
    history.clear();
}

void ReplayMediaTriggerState::RespawnPlayer() { last = ReplayMediaNullNode; }

std::optional<std::uint32_t> ReplayMediaTriggerState::Check(const ReplayMediaNode &group,
        const GmNat3 &cell, std::int32_t raceTimeMs, float mobilSpeed) {
    const auto found = ReplayMediaFindTrigger(group, cell);
    if (found == ReplayMediaNullNode || found == last || found >= group.children.size() ||
            !ReplayMediaTriggerCondition(group.triggers[found], raceTimeMs, mobilSpeed, history))
        return std::nullopt;
    last = found;
    if (std::find(history.begin(), history.end(), found) == history.end()) history.push_back(found);
    return group.children[found];
}

bool ReplayMediaTrianglePlayer::Start(std::uint32_t clip) {
    // MediaClipStart(null) returns before stopping the previous clip.
    if (clip == ReplayMediaNullNode) return false;
    Stop();
    const auto timing = media_.ClipTiming(clip);
    if (!timing) return false;
    std::map<std::uint32_t, std::uint32_t> keep;
    std::vector<std::uint32_t> blocks;
    for (const auto trackId : media_.nodes.at(clip).children) {
        const auto &track = media_.nodes.at(trackId);
        for (std::size_t i = 0u; i < track.children.size(); ++i) {
            const auto node = track.children[i];
            if (media_.nodes.find(node) == media_.nodes.end()) return false;
            keep[node] = i + 1u == track.children.size() ? track.keepPlaying : 0u;
            blocks.push_back(node);
        }
    }
    std::map<std::uint32_t, std::size_t> installed;
    for (const auto node : blocks) {
        const auto &block = media_.nodes.at(node);
        // 3D triangles only; 2D ones (0304b) are screen overlays.
        if (!block.triangles || block.classId != 0x0304c000u) continue;
        const auto range = media_.BlockTimeRange(node);
        if (!range || !block.triangles->CanEvaluate()) { Stop(); return false; }
        const auto [entry, added] = installed.emplace(node, objects_.size());
        if (added) objects_.push_back({node, keep.at(node), *range, block.triangles->Bounds(), {}});
        updateOrder_.push_back(entry->second);
    }
    clip_ = clip;
    time_ = timing->start;
    endTime_ = timing->playerEnd;
    // Create installs and updates at clipStart before RACE sets time to zero
    // and starts its two command callbacks. Triangle Update ignores speed.
    playing_ = true;
    if (!UpdateTracks()) { Stop(); return false; }
    time_ = 0.0f;
    return true;
}

void ReplayMediaTrianglePlayer::Stop() {
    playing_ = false;
    objects_.clear();
    updateOrder_.clear();
}

bool ReplayMediaTrianglePlayer::UpdateClipTime(float asyncPeriod) {
    if (!playing_) return false;
    time_ = ReplayMediaAdvanceClock(time_, 1.0f, asyncPeriod);
    if (!(time_ >= endTime_)) return false;
    Stop();
    return true;
}

bool ReplayMediaTrianglePlayer::UpdateTracks() {
    if (!playing_) return true;
    for (const auto index : updateOrder_) {
        auto &object = objects_[index];
        if (!ReplayMediaBlockActive(time_, object.range, object.keepPlaying)) {
            object.visual.visible = false;
            continue;
        }
        auto visual = media_.nodes.at(object.node).triangles->Evaluate(time_);
        if (!visual) return false;
        object.visual = std::move(*visual);
    }
    return true;
}
