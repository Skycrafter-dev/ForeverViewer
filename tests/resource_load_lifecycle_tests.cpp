#include "format/archive/system_archive_nod.h"
#include "engine/resources/system_engine.h"
#include "engine/resources/system_fid_file.h"
#include "engine/resources/system_fid_parameter_types.h"
#include "engine/resources/system_fids.h"
#include "engine/rendering/plug_shader.h"
#include "engine/rendering/plug_tree.h"
#include "engine/rendering/plug_visual.h"

#include <array>
#include <cstdio>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using Params = CSystemFidParameters;
unsigned checks = 0, failures = 0, cases = 0;
void Check(bool condition, const char *message) {
    ++checks;
    if (!condition) {
        if (failures < 12) std::cerr << message << '\n';
        ++failures;
    }
}
bool tracing = false;
std::vector<u32> trace;
const Params *fixtureCurrent = nullptr;
Params *fixtureOwner = nullptr, *fixtureCollector = nullptr;
std::array<const Params *, 5> fixtureChildren{};
void Record(u32 code) { if (tracing) trace.push_back(code); }

struct Node : CMwNod {
    bool exclusive = false;
    unsigned calls = 0;
    CFastBuffer<SManuallyLoadedFid> reports;
    void ApplyFidParameters(const Params *current, Params *collected,
                           CFastBuffer<SManuallyLoadedFid> &output) override {
        ++calls;
        Record(100);
        Check(current == fixtureCurrent && collected == fixtureCollector,
              "Apply must receive current scope and the archive collector");
        Check(output.empty(), "manual dependencies must start empty");
        if (exclusive) collected->DisableInclusiveDefaultRemap();
        output = reports;
    }
};

void Write(FILE *out, const std::vector<u32> &words) {
    if (out != nullptr) {
        Check(std::fwrite(words.data(), sizeof(u32), words.size(), out) == words.size(),
              "write trace");
    }
}

void TestFinalization(FILE *out) {
    for (u32 present = 0; present < 2; ++present)
    for (u32 inclusive = 0; inclusive < 2; ++inclusive)
    for (u32 applyExclusive = 0; applyExclusive < 2; ++applyExclusive)
    for (u32 count = 0; count <= 5; ++count)
    for (u32 mask = 0; mask < 32; ++mask)
    for (u32 deferred = 0; deferred < 2; ++deferred)
    for (u32 currentInclusive = 0; currentInclusive < 2; ++currentInclusive)
    for (u32 sets = 0; sets < 2; ++sets) {
        ++cases;
        Node node;
        CSystemFid base, deferredFid;
        base.SetAssetType(AssetType::PlugShader);
        auto *owner = new CSystemFid;
        base.ParametrizedAddFid(owner);
        owner->SetNod(&node);
        deferredFid.SetAssetType(AssetType::PlugBitmap);
        std::array<CSystemFid, 5> children, remapTargets;
        Params current(Params::None), collector(Params::None);
        if (!inclusive) collector.DisableInclusiveDefaultRemap();
        if (!currentInclusive) current.DisableInclusiveDefaultRemap();
        CFastBuffer<CSystemFid *> childFids, deferredFids;
        for (u32 index = 0; index < 5; ++index) {
            children[index].SetAssetType(AssetType::PlugBitmap);
            if (!(mask & (1u << index))) children[index].Parameters().DisableInclusiveDefaultRemap();
            children[index].Parameters().AddParam(Params::SParam_Fid(
                    &remapTargets[index], nullptr, CFastString("child"), index));
            fixtureChildren[index] = &children[index].Parameters();
            if (index < count) childFids.push_back(&children[index]);
        }
        if (deferred) deferredFids.push_back(&deferredFid);
        if (sets) {
            for (unsigned index = 0; index < 4; ++index) {
                const std::string name = std::to_string(index);
                current.AddParam(Params::SParam_Set(
                        index == 1 ? owner : &base, CFastString(name.c_str()),
                        CFastStringInt(index == 3 ? "" : "value"),
                        AssetAudience(index == 2 ? AssetType::PlugBitmap : AssetType::PlugShader)));
            }
        }
        fixtureCurrent = &current;
        fixtureCollector = &collector;
        fixtureOwner = &owner->Parameters();
        node.exclusive = applyExclusive;
        Params *active = present ? &collector : nullptr;
        trace.clear(); tracing = true;
        CSystemArchiveNod::ParametrizedFinalization(node, active, deferredFids, childFids,
                [&](CMwNod &target, const CFastString &name, const CFastStringInt &value) {
                    Check(&target == &node && name.String() == "0" && value.View() == u"value",
                          "only the assignment to the loadable owner is applied");
                    Record(20);
                });
        tracing = false;
        Check(active == nullptr, "finalization must release its active collector");
        Check(node.calls == present, "no-collector finalization must not call Apply");
        std::vector<u32> expected;
        bool finalInclusive = true;
        std::vector<u32> order;
        if (present) {
            if (sets) expected = {10, 20, 11};
            expected.push_back(100);
            finalInclusive = inclusive && !applyExclusive;
            for (u32 index = 0; index < count; ++index) order.push_back(index);
            for (u32 index = 0; index < count; ++index) {
                if (!(mask & (1u << index))) { std::swap(order[0], order[index]); break; }
            }
            for (u32 index : order) {
                expected.push_back(200 + index);
                finalInclusive &= (mask & (1u << index)) != 0;
            }
            if (deferred) { expected.push_back(300); finalInclusive &= currentInclusive != 0; }
            if (!finalInclusive) expected.push_back(400);
            expected.push_back(500); expected.push_back(600);
        } else expected.push_back(900);
        Check(trace == expected, "native finalization operation order");
        Check(owner->Parameters().CanCollectInclusiveDefaultRemap() == finalInclusive,
              "final inclusion flag");
        std::vector<u32> actualOrder;
        owner->Parameters().VisitDirectFidRemaps([&](const auto &param) {
            for (u32 index = 0; index < 5; ++index) {
                if (param.fid == &remapTargets[index]) actualOrder.push_back(index);
            }
        });
        Check(actualOrder == order, "final child remap ordering must be retained");
        Check(deferredFids.size() == (present ? 0u : deferred) &&
                      childFids.size() == (present ? 0u : count),
              "only collected loads consume dependency lists");
        Write(out, {present,inclusive,applyExclusive,count,mask,deferred,currentInclusive,sets,
                    static_cast<u32>(deferredFids.size()),static_cast<u32>(childFids.size()),
                    static_cast<u32>(owner->Parameters().CanCollectInclusiveDefaultRemap()),
                    static_cast<u32>(trace.size())});
        Write(out, trace);
        fixtureCurrent = nullptr;
    }
}

void TestCache() {
    using Archive = CSystemArchiveNod;
    CSystemEngine engine, otherEngine;
    auto baseShader = MakeMwNod<CPlugShader>();
    auto firstShader = MakeMwNod<CPlugShader>();
    auto secondShader = MakeMwNod<CPlugShader>();
    auto visual = MakeMwNod<CPlugVisual>();
    CSystemFidsFolder folder, otherFolder;
    CSystemFidFile base, alias, wrongFolder, unregistered;
    for (auto *fid : {&base, &alias, &wrongFolder, &unregistered}) {
        fid->SetFileName(CFastStringInt("Example.Shader.Gbx"));
        fid->SetAssetType(AssetType::PlugShader);
    }
    folder.AddLeave(&base); folder.ConnectLeave(&alias);
    otherFolder.ConnectLeave(&wrongFolder);
    alias.SetFileName(CFastStringInt("eXAMPLE.sHADER.gBX"));
    base.SetNod(baseShader.Get());
    const CMwId id = CMwId::CreateFromLocalName("LoadLifecycle");
    const auto finalize = [&](CPlugShader &shader, unsigned value) {
        Params requested, collector;
        requested.AddParam(Params::SParam_Id(id, value, ShaderParameterAudience(), 0));
        Params::Scope parameters(requested, 0);
        Params *active = &collector;
        CFastBuffer<CSystemFid *> deferred, children;
        CSystemArchiveNod::ParametrizedFinalization(shader, active, deferred, children);
        Check(active == nullptr && shader.fid->Parameters().GetParamIdValue(id) == value,
              "cache identity must come from real load finalization");
    };
    finalize(*baseShader, 1);
    auto *first = new CSystemFidFile;
    base.ParametrizedAddFid(first); first->SetNod(firstShader.Get());
    finalize(*firstShader, 2);
    auto *second = new CSystemFidFile;
    base.ParametrizedAddFid(second); second->SetNod(secondShader.Get());
    finalize(*secondShader, 3);
    folder.AddLeave(first); folder.AddLeave(second);
    first->SetFileName(CFastStringInt("Example.Shader.Gbx?1"));
    second->SetFileName(CFastStringInt("Example.Shader.Gbx?2"));
    Archive beforeScope;
    CMwNod *out = baseShader.Get();
    Check(beforeScope.DoFindNod(out, &alias) == 0 && out == baseShader.Get(),
          "an unbound archive cannot substitute a raw LoadedNode lookup");
    {
        Archive::EngineScope scope(engine);
        Archive archive;
        for (unsigned value = 0; value < 6; ++value) {
            ++cases;
            Params requested;
            requested.AddParam(Params::SParam_Id(id, value, ShaderParameterAudience(), 0));
            Params::Scope parameters(requested, 0);
            CMwNod *expected = value == 1 ? baseShader.Get() : value == 2 ? firstShader.Get() :
                              value == 3 ? secondShader.Get() : nullptr;
            for (CSystemFid *request : std::array<CSystemFid *, 4>{&base, &alias, first, second}) {
                out = nullptr;
                Check(Archive::LoadFromFid(out, request, Archive::Archive_Default) == (expected != nullptr) &&
                              out == expected, "LoadFromFid must return the current parameter variant");
            }
            for (CSystemFid *request : std::array<CSystemFid *, 3>{&wrongFolder, &unregistered, nullptr}) {
                out = baseShader.Get();
                Check(archive.DoFindNod(out, request) == 0 && out == baseShader.Get(),
                      "a cache miss must preserve the caller's output");
            }
            CPlugTree source, destination;
            source.SetVisual(visual.Get(), baseShader.Get(), nullptr, 0);
            destination.CopyFromModel(&source, 0);
            Check(expected != nullptr ? destination.Shader() == expected :
                          destination.Shader() != baseShader.Get() &&
                          destination.Shader() != firstShader.Get() &&
                          destination.Shader() != secondShader.Get(),
                  "FID-bound model clones must reuse the native parameterized cache");
        }
        Params requested;
        requested.AddParam(Params::SParam_Id(id, 2, ShaderParameterAudience(), 0));
        Params::Scope parameters(requested, 0);
        {
            Archive::EngineScope nested(otherEngine);
            out = nullptr;
            Check(archive.DoFindNod(out, &alias) == 1 && out == firstShader.Get(),
                  "an archive retains its constructor's engine context");
        }
        out = nullptr;
        Check(Archive::LoadFromFid(out, &alias, Archive::Archive_Default) == 1 && out == firstShader.Get(),
              "nested engine scope must restore the previous context");
    }
    out = baseShader.Get();
    Check(Archive::LoadFromFid(out, &alias, Archive::Archive_Default) == 0 && out == nullptr,
          "engine bindings must not leak past their scope");
}

void TestReflectionBoundary() {
    Node node;
    CSystemFid fid;
    fid.SetAssetType(AssetType::PlugShader); fid.SetNod(&node);
    Params current, collector;
    current.AddParam(Params::SParam_Set(&fid, CFastString("Property"), CFastStringInt("value"),
                                      ShaderParameterAudience()));
    fixtureCurrent = &current;
    Params *active = &collector;
    CFastBuffer<CSystemFid *> deferred, children;
    bool rejected = false;
    try { CSystemArchiveNod::ParametrizedFinalization(node, active, deferred, children); }
    catch (const std::logic_error &) { rejected = true; }
    Check(rejected && active == &collector && node.calls == 0,
          "an unavailable reflected setter must not silently publish a completed identity");
    current.ResetAllParameters();
    fid.SetAssetType(AssetType::Unknown);
    rejected = false;
    try { CSystemArchiveNod::ParametrizedFinalization(node, active, deferred, children); }
    catch (const std::logic_error &) { rejected = true; }
    Check(rejected && active == &collector && node.calls == 0,
          "missing reflected class metadata must not turn the owner into a wildcard");
    fixtureCurrent = nullptr;
}

void TestParameterEffects() {
    const CMwId consumed = CMwId::CreateFromLocalName("ConsumedByChild");
    const CMwId unused = CMwId::CreateFromLocalName("UnusedByChild");
    const CMwId bitmapOnly = CMwId::CreateFromLocalName("BitmapOnly");
    for (const AssetType type : {AssetType::PlugShaderApply, AssetType::SceneEngine})
    for (bool exclusive : {false, true}) {
        ++cases;
        Node node;
        CSystemFid owner, loadable, otherDeferred, defaultTarget;
        owner.SetAssetType(type); owner.SetNod(&node);
        loadable.SetAssetType(AssetType::PlugBitmap);
        otherDeferred.SetAssetType(AssetType::PlugBitmap);
        auto *child = new CSystemFid;
        loadable.ParametrizedAddFid(child);
        if (exclusive) child->Parameters().DisableInclusiveDefaultRemap();
        child->Parameters().AddDefaultFidRemap(&defaultTarget);
        child->Parameters().AddParam(Params::SParam_Id(consumed, 7, ShaderParameterAudience(), 0));
        child->Parameters().AddParam(Params::SParam_Id(bitmapOnly, 9, AssetAudience(AssetType::PlugBitmap), 0));
        Params current(Params::None), collector(Params::None);
        current.AddParam(Params::SParam_Id(consumed, 8, ShaderParameterAudience(), 0));
        current.AddParam(Params::SParam_Id(unused, 10, ShaderParameterAudience(), 0));
        current.AddParam(Params::SParam_Id(bitmapOnly, 11, AssetAudience(AssetType::PlugBitmap), 0));
        fixtureCurrent = &current; fixtureCollector = &collector;
        Params *active = &collector;
        CFastBuffer<CSystemFid *> deferred, children;
        deferred.Values() = {&loadable, &otherDeferred};
        node.reports.Values() = {{child, 0u}};
        CSystemArchiveNod::ParametrizedFinalization(node, active, deferred, children);
        Check(active == nullptr && deferred.empty() && children.empty(),
              "manual dependencies join finalization and retire their deferred loadable FID");
        const auto &result = owner.Parameters();
        if (type == AssetType::SceneEngine) {
            Check(!result.HasNonDefaultParameters() && result.CanCollectInclusiveDefaultRemap(),
                  "the native non-parametrizable SceneEngine must collapse to inclusive None");
        } else {
            Check(result.GetParamIdValue(consumed) == (exclusive ? 8u : 7u),
                  "exclusive children require current-scope parent parameters to win");
            Check(result.GetParamIdValue(unused) == (exclusive ? 10u : 0u),
                  "inclusive loads must not import unconsumed parent parameters");
            Check(result.GetParamIdValue(bitmapOnly) == 0u,
                  "deferred class merges must still be simplified for the parent class");
            unsigned defaults = 0;
            result.VisitDirectFidRemaps([&](const auto &param) {
                if (param.fid == &defaultTarget && param.IsDefault()) ++defaults;
            });
            Check(defaults == (exclusive ? 0u : 1u),
                  "exclusive finalization must remove defaults, not merely nondefault keys");
        }
        children.push_back(child); deferred.push_back(&loadable);
        CSystemArchiveNod::ParametrizedFinalization(node, active, deferred, children);
        Check(!owner.Parameters().HasNonDefaultParameters() &&
                      owner.Parameters().CanCollectInclusiveDefaultRemap() && node.calls == 1,
              "finalizing without a collector resets existing owner parameters to None");
        Check(children.size() == 1 && deferred.size() == 1,
              "no-collector finalization leaves pending dependency buffers alone");
        fixtureCurrent = nullptr;
    }
}
}

extern "C" const Params &__real__ZN20CSystemFidParameters20GetCurrentParametersEv();
extern "C" const Params &__wrap__ZN20CSystemFidParameters20GetCurrentParametersEv() {
    return fixtureCurrent ? *fixtureCurrent : __real__ZN20CSystemFidParameters20GetCurrentParametersEv();
}
extern "C" int __real__ZN20CSystemFidParameters8AddParamERKNS_6SParamE(Params *, const Params::SParam &);
extern "C" int __wrap__ZN20CSystemFidParameters8AddParamERKNS_6SParamE(Params *self, const Params::SParam &param) {
    if (tracing && self == fixtureCollector && param.Category() == Params::SParam::ECategory::Set)
        Record(10 + static_cast<unsigned>(std::stoul(static_cast<const Params::SParam_Set &>(param).paramName.String())));
    return __real__ZN20CSystemFidParameters8AddParamERKNS_6SParamE(self,param);
}
extern "C" int __real__ZN20CSystemFidParameters16MergeForAudienceERKS_RK13AssetAudience(Params *, const Params &, const AssetAudience &);
extern "C" int __wrap__ZN20CSystemFidParameters16MergeForAudienceERKS_RK13AssetAudience(Params *self, const Params &source, const AssetAudience &audience) {
    if (tracing) {
        if (&source == fixtureCurrent) Record(400);
        else for (u32 index = 0; index < 5; ++index) if (&source == fixtureChildren[index]) Record(200 + index);
    }
    return __real__ZN20CSystemFidParameters16MergeForAudienceERKS_RK13AssetAudience(self,source,audience);
}
extern "C" int __real__ZN20CSystemFidParameters16MergeForClassIdsERKS_RK11CFastBufferIP10CSystemFidE(Params *, const Params &, const CFastBuffer<CSystemFid *> &);
extern "C" int __wrap__ZN20CSystemFidParameters16MergeForClassIdsERKS_RK11CFastBufferIP10CSystemFidE(Params *self, const Params &source, const CFastBuffer<CSystemFid *> &fids) {
    Record(300);
    return __real__ZN20CSystemFidParameters16MergeForClassIdsERKS_RK11CFastBufferIP10CSystemFidE(self,source,fids);
}
extern "C" void __real__ZN20CSystemFidParameters19SimplifyForAudienceERK13AssetAudience(Params *, const AssetAudience &);
extern "C" void __wrap__ZN20CSystemFidParameters19SimplifyForAudienceERK13AssetAudience(Params *self, const AssetAudience &audience) {
    Record(500);
    __real__ZN20CSystemFidParameters19SimplifyForAudienceERK13AssetAudience(self,audience);
}
extern "C" Params &__real__ZN20CSystemFidParametersaSERKS_(Params *, const Params &);
extern "C" Params &__wrap__ZN20CSystemFidParametersaSERKS_(Params *self, const Params &source) {
    if (tracing && self == fixtureOwner) Record(&source == fixtureCollector ? 600 : 900);
    return __real__ZN20CSystemFidParametersaSERKS_(self,source);
}

int main(int argc, char **argv) {
    const bool cacheOnly = argc == 2 && std::string(argv[1]) == "--cache-only";
    FILE *out = argc == 2 && !cacheOnly ? std::fopen(argv[1], "wb") : nullptr;
    if (argc == 2 && !cacheOnly && !out) return 2;
    if (!cacheOnly) { TestFinalization(out); TestReflectionBoundary(); TestParameterEffects(); }
    TestCache();
    if (out) Check(std::fclose(out) == 0, "close trace");
    std::cout << cases << " cases, " << checks << " checks, " << failures << " failures\n";
    return failures == 0 ? 0 : 1;
}
