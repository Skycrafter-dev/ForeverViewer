#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#include "format/materials/tga_image.h"

namespace DdsFormat {

std::optional<TgaFormat::RgbaImage> DecodeRgba(
        const std::uint8_t *bytes, std::size_t byteCount);

std::optional<std::vector<TgaFormat::RgbaImage>> DecodeRgbaMipChain(
        const std::uint8_t *bytes, std::size_t byteCount);

std::optional<std::array<std::vector<TgaFormat::RgbaImage>, 6u>>
DecodeRgbaCubeMipChains(const std::uint8_t *bytes, std::size_t byteCount);

}  // namespace DdsFormat
