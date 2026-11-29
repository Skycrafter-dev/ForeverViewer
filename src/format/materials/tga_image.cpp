#include "format/materials/tga_image.h"
#include <algorithm>
#include <limits>
#include <new>

namespace TgaFormat {
namespace {

constexpr std::size_t HeaderSize = 18u;
constexpr std::uint8_t UncompressedTrueColor = 2u;
constexpr std::uint8_t UncompressedGrayscale = 3u;
constexpr std::uint8_t RunLengthTrueColor = 10u;
constexpr std::uint8_t RunLengthGrayscale = 11u;

std::uint16_t ReadU16(const std::uint8_t *bytes) {
    return static_cast<std::uint16_t>(bytes[0]) |
           static_cast<std::uint16_t>(bytes[1] << 8u);
}

}  // namespace

bool TrueColorImage::HasDimensions(
        std::uint16_t expectedWidth,
        std::uint16_t expectedHeight,
        std::uint8_t expectedBitsPerPixel) const {
    if (width == 0u || height == 0u ||
        width != expectedWidth || height != expectedHeight ||
        bitsPerPixel != expectedBitsPerPixel || bitsPerPixel % 8u != 0u) {
        return false;
    }
    const std::size_t bytesPerPixel = bitsPerPixel / 8u;
    return height <= std::numeric_limits<std::size_t>::max() / width &&
            static_cast<std::size_t>(width) * height <=
                    std::numeric_limits<std::size_t>::max() / bytesPerPixel &&
            storedPixels.size() ==
                    static_cast<std::size_t>(width) * height * bytesPerPixel;
}

std::optional<TrueColorImage> DecodeUncompressedTrueColor(
        const std::uint8_t *bytes,
        std::size_t byteCount) {
    if (bytes == nullptr || byteCount < HeaderSize || bytes[1] != 0u ||
        bytes[2] != UncompressedTrueColor || bytes[16] == 0u ||
        bytes[16] % 8u != 0u) {
        return std::nullopt;
    }

    TrueColorImage image;
    image.width = ReadU16(bytes + 12u);
    image.height = ReadU16(bytes + 14u);
    image.bitsPerPixel = bytes[16];
    const std::size_t bytesPerPixel = image.bitsPerPixel / 8u;
    if (image.width == 0u || image.height == 0u ||
        image.height > std::numeric_limits<std::size_t>::max() / image.width ||
        static_cast<std::size_t>(image.width) * image.height >
                std::numeric_limits<std::size_t>::max() / bytesPerPixel) {
        return std::nullopt;
    }
    const std::size_t pixelByteCount =
            static_cast<std::size_t>(image.width) * image.height *
            bytesPerPixel;
    const std::size_t pixelOffset = HeaderSize + bytes[0];
    if (pixelOffset > byteCount || pixelByteCount > byteCount - pixelOffset) {
        return std::nullopt;
    }
    try {
        image.storedPixels.assign(bytes + pixelOffset,
                                  bytes + pixelOffset + pixelByteCount);
    } catch (const std::bad_alloc &) {
        return std::nullopt;
    }
    return image;
}

std::optional<RgbaImage> DecodeRgba(
        const std::uint8_t *bytes,
        std::size_t byteCount) {
    if (bytes == nullptr || byteCount < HeaderSize || bytes[1] != 0u) {
        return std::nullopt;
    }
    const std::uint8_t imageType = bytes[2];
    const bool grayscale = imageType == UncompressedGrayscale ||
            imageType == RunLengthGrayscale;
    const bool runLength = imageType == RunLengthTrueColor ||
            imageType == RunLengthGrayscale;
    if (!grayscale && imageType != UncompressedTrueColor &&
        imageType != RunLengthTrueColor) {
        return std::nullopt;
    }

    RgbaImage image;
    image.width = ReadU16(bytes + 12u);
    image.height = ReadU16(bytes + 14u);
    const std::uint8_t bitsPerPixel = bytes[16];
    const std::size_t sourceBytesPerPixel = bitsPerPixel / 8u;
    if (image.width == 0u || image.height == 0u ||
        bitsPerPixel % 8u != 0u ||
        (grayscale ? sourceBytesPerPixel != 1u
                   : sourceBytesPerPixel != 3u &&
                             sourceBytesPerPixel != 4u)) {
        return std::nullopt;
    }
    const std::size_t pixelCount =
            static_cast<std::size_t>(image.width) * image.height;
    if (image.height > std::numeric_limits<std::size_t>::max() /
                               image.width ||
        pixelCount > std::numeric_limits<std::size_t>::max() / 4u) {
        return std::nullopt;
    }
    const std::size_t sourceOffset = HeaderSize + bytes[0];
    if (sourceOffset > byteCount) {
        return std::nullopt;
    }

    std::vector<std::uint8_t> decoded;
    try {
        decoded.resize(pixelCount * sourceBytesPerPixel);
        image.pixels.resize(pixelCount * 4u);
    } catch (const std::bad_alloc &) {
        return std::nullopt;
    }

    std::size_t source = sourceOffset;
    std::size_t destinationPixel = 0u;
    const auto copyPixel = [&](std::size_t targetPixel) {
        const std::size_t target = targetPixel * sourceBytesPerPixel;
        if (sourceBytesPerPixel > byteCount - source) {
            return false;
        }
        for (std::size_t channel = 0u; channel < sourceBytesPerPixel;
             ++channel) {
            decoded[target + channel] = bytes[source + channel];
        }
        source += sourceBytesPerPixel;
        return true;
    };

    if (!runLength) {
        const std::size_t required = pixelCount * sourceBytesPerPixel;
        if (required > byteCount - source) {
            return std::nullopt;
        }
        std::copy(bytes + source, bytes + source + required,
                  decoded.begin());
    } else {
        while (destinationPixel < pixelCount) {
            if (source >= byteCount) {
                return std::nullopt;
            }
            const std::uint8_t packet = bytes[source++];
            const std::size_t count = (packet & 0x7fu) + 1u;
            if (count > pixelCount - destinationPixel) {
                return std::nullopt;
            }
            if ((packet & 0x80u) != 0u) {
                if (!copyPixel(destinationPixel)) {
                    return std::nullopt;
                }
                const std::size_t first =
                        destinationPixel * sourceBytesPerPixel;
                for (std::size_t index = 1u; index < count; ++index) {
                    std::copy_n(decoded.data() + first,
                                sourceBytesPerPixel,
                                decoded.data() +
                                        (destinationPixel + index) *
                                                sourceBytesPerPixel);
                }
            } else {
                for (std::size_t index = 0u; index < count; ++index) {
                    if (!copyPixel(destinationPixel + index)) {
                        return std::nullopt;
                    }
                }
            }
            destinationPixel += count;
        }
    }

    const bool topOrigin = (bytes[17] & 0x20u) != 0u;
    const bool rightOrigin = (bytes[17] & 0x10u) != 0u;
    for (std::size_t storedY = 0u; storedY < image.height; ++storedY) {
        const std::size_t y = topOrigin
                ? static_cast<std::size_t>(image.height - 1u) - storedY
                : storedY;
        for (std::size_t storedX = 0u; storedX < image.width; ++storedX) {
            const std::size_t x = rightOrigin
                    ? static_cast<std::size_t>(image.width - 1u) - storedX
                    : storedX;
            const std::size_t input =
                    (storedY * image.width + storedX) * sourceBytesPerPixel;
            const std::size_t output = (y * image.width + x) * 4u;
            if (grayscale) {
                image.pixels[output + 0u] = decoded[input];
                image.pixels[output + 1u] = decoded[input];
                image.pixels[output + 2u] = decoded[input];
                image.pixels[output + 3u] = 255u;
            } else {
                image.pixels[output + 0u] = decoded[input + 2u];
                image.pixels[output + 1u] = decoded[input + 1u];
                image.pixels[output + 2u] = decoded[input + 0u];
                image.pixels[output + 3u] = sourceBytesPerPixel == 4u
                        ? decoded[input + 3u] : 255u;
            }
        }
    }
    return image;
}

}  // namespace TgaFormat
