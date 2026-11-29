#include "engine/resources/plug_file_img.h"

#include <algorithm>
#include <array>

#include "engine/core/classic_buffer.h"
#include "engine/rendering/plug_image_dxt.h"

namespace {
u32 Word(const unsigned char *bytes) {
    return bytes[0] | (static_cast<u32>(bytes[1]) << 8u) |
            (static_cast<u32>(bytes[2]) << 16u) | (static_cast<u32>(bytes[3]) << 24u);
}

struct Level {
    u32 width, height, units, rowBytes, bytes;
};

bool Levels(const PlugImageLayout &layout, std::vector<Level> &levels, u32 &total) {
    const u32 blockBytes = PlugImageLayout::BlockBytes[layout.Format()];
    const u32 stride = blockBytes ? blockBytes : layout.ComponentByteCount();
    u32 width = layout.width, height = layout.height, depth = layout.VolumeDepth();
    total = 0u;
    for (u32 size = std::max(width, height); size != 0u; size >>= 1u) {
        const std::uint64_t columns = blockBytes ? (static_cast<std::uint64_t>(width) + 3u) / 4u
                : static_cast<std::uint64_t>(width) * layout.Components();
        const std::uint64_t rows = blockBytes ? (static_cast<std::uint64_t>(height) + 3u) / 4u : height;
        if (columns > UINT32_MAX || (rows && columns > UINT32_MAX / rows)) return false;
        const auto plane = columns * rows;
        if (depth && plane > UINT32_MAX / depth) return false;
        const auto units = plane * depth;
        if (stride && units > (UINT32_MAX - total) / stride) return false;
        const u32 bytes = static_cast<u32>(units * stride);
        levels.push_back({width, height, static_cast<u32>(units), static_cast<u32>(columns * stride), bytes});
        total += bytes;
        width = std::max(width >> 1u, 1u);
        height = std::max(height >> 1u, 1u);
        depth = std::max(depth >> 1u, 1u);
    }
    return !levels.empty();
}

unsigned char UnsignedBump(unsigned char value) {
    const int signedValue = value < 128u ? value : static_cast<int>(value) - 256;
    return static_cast<unsigned char>(std::clamp(signedValue + 127, 0, 255));
}
}

int CPlugFileDds::ImportFromBuffer(CClassicBuffer &buffer) {
    // DDS_ImportFromBuffer (008793c0), native default quality 3: no mip skip.
    // Lower-quality FID/folder skip policy is not part of this import profile.
    if (buffer.GetActualSize() <= 128u || buffer.GetActualSize() > UINT32_MAX) return 0;
    std::array<unsigned char, 128> header{};
    if (!buffer.ReadAll(header.data(), header.size())) return 0;
    const auto word = [&header](u32 index) { return Word(header.data() + index * 4u); };
    if (word(0) != 0x20534444u || word(1) != 124u) return 0;
    auto layout = NativeLayout();
    layout.width = word(4); layout.height = word(3);
    layout.depth = (word(2) & 0x800000u) ? word(6) : 1u;
    if (!layout.width || !layout.height || !layout.depth) return 0;
    const bool rgb = word(22) == 24u && word(23) == 0xff0000u &&
            word(24) == 0xff00u && word(25) == 0xffu;
    if (!(word(20) & 4u) && !rgb) return 0;
    const u32 fourCc = word(21);
    switch (fourCc) {
    case 0x31545844u: layout.flags = (layout.flags & 0xfffffe1fu) | 0x20u; break;
    case 0x33545844u: layout.flags = (layout.flags & 0xfffffa03u) | 0x70u; break;
    case 0x35545844u: layout.flags = (layout.flags & 0xfffffa03u) | 0xb0u; break;
    case 34u: layout.flags = (layout.flags & 0xfffffa03u) | 0xc8u; break;
    case 113u: layout.flags = (layout.flags & 0xfffffa03u) | 0xf0u; break;
    case 117u: layout.flags = (layout.flags & 0xfffffa03u) | 0x08u; break;
    case 0x32545844u: case 0x34545844u: return 0;
    default:
        if (!rgb) return 0;
        layout.flags = (layout.flags & 0xfffffa03u) | 0x0cu;
    }
    const bool compressed = PlugImageLayout::BlockBytes[layout.Format()] != 0u;
    if (compressed && ((layout.width & (layout.width - 1u)) || (layout.height & (layout.height - 1u)))) return 0;
    if (layout.depth > 1u) layout.flags |= 3u;
    std::vector<Level> levels;
    u32 fullBytes = 0u;
    if (!Levels(layout, levels, fullBytes)) return 0;
    u32 count = static_cast<u32>(levels.size()), headerBytes = fullBytes;
    if ((word(2) & 0x20000u) && word(7) && word(7) < count) {
        count = word(7);
        for (std::size_t i = count; i < levels.size(); ++i) headerBytes -= levels[i].bytes;
    }
    const auto payload = buffer.GetActualSize() - 128u;
    if (layout.Type() == 3u) {
        const bool single = payload < (static_cast<std::uint64_t>(fullBytes) + levels[0].bytes) / 2u;
        layout.flags = (layout.flags & ~0xf8000u) | (single ? 0x8000u : 0u);
    } else if (payload == 6ull * fullBytes) {
        layout.flags = (layout.flags & 0xfff07ffeu) | ((count & 31u) << 15u) | 2u;
    } else if (payload == fullBytes || payload == headerBytes) {
        layout.flags = (layout.flags & 0xfff07ffdu) | ((count & 31u) << 15u) | 1u;
    } else if (payload == 6ull * levels[0].bytes) {
        layout.flags = (layout.flags & 0xfff07ffcu) | 0x8002u;
    } else if (payload == levels[0].bytes) {
        layout.flags = (layout.flags & 0xfff07ffcu) | 0x8001u;
    } else return 0;
    const bool load = s_EnableLoadTexels || layout.Format() == 1u;
    if (load) layout.flags &= ~0x7800u;
    u32 extent = 0u;
    if (!layout.ByteCount(true, &extent) || (load && extent > payload)) return 0;
    // Native AllocatePixels reuses existing storage. Reject unsafe reuse rather
    // than copying beyond an old allocation; regeneration deletes it first.
    if (IsInSystemMemory()) {
        if (layout.width != Width() || layout.height != Height() || layout.depth != Depth() ||
            layout.Components() * layout.ComponentByteCount() != BytesPerPixel() ||
            extent != PixelBytes().size() || (load && extent != PixelDataByteSize())) return 0;
        nativeLayout_ = layout;
    } else SetNativeLayout(layout);
    if (!load) return 1;
    auto *pixels = static_cast<unsigned char *>(AllocatePixels());
    if (!pixels || !buffer.ReadAll(pixels, PixelDataByteSize())) return 0;
    if (layout.Format() == 1u) {
        bool alpha = false;
        for (u32 block = 0u; block < levels[0].units && !alpha; ++block) {
            const auto *p = pixels + block * 8u;
            const u32 first = p[0] | (static_cast<u32>(p[1]) << 8u);
            const u32 second = p[2] | (static_cast<u32>(p[3]) << 8u);
            if (first > second) continue;
            for (u32 byte = 4u; byte < 8u; ++byte)
                for (u32 shift = 0u; shift < 8u; shift += 2u) alpha = alpha || ((p[byte] >> shift) & 3u) == 3u;
        }
        layout.flags = (layout.flags & ~0x41cu) | (alpha ? 0x410u : 0xcu);
        // DXT1 alpha classification changes no compressed storage dimensions.
        nativeLayout_.flags = layout.flags;
    } else if (fourCc == 117u) {
        u32 offset = 0u;
        for (u32 mip = 0u; mip < layout.StoredMipLevels(); ++mip) {
            const auto &level = levels[mip];
            for (u32 row = 0u; row < std::max(level.height / 2u, 1u); ++row) {
                auto *top = pixels + offset + row * level.rowBytes;
                auto *bottom = pixels + offset + (level.height - 1u - row) * level.rowBytes;
                for (u32 x = 0u; x < level.width * 2u; x += 2u) {
                    const auto u = bottom[x], v = bottom[x + 1u];
                    bottom[x] = UnsignedBump(top[x]); bottom[x + 1u] = UnsignedBump(top[x + 1u]);
                    top[x] = UnsignedBump(u); top[x + 1u] = UnsignedBump(v);
                }
            }
            offset += level.bytes;
        }
    }
    if (compressed && layout.Type() <= 1u) {
        u32 offset = 0u;
        for (u32 mip = 0u; mip < layout.StoredMipLevels(); ++mip) {
            const auto &level = levels[mip];
            std::vector<unsigned char> bytes(pixels + offset, pixels + offset + level.bytes);
            if (!PlugImageDxtFlipVertical(&bytes, level.width, level.height, fourCc)) return 0;
            std::copy(bytes.begin(), bytes.end(), pixels + offset);
            offset += level.bytes;
        }
    }
    return 1;
}

int CPlugFileDds::CreateDefaultWhenImportFailed(void) {
    DeletePixels();
    auto layout = NativeLayout();
    layout.width = layout.height = 4u;
    layout.flags = (layout.flags & 0xfff07a00u) | 0x802du;
    SetNativeLayout(layout);
    auto *pixels = static_cast<unsigned char *>(AllocatePixels());
    if (!pixels) return 0;
    const u32 red565 = 31u << 11u;
    pixels[0] = static_cast<unsigned char>(red565);
    pixels[1] = static_cast<unsigned char>(red565 >> 8u);
    pixels[2] = pixels[3] = 0u;
    for (u32 y = 0u; y < 4u; ++y) {
        u32 indices = 0u;
        for (u32 x = 0u; x < 4u; ++x) indices |= ((x + y) & 1u) << (2u * x);
        pixels[4u + y] = static_cast<unsigned char>(indices);
    }
    return 1;
}
