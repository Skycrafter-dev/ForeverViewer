#include "engine/resources/plug_file_img.h"

#include <algorithm>
#include <new>
#include <utility>
#include "engine/core/classic_buffer.h"

namespace {
struct TgaHeader {
    u32 width = 0u, height = 0u, sourceComponents = 0u;
};

bool Header(const unsigned char *bytes, std::size_t byteCount, TgaHeader &header) {
    // GxImage::ImportTga (00a6acb0) only initializes uncompressed pixels.
    // Palette, RLE and 15-bit inputs leave native storage uninitialized.
    if (!bytes || byteCount < 18u || bytes[1] > 1u ||
        bytes[16] == 0u || bytes[16] > 32u || (bytes[17] & 0xd0u) != 0u ||
        ((bytes[17] & 15u) != 0u && (bytes[17] & 15u) != 8u)) return false;
    header.width = bytes[12] | (static_cast<unsigned>(bytes[13]) << 8u);
    header.height = bytes[14] | (static_cast<unsigned>(bytes[15]) << 8u);
    header.sourceComponents = bytes[2] == 3u ? 1u : bytes[16] / 8u;
    if (!header.width || !header.height || (bytes[2] != 2u && bytes[2] != 3u) ||
        (bytes[2] == 2u && bytes[16] != 16u && bytes[16] != 24u && bytes[16] != 32u)) return false;
    return true;
}
}

int CPlugFileTga::ImportFromBuffer(CClassicBuffer &buffer) {
    std::array<unsigned char, 18> headerBytes{};
    if (!buffer.ReadAll(headerBytes.data(), headerBytes.size())) return 0;
    TgaHeader header;
    if (!Header(headerBytes.data(), headerBytes.size(), header)) return 0;
    if (!s_EnableLoadTexels && (header.sourceComponents == 1u || headerBytes[16] < 32u)) {
        // 00a6acb0 returns before skipping the ID or allocating pixels. 32-bit
        // color images still load texels to classify alpha; grayscale is
        // normalized to eight bits regardless of its advertised header depth.
        auto layout = NativeLayout();
        if (layout.Type() != 1u || layout.depth != 1u) return 0;
        const u32 components = header.sourceComponents == 2u ? 3u : header.sourceComponents;
        layout.width = header.width; layout.height = header.height;
        layout.flags = (layout.flags & 0xfff07e03u) | 0x8000u | (components << 2u);
        DeletePixels();
        SetNativeLayout(layout);
        return 1;
    }
    const std::uint64_t size = 18u + headerBytes[0] +
            static_cast<std::uint64_t>(header.width) * header.height * header.sourceComponents;
    if (size > UINT32_MAX || buffer.GetCurOffset() > buffer.GetActualSize() ||
        size - 18u > buffer.GetActualSize() - buffer.GetCurOffset()) return 0;
    std::vector<unsigned char> bytes(static_cast<std::size_t>(size));
    std::copy(headerBytes.begin(), headerBytes.end(), bytes.begin());
    if (!buffer.ReadAll(bytes.data() + 18u, bytes.size() - 18u)) return 0;
    return ImportFromMemory(bytes.data(), bytes.size()) ? 1 : 0;
}

bool CPlugFileTga::ImportFromMemory(const unsigned char *bytes, std::size_t byteCount) {
    TgaHeader header;
    if (!Header(bytes, byteCount, header)) return false;
    const auto width = header.width, height = header.height, sourceComponents = header.sourceComponents;
    const std::size_t offset = 18u + bytes[0], count = static_cast<std::size_t>(width) * height;
    if (offset > byteCount || count > (byteCount - offset) / sourceComponents) return false;
    const unsigned components = sourceComponents == 2u ? 3u : sourceComponents;
    if (count > UINT32_MAX / components) return false;
    std::vector<unsigned char> pixels;
    try { pixels.resize(count * components); }
    catch (const std::bad_alloc &) { return false; }
    bool binaryAlpha = components == 4u;
    for (unsigned y = 0u; y < height; ++y) {
        const auto *source = bytes + offset + static_cast<std::size_t>(y) * width * sourceComponents;
        auto *destination = pixels.data() + static_cast<std::size_t>(
                (bytes[17] & 0x20u) ? height - 1u - y : y) * width * components;
        if (sourceComponents == 2u) {
            // The original masks are F800/0FC0/001F, not conventional TGA
            // 5551 or RGB565. GetBGRs shifts without replicating low bits.
            for (unsigned x = 0u; x < width; ++x) {
                const unsigned word = source[2u * x] | (static_cast<unsigned>(source[2u * x + 1u]) << 8u);
                destination[3u * x] = static_cast<unsigned char>((word & 0x1fu) << 3u);
                destination[3u * x + 1u] = static_cast<unsigned char>((word & 0xfc0u) >> 4u);
                destination[3u * x + 2u] = static_cast<unsigned char>((word & 0xf800u) >> 8u);
            }
        } else {
            std::copy_n(source, static_cast<std::size_t>(width) * components, destination);
            if (components == 4u) for (unsigned x = 0u; x < width; ++x)
                binaryAlpha = binaryAlpha && (source[x * 4u + 3u] == 0u || source[x * 4u + 3u] == 255u);
        }
    }
    // GenerateFromGxImage (0084ed40) retains the cached byte count and the
    // descriptor type/depth, replacing format, components and mip count.
    auto layout = NativeLayout();
    layout.width = width; layout.height = height;
    layout.flags = (layout.flags & 0xfff07a03u) | 0x8000u | (components << 2u) | (binaryAlpha ? 0x400u : 0u);
    if (layout.Type() != 1u || layout.depth != 1u) return false;
    AssignNativePixels(layout, std::move(pixels));
    return true;
}
