#include "engine/core/classic_buffer.h"
#include "engine/resources/system_fid_file.h"
#include "engine/resources/system_fids.h"
#include "engine/resources/system_manager_file.h"
#include "format/archive/system_archive_nod.h"
#include "format/materials/shader_node_archive_codec.h"

#include <fstream>
#include <functional>
#include <iostream>
#include <sstream>
#include <stdexcept>

namespace {
using Codec = TmnfFormat::ShaderNodeArchiveCodec;
constexpr u32 Shader = 0x09026000u, CustomChunk = 0x0900200eu, End = 0xfacade01u, Null = UINT32_MAX;
unsigned checks = 0;
unsigned publicLoads = 0;
void Check(bool condition, const char *message) {
    ++checks;
    if (!condition) throw std::runtime_error(message);
}
u32 Refs(CMwNod &node) {
    const u32 count = node.MwForceRef(0); node.MwForceRef(count); return count;
}
void Word(CClassicBufferMemory &buffer, u32 value) {
    const unsigned char bytes[]{static_cast<unsigned char>(value), static_cast<unsigned char>(value >> 8u),
        static_cast<unsigned char>(value >> 16u), static_cast<unsigned char>(value >> 24u)};
    Check(buffer.WriteAll(bytes, 4), "fixture bytes");
}
struct Context {
    std::array<CPlugShaderApply, 4> children;
    std::unique_ptr<CPlugShaderApply> shader = std::make_unique<CPlugShaderApply>();
    std::vector<std::array<u32, 15>> events;
    bool recording = false;
    Context() { for (auto &child : children) child.MwForceRef(100); }
    u32 Token(const CPlugShader *pointer) const {
        if (!pointer) return 0;
        for (u32 i = 0; i < children.size(); ++i) if (pointer == &children[i]) return i + 1u;
        throw std::logic_error("Unknown custom reference");
    }
    std::array<u32, 14> Snapshot() {
        std::array<u32, 14> words{shader->HasCustomShaders(), shader->CustomShaderCreationMask()};
        for (u32 i = 0; i < 6; ++i) words[2 + i] = Token(shader->CustomShader(i));
        for (u32 i = 0; i < children.size(); ++i) words[8 + i] = Refs(children[i]);
        const auto state = Codec::StateWords(*shader); words[12] = state[0]; words[13] = state[1];
        return words;
    }
};
struct Archive : CSystemArchiveNod {
    Context &context;
    explicit Archive(Context &context) : context(context) {}
    void DoNodPtr(CMwNod *&node) override {
        unsigned long id = 0; ReadNatural(&id, 1, 0); Check(Good() && id <= 4, "custom node token");
        if (context.recording) {
            std::array<u32, 15> event{static_cast<u32>(ArchiveBuffer()->GetCurOffset())};
            const auto state = context.Snapshot(); std::copy(state.begin(), state.end(), event.begin() + 1);
            context.events.push_back(event);
        }
        node = id ? &context.children[id - 1u] : nullptr;
    }
    void Chunk(u32 count, u32 variant) {
        CClassicBufferMemory bytes;
        for (u32 value : {0u, 0u, 0u, count}) Word(bytes, value);
        for (u32 i = 0; i < count; ++i) Word(bytes, variant & (1u << i) ? 1u + (i + variant) % 4u : 0u);
        bytes.Reset(); SetArchiveBuffer(&bytes);
        Check(Codec::ReadChunk(*this, *context.shader, 0x0900200eu), "custom reference archive");
        Check(bytes.GetCurOffset() == bytes.GetActualSize(), "custom archive cursor");
        ClearArchiveBuffer();
    }
};
struct Row {
    std::istringstream input;
    char tag = 0;
    explicit Row(const std::string &line) : input(line) { input >> tag >> std::hex; }
    u32 Next() { u32 value = 0; Check(bool(input >> value), "fixture field"); return value; }
    void Equal(u32 value) { Check(Next() == value, "native custom reference state/event"); }
};
void NativeCase(Row &row) {
    row.Next(); const u32 old = row.Next(), count = row.Next(), variant = row.Next();
    Context context; Archive archive(context); archive.Chunk(old, variant ^ 63u);
    for (u32 value : context.Snapshot()) row.Equal(value);
    context.recording = true; archive.Chunk(count, variant);
    for (u32 value : context.Snapshot()) row.Equal(value);
    row.Equal(context.events.size());
    for (const auto &event : context.events) for (u32 value : event) row.Equal(value);
    Check(context.shader->CustomShader(6) == nullptr && context.shader->CustomShader(UINT32_MAX) == nullptr,
          "out-of-range custom path");
    context.shader.reset();
    for (auto &child : context.children) row.Equal(Refs(child));
    std::string trailing; Check(!(row.input >> trailing), "unconsumed custom fixture");
}
struct LifetimeContext;
LifetimeContext *active = nullptr;
void Event(u32 kind, u32 id);
struct ObservedShader : CPlugShaderApply {
    u32 id;
    explicit ObservedShader(u32 id) : id(id) {}
    ~ObservedShader() override { Event(1, id); }
    static void *operator new(std::size_t size) { return ::operator new(size); }
    static void operator delete(void *pointer);
};
struct LifetimeContext {
    CPlugShaderApply *shader = new CPlugShaderApply;
    std::array<ObservedShader *, 4> children{};
    std::array<bool, 4> dead{};
    std::vector<void *> retired;
    std::vector<std::array<u32, 15>> events;
    CClassicBufferMemory *buffer = nullptr;
    bool recording = true;
    explicit LifetimeContext(u32 mask) {
        active = this;
        for (u32 i = 0; i < children.size(); ++i) {
            children[i] = new ObservedShader(i + 1); children[i]->MwForceRef(mask & (1u << i) ? 100 : 0);
        }
    }
    ~LifetimeContext() {
        recording = false; delete shader;
        for (u32 i = 0; i < children.size(); ++i) if (!dead[i]) delete children[i];
        for (auto *pointer : retired) ::operator delete(pointer);
        active = nullptr;
    }
    u32 Token(const CPlugShader *pointer) const {
        if (!pointer) return 0;
        for (u32 i = 0; i < children.size(); ++i) if (children[i] == pointer) return i + 1;
        throw std::logic_error("Unknown lifetime reference");
    }
    std::array<u32, 12> Snapshot() const {
        // During child destruction only the parent's base shader is alive.
        const CPlugShader *base = shader;
        std::array<u32, 12> words{base->HasCustomShaders(), base->CustomShaderCreationMask()};
        for (u32 i = 0; i < 6; ++i) words[2 + i] = Token(base->CustomShader(i));
        for (u32 i = 0; i < children.size(); ++i) words[8 + i] = dead[i] ? 0 : Refs(*children[i]);
        return words;
    }
};
void Event(u32 kind, u32 id) {
    if (!active->recording) return;
    std::array<u32, 15> words{kind, id, static_cast<u32>(active->buffer->GetCurOffset())};
    const auto state = active->Snapshot(); std::copy(state.begin(), state.end(), words.begin() + 3);
    active->events.push_back(words);
}
void ObservedShader::operator delete(void *pointer) {
    const u32 id = active->Token(static_cast<CPlugShader *>(pointer));
    active->dead[id - 1] = true; Event(2, id); active->retired.push_back(pointer);
}
struct LifetimeArchive : CSystemArchiveNod {
    LifetimeContext &context;
    CClassicBufferMemory bytes;
    explicit LifetimeArchive(LifetimeContext &context) : context(context) { context.buffer = &bytes; }
    void DoNodPtr(CMwNod *&node) override {
        unsigned long id = 0; ReadNatural(&id, 1, 0); Check(Good() && id <= 4, "lifetime token");
        Check(id == 0 || !context.dead[id - 1], "no stale lifetime input");
        node = id ? context.children[id - 1] : nullptr;
    }
    void Chunk(std::initializer_list<u32> ids) {
        bytes.Reset();
        for (u32 word : {0u, 0u, 0u, static_cast<u32>(ids.size())}) Word(bytes, word);
        for (u32 id : ids) Word(bytes, id);
        bytes.Reset(); SetArchiveBuffer(&bytes);
        Check(Codec::ReadChunk(*this, *context.shader, CustomChunk), "lifetime archive");
    }
};
void NativeLifetime(Row &row) {
    row.Next(); const u32 mode = row.Next(), mask = row.Next();
    LifetimeContext context(mask); LifetimeArchive archive(context); archive.Chunk({1, 2, 3, 4});
    for (u32 word : context.Snapshot()) row.Equal(word);
    if (mode == 1) archive.Chunk({});
    if (mode == 2) archive.Chunk({0, 0});
    if (mode == 3) archive.Chunk({4, 3});
    if (mode == 4) archive.Chunk({1, 2});
    if (mode == 5) archive.Chunk({1, 2, 3, 4, 1, 2});
    for (u32 word : context.Snapshot()) row.Equal(word);
    delete context.shader; context.shader = nullptr;
    row.Equal(context.events.size());
    for (const auto &event : context.events) for (u32 word : event) row.Equal(word);
    for (u32 i = 0; i < context.children.size(); ++i) row.Equal(context.dead[i] ? 0 : Refs(*context.children[i]));
    std::string trailing; Check(!(row.input >> trailing), "unconsumed lifetime fixture");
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
void Header(CClassicBufferMemory &bytes, bool compressed, u32 count, bool external = false) {
    const unsigned char header[]{'G', 'B', 'X', 6, 0, 'B', 'U', static_cast<unsigned char>(compressed ? 'C' : 'U'), 'R'};
    Check(bytes.WriteAll(header, sizeof header), "GBX header");
    for (u32 word : {Shader, 0u, count, external ? 1u : 0u}) Word(bytes, word);
}
void StartCustom(CClassicBufferMemory &body, u32 count) {
    for (u32 word : {CustomChunk, Null, 0u, Null, count}) Word(body, word);
}
using Inspect = std::function<void(CPlugShaderApply &)>;
void PublicLoad(CClassicBufferMemory &body, u32 count, bool compressed, bool positive,
                const Inspect &inspect = {}, int external = -1) {
    ++publicLoads;
    CSystemEngine engine; CSystemEngine::Scope scope(engine); MemoryLoader loader, childLoader;
    engine.SetLocationDataShortName(CFastStringInt("Data"));
    const auto makeFid = [&](const char *name, MemoryLoader &source) {
        std::unique_ptr<CSystemFid> owned(engine.GetManagerFile().CreateFidFromArchiveFlags(9));
        auto *fid = static_cast<CSystemFidFile *>(owned.get()); fid->SetFileName(CFastStringInt(name));
        engine.GetLocationData()->AdoptLeave(std::move(owned)); fid->SetVirtualLoader(&source, 0); return fid;
    };
    auto *fid = makeFid("Custom.Gbx", loader);
    CSystemFidFile *childFid = nullptr;
    if (external >= 0) {
        childFid = makeFid("Child.Gbx", childLoader); Header(childLoader.bytes, false, 1); Word(childLoader.bytes, End);
    }
    Header(loader.bytes, compressed, count, external >= 0);
    if (external >= 0) {
        for (u32 word : {0u, 0u, 9u, 9u}) Word(loader.bytes, word);
        Check(loader.bytes.WriteAll("Child.Gbx", 9), "external custom filename");
        for (u32 word : {1u, static_cast<u32>(external), 0u}) Word(loader.bytes, word);
    }
    if (compressed) loader.bytes.AddCompressedBlock(body); else loader.bytes.WriteAll(body.Data(), body.GetActualSize());
    CMwNod *raw = nullptr; const bool loaded = fid->LoadNode(raw); std::unique_ptr<CMwNod> root(raw);
    if (loaded != positive) std::cerr << "public case " << publicLoads << " compressed=" << compressed
                                    << " external=" << external << " expected=" << positive << '\n';
    Check(loaded == positive, "public custom graph acceptance");
    Check(loader.opens == 1 && loader.closes == 1, "balanced custom graph source");
    if (positive) {
        auto *shader = dynamic_cast<CPlugShaderApply *>(raw); Check(shader != nullptr, "public typed custom graph");
        CMwNod *cached = nullptr; Check(fid->LoadNode(cached) && cached == raw && loader.opens == 1, "custom graph cache identity");
        if (inspect) inspect(*shader);
    } else Check(raw == nullptr && fid->LoadedNode() == nullptr, "no admitted failed custom graph");
    root.reset(); fid->SetVirtualLoader(nullptr, 0);
    if (childFid) {
        const u32 expectedOpens = external == 0 ? 1u : 0u;
        Check(childLoader.opens == expectedOpens && childLoader.closes == expectedOpens && childFid->LoadedNode() == nullptr,
              "external custom child lifetime and balanced source");
        childFid->SetVirtualLoader(nullptr, 0);
    }
}
void CrossFileCycle(bool compressed) {
    ++publicLoads;
    std::array<MemoryLoader, 2> loaders;
    CSystemEngine engine; CSystemEngine::Scope scope(engine);
    engine.SetLocationDataShortName(CFastStringInt("Data"));
    std::array<CSystemFidFile *, 2> fids{};
    for (u32 i = 0; i < fids.size(); ++i) {
        std::unique_ptr<CSystemFid> owned(engine.GetManagerFile().CreateFidFromArchiveFlags(9));
        fids[i] = static_cast<CSystemFidFile *>(owned.get());
        fids[i]->SetFileName(CFastStringInt(i ? "RootB.Gbx" : "RootA.Gbx"));
        engine.GetLocationData()->AdoptLeave(std::move(owned)); fids[i]->SetVirtualLoader(&loaders[i], 0);
        auto &bytes = loaders[i].bytes; Header(bytes, compressed, 2, true);
        for (u32 word : {0u, 0u, 9u, 9u}) Word(bytes, word);
        Check(bytes.WriteAll(i ? "RootA.Gbx" : "RootB.Gbx", 9), "cyclic external filename");
        for (u32 word : {1u, 0u, 0u}) Word(bytes, word);
        CClassicBufferMemory body; StartCustom(body, 1); Word(body, 1); Word(body, End);
        if (compressed) bytes.AddCompressedBlock(body); else bytes.WriteAll(body.Data(), body.GetActualSize());
    }
    CMwNod *raw = nullptr;
    Check(!fids[0]->LoadNode(raw) && raw == nullptr, "unfinished cross-file custom cycle rejected");
    for (u32 i = 0; i < fids.size(); ++i) {
        Check(fids[i]->LoadedNode() == nullptr && loaders[i].opens == loaders[i].closes && loaders[i].opens == 1,
              "cyclic load cleanup and balanced sources");
        fids[i]->SetVirtualLoader(nullptr, 0);
    }
}
void PublicCases() {
    for (bool compressed : {false, true}) {
        for (u32 count = 0; count <= 6; ++count) for (bool shared : {false, true}) {
            CClassicBufferMemory body; StartCustom(body, count);
            for (u32 i = 0; i < count; ++i) {
                Word(body, shared ? 1u : i + 1u);
                if (!shared || i == 0) { Word(body, Shader); Word(body, End); }
            }
            Word(body, End);
            PublicLoad(body, shared && count ? 2 : count + 1, compressed, true, [&](auto &shader) {
                Check(shader.HasCustomShaders() == (count != 0), "custom container presence");
                for (u32 i = 0; i < count; ++i)
                    Check(shader.CustomShader(i) && Refs(*shader.CustomShader(i)) == (shared ? count : 1), "custom alias retains per slot");
                for (u32 i = count; i < 6; ++i) Check(!shader.CustomShader(i), "null custom tail");
                if (count) {
                    bool rejected = false; try { CPlugShader copy(shader); } catch (const std::logic_error &) { rejected = true; }
                    Check(rejected, "nonempty custom copy fails explicitly");
                    CPlugShader empty;
                    rejected = false; try { empty = shader; } catch (const std::logic_error &) { rejected = true; }
                    Check(rejected && !empty.HasCustomShaders(), "custom copy rejection preserves destination");
                    rejected = false; try { static_cast<CPlugShader &>(shader) = empty; } catch (const std::logic_error &) { rejected = true; }
                    Check(rejected && shader.CustomShader(0), "owned custom destination rejects assignment");
                }
            });
        }
        for (u32 mode = 0; mode < 10; ++mode) {
            CClassicBufferMemory body; StartCustom(body, 2);
            for (u32 word : {1u, Shader, End, 2u, Shader, End}) Word(body, word);
            if (mode == 0 || mode == 1) { StartCustom(body, 1); Word(body, mode == 0 ? Null : 2u); }
            if (mode == 2 || mode == 3) StartCustom(body, 0);
            if (mode == 3 || mode == 4) { StartCustom(body, 1); Word(body, mode == 3 ? 1u : 0u); }
            if (mode == 5) { StartCustom(body, 1); Word(body, 3); Word(body, 0x09067000u); Word(body, End); }
            if (mode == 6) StartCustom(body, 7);
            if (mode == 7) { StartCustom(body, 1); Word(body, Null); StartCustom(body, 1); Word(body, 1); }
            if (mode == 8) {
                StartCustom(body, 1); Word(body, 3); Word(body, Shader);
                StartCustom(body, 1); Word(body, 0); Word(body, End);
            }
            if (mode == 9) { StartCustom(body, 1); Word(body, 3); Word(body, Shader); Word(body, End); }
            Word(body, End);
            PublicLoad(body, 4, compressed, mode < 3 || mode == 9, [&](auto &shader) {
                Check(shader.HasCustomShaders() == (mode != 2), "replacement container");
                if (mode != 2) {
                    Check(shader.CustomShader(1) && Refs(*shader.CustomShader(1)) == (mode == 1 ? 2 : 1), "partial custom tail retention");
                    Check((shader.CustomShader(0) != nullptr) == (mode != 0), "replaced custom prefix");
                }
            });
        }
        CClassicBufferMemory nested; StartCustom(nested, 2); Word(nested, 1); Word(nested, Shader);
        StartCustom(nested, 1); for (u32 word : {2u, Shader, End, End, 2u, End}) Word(nested, word);
        PublicLoad(nested, 3, compressed, true, [](auto &shader) {
            Check(shader.CustomShader(0)->CustomShader(0) == shader.CustomShader(1) && Refs(*shader.CustomShader(1)) == 2,
                  "acyclic nested custom graph shared child");
        });
        for (u32 size = 0; size < nested.GetActualSize(); ++size) {
            CClassicBufferMemory truncated; truncated.WriteAll(nested.Data(), size); PublicLoad(truncated, 3, compressed, false);
        }
        CClassicBufferMemory external; StartCustom(external, 2);
        for (u32 word : {1u, 1u, End}) Word(external, word);
        for (int useFile : {0, 1}) PublicLoad(external, 2, compressed, useFile == 0, [](auto &shader) {
            Check(shader.CustomShader(0) == shader.CustomShader(1) && Refs(*shader.CustomShader(0)) == 2,
                  "external custom node shared identity");
        }, useFile);
        CClassicBufferMemory empty; StartCustom(empty, 6);
        for (u32 i = 0; i < 6; ++i) Word(empty, Null);
        Word(empty, End); PublicLoad(empty, 1, compressed, true, [](auto &shader) {
            CPlugShader copy(shader), assigned; assigned = shader;
            Check(copy.HasCustomShaders() && assigned.HasCustomShaders() && copy.CustomShaderCreationMask() == UINT32_MAX,
                  "empty custom container copy preserves presence");
            assigned = CPlugShader{}; Check(!assigned.HasCustomShaders(), "empty custom assignment clears presence");
        });
        CrossFileCycle(compressed);
    }
}
}

int main(int argc, char **argv) {
    try {
        Check(argc == 2, "custom fixture path"); std::ifstream input(argv[1]); Check(bool(input), "custom fixture open");
        unsigned records = 0, lifetimes = 0; std::string line;
        while (std::getline(input, line)) {
            if (line.empty() || line.front() == '#') continue;
            Row row(line);
            if (row.tag == 'C') { NativeCase(row); ++records; }
            else { Check(row.tag == 'D', "row tag"); NativeLifetime(row); ++lifetimes; }
        }
        Check(records == 3136 && lifetimes == 96, "custom fixture extent"); PublicCases();
        std::cout << records << " custom reference traces; " << lifetimes << " lifetime traces; "
                  << publicLoads << " public loads; " << checks << " exact checks\n";
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n'; return 1;
    }
}
