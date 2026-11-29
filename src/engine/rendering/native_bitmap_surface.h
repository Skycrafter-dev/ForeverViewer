#pragma once

#include "engine/rendering/plug_image_layout.h"

#include <cstring>
#include <initializer_list>

namespace NativeBitmapSurface {

enum class Format : std::uint32_t {
    Unknown = 0, Rgb8 = 20, Argb8 = 21, Xrgb8 = 22, Rgb565 = 23,
    Xrgb1555 = 24, Argb1555 = 25, Argb4444 = 26, A8 = 28,
    Abgr2101010 = 31, Gr1616 = 34, P8 = 41, L8 = 50, Al88 = 51,
    Vu88 = 60, Lvu655 = 61, Xlvu8888 = 62, Qwvu8888 = 63, Vu1616 = 64, Awvu2101010 = 67, L16 = 81, Cxvu88 = 117
};

inline std::uint32_t PixelBytes(Format format) {
    switch (format) {
    case Format::Rgb8: return 3u;
    case Format::Argb8: case Format::Xrgb8: case Format::Abgr2101010:
    case Format::Gr1616: case Format::Qwvu8888: case Format::Vu1616:
    case Format::Awvu2101010: return 4u;
    case Format::Rgb565: case Format::Xrgb1555: case Format::Argb1555:
    case Format::Argb4444: case Format::Al88: case Format::Vu88: case Format::L16: return 2u;
    case Format::A8: case Format::L8: return 1u;
    default: return 0u;
    }
}

inline bool StaticUsage(std::uint32_t usage) {
    return usage <= 1u || usage == 10u || usage == 20u || usage == 27u || usage == 28u;
}

// 00963e80, uncompressed color and height/precomputed-vector candidates.
// Device support is separate from ordering; a failed candidate is not a conversion.
template<class Supported>
Format Select(const PlugImageLayout &image, std::uint32_t flags4c,
              std::uint32_t flags50, std::uint32_t viewportDepth, Supported supported) {
    using F = Format;
    const auto first = [&](std::initializer_list<F> candidates) {
        for (const auto format : candidates) if (supported(format)) return format;
        return F::Unknown;
    };
    if (image.Format() != 0u && image.Format() != 6u) return F::Unknown;
    const auto depth = (flags4c >> 16u) & 3u;
    const bool reduced = (depth == 0u ? viewportDepth : depth == 1u ? 16u : 32u) == 16u;
    const auto usage = flags4c & 255u, components = image.Components();
    if (components < 1u || components > 4u) return F::Unknown;
    if (usage <= 1u) {
        if (components == 1u) {
            if (image.Format() == 6u && supported(F::L16)) return F::L16;
            return reduced ? first({F::L8, F::Xrgb1555, F::Rgb565}) : first({F::L8, F::Rgb8, F::Xrgb8});
        }
        if (components == 2u) return first({F::Gr1616});
        if (components == 3u) return reduced ? first({F::Rgb565, F::Xrgb1555, F::Rgb8, F::Xrgb8})
                                            : first({F::Rgb8, F::Xrgb8, F::Rgb565, F::Xrgb1555});
        if (flags4c & 0x200000u) return reduced ? first({F::Argb1555, F::Argb4444, F::Argb8})
                                                             : first({F::Argb8, F::Argb1555, F::Argb4444});
        if (reduced) return first({F::Argb4444, F::Argb1555, F::Argb8});
        if (flags50 & 0x20000000u) return first({F::Qwvu8888, F::Argb8, F::Argb4444, F::Argb1555});
        return first({F::Argb8, F::Argb4444, F::Argb1555});
    }
    if (usage == 19u || usage == 20u || usage == 26u || usage == 27u || usage == 28u) return first({F::Argb8});
    if (usage == 2u || usage == 4u) {
        if (components == 1u) return reduced ? first({F::Vu88, F::Lvu655}) : first({F::Vu1616, F::Awvu2101010, F::Vu88});
        return reduced ? first({F::Lvu655, F::Xlvu8888}) : first({F::Xlvu8888, F::Lvu655});
    }
    if (usage == 8u || usage == 16u) return first({F::Xrgb8, F::Argb8});
    if (usage == 9u) return first({F::P8, F::Xrgb8, F::Argb8});
    if (usage == 6u || usage == 11u) {
        if (flags50 & 0x40000000u) return reduced ? first({F::Cxvu88, F::Vu88, F::Vu1616, F::Awvu2101010, F::Qwvu8888})
                : first({F::Vu1616, F::Awvu2101010, F::Cxvu88, F::Vu88, F::Qwvu8888});
        if (flags50 & 0x20000000u) return first({F::Vu1616, F::Gr1616, F::Awvu2101010, F::Abgr2101010,
                                              F::Cxvu88, F::Vu88, F::Qwvu8888, F::Xrgb8});
        return first({F::Gr1616, F::Abgr2101010, F::Xrgb8});
    }
    if (usage != 5u && usage != 10u) return F::Unknown;
    const bool wide = usage == 5u || image.ComponentByteCount() > 1u;
    if (flags50 & 0x40000000u) return wide ? first({F::Awvu2101010, F::Qwvu8888})
                                                     : first({F::Qwvu8888, F::Awvu2101010});
    if (components == 4u) return wide ? first({F::Abgr2101010, F::Argb8}) : first({F::Argb8, F::Abgr2101010});
    return wide ? first({F::Abgr2101010, F::Xrgb8, F::Argb8}) : first({F::Xrgb8, F::Argb8});
}

inline std::uint32_t Word(const unsigned char *bytes) { return bytes[0] | (std::uint32_t(bytes[1]) << 8u); }
inline void Store(unsigned char *bytes, std::uint32_t value, unsigned count) {
    for (unsigned i = 0u; i < count; ++i) bytes[i] = static_cast<unsigned char>(value >> (8u * i));
}

// 00964880 writes into a locked surface. Padding and unused X/W bytes stay untouched.
// Reject combinations whose native loop reads beyond a source pixel.
inline bool Convert(Format format, std::uint32_t usage, const PlugImageLayout &image,
                    const unsigned char *source, std::size_t sourceSize,
                    unsigned char *destination, std::size_t destinationSize, std::size_t pitch) {
    const auto components = image.Components(), componentBytes = image.ComponentByteCount();
    const auto stride = components * componentBytes, outputStride = PixelBytes(format);
    if ((image.Format() != 0u && image.Format() != 6u) || components < 1u || components > 4u ||
        !source || !destination || !image.width || !image.height || !outputStride || image.Type() != 1u ||
        image.height > sourceSize / (std::uint64_t(image.width) * stride) ||
        std::uint64_t(image.width) * outputStride > pitch || pitch > destinationSize / image.height) return false;
    unsigned required = 1u;
    switch (format) {
    case Format::Rgb8: if (components != 3u || componentBytes != 1u) return false; required = 3u; break;
    case Format::Argb8: required = componentBytes == 2u ? 8u : components == 4u ? 4u : 1u; break;
    case Format::Xrgb8: required = components == 3u ? 3u * componentBytes : 1u; break;
    case Format::Rgb565: case Format::Xrgb1555: required = components == 3u ? 3u : 1u; break;
    case Format::Argb1555: case Format::Argb4444: case Format::Gr1616: case Format::Vu1616: required = 4u; break;
    case Format::Abgr2101010: case Format::Awvu2101010: required = 6u; break;
    case Format::A8: case Format::L8: required = componentBytes; break;
    case Format::Al88: required = components == 2u && componentBytes == 1u ? 2u : 1u; break;
    case Format::Vu88: required = 2u; break;
    case Format::Qwvu8888: required = components == 3u ? 3u * componentBytes : 4u; break;
    case Format::L16: required = components == 1u && componentBytes == 2u ? 2u : 1u; break;
    default: return false;
    }
    if (stride < required) return false;
    const auto roundedByte = [](const unsigned char *p) { return std::min(Word(p) + 127u, 65535u) >> 8u; };
    const auto signedByte = [](unsigned char value) { return static_cast<unsigned char>(std::min(int(value) - 127, 127)); };
    for (std::uint32_t y = 0u; y < image.height; ++y) {
        auto *out = destination + y * pitch;
        for (std::uint32_t x = 0u; x < image.width; ++x, source += stride, out += outputStride) {
            switch (format) {
            case Format::Rgb8: std::memcpy(out, source, 3u); break;
            case Format::Argb8:
                if (componentBytes == 2u) {
                    out[0] = roundedByte(source + 4u); out[1] = roundedByte(source + 2u);
                    out[2] = roundedByte(source); out[3] = roundedByte(source + 6u);
                } else if (components == 4u) std::memcpy(out, source, 4u);
                else { out[0] = out[1] = out[2] = 255u; out[3] = source[0]; }
                break;
            case Format::Xrgb8:
                if (components == 3u) {
                    if (componentBytes == 1u) std::memcpy(out, source, 3u);
                    else { out[0] = roundedByte(source + 4u); out[1] = roundedByte(source + 2u); out[2] = roundedByte(source); }
                } else out[0] = out[1] = out[2] = source[0];
                break;
            case Format::Rgb565: case Format::Xrgb1555: {
                const auto b = source[0], g = source[components == 3u ? 1u : 0u], r = source[components == 3u ? 2u : 0u];
                Store(out, format == Format::Rgb565 ? (b >> 3u) | ((g & 0xfcu) << 3u) | ((r & 0xf8u) << 8u)
                                                   : (b >> 3u) | ((g & 0xf8u) << 2u) | ((r & 0xf8u) << 7u), 2u);
                break;
            }
            case Format::Argb1555:
                Store(out, (source[0] >> 3u) | ((source[1] & 0xf8u) << 2u) | ((source[2] & 0xf8u) << 7u) | ((source[3] & 0x80u) << 8u), 2u); break;
            case Format::Argb4444:
                Store(out, (source[0] >> 4u) | (source[1] & 0xf0u) | ((source[2] & 0xf0u) << 4u) | ((source[3] & 0xf0u) << 8u), 2u); break;
            case Format::A8: case Format::L8: out[0] = componentBytes == 1u ? source[0] : roundedByte(source); break;
            case Format::Abgr2101010: case Format::Awvu2101010: {
                std::uint32_t packed = 0u;
                for (unsigned c = 0u; c < 3u; ++c) {
                    const auto value = format == Format::Abgr2101010 ? (std::min(Word(source + 2u * c) + 31u, 65535u) >> 6u)
                        : static_cast<std::uint32_t>(std::clamp((int(Word(source + 2u * c)) - 32767) / 64, -512, 511)) & 1023u;
                    packed |= value << (10u * c);
                }
                Store(out, packed, 4u); break;
            }
            case Format::Gr1616: std::memcpy(out, source, 4u); break;
            case Format::Al88:
                if (components == 2u && componentBytes == 1u) std::memcpy(out, source, 2u);
                else { out[0] = (usage & 255u) == 1u ? source[0] : 0u; out[1] = (usage & 255u) == 1u ? 255u : source[0]; }
                break;
            case Format::Vu88: out[0] = signedByte(source[0]); out[1] = signedByte(source[1]); break;
            case Format::Qwvu8888:
                if (components == 3u && componentBytes == 2u) {
                    for (unsigned c = 0u; c < 3u; ++c) out[c] = static_cast<unsigned char>(std::clamp((int(Word(source + 2u * c)) - 32767) / 256, -127, 127));
                } else {
                    out[0] = signedByte(source[2]); out[1] = signedByte(source[1]); out[2] = signedByte(source[0]);
                    out[3] = components == 3u ? 0u : signedByte(source[3]);
                }
                break;
            case Format::Vu1616:
                Store(out, Word(source) - 32767u, 2u); Store(out + 2u, Word(source + 2u) - 32767u, 2u); break;
            case Format::L16:
                if (components == 1u && componentBytes == 2u) std::memcpy(out, source, 2u);
                else { out[0] = 0u; out[1] = source[0]; } break;
            default: return false;
            }
        }
    }
    return true;
}

// 00845560, one initialized RGB level of ComputeNorm0YZX_From_XYZ.
inline void NormalRgbToBgra(const unsigned char *source, unsigned char *destination, std::size_t pixels) {
    for (std::size_t i = 0u; i < pixels; ++i) {
        destination[4u * i] = source[3u * i]; destination[4u * i + 1u] = source[3u * i + 1u];
        destination[4u * i + 2u] = 0u; destination[4u * i + 3u] = source[3u * i + 2u];
    }
}

} // namespace NativeBitmapSurface
