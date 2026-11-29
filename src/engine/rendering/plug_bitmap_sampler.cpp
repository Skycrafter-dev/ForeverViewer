#include "engine/rendering/plug_shader.h"

#include "engine/rendering/native_bitmap_uv.h"
#include "engine/rendering/plug_bitmap.h"
#include "engine/rendering/plug_material_custom_parameters.h"
#include "engine/resources/system_fid_file.h"
#include "format/archive/system_archive_nod.h"

#include <cstring>
#include <stdexcept>

namespace {
float NativeFloatStore(float value) {
    // FLD/FSTP quiets a signaling NaN while retaining its sign and payload.
    u32 bits;
    std::memcpy(&bits, &value, sizeof bits);
    if ((bits & 0x7f800000u) == 0x7f800000u && (bits & 0x007fffffu) != 0u)
        bits |= 0x00400000u;
    std::memcpy(&value, &bits, sizeof value);
    return value;
}
}

CPlugBitmapSampler::CPlugBitmapSampler(void) = default;
CPlugBitmapSampler::~CPlugBitmapSampler(void) = default;
CPlugShader *CPlugBitmapSampler::Shader(void) const { return shader_; }
CPlugBitmap *CPlugBitmapSampler::Bitmap(void) const { return bitmap_.Get(); }
const CMwId &CPlugBitmapSampler::SamplerName(void) const { return samplerName_; }
void CPlugBitmapSampler::SetSamplerName(const CMwId &name) { samplerName_ = name; }
u32 CPlugBitmapSampler::SamplerFlags(void) const { return samplerFlags_; }
GxBGRAColor CPlugBitmapSampler::BorderColor(void) const { return borderColor_; }
float CPlugBitmapSampler::MipMapLodBias(void) const { return mipMapLodBias_; }

void CPlugBitmapSampler::DirtyShader(void) {
    if (shader_ != nullptr) shader_->SetDirty(1, 1);
}

void CPlugBitmapSampler::SetBitmap(CPlugBitmap *bitmap) {
    if (bitmap == Bitmap()) return;
    DirtyShader();
    bitmap_.MwSetNod(bitmap);
    OnBitmapDirty();
}

void CPlugBitmapSampler::SetDefaultProperties(void) {
    DirtyShader();
    mipMapLodBias_ = 0.0f;
    samplerFlags_ = 0x605u;
    borderColor_ = GxBGRAColor{};
}

void CPlugBitmapSampler::CopyFromBitmapSampler(const CPlugBitmapSampler &other) {
    // Copy does not replace the name/owner or invoke OnBitmapDirty (0085c3e0).
    bitmap_ = other.bitmap_;
    samplerFlags_ = other.samplerFlags_;
    mipMapLodBias_ = NativeFloatStore(other.mipMapLodBias_);
    borderColor_ = other.borderColor_;
}

void CPlugBitmapSampler::SetFiltering(u32 filtering) {
    if (((samplerFlags_ >> 1u) & 3u) == filtering) return;
    DirtyShader();
    samplerFlags_ = (samplerFlags_ & ~6u) | ((filtering << 1u) & 6u);
}

void CPlugBitmapSampler::SetMipMapLodBias(float bias) {
    if ((samplerFlags_ & 0x80u) == 0u && bias == mipMapLodBias_) return;
    mipMapLodBias_ = NativeFloatStore(bias);
    samplerFlags_ &= ~0x80u;
    DirtyShader();
}

void CPlugBitmapSampler::SetTreeMipLodBiasStartZ(float start) {
    if ((samplerFlags_ & 0x80u) != 0u && start == mipMapLodBias_) return;
    if (start < 0.0000099999997f) start = 0.0f;
    if (start > 0.9999899864196777f) start = 0.99900001f;
    mipMapLodBias_ = NativeFloatStore(start);
    samplerFlags_ |= 0x80u;
    DirtyShader();
}

void CPlugBitmapSampler::SetMaxMipLevel(u32 level) {
    if (((samplerFlags_ >> 13u) & 15u) == level) return;
    samplerFlags_ = (samplerFlags_ & ~0x1e000u) | ((level << 13u) & 0x1e000u);
    DirtyShader();
}

void CPlugBitmapSampler::SetTexAddress(u32 u, u32 v, u32 w) {
    DirtyShader();
    samplerFlags_ = (samplerFlags_ & ~0x1878u) |
            ((u & 3u) << 3u) | ((v & 3u) << 5u) | ((w & 3u) << 11u);
    CheckNonPow2Requirements();
}

void CPlugBitmapSampler::SetTexAddressU(u32 u) {
    SetTexAddress(u, (samplerFlags_ >> 5u) & 3u, (samplerFlags_ >> 11u) & 3u);
}
void CPlugBitmapSampler::SetTexAddressV(u32 v) {
    SetTexAddress((samplerFlags_ >> 3u) & 3u, v, (samplerFlags_ >> 11u) & 3u);
}
void CPlugBitmapSampler::SetTexAddressW(u32 w) {
    SetTexAddress((samplerFlags_ >> 3u) & 3u, (samplerFlags_ >> 5u) & 3u, w);
}

void CPlugBitmapSampler::SetBorderColorSM3(GxBGRAColor color) {
    if (borderColor_.value == color.value) return;
    borderColor_ = color;
    DirtyShader();
}

bool CPlugBitmapSampler::IsBorderColorUsed(void) const {
    return (samplerFlags_ & 0x18u) == 0x18u || (samplerFlags_ & 0x60u) == 0x60u ||
            (samplerFlags_ & 0x1800u) == 0x1800u;
}

void CPlugBitmapSampler::SetUseBitmapDefaults(bool enabled) {
    samplerFlags_ = (samplerFlags_ & ~1u) | (enabled ? 1u : 0u);
    if (enabled && Bitmap() != nullptr) ApplyBitmapDefaults();
}

void CPlugBitmapSampler::ApplyBitmapDefaults(void) {
    if (Bitmap() == nullptr) return;
    const auto &bitmap = *Bitmap();
    const auto flags = bitmap.NativeFlags();
    SetFiltering((flags[1] >> 21u) & 3u);
    SetTexAddress((flags[0] >> 25u) & 3u, (flags[0] >> 27u) & 3u, (flags[2] >> 8u) & 3u);
    // 0085cbee tests the low BYTE's sign bit, not bit 31: tree bias wins.
    if ((samplerFlags_ & 0x80u) == 0u) mipMapLodBias_ = NativeFloatStore(bitmap.mipMapLodBiasDefault_);
}

void CPlugBitmapSampler::CheckNonPow2Requirements(void) {
    if (Bitmap() == nullptr || (Bitmap()->NativeFlags()[0] & 0x80000000u) == 0u ||
            ((samplerFlags_ & 0x18u) == 0x10u && (samplerFlags_ & 0x60u) == 0x40u)) return;
    DirtyShader();
    samplerFlags_ = (samplerFlags_ & ~0x78u) | 0x50u;
}

void CPlugBitmapSampler::OnBitmapDirty(void) {
    if ((samplerFlags_ & 1u) != 0u && Bitmap() != nullptr) ApplyBitmapDefaults();
    CheckNonPow2Requirements();
}
void CPlugBitmapSampler::OnNodLoaded(void) { OnBitmapDirty(); }

void CPlugBitmapSampler::ApplyFidParameters(
        const CSystemFidParameters *currentParameters,
        CSystemFidParameters *collectedParameters,
        CFastBuffer<SManuallyLoadedFid> &manuallyLoadedFids) {
    CPlug::ApplyFidParameters(currentParameters, collectedParameters, manuallyLoadedFids);
    if (Bitmap() == nullptr || (samplerFlags_ & 0x100u) != 0u) return;
    if (currentParameters == nullptr || collectedParameters == nullptr)
        throw std::invalid_argument("Bitmap-sampler parameters require current and collected containers");
    CPlugMaterialCustom::SBitmap value(samplerName_, nullptr);
    currentParameters->GetParamValue(value);
    collectedParameters->AddParam(value);
    if (value.bitmapFid == nullptr) return;

    CMwNodRef<CMwNod> replacement;
    int loaded;
    {
        const auto type = value.bitmapFid->GetAssetType();
        const CSystemFidParameters::Scope scope(value.bitmapFid,
                type == AssetType::Unknown ? AnyAssetAudience() : AssetAudience(type));
        CMwNod *node = nullptr;
        loaded = CSystemArchiveNod::LoadFromFid(
                node, value.bitmapFid, CSystemArchiveNod::Archive_Default);
        // The typed native wrapper retains even a non-null failed-load output.
        replacement.MwSetNod(node);
    }
    if (!loaded || replacement.Get() == nullptr) return;
    if (replacement->fid == nullptr)
        throw std::runtime_error("Bitmap-sampler replacement has no loaded FID");
    collectedParameters->MergeForAudience(replacement->fid->Parameters(),
            AssetAudience(AssetType::PlugBitmapSampler));
    if (auto *image = dynamic_cast<CPlugFileImg *>(replacement.Get())) {
        auto *bitmap = image->BitmapOwner();
        if (bitmap == nullptr) bitmap = Bitmap()->CreateBitmapInstanceFromNewImage(image);
        SetBitmap(bitmap);
    } else if (auto *bitmap = dynamic_cast<CPlugBitmap *>(replacement.Get())) {
        SetBitmap(bitmap);
    } else {
        throw std::runtime_error("Bitmap-sampler replacement is neither an image nor a bitmap");
    }
}

void CPlugBitmapAddress::SetDefaultProperties(void) {
    CPlugBitmapSampler::SetDefaultProperties();
    uvState_ &= ~0x29ffu;
    texCoordTransfo_.reset();
}

void CPlugBitmapAddress::Force3Components(bool enabled) {
    uvState_ = (uvState_ & ~0x800u) | (enabled ? 0x800u : 0u);
    DirtyShader();
}
void CPlugBitmapAddress::SetSkipAuto_m11_01(bool enabled) {
    uvState_ = (uvState_ & ~0x100000u) | (enabled ? 0x100000u : 0u);
    DirtyShader();
}

void CPlugBitmapAddress::EnableTexCoordTransfo(bool enabled, bool twoDimensional) {
    if (enabled) {
        if (twoDimensional) {
            if (texCoordTransfo_) return;
            texCoordTransfo_ = {1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f};
        } else {
            if (texCoordMatrix_) return;
            texCoordMatrix_ = {1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f,
                               0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f};
        }
    } else {
        if (!texCoordTransfo_ && !texCoordMatrix_) return;
        texCoordTransfo_.reset();
        texCoordMatrix_.reset();
    }
    DirtyShader();
}

void CPlugBitmapAddress::CopyFromBitmapAddress(const CPlugBitmapAddress &other) {
    CopyFromBitmapSampler(other);
    uvState_ = other.uvState_;
    bumpEnvironmentScale_ = NativeFloatStore(other.bumpEnvironmentScale_);
    // Native precedence preserves an existing 3D transform when copying 2D,
    // and vice versa; only a source with neither clears both (00896f40).
    if (other.texCoordTransfo_) {
        EnableTexCoordTransfo(true, true);
        texCoordTransfo_ = other.texCoordTransfo_;
    } else if (other.texCoordMatrix_) {
        EnableTexCoordTransfo(true, false);
        texCoordMatrix_ = other.texCoordMatrix_;
    } else {
        EnableTexCoordTransfo(false, true);
    }
}

bool CPlugBitmapAddress::NeedTexCoord(void) const {
    return !NativeBitmapUv::IsGeneratedSource(uvState_);
}
const std::optional<std::array<float, 6>> &CPlugBitmapAddress::TexCoordTransfo(void) const { return texCoordTransfo_; }
const std::optional<std::array<float, 16>> &CPlugBitmapAddress::TexCoordMatrix(void) const { return texCoordMatrix_; }

void CPlugBitmapAddress::ApplyBitmapTcScale(void) {
    if (Bitmap() == nullptr) return;
    const auto &defaults = Bitmap()->DefaultTexCoord();
    // The arithmetic is shared with the already-qualified archive decoder;
    // SetGenerateUV retains its native owner notification here.
    u32 generated = uvState_ | 0x1000u;
    NativeBitmapUv::Apply(0u, {defaults.scale.x, defaults.scale.y,
            defaults.translation.x, defaults.translation.y, defaults.rotation}, generated, texCoordTransfo_);
    if (defaults.forceGenerate && NativeBitmapUv::IsGeneratedSource(uvState_))
        SetGenerateUV(defaults.generatedUv, false);
}

void CPlugBitmapAddress::SetUseBitmapTcScale(bool enabled) {
    uvState_ = (uvState_ & ~0x1000u) | (enabled ? 0x1000u : 0u);
    if (enabled && Bitmap() != nullptr) ApplyBitmapTcScale();
}

void CPlugBitmapAddress::OnBitmapDirty(void) {
    CPlugBitmapSampler::OnBitmapDirty();
    if (Bitmap() == nullptr) return;
    if (Bitmap()->DefaultTexCoord().useScale) uvState_ |= 0x1000u;
    if ((uvState_ & 0x1000u) != 0u) ApplyBitmapTcScale();
}

void CPlugBitmapApply::CreateBitmapApply(CPlugShader *shader, CPlugBitmap *bitmap,
        u32 coordinate, u32 operation, u32 argument) {
    CreateBitmapAddress(shader, bitmap, coordinate);
    textureOperation_ = (textureOperation_ & ~0x38ffu) | (operation & 0xffu) | ((argument << 11u) & 0x3800u);
}
void CPlugBitmapApply::SetTexOp(u32 operation) {
    textureOperation_ = (textureOperation_ & ~0xffu) | (operation & 0xffu);
    DirtyShader();
}
void CPlugBitmapApply::SetTexInput(u32 input) {
    textureOperation_ = (textureOperation_ & ~0x700u) | ((input << 8u) & 0x700u);
    DirtyShader();
}
void CPlugBitmapApply::SetTexArg(u32 argument) {
    textureOperation_ = (textureOperation_ & ~0x3800u) | ((argument << 11u) & 0x3800u);
    DirtyShader();
}
void CPlugBitmapApply::SetTexOutput(u32 output) {
    textureOperation_ = (textureOperation_ & ~0x1c000u) | ((output << 14u) & 0x1c000u);
    DirtyShader();
}
void CPlugBitmapApply::CopyFromBitmapApply(const CPlugBitmapApply &other) {
    CopyFromBitmapAddress(other);
    samplerName_ = other.samplerName_;
    textureOperation_ = other.textureOperation_;
    DirtyShader();
}
bool CPlugBitmapApply::NeedTexCoord(void) const {
    return (textureOperation_ & 0x3800u) == 0u && CPlugBitmapAddress::NeedTexCoord();
}
u32 CPlugBitmapApply::TextureOperation(void) const { return textureOperation_; }
