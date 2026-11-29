#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>

namespace NativeBitmapOpacityDetail {

inline bool ReadU16(const unsigned char *bytes, std::size_t byteCount,
                    std::size_t offset, std::uint16_t *out) {
  if (bytes == nullptr || out == nullptr || offset > byteCount ||
      byteCount - offset < 2u) {
    return false;
  }
  *out = static_cast<std::uint16_t>(bytes[offset]) |
         static_cast<std::uint16_t>(bytes[offset + 1u]) << 8u;
  return true;
}

inline bool ReadU32(const unsigned char *bytes, std::size_t byteCount,
                    std::size_t offset, std::uint32_t *out) {
  if (bytes == nullptr || out == nullptr || offset > byteCount ||
      byteCount - offset < 4u) {
    return false;
  }
  *out = static_cast<std::uint32_t>(bytes[offset]) |
         static_cast<std::uint32_t>(bytes[offset + 1u]) << 8u |
         static_cast<std::uint32_t>(bytes[offset + 2u]) << 16u |
         static_cast<std::uint32_t>(bytes[offset + 3u]) << 24u;
  return true;
}

inline bool CheckedMultiply(std::size_t left, std::size_t right,
                            std::size_t *out) {
  if (out == nullptr ||
      (left != 0u && right > std::numeric_limits<std::size_t>::max() / left)) {
    return false;
  }
  *out = left * right;
  return true;
}

inline bool CheckedAdd(std::size_t left, std::size_t right, std::size_t *out) {
  if (out == nullptr ||
      right > std::numeric_limits<std::size_t>::max() - left) {
    return false;
  }
  *out = left + right;
  return true;
}

} // namespace NativeBitmapOpacityDetail

// Reproduces the native CPlugFileDds format/BC1-content input to
// CPlugFileImg::BlendFromOpacityMap for one effective top mip. Unsupported
// DDS layouts remain unknown rather than being inferred from decoded pixels.
inline std::optional<bool>
NativeDdsBlendFromOpacityEligible(const unsigned char *bytes,
                                  std::size_t byteCount,
                                  std::uint32_t firstMip = 0u) {
  using namespace NativeBitmapOpacityDetail;
  constexpr std::uint32_t DdsMagic = 0x20534444u;
  constexpr std::uint32_t PixelFormatFourCc = 0x4u;
  constexpr std::uint32_t PixelFormatRgb = 0x40u;
  constexpr std::uint32_t Dxt1 = 0x31545844u;
  constexpr std::uint32_t Dxt2 = 0x32545844u;
  constexpr std::uint32_t Dxt3 = 0x33545844u;
  constexpr std::uint32_t Dxt4 = 0x34545844u;
  constexpr std::uint32_t Dxt5 = 0x35545844u;
  constexpr std::uint32_t CubemapOrVolume = 0x00200200u;

  std::uint32_t magic = 0u;
  std::uint32_t headerSize = 0u;
  std::uint32_t width = 0u;
  std::uint32_t height = 0u;
  std::uint32_t depth = 0u;
  std::uint32_t mipCount = 0u;
  std::uint32_t pixelFormatSize = 0u;
  std::uint32_t pixelFormatFlags = 0u;
  std::uint32_t format = 0u;
  std::uint32_t rgbBits = 0u;
  std::uint32_t redMask = 0u;
  std::uint32_t greenMask = 0u;
  std::uint32_t blueMask = 0u;
  std::uint32_t caps2 = 0u;
  if (byteCount < 128u || !ReadU32(bytes, byteCount, 0u, &magic) ||
      !ReadU32(bytes, byteCount, 4u, &headerSize) ||
      !ReadU32(bytes, byteCount, 12u, &height) ||
      !ReadU32(bytes, byteCount, 16u, &width) ||
      !ReadU32(bytes, byteCount, 24u, &depth) ||
      !ReadU32(bytes, byteCount, 28u, &mipCount) ||
      !ReadU32(bytes, byteCount, 76u, &pixelFormatSize) ||
      !ReadU32(bytes, byteCount, 80u, &pixelFormatFlags) ||
      !ReadU32(bytes, byteCount, 84u, &format) ||
      !ReadU32(bytes, byteCount, 88u, &rgbBits) ||
      !ReadU32(bytes, byteCount, 92u, &redMask) ||
      !ReadU32(bytes, byteCount, 96u, &greenMask) ||
      !ReadU32(bytes, byteCount, 100u, &blueMask) ||
      !ReadU32(bytes, byteCount, 112u, &caps2) || magic != DdsMagic ||
      headerSize != 124u || pixelFormatSize != 32u || width == 0u ||
      height == 0u || depth > 1u || (caps2 & CubemapOrVolume) != 0u) {
    return std::nullopt;
  }

  enum class Layout { Dxt1, Dxt3, Dxt5, Rgb24, Format34, Format113, Format117 };
  Layout layout;
  std::size_t unitBytes = 0u;
  bool blockCompressed = false;
  if ((pixelFormatFlags & PixelFormatFourCc) != 0u) {
    if (format == Dxt1) {
      layout = Layout::Dxt1;
      unitBytes = 8u;
      blockCompressed = true;
    } else if (format == Dxt3) {
      layout = Layout::Dxt3;
      unitBytes = 16u;
      blockCompressed = true;
    } else if (format == Dxt5) {
      layout = Layout::Dxt5;
      unitBytes = 16u;
      blockCompressed = true;
    } else if (format == Dxt2 || format == Dxt4) {
      return std::nullopt;
    } else if (format == 34u) {
      layout = Layout::Format34;
      unitBytes = 4u;
    } else if (format == 113u) {
      layout = Layout::Format113;
      unitBytes = 8u;
    } else if (format == 117u) {
      layout = Layout::Format117;
      unitBytes = 2u;
    } else {
      return std::nullopt;
    }
  } else if ((pixelFormatFlags & PixelFormatRgb) != 0u && rgbBits == 24u &&
             redMask == 0x00ff0000u && greenMask == 0x0000ff00u &&
             blueMask == 0x000000ffu) {
    layout = Layout::Rgb24;
    unitBytes = 3u;
  } else {
    return std::nullopt;
  }

  mipCount = mipCount == 0u ? 1u : mipCount;
  std::uint32_t maximumMipCount = 1u;
  for (std::uint32_t extent = width > height ? width : height; extent > 1u;
       extent >>= 1u) {
    ++maximumMipCount;
  }
  if (mipCount > maximumMipCount || firstMip >= mipCount) {
    return std::nullopt;
  }
  std::size_t offset = 128u;
  std::size_t selectedOffset = 0u;
  std::size_t selectedSize = 0u;
  std::uint32_t mipWidth = width;
  std::uint32_t mipHeight = height;
  for (std::uint32_t mip = 0u; mip < mipCount; ++mip) {
    std::size_t units = 0u;
    if (blockCompressed) {
      std::size_t paddedWidth = 0u;
      std::size_t paddedHeight = 0u;
      if (!CheckedAdd(static_cast<std::size_t>(mipWidth), 3u, &paddedWidth) ||
          !CheckedAdd(static_cast<std::size_t>(mipHeight), 3u, &paddedHeight)) {
        return std::nullopt;
      }
      const std::size_t blocksWide = paddedWidth / 4u;
      const std::size_t blocksHigh = paddedHeight / 4u;
      if (!CheckedMultiply(blocksWide, blocksHigh, &units)) {
        return std::nullopt;
      }
    } else if (!CheckedMultiply(mipWidth, mipHeight, &units)) {
      return std::nullopt;
    }
    std::size_t levelBytes = 0u;
    std::size_t nextOffset = 0u;
    if (!CheckedMultiply(units, unitBytes, &levelBytes) ||
        !CheckedAdd(offset, levelBytes, &nextOffset) ||
        nextOffset > byteCount) {
      return std::nullopt;
    }
    if (mip == firstMip) {
      selectedOffset = offset;
      selectedSize = levelBytes;
    }
    offset = nextOffset;
    mipWidth = mipWidth > 1u ? mipWidth / 2u : 1u;
    mipHeight = mipHeight > 1u ? mipHeight / 2u : 1u;
  }

  if (layout == Layout::Dxt3 || layout == Layout::Dxt5 ||
      layout == Layout::Format113) {
    return true;
  }
  if (layout != Layout::Dxt1) {
    return false;
  }
  // The level loop above bounded every block of the selected level. A
  // three-colour block is transparent where any 2-bit selector is 3.
  for (std::size_t block = selectedOffset;
       block < selectedOffset + selectedSize; block += 8u) {
    const unsigned char *entry = bytes + block;
    const std::uint32_t color0 = entry[0] | (entry[1] << 8u);
    const std::uint32_t color1 = entry[2] | (entry[3] << 8u);
    if (color0 > color1) continue;
    const std::uint32_t selectors =
        static_cast<std::uint32_t>(entry[4]) |
        (static_cast<std::uint32_t>(entry[5]) << 8u) |
        (static_cast<std::uint32_t>(entry[6]) << 16u) |
        (static_cast<std::uint32_t>(entry[7]) << 24u);
    if ((selectors & (selectors >> 1u) & 0x55555555u) != 0u) {
      return true;
    }
  }
  return false;
}

// Reproduces the native CPlugFileTga format input to
// CPlugFileImg::BlendFromOpacityMap. Data length is validated so malformed
// headers cannot manufacture a known classification.
inline std::optional<bool>
NativeTgaBlendFromOpacityEligible(const unsigned char *bytes,
                                  std::size_t byteCount) {
  using namespace NativeBitmapOpacityDetail;
  if (bytes == nullptr || byteCount < 18u) {
    return std::nullopt;
  }
  const std::uint8_t idLength = bytes[0u];
  const std::uint8_t colorMapType = bytes[1u];
  const std::uint8_t imageType = bytes[2u];
  const std::uint8_t colorMapEntryBits = bytes[7u];
  const std::uint8_t pixelBits = bytes[16u];
  const std::uint8_t descriptor = bytes[17u];
  std::uint16_t colorMapLength = 0u;
  std::uint16_t width = 0u;
  std::uint16_t height = 0u;
  if (!ReadU16(bytes, byteCount, 5u, &colorMapLength) ||
      !ReadU16(bytes, byteCount, 12u, &width) ||
      !ReadU16(bytes, byteCount, 14u, &height) || colorMapType > 1u ||
      pixelBits == 0u || pixelBits > 32u ||
      ((descriptor & 0x0fu) != 0u && (descriptor & 0x0fu) != 8u) ||
      (descriptor & 0xd0u) != 0u || width == 0u || height == 0u) {
    return std::nullopt;
  }
  const bool runLength = imageType >= 9u && imageType <= 11u;
  const std::uint8_t baseType =
      runLength ? static_cast<std::uint8_t>(imageType - 8u) : imageType;
  if (baseType < 1u || baseType > 3u) {
    return std::nullopt;
  }

  std::size_t sourcePixelBytes = 0u;
  bool eligible = false;
  if (baseType == 1u) {
    if (colorMapType != 1u || pixelBits != 8u || colorMapLength == 0u ||
        (colorMapEntryBits != 15u && colorMapEntryBits != 16u &&
         colorMapEntryBits != 24u && colorMapEntryBits != 32u)) {
      return std::nullopt;
    }
    sourcePixelBytes = 1u;
  } else if (baseType == 2u) {
    if (colorMapType != 0u || (pixelBits != 15u && pixelBits != 16u &&
                               pixelBits != 24u && pixelBits != 32u)) {
      return std::nullopt;
    }
    sourcePixelBytes = (pixelBits + 7u) / 8u;
    eligible = pixelBits == 32u;
  } else {
    if (colorMapType != 0u || pixelBits != 8u) {
      return std::nullopt;
    }
    sourcePixelBytes = 1u;
  }

  std::size_t paletteBytes = 0u;
  if (colorMapType == 1u &&
      !CheckedMultiply(colorMapLength, (colorMapEntryBits + 7u) / 8u,
                       &paletteBytes)) {
    return std::nullopt;
  }
  std::size_t offset = 0u;
  if (!CheckedAdd(18u, idLength, &offset) ||
      !CheckedAdd(offset, paletteBytes, &offset) || offset > byteCount) {
    return std::nullopt;
  }
  std::size_t pixelCount = 0u;
  if (!CheckedMultiply(width, height, &pixelCount)) {
    return std::nullopt;
  }
  if (!runLength) {
    std::size_t pixelBytes = 0u;
    std::size_t end = 0u;
    if (!CheckedMultiply(pixelCount, sourcePixelBytes, &pixelBytes) ||
        !CheckedAdd(offset, pixelBytes, &end) || end > byteCount) {
      return std::nullopt;
    }
    return eligible;
  }

  std::size_t decodedPixels = 0u;
  while (decodedPixels < pixelCount) {
    if (offset >= byteCount) {
      return std::nullopt;
    }
    const std::uint8_t packet = bytes[offset++];
    const std::size_t count = (packet & 0x7fu) + 1u;
    if (count > pixelCount - decodedPixels) {
      return std::nullopt;
    }
    const std::size_t storedPixels = (packet & 0x80u) != 0u ? 1u : count;
    std::size_t storedBytes = 0u;
    std::size_t end = 0u;
    if (!CheckedMultiply(storedPixels, sourcePixelBytes, &storedBytes) ||
        !CheckedAdd(offset, storedBytes, &end) || end > byteCount) {
      return std::nullopt;
    }
    offset = end;
    decodedPixels += count;
  }
  return eligible;
}
