#include "engine/resources/asset_audience.h"

#include <iostream>
#include <fstream>

#include "engine/resources/system_fid_file.h"
#include "engine/resources/system_fid_parameter_types.h"
#include "format/archive/asset_type_archive_codec.h"

namespace {

bool Check(bool value, const char *message) {
    if (!value) std::cerr << message << '\n';
    return value;
}

}  // namespace

int main(int argc, char **argv) {
    using T = AssetType;
    using P = CSystemFidParameters;
    bool okay = true;
    const struct {
        T child;
        T parent;
    } ancestry[] = {
        {T::PlugShaderSprite, T::PlugShaderApply},
        {T::PlugShaderApply, T::PlugShaderGeneric},
        {T::PlugBitmapRenderScene3d, T::PlugBitmapRender},
        {T::PlugFileBink, T::PlugFileImg},
        {T::PlugFileVHlsl, T::PlugFile},
        {T::PlugVisualIndexedTriangles, T::PlugVisual3D},
        {T::PlugSoundVideo, T::PlugAudio},
        {T::PlugTreeVisualMip, T::PlugTree},
        {T::PlugTreeGenSolid, T::PlugTreeGenerator},
        {T::HmsLight, T::HmsZoneElem},
        {T::HmsSoundSource, T::HmsPoc},
        {T::GxLightDirectional, T::GxLight},
        {T::FuncTreeSubVisualSequence, T::FuncTree},
        {T::FuncKeysNatural, T::FuncKeys},
        {T::GameCtnZoneFrontier, T::GameCtnZone},
        {T::GameCtnBlockInfoSlope, T::GameCtnCollector},
        {T::Scene3d, T::Scene},
        {T::SceneLight, T::ScenePoc},
        {T::SceneVehicleCarTuning, T::SceneVehicleTuning},
        {T::SceneVehicleCar, T::SceneObject},
        {T::MotionDayTime, T::Motion},
    };
    for (const auto &pair : ancestry) {
        const AssetAudience parent(pair.parent), child(pair.child);
        CSystemFidFile fid;
        fid.SetAssetType(pair.child);
        P::SParam_Id parameter(CMwId{}, 1u, parent, 0);
        P::SParam_Id reversed(CMwId{}, 1u, child, 0);
        okay &= Check(parent.Accepts(pair.child) && parent.Accepts(fid),
                      "native derived resource was rejected");
        okay &= Check(!child.Accepts(pair.parent), "base resource matched a derived filter");
        okay &= Check(parameter.MatchesAudience(child) && !reversed.MatchesAudience(parent),
                      "parameter matching must use directional inheritance");
        okay &= Check(parent.Overlaps(child) && child.Overlaps(parent),
                      "general audience overlap must remain symmetric");

        P source, matched, rejected;
        source.AddParam(parameter);
        matched.MergeForAudience(source, child);
        rejected.MergeForAudience(source, AssetAudience(T::Unknown));
        P::SParam_Id value(CMwId{}, 0u, AnyAssetAudience(), 0);
        matched.GetParamValue(value);
        okay &= Check(value.value == 1u, "derived merge lost its parameter");
        value.value = 0u;
        rejected.GetParamValue(value);
        okay &= Check(value.value == 0u, "unrelated merge retained a parameter");
    }
    okay &= Check(!AssetAudience(T::GameCtnDecoration).Accepts(T::GameCtnDecorationTerrainModifier) &&
                          !AssetAudience(T::GameCtnCollector).Accepts(T::GameCtnDecorationTerrainModifier) &&
                          !AssetAudience(T::Plug).Accepts(T::PlugDecoratorTree) &&
                          !AssetAudience(T::Plug).Accepts(T::PlugDecoratorSolid),
                  "names and enum adjacency are not native inheritance");
    P::SParam_Id empty(CMwId{}, 1u, AssetAudience{}, 0);
    P::SParam_Id shader(CMwId{}, 1u, ShaderParameterAudience(), 0);
    P::SParam_Id any(CMwId{}, 1u, AnyAssetAudience(), 0);
    okay &= Check(empty.MatchesAudience(AssetAudience{}) &&
                          empty.MatchesAudience(AnyAssetAudience()) &&
                          shader.MatchesAudience(AssetAudience{}) &&
                          shader.MatchesAudience(AnyAssetAudience()) &&
                          any.MatchesAudience(AssetAudience(T::PlugFileImg)),
                  "unfiltered parameter query was rejected");
    okay &= Check(!empty.MatchesAudience(AssetAudience(T::PlugShader)) &&
                          shader.MatchesAudience(AssetAudience({T::PlugFileImg, T::PlugShaderSprite})) &&
                          !shader.MatchesAudience(AssetAudience({T::Plug, T::PlugFileImg})),
                  "multi-target filter does not use directional any-of matching");
    okay &= Check(!AssetAudience(T::MwNod).Accepts(T::Unknown) &&
                          !AssetAudience(T::Unknown).Accepts(T::MwNod),
                  "unknown asset type must not be interpreted as a native wildcard");
    if (argc == 2) {
        std::ifstream fixture(argv[1]);
        okay &= Check(bool(fixture), "missing native function ancestry fixture");
        u32 childClass, parentClass, expected, rows = 0u;
        while (fixture >> std::hex >> childClass >> parentClass >> expected) {
            const auto child = TmnfFormat::AssetTypeArchiveCodec::Decode(childClass);
            const auto parent = TmnfFormat::AssetTypeArchiveCodec::Decode(parentClass);
            okay &= Check(child != T::Unknown, "native function class was not decoded");
            const AssetAudience target(parent), concrete(child);
            CSystemFidFile fid;
            fid.SetAssetType(child);
            P::SParam_Id parameter(CMwId{}, 1u, target, 0);
            okay &= Check(target.Accepts(child) == (expected != 0u) &&
                          target.Accepts(fid) == (expected != 0u) &&
                          (parameter.MatchesAudience(concrete) != 0) == (expected != 0u),
                          "native function ancestry or parameter audience mismatch");
            ++rows;
        }
        okay &= Check(fixture.eof() && rows == 160u, "complete native function ancestry matrix");
        std::cout << rows << " original function ancestry queries checked\n";
    }
    return okay ? 0 : 1;
}
