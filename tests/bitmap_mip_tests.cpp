#include "engine/rendering/native_bitmap_mips.h"
#include "engine/rendering/plug_bitmap.h"
#include "engine/resources/plug_file_img.h"
#include "engine/core/classic_buffer.h"
#include "format/archive/archive_class_ids.h"
#include "format/archive/classic_archive.h"
#include "format/materials/bitmap_archive_codec.h"
#include "app/viewer/native_texture_reference.h"
#include "app/viewer/native_generated_l8_mips.h"

#include <cstring>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <stdexcept>

namespace {
using Bytes = NativeBitmapMips::Bytes;
std::size_t checks = 0u, failures = 0u, boundaries = 0u, viewerCases = 0u;
std::array<std::size_t, 2> cases{};
std::map<std::string, Bytes> blobs;
std::map<std::string, std::size_t> failedFields;
std::string record;
void Check(bool pass, const char *field) {
    ++checks;
    if (!pass) { ++failedFields[field]; if (++failures <= 20u) std::cerr << record << ": " << field << '\n'; }
}
void Require(bool pass, const char *field) { if (!pass) throw std::runtime_error(record + ": " + field); }
u32 Bits(float value) { u32 bits; std::memcpy(&bits, &value, 4u); return bits; }
Bytes Decode(const std::string &text) {
    if (text == "-") return {};
    Require(text.size() % 2u == 0u, "hex extent"); Bytes bytes(text.size() / 2u);
    for (std::size_t i = 0u; i < bytes.size(); ++i) bytes[i] = std::stoul(text.substr(2u * i, 2u), nullptr, 16);
    return bytes;
}
void Word(Bytes &bytes, u32 value) { for (unsigned i = 0u; i < 4u; ++i) bytes.push_back(value >> (8u * i)); }
struct Row {
    std::istringstream stream;
    explicit Row(const std::string &line) : stream(line) {}
    u32 Next() { u32 word; Require(bool(stream >> std::hex >> word), "word"); return word; }
    void Equal(std::uint64_t value, const char *field) { Check(value == Next(), field); }
    Bytes PixelBytes() {
        std::string token; Require(bool(stream >> token), "pixels");
        return token[0] == '@' ? blobs.at(token) : Decode(token);
    }
};
struct Image : CPlugFileGen {
    using CPlugFileImg::SetNativeLayout;
    void Initialize(PlugImageLayout layout, u32 seed) {
        SetNativeLayout(layout); Require(AllocatePixels() != nullptr, "allocation");
        u32 rng = seed * 1664525u + 1013904223u;
        for (std::size_t i = 0u; i < PixelBytes().size(); ++i) {
            rng = rng * 1664525u + 1013904223u; unsigned value = rng >> 24u;
            switch (seed % 8u) {
            case 0u: value = 0u; break; case 1u: value = 255u; break; case 2u: value = 127u; break;
            case 3u: value = (i & 1u) ? 128u : 127u; break; case 4u: value = (i & 1u) ? 255u : 0u; break;
            }
            PixelData()[i] = static_cast<unsigned char>(value);
        }
    }
};
struct Bitmap : CPlugBitmap { using CPlugBitmap::SetNativeFlags; };
struct Archive : CClassicArchive {
    CPlugFileImg *image;
    explicit Archive(CPlugFileImg *value) : image(value) { SetMemoryArchive(true); }
    void DoNodPtr(CMwNod *&node) override {
        unsigned long index = 0u; DoNatural(&index, 1u, 0); Require(index == 0u, "image archive index");
        if (!IsWriting()) node = image;
    }
};
void Parameters(Bitmap &bitmap, const std::array<u32, 3> &flags, u32 bias, u32 color, const std::vector<u32> &factors) {
    Bytes bytes;
    for (u32 word : {0u, flags[0], flags[1], bias, 0x3f800000u, 0u, color}) Word(bytes, word);
    CClassicBufferMemory buffer; buffer.WriteAll(bytes.data(), bytes.size()); buffer.Reset();
    Archive archive(bitmap.Image()); archive.SetArchiveBuffer(&buffer);
    Require(TmnfFormat::BitmapArchiveCodec::ArchiveChunk(archive, bitmap, TMNF_CLASS_CPlugBitmap | 0x22u), "image parameters");
    Require(buffer.GetCurOffset() == buffer.GetActualSize(), "image parameter consumption");
    bytes.clear(); Word(bytes, static_cast<u32>(factors.size())); for (u32 word : factors) Word(bytes, word);
    CClassicBufferMemory fade; fade.WriteAll(bytes.data(), bytes.size()); fade.Reset(); archive.SetArchiveBuffer(&fade);
    Require(TmnfFormat::BitmapArchiveCodec::ArchiveChunk(archive, bitmap, TMNF_CLASS_CPlugBitmap | 0x20u), "alpha factors");
    Require(fade.GetCurOffset() == fade.GetActualSize(), "alpha factor consumption");
    bitmap.SetNativeFlags(flags); archive.ClearArchiveBuffer();
}
u32 Bias(Bitmap &bitmap) {
    CClassicBufferMemory buffer; Archive archive(bitmap.Image()); archive.SetWriting(true); archive.SetArchiveBuffer(&buffer);
    Require(TmnfFormat::BitmapArchiveCodec::ArchiveChunk(archive, bitmap, TMNF_CLASS_CPlugBitmap | 0x22u), "parameter readback");
    Require(buffer.GetActualSize() == 28u, "parameter extent");
    const auto *bytes = static_cast<const unsigned char *>(buffer.Data()); u32 word = 0u;
    for (unsigned i = 0u; i < 4u; ++i) word |= static_cast<u32>(bytes[12u + i]) << (8u * i);
    return word;
}
void ComparePixels(const Bytes &actual, const Bytes &expected, const char *field) {
    Check(actual.size() == expected.size(), "actual allocation extent");
    for (std::size_t i = 0u; i < std::min(actual.size(), expected.size()); ++i) Check(actual[i] == expected[i], field);
}
Bytes State(Row &row, Bitmap &bitmap, int result) {
    row.Equal(result, "native result"); for (auto word : bitmap.NativeFlags()) row.Equal(word, "bitmap flags");
    row.Equal(Bias(bitmap), "alpha bias"); row.Equal(bitmap.BorderColor().value, "border color");
    auto &image = *bitmap.Image(); const auto &layout = image.NativeLayout();
    row.Equal(layout.width, "image width"); row.Equal(layout.height, "image height"); row.Equal(layout.depth, "raw image depth");
    row.Equal(layout.flags, "image flags"); row.Equal(image.PixelDataByteSize(), "cached byte size"); row.Equal(image.PixelBytes().size(), "resident byte size");
    row.Equal(image.BitmapOwner() == &bitmap, "image owner");
    const auto refs = image.MwForceRef(1u); image.MwForceRef(refs); row.Equal(refs, "image references");
    Bytes expected = row.PixelBytes(); ComparePixels(image.PixelBytes(), expected, "native pixel byte");
    row.Equal(0u, "native command safe-section balance"); return expected;
}
void Run(Row &row, char tag, u32 seed) {
    PlugImageLayout layout{row.Next(), row.Next(), row.Next(), row.Next()};
    const std::array<u32, 3> flags{row.Next(), row.Next(), row.Next()};
    const auto bias = row.Next(), color = row.Next(); std::vector<u32> factors(row.Next());
    for (auto &factor : factors) factor = row.Next();
    auto *image = new Image; image->Initialize(layout, seed); const Bytes base = image->PixelBytes();
    Bitmap bitmap; bitmap.SetImage(image); Parameters(bitmap, flags, bias, color, factors);
    for (unsigned repeat = 0u; repeat < 2u; ++repeat) {
        const int result = tag == 'M' ? bitmap.ComputeMipMapLevels() : bitmap.ReGenerate();
        const Bytes expected = State(row, bitmap, result);
        if (repeat == 0u && tag == 'M' && layout.Type() != 3u && layout.Format() == 0u && layout.StoredMipLevels() == 1u &&
            layout.depth == 1u && (flags[0] & 0x200000ffu) == 0u && (flags[1] & 0x180000u) == 0u &&
            (flags[2] & 0x1000000u) == 0u && layout.Type() != 2u &&
            ((flags[0] >> 25u) & 3u) != 3u && ((flags[0] >> 27u) & 3u) != 3u &&
            ((NativeBitmapMips::PowerOfTwo(layout.width) && NativeBitmapMips::PowerOfTwo(layout.height)) ||
             (((flags[0] >> 25u) & 3u) != 1u && ((flags[0] >> 27u) & 3u) != 1u))) {
            Bytes all = base;
            const auto mips = foreverviewer::NativeProjectorMipLevels(base, layout.width, layout.height, layout.Components(), flags[0], flags[1]);
            for (const auto &mip : mips) all.insert(all.end(), mip.begin(), mip.end());
            ComparePixels(all, expected, "viewer projector mip byte"); ++viewerCases;
            if (layout.height == 1u && layout.Components() == 1u && NativeBitmapMips::PowerOfTwo(layout.width) && layout.width > 1u) {
                Check(foreverviewer::NativeGeneratedL8MipLevels(base, flags[0], flags[1]) == mips, "viewer generated L8 chain"); ++viewerCases;
            }
        }
    }
}
void Boundaries() {
    record = "boundaries"; const auto first = checks;
    const auto reject = [](PlugImageLayout layout, std::array<u32, 3> flags) {
        Bitmap bitmap; auto *image = new Image; image->Initialize(layout, 7u); bitmap.SetImage(image); bitmap.SetNativeFlags(flags);
        const auto bytes = image->PixelBytes(); Check(bitmap.ComputeMipMapLevels() == 0, "unsafe producer rejected");
        Check(image->PixelBytes() == bytes && image->NativeLayout().flags == layout.flags, "rejection leaves image unchanged");
    };
    reject({4u, 4u, 1u, 0x8011u}, {3u << 25u, 0u, 0u});
    reject({3u, 1u, 1u, 0x8011u}, {1u << 27u, 0u, 0u});
    reject({3u, 3u, 1u, 0x80d1u}, {0u, 0u, 0u});
    reject({4u, 4u, 1u, 0x8005u}, {10u, 0u, 0u});
    reject({4u, 4u, 1u, 0x800du}, {20u, 0u, 0u});
    reject({0u, 4u, 1u, 0x8011u}, {0u, 0u, 0u});
    reject({4u, 4u, 2u, 0x8011u}, {0x200000u, 0u, 0x1000000u});
    Bitmap empty; Check(empty.ComputeMipMapLevels() == 0, "missing image rejected");
    auto *unloaded = new Image; unloaded->SetNativeLayout({4u, 4u, 1u, 0x8011u}); empty.SetImage(unloaded);
    Check(empty.ComputeMipMapLevels() == 0, "unavailable pixels rejected");
    NativeBitmapMips::Policy policy; std::vector<Bytes> result{{1u}};
    Check(!NativeBitmapMips::Generate({}, UINT32_MAX, UINT32_MAX, 1u, 4u, 6u, false, policy, result) && result.empty(), "overflow rejected");
    Check(!NativeBitmapMips::Generate(Bytes(7u), 2u, 2u, 1u, 2u, 0u, false, policy, result), "short buffer rejected");
    boundaries = checks - first;
}
}
int main(int argc, char **argv) {
    try {
        Require(argc == 2, "fixture argument"); std::ifstream input(argv[1]); Require(bool(input), "fixture open");
        std::string line; unsigned kernels = 0u;
        while (std::getline(input, line)) {
            if (line.empty() || line[0] == '#') continue;
            Row row(line); char tag; row.stream >> tag;
            if (tag == 'D') {
                std::string key, hex; row.stream >> key >> hex; Require(blobs.emplace(key, Decode(hex)).second, "unique blob"); continue;
            }
            if (tag == 'K') {
                record = "kernel"; for (float weight : NativeBitmapMips::Gaussian) row.Equal(Bits(weight), "Gaussian word");
                row.Equal(Bits(NativeBitmapMips::NormalEpsilon), "normal epsilon word"); ++kernels;
            } else {
                u32 seed; Require(bool(row.stream >> seed), "seed"); record = std::string(1u, tag) + ':' + std::to_string(seed);
                Require(tag == 'M' || tag == 'R', "case tag"); ++cases[tag == 'R']; Run(row, tag, seed);
            }
            std::string extra; Require(!(row.stream >> extra), "fixture exhausted");
        }
        Require(cases == std::array<std::size_t, 2>{6937u, 6571u} && kernels == 1u, "complete native corpus");
#ifndef BITMAP_MIP_BASELINE
        Boundaries();
#endif
        for (const auto &[field, count] : failedFields) std::cerr << field << ": " << count << '\n';
        std::cout << "direct=" << cases[0] << " regeneration=" << cases[1] << " viewer=" << viewerCases
                  << " boundaries=" << boundaries << " checks=" << checks << " mismatches=" << failures << '\n';
        return failures ? 1 : 0;
    } catch (const std::exception &error) { std::cerr << error.what() << '\n'; return 2; }
}
