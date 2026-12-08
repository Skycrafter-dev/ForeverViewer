#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <vector>

#include "engine/core/gx_color.h"
#include "engine/resources/plug_file.h"
#include "engine/rendering/plug_image_pixels.h"
#include "engine/rendering/plug_image_layout.h"
class CPlugBitmap;
struct CClassicArchive;
struct GmNat3;

enum EPlugVideoTimer : unsigned long {
    EPlugVideoTimer_Default = 0ul,
    EPlugVideoTimer_Game = 1ul,
};

struct SGxPixRect {
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
};

struct SPlugPixelDirtyFormat {
    unsigned long bytesPerPixel = 0ul;
    std::array<bool, 4> channelPresent{};
};

struct CPlugFileImg : CPlugFile {
    enum EFormat : unsigned long {
        EFormat_Alpha8,
        EFormat_RGB8,
        EFormat_BGRA8,
        EFormat_PackedColor16,
        EFormat_Native,
    };

    enum ENonPowOfTwo : unsigned long {
        ENonPowOfTwo_Unsupported = 0ul,
        ENonPowOfTwo_Conditional = 1ul,
        ENonPowOfTwo_Supported = 2ul,
    };

    struct SDesc {
        unsigned long width = 0ul;
        unsigned long height = 1ul;
        unsigned long depth = 1ul;
        EFormat format = EFormat_RGB8;
    };

    static ENonPowOfTwo s_NonPowOfTwoSupport;
    static unsigned long s_EnableLoadTexels;

    CPlugFileImg(void);
    ~CPlugFileImg(void) override;
    CPlugFileImg(const CPlugFileImg &) = delete;
    CPlugFileImg &operator=(const CPlugFileImg &) = delete;

    virtual int ReGenerate(void);
    int CreateDefaultWhenImportFailed(void) override;
    unsigned long ComputeNbMipMapLevel(void) const;
    int ReGenerateForceTexelLoading(void);
    int IsInSystemMemory(void) const;
    unsigned char *GetPixel(unsigned long x, unsigned long y) const;
    unsigned char *GetFaceLevel(u32 face, u32 level, u32 *byteCount = nullptr, GmNat3 *extent = nullptr) const;
    unsigned char *GetPixelMip(u32 x, u32 y, u32 level, u32 face) const;
    unsigned char *GetWrappedPixel(std::int32_t x, std::int32_t y, u32 face) const;
    unsigned long GetDepth(void) const;
    unsigned long GetByteSizePerComp(void) const;
    void DeletePixels(void);
    void AddAlpha_BGRA(unsigned char alpha);
    void Force1stPixelAlpha0(void);
    void ForceBorders_BGRA(
            GxBGRAColor &color,
            int hasSourceColor,
            int addAlpha,
            unsigned long borderWidth);

    unsigned long Width(void) const;
    unsigned long Height(void) const;
    unsigned long Depth(void) const;
    unsigned long BytesPerPixel(void) const;
    unsigned long PixelCount(void) const;
    unsigned long RowByteCount(void) const;
    EFormat Format(void) const;
    bool IsGeneratedImage(void) const;
    bool HasGeneratedMipData(void) const;
    bool HasAutomaticMipSource(void) const;
    bool HasEmbeddedMipSource(void) const;
    bool IsCubeMap(void) const;
    bool IsTwoBytePackedColor(void) const;
    CPlugBitmap *BitmapOwner(void) const;
    const std::vector<unsigned char> &PixelBytes(void) const;
    const PlugImageLayout &NativeLayout(void) const;
    u32 PixelDataByteSize(void) const;
    unsigned char *PixelData(void) const;
    void *AllocatePixels(void);
    void SetPixels(
            const SDesc &description,
            unsigned char *pixels,
            unsigned long byteCount);
    void AssignPixels(
            unsigned long width,
            unsigned long height,
            unsigned long depth,
            EFormat format,
            std::vector<unsigned char> pixels);

protected:
    void FinishGeneratedPixels(void);
    void SetNativeLayout(const PlugImageLayout &layout);
    void AssignNativePixels(const PlugImageLayout &layout, std::vector<unsigned char> pixels);
    void UpdatePixelDataByteSize(void);
    PlugImageLayout nativeLayout_;

private:
    friend class CPlugBitmap;

    static unsigned long FormatByteCount(EFormat format);

    mutable PlugImagePixels pixels_;
    u32 pixelDataByteSize_ = 0u;
    CPlugBitmap *bitmapOwner_ = nullptr;
};

struct CPlugFileVideo : CPlugFileImg {
    CPlugFileVideo(void);
    ~CPlugFileVideo(void) override;
    int ReGenerate(void) override;
    virtual void Play(
            EPlugVideoTimer timerMode,
            int restart,
            unsigned long frameIndex);
    virtual void UpdateVideoTexture(
            CPlugBitmap *bitmap,
            SGxPixRect *dirtyRect,
            const SPlugPixelDirtyFormat &dirtyFormat,
            unsigned char *pixels,
            unsigned long byteCount);
    void AutoInitBitmap(CPlugBitmap *bitmap);
    CPlugBitmap *ActiveBitmap(void) const;

private:
    friend class CPlugBitmap;
    CPlugBitmap *activeBitmap_ = nullptr;
};

struct CPlugFileTga : CPlugFileImg {
    bool ImportFromMemory(const unsigned char *bytes, std::size_t byteCount);
    int ImportFromBuffer(CClassicBuffer &buffer) override;
};

struct CPlugFileDds : CPlugFileImg {
    int ImportFromBuffer(CClassicBuffer &buffer) override;
    int CreateDefaultWhenImportFailed(void) override;
};

struct CPlugFileBink : CPlugFileVideo {
};

struct CPlugFileGen : CPlugFileImg {
    CPlugFileGen(void);
    ~CPlugFileGen(void) override;
    int ReGenerate(void) override;
    void GenChecker(unsigned long checkerIndex);
    void GenLightMap(u32 width, u32 height);
    void GenPlain(std::array<float, 4> color, u32 width, u32 height, u32 components);
    void GenCubeNormals(u32 size, u32 components,
                        std::array<float, 4> low = {0.0f, 0.0f, 0.0f, 1.0f},
                        std::array<float, 4> high = {1.0f, 1.0f, 1.0f, 1.0f});
    void GenSpecular(u32 size, float exponent);
    void GenSpecularCube(u32 size, float exponent);
    void GenCubeInvHemi(u32 size);
    void GenVolumeRotate(u32 width, u32 height, u32 depth, u32 argument);
    void GenPixels(u32 width, u32 height, u32 components, u32 format, u32 mipLevels);
    void GenRender(u32 width, u32 height, u32 components);
    void GenRenderCube(u32 size, u32 components);
    void GenRenderF(u32 width, u32 height, u32 components);
    void GenRenderCubeF(u32 size, u32 components);
    void GenDepth(u32 width, u32 height);
    void GenDepthCube(u32 size);
    void GenUnalloc(u32 width, u32 height, u32 format, u32 components, u32 mipLevels);
    bool Archive(CClassicArchive &archive);
    std::optional<u32> GeneratorKind(void) const;
    const std::vector<u32> &IntegerParameters(void) const;
    const std::vector<std::array<float, 4>> &VectorParameters(void) const;
    const std::vector<float> &FloatParameters(void) const;

private:
    void AssignCheckerPixels(u32 width, u32 height, u32 components, std::vector<unsigned char> pixels);
    void GenTarget(u32 kind, std::vector<u32> parameters, u32 width, u32 height, u32 mask, u32 flags);
    std::optional<u32> generatorKind_;
    std::vector<u32> integerParameters_;
    std::vector<std::array<float, 4>> vectorParameters_;
    std::vector<float> floatParameters_;
};
