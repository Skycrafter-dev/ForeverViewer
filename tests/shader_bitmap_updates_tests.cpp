#include "engine/rendering/native_shader_bitmap_updates.h"
#include "engine/rendering/native_water_geometry.h"
#include "engine/core/classic_buffer.h"
#include "format/materials/bitmap_render_archive_codec.h"

#include <algorithm>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>

namespace {
unsigned checks = 0, failures = 0, predicates = 0, lists = 0;
void Check(bool value, const char *message) {
    ++checks;
    if (!value && ++failures <= 12u) std::cerr << message << '\n';
}
u32 Word(std::istringstream &row) {
    u32 value;
    if (!(row >> std::hex >> value)) throw std::runtime_error("truncated native bitmap-update row");
    return value;
}
class Bitmap : public CPlugBitmap {
public:
    void Flags(u32 flags) { SetNativeFlags({flags, 0u, 0u}); }
};
void RenderFlags(CPlugBitmapRender &render, u32 flags) {
    CClassicBufferMemory buffer;
    buffer.WriteAll(&flags, sizeof flags);
    buffer.Reset();
    CClassicArchive archive;
    archive.SetArchiveBuffer(&buffer);
    if (!TmnfFormat::BitmapRenderArchiveCodec::ArchiveChunk(archive, render, 0x0908600eu))
        throw std::runtime_error("render flags archive");
}
void Predicate(std::istringstream &row) {
    const auto kind = Word(row), flags = Word(row);
    std::array<u32, 8> expected{};
    for (auto &word : expected) word = Word(row);
    auto render = MakeMwNod<CPlugBitmapRender>();
    RenderFlags(*render, flags);
    auto bitmap = MakeMwNod<Bitmap>();
    bitmap->SetPixelUpdate(CPlugBitmap::PixelUpdate_Render, render.Get());
    for (u32 usage = 0; usage < 256u; ++usage) {
        // Non-decision bits must not narrow either of the full byte fields.
        bitmap->Flags(0xb5f60000u | (kind << 8u) | usage);
        Check(NativeShaderBitmapUpdates::IncludesPrepared(*bitmap) ==
                ((expected[usage / 32u] >> (usage % 32u)) & 1u), "native update eligibility");
        ++predicates;
    }
}
void List(std::istringstream &row) {
    std::array<u32, 6> before{}, after{}, preparations{};
    for (auto &word : before) word = Word(row);
    for (auto &word : after) word = Word(row);
    u32 prepared = Word(row);
    const auto flags = Word(row), count = Word(row);
    auto render = MakeMwNod<CPlugBitmapRender>();
    RenderFlags(*render, flags);
    std::array<CMwNodRef<Bitmap>, 6> bitmaps;
    for (std::size_t i = 0; i < bitmaps.size(); ++i) {
        bitmaps[i] = MakeMwNod<Bitmap>();
        bitmaps[i]->SetPixelUpdate(CPlugBitmap::PixelUpdate_Render, render.Get());
        bitmaps[i]->Flags(before[i]);
    }
    auto shader = MakeMwNod<CPlugShaderApply>();
    const auto bitmap = [&](u32 id) -> CPlugBitmap * {
        if (id > bitmaps.size()) throw std::runtime_error("invalid native bitmap identity");
        return id ? bitmaps[id - 1u].Get() : nullptr;
    };
    for (u32 i = 0; i < count; ++i) shader->AddTextureApply(bitmap(Word(row)), 1u, 0u);
    const auto target = Word(row), replacement = Word(row), strict = Word(row), forced = Word(row);
    const auto expectedCount = Word(row);
    std::vector<CPlugBitmap *> expected;
    for (u32 i = 0; i < expectedCount; ++i) expected.push_back(bitmap(Word(row)));
    for (auto &word : preparations) word = Word(row);
    const auto expectedSelection = Word(row);
    std::array<u32, 6> observedPreparations{};
    const auto result = NativeShaderBitmapUpdates::Collect(*shader, [&](CPlugBitmap &value) {
        const auto found = std::find_if(bitmaps.begin(), bitmaps.end(), [&](const auto &entry) { return entry.Get() == &value; });
        const auto index = static_cast<std::size_t>(found - bitmaps.begin());
        if (index == bitmaps.size()) throw std::runtime_error("unknown bitmap in preparation");
        if ((prepared & (1u << index)) == 0u) {
            ++observedPreparations[index];
            bitmaps[index]->Flags(after[index]);
            prepared |= 1u << index;
        }
    });
    Check(result == expected, "native bitmap-update list order and duplicates");
    Check(observedPreparations == preparations, "native preparation precedes classification");
    const bool contains = NativeShaderBitmapUpdates::ContainsPreparedTarget(*shader, bitmap(target));
    Check(contains == (std::find(expected.begin(), expected.end(), bitmap(target)) != expected.end()),
            "native target identity membership");
    const auto selection = NativeWaterGeometry::SelectShader(forced != 0u, contains, target != 0u, strict != 0u);
    const auto actual = selection == NativeWaterGeometry::ShaderSelection::Original ? 1u :
            selection == NativeWaterGeometry::ShaderSelection::Replacement && replacement ? 2u : 0u;
    Check(actual == expectedSelection, "native feedback shader selection");
    ++lists;
}
void EqualContentIsNotIdentity() {
    auto render = MakeMwNod<CPlugBitmapRender>();
    auto a = MakeMwNod<Bitmap>(), b = MakeMwNod<Bitmap>();
    for (auto *bitmap : {a.Get(), b.Get()}) {
        bitmap->SetPixelUpdate(CPlugBitmap::PixelUpdate_Render, render.Get());
        bitmap->Flags(0x0403u);
    }
    auto shader = MakeMwNod<CPlugShaderApply>();
    shader->AddTextureApply(a.Get(), 1u, 0u);
    Check(NativeShaderBitmapUpdates::ContainsPreparedTarget(*shader, a.Get()), "identical target retained");
    Check(!NativeShaderBitmapUpdates::ContainsPreparedTarget(*shader, b.Get()), "equal flags, payload and source do not imply bitmap identity");
    Check(!NativeShaderBitmapUpdates::ContainsPreparedTarget(*shader, nullptr), "null bitmap never collected");
}
} // namespace

int main(int argc, char **argv) {
    try {
        if (argc != 2) throw std::runtime_error("expected native bitmap-update fixture");
        std::ifstream input(argv[1]);
        if (!input) throw std::runtime_error("missing native bitmap-update fixture");
        for (std::string line; std::getline(input, line);) {
            if (line.empty() || line[0] == '#') continue;
            std::istringstream row(line);
            char tag;
            row >> tag;
            if (tag == 'P') Predicate(row);
            else if (tag == 'L') List(row);
            else throw std::runtime_error("unknown native bitmap-update row");
            std::string extra;
            if (row >> extra) throw std::runtime_error("unconsumed native bitmap-update row");
        }
        EqualContentIsNotIdentity();
        Check(predicates == 131072u && lists == 4096u, "complete native matrix");
        std::cout << checks << " checks, " << predicates << " predicates, " << lists << " lists, " << failures << " failures\n";
        return failures ? 1 : 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
