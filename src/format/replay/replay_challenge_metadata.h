#ifndef TMNF_REPLAY_CHALLENGE_METADATA_H
#define TMNF_REPLAY_CHALLENGE_METADATA_H

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "engine/game/game_ctn_types.h"
#include "format/replay/replay_challenge_media.h"

inline constexpr std::uint32_t DefaultChallengeStuntsTimeLimitMs = 60000u;

struct ReplayArchiveIdentifier {
    std::string id;
    std::string collection;
    std::string author;

    bool Empty(void) const;
};

enum class ReplayMapEnvironment {
    Unknown,
    Alpine,
    Speed,
    Rally,
    Island,
    Coast,
    Bay,
    Stadium,
};

enum class ReplayVehicleModel {
    Unknown,
    SnowCar,
    DesertCar,
    RallyCar,
    IslandCar,
    CoastCar,
    BayCar,
    StadiumCar,
};

struct ReplayPuzzleBlockStockEntry {
    ReplayArchiveIdentifier blockModel;
    std::uint32_t count = 0u;
};

struct ReplayChallengeMetadata {
    ReplayArchiveIdentifier mapIdentifier;
    std::string mapName;
    std::string mapAuthor;
    ReplayArchiveIdentifier challengeVehicle;
    std::optional<EChallengePlayMode> playMode;
    std::optional<std::uint32_t> stuntsTimeLimitMs;
    std::optional<std::uint32_t> bronzeTimeMs;
    std::optional<std::uint32_t> silverTimeMs;
    std::optional<std::uint32_t> goldTimeMs;
    std::optional<std::uint32_t> authorTimeMs;
    bool isLapRace = false;
    std::uint32_t lapCount = 0u;
    std::vector<ReplayPuzzleBlockStockEntry> puzzleBlockStock;
    ReplayChallengeMedia media;
    // The track's mod (a zip of environment textures): its game path
    // (Skins\\<Environment>\\Mod\\X.zip) and download address; empty
    // without one.
    std::string modPackPath;
    std::string modPackUrl;
    // The track's custom music (ChallengeMusics\\X.ogg); empty without one.
    std::string customMusicPath;
};

ReplayMapEnvironment DecodeReplayMapEnvironment(std::string_view collection);
ReplayVehicleModel DecodeReplayVehicleModel(std::string_view identifier);
ReplayVehicleModel DefaultReplayVehicleModel(
        ReplayMapEnvironment environment);
const char *ReplayMapEnvironmentName(ReplayMapEnvironment environment);
const char *ReplayVehicleModelName(ReplayVehicleModel vehicle);
// The game's own identifier of a vehicle model (a replay's or a skin
// folder's: "American" for the desert car); null for none.
const char *ReplayVehicleGameIdentifier(ReplayVehicleModel vehicle);
const char *EChallengePlayModeName(EChallengePlayMode playMode);

#endif
