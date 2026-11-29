#include "engine/rendering/plug_material_custom_parameters.h"
#include "engine/resources/system_fid_file.h"

#include <array>
#include <iostream>
#include <memory>

#ifdef FV_SHADER_PARAMETER_WORDS
#include "format/materials/material_custom_shader_parameter_archive_codec.h"
#endif

namespace {

unsigned checks = 0u;
unsigned failures = 0u;

void Check(bool value, const char *message) {
    ++checks;
    if (!value) {
        ++failures;
        std::cerr << message << '\n';
    }
}

bool Same(const CSystemFidParameters::SParam &left,
          const CSystemFidParameters::SParam &right) {
    int same = -1, different = -1;
    left.Compare(right, same, different);
    return same == 1 && different == 0;
}

std::array<unsigned, 26u> ShaderAudienceResults(AssetType type) {
    using P = CPlugMaterialCustom::SParamShaderFlags;
    const CPlugMaterialCustom::SFlags flags;
    const SPlugVisibleFilter filter;
    const CPlugShader::SRequirement requirement;
    const std::array<P, 5u> parameters = {{
        P{}, P(flags, filter, requirement, AssetAudience{}, 0),
        P(flags, filter, requirement, AssetAudience{}, 1),
        P(flags, filter, requirement, AnyAssetAudience(), 0),
        P(flags, filter, requirement, AnyAssetAudience(), 1),
    }};
    CSystemFidFile fid;
    fid.SetAssetType(type);
    CFastBuffer<CSystemFid *> fids;
    fids.push_back(&fid);
    const AssetAudience target(type);
    std::array<unsigned, 26u> result{};
    result[0u] = ShaderFlagsParameterAudience().Accepts(type);
    unsigned index = 1u;
    for (const P &parameter : parameters) {
        CSystemFidParameters source, throughAudience, throughFid;
        source.SetInclusiveDefaultsOnly();
        throughAudience.SetInclusiveDefaultsOnly();
        throughFid.SetInclusiveDefaultsOnly();
        source.AddParam(parameter);
        throughAudience.MergeForAudience(source, target);
        throughFid.MergeForFid(source, &fid);
        P a, b;
        result[index++] = parameter.MatchesAudience(target);
        result[index++] = parameter.MatchesFid(fid);
        result[index++] = parameter.MatchesAnyFids(fids);
        result[index++] = throughAudience.GetParamValue(a);
        result[index++] = throughFid.GetParamValue(b);
    }
    return result;
}

}  // namespace

int main() {
    using P = CPlugMaterialCustom::SParamShaderFlags;
    for (const auto audience : {AssetAudience{}, AnyAssetAudience()}) {
        for (const int optional : {0, 1}) {
            P parameter(CPlugMaterialCustom::SFlags{}, SPlugVisibleFilter{},
                        CPlugShader::SRequirement{}, audience, optional);
            Check(parameter.IsDefault() == 0, "explicit shader parameter retained defaultness");
            Check(parameter.IsOptional() == 0, "native shader parameter is never optional");
            Check(parameter.MatchesAudience(AssetAudience(AssetType::PlugShader)),
                  "constructor accepted the caller's filter instead of the native shader filter");
            Check(parameter.MatchesAudience(AssetAudience(AssetType::PlugShaderPass)),
                  "shader flags lost the native shader-pass filter");
            Check(parameter.MatchesAudience(AssetAudience(AssetType::PlugFileVHlsl)),
                  "shader flags lost the native vertex-program filter");
            Check(!parameter.MatchesAudience(AssetAudience(AssetType::Scene3d)),
                  "shader flags inherited an unrelated caller audience");
        }
    }
    Check(P{}.MatchesAudience(AssetAudience(AssetType::PlugShaderPass)),
          "default shader parameter lost the native shader-pass filter");
    // Bound to all 120 registered types by the native audience proof.
    for (unsigned ordinal = 1u;
         ordinal <= static_cast<unsigned>(AssetType::SceneVehicle); ++ordinal) {
        const auto type = static_cast<AssetType>(ordinal);
        const unsigned expected = type == AssetType::PlugShader ||
                type == AssetType::PlugShaderGeneric ||
                type == AssetType::PlugShaderApply ||
                type == AssetType::PlugShaderSprite ||
                type == AssetType::PlugShaderPass ||
                type == AssetType::PlugFileVHlsl;
        for (const unsigned value : ShaderAudienceResults(type)) {
            Check(value == expected, "shader parameter audience differs from the native registry");
        }
    }
    const CPlugShader::SRequirement original;
    const auto base = P(CPlugMaterialCustom::SFlags{}, SPlugVisibleFilter{},
                        original, ShaderFlagsParameterAudience(), 0);
    for (unsigned field = 0u; field != 4u; ++field) {
        auto geometry = original;
        if (field == 0u) geometry.SetRequiresVertexNormal(false);
        if (field == 1u) geometry.SetRequiresVertexColor(true);
        if (field == 2u) geometry.SetRequiresFirstTangent(true);
        if (field == 3u) geometry.SetRequiresSecondTangent(true);
        Check(geometry != original, "geometry API value equality changed");
        Check(Same(base, P(CPlugMaterialCustom::SFlags{}, SPlugVisibleFilter{},
                           geometry, ShaderFlagsParameterAudience(), 0)),
              "derived vertex declarations changed serialized shader-parameter identity");
    }
#ifdef FV_SHADER_PARAMETER_WORDS
    using Codec = TmnfFormat::MaterialCustomShaderParameterArchiveCodec;
    using RequirementCodec = TmnfFormat::ShaderRequirementArchiveCodec;
    const std::array<std::array<u32, 5u>, 5u> patterns = {{
        {0u, 0u, 0u, 0u, 0u},
        {UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX},
        {0x81fc0000u, 0x7f00u, 0u, 0u, 0u},
        {1u, 0x7f00u, 0x0041ffffu, 0xb003f800u, 0xfff1u},
        {0x55555555u, 0xaaaaaaaau, 0x13572468u, 0x89abcdefu, 0x01234567u},
    }};
    Check(Codec::Encode(P{}) == patterns[2u], "native default parameter payload changed");
    for (const auto &leftWords : patterns) {
        const auto left = Codec::Decode(leftWords);
        for (unsigned variation = 0u; variation != 161u; ++variation) {
            auto rightWords = leftWords;
            if (variation != 0u) {
                rightWords[(variation - 1u) / 32u] ^= 1u << ((variation - 1u) % 32u);
            }
            const auto right = Codec::Decode(rightWords);
            const u32 mask = leftWords[2u] & 0xffffu;
            const bool equal = leftWords[0u] == rightWords[0u] &&
                    leftWords[1u] == rightWords[1u] &&
                    mask == (rightWords[2u] & 0xffffu) &&
                    (mask & (leftWords[2u] >> 16u)) == (mask & (rightWords[2u] >> 16u)) &&
                    leftWords[3u] == rightWords[3u] && leftWords[4u] == rightWords[4u];
            Check(Same(left, right) == equal, "native shader parameter equality mismatch");
            Check(Codec::Encode(right) == rightWords, "shader parameter payload did not round trip");
            Check(right.IsDefault() == static_cast<int>(rightWords[0u] >> 31u),
                  "shader parameter default bit was lost");
            P copied;
            copied.CopyFrom(right);
            Check(Codec::Encode(copied) == rightWords, "shader parameter copy lost render-state bits");
            std::unique_ptr<CSystemFidParameters::SParam> duplicate(right.Duplicate());
            Check(Same(right, *duplicate), "shader parameter duplication changed identity");
        }
    }
    auto requirement = RequirementCodec::Decode({0x89abcdefu, 0x12345678u});
    Check(requirement.TextureCoordinateCount() == 8u, "texture-coordinate count uses the wrong native bits");
    requirement.SetTextureCoordinateCount(0x31u);
    Check(RequirementCodec::Encode(requirement) == std::array<u32, 2u>{0x89abcdefu, 0x12345671u},
          "texture-coordinate count update overwrote unrelated requirement bits");
    CPlugShader shader;
    Check(RequirementCodec::Encode(shader.Requirement()) == std::array<u32, 2u>{0xb003f800u, 0xfff0u},
          "shader constructor lost native render requirements");
#endif
    std::cout << "shader parameter identity checks=" << checks << " failures=" << failures << '\n';
    return failures == 0u ? 0 : 1;
}
