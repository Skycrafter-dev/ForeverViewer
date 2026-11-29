#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace DdsFormat {

// Reproduces the opaque DXT1 encoder used by Microsoft's D3DX9 texture
// conversion path. Dimensions must be nonzero multiples of four.
std::optional<std::vector<std::uint8_t>> CompressDxt1D3dx9(
        const std::uint8_t *rgbaPixels, std::size_t byteCount,
        std::uint32_t width, std::uint32_t height);

std::optional<std::vector<std::uint8_t>> CompressDxt1D3dx9Mip(
        const std::uint8_t *rgbaPixels, std::size_t byteCount,
        std::uint32_t width, std::uint32_t height, std::uint32_t mipLevel);

// Levels 0..levelCount-1, each as CompressDxt1D3dx9Mip would return it,
// computing every level once.
std::optional<std::vector<std::vector<std::uint8_t>>> CompressDxt1D3dx9Chain(
        const std::uint8_t *rgbaPixels, std::size_t byteCount,
        std::uint32_t width, std::uint32_t height, std::uint32_t levelCount);

}  // namespace DdsFormat
