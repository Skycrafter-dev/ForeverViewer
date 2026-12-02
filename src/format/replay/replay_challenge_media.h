#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "engine/game/media_triangles.h"

inline constexpr std::uint32_t ReplayMediaNullNode = UINT32_MAX;

struct ReplayMediaTriggerZone {
    // STriggerZone bytes 36..48; condition and value are bytes 52 and 56.
    std::array<std::uint32_t, 4u> fields{{UINT32_MAX, UINT32_MAX, UINT32_MAX, 0u}};
    std::uint32_t condition = 0u;
    float conditionValue = 0.0f;
    std::vector<GmNat3> cells;
};

struct ReplayMediaTimeRange {
    float start = 0.0f;
    float end = 1.0f;
};

struct ReplayMediaClipTiming {
    float start = 0.0f;
    float stop = 0.0f;
    float playerEnd = 0.0f;
};

// A CControlEffectSimi key (0078c3c0 with version 3): its time, position,
// rotation, scale, depth, opacity and four further values.
struct ReplayMediaEffectKey {
    float time = 0.0f;
    float x = 0.0f, y = 0.0f, rotation = 0.0f, scaleX = 1.0f, scaleY = 1.0f;
    float depth = 0.0f, opacity = 1.0f;
    std::array<float, 4u> extra{};
};

struct ReplayMediaNode {
    std::uint32_t classId = 0u;
    std::string name;
    // Track, block or clip references, in their serialized order. Shared
    // references retain identity; they are not copied or rediscovered by scan.
    std::vector<std::uint32_t> children;
    std::uint32_t auxiliary = ReplayMediaNullNode;
    std::uint32_t keepPlaying = 0u;
    std::uint32_t trackFlag = 0u;
    std::uint32_t localGhost = ReplayMediaNullNode;
    std::vector<ReplayMediaTriggerZone> triggers;
    std::optional<CGameCtnMediaTriangles> triangles;
    // Direct Start/End fields or the first/last authored keys, not extrema.
    // Image and text blocks instead delegate to their auxiliary effect node.
    std::optional<ReplayMediaTimeRange> timeRange;
    // Effect nodes (07010000): their keys; text blocks (030a8000): their colour.
    std::vector<ReplayMediaEffectKey> effectKeys;
    std::optional<std::array<float, 3u>> textColor;
};

enum class ReplayMediaArchiveStatus {
    NotDecoded,
    Decoded,
    Unsupported,
    Malformed,
};

struct ReplayChallengeMedia {
    // Decoded means the rooted ownership graph and triangle payloads are
    // complete. Other known blocks retain timing, not their visual behavior.
    ReplayMediaArchiveStatus status = ReplayMediaArchiveStatus::NotDecoded;
    std::uint32_t introClip = ReplayMediaNullNode;
    std::uint32_t inGameGroup = ReplayMediaNullNode;
    std::uint32_t endRaceGroup = ReplayMediaNullNode;
    std::map<std::uint32_t, ReplayMediaNode> nodes;
    std::size_t issueOffset = 0u;
    std::uint32_t issueChunk = 0u;

    std::optional<ReplayMediaTimeRange> BlockTimeRange(std::uint32_t node) const;
    // Native clip constructor defaults, before runtime Start/Stop overrides.
    // Missing keys/references remain unresolved rather than inventing a time.
    std::optional<ReplayMediaClipTiming> ClipTiming(std::uint32_t clip) const;
};
