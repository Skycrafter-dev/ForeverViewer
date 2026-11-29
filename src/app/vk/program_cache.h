#pragma once

// A process-wide store of compiled programs (SPIR-V and reflection) by a key
// of their sources, so a program built once is not rewritten and compiled
// again: not in the same process, and, with a directory set, not on later
// launches either. Entries are opaque bytes; program.cpp writes and reads
// them. The file belongs to one build of the rewriter (its stamp names the
// file), so a changed rewriter never reads an older build's programs.

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace foreverviewer::vk {

using ProgramKey = std::array<std::uint64_t, 2>;

// A 128-bit hash of a byte string (two independent 64-bit lanes).
class ProgramKeyHasher {
public:
    void Bytes(const void *data, std::size_t size);
    void Text(const std::string &text) {
        const std::uint64_t size = text.size();
        Bytes(&size, sizeof size);
        Bytes(text.data(), text.size());
    }
    ProgramKey Value() const { return {Mix(a_), Mix(b_ ^ 0x9e3779b97f4a7c15ull)}; }

private:
    static std::uint64_t Mix(std::uint64_t x) {
        x ^= x >> 33u;
        x *= 0xff51afd7ed558ccdull;
        x ^= x >> 33u;
        x *= 0xc4ceb9fe1a85ec53ull;
        x ^= x >> 33u;
        return x;
    }
    std::uint64_t a_ = 0xcbf29ce484222325ull;
    std::uint64_t b_ = 0x84222325cbf29ce4ull;
};

namespace program_cache {

// Where compiled programs persist (created when missing); empty keeps them
// in memory only. Setting a directory reads its file once.
void SetDirectory(const std::string &directory, const std::string &stamp);
std::optional<std::vector<std::uint8_t>> Find(const ProgramKey &key);
void Store(const ProgramKey &key, std::vector<std::uint8_t> bytes);
// Writes new entries to the directory's file (atomically replaced). Cheap
// when nothing changed.
void Save();

}  // namespace program_cache

}  // namespace foreverviewer::vk
