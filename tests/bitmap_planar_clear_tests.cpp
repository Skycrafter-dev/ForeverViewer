#include "engine/rendering/plug_bitmap.h"
#include "engine/rendering/plug_bitmap_render.h"
#include "engine/core/classic_buffer.h"
#include "format/materials/bitmap_render_archive_codec.h"

#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>

namespace {
std::size_t checks = 0, failures = 0, captures = 0, colors = 0;
u32 serial = 0;
float Float(u32 bits) { float value; std::memcpy(&value, &bits, 4); return value; }
u32 Bits(float value) { u32 bits; std::memcpy(&bits, &value, 4); return bits; }
void Check(bool condition, const char *name) {
    ++checks;
    if (!condition && ++failures <= 16) std::cerr << serial << ": " << name << '\n';
}
struct Archive : CClassicArchive {
    CMwNod *bitmap = nullptr;
    void DoNodPtr(CMwNod *&node) override {
        unsigned long id = 0;
        DoNatural(&id, 1, 0);
        if (id != 0u && id != 0xffffffffu) { Fail(); return; }
        node = id == 0u ? bitmap : nullptr;
    }
};
void Chunk(CPlugBitmapRender &render, u32 chunk, const std::vector<u32> &words,
           CMwNod *bitmap = nullptr) {
    CClassicBufferMemory buffer;
    for (const auto word : words) {
        const unsigned char bytes[]{static_cast<unsigned char>(word),
            static_cast<unsigned char>(word >> 8), static_cast<unsigned char>(word >> 16),
            static_cast<unsigned char>(word >> 24)};
        buffer.WriteAll(bytes, 4);
    }
    buffer.Reset(); Archive archive; archive.bitmap = bitmap;
    archive.SetMemoryArchive(true); archive.SetArchiveBuffer(&buffer);
    if (!TmnfFormat::BitmapRenderArchiveCodec::ArchiveChunk(archive, render, chunk) || !archive.Good())
        throw std::runtime_error("clear state archive setup failed");
}
void Capture(std::istringstream &row) {
    std::array<u32, 18> input{};
    std::array<u32, 16> expected{};
    for (auto &word : input) row >> std::hex >> word;
    for (auto &word : expected) row >> std::hex >> word;
    u32 clips, shaders; row >> std::dec >> clips >> shaders;
    CPlugBitmapRenderWater render;
    Chunk(render, 0x0908600bu, {input[17], input[0], 0xffffffffu, 0x3e800000u, input[15]});
    Chunk(render, 0x0908600au, {input[13]});
    if (input[16] != 0u) {
        auto *bitmap = new CPlugBitmap;
        auto *image = new CPlugFileGen;
        image->GenPixels(8, 4, 4, input[16] == 2u ? 1u : 0u, 1);
        for (std::size_t i = 0; i < image->PixelBytes().size(); ++i)
            image->PixelData()[i] = static_cast<unsigned char>(i * 37u + 11u);
        bitmap->SetImage(image);
        render.BitmapClearSet(bitmap, {0.25f, Float(input[15])});
        Check(render.ClearColor() == input[17], "initial bitmap sample");
    }
    NativePlanarClear::Context context;
    context.fog = {{Float(input[5]), Float(input[6]), Float(input[7])},
        Float(input[8]), Float(input[9]), input[4]};
    context.cameraHeight = Float(input[11]); context.waterHeight = Float(input[12]);
    context.imageSampleU = Float(input[14]); context.renderQuality = input[2] >> 16;
    context.stencilBits = input[3];
    // Native camera dispatch starts with reflection=true; an already
    // initialized refraction changes it to false before entering clear setup.
    const bool reflection = (input[1] & 1u) == 0u || (input[1] & 2u) != 0u;
    const auto state = render.PreparePlanarClear(context, reflection);
    Check(state.clearMask == expected[0], "clear mask");
    Check(state.clearColor == expected[1], "clear color");
    Check(expected[2] == 0x3f800000u && expected[3] == 0u, "native depth and stencil");
    Check(render.NativeFlags()[0] == expected[4], "persistent render flags");
    Check(render.ClearColor() == expected[5], "persistent sampled color");
    Check(Bits(render.ClearUV().x) == expected[6], "sample U");
    Check(Bits(render.ClearUV().y) == expected[7], "sample V");
    for (u32 i = 0; i < 3; ++i) Check(Bits(state.fog.color[i]) == expected[8 + i], "temporary fog RGB");
    Check(Bits(state.fog.start) == expected[11], "temporary fog start");
    Check(Bits(state.fog.end) == expected[12], "temporary fog end");
    Check(expected[13] == input[10], "untouched native fog word");
    Check(state.fog.flags == expected[14], "temporary fog flags");
    Check(expected[15] == (input[1] | 1u), "native initialization branch");
    Check(clips == shaders && clips == (((input[1] & 5u) == 5u) ? 1u : 0u), "native clip path exercised");
    ++captures;
}
} // namespace

int main(int argc, char **argv) {
    if (argc != 2) return 2;
    std::ifstream fixture(argv[1]); if (!fixture) return 2;
    std::string line;
    while (std::getline(fixture, line)) {
        if (line.empty() || line[0] == '#') continue;
        std::istringstream row(line); char tag; row >> tag >> serial;
        if (tag == 'C') Capture(row);
        else if (tag == 'P') {
            std::array<u32, 5> words{}; for (auto &word : words) row >> std::hex >> word;
            Check(NativePlanarClear::PackColor({Float(words[0]), Float(words[1]), Float(words[2])}, Float(words[3])) == words[4], "native BGRA pack");
            ++colors;
        } else return 2;
        std::string extra;
        if (!row || (row >> extra)) { std::cerr << "invalid fixture row " << serial << '\n'; return 2; }
    }
    Check(captures == 12288 && colors == 8192, "fixture coverage");
    std::cout << checks << " checks, " << failures << " failures; " << captures << " captures, " << colors << " colors\n";
    return failures ? 1 : 0;
}
