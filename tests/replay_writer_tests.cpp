// Replays written for TMUF (app/embed/embed_replay.cpp) read as TMUF reads
// them: the ghost's skin chunk (0x03092017) holds its file references, the
// driver's name and avatar and nothing more, as in a replay TMUF wrote.
// A reference's address follows its path only when there is a path; a
// chunk read short leaves TMUF out of step with the ghost's further chunks
// (it then refuses the replay: "You don't have the vehicle 'Unassigned'").
// The ghost's car (0x03092018) is named by the game's own identifier
// (TMUF has no "DesertCar": "You don't have the vehicle 'DesertCar'").
//
//   foreverviewer-replay-writer-tests MAP.Challenge.Gbx GAME.Replay.Gbx
//
// (Maps and replays are not in the repository: any map, and any replay
// TMUF saved.)

#include "app/embed/embed_internal.h"
#include "format/compression/lzo1x.h"
#include "format/replay/replay_challenge_metadata.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

namespace {

int failures = 0;

void Check(bool condition, const std::string &what) {
    if (condition) return;
    std::fprintf(stderr, "FAIL: %s\n", what.c_str());
    ++failures;
}

std::vector<std::uint8_t> ReadAll(const char *path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

std::uint32_t U32(const std::vector<std::uint8_t> &bytes, std::size_t at) {
    std::uint32_t value = 0u;
    std::memcpy(&value, bytes.data() + at, 4u);
    return value;
}

// A replay file's body (its header's chunks skipped; LZO packed or not).
std::optional<std::vector<std::uint8_t>> Body(const std::vector<std::uint8_t> &file) {
    if (file.size() < 21u || std::memcmp(file.data(), "GBX", 3u) != 0) return {};
    const bool packed = file[7] == 'C';  // "GBX", version, then B, U|C (body packed), R
    std::size_t at = 13u;
    at += 4u + U32(file, at);  // the header's chunks
    at += 4u;                  // nodes
    if (at + 4u > file.size() || U32(file, at) != 0u) return {};  // no external nodes
    at += 4u;
    if (!packed) return std::vector<std::uint8_t>(file.begin() + static_cast<std::ptrdiff_t>(at), file.end());
    if (at + 8u > file.size()) return {};
    const std::uint32_t size = U32(file, at), packedSize = U32(file, at + 4u);
    at += 8u;
    if (at + packedSize > file.size()) return {};
    std::vector<std::uint8_t> body(size);
    std::size_t written = size;
    if (lzo1x_decompress_safe(file.data() + at, packedSize, body.data(), &written) != LZO_E_OK || written != size)
        return {};
    return body;
}

// The skin chunk read as TMUF reads it: how many of its bytes that takes
// (nothing when the chunk is not there or runs out).
struct Look {
    std::uint32_t size = 0u;
    std::uint32_t read = 0u;
    std::string nickname;
};
std::optional<Look> ReadLook(const std::vector<std::uint8_t> &body) {
    const std::uint8_t marker[8] = {0x17, 0x20, 0x09, 0x03, 'P', 'I', 'K', 'S'};
    std::size_t chunk = 0u;
    for (; chunk + 12u <= body.size(); ++chunk)
        if (std::memcmp(body.data() + chunk, marker, 8u) == 0) break;
    if (chunk + 12u > body.size()) return {};
    Look look;
    look.size = U32(body, chunk + 8u);
    const std::size_t start = chunk + 12u, end = start + look.size;
    if (end > body.size()) return {};
    std::size_t at = start;
    bool ok = true;
    const auto string = [&](std::string *out) {
        if (at + 4u > end) return ok = false;
        const std::uint32_t length = U32(body, at);
        at += 4u;
        if (at + length > end) return ok = false;
        if (out != nullptr) out->assign(reinterpret_cast<const char *>(body.data() + at), length);
        at += length;
        return true;
    };
    if (at + 4u > end) return {};
    const std::uint32_t references = U32(body, at);
    at += 4u;
    for (std::uint32_t reference = 0u; ok && reference < references; ++reference) {
        if (at + 1u > end) return {};
        const std::uint8_t version = body[at++];
        if (version >= 3u) at += 32u;  // checksum
        std::string path;
        string(&path);
        if (ok && ((!path.empty() && version >= 1u) || version >= 3u)) string(nullptr);  // address
    }
    if (ok) string(&look.nickname);
    if (ok) string(nullptr);  // avatar
    if (!ok) return {};
    look.read = static_cast<std::uint32_t>(at - start);
    return look;
}

// The ghost's car's identifier (0x03092018's first, a new string).
std::optional<std::string> ReadCar(const std::vector<std::uint8_t> &body) {
    const std::uint8_t marker[4] = {0x18, 0x20, 0x09, 0x03};
    for (std::size_t at = 0u; at + 12u <= body.size(); ++at) {
        if (std::memcmp(body.data() + at, marker, 4u) != 0) continue;
        const std::uint32_t kind = U32(body, at + 4u), length = U32(body, at + 8u);
        if ((kind & 0xc0000000u) == 0u || (kind & 0x3fffffffu) != 0u || length == 0u || length > 64u ||
            at + 12u + length > body.size())
            continue;
        return std::string(reinterpret_cast<const char *>(body.data() + at + 12u), length);
    }
    return std::nullopt;
}

}  // namespace

int main(int argc, char **argv) {
    if (argc != 3) {
        std::fprintf(stderr, "usage: %s MAP.Challenge.Gbx GAME.Replay.Gbx\n", argv[0]);
        return 2;
    }
    // The rule, on a replay TMUF wrote.
    {
        const auto body = Body(ReadAll(argv[2]));
        Check(body.has_value(), "the game's replay has a readable body");
        const auto look = body ? ReadLook(*body) : std::nullopt;
        Check(look.has_value(), "the game's replay has a readable skin chunk");
        if (look) Check(look->read == look->size, "the game's skin chunk reads whole (" + std::to_string(look->read) +
                                                          " of " + std::to_string(look->size) + " bytes)");
    }
    // Ours, with no skin.
    {
        namespace detail = foreverviewer::embed::detail;
        detail::GhostRecord ghost;
        ghost.finishMs = 12340u;
        ghost.endMs = 15340u;
        ghost.checkpoints = {{12340u, 0u}};
        std::vector<std::uint8_t> replay;
        std::string error;
        const bool written = detail::WriteReplayFile(ReadAll(argv[1]), ghost, {}, {"Writer Test", "writer-test"},
                                                     &replay, &error);
        Check(written, "a replay is written: " + error);
        const auto body = written ? Body(replay) : std::nullopt;
        Check(body.has_value(), "our replay has a readable body");
        const auto look = body ? ReadLook(*body) : std::nullopt;
        Check(look.has_value(), "our replay has a readable skin chunk");
        if (look) {
            Check(look->read == look->size, "our skin chunk reads whole (" + std::to_string(look->read) + " of " +
                                                    std::to_string(look->size) + " bytes)");
            Check(look->nickname == "Writer Test", "the driver's name is read where TMUF reads it");
        }
        const auto car = body ? ReadCar(*body) : std::nullopt;
        Check(car.has_value(), "our replay names its car");
        if (car) {
            const char *game = ReplayVehicleGameIdentifier(DecodeReplayVehicleModel(*car));
            Check(game != nullptr && *car == game, "our replay's car (" + *car + ") is named as the game names it");
        }
    }
    if (failures == 0) std::printf("replay writer: ok\n");
    return failures == 0 ? 0 : 1;
}
