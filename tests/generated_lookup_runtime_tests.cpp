#include "engine/resources/plug_file_img.h"
#include "engine/core/classic_buffer.h"
#include "format/archive/classic_archive.h"

#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>

namespace {
using Bytes = std::vector<unsigned char>;
std::size_t checks = 0u, failures = 0u, pixelBytes = 0u;
unsigned caseId = 0u;
std::ifstream nativePixels;
void Check(bool okay, const char *field) {
    ++checks;
    if (!okay && ++failures <= 20u) std::cerr << "case " << caseId << ": " << field << '\n';
}
void Word(Bytes &out, u32 word) {
    for (unsigned i = 0u; i < 4u; ++i) out.push_back(static_cast<unsigned char>(word >> (8u * i)));
}
Bytes Hex(const std::string &text) {
    if (text == "-") return {};
    if (text.size() % 2u) throw std::runtime_error("odd hexadecimal byte count");
    Bytes result;
    for (std::size_t i = 0u; i < text.size(); i += 2u)
        result.push_back(static_cast<unsigned char>(std::stoul(text.substr(i, 2u), nullptr, 16)));
    return result;
}
float Real(u32 word) { float value; std::memcpy(&value, &word, 4u); return value; }
bool Load(CPlugFileGen &image, const Bytes &data, unsigned long *offset = nullptr) {
    CClassicBufferMemory buffer; buffer.WriteAll(data.data(), data.size()); buffer.SetCurOffset(0u);
    CClassicArchive archive; archive.SetArchiveBuffer(&buffer);
    const bool okay = image.Archive(archive);
    if (offset) *offset = buffer.GetCurOffset();
    return okay;
}
struct Image : CPlugFileGen {
    void Seed(unsigned index) {
        const u32 flags[]{0x0000800d, 0x35a51c0d, 0x8200900f, 0x20f0142e};
        SetNativeLayout({3u, 5u, index % 4u + 1u, flags[index % 4u]});
        Bytes data;
        for (u32 word : {0x80000002u, 0x7fffffffu, 6u, 0xa1u, 0xa2u, 0xa3u, 0xa4u, 0xa5u, 0xa6u,
                        1u, 0u, 0x80000000u, 0x3f800000u, 0x7fc12345u, 2u, 0x3f200000u, 0x7fc56789u}) Word(data, word);
        if (!Load(*this, data)) throw std::runtime_error("seed archive");
        GenPixels(3u, 5u, 3u, 0u, 1u);
    }
};
void Equal(const void *data, std::size_t size, const Bytes &expected, const char *field) {
    Check(size == expected.size(), field);
    if (size == expected.size() && size != 0u) Check(std::memcmp(data, expected.data(), size) == 0, field);
}
void State(std::istream &row, const Image &image) {
    char tag; u32 kind, width, height, depth, flags, cached, resident, size;
    std::string ints, vectors, floats; std::uint64_t hash, offset;
    row >> tag >> std::hex >> kind >> std::dec >> width >> height >> depth >> std::hex >> flags
        >> std::dec >> cached >> resident >> size >> ints >> vectors >> floats >> std::hex >> hash >> std::dec >> offset;
    if (!row || tag != 'S') throw std::runtime_error("native state row");
    Check(image.GeneratorKind() == kind, "generator kind");
    Check(image.Width() == width && image.Height() == height && image.Depth() == depth, "dimensions and raw depth");
    Check(image.NativeLayout().flags == flags, "native format flags");
    Check(image.PixelDataByteSize() == cached, "cached byte count");
    Check(image.IsInSystemMemory() == static_cast<int>(resident), "resident pixels");
    u32 actualSize = 0u;
    Check(image.NativeLayout().ByteCount(true, &actualSize) && actualSize == size, "layout byte count");
    Equal(image.IntegerParameters().data(), image.IntegerParameters().size() * 4u, Hex(ints), "integer parameters");
    Equal(image.VectorParameters().data(), image.VectorParameters().size() * 16u, Hex(vectors), "vector parameters");
    Equal(image.FloatParameters().data(), image.FloatParameters().size() * 4u, Hex(floats), "float parameters");
    Check(image.PixelBytes().size() == (resident ? size : 0u), "pixel storage size");
    std::uint64_t actualHash = 14695981039346656037ull;
    for (auto byte : image.PixelBytes()) { actualHash ^= byte; actualHash *= 1099511628211ull; }
    Check(hash == actualHash, "complete pixel fingerprint");
    if (nativePixels.is_open()) {
        nativePixels.seekg(static_cast<std::streamoff>(offset)); Bytes expected(resident ? size : 0u);
        if (!nativePixels.read(reinterpret_cast<char *>(expected.data()), expected.size())) throw std::runtime_error("native pixel data");
        if (expected.size() == image.PixelBytes().size())
            for (std::size_t i = 0u; i < expected.size(); ++i) Check(image.PixelBytes()[i] == expected[i], "native pixel byte");
    }
    pixelBytes += resident ? size : 0u;
}
void Direct(std::istream &row) {
    unsigned index, kind, a, b; u32 exponent; std::array<float, 4> low{}, high{};
    row >> caseId >> index >> kind >> a >> b >> std::hex >> exponent;
    for (auto &value : low) { u32 word; row >> word; value = Real(word); }
    for (auto &value : high) { u32 word; row >> word; value = Real(word); }
    if (!row) throw std::runtime_error("native direct case");
    Image image; image.Seed(index);
    switch (kind) {
    case 1u: image.GenLightMap(a, b); break;
    case 7u: image.GenCubeNormals(a, b, low, high); break;
    case 14u: image.GenSpecular(a, Real(exponent)); break;
    case 17u: image.GenSpecularCube(a, Real(exponent)); break;
    default: throw std::runtime_error("native generator kind");
    }
    State(row, image);
    for (std::size_t i = 0u; i < image.PixelBytes().size(); ++i) image.PixelData()[i] ^= static_cast<unsigned char>(i * 7u + 11u);
    char tag; int result; row >> tag >> result;
    if (!row || tag != 'R') throw std::runtime_error("native regeneration result");
    Check(image.ReGenerate() == result, "regeneration result"); State(row, image);
}
void Archive(std::istream &row) {
    unsigned index; std::string hex; row >> caseId >> index >> hex;
    const auto bytes = Hex(hex); Image image; image.Seed(index); unsigned long actualOffset;
    Check(Load(image, bytes, &actualOffset), "archive admitted"); State(row, image);
    char tag; unsigned offset; row >> tag >> offset;
    if (!row || tag != 'P') throw std::runtime_error("native archive cursor");
    Check(actualOffset == offset, "archive cursor"); row >> tag >> hex;
    if (!row || tag != 'W') throw std::runtime_error("native archive write");
    CClassicBufferMemory buffer; CClassicArchive writer; writer.SetArchiveBuffer(&buffer); writer.SetWriting(true);
    Check(image.Archive(writer), "archive write"); Equal(buffer.Data(), buffer.GetActualSize(), Hex(hex), "native saved parameters");
    State(row, image);
    for (std::size_t length = 0u; length < bytes.size(); ++length) {
        Image partial; partial.Seed(index);
        Check(!Load(partial, Bytes(bytes.begin(), bytes.begin() + length)), "truncated archive rejected");
    }
}
void Volume(std::istream &row) {
    unsigned index, width, height, depth, argument;
    row >> caseId >> index >> width >> height >> depth >> argument;
    if (!row) throw std::runtime_error("native volume case");
    Image image; image.Seed(index); image.GenVolumeRotate(width, height, depth, argument);
    State(row, image);
    for (std::size_t i = 0u; i < image.PixelBytes().size(); ++i) image.PixelData()[i] ^= static_cast<unsigned char>(i * 7u + 11u);
    char tag; int result; row >> tag >> result;
    if (!row || tag != 'R') throw std::runtime_error("native volume regeneration result");
    Check(image.ReGenerate() == result, "volume regeneration result"); State(row, image);
}
void Rejections() {
    const auto rejected = [](std::initializer_list<u32> words) {
        Bytes data; for (auto word : words) Word(data, word);
        Image image; Check(!Load(image, data), "unsupported lookup parameters rejected");
    };
    rejected({0x80000002u, 1u, 2u, 1u, 8u, 0u, 0u});
    rejected({0x80000002u, 7u, 2u, 0u, 3u, 0u, 0u});
    rejected({0x80000002u, 7u, 2u, 8u, 3u, 1u, 0u, 0u, 0u, 0u, 0u});
    for (u32 kind : {14u, 17u}) {
        rejected({0x80000002u, kind, 1u, 8u, 0u, 0u});
        rejected({0x80000002u, kind, 1u, 1u, 0u, 1u, 0x3f800000u});
        for (u32 exponent : {0xbf800000u, 0x7f800000u, 0x7fc00000u})
            rejected({0x80000002u, kind, 1u, 8u, 0u, 1u, exponent});
    }
    rejected({0x80000002u, 23u, 3u, 1u, 2u, 3u, 0u, 0u});
    for (u32 dimension = 0u; dimension < 3u; ++dimension) {
        Bytes data;
        for (u32 word : {0x80000002u, 23u, 4u}) Word(data, word);
        for (u32 i = 0u; i < 3u; ++i) Word(data, i == dimension ? 0u : 1u);
        for (u32 i = 0u; i < 3u; ++i) Word(data, 0u);
        Image image; Check(!Load(image, data), "degenerate volume rejected");
    }
    rejected({0x80000002u, 23u, 4u, 0xffffffffu, 0xffffffffu, 0xffffffffu, 0u, 0u, 0u});
}
}
int main(int argc, char **argv) {
    try {
        if (argc < 2 || argc > 3) throw std::runtime_error("fixture and optional original pixel bytes required");
        std::ifstream input(argv[1]); if (!input) throw std::runtime_error("fixture unavailable");
        if (argc == 3) { nativePixels.open(argv[2], std::ios::binary); if (!nativePixels) throw std::runtime_error("native pixels unavailable"); }
        unsigned cases = 0u, archives = 0u, volumes = 0u;
        for (std::string line; std::getline(input, line);) {
            if (line.empty() || line[0] == '#') continue;
            std::istringstream row(line); char tag; row >> tag;
            if (tag == 'C') Direct(row);
            else if (tag == 'V') { Volume(row); ++volumes; }
            else if (tag == 'A') { Archive(row); ++archives; }
            else throw std::runtime_error("native case kind");
            std::string extra; Check(!(row >> extra), "complete native record"); ++cases;
        }
        Check(volumes == 0u ? cases == 1280u && archives == 192u :
              cases == 848u && archives == 128u && volumes == 720u, "complete native lookup corpus"); Rejections();
        std::cout << cases << " original lookup cases; " << pixelBytes << " pixel bytes; " << checks
                  << " exact checks; " << failures << " mismatches\n";
        return failures != 0u;
    } catch (const std::exception &error) { std::cerr << error.what() << '\n'; return 1; }
}
