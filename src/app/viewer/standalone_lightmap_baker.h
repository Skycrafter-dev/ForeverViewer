#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <forevervalidator/experimental/physics_sandbox_types.h>

#include "app/viewer/native_world_light_gather.h"
#include "app/viewer/native_world_mip_collection.h"
#include "app/viewer/native_world_object_culling.h"
#include "app/viewer/native_world_visibility.h"
#include "engine/rendering/native_visual_transform.h"

typedef struct VkBuffer_T *VkBuffer;

namespace foreverviewer {

namespace vk {
class Device;
enum class QueueKind : std::uint8_t;
}
class LightMapBakePasses;

struct StandaloneLightMapCubeLevel {
    std::uint32_t width = 0u;
    std::uint32_t height = 0u;
    std::vector<std::uint8_t> rgbaPixels;
};

struct StandaloneLightMapBakeOptions {
    std::uint32_t atlasSize = 0u;
    std::uint32_t lightMapCompute = 1u;
    // ComputeLighting selects the shadow dimensions from the render tile,
    // subject to the native viewport's memory/capability budget. Callers
    // provide that resolved size; 2048 retains standalone helper controls.
    std::uint32_t shadowMapSize = 2048u;
    std::array<float, 3u> sunDirection{0.0f, 1.0f, 0.0f};
    std::array<float, 3u> directionalColor{1.0f, 1.0f, 1.0f};
    // Native IsNight switches the cache from packed ambient/directional
    // masks to an additive RGB target. Its base pass samples this mood cube
    // for light-map receivers whose source shader has no CubeAmbient layer;
    // directional and static ball/spot lights are then added as color.
    bool ambientDirectionalAsRedGreen = true;
    std::array<std::vector<StandaloneLightMapCubeLevel>, 6u>
            rgbAmbientCubeFaces;
    // CHmsPackLightMap stores 256 as the requested ambient quality. The
    // installed CPlugPointsInSphereOpt resolves that request to its closest
    // authored pack (132 points in TMF). The vector below supplies that exact
    // resolved pack when available.
    std::uint32_t ambientSampleCount = 256u;
    std::vector<std::array<float, 3u>> ambientSamples;
    std::uint32_t directionalSampleCount = 64u;
    std::uint32_t pointLightSampleCount = 25u;
    float directionalHalfAngleDegrees = 0.75f;
    // For wide directional lights, native selects a dense archived sphere
    // pack and retains the points inside the light's spherical cap.
    std::uint32_t directionalSphereMaximumCount = 0u;
    std::vector<std::array<float, 3u>> directionalSphereSamples;
    float ambientPower = 1.0f;
    float directionalPower = 1.0f;
    std::uint32_t gutterTexelCount = 8u;
    std::uint32_t threadCount = 0u;
    // Above 1, frames every 2048-square shadow map this many times wider
    // than the scene: coarser shadow texels for a small scene, which would
    // otherwise fill each map at a few centimetres per texel, and a bake up
    // to the square of it faster. 1 is native.
    float shadowExtentScale = 1.0f;

    // GPU bake (BakeStandaloneLightMapGpu) only. The bake owns its command
    // pool, buffers and images and waits on its own fences; it never waits
    // for the device to idle. It submits through device->Submit(queue);
    // shadow maps are rasterized, so a queue without graphics (a dedicated
    // compute family) falls back to the graphics queue. 0 is Graphics.
    vk::Device *device = nullptr;
    vk::QueueKind queue = static_cast<vk::QueueKind>(0);
    // Checked between submissions; a set flag ends the bake with diagnostic
    // "cancelled".
    const std::atomic<bool> *cancel = nullptr;
    // Called between submissions with the completed fraction (0..1).
    std::function<void(float)> progress;
    // Upper bound on GPU time per submission when other work shares the
    // queue; 0 submits without splitting.
    float gpuChunkMs = 0.0f;
    // Leave the final atlas on the GPU (result.gpuAtlas) instead of reading
    // it back into result.rgbaPixels.
    bool keepAtlasOnGpu = false;
    // Optional synchronous pass executor. It is called only by the bake's
    // owning thread, never by ParallelExecutor workers; nullptr is reference.
    LightMapBakePasses *passes = nullptr;
};

struct StandaloneLightMapBakeStatistics {
    std::uint64_t receiverTriangles = 0u;
    std::uint64_t occluderTriangles = 0u;
    std::uint64_t coveredTexels = 0u;
    std::uint64_t dilatedTexels = 0u;
    std::uint64_t tracedRays = 0u;
    std::uint64_t blockedRays = 0u;
    double rasterSeconds = 0.0;
    double traceSeconds = 0.0;
};

// A GPU bake's final atlas left on its device (keepAtlasOnGpu): uint32
// RGBA8 per texel, rows bottom first, in a STORAGE_BUFFER | TRANSFER_SRC
// buffer. The bake's submissions have completed and end with a barrier
// that makes its writes visible to shader and transfer reads on the same
// queue. Destroying the object frees the buffer.
struct StandaloneLightMapGpuAtlas {
    virtual ~StandaloneLightMapGpuAtlas() = default;
    VkBuffer atlas = nullptr;
    std::uint64_t bytes = 0u;
    // The queue family the bake ran on (its last writes).
    std::uint32_t queueFamily = 0u;
};

struct StandaloneLightMapBakeResult {
    std::vector<std::array<float, 4u>> instanceMappings;
    // Bottom row first, matching glTexImage2D's unpack convention.
    std::vector<std::uint8_t> rgbaPixels;
    // One byte per atlas texel; nonzero only for authored receiver coverage,
    // before the native repeated gutter pass.
    std::vector<std::uint8_t> coverageMask;
    StandaloneLightMapBakeStatistics statistics;
    // "cpu" or "vk-<version>-<vendorID>:<deviceID>"; GPU bits are
    // deterministic for one device and driver but differ from the CPU bake.
    std::string backend;
    std::shared_ptr<StandaloneLightMapGpuAtlas> gpuAtlas;
};

std::uint32_t StandaloneLightMapAmbientSampleCount(
        std::uint32_t lightMapCompute);

std::vector<std::array<float, 4u>> BuildPreLightMappings(
        const forevervalidator::experimental::PhysicsSandboxRenderScene &scene,
        std::uint32_t atlasSize);

std::vector<std::uint32_t> NativeVpackerPackedInstanceIndices(
        const forevervalidator::experimental::PhysicsSandboxRenderScene &scene);

struct NativeVpackerPackedFrame {
    NativeVisualTransform::Pose location{};
    std::vector<NativeVisualTransform::Pose> sourceTransforms;
};

struct NativeVpackerPackedPrelightGroup {
    std::array<float, 3u> center{};
    std::array<float, 3u> halfExtents{};
    std::vector<std::uint32_t> sourceInstanceIndices;
    std::uint32_t vertexCount = 0u;
    std::uint32_t packingMode = 0u;
    std::optional<NativeVpackerPackedFrame> frame;
};

// PrecalcLighting visits the merged visual, not each source's local visual.
std::vector<NativeVpackerPackedPrelightGroup> NativeVpackerPackedPrelightGroups(
        const forevervalidator::experimental::PhysicsSandboxRenderScene &scene);

struct NativeVpackerMipRefreshRecord {
    std::uint32_t selectorIndex = UINT32_MAX;
    std::array<float, 3u> center{};
    std::array<float, 3u> halfExtents{};
};

struct NativeVpackerMipRefreshCell {
    std::array<float, 3u> center{};
    std::array<float, 3u> halfExtents{};
    float lowMipThreshold = 0.0f;
    std::vector<NativeVpackerMipRefreshRecord> records;
    std::vector<std::uint32_t> selectorIndices;
    bool supported = true;
    // Native packed cell identity: level + 2, X, Y, Z; level 1 is overflow.
    std::array<std::uint32_t, 4u> key{{1u, 0u, 0u, 0u}};
    // False retains the legacy aggregate when a light/cell lifetime is not
    // transported. Do not use that fallback as a native visibility oracle.
    bool hasNativeBounds = false;
};

// Unresolved object-cell registration must not produce a guessed light tree.
std::optional<NativeWorldLightGatherTree> BuildNativeVpackerLightTree(
        const forevervalidator::experimental::PhysicsSandboxRenderScene &scene,
        bool isNight);

std::vector<NativeVpackerMipRefreshCell>
BuildNativeVpackerMipRefreshCells(
        const forevervalidator::experimental::PhysicsSandboxRenderScene &scene);

// Complete unique two-level registrations only. Other layouts retain the
// existing renderer fallback rather than inventing selector/cache lifetime.
std::optional<NativeWorldMipRuntime> BuildNativeVpackerWorldMipRuntime(
        const forevervalidator::experimental::PhysicsSandboxRenderScene &scene,
        const NativeWorldCullScene &grid, const std::vector<NativeVpackerMipRefreshCell> &cells);

// Complete dense grid for native traversal, including branch sentinels and
// retained registration masks. Unsupported light lifetimes return no scene.
std::optional<NativeWorldCullScene> BuildNativeVpackerWorldCullScene(
        const forevervalidator::experimental::PhysicsSandboxRenderScene &scene);

// Physical object boxes retain packed merge/removal history. Sources without
// a reconstructed physical registration are not classified by this gate.
std::optional<NativeWorldPlaneCullScene> BuildNativeVpackerWorldPlaneCullScene(
        const forevervalidator::experimental::PhysicsSandboxRenderScene &scene);

// Per-tree PrecalcLighting reuses its owning cell's gathered light buffers.
// UINT32_MAX denotes absent, ambiguous, or unsupported registration.
std::vector<std::uint32_t> NativeVpackerPrelightInstanceCells(
        const forevervalidator::experimental::PhysicsSandboxRenderScene &scene,
        const std::vector<NativeVpackerMipRefreshCell> &cells);

// Returns selectors whose stored scaled depth would be refreshed by
// CellAreAllMipLow for a visible VPacker cell in normal perspective mode.
// Visibility traversal is intentionally outside this helper. Selectors whose
// native AddObject/AddTreeMip registration cannot be reconstructed from the
// transported physical member are conservatively omitted.
std::vector<std::uint32_t> NativeVpackerFreshMipSelectorIndices(
        const std::vector<NativeVpackerMipRefreshCell> &cells,
        const std::array<float, 4u> &nativeNearPlane,
        float projectionFactor, float scaleZ);
// The same selectors, marked 1 in `fresh` (by selector index; others
// untouched).
void NativeVpackerMarkFreshMipSelectors(
        const std::vector<NativeVpackerMipRefreshCell> &cells,
        const std::array<float, 4u> &nativeNearPlane,
        float projectionFactor, float scaleZ, std::vector<std::uint8_t> &fresh);

std::vector<std::uint32_t> NativeVpackerFreshMipSelectorIndices(
        const forevervalidator::experimental::PhysicsSandboxRenderScene &scene,
        const std::array<float, 4u> &nativeNearPlane,
        float projectionFactor, float scaleZ);

bool BakeStandaloneLightMap(
        const forevervalidator::experimental::PhysicsSandboxRenderScene &scene,
        const StandaloneLightMapBakeOptions &options,
        StandaloneLightMapBakeResult *result,
        std::string *diagnostic);

// Same inputs and output as BakeStandaloneLightMap, computed on
// options.device. False only on a real failure (invalid request, device
// error, cancellation); there is no CPU path.
bool BakeStandaloneLightMapGpu(
        const forevervalidator::experimental::PhysicsSandboxRenderScene &scene,
        const StandaloneLightMapBakeOptions &options,
        StandaloneLightMapBakeResult *result,
        std::string *diagnostic);

// The backend string a GPU bake on `device` puts in result.backend; its
// version changes whenever the GPU bake's bits change for the same inputs.
std::string StandaloneLightMapGpuBackend(const vk::Device &device);

bool WriteStandaloneLightMapPpm(
        const std::filesystem::path &path,
        const StandaloneLightMapBakeResult &lightMap,
        std::uint32_t atlasSize,
        std::string *error);

#if defined(FOREVERVIEWER_STANDALONE_LIGHTMAP_TESTING)
bool StandaloneLightMapPreparedPerspectiveIdentityForTesting();
bool StandaloneLightMapGpuShadowCullingForTesting();

std::vector<std::uint32_t> StandaloneLightMapDepthCacheForTesting(
        const std::vector<std::array<std::uint32_t, 2u>> &samples,
        std::uint32_t threadCount, std::uint64_t *computed);

std::array<float, 6u> StandaloneLightMapProjectionMipFilteringForTesting();

std::vector<std::array<float, 3u>> StandaloneLightMapDirectionalSamplesForTesting(
        const std::array<float, 3u> &source, std::uint32_t count, float halfAngle);

std::uint32_t StandaloneLightMapBiasedShadowWinnerForTesting(
        const std::vector<
                std::array<std::array<float, 3u>, 3u>> &triangles,
        float *rawDistance);

std::uint32_t StandaloneLightMapPerspectiveShadowWinnerForTesting(
        const std::vector<
                std::array<std::array<float, 3u>, 3u>> &triangles,
        float nearZ, float farZ, int x, int y, float *rawDistance);

std::uint32_t StandaloneLightMapSpotMipLevelForTesting(
        const std::vector<float> &farDistances, float minimumDepth,
        float bottomSlope, float topSlope);

std::uint32_t StandaloneLightMapSpotMipLevelFromAlignedBoundsForTesting(
        const std::vector<float> &farDistances, float centerDepth,
        const std::array<float, 3u> &halfExtents, float nearZ,
        float bottomSlope, float topSlope);

std::uint8_t StandaloneLightMapSampleAlphaForTesting(
        const forevervalidator::experimental::PhysicsSandboxRenderTexture
                &texture,
        const std::array<float, 2u> &uv,
        float mipLevel);

std::uint8_t StandaloneLightMapSampleAddressedAlphaForTesting(
        const forevervalidator::experimental::PhysicsSandboxRenderTexture
                &texture,
        const std::array<float, 2u> &uv,
        float mipLevel, const std::array<unsigned, 2u> &address);

float StandaloneLightMapAnisotropicAlphaForTesting(
        const forevervalidator::experimental::PhysicsSandboxRenderTexture
                &texture,
        const std::array<float, 2u> &uv,
        const std::array<float, 2u> &derivativeX,
        const std::array<float, 2u> &derivativeY);

std::uint32_t StandaloneLightMapSpotSampleGridSideForTesting(
        std::uint32_t requestedCount);

std::array<float, 3u> StandaloneLightMapSpotSamplePositionForTesting(
        const forevervalidator::experimental::PhysicsSandboxRenderLight
                &light,
        std::uint32_t side, std::uint32_t x, std::uint32_t y);

float StandaloneLightMapSlopeMipLevelForTesting(unsigned level);

float StandaloneLightMapSlopeMipSampleForTesting(float rho);

float StandaloneLightMapSlopeMipSampleFromQuadForTesting(
        float depth00, float depth10, float depth01);

float StandaloneLightMapLocalLightAccumulationForTesting(
        float value, std::uint32_t sampleCount);

float StandaloneLightMapAccumulationUnorm16ForTesting(float value);

std::array<float, 3u> StandaloneLightMapRgbAmbientCubeForTesting(
        const std::array<std::vector<StandaloneLightMapCubeLevel>, 6u> &faces,
        const std::array<float, 3u> &direction);

std::uint8_t StandaloneLightMapAdditiveA8ForTesting(
        std::uint8_t destination, float source);

std::uint8_t StandaloneLightMapMapAccumA8ForTesting(
        std::uint8_t destination, std::uint16_t accumulation, float color);

std::array<float, 3u> StandaloneLightMapLocalLightIncomingForTesting(
        const std::array<float, 3u> &toLight);

float StandaloneLightMapLocalLightValueForTesting(
        const std::array<float, 3u> &toLight,
        const std::array<float, 3u> &normal,
        const std::array<float, 3u> &direction,
        float radius, float innerCosine, float outerCosine);

float StandaloneLightMapDirectLocalLightSourceForTesting(
        const std::array<float, 3u> &toLight,
        const std::array<float, 3u> &normal,
        const std::array<float, 3u> &direction,
        float radius, float innerCosine, float outerCosine, float color);

float StandaloneLightMapOrthographicSlopeBiasForTesting(
        const std::array<float, 3u> &depthPlane, int texelX, int texelY);

std::array<std::array<float, 4u>, 3u>
StandaloneLightMapOrthographicTextureRowsForTesting(
        const std::array<float, 3u> &center,
        const std::array<float, 3u> &side,
        const std::array<float, 3u> &up,
        const std::array<float, 3u> &dov,
        float halfX, float halfY, float nearZ,
        float inverseDepthRange, float receiverDepthBias);

float StandaloneLightMapPerspectiveReceiverDepthForTesting(
        float receiverZ, float nearZ, float inverseDepthRange,
        float receiverDepthBias);

float StandaloneLightMapSpotReceiverShaderDepthForTesting(
        const std::array<float, 3u> &receiver,
        const std::array<float, 3u> &position,
        const std::array<float, 3u> &dov,
        float nearZ, float inverseDepthRange, float receiverDepthBias);

bool StandaloneLightMapShadowViewportContainsForTesting(int x, int y);

bool StandaloneLightMapPerspectiveRasterCoversForTesting(
        const std::array<std::array<float, 3u>, 3u> &triangle,
        float nearZ, float farZ, int x, int y);

float StandaloneLightMapPerspectiveMipLevelForTesting(
        const std::array<std::array<float, 3u>, 3u> &triangle,
        const std::array<std::array<float, 2u>, 3u> &uv,
        std::uint32_t textureWidth, std::uint32_t textureHeight,
        int x, int y);

std::array<float, 2u> StandaloneLightMapLlvmPipePerspectiveUvForTesting(
        const std::array<std::array<float, 3u>, 3u> &clipPositions,
        const std::array<std::array<float, 2u>, 3u> &uv,
        int x, int y);

std::array<float, 3u> StandaloneLightMapLlvmPipeAffineVec3ForTesting(
        const std::array<std::array<float, 2u>, 3u> &windowVertices,
        const std::array<std::array<float, 3u>, 3u> &values,
        int x, int y);

std::array<float, 3u> StandaloneLightMapLlvmPipeRectangleAffineVec3ForTesting(
        const std::array<std::array<float, 2u>, 6u> &windowVertices,
        const std::array<std::array<float, 3u>, 6u> &values,
        int x, int y);

std::array<float, 2u> StandaloneLightMapRasterPositionForTesting(
        const std::array<float, 2u> &sourceUv,
        const std::array<float, 4u> &mapping, float atlasSize,
        bool preconvertMultiBlock = false);

std::array<float, 3u> StandaloneLightMapRasterVertexNormalForTesting(
        const std::array<float, 3u> &normal, std::uint32_t compression = 1u);

std::uint32_t StandaloneLightMapLlvmPipeBiasedD24ForTesting(
        const std::array<std::array<float, 3u>, 3u> &positions,
        const std::array<std::array<float, 4u>, 4u> &shaderRows,
        int x, int y);

float StandaloneLightMapPerspectiveRasterDepthForTesting(
        const std::array<std::array<float, 3u>, 3u> &triangle,
        const std::array<float, 3u> &position,
        const std::array<float, 3u> &side,
        const std::array<float, 3u> &up,
        const std::array<float, 3u> &dov,
        float slope, float nearZ, float farZ, int x, int y);

float StandaloneLightMapPerspectiveBiasedRasterDepthForTesting(
        const std::array<std::array<float, 3u>, 3u> &triangle,
        const std::array<float, 3u> &position,
        const std::array<float, 3u> &side,
        const std::array<float, 3u> &up,
        const std::array<float, 3u> &dov,
        float slope, float nearZ, float farZ, int x, int y);

float StandaloneLightMapPerspectiveTransformedRasterDepthForTesting(
        const std::array<std::array<float, 3u>, 3u> &localTriangle,
        const forevervalidator::experimental::PhysicsSandboxTransform &transform,
        const std::array<float, 3u> &position,
        const std::array<float, 3u> &side,
        const std::array<float, 3u> &up,
        const std::array<float, 3u> &dov,
        float slope, float nearZ, float farZ, int x, int y);

float StandaloneLightMapPerspectiveShadowColorDepthForTesting(
        const std::array<std::array<float, 3u>, 3u> &localTriangle,
        const std::array<std::array<float, 4u>, 4u> &shaderRows,
        float nearZ, float farZ, int x, int y);

float StandaloneLightMapClippedPerspectiveShadowWithSlopeForTesting(
        const std::array<std::array<float, 5u>, 3u> &clipVertices,
        int x, int y);

float StandaloneLightMapClippedPerspectiveScalarForTesting(
        const std::array<std::array<float, 3u>, 3u> &localTriangle,
        const std::array<std::array<float, 4u>, 5u> &shaderRows,
        int x, int y);

std::array<float, 2u>
StandaloneLightMapClippedPerspectiveUvForTesting(
        const std::array<std::array<float, 3u>, 3u> &localTriangle,
        const std::array<std::array<float, 4u>, 4u> &shaderRows,
        const std::array<std::array<float, 2u>, 3u> &vertexUv,
        int x, int y);

bool StandaloneLightMapPerspectiveTransformedRasterCoversForTesting(
        const std::array<std::array<float, 3u>, 3u> &localTriangle,
        const forevervalidator::experimental::PhysicsSandboxTransform &transform,
        const std::array<float, 3u> &position,
        const std::array<float, 3u> &side,
        const std::array<float, 3u> &up,
        const std::array<float, 3u> &dov,
        float slope, float nearZ, float farZ, int x, int y);

std::array<std::array<float, 4u>, 4u>
StandaloneLightMapPerspectiveShaderRowsForTesting(
        const std::array<float, 3u> &position,
        const std::array<float, 3u> &side,
        const std::array<float, 3u> &up,
        const std::array<float, 3u> &dov,
        float slope, float nearZ, float farZ);

std::array<float, 2u>
StandaloneLightMapPerspectiveShadowTexturePixelForTesting(
        const std::array<float, 3u> &receiver,
        const std::array<std::array<float, 4u>, 4u> &projectionRows,
        std::uint32_t shadowMapSize = 2048u);

std::array<float, 2u>
StandaloneLightMapPerspectiveNativeTexturePixelForTesting(
        const std::array<float, 3u> &receiver,
        const std::array<float, 3u> &position,
        const std::array<float, 3u> &side,
        const std::array<float, 3u> &up,
        const std::array<float, 3u> &dov, float slope);

std::array<float, 2u> StandaloneLightMapAlignedSpotDepthRangeForTesting(
        const std::array<float, 3u> &position,
        const std::array<float, 3u> &dov,
        const std::array<float, 3u> &lightCenter,
        const std::array<float, 3u> &lightHalf,
        const std::array<float, 3u> &receiverCenter,
        const std::array<float, 3u> &receiverHalf);

float StandaloneLightMapNativeShadowSortDistanceForTesting(
        const std::array<float, 3u> &center,
        const std::array<float, 3u> &position,
        const std::array<float, 3u> &side,
        const std::array<float, 3u> &up,
        const std::array<float, 3u> &dov);

float StandaloneLightMapNativeSpotTangentForTesting(float cosine);

std::array<float, 3u> StandaloneLightMapPreservedSpotDovForTesting(
        const forevervalidator::experimental::PhysicsSandboxRenderLight
                &light);

std::array<float, 3u> StandaloneLightMapNativeNormalizeForTesting(
        const std::array<float, 3u> &value);

std::array<float, 9u> StandaloneLightMapNativeDovFrameForTesting(
        const std::array<float, 3u> &value);

std::array<float, 6u> StandaloneLightMapAlignedPerspectiveFitForTesting(
        const std::array<float, 3u> &center,
        const std::array<float, 3u> &half,
        const std::array<float, 3u> &position,
        const std::array<float, 3u> &side,
        const std::array<float, 3u> &up,
        const std::array<float, 3u> &dov);

std::array<std::array<float, 3u>, 2u>
StandaloneLightMapPreservedSpotAxesForTesting(
        const forevervalidator::experimental::PhysicsSandboxRenderLight &light);

std::array<float, 2u> StandaloneLightMapSpotRaySlopesForTesting(
        const forevervalidator::experimental::PhysicsSandboxRenderLight &light,
        const std::array<float, 3u> &dov, float sampleX, float sampleY);

std::vector<std::uint32_t>
StandaloneLightMapSpotReceiverInstancesForTesting(
        const forevervalidator::experimental::PhysicsSandboxRenderScene &scene,
        const forevervalidator::experimental::PhysicsSandboxRenderLight &light,
        const std::array<float, 3u> &samplePosition);

std::vector<std::array<float, 6u>>
StandaloneLightMapAccumulatedSpotReceiverBoundsForTesting(
        const forevervalidator::experimental::PhysicsSandboxRenderScene &scene,
        const forevervalidator::experimental::PhysicsSandboxRenderLight &light,
        const std::vector<std::array<float, 3u>> &samplePositions);

std::array<float, 6u> StandaloneLightMapVpackerShadowBoundsForTesting(
        const forevervalidator::experimental::PhysicsSandboxRenderScene &scene);

std::vector<std::uint32_t>
StandaloneLightMapPackedReceiverInstancesForTesting(
        const forevervalidator::experimental::PhysicsSandboxRenderScene &scene);

std::vector<std::array<float, 6u>>
StandaloneLightMapPackedBoundsForTesting(
        const forevervalidator::experimental::PhysicsSandboxRenderScene &scene);

bool StandaloneLightMapRasterCoversForTesting(
        const std::array<std::array<float, 2u>, 3u> &triangle,
        int x, int y);

bool StandaloneLightMapD3DClipRasterCoversForTesting(
        const std::array<std::array<float, 3u>, 3u> &triangle,
        const std::array<std::array<float, 4u>, 4u> &shaderRows,
        int x, int y);

bool StandaloneLightMapShadowRasterDistanceAcceptedForTesting(
        bool perspective, float distance,
        float minimumDistance, float maximumDistance);

bool StandaloneLightMapDirectionalRasterCoversForTesting(
        const std::array<std::array<float, 3u>, 3u> &triangle,
        const std::array<float, 3u> &center,
        const std::array<float, 3u> &dov,
        float halfX, float halfY, float nearZ, float farZ,
        int x, int y);
#endif

} // namespace foreverviewer
