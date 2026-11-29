#include "app/viewer/native_bink_color.h"

#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>

namespace {

void Require(bool condition, const char *message) {
    if (!condition) throw std::runtime_error(message);
}

void TestNativeCorpus() {
    std::uint64_t hash = 14695981039346656037ull;
    for (unsigned cr = 0; cr < 256; ++cr) {
        for (unsigned cb = 0; cb < 256; ++cb) {
            for (unsigned y = 0; y < 256; ++y) {
                for (const auto value : foreverviewer::NativeBinkRgb(y, cr, cb)) {
                    hash = (hash ^ value) * 1099511628211ull;
                }
            }
        }
    }
    // Original binkw32.dll SHA256 088cd328b6fad2514500714c777fa7dc8e30a9f61ea7dc96549a7835459c4ef6,
    // RVA 8000, after the game's RGB24 initialization: all 256^3 inputs.
    Require(hash == 0x51a53791994b931bull,
            "Bink RGB differs from the original exhaustive conversion corpus");
}

void TestNative565Corpus() {
    std::array<std::uint64_t, 4> hashes;
    hashes.fill(14695981039346656037ull);
    for (unsigned cr = 0; cr < 256; ++cr) {
        for (unsigned cb = 0; cb < 256; ++cb) {
            for (unsigned y = 0; y < 256; ++y) {
                for (unsigned phase = 0; phase < 4; ++phase) {
                    const auto word = foreverviewer::NativeBinkRgb565(y, cr, cb, phase / 2u, phase % 2u);
                    hashes[phase] = (hashes[phase] ^ (word & 255u)) * 1099511628211ull;
                    hashes[phase] = (hashes[phase] ^ (word >> 8u)) * 1099511628211ull;
                }
            }
        }
    }
    // Same original DLL as above, unchanged RVA 6000; initializer 1b10
    // and the row-driver's two bias-vector phases, 4 * 256^3 input tuples.
    const std::array<std::uint64_t, 4> native{{0xcd94d2aa6757381bull, 0xa8d27bee1146ca21ull,
                                            0x193f4a4301d83690ull, 0xe6af7ab3dff6505eull}};
    Require(hashes == native, "Bink RGB565 or dither phase differs from original exhaustive corpus");
}

void TestPlanes() {
    // Odd dimensions, distinct adjacent chroma cells, padding and bottom-up
    // destinations ensure that conversion does not silently interpolate UV.
    constexpr unsigned Width = 9, Height = 7, YStride = 13, CStride = 8, RStride = 41;
    std::array<std::uint8_t, YStride * Height> y{};
    std::array<std::uint8_t, CStride * ((Height + 1) / 2)> cr{}, cb{};
    for (unsigned i = 0; i < y.size(); ++i) y[i] = (i * 23u) & 255u;
    for (unsigned i = 0; i < cr.size(); ++i) {
        cr[i] = (i * 71u) & 255u;
        cb[i] = (i * 149u) & 255u;
    }
    std::array<std::uint8_t, RStride * Height> output, flipped;
    std::array<std::uint16_t, YStride * Height> rgb565, flipped565;
    rgb565.fill(0xa5a5); flipped565.fill(0xa5a5);
    output.fill(0xa5); flipped.fill(0xa5);
    foreverviewer::NativeBinkYuv420ToRgba(y.data(), YStride, cb.data(), CStride,
            cr.data(), CStride, Width, Height, output.data(), RStride);
    foreverviewer::NativeBinkYuv420ToRgba(y.data(), YStride, cb.data(), CStride,
            cr.data(), CStride, Width, Height,
            flipped.data() + (Height - 1u) * RStride, -static_cast<std::ptrdiff_t>(RStride));
    foreverviewer::NativeBinkYuv420ToRgb565(y.data(), YStride, cb.data(), CStride,
            cr.data(), CStride, Width, Height, rgb565.data(), YStride);
    foreverviewer::NativeBinkYuv420ToRgb565(y.data(), YStride, cb.data(), CStride,
            cr.data(), CStride, Width, Height,
            flipped565.data() + (Height - 1u) * YStride, -static_cast<std::ptrdiff_t>(YStride));
    for (unsigned row = 0; row < Height; ++row) {
        for (unsigned x = 0; x < YStride; ++x) {
            Require(rgb565[row * YStride + x] == flipped565[(Height - row - 1u) * YStride + x],
                    "RGB565 destination flip changed source-coordinate dithering");
            Require(rgb565[row * YStride + x] == (x >= Width ? 0xa5a5u :
                    foreverviewer::NativeBinkRgb565(y[row * YStride + x],
                            cr[(row / 2u) * CStride + x / 2u], cb[(row / 2u) * CStride + x / 2u], x, row)),
                    "RGB565 chroma addressing or output padding changed");
        }
        for (unsigned x = 0; x < RStride; ++x) {
            Require(output[row * RStride + x] == flipped[(Height - row - 1u) * RStride + x],
                    "Bink output pitch changes conversion");
            if (x >= Width * 4u) Require(output[row * RStride + x] == 0xa5,
                    "Bink conversion overwrote row padding");
        }
        for (unsigned x = 0; x < Width; ++x) {
            const auto rgb = foreverviewer::NativeBinkRgb(y[row * YStride + x],
                    cr[(row / 2u) * CStride + x / 2u], cb[(row / 2u) * CStride + x / 2u]);
            for (unsigned c = 0; c < 3; ++c) Require(output[row * RStride + 4u * x + c] == rgb[c],
                    "Bink chroma addressing differs from native 4:2:0");
            Require(output[row * RStride + 4u * x + 3u] == 255,
                    "Opaque Bink frame has non-opaque alpha");
        }
    }
}

void TestProduction(const char *path) {
    std::ifstream input(path);
    Require(static_cast<bool>(input), "Cannot read renderer source");
    const std::string source{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
    Require(source.find("codec_->codec_id == AV_CODEC_ID_BINKVIDEO &&") != std::string::npos &&
            source.find("frame_->format == AV_PIX_FMT_YUV420P &&") != std::string::npos &&
            source.find("NativeBinkYuv420ToRgba(\n") != std::string::npos,
            "Production Bink decoder lost native conversion or format guard");
    Require(source.find("NativeBinkYuv420ToRgb565(\n") != std::string::npos &&
            source.find("-static_cast<std::ptrdiff_t>(width_)") != std::string::npos &&
            source.find("if (Frame(requestedFrame, error) == nullptr || !HasNativeOpaqueBinkFrame())") != std::string::npos,
            "Production GPU conversion lost negative pitch or opaque-format guard");
}

} // namespace

int main(int argc, char **argv) {
    try {
        Require(argc == 2, "Expected renderer source");
        TestNativeCorpus(); TestNative565Corpus(); TestPlanes(); TestProduction(argv[1]);
        std::cout << "Native Bink: 16777216 RGB24 + 67108864 RGB565 tuples exact; padded odd-size planes and signed strides verified\n";
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
