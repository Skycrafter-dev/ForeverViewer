#include "format/materials/bitmap_archive_codec.h"
#include "format/archive/system_archive_nod.h"
#include "format/archive/archive_class_ids.h"
#include "engine/core/classic_buffer.h"
#include "engine/rendering/plug_shader.h"
#include "engine/resources/system_fid_memory.h"

#include <cstring>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <stdexcept>

namespace {
using Bytes = std::vector<unsigned char>;
using Codec = TmnfFormat::BitmapArchiveCodec;
std::size_t checks = 0u, failures = 0u, clones = 0u, writes = 0u, boundaries = 0u, swaps = 0u;
std::map<std::string, std::size_t> fields;
std::string record;
void Check(bool value, const char *field) {
    ++checks;
    if (!value) {
        ++fields[field];
        if (++failures <= 16u) std::cerr << record << ": " << field << '\n';
    }
}
void Require(bool value, const char *field) { if (!value) throw std::runtime_error(record + ": " + field); }
u32 Refs(CMwNod &node) { const u32 value = node.MwForceRef(1u); node.MwForceRef(value); return value; }
Bytes Hex(const std::string &text) {
    if (text == "-") return {};
    Require(text.size() % 2u == 0u, "odd hex extent");
    Bytes result;
    for (std::size_t i = 0; i < text.size(); i += 2u) result.push_back(std::stoul(text.substr(i, 2u), nullptr, 16));
    return result;
}
void Word(Bytes &bytes, u32 word) { for (u32 i = 0; i < 4u; ++i) bytes.push_back(word >> (i * 8u)); }
void Equal(const CClassicBufferMemory &buffer, const std::string &expected, const char *field) {
    const auto bytes = Hex(expected);
    Check(buffer.GetActualSize() == bytes.size(), field);
    if (buffer.GetActualSize() == bytes.size())
        for (std::size_t i = 0; i < bytes.size(); ++i) Check(buffer.Data()[i] == bytes[i], field);
}
std::unique_ptr<CPlugBitmap> Load(const std::string &hex) {
    const auto bytes = Hex(hex);
    CClassicBufferMemory buffer;
    buffer.WriteAll(bytes.data(), bytes.size()); buffer.Reset();
    CSystemFidMemory fid;
    CSystemArchiveNod archive(&fid, CSystemArchiveNod::Archive_Default);
    archive.SetArchiveBuffer(&buffer);
    Require(archive.DoLoadHeader() && archive.DoLoadRef(), "source header/ref load");
    auto bitmap = std::make_unique<CPlugBitmap>(); CMwNod *root = bitmap.get();
    Require(archive.DoLoadBody(root), "source bitmap load");
    Check(buffer.GetCurOffset() == buffer.GetActualSize(), "source extent");
    return bitmap;
}
struct SeedArchive : CClassicArchive {
    CPlugFileImg *image = nullptr;
    void DoNodPtr(CMwNod *&node) override {
        unsigned long index = 0u; ReadNatural(&index, 1u, 0);
        if (index != 0u && index != 0xffffffffu) { Fail(); return; }
        node = index == 0u ? image : nullptr;
    }
    void DoFid(CSystemFid *&fid) override {
        unsigned long index = 0u; ReadNatural(&index, 1u, 0);
        if (index != 0xffffffffu) { Fail(); return; } fid = nullptr;
    }
};
void Chunk(CPlugBitmap &bitmap, u32 version, const Bytes &bytes) {
    CClassicBufferMemory buffer; buffer.WriteAll(bytes.data(), bytes.size()); buffer.Reset();
    SeedArchive archive; archive.image = bitmap.Image(); archive.SetArchiveBuffer(&buffer);
    Require(Codec::ArchiveChunk(archive, bitmap, TMNF_CLASS_CPlugBitmap + version), "seed chunk");
    Require(buffer.GetCurOffset() == buffer.GetActualSize(), "seed chunk extent");
}
void Flags(CPlugBitmap &bitmap, u32 first, u32 second, u32 opaque = 0u) {
    Bytes bytes; Word(bytes, 0u); Word(bytes, first); Word(bytes, second);
    Word(bytes, 0u); Word(bytes, 0x3f800000u); Word(bytes, 0u); Word(bytes, 0u);
    const u32 kind = (first >> 8u) & 255u;
    if (kind == 5u) {
        Word(bytes, 0x09080002u); Word(bytes, 0xffffffffu); Word(bytes, 0xffffffffu); Word(bytes, 0xfacade01u);
    } else if (kind == 7u) {
        Word(bytes, 1u); Word(bytes, 0x3f800000u); Word(bytes, 0x3f800000u);
        Word(bytes, 0x3f800000u); Word(bytes, 0x41c80000u);
    } else if (kind == 8u) Word(bytes, opaque);
    Chunk(bitmap, 0x22u, bytes);
}
std::unique_ptr<CPlugBitmap> Generated(u32 id) {
    auto bitmap = std::make_unique<CPlugBitmap>(); auto *image = new CPlugFileGen;
    image->GenPixels(4u << (id % 3u), 4u, 4u, 0u, 1u);
    for (std::size_t i = 0; i < image->PixelBytes().size(); ++i) image->PixelData()[i] = id * 29u + i * 13u;
    bitmap->SetImage(image);
    const u32 kind = id % 4u == 0u ? 0u : id % 4u == 1u ? 5u : id % 4u == 2u ? 7u : 8u;
    bitmap->SetPixelUpdate(static_cast<CPlugBitmap::EPixelUpdate>(kind), nullptr);
    const auto flags = bitmap->NativeFlags();
    // Current image chunk carries the private scalar fields and opaque kind 8.
    Bytes bytes; Word(bytes, 0u); Word(bytes, flags[0]); Word(bytes, flags[1]);
    Word(bytes, 0u); Word(bytes, 0x3f800000u); Word(bytes, 0x3f000000u + id * 16384u);
    Word(bytes, 0x17395b7du + id);
    if (kind == 5u) {
        Word(bytes, 0x09080002u); Word(bytes, 0xffffffffu); Word(bytes, 0xffffffffu); Word(bytes, 0xfacade01u);
    } else if (kind == 7u) {
        Word(bytes, 1u); Word(bytes, 0x3f800000u); Word(bytes, 0x3f800000u);
        Word(bytes, 0x3f800000u); Word(bytes, 0x41c80000u);
    } else if (kind == 8u) Word(bytes, 0x11223344u + id);
    Chunk(*bitmap, 0x22u, bytes);
    bytes.clear(); Word(bytes, id % 8u); Chunk(*bitmap, 0x19u, bytes);
    bytes.clear();
    for (u32 word : {0x3f800000u + id * 32768u, 0x40000000u, 0x3e800000u, 0xbf000000u, 0x3f400000u}) Word(bytes, word);
    Chunk(*bitmap, 0x1cu, bytes);
    if (kind == 5u) {
        auto *swap = new CPlugBitmap; swap->SetImage(image);
        Require(bitmap->ShaderPayload()->SetBitmapToSwap(swap), "generated shader swap");
        bitmap->ShaderPayload()->SetShader(new CPlugShader);
    }
    return bitmap;
}
std::unique_ptr<CPlugBitmap> CachedPixels(u32 id) {
    auto bitmap = std::make_unique<CPlugBitmap>(); auto *image = new CPlugFileGen;
    image->GenChecker(id % 8u); bitmap->SetImage(image);
    for (std::size_t i = 0; i < image->PixelBytes().size(); ++i) image->PixelData()[i] ^= (id + 1u) * 17u;
    return bitmap;
}
void CloneRow(std::istringstream &row, char tag, u32 id, const std::map<std::string, std::string> &inputs) {
    std::string before, after, clone; row >> before >> after >> clone;
    auto bitmap = tag == 'G' ? Generated(id) : tag == 'H' ? CachedPixels(id) : Load(inputs.at(record));
    CClassicBufferMemory buffer;
    // The two render payload classes in this native corpus are now qualified.
    const bool supported = true;
    const bool safe = supported && clone != "-";
#ifndef BITMAP_CLONE_BASELINE
    const bool written = Codec::WriteMemory(buffer, *bitmap);
    Check(written == supported, "graph writer availability");
    if (written) { ++writes; Equal(buffer, before, "original save bytes"); }
#endif
    CSystemFid rootFid;
    if (id % 3u == 0u) rootFid.SetNod(bitmap.get());
    auto *originalFid = bitmap->fid;
    auto *cached = bitmap->ShaderPayload() ? bitmap->ShaderPayload()->CachedShader() : nullptr;
    CMwNod *raw = bitmap.get();
    const bool success = CSystemArchiveNod::Duplicate(raw, 0) != 0;
    Check(success == safe, "public bitmap clone availability");
    Check(bitmap->fid == originalFid, "source FID preserved");
    Check((bitmap->ShaderPayload() ? bitmap->ShaderPayload()->CachedShader() : nullptr) == cached, "source cache preserved");
    if (!safe || !success) {
        Check(raw == bitmap.get(), "failure preserves source"); ++boundaries;
        if (raw != bitmap.get()) delete raw;
        return;
    }
    ++clones; std::unique_ptr<CMwNod> owner(raw);
    auto *copy = dynamic_cast<CPlugBitmap *>(raw);
    Require(copy != nullptr && copy != bitmap.get(), "clone identity");
    Check(Refs(*copy) == 0u && copy->fid == nullptr, "fresh unbound clone");
    Check(copy->Image() != bitmap->Image(), "image deep clone");
    const auto *shader = copy->ShaderPayload(); const auto *swap = shader ? shader->BitmapToSwap() : nullptr;
    u32 refs, imageOwner, share, cache, hasSwap, sharedImage, swapRefs;
    row >> refs >> imageOwner >> share >> cache >> hasSwap >> sharedImage >> swapRefs;
    Check(Refs(*copy->Image()) == refs, "image reference count");
    Check((copy->Image()->BitmapOwner() == copy) == (imageOwner != 0u), "image weak owner");
    Check((copy->BitmapShareSize() != nullptr ? (swap == copy->BitmapShareSize() ? 1u : 2u) : 0u) == share, "size-sharing identity");
    Check((shader != nullptr && shader->CachedShader() != nullptr) == (cache != 0u), "lazy shader cache omitted");
    Check((swap != nullptr) == (hasSwap != 0u), "swap presence");
    if (swap != nullptr) {
        Check((swap->Image() == copy->Image()) == (sharedImage != 0u), "image alias preserved");
        Check(Refs(*const_cast<CPlugBitmap *>(swap)) == swapRefs, "swap reference count");
        Check(swap->BitmapShareSize() == copy, "reverse size-sharing identity");
    }
    if (tag == 'H') {
        std::string pixels; row >> pixels; const auto expected = Hex(pixels);
        Check(copy->Image()->PixelBytes() == expected, "regenerated native pixels");
        Check(copy->Image()->PixelBytes() != bitmap->Image()->PixelBytes(), "runtime pixel cache not cloned");
    }
#ifndef BITMAP_CLONE_BASELINE
    Require(Codec::WriteMemory(buffer, *bitmap), "source resave"); Equal(buffer, after, "source after clone bytes");
    Require(Codec::WriteMemory(buffer, *copy), "clone save"); Equal(buffer, clone, "original clone bytes");
#endif
}
void SwapState(std::istringstream &row, const std::array<CPlugBitmap *, 3> &nodes) {
    for (auto *node : nodes) {
        u32 identity, flags, refs; row >> identity >> std::hex >> flags >> std::dec >> refs;
        u32 actual = 0u;
        if (node->BitmapShareSize() != nullptr) {
            actual = 4u;
            for (u32 i = 0; i < nodes.size(); ++i) if (node->BitmapShareSize() == nodes[i]) actual = i + 1u;
        }
        Check(actual == identity, "swap weak identity");
        Check(node->NativeFlags()[1] == flags, "swap native flags");
        Check(Refs(*node) == refs, "swap native refs");
    }
}
void SwapRow(std::istringstream &row, u32 id) {
    const u32 mode = id % 16u;
    std::array<CMwNodRef<CPlugBitmap>, 3> owners;
    std::array<CPlugBitmap *, 3> nodes;
    for (u32 i = 0; i < 3u; ++i) {
        owners[i] = MakeMwNod<CPlugBitmap>(); nodes[i] = owners[i].Get();
        auto *image = new CPlugFileGen;
        image->GenPixels(i == 1u && mode == 1u ? 16u : 8u, i == 1u && mode == 2u ? 16u : 8u,
                         i == 1u && mode == 3u ? 3u : 4u, 0u, 1u);
        nodes[i]->SetImage(image);
        const auto flags = nodes[i]->NativeFlags();
        Flags(*nodes[i], flags[0], (flags[1] & ~0x20000u) | ((id >> 4u & 1u) << 17u));
    }
    auto &a = *nodes[0]; auto &b = *nodes[1]; auto &c = *nodes[2];
    a.SetPixelUpdate(CPlugBitmap::PixelUpdate_Shader, nullptr);
    const u32 bit = mode == 5u ? 0x10000u : mode == 6u ? 0x20000u : mode == 7u ? 0x40000u :
        mode == 8u ? 0x80000u : mode == 9u ? 0x40000000u : mode == 10u ? 0x80000000u : 0u;
    const auto flags = b.NativeFlags();
    Flags(b, mode == 4u ? (flags[0] & ~255u) | 1u : flags[0] ^ bit, flags[1]);
    auto *shader = a.ShaderPayload(); u32 expected;
    row >> expected; Check(shader->SetBitmapToSwap(&b) == static_cast<int>(expected), "swap compatibility"); SwapState(row, nodes);
    a.SetBitmapShareSize(a.BitmapShareSize(), id >> 5u & 1u); SwapState(row, nodes);
    row >> expected; Check(shader->SetBitmapToSwap(&c) == static_cast<int>(expected), "swap replacement"); SwapState(row, nodes);
    row >> expected; Check(shader->SetBitmapToSwap(nullptr) == static_cast<int>(expected), "swap clear"); SwapState(row, nodes);
    a.SetBitmapShareSize(&b, id >> 6u & 1u); owners[1].MwSetNod(nullptr);
    u32 weak, word; row >> weak >> std::hex >> word >> std::dec;
    Check((a.BitmapShareSize() != nullptr) == (weak != 0u) && a.NativeFlags()[1] == word, "final release weak link");
    a.SetBitmapShareSize(&c, id >> 7u & 1u);
    // Match native direct destruction of a still-referenced node without
    // letting the test's intrusive holder later release its freed address.
    c.MwAddRef(); owners[2].MwSetNod(nullptr); delete &c;
    row >> weak >> std::hex >> word >> std::dec;
    Check((a.BitmapShareSize() != nullptr) == (weak != 0u) && a.NativeFlags()[1] == word, "direct death weak link");
    ++swaps;
}
void Boundaries() {
    record = "portable boundaries";
    auto bitmap = Generated(0u);
    CMwNod *raw = bitmap.get();
    Check(!CSystemArchiveNod::Duplicate(raw, 1) && raw == bitmap.get(), "unqualified in-place branch rejected");
    CSystemFid childFid; childFid.SetNod(bitmap->Image());
    CClassicBufferMemory buffer; const unsigned char sentinel = 0x5a; buffer.WriteAll(&sentinel, 1u);
    Check(!Codec::WriteMemory(buffer, *bitmap) && buffer.GetActualSize() == 1u && buffer.Data()[0] == sentinel, "external image not inlined");
    Check(!CSystemArchiveNod::Duplicate(raw, 0) && raw == bitmap.get(), "external clone rejected");
    childFid.DetachNod(bitmap->Image());
    bitmap->SetPixelUpdate(CPlugBitmap::PixelUpdate_Shader, nullptr);
    auto *shader = bitmap->ShaderPayload();
    auto *cached = new CPlugShader; childFid.SetNod(cached); shader->SetShader(cached);
    Check(!Codec::WriteMemory(buffer, *bitmap), "external shader FID rejected");
    shader->SetShader(nullptr); Check(!Codec::WriteMemory(buffer, *bitmap), "uncached retained FID rejected");
    bitmap->SetPixelUpdate(CPlugBitmap::PixelUpdate_None, nullptr);
    bitmap->SetPixelUpdate(CPlugBitmap::PixelUpdate_Shader, nullptr);
    // Keep the source pinned while breaking this deliberately invalid owning cycle.
    bitmap->MwAddRef(); shader = bitmap->ShaderPayload();
    Check(shader->SetBitmapToSwap(bitmap.get()) == 1, "native self swap admission");
    Check(!Codec::WriteMemory(buffer, *bitmap), "owning cycle rejected");
    shader->SetBitmapToSwap(nullptr); bitmap->MwForceRef(0u);
    CPlugBitmapShader unowned;
    Check(unowned.SetBitmapToSwap(bitmap.get()) == 0, "missing owner rejected");
    CPlugBitmap empty; raw = &empty;
    Check(!CSystemArchiveNod::Duplicate(raw, 0) && raw == &empty, "null image clone rejected");
}
}

int main(int argc, char **argv) {
    try {
        Require(argc == 3, "expected clone and original-load fixtures");
        std::ifstream inputs(argv[2]), fixture(argv[1]); Require(inputs.good() && fixture.good(), "fixture open");
        std::map<std::string, std::string> archives; std::string line;
        while (std::getline(inputs, line)) {
            if (line.empty() || (line[0] != 'F' && line[0] != 'B')) continue;
            std::istringstream row(line); char tag; u32 id; std::string bytes; row >> tag >> id >> bytes;
            archives[std::string(1, tag) + std::to_string(id)] = bytes;
        }
        while (std::getline(fixture, line)) {
            if (line.empty() || line[0] == '#') continue;
            std::istringstream row(line); char tag; u32 id; row >> tag >> id;
            record = std::string(1, tag) + std::to_string(id);
            if (tag == 'S') SwapRow(row, id); else CloneRow(row, tag, id, archives);
            Require(!row.fail(), "truncated fixture record");
        }
#ifndef BITMAP_CLONE_BASELINE
        Boundaries();
#endif
        std::cout << writes << " native saves, " << clones << " native clones, " << swaps << " swap/lifetime cases, "
                  << boundaries << " clone boundaries, " << checks << " checks, " << failures << " mismatches\n";
        for (const auto &[field, count] : fields) std::cout << field << ": " << count << '\n';
        return failures == 0u ? 0 : 1;
    } catch (const std::exception &error) { std::cerr << error.what() << '\n'; return 1; }
}
