#include "format/materials/dds_image.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <limits>
#include <system_error>
#include <thread>

namespace DdsFormat {
namespace {

constexpr std::uint32_t DdsMagic = 0x20534444u;
constexpr std::uint32_t Dxt1 = 0x31545844u;
constexpr std::uint32_t Dxt3 = 0x33545844u;
constexpr std::uint32_t Dxt5 = 0x35545844u;

std::uint16_t ReadU16(const std::uint8_t *bytes) {
    return static_cast<std::uint16_t>(bytes[0]) |
           static_cast<std::uint16_t>(bytes[1] << 8u);
}

std::uint32_t ReadU32(const std::uint8_t *bytes) {
    return static_cast<std::uint32_t>(bytes[0]) |
           (static_cast<std::uint32_t>(bytes[1]) << 8u) |
           (static_cast<std::uint32_t>(bytes[2]) << 16u) |
           (static_cast<std::uint32_t>(bytes[3]) << 24u);
}

void WriteU32(std::uint8_t *bytes, std::uint32_t value) {
    bytes[0] = static_cast<std::uint8_t>(value);
    bytes[1] = static_cast<std::uint8_t>(value >> 8u);
    bytes[2] = static_cast<std::uint8_t>(value >> 16u);
    bytes[3] = static_cast<std::uint8_t>(value >> 24u);
}

std::array<std::uint8_t, 4u> Rgb565(std::uint16_t value) {
    const std::uint32_t red = (value >> 11u) & 31u;
    const std::uint32_t green = (value >> 5u) & 63u;
    const std::uint32_t blue = value & 31u;
    return {{
            static_cast<std::uint8_t>((red * 255u + 15u) / 31u),
            static_cast<std::uint8_t>((green * 255u + 31u) / 63u),
            static_cast<std::uint8_t>((blue * 255u + 15u) / 31u),
            255u}};
}

std::array<std::array<std::uint8_t, 4u>, 4u> ColorTable(
        std::uint16_t first, std::uint16_t second, bool forceFourColors) {
    std::array<std::array<std::uint8_t, 4u>, 4u> colors{};
    colors[0] = Rgb565(first);
    colors[1] = Rgb565(second);
    if (first > second || forceFourColors) {
        for (std::size_t channel = 0u; channel < 3u; ++channel) {
            colors[2][channel] = static_cast<std::uint8_t>(
                    (2u * colors[0][channel] + colors[1][channel]) / 3u);
            colors[3][channel] = static_cast<std::uint8_t>(
                    (colors[0][channel] + 2u * colors[1][channel]) / 3u);
        }
        colors[2][3] = 255u;
        colors[3][3] = 255u;
    } else {
        for (std::size_t channel = 0u; channel < 3u; ++channel) {
            colors[2][channel] = static_cast<std::uint8_t>(
                    (colors[0][channel] + colors[1][channel]) / 2u);
        }
        colors[2][3] = 255u;
        colors[3] = {{0u, 0u, 0u, 0u}};
    }
    return colors;
}

std::array<std::uint8_t, 8u> Dxt5AlphaTable(
        std::uint8_t first, std::uint8_t second) {
    std::array<std::uint8_t, 8u> alpha{{first, second, 0u, 0u,
                                       0u, 0u, 0u, 0u}};
    if (first > second) {
        for (std::uint32_t index = 1u; index <= 6u; ++index) {
            alpha[index + 1u] = static_cast<std::uint8_t>(
                    ((7u - index) * first + index * second) / 7u);
        }
    } else {
        for (std::uint32_t index = 1u; index <= 4u; ++index) {
            alpha[index + 1u] = static_cast<std::uint8_t>(
                    ((5u - index) * first + index * second) / 5u);
        }
        alpha[6] = 0u;
        alpha[7] = 255u;
    }
    return alpha;
}

std::uint8_t MaskChannel(std::uint32_t value, std::uint32_t mask,
                         std::uint8_t fallback) {
    if (mask == 0u) return fallback;
    std::uint32_t shift = 0u;
    while (((mask >> shift) & 1u) == 0u) ++shift;
    const std::uint32_t maximum = mask >> shift;
    return static_cast<std::uint8_t>(
            (((value & mask) >> shift) * 255u + maximum / 2u) / maximum);
}

// One block-compressed level: its pixels and where they decode to.
struct DxtLevel {
    const std::uint8_t *blocks = nullptr;
    std::uint32_t width = 0u;
    std::uint32_t height = 0u;
    std::uint8_t *rgba = nullptr;
};

std::size_t DxtBlockBytes(std::uint32_t fourCc) {
    return fourCc == Dxt1 ? 8u : 16u;
}

// Decodes one row of 4x4 blocks into RGBA rows.
void DecodeDxtBlockRow(const DxtLevel &level, std::uint32_t fourCc,
                       std::uint32_t blockY) {
    const std::size_t blockBytes = DxtBlockBytes(fourCc);
    const std::uint32_t blocksX = (level.width + 3u) / 4u;
    const std::uint32_t rows = std::min(4u, level.height - blockY * 4u);
    for (std::uint32_t blockX = 0u; blockX < blocksX; ++blockX) {
        const std::uint8_t *block = level.blocks +
                (static_cast<std::size_t>(blockY) * blocksX + blockX) *
                        blockBytes;
        const std::uint8_t *colorBlock = block + (fourCc == Dxt1 ? 0u : 8u);
        const auto colors = ColorTable(ReadU16(colorBlock),
                                       ReadU16(colorBlock + 2u),
                                       fourCc != Dxt1);
        const std::uint32_t colorIndices = ReadU32(colorBlock + 4u);
        std::array<std::uint8_t, 8u> dxt5Alpha{};
        std::uint64_t dxt5Indices = 0u;
        if (fourCc == Dxt5) {
            dxt5Alpha = Dxt5AlphaTable(block[0], block[1]);
            for (std::size_t index = 0u; index < 6u; ++index) {
                dxt5Indices |= static_cast<std::uint64_t>(block[2u + index])
                        << (8u * index);
            }
        }
        const std::uint32_t columns =
                std::min(4u, level.width - blockX * 4u);
        for (std::uint32_t row = 0u; row < rows; ++row) {
            std::uint8_t *output = level.rgba +
                    ((static_cast<std::size_t>(blockY) * 4u + row) *
                             level.width +
                     blockX * 4u) * 4u;
            for (std::uint32_t column = 0u; column < columns; ++column) {
                const std::uint32_t pixel = row * 4u + column;
                std::array<std::uint8_t, 4u> rgba =
                        colors[(colorIndices >> (2u * pixel)) & 3u];
                if (fourCc == Dxt3) {
                    rgba[3] = static_cast<std::uint8_t>(
                            ((block[pixel / 2u] >> (4u * (pixel & 1u))) &
                             15u) * 17u);
                } else if (fourCc == Dxt5) {
                    rgba[3] = dxt5Alpha[(dxt5Indices >> (3u * pixel)) & 7u];
                }
                std::memcpy(output + column * 4u, rgba.data(), 4u);
            }
        }
    }
}

// Decodes block-compressed levels, spreading large ones over the cores:
// a Stadium scene decodes about 800 MB of texels on load.
void DecodeDxtLevels(const std::vector<DxtLevel> &levels,
                     std::uint32_t fourCc) {
    std::vector<std::pair<std::size_t, std::uint32_t>> rows;
    std::size_t blockCount = 0u;
    for (std::size_t index = 0u; index < levels.size(); ++index) {
        const std::uint32_t blocksY = (levels[index].height + 3u) / 4u;
        for (std::uint32_t row = 0u; row < blocksY; ++row) {
            rows.emplace_back(index, row);
        }
        blockCount += static_cast<std::size_t>(blocksY) *
                ((levels[index].width + 3u) / 4u);
    }
    // Below a 1024-square texture, starting threads costs more than it saves.
    constexpr std::size_t ParallelBlockCount = 256u * 256u;
    constexpr std::size_t RowsPerTask = 8u;
    const std::size_t threadCount = blockCount < ParallelBlockCount
            ? 1u
            : std::min<std::size_t>(
                      std::max(1u, std::thread::hardware_concurrency()), 8u);
    std::atomic<std::size_t> next{0u};
    const auto work = [&] {
        for (;;) {
            const std::size_t first = next.fetch_add(RowsPerTask);
            if (first >= rows.size()) return;
            const std::size_t last = std::min(first + RowsPerTask, rows.size());
            for (std::size_t row = first; row < last; ++row) {
                DecodeDxtBlockRow(levels[rows[row].first], fourCc,
                                  rows[row].second);
            }
        }
    };
    std::vector<std::thread> helpers;
    for (std::size_t helper = 1u; helper < threadCount; ++helper) {
        try {
            helpers.emplace_back(work);
        } catch (const std::system_error &) {
            break;
        }
    }
    work();
    for (std::thread &helper : helpers) helper.join();
}

}  // namespace

std::optional<TgaFormat::RgbaImage> DecodeRgba(
        const std::uint8_t *bytes, std::size_t byteCount) {
    if (bytes == nullptr || byteCount < 128u ||
        ReadU32(bytes) != DdsMagic || ReadU32(bytes + 4u) != 124u) {
        return std::nullopt;
    }
    const std::uint32_t height = ReadU32(bytes + 12u);
    const std::uint32_t width = ReadU32(bytes + 16u);
    if (width == 0u || height == 0u || width > 65535u || height > 65535u ||
        static_cast<std::uint64_t>(width) * height >
                std::numeric_limits<std::size_t>::max() / 4u) {
        return std::nullopt;
    }

    TgaFormat::RgbaImage image;
    image.width = static_cast<std::uint16_t>(width);
    image.height = static_cast<std::uint16_t>(height);
    image.pixels.resize(static_cast<std::size_t>(width) * height * 4u);

    const std::uint32_t fourCc = ReadU32(bytes + 84u);
    if (fourCc == Dxt1 || fourCc == Dxt3 || fourCc == Dxt5) {
        const std::size_t required =
                static_cast<std::size_t>((width + 3u) / 4u) *
                ((height + 3u) / 4u) * DxtBlockBytes(fourCc);
        if (required > byteCount - 128u) return std::nullopt;
        DecodeDxtLevels({{bytes + 128u, width, height, image.pixels.data()}},
                        fourCc);
        return image;
    }

    const std::uint32_t bitsPerPixel = ReadU32(bytes + 88u);
    const std::uint32_t pixelBytes = bitsPerPixel / 8u;
    if ((pixelBytes != 3u && pixelBytes != 4u) ||
        static_cast<std::uint64_t>(width) * height * pixelBytes >
                byteCount - 128u) {
        return std::nullopt;
    }
    const std::uint32_t masks[4]{ReadU32(bytes + 92u),
                                 ReadU32(bytes + 96u),
                                 ReadU32(bytes + 100u),
                                 ReadU32(bytes + 104u)};
    for (std::size_t pixelIndex = 0u;
         pixelIndex < static_cast<std::size_t>(width) * height; ++pixelIndex) {
        const std::uint8_t *pixel = bytes + 128u + pixelIndex * pixelBytes;
        std::uint32_t value = pixel[0] |
                (static_cast<std::uint32_t>(pixel[1]) << 8u) |
                (static_cast<std::uint32_t>(pixel[2]) << 16u);
        if (pixelBytes == 4u)
            value |= static_cast<std::uint32_t>(pixel[3]) << 24u;
        for (std::size_t channel = 0u; channel < 4u; ++channel) {
            image.pixels[pixelIndex * 4u + channel] = MaskChannel(
                    value, masks[channel], channel == 3u ? 255u : 0u);
        }
    }
    return image;
}

std::optional<std::vector<TgaFormat::RgbaImage>> DecodeRgbaMipChain(
        const std::uint8_t *bytes, std::size_t byteCount) {
    if (bytes == nullptr || byteCount < 128u ||
        ReadU32(bytes) != DdsMagic || ReadU32(bytes + 4u) != 124u) {
        return std::nullopt;
    }
    std::uint32_t width = ReadU32(bytes + 16u);
    std::uint32_t height = ReadU32(bytes + 12u);
    const std::uint32_t mipCount = std::max(ReadU32(bytes + 28u), 1u);
    const std::uint32_t fourCc = ReadU32(bytes + 84u);
    const std::uint32_t pixelBytes = ReadU32(bytes + 88u) / 8u;
    const std::size_t blockBytes = fourCc == Dxt1 ? 8u
            : (fourCc == Dxt3 || fourCc == Dxt5) ? 16u : 0u;
    if (width == 0u || height == 0u ||
        (blockBytes == 0u && pixelBytes != 3u && pixelBytes != 4u)) {
        return std::nullopt;
    }

    std::vector<TgaFormat::RgbaImage> levels;
    levels.reserve(mipCount);
    std::size_t offset = 128u;
    if (blockBytes != 0u) {
        // Decoded in place and all at once, so large chains share the cores.
        if (width > 65535u || height > 65535u) return std::nullopt;
        std::vector<DxtLevel> sources;
        for (std::uint32_t level = 0u; level < mipCount; ++level) {
            const std::size_t levelBytes =
                    static_cast<std::size_t>((width + 3u) / 4u) *
                    ((height + 3u) / 4u) * blockBytes;
            if (offset > byteCount || levelBytes > byteCount - offset) {
                return std::nullopt;
            }
            TgaFormat::RgbaImage image;
            image.width = static_cast<std::uint16_t>(width);
            image.height = static_cast<std::uint16_t>(height);
            image.pixels.resize(static_cast<std::size_t>(width) * height * 4u);
            levels.push_back(std::move(image));
            sources.push_back({bytes + offset, width, height, nullptr});
            offset += levelBytes;
            width = std::max(width / 2u, 1u);
            height = std::max(height / 2u, 1u);
        }
        for (std::size_t level = 0u; level < sources.size(); ++level) {
            sources[level].rgba = levels[level].pixels.data();
        }
        DecodeDxtLevels(sources, fourCc);
        return levels;
    }
    for (std::uint32_t level = 0u; level < mipCount; ++level) {
        const std::size_t levelBytes = blockBytes != 0u
                ? static_cast<std::size_t>((width + 3u) / 4u) *
                        ((height + 3u) / 4u) * blockBytes
                : static_cast<std::size_t>(width) * height * pixelBytes;
        if (offset > byteCount || levelBytes > byteCount - offset) {
            return std::nullopt;
        }
        std::vector<std::uint8_t> singleLevel(128u + levelBytes);
        std::copy(bytes, bytes + 128u, singleLevel.begin());
        WriteU32(singleLevel.data() + 12u, height);
        WriteU32(singleLevel.data() + 16u, width);
        WriteU32(singleLevel.data() + 28u, 1u);
        std::copy(bytes + offset, bytes + offset + levelBytes,
                  singleLevel.begin() + 128u);
        auto decoded = DecodeRgba(singleLevel.data(), singleLevel.size());
        if (!decoded) return std::nullopt;
        levels.push_back(std::move(*decoded));
        offset += levelBytes;
        width = std::max(width / 2u, 1u);
        height = std::max(height / 2u, 1u);
    }
    return levels;
}

std::optional<std::array<std::vector<TgaFormat::RgbaImage>, 6u>>
DecodeRgbaCubeMipChains(const std::uint8_t *bytes, std::size_t byteCount) {
    constexpr std::uint32_t CubeMap = 0x00000200u;
    constexpr std::uint32_t AllCubeFaces = 0x0000fc00u;
    if (bytes == nullptr || byteCount < 128u ||
        ReadU32(bytes) != DdsMagic || ReadU32(bytes + 4u) != 124u ||
        (ReadU32(bytes + 112u) & (CubeMap | AllCubeFaces)) !=
                (CubeMap | AllCubeFaces)) {
        return std::nullopt;
    }
    std::uint32_t width = ReadU32(bytes + 16u);
    std::uint32_t height = ReadU32(bytes + 12u);
    const std::uint32_t mipCount = std::max(ReadU32(bytes + 28u), 1u);
    const std::uint32_t fourCc = ReadU32(bytes + 84u);
    const std::uint32_t pixelBytes = ReadU32(bytes + 88u) / 8u;
    const std::size_t blockBytes = fourCc == Dxt1 ? 8u
            : (fourCc == Dxt3 || fourCc == Dxt5) ? 16u : 0u;
    if (width == 0u || width != height || width > 65535u ||
        (blockBytes == 0u && pixelBytes != 3u && pixelBytes != 4u)) {
        return std::nullopt;
    }
    std::size_t faceByteCount = 0u;
    for (std::uint32_t level = 0u; level < mipCount; ++level) {
        const std::size_t levelBytes = blockBytes != 0u
                ? static_cast<std::size_t>((width + 3u) / 4u) *
                        ((height + 3u) / 4u) * blockBytes
                : static_cast<std::size_t>(width) * height * pixelBytes;
        if (levelBytes > std::numeric_limits<std::size_t>::max() -
                    faceByteCount) {
            return std::nullopt;
        }
        faceByteCount += levelBytes;
        width = std::max(width / 2u, 1u);
        height = std::max(height / 2u, 1u);
    }
    if (faceByteCount > (byteCount - 128u) / 6u) return std::nullopt;

    std::array<std::vector<TgaFormat::RgbaImage>, 6u> faces;
    for (std::size_t face = 0u; face < faces.size(); ++face) {
        std::vector<std::uint8_t> faceBytes(128u + faceByteCount);
        std::copy(bytes, bytes + 128u, faceBytes.begin());
        const std::size_t source = 128u + face * faceByteCount;
        std::copy(bytes + source, bytes + source + faceByteCount,
                  faceBytes.begin() + 128u);
        auto levels = DecodeRgbaMipChain(faceBytes.data(), faceBytes.size());
        if (!levels) return std::nullopt;
        faces[face] = std::move(*levels);
    }
    return faces;
}

}  // namespace DdsFormat
