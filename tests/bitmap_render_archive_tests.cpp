#include "format/materials/bitmap_render_archive_codec.h"
#include "format/materials/bitmap_archive_codec.h"
#include "format/archive/system_archive_node_codec.h"
#include "format/archive/system_archive_nod.h"
#include "format/archive/archive_class_ids.h"
#include "engine/core/classic_buffer.h"
#include "engine/rendering/plug_bitmap.h"
#include "engine/resources/system_fid_memory.h"

#include <cstring>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <stdexcept>

namespace {
using Codec = TmnfFormat::BitmapRenderArchiveCodec;
using Bytes = std::vector<unsigned char>;
std::size_t checks = 0u, failures = 0u, chunks = 0u, samples = 0u, graphs = 0u;
std::string record;
std::map<std::string, std::size_t> fields;
void Check(bool value, const char *field) {
    ++checks;
    if (!value) {
        ++fields[field];
        if (++failures <= 16u) std::cerr << record << ": " << field << '\n';
    }
}
void Require(bool value, const char *field) { if (!value) throw std::runtime_error(record + ": " + field); }
u32 Refs(CMwNod &node) { const u32 value = node.MwForceRef(1u); node.MwForceRef(value); return value; }
float Float(u32 bits) { float result; std::memcpy(&result, &bits, 4u); return result; }
u32 Bits(float value) { u32 result; std::memcpy(&result, &value, 4u); return result; }
Bytes Hex(const std::string &text) {
    if (text == "-") return {};
    Require(text.size() % 2u == 0u, "odd hex extent");
    Bytes result;
    for (std::size_t i = 0; i < text.size(); i += 2u) result.push_back(std::stoul(text.substr(i, 2u), nullptr, 16));
    return result;
}
void Equal(const CClassicBufferMemory &buffer, const std::string &text, const char *field) {
    const auto bytes = Hex(text);
    Check(buffer.GetActualSize() == bytes.size(), field);
    if (buffer.GetActualSize() == bytes.size())
        for (std::size_t i = 0; i < bytes.size(); ++i) Check(buffer.Data()[i] == bytes[i], field);
}
void Word(Bytes &bytes, u32 value) { for (unsigned i = 0; i < 4u; ++i) bytes.push_back(value >> (8u * i)); }
struct Nodes {
    std::array<CMwNodRef<CPlugBitmap>, 4> nodes;
    Nodes() {
        for (std::size_t i = 0; i < nodes.size(); ++i) {
            auto *bitmap = new CPlugBitmap; auto *image = new CPlugFileGen;
            image->GenPixels(8u, 8u, 4u, 0u, 1u);
            for (std::size_t j = 0; j < image->PixelBytes().size(); ++j) image->PixelData()[j] = j * 19u + i * 31u + 13u;
            bitmap->SetImage(image); nodes[i].MwSetNod(bitmap);
        }
    }
    u32 Identity(CMwNod *node) const {
        if (node == nullptr) return 0xffffffffu;
        for (u32 i = 0; i < nodes.size(); ++i) if (node == nodes[i].Get()) return i;
        throw std::runtime_error("unknown node reference");
    }
};
struct Archive : CClassicArchive {
    Nodes &nodes;
    explicit Archive(Nodes &value) : nodes(value) { SetMemoryArchive(true); }
    void DoNodPtr(CMwNod *&node) override {
        unsigned long id = IsWriting() ? nodes.Identity(node) : 0u;
        DoNatural(&id, 1u, 0);
        if (!Good()) return;
        if (id != 0xffffffffu && id >= nodes.nodes.size()) { Fail(); return; }
        if (!IsWriting()) node = id == 0xffffffffu ? nullptr : nodes.nodes[id].Get();
    }
};
std::unique_ptr<CPlugBitmapRender> Render(u32 kind) {
    if (kind == 1u) return std::make_unique<CPlugBitmapRenderWater>();
    if (kind == 2u) return std::make_unique<CPlugBitmapRenderCubeMap>();
    if (kind == 3u) return std::make_unique<CPlugBitmapRenderCamera>();
    if (kind == 4u) return std::make_unique<CPlugBitmapRenderHemisphere>();
    if (kind == 5u) return std::make_unique<CPlugBitmapRenderLightOcc>();
    if (kind == 6u) return std::make_unique<CPlugBitmapRenderSub>();
    return std::make_unique<CPlugBitmapRender>();
}
bool Read(CPlugBitmapRender &render, Nodes &nodes, const Bytes &bytes) {
    CClassicBufferMemory buffer; buffer.WriteAll(bytes.data(), bytes.size()); buffer.Reset();
    Archive archive(nodes); archive.SetArchiveBuffer(&buffer);
    while (archive.Good() && buffer.GetCurOffset() < buffer.GetActualSize()) {
        unsigned long chunk = 0u; archive.ReadNatural(&chunk, 1u, 0);
        if (!Codec::ArchiveChunk(archive, render, chunk)) return false;
    }
    return archive.Good() && buffer.GetCurOffset() == buffer.GetActualSize();
}
void State(std::istringstream &row, CPlugBitmapRender &render, Nodes &nodes) {
    char tag; std::string expected; row >> tag >> expected; Require(tag == 'S', "state marker");
    CClassicBufferMemory buffer; Archive archive(nodes); archive.SetArchiveBuffer(&buffer); archive.SetWriting(true);
    for (u32 chunk : Codec::CurrentChunks(render)) Require(Codec::ArchiveChunk(archive, render, chunk), "current chunk write");
    Equal(buffer, expected, "native render state bytes");
    const auto state = Hex(expected);
    Require(state.size() >= 12u, "native render control extent");
    u32 control = 0u;
    for (u32 i = 0; i < 4u; ++i) control |= u32(state[8u + i]) << (8u * i);
    Check(render.ShaderControl() == control, "native render shader control word");
    for (auto *node : Codec::References(render)) { u32 id; row >> std::hex >> id >> std::dec; Check(nodes.Identity(node) == id, "stored reference identity"); }
    for (auto &node : nodes.nodes) { u32 refs; row >> refs; Check(Refs(*node) == refs, "owned reference count"); }
}
void ChunkRow(std::istringstream &row) {
    u32 kind; std::string input; row >> kind >> input; Nodes nodes; auto render = Render(kind);
    Require(Read(*render, nodes, Hex(input)), "seed archive"); State(row, *render, nodes);
    char tag; row >> tag >> input; Require(tag == 'I', "input marker");
    Require(Read(*render, nodes, Hex(input)), "legacy/current chunk read"); State(row, *render, nodes);
    render->OnNodLoaded(); State(row, *render, nodes); render.reset();
    for (auto &node : nodes.nodes) { u32 refs; row >> refs; Check(Refs(*node) == refs, "destructor releases reference"); }
    ++chunks;
}
void SampleState(std::istringstream &row, CPlugBitmapRender &render, CPlugBitmap &bitmap) {
    u32 color, u, v, hasBitmap, flags, refs, width, height, kind, imageRefs, counter;
    row >> std::hex >> color >> u >> v >> std::dec >> hasBitmap >> std::hex >> flags >> std::dec
        >> refs >> width >> height >> kind >> imageRefs >> counter;
    auto *image = dynamic_cast<CPlugFileGen *>(bitmap.Image()); Require(image != nullptr, "generated image");
    const auto uv = render.ClearUV();
    Check(render.ClearColor() == color, "sampled native color");
    Check(Bits(uv.x) == u && Bits(uv.y) == v, "raw clamped UV");
    Check((render.ClearBitmap() != nullptr) == (hasBitmap != 0u), "clear pointer state");
    Check(bitmap.NativeFlags()[0] == flags, "clear bitmap flags");
    Check(Refs(bitmap) == refs && Refs(*image) == imageRefs, "sample reference counts");
    Check(image->Width() == width && image->Height() == height && image->GeneratorKind() == kind, "replacement/regeneration identity");
    Check(CPlugFileImg::s_EnableLoadTexels == counter, "texel counter restored");
}
void SampleRow(std::istringstream &row) {
    u32 mode, width, height, u, v; row >> mode >> width >> height >> std::hex >> u >> v >> std::dec;
    CMwNodRef<CPlugBitmap> bitmap(new CPlugBitmap); auto *image = new CPlugFileGen;
    image->GenPixels(width, height, mode == 1u ? 3u : 4u, mode == 2u ? 1u : 0u, 1u);
    for (std::size_t i = 0; i < image->PixelBytes().size(); ++i) image->PixelData()[i] = i * 37u + 11u;
    if (mode == 3u) { image->GenChecker(7u); image->DeletePixels(); }
    if (mode == 4u) image->GenChecker(8u);
    bitmap->SetImage(image); const GmVec2 uv{Float(u), Float(v)};
    {
        CPlugBitmapRender render; render.BitmapClearSet(bitmap.Get(), uv); SampleState(row, render, *bitmap);
        int result; row >> result; Check(render.BitmapClearSetUV(uv) == result, "sample return value"); SampleState(row, render, *bitmap);
        render.BitmapClearSet(nullptr, uv); SampleState(row, render, *bitmap);
    }
    u32 refs; row >> refs; Check(Refs(*bitmap) == refs, "sample destructor lifetime"); ++samples;
}
void GraphRow(std::istringstream &row) {
    u32 n, kind; std::string seed, before, after, clone; row >> n >> kind >> seed >> before >> after >> clone;
    Nodes nodes; auto render = Render(kind); Require(Read(*render, nodes, Hex(seed)), "graph seed");
    auto bitmap = std::make_unique<CPlugBitmap>(); auto *image = new CPlugFileGen;
    image->GenPixels(4u, 4u, 4u, 0u, 1u);
    for (std::size_t i = 0; i < image->PixelBytes().size(); ++i) image->PixelData()[i] = i * 17u + n;
    bitmap->SetImage(image); bitmap->SetPixelUpdate(CPlugBitmap::PixelUpdate_Render, render.release());
    CClassicBufferMemory buffer;
    Require(TmnfFormat::BitmapArchiveCodec::WriteMemory(buffer, *bitmap), "render graph save");
    Equal(buffer, before, "native render GBX bytes");
    CMwNod *copy = bitmap.get(); Require(CSystemArchiveNod::Duplicate(copy, 0), "public render graph clone");
    std::unique_ptr<CMwNod> owner(copy); auto *cloned = dynamic_cast<CPlugBitmap *>(copy);
    Require(cloned != nullptr && cloned != bitmap.get(), "clone identity");
    Check(Refs(*cloned) == 0u && cloned->fid == nullptr, "clone root lifetime");
    Require(TmnfFormat::BitmapArchiveCodec::WriteMemory(buffer, *bitmap), "source resave"); Equal(buffer, after, "native source after clone");
    Require(TmnfFormat::BitmapArchiveCodec::WriteMemory(buffer, *cloned), "clone save"); Equal(buffer, clone, "native cloned render GBX bytes");
    if (kind == 1u) {
        const auto refs = Codec::References(*cloned->RenderPayload());
        Check(refs[2] == nullptr && refs[3] == nullptr, "read-only water references not cloned");
    }
    ++graphs;
}
void Boundaries() {
    record = "portable boundaries"; Nodes nodes;
    for (u32 kind = 0u; kind < 7u; ++kind) {
        auto render = Render(kind);
        Check((TmnfFormat::SystemArchiveNodeCodec::Create(render->GetMwClassId()) != nullptr) == (kind != 0u), "native factory admission");
        for (u32 chunk : Codec::CurrentChunks(*render)) {
            CClassicBufferMemory buffer; Archive writer(nodes); writer.SetArchiveBuffer(&buffer); writer.SetWriting(true);
            Require(Codec::ArchiveChunk(writer, *render, chunk), "boundary seed write");
            for (unsigned long size = 0u; size < buffer.GetActualSize(); ++size) {
                Bytes input; Word(input, chunk); input.insert(input.end(), buffer.Data(), buffer.Data() + size);
                auto target = Render(kind); Check(!Read(*target, nodes, input), "truncated payload rejected");
            }
        }
        for (u32 chunk : {0x09089000u, 0x09058000u}) {
            CClassicBufferMemory buffer; Archive writer(nodes); writer.SetArchiveBuffer(&buffer); writer.SetWriting(true);
            Check(!Codec::ArchiveChunk(writer, *render, chunk), "legacy provider chunk not writable");
        }
        for (u32 other = 1u; other < 7u; ++other) if (kind != other) {
            const auto foreign = Render(other);
            Check(!Codec::IsChunk(*render, Codec::CurrentChunks(*foreign).back()), "foreign provider chunk rejected");
        }
        for (u32 marker : {0u, 0x534b4950u}) for (u32 size : {0u, 7u, 9u, 0xffffffffu}) {
            Bytes input; Word(input, marker); Word(input, size); Word(input, 0u); Word(input, 1u);
            CClassicBufferMemory buffer; buffer.WriteAll(input.data(), input.size()); buffer.Reset();
            Archive reader(nodes); reader.SetArchiveBuffer(&buffer);
            Check(!Codec::FramedChunk(reader, *render, 0x09086008u), "bad SKIP envelope rejected");
        }
    }
    for (u32 layout : {2u, 3u, 0xffffffffu}) {
        auto render = Render(4u); Bytes input; Word(input, 0x09058001u); Word(input, layout);
        for (u32 i = 0u; i < 8u; ++i) Word(input, 0u);
        Check(!Read(*render, nodes, input), "unproven hemisphere layout rejected");
    }
    for (u32 marker : {0u, 0x534b4950u}) for (u32 size : {0u, 3u, 5u, 0xffffffffu}) {
        Bytes input; Word(input, marker); Word(input, size); Word(input, 0u);
        CClassicBufferMemory buffer; buffer.WriteAll(input.data(), input.size()); buffer.Reset();
        Archive reader(nodes); reader.SetArchiveBuffer(&buffer); CPlugBitmapRenderCamera camera;
        Check(!Codec::FramedChunk(reader, camera, 0x09089001u), "camera SKIP envelope exact extent");
    }
    CPlugBitmapRender render; const auto color = render.ClearColor();
    Check(!render.BitmapClearSetUV({1.0f, 1.0f}) && render.ClearColor() == color, "null clear no-op");
    CPlugBitmapRenderScene3d unsupported;
    CPlugBitmap bitmap; auto *image = new CPlugFileGen; image->GenChecker(7u); bitmap.SetImage(image);
    // Keep the stack object pinned while exercising unsupported-subclass admission.
    unsupported.MwAddRef(); bitmap.SetPixelUpdate(CPlugBitmap::PixelUpdate_Render, &unsupported);
    CClassicBufferMemory output;
    Check(!TmnfFormat::BitmapArchiveCodec::WriteMemory(output, bitmap), "unported subclass rejected");
    bitmap.SetPixelUpdate(CPlugBitmap::PixelUpdate_None, nullptr); unsupported.MwForceRef(0u);
    const auto readBody = [](const Bytes &body, u32 nodeCount) {
        Bytes bytes{'G', 'B', 'X', 6u, 0u, 'B', 'U', 'U', 'R'};
        Word(bytes, TMNF_CLASS_CPlugBitmapRenderWater); Word(bytes, 0u); Word(bytes, nodeCount); Word(bytes, 0u);
        bytes.insert(bytes.end(), body.begin(), body.end());
        CClassicBufferMemory buffer; buffer.WriteAll(bytes.data(), bytes.size()); buffer.Reset();
        CSystemFidMemory fid; CSystemArchiveNod archive(&fid, CSystemArchiveNod::Archive_Default); archive.SetArchiveBuffer(&buffer);
        CPlugBitmapRenderWater root; CMwNod *node = &root;
        return archive.DoLoadHeader() && archive.DoLoadRef() && archive.DoLoadBody(node);
    };
    Bytes cycle; Word(cycle, 0x0908600cu); Word(cycle, 0u); Word(cycle, 0xfacade01u);
    Check(!readBody(cycle, 1u), "render owning back-edge rejected");
    Bytes expired;
    for (u32 word : {0x0908600cu, 1u, 0x09088000u, 0xfacade01u,
                     0x0908600cu, 0xffffffffu, 0x0908600cu, 1u, 0xfacade01u}) Word(expired, word);
    Check(!readBody(expired, 2u), "expired render alias rejected");
}
}

int main(int argc, char **argv) {
    try {
        Require(argc == 2 || argc == 3, "expected native fixtures");
        for (int fixture = 1; fixture < argc; ++fixture) {
            std::ifstream input(argv[fixture]); Require(input.good(), "fixture open");
            std::string line;
            while (std::getline(input, line)) {
                if (line.empty() || line[0] == '#') continue;
                std::istringstream row(line); char tag; u32 id; row >> tag >> id; record = std::string(1, tag) + std::to_string(id);
                if (tag == 'D') ChunkRow(row); else if (tag == 'P') SampleRow(row); else if (tag == 'G') GraphRow(row); else Require(false, "unknown record");
                Require(!row.fail(), "truncated fixture"); std::string extra; Require(!(row >> extra), "trailing fixture tokens");
            }
            Check(chunks == (fixture == 1 ? 3712u : 6016u) && samples == 3380u &&
                  graphs == (fixture == 1 ? 128u : 256u), "fixture coverage");
        }
        Boundaries();
        std::cout << chunks << " chunk transitions, " << samples << " clear-sampling cases, " << graphs << " render graphs, "
                  << checks << " checks, " << failures << " mismatches\n";
        for (const auto &[field, count] : fields) std::cout << field << ": " << count << '\n';
        return failures == 0u ? 0 : 1;
    } catch (const std::exception &error) { std::cerr << error.what() << '\n'; return 1; }
}
