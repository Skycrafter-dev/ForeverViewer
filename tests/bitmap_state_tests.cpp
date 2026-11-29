#include "engine/rendering/plug_bitmap.h"
#include "engine/rendering/plug_shader.h"

#include <cstring>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>

namespace {
std::size_t checks = 0, failures = 0, cases = 0;
std::map<std::string, std::size_t> failedFields;
unsigned caseId = 0;
const std::array<u32, 3> seeds[]{
    {0x15d00000u, 0x1e440003u, 0x02000a00u}, {0u, 0u, 0u},
    {0xffff00ffu, 0xffffffffu, 0xffffffffu}, {0x6be90009u, 0xa59a52a5u, 0x95a5635au}
};
void Check(bool pass, const char *name) {
    ++checks;
    if (!pass) {
        ++failedFields[name];
        if (++failures <= 20u) std::cerr << "case " << caseId << ": " << name << '\n';
    }
}
struct Bitmap : CPlugBitmap {
#ifndef BITMAP_LEGACY_API
    void Seed(unsigned seed) { SetNativeFlags(seeds[seed]); }
    void SeedRegeneration(unsigned seed) {
        auto flags = seeds[seed]; flags[0] &= ~0x100000u; flags[1] &= ~8u;
        SetNativeFlags(flags);
    }
#endif
    using CPlugBitmap::ForceImageBorders;
    using CPlugBitmap::UpdateFromImage;
};
template<class Base> struct Image : Base {
    void Layout(const PlugImageLayout &layout) { this->SetNativeLayout(layout); }
};
void Attach(Bitmap &bitmap, unsigned generated, const PlugImageLayout &layout, unsigned resident) {
    CPlugFileImg *image;
    if (generated) { auto *g = new Image<CPlugFileGen>; g->Layout(layout); image = g; }
    else { auto *g = new Image<CPlugFileImg>; g->Layout(layout); image = g; }
    if (resident) {
        image->AllocatePixels();
        for (std::size_t i = 0; i < image->PixelBytes().size(); ++i)
            image->PixelData()[i] = static_cast<unsigned char>(i * 13u + 19u);
    }
    bitmap.SetImage(image);
}
void PixelState(std::istringstream &row, const CPlugBitmap &b) {
    unsigned resident, size; std::string pixels;
    row >> resident >> size >> pixels;
    Check(b.Image()->IsInSystemMemory() == static_cast<int>(resident), "pixel residency");
    Check(b.Image()->PixelDataByteSize() == size, "cached image size");
    if (pixels == "-") Check(b.Image()->PixelBytes().empty(), "empty pixels");
    else {
        Check(b.Image()->PixelBytes().size() * 2u == pixels.size(), "pixel extent");
        for (std::size_t i = 0; i < b.Image()->PixelBytes().size() && i * 2u < pixels.size(); ++i)
            Check(b.Image()->PixelData()[i] == std::stoul(pixels.substr(i * 2u, 2u), nullptr, 16), "pixel byte");
    }
}
void Public(std::istringstream &row) {
    unsigned format, components, op; u32 a, f0, f1, f2, border, samplerFlags;
    row >> format >> components >> op >> std::hex >> a >> std::dec;
    const auto savedSupport = CPlugFileImg::s_NonPowOfTwoSupport;
    CPlugFileImg::s_NonPowOfTwoSupport = CPlugFileImg::ENonPowOfTwo_Conditional;
    auto b = MakeMwNod<Bitmap>();
    Attach(*b, 1, {4, 4, 1, 0x8001u | (format << 5u) | (components << 2u)}, 1);
    switch (op) {
    case 0: b->SetPixelUpdate(static_cast<CPlugBitmap::EPixelUpdate>(a), nullptr); break;
    case 1:
        b->SetWantedColorDepth(static_cast<CPlugBitmap::EColorDepth>(a)); b->SetDirty(0);
        b->SetWantedColorDepth(static_cast<CPlugBitmap::EColorDepth>(a)); break;
    case 2:
        b->SetDefaultTexAddress(EGxTexAddress_Wrap, EGxTexAddress_Wrap, EGxTexAddress_Wrap);
        b->SetIsNonPow2Conditional(static_cast<int>(a)); break;
    case 3: b->SetBorderAlpha(static_cast<int>(a), 0.5f); b->ForceImageBorders(); break;
    case 4: b->SetDefaultTexAddress(static_cast<EGxTexAddress>(a), static_cast<EGxTexAddress>(a + 1u), static_cast<EGxTexAddress>(a + 2u)); break;
    case 5: b->SetDefaultTexFilter(a); break;
    case 6: b->SetDefaultVideoTimer(static_cast<EPlugVideoTimer>(a)); break;
    default: throw std::runtime_error("Unknown public bitmap operation");
    }
    CPlugBitmapSampler sampler; sampler.SetBitmap(b.Get()); sampler.ApplyBitmapDefaults();
    row >> std::hex >> f0 >> f1 >> f2 >> border >> samplerFlags >> std::dec;
    Check(b->Usage() == (f0 & 0xffu), "public usage");
    Check(b->PixelUpdateKind() == ((f0 >> 8u) & 0xffu), "public pixel-update kind");
    Check(b->IsDirty() == ((f0 & 0x40000u) != 0u), "public dirty state");
    Check(b->DefaultVideoTimer() == ((f2 >> 25u) & 7u), "public video timer");
    Check(sampler.SamplerFlags() == samplerFlags, "public sampler defaults");
    PixelState(row, *b);
    CPlugFileImg::s_NonPowOfTwoSupport = savedSupport;
}
#ifndef BITMAP_LEGACY_API
void State(std::istringstream &row, const CPlugBitmap &bitmap) {
    std::array<u32, 3> expected;
    u32 border;
    row >> std::hex >> expected[0] >> expected[1] >> expected[2] >> border >> std::dec;
    if (!row) throw std::runtime_error("Bad native bitmap state");
    const auto actual = bitmap.NativeFlags();
    Check(actual[0] == expected[0], "flags4c");
    Check(actual[1] == expected[1], "flags50");
    Check(actual[2] == expected[2], "flags54");
    Check(bitmap.BorderColor().value == border, "border color");
    Check(bitmap.Usage() == (expected[0] & 0xffu), "usage byte");
    Check(bitmap.PixelUpdateKind() == ((expected[0] >> 8u) & 0xffu), "pixel-update byte");
    Check(bitmap.IsDirty() == ((expected[0] & 0x40000u) != 0u), "dirty flag");
    Check(bitmap.DefaultVideoTimer() == ((expected[2] >> 25u) & 7u), "video timer");
    Check(bitmap.DefaultTexCoord().useScale == ((expected[2] & 0x4000u) != 0u), "texcoord scaling");
    Check(bitmap.DefaultTexCoord().forceGenerate == ((expected[2] & 0x8000u) != 0u), "texcoord generation");
    Check(bitmap.DefaultTexCoord().generatedUv == ((expected[2] >> 16u) & 0xffu), "generated UV");
}
unsigned Invoke(Bitmap &b, unsigned op, u32 a, u32 c, u32 d) {
    switch (op) {
    case 0: b.SetDirty(static_cast<int>(a)); break;
    case 1: b.SetMipMapping(static_cast<int>(a)); break;
    case 2: b.SetDefaultTexFilter(a); break;
    case 3: b.SetWantedColorDepth(static_cast<CPlugBitmap::EColorDepth>(a)); break;
    case 4: b.SetRenderTexelsMustPersist(static_cast<int>(a)); break;
    case 5: b.SetIsNonPow2Conditional(static_cast<int>(a)); break;
    case 6: b.SetRenderRequireBlending(static_cast<int>(a)); break;
    case 7: b.SetRenderMultiSampleCount(a); break;
    case 8: b.SetRenderCanUseDetachedKeeper(static_cast<int>(a)); break;
    case 9: b.SetDefaultVideoTimer(static_cast<EPlugVideoTimer>(a)); break;
    case 10: b.SetDefaultTexAddress(static_cast<EGxTexAddress>(a), static_cast<EGxTexAddress>(c), static_cast<EGxTexAddress>(d)); break;
    case 11: { float alpha; std::memcpy(&alpha, &c, sizeof alpha); b.SetBorderAlpha(static_cast<int>(a), alpha); break; }
    case 12: return b.SetUsage(static_cast<CPlugBitmap::EUsage>(a));
    case 14: b.SetPixelUpdate(static_cast<CPlugBitmap::EPixelUpdate>(a), nullptr); break;
    default: throw std::runtime_error("Unknown property");
    }
    return 0;
}
void Result(std::istringstream &row, unsigned actual) {
    unsigned expected; row >> expected;
    Check(actual == expected, "setter result");
}
void Property(std::istringstream &row) {
    unsigned seed, op; u32 a, c, d;
    row >> seed >> op >> std::hex >> a >> c >> d >> std::dec;
    Bitmap b; Attach(b, 1, {4, 4, 1, 0x800du}, 0); b.Seed(seed);
    for (unsigned i = 0; i < 2u; ++i) { Result(row, Invoke(b, op, a, c, d)); State(row, b); }
}
void Update(std::istringstream &row) {
    unsigned seed, generated, resident; u32 support; PlugImageLayout layout;
    row >> seed >> generated >> layout.width >> layout.height >> layout.depth >> std::hex >> layout.flags
        >> support >> std::dec >> resident;
    const auto savedSupport = CPlugFileImg::s_NonPowOfTwoSupport;
    CPlugFileImg::s_NonPowOfTwoSupport = static_cast<CPlugFileImg::ENonPowOfTwo>(support);
    Bitmap b; Attach(b, generated, layout, resident); b.Seed(seed); b.UpdateFromImage(); State(row, b);
    CPlugFileImg::s_NonPowOfTwoSupport = savedSupport;
}
void Usage(std::istringstream &row) {
    unsigned seed, generated, format, components; u32 usage;
    row >> seed >> generated >> format >> components >> std::hex >> usage >> std::dec;
    Bitmap b; Attach(b, generated, {4, 4, 1, 0x8001u | (format << 5u) | (components << 2u)}, 0); b.Seed(seed);
    for (unsigned i = 0; i < 2u; ++i) { Result(row, Invoke(b, 12, usage, 0, 0)); State(row, b); }
}
void Pixels(std::istringstream &row) {
    unsigned seed, format, components, op;
    row >> seed >> format >> components >> op;
    Bitmap b; Attach(b, 1, {5, 4, 1, 0x8001u | (format << 5u) | (components << 2u)}, 1); b.Seed(seed);
    if (op) b.DeletePixels(); else b.ForceImageBorders();
    State(row, b); PixelState(row, b);
}
void Regenerate(std::istringstream &row) {
    unsigned seed, format, components, dirty;
    row >> seed >> format >> components >> dirty;
    Bitmap b; Attach(b, 1, {5, 4, 1, 0x8001u | (format << 5u) | (components << 2u)}, 1);
    b.SeedRegeneration(seed); b.SetDirty(dirty);
    Result(row, b.ReGenerate()); State(row, b); PixelState(row, b);
}
#endif
}

int main(int argc, char **argv) {
    try {
        if (argc != 2) throw std::runtime_error("Expected native bitmap fixture");
        std::ifstream input(argv[1]); if (!input) throw std::runtime_error("Cannot open fixture");
        for (std::string line; std::getline(input, line);) {
            if (line.empty() || line[0] == '#') continue;
            std::istringstream row(line); char tag; row >> tag >> caseId;
#ifdef BITMAP_LEGACY_API
            if (tag != 'N') continue;
#endif
            switch (tag) {
            case 'N':
                try { Public(row); }
                catch (const std::exception &) {
                    Check(false, "public API threw although native completed");
                    row.str(""); row.clear();
                }
                break;
#ifndef BITMAP_LEGACY_API
            case 'C': { Bitmap b; State(row, b); break; }
            case 'P': Property(row); break;
            case 'U': Update(row); break;
            case 'S': Usage(row); break;
            case 'B': Pixels(row); break;
            case 'R': Regenerate(row); break;
#endif
            default: throw std::runtime_error("Unknown bitmap fixture record");
            }
            std::string trailing;
            if (!row || row >> trailing) throw std::runtime_error("Malformed bitmap fixture record");
            ++cases;
        }
#ifdef BITMAP_LEGACY_API
        Check(cases > 1700u, "public fixture coverage");
#else
        Check(cases > 25000u, "fixture coverage");
#endif
        for (const auto &[name, count] : failedFields) std::cerr << name << ": " << count << '\n';
        std::cout << cases << " native bitmap cases, " << checks << " checks, " << failures << " mismatches\n";
        return failures == 0u ? 0 : 1;
    } catch (const std::exception &error) { std::cerr << "case " << caseId << ": " << error.what() << '\n'; return 1; }
}
