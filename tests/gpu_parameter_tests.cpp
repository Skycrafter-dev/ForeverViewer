#include "engine/resources/plug_gpu_parameters.h"
#include "engine/resources/plug_file_gpu.h"
#include "engine/resources/system_fid_file.h"
#include "engine/core/classic_buffer.h"
#include "engine/rendering/plug_material_custom_parameters.h"
#include "format/materials/material_custom_shader_parameter_archive_codec.h"
#include "format/archive/mw_id_archive_codec.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <iostream>
#include <limits>
#include <sstream>
#include <stdexcept>

namespace {
unsigned cases = 0u, checks = 0u, failures = 0u;
void Check(bool condition, const char *message) {
    ++checks;
    if (!condition) {
        if (failures < 18u)
            std::cerr << "case " << cases << ": " << message << '\n';
        ++failures;
    }
}
template <std::size_t N> std::array<u32, N> Words(std::istream &input) {
    std::array<u32, N> words{};
    if (!input.read(reinterpret_cast<char *>(words.data()), sizeof words))
        throw std::runtime_error("truncated native record");
    return words;
}
std::string Text(std::istream &input, u32 count) {
    if (count > 1000000u)
        throw std::runtime_error("oversized native text");
    std::string result(count, '\0');
    if (!input.read(result.data(), result.size()))
        throw std::runtime_error("truncated native text");
    return result;
}
std::string Text(std::istream &input) {
    return Text(input, Words<1>(input)[0]);
}
CMwId Id(const std::string &name) {
    return CMwId::CreateFromLocalName(name.c_str());
}
struct ImportedGpu : CPlugFileGPU {
    ImportedGpu(u32 classId, PlugGpuParameterContext context, const std::string &text)
        : CPlugFileGPU(classId, std::move(context)) {
        struct Loader : CSystemFid::CLoader {
            CClassicBufferMemory buffer;
            CClassicBuffer *OpenBuffer(const CSystemFid *, CClassicBuffer::EMode, int) const override {
                return const_cast<CClassicBufferMemory *>(&buffer);
            }
            void CloseBuffer(const CSystemFid *, CClassicBuffer *) const override {}
            void UpdateFidProps(CSystemFid *) const override {}
            CSystemFid *GetRealFileOnDisk(CSystemFid *fid) const override { return fid; }
        } loader;
        loader.buffer.WriteAll(text.data(), text.size()); loader.buffer.Reset();
        CSystemFidFile fid; fid.SetFileName(CFastStringInt("Source.Txt")); fid.SetVirtualLoader(&loader, 0);
        Check(Import(&fid) == 1, "typed GPU parameter fixture import");
        fid.SetVirtualLoader(nullptr, 0);
    }
    bool Compile(int, std::string *) override { throw std::runtime_error("Apply must not compile HLSL"); }
};
std::array<u32, 2> Audience(const CSystemFidParameters::SParam &parameter) {
    constexpr AssetType types[]{AssetType::PlugShader, AssetType::PlugShaderPass,
                                AssetType::PlugFileVHlsl, AssetType::PlugFileGPUP};
    u32 mask = 0u;
    for (u32 i = 0u; i < 4u; ++i)
        if (parameter.MatchesAudience(AssetAudience(types[i])))
            mask |= 1u << i;
    // The fixture encodes a null native class-list pointer as zero, not an
    // empty list. DoesMatch(nullptr, classId) accepts every class (00428320).
    if (parameter.MatchesAudience(AssetAudience(AssetType::PlugBitmap))) {
        Check(mask == 15u, "unfiltered publication accepts every class");
        mask = 0u;
    } else Check(mask != 0u, "filtered publication has an actual class list");
    return {mask, static_cast<u32>(parameter.IsOptional())};
}

void NativeApply(std::istream &input, std::istream &expected, bool extended = false) {
    const auto header = Words<10>(input);
    const auto extra = extended ? Words<8>(input) : std::array<u32, 8>{0, 0, 0, 0, 0, 0, 1, 0};
    Check(header[0] == cases, "fixture index");
    constexpr u32 classes[]{0x09074000u, 0x09077000u, 0x09045000u, 0x09042000u};
    if (header[1] >= 4u || extra[6] == 0u || extra[6] > 3u)
        throw std::runtime_error("invalid native case header");
    const u32 classId = classes[header[1]];
    PlugGpuParameterContext context;
    context.supportedDevice = header[2];
    context.shadowQuality = header[3];
    context.shadowDichotomyCount = header[4];
    std::memcpy(&context.shadowPower, &header[5], sizeof(float));
    context.prelightMode = header[8];
    CSystemFidParameters incoming;
    for (u32 i = 0u; i < header[6]; ++i) {
        const auto parameter = Words<2>(input);
        incoming.AddParam(CSystemFidParameters::SParam_Id(
            Id(Text(input, parameter[0])), parameter[1], ShaderParameterAudience(), 0));
    }
    const std::array<u32, 5> flagWords{extra[1], extra[2], extra[3], extra[4], extra[5]};
    if (extra[0])
        incoming.AddParam(TmnfFormat::MaterialCustomShaderParameterArchiveCodec::Decode(flagWords));
    u32 userCalls = 0;
    std::vector<CMwId> userIds;
    if (extra[7]) {
        for (const char *name : {"DGbxUserFirst", "DGbxUserDecline", "DGbxUserLast"}) {
            userIds.push_back(Id(name));
            context.vertexUsers.push_back({Id(name), [&, name](std::string &text, u32 value) {
                                               ++userCalls;
                                               text = std::string("user:") + name + ':' +
                                                      std::to_string(value);
                                               return std::strcmp(name, "DGbxUserDecline") != 0;
                                           }});
        }
    }
    PlugGpuSourceState source;
    const auto text = Text(input, header[9]);
    std::unique_ptr<ImportedGpu> gpu;
    if (header[1] < 2u) {
        gpu = std::make_unique<ImportedGpu>(classId, context, text);
        source = gpu->SourceState();
    } else Check(source.Update(classId, text, userIds), "source discovery");
    for (const auto &sampler : source.skipSamplers) {
        for (u32 kind = 0u; kind < 2u; ++kind) {
            if ((header[7] & (1u << kind)) == 0u)
                continue;
            SPlugGpuParamSkipSampler parameter(
                sampler.name, static_cast<SPlugGpuParamSkipSampler::EKind>(kind), AnyAssetAudience());
            parameter.skip = true;
            incoming.AddParam(parameter);
        }
    }
    std::vector<PlugGpuDefinition> definitions;
    for (u32 step = 0; step < extra[6]; ++step) {
        CSystemFidParameters empty, collected;
        const auto &parameters = step == 1 ? empty : incoming;
        userCalls = 0;
        if (gpu) {
            CFastBuffer<CMwNod::SManuallyLoadedFid> dependencies;
            gpu->ApplyFidParameters(&parameters, &collected, dependencies);
            Check(dependencies.empty() && !gpu->IsReady() && gpu->Version() == 0x101u,
                  "HLSL Apply must not invent dependencies or compile");
            source = gpu->SourceState(); definitions = gpu->Compilation().definitions;
        } else Check(ApplyPlugGpuParameters(classId, source, definitions, parameters, collected, context),
                     "GPU definition application");
        const auto result = Words<4>(expected);
        Check(result[0] == cases, "native output index");
        for (u32 i = 0u; i < result[1]; ++i) {
            const auto query = Words<4>(expected);
            const auto name = Text(expected);
            if (query[0] == 2u) {
                CSystemFidParameters::SParam_Id parameter(Id(name), 0u, {}, 0);
                Check(static_cast<u32>(parameters.GetParamValue(parameter)) == query[2] &&
                          parameter.value == query[3],
                      "native input query value");
            } else if (query[0] == 5u) {
                CPlugMaterialCustom::SParamShaderFlags parameter;
                const auto found = parameters.GetParamValue(parameter);
                Check(static_cast<u32>(found) == query[2], "native flags query presence");
                if (found)
                    Check(TmnfFormat::MaterialCustomShaderParameterArchiveCodec::Encode(
                              parameter)[0] == query[3],
                          "native flags query word");
            } else if (query[0] == 6u || query[0] == 7u) {
                SPlugGpuParamSkipSampler parameter(
                    Id(name), static_cast<SPlugGpuParamSkipSampler::EKind>(query[0] - 6u), {});
                Check(static_cast<u32>(parameters.GetParamValue(parameter)) == query[2] &&
                          parameter.skip == (query[3] != 0),
                      "native sampler query value");
            } else
                Check(false, "known query category");
        }
        std::vector<std::array<u32, 2>> audiences;
        std::vector<CMwId> publishedIds;
        bool publishedFlags = false;
        for (u32 i = 0u; i < result[2]; ++i) {
            const auto publication = Words<3>(expected);
            const auto name = Text(expected);
            if (publication[0] == 2u) {
                publishedIds.push_back(Id(name));
                CSystemFidParameters::SParam_Id parameter(Id(name), 0u, {}, 0);
                Check(collected.GetParamValue(parameter) != 0 && parameter.value == publication[2],
                      "native collected ID parameter");
                if (extended)
                    audiences.push_back(Audience(parameter));
            } else if (publication[0] == 6u || publication[0] == 7u) {
                SPlugGpuParamSkipSampler parameter(
                    Id(name), static_cast<SPlugGpuParamSkipSampler::EKind>(publication[0] - 6u),
                    {});
                Check(collected.GetParamValue(parameter) != 0 &&
                          parameter.skip == (publication[2] != 0u),
                      "native collected sampler parameter");
                if (extended)
                    audiences.push_back(Audience(parameter));
            } else if (publication[0] == 5u) {
                publishedFlags = true;
                CPlugMaterialCustom::SParamShaderFlags parameter;
                const auto wanted =
                    extra[0] && step != 1
                        ? flagWords
                        : TmnfFormat::MaterialCustomShaderParameterArchiveCodec::Encode(
                              CPlugMaterialCustom::SParamShaderFlags{});
                Check(collected.GetParamValue(parameter) != 0 &&
                          TmnfFormat::MaterialCustomShaderParameterArchiveCodec::Encode(
                              parameter) == wanted,
                      "native collected shader flags payload");
                if (extended)
                    audiences.push_back(Audience(parameter));
            } else
                Check(false, "known native parameter category");
        }
        for (const char *name :
             {"Shadow", "ShadowMask", "Projector", "WaterFog", "PreLightV", "Opacity", "LightOcc",
              "SpecIntens", "LightFromMap", "PlaneDToAlpha", "BoneCount", "TweakVInputUsage",
              "IsNight", "DGbxUserFirst", "DGbxUserDecline", "DGbxUserLast"}) {
            CSystemFidParameters::SParam_Id probe(Id(name), 0u, {}, 0);
            Check((collected.GetParamValue(probe) != 0) ==
                      (std::find(publishedIds.begin(), publishedIds.end(), Id(name)) !=
                       publishedIds.end()),
                  "native publication presence/absence");
        }
        CPlugMaterialCustom::SParamShaderFlags flagsProbe;
        Check((collected.GetParamValue(flagsProbe) != 0) == publishedFlags,
              "native flags publication presence/absence");
        Check(definitions.size() == result[3], "native definition count");
        for (u32 i = 0u; i < result[3]; ++i) {
            const auto name = Text(expected), value = Text(expected);
            Check(i < definitions.size() && definitions[i].id == Id(name),
                  "native definition order/name");
            const bool equal = i < definitions.size() && definitions[i].value == value;
            if (!equal && failures < 18u)
                std::cerr << "definition " << name << " expected bytes=" << value.size()
                          << " actual bytes="
                          << (i < definitions.size() ? definitions[i].value.size() : 0u) << '\n';
            Check(equal, "native generated definition bytes");
        }
        if (extended) {
            const auto tail = Words<3>(expected);
            Check(source.skipSamplers.size() == tail[0], "native retained sampler count");
            Check(tail[1] == (classId == 0x09045000u),
                  "native Psh compilation boundary (not executed by definition module)");
            Check(tail[2] == userCalls, "native user callback count");
            for (u32 i = 0u; i < tail[0]; ++i)
                Check(i < source.skipSamplers.size() &&
                          source.skipSamplers[i].enabled == (Words<1>(expected)[0] != 0),
                      "native retained sampler enable");
            for (const auto &audience : audiences)
                Check(audience == Words<2>(expected),
                      "native publication audience and optional flag");
        }
    }
    ++cases;
}

std::string Unhex(const std::string &text) {
    if (text.size() % 2u)
        throw std::runtime_error("odd hex fixture");
    std::string result(text.size() / 2u, '\0');
    auto digit = [](char c) -> unsigned {
        if (c >= '0' && c <= '9')
            return c - '0';
        if (c >= 'a' && c <= 'f')
            return c - 'a' + 10;
        throw std::runtime_error("invalid hex fixture");
    };
    for (std::size_t i = 0; i < result.size(); ++i)
        result[i] = static_cast<char>(digit(text[2 * i]) * 16u + digit(text[2 * i + 1]));
    return result;
}

void Powers(std::istream &fixture) {
    PlugGpuSourceState source;
    source.Update(0x09077000u, "DGbxPGenCodePC3_Shadow ");
    CSystemFidParameters incoming;
    incoming.AddParam(CSystemFidParameters::SParam_Id(Id("Shadow"), 1u, {}, 0));
    const auto powerId = Id("DGbxPDefinedPC3_Shadow_Power");
    std::string bits, expected;
    while (fixture >> bits >> expected) {
        PlugGpuParameterContext context;
        const auto word = static_cast<u32>(std::stoul(bits, nullptr, 16));
        std::memcpy(&context.shadowPower, &word, sizeof word);
        std::vector<PlugGpuDefinition> definitions;
        CSystemFidParameters collected;
        Check(
            ApplyPlugGpuParameters(0x09077000u, source, definitions, incoming, collected, context),
            "finite native shadow power");
        const auto found = std::find_if(definitions.begin(), definitions.end(),
                                        [&](const auto &d) { return d.id == powerId; });
        Check(found != definitions.end() && found->value == expected,
              "original CRT shadow-power text");
        ++cases;
    }
}

void Guards() {
    PlugGpuSourceState source;
    PlugGpuParameterContext context;
    std::vector<PlugGpuDefinition> definitions;
    CSystemFidParameters incoming, collected;
    Check(!ApplyPlugGpuParameters(0u, source, definitions, incoming, collected, context),
          "reject unknown GPU class");
    source.Update(0x09074000u, "DGbxVGenCodePC3_Shadow ");
    CMwId translated;
    Check(TmnfFormat::CMwIdArchiveCodec::Materialize(
              {TmnfFormat::ArchiveIdentifierKind::TranslatedName, 0u}, "Shadow", translated),
          "translated ID fixture");
    Check(CanParameterizePlugGpu(0x09074000u, source, Id("Shadow"), context) &&
              !CanParameterizePlugGpu(0x09074000u, source, translated, context),
          "eligibility preserves ID identity kind");
    source.Update(0x09074000u, "DTwkVInputUsageTc_A ");
    incoming.AddParam(CSystemFidParameters::SParam_Id(Id("TweakVInputUsage"), 33u, {}, 0));
    Check(!ApplyPlugGpuParameters(0x09074000u, source, definitions, incoming, collected, context),
          "reject native out-of-bounds input usage");
    incoming.ResetAllParameters();
    source.Update(0x09077000u, "DGbxPGenCodePC3_Shadow ");
    incoming.AddParam(CSystemFidParameters::SParam_Id(Id("Shadow"), 1u, {}, 0));
    for (float value :
         {std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN()}) {
        context.shadowPower = value;
        Check(
            !ApplyPlugGpuParameters(0x09077000u, source, definitions, incoming, collected, context),
            "reject nonfinite generated HLSL constant");
    }
    source.Update(0x09074000u, "DGbxUserFirst ", {Id("DGbxUserFirst")});
    context.vertexUsers = {{Id("DGbxUserFirst"), {}}};
    Check(!ApplyPlugGpuParameters(0x09074000u, source, definitions, incoming, collected, context),
          "reject missing registered generator");
}
} // namespace

int main(int argc, char **argv) {
    if (argc != 2 && argc != 3)
        return 2;
    try {
        Guards();
        if (argc == 2) {
            std::ifstream fixture(argv[1]);
            if (!fixture)
                return 2;
            std::string line;
            while (std::getline(fixture, line)) {
                const auto split = line.find('\t');
                if (split == std::string::npos)
                    throw std::runtime_error("missing fixture column");
                std::istringstream input(Unhex(line.substr(0, split))),
                    expected(Unhex(line.substr(split + 1)));
                NativeApply(input, expected, true);
                Check(input.peek() == std::char_traits<char>::eof() &&
                          expected.peek() == std::char_traits<char>::eof(),
                      "complete fixture row");
            }
        } else if (std::strcmp(argv[1], "--powers") == 0) {
            std::ifstream fixture(argv[2]);
            if (!fixture)
                return 2;
            Powers(fixture);
        } else {
            std::ifstream input(argv[1], std::ios::binary), expected(argv[2], std::ios::binary);
            if (!input || !expected)
                return 2;
            while (input.peek() != std::char_traits<char>::eof())
                NativeApply(input, expected);
            Check(cases != 0u && expected.peek() == std::char_traits<char>::eof(),
                  "complete native fixture consumption");
        }
        Check(cases != 0u, "nonempty native fixture");
        std::cout << cases << " cases, " << checks << " checks, " << failures << " failures\n";
        return failures ? 1 : 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 2;
    }
}
