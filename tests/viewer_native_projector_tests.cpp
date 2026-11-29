#include "app/viewer/native_projector_color.h"
#include "app/viewer/native_texture_reference.h"
#include "app/viewer/native_jpeg_image.h"
#include "native_projector_jpeg_fixtures.h"

#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>

namespace {

void Require(bool condition, const char *message) {
    if (!condition) throw std::runtime_error(message);
}

void HashBytes(std::uint64_t &hash, const std::uint8_t *bytes, std::size_t size) {
    for (std::size_t i = 0; i < size; ++i) hash = (hash ^ bytes[i]) * 1099511628211ull;
}

void TestMipCorpus() {
    constexpr unsigned dimensions[][2] = {{1,1},{1,2},{2,1},{2,2},{2,8},{8,2},{4,16},{32,32},
            {1,3},{3,1},{3,3},{3,4},{4,3},{7,9},{32,11},{63,31},{12,28}};
    std::uint64_t hash = 14695981039346656037ull;
    std::uint32_t state = 0x844dd0u;
    unsigned cases = 0;
    for (const auto &size : dimensions) {
        const auto w = size[0], h = size[1];
        const bool pot = !(w & (w - 1u)) && !(h & (h - 1u));
        for (unsigned c = 1; c <= 4; ++c) for (unsigned u = 0; u < 3; ++u) {
            if (!pot && u == 1) continue;
            for (unsigned v = 0; v < 3; ++v) {
                if (!pot && v == 1) continue;
                std::vector<std::uint8_t> base(w * h * c);
                for (auto &value : base) {
                    state = state * 1664525u + 1013904223u;
                    value = static_cast<std::uint8_t>(state >> 24u);
                }
                const auto mips = foreverviewer::NativeProjectorMipLevels(
                        base, w, h, c, 0x100000u | (u << 25u) | (v << 27u), 0u);
                HashBytes(hash, base.data(), base.size());
                for (const auto &mip : mips) HashBytes(hash, mip.data(), mip.size());
                if (w > 1 || h > 1) Require(!mips.empty() && mips.back().size() == c,
                        "Native CPU mip chain did not end at one pixel");
                ++cases;
            }
        }
    }
    // Original executable 00844dd0, including 00842a60 / 00843600:
    // 432 deterministic cases, 278860 complete-chain bytes, exact at O0/O2.
    Require(cases == 432 && hash == 0x41de8ddde4b76d05ull, "Native CPU mip corpus mismatch");
    const std::vector<std::uint8_t> base(4u * 4u * 4u, 255u);
    for (auto flag : {0x20000000u, 3u << 25u, 3u << 27u, 10u, 20u, 27u, 28u})
        Require(foreverviewer::NativeProjectorMipLevels(base, 4, 4, 4, flag, 0).empty(),
                "Unproved CPU mip option was silently approximated");
    Require(foreverviewer::NativeProjectorMipLevels(base, 4, 4, 4, 0, 0x80000).empty(),
            "Unproved image border forcing was accepted");
    Require(foreverviewer::NativeProjectorMipLevels(base, 0, 4, 4, 0, 0).empty() &&
            foreverviewer::NativeProjectorMipLevels(base, 4, 4, 3, 0, 0).empty(),
            "Invalid CPU mip dimensions or byte count accepted");
    Require(foreverviewer::NativeProjectorMipLevels(std::vector<std::uint8_t>(36),
            3, 3, 4, 1u << 25u, 0).empty(), "Unproved NPOT mirror addressing accepted");
}

void TestColorCorpus() {
    const float scales[] = {0, 1, 0.25f, -0.25f, 3.3f, 0.000003f, 255.5f, -128.1f};
    std::uint64_t hash = 14695981039346656037ull;
    for (unsigned seed = 0; seed < 256; ++seed) for (float intensity : scales) {
        for (float diffuse : scales) for (unsigned mode = 0; mode < 4; ++mode) {
            std::array<std::uint32_t, 36> light{};
            for (unsigned i = 0; i < light.size(); ++i) light[i] = 0x3f000000u + i;
            light[0] = 0; light[1] = mode == 1 ? 4 : 3;
            std::memcpy(light.data() + 9, &intensity, 4);
            std::memcpy(light.data() + 10, &diffuse, 4);
            if (mode == 0) {
                const auto color = foreverviewer::NativeProjectorColorFromRgb(
                        {{static_cast<std::uint8_t>(seed), static_cast<std::uint8_t>(seed * 53u + 61u),
                          static_cast<std::uint8_t>(seed * 83u + 13u)}}, intensity, diffuse);
                std::memcpy(light.data() + 6, color.base.data(), 12);
                std::memcpy(light.data() + 11, color.diffuse.data(), 12);
            }
            for (auto word : light) for (unsigned byte = 0; byte < 4; ++byte) {
                const auto value = static_cast<std::uint8_t>(word >> (byte * 8u));
                HashBytes(hash, &value, 1);
            }
        }
    }
    // All 36 light words after the unmodified ComputeColorFromBitmapProjector
    // and SetBaseRGB: 65536 cases, including native no-op guards.
    Require(hash == 0x14fd9cdd93430fe2ull, "Native projector color or unaffected light state mismatch");
}

template<std::size_t N>
void TestJpeg(const std::array<std::uint8_t, N> &bytes, std::uint64_t expected) {
    const auto decoded = foreverviewer::DecodeNativeJpeg(bytes.data(), bytes.size());
    Require(decoded && decoded->width == 17 && decoded->height == 19, "Native JPEG dimensions mismatch");
    std::uint64_t hash = 14695981039346656037ull;
    HashBytes(hash, decoded->pixels.data(), decoded->pixels.size());
    Require(hash == expected, "Native D3DX JPEG pixels or vertical orientation mismatch");
}

void TestJpegs() {
    using namespace projector_jpeg_fixtures;
    TestJpeg(Image12, Hash12); TestJpeg(Image13, Hash13);
    TestJpeg(Image14, Hash14); TestJpeg(Image15, Hash15);
    TestJpeg(Image16, Hash16); TestJpeg(Image17, Hash17);
    Require(!foreverviewer::DecodeNativeJpeg(nullptr, 0), "Empty JPEG accepted");
    const std::uint8_t invalid[] = {0xff, 0xd8, 0xff, 0x00, 0, 0, 0, 0};
    Require(!foreverviewer::DecodeNativeJpeg(invalid, sizeof invalid), "Invalid JPEG accepted");
    for (std::size_t length = 0; length < 32; ++length)
        Require(!foreverviewer::DecodeNativeJpeg(Image17.data(), length), "Missing JPEG header accepted");
}

} // namespace

int main(int argc, char **argv) {
    try {
        Require(argc == 2, "Expected renderer source");
        TestMipCorpus(); TestColorCorpus(); TestJpegs();
        std::ifstream input(argv[1]);
        Require(static_cast<bool>(input), "Cannot read renderer source");
        const std::string source{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
        Require(source.find("frame && video->HasNativeOpaqueBinkFrame() &&") != std::string::npos,
                "CPU projector silently accepts unproved video color conversion");
        std::cout << "Native CPU projector mips, color state and D3DX JPEG fixtures exact\n";
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n'; return 1;
    }
}
