#include "engine/game/material_render_definition.h"
#include "engine/rendering/native_shader_fill_value.h"
#include "engine/rendering/native_shader_alpha.h"
#include "engine/resources/plug_gpu_source.h"

#include <algorithm>
#include <cctype>
#include <limits>
#include <new>
#include <utility>

#include "format/archive/archive_class_ids.h"

namespace {

constexpr u32 CPlugFilePshClassId = 0x09045000u;
constexpr u32 CPlugFilePHlslClassId = 0x09077000u;

constexpr u32 ApplyShaderRequirementOverride(
        u32 flags, u32 controls, u32 replacement) {
    // CPlugShader::ApplyFidParameters, 00870237-00870302. The final XOR
    // uses the replacement again: control 0x80 replaces bit 31, not low 31.
    const u32 mask = ((controls & 0x10000000u) ? 0x03f80000u : 0u) |
            ((controls & 0x04u) ? 0x00000400u : 0u) |
            ((controls & 0x08u) ? 0x00002000u : 0u) |
            ((controls & 0x20u) ? 0x40000000u : 0u) |
            ((controls & 0x40u) ? 0x00000200u : 0u) |
            ((controls & 0x80u) ? 0x80000000u : 0u);
    return (flags & ~mask) | (replacement & mask);
}

constexpr u32 ComputeBaseAlphaRequirement(
        u32 flags, u32 shaderFlags, u32 source, u32 destination) {
    return NativeShaderAlpha::Base(flags, shaderFlags, source, destination);
}

std::optional<u32> ComputeApplyAlphaRequirement(
        u32 flags, u32 shaderFlags, u32 applyField,
        const std::optional<const MaterialRenderBitmapDefinition *> &bitmap) {
    if (NativeShaderAlpha::NeedsBitmapFlags(applyField) && !bitmap) return std::nullopt;
    const std::optional<u32> bitmapFlags = bitmap && *bitmap != nullptr
            ? std::optional<u32>((*bitmap)->archivedFlags4c) : std::nullopt;
    return NativeShaderAlpha::Apply(flags, shaderFlags, applyField, bitmapFlags);
}

std::string_view TrimShaderToken(std::string_view token) {
    while (!token.empty() &&
           std::isspace(static_cast<unsigned char>(token.front()))) {
        token.remove_prefix(1u);
    }
    while (!token.empty() &&
           std::isspace(static_cast<unsigned char>(token.back()))) {
        token.remove_suffix(1u);
    }
    return token;
}

std::optional<u32> PshOutputAlphaTextureApplyIndex(
        std::string_view source) {
    u32 result = 0u;
    while (!source.empty()) {
        const std::size_t lineEnd = source.find_first_of("\r\n");
        std::string_view line = source.substr(0u, lineEnd);
        source = lineEnd == std::string_view::npos
                ? std::string_view{}
                : source.substr(lineEnd + 1u);
        line = TrimShaderToken(line);
        if (!line.empty() && line.front() == '#') return std::nullopt;
        if (line.size() < 2u || line.substr(0u, 2u) != "//") continue;
        line = TrimShaderToken(line.substr(2u));
        if (!line.empty() && line.front() == '#') return std::nullopt;
        if (line.size() < 5u || line.substr(0u, 5u) != "Decl(") continue;
        const std::size_t close = line.find(')', 5u);
        if (close == std::string_view::npos ||
            !TrimShaderToken(line.substr(close + 1u)).empty()) {
            return std::nullopt;
        }
        std::string_view arguments = line.substr(5u, close - 5u);
        const std::size_t firstComma = arguments.find(',');
        const std::size_t secondComma = firstComma == std::string_view::npos
                ? std::string_view::npos
                : arguments.find(',', firstComma + 1u);
        if (firstComma == std::string_view::npos ||
            (secondComma != std::string_view::npos &&
             arguments.find(',', secondComma + 1u) != std::string_view::npos)) {
            return std::nullopt;
        }
        const std::string_view texture =
                TrimShaderToken(arguments.substr(0u, firstComma));
        if (texture.size() < 2u ||
            (texture.front() != 't' && texture.front() != 'T')) {
            return std::nullopt;
        }
        std::uint64_t index = 0u;
        bool hasDigit = false;
        for (char digit : texture.substr(1u)) {
            if (std::isspace(static_cast<unsigned char>(digit))) continue;
            if (!std::isdigit(static_cast<unsigned char>(digit))) {
                return std::nullopt;
            }
            hasDigit = true;
            if (index > (std::numeric_limits<u32>::max() -
                         static_cast<u32>(digit - '0')) / 10u) {
                return std::nullopt;
            }
            index = index * 10u + static_cast<u32>(digit - '0');
        }
        if (!hasDigit || index > 7u) return std::nullopt;
        const std::size_t samplerEnd = secondComma == std::string_view::npos
                ? arguments.size() : secondComma;
        if (TrimShaderToken(arguments.substr(
                    firstComma + 1u,
                    samplerEnd - firstComma - 1u)).empty()) {
            return std::nullopt;
        }
        if (secondComma != std::string_view::npos) {
            if (TrimShaderToken(arguments.substr(secondComma + 1u)) !=
                "Opacity") {
                return std::nullopt;
            }
            result = static_cast<u32>(index);
        }
    }
    return result;
}

}  // namespace

std::optional<u32> MaterialRenderOutputAlphaTextureApplyIndex(
        bool hasCompiledProgram, u32 classId, std::string_view source,
        bool sourceAvailable) {
    // GetTextureApplyOutputAlpha falls back to apply zero when the first pass
    // has no compiled pixel program.
    if (!hasCompiledProgram) return 0u;
    if (classId == CPlugFilePHlslClassId) return 0u;
    if (classId == CPlugFilePshClassId && sourceAvailable) {
        return PshOutputAlphaTextureApplyIndex(source);
    }
    return std::nullopt;
}

std::optional<u32> MaterialRenderResolveOutputAlphaTextureApplyIndex(
        std::optional<u32> compiledIndex,
        std::optional<u32> textureApplyCount) {
    if (!compiledIndex || !textureApplyCount || *textureApplyCount == 0u) {
        return std::nullopt;
    }
    if (*compiledIndex == std::numeric_limits<u32>::max() ||
        *compiledIndex >= *textureApplyCount) {
        return 0u;
    }
    return compiledIndex;
}

const MaterialRenderDefinition *MaterialRenderDefinition::NightVariant(void) const {
    return nightVariant_.get();
}

bool MaterialRenderDefinition::ShaderDisabled(void) const {
    return shaderDisabled_;
}

void MaterialRenderDefinition::SetNightVariant(MaterialRenderDefinition definition) {
    nightVariant_ = std::make_shared<const MaterialRenderDefinition>(
            std::move(definition));
}

void MaterialRenderDefinition::SetShaderDisabled(bool disabled) {
    shaderDisabled_ = disabled;
}

bool MaterialRenderDefinition::HasBitmapRenderWater(void) const {
    for (const MaterialRenderBitmapDefinition &bitmap : bitmaps_) {
        if (bitmap.renderClassId == TMNF_CLASS_CPlugBitmapRenderWater) {
            return true;
        }
    }
    return false;
}

const std::string &MaterialRenderDefinition::MaterialPlainPath(void) const {
    return materialPlainPath_;
}

const std::string &MaterialRenderDefinition::MaterialSelectedPath(void) const {
    return materialSelectedPath_;
}

const std::string &
MaterialRenderDefinition::MaterialModelPlainPath(void) const {
    return materialModelPlainPath_;
}

const std::string &
MaterialRenderDefinition::MaterialModelSelectedPath(void) const {
    return materialModelSelectedPath_;
}

const std::string &MaterialRenderDefinition::ShaderPlainPath(void) const {
    return shaderPlainPath_;
}

const std::string &MaterialRenderDefinition::ShaderSelectedPath(void) const {
    return shaderSelectedPath_;
}

const std::map<std::string, std::string> &
MaterialRenderDefinition::ShaderBitmapParameters(void) const {
    return shaderBitmapParameters_;
}

bool MaterialRenderDefinition::InheritShaderBitmapParameter(
        std::string samplerName, std::string bitmapPath) {
    try {
        // Material custom parameters precede inherited model parameters.
        shaderBitmapParameters_.try_emplace(
                std::move(samplerName), std::move(bitmapPath));
    } catch (const std::bad_alloc &) {
        return false;
    }
    return true;
}

const std::optional<std::array<u32, 5u>> &
MaterialRenderDefinition::ShaderFlagsParameter(void) const {
    return shaderFlagsParameter_;
}

void MaterialRenderDefinition::InheritShaderFlagsParameter(
        std::array<u32, 5u> parameter) {
    if (shaderFlagsParameter_ || (parameter[0] & 0x80000000u) != 0u) {
        return;
    }
    // SParamShaderFlags::Compare retains both configuration words and both
    // requirement words, but ignores selections outside the visible mask.
    const u32 mask = parameter[2] & 0xffffu;
    parameter[2] = mask | (parameter[2] & (mask << 16u));
    shaderFlagsParameter_ = parameter;
}

const std::vector<MaterialRenderBitmapDefinition> &
MaterialRenderDefinition::Bitmaps(void) const {
    return bitmaps_;
}

const std::vector<MaterialRenderShaderPassDefinition> &
MaterialRenderDefinition::ShaderPasses(void) const {
    return shaderPasses_;
}

const std::vector<MaterialRenderShaderUvFunctionDefinition> &
MaterialRenderDefinition::ShaderUvFunctions(void) const {
    return shaderUvFunctions_;
}

u32 MaterialRenderDefinition::ShaderClassId(void) const {
    return shaderClassId_;
}

u32 MaterialRenderDefinition::ShaderRequirementFlags(void) const {
    return shaderStateSnapshot_
            ? (*shaderStateSnapshot_)[0]
            : shaderRequirementFlags_;
}

const std::optional<u32> &
MaterialRenderDefinition::EffectiveShaderRequirementFlags(void) const {
    return effectiveShaderRequirementFlags_;
}

std::optional<u32> MaterialRenderDefinition::ShaderShadowReceiverGroupMask(void) const {
    // Only the loaded shader and its selected parameter fields establish
    // +0x20. A material's saved state is not a complete shader override.
    if (!shaderFlagsDecoded_) return std::nullopt;
    return (ShaderFlags() >> 4u) & 0xfffu;
}

u32 MaterialRenderDefinition::ShaderFlags(void) const {
    u32 flags = shaderStateSnapshot_
            ? (*shaderStateSnapshot_)[1]
            : shaderFlags_;
    if (shaderFlagsDecoded_) {
        flags = shaderFlags_;
        if (shaderFlagsParameter_) {
            // ApplyFidParameters changes only these selected fields of +0x20.
            // The material's saved requirement word is not a whole-word override.
            const u32 controls = (*shaderFlagsParameter_)[0];
            const u32 replacement = (*shaderFlagsParameter_)[4];
            const u32 mask = ((controls & 0x10u) ? 0x0000fff0u : 0u) |
                    ((controls & 0x200u) ? 0x00040000u : 0u);
            flags = (flags & ~mask) | (replacement & mask);
            flags = (flags & ~0x10000u) | ((controls << 15u) & 0x10000u);
        }
    }
    if (shaderDepthBiasExtra_) {
        flags = (flags & ~0x10000u) |
                (*shaderDepthBiasExtra_ ? 0x10000u : 0u);
    }
    if (shaderFillValueParameter_) {
        flags = ApplyNativeShaderFillValueParameter(0u, flags, *shaderFillValueParameter_)[1];
    }
    return flags;
}

const std::optional<u32> &
MaterialRenderDefinition::ShaderFillValueParameter(void) const {
    return shaderFillValueParameter_;
}

void MaterialRenderDefinition::SetShaderFillValueParameter(u32 value) {
    shaderFillValueParameter_ = value;
    UpdateEffectiveShaderRequirementFlags();
}

bool MaterialRenderDefinition::ShaderTransTreeMipEnabled(void) const {
    return shaderTransTreeMip_.value_or(false);
}

u32 MaterialRenderDefinition::ShaderVisibleId(void) const {
    if (shaderVisibleFilter_) {
        const u32 mask = (*shaderVisibleFilter_)[0];
        return (shaderVisibleId_ & ~mask) | ((*shaderVisibleFilter_)[1] & mask);
    }
    return shaderVisibleId_;
}

std::optional<u32> MaterialRenderDefinition::EffectiveShaderVisibleId(void) const {
    if (shaderClassId_ != TMNF_CLASS_CPlugShaderApply ||
        !shaderTextureApplyCount_ || !shaderTextureApplySlotsComplete_ ||
        shaderTextureApplies_.size() != *shaderTextureApplyCount_ ||
        !shaderPassesComplete_) return std::nullopt;
    const auto hasProgram = [](const MaterialRenderShaderProgramDefinition &program) {
        return program.usesFileReference || program.classId != 0u || !program.source.empty();
    };
    // OnNodLoaded (008696e0) can rename/remove applies using compiled sampler
    // reflection. Source declarations cannot establish the surviving names.
    if (!shaderTextureApplies_.empty() &&
        std::any_of(shaderPasses_.begin(), shaderPasses_.end(), [&](const auto &pass) {
            return hasProgram(pass.vertexProgram) && hasProgram(pass.pixelProgram);
        })) return std::nullopt;
    // Base OnNodLoaded (0086d8b0) derives bit 0 from bit 2. Apply rebuilds
    // bit 12 from the retained IDs, specifically PreLightGen and PreLightGenTx.
    u32 visible = (shaderVisibleId_ & ~0x1001u) | ((~(shaderVisibleId_ >> 2u)) & 1u);
    for (const auto &apply : shaderTextureApplies_) {
        if (apply.samplerName == "PreLightGen" || apply.samplerName == "PreLightGenTx")
            visible |= 0x1000u;
    }
    if (shaderVisibleFilter_) {
        const u32 mask = (*shaderVisibleFilter_)[0];
        visible = (visible & ~mask) | ((*shaderVisibleFilter_)[1] & mask);
    }
    return visible;
}

u32 MaterialRenderDefinition::ShaderRenderDeviceWord(void) const {
    return shaderRenderDeviceWord_;
}

const std::optional<std::vector<u32>> &
MaterialRenderDefinition::ArchivedDeviceWords(void) const {
    return archivedDeviceWords_;
}

u32 MaterialRenderDefinition::ShaderApplyField(void) const {
    return shaderApplyField_;
}

u32 MaterialRenderDefinition::ShaderApplyField2(void) const {
    return shaderApplyField2_;
}

u32 MaterialRenderDefinition::ShaderTextureOperationConstant(void) const {
    return shaderTextureOperationConstant_;
}

const std::optional<u32> &
MaterialRenderDefinition::ShaderTextureApplyCount(void) const {
    return shaderTextureApplyCount_;
}

bool MaterialRenderDefinition::ShaderTextureApplySlotsComplete(void) const {
    return shaderTextureApplySlotsComplete_;
}

const std::vector<MaterialRenderTextureApplyDefinition> &
MaterialRenderDefinition::ShaderTextureApplies(void) const {
    return shaderTextureApplies_;
}

bool MaterialRenderDefinition::ShaderPassesComplete(void) const {
    return shaderPassesComplete_;
}

const std::optional<MaterialRenderGenericMaterialDefinition> &
MaterialRenderDefinition::GenericMaterial(void) const {
    return genericMaterial_;
}

void MaterialRenderDefinition::SetMaterialPaths(
        std::string plainPath,
        std::string selectedPath) {
    materialPlainPath_ = std::move(plainPath);
    materialSelectedPath_ = std::move(selectedPath);
}

void MaterialRenderDefinition::SetMaterialModelPaths(
        std::string plainPath,
        std::string selectedPath) {
    materialModelPlainPath_ = std::move(plainPath);
    materialModelSelectedPath_ = std::move(selectedPath);
}

void MaterialRenderDefinition::SetShaderPaths(
        std::string plainPath,
        std::string selectedPath) {
    shaderPlainPath_ = std::move(plainPath);
    shaderSelectedPath_ = std::move(selectedPath);
}

std::optional<const MaterialRenderBitmapDefinition *>
MaterialRenderDefinition::OutputAlphaBitmap(void) const {
    // Disengaged means unknown; an engaged null pointer means no bitmap.
    if (!shaderTextureApplyCount_) return std::nullopt;
    if (*shaderTextureApplyCount_ == 0u) return nullptr;
    if (!shaderTextureApplySlotsComplete_ || !shaderPassesComplete_) {
        return std::nullopt;
    }
    u32 index = 0u;
    if (!shaderPasses_.empty()) {
        const auto selected =
                shaderPasses_.front().pixelProgram.outputAlphaTextureApplyIndex;
        if (!selected) return std::nullopt;
        if (*selected < *shaderTextureApplyCount_) index = *selected;
    }
    for (const auto &bitmap : bitmaps_) {
        if (bitmap.shaderTextureApplyIndex == index) return &bitmap;
    }
    return nullptr;
}

void MaterialRenderDefinition::UpdateEffectiveShaderRequirementFlags(void) {
    effectiveShaderRequirementFlags_ =
            ComputeEffectiveShaderRequirementFlags(std::nullopt);
}

std::optional<u32>
MaterialRenderDefinition::EffectiveShaderRequirementFlagsForOpacity(
        bool formatEligible) const {
    return ComputeEffectiveShaderRequirementFlags(formatEligible);
}

std::optional<u32>
MaterialRenderDefinition::ComputeEffectiveShaderRequirementFlags(
        std::optional<bool> formatEligible) const {
    if (!shaderRequirementFlagsDecoded_) return std::nullopt;
    const bool isApply = shaderClassId_ == TMNF_CLASS_CPlugShaderApply;
    if (!isApply && shaderClassId_ != TMNF_CLASS_CPlugShader &&
        shaderClassId_ != TMNF_CLASS_CPlugShaderGeneric) {
        return std::nullopt;
    }
    const auto bitmap = OutputAlphaBitmap();
    u32 apply = shaderApplyField_;
    std::optional<u32> flags = shaderRequirementFlags_ & ~0x40000000u;
    const auto computeAlpha = [&]() {
        flags = isApply
                ? ComputeApplyAlphaRequirement(*flags, shaderFlags_, apply, bitmap)
                : std::optional<u32>(ComputeBaseAlphaRequirement(
                          *flags, shaderFlags_, 1u, 0u));
        return flags.has_value();
    };
    if (!computeAlpha()) return std::nullopt;
    // OnNodLoaded sets bit 15, then SetDirty(this,1,1) sets bits 16 and 17.
    *flags |= 0x38000u;
    if (isApply && (apply & 0x400000u) != 0u) {
        if (!bitmap) return std::nullopt;
        std::optional<bool> eligible = false;
        if (*bitmap != nullptr) {
            eligible = formatEligible;
            if (!eligible && (*bitmap)->image) {
                eligible = (*bitmap)->image->nativeBlendFromOpacityEligible;
            }
        }
        if (!eligible) return std::nullopt;
        // BlendFromOpacityMapUpdate calls SetBlendOpPC2 and SetBlending
        // separately. Each changed field recomputes requirements in order.
        if ((apply & 0x1c00u) != 0u) {
            apply &= ~0x1c00u;
            if (!computeAlpha()) return std::nullopt;
        }
        const u32 factors = *eligible ? 0xa4u : 1u;
        if ((apply & 0x3ffu) != factors) {
            apply = (apply & ~0x3ffu) | factors;
            if (!computeAlpha()) return std::nullopt;
        }
    }
    if (shaderRequirementOverride_) {
        *flags = ApplyShaderRequirementOverride(
                *flags, (*shaderRequirementOverride_)[0],
                (*shaderRequirementOverride_)[1]);
    }
    if (shaderFillValueParameter_) {
        // SParamShaderFlags does not select +0x20's FillValue bit.
        *flags = ApplyNativeShaderFillValueParameter(
                *flags, shaderFlags_, *shaderFillValueParameter_)[0];
    }
    return flags;
}

void MaterialRenderDefinition::SetShaderClassId(u32 classId) {
    shaderClassId_ = classId;
    UpdateEffectiveShaderRequirementFlags();
}

void MaterialRenderDefinition::SetShaderRequirementFlags(u32 flags) {
    shaderRequirementFlags_ = flags;
    shaderRequirementFlagsDecoded_ = true;
    UpdateEffectiveShaderRequirementFlags();
}

void MaterialRenderDefinition::SetShaderFlags(u32 flags) {
    shaderFlags_ = flags;
    shaderFlagsDecoded_ = true;
    UpdateEffectiveShaderRequirementFlags();
}

void MaterialRenderDefinition::SetShaderVisibleId(u32 visibleId) {
    shaderVisibleId_ = visibleId;
}

void MaterialRenderDefinition::InheritShaderStateSnapshot(
        u32 requirementFlags, u32 shaderFlags) {
    // Keep the legacy public snapshot carried alongside the override mask;
    // it is not the effective native requirement word. The first derived
    // custom material owns it; zeroed legacy fixtures carry no usable snapshot.
    if (!shaderStateSnapshot_ && requirementFlags != 0u) {
        shaderStateSnapshot_ = {{requirementFlags, shaderFlags}};
    }
}

void MaterialRenderDefinition::InheritEffectiveShaderRequirementOverride(
        u32 controlFlags, u32 requirementFlags) {
    if (shaderRequirementOverride_ || (controlFlags & 0x80000000u) != 0u) return;
    shaderRequirementOverride_ = {{controlFlags, requirementFlags}};
    UpdateEffectiveShaderRequirementFlags();
}

void MaterialRenderDefinition::InheritShaderVisibleFilter(
        std::uint16_t mask, std::uint16_t value) {
    // Material graphs are decoded from the most-derived custom toward their
    // parents. The first non-default SParamShaderFlags wins the parameter.
    if (!shaderVisibleFilter_) shaderVisibleFilter_ = {{mask, value}};
}

void MaterialRenderDefinition::InheritShaderDepthBiasExtra(bool enabled) {
    // Like visibility, this is owned by the first non-default custom shader
    // parameter, including an explicit false that overrides a parent's true.
    if (!shaderDepthBiasExtra_) shaderDepthBiasExtra_ = enabled;
}

void MaterialRenderDefinition::InheritShaderTransTreeMip(bool enabled) {
    if (!shaderTransTreeMip_) shaderTransTreeMip_ = enabled;
}

void MaterialRenderDefinition::SetShaderRenderDeviceWord(u32 deviceWord) {
    shaderRenderDeviceWord_ = deviceWord;
}

void MaterialRenderDefinition::SetArchivedDeviceWords(
        std::vector<u32> deviceWords) {
    archivedDeviceWords_ = std::move(deviceWords);
}

void MaterialRenderDefinition::SetShaderApplyState(
        u32 field, u32 field2, u32 textureOperationConstant) {
    shaderApplyField_ = field;
    shaderApplyField2_ = field2;
    shaderTextureOperationConstant_ = textureOperationConstant;
    UpdateEffectiveShaderRequirementFlags();
}

void MaterialRenderDefinition::SetShaderTextureApplyMetadata(
        std::optional<u32> count, bool slotsComplete) {
    shaderTextureApplyCount_ = count;
    shaderTextureApplySlotsComplete_ = slotsComplete;
    UpdateEffectiveShaderRequirementFlags();
}

void MaterialRenderDefinition::SetShaderPassesComplete(bool complete) {
    shaderPassesComplete_ = complete;
    UpdateEffectiveShaderRequirementFlags();
}

void MaterialRenderDefinition::ReplaceShaderTextureApplies(
        std::vector<MaterialRenderTextureApplyDefinition> applies) {
    shaderTextureApplies_ = std::move(applies);
}

void MaterialRenderDefinition::SetGenericMaterial(
        MaterialRenderGenericMaterialDefinition material) {
    genericMaterial_ = std::move(material);
}

bool MaterialRenderDefinition::AppendBitmap(
        MaterialRenderBitmapDefinition bitmap) {
    try {
        bitmaps_.push_back(std::move(bitmap));
        UpdateEffectiveShaderRequirementFlags();
        return true;
    } catch (const std::bad_alloc &) {
        return false;
    }
}

void MaterialRenderDefinition::ReplaceBitmaps(
        std::vector<MaterialRenderBitmapDefinition> bitmaps) {
    bitmaps_ = std::move(bitmaps);
    UpdateEffectiveShaderRequirementFlags();
}

void MaterialRenderDefinition::ReplaceShaderPasses(
        std::vector<MaterialRenderShaderPassDefinition> passes) {
    // LoadGpuFromFiles (008c9680) applies the shared custom collection only
    // to file-backed stages. ApplyFidParamGpuFxs (008c8980) copies float4
    // registers, not the parameter's archived component count.
    for (auto &pass : passes) {
        for (auto *program : {&pass.vertexProgram, &pass.pixelProgram}) {
            if (!program->usesFileReference || program->plainPath.empty()) continue;
            // GPU::ApplyFidParameters (00894e00) enables only declared
            // samplers. False/missing parameters do not clear enabled bits.
            for (const auto &sampler : MaterialRenderShaderSamplerDeclarations(
                         program->classId, program->source)) {
                // Names cross the flat archive API as strings, but native
                // matching is by CMwId (notably empty == "Unassigned").
                const CMwId samplerId = CMwId::CreateFromLocalName(sampler.c_str());
                const auto sameSampler = [&](const std::string &name) {
                    return CMwId::CreateFromLocalName(name.c_str()) == samplerId;
                };
                // LoadFileGpuWithParams (008c8790) publishes pass IDs in
                // category 7 with value 1, independently of material skips.
                const bool passSkip = std::any_of(
                        pass.parameterIds.begin(), pass.parameterIds.end(),
                        sameSampler);
                const bool materialSkip = std::any_of(
                        shaderSamplerSkipParameters_.begin(), shaderSamplerSkipParameters_.end(),
                        [&](const auto &parameter) { return parameter.second && sameSampler(parameter.first); });
                if ((passSkip || materialSkip) &&
                    std::none_of(program->skippedSamplers.begin(), program->skippedSamplers.end(), sameSampler)) {
                    program->skippedSamplers.push_back(sampler);
                }
            }
            for (const auto &parameter : shaderGpuFxParameters_) {
                const auto load = std::find_if(program->loads.begin(), program->loads.end(),
                        [&](const auto &candidate) { return candidate.name == parameter.name; });
                if (load == program->loads.end()) continue;
                const auto &words = load->descriptorWords;
                const std::size_t offset = words[3] & 0x1fffu;
                const std::size_t count = std::min<std::size_t>(
                        (words[1] & 7u) * (words[2] & 0x3ffu), parameter.values.size());
                if (offset > program->values.size() ||
                        count > program->values.size() - offset) continue;
                std::copy_n(parameter.values.begin(), count, program->values.begin() + offset);
            }
        }
    }
    shaderPasses_ = std::move(passes);
    UpdateEffectiveShaderRequirementFlags();
}

void MaterialRenderDefinition::SetShaderGpuFxParameters(
        std::vector<MaterialRenderGpuFxParameterDefinition> parameters) {
    shaderGpuFxParameters_.clear();
    for (auto &parameter : parameters) {
        // SGpuFx::Compare (00871460) keys by name AND scalar count.
        // AddParam (00429600) replaces that entry without moving it.
        const auto existing = std::find_if(shaderGpuFxParameters_.begin(), shaderGpuFxParameters_.end(),
                [&](const auto &candidate) {
                    return candidate.name == parameter.name &&
                            candidate.componentCount * candidate.values.size() ==
                            parameter.componentCount * parameter.values.size();
                });
        if (existing == shaderGpuFxParameters_.end()) {
            shaderGpuFxParameters_.push_back(std::move(parameter));
        } else {
            *existing = std::move(parameter);
        }
    }
}

void MaterialRenderDefinition::SetShaderSamplerSkipParameters(
        std::map<std::string, bool> parameters) {
    shaderSamplerSkipParameters_ = std::move(parameters);
}

std::vector<std::string> MaterialRenderShaderSamplerDeclarations(
        u32 classId, std::string_view source) {
    PlugGpuSourceState discovered;
    if (!discovered.Update(classId, source)) return {};
    std::vector<std::string> samplers;
    samplers.reserve(discovered.skipSamplers.size());
    for (const auto &sampler : discovered.skipSamplers)
        samplers.emplace_back(sampler.name.IsInvalid() ? "" : sampler.name.GetString());
    return samplers;
}

void MaterialRenderDefinition::ReplaceShaderUvFunctions(
        std::vector<MaterialRenderShaderUvFunctionDefinition> functions) {
    shaderUvFunctions_ = std::move(functions);
}
