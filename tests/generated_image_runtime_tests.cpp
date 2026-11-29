#include "engine/resources/plug_file_img.h"
#include "engine/rendering/plug_bitmap.h"
#include "engine/core/classic_buffer.h"
#include "format/archive/classic_archive.h"

#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>

namespace {
using Bytes = std::vector<unsigned char>;
std::size_t checks = 0, failures = 0, cases = 0;
std::size_t archiveCases = 0, layoutCases = 0, usageCases = 0;
std::size_t fallbackCases = 0, alphaCases = 0, ownerCases = 0, rejectionChecks = 0;
unsigned caseId = 0;
void Check(bool pass, const char *field) {
    ++checks;
    if (!pass && ++failures <= 16u) std::cerr << "case " << caseId << ": " << field << '\n';
}
Bytes Hex(const std::string &text) {
    if (text == "-") return {};
    Bytes result;
    for (std::size_t i = 0; i < text.size(); i += 2u)
        result.push_back(static_cast<unsigned char>(std::stoul(text.substr(i, 2u), nullptr, 16)));
    return result;
}
void Equal(const void *data, std::size_t size, const Bytes &expected, const char *field) {
    Check(size == expected.size(), field);
    if (size == expected.size()) {
        const auto *bytes = static_cast<const unsigned char *>(data);
        for (std::size_t i = 0; i < size; ++i) Check(bytes[i] == expected[i], field);
    }
}
void Word(Bytes &bytes, u32 value) {
    for (unsigned i = 0; i < 4; ++i) bytes.push_back(value >> (8u * i));
}
struct Image : CPlugFileGen {
    unsigned callbackMode = 0;
    void Layout(const PlugImageLayout &layout) { SetNativeLayout(layout); }
    int ReGenerate() override {
        if (callbackMode == 1u) return 0;
        const int result = CPlugFileGen::ReGenerate();
        if (callbackMode == 2u) GenPixels(2, 3, 2, 0, 1);
        if (callbackMode == 3u) GenRender(4, 2, 3);
        return result;
    }
    void Seed(unsigned seed) {
        const u32 flags[]{0x0000800d, 0x35a51c0d, 0x8200900f, 0x20f0142e};
        SetNativeLayout({3, 5, seed % 4u + 1u, flags[seed % 4u]});
        Bytes data;
        for (u32 word : {0x80000002u, 0x7fffffffu, 6u, 0xa1u, 0xa2u, 0xa3u, 0xa4u, 0xa5u, 0xa6u,
                        1u, 0u, 0x80000000u, 0x3f800000u, 0x7fc12345u, 2u, 0x3eaaaaabu, 0x7fc56789u})
            Word(data, word);
        CClassicBufferMemory buffer; buffer.WriteAll(data.data(), data.size()); buffer.SetCurOffset(0);
        CClassicArchive archive; archive.SetArchiveBuffer(&buffer);
        if (!Archive(archive)) throw std::runtime_error("Cannot initialize native descriptor");
    }
};
void State(std::istringstream &row, const Image &image) {
    char tag; u32 kind, width, height, depth, flags, size, allocated, full, base, levels, volumeDepth, componentBytes;
    std::string ints, vectors, floats, pixels;
    row >> tag >> std::hex >> kind >> std::dec >> width >> height >> depth >> std::hex >> flags
        >> std::dec >> size >> allocated >> full >> base >> levels >> volumeDepth >> componentBytes
        >> ints >> vectors >> floats >> pixels;
    if (!row || tag != 'S') throw std::runtime_error("Bad native state");
    Check(image.GeneratorKind() == kind, "generator kind");
    Check(image.Width() == width && image.Height() == height && image.Depth() == depth, "dimensions");
    Check(image.NativeLayout().flags == flags, "format flags");
    Check(image.PixelDataByteSize() == size, "cached byte size");
    Check(image.IsInSystemMemory() == static_cast<int>(allocated), "allocation presence");
    Check((image.PixelData() != nullptr) == (allocated != 0u), "allocation pointer presence");
    u32 actualFull = 0u, actualBase = 0u;
    Check(image.NativeLayout().ByteCount(true, &actualFull) && actualFull == full, "full byte size");
    Check(image.NativeLayout().ByteCount(false, &actualBase) && actualBase == base, "base byte size");
    if (levels != UINT32_MAX) Check(image.ComputeNbMipMapLevel() == levels, "mip levels");
    Check(image.GetDepth() == volumeDepth, "volume depth");
    Check(image.GetByteSizePerComp() == componentBytes, "component byte size");
    Equal(image.IntegerParameters().data(), image.IntegerParameters().size() * 4u, Hex(ints), "integer parameters");
    Equal(image.VectorParameters().data(), image.VectorParameters().size() * 16u, Hex(vectors), "vector parameters");
    Equal(image.FloatParameters().data(), image.FloatParameters().size() * 4u, Hex(floats), "float parameters");
    if (pixels != "?") Equal(image.PixelBytes().data(), image.PixelBytes().size(), Hex(pixels), "pixels");
    else Check(image.PixelBytes().size() == full, "uninitialized allocation extent");
}
void Invoke(Image &g, u32 kind, const std::array<u32, 5> &p) {
    switch (kind) {
    case 0: g.GenChecker(p[0]); break;
    case 5: g.GenRender(p[0], p[1], p[2]); break;
    case 6: g.GenRenderCube(p[0], p[1]); break;
    case 9: g.GenPixels(p[0], p[1], p[2], p[3], p[4]); break;
    case 10: g.GenDepth(p[0], p[1]); break;
    case 11: g.GenDepthCube(p[0]); break;
    case 12: g.GenRenderF(p[0], p[1], p[2]); break;
    case 29: g.GenUnalloc(p[0], p[1], p[2], p[3], p[4]); break;
    case 31: g.GenRenderCubeF(p[0], p[1]); break;
    default: throw std::runtime_error("Unknown generator");
    }
}
void Result(std::istringstream &row, int actual) {
    char tag; int expected; row >> tag >> expected;
    if (!row || tag != 'R') throw std::runtime_error("Bad native result");
    Check(actual == expected, "regeneration result");
}
void ArchiveCase(std::istringstream &row) {
    unsigned seed, mode; std::string header;
    row >> caseId >> seed >> mode >> header;
    Image image; image.Seed(seed); image.GenPixels(3, 5, 3, 0, 1); image.callbackMode = mode;
    Bytes data = Hex(header);
    for (u32 i = 0; i < 4096u; ++i) data.push_back(static_cast<unsigned char>(i * 13u + seed * 7u + 19u));
    CClassicBufferMemory source; source.WriteAll(data.data(), data.size()); source.SetCurOffset(0);
    CClassicArchive reader; reader.SetArchiveBuffer(&source);
    Check(image.Archive(reader), "archive read"); State(row, image);
    char tag; unsigned offset; row >> tag >> offset;
    if (!row || tag != 'P') throw std::runtime_error("Bad archive cursor");
    Check(source.GetCurOffset() == offset, "archive cursor");
    std::string saved; row >> tag >> saved;
    if (!row || tag != 'W') throw std::runtime_error("Bad saved archive");
    CClassicBufferMemory target; CClassicArchive writer;
    writer.SetArchiveBuffer(&target); writer.SetWriting(true);
    Check(image.Archive(writer), "archive write");
    Equal(target.Data(), target.GetActualSize(), Hex(saved), "saved archive bytes");
    State(row, image);
    // Truncated input is a portable rejection contract, not a native crash oracle.
    for (unsigned length = 0; length < offset; ++length) {
        CClassicBufferMemory partial; partial.WriteAll(data.data(), length); partial.SetCurOffset(0);
        CClassicArchive truncated; truncated.SetArchiveBuffer(&partial);
        Image candidate; candidate.Seed(seed); candidate.GenPixels(3, 5, 3, 0, 1); candidate.callbackMode = mode;
        Check(!candidate.Archive(truncated), "truncated archive rejected"); ++rejectionChecks;
    }
    ++archiveCases;
}
void LayoutCase(std::istringstream &row) {
    PlugImageLayout layout; u32 full, base, levels, depth, component, allocated, size, offset, deleted, retainedSize;
    row >> caseId >> layout.width >> layout.height >> layout.depth >> std::hex >> layout.flags >> std::dec
        >> full >> base >> levels >> depth >> component >> allocated >> size >> offset >> deleted >> retainedSize;
    if (!row) throw std::runtime_error("Bad layout case");
    Image image; image.Layout(layout);
    u32 actual = 0;
    Check(layout.ByteCount(true, &actual) && actual == full, "layout full size");
    Check(layout.ByteCount(false, &actual) && actual == base, "layout base size");
    if (levels != UINT32_MAX) Check(image.ComputeNbMipMapLevel() == levels, "layout mip levels");
    Check(image.GetDepth() == depth, "layout depth");
    Check(image.GetByteSizePerComp() == component, "layout component size");
    image.AllocatePixels();
    Check(image.IsInSystemMemory() == static_cast<int>(allocated), "layout allocation presence");
    Check(image.PixelDataByteSize() == size, "layout allocated size");
    Check(image.PixelBytes().size() == (allocated ? full : 0u), "layout storage size");
    if (offset != UINT32_MAX && allocated && offset < image.PixelBytes().size())
        Check(image.GetPixel(layout.width - 1u, layout.height - 1u) == image.PixelData() + offset, "native pixel addressing");
    image.DeletePixels();
    Check(image.IsInSystemMemory() == static_cast<int>(deleted), "layout deleted pixels");
    Check(image.PixelDataByteSize() == retainedSize, "layout retained byte size");
    ++layoutCases;
}
struct BaseImage : CPlugFileImg {
    void Layout(const PlugImageLayout &layout) { SetNativeLayout(layout); }
};
void UsageCase(std::istringstream &row) {
    unsigned generated, format, components, mask, usage;
    row >> caseId >> generated >> format >> components >> std::hex >> mask >> std::dec >> usage;
    if (!row) throw std::runtime_error("Bad bitmap usage case");
    const PlugImageLayout layout{4, 4, 1, 1u | (format << 5u) | (components << 2u) | 0x8000u};
    CPlugBitmap bitmap;
    if (generated) {
        auto *image = new Image; image->Layout(layout); bitmap.SetImage(image);
    } else {
        auto *image = new BaseImage; image->Layout(layout); bitmap.SetImage(image);
    }
    for (u32 i = 0; i < 32u; ++i)
        Check(bitmap.CheckUsage(static_cast<CPlugBitmap::EUsage>(i)) == static_cast<int>((mask >> i) & 1u), "bitmap usage component classification");
    Check(bitmap.Usage() == usage, "bitmap usage fallback");
    ++usageCases;
}
void FallbackCase(std::istringstream &row) {
    unsigned generated, format, components, previousUsage, previousComponents, resident, usage;
    row >> caseId >> generated >> format >> components >> previousUsage >> previousComponents >> resident >> usage;
    if (!row) throw std::runtime_error("Bad bitmap fallback case");
    CPlugBitmap bitmap;
    auto *previous = new Image; previous->GenRender(4, 4, previousComponents); bitmap.SetImage(previous);
    Check(bitmap.SetUsage(static_cast<CPlugBitmap::EUsage>(previousUsage)) != 0, "initial bitmap usage");
    const PlugImageLayout layout{4, 4, 1, 0x8001u | (format << 5u) | (components << 2u)};
    CPlugFileImg *image;
    if (generated) { auto *g = new Image; g->Layout(layout); image = g; }
    else { auto *g = new BaseImage; g->Layout(layout); image = g; }
    if (resident) image->AllocatePixels();
    bitmap.SetImage(image);
    Check(bitmap.Usage() == usage, "bitmap fallback branch"); ++fallbackCases;
}
void AlphaCase(std::istringstream &row) {
    unsigned seed, width, height, components, levels, alpha;
    row >> caseId >> seed >> width >> height >> components >> levels >> alpha;
    if (!row) throw std::runtime_error("Bad alpha case");
    Image image; image.Seed(seed); image.GenPixels(width, height, components, 0, levels);
    for (std::size_t i = 0; i < image.PixelBytes().size(); ++i)
        image.PixelData()[i] = static_cast<unsigned char>(i * 7u + 11u);
    State(row, image); image.AddAlpha_BGRA(static_cast<unsigned char>(alpha)); State(row, image);
    ++alphaCases;
}
void OwnerState(std::istringstream &row, const CPlugBitmap &bitmap, const Image &image) {
    char tag; unsigned usage, dirty, bound; row >> tag >> usage >> dirty >> bound;
    if (!row || tag != 'T') throw std::runtime_error("Bad owner state");
    Check(bitmap.Usage() == usage, "regenerated bitmap usage");
    Check(bitmap.IsDirty() == (dirty != 0u), "regenerated bitmap dirtiness");
    Check((image.BitmapOwner() == &bitmap) == (bound != 0u), "regenerated bitmap owner");
}
void OwnerCase(std::istringstream &row) {
    unsigned seed, kind; std::array<u32, 5> p;
    row >> caseId >> seed >> kind >> std::hex;
    for (auto &value : p) row >> value;
    row >> std::dec; if (!row) throw std::runtime_error("Bad owner case");
    CPlugBitmap bitmap; auto *image = new Image;
    image->Seed(seed); image->GenPixels(3, 5, 3, 0, 1); bitmap.SetImage(image);
    Invoke(*image, kind, p); bitmap.SetDirty(0);
    State(row, *image); OwnerState(row, bitmap, *image);
    Result(row, image->ReGenerate()); State(row, *image); OwnerState(row, bitmap, *image);
    ++ownerCases;
}
}

int main(int argc, char **argv) {
    try {
        Image plain;
        plain.GenPlain({0.1f, 0.25f, 0.5f, 0.75f}, 2, 3, 4);
        Check(plain.GeneratorKind() == 2u && plain.Width() == 2u && plain.Height() == 3u,
                "plain descriptor");
        for (unsigned i = 0; i < 6u; ++i)
            Equal(plain.PixelData() + i * 4u, 4, {127, 63, 25, 191}, "plain BGRA truncation");
        plain.GenPlain({0.5f, 0.5f, 0.5f, 0.5f}, 16, 16, 4);
        Check(plain.ReGenerate() && plain.PixelBytes() == Bytes(16u * 16u * 4u, 127),
                "PC3 mood plain image");
        CClassicBufferMemory savedPlain; CClassicArchive writePlain;
        writePlain.SetArchiveBuffer(&savedPlain); writePlain.SetWriting(true);
        Check(plain.Archive(writePlain), "plain archive write");
        savedPlain.SetCurOffset(0);
        CClassicArchive readPlain; readPlain.SetArchiveBuffer(&savedPlain);
        Image restoredPlain;
        Check(restoredPlain.Archive(readPlain) && restoredPlain.PixelBytes() == plain.PixelBytes(),
                "plain archive regeneration");
        if (argc != 3) throw std::runtime_error("Expected runtime and extended native fixtures");
        std::ifstream input(argv[1]); if (!input) throw std::runtime_error("Cannot open fixture");
        for (std::string line; std::getline(input, line);) {
            if (line.empty() || line[0] == '#') continue;
            std::istringstream row(line); char tag; u32 seed, kind; std::array<u32, 5> p;
            row >> tag >> caseId >> seed >> kind >> std::hex;
            for (auto &value : p) row >> value;
            row >> std::dec;
            if (!row || tag != 'C') throw std::runtime_error("Bad case");
            Image image; image.Seed(seed); State(row, image);
            Invoke(image, kind, p); State(row, image);
            for (std::size_t i = 0; i < image.PixelBytes().size(); ++i)
                image.PixelData()[i] ^= static_cast<unsigned char>(i * 7u + 11u);
            image.AllocatePixels(); State(row, image);
            Result(row, image.ReGenerate()); State(row, image);
            image.DeletePixels(); State(row, image);
            Result(row, image.ReGenerate()); State(row, image);
            ++cases;
        }
        Check(cases == 1064u, "complete corpus");
        std::ifstream extended(argv[2]); if (!extended) throw std::runtime_error("Cannot open extended fixture");
        for (std::string line; std::getline(extended, line);) {
            if (line.empty() || line[0] == '#') continue;
            std::istringstream row(line); char tag; row >> tag;
            if (tag == 'A') ArchiveCase(row);
            else if (tag == 'L') LayoutCase(row);
            else if (tag == 'B') UsageCase(row);
            else if (tag == 'D') FallbackCase(row);
            else if (tag == 'Q') AlphaCase(row);
            else if (tag == 'E') OwnerCase(row);
            else throw std::runtime_error("Unknown extended case");
            std::string tail; Check(!(row >> tail), "complete extended record");
        }
        Check(archiveCases == 2136u && layoutCases == 6400u && usageCases == 160u &&
              fallbackCases == 4160u && alphaCases == 720u && ownerCases == 296u, "complete extended corpus");
        std::cout << cases << " native image transition cases, " << checks << " exact checks, "
                  << failures << " mismatches (" << archiveCases << " archives, " << layoutCases
                  << " layouts, " << usageCases << " bitmap usage, " << fallbackCases
                  << " fallback, " << alphaCases << " alpha, " << ownerCases << " owner cases; " << rejectionChecks
                  << " portable rejection checks)\n";
        return failures != 0u;
    } catch (const std::exception &error) { std::cerr << error.what() << '\n'; return 1; }
}
