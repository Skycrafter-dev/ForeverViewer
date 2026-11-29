#pragma once

// Image files kept encoded until their texels are needed. Probe reads,
// from headers and stream structure only, what DdsFormat::DecodeRgbaMipChain
// or TgaFormat::DecodeRgba would produce (whether they accept the file,
// and every level's size); HasNonOpaqueAlpha answers whether any texel
// they would decode has alpha below 255. Decode is the CPU decode itself,
// for references and tools: the renderer decodes on the GPU.

#include "format/materials/dds_image.h"
#include "format/materials/tga_image.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <optional>
#include <vector>

namespace EncodedTexture {

enum class Kind : std::uint8_t { None = 0u, Dds = 1u, Tga = 2u };

struct Level {
    std::uint32_t width = 0u;
    std::uint32_t height = 0u;
};

// Level 0 is the base; DDS files list their whole chain, TGA files one.
struct Info {
    Kind kind = Kind::None;
    std::vector<Level> levels;
};

namespace Detail {

inline std::uint32_t U32(const std::uint8_t *bytes) {
    return bytes[0] | (std::uint32_t(bytes[1]) << 8u) | (std::uint32_t(bytes[2]) << 16u) |
            (std::uint32_t(bytes[3]) << 24u);
}

constexpr std::uint32_t Dxt1 = 0x31545844u, Dxt3 = 0x33545844u, Dxt5 = 0x35545844u;

// The DDS layout DecodeRgbaMipChain accepts: per level its size and offset.
struct DdsLayout {
    std::uint32_t fourCc = 0u, pixelBytes = 0u, blockBytes = 0u;
    std::uint32_t masks[4]{};
    std::vector<Level> levels;
    std::vector<std::size_t> offsets;
};

inline std::optional<DdsLayout> Dds(const std::uint8_t *bytes, std::size_t size) {
    if (bytes == nullptr || size < 128u || U32(bytes) != 0x20534444u || U32(bytes + 4u) != 124u) return std::nullopt;
    DdsLayout layout;
    std::uint32_t width = U32(bytes + 16u), height = U32(bytes + 12u);
    const std::uint32_t mipCount = std::max(U32(bytes + 28u), 1u);
    layout.fourCc = U32(bytes + 84u);
    layout.pixelBytes = U32(bytes + 88u) / 8u;
    layout.blockBytes = layout.fourCc == Dxt1 ? 8u : (layout.fourCc == Dxt3 || layout.fourCc == Dxt5) ? 16u : 0u;
    for (int i = 0; i < 4; ++i) layout.masks[i] = U32(bytes + 92u + 4u * i);
    if (width == 0u || height == 0u ||
        (layout.blockBytes == 0u && layout.pixelBytes != 3u && layout.pixelBytes != 4u)) return std::nullopt;
    // Both decode paths refuse axes above 65535.
    if (width > 65535u || height > 65535u) return std::nullopt;
    std::size_t offset = 128u;
    for (std::uint32_t level = 0u; level < mipCount; ++level) {
        const std::size_t levelBytes = layout.blockBytes != 0u
                ? std::size_t((width + 3u) / 4u) * ((height + 3u) / 4u) * layout.blockBytes
                : std::size_t(width) * height * layout.pixelBytes;
        if (offset > size || levelBytes > size - offset) return std::nullopt;
        layout.levels.push_back({width, height});
        layout.offsets.push_back(offset);
        offset += levelBytes;
        width = std::max(width / 2u, 1u);
        height = std::max(height / 2u, 1u);
    }
    return layout;
}

// The TGA stream DecodeRgba accepts; `packets` gets (first texel, offset of
// the packet header from the pixel data) per run-length packet.
struct TgaLayout {
    std::uint32_t width = 0u, height = 0u, bytesPerPixel = 0u;
    bool grayscale = false, runLength = false;
    std::size_t pixelOffset = 0u;
};

inline std::optional<TgaLayout> Tga(const std::uint8_t *bytes, std::size_t size,
                                    std::vector<std::uint32_t> *packets = nullptr) {
    if (bytes == nullptr || size < 18u || bytes[1] != 0u) return std::nullopt;
    const unsigned type = bytes[2];
    TgaLayout layout;
    layout.grayscale = type == 3u || type == 11u;
    layout.runLength = type == 10u || type == 11u;
    if (!layout.grayscale && type != 2u && type != 10u) return std::nullopt;
    layout.width = bytes[12] | (std::uint32_t(bytes[13]) << 8u);
    layout.height = bytes[14] | (std::uint32_t(bytes[15]) << 8u);
    const unsigned bits = bytes[16];
    layout.bytesPerPixel = bits / 8u;
    if (layout.width == 0u || layout.height == 0u || bits % 8u != 0u ||
        (layout.grayscale ? layout.bytesPerPixel != 1u
                          : layout.bytesPerPixel != 3u && layout.bytesPerPixel != 4u)) return std::nullopt;
    const std::size_t pixels = std::size_t(layout.width) * layout.height;
    layout.pixelOffset = 18u + bytes[0];
    if (layout.pixelOffset > size) return std::nullopt;
    if (!layout.runLength) {
        if (pixels * layout.bytesPerPixel > size - layout.pixelOffset) return std::nullopt;
        return layout;
    }
    std::size_t source = layout.pixelOffset, pixel = 0u;
    while (pixel < pixels) {
        if (source >= size) return std::nullopt;
        const unsigned packet = bytes[source];
        const std::size_t count = (packet & 0x7fu) + 1u;
        if (count > pixels - pixel) return std::nullopt;
        const std::size_t payload = (packet & 0x80u) ? layout.bytesPerPixel : count * layout.bytesPerPixel;
        if (payload > size - source - 1u) return std::nullopt;
        if (packets != nullptr) {
            packets->push_back(static_cast<std::uint32_t>(pixel));
            packets->push_back(static_cast<std::uint32_t>(source - layout.pixelOffset));
        }
        source += 1u + payload;
        pixel += count;
    }
    return layout;
}

}  // namespace Detail

inline std::optional<Info> Probe(Kind kind, const std::uint8_t *bytes, std::size_t size) {
    Info info;
    info.kind = kind;
    if (kind == Kind::Dds) {
        const auto layout = Detail::Dds(bytes, size);
        if (!layout) return std::nullopt;
        info.levels = layout->levels;
        return info;
    }
    if (kind == Kind::Tga) {
        const auto layout = Detail::Tga(bytes, size);
        if (!layout) return std::nullopt;
        info.levels.push_back({layout->width, layout->height});
        return info;
    }
    return std::nullopt;
}

// Whether any decoded texel of any level has alpha below 255 (false for
// files Probe refuses).
inline bool HasNonOpaqueAlpha(Kind kind, const std::uint8_t *bytes, std::size_t size) {
    using namespace Detail;
    if (kind == Kind::Tga) {
        const auto layout = Detail::Tga(bytes, size);
        if (!layout || layout->grayscale || layout->bytesPerPixel != 4u) return false;
        const std::uint8_t *data = bytes + layout->pixelOffset;
        const std::size_t pixels = std::size_t(layout->width) * layout->height;
        if (!layout->runLength) {
            for (std::size_t pixel = 0u; pixel < pixels; ++pixel) {
                if (data[pixel * 4u + 3u] != 255u) return true;
            }
            return false;
        }
        std::size_t source = 0u, pixel = 0u;
        while (pixel < pixels) {
            const unsigned packet = data[source];
            const std::size_t count = (packet & 0x7fu) + 1u;
            const std::size_t stored = (packet & 0x80u) ? 1u : count;
            for (std::size_t index = 0u; index < stored; ++index) {
                if (data[source + 1u + index * 4u + 3u] != 255u) return true;
            }
            source += 1u + stored * 4u;
            pixel += count;
        }
        return false;
    }
    if (kind != Kind::Dds) return false;
    const auto layout = Detail::Dds(bytes, size);
    if (!layout) return false;
    if (layout->blockBytes == 0u) {
        const std::uint32_t mask = layout->masks[3];
        if (mask == 0u) return false;
        std::uint32_t shift = 0u;
        while (((mask >> shift) & 1u) == 0u) ++shift;
        const std::uint32_t maximum = mask >> shift;
        for (std::size_t level = 0u; level < layout->levels.size(); ++level) {
            const std::uint8_t *texel = bytes + layout->offsets[level];
            const std::size_t count = std::size_t(layout->levels[level].width) * layout->levels[level].height;
            for (std::size_t index = 0u; index < count; ++index, texel += layout->pixelBytes) {
                std::uint32_t value = texel[0] | (std::uint32_t(texel[1]) << 8u) | (std::uint32_t(texel[2]) << 16u);
                if (layout->pixelBytes == 4u) value |= std::uint32_t(texel[3]) << 24u;
                if ((((value & mask) >> shift) * 255u + maximum / 2u) / maximum != 255u) return true;
            }
        }
        return false;
    }
    for (std::size_t level = 0u; level < layout->levels.size(); ++level) {
        const std::uint32_t width = layout->levels[level].width, height = layout->levels[level].height;
        const std::uint32_t blocksX = (width + 3u) / 4u, blocksY = (height + 3u) / 4u;
        for (std::uint32_t by = 0u; by < blocksY; ++by) {
            for (std::uint32_t bx = 0u; bx < blocksX; ++bx) {
                const std::uint8_t *block = bytes + layout->offsets[level] +
                        (std::size_t(by) * blocksX + bx) * layout->blockBytes;
                const std::uint32_t rows = std::min(4u, height - by * 4u), columns = std::min(4u, width - bx * 4u);
                for (std::uint32_t row = 0u; row < rows; ++row) {
                    for (std::uint32_t column = 0u; column < columns; ++column) {
                        const std::uint32_t pixel = row * 4u + column;
                        if (layout->fourCc == Dxt1) {
                            const std::uint32_t first = block[0] | (block[1] << 8u);
                            const std::uint32_t second = block[2] | (block[3] << 8u);
                            if (first <= second && ((U32(block + 4u) >> (2u * pixel)) & 3u) == 3u) return true;
                        } else if (layout->fourCc == Dxt3) {
                            if (((block[pixel / 2u] >> (4u * (pixel & 1u))) & 15u) != 15u) return true;
                        } else {
                            const std::uint32_t a0 = block[0], a1 = block[1];
                            std::uint64_t indices = 0u;
                            for (int i = 0; i < 6; ++i) indices |= std::uint64_t(block[2 + i]) << (8u * i);
                            const std::uint32_t code = (indices >> (3u * pixel)) & 7u;
                            std::uint32_t alpha;
                            if (code == 0u) alpha = a0;
                            else if (code == 1u) alpha = a1;
                            else if (a0 > a1) alpha = ((7u - (code - 1u)) * a0 + (code - 1u) * a1) / 7u;
                            else if (code <= 5u) alpha = ((5u - (code - 1u)) * a0 + (code - 1u) * a1) / 5u;
                            else alpha = code == 6u ? 0u : 255u;
                            if (alpha != 255u) return true;
                        }
                    }
                }
            }
        }
    }
    return false;
}

// One decoded texel (RGBA, R in the low byte) of a DDS level, as
// DdsFormat's decode makes it, without decoding the rest.
inline std::uint32_t DdsTexel(const Detail::DdsLayout &layout, const std::uint8_t *bytes, std::size_t level,
                              std::uint32_t x, std::uint32_t y) {
    using namespace Detail;
    const std::uint32_t width = layout.levels[level].width;
    const std::uint8_t *data = bytes + layout.offsets[level];
    if (layout.blockBytes == 0u) {
        const std::uint8_t *texel = data + (std::size_t(y) * width + x) * layout.pixelBytes;
        std::uint32_t value = texel[0] | (std::uint32_t(texel[1]) << 8u) | (std::uint32_t(texel[2]) << 16u);
        if (layout.pixelBytes == 4u) value |= std::uint32_t(texel[3]) << 24u;
        std::uint32_t rgba = 0u;
        for (int channel = 0; channel < 4; ++channel) {
            const std::uint32_t mask = layout.masks[channel];
            std::uint32_t component = channel == 3 ? 255u : 0u;
            if (mask != 0u) {
                std::uint32_t shift = 0u;
                while (((mask >> shift) & 1u) == 0u) ++shift;
                const std::uint32_t maximum = mask >> shift;
                component = (((value & mask) >> shift) * 255u + maximum / 2u) / maximum;
            }
            rgba |= (component & 255u) << (8u * channel);
        }
        return rgba;
    }
    const std::uint32_t blocksX = (width + 3u) / 4u;
    const std::uint8_t *block = data + (std::size_t(y / 4u) * blocksX + x / 4u) * layout.blockBytes;
    const std::uint32_t pixel = (y % 4u) * 4u + (x % 4u);
    const std::uint8_t *color = block + (layout.fourCc == Dxt1 ? 0u : 8u);
    const std::uint32_t first = color[0] | (color[1] << 8u), second = color[2] | (color[3] << 8u);
    const auto rgb565 = [](std::uint32_t value, std::uint32_t out[3]) {
        out[0] = (((value >> 11u) & 31u) * 255u + 15u) / 31u;
        out[1] = (((value >> 5u) & 63u) * 255u + 31u) / 63u;
        out[2] = ((value & 31u) * 255u + 15u) / 31u;
    };
    std::uint32_t c0[3], c1[3], out[4];
    rgb565(first, c0);
    rgb565(second, c1);
    const std::uint32_t index = (U32(color + 4u) >> (2u * pixel)) & 3u;
    out[3] = 255u;
    if (first > second || layout.fourCc != Dxt1) {
        for (int c = 0; c < 3; ++c) {
            out[c] = index == 0u ? c0[c] : index == 1u ? c1[c] : index == 2u ? (2u * c0[c] + c1[c]) / 3u
                                                                            : (c0[c] + 2u * c1[c]) / 3u;
        }
    } else {
        for (int c = 0; c < 3; ++c) {
            out[c] = index == 0u ? c0[c] : index == 1u ? c1[c] : index == 2u ? (c0[c] + c1[c]) / 2u : 0u;
        }
        if (index == 3u) out[3] = 0u;
    }
    if (layout.fourCc == Dxt3) {
        out[3] = ((block[pixel / 2u] >> (4u * (pixel & 1u))) & 15u) * 17u;
    } else if (layout.fourCc == Dxt5) {
        const std::uint32_t a0 = block[0], a1 = block[1];
        std::uint64_t indices = 0u;
        for (int i = 0; i < 6; ++i) indices |= std::uint64_t(block[2 + i]) << (8u * i);
        const std::uint32_t code = (indices >> (3u * pixel)) & 7u;
        if (code == 0u) out[3] = a0;
        else if (code == 1u) out[3] = a1;
        else if (a0 > a1) out[3] = ((7u - (code - 1u)) * a0 + (code - 1u) * a1) / 7u;
        else if (code <= 5u) out[3] = ((5u - (code - 1u)) * a0 + (code - 1u) * a1) / 5u;
        else out[3] = code == 6u ? 0u : 255u;
    }
    return (out[0] & 255u) | ((out[1] & 255u) << 8u) | ((out[2] & 255u) << 16u) | ((out[3] & 255u) << 24u);
}

// DecodedBytes of a DDS whose layout the caller parsed once (Detail::Dds),
// decoding each texel the bytes touch once.
inline void DecodedDdsBytes(const Detail::DdsLayout &layout, const std::uint8_t *bytes, std::size_t level,
                            std::size_t offset, std::size_t count, std::uint8_t *out) {
    if (level >= layout.levels.size()) return;
    const std::uint32_t width = layout.levels[level].width;
    std::size_t decodedTexel = ~std::size_t(0);
    std::uint32_t rgba = 0u;
    for (std::size_t index = 0u; index < count; ++index) {
        const std::size_t byte = offset + index;
        const std::size_t texel = byte / 4u;
        if (texel != decodedTexel) {
            rgba = DdsTexel(layout, bytes, level, static_cast<std::uint32_t>(texel % width),
                            static_cast<std::uint32_t>(texel / width));
            decodedTexel = texel;
        }
        out[index] = static_cast<std::uint8_t>(rgba >> (8u * (byte % 4u)));
    }
}

// The decoded RGBA bytes of level `level` (level 0: the base) at byte
// `offset`, `count` bytes, without decoding the whole image when it is a
// DDS (a TGA decodes once into `tga`, which the caller keeps across calls).
inline void DecodedBytes(Kind kind, const std::uint8_t *bytes, std::size_t size, std::size_t level,
                         std::size_t offset, std::size_t count, std::uint8_t *out,
                         std::optional<TgaFormat::RgbaImage> *tga) {
    if (kind == Kind::Tga) {
        if (!*tga) *tga = TgaFormat::DecodeRgba(bytes, size);
        if (*tga) std::memcpy(out, (*tga)->pixels.data() + offset, count);
        return;
    }
    const auto layout = Detail::Dds(bytes, size);
    if (layout) DecodedDdsBytes(*layout, bytes, level, offset, count, out);
}

// The CPU decode (references and tools): DDS chains, or the one TGA level.
inline std::optional<std::vector<TgaFormat::RgbaImage>> Decode(Kind kind, const std::uint8_t *bytes,
                                                              std::size_t size) {
    if (kind == Kind::Dds) return DdsFormat::DecodeRgbaMipChain(bytes, size);
    if (kind == Kind::Tga) {
        auto image = TgaFormat::DecodeRgba(bytes, size);
        if (!image) return std::nullopt;
        std::vector<TgaFormat::RgbaImage> levels;
        levels.push_back(std::move(*image));
        return levels;
    }
    return std::nullopt;
}

}  // namespace EncodedTexture
