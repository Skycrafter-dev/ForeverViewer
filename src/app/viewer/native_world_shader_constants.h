#pragma once

#include "app/viewer/native_authored_bindings.h"
#include "engine/rendering/native_frustum.h"
#include "engine/rendering/native_visual_transform.h"

namespace foreverviewer {

class NativeWorldFixedState;

// One light of the draw's corpus set (the selection ComputeCorpusLighted
// keeps, max 8 balls and 8 spots), in world space. A ball reads the first
// four fields; a spot all of them.
struct NativeWorldShaderLocalLight {
    float fade = 1.0f;
    std::array<float, 4> rgbInverseRadius2{};
    std::array<float, 3> position{};
    // Balls: radius squared; spots: 1 / (cos inner - cos outer).
    float positionW = 0.0f;
    std::array<float, 3> direction{};
    float cosOuter = 0.0f;
};

struct NativeWorldShaderLight {
    NativeVisualTransform::Pose world{};
    std::array<float, 3> rgb{}, doubleSidedRgb{};
    struct Flare {
        std::array<float, 3> baseRgb{};
        float parameter = 0.0f;
    };
    // Retained GxLight fields, distinct from the intensified RGB above.
    std::optional<Flare> flare;
};

struct NativeWorldShaderPlane {
    std::uint32_t kind = 2, flags = 0;
    bool isWater = true;
    NativeVisualTransform::Pose camera{};
    NativeFrustumMath::Values frustum{};
    NativeVisualTransform::Matrix projection{};
    std::array<float, 9> directionProjection{}, environmentProjection{};
};

struct NativeWorldShaderSampler {
    struct Image {
        std::uint32_t kind = 0, width = 0, height = 0;
    };
    std::uint32_t uvState = 0, flags = 0, bitmapFlags = 0, bitmapFlags54 = 0;
    std::optional<Image> image;
    std::optional<std::array<float, 6>> xy;
    std::optional<NativeWorldShaderPlane> plane;
    std::optional<NativeVisualTransform::Matrix> matrix;
    // Bitmap +20 is the source image; +72 is the allocated device image.
    std::optional<std::array<std::uint32_t, 2>> deviceImageSize;
    struct LightOcclusion {
        std::uint32_t renderKind = 0;
        NativeVisualTransform::Matrix projection{};
    };
    std::optional<LightOcclusion> lightOcclusion;
};

// Native retained draw state, not authored settings or a replacement weather
// model. In particular, modelView is the stored visual stack value, and source
// and device image dimensions are distinct. The scene/resource owner must
// supply these inputs after its light, fog, function and render-target updates.
struct NativeWorldShaderInputs {
    struct Bounds {
        std::array<float, 3> center{}, halfExtent{};
    };
    struct Mip {
        std::vector<float> farDepths;
        std::uint32_t level = 0;
        float depth = 0;
    };
    struct Material {
        std::uint32_t flags = 0;
        std::array<float, 4> diffuse{};
        std::array<float, 3> emissive{};
        std::array<float, 3> ambient{};
    };
    struct Fog {
        bool enabled = false;
        std::uint32_t mode = 0;
        float density = 0, end = 0, inverseSpan = 0;
        float heightScale = 0, heightTranslation = 0;
    };
    struct Rasterization {
        std::uint32_t texCoordCount = 0, declarationType = 0;
        std::optional<NativeVisualTransform::Pose> texCoordToRaster;
    };
    struct WaterPlane {
        std::array<float, 3> position{}, normal{};
        float fraction = 0;
    };
    struct WaterDepth {
        std::uint32_t bitmapKind = 0, renderKind = 0;
        float maximum = 0, offset = 0;
    };
    NativeVisualTransform::Pose world{}, modelView{}, worldToClouds{};
    NativeVisualTransform::Matrix projection{};
    std::optional<NativeVisualTransform::Matrix> screenProjection;
    std::array<float, 3> eye{}, time{};
    NativeFrustumMath::Values frustum{};
    bool orthographic = false, rebaseTerrain = false;
    std::uint32_t viewportFlags = 0;
    std::array<float, 4> ambient{}, cloudsMin{}, cloudsMax{}, prelightScale{}, turboRoulette{};
    float cloudsOpacityStart = 0;
    Fog fog;
    // Borrowed viewport state. When supplied, its retained height cache also
    // owns definition 111; an unwritten cache is not replaced with Fog defaults.
    const NativeWorldFixedState *fixedState = nullptr;
    std::vector<NativeWorldShaderLight> lights;
    std::vector<NativeWorldShaderLocalLight> balls, spots;
    // Whether balls and spots are the draw's corpus light set (not a draw
    // made without lights).
    bool localLights = false;
    std::optional<Bounds> bounds;
    std::optional<Mip> mip;
    std::optional<Material> material;
    std::optional<float> activeWaterHeight;
    Rasterization rasterization;
    std::optional<WaterPlane> activeWaterPlane;
    std::optional<WaterDepth> waterDepth;
    std::optional<std::array<float, 8>> lightGen;
    // The keeper's preceding-pass sampler count is added to the numeric GPU
    // usage. Late names must first undergo the GPU's retained resolution step.
    std::uint32_t precedingSamplers = 0;
    std::vector<NativeWorldShaderSampler> samplers;
    struct Shadow {
        std::uint32_t flags = 0;
        NativeVisualTransform::Matrix cameraProjection{};
    };
    std::array<std::optional<Shadow>, 4> shadows;
    std::uint32_t keeperFlags = 0, alphaReference = 0;
    std::optional<std::array<std::uint32_t, 2>> renderTargetSize, rasterSize;
    std::optional<std::array<float, 2>> shadowBias;
    std::optional<std::array<float, 3>> ambientOcclusionMidGray;
    std::optional<std::uint8_t> subVisualWeight;
    std::optional<float> underwaterBlend;
    std::array<float, 4> cameraZ01Custom{}, dayTime{}, localDayTime{};
    std::array<float, 2> prelightScaleTranslation{};
    std::array<float, 4> lightFromMapCameraToWhite{}, lightFromMapScaleADTranslationDA{};
};

// LoadContext (0096e300) and the world-material cases of GPU_LoadCstFloats
// (009b8ca0). Unimplemented constants and undefined native resource states
// fail without modifying the destination; they never become guessed uniforms.
class NativeWorldShaderConstants {
public:
    // Inputs must outlive this draw context and remain unchanged while in use.
    explicit NativeWorldShaderConstants(const NativeWorldShaderInputs &inputs);
    NativeWorldShaderConstants(NativeWorldShaderInputs &&) = delete;
    bool operator()(const NativeAuthoredValueRequest &request,
                    NativeAuthoredWords *destination, std::size_t count) const;
private:
    bool LocalLights(std::uint32_t definition, NativeAuthoredWords *destination, std::size_t count) const;
    bool Evaluate(std::uint32_t definition, std::uint32_t usage,
                  std::array<std::array<float, 4>, 4> &result) const;
    bool TextureProjection(std::uint32_t usage, NativeVisualTransform::Pose &result) const;
    bool PlaneProjection(bool reflection, NativeVisualTransform::Pose &result) const;
    const NativeWorldShaderSampler *Sampler(std::uint32_t usage) const;
    const NativeWorldShaderInputs &inputs_;
    NativeVisualTransform::Pose inverse_;
    NativeVisualTransform::Matrix visualProjection_;
    std::array<float, 3> eyeInVisual_;
};

} // namespace foreverviewer
