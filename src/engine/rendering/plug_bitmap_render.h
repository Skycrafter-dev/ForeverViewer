#pragma once

#include <array>
#include <optional>

#include "engine/core/gm_types.h"
#include "engine/rendering/native_planar_clear.h"
#include "engine/resources/plug_file.h"
struct CSystemFid;
class CPlugBitmap;
namespace TmnfFormat {
struct MaterialCustomShaderParameterArchiveCodec;
struct BitmapRenderArchiveCodec;
}

class SPlugVisibleFilter {
public:
    SPlugVisibleFilter(void) = default;
    SPlugVisibleFilter(std::uint32_t testedCategories,
                       std::uint32_t selectedCategories)
            : testedCategories_(testedCategories),
              selectedCategories_(selectedCategories) {}

    void SetDefaultValues(void);
    void ClearSelection(void);
    bool HasEquivalentSelection(const SPlugVisibleFilter &other) const;

private:
    friend struct TmnfFormat::MaterialCustomShaderParameterArchiveCodec;
    friend struct TmnfFormat::BitmapRenderArchiveCodec;
    friend class CPlugBitmapRender;

    std::uint32_t testedCategories_ = 0u;
    std::uint32_t selectedCategories_ = 0u;
};

class GmFrustum {
public:
    GmFrustum(void) = default;
    void SetFovY(float fovY, float ratioXY, float nearZ, float farZ);
    float HorizontalSlope(void) const;
    float VerticalSlope(void) const;
    float NearDistance(void) const;
    float FarDistance(void) const;

private:
    friend struct TmnfFormat::BitmapRenderArchiveCodec;
    u32 orthographic_ = 0u;
    std::array<float, 6> values_{};
};

class CPlugBitmapRender : public CPlug {
public:
    CPlugBitmapRender(void);
    ~CPlugBitmapRender(void) override;
    virtual void CleanRenderCache(void);
    virtual unsigned long GetMwClassId(void) const;
    virtual int MwIsKindOf(unsigned long classId) const;
    void OnNodLoaded(void) override;
    void BitmapClearSet(CPlugBitmap *bitmap, const GmVec2 &uv);
    int BitmapClearSetUV(const GmVec2 &uv);
    CPlugBitmap *ClearBitmap(void) const;
    u32 ClearColor(void) const;
    GmVec2 ClearUV(void) const;
    std::array<u32, 2> NativeFlags(void) const;
    u32 ShaderControl(void) const { return archiveControl_; }
    NativePlanarClear::State PreparePlanarClear(
            const NativePlanarClear::Context &context, bool reflection);

private:
    friend struct TmnfFormat::BitmapRenderArchiveCodec;
    friend class CPlugBitmapRenderWater;
    std::array<u32, 2> nativeFlags_{0x2e8007e2u, 0x00007800u};
    u32 clearColor_ = 0u;
    u32 archiveControl_ = 0u;
    u32 sampleCount_ = 1u;
    float renderDistance_ = 50.0f;
    SPlugVisibleFilter primaryFilter_;
    SPlugVisibleFilter secondaryFilter_;
    CMwNodRef<CMwNod> reference_;
    CMwNodRef<CPlugBitmap> clearBitmap_;
    GmVec2 clearUV_{};
};

class CPlugBitmapRenderCamera : public CPlugBitmapRender {
public:
    CPlugBitmapRenderCamera(void);
    ~CPlugBitmapRenderCamera(void) override;
    unsigned long GetMwClassId(void) const override;
    int MwIsKindOf(unsigned long classId) const override;

private:
    friend struct TmnfFormat::BitmapRenderArchiveCodec;
    u32 cameraFlags_ = 0u;
};

class CPlugBitmapRenderScene3d : public CPlugBitmapRenderCamera {
public:
    CPlugBitmapRenderScene3d(void);
    ~CPlugBitmapRenderScene3d(void) override;
    unsigned long GetMwClassId(void) const override;
    int MwIsKindOf(unsigned long classId) const override;
    CSystemFid *SourceFid(void) const;
    void SetSource(CMwNod *source);

private:
    CMwNodRef<CMwNod> source_;
};

class CPlugBitmapRenderWater : public CPlugBitmapRender {
public:
    CPlugBitmapRenderWater(void);
    ~CPlugBitmapRenderWater(void) override;
    unsigned long GetMwClassId(void) const override;
    int MwIsKindOf(unsigned long classId) const override;
    void OnNodLoaded(void) override;
    std::array<float, 2> FogDepthParameters(void) const { return {normalScaleY_, foamScale_}; }
    u32 WaterFlags(void) const { return waterFlags_; }

private:
    friend struct TmnfFormat::BitmapRenderArchiveCodec;
    GmIso4 cameraTransform_{};
    float minimumHeight_ = 0.0f;
    float waveStep_ = 0.05f;
    float heightOffset_ = 0.0f;
    float normalScaleX_ = 1.0f;
    float normalScaleY_ = 1.0f;
    float foamScale_ = 0.1f;
    float depthScale_ = 2.0f;
    GmFrustum frustum_;
    u32 waterFlags_ = 3u;
    std::array<CMwNodRef<CMwNod>, 2> references_;
};

class CPlugBitmapRenderHemisphere : public CPlugBitmapRender {
public:
    CPlugBitmapRenderHemisphere(void);
    ~CPlugBitmapRenderHemisphere(void) override;
    unsigned long GetMwClassId(void) const override;
    int MwIsKindOf(unsigned long classId) const override;

private:
    friend struct TmnfFormat::BitmapRenderArchiveCodec;
    u32 layout_ = 0u;
    float radius_ = 20.0f;
    float underBlend_ = 0.0f;
};

class CPlugBitmapRenderLightFromMap : public CPlugBitmapRender {
public:
    CPlugBitmapRenderLightFromMap(void);
    ~CPlugBitmapRenderLightFromMap(void) override;
    unsigned long GetMwClassId(void) const override;
    int MwIsKindOf(unsigned long classId) const override;

private:
    friend struct TmnfFormat::BitmapRenderArchiveCodec;
    // Chunk 0x09021001: the atlas grid bounds and the object Y, RGB,
    // ambient/diffuse and dynamic ranges.
    u32 minimumAtlasGrid_ = 0u, maximumAtlasGrid_ = 0u;
    std::array<float, 2> objectYRange_{}, rgbRange_{}, ambientDiffuseRange_{}, dynamicRange_{};
};

class CPlugBitmapRenderLightOcc : public CPlugBitmapRender {
public:
    unsigned long GetMwClassId(void) const override;
    int MwIsKindOf(unsigned long classId) const override;

private:
    friend struct TmnfFormat::BitmapRenderArchiveCodec;
    float projectionExtent_ = 30.0f;
    float underBlend_ = 0.3f;
    CMwNodRef<CMwNod> source_;
};

class CPlugBitmapRenderSub : public CPlugBitmapRender {
public:
    unsigned long GetMwClassId(void) const override;
    int MwIsKindOf(unsigned long classId) const override;

private:
    friend struct TmnfFormat::BitmapRenderArchiveCodec;
    CMwNodRef<CMwNod> source_;
};

class CPlugBitmapRenderCubeMap : public CPlugBitmapRender {
public:
    CPlugBitmapRenderCubeMap(void);
    ~CPlugBitmapRenderCubeMap(void) override;
    unsigned long GetMwClassId(void) const override;
    int MwIsKindOf(unsigned long classId) const override;
    void CleanRenderCache(void) override;
    bool HasCachedCaptureBounds(void) const;

private:
    friend struct TmnfFormat::BitmapRenderArchiveCodec;
    u32 faceCount_ = 6u;
    float nearPlane_ = 0.5f;
    float farPlane_ = 1000.0f;
    GmVec3 center_{0.0f, 0.0f, 0.0f};
    u32 cubeFlags_ = 0u;
    float upAxis_ = 1.0f;
    std::optional<GmVec3> cachedCaptureBounds_;
    CMwNodRef<CMwNod> reference_;
    float minimumExposure_ = 0.0f;
    float maximumExposure_ = 1.0f;
};
