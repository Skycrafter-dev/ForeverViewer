#pragma once

// The standalone light map baker's internals: its geometry, rasterization,
// sampling, shadow projection and scene types and helpers, shared by its
// files (standalone_lightmap_baker.cpp and lightmap/bake_*.cpp).

#include "app/viewer/standalone_lightmap_baker.h"
#include "app/viewer/lightmap_bake_passes.h"
#include "format/materials/encoded_texture.h"
#include "app/viewer/native_directional_shadow.h"
#include "app/viewer/native_lightmap_layout.h"
#include "app/viewer/native_render_geometry.h"
#include "app/viewer/native_shadow_slope.h"
#include "app/viewer/native_unit_vectors.h"
#include "app/viewer/native_world_grid_bounds.h"
#include "app/viewer/world_light_binding.h"
#include "engine/core/binary32_math.h"
#include "engine/rendering/native_camera_view.h"
#include "engine/rendering/native_visual_transform.h"
#include "engine/rendering/plug_tree_visual_mip_selection.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cfloat>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <iomanip>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <numeric>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <future>
#include <thread>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#ifndef _WIN32
#include <unistd.h>
#endif

#if ((defined(__i386__) || defined(__x86_64__)) && \
        (defined(__GNUC__) || defined(__clang__)) && defined(__SSE2__)) || \
        defined(_M_X64)
#define FOREVERVIEWER_STANDALONE_LIGHTMAP_SSE2 1
#include <emmintrin.h>
#include <xmmintrin.h>
#else
#define FOREVERVIEWER_STANDALONE_LIGHTMAP_SSE2 0
#endif

#if defined(_MSC_VER) && !defined(__clang__)
#include <intrin.h>
static inline int __builtin_ctzll(unsigned long long value) {
    unsigned long index = 0;
    _BitScanForward64(&index, value);
    return static_cast<int>(index);
}
#endif

#include <glm/glm.hpp>

namespace foreverviewer::lightmap_bake {

namespace sandbox = forevervalidator::experimental;

class ParallelExecutor {
public:
    explicit ParallelExecutor(std::uint32_t threadCount) {
        threads_.reserve(threadCount);
        for (std::uint32_t index = 0u; index < threadCount; ++index) {
            threads_.emplace_back([this]() { Worker(); });
        }
    }

    ~ParallelExecutor() {
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            stopping_ = true;
            ++generation_;
        }
        workReady_.notify_all();
        for (std::thread &thread : threads_) thread.join();
    }

    std::uint32_t ThreadCount() const { return static_cast<std::uint32_t>(threads_.size()); }

    ParallelExecutor(const ParallelExecutor &) = delete;
    ParallelExecutor &operator=(const ParallelExecutor &) = delete;

    void Run(std::function<void()> work) {
        std::unique_lock<std::mutex> lock(mutex_);
        work_ = std::move(work);
        remaining_ = threads_.size();
        ++generation_;
        workReady_.notify_all();
        workFinished_.wait(lock, [&]() { return remaining_ == 0u; });
        work_ = {};
    }

private:
    void Worker() {
        std::uint64_t completedGeneration = 0u;
        for (;;) {
            std::function<void()> work;
            {
                std::unique_lock<std::mutex> lock(mutex_);
                workReady_.wait(lock, [&]() {
                    return generation_ != completedGeneration;
                });
                if (stopping_) return;
                completedGeneration = generation_;
                work = work_;
            }
            work();
            {
                const std::lock_guard<std::mutex> lock(mutex_);
                if (--remaining_ == 0u) workFinished_.notify_one();
            }
        }
    }

    std::vector<std::thread> threads_;
    std::mutex mutex_;
    std::condition_variable workReady_;
    std::condition_variable workFinished_;
    std::function<void()> work_;
    std::uint64_t generation_ = 0u;
    std::size_t remaining_ = 0u;
    bool stopping_ = false;
};

constexpr std::uint32_t InvalidIndex =
        std::numeric_limits<std::uint32_t>::max();

constexpr float Pi = 3.14159265358979323846f;

struct Vec2 {
    float x = 0.0f;
    float y = 0.0f;
};

struct Vec3 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};

Vec3 operator+(const Vec3 &a, const Vec3 &b);

Vec3 operator-(const Vec3 &a, const Vec3 &b);

Vec3 operator*(const Vec3 &value, float scalar);

Vec3 operator/(const Vec3 &value, float scalar);

float Dot(const Vec3 &a, const Vec3 &b);

float NativeShaderDp4(
        const Vec3 &point, const Vec3 &row, float translation);

Vec2 NativeLightMapRasterPosition(
        const Vec2 &sourceUv, const std::array<float, 4u> &mapping,
        float atlasSize, bool preconvertMultiBlock);

Vec3 Cross(const Vec3 &a, const Vec3 &b);

float LengthSquared(const Vec3 &value);

float Length(const Vec3 &value);

Vec3 Normalize(const Vec3 &value);

Vec3 NativeX87Normalize(const Vec3 &value);

Vec3 Minimum(const Vec3 &a, const Vec3 &b);

Vec3 Maximum(const Vec3 &a, const Vec3 &b);

Vec3 ToVec3(const forevervalidator::Vector3 &value);

Vec2 ToVec2(const sandbox::PhysicsSandboxVector2 &value);

Vec3 TransformPoint(const sandbox::PhysicsSandboxTransform &transform,
                    const Vec3 &point);

Vec3 NativeRasterShaderTransform(
        const sandbox::PhysicsSandboxTransform &transform,
        const Vec3 &value, bool position);

float NativeRasterVertexNormalComponent(float value);

Vec3 NativeRasterVertexNormal(const Vec3 &value, std::uint32_t compression = 1u);

Vec2 VertexUv(const sandbox::PhysicsSandboxRenderVertex &vertex,
              std::uint32_t index);

void SetDiagnostic(std::string *diagnostic, const std::string &message);

std::optional<std::uint32_t> PreLightUvIndex(
        const sandbox::PhysicsSandboxRenderMaterial &material);

bool HighestDetailInstance(
        const sandbox::PhysicsSandboxRenderInstance &instance);

bool HighestDetailLight(
        const sandbox::PhysicsSandboxRenderLight &light);

// Static world geometry at its highest detail, shown or not.
bool StaticWorldGeometry(
        const sandbox::PhysicsSandboxRenderInstance &instance);
bool StaticWorldInstance(
        const sandbox::PhysicsSandboxRenderInstance &instance);

bool ShadowWorldInstance(
        const sandbox::PhysicsSandboxRenderInstance &instance);

bool ShadowCasterMaterial(
        const sandbox::PhysicsSandboxRenderMaterial &material);

bool NativeVpackerTreeMaterial(
        const sandbox::PhysicsSandboxRenderMaterial &material);

bool NativeRgbAmbientMaterial(
        const sandbox::PhysicsSandboxRenderMaterial &material);

Vec3 SampleRgbAmbientCube(
        const std::array<std::vector<StandaloneLightMapCubeLevel>, 6u> &faces,
        const Vec3 &direction);

const sandbox::PhysicsSandboxMaterialBitmap *ShadowAlphaBitmap(
        const sandbox::PhysicsSandboxRenderMaterial &material);

// The texels of a scene texture kept encoded (CPU decode: this reference
// bake reads them); its sizes stay as the scene gave them.
void DecodeSceneTextureTexels(sandbox::PhysicsSandboxRenderTexture *texture);

bool TextureHasNonOpaqueAlpha(
        const sandbox::PhysicsSandboxRenderTexture &texture);

std::uint32_t ShadowAlphaTexCoordIndex(
        const sandbox::PhysicsSandboxMaterialBitmap &bitmap);

std::optional<std::uint32_t> NativeAddressTexel(
        int value, std::uint32_t extent, unsigned mode);

float SampleAlphaFiltered(
        const sandbox::PhysicsSandboxRenderTexture &texture, const Vec2 &uv,
        float mipLevel, const std::array<unsigned, 2u> &address);

std::optional<std::uint32_t> NativeAddressTexel(
        int value, std::uint32_t extent, unsigned mode);

std::array<std::optional<std::uint32_t>, 2u> NativeAddressTexelPair(
        int value, std::uint32_t extent, unsigned mode);

float SampleAlpha(
        const sandbox::PhysicsSandboxRenderTexture &texture, const Vec2 &uv,
        float mipLevel, const std::array<unsigned, 2u> &address);

struct PreparedAlphaLevel {
    std::uint32_t width = 0u;
    std::uint32_t height = 0u;
    const std::uint8_t *pixels = nullptr;
};

struct PreparedAlphaSampler {
    std::array<PreparedAlphaLevel, 2u> levels{};
    std::uint8_t mipWeight = 0u;
    bool powerOfTwoWrap = false;
    bool sourceValid = false;
};

float SamplePreparedAlpha(
        const PreparedAlphaSampler &sampler, const Vec2 &uv,
        const std::array<unsigned, 2u> &address);

[[maybe_unused]] float SampleWrappedAlpha(
        const sandbox::PhysicsSandboxRenderTexture &texture, const Vec2 &uv,
        float mipLevel = 0.0f);

bool NativeAlphaComparePasses(
        float alpha, std::uint8_t reference, std::uint32_t compare);

struct Aabb {
    Vec3 minimum{std::numeric_limits<float>::max(),
                 std::numeric_limits<float>::max(),
                 std::numeric_limits<float>::max()};
    Vec3 maximum{-std::numeric_limits<float>::max(),
                 -std::numeric_limits<float>::max(),
                 -std::numeric_limits<float>::max()};

    void Include(const Vec3 &point) {
        minimum = Minimum(minimum, point);
        maximum = Maximum(maximum, point);
    }

    void Include(const Aabb &bounds) {
        Include(bounds.minimum);
        Include(bounds.maximum);
    }

    bool IsValid() const {
        return minimum.x <= maximum.x && minimum.y <= maximum.y &&
                minimum.z <= maximum.z;
    }
};

// The native geometry library stores aligned boxes as center/half-extents.
// Keeping that representation through unions and intersections matters here:
// converting the cumulative spot-receiver box to min/max after every sample
// changes the final frustum by several float ULPs.
struct NativeAlignedBox {
    Vec3 center{};
    Vec3 half{-1.0f, -1.0f, -1.0f};

    static NativeAlignedBox FromMinMax(
            const Vec3 &minimum, const Vec3 &maximum) {
        NativeAlignedBox result;
        result.center = (minimum + maximum) * 0.5f;
        result.half = (maximum - minimum) * 0.5f;
        return result;
    }

    static NativeAlignedBox FromAabb(const Aabb &bounds) {
        return bounds.IsValid()
                ? FromMinMax(bounds.minimum, bounds.maximum)
                : NativeAlignedBox{};
    }

    bool IsValid() const {
        return half.x >= 0.0f;
    }

    Vec3 MinimumCorner() const {
        return center - half;
    }

    Vec3 MaximumCorner() const {
        return center + half;
    }

    Aabb ToAabb() const {
        return IsValid() ? Aabb{MinimumCorner(), MaximumCorner()} : Aabb{};
    }

    void Include(const NativeAlignedBox &bounds) {
        if (!IsValid()) {
            *this = bounds;
            return;
        }
        if (!bounds.IsValid()) return;
        const Vec3 minimum =
                Minimum(bounds.MinimumCorner(), MinimumCorner());
        const Vec3 maximum =
                Maximum(bounds.MaximumCorner(), MaximumCorner());
        *this = FromMinMax(minimum, maximum);
    }

    void Include(const Aabb &bounds) {
        if (!bounds.IsValid()) return;
        if (!IsValid()) {
            *this = FromMinMax(bounds.minimum, bounds.maximum);
            return;
        }
        *this = FromMinMax(
                Minimum(MinimumCorner(), bounds.minimum),
                Maximum(MaximumCorner(), bounds.maximum));
    }

    bool Intersect(const NativeAlignedBox &bounds) {
        const Vec3 minimum =
                Maximum(MinimumCorner(), bounds.MinimumCorner());
        const Vec3 maximum =
                Minimum(MaximumCorner(), bounds.MaximumCorner());
        if (minimum.x > maximum.x || minimum.y > maximum.y ||
            minimum.z > maximum.z) {
            center = {};
            half = {-1.0f, -1.0f, -1.0f};
            return false;
        }
        *this = FromMinMax(minimum, maximum);
        return true;
    }
};

bool BoundsIntersect(const Aabb &left, const Aabb &right);

struct TraceTriangle {
    Vec3 a;
    Vec3 edge1;
    Vec3 edge2;
    Vec3 nativeLocalA;
    Vec3 nativeLocalEdge1;
    Vec3 nativeLocalEdge2;
    sandbox::PhysicsSandboxTransform nativeWorldTransform{};
    Vec2 uvA;
    Vec2 uvB;
    Vec2 uvC;
    Vec2 uvEdge1;
    Vec2 uvEdge2;
    Aabb bounds;
    Vec3 centroid;
    const sandbox::PhysicsSandboxRenderTexture *alphaTexture = nullptr;
    std::uint32_t alphaCompare = 6u;
    std::uint8_t alphaReference = 0u;
    std::array<unsigned, 2u> alphaAddress{{0u, 0u}};
    float alphaMipLodBias = 0.0f;
    std::uint32_t instanceIndex = InvalidIndex;
    std::uint32_t sourceTriangleIndex = InvalidIndex;
    Vec3 nativeShadowGroupCenter{};
    std::uint32_t nativeShadowGroupOrdinal = InvalidIndex;
    std::uint32_t nativeShadowMemberOrdinal = 0u;
    float shadowDepthOffset = 0.0f;
    bool nativeShadowAlphaSortKey = false;
    bool alphaAnisotropic = false;
    bool doubleSided = false;
    bool rootVpackerCell = false;
    bool vpackerCaster = false;
    bool staticVisionCaster = false;
    bool hasNativeLocalTransform = false;
    std::uint32_t alphaUvIndex = 0u;
    // Mesh casters (GPU bake): one TraceTriangle stands for its instance;
    // drawBounds bound the positions the shadow rows act on and
    // meshTriangles counts the instance's valid triangles.
    Aabb drawBounds;
    std::uint32_t meshTriangles = 0u;
};

struct BvhNode {
    Aabb bounds;
    std::uint32_t first = 0u;
    std::uint32_t count = 0u;
    std::uint32_t left = InvalidIndex;
    std::uint32_t right = InvalidIndex;
};

class PreparedPerspectiveTriangles;

struct AlphaRasterFootprint {
    Vec3 side;
    Vec3 up;
    Vec3 depth;
    float pixelsPerWorldX = 0.0f;
    float pixelsPerWorldY = 0.0f;
    float inverseDepthRange = 1.0f;
    float constantDepthBias = 0.0f;
    float slopeScaleDepthBias = 0.0f;
    bool perspective = false;
    Vec3 perspectivePosition{};
    Vec3 perspectiveDov{};
    float perspectiveNearZ = 0.0f;
    float perspectiveFarZ = 0.0f;
    float perspectiveLeftSlope = 0.0f;
    float perspectiveRightSlope = 0.0f;
    float perspectiveBottomSlope = 0.0f;
    float perspectiveTopSlope = 0.0f;
    int perspectiveTexelX = 0;
    int perspectiveTexelY = 0;
    std::array<float, 4u> orthographicViewX{};
    std::array<float, 4u> orthographicViewY{};
    std::array<float, 4u> orthographicViewZ{};
    float orthographicScaleX = 1.0f;
    float orthographicScaleY = 1.0f;
    float orthographicScaleZ = 1.0f;
    float orthographicTranslateZ = 0.0f;
    long double orthographicVerticalScaleY = 1.0L;
    long double orthographicVerticalOffsetY = 0.0L;
    bool orthographicExtendedVertical = false;
    int orthographicTexelX = 0;
    int orthographicTexelY = 0;
    bool orthographicShaderProjection = false;
    std::uint32_t shadowMapSize = 2048u;
    PreparedPerspectiveTriangles *preparedPerspective = nullptr;
    const void *perspectiveProjection = nullptr;
};

bool NativeSpotRayDirection(
        const Vec3 &side, const Vec3 &up, const Vec3 &dov,
        float sampleX, float sampleY, Vec3 *direction);

float NativeHardwareMipLevel(float rho, float maximumLevel);

bool PerspectiveTriangleUvAtTexel(
        const TraceTriangle &triangle,
        const AlphaRasterFootprint &footprint,
        int texelX, int texelY, Vec2 *uv);

struct PerspectiveTextureDerivatives {
    Vec2 x{};
    Vec2 y{};
    bool valid = false;
};

PerspectiveTextureDerivatives PerspectiveTriangleUvDerivatives(
        const TraceTriangle &triangle,
        const AlphaRasterFootprint &footprint,
        const Vec2 & /*centerUv*/);

float PerspectiveTriangleMipLevel(
        const PerspectiveTextureDerivatives &derivatives,
        float textureWidth, float textureHeight);

float SampleDirectionalAlpha(
        const sandbox::PhysicsSandboxRenderTexture &texture,
        const Vec2 &uv, const Vec2 &scan, float scanLength,
        std::uint32_t tapCount, const std::array<unsigned, 2u> &address,
        float mipLodBias);

float SampleAnisotropicAlpha(
        const sandbox::PhysicsSandboxRenderTexture &texture,
        const Vec2 &uv, const PerspectiveTextureDerivatives &derivatives,
        const std::array<unsigned, 2u> &address, float mipLodBias);

[[maybe_unused]] float SampleWrappedAnisotropicAlpha(
        const sandbox::PhysicsSandboxRenderTexture &texture,
        const Vec2 &uv, const PerspectiveTextureDerivatives &derivatives);

struct NativeShaderRow {
    float x;
    float y;
    float z;
    float w;
};

float NativeExtendedTransformComponent(
        const Vec3 &point, const Vec3 &row, float translation);

float NativeFloatTransformComponent(
        const Vec3 &point, const Vec3 &row, float translation);

float NativeShadowSortDistanceSquared(
        const Vec3 &center, const AlphaRasterFootprint &footprint);

bool NativeShadowSubmissionPrecedes(
        const TraceTriangle &candidate, const TraceTriangle &current,
        const AlphaRasterFootprint &footprint);

NativeShaderRow NativeFloatComposeShaderRow(
        const sandbox::PhysicsSandboxTransform &transform,
        const NativeShaderRow &row);

std::array<NativeShaderRow, 4u> NativePerspectiveProjectionRows(
        const AlphaRasterFootprint &footprint,
        const NativeShaderRow &viewX, const NativeShaderRow &viewY,
        const NativeShaderRow &viewZ, bool extendedComposition);

std::array<NativeShaderRow, 4u> NativePerspectiveShaderRows(
        const AlphaRasterFootprint &footprint);

std::array<NativeShaderRow, 3u> NativePerspectiveViewRows(
        const AlphaRasterFootprint &footprint);

std::array<NativeShaderRow, 3u> NativePerspectiveShadowTextureRows(
        const AlphaRasterFootprint &footprint);

[[maybe_unused]] std::array<float, 2u> NativePerspectiveShadowTexturePixel(
        const Vec3 &world,
        const std::array<NativeShaderRow, 4u> &projectionRows,
        std::uint32_t shadowMapSize = 2048u);

std::array<float, 2u> NativePerspectiveShadowTexturePixel(
        const Vec3 &world, const AlphaRasterFootprint &footprint);

std::array<NativeShaderRow, 4u> NativePerspectiveLocalShaderRows(
        const AlphaRasterFootprint &footprint,
        const sandbox::PhysicsSandboxTransform &transform);

struct NativePerspectiveProjectedPoint {
    float x;
    float y;
    float depth;
    float inverseW;
    float interpolationX;
    float interpolationY;
    float clipX;
    float clipY;
    float clipZ;
    float clipW;
};

std::array<float, 2u> NativeLlvmPipeWindowPosition(
        float clipX, float clipY, float clipW,
        std::uint32_t shadowMapSize = 2048u);

NativePerspectiveProjectedPoint NativeLlvmPipeProjectedPoint(
        float clipX, float clipY, float clipZ, float clipW,
        std::uint32_t shadowMapSize = 2048u);

std::int64_t NativeLlvmPipeRasterCoordinate(
        float windowPosition, int targetTexel);

struct NativeRasterPoint {
    std::int64_t x;
    std::int64_t y;
};

struct NativeRasterEdge {
    std::int64_t origin = 0;
    std::int64_t coefficientX = 0;
    std::int64_t coefficientY = 0;
    bool includesZero = false;
};

bool NativePrepareTriangleRasterEdges(
        const std::array<NativeRasterPoint, 12u> &polygon,
        std::array<NativeRasterEdge, 3u> *edges);

bool NativeTriangleRasterTileSpan(
        const std::array<NativeRasterEdge, 3u> &edges,
        std::uint32_t tileY, std::uint32_t tileSize,
        std::uint32_t *minimumTileX, std::uint32_t *maximumTileX);

struct NativeClipPoint {
    float x;
    float y;
    float z;
    float w;
    float value = 0.0f;
};

bool NativeD3DTriangleRequiresClipping(
        const std::array<NativeClipPoint, 3u> &d3dVertices,
        std::uint32_t shadowMapSize = 2048u);

std::size_t NativeD3DClipPolygon(
        const std::array<NativeClipPoint, 3u> &d3dVertices,
        std::array<NativeClipPoint, 12u> *polygon,
        std::uint32_t shadowMapSize = 2048u);

bool NativeFixedPolygonCoversSample(
        const std::array<NativeRasterPoint, 12u> &polygon,
        std::size_t vertexCount,
        NativeRasterPoint sample = {});

template <std::size_t SampleCount>
std::uint64_t NativeFixedPolygonCoverageMask(
        const std::array<NativeRasterPoint, 12u> &polygon,
        std::size_t vertexCount,
        const std::array<NativeRasterPoint, SampleCount> &samples,
        std::size_t rowLength,
        const std::array<NativeRasterEdge, 3u> *preparedEdges = nullptr) {
    static_assert(SampleCount <= 64u);
    if (vertexCount != 3u) {
        std::uint64_t mask = 0u;
        for (std::size_t sample = 0u; sample < samples.size(); ++sample) {
            if (NativeFixedPolygonCoversSample(
                        polygon, vertexCount, samples[sample])) {
                mask |= std::uint64_t{1u} << sample;
            }
        }
        return mask;
    }

    struct EdgeState {
        std::int64_t rowValue = 0;
        std::int64_t value = 0;
        std::int64_t stepX = 0;
        std::int64_t stepY = 0;
        bool includesZero = false;
    };
    std::array<EdgeState, 3u> edges{};
    std::array<NativeRasterEdge, 3u> fallbackEdges{};
    if (preparedEdges == nullptr) {
        if (!NativePrepareTriangleRasterEdges(polygon, &fallbackEdges)) {
            return 0u;
        }
        preparedEdges = &fallbackEdges;
    }
    for (std::size_t index = 0u; index < edges.size(); ++index) {
        const NativeRasterEdge &prepared = (*preparedEdges)[index];
        EdgeState &edge = edges[index];
        edge.rowValue = prepared.origin +
                prepared.coefficientX * samples[0u].x +
                prepared.coefficientY * samples[0u].y;
        edge.value = edge.rowValue;
        edge.stepX = prepared.coefficientX * 256;
        edge.stepY = prepared.coefficientY * 256;
        edge.includesZero = prepared.includesZero;
    }
    std::uint64_t mask = 0u;
    for (std::size_t sample = 0u; sample < samples.size(); ++sample) {
        const auto covered = [](const EdgeState &edge) {
            return edge.value > 0 ||
                    (edge.value == 0 && edge.includesZero);
        };
        if (covered(edges[0u]) &&
            covered(edges[1u]) && covered(edges[2u])) {
            mask |= std::uint64_t{1u} << sample;
        }
        if ((sample + 1u) % rowLength == 0u) {
            for (EdgeState &edge : edges) {
                edge.rowValue += edge.stepY;
                edge.value = edge.rowValue;
            }
        } else {
            for (EdgeState &edge : edges) edge.value += edge.stepX;
        }
    }
    return mask;
}

bool NativeD3DClipRasterCovers(
        const std::array<NativeClipPoint, 3u> &d3dVertices,
        int texelX, int texelY, std::uint32_t shadowMapSize = 2048u);

bool NativeShadowRasterDistanceAccepted(
        const AlphaRasterFootprint *footprint, float distance,
        float minimumDistance, float maximumDistance);

class NativePerspectiveProjector {
public:
    NativePerspectiveProjector(
            const TraceTriangle &triangle,
            const AlphaRasterFootprint &footprint)
            : useLocal_(triangle.hasNativeLocalTransform),
              shadowMapSize_(footprint.shadowMapSize),
              rows_(useLocal_
                            ? NativePerspectiveLocalShaderRows(
                                      footprint,
                                      triangle.nativeWorldTransform)
                            : NativePerspectiveShaderRows(footprint)) {}

    NativePerspectiveProjectedPoint Project(
            const Vec3 &worldPoint, const Vec3 &localPoint) const {
        const auto dp4 = [&](const NativeShaderRow &row) {
            return PositionTransform(row, worldPoint, localPoint);
        };
        return NativeLlvmPipeProjectedPoint(
                dp4(rows_[0u]), dp4(rows_[1u]),
                dp4(rows_[2u]), dp4(rows_[3u]), shadowMapSize_);
    }

    float Transform(
            const NativeShaderRow &row, const Vec3 &worldPoint,
            const Vec3 &localPoint) const {
        const Vec3 &point = useLocal_ ? localPoint : worldPoint;
        return NativeShaderDp4(
                point, {row.x, row.y, row.z}, row.w);
    }

    float PositionTransform(
            const NativeShaderRow &row, const Vec3 &worldPoint,
            const Vec3 &localPoint) const {
        const Vec3 &point = useLocal_ ? localPoint : worldPoint;
        return NativeShaderDp4(
                point, {row.x, row.y, row.z}, row.w);
    }

    const std::array<NativeShaderRow, 4u> &Rows() const { return rows_; }

private:
    bool useLocal_ = false;
    std::uint32_t shadowMapSize_ = 2048u;
    std::array<NativeShaderRow, 4u> rows_{};
};

bool GpuShadowBoundsMayIntersect(
        const Aabb &bounds, const std::array<NativeShaderRow, 4u> &rows,
        std::uint32_t shadowMapSize);

// Whether casters inside `bounds` may cover a texel of `rect` (inclusive
// x0, y0, x1, y1) in a shadow pass with these unfixed clip rows: the
// rectangle, two texels wider, as four clip-space half-planes. A box wholly
// outside one of them has no visible point (w > 0) inside the rectangle.
bool GpuShadowBoundsMayCoverRect(
        const Aabb &bounds, const std::array<NativeShaderRow, 4u> &rows,
        std::uint32_t shadowMapSize, const std::array<std::int32_t, 4u> &rect);

// Whether casters inside `bounds` may cover a queried tile: bit y * 64 + x
// of `tiles`, tiles of max(1, size / 64) texels. Every box corner in front
// of the light (w > 0) bounds the box's projection by its corners', two
// texels wider.
bool GpuShadowBoundsMayCoverTiles(
        const Aabb &bounds, const std::array<NativeShaderRow, 4u> &rows,
        std::uint32_t shadowMapSize, const std::array<std::uint32_t, 128u> &tiles);

bool NativeLlvmPipePlaneCoefficients(
        const std::array<NativePerspectiveProjectedPoint, 3u> &vertices,
        const std::array<float, 3u> &values,
        std::array<float, 3u> *plane);

float NativeLlvmPipeEvaluatePlane(
        const std::array<float, 3u> &plane, float sampleX, float sampleY);

float NativeLlvmPipePerspectiveScalarAtTexel(
        const std::array<NativePerspectiveProjectedPoint, 3u> &vertices,
        const std::array<float, 3u> &values,
        int texelX, int texelY);

float NativeLlvmPipeClippedPerspectiveScalarAtSample(
        const std::array<NativeClipPoint, 3u> &d3dVertices,
        int coverageTexelX, int coverageTexelY,
        int sampleTexelX, int sampleTexelY,
        std::uint32_t shadowMapSize = 2048u);

[[maybe_unused]] float NativeLlvmPipeClippedPerspectiveScalarAtTexel(
        const std::array<NativeClipPoint, 3u> &d3dVertices,
        int texelX, int texelY);

float NativeLlvmPipeClippedRasterDepthAtTexel(
        const std::array<NativeClipPoint, 3u> &d3dVertices,
        int texelX, int texelY, std::uint32_t shadowMapSize = 2048u);

using NativeLlvmPipeVec3Planes =
        std::array<std::array<float, 3u>, 3u>;

bool NativeLlvmPipeRectanglePlaneVertices(
        const std::array<Vec2, 6u> &windowVertices,
        const std::array<Vec3, 6u> &firstValues,
        const std::array<Vec3, 6u> &secondValues,
        std::array<std::size_t, 3u> *planeVertices);

bool NativeLlvmPipeAffineVec3Planes(
        const std::array<Vec2, 3u> &windowVertices,
        const std::array<Vec3, 3u> &values,
        NativeLlvmPipeVec3Planes *planes);

bool NativeLlvmPipeRectangleAffineVec3Planes(
        const std::array<Vec2, 6u> &windowVertices,
        const std::array<Vec3, 6u> &firstValues,
        const std::array<Vec3, 6u> &secondValues,
        NativeLlvmPipeVec3Planes *firstPlanes,
        NativeLlvmPipeVec3Planes *secondPlanes);

Vec3 NativeLlvmPipeEvaluateVec3Planes(
        const NativeLlvmPipeVec3Planes &planes,
        int texelX, int texelY);

float NativeLlvmPipeD24PolygonOffset(
        const std::array<NativePerspectiveProjectedPoint, 3u> &vertices,
        float constantDepthBias, float slopeScaleDepthBias);

std::uint32_t NativeLlvmPipeD24Depth(float depth);

[[maybe_unused]] bool NativeLlvmPipePerspectiveUvAtTexel(
        const std::array<NativePerspectiveProjectedPoint, 3u> &vertices,
        const std::array<Vec2, 3u> &vertexUv,
        int texelX, int texelY, Vec2 *uv);

struct PreparedPerspectiveScalar {
    struct Fan {
        std::array<NativeRasterPoint, 3u> raster{};
        std::array<float, 3u> inverseWPlane{};
        std::array<float, 3u> valuePlane{};
        bool valid = false;
    };
    std::array<Fan, 10u> fans{};
    std::size_t count = 0u;
    bool coverage = true;
    bool perspective = true;

    static void PreparePlanes(
            Fan *fan,
            const std::array<NativePerspectiveProjectedPoint, 3u> &vertices,
            const std::array<float, 3u> &values, bool perspective) {
        std::array<float, 3u> inverseW{};
        std::array<float, 3u> valueOverW{};
        for (std::size_t vertex = 0u; vertex < vertices.size(); ++vertex) {
            inverseW[vertex] = vertices[vertex].inverseW;
            valueOverW[vertex] = values[vertex] * inverseW[vertex];
        }
        fan->valid = (!perspective || NativeLlvmPipePlaneCoefficients(
                                vertices, inverseW, &fan->inverseWPlane)) &&
                NativeLlvmPipePlaneCoefficients(
                        vertices, perspective ? valueOverW : values,
                        &fan->valuePlane);
    }

    void PrepareOriginal(
            const std::array<NativePerspectiveProjectedPoint, 3u> &vertices,
            const std::array<float, 3u> &values, bool perspectiveValue) {
        count = 1u;
        coverage = false;
        perspective = perspectiveValue;
        PreparePlanes(&fans[0u], vertices, values, perspective);
    }

    void PrepareClipped(const std::array<NativeClipPoint, 3u> &clip,
                        std::uint32_t size, bool rasterDepth = false) {
        std::array<NativeClipPoint, 12u> polygon{};
        const std::size_t vertices = NativeD3DClipPolygon(clip, &polygon, size);
        count = 0u;
        coverage = true;
        perspective = !rasterDepth;
        for (std::size_t index = 1u; index + 1u < vertices; ++index) {
            const std::array<NativeClipPoint, 3u> fan{{
                    polygon[0u], polygon[index], polygon[index + 1u]}};
            Fan &destination = fans[count++];
            std::array<NativePerspectiveProjectedPoint, 3u> projected{};
            std::array<float, 3u> values{};
            for (std::size_t vertex = 0u; vertex < fan.size(); ++vertex) {
                const float inverseW = 1.0f / fan[vertex].w;
                const float windowX = std::fma(
                        fan[vertex].x * inverseW, size * 0.5f - 1.0f,
                        size * 0.5f);
                const float windowY = std::fma(
                        fan[vertex].y * inverseW, size * 0.5f - 1.0f,
                        size * 0.5f);
                destination.raster[vertex] = {
                        NativeLlvmPipeRasterCoordinate(windowX, 0),
                        NativeLlvmPipeRasterCoordinate(windowY, 0)};
                projected[vertex].inverseW = inverseW;
                projected[vertex].interpolationX = windowX;
                projected[vertex].interpolationY = windowY;
                values[vertex] = rasterDepth
                        ? std::fma(fan[vertex].z * inverseW, 0.5f, 0.5f)
                        : fan[vertex].value;
            }
            PreparePlanes(&destination, projected, values, perspective);
        }
    }

    float Sample(int coverageX, int coverageY, int sampleX, int sampleY) const {
        const NativeRasterPoint sample{
                static_cast<std::int64_t>(coverageX) * 256,
                static_cast<std::int64_t>(coverageY) * 256};
        for (std::size_t index = 0u; index < count; ++index) {
            const Fan &fan = fans[index];
            if (coverage) {
                const std::array<NativeRasterPoint, 12u> polygon{{
                        fan.raster[0u], fan.raster[1u], fan.raster[2u]}};
                if (!NativeFixedPolygonCoversSample(polygon, 3u, sample)) {
                    continue;
                }
            }
            if (!fan.valid) break;
            const float x = static_cast<float>(sampleX);
            const float y = static_cast<float>(sampleY);
            if (!perspective) {
                return NativeLlvmPipeEvaluatePlane(fan.valuePlane, x, y);
            }
            const float inverseW = NativeLlvmPipeEvaluatePlane(
                    fan.inverseWPlane, x, y);
            if (inverseW == 0.0f || !std::isfinite(inverseW)) break;
            const float perspectiveW = 1.0f / inverseW;
            return NativeLlvmPipeEvaluatePlane(fan.valuePlane, x, y) *
                    perspectiveW;
        }
        return std::numeric_limits<float>::infinity();
    }
};

struct PreparedPerspectiveTriangle {
    std::array<NativePerspectiveProjectedPoint, 3u> vertices{};
    std::array<NativeClipPoint, 3u> clip{};
    std::array<NativeRasterPoint, 12u> raster{};
    std::size_t rasterCount = 0u;
    PreparedPerspectiveScalar u;
    PreparedPerspectiveScalar v;
    PreparedPerspectiveScalar depth;
    PreparedPerspectiveScalar color;
    bool uvReady = false;
    bool depthReady = false;
    bool colorReady = false;
    bool biasReady = false;
    float bias = 0.0f;

    void Prepare(const TraceTriangle &triangle,
                 const AlphaRasterFootprint &footprint) {
        uvReady = depthReady = colorReady = biasReady = false;
        const NativePerspectiveProjector projector(triangle, footprint);
        vertices[0u] = projector.Project(triangle.a, triangle.nativeLocalA);
        vertices[1u] = projector.Project(
                triangle.a + triangle.edge1,
                triangle.nativeLocalA + triangle.nativeLocalEdge1);
        vertices[2u] = projector.Project(
                triangle.a + triangle.edge2,
                triangle.nativeLocalA + triangle.nativeLocalEdge2);
        for (std::size_t vertex = 0u; vertex < vertices.size(); ++vertex) {
            const auto &point = vertices[vertex];
            clip[vertex] = {point.clipX, point.clipY, point.clipZ, point.clipW};
        }
        std::array<NativeClipPoint, 12u> polygon{};
        rasterCount = NativeD3DClipPolygon(clip, &polygon, footprint.shadowMapSize);
        for (std::size_t index = 0u; index < rasterCount; ++index) {
            const float inverseW = 1.0f / polygon[index].w;
            const float size = static_cast<float>(footprint.shadowMapSize);
            const float windowX = std::fma(
                    polygon[index].x * inverseW, size * 0.5f - 1.0f,
                    size * 0.5f);
            const float windowY = std::fma(
                    polygon[index].y * inverseW, size * 0.5f - 1.0f,
                    size * 0.5f);
            raster[index] = {NativeLlvmPipeRasterCoordinate(windowX, 0),
                             NativeLlvmPipeRasterCoordinate(windowY, 0)};
        }
    }

    bool Covers(int x, int y) const {
        return NativeFixedPolygonCoversSample(
                raster, rasterCount,
                {static_cast<std::int64_t>(x) * 256,
                 static_cast<std::int64_t>(y) * 256});
    }
};

class PreparedPerspectiveTriangles {
public:
    PreparedPerspectiveTriangle *Get(
            const TraceTriangle &triangle, const AlphaRasterFootprint &footprint) {
        if (!entries_) entries_ = std::make_unique<Entry[]>(SlotCount);
        const auto projection = reinterpret_cast<std::uintptr_t>(
                footprint.perspectiveProjection);
        const auto source = reinterpret_cast<std::uintptr_t>(&triangle);
        const std::size_t slot = ((projection >> 4u) ^ (projection >> 17u) ^
                (source >> 4u) ^ (source >> 13u)) % SlotCount;
        Entry &entry = entries_[slot];
        if (entry.triangle != &triangle ||
            entry.projection != footprint.perspectiveProjection) {
            entry.prepared.Prepare(triangle, footprint);
            entry.triangle = &triangle;
            entry.projection = footprint.perspectiveProjection;
        }
        return &entry.prepared;
    }

private:
    // Per-worker, per-bake storage only. Collisions recompute the identical
    // setup, and the 64-worker cap bounds total retained storage to 64 MiB.
    static constexpr std::size_t SlotCount = 256u;
    struct Entry {
        const TraceTriangle *triangle = nullptr;
        const void *projection = nullptr;
        PreparedPerspectiveTriangle prepared;
    };
    static_assert(sizeof(Entry) * SlotCount <= 1024u * 1024u);
    std::unique_ptr<Entry[]> entries_;
};

PreparedPerspectiveTriangle *PreparedPerspectiveFor(
        const TraceTriangle &triangle, const AlphaRasterFootprint &footprint);

bool PerspectiveTriangleUvAtTexel(
        const TraceTriangle &triangle,
        const AlphaRasterFootprint &footprint,
        int texelX, int texelY, Vec2 *uv);

float NativePerspectiveRasterDepth(
        const TraceTriangle &triangle,
        const AlphaRasterFootprint &footprint);

float NativePerspectiveShadowColorDepthAtSample(
        const TraceTriangle &triangle,
        const AlphaRasterFootprint &footprint,
        int sampleTexelX, int sampleTexelY);

float NativePerspectiveShadowColorDepth(
        const TraceTriangle &triangle,
        const AlphaRasterFootprint &footprint);

float ShadowRasterDepthBias(
        const TraceTriangle &triangle,
        const AlphaRasterFootprint &footprint);

struct PreparedOrthographicTriangle {
    Vec3 crossDirectionEdge2{};
    float determinant = 0.0f;
    float inverseDeterminant = 0.0f;
    std::array<NativeClipPoint, 3u> clipVertices{};
    std::array<NativeRasterPoint, 12u> rasterPolygon{};
    std::array<NativeRasterEdge, 3u> rasterEdges{};
    std::uint8_t rasterVertexCount = 0u;
    bool hasTriangleRasterEdges = false;
    std::uint16_t minimumTileX = 1u;
    std::uint16_t maximumTileX = 0u;
    std::uint16_t minimumTileY = 1u;
    std::uint16_t maximumTileY = 0u;
    float rasterDepthBias = 0.0f;
    float alphaMipLevel = 0.0f;
    std::uint32_t alphaSamplerIndex = InvalidIndex;
};

void NativePreparedOpaqueDistances4(
        const TraceTriangle &triangle,
        const PreparedOrthographicTriangle &prepared,
        const std::array<const Vec3 *, 4u> &origins,
        std::array<float, 4u> *distances);

struct PreparedOrthographicProjection {
    static constexpr std::uint32_t TileSize = 4u;
    std::uint32_t tileCount = 2048u / TileSize;
    static constexpr std::size_t TileSampleCount = TileSize * TileSize;
    std::array<NativeShaderRow, 3u> textureRows{};
    AlphaRasterFootprint footprint{};
    std::vector<PreparedOrthographicTriangle> triangles;
    std::vector<PreparedAlphaSampler> alphaSamplers;
    std::vector<std::uint32_t> tileOffsets;
    std::vector<std::uint32_t> tileTriangles;
    mutable std::unique_ptr<std::uint64_t[]> shadowTexelCache;
    mutable std::unique_ptr<std::atomic<std::uint8_t>[]> shadowTileStates;
};

class TriangleBvh {
public:
    TriangleBvh() = default;
    // Without nodes (buildNodes false) the BVH only holds the triangles:
    // the GPU bake rasterizes them and never traces rays.
    explicit TriangleBvh(std::vector<TraceTriangle> triangles,
                         bool castersPreFiltered = false, bool buildNodes = true)
            : triangles_(std::move(triangles)),
              castersPreFiltered_(castersPreFiltered) {
        for (const TraceTriangle &triangle : triangles_) {
            maximumShadowDepthOffset_ = std::max(
                    maximumShadowDepthOffset_, triangle.shadowDepthOffset);
        }
        if (!buildNodes) return;
        indices_.resize(triangles_.size());
        std::iota(indices_.begin(), indices_.end(), 0u);
        nodes_.reserve(triangles_.empty() ? 0u : triangles_.size() * 2u);
        if (!triangles_.empty()) root_ = Build(0u, indices_.size());
    }

    const std::vector<TraceTriangle> &Triangles() const { return triangles_; }

    PreparedOrthographicProjection PrepareOrthographicProjection(
            const Vec3 &direction, const AlphaRasterFootprint &footprint,
            bool applyShadowDepthOffset) const {
        PreparedOrthographicProjection prepared;
        prepared.tileCount = footprint.shadowMapSize /
                PreparedOrthographicProjection::TileSize;
        prepared.triangles.resize(triangles_.size());
        for (std::size_t triangleIndex = 0u;
             triangleIndex < triangles_.size(); ++triangleIndex) {
            const TraceTriangle &triangle = triangles_[triangleIndex];
            PreparedOrthographicTriangle &destination =
                    prepared.triangles[triangleIndex];
            destination.crossDirectionEdge2 =
                    Cross(direction, triangle.edge2);
            destination.determinant = Dot(
                    triangle.edge1, destination.crossDirectionEdge2);
            if (triangle.doubleSided
                        ? std::fabs(destination.determinant) < 1.0e-9f
                        : destination.determinant <= 1.0e-9f) {
                continue;
            }
            destination.inverseDeterminant =
                    1.0f / destination.determinant;
            destination.rasterDepthBias =
                    ShadowRasterDepthBias(triangle, footprint);

            NativeShaderRow orthographicX{
                    footprint.orthographicViewX[0u],
                    footprint.orthographicViewX[1u],
                    footprint.orthographicViewX[2u],
                    footprint.orthographicViewX[3u]};
            NativeShaderRow orthographicY{
                    footprint.orthographicViewY[0u],
                    footprint.orthographicViewY[1u],
                    footprint.orthographicViewY[2u],
                    footprint.orthographicViewY[3u]};
            NativeShaderRow orthographicZ{
                    footprint.orthographicViewZ[0u],
                    footprint.orthographicViewZ[1u],
                    footprint.orthographicViewZ[2u],
                    footprint.orthographicViewZ[3u]};
            const NativeShaderRow orthographicViewY = orthographicY;
            if (triangle.hasNativeLocalTransform) {
                orthographicX = NativeFloatComposeShaderRow(
                        triangle.nativeWorldTransform, orthographicX);
                if (!footprint.orthographicExtendedVertical) {
                    orthographicY = NativeFloatComposeShaderRow(
                            triangle.nativeWorldTransform, orthographicY);
                }
                orthographicZ = NativeFloatComposeShaderRow(
                        triangle.nativeWorldTransform, orthographicZ);
            }
            const auto scaleRow = [](NativeShaderRow row, float scale) {
                return NativeShaderRow{
                        row.x * scale, row.y * scale,
                        row.z * scale, row.w * scale};
            };
            orthographicX = scaleRow(
                    orthographicX, footprint.orthographicScaleX);
            if (footprint.orthographicExtendedVertical) {
                const Vec3 row{
                        orthographicViewY.x, orthographicViewY.y,
                        orthographicViewY.z};
                const auto projected = [&](const Vec3 &basis,
                                           float translation,
                                           bool includeOffset) {
                    long double value =
                            static_cast<long double>(basis.x) * row.x;
                    value += static_cast<long double>(basis.y) * row.y;
                    value += static_cast<long double>(basis.z) * row.z;
                    value += translation;
                    value *= footprint.orthographicVerticalScaleY;
                    if (includeOffset) {
                        value += footprint.orthographicVerticalOffsetY;
                    }
                    return static_cast<float>(value);
                };
                if (triangle.hasNativeLocalTransform) {
                    orthographicY = {
                            projected(ToVec3(
                                              triangle.nativeWorldTransform
                                                      .basisX),
                                      0.0f, false),
                            projected(ToVec3(
                                              triangle.nativeWorldTransform
                                                      .basisY),
                                      0.0f, false),
                            projected(ToVec3(
                                              triangle.nativeWorldTransform
                                                      .basisZ),
                                      0.0f, false),
                            projected(ToVec3(
                                              triangle.nativeWorldTransform
                                                      .translation),
                                      orthographicViewY.w, true)};
                } else {
                    orthographicY = {
                            projected({1.0f, 0.0f, 0.0f}, 0.0f, false),
                            projected({0.0f, 1.0f, 0.0f}, 0.0f, false),
                            projected({0.0f, 0.0f, 1.0f}, 0.0f, false),
                            projected({}, orthographicViewY.w, true)};
                }
            } else {
                orthographicY = scaleRow(
                        orthographicY, footprint.orthographicScaleY);
            }
            orthographicZ = scaleRow(
                    orthographicZ, footprint.orthographicScaleZ);
            orthographicZ.w += footprint.orthographicTranslateZ;
            if (applyShadowDepthOffset) {
                orthographicZ.w += triangle.shadowDepthOffset *
                        footprint.orthographicScaleZ;
            }
            const std::array<Vec3, 3u> rasterVertices{{
                    triangle.a,
                    triangle.a + triangle.edge1,
                    triangle.a + triangle.edge2}};
            const std::array<Vec3, 3u> localRasterVertices{{
                    triangle.nativeLocalA,
                    triangle.nativeLocalA + triangle.nativeLocalEdge1,
                    triangle.nativeLocalA + triangle.nativeLocalEdge2}};
            for (std::size_t vertex = 0u; vertex < 3u; ++vertex) {
                const Vec3 &shaderPoint = triangle.hasNativeLocalTransform
                        ? localRasterVertices[vertex]
                        : rasterVertices[vertex];
                const auto dp4 = [&](const NativeShaderRow &row) {
                    return NativeShaderDp4(
                            shaderPoint, {row.x, row.y, row.z}, row.w);
                };
                destination.clipVertices[vertex] = {
                        dp4(orthographicX), dp4(orthographicY),
                        dp4(orthographicZ), 1.0f};
            }
            std::array<NativeClipPoint, 12u> clippedPolygon{};
            const std::size_t clippedVertexCount = NativeD3DClipPolygon(
                    destination.clipVertices, &clippedPolygon, footprint.shadowMapSize);
            destination.rasterVertexCount = static_cast<std::uint8_t>(
                    clippedVertexCount);
            for (std::size_t vertex = 0u;
                 vertex < clippedVertexCount; ++vertex) {
                const float inverseW = 1.0f / clippedPolygon[vertex].w;
                const float windowX = std::fma(
                        clippedPolygon[vertex].x * inverseW,
                        footprint.shadowMapSize * 0.5f - 1.0f,
                        footprint.shadowMapSize * 0.5f);
                const float windowY = std::fma(
                        clippedPolygon[vertex].y * inverseW,
                        footprint.shadowMapSize * 0.5f - 1.0f,
                        footprint.shadowMapSize * 0.5f);
                destination.rasterPolygon[vertex] = {
                        NativeLlvmPipeRasterCoordinate(windowX, 0),
                        NativeLlvmPipeRasterCoordinate(windowY, 0)};
            }
            if (clippedVertexCount == 3u) {
                destination.hasTriangleRasterEdges =
                        NativePrepareTriangleRasterEdges(
                                destination.rasterPolygon,
                                &destination.rasterEdges);
                if (!destination.hasTriangleRasterEdges) {
                    destination.rasterVertexCount = 0u;
                    continue;
                }
            }
            if (clippedVertexCount >= 3u) {
                std::int64_t minimumX =
                        destination.rasterPolygon[0u].x;
                std::int64_t maximumX = minimumX;
                std::int64_t minimumY =
                        destination.rasterPolygon[0u].y;
                std::int64_t maximumY = minimumY;
                for (std::size_t vertex = 1u;
                     vertex < clippedVertexCount; ++vertex) {
                    minimumX = std::min(
                            minimumX, destination.rasterPolygon[vertex].x);
                    maximumX = std::max(
                            maximumX, destination.rasterPolygon[vertex].x);
                    minimumY = std::min(
                            minimumY, destination.rasterPolygon[vertex].y);
                    maximumY = std::max(
                            maximumY, destination.rasterPolygon[vertex].y);
                }
                const auto floorDiv256 = [](std::int64_t value) {
                    return value >= 0 ? value / 256
                            : -((-value + 255) / 256);
                };
                const auto ceilDiv256 = [](std::int64_t value) {
                    return value >= 0 ? (value + 255) / 256
                            : -((-value) / 256);
                };
                const auto tileCoordinate = [&](std::int64_t pixel) {
                    return static_cast<std::uint16_t>(std::clamp<std::int64_t>(
                            pixel / static_cast<std::int64_t>(
                                            PreparedOrthographicProjection::
                                                    TileSize),
                            0,
                            prepared.tileCount - 1u));
                };
                const std::int64_t minimumPixelX = ceilDiv256(minimumX);
                const std::int64_t maximumPixelX = floorDiv256(maximumX);
                const std::int64_t minimumPixelY = ceilDiv256(minimumY);
                const std::int64_t maximumPixelY = floorDiv256(maximumY);
                if (minimumPixelX <= maximumPixelX &&
                    minimumPixelY <= maximumPixelY) {
                    destination.minimumTileX = tileCoordinate(minimumPixelX);
                    destination.maximumTileX = tileCoordinate(maximumPixelX);
                    destination.minimumTileY = tileCoordinate(minimumPixelY);
                    destination.maximumTileY = tileCoordinate(maximumPixelY);
                }
            }
            if (triangle.alphaTexture != nullptr &&
                triangle.alphaCompare != 6u) {
                const auto powerOfTwo = [](std::uint32_t value) {
                    return value != 0u && (value & (value - 1u)) == 0u;
                };
                const bool alphaPowerOfTwoWrap =
                        triangle.alphaAddress[0u] == 0u &&
                        triangle.alphaAddress[1u] == 0u &&
                        powerOfTwo(triangle.alphaTexture->width) &&
                        powerOfTwo(triangle.alphaTexture->height) &&
                        std::all_of(
                                triangle.alphaTexture->mipLevels.begin(),
                                triangle.alphaTexture->mipLevels.end(),
                                [&](const auto &level) {
                                    return powerOfTwo(level.width) &&
                                            powerOfTwo(level.height);
                                });
                const float x1 = Dot(triangle.edge1, footprint.side) *
                        footprint.pixelsPerWorldX;
                const float y1 = Dot(triangle.edge1, footprint.up) *
                        footprint.pixelsPerWorldY;
                const float x2 = Dot(triangle.edge2, footprint.side) *
                        footprint.pixelsPerWorldX;
                const float y2 = Dot(triangle.edge2, footprint.up) *
                        footprint.pixelsPerWorldY;
                const float screenDeterminant = x1 * y2 - y1 * x2;
                if (std::fabs(screenDeterminant) > 1.0e-12f) {
                    const float inverseScreen = 1.0f / screenDeterminant;
                    const float duDx =
                            (triangle.uvEdge1.x * y2 -
                             y1 * triangle.uvEdge2.x) * inverseScreen;
                    const float dvDx =
                            (triangle.uvEdge1.y * y2 -
                             y1 * triangle.uvEdge2.y) * inverseScreen;
                    const float duDy =
                            (x1 * triangle.uvEdge2.x -
                             triangle.uvEdge1.x * x2) * inverseScreen;
                    const float dvDy =
                            (x1 * triangle.uvEdge2.y -
                             triangle.uvEdge1.y * x2) * inverseScreen;
                    const float textureWidth = static_cast<float>(
                            triangle.alphaTexture->width);
                    const float textureHeight = static_cast<float>(
                            triangle.alphaTexture->height);
                    const float rhoX = std::sqrt(
                            duDx * duDx * textureWidth * textureWidth +
                            dvDx * dvDx * textureHeight * textureHeight);
                    const float rhoY = std::sqrt(
                            duDy * duDy * textureWidth * textureWidth +
                            dvDy * dvDy * textureHeight * textureHeight);
                    destination.alphaMipLevel = NativeHardwareMipLevel(
                            std::max(rhoX, rhoY),
                            std::numeric_limits<float>::max());
                }
                const std::uint32_t maximumLevel =
                        triangle.alphaTexture->mipLevels.empty()
                        ? 0u
                        : static_cast<std::uint32_t>(
                                  triangle.alphaTexture->mipLevels.size() -
                                  1u);
                const float lod = std::clamp(
                        destination.alphaMipLevel +
                                triangle.alphaMipLodBias,
                        0.0f, static_cast<float>(maximumLevel));
                const std::uint32_t alphaLowerLevel =
                        static_cast<std::uint32_t>(std::floor(lod));
                const std::uint32_t alphaUpperLevel = std::min(
                        alphaLowerLevel + 1u, maximumLevel);
                const std::uint8_t alphaMipWeight =
                        static_cast<std::uint8_t>(std::min(
                                255u, static_cast<std::uint32_t>(
                                              (lod - static_cast<float>(
                                                             alphaLowerLevel)) *
                                              256.0f)));
                PreparedAlphaSampler sampler;
                sampler.mipWeight = alphaMipWeight;
                sampler.powerOfTwoWrap = alphaPowerOfTwoWrap;
                sampler.sourceValid =
                        triangle.alphaTexture->width != 0u &&
                        triangle.alphaTexture->height != 0u &&
                        triangle.alphaTexture->rgbaPixels.size() ==
                                static_cast<std::size_t>(
                                        triangle.alphaTexture->width) *
                                        triangle.alphaTexture->height * 4u;
                const auto prepareLevel = [&](std::uint32_t level) {
                    PreparedAlphaLevel result;
                    const bool useMip =
                            level < triangle.alphaTexture->mipLevels.size();
                    result.width = useMip
                            ? triangle.alphaTexture->mipLevels[level].width
                            : triangle.alphaTexture->width;
                    result.height = useMip
                            ? triangle.alphaTexture->mipLevels[level].height
                            : triangle.alphaTexture->height;
                    const auto &pixels = useMip
                            ? triangle.alphaTexture->mipLevels[level]
                                      .rgbaPixels
                            : triangle.alphaTexture->rgbaPixels;
                    if (result.width != 0u && result.height != 0u &&
                        pixels.size() == static_cast<std::size_t>(
                                                 result.width) *
                                        result.height * 4u) {
                        result.pixels = pixels.data();
                    }
                    return result;
                };
                sampler.levels = {{prepareLevel(alphaLowerLevel),
                                   prepareLevel(alphaUpperLevel)}};
                destination.alphaSamplerIndex =
                        static_cast<std::uint32_t>(
                                prepared.alphaSamplers.size());
                prepared.alphaSamplers.push_back(sampler);
            }
        }
        const std::size_t tileTotal =
                prepared.tileCount *
                prepared.tileCount;
        std::vector<std::uint32_t> tileCounts(tileTotal, 0u);
        for (const PreparedOrthographicTriangle &triangle :
             prepared.triangles) {
            if (triangle.minimumTileX > triangle.maximumTileX ||
                triangle.minimumTileY > triangle.maximumTileY) {
                continue;
            }
            for (std::uint32_t tileY = triangle.minimumTileY;
                 tileY <= triangle.maximumTileY; ++tileY) {
                std::uint32_t minimumTileX = triangle.minimumTileX;
                std::uint32_t maximumTileX = triangle.maximumTileX;
                if (triangle.hasTriangleRasterEdges &&
                    !NativeTriangleRasterTileSpan(
                            triangle.rasterEdges, tileY,
                            PreparedOrthographicProjection::TileSize,
                            &minimumTileX, &maximumTileX)) {
                    continue;
                }
                for (std::uint32_t tileX = minimumTileX;
                     tileX <= maximumTileX; ++tileX) {
                    ++tileCounts[tileY *
                            prepared.tileCount +
                            tileX];
                }
            }
        }
        prepared.tileOffsets.resize(tileTotal + 1u, 0u);
        for (std::size_t tile = 0u; tile < tileTotal; ++tile) {
            prepared.tileOffsets[tile + 1u] =
                    prepared.tileOffsets[tile] + tileCounts[tile];
        }
        prepared.tileTriangles.resize(prepared.tileOffsets.back());
        std::vector<std::uint32_t> tileCursors = prepared.tileOffsets;
        for (std::uint32_t triangleIndex = 0u;
             triangleIndex < prepared.triangles.size(); ++triangleIndex) {
            const PreparedOrthographicTriangle &triangle =
                    prepared.triangles[triangleIndex];
            if (triangle.minimumTileX > triangle.maximumTileX ||
                triangle.minimumTileY > triangle.maximumTileY) {
                continue;
            }
            for (std::uint32_t tileY = triangle.minimumTileY;
                 tileY <= triangle.maximumTileY; ++tileY) {
                std::uint32_t minimumTileX = triangle.minimumTileX;
                std::uint32_t maximumTileX = triangle.maximumTileX;
                if (triangle.hasTriangleRasterEdges &&
                    !NativeTriangleRasterTileSpan(
                            triangle.rasterEdges, tileY,
                            PreparedOrthographicProjection::TileSize,
                            &minimumTileX, &maximumTileX)) {
                    continue;
                }
                for (std::uint32_t tileX = minimumTileX;
                     tileX <= maximumTileX; ++tileX) {
                    const std::size_t tile = tileY *
                            prepared.tileCount + tileX;
                    prepared.tileTriangles[tileCursors[tile]++] =
                            triangleIndex;
                }
            }
        }
        const std::size_t ShadowTexelCount =
                static_cast<std::size_t>(footprint.shadowMapSize) * footprint.shadowMapSize;
        prepared.shadowTexelCache =
                std::make_unique<std::uint64_t[]>(ShadowTexelCount);
        const std::size_t ShadowTileCount =
                prepared.tileCount *
                prepared.tileCount;
        prepared.shadowTileStates =
                std::make_unique<std::atomic<std::uint8_t>[]>(
                        ShadowTileCount);
        for (std::size_t tile = 0u; tile < ShadowTileCount; ++tile) {
            prepared.shadowTileStates[tile].store(
                    0u, std::memory_order_relaxed);
        }
        return prepared;
    }

    bool Occluded(const Vec3 &origin, const Vec3 &direction,
                  float minimumDistance, float maximumDistance,
                  std::uint32_t ignoredTriangle,
                  std::uint32_t *hitTriangle = nullptr) const {
        if (root_ == InvalidIndex) return false;
        std::array<std::uint32_t, 128u> stack{};
        std::size_t stackSize = 0u;
        stack[stackSize++] = root_;
        while (stackSize != 0u) {
            const BvhNode &node = nodes_[stack[--stackSize]];
            if (!IntersectBounds(
                        node.bounds, origin, direction,
                        minimumDistance, maximumDistance)) {
                continue;
            }
            if (node.count != 0u) {
                for (std::uint32_t offset = 0u; offset < node.count; ++offset) {
                    const std::uint32_t triangleIndex =
                            indices_[node.first + offset];
                    if (triangleIndex == ignoredTriangle) continue;
                    if (IntersectTriangle(
                                triangles_[triangleIndex], origin, direction,
                                minimumDistance, maximumDistance, nullptr)) {
                        if (hitTriangle != nullptr) *hitTriangle = triangleIndex;
                        return true;
                    }
                }
                continue;
            }
            if (node.left != InvalidIndex && stackSize < stack.size()) {
                stack[stackSize++] = node.left;
            }
            if (node.right != InvalidIndex && stackSize < stack.size()) {
                stack[stackSize++] = node.right;
            }
        }
        return false;
    }

    bool NearestIntersection(
            const Vec3 &origin, const Vec3 &direction,
            float minimumDistance, float maximumDistance,
            float *hitDistance, std::uint32_t *hitTriangle,
            bool includeRootVpackerCell = true,
            bool vpackerOnly = false,
            const AlphaRasterFootprint *alphaFootprint = nullptr,
            std::uint32_t ignoredInstance = InvalidIndex,
            const sandbox::PhysicsSandboxRenderScene *mipScene = nullptr,
            const std::vector<std::uint32_t> *activeMipLevels = nullptr,
            bool applyShadowDepthOffset = false,
            const PreparedOrthographicProjection *prepared = nullptr) const {
        if (root_ == InvalidIndex) return false;
        float nearest = maximumDistance;
        float nearestRasterDepth = std::numeric_limits<float>::infinity();
        std::uint32_t nearestRasterDepthD24 = 0x00ffffffu;
        std::uint32_t nearestTriangle = InvalidIndex;
        std::array<std::uint32_t, 128u> stack{};
        std::size_t stackSize = 0u;
        stack[stackSize++] = root_;
        Vec3 traversalExpansion{};
        if (alphaFootprint != nullptr) {
            const float pixelWorld = 2.0f * std::max(
                    1.0f / std::max(
                            alphaFootprint->pixelsPerWorldX, 1.0e-6f),
                    1.0f / std::max(
                            alphaFootprint->pixelsPerWorldY, 1.0e-6f));
            traversalExpansion = {pixelWorld, pixelWorld, pixelWorld};
        }
        const float traversalMinimumDistance =
                minimumDistance - (applyShadowDepthOffset
                        ? maximumShadowDepthOffset_ : 0.0f);
        const auto testTriangle = [&](std::uint32_t triangleIndex) {
            if (!castersPreFiltered_) {
                if (!includeRootVpackerCell &&
                    triangles_[triangleIndex].rootVpackerCell) {
                    return;
                }
                if (vpackerOnly
                            ? !triangles_[triangleIndex].vpackerCaster
                            : !triangles_[triangleIndex].staticVisionCaster) {
                    return;
                }
            }
            if (ignoredInstance != InvalidIndex &&
                triangles_[triangleIndex].instanceIndex == ignoredInstance) {
                return;
            }
            // Static VPacker/root filtering does not preselect a perspective
            // light's MIP level. That choice belongs to each projection.
            if (mipScene != nullptr &&
                activeMipLevels != nullptr &&
                triangles_[triangleIndex].instanceIndex <
                        mipScene->instances.size()) {
                const auto &instance = mipScene->instances[
                        triangles_[triangleIndex].instanceIndex];
                for (const auto &binding : instance.mipBindings) {
                    if (binding.selectorIndex >= activeMipLevels->size() ||
                        (*activeMipLevels)[binding.selectorIndex] !=
                                binding.level) {
                        return;
                    }
                }
            }
            float distance = maximumDistance;
            const PreparedOrthographicTriangle *preparedTriangle =
                    prepared != nullptr &&
                            triangleIndex < prepared->triangles.size()
                    ? &prepared->triangles[triangleIndex] : nullptr;
            const bool intersects = IntersectTriangle(
                    triangles_[triangleIndex], origin, direction,
                    minimumDistance,
                    alphaFootprint != nullptr ? maximumDistance : nearest,
                    &distance, alphaFootprint,
                    applyShadowDepthOffset, preparedTriangle);
            if (!intersects) return;
            const float rasterBias = alphaFootprint != nullptr
                    ? preparedTriangle != nullptr
                            ? preparedTriangle->rasterDepthBias
                            : ShadowRasterDepthBias(
                                      triangles_[triangleIndex],
                                      *alphaFootprint)
                    : 0.0f;
            float rasterDepth = distance;
            if (alphaFootprint != nullptr) {
                if (alphaFootprint->perspective) {
                    if (std::getenv(
                                "FOREVERVIEWER_LIGHTMAP_TRACE_ANALYTIC_SPOT_DEPTH") !=
                        nullptr) {
                        const float casterZ = distance * Dot(
                                direction,
                                alphaFootprint->perspectiveDov);
                        const float depthRange =
                                alphaFootprint->perspectiveFarZ -
                                alphaFootprint->perspectiveNearZ;
                        rasterDepth = alphaFootprint->perspectiveFarZ *
                                        (casterZ -
                                         alphaFootprint->perspectiveNearZ) /
                                        (depthRange * casterZ) +
                                rasterBias;
                    } else {
                        rasterDepth = NativePerspectiveRasterDepth(
                                              triangles_[triangleIndex],
                                              *alphaFootprint) +
                                rasterBias;
                    }
                } else {
                    rasterDepth = distance *
                                    alphaFootprint->inverseDepthRange +
                            rasterBias;
                }
            }
            const TraceTriangle *nearestCandidate =
                    nearestTriangle != InvalidIndex
                    ? &triangles_[nearestTriangle] : nullptr;
            const bool precedesOnEqualDepth =
                    nearestCandidate != nullptr &&
                    (alphaFootprint != nullptr &&
                             alphaFootprint->perspective
                     ? NativeShadowSubmissionPrecedes(
                               triangles_[triangleIndex],
                               *nearestCandidate, *alphaFootprint)
                     : triangles_[triangleIndex].instanceIndex >
                                       nearestCandidate->instanceIndex ||
                               (triangles_[triangleIndex].instanceIndex ==
                                        nearestCandidate->instanceIndex &&
                                triangles_[triangleIndex]
                                                .sourceTriangleIndex <
                                        nearestCandidate
                                                ->sourceTriangleIndex));
            const std::uint32_t rasterDepthD24 =
                    alphaFootprint != nullptr
                    ? NativeLlvmPipeD24Depth(rasterDepth) : 0u;
            const bool nearer = alphaFootprint != nullptr
                    ? (rasterDepthD24 < nearestRasterDepthD24 ||
                       (rasterDepthD24 == nearestRasterDepthD24 &&
                        precedesOnEqualDepth))
                    : rasterDepth < nearestRasterDepth;
            if (nearer) {
                nearest = distance;
                nearestRasterDepth = rasterDepth;
                nearestRasterDepthD24 = rasterDepthD24;
                nearestTriangle = triangleIndex;
            }
        };
        if (prepared != nullptr && alphaFootprint != nullptr &&
            !alphaFootprint->perspective &&
            !prepared->tileOffsets.empty()) {
            const int texelX = std::clamp(
                    alphaFootprint->orthographicTexelX, 0, static_cast<int>(alphaFootprint->shadowMapSize) - 1);
            const int texelY = std::clamp(
                    alphaFootprint->orthographicTexelY, 0, static_cast<int>(alphaFootprint->shadowMapSize) - 1);
            const std::uint32_t tileX = static_cast<std::uint32_t>(texelX) /
                    PreparedOrthographicProjection::TileSize;
            const std::uint32_t tileY = static_cast<std::uint32_t>(texelY) /
                    PreparedOrthographicProjection::TileSize;
            const std::size_t tile = tileY *
                    prepared->tileCount + tileX;
            for (std::uint32_t offset = prepared->tileOffsets[tile];
                 offset < prepared->tileOffsets[tile + 1u]; ++offset) {
                testTriangle(prepared->tileTriangles[offset]);
            }
            if (nearestTriangle == InvalidIndex) return false;
            if (hitDistance != nullptr) *hitDistance = nearest;
            if (hitTriangle != nullptr) *hitTriangle = nearestTriangle;
            return true;
        }
        while (stackSize != 0u) {
            const BvhNode &node = nodes_[stack[--stackSize]];
            Aabb traversalBounds = node.bounds;
            if (alphaFootprint != nullptr) {
                traversalBounds.minimum =
                        traversalBounds.minimum - traversalExpansion;
                traversalBounds.maximum =
                        traversalBounds.maximum + traversalExpansion;
            }
            if (!IntersectBounds(
                        traversalBounds, origin, direction,
                        traversalMinimumDistance,
                        alphaFootprint != nullptr ? maximumDistance : nearest)) {
                continue;
            }
            if (node.count != 0u) {
                for (std::uint32_t offset = 0u; offset < node.count; ++offset) {
                    const std::uint32_t triangleIndex =
                            indices_[node.first + offset];
                    testTriangle(triangleIndex);
                }
                continue;
            }
            if (node.left != InvalidIndex && stackSize < stack.size()) {
                stack[stackSize++] = node.left;
            }
            if (node.right != InvalidIndex && stackSize < stack.size()) {
                stack[stackSize++] = node.right;
            }
        }
        if (nearestTriangle == InvalidIndex) return false;
        if (hitDistance != nullptr) *hitDistance = nearest;
        if (hitTriangle != nullptr) *hitTriangle = nearestTriangle;
        return true;
    }

    void NearestOrthographicTile(
            const std::array<Vec3, PreparedOrthographicProjection::
                                           TileSampleCount> &origins,
            const Vec3 &direction,
            float minimumDistance, float maximumDistance,
            const std::array<bool, PreparedOrthographicProjection::
                                           TileSampleCount> &active,
            std::uint32_t tileX, std::uint32_t tileY,
            const PreparedOrthographicProjection &prepared,
            std::array<float, PreparedOrthographicProjection::
                                          TileSampleCount> *hitDistances,
            std::array<std::uint32_t, PreparedOrthographicProjection::
                                              TileSampleCount> *hitTriangles)
            const {
        hitDistances->fill(maximumDistance);
        hitTriangles->fill(InvalidIndex);
        std::array<std::uint32_t, PreparedOrthographicProjection::
                                          TileSampleCount>
                nearestRasterDepths{};
        nearestRasterDepths.fill(0x00ffffffu);
        std::array<NativeRasterPoint, PreparedOrthographicProjection::
                                              TileSampleCount>
                rasterSamples{};
        std::uint64_t activeMask = 0u;
        for (std::size_t sample = 0u; sample < active.size(); ++sample) {
            if (active[sample]) {
                activeMask |= std::uint64_t{1u} << sample;
            }
            const std::uint32_t texelX = tileX *
                            PreparedOrthographicProjection::TileSize +
                    static_cast<std::uint32_t>(
                            sample % PreparedOrthographicProjection::TileSize);
            const std::uint32_t texelY = tileY *
                            PreparedOrthographicProjection::TileSize +
                    static_cast<std::uint32_t>(
                            sample / PreparedOrthographicProjection::TileSize);
            rasterSamples[sample] = {
                    static_cast<std::int64_t>(texelX) * 256,
                    static_cast<std::int64_t>(texelY) * 256};
        }

        const std::size_t tile = tileY *
                prepared.tileCount + tileX;
        for (std::uint32_t offset = prepared.tileOffsets[tile];
             offset < prepared.tileOffsets[tile + 1u]; ++offset) {
            const std::uint32_t triangleIndex =
                    prepared.tileTriangles[offset];
            const TraceTriangle &triangle = triangles_[triangleIndex];
            const PreparedOrthographicTriangle &preparedTriangle =
                    prepared.triangles[triangleIndex];
            std::uint64_t coverageMask =
                    NativeFixedPolygonCoverageMask(
                            preparedTriangle.rasterPolygon,
                            preparedTriangle.rasterVertexCount,
                            rasterSamples,
                            PreparedOrthographicProjection::TileSize,
                            preparedTriangle.hasTriangleRasterEdges
                                    ? &preparedTriangle.rasterEdges
                                    : nullptr);
            coverageMask &= activeMask;
            const auto considerHit = [&](std::size_t sample, float distance) {
                if (!(distance > minimumDistance &&
                      distance < maximumDistance)) {
                    return;
                }
                const float rasterDepth =
                        distance * prepared.footprint.inverseDepthRange +
                        preparedTriangle.rasterDepthBias;
                const std::uint32_t previousTriangle =
                        (*hitTriangles)[sample];
                const bool precedesOnEqualDepth =
                        previousTriangle != InvalidIndex &&
                        (triangle.instanceIndex >
                                         triangles_[previousTriangle]
                                                 .instanceIndex ||
                         (triangle.instanceIndex ==
                                          triangles_[previousTriangle]
                                                  .instanceIndex &&
                          triangle.sourceTriangleIndex <
                                  triangles_[previousTriangle]
                                          .sourceTriangleIndex));
                const std::uint32_t rasterDepthD24 =
                        NativeLlvmPipeD24Depth(rasterDepth);
                if (rasterDepthD24 < nearestRasterDepths[sample] ||
                    (rasterDepthD24 == nearestRasterDepths[sample] &&
                     precedesOnEqualDepth)) {
                    (*hitDistances)[sample] = distance;
                    (*hitTriangles)[sample] = triangleIndex;
                    nearestRasterDepths[sample] = rasterDepthD24;
                }
            };
            if (triangle.alphaTexture == nullptr ||
                triangle.alphaCompare == 6u) {
                while (coverageMask != 0u) {
                    std::array<std::size_t, 4u> samples{};
                    std::array<const Vec3 *, 4u> selectedOrigins{};
                    std::size_t count = 0u;
                    while (coverageMask != 0u && count < samples.size()) {
                        samples[count] = static_cast<std::size_t>(
                                __builtin_ctzll(coverageMask));
                        coverageMask &= coverageMask - 1u;
                        selectedOrigins[count] = &origins[samples[count]];
                        ++count;
                    }
                    for (std::size_t fill = count; fill < samples.size();
                         ++fill) {
                        selectedOrigins[fill] = selectedOrigins[0u];
                    }
                    std::array<float, 4u> distances{};
                    NativePreparedOpaqueDistances4(
                            triangle, preparedTriangle, selectedOrigins,
                            &distances);
                    for (std::size_t index = 0u; index < count; ++index) {
                        considerHit(samples[index], distances[index]);
                    }
                }
                continue;
            }
            const PreparedAlphaSampler *alphaSampler =
                    preparedTriangle.alphaSamplerIndex <
                                    prepared.alphaSamplers.size()
                    ? &prepared.alphaSamplers[
                              preparedTriangle.alphaSamplerIndex]
                    : nullptr;
            while (coverageMask != 0u) {
                const std::size_t sample = static_cast<std::size_t>(
                        __builtin_ctzll(coverageMask));
                coverageMask &= coverageMask - 1u;
                float distance = maximumDistance;
                if (IntersectPreparedOrthographicTriangle(
                            triangle, origins[sample], direction,
                            minimumDistance, maximumDistance, &distance,
                            prepared.footprint, preparedTriangle, true,
                            alphaSampler)) {
                    considerHit(sample, distance);
                }
            }
        }
    }

private:
    static float SurfaceArea(const Aabb &bounds) {
        if (!bounds.IsValid()) return 0.0f;
        const Vec3 extent = bounds.maximum - bounds.minimum;
        return 2.0f * (extent.x * extent.y + extent.y * extent.z +
                       extent.z * extent.x);
    }

    std::size_t FindSahSplit(
            std::size_t first, std::size_t count,
            const Aabb &centroids) {
        constexpr std::size_t BinCount = 16u;
        struct Bin {
            Aabb bounds;
            std::size_t count = 0u;
        };
        unsigned bestAxis = 0u;
        std::size_t bestBin = 0u;
        float bestCost = std::numeric_limits<float>::infinity();
        bool found = false;
        const Vec3 extent = centroids.maximum - centroids.minimum;
        for (unsigned axis = 0u; axis < 3u; ++axis) {
            const auto component = [axis](const Vec3 &value) {
                return axis == 0u ? value.x : axis == 1u ? value.y : value.z;
            };
            const float axisExtent = component(extent);
            if (!(axisExtent > 0.0f)) continue;
            const float minimum = component(centroids.minimum);
            const auto binIndex = [&](const TraceTriangle &triangle) {
                const float normalized =
                        (component(triangle.centroid) - minimum) / axisExtent;
                return std::min<std::size_t>(
                        static_cast<std::size_t>(normalized * BinCount),
                        BinCount - 1u);
            };
            std::array<Bin, BinCount> bins{};
            for (std::size_t offset = 0u; offset < count; ++offset) {
                const TraceTriangle &triangle =
                        triangles_[indices_[first + offset]];
                Bin &bin = bins[binIndex(triangle)];
                bin.bounds.Include(triangle.bounds);
                ++bin.count;
            }
            std::array<Aabb, BinCount> leftBounds{};
            std::array<Aabb, BinCount> rightBounds{};
            std::array<std::size_t, BinCount> leftCounts{};
            std::array<std::size_t, BinCount> rightCounts{};
            Aabb accumulatedBounds;
            std::size_t accumulatedCount = 0u;
            for (std::size_t bin = 0u; bin < BinCount; ++bin) {
                if (bins[bin].count != 0u) {
                    accumulatedBounds.Include(bins[bin].bounds);
                }
                accumulatedCount += bins[bin].count;
                leftBounds[bin] = accumulatedBounds;
                leftCounts[bin] = accumulatedCount;
            }
            accumulatedBounds = {};
            accumulatedCount = 0u;
            for (std::size_t bin = BinCount; bin-- > 0u;) {
                if (bins[bin].count != 0u) {
                    accumulatedBounds.Include(bins[bin].bounds);
                }
                accumulatedCount += bins[bin].count;
                rightBounds[bin] = accumulatedBounds;
                rightCounts[bin] = accumulatedCount;
            }
            for (std::size_t bin = 0u; bin + 1u < BinCount; ++bin) {
                if (leftCounts[bin] == 0u || rightCounts[bin + 1u] == 0u) {
                    continue;
                }
                const float cost =
                        SurfaceArea(leftBounds[bin]) * leftCounts[bin] +
                        SurfaceArea(rightBounds[bin + 1u]) *
                                rightCounts[bin + 1u];
                if (cost < bestCost) {
                    bestCost = cost;
                    bestAxis = axis;
                    bestBin = bin;
                    found = true;
                }
            }
        }
        if (!found) return first;

        const auto component = [bestAxis](const Vec3 &value) {
            return bestAxis == 0u ? value.x
                    : bestAxis == 1u ? value.y : value.z;
        };
        const float minimum = component(centroids.minimum);
        const float axisExtent = component(extent);
        const auto middle = std::partition(
                indices_.begin() + static_cast<std::ptrdiff_t>(first),
                indices_.begin() + static_cast<std::ptrdiff_t>(first + count),
                [&](std::uint32_t triangleIndex) {
                    const float normalized =
                            (component(triangles_[triangleIndex].centroid) -
                             minimum) /
                            axisExtent;
                    const std::size_t bin = std::min<std::size_t>(
                            static_cast<std::size_t>(normalized * BinCount),
                            BinCount - 1u);
                    return bin <= bestBin;
                });
        return static_cast<std::size_t>(
                std::distance(indices_.begin(), middle));
    }

    std::uint32_t Build(std::size_t first, std::size_t count) {
        const std::uint32_t nodeIndex =
                static_cast<std::uint32_t>(nodes_.size());
        nodes_.push_back({});
        Aabb bounds;
        Aabb centroids;
        for (std::size_t offset = 0u; offset < count; ++offset) {
            const TraceTriangle &triangle =
                    triangles_[indices_[first + offset]];
            bounds.Include(triangle.bounds);
            centroids.Include(triangle.centroid);
        }
        nodes_[nodeIndex].bounds = bounds;
        const std::size_t leafCapacity = castersPreFiltered_ ? 4u : 8u;
        if (count <= leafCapacity) {
            nodes_[nodeIndex].first = static_cast<std::uint32_t>(first);
            nodes_[nodeIndex].count = static_cast<std::uint32_t>(count);
            return nodeIndex;
        }

        std::size_t middle = castersPreFiltered_
                ? FindSahSplit(first, count, centroids)
                : first;
        if (middle == first || middle == first + count) {
            const Vec3 extent = centroids.maximum - centroids.minimum;
            unsigned axis = extent.y > extent.x ? 1u : 0u;
            if ((axis == 0u ? extent.x : extent.y) < extent.z) axis = 2u;
            const auto component = [axis](const Vec3 &value) {
                return axis == 0u ? value.x
                        : axis == 1u ? value.y : value.z;
            };
            middle = first + count / 2u;
            std::nth_element(
                    indices_.begin() + static_cast<std::ptrdiff_t>(first),
                    indices_.begin() + static_cast<std::ptrdiff_t>(middle),
                    indices_.begin() +
                            static_cast<std::ptrdiff_t>(first + count),
                    [&](std::uint32_t lhs, std::uint32_t rhs) {
                        const float a = component(triangles_[lhs].centroid);
                        const float b = component(triangles_[rhs].centroid);
                        return a < b || (a == b && lhs < rhs);
                    });
        }
        const std::size_t leftCount = middle - first;
        nodes_[nodeIndex].left = Build(first, leftCount);
        nodes_[nodeIndex].right = Build(middle, count - leftCount);
        return nodeIndex;
    }

    static bool IntersectBounds(
            const Aabb &bounds, const Vec3 &origin, const Vec3 &direction,
            float minimumDistance, float maximumDistance) {
        float nearDistance = minimumDistance;
        float farDistance = maximumDistance;
#if FOREVERVIEWER_STANDALONE_LIGHTMAP_SSE2
        if (std::fabs(direction.x) >= 1.0e-20f &&
            std::fabs(direction.y) >= 1.0e-20f &&
            std::fabs(direction.z) >= 1.0e-20f) {
            const __m128 packedOrigin =
                    _mm_set_ps(0.0f, origin.z, origin.y, origin.x);
            const __m128 packedDirection =
                    _mm_set_ps(1.0f, direction.z, direction.y, direction.x);
            const __m128 first = _mm_div_ps(
                    _mm_sub_ps(
                            _mm_set_ps(
                                    0.0f, bounds.minimum.z,
                                    bounds.minimum.y, bounds.minimum.x),
                            packedOrigin),
                    packedDirection);
            const __m128 second = _mm_div_ps(
                    _mm_sub_ps(
                            _mm_set_ps(
                                    0.0f, bounds.maximum.z,
                                    bounds.maximum.y, bounds.maximum.x),
                            packedOrigin),
                    packedDirection);
            alignas(16) std::array<float, 4u> firstDistances{};
            alignas(16) std::array<float, 4u> secondDistances{};
            _mm_store_ps(firstDistances.data(), first);
            _mm_store_ps(secondDistances.data(), second);
            for (std::size_t axis = 0u; axis < 3u; ++axis) {
                float firstDistance = firstDistances[axis];
                float secondDistance = secondDistances[axis];
                if (firstDistance > secondDistance) {
                    std::swap(firstDistance, secondDistance);
                }
                nearDistance = std::max(nearDistance, firstDistance);
                farDistance = std::min(farDistance, secondDistance);
                if (nearDistance > farDistance) return false;
            }
            return true;
        }
#endif
        const auto axis = [&](float lower, float upper,
                              float rayOrigin, float rayDirection) {
            if (std::fabs(rayDirection) < 1.0e-20f) {
                return rayOrigin >= lower && rayOrigin <= upper;
            }
            float first = (lower - rayOrigin) / rayDirection;
            float second = (upper - rayOrigin) / rayDirection;
            if (first > second) std::swap(first, second);
            nearDistance = std::max(nearDistance, first);
            farDistance = std::min(farDistance, second);
            return nearDistance <= farDistance;
        };
        return axis(bounds.minimum.x, bounds.maximum.x,
                    origin.x, direction.x) &&
                axis(bounds.minimum.y, bounds.maximum.y,
                     origin.y, direction.y) &&
                axis(bounds.minimum.z, bounds.maximum.z,
                     origin.z, direction.z);
    }

    static bool IntersectPreparedOrthographicTriangle(
            const TraceTriangle &triangle,
            const Vec3 &origin, const Vec3 &direction,
            float minimumDistance, float maximumDistance,
            float *hitDistance,
            const AlphaRasterFootprint &alphaFootprint,
            const PreparedOrthographicTriangle &prepared,
            bool rasterCoverageKnown,
            const PreparedAlphaSampler *alphaSampler = nullptr) {
        const float determinant = prepared.determinant;
        if (!rasterCoverageKnown) {
            if (triangle.doubleSided) {
                if (std::fabs(determinant) < 1.0e-9f) return false;
            } else {
                if (determinant <= 1.0e-9f) return false;
            }
        }
        const float inverse = prepared.inverseDeterminant;
        const Vec3 fromA = origin - triangle.a;
        const float u = Dot(fromA, prepared.crossDirectionEdge2) * inverse;
        const Vec3 q = Cross(fromA, triangle.edge1);
        const float v = Dot(direction, q) * inverse;
        if (!rasterCoverageKnown) {
            const NativeRasterPoint sample{
                    static_cast<std::int64_t>(
                            alphaFootprint.orthographicTexelX) * 256,
                    static_cast<std::int64_t>(
                            alphaFootprint.orthographicTexelY) * 256};
            if (!NativeFixedPolygonCoversSample(
                        prepared.rasterPolygon,
                        prepared.rasterVertexCount, sample)) {
                return false;
            }
        }
        const float distance = Dot(triangle.edge2, q) * inverse +
                triangle.shadowDepthOffset;
        if (!NativeShadowRasterDistanceAccepted(
                    &alphaFootprint, distance,
                    minimumDistance, maximumDistance)) {
            return false;
        }
        if (triangle.alphaTexture != nullptr &&
            triangle.alphaCompare != 6u) {
            const Vec2 uv{
                    triangle.uvA.x + triangle.uvEdge1.x * u +
                            triangle.uvEdge2.x * v,
                    triangle.uvA.y + triangle.uvEdge1.y * u +
                            triangle.uvEdge2.y * v};
            const float alpha = alphaSampler != nullptr
                    ? SamplePreparedAlpha(
                              *alphaSampler, uv, triangle.alphaAddress)
                    : SampleAlpha(
                              *triangle.alphaTexture, uv,
                              prepared.alphaMipLevel +
                                      triangle.alphaMipLodBias,
                              triangle.alphaAddress);
            if (!NativeAlphaComparePasses(
                        alpha, triangle.alphaReference,
                        triangle.alphaCompare)) {
                return false;
            }
        }
        if (hitDistance != nullptr) *hitDistance = distance;
        return true;
    }

    static bool IntersectTriangle(
            const TraceTriangle &triangle,
            const Vec3 &origin, const Vec3 &direction,
            float minimumDistance, float maximumDistance,
            float *hitDistance,
            const AlphaRasterFootprint *alphaFootprint = nullptr,
            bool applyShadowDepthOffset = false,
            const PreparedOrthographicTriangle *prepared = nullptr) {
        if (prepared != nullptr && alphaFootprint != nullptr &&
            !alphaFootprint->perspective && applyShadowDepthOffset) {
            return IntersectPreparedOrthographicTriangle(
                    triangle, origin, direction,
                    minimumDistance, maximumDistance, hitDistance,
                    *alphaFootprint, *prepared, false);
        }
        const Vec3 p = prepared != nullptr
                ? prepared->crossDirectionEdge2
                : Cross(direction, triangle.edge2);
        const float determinant = prepared != nullptr
                ? prepared->determinant : Dot(triangle.edge1, p);
        // PackLightMap's forced-shadow draw uses the source shader's
        // double-sided state. RenderVisual_PrepareVisualShader selects the
        // forced-shadow double-sided wrapper from CPlugShader::SRequirement
        // bit 10 (native CPlugShader+0x1c), not from the adjacent archived
        // shader-state dword. The BVH shadow-map ray travels along the native
        // camera DOV (from the light into the scene). With that convention,
        // PackLightMap's D3DCULL_CW state keeps the positive
        // Moller-Trumbore determinant. Double-sided shaders use D3DCULL_NONE.
        if (triangle.doubleSided) {
            if (std::fabs(determinant) < 1.0e-9f) return false;
        } else {
            if (determinant <= 1.0e-9f) return false;
        }
        const float inverse = prepared != nullptr
                ? prepared->inverseDeterminant : 1.0f / determinant;
        const Vec3 fromA = origin - triangle.a;
        const float u = Dot(fromA, p) * inverse;
        const Vec3 q = Cross(fromA, triangle.edge1);
        const float v = Dot(direction, q) * inverse;
        const float w = 1.0f - u - v;
        if (alphaFootprint == nullptr) {
            if (u < 0.0f || v < 0.0f || w < 0.0f) return false;
        } else {
            if (prepared != nullptr) {
                const NativeRasterPoint sample{
                        static_cast<std::int64_t>(
                                alphaFootprint->orthographicTexelX) * 256,
                        static_cast<std::int64_t>(
                                alphaFootprint->orthographicTexelY) * 256};
                if (!NativeFixedPolygonCoversSample(
                            prepared->rasterPolygon,
                            prepared->rasterVertexCount, sample)) {
                    return false;
                }
            } else if (alphaFootprint->perspective &&
                       alphaFootprint->preparedPerspective != nullptr) {
                if (!PreparedPerspectiveFor(triangle, *alphaFootprint)->Covers(
                            alphaFootprint->perspectiveTexelX,
                            alphaFootprint->perspectiveTexelY)) {
                    return false;
                }
            } else {
            const Vec3 b = triangle.a + triangle.edge1;
            const Vec3 c = triangle.a + triangle.edge2;
            constexpr double OrthographicSubpixelScale = 256.0;
            const std::optional<NativePerspectiveProjector>
                    perspectiveProjector = alphaFootprint->perspective
                    ? std::optional<NativePerspectiveProjector>(
                              std::in_place, triangle, *alphaFootprint)
                    : std::nullopt;
            NativeShaderRow orthographicX{};
            NativeShaderRow orthographicY{};
            NativeShaderRow orthographicZ{};
            if (alphaFootprint->orthographicShaderProjection) {
                orthographicX = {
                        alphaFootprint->orthographicViewX[0u],
                        alphaFootprint->orthographicViewX[1u],
                        alphaFootprint->orthographicViewX[2u],
                        alphaFootprint->orthographicViewX[3u]};
                orthographicY = {
                        alphaFootprint->orthographicViewY[0u],
                        alphaFootprint->orthographicViewY[1u],
                        alphaFootprint->orthographicViewY[2u],
                        alphaFootprint->orthographicViewY[3u]};
                orthographicZ = {
                        alphaFootprint->orthographicViewZ[0u],
                        alphaFootprint->orthographicViewZ[1u],
                        alphaFootprint->orthographicViewZ[2u],
                        alphaFootprint->orthographicViewZ[3u]};
                const NativeShaderRow orthographicViewY = orthographicY;
                if (triangle.hasNativeLocalTransform) {
                    orthographicX = NativeFloatComposeShaderRow(
                            triangle.nativeWorldTransform, orthographicX);
                    if (!alphaFootprint->orthographicExtendedVertical) {
                        orthographicY = NativeFloatComposeShaderRow(
                                triangle.nativeWorldTransform, orthographicY);
                    }
                    orthographicZ = NativeFloatComposeShaderRow(
                            triangle.nativeWorldTransform, orthographicZ);
                }
                const auto scaleRow = [](NativeShaderRow row, float scale) {
                    return NativeShaderRow{
                            row.x * scale, row.y * scale,
                            row.z * scale, row.w * scale};
                };
                orthographicX = scaleRow(
                        orthographicX, alphaFootprint->orthographicScaleX);
                if (alphaFootprint->orthographicExtendedVertical) {
                    const Vec3 row{
                            orthographicViewY.x, orthographicViewY.y,
                            orthographicViewY.z};
                    const auto projected = [&](const Vec3 &basis,
                                               float translation,
                                               bool includeOffset) {
                        long double value =
                                static_cast<long double>(basis.x) * row.x;
                        value += static_cast<long double>(basis.y) * row.y;
                        value += static_cast<long double>(basis.z) * row.z;
                        value += translation;
                        value *= alphaFootprint->orthographicVerticalScaleY;
                        if (includeOffset) {
                            value += alphaFootprint->
                                    orthographicVerticalOffsetY;
                        }
                        return static_cast<float>(value);
                    };
                    if (triangle.hasNativeLocalTransform) {
                        orthographicY = {
                                projected(ToVec3(
                                                  triangle.nativeWorldTransform
                                                          .basisX),
                                          0.0f, false),
                                projected(ToVec3(
                                                  triangle.nativeWorldTransform
                                                          .basisY),
                                          0.0f, false),
                                projected(ToVec3(
                                                  triangle.nativeWorldTransform
                                                          .basisZ),
                                          0.0f, false),
                                projected(ToVec3(
                                                  triangle.nativeWorldTransform
                                                          .translation),
                                          orthographicViewY.w, true)};
                    } else {
                        orthographicY = {
                                projected({1.0f, 0.0f, 0.0f}, 0.0f, false),
                                projected({0.0f, 1.0f, 0.0f}, 0.0f, false),
                                projected({0.0f, 0.0f, 1.0f}, 0.0f, false),
                                projected({}, orthographicViewY.w, true)};
                    }
                } else {
                    orthographicY = scaleRow(
                            orthographicY,
                            alphaFootprint->orthographicScaleY);
                }
                orthographicZ = scaleRow(
                        orthographicZ,
                        alphaFootprint->orthographicScaleZ);
                orthographicZ.w +=
                        alphaFootprint->orthographicTranslateZ;
                if (applyShadowDepthOffset) {
                    orthographicZ.w += triangle.shadowDepthOffset *
                            alphaFootprint->orthographicScaleZ;
                }
            }
            const std::array<Vec3, 3u> rasterVertices{{triangle.a, b, c}};
            const std::array<Vec3, 3u> localRasterVertices{{
                    triangle.nativeLocalA,
                    triangle.nativeLocalA + triangle.nativeLocalEdge1,
                    triangle.nativeLocalA + triangle.nativeLocalEdge2}};
            const bool shaderProjection =
                    alphaFootprint->perspective ||
                    alphaFootprint->orthographicShaderProjection;
            bool rasterCovered = false;
            if (shaderProjection) {
                std::array<NativeClipPoint, 3u> clipVertices{};
                for (std::size_t index = 0u; index < 3u; ++index) {
                    if (alphaFootprint->perspective) {
                        const NativePerspectiveProjectedPoint projected =
                                perspectiveProjector->Project(
                                        rasterVertices[index],
                                        localRasterVertices[index]);
                        clipVertices[index] = {
                                projected.clipX, projected.clipY,
                                projected.clipZ, projected.clipW};
                    } else {
                        const Vec3 &shaderPoint =
                                triangle.hasNativeLocalTransform
                                ? localRasterVertices[index]
                                : rasterVertices[index];
                        const auto dp4 = [&](const NativeShaderRow &row) {
                            return NativeShaderDp4(
                                    shaderPoint,
                                    {row.x, row.y, row.z}, row.w);
                        };
                        clipVertices[index] = {
                                dp4(orthographicX), dp4(orthographicY),
                                dp4(orthographicZ), 1.0f};
                    }
                }
                const int texelX = alphaFootprint->perspective
                        ? alphaFootprint->perspectiveTexelX
                        : alphaFootprint->orthographicTexelX;
                const int texelY = alphaFootprint->perspective
                        ? alphaFootprint->perspectiveTexelY
                        : alphaFootprint->orthographicTexelY;
                rasterCovered = NativeD3DClipRasterCovers(
                        clipVertices, texelX, texelY, alphaFootprint->shadowMapSize);
            } else {
                std::array<NativeRasterPoint, 12u> rasterPolygon{};
                for (std::size_t index = 0u; index < 3u; ++index) {
                    const Vec3 relative = rasterVertices[index] - origin;
                    rasterPolygon[index] = {
                            static_cast<std::int64_t>(std::nearbyint(
                                    -static_cast<double>(Dot(
                                             relative,
                                             alphaFootprint->side)) *
                                    alphaFootprint->pixelsPerWorldX *
                                    OrthographicSubpixelScale)),
                            static_cast<std::int64_t>(std::nearbyint(
                                    -static_cast<double>(Dot(
                                             relative,
                                             alphaFootprint->up)) *
                                    alphaFootprint->pixelsPerWorldY *
                                    OrthographicSubpixelScale))};
                }
                rasterCovered = NativeFixedPolygonCoversSample(
                        rasterPolygon, 3u);
            }
            if (!rasterCovered) return false;
            }
        }
        const float distance = Dot(triangle.edge2, q) * inverse +
                (applyShadowDepthOffset ? triangle.shadowDepthOffset : 0.0f);
        // Perspective clip-space coverage already enforces the near and far
        // planes. Reapplying an analytic center-ray interval test rejects
        // native fragments along snapped clip edges, where fixed-point raster
        // coverage and the unsnapped ray differ by a few ULPs.
        if (!NativeShadowRasterDistanceAccepted(
                    alphaFootprint, distance,
                    minimumDistance, maximumDistance)) {
            return false;
        }
        if (triangle.alphaTexture != nullptr && triangle.alphaCompare != 6u) {
            Vec2 uv{
                    triangle.uvA.x + triangle.uvEdge1.x * u +
                            triangle.uvEdge2.x * v,
                    triangle.uvA.y + triangle.uvEdge1.y * u +
                            triangle.uvEdge2.y * v};
            float mipLevel = 0.0f;
            PerspectiveTextureDerivatives perspectiveDerivatives;
            if (alphaFootprint != nullptr) {
                const float textureWidth = static_cast<float>(
                        triangle.alphaTexture->width);
                const float textureHeight = static_cast<float>(
                        triangle.alphaTexture->height);
                if (alphaFootprint->perspective) {
                    if (!PerspectiveTriangleUvAtTexel(
                                triangle, *alphaFootprint,
                                alphaFootprint->perspectiveTexelX,
                                alphaFootprint->perspectiveTexelY, &uv)) {
                        return false;
                    }
                    perspectiveDerivatives =
                            PerspectiveTriangleUvDerivatives(
                                    triangle, *alphaFootprint, uv);
                    mipLevel = PerspectiveTriangleMipLevel(
                            perspectiveDerivatives, textureWidth, textureHeight);
                } else if (prepared != nullptr) {
                    mipLevel = prepared->alphaMipLevel;
                } else {
                    const float x1 =
                            Dot(triangle.edge1, alphaFootprint->side) *
                            alphaFootprint->pixelsPerWorldX;
                    const float y1 =
                            Dot(triangle.edge1, alphaFootprint->up) *
                            alphaFootprint->pixelsPerWorldY;
                    const float x2 =
                            Dot(triangle.edge2, alphaFootprint->side) *
                            alphaFootprint->pixelsPerWorldX;
                    const float y2 =
                            Dot(triangle.edge2, alphaFootprint->up) *
                            alphaFootprint->pixelsPerWorldY;
                    const float screenDeterminant = x1 * y2 - y1 * x2;
                    if (std::fabs(screenDeterminant) > 1.0e-12f) {
                        const float inverseScreen = 1.0f / screenDeterminant;
                        const float duDx =
                                (triangle.uvEdge1.x * y2 -
                                 y1 * triangle.uvEdge2.x) * inverseScreen;
                        const float dvDx =
                                (triangle.uvEdge1.y * y2 -
                                 y1 * triangle.uvEdge2.y) * inverseScreen;
                        const float duDy =
                                (x1 * triangle.uvEdge2.x -
                                 triangle.uvEdge1.x * x2) * inverseScreen;
                        const float dvDy =
                                (x1 * triangle.uvEdge2.y -
                                 triangle.uvEdge1.y * x2) * inverseScreen;
                        const float rhoX = std::sqrt(
                                duDx * duDx * textureWidth * textureWidth +
                                dvDx * dvDx * textureHeight * textureHeight);
                        const float rhoY = std::sqrt(
                                duDy * duDy * textureWidth * textureWidth +
                                dvDy * dvDy * textureHeight * textureHeight);
                        mipLevel = NativeHardwareMipLevel(
                                std::max(rhoX, rhoY),
                                std::numeric_limits<float>::max());
                    }
                }
            }
            const bool anisotropic = alphaFootprint != nullptr &&
                            alphaFootprint->perspective &&
                            triangle.alphaAnisotropic;
            const float alpha = anisotropic ? SampleAnisotropicAlpha(
                              *triangle.alphaTexture, uv,
                              perspectiveDerivatives,
                              triangle.alphaAddress,
                              triangle.alphaMipLodBias)
                    : SampleAlpha(
                              *triangle.alphaTexture, uv,
                              mipLevel + triangle.alphaMipLodBias,
                              triangle.alphaAddress);
            const bool alphaPass = NativeAlphaComparePasses(
                    alpha, triangle.alphaReference,
                    triangle.alphaCompare);
            if (!alphaPass) {
                return false;
            }
        }
        if (hitDistance != nullptr) *hitDistance = distance;
        return true;
    }

    std::vector<TraceTriangle> triangles_;
    std::vector<std::uint32_t> indices_;
    std::vector<BvhNode> nodes_;
    std::uint32_t root_ = InvalidIndex;
    float maximumShadowDepthOffset_ = 0.0f;
    bool castersPreFiltered_ = false;
};

std::vector<TraceTriangle> NativeActiveShadowTriangles(
        const std::vector<TraceTriangle> &triangles,
        const sandbox::PhysicsSandboxRenderScene &scene,
        bool vpackerOnly, bool includeRootVpackerCell, bool highestDetailOnly);

struct GpuCasterGroup {
    const TraceTriangle *triangle = nullptr;
    std::uint32_t first = 0u;
    std::uint32_t count = 0u;
    Aabb bounds;
};

struct GpuCasterGeometry {
    std::vector<LightMapBakePasses::Vertex> vertices;
    std::vector<LightMapBakePasses::CasterTriangle> triangles;
    std::vector<GpuCasterGroup> groups;
};

GpuCasterGeometry BuildGpuCasterGeometry(const TriangleBvh &bvh, bool orthographic, bool meshCasters);

LightMapBakePasses::ShadowDraw GpuCasterDraw(const GpuCasterGroup &group,
        const sandbox::PhysicsSandboxRenderScene *meshScene = nullptr);

struct TexelRecord {
    Vec3 position;
    Vec3 normal;
    Vec3 directPosition;
    Vec3 directNormal;
    std::uint32_t sourceTriangle = InvalidIndex;
    std::uint32_t chart = InvalidIndex;
};

// Any FOREVERVIEWER_LIGHTMAP_TRACE_* diagnostic: those read the CPU
// raster's per-texel records.
bool LightMapTraceRequested();

// The receivers a GPU raster left on the device as CPU records: the
// winner per texel and, for RGB maps, the overlap lists in the order the
// CPU raster builds them.
template <typename Overlap>
bool ReadGpuReceiverRecords(LightMapBakePasses &passes, std::size_t texelCount, std::vector<TexelRecord> *records,
                            std::vector<Overlap> *overlaps, std::vector<std::uint32_t> *heads,
                            std::string *diagnostic) {
    std::vector<LightMapBakePasses::Receiver> receivers;
    std::vector<std::uint32_t> charts, overlapEnds;
    std::vector<LightMapBakePasses::RasterFragment> fragments;
    if (!passes.ReadRasterReceivers(&receivers, &charts, &overlapEnds, &fragments, diagnostic)) return false;
    const auto toVec3 = [](const std::array<float, 3u> &v) { return Vec3{v[0], v[1], v[2]}; };
    const auto record = [&](const LightMapBakePasses::Receiver &r, std::uint32_t chart) {
        TexelRecord value;
        value.position = toVec3(r.position);
        value.normal = toVec3(r.normal);
        value.directPosition = toVec3(r.directPosition);
        value.directNormal = toVec3(r.directNormal);
        value.chart = chart;
        return value;
    };
    records->assign(texelCount, TexelRecord{});
    overlaps->clear();
    if (!overlapEnds.empty()) heads->assign(texelCount, InvalidIndex);
    for (std::size_t index = 0u; index < receivers.size(); ++index) {
        const auto &r = receivers[index];
        if (r.pixel >= texelCount) {
            SetDiagnostic(diagnostic, "GPU receiver is outside the atlas");
            return false;
        }
        (*records)[r.pixel] = record(r, charts[index]);
        if (overlapEnds.empty()) continue;
        const std::uint32_t begin = index == 0u ? 0u : overlapEnds[index - 1u];
        if (begin > overlapEnds[index] || overlapEnds[index] > fragments.size()) {
            SetDiagnostic(diagnostic, "GPU receiver overlap list is invalid");
            return false;
        }
        for (std::uint32_t overlap = begin; overlap < overlapEnds[index]; ++overlap) {
            const auto &fragment = fragments[overlap];
            overlaps->push_back({record(fragment.receiver, fragment.chart), (*heads)[r.pixel]});
            (*heads)[r.pixel] = static_cast<std::uint32_t>(overlaps->size() - 1u);
        }
    }
    return true;
}

// Compares a GPU receiver raster with the CPU raster bit for bit
// (FOREVERVIEWER_LIGHTMAP_RECEIVER_CHECK).
template <typename Overlap>
bool CheckGpuReceivers(LightMapBakePasses &passes, const std::vector<TexelRecord> &records,
                       const std::vector<Overlap> &overlaps, const std::vector<std::uint32_t> &heads,
                       std::uint32_t atlasSize, std::string *diagnostic) {
    std::vector<TexelRecord> gpuRecords;
    std::vector<Overlap> gpuOverlaps;
    std::vector<std::uint32_t> gpuHeads;
    if (!ReadGpuReceiverRecords(passes, records.size(), &gpuRecords, &gpuOverlaps, &gpuHeads, diagnostic))
        return false;
    const auto same = [](const Vec3 &a, const Vec3 &b) {
        return std::memcmp(&a.x, &b.x, 4u) == 0 && std::memcmp(&a.y, &b.y, 4u) == 0 &&
                std::memcmp(&a.z, &b.z, 4u) == 0;
    };
    std::size_t cpuCovered = 0u, gpuCovered = 0u, coverage = 0u, chart = 0u, values = 0u;
    std::size_t cpuFragments = 0u, gpuFragments = 0u, listLength = 0u, listValues = 0u, printed = 0u;
    const auto compare = [&](const TexelRecord &cpu, const TexelRecord &gpu, std::size_t texel, const char *what) {
        const bool equal = same(cpu.position, gpu.position) && same(cpu.normal, gpu.normal) &&
                same(cpu.directPosition, gpu.directPosition) && same(cpu.directNormal, gpu.directNormal);
        if (!equal && printed++ < 8u) {
            std::fprintf(stderr,
                         "receiver check %s texel=%zu,%zu chart=%u cpu pos=%a,%a,%a nrm=%a,%a,%a "
                         "gpu pos=%a,%a,%a nrm=%a,%a,%a direct=%d%d\n",
                         what, texel % atlasSize, texel / atlasSize, cpu.chart, cpu.position.x, cpu.position.y,
                         cpu.position.z, cpu.normal.x, cpu.normal.y, cpu.normal.z, gpu.position.x, gpu.position.y,
                         gpu.position.z, gpu.normal.x, gpu.normal.y, gpu.normal.z,
                         same(cpu.directPosition, gpu.directPosition) ? 1 : 0,
                         same(cpu.directNormal, gpu.directNormal) ? 1 : 0);
        }
        return equal;
    };
    for (std::size_t texel = 0u; texel < records.size(); ++texel) {
        const TexelRecord &cpu = records[texel];
        const TexelRecord &gpu = gpuRecords[texel];
        const bool cpuHas = cpu.chart != InvalidIndex, gpuHas = gpu.chart != InvalidIndex;
        cpuCovered += cpuHas ? 1u : 0u;
        gpuCovered += gpuHas ? 1u : 0u;
        if (cpuHas != gpuHas) {
            ++coverage;
            continue;
        }
        if (!cpuHas) continue;
        if (cpu.chart != gpu.chart) ++chart;
        else if (!compare(cpu, gpu, texel, "winner")) ++values;
        if (heads.empty() && gpuHeads.empty()) continue;
        std::uint32_t c = heads.empty() ? InvalidIndex : heads[texel];
        std::uint32_t g = gpuHeads.empty() ? InvalidIndex : gpuHeads[texel];
        bool lengthDiffers = false;
        while (c != InvalidIndex || g != InvalidIndex) {
            if (c == InvalidIndex || g == InvalidIndex) {
                lengthDiffers = true;
                cpuFragments += c != InvalidIndex ? 1u : 0u;
                gpuFragments += g != InvalidIndex ? 1u : 0u;
                if (c != InvalidIndex) c = overlaps[c].next;
                if (g != InvalidIndex) g = gpuOverlaps[g].next;
                continue;
            }
            ++cpuFragments;
            ++gpuFragments;
            const TexelRecord &a = overlaps[c].record, &b = gpuOverlaps[g].record;
            if (a.chart != b.chart || !compare(a, b, texel, "overlap")) ++listValues;
            c = overlaps[c].next;
            g = gpuOverlaps[g].next;
        }
        if (lengthDiffers) ++listLength;
    }
    std::fprintf(stderr,
                 "receiver check covered cpu=%zu gpu=%zu coverage-differ=%zu chart-differ=%zu value-differ=%zu "
                 "overlaps cpu=%zu gpu=%zu length-differ=%zu overlap-differ=%zu\n",
                 cpuCovered, gpuCovered, coverage, chart, values, cpuFragments, gpuFragments, listLength, listValues);
    return true;
}

bool NativeRasterCoversTexel(
        const std::array<Vec2, 3u> &triangle, int x, int y);

std::vector<Vec3> UniformSphereSamples(std::uint32_t count);

void NativeSetDovFrame(const Vec3 &direction, Vec3 *side, Vec3 *up);

struct NativeShadowProjection {
    std::uint32_t shadowMapSize = 2048u;
    Vec3 center;
    Vec3 side;
    Vec3 up;
    Vec3 dov;
    float halfX = 1.0f;
    float halfY = 1.0f;
    float nearZ = -1.0f;
    float farZ = 1.0f;
    float inverseDepthRange = 0.5f;
    float receiverDepthBias = 0.0f;
    long double verticalRasterScaleY = 1.0L;
    long double verticalRasterOffsetY = 0.0L;
    bool hasVerticalRasterProjection = false;
};

AlphaRasterFootprint NativeOrthographicShadowFootprint(
        const NativeShadowProjection &projection, int texelX, int texelY);

LightMapBakePasses::ShadowDraw GpuOrthographicCasterDraw(
        const GpuCasterGroup &group, const AlphaRasterFootprint &footprint,
        const sandbox::PhysicsSandboxRenderScene *meshScene = nullptr);

NativeShadowProjection BuildNativeShadowProjection(
        const NativeAlignedBox &worldBounds, const Vec3 &nativeDov,
        const NativeAlignedBox *fallbackCasterBounds = nullptr,
        std::uint32_t shadowMapSize = 2048u);

Vec3 NativeShadowLightSpace(
        const NativeShadowProjection &projection, const Vec3 &world);

float NativeOrthographicShadowColorDepth(
        const NativeShadowProjection &projection,
        const TraceTriangle &triangle, int texelX, int texelY,
        std::array<float, 3u> *outputDepthPlane = nullptr);

std::array<NativeShaderRow, 3u> NativeOrthographicShadowTextureRows(
        const NativeShadowProjection &projection);

Vec2 NativeShadowTexturePixel(
        const NativeShadowProjection &projection, const Vec3 &world);

bool NativeShadowTriangleMayCoverReceiverSample(
        const NativeShadowProjection &projection,
        const TraceTriangle &triangle, const Vec3 &receiverPosition);

float NativeShadowProjectedEdgeMarginPixels(
        const NativeShadowProjection &projection,
        const TraceTriangle &triangle, const Vec3 &receiverPosition);

float NativeSlopeMipLevelValue(unsigned level);

float NativeHardwareMipLevel(float rho, float maximumLevel);

float NativeSlopeMipSampleAtLod(float lod);

float NativeSlopeMipSample(float rho);

float NativeSlopeMipLevelFromSquaredFootprint(float squaredFootprint);

float NativeSlopeMipSampleFromQuad(
        float depth00, float depth10, float depth01);

float NativeOrthographicShadowSlopeBias(
        const std::array<float, 3u> &depthPlane, int texelX, int texelY);

std::uint32_t NativeSpotSampleGridSide(std::uint32_t requestedCount);

Vec3 NativeSpotSamplePosition(
        const sandbox::PhysicsSandboxRenderLight &light,
        std::uint32_t side, std::uint32_t x, std::uint32_t y);

float NativeShadowCasterSlopeBias(
        const NativeShadowProjection &projection,
        const TraceTriangle &triangle);

float NativeShadowSampleDepth(
        const TriangleBvh &bvh, const NativeShadowProjection &projection,
        int texelX, int texelY, bool includeRootVpackerCell,
        bool includeCasterSlopeBias, bool vpackerOnly,
        std::uint32_t ignoredInstance, float rasterPixelCenter,
        const sandbox::PhysicsSandboxRenderScene *mipScene,
        const std::vector<std::uint32_t> *activeMipLevels,
        std::uint32_t *hitTriangle,
        const PreparedOrthographicProjection *prepared = nullptr);

void NativeShadowSampleDepthTile(
        const TriangleBvh &bvh, const NativeShadowProjection &projection,
        int tileX, int tileY, bool includeCasterSlopeBias,
        float rasterPixelCenter,
        const PreparedOrthographicProjection &prepared,
        std::array<float, PreparedOrthographicProjection::
                                  TileSampleCount> *depths,
        std::array<std::uint32_t, PreparedOrthographicProjection::
                                          TileSampleCount> *hitTriangles);

void NativeShadowPopulateCachedTile(
        const TriangleBvh &bvh, const NativeShadowProjection &projection,
        int tileX, int tileY, bool includeCasterSlopeBias,
        float rasterPixelCenter,
        const PreparedOrthographicProjection &prepared);

struct NativePreparedShadowQuery {
    int cacheX = 0;
    int cacheY = 0;
    float receiverDepth = 0.0f;
};

void NativeProjectPreparedShadowQueries4(
        const std::array<const Vec3 *, 4u> &positions,
        const std::array<NativeShaderRow, 3u> &rows,
        std::array<NativePreparedShadowQuery, 4u> *queries,
        std::uint32_t shadowMapSize = 2048u);

inline bool NativeShadowVisiblePreparedQuery(
        const TriangleBvh &bvh, const NativeShadowProjection &projection,
        const NativePreparedShadowQuery &query,
        const PreparedOrthographicProjection &prepared,
        std::size_t *lastReadyTile) {
    const int tileX = query.cacheX /
            static_cast<int>(PreparedOrthographicProjection::TileSize);
    const int tileY = query.cacheY /
            static_cast<int>(PreparedOrthographicProjection::TileSize);
    const std::size_t tile = static_cast<std::size_t>(tileY) *
            prepared.tileCount + tileX;
    if (*lastReadyTile != tile) {
        if (prepared.shadowTileStates[tile].load(
                    std::memory_order_acquire) != 2u) {
            NativeShadowPopulateCachedTile(
                    bvh, projection, tileX, tileY, true, 0.5f, prepared);
        }
        *lastReadyTile = tile;
    }
    const std::uint64_t packed = prepared.shadowTexelCache[
            static_cast<std::size_t>(query.cacheY) * projection.shadowMapSize + query.cacheX];
    const std::uint32_t depthBits = static_cast<std::uint32_t>(packed);
    float shadowDepth = 1.0f;
    std::memcpy(&shadowDepth, &depthBits, sizeof(shadowDepth));
    return query.receiverDepth < shadowDepth;
}

inline bool NativeShadowVisiblePrepared(
        const TriangleBvh &bvh, const NativeShadowProjection &projection,
        const Vec3 &receiverPosition,
        const PreparedOrthographicProjection &prepared,
        std::size_t *lastReadyTile) {
    const float ShadowMapSize = static_cast<float>(projection.shadowMapSize);
    const auto dp4 = [&](const NativeShaderRow &row) {
        return NativeShaderDp4(
                receiverPosition, {row.x, row.y, row.z}, row.w);
    };
    const int cacheX = std::clamp(
            static_cast<int>(std::floor(
                    dp4(prepared.textureRows[0u]) * ShadowMapSize)),
            0, static_cast<int>(projection.shadowMapSize) - 1);
    const int cacheY = std::clamp(
            static_cast<int>(std::floor(
                    dp4(prepared.textureRows[1u]) * ShadowMapSize)),
            0, static_cast<int>(projection.shadowMapSize) - 1);
    return NativeShadowVisiblePreparedQuery(
            bvh, projection,
            {cacheX, cacheY, dp4(prepared.textureRows[2u])},
            prepared, lastReadyTile);
}

bool NativeShadowVisible(
        const TriangleBvh &bvh, const NativeShadowProjection &projection,
        const Vec3 &receiverPosition, std::uint32_t *hitTriangle = nullptr,
        bool includeRootVpackerCell = true,
        int diagnosticTexelOffsetX = 0,
        int diagnosticTexelOffsetY = 0,
        bool diagnosticIncludeCasterSlopeBias = true,
        bool vpackerOnly = false,
        std::uint32_t ignoredInstance = InvalidIndex,
        float diagnosticRasterPixelCenter = 0.5f,
        const sandbox::PhysicsSandboxRenderScene *mipScene = nullptr,
        const std::vector<std::uint32_t> *activeMipLevels = nullptr,
        const PreparedOrthographicProjection *prepared = nullptr);

class NativeShadowDepthCache {
public:
    template <typename Compute>
    float Sample(std::uint32_t key, const Compute &compute) const {
        std::call_once(initialized_, [&]() {
            entries_ = std::make_unique<std::atomic<std::uint64_t>[]>(SlotCount);
            for (std::size_t i = 0; i < SlotCount; ++i)
                entries_[i].store(0u, std::memory_order_relaxed);
        });
        const auto tag = key + 1u;
        auto &entry = entries_[key & (SlotCount - 1u)];
        const auto value = entry.load(std::memory_order_relaxed);
        std::uint32_t bits = static_cast<std::uint32_t>(value);
        if (static_cast<std::uint32_t>(value >> 32u) != tag) {
            const float depth = compute();
            std::memcpy(&bits, &depth, sizeof(bits));
            entry.store((static_cast<std::uint64_t>(tag) << 32u) | bits,
                        std::memory_order_relaxed);
        }
        float depth;
        std::memcpy(&depth, &bits, sizeof(depth));
        return depth;
    }

private:
    // Bounded direct mapping avoids retaining a full 8k image for every local
    // sample. Collisions only recompute; the atomic tag/depth pair cannot tear.
    static constexpr std::size_t SlotCount = 32768u;
    mutable std::once_flag initialized_;
    mutable std::unique_ptr<std::atomic<std::uint64_t>[]> entries_;
};

struct NativeSpotShadowProjection {
    std::uint32_t shadowMapSize = 2048u;
    Vec3 position;
    Vec3 side;
    Vec3 up;
    Vec3 dov;
    float leftSlope = -1.0f;
    float rightSlope = 1.0f;
    float bottomSlope = -1.0f;
    float topSlope = 1.0f;
    float nearZ = 0.0f;
    float farZ = 1.0f;
    float inverseDepthRange = 1.0f;
    float receiverDepthBias = 0.0f;
    bool valid = false;
    std::shared_ptr<NativeShadowDepthCache> depthCache;
};

NativeAlignedBox NativeSpotLightBounds(
        const Vec3 &position, const Vec3 &direction,
        float outerCosine, float radius);

bool NativeSpotConeIntersectsSphere(
        const Vec3 &position, const Vec3 &direction,
        float outerCosine, float radius,
        const Vec3 &center, float sphereRadius);

struct NativeVpackerCullObject {
    Aabb bounds;
    Aabb packingGeometryBounds;
    Vec3 center{};
    Vec3 halfExtents{};
    Vec3 planeNormal{};
    float planeDistance = 0.0f;
    std::uint32_t shaderVisibleId = 1u;
    std::uint32_t packingShaderIndex = InvalidIndex;
    std::uint32_t vertexCount = 0u;
    std::uint32_t triangleIndexCount = 0u;
    std::uint32_t packingMode = 0u;
    std::uint32_t packedShadowCount = 1u;
    std::vector<std::uint32_t> sourceInstanceIndices;
    std::vector<std::size_t> sourceRegistrations;
    std::size_t nonMipSourceInstanceCount = 0u;
    bool contributesToShadowBounds = true;
    bool packable = false;
    std::uint32_t packingMeshIndex = InvalidIndex;
    NativeVisualTransform::Pose packingWorld{};
    std::optional<NativeVisualTransform::Pose> packingLocation;
    std::optional<std::size_t> packingIdentityRegistration;
    std::optional<std::uint32_t> packingShaderFlags;
    NativeAlignedBox packingLocalBounds;
};

Aabb NativeVpackerVertexBounds(
        const sandbox::PhysicsSandboxRenderScene &scene,
        std::uint32_t meshIndex, const NativeVisualTransform::Pose &pose);

void NativeVpackerUpdateLocatedBounds(NativeVpackerCullObject &object);

struct NativeVpackerCullCell {
    Aabb bounds;
    std::vector<NativeVpackerCullObject> packed;
    std::vector<NativeVpackerCullObject> ordinary;
    std::vector<NativeVpackerCullObject> mipTrees;
};

struct NativeVpackerCullScene {
    std::vector<NativeVpackerCullCell> cells;
};

using NativeVpackerCellKey = std::array<std::uint32_t, 4u>;

NativeAlignedBox NativeVpackerObjectBounds(
        const sandbox::PhysicsSandboxVpackerObject &object);

NativeAlignedBox NativeVpackerPlacementBounds(
        const sandbox::PhysicsSandboxVpackerObject &object);

NativeVpackerMipRefreshRecord NativeVpackerMipRecord(
        std::uint32_t selectorIndex, const NativeAlignedBox &bounds);

NativeVpackerCellKey NativeVpackerCellForBounds(
        const sandbox::PhysicsSandboxRenderScene &scene,
        const NativeAlignedBox &objectBounds);

NativeVpackerCellKey NativeVpackerCellForObject(
        const sandbox::PhysicsSandboxRenderScene &scene,
        const sandbox::PhysicsSandboxVpackerObject &object);

NativeAlignedBox NativeVpackerLightBounds(
        const sandbox::PhysicsSandboxRenderLight &light);

std::optional<NativeWorldGridBounds> BuildNativeVpackerGridBounds(
        const sandbox::PhysicsSandboxRenderScene &scene,
        const std::unordered_set<std::uint32_t> &linkedMipSelectors);

bool NativeVpackerPlanesMatch(const NativeVpackerCullObject &left,
                              const NativeVpackerCullObject &right);

bool NativeVpackerObjectsCanMerge(const NativeVpackerCullObject &left,
                                  const NativeVpackerCullObject &right);

NativeVpackerCullScene BuildNativeVpackerCullScene(
        const sandbox::PhysicsSandboxRenderScene &scene);

NativeAlignedBox NativeAllTreesHqShadowBounds(
        const NativeVpackerCullScene &scene,
        std::uint64_t *includedObjectCount = nullptr);

std::unordered_set<std::uint32_t> NativeVpackerPackedInstances(
        const NativeVpackerCullScene &scene);

NativeAlignedBox NativeSpotReceiverBounds(
        const NativeVpackerCullScene &scene,
        const sandbox::PhysicsSandboxRenderLight &light,
        const Vec3 &samplePosition,
        std::unordered_set<std::uint32_t> *receiverInstances,
        NativeAlignedBox *accumulatedBounds = nullptr,
        std::unordered_set<const NativeVpackerCullObject *> *
                accumulatedObjects = nullptr);

bool NativePreservedSpotAxes(
        const sandbox::PhysicsSandboxRenderLight &light,
        Vec3 *side, Vec3 *up);

Vec3 NativePreservedSpotDov(
        const sandbox::PhysicsSandboxRenderLight &light);

bool NativeSpotRayDirection(
        const Vec3 &side, const Vec3 &up, const Vec3 &dov,
        float sampleX, float sampleY, Vec3 *direction);

float NativeMsvcSpotTangent(float cosine);

std::array<float, 2u> NativeAlignedPerspectiveDepthRange(
        const NativeAlignedBox &bounds, const Vec3 &position,
        const Vec3 &dov);

struct NativeAlignedPerspectiveFit {
    float leftSlope = 0.0f;
    float rightSlope = 0.0f;
    float bottomSlope = 0.0f;
    float topSlope = 0.0f;
    float minimumZ = 0.0f;
    float maximumZ = 0.0f;
};

NativeAlignedPerspectiveFit NativeFitAlignedPerspectiveBounds(
        const NativeAlignedBox &bounds, const Vec3 &position,
        const Vec3 &side, const Vec3 &up, const Vec3 &dov);

NativeSpotShadowProjection BuildNativeSpotShadowProjection(
        const sandbox::PhysicsSandboxRenderLight &light,
        const Vec3 &samplePosition,
        const NativeAlignedBox &receiverBounds,
        std::uint32_t shadowMapSize = 2048u);

float NativeSpotShadowCasterSlopeBias(
        const TraceTriangle &triangle,
        const AlphaRasterFootprint &footprint, int texelX, int texelY);

[[maybe_unused]] float NativePerspectiveReceiverDepth(
        float receiverZ, float nearZ, float inverseDepthRange,
        float receiverDepthBias);

float NativeSpotReceiverShaderDepth(
        const NativeSpotShadowProjection &projection,
        const Vec3 &receiverPosition);

bool NativeShadowViewportContains(int x, int y, std::uint32_t shadowMapSize = 2048u);

float NativeSpotShadowSampleDepth(
        const TriangleBvh &bvh,
        const NativeSpotShadowProjection &projection,
        int texelX, int texelY,
        const sandbox::PhysicsSandboxRenderScene &scene,
        const std::vector<std::uint32_t> &activeMipLevels,
        std::uint32_t ignoredInstance = InvalidIndex,
        std::uint32_t *hitTriangle = nullptr,
        PreparedPerspectiveTriangles *preparedTriangles = nullptr);

bool NativeSpotShadowVisible(
        const TriangleBvh &bvh,
        const NativeSpotShadowProjection &projection,
        const Vec3 &receiverPosition,
        const sandbox::PhysicsSandboxRenderScene &scene,
        const std::vector<std::uint32_t> &activeMipLevels,
        std::uint32_t ignoredInstance = InvalidIndex,
        std::uint32_t *hitTriangle = nullptr,
        float *receiverDepthOut = nullptr,
        float *shadowDepthOut = nullptr,
        int *texelXOut = nullptr,
        int *texelYOut = nullptr,
        PreparedPerspectiveTriangles *preparedTriangles = nullptr);

std::vector<std::uint32_t> NativeSpotShadowMipLevels(
        const sandbox::PhysicsSandboxRenderScene &scene,
        const NativeSpotShadowProjection &projection);

std::vector<Vec3> NativeDirectionalConeSamples(
        const Vec3 &sourceDirection, std::uint32_t requestedCount,
        float halfAngleDegrees,
        const std::vector<std::array<float, 3u>> &sphereSamples,
        std::uint32_t sphereMaximumCount);

std::vector<std::uint32_t> NativeShadowMipLevels(
        const sandbox::PhysicsSandboxRenderScene &scene,
        const NativeShadowProjection &projection);

std::uint8_t ToByte(float value);

std::uint32_t NativeRoundUnormUnits(float value, std::uint32_t maximum);

float QuantizeAccumulationUnorm16(float value);

template <std::size_t Size>
float NativeLlvmPipePolynomial(
        float value, const std::array<float, Size> &coefficients) {
    const float squared = value * value;
    float even = 0.0f;
    float odd = 0.0f;
    bool hasEven = false;
    bool hasOdd = false;
    for (std::size_t index = Size; index-- > 0u;) {
        if (index % 2u == 0u) {
            even = hasEven
                    ? std::fma(squared, even, coefficients[index])
                    : coefficients[index];
            hasEven = true;
        } else {
            odd = hasOdd
                    ? std::fma(squared, odd, coefficients[index])
                    : coefficients[index];
            hasOdd = true;
        }
    }
    return hasOdd ? std::fma(odd, value, even) : even;
}

float NativeLlvmPipePowOne(float value);

float NativeMapAccumSource(float accumulation, float color);

float NativeAdditiveA8Blend(float destination, float source);

float NativeLocalLightAccumulationStep(
        float accumulation, float value, float sampleScale,
        bool directA8Render);

float NativeLocalLightShaderDot(const Vec3 &a, const Vec3 &b);

float NativeLocalLightDistanceSquared(const Vec3 &toLight);

float NativeLocalLightConeDot(const Vec3 &a, const Vec3 &b);

Vec3 NativeLocalLightIncoming(
        const Vec3 &toLight, float distanceSquared);

[[maybe_unused]] Vec3 NativeLocalLightIncoming(const Vec3 &toLight);

struct NativeLocalLightShaderResult {
    float distanceSquared = 0.0f;
    float lambert = 0.0f;
    float attenuation = 0.0f;
    float cone = 1.0f;
    float lambertAttenuation = 0.0f;
    float value = 0.0f;
};

NativeLocalLightShaderResult NativeLocalLightShader(
        const Vec3 &toLight, const Vec3 &normal, const Vec3 &direction,
        float radius, float innerCosine, float outerCosine, bool spot);

float NativeDirectLocalLightSource(
        const NativeLocalLightShaderResult &shader, float color);

void DilateFourNeighbours(
        std::uint32_t size, std::uint32_t passCount,
        std::vector<std::uint8_t> *pixels, std::uint64_t *dilatedCount);

}  // namespace foreverviewer::lightmap_bake
