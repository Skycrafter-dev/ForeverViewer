#include "format/archive/system_archive_nod.h"
#include "format/archive/system_archive_node_codec.h"
#include "format/vertex_stream/vertex_stream_archive.h"
#include "engine/rendering/plug_bitmap.h"
#include "engine/resources/plug_file.h"
#include "engine/resources/system_fid_file.h"
#include "engine/resources/system_fid_parameter_types.h"
#include "engine/resources/system_fids.h"
#include "engine/resources/system_manager_file.h"
#include "engine/resources/system_pack_manager.h"

#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>

namespace {
using Archive = CSystemArchiveNod;
using Codec = TmnfFormat::SystemArchiveNodeCodec;
constexpr u32 StreamClass = 0x09056000u;
constexpr u32 NodeClass = 0x01001000u;
constexpr u32 End = 0xfacade01u;
unsigned checks = 0, failures = 0, cases = 0;
unsigned positiveLoadFailures = 0;
void Check(bool value, const char *message) {
    ++checks;
    if (!value) { if (failures < 16) std::cerr << message << '\n'; ++failures; }
}
void Nat(CClassicBufferMemory &buffer, u32 value) {
    const unsigned char bytes[] = {static_cast<unsigned char>(value),
        static_cast<unsigned char>(value >> 8), static_cast<unsigned char>(value >> 16),
        static_cast<unsigned char>(value >> 24)};
    buffer.WriteAll(bytes, 4);
}
void String(CClassicBufferMemory &buffer, const char *text) {
    Nat(buffer, std::strlen(text)); buffer.WriteAll(text, std::strlen(text));
}
u32 Read(Archive &archive) {
    unsigned long value = 0; archive.ReadNatural(&value, 1, 0); return value;
}
unsigned RefCount(CMwNod &node) {
    const auto result = node.MwForceRef(0); node.MwForceRef(result); return result;
}
struct Observations {
    unsigned factory = 0, archives = 0, applies = 0, freed = 0, opened = 0, closed = 0;
    unsigned admitted = 0, finalized = 0, bitmap = 0, file = 0, identities = 0, fidIdentity = 0;
    std::string sequence;
} seen;
bool controlled = false, headerOk = true, refsOk = true, factoryOk = true, openOk = true;
bool throwBody = false;
CMwNod *root = nullptr;
CPlugBitmap *bitmap = nullptr;
CPlugFile *fileNode = nullptr;
CSystemFid *storedFid = nullptr, *loadableFid = nullptr;
unsigned destroyedRoots = 0, destroyedChildren = 0;
struct TestNode final : CMwNod {
    explicit TestNode(bool isRoot) : isRoot(isRoot) {}
    ~TestNode() override { if (isRoot) ++destroyedRoots; else ++destroyedChildren; }
    void ApplyFidParameters(const CSystemFidParameters *, CSystemFidParameters *,
            CFastBuffer<SManuallyLoadedFid> &) override {
        if (!isRoot) { ++seen.applies; seen.sequence += 'P'; }
    }
    bool isRoot;
    CMwNodRef<CMwNod> child;
};
struct ObservedBuffer final : CClassicBufferMemory {
    ~ObservedBuffer() override { ++seen.freed; seen.sequence += 'X'; }
};
struct MemoryLoader final : CSystemFid::CLoader {
    CClassicBufferMemory bytes;
    const CSystemFid *expected = nullptr;
    CClassicBuffer *OpenBuffer(const CSystemFid *fid, CClassicBuffer::EMode mode,
            int forRefs) const override {
        Check(fid == expected && mode == CClassicBuffer::EMode::Read && forRefs == 0,
              "body open must use requested FID, reading mode and forRefs=0");
        ++seen.opened; if (controlled) seen.sequence += 'O';
        if (!openOk) return nullptr;
        auto *buffer = const_cast<CClassicBufferMemory *>(&bytes); buffer->Reset(); return buffer;
    }
    void CloseBuffer(const CSystemFid *fid, CClassicBuffer *buffer) const override {
        Check(fid == expected && buffer == &bytes, "same requested loader must close the original buffer");
        ++seen.closed; if (controlled) seen.sequence += 'E';
    }
    void UpdateFidProps(CSystemFid *) const override {}
    CSystemFid *GetRealFileOnDisk(CSystemFid *fid) const override { return fid; }
};
void Header(CClassicBufferMemory &buffer, u32 type, u32 count, bool compressed) {
    const unsigned char header[] = {'G','B','X',6,0,'B','U',
        static_cast<unsigned char>(compressed ? 'C' : 'U'),'R'};
    buffer.WriteAll(header, sizeof header); Nat(buffer, type); Nat(buffer, 0); Nat(buffer, count);
}
void AppendBody(CClassicBufferMemory &archive, CClassicBufferMemory &body, unsigned compressed) {
    if (compressed == 2) { Nat(archive, 0xffffffffu); Nat(archive, 0); }
    else if (compressed) archive.AddCompressedBlock(body);
    else archive.WriteAll(body.Data(), body.GetActualSize());
    archive.Reset();
}
void StubBody(CClassicBufferMemory &body) {
    for (u32 word : {UINT32_MAX,0u,1u,2u,3u,4u,StreamClass,0x12345678u,4u,3u,UINT32_MAX}) Nat(body, word);
}
struct Fixture {
    CSystemEngine engine;
    CSystemEngine::Scope scope{engine};
    MemoryLoader loader;
    std::unique_ptr<CPlugBitmap> bitmapOwner = std::make_unique<CPlugBitmap>();
    std::unique_ptr<CPlugFile> fileOwner = std::make_unique<CPlugFile>();
    CSystemFidFile *source = nullptr;
    explicit Fixture(bool collect, bool variant, unsigned compression) {
        engine.SetLocationDataShortName(CFastStringInt("Data"));
        auto *data = engine.GetLocationData();
        auto make = [&](const char *name, u32 flags) {
            std::unique_ptr<CSystemFid> owned(engine.GetManagerFile().CreateFidFromArchiveFlags(flags));
            auto *fid = static_cast<CSystemFidFile *>(owned.get());
            fid->SetFileName(CFastStringInt(name)); data->AdoptLeave(std::move(owned)); return fid;
        };
        auto *original = make("Owner.Gbx", collect ? 1 : 9);
        original->SetAssetType(AssetType::PlugVertexStream);
        const CSystemFidParameters::SParam_Id otherVariant(
                CMwId::CreateFromLocalName("OtherVariant"), 17, AnyAssetAudience(), 0);
        original->Parameters().AddParam(otherVariant);
        source = make("Owner.Gbx?0", collect ? 1 : 9);
        original->ParametrizedAddFid(source);
        source->SetVirtualLoader(&loader, 0); loader.expected = source;
        auto *bitmapFid = make("Bitmap.Gbx", 1);
        auto *fileFid = make("File.Gbx", 1);
        bitmap = bitmapOwner.get(); fileNode = fileOwner.get();
        bitmap->MwForceRef(3); fileNode->MwForceRef(3);
        bitmapFid->SetAssetType(AssetType::PlugBitmap); bitmapFid->SetNod(bitmap);
        fileFid->SetAssetType(AssetType::PlugFile); fileFid->SetNod(fileNode);
        storedFid = fileFid; loadableFid = fileFid;
        if (variant) {
            loadableFid = make("RealFile.Gbx", 1);
            loadableFid->SetAssetType(AssetType::PlugFile);
            loadableFid->Parameters().AddParam(otherVariant);
            loadableFid->ParametrizedAddFid(fileFid);
        }
        Header(loader.bytes, StreamClass, 8, compression != 0);
        Nat(loader.bytes, 3); Nat(loader.bytes, 0); Nat(loader.bytes, 0);
        for (unsigned index = 1; index <= 3; ++index) {
            Nat(loader.bytes, 1); String(loader.bytes, index == 1 ? "Bitmap.Gbx" : "File.Gbx");
            Nat(loader.bytes, index); Nat(loader.bytes, index == 3); Nat(loader.bytes, 0);
        }
        CClassicBufferMemory body; StubBody(body); AppendBody(loader.bytes, body, compression);
    }
    ~Fixture() { source->SetVirtualLoader(nullptr, 0); }
};
std::vector<std::string> Fields(const std::string &line) {
    std::vector<std::string> fields; std::istringstream input(line); std::string value;
    while (std::getline(input, value, '\t')) fields.push_back(value);
    if (!line.empty() && line.back() == '\t') fields.emplace_back();
    return fields;
}
void CompareRow(const std::vector<std::string> &row, bool ok, bool sameRoot) {
    const unsigned values[] = {static_cast<unsigned>(ok),static_cast<unsigned>(sameRoot),
        seen.factory,seen.archives,seen.applies,seen.freed,seen.opened,seen.closed,seen.admitted,
        seen.finalized,seen.bitmap,seen.file,seen.identities,seen.fidIdentity,
        RefCount(*bitmap),RefCount(*fileNode)};
    Check(row.size() == 22, "native trace row shape");
    if (row.size() != 22) return;
    for (unsigned i = 0; i < 16; ++i) {
        // Native leaks its partly admitted root on failure. Portable failure
        // ownership is deliberately stricter, not claimed as state parity.
        if (i == 1 && !ok) continue;
        Check(values[i] == std::stoul(row[i + 5]), "native body/load observable mismatch");
    }
    Check(seen.sequence == row.back(), "native body/load operation order mismatch");
}
void NativeCases(const char *path) {
    std::ifstream input(path); Check(input.good(), "native trace exists"); std::string line;
    while (std::getline(input, line)) {
        auto row = Fields(line); if (row.empty()) continue;
        if (row[0] == "K" || row[0] == "D") continue;
        ++cases; const unsigned action = std::stoul(row[1]);
        const bool collect = std::stoul(row[2]), variant = std::stoul(row[3]);
        const bool raw = std::stoul(row[4]) == 3;
        unsigned compression = row[0] == "B" ? action : row[0] == "A" && action == 4 ? 2 : variant;
        controlled = false; headerOk = refsOk = factoryOk = openOk = true; root = nullptr;
        Fixture fixture(collect, variant, compression);
        Archive archive(fixture.source, static_cast<Archive::EArchive>(raw ? 3 : 7));
        CMwNod *result = nullptr; std::unique_ptr<CMwNod> owner;
        if (row[0] == "B") {
            root = new TestNode(true); owner.reset(root); result = root;
            archive.SetArchiveBuffer(&fixture.loader.bytes);
            Check(archive.DoLoadHeader(), "body fixture header");
            if (!raw) archive.ParametrizedFindOrAddFid(fixture.source, *root);
            Check(archive.DoLoadRef(), "body fixture real external reference table");
            seen = {}; seen.admitted = raw ? 0 : 1; controlled = true;
            const auto start = fixture.loader.bytes.GetCurOffset();
            const auto size = fixture.loader.bytes.GetActualSize() - start;
            bool ok = archive.DoLoadBody(result);
            Check(archive.ArchiveBuffer() == &fixture.loader.bytes && archive.BodySize() == size,
                  "body restores outer buffer and records serialized, not decoded size");
            if (raw) {
                const auto *copy = archive.RawBodyBuffer();
                Check(copy && copy->GetCurOffset() == 0 && copy->GetActualSize() == size &&
                      !std::memcmp(copy->Data(), fixture.loader.bytes.Data() + start, size),
                      "mode 3 copies compressed bytes verbatim without a root");
            }
            CompareRow(row, ok, result == root);
        } else {
            seen = {}; controlled = true;
            if (row[0] == "A") {
                headerOk = action != 1; factoryOk = action != 2; refsOk = action != 3;
                archive.SetArchiveBuffer(&fixture.loader.bytes);
            } else {
                openOk = action != 2; headerOk = action != 3;
                if (action == 1) {
                    root = new TestNode(true); owner.reset(root);
                    fixture.source->SetNod(root);
                }
                // DoFindNod is in the same object as DoFidLoadFile. Its cache
                // hit/miss outcome is tested through the real engine lookup.
                seen.sequence += 'Q';
            }
            bool ok = row[0] == "A" ? archive.DoLoadAll(result) : archive.DoFidLoadFile(result);
            if (ok && !owner) owner.reset(result);
            Check(ok || result == nullptr, "failed loads never publish a partial root");
            if (row[0] == "F") Check(archive.ArchiveBuffer() == nullptr, "file entry clears buffer on all exits");
            CompareRow(row, ok, result == root && result != nullptr);
        }
        controlled = false;
    }
}
void VertexBody(CClassicBufferMemory &body, unsigned flags, bool inlineModel) {
    Nat(body, StreamClass); Nat(body, 0); Nat(body, flags);
    Nat(body, inlineModel ? 1 : UINT32_MAX);
    if (inlineModel) {
        Nat(body, StreamClass); VertexBody(body, flags, false);
    } else Nat(body, 0);
    Nat(body, End);
}
void RealLoads() {
    for (unsigned compressed = 0; compressed < 2; ++compressed)
    for (unsigned inlineModel = 0; inlineModel < 2; ++inlineModel)
    for (unsigned flags = 0; flags < 8; ++flags) {
        ++cases; CSystemEngine engine; CSystemEngine::Scope scope(engine);
        MemoryLoader loader; CSystemFidFile source; source.SetFileName(CFastStringInt("Vertex.Gbx"));
        source.SetVirtualLoader(&loader, 0); loader.expected = &source;
        engine.GetLocationBuffer()->ConnectLeave(&source);
        Header(loader.bytes, StreamClass, 2, compressed); Nat(loader.bytes, 0);
        CClassicBufferMemory body; VertexBody(body, flags, inlineModel);
        AppendBody(loader.bytes, body, compressed); seen = {}; openOk = true;
        CMwNod *raw = nullptr;
        const bool loadedRoot = Archive::LoadFromFid(raw, &source, Archive::Archive_Default);
        positiveLoadFailures += !loadedRoot;
        Check(loadedRoot, "real GBX cache miss must load vertex stream");
        std::unique_ptr<CMwNod> owner(raw);
        auto *stream = dynamic_cast<CPlugVertexStream *>(raw);
        Check(stream && bool(stream->StreamModel()) == bool(inlineModel), "typed inline stream model survives archive destruction");
        Check(stream && RefCount(*stream) == 0, "archive does not retain or destroy the returned root");
        if (stream && inlineModel) Check(RefCount(*stream->StreamModel()) == 1, "only decoded stream owns its inline model");
        CMwNod *again = nullptr;
        Check(Archive::LoadFromFid(again, &source, Archive::Archive_Default) && again == raw &&
              seen.opened == 1 && seen.closed == 1, "second load must hit exact FID cache without reopening");
        source.SetVirtualLoader(nullptr, 0);
    }
    for (unsigned failure = 0; failure < 12; ++failure) {
        ++cases; CSystemEngine engine; CSystemEngine::Scope scope(engine);
        CSystemFidFile source; MemoryLoader loader; loader.expected = &source;
        source.SetFileName(CFastStringInt(failure == 7 ? "Image.unsupported-image" : "Bad.Gbx"));
        source.SetVirtualLoader(&loader, 0);
        engine.SetLocationDataShortName(CFastStringInt("Data")); engine.GetLocationData()->ConnectLeave(&source);
        Header(loader.bytes, failure == 0 ? 0x09079000 : StreamClass, failure == 1 ? 0 : 2, failure == 2);
        if (failure == 11) {
            Nat(loader.bytes, 1); Nat(loader.bytes, 0); Nat(loader.bytes, 0);
            Nat(loader.bytes, 1); String(loader.bytes, "Bad.Gbx"); Nat(loader.bytes, 1); Nat(loader.bytes, 0); Nat(loader.bytes, 0);
        } else Nat(loader.bytes, 0);
        CClassicBufferMemory body;
        if (failure == 3) { Nat(body, StreamClass); Nat(body, 0); Nat(body, 0); Nat(body, 9); }
        else if (failure == 4) { Nat(body, StreamClass); Nat(body, 0); Nat(body, 0); Nat(body, 1); Nat(body, 0x09079000); }
        else if (failure == 5) { Nat(body, 0x09056077); Nat(body, 0); }
        else if (failure >= 8) {
            Nat(body, StreamClass); Nat(body, 0); Nat(body, 0);
            Nat(body, failure == 8 ? 0 : 1);
            if (failure == 9) {
                Nat(body, StreamClass); Nat(body, StreamClass); Nat(body, 0); Nat(body, 0); Nat(body, 0);
            } else if (failure == 10) { Nat(body, NodeClass); Nat(body, End); }
            Nat(body, End);
        }
        else VertexBody(body, 0, false);
        AppendBody(loader.bytes, body, failure == 2 ? 2 : 0);
        if (failure == 6) loader.bytes.Data()[0] = 'X';
        CMwNod *raw = reinterpret_cast<CMwNod *>(1);
        Check(!Archive::LoadFromFid(raw, &source, Archive::Archive_Default) && raw == nullptr,
              "invalid or unsupported GBX/class/reference/extension fails closed");
        Check(source.GetNod(CSystemFidParameters::GetCurrentParameters()) == nullptr,
              "failed body detaches the partially admitted root");
        source.SetVirtualLoader(nullptr, 0);
    }
    ++cases; CSystemFidFile source; MemoryLoader loader; loader.expected = &source;
    source.SetFileName(CFastStringInt("NoEngine.Gbx")); source.SetVirtualLoader(&loader, 0);
    Header(loader.bytes, StreamClass, 1, false); Nat(loader.bytes, 0); Nat(loader.bytes, End);
    CMwNod *raw = nullptr; seen = {};
    Check(!source.LoadNode(raw) && raw == nullptr && seen.closed == 1,
          "an unbound System engine must fail cleanly instead of publishing or throwing");
    source.SetVirtualLoader(nullptr, 0);
}
void PopulatedStreams() {
    for (unsigned compressed = 0; compressed < 2; ++compressed)
    for (unsigned model = 0; model < 2; ++model)
    for (unsigned flags = 0; flags < 8; ++flags) {
        ++cases;
        auto expected = MakeMwNod<CPlugVertexStream>();
        auto content = MakeMwNod<CPlugVertexStream>();
        std::vector<CPlugVertexStream::SDataDecl> declarations;
        declarations.emplace_back(EPlugVDcl_Position, EPlugVDclType_Float3, EPlugVDclSpace::Point,
            false, VertexAttributeValues(std::vector<GmVec3>{{0.0f,-0.0f,0.125f},{-512.5f,32.0f,4096.0f},{1.0f,2.0f,3.0f}}));
        declarations.emplace_back(EPlugVDcl_Normal, EPlugVDclType_Float3, PlugVDclSpace(EPlugVDcl_Normal),
            false, VertexAttributeValues(std::vector<GmVec3>{{0,1,0},{1,0,0},{0,0,1}}));
        Check(content->ReplaceContent(3, std::move(declarations)), "nonempty source vertex content");
        if (model) expected->SetStreamModel(content.Get());
        else expected = content;
        expected->SetIsStatic(flags & 1); expected->SetDirty(flags & 2); expected->SetDirtyVision(flags & 4);
        CClassicBufferMemory body;
        {
            Archive writer; writer.SetWriting(true); writer.SetArchiveBuffer(&body);
            unsigned long index = 99; writer.AddInternalRef(expected.Get(), index, "root");
            Check(index == 0, "native root owns reference index zero");
            Nat(body, StreamClass);
            Check(VertexStreamArchiveCodec::Archive(writer, *expected), "existing verified vertex encoder");
            Nat(body, End);
        }
        CSystemEngine engine; CSystemEngine::Scope scope(engine); CSystemFidFile source;
        source.SetFileName(CFastStringInt("Geometry.Gbx")); engine.GetLocationBuffer()->ConnectLeave(&source);
        MemoryLoader loader; source.SetVirtualLoader(&loader, 0); loader.expected = &source;
        Header(loader.bytes, StreamClass, 2, compressed); Nat(loader.bytes, 0); AppendBody(loader.bytes, body, compressed);
        CMwNod *raw = nullptr;
        const bool loadedRoot = source.LoadNode(raw);
        positiveLoadFailures += !loadedRoot;
        Check(loadedRoot, "nonempty vertex stream must load through actual resource entry");
        std::unique_ptr<CMwNod> owner(raw); auto *loaded = dynamic_cast<CPlugVertexStream *>(raw);
        Check(loaded && loaded->VertexCount() == 3 && bool(loaded->StreamModel()) == bool(model), "nonempty typed graph shape");
        if (loaded) {
            Check(loaded->IsStatic() == expected->IsStatic() && loaded->IsDirty() == expected->IsDirty() &&
                  loaded->DirtyVision() == expected->DirtyVision(), "vertex native archive flags survive body load");
            for (EPlugVDcl declaration : {EPlugVDcl_Position,EPlugVDcl_Normal}) {
                VertexAttributeValues actualValues, expectedValues;
                Check(loaded->CopyAttributeValues(declaration, actualValues) && expected->CopyAttributeValues(declaration, expectedValues),
                      "body decoder retains each vertex declaration");
                for (unsigned i = 0; i < 3; ++i) {
                    const auto actual = std::get<GmVec3>(actualValues.ValueAt(i));
                    const auto original = std::get<GmVec3>(expectedValues.ValueAt(i));
                    Check(!std::memcmp(&actual, &original, sizeof actual), "vertex components must be bit-exact through resource load");
                }
            }
        }
        source.SetVirtualLoader(nullptr, 0);
    }
}
void ExceptionCleanup() {
    ++cases; controlled = false; headerOk = refsOk = factoryOk = openOk = true; root = nullptr;
    Fixture fixture(true, false, 1); Archive archive(fixture.source, Archive::Archive_Default);
    seen = {}; controlled = throwBody = true; CMwNod *result = nullptr; bool caught = false;
    try { archive.DoFidLoadFile(result); } catch (const std::runtime_error &) { caught = true; }
    throwBody = controlled = false;
    Check(caught && !result && archive.ArchiveBuffer() == nullptr && seen.closed == 1 && seen.freed == 1,
          "body exceptions restore, free decoded buffer and close the requested loader");
    Check(RefCount(*bitmap) == 3 && RefCount(*fileNode) == 3 &&
          fixture.source->GetNod(CSystemFidParameters::GetCurrentParameters()) == nullptr,
          "body exceptions release temporary bitmap pins and detach partial cache node");
}
void FacadeCases(const char *path) {
    struct LoadedStream : CPlugVertexStream {
        unsigned loaded = 0;
        void OnNodLoaded() override { ++loaded; }
    };
    std::ifstream input(path); std::string line;
    while (std::getline(input, line)) {
        auto row = Fields(line); if (row.empty() || row[0] != "K") continue;
        ++cases; unsigned mask = std::stoul(row[1]); CClassicBufferMemory body;
        const auto name = [&](const char *value) { Nat(body, NodeClass); String(body, value); };
        const auto skip = [&](unsigned size) {
            Nat(body, 0x09056777); Nat(body, 0x534b4950); Nat(body, size);
            for (unsigned i = 0; i < size; ++i) body.WriteAll("S", 1);
        };
        if (mask & 1) name("vertex");
        if (mask & 2) skip(7);
        if (mask & 4) { Nat(body, StreamClass); Nat(body, 0); Nat(body, 0); Nat(body, UINT32_MAX); Nat(body, 0); }
        if (mask & 8) { skip(0); skip(3); }
        if (mask & 16) name("tail");
        Nat(body, End); body.Reset(); Archive archive; archive.SetArchiveBuffer(&body); LoadedStream node;
        Check(Codec::ReadBody(archive, node, StreamClass) == bool(std::stoul(row[2])), "native chunk facade success");
        Check(body.GetCurOffset() == std::stoul(row[3]) && node.loaded == std::stoul(row[4]),
              "native chunk facade consumes base/unknown chunks and calls OnNodLoaded exactly once");
    }
}
void BitmapReleaseCases(const char *path) {
    struct ReleasedBitmap final : CPlugBitmap {
        ReleasedBitmap(char id, std::string &order, bool &alive) : id(id), order(order), alive(alive) { alive = true; }
        ~ReleasedBitmap() override { order += id; alive = false; }
        char id; std::string &order; bool &alive;
    };
    constexpr unsigned permutations[6][3] = {{1,2,3},{1,3,2},{2,1,3},{2,3,1},{3,1,2},{3,2,1}};
    std::ifstream input(path); std::string line;
    while (std::getline(input, line)) {
        auto row = Fields(line); if (row.empty() || row[0] != "D") continue;
        ++cases; unsigned permutation = std::stoul(row[1]); std::string order;
        bool alive[3]{}; ReleasedBitmap *nodes[3]{};
        CSystemEngine engine; CSystemEngine::Scope scope(engine);
        engine.SetLocationDataShortName(CFastStringInt("Data"));
        auto *data = engine.GetLocationData();
        auto *source = engine.FindOrAddFidAt(data, CFastStringInt("Owner.Gbx"));
        const char *names[] = {"A.Gbx","B.Gbx","C.Gbx"};
        for (unsigned i = 0; i < 3; ++i) {
            auto *fid = engine.FindOrAddFidAt(data, CFastStringInt(names[i]));
            nodes[i] = new ReleasedBitmap('1' + i, order, alive[i]);
            fid->SetNod(nodes[i]); fid->SetAssetType(AssetType::PlugBitmap);
        }
        CClassicBufferMemory bytes; Header(bytes, StreamClass, 4, false);
        Nat(bytes, 3); Nat(bytes, 0); Nat(bytes, 0);
        for (unsigned i = 0; i < 3; ++i) {
            Nat(bytes, 1); String(bytes, names[i]); Nat(bytes, permutations[permutation][i]); Nat(bytes, 0); Nat(bytes, 0);
        }
        Nat(bytes, End); bytes.Reset(); Archive archive(source, Archive::Archive_Default); archive.SetArchiveBuffer(&bytes);
        CMwNod *raw = nullptr; Check(archive.DoLoadAll(raw), "unused external bitmaps still participate in body retention");
        std::unique_ptr<CMwNod> owner(raw);
        Check(order == row[2], "native bitmap release order follows internal slots, not external table order");
        for (unsigned i = 0; i < 3; ++i) if (alive[i]) delete nodes[i];
    }
}
}  // namespace

extern "C" {
std::unique_ptr<CMwNod> RealCreate(u32) asm("__real__ZN10TmnfFormat22SystemArchiveNodeCodec6CreateEj");
std::unique_ptr<CMwNod> WrapCreate(u32 id) asm("__wrap__ZN10TmnfFormat22SystemArchiveNodeCodec6CreateEj");
std::unique_ptr<CMwNod> WrapCreate(u32 id) {
    if (!controlled) return RealCreate(id);
    ++seen.factory; seen.sequence += 'C'; if (!factoryOk) return nullptr;
    auto node = std::make_unique<TestNode>(root == nullptr);
    if (!root) root = node.get();
    return node;
}
bool RealRead(Archive &, CMwNod &, u32) asm("__real__ZN10TmnfFormat22SystemArchiveNodeCodec8ReadBodyER17CSystemArchiveNodR6CMwNodj");
bool WrapRead(Archive &archive, CMwNod &node, u32 id) asm("__wrap__ZN10TmnfFormat22SystemArchiveNodeCodec8ReadBodyER17CSystemArchiveNodR6CMwNodj");
bool WrapRead(Archive &archive, CMwNod &node, u32 id) {
    if (!controlled) return RealRead(archive, node, id);
    if (throwBody) throw std::runtime_error("test body failure");
    ++seen.archives;
    if (&node != root) { seen.sequence += 'I'; Check(Read(archive) == 0x12345678, "inline body consumes once"); return true; }
    seen.sequence += 'B'; seen.bitmap = RefCount(*bitmap); seen.file = RefCount(*fileNode);
    CMwNod *values[7]{}; for (auto &value : values) archive.DoNodPtr(value);
    static_cast<TestNode &>(node).child = values[5];
    seen.identities = (!values[0]) | ((values[1] == root) << 1) | ((values[2] == bitmap) << 2) |
        ((values[3] == fileNode) << 3) | ((values[4] == storedFid) << 4) |
        ((dynamic_cast<TestNode *>(values[5]) != nullptr && values[5] != root) << 5) |
        ((values[6] == values[5]) << 6);
    CSystemFid *fid = nullptr, *nullFid = storedFid;
    archive.DoFid(fid); archive.DoFid(nullFid); seen.fidIdentity = fid == loadableFid && !nullFid;
    return archive.Good();
}
int RealHeader(Archive *) asm("__real__ZN17CSystemArchiveNod12DoLoadHeaderEv");
int WrapHeader(Archive *archive) asm("__wrap__ZN17CSystemArchiveNod12DoLoadHeaderEv");
int WrapHeader(Archive *archive) {
    if (controlled) { seen.sequence += 'H'; if (!headerOk) return 0; }
    return RealHeader(archive);
}
int RealRefs(Archive *) asm("__real__ZN17CSystemArchiveNod9DoLoadRefEv");
int WrapRefs(Archive *archive) asm("__wrap__ZN17CSystemArchiveNod9DoLoadRefEv");
int WrapRefs(Archive *archive) {
    if (controlled) { seen.sequence += 'R'; if (!refsOk) return 0; }
    return RealRefs(archive);
}
void RealAdmit(Archive *, CSystemFid *, CMwNod &) asm("__real__ZN17CSystemArchiveNod24ParametrizedFindOrAddFidEP10CSystemFidR6CMwNod");
void WrapAdmit(Archive *archive, CSystemFid *fid, CMwNod &node) asm("__wrap__ZN17CSystemArchiveNod24ParametrizedFindOrAddFidEP10CSystemFidR6CMwNod");
void WrapAdmit(Archive *archive, CSystemFid *fid, CMwNod &node) {
    if (controlled) { ++seen.admitted; seen.sequence += 'A'; }
    RealAdmit(archive, fid, node);
}
void RealFinal(Archive *, CMwNod &, const Archive::ParameterSetter &) asm("__real__ZN17CSystemArchiveNod24ParametrizedFinalizationER6CMwNodRKSt8functionIFvS1_RK11CFastStringRK14CFastStringIntEE");
void WrapFinal(Archive *archive, CMwNod &node, const Archive::ParameterSetter &setter) asm("__wrap__ZN17CSystemArchiveNod24ParametrizedFinalizationER6CMwNodRKSt8functionIFvS1_RK11CFastStringRK14CFastStringIntEE");
void WrapFinal(Archive *archive, CMwNod &node, const Archive::ParameterSetter &setter) {
    if (controlled) { ++seen.finalized; seen.sequence += 'F'; }
    RealFinal(archive, node, setter);
}
CClassicBufferMemory *RealUncompress(CClassicBuffer *) asm("__real__ZN14CClassicBuffer23CreateUncompressedBlockEv");
CClassicBufferMemory *WrapUncompress(CClassicBuffer *buffer) asm("__wrap__ZN14CClassicBuffer23CreateUncompressedBlockEv");
CClassicBufferMemory *WrapUncompress(CClassicBuffer *buffer) {
    if (!controlled) return RealUncompress(buffer);
    seen.sequence += 'Z'; std::unique_ptr<CClassicBufferMemory> decoded(RealUncompress(buffer));
    if (!decoded) return nullptr;
    auto observed = std::make_unique<ObservedBuffer>();
    observed->WriteAll(decoded->Data(), decoded->GetActualSize()); observed->Reset(); return observed.release();
}
}

int main(int argc, char **argv) {
    if (argc != 2 && argc != 3) return 2;
    CSystemPackManager packs; CSystemEngine::s_PackManager = &packs;
    if (argc == 2) NativeCases(argv[1]);
    controlled = false; RealLoads(); PopulatedStreams();
    if (argc == 2) { FacadeCases(argv[1]); BitmapReleaseCases(argv[1]); ExceptionCleanup(); }
    CSystemEngine::s_PackManager = nullptr;
    std::cout << cases << " cases, " << checks << " checks, " << failures << " failures\n";
    std::cout << "Positive resource load failures: " << positiveLoadFailures << "/64\n";
    return failures ? 1 : 0;
}
