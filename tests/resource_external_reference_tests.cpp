#include "format/archive/system_archive_nod.h"
#include "engine/resources/system_fid_file.h"
#include "engine/resources/system_fid_memory.h"
#include "engine/resources/system_fid_parameter_types.h"
#include "engine/resources/system_fids.h"
#include "engine/resources/system_manager_file.h"
#include "engine/resources/system_pack_manager.h"

#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace {
using Archive = CSystemArchiveNod;
using Params = CSystemFidParameters;
unsigned checks = 0, failures = 0, cases = 0, remapCalls = 0;
bool controlLoad = false, nestedSuccess = false, failingRemap = false;
CSystemFid *original = nullptr, *target = nullptr;
CSystemFid *variants[2]{};
std::vector<CMwNodRef<CMwNod>> loadedNodes;
std::vector<std::pair<unsigned, unsigned>> loads;
const CMwId shaderId = CMwId::CreateFromLocalName("ReferenceShader");
const CMwId bitmapId = CMwId::CreateFromLocalName("ReferenceBitmap");
void Check(bool value, const char *message) {
    ++checks;
    if (!value) {
        if (failures < 12) std::cerr << message << '\n';
        ++failures;
    }
}
std::string Text(const CFastStringInt &text) {
    std::string out;
    for (char16_t ch : text.View()) out.push_back(static_cast<char>(ch));
    return out;
}
std::string FolderName(CSystemFids *folder) {
    auto *named = dynamic_cast<CSystemFidsFolder *>(folder);
    Check(named != nullptr, "reference location must have its actual folder identity");
    if (named == nullptr) return "<null>";
    // Native fixture has a root named Data; the portable engine additionally
    // owns the data drive above it, which is outside the fixture's tree.
    return (Text(named->DirName()) != "Data" && folder->Parent() != nullptr
            ? FolderName(folder->Parent()) + "\\" : "") + Text(named->DirName());
}
struct Stream {
    CClassicBufferMemory buffer;
    CClassicArchive writer;
    explicit Stream(unsigned version = 6) {
        writer.SetArchiveBuffer(&buffer); writer.SetWriting(true);
        const unsigned char magic[] = {'G','B','X',static_cast<unsigned char>(version),0,'B','U','U','R'};
        writer.WriteData(magic, version >= 4 ? 9u : 8u);
        Nat(0x09002000u);
        if (version >= 6) Nat(0);
        Nat(32);
    }
    void Nat(unsigned long value) { writer.WriteNatural(&value, 1u, 0); }
    void String(const char *value) { CFastString text(value); writer.DoString(&text, 1u); }
    void Rewind() { buffer.SetCurOffset(0); }
    void Tree() {
        Nat(5);
        String("A"); Nat(2); String("X"); Nat(0); String("Y"); Nat(0);
        String("a"); Nat(2); String("x"); Nat(0); String("Z"); Nat(0);
        String("B"); Nat(1); String("Q"); Nat(0);
        String("b"); Nat(1); String("q"); Nat(0);
        String("Trail\\"); Nat(0);
    }
};
CSystemFids *Child(CSystemFids *parent, const char *name) {
    auto owned = std::make_unique<CSystemFidsFolder>();
    owned->SetDirName(CFastStringInt(name));
    CSystemFids *result = owned.get(); parent->AdoptTree(std::move(owned)); return result;
}
void TestFolderReferences(std::ostream &trace) {
    const unsigned ancestors[] = {0, 1, 2, 99};
    for (unsigned seed = 0; seed < 8; ++seed)
    for (unsigned a = 0; a < 4; ++a)
    for (unsigned sourceKind = 0; sourceKind < 3; ++sourceKind) {
        ++cases;
        CSystemEngine engine; CSystemEngine::Scope context(engine);
        engine.SetLocationDataShortName(CFastStringInt("Data"));
        auto *data = engine.GetLocationData();
        CSystemFidsFolder outside; outside.SetDirName(CFastStringInt("Outside"));
        CSystemFids *where = sourceKind == 2 ? &outside : Child(data, "Models");
        if (seed & 1u) Child(Child(data, "A"), "X");
        if (seed & 2u) Child(Child(data, "B"), "Q");
        if (seed & 4u) Child(Child(data, "A"), "x");
        CSystemFidFile file; CSystemFidMemory memory;
        CSystemFid *source = sourceKind == 1 ? static_cast<CSystemFid *>(&memory) : &file;
        where->ConnectLeave(source);
        Stream stream; stream.Nat(12); stream.Nat(ancestors[a]); stream.Tree();
        for (unsigned i = 0; i < 12; ++i) {
            stream.Nat(1); stream.String("Road.Gbx"); stream.Nat(i + 1); stream.Nat(1); stream.Nat(i);
        }
        stream.Rewind();
        Archive archive(source, static_cast<Archive::EArchive>(3));
        Check(archive.DoFidLoadRefs(static_cast<Archive::EArchive>(3), &stream.buffer) == 1,
              "the production reference-only entry must parse and canonicalize the complete table");
        const auto &refs = archive.ExternalReferences();
        Check(refs.size() == 12 && archive.BodyOffset() == stream.buffer.GetActualSize(),
              "reference records and body offset must survive the buffer scope");
        if (refs.size() != 12) continue;
        for (unsigned i = 0; i < 12; ++i) {
            unsigned alias = i;
            for (unsigned j = 0; j < i; ++j) if (refs[j].fid == refs[i].fid) { alias = j; break; }
            Check(refs[i].fid != nullptr && refs[i].nodeIndex == i + 1 &&
                  refs[i].folderIndex == i && refs[i].useFile, "serialized reference metadata must retain table order");
            if (refs[i].fid == nullptr) continue;
            trace << "R\t" << seed << '\t' << a << '\t' << sourceKind << '\t' << i << '\t'
                  << alias << '\t' << archive.BodyOffset() << '\t' << FolderName(refs[i].fid->Location()) << '\n';
        }
        Check(Params::ActiveScopeCount() == 0, "reference scopes must be released after each table entry");
    }
}
std::string events;
struct Folder : CSystemFidsFolder {
    char label;
    explicit Folder(char value) : label(value) {}
    void UpdatedDirName() override { events += label; }
};
struct File : CSystemFidFile {
    void UpdatedFileName() override { events += 'F'; }
};
void TestCallbacks(std::ostream &trace) {
    for (unsigned action = 0; action < 6; ++action) {
        ++cases;
        Folder root('R'), sub('S'), leaf('L'); File file;
        root.AddTree(&sub); sub.AddTree(&leaf); leaf.ConnectLeave(&file);
        events.clear();
        if (action == 0) file.UpdateNameDown();
        if (action == 1) leaf.UpdateNameDown();
        if (action == 2) file.SetFileName(CFastStringInt("Changed/"));
        if (action == 3) leaf.SetDirName(CFastStringInt("Changed/"));
        if (action == 4) file.CSystemFid::UpdateNameDown();
        if (action == 5) leaf.CSystemFids::UpdateNameDown();
        trace << "C\t" << action << '\t' << events << '\n';
    }
}
void TestControl(std::ostream &trace) {
    for (unsigned version : {4u, 6u}) for (unsigned mode : {3u, 7u})
    for (unsigned use = 0; use < 2; ++use) for (unsigned collect = 0; collect < 2; ++collect)
    for (unsigned known = 0; known < 2; ++known) for (unsigned cached = 0; cached < 2; ++cached)
    for (unsigned remap = 0; remap < 3; ++remap) for (unsigned success = 0; success < 2; ++success) {
        ++cases;
        CSystemEngine engine; CSystemEngine::Scope context(engine);
        engine.SetLocationDataShortName(CFastStringInt("Data"));
        auto *data = engine.GetLocationData();
        auto *source = engine.FindOrAddFidAt(data, CFastStringInt("Owner.Material.Gbx"));
        original = engine.FindOrAddFidAt(data, CFastStringInt("Road.Gbx"));
        target = engine.FindOrAddFidAt(data, CFastStringInt("Target.Gbx"));
        original->SetAssetType(known ? AssetType::PlugBitmap : AssetType::Unknown);
        target->SetAssetType(known ? AssetType::PlugBitmap : AssetType::Unknown);
        auto firstNode = MakeMwNod<CMwNod>(); auto secondNode = MakeMwNod<CMwNod>();
        if (cached) original->SetNod(firstNode.Get());
        if (cached && remap != 2) target->SetNod(secondNode.Get());
        CSystemPackManager manager; auto *previousManager = CSystemEngine::s_PackManager;
        CSystemEngine::s_PackManager = &manager;
        manager.SetLooseFileResolver([](const CFastStringInt &name, const AssetAudience &) {
            Check(Text(name) == "Target.Gbx", "the real remapper must request the declared loose-file target");
            return static_cast<CSystemFidFile *>(target);
        });
        Params params;
        params.AddParam(Params::SParam_Id(shaderId, 11, ShaderParameterAudience(), 0));
        params.AddParam(Params::SParam_Id(bitmapId, 17, AssetAudience(AssetType::PlugBitmap), 0));
        if (remap) params.AddParam(Params::SParam_Fid(original, nullptr, CFastString("Target.Gbx"), 0xffffffffu));
        Params::Scope current(params, 0);
        auto owner = MakeMwNod<CMwNod>();
        Stream stream(version); stream.Nat(1); stream.Nat(0); stream.Nat(0);
        stream.Nat(1); stream.String("Road.Gbx"); stream.Nat(1);
        if (version >= 5) stream.Nat(use);
        stream.Nat(0); stream.Rewind();
        Archive archive(source, static_cast<Archive::EArchive>(mode));
        archive.SetArchiveBuffer(&stream.buffer);
        Check(archive.DoLoadHeader() == 1, "versioned reference header must load");
        if (collect) archive.ParametrizedFindOrAddFid(source, *owner);
        controlLoad = true; nestedSuccess = success != 0; failingRemap = remap == 2;
        remapCalls = 0; loads.clear(); variants[0] = variants[1] = nullptr;
        const auto depth = Params::ActiveScopeCount();
        const int ok = archive.DoLoadRef();
        Check(Params::ActiveScopeCount() == depth, "success and failure must restore the caller's parameter scope");
        controlLoad = false;
        unsigned selected = 0;
        if (ok) {
            const auto *selectedFid = archive.ExternalReferences()[0].fid;
            selected = selectedFid == original ? 1 : selectedFid == target ? 2 :
                       selectedFid == variants[0] ? 3 : selectedFid == variants[1] ? 4 : 99;
        }
        trace << "L\t" << version << '\t' << mode << '\t' << use << '\t' << collect << '\t' << known
              << '\t' << cached << '\t' << remap << '\t' << success << '\t' << ok << '\t' << selected
              << '\t' << remapCalls << '\t' << loads.size();
        for (const auto &load : loads) trace << '\t' << load.first << ':' << load.second;
        trace << '\n';
        loadedNodes.clear();
        CSystemEngine::s_PackManager = previousManager;
    }
}
void TestFinalizationAndFailures() {
    for (bool dataPresent : {false, true}) {
        ++cases;
        CSystemEngine engine; CSystemEngine::Scope context(engine);
        if (dataPresent) engine.SetLocationDataShortName(CFastStringInt("Data"));
        CSystemFidMemory source;
        Stream stream; stream.Nat(0); stream.Rewind();
        Archive archive(&source, Archive::Archive_Default);
        Check(archive.DoFidLoadRefs(Archive::Archive_Default, &stream.buffer) == 1 &&
              archive.ExternalReferences().empty() && archive.BodyOffset() == stream.buffer.GetActualSize(),
              "empty reference tables do not need a configured data location");
    }
    for (bool useFile : {false, true}) {
        ++cases;
        CSystemEngine engine; CSystemEngine::Scope context(engine);
        engine.SetLocationDataShortName(CFastStringInt("Data"));
        auto *data = engine.GetLocationData();
        auto *source = engine.FindOrAddFidAt(data, CFastStringInt("Owner.Shader.Gbx"));
        auto *child = engine.FindOrAddFidAt(data, CFastStringInt("Road.Gbx"));
        child->SetAssetType(AssetType::PlugBitmap);
        child->Parameters().AddParam(Params::SParam_Id(bitmapId, 17, AnyAssetAudience(), 0));
        Params params; params.AddParam(Params::SParam_Id(bitmapId, 17, AnyAssetAudience(), 0));
        Params::Scope current(params, 0);
        auto node = MakeMwNod<CMwNod>(); child->SetNod(node.Get());
        auto owner = MakeMwNod<CMwNod>();
        Stream stream; stream.Nat(2); stream.Nat(0); stream.Nat(0);
        for (unsigned i = 0; i < 2; ++i) {
            stream.Nat(1); stream.String("Road.Gbx"); stream.Nat(i + 1); stream.Nat(useFile); stream.Nat(0);
        }
        stream.Rewind(); Archive archive(source, Archive::Archive_Default);
        archive.SetArchiveBuffer(&stream.buffer);
        Check(archive.DoLoadHeader() == 1, "read owner header");
        archive.ParametrizedFindOrAddFid(source, *owner);
        Check(archive.DoLoadRef() == 1, "cached graph must load without a nested body adapter");
        archive.ParametrizedFinalization(*owner);
        Check(owner->fid->Parameters().GetParamIdValue(bitmapId) == 17,
              "loaded child and deferred file audiences must both propagate through real finalization");
    }
    for (unsigned malformed = 0; malformed < 5; ++malformed) {
        ++cases;
        CSystemEngine engine; CSystemEngine::Scope context(engine);
        engine.SetLocationDataShortName(CFastStringInt("Data"));
        CSystemFidFile source; engine.GetLocationData()->ConnectLeave(&source);
        Stream stream; stream.Nat(1); stream.Nat(0); stream.Nat(malformed == 0 ? 50001 : 0);
        stream.Nat(malformed == 1 ? 8 : 1); stream.String("Road.Gbx");
        stream.Nat(malformed == 2 ? 32 : 1); stream.Nat(1); stream.Nat(malformed == 3 ? 1 : 0);
        if (malformed == 4) stream.buffer.Empty();
        stream.Rewind(); Archive archive(&source, Archive::Archive_Default);
        Check(archive.DoFidLoadRefs(Archive::Archive_Default, &stream.buffer) == 0,
              "invalid counts, memory file entries, indices and truncation must fail closed");
        Check(Params::ActiveScopeCount() == 0, "malformed references must not leak parameter scopes");
    }
    for (u32 flags = 0; flags < 16; ++flags) {
        ++cases;
        CSystemManagerFile manager;
        std::unique_ptr<CSystemFid> fid(manager.CreateFidFromArchiveFlags(flags));
        Check(fid->ArchiveFlags() == ((flags & 1u) ? flags : 8u), "factory keeps raw file flags, memory factory sets type 8");
        Check((dynamic_cast<CSystemFidFile *>(fid.get()) != nullptr) == ((flags & 1u) != 0u),
              "archive flags are not the legacy public semantic enum values");
    }
}
}  // namespace

extern "C" int __real__ZN17CSystemArchiveNod11LoadFromFidERP6CMwNodP10CSystemFidNS_8EArchiveE(
        CMwNod *&, CSystemFid *, Archive::EArchive);
extern "C" int __wrap__ZN17CSystemArchiveNod11LoadFromFidERP6CMwNodP10CSystemFidNS_8EArchiveE(
        CMwNod *&out, CSystemFid *fid, Archive::EArchive mode) {
    if (!controlLoad) return __real__ZN17CSystemArchiveNod11LoadFromFidERP6CMwNodP10CSystemFidNS_8EArchiveE(out, fid, mode);
    Check(mode == Archive::Archive_Default && (fid == original || fid == target), "nested loading must use selected FID and mode 7");
    const unsigned which = fid == target;
    const auto &params = Params::GetCurrentParameters();
    Check(params.GetParamIdValue(bitmapId) == 17, "target bitmap parameter must survive filtering");
    loads.emplace_back(which + 1, params.GetParamIdValue(shaderId) == 0);
    out = nullptr;
    if (!nestedSuccess || (which && failingRemap)) return 0;
    auto *variant = new CSystemFidFile;
    variants[which] = variant;
    variant->Parameters() = params;
    fid->ParametrizedAddFid(variant);
    auto node = MakeMwNod<CMwNod>(); variant->SetNod(node.Get()); out = node.Get();
    loadedNodes.push_back(node);
    return 1;
}
extern "C" void __real__ZNK20CSystemFidParameters5RemapERP10CSystemFidS2_RS_P6CMwNod(
        const Params *, CSystemFid *&, CSystemFid *&, Params &, CMwNod *);
extern "C" void __wrap__ZNK20CSystemFidParameters5RemapERP10CSystemFidS2_RS_P6CMwNod(
        const Params *params, CSystemFid *&source, CSystemFid *&selected, Params &collected, CMwNod *owner) {
    if (controlLoad) ++remapCalls;
    if (controlLoad) Check(params->GetParamIdValue(shaderId) == 11,
                          "cached FID parameters must remain lower priority than the caller");
    __real__ZNK20CSystemFidParameters5RemapERP10CSystemFidS2_RS_P6CMwNod(params, source, selected, collected, owner);
}

int main(int argc, char **argv) {
    if (argc < 2 || argc > 4) return 2;
    const bool callbacksOnly = std::string(argv[1]) == "--callbacks-only";
    const bool foldersOnly = std::string(argv[1]) == "--folders-only";
    const int first = (callbacksOnly || foldersOnly) ? 2 : 1;
    if (argc <= first) return 2;
    std::ostringstream trace;
    if (!callbacksOnly) TestFolderReferences(trace);
    if (!foldersOnly) TestCallbacks(trace);
    if (!callbacksOnly && !foldersOnly) { TestControl(trace); TestFinalizationAndFailures(); }
    const std::string actual = trace.str();
    std::ifstream input(argv[first], std::ios::binary);
    std::string expected, line;
    while (std::getline(input, line)) {
        if ((!callbacksOnly || line.front() == 'C') && (!foldersOnly || line.front() == 'R')) expected += line + '\n';
    }
    Check(!expected.empty() && actual == expected, "portable reference trace must equal unchanged native execution");
    if (argc > first + 1) { std::ofstream output(argv[first + 1], std::ios::binary); output << actual; }
    std::cout << cases << " cases, " << checks << " checks, " << failures << " failures\n";
    return failures == 0 ? 0 : 1;
}
