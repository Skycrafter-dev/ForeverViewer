#include "engine/resources/plug_file_img.h"
#include "engine/resources/system_engine.h"
#include "engine/resources/system_fid_file.h"
#include "engine/resources/system_fids.h"
#include "engine/resources/system_manager_file.h"
#include "engine/rendering/plug_bitmap.h"

#include <algorithm>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <stdexcept>

namespace {
using Bytes = std::vector<unsigned char>;
std::size_t checks = 0u, failures = 0u, cases = 0u, states = 0u, caches = 0u;
u32 caseId = 0u;
std::map<std::string, Bytes> blobs;

void Check(bool value, const char *name) {
    ++checks;
    if (!value && ++failures <= 20u) std::cerr << "case " << caseId << ": " << name << '\n';
}
void Require(bool value, const char *name) { if (!value) throw std::runtime_error(name); }
u32 Word(std::istringstream &row) {
    u32 value = 0u;
    Require(bool(row >> std::hex >> value), "Truncated native state");
    return value;
}
void Equal(std::istringstream &row, std::uint64_t value, const char *name) {
    const auto expected = Word(row);
    if (value != expected && failures < 20u) std::cerr << std::hex << value << " != " << expected << std::dec << ' ';
    Check(value == expected, name);
}
Bytes Decode(const std::string &token) {
    if (token == "-") return {};
    Require(token.size() % 2u == 0u, "Invalid native byte extent");
    Bytes result(token.size() / 2u);
    for (std::size_t i = 0u; i < result.size(); ++i)
        result[i] = static_cast<unsigned char>(std::stoul(token.substr(i * 2u, 2u), nullptr, 16));
    return result;
}
const Bytes &Blob(std::istringstream &row) {
    std::string token; Require(bool(row >> token), "Missing native blob");
    return blobs.at(token);
}
u32 References(CMwNod &node) {
    const auto count = node.MwForceRef(0u); node.MwForceRef(count); return count;
}

struct Loader final : CSystemFid::CLoader {
    mutable CClassicBufferMemory bytes;
    mutable u32 opens = 0u, closes = 0u;
    bool fail = false;
    CClassicBuffer *OpenBuffer(const CSystemFid *, CClassicBuffer::EMode mode, int forRefs) const override {
        Check(mode == CClassicBuffer::EMode::Read && forRefs == 0, "open mode");
        ++opens;
        if (fail) return nullptr;
        bytes.Reset();
        return &bytes;
    }
    void CloseBuffer(const CSystemFid *, CClassicBuffer *buffer) const override {
        Check(buffer == (fail ? nullptr : &bytes), "close identity, including null"); ++closes;
    }
    void UpdateFidProps(CSystemFid *) const override {}
    CSystemFid *GetRealFileOnDisk(CSystemFid *fid) const override { return fid; }
};

template<class Base> struct DirectImage : Base { using Base::SetNativeLayout; };

struct Fixture {
    CSystemEngine engine;
    CSystemEngine::Scope scope{engine};
    Loader loader;
    CSystemFidFile *fid = nullptr;
    CMwNodRef<CPlugFileImg> image;
    CMwNodRef<CPlugBitmap> owner;
    u32 route = 0u, texels = 0u, tga = 0u, result = 0u, phase = 0u;

    explicit Fixture(std::istringstream &row) {
        caseId = Word(row); route = Word(row); texels = Word(row); tga = Word(row);
        const u32 flags = Word(row);
        const auto &bytes = Blob(row);
        if (!bytes.empty()) Require(loader.bytes.WriteAll(bytes.data(), bytes.size()), "Input buffer write");
        loader.bytes.Reset();
        CPlugFileImg::s_EnableLoadTexels = texels;
        if (route == 0u) {
            if (tga) {
                auto *node = new DirectImage<CPlugFileTga>();
                node->SetNativeLayout({0u, 1u, 1u, flags}); image = node;
            } else {
                auto *node = new DirectImage<CPlugFileDds>();
                node->SetNativeLayout({0u, 1u, 1u, flags}); image = node;
            }
            result = image->ImportFromBuffer(loader.bytes);
        } else {
            engine.SetLocationDataShortName(CFastStringInt("Data"));
            std::unique_ptr<CSystemFid> owned(engine.GetManagerFile().CreateFidFile());
            fid = static_cast<CSystemFidFile *>(owned.get());
            fid->SetFileName(CFastStringInt(tga ? "Image.tga" : "Image.dds"));
            engine.GetLocationData()->AdoptLeave(std::move(owned));
            loader.fail = route == 2u;
            fid->SetVirtualLoader(&loader, 0u);
            CMwNod *node = nullptr;
            result = fid->LoadNode(node);
            image = dynamic_cast<CPlugFileImg *>(node);
            Require(image.Get() != nullptr, "Native-valid image resource was rejected");
            Check(tga ? dynamic_cast<CPlugFileTga *>(image.Get()) != nullptr :
                    dynamic_cast<CPlugFileDds *>(image.Get()) != nullptr, "native file class");
            Check(fid->GetAssetType() == (tga ? AssetType::PlugFileTga : AssetType::PlugFileDds), "native FID asset type");
        }
        if (route == 3u) { owner = new CPlugBitmap(); owner->SetImage(image.Get()); }
    }
    ~Fixture() {
        owner = nullptr;
        image = nullptr;
        if (fid) fid->SetVirtualLoader(nullptr, 0u);
        CPlugFileImg::s_EnableLoadTexels = 0u;
    }
    void State(std::istringstream &row) {
        if (owner && (phase == 1u || phase == 3u)) owner->SetDirty(0);
        if (phase == 1u) result = image->ReGenerateForceTexelLoading();
        else if (phase == 2u) { image->DeletePixels(); result = 1u; }
        else if (phase == 3u) result = image->ReGenerate();
        Equal(row, result, "result"); Equal(row, loader.opens, "opens"); Equal(row, loader.closes, "closes");
        Equal(row, loader.bytes.GetCurOffset(), "source offset");
        const auto &layout = image->NativeLayout();
        Equal(row, layout.width, "width"); Equal(row, layout.height, "height");
        Equal(row, layout.depth, "depth"); Equal(row, layout.flags, "flags");
        Equal(row, image->IsInSystemMemory(), "resident"); Equal(row, image->PixelDataByteSize(), "cached byte size");
        Equal(row, image->PixelBytes().size(), "pixel extent"); Equal(row, References(*image.Get()), "references");
        Equal(row, CPlugFileImg::s_EnableLoadTexels, "balanced texel-loading counter");
        const auto &expected = Blob(row), &actual = image->PixelBytes();
        Check(expected.size() == actual.size(), "byte vector extent");
        for (std::size_t i = 0u; i < std::min(expected.size(), actual.size()); ++i)
            Check(expected[i] == actual[i], "original pixel byte");
        ++phase; ++states;
    }
    void Cache(std::istringstream &row) {
        Require(fid != nullptr && phase == 1u, "Invalid cache fixture phase");
        CMwNod *cached = nullptr; Check(fid->LoadNode(cached) == 1, "cache load result");
        Equal(row, cached == image.Get(), "cached object identity");
        Equal(row, loader.opens, "cached opens"); Equal(row, loader.closes, "cached closes");
        Equal(row, References(*image.Get()), "cached references"); ++caches;
    }
    void Owner(std::istringstream &row) {
        Require(owner.Get() != nullptr, "Missing native bitmap owner");
        for (const u32 flags : owner->NativeFlags()) Equal(row, flags, "bitmap flags after image import");
        Equal(row, owner->Image() == image.Get() && image->BitmapOwner() == owner.Get(), "bitmap image back-link");
    }
    void Complete() const { Check(phase == 4u, "complete image lifetime"); }
};

void Boundaries() {
    CPlugFileImg::s_EnableLoadTexels = 1u;
    const auto put = [](Bytes &bytes, u32 word, u32 value) {
        for (u32 i = 0u; i < 4u; ++i) bytes[word * 4u + i] = static_cast<unsigned char>(value >> (i * 8u));
    };
    Bytes valid(136u);
    put(valid, 0u, 0x20534444u); put(valid, 1u, 124u); put(valid, 2u, 0x1007u);
    put(valid, 3u, 4u); put(valid, 4u, 4u); put(valid, 19u, 32u);
    put(valid, 20u, 4u); put(valid, 21u, 0x31545844u);
    const auto reject = [](const Bytes &bytes) {
        CClassicBufferMemory buffer;
        if (!bytes.empty()) buffer.WriteAll(bytes.data(), bytes.size());
        buffer.Reset(); CPlugFileDds image;
        Check(image.ImportFromBuffer(buffer) == 0, "unsafe/unsupported DDS rejected");
        Check(!image.IsInSystemMemory(), "rejected DDS allocates no pixels");
    };
    for (std::size_t size : {0u, 4u, 127u, 128u, 135u}) reject(Bytes(valid.begin(), valid.begin() + size));
    for (auto pair : {std::pair<u32,u32>{0u,0u}, {1u,123u}, {3u,0u}, {4u,0u}, {4u,3u},
                     {21u,0x32545844u}, {21u,0x34545844u}, {21u,0xffffffffu},
                     {3u,0x80000000u}, {4u,0x80000000u}}) {
        auto bytes = valid; put(bytes, pair.first, pair.second); reject(bytes);
    }
    CClassicBufferMemory buffer; buffer.WriteAll(valid.data(), valid.size()); buffer.Reset();
    CPlugFileDds image; Check(image.ImportFromBuffer(buffer) == 1, "valid boundary control");
    auto *pixels = image.PixelData(); const auto old = image.PixelBytes();
    buffer.Reset(); Check(image.ImportFromBuffer(buffer) == 1, "same-layout storage reuse");
    Check(pixels == image.PixelData() && old == image.PixelBytes(), "reused compressed allocation");
    auto other = valid; put(other, 4u, 8u); other.resize(144u);
    buffer.Empty(); buffer.WriteAll(other.data(), other.size()); buffer.Reset();
    Check(image.ImportFromBuffer(buffer) == 0, "unsafe resident resize rejected");
    Check(pixels == image.PixelData() && old == image.PixelBytes(), "resident resize preserves storage");
    CPlugFileTga tga;
    for (const Bytes &bytes : {Bytes{}, Bytes(17u), Bytes(18u, 255u)}) {
        buffer.Empty(); if (!bytes.empty()) buffer.WriteAll(bytes.data(), bytes.size()); buffer.Reset();
        Check(tga.ImportFromBuffer(buffer) == 0, "invalid TGA header rejected");
    }
    Check(CPlugFile().Import(nullptr) == 0, "null source rejected");
    CPlugFileImg::s_EnableLoadTexels = 0u;
}
}

int main(int argc, char **argv) {
    try {
        Require(argc == 2 || argc == 4, "Expected native image resource fixture and optional case/cache counts");
        std::ifstream input(argv[1]); Require(bool(input), "Missing native image resource fixture");
        std::unique_ptr<Fixture> fixture;
        std::string line;
        while (std::getline(input, line)) {
            if (line.empty() || line[0] == '#') continue;
            std::istringstream row(line); char kind; row >> kind;
            if (kind == 'B') {
                std::string name, hex; Require(bool(row >> name >> hex), "Invalid blob record");
                Require(blobs.emplace(name, Decode(hex)).second, "Duplicate blob record");
            } else if (kind == 'D') {
                if (fixture) fixture->Complete();
                fixture.reset(); fixture = std::make_unique<Fixture>(row); ++cases;
            } else if (kind == 'S') { Require(bool(fixture), "Missing image case"); fixture->State(row); }
            else if (kind == 'C') { Require(bool(fixture), "Missing cache case"); fixture->Cache(row); }
            else if (kind == 'O') { Require(bool(fixture), "Missing owner case"); fixture->Owner(row); }
            else Require(false, "Unknown fixture record");
        }
        Require(bool(fixture), "Empty image fixture"); fixture->Complete(); fixture.reset();
        const auto expectedCases = argc == 4 ? std::stoul(argv[2]) : 2015u;
        const auto expectedCaches = argc == 4 ? std::stoul(argv[3]) : 1346u;
        Check(cases == expectedCases && states == expectedCases * 4u && caches == expectedCaches, "complete native corpus");
        const auto nativeChecks = checks;
        Boundaries();
        std::cout << cases << " original image lifetimes, " << states << " states, " << nativeChecks
                  << " exact checks, " << checks - nativeChecks << " safety checks, " << failures << " failures\n";
        return failures ? 1 : 0;
    } catch (const std::exception &error) {
        std::cerr << "case " << caseId << ": " << error.what() << '\n'; return 1;
    }
}
