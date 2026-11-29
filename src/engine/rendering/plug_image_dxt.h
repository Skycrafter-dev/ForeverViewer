#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

inline bool PlugImageDxtFlipVertical(std::vector<unsigned char> *bytes,
                                  std::uint32_t width,
                                  std::uint32_t height,
                                  std::uint32_t fourCc) {
    if (bytes == nullptr) return false;
    const std::size_t blockBytes = fourCc == 0x31545844u ? 8u
            : (fourCc == 0x33545844u || fourCc == 0x35545844u) ? 16u : 0u;
    if (blockBytes == 0u) return false;
    const std::size_t columns = (width + 3u) / 4u;
    const std::size_t rows = (height + 3u) / 4u;
    if (bytes->size() != columns * rows * blockBytes) return false;
    const std::size_t pixelRows = height >= 4u ? 4u : height == 2u ? 2u : 1u;

    std::vector<unsigned char> flipped(bytes->size());
    for (std::size_t row = 0u; row < rows; ++row) {
        // DDS_InvertY swaps row pairs, leaving an odd middle block row intact.
        const bool invert = rows == 1u || row != rows / 2u || rows % 2u == 0u;
        for (std::size_t column = 0u; column < columns; ++column) {
            const unsigned char *source = bytes->data() +
                    ((invert ? rows - 1u - row : row) * columns + column) * blockBytes;
            unsigned char *destination = flipped.data() +
                    (row * columns + column) * blockBytes;
            std::copy(source, source + blockBytes, destination);
            if (!invert || pixelRows == 1u) continue;
            if (fourCc == 0x35545844u) {
                std::uint64_t indices = 0u;
                for (std::size_t byte = 0u; byte < 6u; ++byte) {
                    indices |= static_cast<std::uint64_t>(source[2u + byte]) <<
                            (8u * byte);
                }
                std::uint64_t reversed = indices;
                for (std::size_t pixelRow = 0u; pixelRow < pixelRows; ++pixelRow) {
                    const auto shift = 12u * pixelRow;
                    reversed = (reversed & ~(std::uint64_t{0xfff} << shift)) |
                            (((indices >> (12u * (pixelRows - 1u - pixelRow))) & 0xfffu) << shift);
                }
                for (std::size_t byte = 0u; byte < 6u; ++byte) {
                    destination[2u + byte] = static_cast<unsigned char>(
                            reversed >> (8u * byte));
                }
            } else if (fourCc == 0x33545844u) {
                for (std::size_t pixelRow = 0u; pixelRow < pixelRows; ++pixelRow) {
                    destination[2u * pixelRow] = source[2u * (pixelRows - 1u - pixelRow)];
                    destination[2u * pixelRow + 1u] =
                            source[2u * (pixelRows - 1u - pixelRow) + 1u];
                }
            }
            const std::size_t colorOffset = blockBytes - 4u;
            for (std::size_t pixelRow = 0u; pixelRow < pixelRows; ++pixelRow) {
                destination[colorOffset + pixelRow] =
                        source[colorOffset + pixelRows - 1u - pixelRow];
            }
        }
    }
    *bytes = std::move(flipped);
    return true;
}
