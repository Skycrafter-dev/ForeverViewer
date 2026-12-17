#pragma once

#include <array>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "engine/core/engine_types.h"
#include "engine/core/gm_types.h"
#include "engine/core/gx_color.h"
#include "engine/core/mw_id.h"
#include "engine/rendering/plug.h"
#include "engine/resources/plug_gpu_fx.h"
class CPlugBitmap;
class CPlugBitmapRender;
class CPlugBitmapRenderScene3d;
struct CPlugMaterialCustom;
class CPlugShader;
class CPlugFileGPU;
class CFuncShader;
class CFuncShaderLayerUV;
struct CFuncShaderProxy;
class MaterialRenderDefinition;
class CWorldShaderSamplerCache;
struct CSystemFid;
struct CSystemPackDesc;
namespace TmnfFormat {
struct ShaderRequirementArchiveCodec;
struct ShaderNodeArchiveCodec;
struct ShaderPassArchiveCodec;
struct BitmapSamplerArchiveCodec;
}

class CPlugBitmapSampler : public CPlug {
public:
    CPlugBitmapSampler(void);
    ~CPlugBitmapSampler(void) override;
    CPlugShader *Shader(void) const;
    CPlugBitmap *Bitmap(void) const;
    const CMwId &SamplerName(void) const;
    void SetSamplerName(const CMwId &name);
    void SetBitmap(CPlugBitmap *bitmap);
    void SetDefaultProperties(void);
    void CopyFromBitmapSampler(const CPlugBitmapSampler &other);
    void SetFiltering(u32 filtering);
    void SetMipMapLodBias(float bias);
    void SetTreeMipLodBiasStartZ(float start);
    void SetMaxMipLevel(u32 level);
    void SetTexAddress(u32 u, u32 v, u32 w);
    void SetTexAddressU(u32 u);
    void SetTexAddressV(u32 v);
    void SetTexAddressW(u32 w);
    void SetBorderColorSM3(GxBGRAColor color);
    bool IsBorderColorUsed(void) const;
    void SetUseBitmapDefaults(bool enabled);
    void ApplyBitmapDefaults(void);
    void CheckNonPow2Requirements(void);
    virtual void OnBitmapDirty(void);
    void OnNodLoaded(void) override;
    void ApplyFidParameters(
            const CSystemFidParameters *currentParameters,
            CSystemFidParameters *collectedParameters,
            CFastBuffer<SManuallyLoadedFid> &manuallyLoadedFids) override;
    u32 SamplerFlags(void) const;
    GxBGRAColor BorderColor(void) const;
    float MipMapLodBias(void) const;

protected:
    friend class CPlugShaderApply;
    friend struct TmnfFormat::BitmapSamplerArchiveCodec;
    void DirtyShader(void);
    CPlugShader *shader_ = nullptr;
    CMwNodRef<CPlugBitmap> bitmap_;
    CMwId samplerName_;
    u32 samplerFlags_ = 0x605u;
    GxBGRAColor borderColor_{};
    float mipMapLodBias_ = 0.0f;
};

class CPlugBitmapAddress : public CPlugBitmapSampler {
public:
    CPlugBitmapAddress(void);
    ~CPlugBitmapAddress(void) override;

    void CreateBitmapAddress(
            CPlugShader *shader,
            CPlugBitmap *bitmap,
            unsigned long textureCoordinateSet);
    CSystemFid *ImageFid(void) const;
    void SetDefaultProperties(void);

    void SetBumpEnvironmentScale(float scale);
    float BumpEnvironmentScale(void) const;
    void SetTexCoordIndex(unsigned long textureCoordinateSet);
    unsigned long TextureCoordinateSet(void) const;
    void SetGenerateUV(u32 mode, bool local);
    u32 UvState(void) const;
    void Force3Components(bool enabled);
    void SetSkipAuto_m11_01(bool enabled);
    void EnableTexCoordTransfo(bool enabled, bool twoDimensional);
    void CopyFromBitmapAddress(const CPlugBitmapAddress &other);
    virtual bool NeedTexCoord(void) const;
    void SetUseBitmapTcScale(bool enabled);
    void ApplyBitmapTcScale(void);
    void OnBitmapDirty(void) override;
    const std::optional<std::array<float, 6>> &TexCoordTransfo(void) const;
    const std::optional<std::array<float, 16>> &TexCoordMatrix(void) const;

protected:
    friend class CFuncShaderLayerUV;
    friend struct TmnfFormat::BitmapSamplerArchiveCodec;
    float bumpEnvironmentScale_ = 1.0f;
    u32 uvState_ = 0xf8000u;
    std::optional<std::array<float, 6>> texCoordTransfo_;
    std::optional<std::array<float, 16>> texCoordMatrix_;
};

class CPlugBitmapApply : public CPlugBitmapAddress {
public:
    void CreateBitmapApply(CPlugShader *shader, CPlugBitmap *bitmap,
                          u32 coordinate, u32 operation, u32 argument);
    void SetTexOp(u32 operation);
    void SetTexInput(u32 input);
    void SetTexArg(u32 argument);
    void SetTexOutput(u32 output);
    void CopyFromBitmapApply(const CPlugBitmapApply &other);
    bool NeedTexCoord(void) const override;
    u32 TextureOperation(void) const;

protected:
    friend struct TmnfFormat::BitmapSamplerArchiveCodec;
    u32 textureOperation_ = 1u;
};

class CPlugShaderPass : public CPlug {
public:
    using SLoadFx = PlugGpuLoadFx;
    struct SArchivedPipeline : PlugGpuFxState {
        CSystemFid *source = nullptr;
    };
    CPlugShaderPass(void);
    ~CPlugShaderPass(void) override;

    void AttachShader(CPlugShader *shader, unsigned long passIndex);
    void DetachShader(void);
    CPlugShader *Shader(void) const;
    void AddBitmapAddress(CPlugBitmapAddress *address);
    void RemoveBitmapAddress(CPlugBitmapAddress *address);
    const CPlugBitmapAddress *FirstBitmapAddress(void) const;
    CPlugBitmapAddress *FirstMutableBitmapAddress(void);
    bool SetFileGpu(unsigned long pipeline, CPlugFileGPU *gpu, std::string *error = nullptr);
    CPlugFileGPU *FileGpu(unsigned long pipeline) const;
    PlugGpuFxState &FxState(unsigned long pipeline);
    const PlugGpuFxState &FxState(unsigned long pipeline) const;
    PlugGpuFxUpdate FxValueUpdateFromGpu(unsigned long pipeline);
    CPlugFileGPU *LoadFileGpuWithParams(
            CSystemFid *source, const std::vector<CMwId> *additionalSkips = nullptr);
    void LoadGpuFromFiles(const std::vector<CMwId> *additionalSkips = nullptr);
    void ApplyFidParamGpuFxs(unsigned long pipeline);
    void OnNodLoaded(void) override;
    void ApplyFidParameters(
            const CSystemFidParameters *currentParameters,
            CSystemFidParameters *collectedParameters,
            CFastBuffer<SManuallyLoadedFid> &manuallyLoadedFids) override;
    void SetSourceFid(unsigned long pipeline, CSystemFid *source);
    CSystemFid *SourceFid(unsigned long pipeline) const;
    void SetSamplerSkips(std::vector<CMwId> skips);
    void MwReceiveMessage(u32 *message, CMwNod *sender, u32 *data) override;

private:
    friend struct TmnfFormat::ShaderPassArchiveCodec;
    CPlugShader *shader_ = nullptr;
    unsigned long passIndex_ = 0ul;
    std::vector<CMwNodRef<CPlugBitmapAddress>> bitmapAddresses_;
    u32 archivedRenderState_ = 1u;
    std::array<SArchivedPipeline, 2u> archivedPipelines_;
    std::array<CMwNodRef<CPlugFileGPU>, 2u> gpu_;
    std::vector<CMwId> archivedSamplerSkips_;
    struct SGpuFxParameters;
    std::unique_ptr<SGpuFxParameters> gpuFxParameters_;
};

class CPlugShader : public CPlug {
public:
    struct SRequirement {
        unsigned long TextureCoordinateCount(void) const;
        void SetTextureCoordinateCount(unsigned long count);

        bool RequiresVertexNormal(void) const;
        void SetRequiresVertexNormal(bool required);
        bool RequiresVertexColor(void) const;
        void SetRequiresVertexColor(bool required);
        bool RequiresFirstTangent(void) const;
        void SetRequiresFirstTangent(bool required);
        bool RequiresSecondTangent(void) const;
        void SetRequiresSecondTangent(bool required);
        u32 GeometryDeclarations(void) const;
        void SetGeometryDeclarations(u32 declarations);
        // The serialized render-state words (CPlugShader +0x1c, +0x20).
        u32 RenderStateWord(u32 index) const { return renderStateWords_[index & 1u]; }

        bool operator==(const SRequirement &other) const;
        bool operator!=(const SRequirement &other) const;
        bool HasSameRenderState(const SRequirement &other) const;

    private:
        friend class CPlugShader;
        friend class CPlugShaderApply;
        friend struct TmnfFormat::ShaderRequirementArchiveCodec;

        std::array<u32, 2u> renderStateWords_{};
        // Derived vertex declarations are not part of the serialized SRequirement.
        u32 geometryDeclarations_ = 0x40u;
    };

    CPlugShader(void);
    CPlugShader(const CPlugShader &other);
    CPlugShader &operator=(const CPlugShader &other);
    ~CPlugShader(void) override;

    SRequirement &Requirement(void);
    const SRequirement &Requirement(void) const;
    void AddPass(CPlugShaderPass *pass);
    unsigned long GetPassToRenderCount(void) const;
    const CPlugShaderPass *GetPassToRender(unsigned long index) const;
    bool HasCustomShaders() const;
    CPlugShader *CustomShader(u32 renderPath) const;
    u32 CustomShaderCreationMask() const;
    void ShaderCustomCreate(u32 renderPath, CSystemFid *renderPathShader = nullptr);
    struct SWorldRenderContext;
    // Static world geometry: the native skinned-provider reload is separate.
    bool PrepareWorldShader(const SWorldRenderContext &context, bool shadowCaster,
                            CPlugShader *&selected, std::string *error = nullptr);
    virtual void CheckGeometryRequirement(void);
    virtual void ComputeRequireAlphaBlending(void);
    virtual std::array<u32, 2> Blending(void) const;
    void OnNodLoaded(void) override;
    virtual u32 GetBitmapAdrToRenderCount(void) const;
    virtual CPlugBitmapAddress *GetBitmapAdrToRenderFromId(u32 index);
    virtual bool GetLayerName(u32 index, CFastString &name);
    u32 FindLayerIndexByName(const CMwId &name);
    u32 FindLayerIndexByName(const CFastString &name);
    void SetFuncShader(CFuncShader *function);
    CFuncShader *GetFuncShader(void) const;
    void RemovePasses(void);
    u32 RequiredTexCoordCount(void) const;
    bool RequiresVertexNormal(void) const;
    bool RequiresVertexColor(void) const;
    bool RequiresFirstTangent(void) const;
    bool RequiresSecondTangent(void) const;
    bool RequiresShadowTexCoords(void) const;
    bool RequiresLightTexCoords(void) const;
    bool RequiresGeneratedTexCoords(void) const;
    virtual u32 GetRenderBeforeCount(void) const;
    virtual CPlugBitmapAddress *GetRenderBeforeAt(u32 index);
    int RenderBeforeEntryMatchesPackDesc(
            u32 index,
            const CSystemPackDesc &packDesc) const;
    void SetDirty(int dirty, int visionDirty);
    bool IsDirty(void) const;
    bool IsVisionDirty(void) const;
    void ApplyFidParameters(
            const CSystemFidParameters *currentParameters,
            CSystemFidParameters *collectedParameters,
            CFastBuffer<SManuallyLoadedFid> &manuallyLoadedFids) override;
    bool ParamId_CanParameterize(const CMwId &parameter) const;
    bool ParamId_CanShadow(void) const;
    bool ParamId_CanShadowMask(void) const;
    bool ParamId_CanProject(void) const;
    void SetArchiveFlags(u32 flags);
    u32 ArchiveFlags(void) const;
    void SetVisibleId(u32 visibleId);
    u32 VisibleId(void) const;
    void SetReplayRenderDefinition(const MaterialRenderDefinition &definition);
    // The same, sharing the definition (its material's) instead of copying it.
    void SetReplayRenderDefinition(std::shared_ptr<const MaterialRenderDefinition> definition);
    const MaterialRenderDefinition *ReplayRenderDefinition(void) const;
    CPlugBitmapRender *FindBitmapRenderByClassId(
            unsigned long classId,
            CPlugBitmap **outBitmap,
            CPlugBitmapAddress **outAddress);
private:
    friend struct TmnfFormat::ShaderNodeArchiveCodec;
    friend class CPlugShaderApply;
    const CPlugBitmapAddress *RenderBeforeAddress(u32 index) const;

    struct SPass {
        SPass() = default;
        explicit SPass(CPlugShaderPass *pass) : reference(pass) {}
        SPass(const SPass &other);
        SPass &operator=(const SPass &other);
        SPass(SPass &&) noexcept = default;
        SPass &operator=(SPass &&) noexcept = default;
        CPlugShaderPass *Get() const { return owned ? owned.get() : reference.Get(); }
        CPlugShaderPass *operator->() const { return Get(); }
        CMwNodRef<CPlugShaderPass> reference;
        std::unique_ptr<CPlugShaderPass> owned;
    };
    void ClearPasses(bool detachOwned);
    bool HasOwnedPasses() const;
    struct SShaderCustom {
        ~SShaderCustom();
        bool IsEmpty() const;
        u32 creationMask = UINT32_MAX;
        // Intrusive references retain their raw slots throughout destruction.
        std::array<CPlugShader *, 6> shaders{};
    };
    void ClearCustomShaders();

    SRequirement requirement_;
    std::vector<SPass> passes_;
    bool archivePassOwnership_ = false;
    std::unique_ptr<CFuncShaderProxy> functionProxy_;
    u32 archiveFlags_ = 0u;
    u32 visibleId_ = 1u;
    std::unique_ptr<SShaderCustom> customShaders_;
    std::shared_ptr<const MaterialRenderDefinition> replayRenderDefinition_;
};

class CPlugShaderGeneric : public CPlugShader {
public:
    struct SMaterial {
        GmVec3 classicLighting{1.0f, 1.0f, 1.0f};
        GmVec4 diffuseColor{1.0f, 1.0f, 1.0f, 1.0f};
        GmVec3 ambientColor{1.0f, 1.0f, 1.0f};
        float lightPower = 20.0f;
        GmVec3 emissiveColor{1.0f, 1.0f, 1.0f};
        GmVec3 extraColor{0.0f, 0.0f, 0.0f};
        GmVec4 finalColor{1.0f, 1.0f, 1.0f, 1.0f};
    };

    CPlugShaderGeneric(void);
    ~CPlugShaderGeneric(void) override;
    void SetMaterial(const SMaterial &material);
    const SMaterial &Material(void) const;
    u32 MaterialFlags(void) const;
    void SetEmissive(int enabled, const GmVec3 &color, int fromVertexColor);
    void CheckGeometryRequirement(void) override;
    bool ParamId_CanPreLightV(void) const;
    void ApplyFidParameters(
            const CSystemFidParameters *currentParameters,
            CSystemFidParameters *collectedParameters,
            CFastBuffer<SManuallyLoadedFid> &manuallyLoadedFids) override;

private:
    friend struct TmnfFormat::ShaderNodeArchiveCodec;
    SMaterial material_;
    u32 archivedMaterialFlags_ = 5u;
};

struct CPlugShader::SWorldRenderContext {
    std::array<CPlugShader *, 4> overrides{};
    std::function<CPlugShader *(CPlugShader *, std::uintptr_t)> callback;
    std::uintptr_t callbackArgument = 0;
    bool shadowCastersOnly = false;
    std::int32_t renderPath = -1;
    bool requireCustom = false;
    CPlugShader *vertexProgramOverride = nullptr;
    bool inheritEmissive = false;
    u32 alphaSamplerIndex = UINT32_MAX;
    CSystemFid *renderPathShader = nullptr;
    // CVisionViewportDx9::ShaderTweakSamplerGet owns the specialized cache.
    std::function<CPlugShader *(CPlugShader *, u32, CPlugShader *, u32)> tweakSampler;
    CWorldShaderSamplerCache *samplerCache = nullptr;
};

class CPlugShaderApply : public CPlugShaderGeneric {
public:
    class ShadowQualityScope {
    public:
        explicit ShadowQualityScope(u32 quality);
        ~ShadowQualityScope();
        ShadowQualityScope(const ShadowQualityScope &) = delete;
        ShadowQualityScope &operator=(const ShadowQualityScope &) = delete;
    private:
        u32 quality_;
        const u32 *previous_;
    };
    static u32 ShadowQuality();
    CPlugShaderApply(void);
    ~CPlugShaderApply(void) override;
    static CMwNod *MwNewCPlugShaderApply(void);
    virtual void RemoveLayers(void);
    CPlugBitmapApply *AddTextureApply(CPlugBitmap *bitmap, u32 operation, u32 coordinate);
    void RemoveTextureApplyAt(u32 index);
    void RemoveTextureApplys(void);
    CPlugBitmapApply *GetLayer(u32 index) const;
    CPlugBitmapApply *GetTextureApplyOutputAlpha(void) const;
    void OnNodLoaded(void) override;
    void ComputeRequireAlphaBlending(void) override;
    std::array<u32, 2> Blending(void) const override;
    void SetBlending(u32 source, u32 destination);
    void SetBlendOpPC2(u32 operation);
    void SetAlphaCmpPass(u32 comparison, unsigned char reference);
    void SetApplyField2(u32 fields);
    const std::array<u32, 2u> &ApplyFields() const { return archivedApplyFields_; }
    void SetBlendFromOpacityMap(bool enabled);
    void BlendFromOpacityMapUpdate(void);
    void ApplyFidParameters(
            const CSystemFidParameters *currentParameters,
            CSystemFidParameters *collectedParameters,
            CFastBuffer<SManuallyLoadedFid> &manuallyLoadedFids) override;
    // Live native graphics setting, independent of a GPU's compilation snapshot.
    static u32 s_ShadowQuality;
    u32 GetBitmapAdrToRenderCount(void) const override;
    CPlugBitmapAddress *GetBitmapAdrToRenderFromId(u32 index) override;
    u32 GetRenderBeforeCount(void) const override;
    CPlugBitmapAddress *GetRenderBeforeAt(u32 index) override;

    float DefaultApplyValue(void) const;
    unsigned char PrimaryAlphaReference(void) const;
    unsigned char SecondaryAlphaReference(void) const;
    GxBGRAColor TextureOperationConstant(void) const;

private:
    friend struct TmnfFormat::ShaderNodeArchiveCodec;
    CMwNodRef<CPlugBitmap> defaultBitmap_;
    std::vector<std::unique_ptr<CPlugBitmapApply>> layers_;
    std::array<u32, 2u> archivedApplyFields_{0x06000001u, 0x007f007fu};
    float defaultApplyValue_ = 1.0f;
    bool enabled_ = true;
    unsigned char primaryAlphaReference_ = 0x7fu;
    unsigned char secondaryAlphaReference_ = 0x7fu;
    GxBGRAColor textureOperationConstant_{0x01010101u};
};
