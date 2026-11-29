#include "engine/rendering/plug_shader.h"
#include "engine/rendering/plug_material_custom_parameters.h"
#include "engine/resources/plug_file_gpu.h"
#include "engine/resources/system_fid_file.h"
#include "format/archive/system_archive_nod.h"

#include <cstring>
#include <fstream>
#include <functional>
#include <iostream>
#include <sstream>
#include <stdexcept>

namespace {
using Params = CSystemFidParameters;
using Effect = CPlugMaterialCustom::SGpuFx;
using Skip = SPlugGpuParamSkipSampler;
unsigned checks = 0, records = 0;
void Check(bool value, const char *message) { ++checks; if (!value) throw std::runtime_error(message); }
CMwId Id(u32 number) { CMwId id; id.SetNumber(number); return id; }
float Float(u32 word) { float value; std::memcpy(&value, &word, 4); return value; }
u32 Word(float value) { u32 word; std::memcpy(&word, &value, 4); return word; }
struct Gpu : CPlugFileGPU {
    bool accepted = true;
    unsigned compiles = 0;
    bool Compile(int force, std::string *) override {
        Check(force == 1, "Wrong native compilation force"); ++compiles;
        if (accepted) Publish(0xffff0300u, fx_);
        return accepted;
    }
    void SetState(PlugGpuFxState state, bool ready = false) {
        fx_ = std::move(state); if (ready) Publish(0xffff0300u, fx_);
    }
};
std::function<int(CMwNod *&, CSystemFid *)> load;
std::vector<std::string> Fields(const std::string &line) {
    std::vector<std::string> result; std::istringstream stream(line); std::string field;
    while (std::getline(stream, field, '\t')) result.push_back(field);
    return result;
}
unsigned Number(const std::vector<std::string> &row, std::size_t i) { return std::stoul(row.at(i)); }
void AddSkip(Params &params, unsigned id, bool pass, bool value, bool shaderAudience = false) {
    Skip parameter(Id(id), pass ? Skip::EKind::ShaderPass : Skip::EKind::Material,
                   shaderAudience ? AssetAudience(AssetType::PlugShader) :
                   AssetAudience({AssetType::PlugFileVHlsl, AssetType::PlugFileGPUP}));
    parameter.skip = value; params.AddParam(parameter);
}
unsigned Skips(const Params &parameters, bool pass) {
    unsigned mask = 0;
    for (unsigned i = 0; i < 4; ++i) {
        Skip query(Id(100 + i), pass ? Skip::EKind::ShaderPass : Skip::EKind::Material, {});
        parameters.GetParamValue(query);
        if (query.skip) mask |= 1u << i;
    }
    return mask;
}
void NativeScope(const std::vector<std::string> &row) {
    const auto p = Number(row, 1), e = Number(row, 2), o = Number(row, 3);
    Params outer; CPlugShaderPass pass; CSystemFidFile source; auto gpu = MakeMwNod<Gpu>();
    std::vector<CMwId> ids, extra;
    for (unsigned i = 0; i < 3; ++i) {
        if (p & (1u << i)) { ids.push_back(Id(100 + i)); ids.push_back(Id(100 + i)); }
        if (e & (1u << i)) extra.push_back(Id(100 + i));
    }
    pass.SetSamplerSkips(ids);
    for (unsigned i = 0; i < 4; ++i) AddSkip(outer, 100 + i, true, o & (1u << (i % 2)), o & 2);
    AddSkip(outer, 103, false, true);
    load = [&](CMwNod *&output, CSystemFid *fid) {
        Check(fid == &source, "Pass load changed FID identity");
        const auto &current = Params::GetCurrentParameters();
        Check(Skips(current, true) == Number(row, 7) && Skips(current, false) == 8,
              "Native pass/material skip scope mismatch");
        Check(Params::ActiveScopeCount() == Number(row, 8), "Unexpected pass skip frame");
        for (unsigned i = 0; i < 3; ++i) if ((p | e) & (1u << i)) {
            Skip query(Id(100 + i), Skip::EKind::ShaderPass, {}); current.GetParamValue(query);
            Check(query.MatchesAudience(AssetAudience(AssetType::PlugFileVHlsl)) &&
                  query.MatchesAudience(AssetAudience(AssetType::PlugFilePHlsl)) &&
                  !query.MatchesAudience(AssetAudience(AssetType::PlugFileGPUV)) &&
                  !query.MatchesAudience(AssetAudience(AssetType::PlugShader)), "Wrong native skip audience");
        }
        output = Number(row, 5) ? gpu.Get() : nullptr; return Number(row, 4);
    };
    {
        Params::Scope frame(outer, 1);
        const auto *result = pass.LoadFileGpuWithParams(&source, e ? &extra : nullptr);
        Check((result == gpu.Get()) == bool(Number(row, 6)), "Native failed-load node was dropped");
        Check(Params::ActiveScopeCount() == 1 && Skips(Params::GetCurrentParameters(), true) == Number(row, 9),
              "Pass sampler scope escaped its load");
    }
    Check(Params::ActiveScopeCount() == 0, "Parameter frame leaked");
}
void Populate(Params &params, unsigned n, unsigned iteration) {
    const unsigned count = iteration == 0 ? 4 : iteration == 1 ? 0 : 2;
    for (unsigned i = 0; i < count; ++i) {
        Effect effect; effect.SetId(Id(100 + i % 3)); effect.SetDefault((n + i) & 1);
        effect.SetComponentCount((n + i) % 5); effect.SetRegisterCountAndAlloc((n + i) % 4);
        for (std::size_t j = 0; j < effect.RegisterCount() * 4; ++j) {
            constexpr u32 special[]{0,0x80000000u,0x7fc01234u,0x7f800000u,0xff800000u,0x7f800001u};
            const auto pick = (n + j) % 16;
            const u32 bits = pick < 6 ? special[pick] : 0x3f000000u + n * 1024 + i * 64 + iteration * 16 + j;
            effect.RegisterAt(j / 4)[j % 4] = Float(bits);
        }
        params.AddParam(effect);
    }
    params.AddParam(Params::SParam_Id(Id(199), 17, AnyAssetAudience(), 0));
}
void NativeParameters(const std::vector<std::string> &row, CPlugShaderPass &pass) {
    const auto n = Number(row, 1), iteration = Number(row, 2);
    Params incoming, collected(Params::None); Populate(incoming, n, iteration);
    CFastBuffer<CMwNod::SManuallyLoadedFid> dependencies;
    pass.ApplyFidParameters(&incoming, &collected, dependencies);
    unsigned collectedCount = 0;
    collected.VisitParameters([&](const auto &parameter) {
        Check(parameter.Category() == Params::SParam::ECategory::GpuFx, "Pass collected another category"); ++collectedCount;
    });
    Check(collectedCount == Number(row, 3) && dependencies.empty(), "Native parameter collection mismatch");
    std::size_t cursor = 5;
    for (unsigned i = 0; i < Number(row, 4); ++i) {
        const auto id = Number(row, cursor++), fields = Number(row, cursor++), count = (fields >> 5) & 1023;
        if (iteration != 1) {
            Effect query; query.SetId(Id(id)); query.SetComponentCount((fields >> 2) & 7); query.SetRegisterCountAndAlloc(count);
            Check(collected.GetParamValue(query), "Collected native parameter missing");
            Check(query.IsDefault() == int(fields & 1), "Collected default parameter changed");
            for (unsigned j = 0; j < count * 4; ++j)
                Check(Word(query.RegisterAt(j / 4)[j % 4]) == std::stoul(row.at(cursor + j), nullptr, 16),
                      "Collected native parameter value changed");
        }
        cursor += count * 4;
    }
    for (unsigned stage = 0; stage < 2; ++stage) {
        PlugGpuFxState state; state.values.resize(32);
        for (unsigned i = 0; i < 3; ++i)
            state.loads.push_back({Id(100 + i), 4u | (((n + i) % 4) << 3) | ((1 + n % 2) << 9) | ((i * 8) << 19)});
        auto gpu = MakeMwNod<Gpu>(); gpu->SetState(state, true);
        pass.SetFileGpu(stage, stage == 1 && (n & 4) ? nullptr : gpu.Get());
        auto &values = pass.FxState(stage).values; values.resize(32);
        for (unsigned i = 0; i < 128; ++i) values[i / 4][i % 4] = Float(0xbf000000 + stage * 65536 + i);
        // The lookup is against the GPU's descriptors, not the archived pass copy.
        pass.FxState(stage).loads = {{Id(999), 4u | 8u | 512u}};
        pass.ApplyFidParamGpuFxs(stage);
        for (unsigned i = 0; i < 128; ++i)
            Check(Word(values[i / 4][i % 4]) == std::stoul(row.at(cursor++), nullptr, 16), "Native float4 application mismatch");
    }
    Check(cursor == row.size(), "Incomplete native parameter record");
}
PlugGpuFxState Single(unsigned id, float value) { return {{{Id(id), 4u | 8u | 512u}}, {{{value, 2, 3, 4}}}}; }
void NativeOrchestration(const std::vector<std::string> &row) {
    const auto sources = Number(row, 1), previous = Number(row, 2), custom = Number(row, 3);
    const auto returns = Number(row, 4), accept = Number(row, 5);
    CSystemFidFile fids[2]; auto old = MakeMwNod<Gpu>(); old->SetState(Single(100, 10), true);
    auto a = MakeMwNod<Gpu>(), b = MakeMwNod<Gpu>(); std::array<Gpu *, 2> next{a.Get(), b.Get()};
    CPlugShaderPass pass;
    for (unsigned stage = 0; stage < 2; ++stage) {
        if (previous & (1u << stage)) pass.SetFileGpu(stage, old.Get());
        if (sources & (1u << stage)) pass.SetSourceFid(stage, &fids[stage]);
        next[stage]->accepted = accept & (1u << stage); next[stage]->SetState(Single(101, 30));
    }
    old->SetState(Single(101, 40));
    if (custom) {
        Params incoming, collected; Effect effect; effect.SetId(Id(101)); effect.SetDefault(false);
        effect.SetComponentCount(1); effect.RegisterAt(0) = {5, 6, 7, 8}; incoming.AddParam(effect);
        CFastBuffer<CMwNod::SManuallyLoadedFid> dependencies; pass.ApplyFidParameters(&incoming, &collected, dependencies);
    }
    unsigned loads = 0;
    load = [&](CMwNod *&out, CSystemFid *fid) {
        unsigned stage = fid == &fids[0] ? 0 : 1;
        Check(fid == &fids[stage] && (sources & (1u << stage)), "Unexpected stage load");
        if (stage == 0) Check(loads == 0, "Native stage load ordering changed"); ++loads;
        out = returns ? next[stage] : nullptr; return 0;
    };
    pass.LoadGpuFromFiles();
    Check(loads == unsigned(bool(sources & 1)) + unsigned(bool(sources & 2)), "Missing stage load");
    for (unsigned stage = 0; stage < 2; ++stage) {
        auto *gpu = pass.FileGpu(stage); const unsigned token = gpu == old.Get() ? 3 : gpu ? stage + 1 : 0;
        Check(token == Number(row, 6 + stage), "Native GPU replacement/retention differs");
        Check(next[stage]->compiles == unsigned(bool((sources & (1u << stage)) && returns)), "Native compile admission differs");
        if (gpu) {
            Check(pass.FxState(stage).loads.at(0).name == Id(101), "Existing GPU layout was not updated");
            const float expected = custom && (sources & (1u << stage)) ? 5 : gpu == old.Get() ? 40 : 30;
            Check(pass.FxState(stage).values.at(0)[0] == expected, "File-only custom values or update ordering differs");
        }
    }
}
void Guards() {
    CPlugShaderPass pass; CSystemFidFile source; pass.SetSamplerSkips({Id(100)});
    load = [](CMwNod *&, CSystemFid *) -> int { throw std::runtime_error("load failure"); };
    bool threw = false; try { pass.LoadFileGpuWithParams(&source); } catch (const std::runtime_error &) { threw = true; }
    Check(threw && Params::ActiveScopeCount() == 0, "Exceptional load leaked sampler scope");
    auto gpu = MakeMwNod<Gpu>(); gpu->SetState(Single(100, 1), true); pass.SetFileGpu(0, gpu.Get());
    pass.SetSourceFid(0, &source); pass.SetSourceFid(1, &source); pass.OnNodLoaded();
    Check(!pass.SourceFid(0) && pass.SourceFid(1) == &source, "Native null/unbound source recovery differs");
    source.SetNod(gpu.Get()); pass.OnNodLoaded(); Check(pass.SourceFid(0) == &source, "GPU bound FID was not recovered");
}
}

extern "C" int __wrap__ZN17CSystemArchiveNod11LoadFromFidERP6CMwNodP10CSystemFidNS_8EArchiveE(
        CMwNod *&output, CSystemFid *fid, CSystemArchiveNod::EArchive mode) {
    Check(mode == CSystemArchiveNod::Archive_Default && output == nullptr && bool(load), "Unexpected native archive load contract");
    return load(output, fid);
}

int main(int argc, char **argv) {
    try {
        Check(argc == 2, "Missing native pass-loading corpus"); std::ifstream input(argv[1]); Check(bool(input), "Cannot open corpus");
        std::string line; std::unique_ptr<CPlugShaderPass> retained; unsigned scopes = 0, parameters = 0, orchestration = 0;
        while (std::getline(input, line)) {
            const auto row = Fields(line);
            if (row.at(0) == "C") { Check(row == std::vector<std::string>{"C", "09074000", "09076000"}, "Native GPU audience changed"); continue; }
            if (row[0] == "L") { NativeScope(row); ++scopes; }
            else if (row[0] == "P") {
                if (Number(row, 2) == 0) retained = std::make_unique<CPlugShaderPass>();
                Check(bool(retained), "Missing retained pass"); NativeParameters(row, *retained); ++parameters;
            } else if (row[0] == "W") { NativeOrchestration(row); ++orchestration; }
            else throw std::runtime_error("Unknown native record");
            ++records;
        }
        Check(scopes == 1024 && parameters == 768 && orchestration == 256, "Incomplete native corpus"); Guards();
        std::cout << records << " native records, " << checks << " checks; sampler scopes, retained parameters, float4 application and pass orchestration matched\n";
    } catch (const std::exception &error) { std::cerr << "record " << records << ": " << error.what() << '\n'; return 1; }
}
