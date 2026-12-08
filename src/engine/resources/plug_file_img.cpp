#include "engine/resources/plug_file_img.h"
#include "engine/resources/native_generated_lookup.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <array>
#include <cstring>
#include <stdexcept>
#include <utility>

#include "engine/rendering/plug_bitmap.h"
namespace {

struct Rgb8 {
    unsigned char first;
    unsigned char second;
    unsigned char third;
};

struct Rgba8 {
    unsigned char first;
    unsigned char second;
    unsigned char third;
    unsigned char alpha;
};

constexpr Rgb8 White3{0xffu, 0xffu, 0xffu};
constexpr Rgb8 Black3{0x00u, 0x00u, 0x00u};
constexpr std::array<Rgb8, 4> ChannelPalette{{
        White3,
        {0xffu, 0x00u, 0x00u},
        {0x00u, 0xffu, 0x00u},
        {0x00u, 0x00u, 0xffu},
}};

template <typename PixelGenerator>
std::vector<unsigned char> MakeRgbPixels(
        unsigned long width,
        unsigned long height,
        PixelGenerator pixelAt) {
    std::vector<unsigned char> pixels(width * height * 3ul);
    for (unsigned long y = 0ul; y < height; ++y) {
        for (unsigned long x = 0ul; x < width; ++x) {
            const Rgb8 pixel = pixelAt(x, y);
            const unsigned long offset = (y * width + x) * 3ul;
            pixels[offset] = pixel.first;
            pixels[offset + 1ul] = pixel.second;
            pixels[offset + 2ul] = pixel.third;
        }
    }
    return pixels;
}

template <typename PixelGenerator>
std::vector<unsigned char> MakeRgbaPixels(
        unsigned long width,
        unsigned long height,
        PixelGenerator pixelAt) {
    std::vector<unsigned char> pixels(width * height * 4ul);
    for (unsigned long y = 0ul; y < height; ++y) {
        for (unsigned long x = 0ul; x < width; ++x) {
            const Rgba8 pixel = pixelAt(x, y);
            const unsigned long offset = (y * width + x) * 4ul;
            pixels[offset] = pixel.first;
            pixels[offset + 1ul] = pixel.second;
            pixels[offset + 2ul] = pixel.third;
            pixels[offset + 3ul] = pixel.alpha;
        }
    }
    return pixels;
}

}  // namespace

CPlugFileImg::ENonPowOfTwo CPlugFileImg::s_NonPowOfTwoSupport =
        CPlugFileImg::ENonPowOfTwo_Unsupported;
unsigned long CPlugFileImg::s_EnableLoadTexels = 0ul;

CPlugFileImg::CPlugFileImg(void) = default;
CPlugFileImg::~CPlugFileImg(void) = default;

CPlugBitmap *CPlugFileImg::BitmapOwner(void) const {
    return bitmapOwner_;
}

unsigned long CPlugFileImg::FormatByteCount(EFormat format) {
    switch (format) {
    case EFormat_Alpha8:
        return 1ul;
    case EFormat_PackedColor16:
        return 2ul;
    case EFormat_RGB8:
        return 3ul;
    case EFormat_BGRA8:
        return 4ul;
    case EFormat_Native:
        break;
    }
    throw std::invalid_argument("unsupported CPlugFileImg pixel format");
}

int CPlugFileImg::ReGenerate(void) {
    DeletePixels();
    if (fid == nullptr || !Import(fid) || (!IsInSystemMemory() && s_EnableLoadTexels)) return 0;
    if (BitmapOwner() != nullptr) BitmapOwner()->UpdateFromImage();
    return 1;
}

int CPlugFileImg::CreateDefaultWhenImportFailed(void) {
    DeletePixels();
    auto layout = NativeLayout();
    layout.width = layout.height = 8u;
    layout.flags = (layout.flags & 0xfff07a00u) | 0x800du;
    SetNativeLayout(layout);
    auto *pixels = static_cast<unsigned char *>(AllocatePixels());
    if (pixels == nullptr) return 0;
    for (u32 y = 0u; y < 8u; ++y) for (u32 x = 0u; x < 8u; ++x) {
        const u32 sum = x + y, offset = (y * 8u + x) * 3u;
        pixels[offset] = 0u;
        pixels[offset + 1u] = (sum & 1u) && sum % 3u == 1u ? 255u : 0u;
        pixels[offset + 2u] = (sum & 1u) ? 255u : 0u;
    }
    return 1;
}

unsigned long CPlugFileImg::ComputeNbMipMapLevel(void) const {
    return nativeLayout_.MipLevels();
}

int CPlugFileImg::ReGenerateForceTexelLoading(void) {
    struct LoadCounterGuard {
        LoadCounterGuard(void) { ++CPlugFileImg::s_EnableLoadTexels; }
        ~LoadCounterGuard(void) { --CPlugFileImg::s_EnableLoadTexels; }
    } guard;
    return ReGenerate();
}

int CPlugFileImg::IsInSystemMemory(void) const {
    return pixels_.Empty() ? 0 : 1;
}

unsigned char *CPlugFileImg::GetPixel(
        unsigned long x,
        unsigned long y) const {
    if (x >= Width() || y >= Height() || pixels_.Empty()) return nullptr;
    const auto offset = (x + y * Width()) * nativeLayout_.Components();
    return offset < PixelBytes().size() ? PixelData() + offset : nullptr;
}

unsigned long CPlugFileImg::GetDepth(void) const {
    return nativeLayout_.VolumeDepth();
}

unsigned long CPlugFileImg::GetByteSizePerComp(void) const {
    return nativeLayout_.ComponentByteCount();
}

void CPlugFileImg::DeletePixels(void) {
    pixels_.Clear();
}

unsigned long CPlugFileImg::Width(void) const {
    return nativeLayout_.width;
}

unsigned long CPlugFileImg::Height(void) const {
    return nativeLayout_.height;
}

unsigned long CPlugFileImg::Depth(void) const {
    return nativeLayout_.depth;
}

unsigned long CPlugFileImg::BytesPerPixel(void) const {
    return nativeLayout_.Components() * nativeLayout_.ComponentByteCount();
}

unsigned long CPlugFileImg::PixelCount(void) const {
    return Width() * Height() * GetDepth();
}

unsigned long CPlugFileImg::RowByteCount(void) const {
    return static_cast<unsigned long>(pixels_.RowByteCount());
}

CPlugFileImg::EFormat CPlugFileImg::Format(void) const {
    if (nativeLayout_.Format() == 0u) {
        if (nativeLayout_.Components() == 1u) return EFormat_Alpha8;
        if (nativeLayout_.Components() == 3u) return EFormat_RGB8;
        if (nativeLayout_.Components() == 4u) return EFormat_BGRA8;
    }
    if (nativeLayout_.Format() == 6u && nativeLayout_.Components() == 1u) return EFormat_PackedColor16;
    return EFormat_Native;
}

bool CPlugFileImg::IsGeneratedImage(void) const {
    return dynamic_cast<const CPlugFileGen *>(this) != nullptr;
}

bool CPlugFileImg::HasGeneratedMipData(void) const {
    return nativeLayout_.StoredMipLevels() != 1u;
}

bool CPlugFileImg::HasAutomaticMipSource(void) const {
    return (nativeLayout_.flags & 0x400u) != 0u;
}

bool CPlugFileImg::HasEmbeddedMipSource(void) const {
    return nativeLayout_.Format() >= 1u && nativeLayout_.Format() <= 5u;
}

bool CPlugFileImg::IsCubeMap(void) const {
    return nativeLayout_.Type() == 2u;
}

bool CPlugFileImg::IsTwoBytePackedColor(void) const {
    return nativeLayout_.Components() == 2u && nativeLayout_.Format() == 6u;
}

const std::vector<unsigned char> &CPlugFileImg::PixelBytes(void) const {
    return pixels_.Bytes();
}

const PlugImageLayout &CPlugFileImg::NativeLayout(void) const { return nativeLayout_; }
u32 CPlugFileImg::PixelDataByteSize(void) const { return pixelDataByteSize_; }
unsigned char *CPlugFileImg::PixelData(void) const { return pixels_.Data(); }

void CPlugFileImg::SetNativeLayout(const PlugImageLayout &layout) {
    u32 size = 0u;
    if (!layout.ByteCount(true, &size)) throw std::length_error("unsupported native image layout");
    pixels_.SetStorageDescription({layout.width, layout.height, layout.depth},
                                 layout.Components() * layout.ComponentByteCount(), size);
    nativeLayout_ = layout;
}

void CPlugFileImg::AssignNativePixels(const PlugImageLayout &layout, std::vector<unsigned char> pixels) {
    u32 size = 0u;
    if (!layout.ByteCount(true, &size) || size != pixels.size())
        throw std::invalid_argument("native pixel data does not match its layout");
    pixels_.AssignStorage({layout.width, layout.height, layout.depth},
                         layout.Components() * layout.ComponentByteCount(), std::move(pixels));
    nativeLayout_ = layout;
}

void CPlugFileImg::UpdatePixelDataByteSize(void) {
    if (!nativeLayout_.ByteCount(true, &pixelDataByteSize_))
        throw std::length_error("native image byte count overflows");
}

void CPlugFileImg::AssignPixels(
        unsigned long width,
        unsigned long height,
        unsigned long depth,
        EFormat format,
        std::vector<unsigned char> pixels) {
    if (width > UINT32_MAX || height > UINT32_MAX || depth > UINT32_MAX)
        throw std::length_error("native image dimensions overflow");
    pixels_.Assign(
            {width, height, depth},
            FormatByteCount(format),
            std::move(pixels));
    const u32 components = format == EFormat_PackedColor16 ? 1u : FormatByteCount(format);
    nativeLayout_ = {static_cast<u32>(width), static_cast<u32>(height), static_cast<u32>(depth),
        (depth > 1u ? 3u : 1u) | (components << 2u) | (format == EFormat_PackedColor16 ? 6u << 5u : 0u)};
    pixelDataByteSize_ = PixelBytes().size();
}

void *CPlugFileImg::AllocatePixels(void) {
    if (!pixels_.Empty()) return pixels_.Data();
    UpdatePixelDataByteSize();
    if (nativeLayout_.Format() > 8u) return nullptr;
    pixels_.SetStorageDescription({Width(), Height(), Depth()}, BytesPerPixel(), pixelDataByteSize_);
    return pixels_.Allocate();
}

void CPlugFileImg::SetPixels(
        const SDesc &description,
        unsigned char *pixels,
        unsigned long byteCount) {
    PlugImagePixels source;
    source.SetDescription(
            {description.width, description.height, description.depth},
            FormatByteCount(description.format));
    if (byteCount != source.PixelCount() * source.BytesPerPixel() ||
        (byteCount != 0ul && pixels == nullptr)) {
        throw std::invalid_argument(
                "CPlugFileImg source pixel count does not match its description");
    }
    std::vector<unsigned char> ownedPixels(byteCount);
    if (byteCount != 0ul) {
        std::copy_n(pixels, byteCount, ownedPixels.begin());
    }
    AssignPixels(
            description.width,
            description.height,
            description.depth,
            description.format,
            std::move(ownedPixels));
}

void CPlugFileImg::FinishGeneratedPixels(void) {
    nativeLayout_.flags = (nativeLayout_.flags & ~0xf8403u) | 0x8001u;
}

CPlugFileVideo::CPlugFileVideo(void) = default;
CPlugFileVideo::~CPlugFileVideo(void) = default;

CPlugBitmap *CPlugFileVideo::ActiveBitmap(void) const {
    return activeBitmap_;
}

int CPlugFileVideo::ReGenerate(void) {
    return CPlugFileImg::ReGenerate();
}

void CPlugFileVideo::Play(
        EPlugVideoTimer timerMode,
        int restart,
        unsigned long frameIndex) {
    (void)timerMode;
    (void)restart;
    (void)frameIndex;
}

void CPlugFileVideo::UpdateVideoTexture(
        CPlugBitmap *bitmap,
        SGxPixRect *dirtyRect,
        const SPlugPixelDirtyFormat &dirtyFormat,
        unsigned char *pixels,
        unsigned long byteCount) {
    (void)bitmap;
    (void)dirtyRect;
    (void)dirtyFormat;
    (void)pixels;
    (void)byteCount;
}

void CPlugFileVideo::AutoInitBitmap(CPlugBitmap *bitmap) {
    if (bitmap == nullptr) {
        return;
    }
    bitmap->InstallVideoPixelUpdate(*this);
    bitmap->SetWantedColorDepth(CPlugBitmap::EColorDepth_High);
    activeBitmap_ = bitmap;
    Play(bitmap->DefaultVideoTimer(), 1, 0xfffffffful);
    if (!IsInSystemMemory()) {
        (void)ReGenerate();
    }

    SPlugPixelDirtyFormat dirtyFormat;
    dirtyFormat.bytesPerPixel = BytesPerPixel();
    for (unsigned long channel = 0ul;
         channel < dirtyFormat.channelPresent.size(); ++channel) {
        dirtyFormat.channelPresent[channel] =
                channel < dirtyFormat.bytesPerPixel;
    }
    UpdateVideoTexture(
            activeBitmap_,
            nullptr,
            dirtyFormat,
            PixelBytes().empty() ? nullptr : GetPixel(0ul, 0ul),
            RowByteCount());
}

CPlugFileGen::CPlugFileGen(void) = default;
CPlugFileGen::~CPlugFileGen(void) = default;

int CPlugFileGen::ReGenerate(void) {
    if (!generatorKind_) return 0;
    const auto &p = integerParameters_;
    switch (*generatorKind_) {
    case 0: if (p.empty()) return 0; GenChecker(p[0]); break;
    case 1: if (p.size() < 2u) return 0; GenLightMap(p[0], p[1]); break;
    case 2:
        if (p.size() < 3u || vectorParameters_.empty()) return 0;
        GenPlain(vectorParameters_[0], p[0], p[1], p[2]); break;
    case 5: if (p.size() < 3u) return 0; GenRender(p[0], p[1], p[2]); break;
    case 6: if (p.size() < 2u) return 0; GenRenderCube(p[0], p[1]); break;
    case 7:
        if (p.size() < 2u || vectorParameters_.size() == 1u) return 0;
        if (vectorParameters_.empty()) GenCubeNormals(p[0], p[1]);
        else GenCubeNormals(p[0], p[1], vectorParameters_[0], vectorParameters_[1]);
        break;
    case 9:
        if (p.size() < 3u) return 0;
        GenPixels(p[0], p[1], p[2], p.size() >= 4u ? p[3] : 0u, p.size() >= 5u ? p[4] : 1u);
        break;
    case 10: if (p.size() < 2u) return 0; GenDepth(p[0], p[1]); break;
    case 11: if (p.empty()) return 0; GenDepthCube(p[0]); break;
    case 12: if (p.size() < 3u) return 0; GenRenderF(p[0], p[1], p[2]); break;
    case 14:
        if (p.empty() || floatParameters_.empty()) return 0;
        GenSpecular(p[0], floatParameters_[0]); break;
    case 17:
        if (p.empty() || floatParameters_.empty()) return 0;
        GenSpecularCube(p[0], floatParameters_[0]); break;
    case 19: if (p.empty()) return 0; GenCubeInvHemi(p[0]); break;
    case 23:
        if (p.size() < 4u) return 0;
        GenVolumeRotate(p[0], p[1], p[2], p[3]); break;
    case 29: if (p.size() < 5u) return 0; GenUnalloc(p[0], p[1], p[2], p[3], p[4]); break;
    case 31: if (p.size() < 2u) return 0; GenRenderCubeF(p[0], p[1]); break;
    default: return 0;
    }
    UpdatePixelDataByteSize();
    if (auto *owner = BitmapOwner()) owner->UpdateFromImage();
    return IsInSystemMemory();
}

void CPlugFileGen::GenPlain(std::array<float, 4> color, u32 width, u32 height, u32 components) {
    if (components < 1u || components > 4u)
        throw std::length_error("unsupported generated plain component count");
    std::array<unsigned char, 4> pixel{};
    constexpr unsigned channels[]{2u, 1u, 0u, 3u};
    for (u32 c = 0; c < components; ++c) {
        const float value = color[channels[c]] * 255.0f;
        if (!std::isfinite(value) || value < -2147483648.0f || value >= 2147483648.0f)
            throw std::length_error("unrepresentable generated plain color");
        // UF 00874b13..35: multiply, truncate to signed integer, take low byte.
        pixel[c] = static_cast<unsigned char>(static_cast<std::int32_t>(value));
    }
    generatorKind_ = 2u;
    integerParameters_ = {width, height, components};
    vectorParameters_ = {color}; floatParameters_.clear();
    DeletePixels();
    auto layout = nativeLayout_;
    layout.width = width; layout.height = height;
    layout.flags = (layout.flags & 0xfff0fe01u) | 0x8001u | (components << 2u);
    SetNativeLayout(layout);
    const auto size = static_cast<std::uint64_t>(width) * height * components;
    if (size > UINT32_MAX) throw std::length_error("generated plain image too large");
    std::vector<unsigned char> pixels(static_cast<std::size_t>(size));
    for (std::size_t offset = 0; offset < pixels.size(); offset += components)
        std::copy_n(pixel.begin(), components, pixels.begin() + offset);
    AssignNativePixels(layout, std::move(pixels));
}

void CPlugFileGen::GenLightMap(u32 width, u32 height) {
    if (width < 2u || height < 2u) throw std::length_error("degenerate generated light map");
    generatorKind_ = 1u;
    integerParameters_ = {width, height};
    vectorParameters_.clear(); floatParameters_.clear();
    DeletePixels();
    auto layout = nativeLayout_;
    layout.width = width; layout.height = height;
    layout.flags = (layout.flags & 0xfff07e00u) | 0x800du;
    SetNativeLayout(layout);
    u32 size = 0u;
    layout.ByteCount(true, &size);
    std::vector<unsigned char> pixels(size);
    for (u32 y = 0u; y < height; ++y) {
        for (u32 x = 0u; x < width; ++x) {
            auto *pixel = pixels.data() + (static_cast<std::size_t>(y) * width + x) * 3u;
            if ((x + y) & 1u) pixel[0] = pixel[1] = pixel[2] = 255u;
            else {
                pixel[0] = 0u;
                pixel[1] = static_cast<unsigned char>((y * 255u) / (height - 1u));
                pixel[2] = static_cast<unsigned char>((x * 255u) / (width - 1u));
            }
        }
    }
    // Direct GenLightMap/GenSpecular allocations retain the cached byte count.
    AssignNativePixels(layout, std::move(pixels));
}

void CPlugFileGen::GenCubeNormals(u32 size, u32 components,
                                 std::array<float, 4> low, std::array<float, 4> high) {
    if (size < 2u) throw std::length_error("degenerate generated normal cube");
    u32 canonicalSize = 1u;
    for (u32 rest = size; rest >>= 1u;) canonicalSize <<= 1u;
    size = canonicalSize;
    if (components != 1u && components != 3u && components != 4u) components = 3u;
    if (components == 4u) {
        for (unsigned i = 0u; i < 4u; ++i) {
            if (!std::isfinite(low[i]) || !std::isfinite(high[i]) ||
                std::abs(low[i]) >= 8388608.0f || std::abs(high[i]) >= 8388608.0f)
                throw std::length_error("unrepresentable generated cube color");
        }
    }
    generatorKind_ = 7u;
    integerParameters_ = {size, components}; vectorParameters_ = {low, high}; floatParameters_.clear();
    DeletePixels();
    auto layout = nativeLayout_;
    layout.width = size; layout.height = size;
    layout.flags = (layout.flags & 0xfff0fe02u) | 0x8002u | (components << 2u) |
                   (components == 4u ? 0u : (6u << 5u));
    SetNativeLayout(layout);
    auto *pixel = static_cast<unsigned char *>(AllocatePixels());
    for (u32 face = 0u; face < 6u; ++face) for (u32 y = 0u; y < size; ++y) for (u32 x = 0u; x < size; ++x) {
        const auto normal = NativeGeneratedLookup::CubeDirection(face, x, y, size);
        if (components == 4u) {
            const float amount = std::max(normal[0], 0.0f);
            const unsigned channels[]{2u, 1u, 0u, 3u};
            for (unsigned i = 0u; i < 4u; ++i) {
                const auto channel = channels[i];
                const float value = NativeGeneratedLookup::Add(
                        NativeGeneratedLookup::Multiply(high[channel] - low[channel], amount), low[channel]);
                pixel[i] = static_cast<unsigned char>(static_cast<std::int32_t>(NativeGeneratedLookup::Multiply(value, 255.0f)));
            }
            pixel += 4u;
        } else {
            auto words = NativeGeneratedLookup::Normal16(normal);
            if (components == 1u) words[0] = static_cast<std::uint16_t>(
                    NativeGeneratedLookup::Multiply(std::max(normal[2], 0.0f), 65535.0f));
            for (unsigned i = 0u; i < components; ++i) {
                *pixel++ = static_cast<unsigned char>(words[i]);
                *pixel++ = static_cast<unsigned char>(words[i] >> 8u);
            }
        }
    }
}

void CPlugFileGen::GenSpecular(u32 size, float exponent) {
    if (size < 2u || !std::isfinite(exponent) || exponent < 0.0f)
        throw std::length_error("unsupported generated specular parameters");
    generatorKind_ = 14u;
    integerParameters_ = {size}; vectorParameters_.clear(); floatParameters_ = {exponent};
    DeletePixels();
    auto layout = nativeLayout_;
    layout.width = size; layout.height = 1u;
    layout.flags = (layout.flags & 0xfff07e00u) | 0x8005u;
    SetNativeLayout(layout);
    std::vector<unsigned char> pixels(size);
    for (u32 i = 0u; i < size; ++i)
        pixels[i] = NativeGeneratedLookup::Specular(static_cast<float>(i) / static_cast<float>(size - 1u), exponent);
    AssignNativePixels(layout, std::move(pixels));
}

void CPlugFileGen::GenSpecularCube(u32 size, float exponent) {
    if (size < 2u || !std::isfinite(exponent) || exponent < 0.0f)
        throw std::length_error("unsupported generated specular cube parameters");
    generatorKind_ = 17u;
    integerParameters_ = {size}; vectorParameters_.clear(); floatParameters_ = {exponent};
    DeletePixels();
    auto layout = nativeLayout_;
    layout.width = size; layout.height = size;
    layout.flags = (layout.flags & 0xfff07e00u) | 0x8006u;
    SetNativeLayout(layout);
    auto *pixel = static_cast<unsigned char *>(AllocatePixels());
    for (u32 face = 0u; face < 6u; ++face) for (u32 y = 0u; y < size; ++y) for (u32 x = 0u; x < size; ++x) {
        const auto normal = NativeGeneratedLookup::CubeDirection(face, x, y, size);
        *pixel++ = NativeGeneratedLookup::Specular(std::max(normal[2], 0.0f), exponent);
    }
}

void CPlugFileGen::GenCubeInvHemi(u32 size) {
    if (size < 2u) throw std::length_error("unsupported generated inverse hemisphere cube size");
    generatorKind_ = 19u;
    integerParameters_ = {size}; vectorParameters_.clear(); floatParameters_.clear();
    DeletePixels();
    auto layout = nativeLayout_;
    layout.width = size; layout.height = size;
    layout.flags = (layout.flags & 0xfff0fecau) | 0x80cau;
    SetNativeLayout(layout);
    auto *pixel = static_cast<std::uint16_t *>(AllocatePixels());
    using NativeGeneratedLookup::Add;
    using NativeGeneratedLookup::Multiply;
    // 008774c0, PC24: the direction's x and y over sqrt((1 - z) / 2),
    // mapped to [0, 1], clamped and truncated to 16 bits (G16R16).
    for (u32 face = 0u; face < 6u; ++face) for (u32 y = 0u; y < size; ++y) for (u32 x = 0u; x < size; ++x) {
        const auto normal = NativeGeneratedLookup::CubeDirection(face, x, y, size);
        const float half = Multiply(Add(1.0f, -normal[2]), 0.5f);
        volatile float root = std::sqrt(half);
        volatile float inverse = 1.0f / root;
        const float scale = Multiply(inverse, 0.5f);
        for (unsigned channel = 0u; channel < 2u; ++channel) {
            const float value = std::clamp(Multiply(Add(Multiply(scale, normal[channel]), 1.0f), 0.5f), 0.0f, 1.0f);
            *pixel++ = static_cast<std::uint16_t>(static_cast<std::int32_t>(Multiply(value, 65535.0f)));
        }
    }
}

void CPlugFileGen::GenVolumeRotate(u32 width, u32 height, u32 depth, u32 argument) {
    if (width == 0u || height == 0u || depth == 0u)
        throw std::length_error("degenerate generated rotation volume");
    generatorKind_ = 23u;
    integerParameters_ = {width, height, depth, argument};
    vectorParameters_.clear(); floatParameters_.clear();
    DeletePixels();
    auto layout = nativeLayout_;
    layout.width = width; layout.height = height; layout.depth = depth;
    layout.flags = (layout.flags & 0xfff0fe13u) | 0x8013u;
    SetNativeLayout(layout);
    auto *pixel = static_cast<unsigned char *>(AllocatePixels());
    // 00877dd0 packs four signed rotation matrices as 127 * component + 127.
    constexpr unsigned char rotations[4][4]{
        {254u, 127u, 254u, 127u}, {0u, 127u, 0u, 127u},
        {127u, 254u, 127u, 0u}, {127u, 0u, 127u, 254u}};
    for (u32 z = 0u; z < depth; ++z) for (u32 y = 0u; y < height; ++y) for (u32 x = 0u; x < width; ++x) {
        std::memcpy(pixel, rotations[(x + y + z) & 3u], 4u);
        pixel += 4u;
    }
}

void CPlugFileGen::GenChecker(unsigned long checkerIndex) {
    checkerIndex = static_cast<u32>(checkerIndex);
    generatorKind_ = 0u;
    integerParameters_ = {static_cast<u32>(checkerIndex)};
    vectorParameters_.clear(); floatParameters_.clear();
    DeletePixels();
    auto layout = nativeLayout_;
    layout.flags = (layout.flags & 0xfff07e1cu) | 0x8001u;
    SetNativeLayout(layout);
    switch (checkerIndex) {
    case 0ul:
        AssignCheckerPixels(
                2ul,
                2ul,
                3u,
                MakeRgbPixels(2ul, 2ul, [](unsigned long x, unsigned long y) {
                    return x == y ? White3 : Black3;
                }));
        break;
    case 1ul:
        AssignCheckerPixels(
                4ul,
                4ul,
                3u,
                MakeRgbPixels(4ul, 4ul, [](unsigned long x, unsigned long y) {
                    return ChannelPalette[(x + 4ul - y) & 3ul];
                }));
        break;
    case 2ul:
        AssignCheckerPixels(
                4ul,
                4ul,
                4u,
                MakeRgbaPixels(
                        4ul,
                        4ul,
                        [](unsigned long x, unsigned long y) {
                            const bool evenRow = (y & 1ul) == 0ul;
                            const bool evenColumn = (x & 1ul) == 0ul;
                            const Rgb8 rgb = evenColumn == evenRow
                                    ? White3
                                    : ChannelPalette[1];
                            const unsigned char alpha = evenRow
                                    ? (evenColumn ? 0x00u : 0xffu)
                                    : (evenColumn ? 0x80u : 0x40u);
                            return Rgba8{
                                    rgb.first,
                                    rgb.second,
                                    rgb.third,
                                    alpha,
                            };
                        }));
        break;
    case 3ul: {
        std::vector<unsigned char> pixels(16ul * 16ul);
        for (unsigned long y = 0ul; y < 16ul; ++y) {
            for (unsigned long x = 0ul; x < 16ul; ++x) {
                pixels[y * 16ul + x] =
                        ((x < 8ul) == (y < 8ul)) ? 0xffu : 0x00u;
            }
        }
        AssignCheckerPixels(
                16ul,
                16ul,
                1ul,
                std::move(pixels));
        break;
    }
    case 4ul:
        AssignCheckerPixels(
                4ul,
                4ul,
                4u,
                MakeRgbaPixels(
                        4ul,
                        4ul,
                        [](unsigned long x, unsigned long y) {
                            const bool white = ((x + y) & 1ul) == 0ul;
                            const Rgb8 rgb =
                                    white ? White3 : ChannelPalette[1];
                            return Rgba8{
                                    rgb.first,
                                    rgb.second,
                                    rgb.third,
                                    static_cast<unsigned char>(
                                            white ? 0x00u : 0xffu),
                            };
                        }));
        break;
    case 5ul: {
        std::vector<unsigned char> pixels(8ul * 8ul);
        for (unsigned long y = 0ul; y < 8ul; ++y) {
            for (unsigned long x = 0ul; x < 8ul; ++x) {
                pixels[y * 8ul + x] =
                        x < 8ul - y ? 0xffu : 0x00u;
            }
        }
        AssignCheckerPixels(
                8ul,
                8ul,
                1ul,
                std::move(pixels));
        break;
    }
    case 6ul:
        AssignCheckerPixels(
                2ul,
                2ul,
                3u,
                MakeRgbPixels(2ul, 2ul, [](unsigned long x, unsigned long y) {
                    return ChannelPalette[(y * 2ul + x + 1ul) & 3ul];
                }));
        break;
    case 7ul:
        AssignCheckerPixels(
                4ul,
                4ul,
                4u,
                MakeRgbaPixels(
                        4ul,
                        4ul,
                        [](unsigned long x, unsigned long y) {
                            const Rgb8 rgb =
                                    ChannelPalette[(x + 4ul - y) & 3ul];
                            return Rgba8{
                                    rgb.first,
                                    rgb.second,
                                    rgb.third,
                                    static_cast<unsigned char>(
                                            (x & 1ul) == 0ul
                                                    ? 0xffu
                                                    : 0x00u),
                            };
                        }));
        break;
    default:
        DeletePixels();
        return;
    }
}

std::optional<u32> CPlugFileGen::GeneratorKind(void) const { return generatorKind_; }
const std::vector<u32> &CPlugFileGen::IntegerParameters(void) const { return integerParameters_; }
const std::vector<std::array<float, 4>> &CPlugFileGen::VectorParameters(void) const { return vectorParameters_; }
const std::vector<float> &CPlugFileGen::FloatParameters(void) const { return floatParameters_; }

void CPlugFileGen::AssignCheckerPixels(u32 width, u32 height, u32 components,
                                      std::vector<unsigned char> pixels) {
    auto layout = nativeLayout_;
    layout.width = width; layout.height = height;
    layout.flags = (layout.flags & ~0x1cu) | (components << 2u);
    AssignNativePixels(layout, std::move(pixels));
}

void CPlugFileGen::GenTarget(u32 kind, std::vector<u32> parameters, u32 width, u32 height,
                            u32 mask, u32 flags) {
    generatorKind_ = kind; integerParameters_ = std::move(parameters);
    vectorParameters_.clear(); floatParameters_.clear();
    DeletePixels();
    auto layout = nativeLayout_;
    layout.width = width; layout.height = height; layout.flags = (layout.flags & mask) | flags;
    SetNativeLayout(layout);
}
void CPlugFileGen::GenRender(u32 width, u32 height, u32 components) {
    GenTarget(5u, {width, height, components}, width, height, 0xfff0fe01u, 0x8001u | ((components & 7u) << 2u));
}
void CPlugFileGen::GenRenderCube(u32 size, u32 components) {
    GenTarget(6u, {size, components}, size, size, 0xfff0fe02u, 0x8002u | ((components & 7u) << 2u));
}
void CPlugFileGen::GenRenderF(u32 width, u32 height, u32 components) {
    GenTarget(12u, {width, height, components}, width, height, 0xfff0fee1u, 0x80e1u | ((components & 7u) << 2u));
}
void CPlugFileGen::GenRenderCubeF(u32 size, u32 components) {
    GenTarget(31u, {size, components}, size, size, 0xfff0fee2u, 0x80e2u | ((components & 7u) << 2u));
}
void CPlugFileGen::GenDepth(u32 width, u32 height) {
    GenTarget(10u, {width, height}, width, height, 0xfff0fe05u, 0x8005u);
}
void CPlugFileGen::GenDepthCube(u32 size) {
    GenTarget(11u, {size}, size, size, 0xfff0fe06u, 0x8006u);
}
void CPlugFileGen::GenPixels(u32 width, u32 height, u32 components, u32 format, u32 mipLevels) {
    generatorKind_ = 9u; integerParameters_ = {width, height, components, format, mipLevels};
    DeletePixels();
    auto layout = nativeLayout_;
    layout.width = width; layout.height = height;
    layout.flags = (layout.flags & 0xfff07e01u) | 1u | ((components & 7u) << 2u) |
                   ((format & 15u) << 5u) | ((mipLevels & 31u) << 15u);
    SetNativeLayout(layout);
    AllocatePixels();
    if (!PixelBytes().empty()) std::memset(PixelData(), 0, PixelBytes().size());
}
void CPlugFileGen::GenUnalloc(u32 width, u32 height, u32 format, u32 components, u32 mipLevels) {
    generatorKind_ = 29u; integerParameters_ = {width, height, format, components, mipLevels};
    vectorParameters_.clear(); floatParameters_.clear(); DeletePixels();
    auto layout = nativeLayout_;
    layout.width = width; layout.height = height; layout.depth = 1u;
    layout.flags = (layout.flags & 0xfff00201u) | 1u | ((components & 7u) << 2u) |
                   ((format & 15u) << 5u) | ((mipLevels & 31u) << 15u);
    SetNativeLayout(layout);
}
