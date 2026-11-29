#include "engine/resources/plug_file_img.h"

#include "engine/core/gm_types.h"
#include <algorithm>
#include <stdexcept>

unsigned char *CPlugFileImg::GetFaceLevel(u32 face, u32 level, u32 *byteCount, GmNat3 *extent) const {
    if (byteCount) *byteCount = 0u;
    if (extent) *extent = {};
    const auto &layout = nativeLayout_;
    const u32 format = layout.Format();
    if (format == 9u) {
        if (byteCount) *byteCount = pixelDataByteSize_;
        if (extent) *extent = {layout.width, layout.height, layout.depth};
        return PixelData();
    }
    if (format >= PlugImageLayout::ComponentBytes.size() || level >= 32u ||
        face >= (layout.Type() == 2u ? 6u : 1u)) return nullptr;
    // 0084fda0 uses the raw depth for each face, independently of image type.
    auto oneFace = layout;
    oneFace.flags = (oneFace.flags & ~3u) | 3u;
    u32 faceBytes = 0u;
    if (!oneFace.ByteCount(true, &faceBytes)) return nullptr;
    u32 width = layout.width, height = layout.height, depth = layout.depth;
    std::uint64_t offset = static_cast<std::uint64_t>(face) * faceBytes, size = 0u;
    for (u32 current = 0u; current <= level; ++current) {
        if (current != 0u) {
            offset += size;
            if (width > 1u) width >>= 1u;
            if (height > 1u) height >>= 1u;
            if (depth > 1u) depth >>= 1u;
        }
        const u32 block = PlugImageLayout::BlockBytes[format];
        size = block ? ((static_cast<std::uint64_t>(width) + 3u) >> 2u) * ((static_cast<std::uint64_t>(height) + 3u) >> 2u)
                     : static_cast<std::uint64_t>(width) * height;
        const u32 stride = block ? block : layout.Components() * layout.ComponentByteCount();
        if (depth != 0u && stride != 0u && size > UINT32_MAX / stride / depth) return nullptr;
        size *= static_cast<std::uint64_t>(depth) * stride;
        if (offset > UINT32_MAX) return nullptr;
    }
    if (byteCount) *byteCount = static_cast<u32>(size);
    if (extent) *extent = {width, height, depth};
    if (!PixelData() || offset > PixelBytes().size() || (offset == PixelBytes().size() && size != 0u)) return nullptr;
    return PixelData() + offset;
}

unsigned char *CPlugFileImg::GetPixelMip(u32 x, u32 y, u32 level, u32 face) const {
    GmNat3 extent{};
    auto *base = GetFaceLevel(face, level, nullptr, &extent);
    if (!base || x >= extent.x || y >= extent.y) return nullptr;
    // This native overload advances by components, not bytes per component.
    const std::uint64_t offset = static_cast<std::uint64_t>(base - PixelData()) +
            (x + static_cast<std::uint64_t>(y) * extent.x) * nativeLayout_.Components();
    return offset < PixelBytes().size() ? PixelData() + offset : nullptr;
}

unsigned char *CPlugFileImg::GetWrappedPixel(std::int32_t x, std::int32_t y, u32 face) const {
    const u32 width = nativeLayout_.width, height = nativeLayout_.height;
    if (!width || !height || width > INT32_MAX || height > INT32_MAX) return nullptr;
    auto *base = face ? GetFaceLevel(face, 0u) : PixelData();
    if (!base) return nullptr;
    const auto wrap = [](std::int32_t value, u32 size) {
        const u32 positive = value < 0 ? static_cast<u32>((static_cast<std::int64_t>(value) % size + size) % size)
                                      : static_cast<u32>(value);
        return positive & (size - 1u);
    };
    const std::uint64_t offset = static_cast<std::uint64_t>(base - PixelData()) +
            (wrap(x, width) + static_cast<std::uint64_t>(wrap(y, height)) * width) * nativeLayout_.Components();
    return offset < PixelBytes().size() ? PixelData() + offset : nullptr;
}

void CPlugFileImg::AddAlpha_BGRA(unsigned char alpha) {
    const u32 components = nativeLayout_.Components(), format = nativeLayout_.Format();
    const std::uint64_t count = static_cast<std::uint64_t>(Width()) * Height();
    if (components > 4u || format > 8u || count > UINT32_MAX / 4u || count * components > PixelBytes().size())
        throw std::invalid_argument("unsafe native alpha conversion extent");
    std::vector<unsigned char> converted(count * 4u, 0u);
    for (std::size_t index = 0u; index < count; ++index) {
        for (u32 channel = 0u; channel < std::min(components, 3u); ++channel)
            converted[index * 4u + channel] = PixelData()[index * components + channel];
        converted[index * 4u + 3u] = alpha;
    }
    // 00850910 replaces only the base face/slice, retaining the raw description.
    nativeLayout_.flags = (nativeLayout_.flags & 0xfff07be3u) | 0x8010u;
    pixels_.AssignStorage({Width(), Height(), Depth()}, BytesPerPixel(), std::move(converted));
    // SetPixels updates this cached field only for block-compressed formats.
    if (format >= 1u && format <= 5u) pixelDataByteSize_ = static_cast<u32>(count * 4u);
}

void CPlugFileImg::ForceBorders_BGRA(GxBGRAColor &color, int hasSourceColor, int addAlpha, unsigned long borderWidth) {
    if (!PixelData() || !Width() || !Height()) return;
    const unsigned long border = std::max(borderWidth, 1ul);
    if (border > Width() || border > Height()) throw std::invalid_argument("native border exceeds image extent");
    if (addAlpha && nativeLayout_.Components() <= 3u) AddAlpha_BGRA(0xffu);
    const u32 components = nativeLayout_.Components(), first = hasSourceColor ? 0u : 3u;
    const u32 end = std::min(components, addAlpha ? 4u : 3u);
    if (end < first || static_cast<std::uint64_t>(Width()) * Height() * components > PixelBytes().size())
        throw std::invalid_argument("unsafe native border channel span");
    for (u32 y = 0u; y < Height(); ++y) for (u32 x = 0u; x < Width(); ++x) {
        if (x < border || x >= Width() - border || y < border || y >= Height() - border) {
            auto *pixel = PixelData() + (static_cast<std::size_t>(y) * Width() + x) * components;
            for (u32 channel = first; channel < end; ++channel)
                pixel[channel] = static_cast<unsigned char>(color.value >> (channel * 8u));
        }
    }
}

void CPlugFileImg::Force1stPixelAlpha0(void) {
    const u32 format = nativeLayout_.Format(), levels = nativeLayout_.MipLevels();
    if (format > 5u) return;
    if (format == 0u && nativeLayout_.Components() <= 3u) {
        if (levels != 1u) throw std::invalid_argument("alpha conversion discards the native mip chain");
        AddAlpha_BGRA(0xffu);
    }
    const u32 count = format == 0u ? 4u : format == 1u || format >= 4u ? 8u : 1u;
    std::vector<unsigned char *> blocks;
    for (u32 level = 0u; level < levels; ++level) {
        auto *block = GetFaceLevel(0u, level);
        if (!block || count > PixelBytes().size() - static_cast<std::size_t>(block - PixelData()))
            throw std::invalid_argument("first-pixel alpha exceeds resident storage");
        blocks.push_back(block);
    }
    for (auto *block : blocks) {
        if (format == 0u) block[3] = 0u;
        else if (format == 1u) {
            // DXT1: replace the whole first block with transparent index 3.
            block[0] = block[1] = 0u;
            std::fill(block + 2u, block + 8u, 0xffu);
        } else if (format <= 3u) block[0] &= 0xf0u;
        else if (block[0] <= block[1]) block[2] = (block[2] & 0xf8u) | 6u;
        else {
            std::fill(block, block + 8u, 0u);
            block[1] = 0xffu;
        }
    }
}
