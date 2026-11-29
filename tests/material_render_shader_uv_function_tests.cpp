#include "format/archive/archive_class_ids.h"
#include "format/materials/material_render_archive_decoder.h"
#include "format/pack/installed/plug_file_pack.h"

#include <array>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

namespace {

using Bytes = std::vector<unsigned char>;
constexpr std::uint32_t Null = 0xffffffffu;
constexpr std::uint32_t End = 0xfacade01u;

void Word(Bytes *bytes, std::uint32_t value) {
    for (unsigned index = 0u; index < 4u; ++index) {
        bytes->push_back(static_cast<unsigned char>(value >> (8u * index)));
    }
}

void Real(Bytes *bytes, float value) {
    std::uint32_t bits = 0u;
    std::memcpy(&bits, &value, sizeof(bits));
    Word(bytes, bits);
}

void Text(Bytes *bytes, const std::string &value) {
    Word(bytes, static_cast<std::uint32_t>(value.size()));
    bytes->insert(bytes->end(), value.begin(), value.end());
}

Bytes Gbx(std::uint32_t classId,
          const std::vector<std::string> &references,
          const Bytes &body,
          unsigned inlineNodes = 0u) {
    Bytes bytes{'G', 'B', 'X', 6, 0, 'B', 'U', 'U', 'R'};
    Word(&bytes, classId);
    Word(&bytes, 0u);
    Word(&bytes, static_cast<std::uint32_t>(
            references.size() + 1u + inlineNodes));
    Word(&bytes, static_cast<std::uint32_t>(references.size()));
    if (!references.empty()) {
        Word(&bytes, 0u);
        Word(&bytes, 0u);
        for (std::size_t index = 0u; index < references.size(); ++index) {
            Word(&bytes, 1u);
            Text(&bytes, references[index]);
            Word(&bytes, static_cast<std::uint32_t>(index + 1u));
            Word(&bytes, 1u);
            Word(&bytes, 0u);
        }
    }
    bytes.insert(bytes.end(), body.begin(), body.end());
    return bytes;
}

void AppendLayerUvFunction(
        Bytes *body, float period, float phase, std::uint32_t signalFlags,
        std::array<float, 2u> base, std::array<float, 2u> velocity,
        std::array<float, 2u> scale, const char *inputName = nullptr,
        const char *layerName = "Clouds", bool writeIdEncoding = true) {
    Word(body, TMNF_CLASS_CFuncPlug + 5u);
    Real(body, period);
    Real(body, phase);
    Word(body, 1u);
    Word(body, 0u);
    if (writeIdEncoding) Word(body, 3u);
    if (inputName == nullptr) {
        Word(body, Null);
    } else {
        Word(body, 0x40000000u);
        Text(body, inputName);
    }
    Word(body, TMNF_CLASS_CFuncShaderLayerUV + 5u);
    Text(body, layerName);
    Word(body, signalFlags);
    Word(body, TMNF_CLASS_CFuncShaderLayerUV + 0x0du);
    for (float value : base) Real(body, value);
    for (float value : velocity) Real(body, value);
    for (float value : scale) Real(body, value);
    Word(body, End);
}

Bytes LayerUvFunction(float period, float phase, std::uint32_t signalFlags,
                      std::array<float, 2u> base,
                      std::array<float, 2u> velocity,
                      std::array<float, 2u> scale,
                      const char *inputName = nullptr,
                      const char *layerName = "Clouds") {
    Bytes body;
    AppendLayerUvFunction(&body, period, phase, signalFlags, base, velocity,
                          scale, inputName, layerName);
    return Gbx(TMNF_CLASS_CFuncShaderLayerUV, {}, body);
}

void AppendInlineLayerUvFunction(
        Bytes *body, std::uint32_t nodeIndex, float period,
        std::uint32_t signalFlags, const char *layerName,
        const char *inputName = nullptr, bool writeIdEncoding = true) {
    Word(body, nodeIndex);
    Word(body, TMNF_CLASS_CFuncShaderLayerUV);
    AppendLayerUvFunction(body, period, 0.0f, signalFlags,
                          {0.0f, 0.0f}, {1.0f, 1.0f}, {1.0f, 1.0f},
                          inputName, layerName, writeIdEncoding);
}

Bytes ShaderWithFunctionReference(
        const char *functionName = "DefaultClouds.FuncShader.Gbx") {
    Bytes body;
    Word(&body, 0x0900200eu);
    Word(&body, 1u);
    Word(&body, 0u);
    Word(&body, Null);
    Word(&body, 0u);
    for (std::uint32_t value :
         {0x09002016u, 0xb0038800u, 0u, 0u, Null}) {
        Word(&body, value);
    }
    body.push_back(1u);
    body.push_back(0u);
    for (std::uint32_t value :
         {0x09026002u, 0u, 0x09026008u, 0x06000001u,
          0x007f007fu, End}) {
        Word(&body, value);
    }
    return Gbx(TMNF_CLASS_CPlugShaderApply,
               {functionName}, body);
}

void Add(CPlugFilePack *pack, const std::string &name, const Bytes &bytes,
         std::uint32_t classId) {
    CPlugFileFidContainer_SFileDesc file;
    file.folderIndex = Null;
    file.name = name;
    file.uncompressedSize = bytes.size();
    file.compressedSize = bytes.size();
    file.offsetRel = pack->bytes.Size();
    file.classId = classId;
    file.flags = CPlugFileFidContainer_SFileDesc::ForceNoCryptFlag;
    pack->bytes.Append(bytes.data(), bytes.size());
    pack->files.push_back(file);
}

bool Check(bool condition, const char *message) {
    if (!condition) std::cerr << message << '\n';
    return condition;
}

bool TestDayFunctionBlob(void) {
    const Bytes bytes = LayerUvFunction(
            100.0f, 0.0f, 4u, {0.0f, 0.0f}, {1.0f, 1.0f},
            {0.001f, 0.001f});
    std::vector<MaterialRenderShaderUvFunctionDefinition> functions;
    if (!Check(DecodeShaderUvFunctionsGbx(
                       bytes.data(), bytes.size(),
                       "Techno\\Func\\FuncShader\\DefaultClouds.FuncShader.Gbx",
                       "Rally\\Media\\Moods\\Day\\Clouds.FuncShader.Gbx",
                       &functions),
               "Rally Day function did not decode") ||
        !Check(functions.size() == 1u,
               "Rally Day function count was not one")) {
        return false;
    }
    const auto &function = functions.front();
    return Check(function.hasLayerBinding && function.decoded &&
                         function.period == 100.0f &&
                         function.phase == 0.0f &&
                         function.inputId == Null &&
                         function.inputName.empty() &&
                         function.layerName == "Clouds" &&
                         function.signalFlags == 4u &&
                         function.base == std::array<float, 2u>{0.0f, 0.0f} &&
                         function.velocity == std::array<float, 2u>{1.0f, 1.0f} &&
                         function.scale == std::array<float, 2u>{0.001f, 0.001f} &&
                         function.sourcePlainPath.find("DefaultClouds") !=
                                 std::string::npos &&
                         function.selectedPath.find("Rally\\Media\\Moods\\Day") !=
                                 std::string::npos,
                 "Rally Day function fields were decoded at wrong offsets");
}

bool TestNamedInputAndUnsupportedSignal(void) {
    const Bytes named = LayerUvFunction(
            2.0f, 0.25f, 4u, {2.0f, 3.0f}, {4.0f, 5.0f},
            {6.0f, 7.0f}, "LocalTime");
    std::vector<MaterialRenderShaderUvFunctionDefinition> functions;
    bool okay = Check(DecodeShaderUvFunctionsGbx(
                              named.data(), named.size(), "Named", "Named",
                              &functions) && functions.size() == 1u,
                      "named-input function did not decode");
    if (functions.size() == 1u) {
        okay &= Check(functions[0].hasLayerBinding &&
                              functions[0].decoded &&
                              functions[0].inputId == 0x40000000u &&
                              functions[0].inputName == "LocalTime" &&
                              functions[0].phase == 0.25f,
                      "semantic input name or archived phase was lost");
    }
    const Bytes unsupported = LayerUvFunction(
            2.0f, 0.0f, 2u, {0.5f, 0.5f}, {0.0f, 360.0f},
            {9.0f, 9.0f});
    functions.clear();
    okay &= Check(DecodeShaderUvFunctionsGbx(
                           unsupported.data(), unsupported.size(),
                           "Unsupported", "Unsupported", &functions) &&
                           functions.size() == 1u &&
                           functions[0].hasLayerBinding &&
                           !functions[0].decoded &&
                           functions[0].layerName == "Clouds" &&
                           functions[0].signalFlags == 2u,
                   "unsupported signal lost its parsed layer binding");
    return okay;
}

bool TestOrderedUnsupportedLayerOverrides(void) {
    Bytes body;
    Word(&body, TMNF_CLASS_CFuncShaders);
    Word(&body, 3u);
    AppendInlineLayerUvFunction(
            &body, 2u, 100.0f, 4u, "Clouds");
    AppendInlineLayerUvFunction(
            &body, 3u, 3.0f, 2u, "Detail", nullptr, false);
    AppendInlineLayerUvFunction(
            &body, 4u, 7.0f, 2u, "Clouds", "OverrideTime", false);
    Word(&body, End);
    const Bytes bytes = Gbx(TMNF_CLASS_CFuncShaders, {}, body, 3u);

    std::vector<MaterialRenderShaderUvFunctionDefinition> functions;
    if (!Check(DecodeShaderUvFunctionsGbx(
                       bytes.data(), bytes.size(), "Ordered", "Ordered",
                       &functions),
               "ordered function collection did not decode") ||
        !Check(functions.size() == 3u,
               "unsupported functions were dropped from collection order")) {
        return false;
    }
    return Check(
            functions[0].hasLayerBinding && functions[0].decoded &&
                    functions[0].layerName == "Clouds" &&
                    functions[0].signalFlags == 4u &&
                    functions[1].hasLayerBinding && !functions[1].decoded &&
                    functions[1].layerName == "Detail" &&
                    functions[1].signalFlags == 2u &&
                    functions[2].hasLayerBinding && !functions[2].decoded &&
                    functions[2].layerName == "Clouds" &&
                    functions[2].signalFlags == 2u &&
                    functions[2].period == 7.0f &&
                    functions[2].inputId == 0x40000000u &&
                    functions[2].inputName == "OverrideTime",
            "function collection did not preserve later same-layer metadata");
}

bool TestOrderedExternalChildRetention(void) {
    Bytes body;
    Word(&body, TMNF_CLASS_CFuncShaders);
    Word(&body, 3u);
    AppendInlineLayerUvFunction(
            &body, 3u, 100.0f, 4u, "Clouds");
    Word(&body, 1u);
    AppendInlineLayerUvFunction(
            &body, 4u, 5.0f, 4u, "Detail", nullptr, false);
    Word(&body, End);
    const Bytes bytes = Gbx(
            TMNF_CLASS_CFuncShaders,
            {"ExternalOverride.FuncShader.Gbx"}, body, 2u);

    std::vector<MaterialRenderShaderUvFunctionDefinition> functions;
    if (!Check(DecodeShaderUvFunctionsGbx(
                       bytes.data(), bytes.size(),
                       "Functions\\Parent.FuncShader.Gbx", "SelectedParent",
                       &functions),
               "collection with external child did not decode") ||
        !Check(functions.size() == 3u,
               "external child was dropped from collection order")) {
        return false;
    }
    return Check(
            functions[0].hasLayerBinding && functions[0].decoded &&
                    functions[0].layerName == "Clouds" &&
                    !functions[1].hasLayerBinding &&
                    !functions[1].decoded &&
                    functions[1].sourcePlainPath ==
                            "Functions\\ExternalOverride.FuncShader.Gbx" &&
                    functions[1].selectedPath.empty() &&
                    functions[2].hasLayerBinding && functions[2].decoded &&
                    functions[2].layerName == "Detail",
            "external child placeholder did not preserve ordered identity");
}

bool TestShaderExternalFunctionBinding(void) {
    CPlugFilePack pack;
    Add(&pack, "DefaultClouds.FuncShader.Gbx",
        LayerUvFunction(2.0f, 0.0f, 4u, {0.0f, 0.0f}, {1.0f, 1.0f},
                        {1.0f, 1.0f}),
        TMNF_CLASS_CFuncShaderLayerUV);
    Add(&pack, "NormY.Shader.Gbx", ShaderWithFunctionReference(),
        TMNF_CLASS_CPlugShaderApply);
    const auto definition = DecodeShaderRenderArchive(pack, "NormY.Shader.Gbx");
    return Check(definition && definition->ShaderUvFunctions().size() == 1u &&
                         definition->ShaderClassId() == TMNF_CLASS_CPlugShaderApply &&
                         definition->ShaderPassesComplete() &&
                         definition->ShaderUvFunctions()[0].hasLayerBinding &&
                         definition->ShaderUvFunctions()[0].decoded &&
                         definition->ShaderUvFunctions()[0].sourcePlainPath ==
                                 "DefaultClouds.FuncShader.Gbx" &&
                         definition->ShaderUvFunctions()[0].layerName == "Clouds" &&
                         definition->ShaderUvFunctions()[0].scale ==
                                 std::array<float, 2u>{1.0f, 1.0f},
                 "shader external function reference was not transported");
}

bool TestUnresolvedExternalFunctionBinding(void) {
    CPlugFilePack missingPack;
    Add(&missingPack, "Missing.Shader.Gbx", ShaderWithFunctionReference(),
        TMNF_CLASS_CPlugShaderApply);
    const auto missing = DecodeShaderRenderArchive(
            missingPack, "Missing.Shader.Gbx");
    bool okay = Check(
            missing && missing->ShaderUvFunctions().size() == 1u &&
                    !missing->ShaderUvFunctions()[0].hasLayerBinding &&
                    !missing->ShaderUvFunctions()[0].decoded &&
                    missing->ShaderUvFunctions()[0].sourcePlainPath ==
                            "DefaultClouds.FuncShader.Gbx" &&
                    missing->ShaderUvFunctions()[0].selectedPath.empty(),
            "missing external function source reference was discarded");

    CPlugFilePack unsupportedPack;
    Add(&unsupportedPack, "UnsupportedClouds.FuncShader.Gbx",
        LayerUvFunction(2.0f, 0.0f, 2u, {0.5f, 0.5f}, {0.0f, 360.0f},
                        {9.0f, 9.0f}),
        TMNF_CLASS_CFuncShaderLayerUV);
    Add(&unsupportedPack, "Unsupported.Shader.Gbx",
        ShaderWithFunctionReference("UnsupportedClouds.FuncShader.Gbx"),
        TMNF_CLASS_CPlugShaderApply);
    const auto unsupported = DecodeShaderRenderArchive(
            unsupportedPack, "Unsupported.Shader.Gbx");
    okay &= Check(
            unsupported && unsupported->ShaderUvFunctions().size() == 1u &&
                    unsupported->ShaderUvFunctions()[0].hasLayerBinding &&
                    !unsupported->ShaderUvFunctions()[0].decoded &&
                    unsupported->ShaderUvFunctions()[0].sourcePlainPath ==
                            "UnsupportedClouds.FuncShader.Gbx" &&
                    unsupported->ShaderUvFunctions()[0].selectedPath ==
                            "UnsupportedClouds.FuncShader.Gbx" &&
                    unsupported->ShaderUvFunctions()[0].layerName == "Clouds" &&
                    unsupported->ShaderUvFunctions()[0].signalFlags == 2u,
            "unsupported external function was fabricated as decoded type 4");
    return okay;
}

bool TestOutputAlphaTextureApplySelection(void) {
    constexpr std::uint32_t Psh = 0x09045000u;
    constexpr std::uint32_t PHlsl = 0x09077000u;
    bool okay = Check(
            MaterialRenderOutputAlphaTextureApplyIndex(
                    true, PHlsl, {}, false) == 0u,
            "PHlsl output-alpha apply did not retain native default zero");
    okay &= Check(
            MaterialRenderOutputAlphaTextureApplyIndex(
                    false, 0u, {}, false) == 0u,
            "missing pixel program did not use native apply-zero fallback");
    okay &= Check(
            MaterialRenderOutputAlphaTextureApplyIndex(
                    true, Psh,
                    "// Decl(t1, 2D, Opacity)\n"
                    "// Decl(T4, Cube, Opacity)\n",
                    true) == 4u,
            "Psh did not select the last exact Opacity declaration");
    okay &= Check(
            MaterialRenderOutputAlphaTextureApplyIndex(
                    true, Psh,
                    "Decl(t7, 2D, Opacity)\n"
                    "// Decl (t5, 2D, Opacity)\n"
                    "// Decl(t2, 2D)\n",
                    true) == 0u,
            "Psh fabricated metadata outside native comment directives");
    okay &= Check(
            MaterialRenderOutputAlphaTextureApplyIndex(
                    true, Psh, "// Decl(t 3, 2D, Opacity)\n", true) ==
                    3u,
            "Psh lost native whitespace handling in a texture register");
    for (const std::string_view unsupported : {
                 "#ifdef USE_ALPHA\n// Decl(t1, 2D, Opacity)\n#endif\n",
                 "// #include Alpha.inc\n// Decl(t1, 2D, Opacity)\n",
                 "// Decl(t8, 2D, Opacity)\n",
                 "// Decl(t42949672960, 2D, Opacity)\n",
                 "// Decl(t1, 2D, Opacity, Extra)\n",
                 "// Decl(t1, 2D, Opacity\n"}) {
        okay &= Check(
                !MaterialRenderOutputAlphaTextureApplyIndex(
                        true, Psh, unsupported, true),
                "unsupported conditional or malformed Psh fabricated apply zero");
    }
    okay &= Check(
            !MaterialRenderOutputAlphaTextureApplyIndex(
                    true, Psh, {}, false) &&
                    !MaterialRenderOutputAlphaTextureApplyIndex(
                            true, 0x09096000u,
                            "Decl(t3, Sampler2D, Opacity)", true),
            "unknown source or program class fabricated an apply index");
    okay &= Check(
            MaterialRenderResolveOutputAlphaTextureApplyIndex(2u, 4u) == 2u &&
                    MaterialRenderResolveOutputAlphaTextureApplyIndex(7u, 4u) ==
                            0u &&
                    MaterialRenderResolveOutputAlphaTextureApplyIndex(
                            std::numeric_limits<std::uint32_t>::max(), 4u) ==
                            0u,
            "valid or fallback output-alpha apply resolution changed");
    okay &= Check(
            !MaterialRenderResolveOutputAlphaTextureApplyIndex(0u, 0u) &&
                    !MaterialRenderResolveOutputAlphaTextureApplyIndex(
                            std::nullopt, 4u) &&
                    !MaterialRenderResolveOutputAlphaTextureApplyIndex(
                            0u, std::nullopt),
            "no-apply or unknown metadata fabricated an apply slot");
    return okay;
}

bool TestEffectiveShaderRequirementProvenance(void) {
    MaterialRenderDefinition raw;
    raw.SetShaderRequirementFlags(0xc0000100u);
    bool okay = Check(raw.ShaderClassId() == 0u && !raw.EffectiveShaderRequirementFlags(),
                      "unknown shader class fabricated load-completion behavior");
    raw.SetShaderClassId(TMNF_CLASS_CPlugShader);
    okay &= Check(
            raw.ShaderClassId() == TMNF_CLASS_CPlugShader &&
                    raw.EffectiveShaderRequirementFlags() == 0x80038100u &&
                    raw.ShaderRequirementFlags() == 0xc0000100u,
            "base requirement normalization or legacy raw metadata changed");

    MaterialRenderDefinition normalizedThenOverridden;
    normalizedThenOverridden.SetShaderRequirementFlags(0xc0000100u);
    normalizedThenOverridden.SetShaderClassId(TMNF_CLASS_CPlugShader);
    normalizedThenOverridden.InheritEffectiveShaderRequirementOverride(
            0x80u, 0x40000080u);
    okay &= Check(
            normalizedThenOverridden.EffectiveShaderRequirementFlags() ==
                            0x00038100u &&
                    normalizedThenOverridden.ShaderRequirementFlags() ==
                            0xc0000100u,
            "control 0x80 replaced low bits instead of only bit 31");

    MaterialRenderDefinition highBit;
    highBit.InheritEffectiveShaderRequirementOverride(
            0x80u, 0x30039080u);
    okay &= Check(
            !highBit.EffectiveShaderRequirementFlags(),
            "override fabricated an effective word before base decode");
    highBit.InheritShaderStateSnapshot(0x30039080u, 0x0020fff1u);
    highBit.SetShaderRequirementFlags(0x80040100u);
    highBit.SetShaderClassId(TMNF_CLASS_CPlugShader);
    okay &= Check(
            highBit.EffectiveShaderRequirementFlags() == 0x00078100u &&
                    highBit.ShaderRequirementFlags() == 0x30039080u,
            "high-bit override lost base low bits or changed legacy metadata");

    MaterialRenderDefinition zeroOverride;
    zeroOverride.InheritEffectiveShaderRequirementOverride(0x80u, 0u);
    zeroOverride.SetShaderRequirementFlags(0x80040100u);
    zeroOverride.SetShaderClassId(TMNF_CLASS_CPlugShader);
    okay &= Check(
            zeroOverride.EffectiveShaderRequirementFlags() == 0x00078100u,
            "meaningful zero high-bit override was discarded");

    MaterialRenderDefinition setBeforeOverride;
    setBeforeOverride.SetShaderRequirementFlags(0x80040100u);
    setBeforeOverride.SetShaderClassId(TMNF_CLASS_CPlugShader);
    setBeforeOverride.InheritEffectiveShaderRequirementOverride(
            0x80u, 0x30039080u);
    okay &= Check(
            setBeforeOverride.EffectiveShaderRequirementFlags() ==
                    0x00078100u,
            "late requirement override did not recompute a known base");

    MaterialRenderDefinition partial;
    partial.InheritEffectiveShaderRequirementOverride(0x40u, 0x200u);
    partial.SetShaderRequirementFlags(0x30000100u);
    partial.SetShaderClassId(TMNF_CLASS_CPlugShader);
    okay &= Check(
            partial.EffectiveShaderRequirementFlags() == 0x30038300u,
            "partial-mask override failed to preserve unrelated base bits");

    MaterialRenderDefinition precedence;
    precedence.InheritEffectiveShaderRequirementOverride(0x80u, 0x80u);
    precedence.InheritEffectiveShaderRequirementOverride(0x40u, 0x200u);
    precedence.SetShaderRequirementFlags(0x80000000u);
    precedence.SetShaderClassId(TMNF_CLASS_CPlugShader);
    okay &= Check(
            precedence.EffectiveShaderRequirementFlags() == 0x00038000u,
            "a parent requirement override replaced the most-derived one");

    MaterialRenderDefinition defaultParameter;
    defaultParameter.SetShaderClassId(TMNF_CLASS_CPlugShader);
    defaultParameter.SetShaderRequirementFlags(0x80000000u);
    defaultParameter.InheritEffectiveShaderRequirementOverride(0x80000080u, 0u);
    okay &= Check(defaultParameter.EffectiveShaderRequirementFlags() == 0x80038000u,
                  "a native default parameter applied its override payload");
    defaultParameter.InheritEffectiveShaderRequirementOverride(0x80u, 0u);
    okay &= Check(defaultParameter.EffectiveShaderRequirementFlags() == 0x00038000u,
                  "a default parameter blocked a later non-default override");
    defaultParameter.SetShaderClassId(0u);
    okay &= Check(!defaultParameter.EffectiveShaderRequirementFlags(),
                  "incomplete class provenance retained a cached effective word");

    const std::array<std::array<std::uint32_t, 2>, 6> controls{{
            {{0x10000000u, 0x03f80000u}}, {{4u, 0x400u}}, {{8u, 0x2000u}},
            {{0x20u, 0x40000000u}}, {{0x40u, 0x200u}}, {{0x80u, 0x80000000u}}}};
    for (unsigned selected = 0u; selected < 64u; ++selected) {
        std::uint32_t control = 0u, mask = 0u;
        for (unsigned i = 0u; i < controls.size(); ++i) {
            if ((selected & (1u << i)) != 0u) {
                control |= controls[i][0];
                mask |= controls[i][1];
            }
        }
        for (unsigned bit = 0u; bit < 32u; ++bit) {
            MaterialRenderDefinition definition;
            definition.SetShaderClassId(TMNF_CLASS_CPlugShader);
            definition.SetShaderRequirementFlags(0x01234567u);
            definition.SetShaderFlags(0x80000u);
            const auto before = *definition.EffectiveShaderRequirementFlags();
            definition.InheritEffectiveShaderRequirementOverride(control, 1u << bit);
            okay &= Check(definition.EffectiveShaderRequirementFlags() ==
                                  ((before & ~mask) | ((1u << bit) & mask)),
                          "custom requirement mask changed an unselected bit");
        }
    }
    return okay;
}

bool TestShaderLoadAlphaRequirements(void) {
    MaterialRenderDefinition definition;
    definition.SetShaderClassId(TMNF_CLASS_CPlugShaderApply);
    definition.SetShaderRequirementFlags(0xb0039580u);
    definition.SetShaderFlags(0x0020fff1u);
    definition.InheritEffectiveShaderRequirementOverride(0x85u, 0x30039080u);
    definition.SetShaderApplyState(0x004000a4u, 0u, 0u);
    bool okay = Check(!definition.EffectiveShaderRequirementFlags(),
                      "alpha-dependent load accepted missing texture metadata");
    okay &= Check(!definition.EffectiveShaderRequirementFlagsForOpacity(true),
                  "runtime opacity format invented missing texture metadata");
    definition.SetShaderTextureApplyMetadata(1u, true);
    definition.SetShaderPassesComplete(true);
    MaterialRenderBitmapDefinition bitmap;
    bitmap.shaderTextureApplyIndex = 0u;
    bitmap.archivedFlags4c = 0x200000u;
    auto image = std::make_shared<MaterialRenderImageDefinition>();
    image->nativeBlendFromOpacityEligible = true;
    bitmap.image = image;
    definition.ReplaceBitmaps({bitmap});
    okay &= Check(definition.EffectiveShaderRequirementFlags() == 0x30039080u,
                  "Rally HighQ load/alpha/custom sequence has the wrong requirement");
    okay &= Check(definition.EffectiveShaderRequirementFlagsForOpacity(false) ==
                          0x30039080u &&
                          definition.EffectiveShaderRequirementFlagsForOpacity(true) ==
                                  0x30039080u,
                  "runtime format lost the authored alpha compare or custom override");

    MaterialRenderDefinition deferred;
    deferred.SetShaderClassId(TMNF_CLASS_CPlugShaderApply);
    deferred.SetShaderRequirementFlags(0xb003f980u);
    deferred.SetShaderFlags(0xfff3u);
    deferred.SetShaderApplyState(0x06400001u, 0u, 0u);
    deferred.SetShaderTextureApplyMetadata(1u, true);
    deferred.SetShaderPassesComplete(true);
    auto deferredBitmap = bitmap;
    deferredBitmap.archivedFlags4c = 0x01d40000u;
    deferredBitmap.image.reset();
    deferred.ReplaceBitmaps({deferredBitmap});
    okay &= Check(!deferred.EffectiveShaderRequirementFlags() &&
                          deferred.EffectiveShaderRequirementFlagsForOpacity(false) ==
                                  0xb003f800u &&
                          deferred.EffectiveShaderRequirementFlagsForOpacity(true) ==
                                  0xb003f980u,
                  "deferred Stadium opacity format did not select its native load result");
    deferred.InheritEffectiveShaderRequirementOverride(0x80u, 0u);
    okay &= Check(deferred.EffectiveShaderRequirementFlagsForOpacity(true) ==
                          0x3003f980u && !deferred.EffectiveShaderRequirementFlags(),
                  "deferred format mutated archive state or skipped final custom override");

    bitmap.archivedFlags4c = 5u;
    definition.ReplaceBitmaps({bitmap});
    okay &= Check(definition.EffectiveShaderRequirementFlags() == 0x30039180u,
                  "exact bump usage did not retain blend requirement");
    bitmap.archivedFlags4c = 0x200005u;
    definition.ReplaceBitmaps({bitmap});
    okay &= Check(definition.EffectiveShaderRequirementFlags() == 0x30039180u,
                  "bitmap usage did not use the native low-byte mask");

    definition.SetShaderApplyState(0x06000001u, 0u, 0u);
    definition.SetShaderTextureApplyMetadata(std::nullopt, false);
    okay &= Check(definition.EffectiveShaderRequirementFlags() == 0x30039000u,
                  "one/zero with no alpha test unnecessarily required a bitmap");
    definition.SetShaderApplyState(0x05000001u, 0u, 0u);
    okay &= Check(definition.EffectiveShaderRequirementFlags() == 0x30039080u,
                  "one/zero alpha test lost the output-alpha requirement");

    definition.SetShaderApplyState(0x100000a4u, 0u, 0u);
    okay &= Check(definition.EffectiveShaderRequirementFlags() == 0x30039180u,
                  "forced blending unnecessarily read the output-alpha bitmap");
    definition.SetShaderApplyState(0x000000a4u, 0u, 0u);
    okay &= Check(!definition.EffectiveShaderRequirementFlags(),
                  "unknown output-alpha selection was treated as an empty array");
    definition.SetShaderTextureApplyMetadata(0u, false);
    okay &= Check(definition.EffectiveShaderRequirementFlags() == 0x30039180u,
                  "known empty texture array was confused with missing metadata");

    definition.SetShaderTextureApplyMetadata(2u, true);
    bitmap.archivedFlags4c = 0x200000u;
    auto secondBitmap = bitmap;
    secondBitmap.shaderTextureApplyIndex = 1u;
    secondBitmap.archivedFlags4c = 0u;
    definition.ReplaceBitmaps({bitmap, secondBitmap});
    MaterialRenderShaderPassDefinition pass;
    pass.pixelProgram.outputAlphaTextureApplyIndex = 1u;
    definition.ReplaceShaderPasses({pass});
    okay &= Check(definition.EffectiveShaderRequirementFlags() == 0x30039180u,
                  "output-alpha selection ignored the compiled texture index");
    pass.pixelProgram.outputAlphaTextureApplyIndex = 0u;
    definition.ReplaceShaderPasses({pass});
    okay &= Check(definition.EffectiveShaderRequirementFlags() == 0x30039080u,
                  "replacing passes did not refresh the alpha requirement");
    pass.pixelProgram.outputAlphaTextureApplyIndex.reset();
    definition.ReplaceShaderPasses({pass});
    okay &= Check(!definition.EffectiveShaderRequirementFlags(),
                  "unknown compiled selection silently used texture zero");
    pass.pixelProgram.outputAlphaTextureApplyIndex = UINT32_MAX;
    definition.ReplaceShaderPasses({pass});
    okay &= Check(definition.EffectiveShaderRequirementFlags() == 0x30039080u,
                  "native invalid-index fallback failed to use texture zero");
    return okay;
}

bool TestShaderFlagParameterMasks(void) {
    // Native ApplyFidParameters writes +0x20 independently of requirement +0x1c.
    constexpr std::array<std::array<u32, 2u>, 5u> cases{{
            {{0u, 0x11223344u}}, {{2u, 0x11233344u}},
            {{0x10u, 0x11225aa4u}}, {{0x200u, 0x11263344u}},
            {{0x212u, 0x11275aa4u}}}};
    bool okay = true;
    for (const auto &test : cases) {
        for (bool parameterFirst : {false, true}) {
            MaterialRenderDefinition definition;
            if (!parameterFirst) definition.SetShaderFlags(0x11223344u);
            definition.InheritShaderStateSnapshot(0x12345678u, 0xa5a55aa5u);
            definition.InheritShaderFlagsParameter(
                    {test[0], 0u, 0u, 0x12345678u, 0xa5a55aa5u});
            if (parameterFirst) definition.SetShaderFlags(0x11223344u);
            okay &= Check(definition.ShaderFlags() == test[1] &&
                                  definition.ShaderRequirementFlags() == 0x12345678u &&
                                  definition.ShaderShadowReceiverGroupMask() ==
                                          ((test[1] >> 4u) & 0xfffu),
                          "shader flag override changed unselected bits or the legacy requirement snapshot");
        }
    }
    MaterialRenderDefinition fence;
    fence.SetShaderFlags(0x0074ff01u);
    fence.InheritShaderStateSnapshot(0xb0038000u, 0x0000ff01u);
    fence.InheritShaderFlagsParameter({0u, 0x7f00u, 0u, 0xb0038000u, 0x0000ff01u});
    okay &= Check(fence.ShaderFlags() == 0x0074ff01u,
                  "Stadium grass fence lost the native deferred-pass exclusion bit");

    MaterialRenderDefinition defaults;
    defaults.SetShaderFlags(0x11233344u);
    defaults.InheritShaderFlagsParameter({0x80000000u, 0u, 0u, 0u, 0u});
    okay &= Check(defaults.ShaderFlags() == 0x11233344u,
                  "default shader parameter changed archived flag bits");
    defaults.InheritShaderFlagsParameter({0u, 0u, 0u, 0u, 0u});
    defaults.InheritShaderFlagsParameter({0x212u, 0u, 0u, 0u, 0xffffffffu});
    okay &= Check(defaults.ShaderFlags() == 0x11223344u,
                  "parent shader flags overrode the first explicit parameter");
    defaults.InheritShaderDepthBiasExtra(true);
    okay &= Check(defaults.ShaderFlags() == 0x11233344u,
                  "explicit depth-bias state stopped overriding its bit");

    MaterialRenderDefinition undecoded;
    undecoded.InheritShaderStateSnapshot(1u, 0xabcdeff0u);
    okay &= Check(undecoded.ShaderFlags() == 0xabcdeff0u &&
                          !undecoded.ShaderShadowReceiverGroupMask(),
                  "legacy snapshot changed before a shader archive was decoded");
    undecoded.SetShaderFlags(0u);
    okay &= Check(undecoded.ShaderFlags() == 0u &&
                          undecoded.ShaderShadowReceiverGroupMask() == 0u,
                  "decoded zero flags were confused with unavailable archive data");
    return okay;
}

}  // namespace

int main(void) {
    const bool okay = TestDayFunctionBlob() &&
            TestNamedInputAndUnsupportedSignal() &&
            TestOrderedUnsupportedLayerOverrides() &&
            TestOrderedExternalChildRetention() &&
            TestShaderExternalFunctionBinding() &&
            TestUnresolvedExternalFunctionBinding() &&
            TestOutputAlphaTextureApplySelection() &&
            TestEffectiveShaderRequirementProvenance() &&
            TestShaderFlagParameterMasks() &&
            TestShaderLoadAlphaRequirements();
    if (okay) std::cout << "material shader UV function tests passed\n";
    return okay ? 0 : 1;
}
