#include "engine/resources/plug_gpu_parameters.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <initializer_list>
#include "engine/core/fast_string.h"
#include "engine/rendering/plug_material_custom_parameters.h"
#include "format/materials/material_custom_shader_flags_archive_codec.h"
#include "format/materials/shader_requirement_archive_codec.h"

namespace {
constexpr u32 VHlsl = 0x09074000u, PHlsl = 0x09077000u;
constexpr u32 Vsh = 0x09042000u, Psh = 0x09045000u;
constexpr const char *Line = "\\\r\n\t";
#include "engine/resources/plug_gpu_generated_text.inc"

CMwId Id(const char *name) {
    return CMwId::CreateFromLocalName(name);
}
AssetAudience StageParameterAudience() {
    // Original CPlugShader::s_Param_InfluencedClassIds at 00baf638.
    return AssetAudience({AssetType::PlugShader, AssetType::PlugShaderPass,
                          AssetType::PlugFileVHlsl, AssetType::PlugFileGPUP});
}
std::string Name(const CMwId &id) {
    CFastString name;
    id.GetName(name);
    return name.String();
}
bool Has(const PlugGpuSourceState &source, const char *name) {
    const auto id = Id(name);
    return std::find(source.defineIds.begin(), source.defineIds.end(), id) !=
           source.defineIds.end();
}
bool HasAny(const PlugGpuSourceState &source, std::initializer_list<const char *> names) {
    return std::any_of(names.begin(), names.end(),
                       [&](const char *name) { return Has(source, name); });
}
constexpr const char *PrelightCodes[]{"DGbxVGenCodePC2_Prelight",
                                      "DGbxGenCodePC3_PrelightCV",
                                      "DGbxVGenCodePC3_Prelight",
                                      "DGbxGenCodePC3_PrelightCV_DblSidedAmbient",
                                      "DGbxVGenCodePC3_Prelight_NoDot",
                                      "DGbxVGenCodePC3_Prelight_NoAmbient",
                                      "DGbxVGenCodePC3_Prelight_NoVertexColor"};

std::string ShadowPower(float value) {
    // CFastString::SetReal uses the game's statically linked CRT: _fltout2
    // produces 17 significant digits, _fptostr rounds a discarded 5 upward,
    // and _cftoe2_l emits three exponent digits. Host %g/to_chars(precision=3)
    // instead rounds halfway values to even and uses two exponent digits.
    char buffer[64];
    const auto converted =
        std::to_chars(buffer, buffer + sizeof buffer, std::abs(static_cast<double>(value)),
                      std::chars_format::scientific, 16);
    if (converted.ec != std::errc{})
        return {};
    const auto marker = std::find(buffer, converted.ptr, 'e');
    if (marker == converted.ptr)
        return {};
    int exponent = 0;
    const auto parsed = std::from_chars(marker + 2, converted.ptr, exponent);
    if (parsed.ec != std::errc{} || parsed.ptr != converted.ptr)
        return {};
    if (marker[1] == '-')
        exponent = -exponent;
    unsigned leading = (buffer[0] - '0') * 100u + (buffer[2] - '0') * 10u + buffer[3] - '0';
    if (buffer[4] >= '5')
        ++leading;
    if (leading == 1000u) {
        leading = 100u;
        ++exponent;
    }
    std::string digits = leading == 0u ? "000" : std::to_string(leading);
    while (digits.size() > 1u && digits.back() == '0')
        digits.pop_back();
    std::string result;
    if (exponent < -4 || exponent >= 3) {
        result = digits.substr(0, 1);
        if (digits.size() > 1u)
            result += '.' + digits.substr(1);
        auto magnitude = std::to_string(std::abs(exponent));
        magnitude.insert(0, 3u - magnitude.size(), '0');
        result += (exponent < 0 ? "e-" : "e+") + magnitude;
    } else if (exponent < 0) {
        result = "0." + std::string(static_cast<std::size_t>(-exponent - 1), '0') + digits;
    } else {
        const auto point = static_cast<std::size_t>(exponent + 1);
        result = digits;
        if (result.size() <= point)
            result.append(point - result.size(), '0');
        else
            result.insert(point, 1, '.');
    }
    if (std::signbit(value))
        result.insert(0, 1, '-');
    return result;
}

class Apply {
  public:
    u32 classId;
    PlugGpuSourceState &source;
    std::vector<PlugGpuDefinition> &definitions;
    const CSystemFidParameters &incoming;
    CSystemFidParameters &collected;
    const PlugGpuParameterContext &context;

    void Set(const CMwId &id, std::string value) {
        const auto found =
            std::find_if(definitions.begin(), definitions.end(),
                         [&](const auto &definition) { return definition.id == id; });
        if (found == definitions.end())
            definitions.push_back({id, std::move(value)});
        else
            found->value = std::move(value);
    }
    void Set(const char *id, std::string_view value) {
        Set(Id(id), std::string(value));
    }
    bool Has(const char *id) const {
        return ::Has(source, id);
    }
    bool Can(const char *parameter) const {
        return CanParameterizePlugGpu(classId, source, Id(parameter), context);
    }
    u32 Get(const CMwId &id, AssetAudience audience = StageParameterAudience()) {
        CSystemFidParameters::SParam_Id parameter(id, 0u, std::move(audience), 0);
        incoming.GetParamValue(parameter);
        collected.AddParam(parameter);
        return static_cast<u32>(parameter.value);
    }
    u32 Get(const char *id, AssetAudience audience = StageParameterAudience()) {
        return Get(Id(id), std::move(audience));
    }
    void SetSwitch(const char *parameter, const char *definition) {
        if (Can(parameter) && Get(parameter) != 0u)
            Set(definition, "1");
    }
    void Base() {
        // 00894e7a reads only the supported-device quality byte.
        for (const auto &quality : source.qualities)
            if (static_cast<int>(context.supportedDevice & 255u) <
                static_cast<std::int32_t>(quality.level))
                Set(quality.name, "1");
        for (auto &sampler : source.skipSamplers) {
            SPlugGpuParamSkipSampler pass(sampler.name, SPlugGpuParamSkipSampler::EKind::ShaderPass,
                                          AnyAssetAudience());
            SPlugGpuParamSkipSampler material(sampler.name,
                                              SPlugGpuParamSkipSampler::EKind::Material, AnyAssetAudience());
            incoming.GetParamValue(pass);
            incoming.GetParamValue(material);
            if (pass.skip || material.skip) {
                sampler.enabled = true;
                Set(Id(((classId == VHlsl || classId == Vsh ? "DTwkVSkipMap_" : "DTwkPSkipMap_") +
                        Name(sampler.name))
                           .c_str()),
                    "1");
            }
            collected.AddParam(pass);
            collected.AddParam(material);
        }
    }
    void VertexShadow(u32 value) {
        Set("DGbxVDefinedPC3_Shadow", "1");
        const bool modern = Has("DGbxGenCodePC3_VS_Shadow");
        std::string load, code;
        if (Has("DGbxVSetDeclPC3_Shadow_Count3")) {
            for (u32 i = 0u; i < std::min(value, 3u); ++i) {
                const auto index = std::to_string(i);
                load +=
                    std::string(Line) + "uniform const float4x4\tGbxVisualPw01Shadow" + index + ";";
                code += std::string(Line) + "Output.TcGbxShadow" + index +
                        " = mul(v.Position, GbxVisualPw01Shadow" + index + ");";
            }
        } else {
            load = std::string(Line) + "uniform const float4x4\tGbxVisualPw01Shadow0;";
            code = std::string(Line) +
                   "Output.TcShadowBuffer = mul(v.Position, GbxVisualPw01Shadow0);";
        }
        Set(modern ? "DGbxGenLoadPC3_VS_Shadow" : "DGbxVGenLoadPC3_Shadow", load);
        Set(modern ? "DGbxGenCodePC3_VS_Shadow" : "DGbxVGenCodePC3_Shadow", code);
    }
    bool PixelShadow(u32 value) {
        if (!std::isfinite(context.shadowPower))
            return false;
        Set("DGbxPDefinedPC3_Shadow", "1");
        const bool modern = Has("DGbxGenCodePC3_PS_Shadow");
        std::string load, code;
        if (Has("DGbxPSetDeclPC3_Shadow_Count3")) {
            code = PixelShadowArrayInit;
            // Unlike the vertex generator, 008a3a01 zero-extends AL first.
            for (u32 i = 0u; i < std::min(value & 255u, 3u); ++i) {
                const auto index = std::to_string(i), name = "GbxShadow" + index;
                load += std::string(Line) + "sampler2D Map" + name + ";" + Line +
                        "float4x2 GbxSamplerBilinearCorners_" + name + ";" + Line +
                        "float4   GbxSampler_W_H_0x5_1_" + name + ";";
                code += std::string(Line) + "ShadowSpecs[" + index + "] = SoftShadow(Map" + name +
                        ", v.Tc" + name + ", GbxSamplerBilinearCorners_" + name +
                        ", GbxSampler_W_H_0x5_1_" + name + ");";
                code +=
                    std::string(Line) + "ShadowDiffs[" + index +
                    "] = saturate(GbxShadowInShaderRgb1+(1-GbxShadowInShaderRgb1)*ShadowSpecs[" +
                    index + "]);";
            }
            load += std::string(Line) + "uniform const fpart3 GbxShadowInShaderRgb1;";
        } else {
            load = PixelShadowSingleLoad;
            code = value & 0x100u ? PixelShadowDeferred : PixelShadowDirect;
        }
        Set(modern ? "DGbxGenLoadPC3_PS_Shadow" : "DGbxPGenLoadPC3_Shadow", load);
        Set(modern ? "DGbxGenCodePC3_PS_Shadow" : "DGbxPGenCodePC3_Shadow", code);
        Set("DGbxPDefinedPC3_Shadow_Bilinear", context.shadowQuality == 1u ? "1" : "0");
        const u32 count = context.shadowQuality == 3u ? context.shadowDichotomyCount : 0u;
        // Native SetNatural uses %d, despite the unsigned input word.
        const std::int64_t signedCount = count <= 0x7fffffffu ? count :
            static_cast<std::int64_t>(count) - 0x100000000LL;
        Set("DGbxShadowSoftPC3_DichotomyCount", std::to_string(signedCount));
        const auto power = ShadowPower(context.shadowPower);
        if (power.empty())
            return false;
        Set("DGbxPDefinedPC3_Shadow_Power", power);
        Set("DGbxPDefinedPC3_Shadow_5Bilinears", context.shadowQuality == 2u ? "1" : "0");
        return true;
    }
    void ShadowMask(u32 value, bool pixel) {
        std::string declaration, load, code;
        if (pixel) {
            load = std::string(Line) + "sampler2D MapGbxShadowSlopeZ;";
            code = std::string(Line) + "fpart3 ShadowDiffus = 1;" + Line +
                   "fpart3 ShadowSpecular = 1;";
        }
        // 008a3f7d uses the same pixel-only byte truncation for ShadowMask.
        for (u32 i = 0u; i < std::min(pixel ? value & 255u : value, 3u); ++i) {
            const auto index = std::to_string(i), name = "GbxShadowMask" + index;
            declaration += std::string(Line) + "float4 Tc" + name + " : TEXCOORD" +
                           std::to_string(i + source.extraTexCoordStart) + ";";
            if (!pixel) {
                load += std::string(Line) + "uniform const float4x4\tGbxVisualPw01ShadowMask" +
                        index + ";";
                code += std::string(Line) + "Output.TcGbxShadowMask" + index +
                        " = mul(PosInVisual, GbxVisualPw01ShadowMask" + index + ");";
            } else {
                load += std::string(Line) + "sampler2D Map" + name + ";";
                code += std::string(Line) + "fpart3 ShadowMask" + index + " = tex2D(Map" + name +
                        ", v.Tc" + name + ");";
                code += std::string(Line) + "fpart3 ShadowSlop" + index +
                        " = tex2D(MapGbxShadowSlopeZ, v.Tc" + name + ".z);";
                code += std::string(Line) + "fpart3 ShadowSpec" + index + " = saturate(ShadowMask" +
                        index + " + ShadowSlop" + index + ");";
                code +=
                    std::string(Line) + "fpart3 ShadowDiff" + index + " = ShadowSpec" + index + ";";
                code += std::string(Line) + "ShadowDiffus *= ShadowDiff" + index + ";";
                code += std::string(Line) + "ShadowSpecular*=ShadowSpec" + index + ";";
            }
        }
        Set(pixel ? "DGbxPDefinedPC3_ShadowMask" : "DGbxVDefinedPC3_ShadowMask", "1");
        Set(pixel ? "DGbxPGenInputPC3_ShadowMask" : "DGbxVGenOutputPC3_ShadowMask", declaration);
        Set(pixel ? "DGbxPGenLoadPC3_ShadowMask" : "DGbxVGenLoadPC3_ShadowMask", load);
        Set(pixel ? "DGbxPGenCodePC3_ShadowMask" : "DGbxVGenCodePC3_ShadowMask", code);
    }
    void Projector(u32 value, bool pixel) {
        const std::string prefix = pixel ? "DGbxP" : "DGbxV";
        std::string suffix;
        if (!Has((prefix + "GenCodePC3_Projector").c_str())) {
            suffix = Has((prefix + "GenCodePC3_Projector_TcInPS").c_str()) ? "_TcInPS" : "_NoDot";
        }
        const bool camera = (value & 0x400u) != 0u;
        Set((prefix + "DefinedPC3_Projector").c_str(), "1");
        const auto loadId = Id((prefix + "GenLoadPC3_Projector" + suffix).c_str());
        const auto codeId = Id((prefix + "GenCodePC3_Projector" + suffix).c_str());
        if (pixel) {
            Set(loadId, std::string(camera                ? PixelProjectorDeferredLoad
                                    : suffix.empty()      ? PixelProjectorLoad
                                    : suffix == "_TcInPS" ? PixelProjectorTcInPSLoad
                                                          : PixelProjectorNoDotLoad));
            Set(codeId, std::string(camera                ? PixelProjectorDeferred
                                    : suffix.empty()      ? PixelProjector
                                    : suffix == "_TcInPS" ? PixelProjectorTcInPS
                                                          : PixelProjectorNoDot));
        } else if (camera) {
            Set(loadId, std::string(Line) + "uniform const float4x3\tGbxVisualPz01Camera;");
            Set(codeId, std::string(Line) +
                            "Output.Position\t  = mul(v.Position, GbxVisualPz01Camera).xyzz;");
        } else if (suffix == "_TcInPS") {
            Set(codeId, std::string(Line) + "Output.Position\t  = v.Position;" + Line +
                            "Output.Normal\t  = v.Normal;");
        } else {
            Set(loadId, std::string(Line) + "uniform const float4x3\tGbxVisualPz01Projector0;");
            Set(codeId,
                suffix.empty()
                    ? std::string(VertexProjectorPositionNormal)
                    : std::string(Line) + "Output.Position\t  = v.Position;" + Line +
                          "Output.TcProjector = mul(v.Position, GbxVisualPz01Projector0).xyzz;");
        }
    }
    void Prelight() {
        if (!Can("PreLightV") || Get("PreLightV") == 0u)
            return;
        const auto selected = std::find_if(std::begin(PrelightCodes), std::end(PrelightCodes),
                                           [&](const char *name) { return Has(name); });
        const auto index = selected - std::begin(PrelightCodes);
        Set("DGbxVDefinedPC2_Prelight", "1");
        Set("DGbxVDefinedPC3_Prelight", "1");
        std::string code;
        if (index == 0)
            code = std::string(Line) + "Output.Color0.rgb\t= v.Color0;\\\r\n";
        else if (index == 5)
            code = std::string(Line) + "Output.PreLight.rgb\t= v.PreLight;";
        else if (index == 6)
            code = std::string(Line) + "Output.Color0.rgb\t= v.PreLight;" + Line +
                   "Output.Color1.rgb\t= v.PreLight;";
        else {
            code =
                std::string(Line) + "float3\t\tModCV = " +
                (context.prelightMode == 1u
                     ? "1"
                     : "saturate(GbxPrelight_ScaleTrans.x*v.Color1 + GbxPrelight_ScaleTrans.y)") +
                ";";
            if (index != 3 && index != 4) {
                code += std::string(Line) + "float3\t\tLightDir;" + Line +
                        "LightDir = GbxLightDirRgb0*max(0,dot(v.Normal, -GbxLightDirDir0));";
            }
            code += std::string(Line) + "Output.Color0.rgb\t= ModCV*v.Color0.a*(v.Color0);" + Line +
                    "Output.Color1.rgb\t= ModCV*v.Color0.a*saturate(v.Color0+" +
                    (index == 3 || index == 4 ? "GbxLightDirRgbDblSided0" : "LightDir") + ");";
        }
        Set(*selected, code);
    }
    bool Stage() {
        Base();
        if (classId == Vsh)
            return true;
        if (classId == Psh) {
            SetSwitch("Opacity", "DGbxPDefinedPC2_RenderPath_Opacity");
            SetSwitch("LightOcc", "DGbxPDefinedPC2_LightOcc");
            return true;
        }
        const bool pixel = classId == PHlsl;
        if (!pixel && Has("DGbxVGenCodePC3_TransTreeMip")) {
            CPlugMaterialCustom::SParamShaderFlags flags;
            incoming.GetParamValue(flags);
            collected.AddParam(flags);
            if (!flags.IsDefault() &&
                (TmnfFormat::MaterialCustomShaderFlagsArchiveCodec::Encode(flags.shaderFlags)
                     .shaderConfigurationWord &
                 0x40u) &&
                (TmnfFormat::ShaderRequirementArchiveCodec::Encode(flags.requirement)[0] & 0x200u))
                Set("DGbxVGenCodePC3_TransTreeMip", VertexTreeAlpha);
        }
        if (Can("Shadow")) {
            const auto value = Get("Shadow");
            if (value != 0u) {
                if (pixel) {
                    if (!PixelShadow(value))
                        return false;
                } else
                    VertexShadow(value);
            }
        }
        if (Can("ShadowMask")) {
            const auto value = Get("ShadowMask");
            if (value != 0u)
                ShadowMask(value, pixel);
        }
        if (Can("Projector")) {
            const auto value = Get("Projector");
            if (value != 0u)
                Projector(value, pixel);
        }
        if (pixel) {
            if (Can("WaterFog") && Get("WaterFog") != 0u) {
                Set("DGbxPGenLoadPC3_WaterFog", "\\\r\n\\\r\n\tsampler2D MapWaterFog;");
                Set("DGbxPGenCodePC3_WaterFog", PixelWaterFog);
            }
        } else
            Prelight();
        SetSwitch("Opacity", pixel ? "DGbxPDefinedPC2_RenderPath_Opacity"
                                   : "DGbxVDefinedPC2_RenderPath_Opacity");
        if (!pixel)
            SetSwitch("LightOcc", "DGbxVDefinedPC2_LightOcc");
        SetSwitch("SpecIntens", pixel ? "DGbxPDefinedPC2_RenderPath_SpecIntens"
                                      : "DGbxVDefinedPC2_RenderPath_SpecIntens");
        SetSwitch("LightFromMap", pixel ? "DGbxPDefinedPC3_RenderPath_LightFromMap"
                                        : "DGbxVDefinedPC3_RenderPath_LightFromMap");
        SetSwitch("PlaneDToAlpha", pixel ? "DGbxPDefinedPC3_RenderPath_PlaneDToAlpha"
                                         : "DGbxVDefinedPC3_RenderPath_PlaneDToAlpha");
        if (!pixel) {
            SetSwitch("BoneCount", "DGbxVDefinedPC2_BoneCount");
            for (const auto &user : context.vertexUsers) {
                if (std::find(source.defineIds.begin(), source.defineIds.end(), user.id) ==
                    source.defineIds.end())
                    continue;
                if (!user.generate)
                    return false;
                const auto value = Get(user.id);
                std::string generated;
                if (user.generate(generated, value))
                    Set(user.id, std::move(generated));
            }
            if (!source.inputTexCoordUsages.empty()) {
                const auto value = Get("TweakVInputUsage");
                if (value != 0u) {
                    const u32 index = (value >> 5u) & 15u;
                    if (index >= source.inputTexCoordUsages.size())
                        return false;
                    Set(Id(("DTwkVInputUsageTc_" + Name(source.inputTexCoordUsages[index]))
                               .c_str()),
                        "TEXCOORD" + std::to_string((value >> 1u) & 15u));
                }
            }
        }
        const char *night = pixel ? "DGbxPDefinedPC3_IsNight" : "DGbxVDefinedPC3_IsNight";
        if (Has(night) && Get("IsNight", AnyAssetAudience()) != 0u)
            Set(night, "1");
        return true;
    }
};
} // namespace

bool CanParameterizePlugGpu(u32 classId, const PlugGpuSourceState &source, const CMwId &parameter,
                            const PlugGpuParameterContext &context) {
    const auto name = parameter.IsLocalName() ? Name(parameter) : std::string{};
    if (classId == Vsh)
        return false;
    if (classId == Psh)
        return name == "Opacity" ? Has(source, "DGbxPDefinedPC2_RenderPath_Opacity")
                                 : name == "LightOcc" && Has(source, "DGbxPDefinedPC2_LightOcc");
    if (classId != VHlsl && classId != PHlsl)
        return false;
    const bool pixel = classId == PHlsl;
    if (name == "Shadow")
        return pixel ? HasAny(source, {"DGbxGenCodePC3_PS_Shadow", "DGbxPGenCodePC3_Shadow"})
                     : HasAny(source, {"DGbxGenCodePC3_VS_Shadow", "DGbxVGenCodePC3_Shadow"});
    if (name == "ShadowMask")
        return source.extraTexCoordStart != 0xffffffffu &&
               Has(source, pixel ? "DGbxPGenCodePC3_ShadowMask" : "DGbxVGenCodePC3_ShadowMask");
    if (name == "Projector")
        return pixel ? HasAny(source,
                              {"DGbxPGenCodePC3_Projector", "DGbxPGenCodePC3_Projector_TcInPS",
                               "DGbxPGenCodePC3_Projector_NoDot"})
                     : HasAny(source,
                              {"DGbxVGenCodePC3_Projector", "DGbxVGenCodePC3_Projector_TcInPS",
                               "DGbxVGenCodePC3_Projector_NoDot"});
    if (name == "PreLightV" && !pixel)
        return std::any_of(std::begin(PrelightCodes), std::end(PrelightCodes),
                           [&](const char *id) { return Has(source, id); });
    if (name == "WaterFog" && pixel)
        return Has(source, "DGbxPGenCodePC3_WaterFog");
    if (name == "Opacity")
        return Has(source, pixel ? "DGbxPDefinedPC2_RenderPath_Opacity"
                                 : "DGbxVDefinedPC2_RenderPath_Opacity");
    if (name == "SpecIntens")
        return Has(source, pixel ? "DGbxPDefinedPC2_RenderPath_SpecIntens"
                                 : "DGbxVDefinedPC2_RenderPath_SpecIntens");
    if (name == "LightFromMap")
        return Has(source, pixel ? "DGbxPDefinedPC3_RenderPath_LightFromMap"
                                 : "DGbxVDefinedPC3_RenderPath_LightFromMap");
    if (name == "PlaneDToAlpha")
        return Has(source, pixel ? "DGbxPDefinedPC3_RenderPath_PlaneDToAlpha"
                                 : "DGbxVDefinedPC3_RenderPath_PlaneDToAlpha");
    if (name == "LightOcc" && !pixel)
        return Has(source, "DGbxVDefinedPC2_LightOcc");
    if (name == "BoneCount" && !pixel)
        return Has(source, "DGbxVDefinedPC2_BoneCount");
    return !pixel &&
           std::find(source.defineIds.begin(), source.defineIds.end(), parameter) !=
               source.defineIds.end() &&
           std::any_of(context.vertexUsers.begin(), context.vertexUsers.end(),
                       [&](const auto &user) { return user.id == parameter; });
}

bool ApplyPlugGpuParameters(u32 classId, PlugGpuSourceState &source,
                            std::vector<PlugGpuDefinition> &definitions,
                            const CSystemFidParameters &incoming, CSystemFidParameters &collected,
                            const PlugGpuParameterContext &context) {
    if (classId != VHlsl && classId != PHlsl && classId != Psh && classId != Vsh)
        return false;
    return Apply{classId, source, definitions, incoming, collected, context}.Stage();
}
