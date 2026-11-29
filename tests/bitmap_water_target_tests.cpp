#include "engine/rendering/plug_bitmap.h"
#include "engine/core/classic_buffer.h"
#include "format/archive/archive_class_ids.h"
#include "format/materials/bitmap_render_archive_codec.h"

#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>

namespace {
std::size_t cases = 0, checks = 0, failures = 0;
void Check(bool value, const char *field) {
    ++checks;
    if (!value && ++failures <= 12) std::cerr << cases << ": " << field << '\n';
}
struct Bitmap : CPlugBitmap { using CPlugBitmap::SetNativeFlags; };
struct Image : CPlugFileGen { using CPlugFileGen::SetNativeLayout; };
struct Archive : CClassicArchive {
    void DoNodPtr(CMwNod *&node) override {
        unsigned long id = 0;
        DoNatural(&id, 1, 0);
        if (id != 0xffffffffu) Fail();
        node = nullptr;
    }
};
void Chunk(CPlugBitmapRender &render, u32 chunk, const std::vector<u32> &words) {
    CClassicBufferMemory buffer;
    for (const auto word : words) {
        const unsigned char bytes[]{static_cast<unsigned char>(word), static_cast<unsigned char>(word >> 8),
            static_cast<unsigned char>(word >> 16), static_cast<unsigned char>(word >> 24)};
        buffer.WriteAll(bytes, 4);
    }
    buffer.Reset(); Archive archive;
    archive.SetMemoryArchive(true); archive.SetArchiveBuffer(&buffer);
    if (!TmnfFormat::BitmapRenderArchiveCodec::ArchiveChunk(archive, render, chunk) ||
            !archive.Good() || buffer.GetCurOffset() != buffer.GetActualSize())
        throw std::runtime_error("target seed archive failed");
}
void Target(const std::array<u32, 13> &row) {
    const auto switches = row[0];
    auto bitmap = MakeMwNod<Bitmap>();
    auto image = MakeMwNod<Image>();
    image->GenRender(64u, 32u, 4u);
    auto layout = image->NativeLayout();
    layout.flags = (layout.flags & ~3u) | ((switches & 32u) ? 2u : 1u);
    image->SetNativeLayout(layout);
    if ((switches & 4u) == 0u) bitmap->SetImage(image.Get());
    auto *render = (switches & 2u) != 0u ? static_cast<CPlugBitmapRender *>(new CPlugBitmapRenderCamera)
            : static_cast<CPlugBitmapRender *>(new CPlugBitmapRenderWater);
    Chunk(*render, 0x0908600bu, {0u, row[1] << 14u, 0xffffffffu, 0u, 0u});
    if (auto *water = dynamic_cast<CPlugBitmapRenderWater *>(render)) {
        std::vector<u32> words(23u);
        words[19] = 3u | ((switches & 16u) ? 0x800u : 0u);
        Chunk(*water, TMNF_CLASS_CPlugBitmapRenderWater + 5u, words);
    }
    bitmap->SetPixelUpdate(CPlugBitmap::PixelUpdate_Render, render);
    bitmap->SetNativeFlags({0x01300403u ^ ((switches & 1u) ? 0x100u : 0u),
        0x0c008a23u, 0x02000501u | (row[4] << 4u)});
#ifndef WATER_TARGET_BEFORE
    bitmap->PrepareWaterRenderTarget(row[2], row[3], (switches & 8u) == 0u);
#endif
    const auto flags = bitmap->NativeFlags();
    const std::array<u32, 8> actual{flags[0], flags[1], flags[2], static_cast<u32>(image->Width()),
        static_cast<u32>(image->Height()), image->NativeLayout().flags, image->GeneratorKind().value(),
        static_cast<u32>(image->IntegerParameters().size())};
    for (std::size_t i = 0; i < actual.size(); ++i) Check(actual[i] == row[5u + i], "native target state word");
    Check(bitmap->Image() == ((switches & 4u) ? nullptr : image.Get()), "retained image identity");
    Check(bitmap->RenderPayload() == render, "retained provider identity");
}
void Mips(const std::array<u32, 7> &row) {
    Bitmap bitmap;
    bitmap.SetNativeFlags({row[0], row[1], row[2]});
    bitmap.SetMipLevelSkipFromQuality(static_cast<int>(static_cast<std::int32_t>(row[3])));
    const auto flags = bitmap.NativeFlags();
    for (std::size_t i = 0; i < flags.size(); ++i) Check(flags[i] == row[4u + i], "native quality-mip setter word");
}
} // namespace

int main(int argc, char **argv) {
    try {
        if (argc != 2) throw std::runtime_error("expected original fixture path");
        std::ifstream input(argv[1]);
        if (!input) throw std::runtime_error("fixture missing");
        std::string line;
        while (std::getline(input, line)) {
            if (line.empty() || line[0] == '#') continue;
            std::istringstream row(line); char kind = 0; row >> kind >> std::hex; ++cases;
            if (kind == 'T') {
                std::array<u32, 13> values{};
                for (auto &value : values) row >> value;
                if (!row) throw std::runtime_error("invalid target fixture");
                Target(values);
            } else if (kind == 'M') {
                std::array<u32, 7> values{};
                for (auto &value : values) row >> value;
                if (!row) throw std::runtime_error("invalid setter fixture");
                Mips(values);
            } else throw std::runtime_error("unknown fixture kind");
            std::string trailing;
            if (row >> trailing) throw std::runtime_error("trailing fixture field");
        }
        if (cases == 0) throw std::runtime_error("empty fixtures");
        std::cout << cases << " original cases, " << checks << " checks, " << failures << " failures\n";
        return failures != 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n'; return 1;
    }
}
