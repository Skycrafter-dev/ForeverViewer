#pragma once

#include <cstddef>
#include <cstdint>

struct GbxBodyReferenceTable;
struct CGameCtnReplayMapInput;
struct ReplayChallengeMetadata;
enum class ReplayFileReadError;

// The uncompressed embedded challenge, using its own GBX node table.
ReplayFileReadError ReadReplayChallengeBody(const std::uint8_t *bytes, std::size_t byteCount,
        const GbxBodyReferenceTable &references, CGameCtnReplayMapInput *map,
        ReplayChallengeMetadata *metadata);
