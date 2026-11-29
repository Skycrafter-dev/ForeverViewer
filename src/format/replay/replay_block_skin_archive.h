#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

#include "engine/game/game_skin_pack_descriptor.h"

struct ReplayBlockSkinArchivePaths {
    std::string primary;
    std::string secondary;
    std::size_t bytesConsumed = 0u;
    std::array<GameSkinPackDescriptor, 2u> packDescriptors;
};

std::optional<ReplayBlockSkinArchivePaths> DecodeReplayBlockSkinArchive(
        const std::uint8_t *bytes,
        std::size_t size);
