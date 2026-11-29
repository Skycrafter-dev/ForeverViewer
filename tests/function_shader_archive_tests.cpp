#include "format/materials/function_shader_archive_codec.h"
#include "format/materials/material_render_archive_decoder.h"
#include "format/archive/system_archive_nod.h"
#include "format/archive/system_archive_node_codec.h"
#include "engine/core/classic_buffer.h"
#include "engine/resources/system_fid_file.h"
#include "engine/resources/system_fids.h"
#include "engine/resources/system_manager_file.h"

#include <fstream>
#include <iostream>
#include <sstream>

namespace {
using Codec = TmnfFormat::FunctionShaderArchiveCodec;
using Bytes = std::vector<unsigned char>;
constexpr u32 Plug = 0x0500b000u, Shader = 0x05011000u, Group = 0x05014000u, UV = 0x05015000u;
constexpr u32 End = 0xfacade01u, Null = 0xffffffffu;
unsigned records = 0, checks = 0, failures = 0, loads = 0, metadata = 0;
void Check(bool okay, const char *message) {
    ++checks;
    if (!okay) { if (failures < 15) std::cerr << "record " << records << ": " << message << '\n'; ++failures; }
}
u32 Hex(const std::string &word) { return static_cast<u32>(std::stoul(word, nullptr, 16)); }
void Word(Bytes &bytes, u32 value) {
    for (unsigned i = 0; i < 4; ++i) bytes.push_back(static_cast<unsigned char>(value >> (8u * i)));
}
void Text(Bytes &bytes, const std::string &text) {
    Word(bytes, text.size()); bytes.insert(bytes.end(), text.begin(), text.end());
}
Bytes Unhex(const std::string &hex) {
    Bytes bytes;
    if (hex != "-") for (std::size_t i = 0; i < hex.size(); i += 2) bytes.push_back(Hex(hex.substr(i, 2)));
    return bytes;
}
std::vector<std::string> Fields(const std::string &line) {
    std::istringstream stream(line); std::string field; std::vector<std::string> fields;
    while (std::getline(stream, field, '\t')) fields.push_back(field);
    return fields;
}
u32 Refs(CMwNod &node) { const auto refs = node.MwAddRef() - 1; node.MwRelease(); return refs; }
struct Stub : CFuncShader {
    void ComputeInternal(float, CPlugShader &, CCache *&) override {}
};
struct SlotArchive : CSystemArchiveNod {
    std::array<CFuncShaderLayerUV, 3> children;
    CFuncShaders *group = nullptr;
    u32 expectedCount = 0;
    std::vector<CMwNod *> previous;
    SlotArchive() { for (auto &child : children) for (unsigned i = 0; i < 100; ++i) child.MwAddRef(); }
    void DoNodPtr(CMwNod *&node) override {
        if (group) {
            Check(group->Count() == expectedCount, "native group count is published before reading child slots");
            for (u32 i = 0; i < previous.size(); ++i)
                Check(group->At(i) == previous[i], "native previous slots are visible during next child read");
        }
        unsigned long index = Null; ReadNatural(&index, 1, 0); node = nullptr;
        if (index != Null) {
            if (index >= children.size()) { Fail(); return; }
            node = &children[index];
        }
        for (auto &child : children) Check(Refs(child) == 100, "all group references are retained only after slot reads");
        previous.push_back(node);
    }
};
void Same(const CFuncPlug &function, const std::vector<std::string> &row) {
    const auto &controls = function.ArchivedControlWords();
    Check(controls[0] == Hex(row[5]) && controls[1] == Hex(row[6]), "native raw control words");
    u32 input = Null;
    function.InputId().TryGetNumber(input);
    Check(input == Hex(row[7]), "native input identifier retention");
    Check(NativeFunctionShaderUv::Word(function.Period()) == Hex(row[8]), "native period bits without setter clamps");
    Check(NativeFunctionShaderUv::Word(function.Phase()) == Hex(row[9]), "native phase bits without setter clamps");
    if (const auto *uv = dynamic_cast<const CFuncShaderLayerUV *>(&function)) {
        Check(row.size() == 19, "native UV record shape"); if (row.size() != 19) return;
        Check(uv->SignalFlags() == Hex(row[10]), "native packed signal flags");
        Check(uv->LegacyLayerIndex() == Hex(row[11]), "native legacy layer index");
        for (unsigned i = 0; i < 6; ++i) Check(uv->Parameters()[i] == Hex(row[12 + i]), "native UV payload bits");
        const auto name = Unhex(row[18]);
        Check(uv->LayerName() == std::string(name.begin(), name.end()), "native length-delimited layer name");
    }
    if (const auto *group = dynamic_cast<const CFuncShaders *>(&function))
        Check(group->Count() == Hex(row[10]), "native group count");
}
Bytes Gbx(u32 type, u32 count, const Bytes &body, bool compressed) {
    Bytes bytes{'G', 'B', 'X', 6, 0, 'B', 'U', static_cast<unsigned char>(compressed ? 'C' : 'U'), 'R'};
    for (u32 word : {type, 0u, count, 0u}) Word(bytes, word);
    if (compressed) {
        CClassicBufferMemory source, packed;
        source.WriteAll(body.data(), body.size()); source.Reset(); packed.AddCompressedBlock(source);
        const auto *data = static_cast<const unsigned char *>(packed.Data());
        bytes.insert(bytes.end(), data, data + packed.GetActualSize());
    } else bytes.insert(bytes.end(), body.begin(), body.end());
    return bytes;
}
struct MemoryLoader : CSystemFid::CLoader {
    CClassicBufferMemory bytes;
    mutable unsigned opened = 0, closed = 0;
    CClassicBuffer *OpenBuffer(const CSystemFid *, CClassicBuffer::EMode mode, int refs) const override {
        Check(mode == CClassicBuffer::EMode::Read && refs == 0, "function source open contract");
        ++opened; auto &buffer = const_cast<CClassicBufferMemory &>(bytes); buffer.Reset(); return &buffer;
    }
    void CloseBuffer(const CSystemFid *, CClassicBuffer *buffer) const override {
        Check(buffer == &bytes, "function source buffer identity"); ++closed;
    }
    void UpdateFidProps(CSystemFid *) const override {}
    CSystemFid *GetRealFileOnDisk(CSystemFid *fid) const override { return fid; }
};
struct Fixture {
    CSystemEngine engine;
    CSystemEngine::Scope scope{engine};
    MemoryLoader loader;
    CSystemFidFile *source;
    std::unique_ptr<CMwNod> owner;
    explicit Fixture(const Bytes &bytes, u32 archiveFlags = 9u) {
        engine.SetLocationDataShortName(CFastStringInt("Data"));
        std::unique_ptr<CSystemFid> fid(engine.GetManagerFile().CreateFidFromArchiveFlags(archiveFlags));
        source = static_cast<CSystemFidFile *>(fid.get()); source->SetFileName(CFastStringInt("Function.Gbx"));
        engine.GetLocationData()->AdoptLeave(std::move(fid)); source->SetVirtualLoader(&loader, 0);
        loader.bytes.WriteAll(bytes.data(), bytes.size());
    }
    ~Fixture() { owner.reset(); source->SetVirtualLoader(nullptr, 0); }
    CFuncPlug *Load(bool positive = true) {
        CMwNod *raw = nullptr; const bool okay = source->LoadNode(raw); owner.reset(raw); ++loads;
        Check(okay == positive, "expected public GBX load result");
        Check(loader.opened == 1 && loader.closed == 1, "balanced source lifetime");
        if (okay) {
            CMwNod *cached = nullptr;
            Check(source->LoadNode(cached) && cached == raw && loader.opened == 1, "function cache identity");
        } else Check(raw == nullptr && source->LoadedNode() == nullptr, "failure leaves no cached root");
        return dynamic_cast<CFuncPlug *>(raw);
    }
};
void Native(const std::vector<std::string> &row) {
    Check(row.size() >= 10 && row[0] == "A" && Hex(row[1]) == records - 1, "native record shape and order");
    const u32 type = Hex(row[2]); const Bytes payload = Unhex(row[3]);
    SlotArchive archive; CClassicBufferMemory bytes;
    bytes.WriteAll(payload.data(), payload.size()); bytes.Reset(); archive.SetArchiveBuffer(&bytes);
    std::unique_ptr<CFuncPlug> function;
    if (type == Plug) function = std::make_unique<CFuncPlug>();
    else if (type == Shader) function = std::make_unique<Stub>();
    else if (type == Group) function = std::make_unique<CFuncShaders>();
    else function = std::make_unique<CFuncShaderLayerUV>();
    archive.group = dynamic_cast<CFuncShaders *>(function.get());
    if (archive.group) archive.expectedCount = Hex(row[10]);
    bool legacySupported = type == UV;
    while (archive.Good()) {
        unsigned long chunk = 0; archive.ReadNatural(&chunk, 1, 0);
        if (!archive.Good() || chunk == End) break;
        legacySupported &= (chunk >= Plug && chunk <= Plug + 5) || chunk == UV + 5 ||
                chunk == UV + 9 || chunk == UV + 0xa || chunk == UV + 0xd;
        if (!Codec::ReadChunk(archive, *function, chunk)) { Check(false, "native function chunk decode"); break; }
    }
    Check(archive.Good() && bytes.GetCurOffset() == Hex(row[4]), "exact native byte consumption");
    Same(*function, row);
    if (auto *group = dynamic_cast<CFuncShaders *>(function.get())) {
        const u32 count = Hex(row[10]);
        Check(row.size() == 17u + count, "native group record shape");
        for (u32 i = 0; i < count; ++i) {
            const u32 slot = Hex(row[11 + i]);
            Check(group->At(i) == (slot ? &archive.children[slot - 1] : nullptr), "native null and duplicate group slots");
        }
        for (unsigned i = 0; i < 3; ++i) Check(Refs(archive.children[i]) == Hex(row[11 + count + i]), "native per-slot ownership");
        function.reset();
        for (unsigned i = 0; i < 3; ++i) Check(Refs(archive.children[i]) == Hex(row[14 + count + i]), "native group destructor balance");
    }
    if (type == UV || type == Group) {
        Bytes body = payload;
        const u32 count = type == Group ? Hex(row[10]) : 0;
        if (count) {
            // Replace the oracle's external-node boundary with real inline GBX nodes.
            body.assign(payload.begin(), payload.begin() + 36);
            std::array<bool, 3> emitted{};
            for (u32 i = 0; i < count; ++i) {
                const u32 slot = Hex(row[11 + i]); Word(body, slot ? slot : Null);
                if (slot && !emitted[slot - 1]) { Word(body, UV); Word(body, End); emitted[slot - 1] = true; }
            }
            Word(body, End);
        }
        for (bool compressed : {false, true}) for (u32 archiveFlags : {1u, 3u, 9u}) {
            Fixture fixture(Gbx(type, count ? 4 : 1, body, compressed), archiveFlags); auto *loaded = fixture.Load();
            Check(loaded != nullptr, "typed function factory"); if (!loaded) continue;
            Same(*loaded, row);
            if (count) {
                auto &group = static_cast<CFuncShaders &>(*loaded);
                std::array<CFuncShader *, 3> children{};
                std::array<u32, 3> refs{};
                for (u32 i = 0; i < count; ++i) {
                    const u32 slot = Hex(row[11 + i]); auto *child = group.At(i);
                    Check((slot == 0) == (child == nullptr), "public null child retention");
                    if (!slot) continue;
                    if (children[slot - 1]) Check(children[slot - 1] == child, "public duplicate child identity");
                    children[slot - 1] = child; ++refs[slot - 1];
                }
                for (unsigned i = 0; i < 3; ++i) if (children[i]) Check(Refs(*children[i]) == refs[i], "body pins released, graph references remain");
            }
        }
    }
    if (legacySupported) {
        ++metadata; const Bytes gbx = Gbx(UV, 1, payload, false);
        std::vector<MaterialRenderShaderUvFunctionDefinition> decoded;
        const bool okay = DecodeShaderUvFunctionsGbx(gbx.data(), gbx.size(), "native", "native", &decoded);
        Check(okay && decoded.size() == 1, "viewer metadata decodes native chunks");
        if (!okay || decoded.size() != 1) return;
        const auto &value = decoded[0];
        Check(NativeFunctionShaderUv::Word(value.period) == Hex(row[8]) &&
              NativeFunctionShaderUv::Word(value.phase) == Hex(row[9]), "viewer metadata native period and phase bits");
        Check(value.inputId == Hex(row[7]) && value.inputName.empty(), "viewer metadata discarded versus active input ID");
        const auto signalType = Hex(row[10]) & 0xffu;
        Check(value.signalFlags == Hex(row[10]) && value.decoded == (signalType == 1u || signalType == 4u), "viewer metadata native signal flags");
        if (value.decoded) {
            const std::array<float, 6> p{value.base[0], value.base[1], value.velocity[0], value.velocity[1], value.scale[0], value.scale[1]};
            for (unsigned i = 0; i < 6; ++i) Check(NativeFunctionShaderUv::Word(p[i]) == Hex(row[12 + i]), "viewer metadata retains repeated-header native payload");
        }
    }
}
void GraphsAndFailures() {
    for (bool compressed : {false, true}) {
        Bytes body;
        for (u32 word : {Group, 4u, 1u, Group, Group, 3u, 2u, UV, End, 2u, Null, End, 2u, 1u, Null, End}) Word(body, word);
        Fixture fixture(Gbx(Group, 3, body, compressed)); auto *root = dynamic_cast<CFuncShaders *>(fixture.Load());
        Check(root && root->Count() == 4, "nested public group loads");
        if (root) {
            auto *nested = dynamic_cast<CFuncShaders *>(root->At(0));
            Check(nested && nested == root->At(2) && Refs(*nested) == 2, "shared nested group ownership");
            if (nested) Check(nested->At(0) == root->At(1) && nested->At(0) == nested->At(1) &&
                nested->At(2) == nullptr && Refs(*root->At(1)) == 3, "shared child graph ownership");
        }
    }
    const std::vector<std::vector<u32>> malformed{
        {Group, 1, 0, End}, // Root cycle.
        {Group, 1, 1, Group, Group, 1, 1, End, End}, // Nested self-cycle.
        {Group, 3, 1, UV, End, 1, 6, End}, // Failure after a shared zero-ref child.
        {Group, 2, 1, Group, Group, 1, 2, UV, End, End, 6, End},
        {Group, Null, End}, {Group, 2, Null},
        {Group, 1, 1, UV, End, Group, 0, End}, // Unsupported in-place overwrite.
        {Group, 1, 1, 0x09056000, End, End}, // Wrong child type.
        {UV + 5, 0, 5, UV + 0xe, 1, 1, 0, 0, 1, UV, End, End}, // Bitmap transport guard.
        {0x05015ff0, 0, End}, {UV + 5, 100, End}, {Plug + 5, 0, End}};
    for (unsigned i = 0; i < malformed.size(); ++i) for (bool compressed : {false, true}) {
        Bytes body; for (u32 word : malformed[i]) Word(body, word);
        Fixture fixture(Gbx(i >= 8 ? UV : Group, 4, body, compressed)); fixture.Load(false);
    }
    for (u32 type : {Plug, Shader}) {
        Bytes body; Word(body, End); Fixture fixture(Gbx(type, 1, body, false)); fixture.Load(false);
        Check(TmnfFormat::SystemArchiveNodeCodec::Create(type) == nullptr, "no invented abstract function factory");
    }
    Bytes body;
    for (u32 word : {UV + 5, 0u, 4u, 0x05015ff0u, 0x534b4950u, 4u, 42u, End}) Word(body, word);
    Fixture skipped(Gbx(UV, 1, body, false)); auto *function = dynamic_cast<CFuncShaderLayerUV *>(skipped.Load());
    Check(function && function->SignalFlags() == 4 && function->LayerName().empty(), "length-delimited empty name and SKIP chunk");
}
void IdentifierDictionary() {
    Bytes body;
    for (u32 word : {Plug + 1, 0x40000000u, 3u, 0x40000000u}) Word(body, word);
    Text(body, "DiscardedButInterned");
    for (u32 word : {Plug + 5, 0x40400000u, 0x3f000000u, 1u, 0u, 0x40000001u, UV + 5}) Word(body, word);
    Text(body, std::string("A\0B", 3)); Word(body, 4); Word(body, End);
    const Bytes gbx = Gbx(UV, 1, body, false);
    Fixture fixture(gbx); auto *function = dynamic_cast<CFuncShaderLayerUV *>(fixture.Load());
    Check(function && function->InputId().IsLocalName() &&
          std::string(function->InputId().GetString()) == "DiscardedButInterned" &&
          function->LayerName() == std::string("A\0B", 3), "discarded version-1 ID populates shared dictionary without truncating name");
    std::vector<MaterialRenderShaderUvFunctionDefinition> decoded;
    Check(DecodeShaderUvFunctionsGbx(gbx.data(), gbx.size(), "native", "native", &decoded) && decoded.size() == 1 &&
          decoded[0].inputName == "DiscardedButInterned", "viewer legacy discarded ID retains dictionary effects");
}
void TruncationAndModes() {
    Bytes uv;
    for (u32 word : {Plug + 5, 0x7fa00001u, 0xffa00002u, 0x80000000u, Null, 3u, Null, UV + 5}) Word(uv, word);
    Text(uv, "Clouds"); Word(uv, 0x304); Word(uv, UV + 0xd);
    for (u32 word : {0u, 0x80000000u, 0x3f800000u, 0xbf800000u, 0x3f000000u, 0x40000000u, End}) Word(uv, word);
    Bytes group;
    for (u32 word : {Group, 3u, 1u, Group, Group, 2u, 2u, UV}) Word(group, word);
    group.insert(group.end(), uv.begin(), uv.end());
    for (u32 word : {2u, End, 1u, 2u, End}) Word(group, word);
    for (bool compressed : {false, true}) {
        for (const auto &sample : {std::make_pair(UV, uv), std::make_pair(Group, group)}) {
            Fixture complete(Gbx(sample.first, 3, sample.second, compressed)); complete.Load();
            for (std::size_t length = 0; length < sample.second.size(); ++length) {
                const Bytes partial(sample.second.begin(), sample.second.begin() + length);
                Fixture truncated(Gbx(sample.first, 3, partial, compressed)); truncated.Load(false);
            }
        }
    }
    CSystemArchiveNod archive; CClassicBufferMemory bytes; CFuncShaderLayerUV function;
    bytes.WriteAll(uv.data(), uv.size()); bytes.Reset(); archive.SetArchiveBuffer(&bytes);
    archive.SetWriting(true);
    Check(!Codec::ReadChunk(archive, function, Plug), "unqualified writing mode rejected");
    archive.SetWriting(false); archive.SetTextMode(true);
    Check(!Codec::ReadChunk(archive, function, Plug), "unqualified text mode rejected");
    Check(bytes.GetCurOffset() == 0 && function.Period() == 1, "rejected modes do not mutate archive or function");
}
void ExternalReferences() {
    for (bool compressed : {false, true}) for (unsigned mode = 0; mode < 5; ++mode) {
        Bytes body;
        Word(body, Group); Word(body, mode == 1 ? 0 : 3);
        if (mode != 1) for (u32 word : {1u, 2u, mode == 3 ? 6u : Null}) Word(body, word);
        Word(body, End);
        const Bytes plain = Gbx(Group, 3, body, compressed);
        Bytes gbx(plain.begin(), plain.begin() + 21);
        for (u32 word : {2u, 0u, 0u}) Word(gbx, word);
        for (u32 index : {1u, 2u}) {
            Word(gbx, 9); Text(gbx, "Leaf.FuncShader.Gbx");
            Word(gbx, index); Word(gbx, mode == 2); Word(gbx, 0);
        }
        gbx.insert(gbx.end(), plain.begin() + 25, plain.end());
        Fixture fixture(gbx);
        std::unique_ptr<CSystemFid> owned(fixture.engine.GetManagerFile().CreateFidFromArchiveFlags(9));
        auto *fid = static_cast<CSystemFidFile *>(owned.get()); fid->SetFileName(CFastStringInt("Leaf.FuncShader.Gbx"));
        fixture.engine.GetLocationData()->AdoptLeave(std::move(owned));
        CMwNodRef<CFuncPlug> child(mode == 4 ? static_cast<CFuncPlug *>(new CFuncPlug) : new CFuncShaderLayerUV);
        fid->SetNod(child.Get());
        auto *root = dynamic_cast<CFuncShaders *>(fixture.Load(mode < 2));
        if (mode == 0) Check(root && root->Count() == 3 && root->At(0) == child.Get() &&
            root->At(1) == child.Get() && root->At(2) == nullptr && Refs(*child) == 3, "aliased external nodes retain each group slot");
        fixture.owner.reset();
        Check(Refs(*child) == 1 && fid->LoadedNode() == child.Get(), "external body pins and rejected FIDs preserve caller ownership");
    }
}
}
int main(int argc, char **argv) {
    if (argc != 2) return 2;
    std::ifstream input(argv[1]); Check(input.good(), "native function archive trace exists"); std::string line;
    while (std::getline(input, line)) {
        if (line.empty() || line[0] == '#') continue;
        ++records; Native(Fields(line));
    }
    Check(records == 3264, "complete original function archive corpus");
    GraphsAndFailures(); IdentifierDictionary(); TruncationAndModes(); ExternalReferences();
    std::cout << records << " native records, " << loads << " public GBX loads, " << metadata << " viewer metadata cases, "
              << checks << " checks, " << failures << " failures\n";
    return failures ? 1 : 0;
}
