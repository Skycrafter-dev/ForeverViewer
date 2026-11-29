#include "engine/rendering/plug_material_custom_parameters.h"
#include "engine/resources/system_fid_file.h"
#include "format/archive/system_archive_nod.h"

#include <array>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>

namespace {
unsigned checks = 0u, failures = 0u, cases = 0u;
const CSystemFidParameters *modelParameters = nullptr;
CSystemFid *expectedFid = nullptr;
CPlugShader loadedShader;
CSystemFidParameters observed;
unsigned loads = 0u, modelQueries = 0u;
std::size_t loadDepth = 0u;
bool loadSucceeds = false, loadThrows = false;

void Check(bool value, const char *message) {
    ++checks;
    if (!value) {
        if (failures < 16u) std::cerr << message << '\n';
        ++failures;
    }
}

void AddId(CSystemFidParameters &parameters, const CMwId &id,
           unsigned long value, const AssetAudience &audience) {
    parameters.AddParam(CSystemFidParameters::SParam_Id(id, value, audience, 0));
}
}

// Only loading and the owning material lookup are boundaries. The production
// function, parameter merging, scopes, and parameter comparisons run unchanged.
extern "C" const CSystemFidParameters *
__wrap__ZNK19CPlugMaterialCustom28AssociatedMaterialParametersEv(
        const CPlugMaterialCustom *) {
    ++modelQueries;
    return modelParameters;
}

extern "C" int
__wrap__ZN17CSystemArchiveNod11LoadFromFidERP6CMwNodP10CSystemFidNS_8EArchiveE(
        CMwNod *&out, CSystemFid *fid, CSystemArchiveNod::EArchive mode) {
    ++loads;
    Check(fid == expectedFid, "the original requested FID must reach the loader");
    Check(mode == CSystemArchiveNod::Archive_Default, "shader loading uses mode 7");
    observed = CSystemFidParameters::GetCurrentParameters();
    loadDepth = CSystemFidParameters::ActiveScopeCount();
    if (loadThrows) throw std::runtime_error("test load failure");
    out = loadSucceeds ? &loadedShader : nullptr;
    return loadSucceeds ? 1 : 0;
}

extern "C" int __wrap__ZN10CSystemFid8LoadNodeERP6CMwNod(
        CSystemFid *fid, CMwNod *&out) {
    // The previous implementation forwards through LoadNode. Its same-TU
    // LoadFromFid call can be inlined, so intercept this equivalent boundary too.
    return __wrap__ZN17CSystemArchiveNod11LoadFromFidERP6CMwNodP10CSystemFidNS_8EArchiveE(
            out, fid, CSystemArchiveNod::Archive_Default);
}

int main() {
    const CMwId sampler = CMwId::CreateFromLocalName("ScopeSampler");
    const CMwId outerId = CMwId::CreateFromLocalName("ScopeOuter");
    std::array<CMwId, 6u> ids;
    for (std::size_t i = 0u; i < ids.size(); ++i) {
        ids[i] = CMwId::CreateFromLocalName(("ScopeAudience" + std::to_string(i)).c_str());
    }
    const std::array<AssetAudience, 6u> audiences{
        ShaderParameterAudience(), AssetAudience(AssetType::PlugShaderApply),
        AssetAudience(AssetType::PlugBitmap), AssetAudience(AssetType::Plug),
        AnyAssetAudience(), AssetAudience({AssetType::PlugShaderApply, AssetType::PlugBitmap})};
    const std::array<bool, 6u> matchesShader{true, false, false, true, true, false};
    CSystemFidFile requested, firstBitmap, pendingBitmap, modelBitmap, callerBitmap, image;
    CFastString prefix;
    prefix.SetString("*Image");
    const std::array<AssetType, 6u> types{AssetType::PlugShader,
        AssetType::PlugShaderApply, AssetType::PlugShaderPass,
        AssetType::PlugBitmap, AssetType::Plug, AssetType::Unknown};

    for (unsigned customPresent = 0u; customPresent < 2u; ++customPresent)
    for (unsigned modelPresent = 0u; modelPresent < 2u; ++modelPresent)
    for (unsigned prepared = 0u; prepared < 3u; ++prepared)
    for (unsigned outerPresent = 0u; outerPresent < 2u; ++outerPresent)
    for (unsigned type = 0u; type <= types.size(); ++type)
    for (unsigned success = 0u; success < 2u; ++success) {
        ++cases;
        CSystemFidParameters model = CSystemFidParameters::None;
        for (std::size_t i = 0u; i < ids.size(); ++i) AddId(model, ids[i], i + 10u, audiences[i]);
        model.AddParam(CPlugMaterialCustom::SBitmap(sampler, &modelBitmap));
        model.AddTemporaryFidRemap(&image, nullptr, &prefix, 0xffffffffu);
        modelParameters = modelPresent ? &model : nullptr;

        CPlugMaterialCustom custom;
        custom.BitmapParameters().emplace_back(sampler, &firstBitmap);
        if (prepared != 0u) custom.UpdateFidParameters();
        if (prepared == 2u) custom.BitmapParameters().front().bitmapFid = &pendingBitmap;
        CSystemFidParameters outer = CSystemFidParameters::Empty;
        AddId(outer, outerId, 73u, AnyAssetAudience());
        AddId(outer, ids[0], 97u, AnyAssetAudience());
        outer.AddParam(CPlugMaterialCustom::SBitmap(sampler, &callerBitmap));
        std::optional<CSystemFidParameters::Scope> outerScope;
        if (outerPresent) outerScope.emplace(outer, 0);
        const std::size_t initialDepth = CSystemFidParameters::ActiveScopeCount();
        if (type < types.size()) requested.SetAssetType(types[type]);
        expectedFid = type < types.size() ? &requested : nullptr;
        loads = modelQueries = 0u;
        loadSucceeds = success != 0u;
        observed.ResetAllParameters();
        const auto *result = CPlugMaterialCustom::ShaderLoadFromFidParam(
                expectedFid, customPresent ? &custom : nullptr);
        Check(loads == 1u, "even null FIDs are forwarded to LoadFromFid once");
        Check(modelQueries == customPresent, "only custom loads inspect the model parameters");
        Check(result == (success ? &loadedShader : nullptr), "the loaded shader is returned");
        Check(loadDepth == initialDepth + customPresent, "custom parameters own one nested scope");
        Check(CSystemFidParameters::ActiveScopeCount() == initialDepth, "shader scope must be popped");
        Check(observed.GetParamIdValue(outerId) == (outerPresent ? 73u : 0u), "the caller scope is preserved");
        for (std::size_t i = 0u; i < ids.size(); ++i) {
            const auto expected = customPresent && modelPresent && matchesShader[i] ? i + 10u :
                    outerPresent && i == 0u ? 97u : 0u;
            Check(observed.GetParamIdValue(ids[i]) == expected, "model parameters use base Shader, not the requested FID class");
        }
        CPlugMaterialCustom::SBitmap bitmap(sampler, nullptr);
        observed.GetParamValue(bitmap);
        const auto *expectedBitmap = customPresent && prepared != 0u ? &firstBitmap :
                customPresent && modelPresent ? &modelBitmap : outerPresent ? &callerBitmap : nullptr;
        Check(bitmap.bitmapFid == expectedBitmap, "prepared custom parameters win without rebuilding pending fields");
        CSystemFidParameters::SParam_Fid remap(&image);
        observed.GetParamValue(remap);
        Check((remap.IsDefault() == 0) == (customPresent && modelPresent), "consumed image remaps survive the shader handoff");
        CPlugMaterialCustom::SBitmap stored(sampler, nullptr);
        custom.FidParameters().GetParamValue(stored);
        Check(stored.bitmapFid == (prepared ? &firstBitmap : nullptr), "loading must not mutate prepared custom parameters");
    }

    CPlugMaterialCustom custom;
    modelParameters = nullptr;
    expectedFid = &requested;
    loadThrows = true;
    const auto depth = CSystemFidParameters::ActiveScopeCount();
    bool threw = false;
    try {
        CPlugMaterialCustom::ShaderLoadFromFidParam(&requested, &custom);
    } catch (const std::runtime_error &) {
        threw = true;
    }
    Check(threw && CSystemFidParameters::ActiveScopeCount() == depth,
          "exceptional loading must not leak a parameter scope");
    std::cout << cases << " cases, " << checks << " checks, " << failures << " failures\n";
    return failures == 0u ? 0 : 1;
}
