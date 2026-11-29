#ifndef BITMAP_BASELINE
#include "format/materials/bitmap_archive_codec.h"
#endif
#include "format/archive/system_archive_nod.h"
#include "format/archive/archive_class_ids.h"
#include "engine/core/classic_buffer.h"
#include "engine/rendering/plug_bitmap.h"
#include "engine/rendering/plug_shader.h"
#include "engine/resources/system_fid_file.h"
#include "engine/resources/system_fids.h"
#include "engine/resources/system_manager_file.h"

#include <cstring>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <stdexcept>

namespace {
using Bytes = std::vector<unsigned char>;
constexpr u32 Null = 0xffffffffu, End = 0xfacade01u;
std::size_t checks = 0, failures = 0, directCases = 0, publicCases = 0, rejected = 0;
std::size_t shaderCases = 0u;
std::size_t lifetimeCases = 0u;
std::map<std::string, std::size_t> failedFields;
u32 record = 0;
void Check(bool pass, const char *field) {
    ++checks;
    if (!pass) {
        ++failedFields[field];
        if (++failures <= 20u) std::cerr << "case " << record << ": " << field << '\n';
    }
}
void Require(bool pass, const char *field) { if (!pass) throw std::runtime_error(field); }
u32 Bits(float value) { u32 word; std::memcpy(&word, &value, 4u); return word; }
u32 Refs(CMwNod &node) { const u32 value = node.MwAddRef() - 1u; node.MwRelease(); return value; }
Bytes Hex(const std::string &text) {
    if (text == "-") return {};
    Require(text.size() % 2u == 0u, "Invalid hex extent");
    Bytes bytes;
    for (std::size_t i = 0u; i < text.size(); i += 2u) bytes.push_back(std::stoul(text.substr(i, 2u), nullptr, 16));
    return bytes;
}
void Word(Bytes &bytes, u32 value) { for (unsigned i = 0; i < 4u; ++i) bytes.push_back(value >> (i * 8u)); }
u32 WordAt(const Bytes &bytes, std::size_t offset) {
    Require(offset + 4u <= bytes.size(), "Truncated word");
    u32 result = 0u; for (unsigned i = 0u; i < 4u; ++i) result |= static_cast<u32>(bytes[offset + i]) << (8u * i);
    return result;
}
void Equal(const void *data, std::size_t size, const Bytes &expected, const char *field) {
    Check(size == expected.size(), field);
    if (size == expected.size()) {
        const auto *bytes = static_cast<const unsigned char *>(data);
        for (std::size_t i = 0; i < size; ++i) Check(bytes[i] == expected[i], field);
    }
}
struct MemoryLoader : CSystemFid::CLoader {
    CClassicBufferMemory bytes;
    mutable unsigned opens = 0u, closes = 0u;
    CClassicBuffer *OpenBuffer(const CSystemFid *, CClassicBuffer::EMode mode, int) const override {
        Check(mode == CClassicBuffer::EMode::Read, "read-only loader");
        ++opens; auto &buffer = const_cast<CClassicBufferMemory &>(bytes); buffer.Reset(); return &buffer;
    }
    void CloseBuffer(const CSystemFid *, CClassicBuffer *buffer) const override {
        Check(buffer == &bytes, "buffer identity"); ++closes;
    }
    void UpdateFidProps(CSystemFid *) const override {}
    CSystemFid *GetRealFileOnDisk(CSystemFid *fid) const override { return fid; }
};
struct Fixture {
    CSystemEngine engine;
    CSystemEngine::Scope scope{engine};
    MemoryLoader loader;
    CSystemFidFile *source;
    std::unique_ptr<CMwNod> node;
    explicit Fixture(const Bytes &bytes) {
        engine.SetLocationDataShortName(CFastStringInt("Data"));
        std::unique_ptr<CSystemFid> fid(engine.GetManagerFile().CreateFidFromArchiveFlags(9u));
        source = static_cast<CSystemFidFile *>(fid.get());
        source->SetFileName(CFastStringInt("Bitmap.Gbx"));
        engine.GetLocationData()->AdoptLeave(std::move(fid));
        source->SetVirtualLoader(&loader, 0);
        loader.bytes.WriteAll(bytes.data(), bytes.size());
    }
    ~Fixture() { node.reset(); source->SetVirtualLoader(nullptr, 0); }
    CPlugBitmap *Load(bool positive = true) {
        CMwNod *raw = nullptr; const bool good = source->LoadNode(raw); node.reset(raw);
        if (positive) {
            ++publicCases;
            Check(good && dynamic_cast<CPlugBitmap *>(raw) != nullptr, "public bitmap GBX load");
        } else { ++rejected; Check(!good && raw == nullptr && source->LoadedNode() == nullptr, "malformed body rejection"); }
        Check(loader.opens != 0u && loader.opens == loader.closes, "balanced loader lifetime");
        if (good) {
            CMwNod *cached = nullptr; const unsigned opens = loader.opens;
            Check(source->LoadNode(cached) && cached == raw && loader.opens == opens, "public cache identity");
        }
        return dynamic_cast<CPlugBitmap *>(raw);
    }
};

#ifndef BITMAP_BASELINE
using Codec = TmnfFormat::BitmapArchiveCodec;
struct Archive : CClassicArchive {
    std::array<CMwNodRef<CPlugFileGen>, 2> images;
    std::vector<u32> events;
    Archive() {
        SetMemoryArchive(true);
        for (u32 i = 0u; i < 2u; ++i) {
            images[i] = MakeMwNod<CPlugFileGen>();
            images[i]->GenPixels(i ? 16 : 8, 8, i ? 3 : 4, 0, 1);
            for (std::size_t n = 0u; n < images[i]->PixelBytes().size(); ++n)
                images[i]->PixelData()[n] = static_cast<unsigned char>(n * 19u + i * 31u + 13u);
        }
    }
    u32 Id(CMwNod *node) const {
        if (node == nullptr) return Null;
        for (u32 i = 0u; i < images.size(); ++i) if (images[i].Get() == node) return i;
        return 2u;
    }
    void DoNodPtr(CMwNod *&node) override {
        unsigned long id = Id(node); DoNatural(&id, 1u, 0);
        if (!IsWriting()) {
            if (id != Null && id >= 3u) { Fail(); return; }
            node = id == Null || id == 2u ? nullptr : images[id].Get();
        }
        events.push_back(id);
    }
    void DoFid(CSystemFid *&fid) override {
        CMwNod *node = fid;
        DoNodPtr(node);
        fid = dynamic_cast<CSystemFid *>(node);
        if (node != nullptr && fid == nullptr) Fail();
    }
};
Bytes WriteChunk(CPlugBitmap &bitmap, u32 version) {
    CClassicBufferMemory buffer; CClassicArchive archive;
    archive.SetWriting(true); archive.SetArchiveBuffer(&buffer);
    Require(Codec::ArchiveChunk(archive, bitmap, TMNF_CLASS_CPlugBitmap | version), "Scalar chunk write failed");
    const auto *data = static_cast<const unsigned char *>(buffer.Data());
    return {data, data + buffer.GetActualSize()};
}
void Read(Archive &archive, CPlugBitmap &bitmap, const Bytes &input) {
    CClassicBufferMemory buffer; buffer.WriteAll(input.data(), input.size()); buffer.Reset();
    archive.SetArchiveBuffer(&buffer); archive.SetWriting(false);
    while (archive.Good() && buffer.GetCurOffset() < buffer.GetActualSize()) {
        unsigned long chunk = 0u; archive.ReadNatural(&chunk, 1u, 1);
        Require(Codec::ArchiveChunk(archive, bitmap, chunk), "Native bitmap chunk rejected");
    }
    Check(archive.Good() && buffer.GetCurOffset() == buffer.GetActualSize(), "complete chunk consumption");
    archive.ClearArchiveBuffer();
}
void State(std::istringstream &row, Archive &archive, CPlugBitmap &bitmap) {
    char tag; std::array<u32, 13> expected;
    row >> tag >> std::hex; Require(tag == 'S', "Missing state");
    for (auto &value : expected) row >> value;
    u32 image, opaque; std::string pairs, factors;
    row >> std::dec >> image >> std::hex >> opaque >> std::dec >> pairs >> factors;
    const auto &coord = bitmap.DefaultTexCoord();
    const std::array<float, 5> values{coord.scale.x, coord.scale.y, coord.translation.x, coord.translation.y, coord.rotation};
    for (unsigned i = 0u; i < values.size(); ++i) Check(Bits(values[i]) == expected[i + 1u], "texcoord float bits");
    const auto flags = bitmap.NativeFlags();
    for (unsigned i = 0u; i < 3u; ++i) Check(flags[i] == expected[i + 6u], "native flags");
    Check(bitmap.BorderColor().value == expected[12], "border color");
    Check(archive.Id(bitmap.Image()) == image, "image identity");
    Check(WordAt(WriteChunk(bitmap, 0x19u), 0u) == expected[11], "bump mip float bits");
    for (const auto &entry : {std::make_pair(0x1eu, Hex(pairs)), std::make_pair(0x20u, Hex(factors))}) {
        const Bytes saved = WriteChunk(bitmap, entry.first);
        Check(WordAt(saved, 0u) == entry.second.size() / 4u, "array count");
        Equal(saved.data() + 4u, saved.size() - 4u, entry.second, "array byte");
    }
    // Remaining private scalar words and the opaque kind-8 value are checked
    // byte-for-byte by the original current-version writer record below.
    for (unsigned i = 0u; i < 2u; ++i) {
        u32 refs, owner, layout, cached; std::string pixels;
        row >> refs >> owner >> std::hex >> layout >> std::dec >> cached >> pixels;
        const auto &actual = archive.images[i];
        Check(Refs(*actual) == refs, "image refcount");
        Check((actual->BitmapOwner() == &bitmap) == (owner != 0u), "image weak owner");
        Check(actual->NativeLayout().flags == layout, "image flags");
        Check(actual->PixelDataByteSize() == cached, "image cached size");
        Equal(actual->PixelData(), actual->PixelBytes().size(), Hex(pixels), "image pixel byte");
    }
    u32 count; row >> tag >> count; Require(tag == 'E', "Missing pointer events");
    std::vector<u32> events(count); for (auto &value : events) row >> std::hex >> value >> std::dec;
    Check(events == archive.events, "native pointer callback order"); archive.events.clear();
}
void Direct(std::istringstream &row) {
    u32 version, seed, oldKind, kind, slot; std::string input; char tag;
    row >> version >> seed >> oldKind >> kind >> slot >> input;
    Archive archive; CPlugBitmap bitmap;
    Read(archive, bitmap, Hex(input)); State(row, archive, bitmap);
    row >> tag >> input; Require(tag == 'I', "Missing chunk input");
    Read(archive, bitmap, Hex(input)); State(row, archive, bitmap);
    Require(Codec::OnNodLoaded(archive, bitmap), "Native post-load rejected"); State(row, archive, bitmap);
    CClassicBufferMemory buffer; archive.SetArchiveBuffer(&buffer); archive.SetWriting(true);
    for (u32 version : {0x19u, 0x1cu, 0x1eu, 0x20u, 0x22u, 0x24u}) {
        unsigned long chunk = TMNF_CLASS_CPlugBitmap | version;
        archive.WriteNatural(&chunk, 1u, 1);
        Require(Codec::ArchiveChunk(archive, bitmap, chunk), "Native current chunk write rejected");
    }
    row >> tag >> input; Require(tag == 'W', "Missing writer bytes");
    Equal(buffer.Data(), buffer.GetActualSize(), Hex(input), "native writer byte");
    State(row, archive, bitmap); archive.ClearArchiveBuffer();
    ++directCases;
}
struct ShaderArchive : CClassicArchive {
    std::array<CSystemFid, 2> fids;
    std::array<CMwNodRef<CPlugShader>, 2> shaders;
    std::array<CMwNodRef<CPlugBitmap>, 2> bitmaps;
    std::vector<u32> events;
    explicit ShaderArchive(u32 seed) {
        for (u32 i = 0u; i < 2u; ++i) {
            shaders[i] = MakeMwNod<CPlugShader>(); bitmaps[i] = MakeMwNod<CPlugBitmap>();
            if (i != 0u || seed != 0u) fids[i].SetNod(shaders[i].Get());
            auto image = MakeMwNod<CPlugFileGen>(); image->GenPixels(i ? 16 : 8, 8, i ? 3 : 4, 0, 1);
            bitmaps[i]->SetImage(image.Get());
        }
        bitmaps[0]->SetPixelUpdate(CPlugBitmap::PixelUpdate_Shader, nullptr);
        auto *shader = bitmaps[0]->ShaderPayload();
        shader->SetShader(shaders[seed == 3u ? 1u : 0u].Get());
        if (seed == 2u) shader->SetShader(nullptr);
        Bytes seedBytes; Word(seedBytes, FidId(shader->ShaderFid())); Word(seedBytes, 3u);
        Read(*shader, 2u, seedBytes); events.clear();
    }
    ~ShaderArchive() {
        if (auto *shader = bitmaps[0]->ShaderPayload()) {
            shader->SetBitmapToSwap(nullptr); shader->SetShader(nullptr);
        }
    }
    u32 Id(CMwNod *node) const {
        if (node == nullptr) return Null;
        for (u32 i = 0; i < 2u; ++i) {
            if (shaders[i].Get() == node) return i;
            if (bitmaps[i].Get() == node) return i + 2u;
        }
        throw std::runtime_error("Unknown shader callback node");
    }
    u32 FidId(CSystemFid *fid) const {
        if (fid == nullptr) return Null;
        for (u32 i = 0; i < 2u; ++i) if (&fids[i] == fid) return i;
        throw std::runtime_error("Unknown shader callback FID");
    }
    void DoNodPtr(CMwNod *&node) override {
        unsigned long id = Id(node); DoNatural(&id, 1u, 0);
        if (!IsWriting()) {
            if (id != Null && id >= 4u) { Fail(); return; }
            node = id == Null ? nullptr : id < 2u ? static_cast<CMwNod *>(shaders[id].Get()) : bitmaps[id - 2u].Get();
        }
        events.push_back(id);
    }
    void DoFid(CSystemFid *&fid) override {
        unsigned long id = FidId(fid); DoNatural(&id, 1u, 0);
        if (!IsWriting()) {
            if (id != Null && id >= 2u) { Fail(); return; }
            fid = id == Null ? nullptr : &fids[id];
        }
        events.push_back(id);
    }
    void Read(CPlugBitmapShader &shader, u32 version, const Bytes &bytes) {
        CClassicBufferMemory buffer; buffer.WriteAll(bytes.data(), bytes.size()); buffer.Reset();
        SetWriting(false); SetArchiveBuffer(&buffer);
        Require(Codec::ArchiveShaderChunk(*this, shader, TMNF_CLASS_CPlugBitmapShader | version), "Shader chunk read rejected");
        Check(Good() && buffer.GetCurOffset() == bytes.size(), "shader chunk byte consumption");
        ClearArchiveBuffer();
    }
};
void ShaderState(std::istringstream &row, ShaderArchive &archive, const CPlugBitmapShader &shader) {
    char tag; u32 fid, cached, swap; row >> tag >> std::hex >> fid >> cached >> swap >> std::dec;
    Require(tag == 'S', "Missing shader state");
    Check(archive.FidId(shader.ShaderFid()) == fid, "shader FID identity");
    Check(archive.Id(shader.CachedShader()) == cached, "cached shader identity");
    Check(archive.Id(shader.BitmapToSwap()) == swap, "swap bitmap identity");
    for (u32 i = 0u; i < 4u; ++i) {
        u32 refs; row >> refs;
        Check(Refs(i < 2u ? static_cast<CMwNod &>(*archive.shaders[i]) : *archive.bitmaps[i - 2u]) == refs, "shader reference count");
    }
    u32 count; row >> tag >> count; Require(tag == 'E', "Missing shader events");
    std::vector<u32> events(count); for (auto &value : events) row >> std::hex >> value >> std::dec;
    Check(archive.events == events, "shader callback order"); archive.events.clear();
}
void Shader(std::istringstream &row) {
    u32 version, seed, argument, swap; row >> version >> seed >> std::hex >> argument >> swap >> std::dec;
    ShaderArchive archive(seed); auto &shader = *archive.bitmaps[0]->ShaderPayload();
    ShaderState(row, archive, shader);
    char tag; std::string bytes; row >> tag >> bytes; Require(tag == 'I', "Missing shader input");
    archive.Read(shader, version, Hex(bytes)); ShaderState(row, archive, shader);
    row >> tag >> bytes; Require(tag == 'W', "Missing shader writer output");
    CClassicBufferMemory buffer; archive.SetWriting(true); archive.SetArchiveBuffer(&buffer);
    Require(Codec::ArchiveShaderChunk(archive, shader, TMNF_CLASS_CPlugBitmapShader + 2u), "Shader writer rejected");
    Equal(buffer.Data(), buffer.GetActualSize(), Hex(bytes), "shader writer byte");
    ShaderState(row, archive, shader); archive.ClearArchiveBuffer(); ++shaderCases;
}
struct Lifetime {
    bool alive = true;
    u32 mode = 0u;
    std::vector<u32> events;
    struct Subject : CMwNod {
        Lifetime &context;
        explicit Subject(Lifetime &context) : context(context) {}
        ~Subject() override { context.alive = false; context.events.push_back(100u); }
    };
    struct Observer : CMwNod {
        Lifetime *context = nullptr;
        u32 id = 0u;
        void MwIsKilled(CMwNod *) override { context->events.push_back(20u + id); }
        void MwIsUnreferenced(CMwNod *node) override {
            context->events.push_back(10u + id);
            if (context->mode == 1u || (context->mode == 3u && id == 1u)) return;
            if (context->mode == 2u) node->MwAddRef();
            CMwNod::MwIsUnreferenced(node);
        }
    };
    static u32 Count(CMwNod &node) {
        const u32 count = node.MwForceRef(0u); node.MwForceRef(count); return count;
    }
    void State(std::istringstream &row, Subject *node, u32 result) {
        char tag; u32 expectedResult, expectedAlive, expectedRefs, count;
        row >> tag >> expectedResult >> expectedAlive >> expectedRefs >> count;
        Require(tag == 'S', "Missing lifetime state");
        Check(result == expectedResult, "native release return");
        Check(alive == (expectedAlive != 0u), "native release liveness");
        Check((alive ? Count(*node) : 0u) == expectedRefs, "native release refcount");
        std::vector<u32> expected(count); for (auto &value : expected) row >> value;
        Check(events == expected, "native release callback sequence"); events.clear();
    }
};
void Release(std::istringstream &row) {
    u32 refs, count, mode, direct; row >> refs >> count >> mode >> direct;
    Lifetime context; context.mode = mode;
    auto *node = new Lifetime::Subject(context);
    std::array<Lifetime::Observer, 3> observers;
    for (u32 i = 0u; i < refs; ++i) node->MwAddRef();
    for (u32 i = 0u; i < count; ++i) {
        observers[i].id = i; observers[i].context = &context; node->MwAddDependant(&observers[i]);
    }
    if (direct) { delete node; context.State(row, node, 0u); }
    else for (u32 i = 0u; i < refs; ++i) { const auto result = node->MwRelease(); context.State(row, node, result); }
    context.mode = 0u;
    if (context.alive) {
        if (Lifetime::Count(*node) == 0u) node->MwAddRef();
        while (context.alive) node->MwRelease();
    }
    context.State(row, node, 0u); ++lifetimeCases;
}
Bytes Header(u32 kind = TMNF_CLASS_CPlugBitmap, u32 count = 8u) {
    Bytes bytes{'G', 'B', 'X', 6u, 0u, 'B', 'U', 'U', 'R'};
    for (u32 value : {kind, 0u, count, 0u}) Word(bytes, value);
    return bytes;
}
void ImageChunk(Bytes &bytes, u32 index, bool create, u32 kind = 0u) {
    Word(bytes, TMNF_CLASS_CPlugBitmap + 0x22u); Word(bytes, index);
    if (create) {
        for (u32 value : {static_cast<u32>(TMNF_CLASS_CPlugFileGen), 0x80000002u, 9u, 5u, 8u, 8u, 4u, 0u, 1u, 0u, 0u}) Word(bytes, value);
        for (u32 i = 0; i < 256u; ++i) bytes.push_back(i * 19u + 13u);
    }
    for (u32 value : {0x15d00000u | (kind << 8u), 0x1e440003u, 0u, 0x3f800000u, 0u, 0u}) Word(bytes, value);
    if (kind == 5u) {
        Word(bytes, TMNF_CLASS_CPlugBitmapShader + 2u); Word(bytes, Null); Word(bytes, Null); Word(bytes, End);
    }
}
void Boundaries() {
    Bytes valid = Header(); ImageChunk(valid, 1u, true); Word(valid, End);
    for (std::size_t size = 0u; size < valid.size(); ++size) {
        Bytes truncated(valid.begin(), valid.begin() + size);
        Fixture fixture(truncated); fixture.Load(false);
    }
    for (unsigned bad = 0u; bad < 9u; ++bad) {
        Bytes bytes = Header();
        switch (bad) {
        case 0: ImageChunk(bytes, 0u, false); break;
        case 1: ImageChunk(bytes, 9u, false); break;
        case 2: ImageChunk(bytes, Null, false); break;
        case 3: Word(bytes, TMNF_CLASS_CPlugBitmap + 0x1eu); Word(bytes, Null); break;
        case 4: Word(bytes, TMNF_CLASS_CPlugBitmap + 0x20u); Word(bytes, Null); break;
        case 5:
            ImageChunk(bytes, 1u, true); ImageChunk(bytes, 2u, true); ImageChunk(bytes, 1u, false); break;
        case 6:
            Word(bytes, TMNF_CLASS_CPlugBitmap + 0x22u); Word(bytes, 1u);
            Word(bytes, TMNF_CLASS_CPlugBitmapSampler); Word(bytes, End); break;
        case 7:
            ImageChunk(bytes, 1u, true, 5u);
            Word(bytes, TMNF_CLASS_CPlugBitmap + 0x22u); Word(bytes, 1u);
            for (u32 value : {0x15d00500u, 0x1e440003u, 0u, 0x3f800000u, 0u, 0u,
                             0x09080002u, Null, 0u, End}) Word(bytes, value);
            break;
        case 8: Word(bytes, 0x09011025u); Word(bytes, 0u); Word(bytes, 0u); break;
        }
        Word(bytes, End); Fixture fixture(bytes); fixture.Load(false);
    }
    for (unsigned validCase = 0u; validCase < 3u; ++validCase) {
        Bytes bytes = Header(); ImageChunk(bytes, 1u, true, validCase == 2u ? 5u : 0u);
        if (validCase == 0u) ImageChunk(bytes, 1u, false);
        else if (validCase == 1u) {
            Word(bytes, 0x09011025u); Word(bytes, 0x534b4950u); Word(bytes, 4u); Word(bytes, 0x12345678u);
        }
        Word(bytes, End); Fixture fixture(bytes); auto *bitmap = fixture.Load();
        Check(bitmap != nullptr && bitmap->Image() != nullptr && Refs(*bitmap->Image()) == 1u,
              "valid alias or skippable chunk keeps image ownership");
    }
    Bytes shaderBytes = Header(TMNF_CLASS_CPlugBitmapShader);
    for (u32 value : {0x09080002u, Null, Null, End}) Word(shaderBytes, value);
    Fixture shaderFixture(shaderBytes); CMwNod *shaderRoot = nullptr;
    const bool loaded = shaderFixture.source->LoadNode(shaderRoot); shaderFixture.node.reset(shaderRoot);
    auto *shader = dynamic_cast<CPlugBitmapShader *>(shaderRoot);
    Check(loaded && shader != nullptr && shader->ShaderFid() == nullptr && shader->BitmapToSwap() == nullptr,
          "public shader factory and virtual FID dispatch");
    CClassicArchive baseArchive; CSystemFid *fid = nullptr; baseArchive.DoFid(fid);
    Check(!baseArchive.Good(), "base archive without FID implementation fails closed");
    CClassicBufferMemory empty; CClassicArchive archive; archive.SetArchiveBuffer(&empty);
    CPlugBitmap bitmap;
    archive.SetWriting(true);
    Check(!Codec::ArchiveChunk(archive, bitmap, TMNF_CLASS_CPlugBitmap), "legacy write rejected");
    archive.SetTextMode(true);
    Check(!Codec::ArchiveChunk(archive, bitmap, TMNF_CLASS_CPlugBitmap + 0x24u), "text bitmap archive rejected");
}
#endif

void Public(std::istringstream &row, char tag) {
    std::string input; row >> input; Fixture fixture(Hex(input));
    CPlugBitmap *bitmap = fixture.Load();
    if (tag == 'F') {
        u32 begin, end, kind, width, height, layout, cached;
        std::string ints, vectors, floats, pixels;
        row >> begin >> end >> std::hex >> kind >> std::dec >> ints >> vectors >> floats >> width >> height
            >> std::hex >> layout >> std::dec >> cached >> pixels;
        if (bitmap == nullptr) return;
        auto *image = dynamic_cast<CPlugFileGen *>(bitmap->Image());
        Check(image != nullptr, "generated image factory"); if (image == nullptr) return;
        Check(image->GeneratorKind() == kind, "generator kind");
        Equal(image->IntegerParameters().data(), image->IntegerParameters().size() * 4u, Hex(ints), "generator integer byte");
        Equal(image->VectorParameters().data(), image->VectorParameters().size() * 16u, Hex(vectors), "generator vector byte");
        Equal(image->FloatParameters().data(), image->FloatParameters().size() * 4u, Hex(floats), "generator float byte");
        Check(image->Width() == width && image->Height() == height, "generated dimensions");
        Check(image->NativeLayout().flags == layout, "generated layout flags");
        Check(image->PixelDataByteSize() == cached, "generated cached size");
        if (kind == 9u) Equal(image->PixelData(), image->PixelBytes().size(), Hex(pixels), "generated pixel byte");
        Check(image->BitmapOwner() == bitmap, "loaded generated image owner");
        Check(Refs(*image) == 1u, "inline image not pinned");
    } else {
        u32 flags50, count, bump, flags4c; row >> std::hex >> flags50 >> std::dec >> count >> std::hex >> bump >> flags4c >> std::dec;
        if (bitmap == nullptr) return;
        Check(bitmap->Usage() == (flags4c & 0xffu), "loaded bitmap usage");
        Check(bitmap->PixelUpdateKind() == ((flags4c >> 8u) & 0xffu), "loaded bitmap pixel-update kind");
#ifndef BITMAP_BASELINE
        Check(bitmap->NativeFlags()[0] == flags4c && bitmap->NativeFlags()[1] == flags50, "loaded bitmap flag words");
        Check(WordAt(WriteChunk(*bitmap, 0x19u), 0u) == bump, "loaded bump mip");
        Check(WordAt(WriteChunk(*bitmap, 0x1eu), 0u) == count, "loaded pair array count");
#endif
    }
}
}

int main(int argc, char **argv) {
    try {
        Require(argc == 3, "Expected chunk and full-GBX native fixtures");
        for (int file = 1; file < argc; ++file) {
            std::ifstream input(argv[file]); Require(static_cast<bool>(input), "Cannot open fixture");
            for (std::string line; std::getline(input, line);) {
                if (line.empty() || line[0] == '#' || line[0] == 'T' || line[0] == 'N') continue;
                std::istringstream row(line); char tag; row >> tag >> record;
                if (tag == 'D' || tag == 'Q' || tag == 'L') {
#ifndef BITMAP_BASELINE
                    if (tag == 'D') Direct(row); else if (tag == 'Q') Shader(row); else Release(row);
#else
                    continue;
#endif
                } else if (tag == 'F' || tag == 'B') Public(row, tag);
                else throw std::runtime_error("Unknown fixture record");
                std::string extra; Require(static_cast<bool>(row) && !(row >> extra), "Malformed fixture record");
            }
        }
        Check(publicCases > 2000u, "full-GBX case coverage");
#ifndef BITMAP_BASELINE
        Check(directCases == 860u, "all bitmap chunk versions covered");
        Check(shaderCases == 88u, "all bitmap shader chunk versions covered");
        Check(lifetimeCases == 96u, "native reference lifetime coverage");
        Boundaries();
#endif
        std::cout << directCases << " bitmap, " << shaderCases << " shader and " << lifetimeCases
            << " lifetime native cases, " << publicCases << " full GBX loads, " << checks
            << " checks, " << failures << " mismatches\n";
        for (const auto &[field, count] : failedFields) std::cout << field << ": " << count << '\n';
        std::cout << rejected << " malformed bodies rejected\n";
        return failures != 0u;
    } catch (const std::exception &error) { std::cerr << "case " << record << ": " << error.what() << '\n'; return 2; }
}
