#include "engine/resources/plug_file_img.h"
#include "engine/rendering/plug_bitmap.h"
#include "engine/core/gm_types.h"

#include <algorithm>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>

namespace {
using Bytes = std::vector<unsigned char>;
std::size_t checks = 0u, failures = 0u, queries = 0u, boundaries = 0u, exceptions = 0u;
std::array<std::size_t, 5> cases{};
std::map<std::string, Bytes> blobs;
std::map<std::string, std::size_t> fields;
std::string record;
void Check(bool okay, const char *field) {
    ++checks;
    if (!okay) { ++fields[field]; if (++failures <= 16u) std::cerr << record << ": " << field << '\n'; }
}
void Require(bool okay, const char *field) { if (!okay) throw std::runtime_error(record + ": " + field); }
Bytes Decode(const std::string &text) {
    if (text == "-") return {};
    Require(text.size() % 2u == 0u, "pixel token extent"); Bytes result(text.size() / 2u);
    for (std::size_t i = 0u; i < result.size(); ++i) result[i] = std::stoul(text.substr(i * 2u, 2u), nullptr, 16);
    return result;
}
struct Row {
    std::istringstream stream;
    explicit Row(const std::string &line) : stream(line) {}
    u32 Next() { u32 value; Require(bool(stream >> std::hex >> value), "state field"); return value; }
    void Equal(std::uint64_t value, const char *field) { Check(value == Next(), field); }
    void Pixels(const Bytes &actual) {
        std::string token; Require(bool(stream >> token), "pixel data");
        const Bytes direct = token[0] == '@' ? Bytes{} : Decode(token);
        const auto &expected = token[0] == '@' ? blobs.at(token) : direct;
        Check(actual.size() == expected.size(), "resident byte count");
        for (std::size_t i = 0u; i < std::min(actual.size(), expected.size()); ++i) Check(actual[i] == expected[i], "native pixel byte");
    }
};
struct Image : CPlugFileGen {
    void Initialize(PlugImageLayout layout, u32 seed) {
        SetNativeLayout(layout); Require(AllocatePixels() != nullptr, "image allocation");
        for (std::size_t i = 0u; i < PixelBytes().size(); ++i) PixelData()[i] = static_cast<unsigned char>(i * 37u + seed * 17u + (i >> 2u) * 13u);
        if ((layout.Format() == 4u || layout.Format() == 5u) && seed % 3u == 0u) PixelData()[1] = PixelData()[0];
    }
    using CPlugFileImg::SetNativeLayout;
};
struct Bitmap : CPlugBitmap {
    void Flags(const std::array<u32, 3> &flags) { SetNativeFlags(flags); }
};
void State(Row &row, const CPlugFileImg &image) {
    const auto &layout = image.NativeLayout();
    row.Equal(layout.width, "image width"); row.Equal(layout.height, "image height"); row.Equal(layout.depth, "raw image depth");
    row.Equal(layout.flags, "image flags"); row.Equal(image.PixelDataByteSize(), "cached image byte size");
    row.Equal(image.IsInSystemMemory(), "resident image"); row.Equal(image.PixelBytes().size(), "actual pixel extent"); row.Pixels(image.PixelBytes());
}
u32 Offset(const CPlugFileImg &image, unsigned char *pointer) {
    Require(pointer != nullptr, "native-qualified image pointer"); return static_cast<u32>(pointer - image.PixelData());
}
void Addresses(Row &row, const Image &image) {
    for (u32 count = row.Next(); count != 0u; --count) {
        const u32 face = row.Next(), level = row.Next(); u32 size = 0u; GmNat3 extent{};
        row.Equal(Offset(image, image.GetFaceLevel(face, level, &size, &extent)), "face/mip offset");
        row.Equal(size, "face/mip byte count"); row.Equal(extent.x, "mip width"); row.Equal(extent.y, "mip height"); row.Equal(extent.z, "mip depth");
        if (row.Next()) { const u32 x = row.Next(), y = row.Next(); row.Equal(Offset(image, image.GetPixelMip(x, y, level, face)), "mip pixel offset"); }
        ++queries;
    }
    for (u32 count = row.Next(); count != 0u; --count) {
        const u32 face = row.Next(), x = row.Next(), y = row.Next();
        row.Equal(Offset(image, image.GetWrappedPixel(static_cast<std::int32_t>(x), static_cast<std::int32_t>(y), face)), "wrapped pixel offset"); ++queries;
    }
}
void Run(Row &row, char tag, u32 seed) {
    PlugImageLayout layout; layout.width = row.Next(); layout.height = row.Next(); layout.depth = row.Next(); layout.flags = row.Next();
    if (tag == 'R') {
        (void)row.Next(); auto *image = new Image; image->Initialize(layout, seed); Bitmap bitmap; bitmap.SetImage(image);
        const std::array<u32, 3> flags{row.Next(), row.Next(), row.Next()}; const u32 color = row.Next();
        bitmap.SetBorderAlpha(0, 1.0f); bitmap.Flags(flags); Check(bitmap.BorderColor().value == color, "regeneration border input");
        for (u32 repeat = 0u; repeat < 2u; ++repeat) {
            row.Equal(bitmap.ReGenerate(), "bitmap regeneration result");
            for (u32 word : bitmap.NativeFlags()) row.Equal(word, "bitmap regeneration flags");
            State(row, *image); row.Equal(image->BitmapOwner() == &bitmap, "image owner identity");
            const u32 refs = image->MwForceRef(1u); image->MwForceRef(refs); row.Equal(refs, "image references");
        }
        return;
    }
    Image image; image.Initialize(layout, seed);
    if (tag == 'Q') Addresses(row, image);
    else if (tag == 'A') { image.AddAlpha_BGRA(row.Next()); State(row, image); }
    else if (tag == 'P') { image.Force1stPixelAlpha0(); State(row, image); image.Force1stPixelAlpha0(); State(row, image); }
    else if (tag == 'B') {
        const u32 route = row.Next(), width = row.Next(); GxBGRAColor color{row.Next()};
        image.ForceBorders_BGRA(color, route & 1u, route & 2u, width); State(row, image); row.Equal(color.value, "unchanged border color");
    } else Require(false, "record type");
}
template<class Function> void Reject(Function function, const char *field) {
    bool rejected = false;
    try { function(); } catch (const std::invalid_argument &) { rejected = true; }
    Check(rejected, field);
}
void Boundaries() {
    record = "boundaries"; const auto start = checks;
    Image image; image.Initialize({4u, 4u, 1u, 0x800du}, 3u); const auto before = image.PixelBytes();
    Check(image.GetFaceLevel(1u, 0u) == nullptr && image.GetFaceLevel(0u, 32u) == nullptr, "invalid face/level rejected");
    Check(image.GetPixelMip(4u, 0u, 0u, 0u) == nullptr && image.GetPixelMip(0u, 4u, 0u, 0u) == nullptr, "invalid pixel coordinates rejected");
    GxBGRAColor color{0x12345678u}; Reject([&] { image.ForceBorders_BGRA(color, 1, 1, 5u); }, "oversized border rejected");
    Check(image.PixelBytes() == before, "invalid border preserves pixels");
    Image mips; mips.Initialize({4u, 4u, 1u, 0x1000du}, 5u); const auto old = mips.PixelBytes();
    Reject([&] { mips.Force1stPixelAlpha0(); }, "unsafe converted mip chain rejected");
    Check(mips.PixelBytes() == old, "rejected mip conversion preserves pixels");
    Image compressed; compressed.Initialize({1u, 1u, 1u, 0x8031u}, 0u); compressed.AddAlpha_BGRA(0u);
    Reject([&] { compressed.Force1stPixelAlpha0(); }, "short compressed alpha block rejected");
    Image narrow; narrow.Initialize({4u, 4u, 1u, 0x8005u}, 0u);
    Reject([&] { narrow.ForceBorders_BGRA(color, 0, 0, 1u); }, "underflowing border channels rejected");
    Image wide; wide.Initialize({4u, 4u, 1u, 0x8015u}, 0u);
    Reject([&] { wide.AddAlpha_BGRA(0u); }, "overlapping alpha conversion rejected");
    Image empty; empty.SetNativeLayout({4u, 4u, 1u, 0x8011u});
    Check(empty.GetFaceLevel(0u, 0u) == nullptr && empty.GetWrappedPixel(0, 0, 0u) == nullptr, "unallocated addressing rejected");
    Reject([&] { empty.Force1stPixelAlpha0(); }, "unallocated alpha write rejected");
    Image zero; zero.Initialize({0u, 1u, 1u, 0x8011u}, 0u);
    Check(zero.GetWrappedPixel(-1, 0, 0u) == nullptr, "zero-width wrap rejected");
    Image cube; cube.Initialize({4u, 4u, 1u, 0x8012u}, 0u);
    Check(cube.GetFaceLevel(6u, 0u) == nullptr, "cube face limit");
    boundaries = checks - start;
}
}
int main(int argc, char **argv) {
    try {
        Require(argc == 2, "fixture argument"); std::ifstream input(argv[1]); Require(bool(input), "fixture open"); std::string line;
        while (std::getline(input, line)) {
            if (line.empty() || line[0] == '#') continue;
            Row row(line); char tag; row.stream >> tag;
            if (tag == 'D') {
                std::string key, bytes; row.stream >> key >> bytes; Require(!blobs.count(key), "unique byte dictionary entry");
                blobs.emplace(key, Decode(bytes)); continue;
            }
            u32 seed; Require(bool(row.stream >> seed), "case seed"); record = std::string(1u, tag) + ':' + std::to_string(seed);
            const std::string tags = "QAPBR"; const auto index = tags.find(tag); Require(index != std::string::npos, "case tag"); ++cases[index];
#ifdef IMAGE_PROCESSING_BASELINE
            try { Run(row, tag, seed); } catch (const std::exception &) { ++exceptions; Check(false, "previous implementation exception"); continue; }
#else
            Run(row, tag, seed);
#endif
            std::string extra; Require(!(row.stream >> extra), "fixture exhausted");
        }
        Require(cases == std::array<std::size_t, 5>{972u, 1472u, 798u, 8278u, 21938u}, "complete native corpus");
        Require(queries == 11088u, "complete address corpus");
#ifndef IMAGE_PROCESSING_BASELINE
        Boundaries();
#endif
        for (const auto &[field, count] : fields) std::cerr << field << ": " << count << '\n';
        std::cout << "layouts=" << cases[0] << " alpha=" << cases[1] << " first=" << cases[2] << " borders=" << cases[3] << " regeneration=" << cases[4]
                  << " queries=" << queries << " boundaries=" << boundaries << " exceptions=" << exceptions << " checks=" << checks << " mismatches=" << failures << '\n';
        return failures ? 1 : 0;
    } catch (const std::exception &error) { std::cerr << error.what() << '\n'; return 2; }
}
