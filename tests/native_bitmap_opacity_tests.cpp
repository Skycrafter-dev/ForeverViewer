#include "format/archive/archive_class_ids.h"
#include "format/materials/material_render_archive_decoder.h"
#include "format/materials/native_bitmap_opacity.h"

#include <cstdint>
#include <iostream>
#include <optional>
#include <vector>

namespace {

using Bytes = std::vector<unsigned char>;

void PutU16(Bytes *bytes, std::size_t offset, std::uint16_t value) {
  (*bytes)[offset] = static_cast<unsigned char>(value);
  (*bytes)[offset + 1u] = static_cast<unsigned char>(value >> 8u);
}

void PutU32(Bytes *bytes, std::size_t offset, std::uint32_t value) {
  for (unsigned index = 0u; index < 4u; ++index) {
    (*bytes)[offset + index] =
        static_cast<unsigned char>(value >> (index * 8u));
  }
}

void AppendU32(Bytes *bytes, std::uint32_t value) {
  const std::size_t offset = bytes->size();
  bytes->resize(offset + 4u);
  PutU32(bytes, offset, value);
}

bool Check(bool condition, const char *message) {
  if (!condition) {
    std::cerr << message << '\n';
  }
  return condition;
}

Bytes Dds(std::uint32_t fourCc, std::uint32_t width = 4u,
          std::uint32_t height = 4u, std::uint32_t mipCount = 1u) {
  std::size_t payloadBytes = 0u;
  std::uint32_t mipWidth = width;
  std::uint32_t mipHeight = height;
  const std::size_t blockBytes = fourCc == 0x31545844u ? 8u : 16u;
  for (std::uint32_t mip = 0u; mip < mipCount; ++mip) {
    payloadBytes +=
        ((mipWidth + 3u) / 4u) * ((mipHeight + 3u) / 4u) * blockBytes;
    mipWidth = mipWidth > 1u ? mipWidth / 2u : 1u;
    mipHeight = mipHeight > 1u ? mipHeight / 2u : 1u;
  }
  Bytes bytes(128u + payloadBytes, 0u);
  PutU32(&bytes, 0u, 0x20534444u);
  PutU32(&bytes, 4u, 124u);
  PutU32(&bytes, 12u, height);
  PutU32(&bytes, 16u, width);
  PutU32(&bytes, 28u, mipCount);
  PutU32(&bytes, 76u, 32u);
  PutU32(&bytes, 80u, 4u);
  PutU32(&bytes, 84u, fourCc);
  return bytes;
}

void SetDxt1Block(Bytes *bytes, std::size_t offset, std::uint16_t color0,
                  std::uint16_t color1, std::uint32_t selectors) {
  PutU16(bytes, offset, color0);
  PutU16(bytes, offset + 2u, color1);
  PutU32(bytes, offset + 4u, selectors);
}

bool TestDxt1ContentAndMipSelection() {
  Bytes opaqueOrder = Dds(0x31545844u);
  SetDxt1Block(&opaqueOrder, 128u, 0xffffu, 0u, 0xffffffffu);
  Bytes noSelectorThree = Dds(0x31545844u);
  SetDxt1Block(&noSelectorThree, 128u, 0u, 1u, 0xaaaaaaaau);
  Bytes transparent = Dds(0x31545844u);
  SetDxt1Block(&transparent, 128u, 0u, 1u, 3u);
  if (!Check(NativeDdsBlendFromOpacityEligible(opaqueOrder.data(),
                                               opaqueOrder.size()) == false,
             "DXT1 color-four mode was classified as opacity") ||
      !Check(NativeDdsBlendFromOpacityEligible(noSelectorThree.data(),
                                               noSelectorThree.size()) == false,
             "DXT1 three-color block without selector 3 was opacity") ||
      !Check(NativeDdsBlendFromOpacityEligible(transparent.data(),
                                               transparent.size()) == true,
             "DXT1 selector 3 transparency was lost")) {
    return false;
  }

  Bytes mips = Dds(0x31545844u, 8u, 8u, 2u);
  for (std::size_t block = 128u; block < 160u; block += 8u) {
    SetDxt1Block(&mips, block, 0xffffu, 0u, 0xffffffffu);
  }
  SetDxt1Block(&mips, 160u, 0u, 1u, 3u);
  return Check(NativeDdsBlendFromOpacityEligible(mips.data(), mips.size(),
                                                 0u) == false,
               "DXT1 root mip inherited lower-mip opacity") &&
         Check(NativeDdsBlendFromOpacityEligible(mips.data(), mips.size(),
                                                 1u) == true,
               "DXT1 effective first mip was not classified") &&
         Check(!NativeDdsBlendFromOpacityEligible(mips.data(), mips.size(), 2u),
               "out-of-range DDS mip was accepted");
}

bool TestDdsFormatsAndTruncation() {
  for (const std::uint32_t format : {0x33545844u, 0x35545844u}) {
    const Bytes bytes = Dds(format);
    if (!Check(NativeDdsBlendFromOpacityEligible(bytes.data(), bytes.size()) ==
                   true,
               "DXT3/DXT5 opacity capability was lost")) {
      return false;
    }
  }
  for (const std::uint32_t format : {0x32545844u, 0x34545844u, 0x5a5a5a5au}) {
    const Bytes bytes = Dds(format);
    if (!Check(!NativeDdsBlendFromOpacityEligible(bytes.data(), bytes.size()),
               "unsupported DDS format was inferred")) {
      return false;
    }
  }
  Bytes truncated = Dds(0x35545844u);
  truncated.pop_back();
  Bytes maximumDimensions(128u, 0u);
  PutU32(&maximumDimensions, 0u, 0x20534444u);
  PutU32(&maximumDimensions, 4u, 124u);
  PutU32(&maximumDimensions, 12u, UINT32_MAX);
  PutU32(&maximumDimensions, 16u, UINT32_MAX);
  PutU32(&maximumDimensions, 28u, 1u);
  PutU32(&maximumDimensions, 76u, 32u);
  PutU32(&maximumDimensions, 80u, 4u);
  PutU32(&maximumDimensions, 84u, 0x31545844u);
  return Check(!NativeDdsBlendFromOpacityEligible(truncated.data(),
                                                  truncated.size()),
               "truncated DDS payload was classified") &&
         Check(!NativeDdsBlendFromOpacityEligible(maximumDimensions.data(),
                                                  maximumDimensions.size()),
               "maximum DDS dimensions bypassed payload validation");
}

Bytes Tga(std::uint8_t imageType, std::uint8_t pixelBits,
          std::size_t payloadBytes) {
  Bytes bytes(18u + payloadBytes, 0u);
  bytes[2u] = imageType;
  PutU16(&bytes, 12u, 1u);
  PutU16(&bytes, 14u, 1u);
  bytes[16u] = pixelBits;
  bytes[17u] = pixelBits == 32u ? 8u : 0u;
  return bytes;
}

bool TestTgaLayoutsAndTruncation() {
  const Bytes rgba = Tga(2u, 32u, 4u);
  const Bytes rgb = Tga(2u, 24u, 3u);
  const Bytes rgb16 = Tga(2u, 16u, 2u);
  const Bytes gray = Tga(3u, 8u, 1u);
  Bytes indexed = Tga(1u, 8u, 4u);
  indexed[1u] = 1u;
  PutU16(&indexed, 5u, 1u);
  indexed[7u] = 24u;
  Bytes rle = Tga(10u, 32u, 5u);
  rle[18u] = 0x80u;
  const Bytes unsupported = Tga(2u, 12u, 2u);
  if (!Check(NativeTgaBlendFromOpacityEligible(rgba.data(), rgba.size()) ==
                 true,
             "32-bit TGA opacity capability was lost") ||
      !Check(NativeTgaBlendFromOpacityEligible(rgb.data(), rgb.size()) == false,
             "24-bit TGA was classified as opacity") ||
      !Check(NativeTgaBlendFromOpacityEligible(rgb16.data(), rgb16.size()) ==
                 false,
             "16-bit TGA was classified as opacity") ||
      !Check(NativeTgaBlendFromOpacityEligible(gray.data(), gray.size()) ==
                 false,
             "grayscale TGA was classified as opacity") ||
      !Check(NativeTgaBlendFromOpacityEligible(indexed.data(),
                                               indexed.size()) == false,
             "color-mapped TGA was classified as opacity") ||
      !Check(NativeTgaBlendFromOpacityEligible(rle.data(), rle.size()) == true,
             "32-bit RLE TGA opacity capability was lost") ||
      !Check(!NativeTgaBlendFromOpacityEligible(unsupported.data(),
                                                unsupported.size()),
             "unsupported TGA layout was inferred")) {
    return false;
  }
  rle.pop_back();
  return Check(!NativeTgaBlendFromOpacityEligible(rle.data(), rle.size()),
               "truncated RLE TGA was classified");
}

Bytes BitmapGbx(const std::vector<std::uint32_t> &bodyWords) {
  Bytes bytes{'G', 'B', 'X', 6u, 0u, 'B', 'U', 'U', 'R'};
  AppendU32(&bytes, TMNF_CLASS_CPlugBitmap);
  AppendU32(&bytes, 0u);
  AppendU32(&bytes, 1u);
  AppendU32(&bytes, 0u);
  for (const std::uint32_t word : bodyWords) {
    AppendU32(&bytes, word);
  }
  return bytes;
}

bool TestBitmapFlags54ArchiveOwnership() {
  constexpr std::uint32_t End = 0xfacade01u;
  const Bytes defaults = BitmapGbx({End});
  const auto defaultBitmap = DecodeBitmapRenderArchive(
      defaults.data(), defaults.size(), "Default.Texture.Gbx");
  if (!Check(defaultBitmap && defaultBitmap->archivedFlags54 == 0x02000a00u,
             "CPlugBitmap constructor flags54 default was not retained")) {
    return false;
  }
  const Bytes imageChunk = BitmapGbx(
      {0x09011022u, 1u,          0x0902f000u, 0u,          3u,
       16u,         16u,         3u,          1u,          0x3f000000u,
       0x3f000000u, 0x3f000000u, 0x3f800000u, 0x15c40001u, 0x00440002u,
       0u,          0u,          0u,          0u,          End});
  const auto imageBitmap = DecodeBitmapRenderArchive(
      imageChunk.data(), imageChunk.size(), "Generated.Texture.Gbx");
  if (!Check(imageBitmap && imageBitmap->archivedFlags54 == 0x02000a00u,
             "CPlugBitmap image chunk skip was mistaken for flags54")) {
    return false;
  }
  for (const std::uint32_t chunk :
       {0x0901101bu, 0x0901101fu, 0x09011021u, 0x09011024u}) {
    const Bytes authored = BitmapGbx({chunk, 0x03000a00u, End});
    const auto bitmap = DecodeBitmapRenderArchive(
        authored.data(), authored.size(), "Authored.Texture.Gbx");
    if (!Check(bitmap && bitmap->archivedFlags54 == 0x03000a00u,
               "CPlugBitmap flags54 chunk was skipped or normalized incorrectly")) {
      return false;
    }
  }
  const Bytes sequential =
      BitmapGbx({0x0901101bu, 0x01000000u, 0x09011024u, 0x12345678u, End});
  const auto last = DecodeBitmapRenderArchive(
      sequential.data(), sequential.size(), "Last.Texture.Gbx");
  // Native Chunk 09011024 clears the reserved high nibble after loading.
  return Check(last && last->archivedFlags54 == 0x02345678u,
               "later flags54 archive chunk did not own the normalized word");
}

} // namespace

int main() {
  return TestDxt1ContentAndMipSelection() && TestDdsFormatsAndTruncation() &&
                 TestTgaLayoutsAndTruncation() &&
                 TestBitmapFlags54ArchiveOwnership()
             ? 0
             : 1;
}
