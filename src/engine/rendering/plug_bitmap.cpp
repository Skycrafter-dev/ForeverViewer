
#include <cmath>
#include <stdexcept>

#include "engine/rendering/plug_bitmap.h"
#include "engine/core/gm_func.h"
#include "engine/rendering/plug_shader.h"
#include "engine/game/material_render_definition.h"
#include "engine/resources/system_fid_file.h"
#include "engine/resources/system_fid_parameters.h"
#include "format/archive/system_archive_nod.h"
namespace {

unsigned char UnitFloatToByte(float value) {
    if (std::isnan(value) || value <= 0.0f) {
        return 0u;
    }
    if (value >= 1.0f) {
        return 0xffu;
    }
    const float scaled = value * 255.0f;
    return static_cast<unsigned char>(static_cast<unsigned int>(scaled));
}

}  // namespace

void CPlugBitmap::SetReplayRenderDefinition(const MaterialRenderBitmapDefinition &definition) {
    replayRenderDefinition_ = std::make_shared<const MaterialRenderBitmapDefinition>(definition);
}

void CPlugBitmap::SetReplayRenderDefinition(std::shared_ptr<const MaterialRenderBitmapDefinition> definition) {
    replayRenderDefinition_ = std::move(definition);
}

const MaterialRenderBitmapDefinition *CPlugBitmap::ReplayRenderDefinition(void) const {
    return replayRenderDefinition_.get();
}

CPlugBitmap *CPlugBitmap::CreateBitmapInstanceFromNewImage(CPlugFileImg *image) {
    if (image == nullptr || Image() == nullptr)
        throw std::invalid_argument("Bitmap image replacement requires both images");
    auto *bitmapFid = dynamic_cast<CSystemFidFile *>(fid);
    auto *previousImageFid = dynamic_cast<CSystemFidFile *>(Image()->fid);
    auto *newImageFid = dynamic_cast<CSystemFidFile *>(image->fid);
    if (bitmapFid != nullptr && previousImageFid != nullptr && newImageFid != nullptr) {
        // 00846440 reloads through the direct-FID parameter, not a forced SetImage.
        // A compatible cached instance can therefore retain its existing image.
        CMwNod *instance = nullptr;
        CSystemFidParameters::RemappedLoadFromFid_ParamFid(
                instance, bitmapFid, previousImageFid, newImageFid);
        auto *bitmap = dynamic_cast<CPlugBitmap *>(instance);
        if (instance != nullptr && bitmap == nullptr) {
            CMwNodRef<CMwNod> invalidInstance(instance);
            throw std::runtime_error("Bitmap instance FID did not load a bitmap");
        }
        return bitmap;
    }

    CMwNod *instance = this;
    // Do not mutate the source when its archive graph is outside the qualified
    // clone path. The native routine assumes serialization succeeds here.
    if (!CSystemArchiveNod::Duplicate(instance, 0))
        throw std::runtime_error("Bitmap instance graph cannot be cloned");
    std::unique_ptr<CPlugBitmap> bitmap(static_cast<CPlugBitmap *>(instance));
    bitmap->SetImage(image);
    return bitmap.release();
}

CPlugBitmapShader::CPlugBitmapShader(void) = default;
CPlugBitmapShader::~CPlugBitmapShader(void) = default;

void CPlugBitmapShader::SetBitmapOwner(CPlugBitmap *bitmap) {
    bitmapOwner_ = bitmap;
}

void CPlugBitmapShader::SetShader(CPlugShader *shader) {
    if (shader != nullptr) shaderFid_ = shader->fid;
    shader_.MwSetNod(shader);
}

CSystemFid *CPlugBitmapShader::ShaderFid(void) const { return shaderFid_; }
CPlugShader *CPlugBitmapShader::CachedShader(void) const { return shader_.Get(); }
CPlugBitmap *CPlugBitmapShader::BitmapToSwap(void) const { return bitmapToSwap_.Get(); }

int CPlugBitmapShader::SetBitmapToSwap(CPlugBitmap *bitmap) {
    if (bitmap != nullptr) {
        if (bitmapOwner_ == nullptr) return 0;
        const CPlugFileImg *ownerImage = bitmapOwner_->Image();
        const CPlugFileImg *swapImage = bitmap->Image();
        if (ownerImage == nullptr || swapImage == nullptr ||
            ownerImage->Width() != swapImage->Width() ||
            ownerImage->Height() != swapImage->Height() ||
            ((ownerImage->NativeLayout().flags ^ swapImage->NativeLayout().flags) & 0x1cu) != 0u ||
            ((bitmapOwner_->NativeFlags()[0] ^ bitmap->NativeFlags()[0]) & 0x300ffu) != 0u) {
            return 0;
        }
    }
    bitmapToSwap_.MwSetNod(bitmap);
    if (bitmapOwner_ != nullptr) {
        bitmapOwner_->SetBitmapShareSize(bitmap, 1);
        if (bitmap != nullptr) bitmap->SetBitmapShareSize(bitmapOwner_, 1);
    }
    return 1;
}

void CPlugBitmapShader::OnNodLoaded(void) {
    if (bitmapOwner_ != nullptr && bitmapToSwap_) {
        bitmapOwner_->SetBitmapShareSize(bitmapToSwap_.Get(), 1);
        bitmapToSwap_->SetBitmapShareSize(bitmapOwner_, 1);
    }
}

CPlugBitmap::CPlugBitmap(void) = default;
CPlugBitmap::~CPlugBitmap(void) {
    if (image_) {
        image_->bitmapOwner_ = nullptr;
        if (auto *video = dynamic_cast<CPlugFileVideo *>(image_.Get())) {
            video->activeBitmap_ = nullptr;
        }
    }
    // Native teardown clears the weak links and pixel callback before release.
    SetPixelUpdate(PixelUpdate_None, nullptr);
    SetBitmapShareSize(nullptr, 0);
    image_.MwSetNod(nullptr);
}

void CPlugBitmap::SetBitmapShareSize(CPlugBitmap *bitmap, int shareSize) {
    if (bitmapShareSize_ == bitmap) return;
    if (bitmapShareSize_ != nullptr) bitmapShareSize_->MwSubDependant(this);
    if (bitmap != nullptr) bitmap->MwAddDependant(this);
    bitmapShareSize_ = bitmap;
    nativeFlags_[1] = (nativeFlags_[1] & ~0x20000u) | (shareSize != 0 ? 0x20000u : 0u);
}

CPlugBitmap *CPlugBitmap::BitmapShareSize(void) const { return bitmapShareSize_; }

void CPlugBitmap::MwIsKilled(CMwNod *node) {
    if (node == bitmapShareSize_) bitmapShareSize_ = nullptr;
    else CMwNod::MwIsKilled(node);
}

void CPlugBitmap::MwIsUnreferenced(CMwNod *node) {
    if (node != nullptr && node == bitmapShareSize_) {
        bitmapShareSize_ = nullptr;
        node->MwFinalSubDependant(this);
    } else CMwNod::MwIsUnreferenced(node);
}

void CPlugBitmap::SetDirty(int dirty) {
    nativeFlags_[0] = (nativeFlags_[0] & ~0x40000u) | (dirty != 0 ? 0x40000u : 0u);
}

bool CPlugBitmap::IsDirty(void) const {
    return (nativeFlags_[0] & 0x40000u) != 0u;
}

std::array<u32, 3> CPlugBitmap::NativeFlags(void) const {
    auto flags = nativeFlags_;
    // Keep the existing mutable texcoord-defaults API backed by its native fields.
    flags[2] = (flags[2] & ~0xffc000u) | (defaultTexCoord_.useScale ? 0x4000u : 0u) |
            (defaultTexCoord_.forceGenerate ? 0x8000u : 0u) | ((defaultTexCoord_.generatedUv & 0xffu) << 16u);
    return flags;
}

void CPlugBitmap::SetNativeFlags(const std::array<u32, 3> &flags) {
    nativeFlags_ = flags;
    defaultTexCoord_.useScale = (flags[2] & 0x4000u) != 0u;
    defaultTexCoord_.forceGenerate = (flags[2] & 0x8000u) != 0u;
    defaultTexCoord_.generatedUv = (flags[2] >> 16u) & 0xffu;
}

GxBGRAColor CPlugBitmap::BorderColor(void) const { return borderColor_; }

void CPlugBitmap::SetMipMapping(int enabled) {
    const bool mapped = (nativeFlags_[0] & 0x100000u) != 0u;
    if (mapped == (enabled != 0)) return;
    nativeFlags_[0] = (nativeFlags_[0] & ~0x100000u) | (enabled != 0 ? 0x100000u : 0u);
    SetDirty(1);
}

void CPlugBitmap::SetMipLevelSkipFromQuality(int enabled) {
    const bool skip = (nativeFlags_[1] & 1u) != 0u;
    if (skip == (enabled != 0)) return;
    nativeFlags_[1] = (nativeFlags_[1] & ~1u) | (enabled != 0 ? 1u : 0u);
    SetDirty(1);
}

CPlugFileImg *CPlugBitmap::Image(void) const {
    return image_.Get();
}

CPlugBitmap::EUsage CPlugBitmap::Usage(void) const {
    return static_cast<EUsage>(nativeFlags_[0] & 0xffu);
}

EPlugVideoTimer CPlugBitmap::DefaultVideoTimer(void) const {
    return static_cast<EPlugVideoTimer>((nativeFlags_[2] >> 25u) & 7u);
}

void CPlugBitmap::SetRenderTexelsMustPersist(int enabled) {
    nativeFlags_[1] = (nativeFlags_[1] & 0x7fffffffu) | (enabled != 0 ? 0x80000000u : 0u);
    SetDirty(1);
}

void CPlugBitmap::SetIsNonPow2Conditional(int enabled) {
    nativeFlags_[0] = (nativeFlags_[0] & 0x7fffffffu) | (enabled != 0 ? 0x80000000u : 0u);
    SetDirty(1);
}

void CPlugBitmap::SetRenderRequireBlending(int enabled) {
    nativeFlags_[1] = (nativeFlags_[1] & ~0x40000u) | (enabled != 0 ? 0x40000u : 0u);
    SetDirty(1);
}

void CPlugBitmap::SetRenderMultiSampleCount(unsigned long sampleCount) {
    nativeFlags_[2] = (nativeFlags_[2] & ~0xf0u) | ((static_cast<u32>(sampleCount) << 4u) & 0xf0u);
    SetDirty(1);
}

void CPlugBitmap::PrepareWaterRenderTarget(u32 viewportWidth, u32 viewportHeight,
                                         bool hasSystemConfig) {
    if (PixelUpdateKind() != PixelUpdate_Render) return;
    const auto *water = dynamic_cast<const CPlugBitmapRenderWater *>(RenderPayload());
    auto *image = dynamic_cast<CPlugFileGen *>(Image());
    if (water == nullptr || image == nullptr || !hasSystemConfig ||
            (water->WaterFlags() & 0x800u) != 0u) return;

    // CVisionViewport::TextureAdd (009569c0). The plane threshold uses the
    // render's blur field; main-view AA and shader quality are not inputs.
    u32 size;
    if (image->IsCubeMap()) {
        size = viewportWidth > 1024u || viewportHeight > 768u ? 512u : 256u;
        image->GenRenderCube(size, 4u);
    } else {
        size = (viewportWidth <= 800u && viewportHeight <= 600u) ||
                (water->NativeFlags()[0] & 0x3fc000u) > 0x1c000u ? 256u : 512u;
        image->GenRender(size, size, 4u);
    }
    if ((nativeFlags_[2] & 0xf0u) != 0u) SetRenderMultiSampleCount(size > 256u ? 2u : 4u);
    SetMipLevelSkipFromQuality(0);
    SetWantedColorDepth(EColorDepth_Medium);
}

void CPlugBitmap::SetRenderCanUseDetachedKeeper(int enabled) {
    nativeFlags_[2] = (nativeFlags_[2] & ~0x1000u) | (enabled != 0 ? 0x1000u : 0u);
    SetDirty(1);
}

void CPlugBitmap::SetDefaultVideoTimer(EPlugVideoTimer timerMode) {
    if (DefaultVideoTimer() == timerMode) {
        return;
    }
    nativeFlags_[2] = (nativeFlags_[2] & ~0xe000000u) | ((static_cast<u32>(timerMode) & 7u) << 25u);
    SetDirty(1);
}

void CPlugBitmap::SetWantedColorDepth(EColorDepth colorDepth) {
    if (((nativeFlags_[0] >> 16u) & 3u) == colorDepth) {
        return;
    }
    nativeFlags_[0] = (nativeFlags_[0] & ~0x30000u) | ((static_cast<u32>(colorDepth) & 3u) << 16u);
    SetDirty(1);
}

void CPlugBitmap::DeletePixels(void) {
    if (image_ && image_->IsInSystemMemory() && (nativeFlags_[0] & 0x400000u) != 0u) {
        image_->DeletePixels();
    }
}

void CPlugBitmap::SetDefaultTexAddress(
        EGxTexAddress uAddress,
        EGxTexAddress vAddress,
        EGxTexAddress wAddress) {
    if (((nativeFlags_[0] >> 25u) & 3u) == uAddress && ((nativeFlags_[0] >> 27u) & 3u) == vAddress &&
        ((nativeFlags_[2] >> 8u) & 3u) == wAddress) {
        return;
    }
    nativeFlags_[0] = (nativeFlags_[0] & ~0x1e000000u) |
            ((static_cast<u32>(uAddress) & 3u) << 25u) | ((static_cast<u32>(vAddress) & 3u) << 27u);
    nativeFlags_[2] = (nativeFlags_[2] & ~0x300u) | ((static_cast<u32>(wAddress) & 3u) << 8u);
    if ((nativeFlags_[0] & 0x100000u) != 0u) {
        SetDirty(1);
    }
}

void CPlugBitmap::SetDefaultTexFilter(u32 filtering) {
    if (((nativeFlags_[1] >> 21u) & 3u) == filtering) return;
    nativeFlags_[1] = (nativeFlags_[1] & ~0x600000u) | ((filtering & 3u) << 21u);
    SetDirty(1);
}

CPlugBitmap::STexCoordDefaults &CPlugBitmap::DefaultTexCoord(void) {
    return defaultTexCoord_;
}

const CPlugBitmap::STexCoordDefaults &CPlugBitmap::DefaultTexCoord(void) const {
    return defaultTexCoord_;
}

void CPlugBitmap::SetBorderAlpha(int enabled, float alpha) {
    nativeFlags_[1] = (nativeFlags_[1] & ~0x100000u) | (enabled != 0 ? 0x100000u : 0u);
    borderColor_.SetAlpha(UnitFloatToByte(alpha));
    SetDirty(1);
}

bool CPlugBitmap::SupportsUsage(EUsage usage) const {
    if (!image_) {
        return false;
    }
    // CheckUsage (00841060) classifies channels, not bytes per pixel.
    const u32 components = image_->NativeLayout().Components();
    switch (usage) {
    case EUsage_Color:
        return components >= 3u || image_->IsTwoBytePackedColor();
    case EUsage_Opacity:
        return components == 1u || components == 3u;
    case EUsage_Luminance:
    case EUsage_NormalMap:
    case EUsage_NormalMapAlternate:
    case EUsage_Generated:
    case EUsage_Mask:
    case EUsage_MaskWithMip:
    case EUsage_MaskLinear:
    case EUsage_MaskSrgb:
    case EUsage_NormalMapSigned:
    case EUsage_NormalMapHeight:
    case EUsage_NormalMapAlpha:
        return components == 1u;
    case EUsage_RenderTarget:
    case EUsage_GeneratedAuxiliary:
        return image_->IsGeneratedImage() && components != 0u;
    case EUsage_Vector2:
    case EUsage_Vector2Alternate:
    case EUsage_Vector2Signed:
        return components == 2u;
    case EUsage_NormalMapRgb:
        return components == 3u || components == 4u;
    case EUsage_NormalMapPacked:
        return components == 2u || components == 3u;
    case EUsage_LuminanceAlpha:
    case EUsage_GeneratedAlpha:
        return components == 1u || components == 2u || components == 4u;
    case EUsage_NormalMapBgra:
    case EUsage_NormalMapRgba:
        return components == 4u;
    case EUsage_AnyFormat:
        return true;
    case EUsage_NormalMapRgbOnly:
        return components == 3u;
    default:
        return false;
    }
}

int CPlugBitmap::CheckUsage(EUsage usage) {
    return SupportsUsage(usage) ? 1 : 0;
}

CPlugBitmap::EUsage CPlugBitmap::FallbackUsageForCurrentFormat(void) const {
    switch (Usage()) {
    case EUsage_NormalMap:
        return EUsage_NormalMapRgb;
    case EUsage_NormalMapAlternate:
        return EUsage_NormalMapPacked;
    case EUsage_NormalMapRgb:
        return EUsage_NormalMap;
    case EUsage_NormalMapPacked:
        return EUsage_NormalMapAlternate;
    case EUsage_NormalMapSigned:
        return EUsage_NormalMapBgra;
    case EUsage_NormalMapBgra:
        return EUsage_NormalMapSigned;
    case EUsage_NormalMapAlpha:
    case EUsage_NormalMapRgbOnly:
        return EUsage_NormalMapRgba;
    case EUsage_NormalMapRgba:
        return image_ && image_->NativeLayout().Components() != 1u
                ? EUsage_NormalMapRgbOnly
                : EUsage_NormalMapAlpha;
    default:
        return Usage();
    }
}

void CPlugBitmap::ForceImageBorders(void) {
    if (!image_ || image_->NativeLayout().Format() != 0u) {
        return;
    }
    image_->ForceBorders_BGRA(
            borderColor_,
            (nativeFlags_[1] >> 19u) & 1u,
            (nativeFlags_[1] >> 20u) & 1u,
            ((nativeFlags_[1] >> 6u) & 3u) + 1u);
}

void CPlugBitmap::ApplyBorderPolicyIfReady(void) {
    if (!image_ || (nativeFlags_[1] & 0x180000u) == 0u) {
        return;
    }
    if (!image_->IsInSystemMemory()) {
        image_->ReGenerateForceTexelLoading();
    }
    if (image_->IsInSystemMemory()) {
        ForceImageBorders();
    }
}

int CPlugBitmap::ReGenerate(void) {
    if (!image_) {
        return 0;
    }
    if (!image_->IsInSystemMemory() &&
        !image_->ReGenerateForceTexelLoading()) {
        return 0;
    }
    bool forcedBorders = false;
    if ((nativeFlags_[1] & 0x180000u) != 0u && IsDirty()) {
        ForceImageBorders();
        forcedBorders = true;
    }
    if ((nativeFlags_[0] & 0x100000u) != 0u &&
        (!image_->HasGeneratedMipData() || forcedBorders)) {
        if (!ComputeMipMapLevels()) return 0;
    }
    if ((nativeFlags_[1] & 8u) != 0u && IsDirty()) image_->Force1stPixelAlpha0();
    return 1;
}

CPlugBitmap::EPixelUpdate CPlugBitmap::PixelUpdateKind(void) const {
    return static_cast<EPixelUpdate>((nativeFlags_[0] >> 8u) & 0xffu);
}

CPlugBitmapRender *CPlugBitmap::RenderPayload(void) const {
    if (!pixelUpdate_ || pixelUpdate_->kind != PixelUpdate_Render) {
        return nullptr;
    }
    const auto *render = std::get_if<CMwNodRef<CPlugBitmapRender>>(
            &pixelUpdate_->payload);
    return render != nullptr ? render->Get() : nullptr;
}

CPlugBitmapShader *CPlugBitmap::ShaderPayload(void) const {
    if (!pixelUpdate_ || pixelUpdate_->kind != PixelUpdate_Shader) return nullptr;
    const auto *shader = std::get_if<CMwNodRef<CPlugBitmapShader>>(&pixelUpdate_->payload);
    return shader != nullptr ? shader->Get() : nullptr;
}

CPlugBitmap::SPixelDirty *CPlugBitmap::PixelDirtyPayload(void) {
    if (!pixelUpdate_ || pixelUpdate_->kind != PixelUpdate_Dirty) {
        return nullptr;
    }
    return std::get_if<SPixelDirty>(&pixelUpdate_->payload);
}

void CPlugBitmap::InstallVideoPixelUpdate(CPlugFileVideo &video) {
    SetPixelUpdate(PixelUpdate_Dirty, nullptr);
    if (SPixelDirty *dirty = PixelDirtyPayload()) {
        dirty->InstallVideoCallback(video);
    }
}

void CPlugBitmap::InstallPixelUpdatePayload(
        EPixelUpdate updateKind,
        CPlugBitmapRender *updateParam) {
    if (updateKind == PixelUpdate_None || updateKind == PixelUpdate_Unused) {
        pixelUpdate_.reset();
        return;
    }

    auto state = std::make_unique<PixelUpdateState>();
    state->kind = updateKind;
    switch (updateKind) {
    case PixelUpdate_Copy:
        state->payload.emplace<SPixelCopy>();
        break;
    case PixelUpdate_Blend:
        state->payload.emplace<SPixelBlend>();
        break;
    case PixelUpdate_Dirty:
        state->payload.emplace<SPixelDirty>();
        break;
    case PixelUpdate_Render: {
        CMwNodRef<CPlugBitmapRender> render;
        if (updateParam != nullptr) {
            render = updateParam;
        } else if ((nativeFlags_[0] & 0x80000u) != 0u) {
            render = MakeMwNod<CPlugBitmapRenderCubeMap>();
        } else {
            render = MakeMwNod<CPlugBitmapRenderWater>();
        }
        state->payload.emplace<CMwNodRef<CPlugBitmapRender>>(
                std::move(render));
        break;
    }
    case PixelUpdate_Shader: {
        CMwNodRef<CPlugBitmapShader> shader = MakeMwNod<CPlugBitmapShader>();
        shader->SetBitmapOwner(this);
        state->payload.emplace<CMwNodRef<CPlugBitmapShader>>(
                std::move(shader));
        break;
    }
    case PixelUpdate_Specular: {
        nativeFlags_[0] &= ~0x400000u;
        CDynaSpecular specular;
        if (image_) {
            specular.InitializeDefaultSpecular(*this);
        }
        state->payload.emplace<CDynaSpecular>(std::move(specular));
        break;
    }
    default:
        return;
    }
    pixelUpdate_ = std::move(state);
}

void CPlugBitmap::SetPixelUpdate(
        EPixelUpdate updateKind,
        CPlugBitmapRender *updateParam) {
    const EPixelUpdate oldKind = PixelUpdateKind();
    if (oldKind == updateKind &&
        (updateKind != PixelUpdate_Render || RenderPayload() == updateParam)) {
        return;
    }
    pixelUpdate_.reset();
    if (updateKind == PixelUpdate_Unused) opaquePixelUpdate_ = 0u;
    InstallPixelUpdatePayload(updateKind, updateParam);
    nativeFlags_[0] = (nativeFlags_[0] & ~0xff00u) | ((static_cast<u32>(updateKind) & 0xffu) << 8u);
    if (updateKind != PixelUpdate_None) {
        nativeFlags_[1] &= ~0x800000u;
    }
    if (oldKind != updateKind) {
        SetDirty(1);
    }
}

int CPlugBitmap::SetUsage(EUsage usage) {
    if (Usage() == usage) {
        return 1;
    }
    if (!SupportsUsage(usage)) {
        return 0;
    }
    switch (usage) {
    case EUsage_Luminance: case EUsage_NormalMap: case EUsage_NormalMapAlternate:
    case EUsage_Mask: case EUsage_MaskWithMip: case EUsage_MaskLinear:
    case EUsage_NormalMapSigned: case EUsage_NormalMapHeight: case EUsage_NormalMapAlpha:
        nativeFlags_[1] = (nativeFlags_[1] & ~0x3000u) | (usage == EUsage_MaskWithMip ? 0x1000u : 0u);
        break;
    default: break;
    }
    if (usage == EUsage_RenderTarget ||
        usage == EUsage_GeneratedAlpha ||
        usage == EUsage_GeneratedAuxiliary) {
        nativeFlags_[0] &= ~0x100000u;
    }
    nativeFlags_[0] = (nativeFlags_[0] & ~0xffu) | (static_cast<u32>(usage) & 0xffu);
    if (usage != EUsage_RenderTarget &&
        PixelUpdateKind() == PixelUpdate_Render) {
        SetPixelUpdate(PixelUpdate_None, nullptr);
    }
    SetDirty(1);
    return 1;
}

void CPlugBitmap::ResolveUnsupportedUsageFromImage(void) {
    if (SupportsUsage(Usage())) {
        return;
    }
    const EUsage fallback = FallbackUsageForCurrentFormat();
    if (fallback != Usage()) {
        if (!SetUsage(fallback)) (void)SetUsage(EUsage_Color);
        return;
    }
    if (image_ && image_->IsGeneratedImage() &&
        !image_->IsInSystemMemory()) {
        if (SetUsage(EUsage_RenderTarget) ||
            SetUsage(EUsage_Generated)) {
            return;
        }
    } else if (image_) {
        const u32 components = image_->NativeLayout().Components();
        if (components == 1u && SetUsage(EUsage_Opacity)) {
            return;
        }
        if (components == 2u &&
            SetUsage(image_->IsTwoBytePackedColor()
                     ? EUsage_Color
                     : EUsage_Vector2Alternate)) {
            return;
        }
    }
    (void)SetUsage(EUsage_Color);
}

void CPlugBitmap::UpdateNonPowerOfTwoStateFromImage(void) {
    if (!image_) {
        nativeFlags_[0] &= 0x7fffffffu;
        return;
    }
    const bool dimensionsArePowerOfTwo =
            GmFunc::IsPowerOfTwo(image_->Width()) != 0ul &&
            GmFunc::IsPowerOfTwo(image_->Height()) != 0ul;
    const bool conditional =
            static_cast<std::int32_t>(CPlugFileImg::s_NonPowOfTwoSupport) <= 1 &&
            !dimensionsArePowerOfTwo;
    nativeFlags_[0] = (nativeFlags_[0] & 0x7fffffffu) | (conditional ? 0x80000000u : 0u);
}

void CPlugBitmap::UpdateFromImage(void) {
    if (!image_) {
        return;
    }
    if (image_->HasAutomaticMipSource() &&
        (nativeFlags_[0] & 0x20000000u) == 0u && (nativeFlags_[1] & 2u) == 0u) {
        nativeFlags_[0] |= 0x200000u;
    }
    nativeFlags_[0] = (nativeFlags_[0] & ~0x80000u) | (image_->IsCubeMap() ? 0x80000u : 0u);
    if (image_->IsCubeMap() && !(Usage() == EUsage_RenderTarget ||
           Usage() == EUsage_GeneratedAlpha || Usage() == EUsage_GeneratedAuxiliary)) {
        nativeFlags_[0] = (nativeFlags_[0] & ~0x100000u) | (image_->HasGeneratedMipData() ? 0x100000u : 0u);
    } else if (image_->HasEmbeddedMipSource() &&
               !image_->HasGeneratedMipData()) {
        nativeFlags_[0] &= ~0x100000u;
    }
    ResolveUnsupportedUsageFromImage();
    UpdateNonPowerOfTwoStateFromImage();
    if (Usage() == EUsage_Generated || (nativeFlags_[0] & 0x80000000u) != 0u) {
        nativeFlags_[0] &= ~0x100000u;
    }
    SetDirty(1);
}

void CPlugBitmap::SetImage(CPlugFileImg *image) {
    CPlugFileImg *oldImage = image_.Get();
    if (oldImage == image) {
        return;
    }
    if (dynamic_cast<CPlugFileVideo *>(oldImage) != nullptr) {
        SetPixelUpdate(PixelUpdate_None, nullptr);
    }
    if (oldImage != nullptr) {
        // Native clears this even when another bitmap most recently bound it.
        oldImage->bitmapOwner_ = nullptr;
    }
    image_.MwSetNod(image);
    if (!image_) {
        return;
    }
    image_->bitmapOwner_ = this;
    ApplyBorderPolicyIfReady();
    SetDirty(1);
    UpdateFromImage();
    if (CPlugFileVideo *video = dynamic_cast<CPlugFileVideo *>(image)) {
        video->AutoInitBitmap(this);
    }
}

CMwNodRef<CPlugFileImg> CPlugBitmap::CreateGeneratedCheckerFile(
        unsigned long checkerIndex) {
    CMwNodRef<CPlugFileImg> file(new CPlugFileGen());
    static_cast<CPlugFileGen *>(file.Get())->GenChecker(checkerIndex);
    return file;
}

void CPlugBitmap::GenerateChecker(unsigned long checkerIndex) {
    CMwNodRef<CPlugFileImg> file =
            CreateGeneratedCheckerFile(checkerIndex);
    SetImage(file.Get());
    (void)SetUsage(GeneratedCheckerUsage(*file));
}

CPlugBitmap::SPixelBlend::SPixelBlend(void) = default;
CPlugBitmap::SPixelCopy::SPixelCopy(void) = default;
CPlugBitmap::SPixelDirty::SPixelDirty(void) = default;
CPlugBitmap::SPixelDirty::~SPixelDirty(void) = default;

void CPlugBitmap::SPixelDirty::InstallVideoCallback(
        CPlugFileVideo &videoFile) {
    videoSource = &videoFile;
}

void CPlugBitmap::CDynaSpecular::SetRect(
        unsigned long index,
        unsigned long x0,
        unsigned long y0,
        unsigned long x1,
        unsigned long y1) {
    if (index >= subMaps.size()) {
        subMaps.resize(index + 1ul);
    }
    SSpecularSubMapCat &subMap = subMaps[index];
    subMap.rectX0 = x0;
    subMap.rectY0 = y0;
    subMap.rectX1 = x1;
    subMap.rectY1 = y1;
}

void CPlugBitmap::CDynaSpecular::ComputeFromRects(
        const CPlugBitmap *bitmap) {
    if (bitmap == nullptr || bitmap->Image() == nullptr) {
        return;
    }
    const float imageWidth = static_cast<float>(bitmap->Image()->Width());
    const float imageHeight = static_cast<float>(bitmap->Image()->Height());
    if (imageWidth <= 0.0f || imageHeight <= 0.0f) {
        return;
    }
    for (SSpecularSubMapCat &subMap : subMaps) {
        const unsigned long storedWidth = subMap.rectX1 > subMap.rectX0
                ? subMap.rectX1 - subMap.rectX0 - 1ul
                : 0ul;
        const unsigned long storedHeight = subMap.rectY1 > subMap.rectY0
                ? subMap.rectY1 - subMap.rectY0 - 1ul
                : 0ul;
        subMap.normalizedWidth =
                static_cast<float>(storedWidth) / imageWidth;
        subMap.normalizedHeight =
                static_cast<float>(storedHeight) / imageHeight;
        subMap.normalizedX0Center =
                (static_cast<float>(subMap.rectX0) + 0.5f) / imageWidth;
        subMap.normalizedY0Center =
                (static_cast<float>(subMap.rectY0) + 0.5f) / imageHeight;
    }
}

void CPlugBitmap::CDynaSpecular::InitializeDefaultSpecular(
        const CPlugBitmap &bitmap) {
    if (bitmap.Image() == nullptr) {
        return;
    }
    subMaps.resize(1u);
    SetRect(
            0ul,
            0ul,
            0ul,
            bitmap.Image()->Width(),
            bitmap.Image()->Height());
    ComputeFromRects(&bitmap);
}
