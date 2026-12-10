#pragma once

#include <array>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "engine/core/engine_types.h"

struct MaterialRenderImageDefinition {
    struct MipLevel {
        std::uint16_t width = 0u;
        std::uint16_t height = 0u;
        std::vector<std::uint8_t> rgbaPixels;
        std::optional<bool> nativeBlendFromOpacityEligible;
    };

    std::string plainPath;
    std::string selectedPath;
    std::uint16_t width = 0u;
    std::uint16_t height = 0u;
    std::vector<std::uint8_t> rgbaPixels;
    std::vector<MipLevel> mipLevels;
    std::optional<bool> nativeBlendFromOpacityEligible;
    // The image file itself when its texels are not decoded here (then
    // rgbaPixels and the levels' pixels are empty; sizes are set):
    // 1 DDS, 2 TGA (EncodedTexture::Kind).
    std::shared_ptr<const std::vector<std::uint8_t>> encoded;
    std::uint8_t encodedKind = 0u;
};

struct MaterialRenderFileGenDefinition {
    u32 archivedVersion = 0u;
    u32 kind = 0u;
    std::vector<u32> integerParameters;
    std::vector<std::array<float, 4u>> vectorParameters;
    std::vector<float> floatParameters;
    std::string sourceName;
    std::vector<unsigned char> pixelBytes;
};

struct MaterialRenderHemisphereDefinition {
    u32 layout = 0u;
    float radius = 20.0f;
    float underBlend = 0.0f;
};

struct MaterialRenderLightFromMapDefinition {
    u32 minimumAtlasGrid = 2u;
    u32 maximumAtlasGrid = 16u;
    std::array<float, 2u> objectYRange{0.05f, 5.0f};
    std::array<float, 2u> rgbRange{0.0f, 1.0f};
    std::array<float, 2u> ambientDiffuseRange{0.0f, 1.0f};
    std::array<float, 2u> dynamicRange{0.0f, 1.0f};
    // CPlugBitmapRender's visible filters (chunk 0x09086003): the items' and
    // the shaders' (tested, selected) categories the capture draws.
    std::array<std::uint16_t, 4u> visibleFilters{824u, 0u, 824u, 0u};
};

struct MaterialRenderWaterDefinition {
    std::array<std::uint16_t, 4u> visibleFilters{824u, 0u, 824u, 0u};
    std::optional<u32> clearColor;
    std::string clearBitmapPlainPath;
    std::string clearBitmapImagePlainPath;
    u32 clearBitmapFlags4c = 0u;
    u32 clearBitmapFlags50 = 0u;
    std::array<float, 2u> clearBitmapUv{};
    std::array<float, 7u> frustum{};
    std::array<float, 12u> cameraTransform{};
    u32 flags = 3u;
    float minimumHeight = 0.0f;
    float waveStep = 0.05f;
    float normalScaleX = 1.0f;
    float normalScaleY = 1.0f;
};

struct MaterialRenderLightOccDefinition {
    float projectionExtent = 30.0f;
    float underBlend = 0.3f;
    std::string sourceBitmapPlainPath;
};

struct MaterialRenderBitmapDefinition {
    std::string samplerName;
    std::string plainPath;
    std::string selectedPath;
    std::string imagePlainPath;
    u32 bitmapClassId = 0u;
    u32 renderClassId = 0u;
    u32 archivedFlags4c = 0u;
    u32 archivedFlags50 = 0u;
    std::optional<u32> archivedFlags54;
    u32 archivedSamplerFlags = 0x605u;
    u32 archivedSamplerBorderColor = 0u;
    u32 archivedTextureOperation = 1u;
    float archivedMipMapLodBias = 0.0f;
    float archivedBitmapMipMapLodBias = 0.0f;
    float archivedBumpScale = 1.0f;
    float archivedBumpMipScale = 0.5f;
    u32 archivedBitmapBorderColor = 0u;
    float archivedMipMapLowerAlpha = 0.0f;
    std::vector<float> archivedMipAlphaFadeFactors;
    // CPlugBitmap +1c..+2c: U/V scale, U/V offset, rotation in degrees.
    std::array<float, 5u> archivedUvTransform{1.0f, 1.0f, 0.0f, 0.0f, 0.0f};
    std::optional<u32> shaderTextureApplyIndex;
    std::optional<u32> generatedUv;
    std::optional<u32> textureCoordinateIndex;
    std::optional<std::array<float, 6u>> textureCoordinateTransform;
    std::optional<std::array<float, 16u>> textureCoordinateMatrix;
    std::optional<MaterialRenderFileGenDefinition> fileGen;
    std::optional<MaterialRenderHemisphereDefinition> hemisphere;
    std::optional<MaterialRenderLightFromMapDefinition> lightFromMap;
    std::optional<MaterialRenderLightOccDefinition> lightOcc;
    std::optional<MaterialRenderWaterDefinition> water;
    std::optional<u32> cameraRenderFlags;
    std::optional<u32> cameraRenderPostFlags;
    std::optional<std::array<std::uint16_t, 4u>> cameraRenderVisibleFilters;
    std::shared_ptr<const MaterialRenderImageDefinition> image;
};

struct MaterialRenderShaderLoadDefinition {
    std::string name;
    std::array<u32, 4u> descriptorWords{};
};

struct MaterialRenderGpuFxParameterDefinition {
    std::string name;
    u32 componentCount = 0u;
    std::vector<std::array<float, 4u>> values;
};

struct MaterialRenderShaderUvFunctionDefinition {
    std::string sourcePlainPath;
    std::string selectedPath;
    bool hasLayerBinding = false;
    bool decoded = false;
    float period = 1.0f;
    float phase = 0.0f;
    u32 inputId = UINT32_MAX;
    std::string inputName;
    std::string layerName = "EnvMap";
    u32 signalFlags = 0u;
    std::array<float, 2u> base{};
    std::array<float, 2u> velocity{1.0f, 1.0f};
    std::array<float, 2u> scale{1.0f, 1.0f};
};

struct MaterialRenderShaderProgramDefinition {
    bool usesFileReference = false;
    std::string plainPath;
    std::string selectedPath;
    u32 classId = 0u;
    std::string source;
    std::optional<u32> outputAlphaTextureApplyIndex;
    std::vector<MaterialRenderShaderLoadDefinition> loads;
    std::vector<std::array<float, 4u>> values;
    std::vector<std::string> skippedSamplers;
};

struct MaterialRenderShaderPassDefinition {
    u32 renderState = 0u;
    std::vector<std::string> parameterIds;
    MaterialRenderShaderProgramDefinition vertexProgram;
    MaterialRenderShaderProgramDefinition pixelProgram;
};

// Ordered archive addresses, including slots without a decoded bitmap.
// A nonnull archive reference is not proof that its runtime image is ready.
// UV words are authored inputs, before the native chunk normalizes +0x30.
struct MaterialRenderTextureApplyDefinition {
    u32 classId = 0u;
    std::string samplerName;
    bool hasBitmapReference = false;
    u32 samplerFlags = 0x605u;
    u32 samplerBorderColor = 0u;
    u32 textureOperation = 1u;
    float mipMapLodBias = 0.0f;
    float archivedField2c = 1.0f;
    u32 generatedUv = 0u;
    u32 textureCoordinateIndex = 0u;
    std::optional<std::array<float, 6u>> textureCoordinateTransform;
    std::optional<std::array<float, 16u>> textureCoordinateMatrix;
};

struct MaterialRenderGenericMaterialDefinition {
    std::array<float, 21u> values{};
    u32 flags = 0u;
};

class MaterialRenderDefinition {
public:
    bool HasBitmapRenderWater(void) const;
    const std::string &MaterialPlainPath(void) const;
    const std::string &MaterialSelectedPath(void) const;
    const std::string &MaterialModelPlainPath(void) const;
    const std::string &MaterialModelSelectedPath(void) const;
    const std::string &ShaderPlainPath(void) const;
    const std::string &ShaderSelectedPath(void) const;
    const std::map<std::string, std::string> &ShaderBitmapParameters(void) const;
    const std::optional<std::array<u32, 5u>> &ShaderFlagsParameter(void) const;
    const std::vector<MaterialRenderBitmapDefinition> &Bitmaps(void) const;
    const std::vector<MaterialRenderShaderPassDefinition> &ShaderPasses(
            void) const;
    const std::vector<MaterialRenderShaderUvFunctionDefinition> &
    ShaderUvFunctions(void) const;
    u32 ShaderClassId(void) const;
    u32 ShaderRequirementFlags(void) const;
    const std::optional<u32> &EffectiveShaderRequirementFlags(void) const;
    std::optional<u32> EffectiveShaderRequirementFlagsForOpacity(
            bool formatEligible) const;
    u32 ShaderFlags(void) const;
    const std::optional<u32> &ShaderFillValueParameter(void) const;
    std::optional<u32> ShaderShadowReceiverGroupMask(void) const;
    bool ShaderTransTreeMipEnabled(void) const;
    u32 ShaderVisibleId(void) const;
    std::optional<u32> EffectiveShaderVisibleId(void) const;
    u32 ShaderRenderDeviceWord(void) const;
    const std::optional<std::vector<u32>> &ArchivedDeviceWords(void) const;
    u32 ShaderApplyField(void) const;
    u32 ShaderApplyField2(void) const;
    u32 ShaderTextureOperationConstant(void) const;
    const std::optional<u32> &ShaderTextureApplyCount(void) const;
    const std::vector<MaterialRenderTextureApplyDefinition> &
    ShaderTextureApplies(void) const;
    bool ShaderTextureApplySlotsComplete(void) const;
    bool ShaderPassesComplete(void) const;
    const std::optional<MaterialRenderGenericMaterialDefinition> &
    GenericMaterial(void) const;
    const MaterialRenderDefinition *NightVariant(void) const;
    bool ShaderDisabled(void) const;

    void SetMaterialPaths(std::string plainPath,
                          std::string selectedPath);
    void SetMaterialModelPaths(std::string plainPath,
                               std::string selectedPath);
    void SetShaderPaths(std::string plainPath,
                        std::string selectedPath);
    bool InheritShaderBitmapParameter(std::string samplerName,
                                      std::string bitmapPath);
    void InheritShaderFlagsParameter(std::array<u32, 5u> parameter);
    void SetShaderClassId(u32 classId);
    void SetShaderRequirementFlags(u32 flags);
    void SetShaderFlags(u32 flags);
    void SetShaderFillValueParameter(u32 value);
    void SetShaderVisibleId(u32 visibleId);
    void InheritShaderStateSnapshot(u32 requirementFlags, u32 shaderFlags);
    void InheritEffectiveShaderRequirementOverride(
            u32 controlFlags, u32 requirementFlags);
    void InheritShaderVisibleFilter(std::uint16_t mask, std::uint16_t value);
    void InheritShaderDepthBiasExtra(bool enabled);
    void InheritShaderTransTreeMip(bool enabled);
    void SetShaderRenderDeviceWord(u32 deviceWord);
    void SetArchivedDeviceWords(std::vector<u32> deviceWords);
    void SetShaderApplyState(u32 field, u32 field2,
                             u32 textureOperationConstant);
    void SetShaderTextureApplyMetadata(
            std::optional<u32> count, bool slotsComplete);
    void ReplaceShaderTextureApplies(
            std::vector<MaterialRenderTextureApplyDefinition> applies);
    void SetShaderPassesComplete(bool complete);
    void SetGenericMaterial(MaterialRenderGenericMaterialDefinition material);
    void SetNightVariant(MaterialRenderDefinition definition);
    void SetShaderDisabled(bool disabled);
    bool AppendBitmap(MaterialRenderBitmapDefinition bitmap);
    void ReplaceBitmaps(
            std::vector<MaterialRenderBitmapDefinition> bitmaps);
    void ReplaceShaderPasses(
            std::vector<MaterialRenderShaderPassDefinition> passes);
    void SetShaderGpuFxParameters(
            std::vector<MaterialRenderGpuFxParameterDefinition> parameters);
    void SetShaderSamplerSkipParameters(std::map<std::string, bool> parameters);
    void ReplaceShaderUvFunctions(
            std::vector<MaterialRenderShaderUvFunctionDefinition> functions);

private:
    void UpdateEffectiveShaderRequirementFlags(void);
    std::optional<u32> ComputeEffectiveShaderRequirementFlags(
            std::optional<bool> formatEligible) const;
    std::optional<const MaterialRenderBitmapDefinition *>
    OutputAlphaBitmap(void) const;

    std::string materialPlainPath_;
    std::string materialSelectedPath_;
    std::string materialModelPlainPath_;
    std::string materialModelSelectedPath_;
    std::string shaderPlainPath_;
    std::string shaderSelectedPath_;
    std::map<std::string, std::string> shaderBitmapParameters_;
    std::vector<MaterialRenderGpuFxParameterDefinition> shaderGpuFxParameters_;
    std::map<std::string, bool> shaderSamplerSkipParameters_;
    std::optional<std::array<u32, 5u>> shaderFlagsParameter_;
    std::vector<MaterialRenderBitmapDefinition> bitmaps_;
    std::vector<MaterialRenderShaderPassDefinition> shaderPasses_;
    std::vector<MaterialRenderShaderUvFunctionDefinition> shaderUvFunctions_;
    u32 shaderRequirementFlags_ = 0u;
    u32 shaderClassId_ = 0u;
    bool shaderRequirementFlagsDecoded_ = false;
    u32 shaderFlags_ = 0u;
    bool shaderFlagsDecoded_ = false;
    u32 shaderVisibleId_ = 1u;
    std::optional<std::array<u32, 2u>> shaderStateSnapshot_;
    std::optional<std::array<u32, 2u>> shaderRequirementOverride_;
    std::optional<u32> effectiveShaderRequirementFlags_;
    std::optional<std::array<std::uint16_t, 2u>> shaderVisibleFilter_;
    std::optional<bool> shaderDepthBiasExtra_;
    std::optional<bool> shaderTransTreeMip_;
    std::optional<u32> shaderFillValueParameter_;
    u32 shaderRenderDeviceWord_ = 0u;
    std::optional<std::vector<u32>> archivedDeviceWords_;
    u32 shaderApplyField_ = 0x06000001u;
    u32 shaderApplyField2_ = 0x007f007fu;
    u32 shaderTextureOperationConstant_ = 0x01010101u;
    std::optional<u32> shaderTextureApplyCount_;
    std::vector<MaterialRenderTextureApplyDefinition> shaderTextureApplies_;
    bool shaderTextureApplySlotsComplete_ = false;
    bool shaderPassesComplete_ = false;
    std::optional<MaterialRenderGenericMaterialDefinition> genericMaterial_;
    std::shared_ptr<const MaterialRenderDefinition> nightVariant_;
    bool shaderDisabled_ = false;
};

// CPlugFileGPUP +196 selects the texture apply used for automatic output
// alpha. A missing result means the compiled program class/source is not
// covered by the native mapping.
std::optional<u32> MaterialRenderOutputAlphaTextureApplyIndex(
        bool hasCompiledProgram, u32 classId, std::string_view source,
        bool sourceAvailable);

// Fresh PHlsl/VHlsl source discovery, before applying material parameters.
std::vector<std::string> MaterialRenderShaderSamplerDeclarations(
        u32 classId, std::string_view source);

std::optional<u32> MaterialRenderResolveOutputAlphaTextureApplyIndex(
        std::optional<u32> compiledIndex,
        std::optional<u32> textureApplyCount);
