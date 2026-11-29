#include "engine/resources/system_fid_parameter_types.h"

#include <array>
#include <iostream>
#include <vector>

#include "engine/rendering/plug_material_custom_parameters.h"
#include "engine/resources/system_fid_file.h"

namespace {

bool Check(bool value, const char *message) {
    if (!value) std::cerr << message << '\n';
    return value;
}

std::vector<CSystemFid *> Remaps(const CSystemFidParameters &parameters) {
    std::vector<CSystemFid *> result;
    parameters.VisitDirectFidRemaps([&](const auto &p) { result.push_back(p.fid); });
    return result;
}

void AddRemap(CSystemFidParameters &parameters, CSystemFid *fid, bool isDefault = false) {
    parameters.AddParam(CSystemFidParameters::SParam_Fid(
            fid, nullptr, CFastString(isDefault ? "" : "image"), 0u));
}

bool TestMaterialPublication() {
    const CMwId sampler = CMwId::CreateFromLocalName("Diffuse");
    const CMwId absent = CMwId::CreateFromLocalName("Unused");
    CSystemFidFile first, second;
    CPlugMaterialCustom material;
    material.BitmapParameters().emplace_back(sampler, &first);
    material.BitmapParameters().emplace_back(sampler, nullptr);
    material.BitmapParameters().emplace_back(absent, nullptr);
    bool okay = true;
    for (const auto kind : {SPlugGpuParamSkipSampler::EKind::Material,
                           SPlugGpuParamSkipSampler::EKind::ShaderPass}) {
        for (const bool firstSkip : {false, true}) {
            for (const bool lastSkip : {false, true}) {
                auto &skips = material.SkipSamplerParameters();
                skips.clear();
                SPlugGpuParamSkipSampler earlier(sampler, kind, AnyAssetAudience());
                earlier.skip = firstSkip;
                skips.push_back(earlier);
                earlier.skip = lastSkip;
                skips.push_back(earlier);
                material.UpdateFidParameters();

                SPlugGpuParamSkipSampler query(sampler, kind, AnyAssetAudience());
                const bool expectedSkip = firstSkip || lastSkip;
                okay &= Check(material.FidParameters().GetParamValue(query) == expectedSkip &&
                                      query.skip == expectedSkip,
                              "material publication retained a default skip or erased an earlier true skip");
                CPlugMaterialCustom::SBitmap bitmap(sampler, &second);
                okay &= Check(material.FidParameters().GetParamValue(bitmap) == 1 &&
                                      bitmap.bitmapFid == nullptr,
                              "a null custom bitmap did not replace the earlier binding");
                CPlugMaterialCustom::SBitmap missing(absent, &second);
                okay &= Check(material.FidParameters().GetParamValue(missing) == 1 &&
                                      missing.bitmapFid == nullptr,
                              "material publication dropped a null bitmap parameter");
            }
        }
    }
    material.BitmapParameters().clear();
    material.SkipSamplerParameters().clear();
    material.UpdateFidParameters();
    CPlugMaterialCustom::SBitmap bitmap(sampler, &second);
    SPlugGpuParamSkipSampler skip(sampler, SPlugGpuParamSkipSampler::EKind::Material,
                                AnyAssetAudience());
    okay &= Check(material.FidParameters().GetParamValue(bitmap) == 0 &&
                          material.FidParameters().GetParamValue(skip) == 0,
                  "rebuilding material parameters retained removed bindings");
    return okay;
}

bool TestFullWidthShadowIdentity() {
    using Parameters = CSystemFidParameters;
    const CMwId shadow = CMwId::CreateFromLocalName("Shadow");
    const CMwId shadowMask = CMwId::CreateFromLocalName("ShadowMask");
    // ShadowInShaderCreate (009b81f0) retains volume-address bits, count
    // bits and the shared-render-target bit in this scalar, not a boolean.
    constexpr std::array<unsigned long, 6> values{
            0u, 1u, 0x1627d400u, 0x1627d401u, 0x1627d501u, 0x16302b01u};
    bool okay = true;
    for (unsigned long value : values) {
        const Parameters::SParam_Id original(
                shadow, value, AnyAssetAudience(), 0);
        okay &= Check(original.IsDefault() == (value == 0u),
                      "Shadow identity with zero count lost its nondefault upper bits");
        const auto clone = original.Clone();
        Parameters::SParam_Id copied(shadowMask, 0u, AnyAssetAudience(), 0);
        copied.CopyFrom(*clone);
        okay &= Check(copied.id == shadow && copied.value == value,
                      "Shadow clone/copy truncated the identity word");
        for (unsigned long other : values) {
            const Parameters::SParam_Id candidate(
                    shadow, other, AnyAssetAudience(), 0);
            int sameValue = -1, differentKey = -1;
            original.Compare(candidate, sameValue, differentKey);
            okay &= Check(sameValue == (value == other) && differentKey == 0,
                          "Shadow comparison collapsed count, target or volume bits");
            Parameters parameters;
            parameters.AddParam(original);
            okay &= Check(parameters.AddParam(candidate) == (value != other) &&
                                  parameters.GetParamIdValue(shadow) == other,
                          "Shadow replacement lost the complete scalar or change flag");
            parameters.AddParam(Parameters::SParam_Id(
                    shadowMask, value, AnyAssetAudience(), 0));
            const Parameters copy(parameters);
            const Parameters::Scope scope(copy, 0);
            const auto &current = Parameters::GetCurrentParameters();
            okay &= Check(current.GetParamIdValue(shadow) == other &&
                                  current.GetParamIdValue(shadowMask) == value &&
                                  current.HasNonDefaultParameters() ==
                                          (value != 0u || other != 0u),
                          "scope copy/simplification collapsed Shadow and ShadowMask");
        }
    }

    CSystemFidFile loadable;
    loadable.SetAssetType(AssetType::PlugShader);
    loadable.Parameters().AddParam(Parameters::SParam_Id(
            shadow, values[3], AnyAssetAudience(), 0));
    for (unsigned long value : {values[4], values[5]}) {
        auto *child = new CSystemFidFile;
        child->Parameters().AddParam(Parameters::SParam_Id(
                shadow, value, AnyAssetAudience(), 0));
        loadable.ParametrizedAddFid(child);
        Parameters request;
        request.AddParam(Parameters::SParam_Id(
                shadow, value, AnyAssetAudience(), 0));
        okay &= Check(loadable.ParametrizedGetFid(request) == child,
                      "shader FID cache aliased distinct nonzero Shadow identities");
    }
    return okay;
}

}  // namespace

int main() {
    using Parameters = CSystemFidParameters;
    using Category = Parameters::SParam::ECategory;
    CSystemFidFile a, b, c, d;
    bool okay = TestFullWidthShadowIdentity();
    okay &= TestMaterialPublication();
    {
        Parameters p;
        AddRemap(p, &a);
        AddRemap(p, &b);
        AddRemap(p, &c);
        CPlugMaterialCustom::SBitmap bitmap(CMwId{}, &a);
        okay &= Check(p.AddParam(bitmap) == 1, "new bitmap was not inserted");
        okay &= Check(Remaps(p) == std::vector<CSystemFid *>{&b, &c, &a},
                      "insertion did not rotate the following FID category");
        okay &= Check(p.AddParam(bitmap) == 0, "equal bitmap replacement reported a value change");
        okay &= Check(Remaps(p) == std::vector<CSystemFid *>{&b, &c, &a},
                      "equal-key replacement incorrectly rotated categories");
        bitmap.bitmapFid = &b;
        okay &= Check(p.AddParam(bitmap) == 1, "different bitmap replacement lost its change flag");
        okay &= Check(Remaps(p) == std::vector<CSystemFid *>{&b, &c, &a},
                      "different-value replacement incorrectly rotated categories");
        Parameters copy(p);
        okay &= Check(Remaps(copy) == Remaps(p), "copy reordered FID parameters");
    }
    {
        Parameters p;
        AddRemap(p, &a, true);
        AddRemap(p, &b);
        AddRemap(p, &c);
        AddRemap(p, &d);
        Parameters::Scope scope(p, 0);
        okay &= Check(Remaps(Parameters::GetCurrentParameters()) ==
                              std::vector<CSystemFid *>{&d, &b, &c},
                      "simplification shifted entries instead of replacing with the category tail");
        okay &= Check(Remaps(p) == std::vector<CSystemFid *>{&a, &b, &c, &d},
                      "scope simplification mutated its source");
    }
    {
        Parameters p;
        p.AddParam(CPlugMaterialCustom::SBitmap{});
        AddRemap(p, &a);
        AddRemap(p, &b);
        AddRemap(p, &c);
        Parameters::Scope scope(p, 0);
        okay &= Check(Remaps(Parameters::GetCurrentParameters()) ==
                              std::vector<CSystemFid *>{&c, &a, &b},
                      "removing an earlier category did not rotate the next category's tail forward");
    }
    {
        Parameters target, source;
        AddRemap(target, &a);
        AddRemap(target, &b);
        AddRemap(target, &c);
        source.AddParam(CPlugMaterialCustom::SBitmap(CMwId{}, &d));
        okay &= Check(target.MergeForAudience(source, AnyAssetAudience()) == 1,
                      "merge failed to insert its matching bitmap");
        okay &= Check(Remaps(target) == std::vector<CSystemFid *>{&b, &c, &a},
                      "merge bypassed native category insertion");
    }
    okay &= Check(CPlugMaterialCustom::SBitmap{}.Category() == Category::Bitmap &&
                          Parameters::SParam_Fid(&a).Category() == Category::Fid &&
                          Parameters::SParam_Id(CMwId{}, 1, AnyAssetAudience(), 0).Category() == Category::Id &&
                          Parameters::SParam_Set(&a, CFastString{}, CFastStringInt{}, AnyAssetAudience()).Category() == Category::Set &&
                          CPlugMaterialCustom::SGpuFx{}.Category() == Category::GpuFx &&
                          CPlugMaterialCustom::SParamShaderFlags{}.Category() == Category::ShaderFlags &&
                          SPlugGpuParamSkipSampler{}.Category() == Category::MaterialSkipSampler &&
                          SPlugGpuParamSkipSampler(CMwId{}, SPlugGpuParamSkipSampler::EKind::ShaderPass,
                                                  AnyAssetAudience()).Category() == Category::ShaderPassSkipSampler &&
                          CPlugMaterialCustom::SParamFuncShader{}.Category() == Category::FunctionShader &&
                          Parameters::SParam_Fids(nullptr).Category() == Category::Fids,
                  "a typed parameter has the wrong native category");
    okay &= Check(Parameters::ActiveScopeCount() == 0u, "test leaked a parameter scope");
    return okay ? 0 : 1;
}
