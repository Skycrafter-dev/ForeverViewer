#include "engine/rendering/plug_shader.h"
#include "engine/rendering/world_shader_sampler_cache.h"

#include <cmath>
#include <cstring>
#include <stdexcept>

#include "engine/core/native_float.h"
#include "engine/rendering/plug_bitmap.h"
#include "engine/rendering/plug_material_custom_parameters.h"
#include "engine/resources/system_fid_file.h"
#include "format/archive/system_archive_nod.h"

namespace {
bool NearlyEqualEmissive(const GmVec3 &current, const GmVec3 &target) {
    // GmVec3::IsNearlyEqual (008e7ce0), with the game's x87 PC24 arithmetic.
    const float actual[]{current.x, current.y, current.z}, wanted[]{target.x, target.y, target.z};
    for (u32 i = 0; i < 3; ++i) {
        const double tolerance = NativeFloat::Multiply(std::fabs(wanted[i]), 0.00001f);
        const double lower = NativeFloat::Add(wanted[i], -tolerance);
        const double upper = NativeFloat::Add(wanted[i], tolerance);
        // All six native comparisons reject unordered operands.
        if (!(lower <= actual[i] && actual[i] <= upper)) return false;
    }
    return true;
}
float StoreEmissive(float value) {
    // The native FLD/FSTP copy quiets signaling NaNs without changing payloads.
    u32 word; std::memcpy(&word, &value, sizeof(word));
    if ((word & 0x7f800000u) == 0x7f800000u && (word & 0x007fffffu) != 0u) word |= 0x00400000u;
    std::memcpy(&value, &word, sizeof(value)); return value;
}
const CPlugBitmapApply *OpacityLayer(CPlugShader &shader) {
    auto *apply = dynamic_cast<CPlugShaderApply *>(&shader);
    return apply ? apply->GetTextureApplyOutputAlpha() : nullptr;
}
bool IsTwoDimensionalOpacity(const CPlugBitmapApply *layer) {
    const auto *bitmap = layer ? layer->Bitmap() : nullptr;
    const auto *image = bitmap ? bitmap->Image() : nullptr;
    return image && layer->TextureCoordinateSet() == 0u && (image->NativeLayout().flags & 0x1cu) == 0x10u;
}
}

u32 CPlugShaderGeneric::MaterialFlags(void) const { return archivedMaterialFlags_; }

void CPlugShaderGeneric::SetEmissive(int enabled, const GmVec3 &color, int fromVertexColor) {
    // 00858240: a color-only update preserves the current shader-dirty bit.
    const u32 flags = (enabled != 0 ? 0x20u : 0u) | (fromVertexColor != 0 ? 0x40u : 0u);
    if ((archivedMaterialFlags_ & 0x60u) != flags) {
        archivedMaterialFlags_ = (archivedMaterialFlags_ & ~0x60u) | flags;
        SetDirty(1, 1);
    }
    if ((archivedMaterialFlags_ & 0x60u) == 0x20u && !NearlyEqualEmissive(material_.emissiveColor, color)) {
        material_.emissiveColor = {StoreEmissive(color.x), StoreEmissive(color.y), StoreEmissive(color.z)};
        SetDirty(IsDirty(), 1);
    }
}

void CPlugShader::ShaderCustomCreate(u32 renderPath, CSystemFid *renderPathShader) {
    // 0086f220 leaves the two authored slots alone, including their mask bits.
    if (renderPath < 2u) return;
    if (renderPath >= 6u) throw std::invalid_argument("Invalid native custom shader path");
    if (!customShaders_) customShaders_ = std::make_unique<SShaderCustom>();
    customShaders_->creationMask &= ~(1u << renderPath);
    auto *&slot = customShaders_->shaders[renderPath];
    const AssetAudience audience({AssetType::PlugShader, AssetType::PlugShaderPass,
                                 AssetType::PlugFileVHlsl, AssetType::PlugFileGPUP});
    const auto load = [&](CSystemFid *source, const CSystemFidParameters &parameters) {
        {
            CSystemFidParameters::Scope scope(parameters, 1);
            CMwNod *raw = nullptr;
            CSystemArchiveNod::LoadFromFid(raw, source, CSystemArchiveNod::Archive_Default);
            auto *loaded = dynamic_cast<CPlugShader *>(raw);
            if (raw != nullptr && loaded == nullptr) { CMwNodRef<CMwNod> rejected(raw); }
            // The typed native load (0060b460) publishes even a null result.
            if (loaded != slot) {
                if (loaded) loaded->MwAddRef();
                if (slot) slot->MwRelease();
                slot = loaded;
            }
        }
        if (slot == this) { slot->MwRelease(); slot = nullptr; }
    };
    const auto prelight = renderPathShader && renderPath == 4u
            ? FindLayerIndexByName(CMwId::CreateFromLocalName("PreLightGen")) : UINT32_MAX;
    if (renderPathShader && renderPath == 4u && prelight != UINT32_MAX) {
        const auto *layer = GetBitmapAdrToRenderFromId(prelight);
        auto *bitmap = layer ? layer->Bitmap() : nullptr;
        const u32 usage = 2u * (static_cast<u32>(layer->TextureCoordinateSet()) & 15u) + 1u;
        CSystemFidParameters parameters(CSystemFidParameters::None);
        CSystemFidParameters::SParam_Id input(CMwId::CreateFromLocalName("TweakVInputUsage"), usage, audience, 0);
        CPlugMaterialCustom::SBitmap texture(CMwId::CreateFromLocalName("PreLightGen"),
                bitmap ? dynamic_cast<CSystemFidFile *>(bitmap->fid) : nullptr);
        parameters.AddParam(input); parameters.AddParam(texture);
        load(renderPathShader, parameters);
    } else if (fid) {
        constexpr const char *names[]{"Opacity", "SpecIntens", "LightFromMap", "PlaneDToAlpha"};
        const auto id = CMwId::CreateFromLocalName(names[renderPath - 2u]);
        if (ParamId_CanParameterize(id)) {
            CSystemFidParameters parameters(fid->Parameters());
            CSystemFidParameters::SParam_Id parameter(id, 1u, audience, 0);
            parameters.AddParam(parameter); load(fid, parameters);
        }
    }
}

bool CPlugShader::PrepareWorldShader(const SWorldRenderContext &context, bool shadowCaster,
                                    CPlugShader *&selected, std::string *error) {
    // RenderVisual_PrepareVisualShader (009a0040), before skinned-provider reload.
    if (error) error->clear();
    selected = context.overrides[0];
    if (selected == nullptr) { selected = this; return true; }
    if (context.callback) {
        selected = context.callback(this, context.callbackArgument);
        return selected != nullptr;
    }
    if (context.shadowCastersOnly && (!shadowCaster || (archiveFlags_ & 0x40000u) != 0u)) return false;
    if (context.renderPath != -1) {
        if (context.renderPath < 0 || context.renderPath >= 6) {
            if (error) *error = "Invalid native custom shader path";
            return false;
        }
        const auto path = static_cast<u32>(context.renderPath);
        if (path >= 2u && (!customShaders_ || (customShaders_->creationMask & (1u << path)) != 0u))
            ShaderCustomCreate(path, context.renderPathShader);
        selected = CustomShader(path);
        if (selected == nullptr) {
            if (context.requireCustom) return false;
            selected = this;
        }
        return true;
    }
    if (context.vertexProgramOverride) {
        const auto *pass = GetPassToRender(0);
        if (pass && pass->FileGpu(0)) selected = context.vertexProgramOverride;
        return true;
    }
    const u32 flags = requirement_.renderStateWords_[0];
    bool opacity = (flags & 0x80u) != 0u && (flags & 0x100u) == 0u;
    if ((flags & 0x80u) != 0u && !opacity) {
        const auto *layer = OpacityLayer(*this);
        opacity = IsTwoDimensionalOpacity(layer) && (layer->Bitmap()->NativeFlags()[1] & 4u) == 0u;
    }
    const u32 index = (opacity ? 1u : 0u) | ((flags >> 9u) & 2u);
    auto *override = context.overrides[index];
    if (override == nullptr) return false;
    const auto *emissive = dynamic_cast<const CPlugShaderGeneric *>(selected);
    const GmVec3 *color = nullptr;
    if (index != 0u && context.inheritEmissive && emissive && (emissive->MaterialFlags() & 0x60u) == 0x20u)
        color = &emissive->Material().emissiveColor;
    if (opacity && context.alphaSamplerIndex != UINT32_MAX) {
        if ((flags & 0x80u) == 0u || !IsTwoDimensionalOpacity(OpacityLayer(*this))) return false;
        if (context.samplerCache) {
            auto *replacement = dynamic_cast<CPlugShaderApply *>(override);
            auto *source = dynamic_cast<CPlugShaderApply *>(this);
            selected = replacement && source ? context.samplerCache->Get(*replacement, context.alphaSamplerIndex, *source, 0u) : nullptr;
            if (selected == nullptr) {
                if (error) *error = "Native opacity sampler serialization failed";
                return false;
            }
        } else if (!context.tweakSampler) {
            if (error) *error = "Native opacity sampler specialization is unavailable";
            return false;
        } else selected = context.tweakSampler(override, context.alphaSamplerIndex, this, 0u);
    } else selected = override;
    if (color) {
        auto *generic = dynamic_cast<CPlugShaderGeneric *>(selected);
        if (!generic) {
            if (error) *error = "Native emissive override requires a generic shader";
            return false;
        }
        generic->SetEmissive(1, *color, 0);
    }
    if (selected == nullptr) selected = this;
    return true;
}
