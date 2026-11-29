#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

#include "engine/game/fixed_advertising.h"

std::optional<FixedAdvertisingDefinition> DecodeFixedAdvertisingArchive(
        const std::uint8_t *bytes, std::size_t size, std::string_view logicalPath);
