#include "engine/core/classic_buffer.h"
#include "engine/core/func_shader.h"
#include "engine/resources/system_fid_file.h"
#include "engine/resources/system_fids.h"
#include "engine/resources/system_manager_file.h"
#include "format/archive/system_archive_nod.h"
#include "format/materials/shader_node_archive_codec.h"
#include "format/materials/shader_pass_archive_codec.h"
#include "format/materials/shader_requirement_archive_codec.h"

#include <algorithm>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>

namespace {
using Codec = TmnfFormat::ShaderNodeArchiveCodec;
using PassCodec = TmnfFormat::ShaderPassArchiveCodec;
constexpr u32 Shader = 0x09026000u, Pass = 0x09067000u, Layer = 0x09012000u;
constexpr u32 Function = 0x05015000u, End = 0xfacade01u, Null = UINT32_MAX;
unsigned records = 0, checks = 0, mismatches = 0, positiveLoads = 0;
void Check(bool okay, const char *message) {
    ++checks;
    if (!okay) { if (mismatches < 20) std::cerr << "record " << records << ": " << message << '\n'; ++mismatches; }
}
void Word(CClassicBufferMemory &buffer, u32 value) {
    const unsigned char bytes[]{static_cast<unsigned char>(value), static_cast<unsigned char>(value >> 8),
        static_cast<unsigned char>(value >> 16), static_cast<unsigned char>(value >> 24)};
    buffer.WriteAll(bytes, 4);
}
u32 Refs(CMwNod &node) {
    const u32 count = node.MwForceRef(0); node.MwForceRef(count); return count;
}
struct Row {
    std::vector<std::string> fields;
    std::size_t at = 2;
    explicit Row(const std::string &line) {
        std::istringstream input(line); std::string field;
        while (std::getline(input, field, '\t')) fields.push_back(field);
    }
    u32 Next() { return static_cast<u32>(std::stoul(fields.at(at++), nullptr, 16)); }
    void Eq(u32 actual) {
        const u32 expected = Next();
        if (actual != expected && mismatches < 20)
            std::cerr << "field " << at - 1 << ": " << std::hex << actual << " != " << expected << std::dec << '\n';
        Check(actual == expected, "original graph state or lifetime event");
    }
    std::vector<unsigned char> Bytes() {
        const auto &hex = fields.at(at++); std::vector<unsigned char> bytes;
        for (std::size_t i = 0; i < hex.size(); i += 2) bytes.push_back(std::stoul(hex.substr(i, 2), nullptr, 16));
        return bytes;
    }
};
void Chunk(CPlugShaderApply &shader, u32 chunk, std::initializer_list<u32> words) {
    CClassicBufferMemory bytes; for (u32 word : words) Word(bytes, word);
    bytes.Reset(); CSystemArchiveNod archive; archive.SetArchiveBuffer(&bytes);
    Check(Codec::ReadChunk(archive, shader, chunk), "seed through qualified scalar codec");
}
struct Context;
Context *active = nullptr;
void Event(u32 kind, u32 id, CMwNod *pre = nullptr);
struct ObservedPass : CPlugShaderPass {
    u32 id;
    explicit ObservedPass(u32 id) : id(id) {}
    ~ObservedPass() override { Event(2, id, this); }
    static void *operator new(std::size_t size) { return ::operator new(size); }
    static void operator delete(void *pointer);
};
struct ObservedLayer : CPlugBitmapApply {
    u32 id;
    ObservedLayer(u32 id, u32 variant) : id(id) {
        samplerFlags_ = variant & 2 ? 0x205 : 0x605;
        uvState_ = (id - 40) << 15;
        textureOperation_ = variant & 1 ? 1 : 0;
    }
    ~ObservedLayer() override { Event(4, id, this); }
    static void *operator new(std::size_t size) { return ::operator new(size); }
    static void operator delete(void *pointer);
};
struct Context {
    std::array<CFuncShaderLayerUV, 3> functions;
    CPlugShaderApply *shader = new CPlugShaderApply;
    std::array<CMwNod *, 64> nodes{};
    std::array<bool, 64> dead{};
    std::vector<void *> retired;
    std::vector<std::array<u32, 30>> events;
    CClassicBufferMemory *buffer = nullptr;
    u32 variant, passRead = 0, layerRead = 0;
    bool recording = false;
    explicit Context(u32 variant) : variant(variant) {
        active = this;
        for (u32 i = 0; i < 3; ++i) { functions[i].MwForceRef(100); nodes[i + 1] = &functions[i]; }
    }
    ~Context() {
        if (shader) delete shader;
        for (auto *pointer : retired) ::operator delete(pointer);
        active = nullptr;
    }
    u32 Token(const CMwNod *pointer) const {
        if (!pointer) return 0;
        // Allocator reuse must resolve to the still-live object first.
        for (u32 i = 1; i < nodes.size(); ++i) if (!dead[i] && nodes[i] == pointer) return i;
        for (u32 i = 1; i < nodes.size(); ++i) if (nodes[i] == pointer) return i;
        throw std::logic_error("Unknown graph fixture node");
    }
    CMwNod *Node(u32 id) {
        if (id == Null) return nullptr;
        if (id >= nodes.size() || dead[id]) throw std::logic_error("Invalid fixture node");
        if (!nodes[id]) {
            nodes[id] = id < 40 ? static_cast<CMwNod *>(new ObservedPass(id)) : new ObservedLayer(id, variant);
            const u32 refs = (id + variant) % 3;
            nodes[id]->MwForceRef(refs == 0 ? 0 : refs == 1 ? 7 : 100);
        }
        return nodes[id];
    }
    std::array<u32, 24> Snapshot() const {
        std::array<u32, 24> out{}; const auto state = Codec::StateWords(*shader);
        std::copy_n(state.begin(), 4, out.begin()); std::copy_n(state.begin() + 26, 3, out.begin() + 4);
        out[7] = state[29]; out[8] = Token(shader->GetFuncShader());
        for (u32 i = 0; i < 3; ++i) out[9 + i] = Refs(*nodes[i + 1]);
        out[12] = shader->GetPassToRenderCount(); out[13] = std::min(passRead, out[12]);
        for (u32 i = 0; i < out[13]; ++i) out[14 + i] = Token(shader->GetPassToRender(i));
        out[18] = shader->GetBitmapAdrToRenderCount(); out[19] = std::min(layerRead, out[18]);
        for (u32 i = 0; i < out[19]; ++i) out[20 + i] = Token(shader->GetLayer(i));
        return out;
    }
};
void Event(u32 kind, u32 id, CMwNod *pre) {
    if (!active->recording) return;
    std::array<u32, 30> event{kind, id};
    if (pre) {
        event[2] = Refs(*pre);
        if (auto *pass = dynamic_cast<CPlugShaderPass *>(pre)) {
            event[3] = pass->Shader() != nullptr; event[4] = PassCodec::RenderState(*pass);
        } else {
            auto *layer = static_cast<CPlugBitmapApply *>(pre);
            event[3] = layer->Shader() != nullptr; event[4] = layer->SamplerFlags();
        }
    }
    event[5] = active->buffer->GetCurOffset(); const auto state = active->Snapshot();
    std::copy(state.begin(), state.end(), event.begin() + 6); active->events.push_back(event);
}
void ObservedPass::operator delete(void *pointer) {
    const u32 id = active->Token(static_cast<CMwNod *>(pointer));
    active->dead[id] = true; Event(3, id); active->retired.push_back(pointer);
}
void ObservedLayer::operator delete(void *pointer) {
    const u32 id = active->Token(static_cast<CMwNod *>(pointer));
    active->dead[id] = true; Event(5, id); active->retired.push_back(pointer);
}
struct GraphArchive : CSystemArchiveNod {
    Context &context;
    u32 chunk = 0, calls = 0;
    explicit GraphArchive(Context &context) : context(context) {}
    void DoNodPtr(CMwNod *&node) override {
        unsigned long id = Null; ReadNatural(&id, 1, 0);
        const bool pass = chunk < Shader && calls > 0 && calls <= context.shader->GetPassToRenderCount();
        const bool layer = chunk >= Shader;
        if (pass) context.passRead = calls - 1;
        if (layer) context.layerRead = calls;
        Event(1, id == Null ? 0 : id);
        node = context.Node(id);
        if (pass) ++context.passRead;
        if (layer) ++context.layerRead;
        ++calls;
    }
    bool Read(u32 value) { chunk = value; calls = 0; return Codec::ReadChunk(*this, *context.shader, chunk); }
};
void NativeCase(Row &row) {
    const u32 oldCount = row.Next(); row.Next(); row.Next(); const u32 variant = row.Next();
    std::array<u32, 24> initial{}; for (auto &word : initial) word = row.Next();
    const auto payload = row.Bytes(); Context context(variant); GraphArchive archive(context);
    CClassicBufferMemory seed;
    Word(seed, variant % 4 ? variant % 4 : Null); Word(seed, oldCount);
    for (u32 i = 0; i < oldCount; ++i) Word(seed, 10 + i);
    Word(seed, Null); seed.Reset(); context.buffer = &seed; archive.SetArchiveBuffer(&seed);
    Check(archive.Read(0x09002007), "initial archive-owned passes");
    for (u32 i = 0; i < oldCount; ++i) static_cast<CPlugShaderPass *>(context.nodes[10 + i])->AttachShader(context.shader, i);
    context.passRead = oldCount;
    context.shader->Requirement() = TmnfFormat::ShaderRequirementArchiveCodec::Decode({initial[0], initial[1]});
    context.shader->Requirement().SetGeometryDeclarations(initial[2]); context.shader->SetVisibleId(initial[3]);
    Chunk(*context.shader, 0x09026008, {initial[4], initial[5]});
    Chunk(*context.shader, 0x09026004, {initial[6]});
    Check(context.Snapshot() == initial, "exact original graph input state");
    CClassicBufferMemory bytes; bytes.WriteAll(payload.data(), payload.size()); bytes.Reset();
    context.buffer = &bytes; archive.SetArchiveBuffer(&bytes); context.recording = true;
    while (bytes.GetCurOffset() < bytes.GetActualSize()) {
        unsigned long chunk = 0; archive.ReadNatural(&chunk, 1, 0);
        if (!archive.Read(chunk)) { Check(false, "native graph chunk accepted"); return; }
    }
    if (variant & 16u) context.shader->RemovePasses();
    for (auto word : context.Snapshot()) row.Eq(word);
    const u32 liveCount = row.Next(); u32 actualLive = 0;
    for (u32 i = 4; i < 64; ++i) actualLive += context.nodes[i] != nullptr && !context.dead[i];
    Check(actualLive == liveCount, "native live child count");
    for (u32 i = 0; i < liveCount; ++i) {
        const u32 id = row.Next(); auto *node = context.nodes[id];
        row.Eq(Refs(*node));
        if (id < 40) {
            auto *pass = static_cast<CPlugShaderPass *>(node);
            row.Eq(pass->Shader() != nullptr); row.Eq(PassCodec::RenderState(*pass));
        } else {
            auto *layer = static_cast<CPlugBitmapApply *>(node);
            row.Eq(layer->Shader() != nullptr); row.Eq(layer->SamplerFlags());
        }
    }
    delete context.shader; context.shader = nullptr;
    const u32 eventCount = row.Next(); Check(context.events.size() == eventCount, "native destructor/read event count");
    if (context.events.size() != eventCount) return;
    for (const auto &event : context.events) for (u32 word : event) row.Eq(word);
    for (u32 i = 1; i < 4; ++i) row.Eq(Refs(*context.nodes[i]));
    Check(row.at == row.fields.size(), "complete graph fixture consumed");
    for (u32 i = 4; i < 64; ++i) Check(context.nodes[i] == nullptr || context.dead[i], "every archive-owned child destroyed");
}
struct MemoryLoader : CSystemFid::CLoader {
    CClassicBufferMemory bytes;
    mutable u32 opens = 0, closes = 0;
    CClassicBuffer *OpenBuffer(const CSystemFid *, CClassicBuffer::EMode, int) const override {
        ++opens; const_cast<CClassicBufferMemory &>(bytes).Reset(); return const_cast<CClassicBufferMemory *>(&bytes);
    }
    void CloseBuffer(const CSystemFid *, CClassicBuffer *) const override { ++closes; }
    void UpdateFidProps(CSystemFid *) const override {}
    CSystemFid *GetRealFileOnDisk(CSystemFid *fid) const override { return fid; }
};
void PublicLoad(CClassicBufferMemory &body, u32 count, bool compressed, bool positive, u32 flags = 9,
                u32 placeholderLayers = 0) {
    ++records;
    CSystemEngine engine; CSystemEngine::Scope scope(engine); MemoryLoader loader;
    engine.SetLocationDataShortName(CFastStringInt("Data"));
    std::unique_ptr<CSystemFid> owned(engine.GetManagerFile().CreateFidFromArchiveFlags(flags));
    auto *fid = static_cast<CSystemFidFile *>(owned.get()); fid->SetFileName(CFastStringInt("Graph.Gbx"));
    engine.GetLocationData()->AdoptLeave(std::move(owned)); fid->SetVirtualLoader(&loader, 0);
    const unsigned char header[]{'G','B','X',6,0,'B','U',static_cast<unsigned char>(compressed ? 'C' : 'U'),'R'};
    loader.bytes.WriteAll(header, sizeof header);
    for (u32 word : {Shader, 0u, count, 0u}) Word(loader.bytes, word);
    if (compressed) loader.bytes.AddCompressedBlock(body); else loader.bytes.WriteAll(body.Data(), body.GetActualSize());
    CMwNod *raw = nullptr; const bool good = fid->LoadNode(raw); std::unique_ptr<CMwNod> root(raw);
    Check(good == positive, "public graph acceptance/rejection");
    Check(loader.opens == loader.closes && loader.opens == 1, "balanced public graph source");
    if (positive && good) {
        ++positiveLoads; auto *shader = dynamic_cast<CPlugShaderApply *>(raw);
        Check(shader != nullptr && shader->IsDirty(), "public graph native finalization");
        for (u32 i = 0; i < placeholderLayers; ++i) {
            const char name[]{'L', 'a', 'y', 'e', 'r', ' ', static_cast<char>((i + 48u) & 0xffu), '\0'};
            Check(shader->GetLayer(i)->SamplerName() == CMwId::CreateFromLocalName(flags == 1 ? name : "Layer ?"),
                  "public load applies native parameter names only for parameterized FIDs");
            Check(shader->GetLayer(i)->Shader() == shader, "public parameterized layer owner");
        }
        for (u32 i = 0; i < shader->GetPassToRenderCount(); ++i)
            Check(shader->GetPassToRender(i)->Shader() == shader && Refs(*const_cast<CPlugShaderPass *>(shader->GetPassToRender(i))) == 0,
                  "finalization attaches zero-ref archive-owned passes");
        CMwNod *cached = nullptr; Check(fid->LoadNode(cached) && cached == raw && loader.opens == 1, "graph cache identity");
        if (shader->GetPassToRenderCount() != 0) {
            bool rejected = false;
            try { CPlugShader copy(*shader); } catch (const std::logic_error &) { rejected = true; }
            Check(rejected, "unqualified unique graph cloning fails explicitly");
            CPlugShader destination;
            try { destination = *shader; rejected = false; } catch (const std::logic_error &) {}
            Check(rejected && destination.GetPassToRenderCount() == 0, "unique graph assignment preserves destination on rejection");
        }
    } else if (!positive) Check(raw == nullptr && fid->LoadedNode() == nullptr, "failed graph leaves no admitted node");
    root.reset(); fid->SetVirtualLoader(nullptr, 0);
}
void PublicCases() {
    for (u32 compressed = 0; compressed < 2; ++compressed) {
        for (u32 layers : {13u, 260u}) {
            CClassicBufferMemory body; Word(body, Shader + 2); Word(body, layers);
            for (u32 i = 0; i < layers; ++i) {
                for (u32 word : {i + 1u, Layer, 0x0907e007u}) Word(body, word);
                if (i == 0) {
                    Word(body, 3); Word(body, 0x40000000u); Word(body, 7); body.WriteAll("Layer ?", 7);
                } else Word(body, 0x40000001u);
                for (u32 word : {Null, 0x605u, 0u, End}) Word(body, word);
            }
            Word(body, End);
            for (u32 flags : {1u, 9u}) PublicLoad(body, layers + 1, compressed, true, flags, layers);
        }
        for (u32 passes = 0; passes < 4; ++passes) for (u32 layers = 0; layers < 4; ++layers)
            for (u32 function = 0; function < 2; ++function) for (u32 version = 0; version < 3; ++version) {
                CClassicBufferMemory body; u32 next = 1;
                Word(body, 0x0900200e);
                if (function) { Word(body, next++); Word(body, Function); Word(body, End); } else Word(body, Null);
                Word(body, passes);
                u32 firstPass = next;
                for (u32 i = 0; i < passes; ++i) { Word(body, next++); Word(body, Pass); Word(body, End); }
                Word(body, passes ? firstPass : Null); Word(body, 3);
                for (u32 i = 0; i < 3; ++i) Word(body, Null);
                Word(body, Shader + version);
                if (version < 2) { Word(body, 1); Word(body, 0); }
                Word(body, layers);
                for (u32 i = 0; i < layers; ++i) { Word(body, next++); Word(body, Layer); Word(body, End); }
                if (version == 1) Word(body, 0);
                Word(body, End); PublicLoad(body, next, compressed, true);
                PublicLoad(body, next, compressed, true, 1);
            }
        for (u32 invalid = 0; invalid < 15; ++invalid) {
            CClassicBufferMemory body;
            if (invalid == 0) { for (u32 w : {0x09002007u, Null, 1u, Null, Null}) Word(body, w); }
            if (invalid == 1) { for (u32 w : {Shader + 2, 1u, Null}) Word(body, w); }
            if (invalid == 2) { for (u32 w : {0x09002007u, Null, 2u, 1u, Pass, End, 1u, Null}) Word(body, w); }
            if (invalid == 3) { for (u32 w : {Shader + 2, 2u, 1u, Layer, End, 1u}) Word(body, w); }
            if (invalid == 4) { for (u32 w : {0x09002007u, Null, 1u, 1u, Layer, End, Null}) Word(body, w); }
            if (invalid == 5) { for (u32 w : {Shader + 2, 1u, 1u, Pass, End}) Word(body, w); }
            if (invalid == 6) { for (u32 w : {0x09002007u, Null, 1u, 1u, Pass, End, Null, 0x09002007u, Null, 0u, 1u}) Word(body, w); }
            if (invalid == 7) { for (u32 w : {Shader + 2, 1u, 1u, Layer, End, Shader + 2, 0u}) Word(body, w); }
            if (invalid == 8) { for (u32 w : {0x0900200eu, Null, 1u, 1u, Pass, End, Null, 1u, 1u}) Word(body, w); }
            if (invalid == 9) { for (u32 w : {0x09002007u, Null, 1u, 1u, Pass, End, Null,
                    Shader + 2, 1u, 2u, Layer, 0x0907e001u, 1u, 0u, 0u, End}) Word(body, w); }
            if (invalid == 10) { for (u32 w : {0x09002007u, Null, 1u, 0u, Null}) Word(body, w); }
            if (invalid == 11) { for (u32 w : {0x09002007u, Null, 0x10000001u}) Word(body, w); }
            if (invalid == 12) { for (u32 w : {0x09002007u, Null, 0u, 1u, Pass, End}) Word(body, w); }
            if (invalid == 13) { for (u32 w : {0x09002007u, Null, 1u, 1u, Pass, End, Null,
                    0x09002007u, Null, 1u, 1u, Pass, End, Null}) Word(body, w); }
            if (invalid == 14) { for (u32 w : {0x09002007u, Null, 1u, 1u, Pass, End,
                    2u, Layer, 0x0907e001u, 1u, 0u, 0u, End}) Word(body, w); }
            Word(body, End); PublicLoad(body, 3, compressed, false);
        }
        CClassicBufferMemory parameterized;
        for (u32 w : {0x09002007u, Null, 1u, 1u, Pass, End, Null, End}) Word(parameterized, w);
        PublicLoad(parameterized, 2, compressed, true, 1);
        CClassicBufferMemory replaced;
        for (u32 w : {0x0900200eu, 1u, Function, End, 1u, 2u, Pass, End, 2u, 1u, Null,
                Shader + 2, 1u, 3u, Layer, End, 0x09002007u, 4u, Function, End,
                1u, 5u, Pass, End, 5u, End}) Word(replaced, w);
        PublicLoad(replaced, 6, compressed, true);
        for (u32 size = 0; size < replaced.GetActualSize(); ++size) {
            CClassicBufferMemory truncated; truncated.WriteAll(replaced.Data(), size);
            PublicLoad(truncated, 6, compressed, false);
        }
    }
    CPlugShaderPass pass; pass.MwForceRef(100);
    {
        CPlugShader shader; shader.AddPass(&pass);
        Check(Refs(pass) == 101 && pass.Shader() == &shader, "legacy public AddPass retains reference ownership");
        { CPlugShader copy(shader); Check(Refs(pass) == 102, "legacy reference-only shader copy remains available"); }
        shader.RemovePasses(); Check(Refs(pass) == 100, "legacy RemovePasses releases, not deletes, shared pass");
    }
}
}
int main(int argc, char **argv) {
    if (argc != 2 && argc != 3) return 2;
    std::ifstream input(argv[1]); Check(input.good(), "original graph trace exists"); std::string line;
    while (std::getline(input, line)) {
        if (line.empty() || line[0] == '#') continue;
        if (argc == 2) { ++records; Row row(line); NativeCase(row); }
    }
    PublicCases();
    std::cout << records << " records, " << checks << " checks, " << mismatches << " mismatches, "
              << positiveLoads << " successful public graph loads\n";
    return mismatches ? 1 : 0;
}
