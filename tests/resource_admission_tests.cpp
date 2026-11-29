#include "engine/core/cmw_nod.h"
#include "engine/resources/system_engine.h"
#include "engine/resources/system_fid_file.h"
#include "engine/resources/system_fid_memory.h"
#include "engine/resources/system_fid_parameter_types.h"
#include "engine/resources/system_fids.h"
#include "engine/resources/system_manager_file.h"
#include "format/archive/system_archive_nod.h"

#include <array>
#include <fstream>
#include <iostream>
#include <new>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using Params = CSystemFidParameters;
using Archive = CSystemArchiveNod;
unsigned checks = 0, failures = 0, cases = 0;
void Check(bool value, const char *message) {
    ++checks;
    if (!value) {
        if (failures < 16) std::cerr << message << '\n';
        ++failures;
    }
}
std::string Text(const CFastStringInt &value) {
    std::string result;
    for (char16_t ch : value.View()) {
        Check(ch < 128, "this native trace has an ASCII CRT boundary");
        result.push_back(static_cast<char>(ch));
    }
    return result;
}
std::string FolderName(CSystemFids *location) {
    if (location == nullptr) return "<null>";
    auto *folder = dynamic_cast<CSystemFidsFolder *>(location);
    Check(folder != nullptr, "trace location must be a folder");
    return (folder->Parent() != nullptr ? FolderName(folder->Parent()) + "\\" : "") + Text(folder->DirName());
}
struct File : CSystemFidFile {
    unsigned updates = 0;
    void UpdatedFileName() override { ++updates; }
};

void TestPaths(std::ostream &trace, bool extended) {
    CSystemEngine engine;
    CSystemEngine::Scope context(engine);
    const char *paths[] = {"Road.Gbx", "New\\Road.Gbx", "Existing\\Leaf\\Wall.Gbx",
        "Existing\\Next\\Sign.Gbx", "existing\\leaf\\wall.gbx", "Existing\\Leaf\\",
        "Root\\Road.Gbx", "Root\\Existing\\Leaf\\Wall.Gbx", "", "A/B/C.Gbx",
        "A\\\\B\\\\C.Gbx", "..\\Road.Gbx", ".\\Road.Gbx", "A\\..\\B.Gbx", "A?B.Gbx", "//server/share/test.Gbx"};
    for (unsigned merge = 0; merge < 2; ++merge)
    for (unsigned reg = 0; reg < 2; ++reg)
    for (unsigned seed = 0; seed < 2; ++seed)
    for (unsigned n = 0; n < std::size(paths); ++n) {
        ++cases;
        CSystemFidsFolder root;
        root.SetDirName(CFastStringInt("Root"));
        if (seed) root.FindOrAddLocationDown(CFastStringInt("Existing\\Leaf"), nullptr, 0);
        File file;
        file.SetFileName(CFastStringInt(paths[n]));
        root.ConnectLeave(&file);
        file.updates = 0;
        if (merge) file.MergeLocation(static_cast<int>(reg));
        else file.ConcatLocation(static_cast<int>(reg));
        trace << "P\t" << merge << '\t' << reg << '\t' << seed << '\t' << n << '\t'
              << file.updates << '\t' << (engine.FindFidFile(&file) == &file) << '\t'
              << FolderName(file.Location()) << '\t' << Text(file.FileName()) << '\n';
    }
    if (!extended) return;
    const char *names[] = {"", "Existing/Leaf", "existing\\LEAF\\", "New/Next",
        "New\\..\\Leaf", "..\\Bad", "./Plain", "A?B"};
    for (unsigned update = 0; update < 2; ++update)
    for (unsigned n = 0; n < std::size(names); ++n) {
        ++cases;
        CSystemFidsFolder root;
        root.SetDirName(CFastStringInt("Root"));
        root.FindOrAddLocationDown(CFastStringInt("Existing\\Leaf"), nullptr, 0);
        u32 created = 99;
        auto *result = root.FindOrAddLocationDown(CFastStringInt(names[n]), &created, static_cast<int>(update));
        trace << "F\t" << update << '\t' << n << '\t' << created << '\t' << FolderName(result) << '\n';
    }
    for (unsigned route = 0; route < 3; ++route)
    for (unsigned n = 0; n < 5; ++n) {
        ++cases;
        CSystemEngine isolated;
        CSystemEngine::Scope nested(isolated);
        CSystemFidsDrive *drive = nullptr;
        CFastStringInt relative;
        Check(isolated.FindDriveAndRelName(CFastStringInt(":data:\\"), drive, relative) != 0,
              "resolve the data drive");
        drive->SetDriveName(CFastStringInt("Z:\\Game"));
        isolated.SetLocationDataShortName(CFastStringInt("GameData\\"));
        auto *data = isolated.GetLocationData();
        Check(data != drive && data->Parent() == drive, "data location is the configured child, not the drive");
        const char *parts[] = {"Road.Gbx", "New\\Wall.Gbx", "New/Wall.Gbx", "new\\wALL.gBX", "Other\\Sign.Gbx"};
        const std::string name = std::string(route == 0 ? "" : route == 1 ? ":data:\\GameData\\" : "GameData\\") + parts[n];
        auto *where = route == 0 ? data : nullptr;
        int created = 99, again = 99;
        auto *file = isolated.FindOrAddFidAt(where, CFastStringInt(name.c_str()), &created);
        auto *hit = isolated.FindOrAddFidAt(where, CFastStringInt(name.c_str()), &again);
        Check(hit == file && created == 1 && again == 0, "canonical admission must be idempotent");
        trace << "E\t" << route << '\t' << n << '\t' << created << '\t' << again << '\t' << (hit == file)
              << '\t' << FolderName(file->Location()) << '\t' << Text(file->FileName()) << '\n';
    }
}

void TestCanonicalIdentity() {
    ++cases;
    CSystemEngine engine;
    Archive::EngineScope context(engine);
    CSystemFidsFolder root, first, second;
    first.SetDirName(CFastStringInt("Same")); second.SetDirName(CFastStringInt("same"));
    root.AddTree(&first); root.AddTree(&second);
    auto *selected = root.FindOrAddLocationDown(CFastStringInt("sAME"), nullptr, 1);
    Check(selected == &first && Text(first.DirName()) == "sAME" && Text(second.DirName()) == "same",
          "first matching folder wins and only its spelling changes");
    auto *file = engine.FindOrAddFidAt(&root, CFastStringInt("SAME\\Road.Gbx"));
    auto *same = engine.FindOrAddFidAt(&root, CFastStringInt("same/road.GBX"));
    auto *different = engine.FindOrAddFidAt(&second, CFastStringInt("Road.Gbx"));
    Check(file == same && file != different && file->Location() == &first,
          "identity is canonical location plus case-insensitive basename");
    auto *absolute = engine.FindOrAddFidAt(nullptr, CFastStringInt(":data:\\GameData\\Road.Gbx"));
    CSystemFidsDrive *drive = nullptr; CFastStringInt relative;
    engine.FindDriveAndRelName(CFastStringInt(":data:\\"), drive, relative);
    drive->SetDriveName(CFastStringInt("Z:\\Game"));
    Check(engine.FindOrAddFidAt(nullptr, CFastStringInt("Z:\\Game\\GameData\\road.GBX")) == absolute,
          "physical and logical drive names must canonicalize together");
}

struct ParameterNode : CMwNod {
    CMwId id;
    unsigned applyCount = 0;
    explicit ParameterNode(CMwId parameter) : id(parameter) {}
    void ApplyFidParameters(const Params *current, Params *collected,
                           CFastBuffer<SManuallyLoadedFid> &) override {
        ++applyCount;
        Check(collected != nullptr && collected->GetParamIdValue(id) == 0,
              "every admission must reset the archive collector");
        collected->DisableInclusiveDefaultRemap();
        collected->AddParam(Params::SParam_Id(id, current->GetParamIdValue(id), ShaderParameterAudience(), 0));
    }
};
void TestAdmission() {
    CSystemEngine engine;
    Archive::EngineScope context(engine);
    CSystemFidsFolder root, other;
    const CMwId id = CMwId::CreateFromLocalName("AdmissionShader");
    const CMwId bitmapId = CMwId::CreateFromLocalName("AdmissionBitmap");
    auto *base = engine.FindOrAddFidAt(&root, CFastStringInt("Example.Shader.Gbx"));
    base->SetAssetType(AssetType::PlugShader);
    auto original = MakeMwNod<ParameterNode>(id);
    Archive archive;
    {
        ++cases;
        Params initial;
        initial.AddParam(Params::SParam_Id(id, 1, ShaderParameterAudience(), 0));
        Params::Scope parameters(initial, 0);
        archive.ParametrizedFindOrAddFid(base, *original);
        Check(original->fid == base && base->ParametrizedGetAllSubFids().empty(),
              "the first load uses the unpopulated canonical FID without creating a variant");
        archive.ParametrizedFinalization(*original);
        Check(base->Parameters().GetParamIdValue(id) == 1 && base->GetNod(initial) == original.Get(),
              "the first load publishes its consumed parameters through finalization");
    }
    std::array<CMwNodRef<ParameterNode>, 5> loaded;
    loaded[1] = original;
    u32 serial = 0;
    CSystemFid *request = base;
    for (unsigned value : {1u, 2u, 3u, 2u, 1u, 3u, 4u}) {
        ++cases;
        Params current;
        current.AddParam(Params::SParam_Id(id, value, ShaderParameterAudience(), 0));
        current.AddParam(Params::SParam_Id(bitmapId, 9, AssetAudience(AssetType::PlugBitmap), 0));
        Params::Scope parameters(current, 0);
        auto candidate = MakeMwNod<ParameterNode>(id);
        const bool existed = static_cast<bool>(loaded[value]);
        archive.ParametrizedFindOrAddFid(request, *candidate);
        if (existed) {
            Check(candidate->fid == nullptr && base->GetNod(current) == loaded[value].Get(),
                  "admission may not overwrite an already cached node");
        } else {
            auto *variant = dynamic_cast<CSystemFidFile *>(candidate->fid);
            Check(variant != nullptr && variant != base, "a differing parameter scope needs a file variant");
            if (variant == nullptr) continue;
            const std::string expected = "Example.Shader.Gbx?" + std::to_string(serial++);
            Check(Text(variant->FileName()) == expected, "variant name uses the loadable basename and monotonic serial");
            Check(variant->Location() == request->Location(), "variant location comes from the requested FID");
            Check(variant->ParametrizedGetLoadableFid() == base && !variant->UsesDefaultFileLoader(),
                  "new variants need a loadable owner and the parameterized loader");
            Check(variant->GetAssetType() == AssetType::PlugShader &&
                  variant->Parameters().GetParamIdValue(id) == value && variant->Parameters().GetParamIdValue(bitmapId) == 0,
                  "admission simplifies the copied current parameters for the source class");
            archive.ParametrizedFinalization(*candidate);
            Check(candidate->applyCount == 1 && variant->GetNod(current) == candidate.Get(),
                  "admission and instance finalization must publish the same identity");
            loaded[value] = candidate;
            if (value == 3) { other.AddLeave(variant); request = variant; }
        }
        CMwNod *resolved = nullptr;
        Check(Archive::LoadFromFid(resolved, base, Archive::Archive_Default) == 1 && resolved == loaded[value].Get(),
              "admitted and finalized variants must be available through the production cache loader");
    }
    Check(base->ParametrizedGetAllSubFids().size() == 3, "reused variants must not be admitted again");
    for (unsigned kind = 0; kind < 2; ++kind) {
        ++cases;
        std::unique_ptr<CSystemFid> source(kind == 0
                ? static_cast<CSystemFid *>(engine.GetManagerFile().CreateFidResourceFile())
                : static_cast<CSystemFid *>(engine.GetManagerFile().CreateFidMemory()));
        source->SetAssetType(AssetType::PlugShader);
        auto node = MakeMwNod<ParameterNode>(id);
        archive.ParametrizedFindOrAddFid(source.get(), *node);
        Check(node->fid == source.get(), "resource and memory FIDs bypass parameterized file admission");
        archive.ParametrizedFinalization(*node);
        Check(node->applyCount == 0 && source->Parameters().CanCollectInclusiveDefaultRemap(),
              "resource and memory finalization must have no collector");
    }
}

struct DeathObserver : CMwNod {
    CSystemFid *watched = nullptr;
    unsigned notifications = 0;
    void MwIsKilled(CMwNod *node) override {
        ++notifications;
        Check(node->fid == nullptr && watched->LoadedNode() == nullptr,
              "destruction must unbind the cache before dependant notifications");
    }
};
struct OwnedFile : CSystemFidFile {
    unsigned &deaths;
    explicit OwnedFile(unsigned &counter) : deaths(counter) {}
    ~OwnedFile() override { ++deaths; }
};
void TestDestructionProbe() {
    for (bool bound : {false, true}) for (bool observe : {false, true}) {
        ++cases;
        CSystemFidFile fid;
        DeathObserver observer;
        observer.watched = &fid;
        alignas(CMwNod) unsigned char storage[sizeof(CMwNod)];
        auto *node = new (storage) CMwNod;
        if (bound) fid.SetNod(node);
        if (observe) node->MwAddDependant(&observer);
        node->~CMwNod();
        Check(fid.LoadedNode() == nullptr && observer.notifications == static_cast<unsigned>(observe),
              "native destructor unbinds before notifying dependants");
        // Keep the pre-fix regression probe defined even when the cache still
        // points at the old node: recreate its storage before clearing it.
        node = new (storage) CMwNod;
        fid.DetachNod(node);
        node->~CMwNod();
    }
}
void TestLifetime() {
    for (bool bound : {false, true}) for (bool observe : {false, true}) {
        ++cases;
        CSystemFidFile fid;
        auto node = std::make_unique<CMwNod>();
        DeathObserver observer;
        observer.watched = &fid;
        if (bound) fid.SetNod(node.get());
        if (observe) node->MwAddDependant(&observer);
        node.reset();
        Check(fid.LoadedNode() == nullptr && observer.notifications == static_cast<unsigned>(observe),
              "deleting a node must not leave a stale cache entry");
    }
    ++cases;
    CSystemFidFile cached;
    auto counted = MakeMwNod<CMwNod>();
    cached.SetNod(counted.Get());
    counted = nullptr;
    Check(cached.LoadedNode() == nullptr, "final reference release must unbind its cache entry");
    for (bool sameFolder : {false, true}) for (bool folderFirst : {false, true}) {
        ++cases;
        CSystemFidFile base, nextBase;
        auto root = std::make_unique<CSystemFidsFolder>();
        CSystemFidsFolder other;
        unsigned deaths = 0;
        auto owned = std::make_unique<OwnedFile>(deaths);
        auto *child = owned.get();
        root->AdoptLeave(std::move(owned));
        base.ParametrizedAddFid(child);
        base.ParametrizedAddFid(child);
        Check(base.ParametrizedGetAllSubFids().size() == 1 && child->Location() == root.get(),
              "adopting a canonical variant preserves its registration and transfers ownership once");
        if (!sameFolder) other.AddLeave(child);
        nextBase.ParametrizedAddFid(child);
        Check(base.ParametrizedGetAllSubFids().empty() && child->ParametrizedGetLoadableFid() == &nextBase,
              "moving a variant transfers its existing loadable owner");
        if (folderFirst) root.reset();
        Check(deaths == 0, "folder destruction must not delete a parent-owned variant");
        CSystemEngine engine;
        engine.RemoveAndDeleteFid(child);
        Check(deaths == 1 && nextBase.ParametrizedGetAllSubFids().empty(),
              "a transferred variant is deleted exactly once and unregisters from both owners");
    }
    ++cases;
    auto parent = std::make_unique<CSystemFidFile>();
    CSystemFidsFolder location;
    auto *child = new CSystemFidFile;
    child->SetFileName(CFastStringInt("Child"));
    location.AdoptLeave(std::unique_ptr<CSystemFid>(child));
    parent->ParametrizedAddFid(child);
    auto node = MakeMwNod<CMwNod>();
    child->SetNod(node.Get());
    parent.reset();
    Check(node->fid == nullptr && location.FindFid(CFastStringInt("Child"), 0, CSystemFids::FindWay_ChildrenOnly) == nullptr,
          "destroying the loadable owner unbinds surviving nodes and removes variant registrations");
}

void TestContext() {
    ++cases;
    Check(CSystemEngine::GetCurrent() == nullptr, "System context must not leak");
    CSystemEngine engine, nested;
    {
        Archive::EngineScope context(engine);
        Check(CSystemEngine::GetCurrent() == &engine, "archive and folder factories share the same System context");
        { CSystemEngine::Scope scope(nested); Check(CSystemEngine::GetCurrent() == &nested, "nested System context"); }
        Check(CSystemEngine::GetCurrent() == &engine, "nested context restores its predecessor");
    }
    Check(CSystemEngine::GetCurrent() == nullptr, "outer context restores null");
    CSystemFidsFolder root;
    bool rejected = false;
    try { root.FindOrAddLocationDown(CFastStringInt("New"), nullptr, 0); }
    catch (const std::logic_error &) { rejected = true; }
    Check(rejected, "missing host context is explicit, not a guessed alternate factory");
}
}  // namespace

int main(int argc, char **argv) {
    if (argc == 2 && std::string(argv[1]) == "--destruction-probe") {
        TestDestructionProbe();
    } else if (argc == 2 && std::string(argv[1]) == "--lifetime-only") {
        TestLifetime();
    } else {
        const bool pathProbe = argc > 1 && std::string(argv[1]) == "--path-probe";
        const int fixtureIndex = pathProbe ? 2 : 1;
        if (argc <= fixtureIndex) { std::cerr << "native trace fixture required\n"; return 2; }
        std::ostringstream trace;
        TestPaths(trace, !pathProbe);
        std::ifstream fixture(argv[fixtureIndex]);
        Check(fixture.good(), "open native path trace fixture");
        std::istringstream actual(trace.str());
        std::string expectedLine, actualLine;
        unsigned line = 0;
        while (std::getline(fixture, expectedLine)) {
            if (pathProbe && expectedLine.rfind("P\t", 0) != 0) break;
            ++line;
            Check(static_cast<bool>(std::getline(actual, actualLine)) && actualLine == expectedLine,
                  "portable path trace differs from unchanged native routines");
            if (actualLine != expectedLine && failures < 16) std::cerr << "row " << line << ": " << actualLine << " != " << expectedLine << '\n';
        }
        Check(line == (pathProbe ? 128u : 159u) && !std::getline(actual, actualLine), "native path trace length");
        if (argc > fixtureIndex + 1) { std::ofstream output(argv[fixtureIndex + 1]); output << trace.str(); Check(output.good(), "write portable trace"); }
        if (!pathProbe) {
            TestCanonicalIdentity();
            TestAdmission();
            TestDestructionProbe();
            TestLifetime();
            TestContext();
        }
    }
    std::cout << cases << " cases, " << checks << " checks, " << failures << " failures\n";
    return failures != 0;
}
