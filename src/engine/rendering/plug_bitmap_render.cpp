#include "engine/rendering/plug_bitmap_render.h"
#include "engine/rendering/native_bitmap_clear.h"
#include "engine/rendering/native_frustum.h"
#include "engine/rendering/plug_bitmap.h"

#include <cmath>
#include <cstring>
#include <limits>

#include "format/archive/archive_class_ids.h"

void SPlugVisibleFilter::SetDefaultValues(void) {
    testedCategories_ = 824u;
    selectedCategories_ = 0u;
}

void SPlugVisibleFilter::ClearSelection(void) {
    testedCategories_ = 0u;
    selectedCategories_ = 0u;
}

bool SPlugVisibleFilter::HasEquivalentSelection(
        const SPlugVisibleFilter &other) const {
    return testedCategories_ == other.testedCategories_ &&
           (testedCategories_ & selectedCategories_) ==
                   (other.testedCategories_ & other.selectedCategories_);
}

void GmFrustum::SetFovY(
        float fovY,
        float ratioXY,
        float nearZ,
        float farZ) {
    orthographic_ = 0u;
    values_ = NativeFrustumMath::Perspective(fovY, ratioXY, nearZ, farZ);
}

float GmFrustum::HorizontalSlope(void) const {
    return values_[3];
}

float GmFrustum::VerticalSlope(void) const {
    return values_[4];
}

float GmFrustum::NearDistance(void) const {
    return values_[2];
}

float GmFrustum::FarDistance(void) const {
    return values_[5];
}

CPlugBitmapRender::CPlugBitmapRender(void) {
    primaryFilter_.SetDefaultValues();
    secondaryFilter_.SetDefaultValues();
}

CPlugBitmapRender::~CPlugBitmapRender(void) = default;

void CPlugBitmapRender::OnNodLoaded(void) {
    nativeFlags_[0] &= 0xbfffffffu;
    for (auto *filter : {&primaryFilter_, &secondaryFilter_}) {
        filter->testedCategories_ |= 0x100u;
        filter->selectedCategories_ &= 0xfeffu;
    }
}

void CPlugBitmapRender::BitmapClearSet(CPlugBitmap *bitmap, const GmVec2 &uv) {
    clearBitmap_.MwSetNod(bitmap);
    BitmapClearSetUV(uv);
}

int CPlugBitmapRender::BitmapClearSetUV(const GmVec2 &uv) {
    if (!clearBitmap_) return 0;
    clearBitmap_->nativeFlags_[0] &= ~0x400000u;
    auto *image = clearBitmap_->Image();
    if (image == nullptr) return 0; // The native routine requires a loaded image.
    const u32 flags = image->NativeLayout().flags;
    if ((flags & 0x1e0u) != 0u || (flags & 0x1cu) != 0x10u) {
        auto replacement = std::make_unique<CPlugFileGen>();
        replacement->GenChecker(7u);
        image = replacement.get();
        clearBitmap_->SetImage(replacement.release());
    }
    if (!image->IsInSystemMemory() && !image->ReGenerateForceTexelLoading()) {
        clearBitmap_.MwSetNod(nullptr);
        return 0;
    }
    clearUV_ = uv;
    if (clearUV_.x > 1.0f) clearUV_.x = 1.0f;
    if (clearUV_.y > 1.0f) clearUV_.y = 1.0f;
    if (clearUV_.x < 0.0f) clearUV_.x = 0.0f;
    if (clearUV_.y < 0.0f) clearUV_.y = 0.0f;
    const u32 x = NativeBitmapClear::PixelCoordinate(image->NativeLayout().width, clearUV_.x);
    const u32 y = NativeBitmapClear::PixelCoordinate(image->NativeLayout().height, clearUV_.y);
    const auto *pixel = image->GetPixel(x, y);
    if (pixel == nullptr) return 0;
    std::memcpy(&clearColor_, pixel, sizeof clearColor_);
    return 1;
}

CPlugBitmap *CPlugBitmapRender::ClearBitmap(void) const { return clearBitmap_.Get(); }
u32 CPlugBitmapRender::ClearColor(void) const { return clearColor_; }
GmVec2 CPlugBitmapRender::ClearUV(void) const { return clearUV_; }
std::array<u32, 2> CPlugBitmapRender::NativeFlags(void) const { return nativeFlags_; }

NativePlanarClear::State CPlugBitmapRender::PreparePlanarClear(
        const NativePlanarClear::Context &context, bool reflection) {
    // TexRender_Water_PlaneR (00991e30), after the camera branch, for the
    // base plane (index -1). The caller owns the temporary zone fog state.
    NativePlanarClear::State state;
    state.fog = context.fog;
    auto &flags = nativeFlags_[0];
    if ((flags & 0x80000000u) != 0u) {
        float height = NativePlanarClear::HeightDifference(context.cameraHeight, context.waterHeight);
        if (height <= 1.0f) height = 1.0f;
        state.fog.flags = (state.fog.flags & ~15u) | 14u;
        state.fog.start = height;
        state.fog.end = NativePlanarClear::FogEnd(renderDistance_, height);
        flags = (flags & ~0x08000000u) |
                (context.renderQuality <= 2u ? 0x08000000u : 0u);
    }
    if ((flags & 0x08000000u) == 0u) state.fog.flags &= ~6u;
    if ((flags & 0x10u) != 0u) state.clearMask = context.stencilBits != 0u ? 7u : 3u;
    if (reflection && (state.fog.flags & 6u) != 0u && (flags & 0x20000000u) != 0u) {
        state.clearColor = NativePlanarClear::PackColor(state.fog.color);
    } else {
        if ((flags & 0x3800u) == 0x800u)
            BitmapClearSetUV({NativePlanarClear::LoadFloat(context.imageSampleU), clearUV_.y});
        state.clearColor = clearColor_;
    }
    state.fog.color = NativePlanarClear::UnpackFogColor(state.clearColor);
    return state;
}

void CPlugBitmapRender::CleanRenderCache(void) {
}

unsigned long CPlugBitmapRender::GetMwClassId(void) const {
    return TMNF_CLASS_CPlugBitmapRender;
}

int CPlugBitmapRender::MwIsKindOf(unsigned long classId) const {
    return classId == TMNF_CLASS_CPlugBitmapRender ||
           classId == TMNF_CLASS_CPlug || classId == TMNF_CLASS_CMwNod;
}

CPlugBitmapRenderCamera::CPlugBitmapRenderCamera(void) = default;
CPlugBitmapRenderCamera::~CPlugBitmapRenderCamera(void) = default;

unsigned long CPlugBitmapRenderCamera::GetMwClassId(void) const {
    return TMNF_CLASS_CPlugBitmapRenderCamera;
}

int CPlugBitmapRenderCamera::MwIsKindOf(unsigned long classId) const {
    return classId == TMNF_CLASS_CPlugBitmapRenderCamera ||
           CPlugBitmapRender::MwIsKindOf(classId);
}

CPlugBitmapRenderScene3d::CPlugBitmapRenderScene3d(void) = default;
CPlugBitmapRenderScene3d::~CPlugBitmapRenderScene3d(void) = default;

unsigned long CPlugBitmapRenderScene3d::GetMwClassId(void) const {
    return TMNF_CLASS_CPlugBitmapRenderScene3d;
}

int CPlugBitmapRenderScene3d::MwIsKindOf(unsigned long classId) const {
    return classId == TMNF_CLASS_CPlugBitmapRenderScene3d ||
           CPlugBitmapRenderCamera::MwIsKindOf(classId);
}

CSystemFid *CPlugBitmapRenderScene3d::SourceFid(void) const {
    return source_ ? source_->fid : nullptr;
}

void CPlugBitmapRenderScene3d::SetSource(CMwNod *source) {
    source_.MwSetNod(source);
}

CPlugBitmapRenderWater::CPlugBitmapRenderWater(void) {
    cameraTransform_.SetIdentity();
    frustum_.SetFovY(60.0f, 1.0f, 0.5f, 1000.0f);
}

CPlugBitmapRenderWater::~CPlugBitmapRenderWater(void) = default;

void CPlugBitmapRenderWater::OnNodLoaded(void) {
    CPlugBitmapRender::OnNodLoaded();
    if ((waterFlags_ & 2u) != 0u) nativeFlags_[1] |= 0x8000u;
}

unsigned long CPlugBitmapRenderWater::GetMwClassId(void) const {
    return TMNF_CLASS_CPlugBitmapRenderWater;
}

int CPlugBitmapRenderWater::MwIsKindOf(unsigned long classId) const {
    return classId == TMNF_CLASS_CPlugBitmapRenderWater ||
           CPlugBitmapRender::MwIsKindOf(classId);
}

CPlugBitmapRenderHemisphere::CPlugBitmapRenderHemisphere(void) = default;
CPlugBitmapRenderHemisphere::~CPlugBitmapRenderHemisphere(void) = default;

unsigned long CPlugBitmapRenderHemisphere::GetMwClassId(void) const {
    return TMNF_CLASS_CPlugBitmapRenderHemisphere;
}

int CPlugBitmapRenderHemisphere::MwIsKindOf(unsigned long classId) const {
    return classId == TMNF_CLASS_CPlugBitmapRenderHemisphere ||
           CPlugBitmapRender::MwIsKindOf(classId);
}

CPlugBitmapRenderLightFromMap::CPlugBitmapRenderLightFromMap(void) = default;
CPlugBitmapRenderLightFromMap::~CPlugBitmapRenderLightFromMap(void) = default;

unsigned long CPlugBitmapRenderLightFromMap::GetMwClassId(void) const {
    return TMNF_CLASS_CPlugBitmapRenderLightFromMap;
}

int CPlugBitmapRenderLightFromMap::MwIsKindOf(
        unsigned long classId) const {
    return classId == TMNF_CLASS_CPlugBitmapRenderLightFromMap ||
           CPlugBitmapRender::MwIsKindOf(classId);
}

unsigned long CPlugBitmapRenderLightOcc::GetMwClassId(void) const {
    return TMNF_CLASS_CPlugBitmapRenderLightOcc;
}

int CPlugBitmapRenderLightOcc::MwIsKindOf(unsigned long classId) const {
    return classId == TMNF_CLASS_CPlugBitmapRenderLightOcc ||
           CPlugBitmapRender::MwIsKindOf(classId);
}

CPlugBitmapRenderCubeMap::CPlugBitmapRenderCubeMap(void) {
    CleanRenderCache();
}

unsigned long CPlugBitmapRenderSub::GetMwClassId(void) const {
    return TMNF_CLASS_CPlugBitmapRenderSub;
}

int CPlugBitmapRenderSub::MwIsKindOf(unsigned long classId) const {
    return classId == TMNF_CLASS_CPlugBitmapRenderSub ||
           CPlugBitmapRender::MwIsKindOf(classId);
}

CPlugBitmapRenderCubeMap::~CPlugBitmapRenderCubeMap(void) = default;

unsigned long CPlugBitmapRenderCubeMap::GetMwClassId(void) const {
    return TMNF_CLASS_CPlugBitmapRenderCubeMap;
}

int CPlugBitmapRenderCubeMap::MwIsKindOf(unsigned long classId) const {
    return classId == TMNF_CLASS_CPlugBitmapRenderCubeMap ||
           CPlugBitmapRender::MwIsKindOf(classId);
}

void CPlugBitmapRenderCubeMap::CleanRenderCache(void) {
    cachedCaptureBounds_.reset();
}

bool CPlugBitmapRenderCubeMap::HasCachedCaptureBounds(void) const {
    return cachedCaptureBounds_.has_value();
}
