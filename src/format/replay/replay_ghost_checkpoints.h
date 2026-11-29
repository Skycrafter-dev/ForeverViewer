#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <new>
#include <vector>

#include "format/archive/archive_binary.h"

inline bool DecodeReplayGhostCheckpointTimes(
        const std::uint8_t *payload,
        std::size_t byteCount,
        std::vector<std::uint32_t> *times) {
    if (payload == nullptr || times == nullptr || byteCount < 4u) return false;
    using TmnfFormat::ArchiveBinary::ReadU32LE;
    const std::uint32_t count = ReadU32LE(payload);
    if (count > (byteCount - 4u) / 8u ||
        byteCount - 4u != static_cast<std::size_t>(count) * 8u) {
        return false;
    }
    try {
        std::vector<std::uint32_t> decoded;
        decoded.reserve(count);
        for (std::uint32_t index = 0u; index < count; ++index) {
            decoded.push_back(ReadU32LE(
                    payload + 4u + static_cast<std::size_t>(index) * 8u));
        }
        // Both native checkpoint chunks load time/score pairs and sort by
        // time. Chunk 04's unused second word is a real; chunk 0b's is a score.
        std::sort(decoded.begin(), decoded.end());
        *times = std::move(decoded);
        return true;
    } catch (const std::bad_alloc &) {
        return false;
    }
}
