#include "app/viewer/standalone_lightmap_baker.h"

#include "app/viewer/lightmap/bake_internal.h"

namespace foreverviewer {
using namespace lightmap_bake;

#if defined(FOREVERVIEWER_STANDALONE_LIGHTMAP_TESTING)
std::array<float, 6u> StandaloneLightMapProjectionMipFilteringForTesting() {
    sandbox::PhysicsSandboxRenderScene scene;
    scene.instances.resize(2u);
    scene.mipSelectors.resize(1u);
    std::vector<TraceTriangle> source;
    for (std::uint32_t level = 0u; level < 2u; ++level) {
        scene.instances[level].mipBindings.push_back({0u, level});
        TraceTriangle triangle;
        triangle.a = {-1.0f, -1.0f, 3.0f + 3.0f * level};
        triangle.edge1 = {2.0f, 0.0f, 0.0f};
        triangle.edge2 = {0.0f, 2.0f, 0.0f};
        triangle.bounds.Include(triangle.a);
        triangle.bounds.Include(triangle.a + triangle.edge1);
        triangle.bounds.Include(triangle.a + triangle.edge2);
        triangle.centroid = triangle.a + (triangle.edge1 + triangle.edge2) / 3.0f;
        triangle.instanceIndex = level;
        triangle.vpackerCaster = true;
        triangle.staticVisionCaster = true;
        triangle.doubleSided = true;
        source.push_back(triangle);
    }
    const auto hq = NativeActiveShadowTriangles(source, scene, true, true, true);
    const auto perspective = NativeActiveShadowTriangles(source, scene, true, true, false);
    std::array<float, 6u> result{static_cast<float>(hq.size()), static_cast<float>(perspective.size())};
    for (std::size_t prefiltered = 0u; prefiltered < 2u; ++prefiltered) {
        const TriangleBvh bvh(perspective, prefiltered != 0u);
        for (std::uint32_t level = 0u; level < 2u; ++level) {
            const std::vector<std::uint32_t> levels{level};
            float distance = -1.0f;
            std::uint32_t hit = InvalidIndex;
            bvh.NearestIntersection({-0.25f, -0.25f, 0.0f}, {0.0f, 0.0f, 1.0f},
                    0.0f, 10.0f, &distance, &hit, true, true, nullptr, InvalidIndex, &scene, &levels);
            result[2u + prefiltered * 2u + level] = distance;
        }
    }
    return result;
}

std::vector<std::uint32_t> StandaloneLightMapDepthCacheForTesting(
        const std::vector<std::array<std::uint32_t, 2u>> &samples,
        std::uint32_t threadCount, std::uint64_t *computed) {
    NativeShadowDepthCache cache;
    std::vector<std::uint32_t> result(samples.size());
    std::atomic<std::size_t> next{0u};
    std::atomic<std::uint64_t> count{0u};
    const auto worker = [&]() {
        for (;;) {
            const auto index = next.fetch_add(1u);
            if (index >= samples.size()) break;
            const float depth = cache.Sample(samples[index][0], [&]() {
                count.fetch_add(1u);
                float value;
                std::memcpy(&value, &samples[index][1], sizeof(value));
                return value;
            });
            std::memcpy(&result[index], &depth, sizeof(depth));
        }
    };
    ParallelExecutor executor(threadCount);
    executor.Run(worker);
    if (computed) *computed = count.load();
    return result;
}

std::vector<std::array<float, 3u>> StandaloneLightMapDirectionalSamplesForTesting(
        const std::array<float, 3u> &source, std::uint32_t count, float halfAngle) {
    const auto samples = NativeDirectionalConeSamples(
            Normalize({source[0], source[1], source[2]}), count, halfAngle, {}, 0u);
    std::vector<std::array<float, 3u>> result;
    for (const auto &sample : samples) result.push_back({sample.x, sample.y, sample.z});
    return result;
}

std::uint32_t StandaloneLightMapBiasedShadowWinnerForTesting(
        const std::vector<
                std::array<std::array<float, 3u>, 3u>> &positions,
        float *rawDistance) {
    std::vector<TraceTriangle> triangles;
    triangles.reserve(positions.size());
    for (std::size_t index = 0u; index < positions.size(); ++index) {
        const auto point = [&](std::size_t vertex) {
            return Vec3{positions[index][vertex][0u],
                        positions[index][vertex][1u],
                        positions[index][vertex][2u]};
        };
        TraceTriangle triangle;
        triangle.a = point(0u);
        triangle.edge1 = point(1u) - triangle.a;
        triangle.edge2 = point(2u) - triangle.a;
        triangle.bounds.Include(triangle.a);
        triangle.bounds.Include(triangle.a + triangle.edge1);
        triangle.bounds.Include(triangle.a + triangle.edge2);
        triangle.centroid = triangle.a +
                (triangle.edge1 + triangle.edge2) / 3.0f;
        triangle.instanceIndex = static_cast<std::uint32_t>(index);
        triangle.staticVisionCaster = true;
        triangle.doubleSided = true;
        triangles.push_back(triangle);
    }
    TriangleBvh bvh(std::move(triangles));
    const AlphaRasterFootprint footprint{
            {1.0f, 0.0f, 0.0f},
            {0.0f, 1.0f, 0.0f},
            {0.0f, 0.0f, 1.0f},
            1.0f,
            1.0f,
            1.0f,
            0.000009999999747378752f,
            0.69999998807907104f};
    std::uint32_t winner = InvalidIndex;
    float distance = 1.0f;
    if (!bvh.NearestIntersection(
                {0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f},
                0.0f, 1.0f, &distance, &winner,
                true, false, &footprint)) {
        return InvalidIndex;
    }
    if (rawDistance != nullptr) *rawDistance = distance;
    return winner;
}

std::uint32_t StandaloneLightMapPerspectiveShadowWinnerForTesting(
        const std::vector<
                std::array<std::array<float, 3u>, 3u>> &positions,
        float nearZ, float farZ, int x, int y, float *rawDistance) {
    std::vector<TraceTriangle> triangles;
    triangles.reserve(positions.size());
    for (std::size_t index = 0u; index < positions.size(); ++index) {
        const auto point = [&](std::size_t vertex) {
            return Vec3{positions[index][vertex][0u],
                        positions[index][vertex][1u],
                        positions[index][vertex][2u]};
        };
        TraceTriangle triangle;
        triangle.a = point(0u);
        triangle.edge1 = point(1u) - triangle.a;
        triangle.edge2 = point(2u) - triangle.a;
        triangle.bounds.Include(triangle.a);
        triangle.bounds.Include(triangle.a + triangle.edge1);
        triangle.bounds.Include(triangle.a + triangle.edge2);
        triangle.centroid = triangle.a +
                (triangle.edge1 + triangle.edge2) / 3.0f;
        triangle.instanceIndex = static_cast<std::uint32_t>(index);
        triangle.staticVisionCaster = true;
        triangle.doubleSided = true;
        triangles.push_back(triangle);
    }
    TriangleBvh bvh(std::move(triangles));
    constexpr float ShadowMapSize = 2048.0f;
    constexpr float TextureScale =
            -(ShadowMapSize - 2.0f) * 0.5f / ShadowMapSize;
    constexpr float TextureTranslate = 0.5f / ShadowMapSize + 0.5f;
    const float sampleU = (static_cast<float>(x) + 0.5f) / ShadowMapSize;
    const float sampleV = (static_cast<float>(y) + 0.5f) / ShadowMapSize;
    const float sampleX = (sampleU - TextureTranslate) / TextureScale;
    const float sampleY = (sampleV - TextureTranslate) / TextureScale;
    Vec3 direction{};
    if (!NativeSpotRayDirection(
                {1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f},
                {0.0f, 0.0f, 1.0f}, sampleX, sampleY, &direction)) {
        return InvalidIndex;
    }
    AlphaRasterFootprint footprint;
    footprint.side = {1.0f, 0.0f, 0.0f};
    footprint.up = {0.0f, 1.0f, 0.0f};
    footprint.depth = {0.0f, 0.0f, 1.0f};
    footprint.inverseDepthRange = 1.0f / (farZ - nearZ);
    footprint.constantDepthBias = 0.000009999999747378752f;
    footprint.slopeScaleDepthBias = 0.69999998807907104f;
    footprint.perspective = true;
    footprint.perspectiveDov = {0.0f, 0.0f, 1.0f};
    footprint.perspectiveNearZ = nearZ;
    footprint.perspectiveFarZ = farZ;
    footprint.perspectiveLeftSlope = -1.0f;
    footprint.perspectiveRightSlope = 1.0f;
    footprint.perspectiveBottomSlope = -1.0f;
    footprint.perspectiveTopSlope = 1.0f;
    footprint.perspectiveNearZ = 0.001f;
    footprint.perspectiveFarZ = 1000.0f;
    footprint.perspectiveTexelX = x;
    footprint.perspectiveTexelY = y;
    std::uint32_t winner = InvalidIndex;
    float distance = farZ;
    if (!bvh.NearestIntersection(
                {0.0f, 0.0f, 0.0f}, direction,
                nearZ, farZ, &distance, &winner,
                true, false, &footprint)) {
        return InvalidIndex;
    }
    if (rawDistance != nullptr) *rawDistance = distance;
    return winner;
}

bool StandaloneLightMapRasterCoversForTesting(
        const std::array<std::array<float, 2u>, 3u> &triangle,
        int x, int y) {
    return NativeRasterCoversTexel(
            {{{triangle[0][0], triangle[0][1]},
              {triangle[1][0], triangle[1][1]},
              {triangle[2][0], triangle[2][1]}}},
            x, y);
}

bool StandaloneLightMapD3DClipRasterCoversForTesting(
        const std::array<std::array<float, 3u>, 3u> &triangle,
        const std::array<std::array<float, 4u>, 4u> &shaderRows,
        int x, int y) {
    std::array<NativeClipPoint, 3u> clipVertices{};
    for (std::size_t vertex = 0u; vertex < clipVertices.size(); ++vertex) {
        const Vec3 point{
                triangle[vertex][0u], triangle[vertex][1u],
                triangle[vertex][2u]};
        const auto dp4 = [&](std::size_t row) {
            return NativeShaderDp4(
                    point,
                    {shaderRows[row][0u], shaderRows[row][1u],
                     shaderRows[row][2u]},
                    shaderRows[row][3u]);
        };
        clipVertices[vertex] = {
                dp4(0u), dp4(1u), dp4(2u), dp4(3u)};
    }
    return NativeD3DClipRasterCovers(clipVertices, x, y);
}

bool StandaloneLightMapShadowRasterDistanceAcceptedForTesting(
        bool perspective, float distance,
        float minimumDistance, float maximumDistance) {
    AlphaRasterFootprint footprint;
    footprint.perspective = perspective;
    return NativeShadowRasterDistanceAccepted(
            &footprint, distance, minimumDistance, maximumDistance);
}

bool StandaloneLightMapDirectionalRasterCoversForTesting(
        const std::array<std::array<float, 3u>, 3u> &positions,
        const std::array<float, 3u> &center,
        const std::array<float, 3u> &dov,
        float halfX, float halfY, float nearZ, float farZ,
        int x, int y) {
    const auto point = [&](std::size_t vertex) {
        return Vec3{positions[vertex][0u], positions[vertex][1u],
                    positions[vertex][2u]};
    };
    TraceTriangle triangle;
    triangle.a = point(0u);
    triangle.edge1 = point(1u) - triangle.a;
    triangle.edge2 = point(2u) - triangle.a;
    triangle.bounds.Include(triangle.a);
    triangle.bounds.Include(triangle.a + triangle.edge1);
    triangle.bounds.Include(triangle.a + triangle.edge2);
    triangle.centroid = triangle.a +
            (triangle.edge1 + triangle.edge2) / 3.0f;
    triangle.instanceIndex = 0u;
    triangle.sourceTriangleIndex = 0u;
    triangle.vpackerCaster = true;
    triangle.staticVisionCaster = true;

    NativeShadowProjection projection;
    projection.center = {center[0u], center[1u], center[2u]};
    projection.dov = Normalize({dov[0u], dov[1u], dov[2u]});
    NativeSetDovFrame(projection.dov, &projection.side, &projection.up);
    projection.side = projection.side * -1.0f;
    projection.up = projection.up * -1.0f;
    projection.halfX = halfX;
    projection.halfY = halfY;
    projection.nearZ = nearZ;
    projection.farZ = farZ;
    projection.inverseDepthRange = 1.0f / (farZ - nearZ);

    TriangleBvh bvh({triangle});
    std::uint32_t hit = InvalidIndex;
    NativeShadowSampleDepth(
            bvh, projection, x, y, true, false, true,
            InvalidIndex, 0.5f, nullptr, nullptr, &hit);
    return hit != InvalidIndex;
}

std::uint32_t StandaloneLightMapSpotMipLevelForTesting(
        const std::vector<float> &farDistances, float minimumDepth,
        float bottomSlope, float topSlope) {
    return SelectPlugTreeVisualMipLevel(
            farDistances, minimumDepth, 1.0f,
            (topSlope - bottomSlope) * 0.5f);
}

std::uint32_t StandaloneLightMapSpotMipLevelFromAlignedBoundsForTesting(
        const std::vector<float> &farDistances, float centerDepth,
        const std::array<float, 3u> &halfExtents, float nearZ,
        float bottomSlope, float topSlope) {
    const float radius = Length(
            {halfExtents[0u], halfExtents[1u], halfExtents[2u]});
    return StandaloneLightMapSpotMipLevelForTesting(
            farDistances, centerDepth - radius - nearZ,
            bottomSlope, topSlope);
}

std::uint8_t StandaloneLightMapSampleAlphaForTesting(
        const sandbox::PhysicsSandboxRenderTexture &texture,
        const std::array<float, 2u> &uv,
        float mipLevel) {
    return static_cast<std::uint8_t>(std::clamp(
            static_cast<int>(std::nearbyint(
                    SampleWrappedAlpha(texture, {uv[0u], uv[1u]}, mipLevel))),
            0, 255));
}

std::uint8_t StandaloneLightMapSampleAddressedAlphaForTesting(
        const sandbox::PhysicsSandboxRenderTexture &texture,
        const std::array<float, 2u> &uv, float mipLevel,
        const std::array<unsigned, 2u> &address) {
    return static_cast<std::uint8_t>(std::clamp(
            static_cast<int>(std::nearbyint(
                    SampleAlpha(
                            texture, {uv[0u], uv[1u]},
                            mipLevel, address))),
            0, 255));
}

float StandaloneLightMapAnisotropicAlphaForTesting(
        const sandbox::PhysicsSandboxRenderTexture &texture,
        const std::array<float, 2u> &uv,
        const std::array<float, 2u> &derivativeX,
        const std::array<float, 2u> &derivativeY) {
    PerspectiveTextureDerivatives derivatives;
    derivatives.x = {derivativeX[0u], derivativeX[1u]};
    derivatives.y = {derivativeY[0u], derivativeY[1u]};
    derivatives.valid = true;
    return SampleWrappedAnisotropicAlpha(
            texture, {uv[0u], uv[1u]}, derivatives);
}

std::uint32_t StandaloneLightMapSpotSampleGridSideForTesting(
        std::uint32_t requestedCount) {
    return NativeSpotSampleGridSide(requestedCount);
}

std::array<float, 3u> StandaloneLightMapSpotSamplePositionForTesting(
        const sandbox::PhysicsSandboxRenderLight &light,
        std::uint32_t side, std::uint32_t x, std::uint32_t y) {
    const Vec3 position = NativeSpotSamplePosition(light, side, x, y);
    return {position.x, position.y, position.z};
}

float StandaloneLightMapSlopeMipLevelForTesting(unsigned level) {
    return NativeSlopeMipLevelValue(level);
}

float StandaloneLightMapSlopeMipSampleForTesting(float rho) {
    return NativeSlopeMipSample(rho);
}

float StandaloneLightMapSlopeMipSampleFromQuadForTesting(
        float depth00, float depth10, float depth01) {
    return NativeSlopeMipSampleFromQuad(depth00, depth10, depth01);
}

float StandaloneLightMapLocalLightAccumulationForTesting(
        float value, std::uint32_t sampleCount) {
    return NativeLocalLightAccumulationStep(
            0.0f, value, 1.0f / static_cast<float>(sampleCount),
            sampleCount == 1u);
}

float StandaloneLightMapAccumulationUnorm16ForTesting(float value) {
    return QuantizeAccumulationUnorm16(value);
}

std::array<float, 3u> StandaloneLightMapRgbAmbientCubeForTesting(
        const std::array<std::vector<StandaloneLightMapCubeLevel>, 6u> &faces,
        const std::array<float, 3u> &direction) {
    const auto color = SampleRgbAmbientCube(faces, {direction[0u], direction[1u], direction[2u]});
    return {color.x, color.y, color.z};
}

std::uint8_t StandaloneLightMapAdditiveA8ForTesting(
        std::uint8_t destination, float source) {
    return ToByte(NativeAdditiveA8Blend(
            static_cast<float>(destination) / 255.0f, source));
}

std::uint8_t StandaloneLightMapMapAccumA8ForTesting(
        std::uint8_t destination, std::uint16_t accumulation, float color) {
    const float accumulationValue =
            static_cast<float>(accumulation) / 65535.0f;
    return ToByte(NativeAdditiveA8Blend(
            static_cast<float>(destination) / 255.0f,
            NativeMapAccumSource(accumulationValue, color)));
}

std::array<float, 3u> StandaloneLightMapLocalLightIncomingForTesting(
        const std::array<float, 3u> &toLight) {
    const Vec3 incoming = NativeLocalLightIncoming(
            {toLight[0u], toLight[1u], toLight[2u]});
    return {incoming.x, incoming.y, incoming.z};
}

float StandaloneLightMapLocalLightValueForTesting(
        const std::array<float, 3u> &toLight,
        const std::array<float, 3u> &normal,
        const std::array<float, 3u> &direction,
        float radius, float innerCosine, float outerCosine) {
    return NativeLocalLightShader(
                   {toLight[0u], toLight[1u], toLight[2u]},
                   {normal[0u], normal[1u], normal[2u]},
                   {direction[0u], direction[1u], direction[2u]},
                   radius, innerCosine, outerCosine, true)
            .value;
}

float StandaloneLightMapDirectLocalLightSourceForTesting(
        const std::array<float, 3u> &toLight,
        const std::array<float, 3u> &normal,
        const std::array<float, 3u> &direction,
        float radius, float innerCosine, float outerCosine, float color) {
    const NativeLocalLightShaderResult shader = NativeLocalLightShader(
            {toLight[0u], toLight[1u], toLight[2u]},
            {normal[0u], normal[1u], normal[2u]},
            {direction[0u], direction[1u], direction[2u]},
            radius, innerCosine, outerCosine, true);
    return NativeDirectLocalLightSource(shader, color);
}

float StandaloneLightMapOrthographicSlopeBiasForTesting(
        const std::array<float, 3u> &depthPlane, int texelX, int texelY) {
    return NativeOrthographicShadowSlopeBias(depthPlane, texelX, texelY);
}

std::array<std::array<float, 4u>, 3u>
StandaloneLightMapOrthographicTextureRowsForTesting(
        const std::array<float, 3u> &center,
        const std::array<float, 3u> &side,
        const std::array<float, 3u> &up,
        const std::array<float, 3u> &dov,
        float halfX, float halfY, float nearZ,
        float inverseDepthRange, float receiverDepthBias) {
    NativeShadowProjection projection;
    projection.center = {center[0u], center[1u], center[2u]};
    projection.side = {side[0u], side[1u], side[2u]};
    projection.up = {up[0u], up[1u], up[2u]};
    projection.dov = {dov[0u], dov[1u], dov[2u]};
    projection.halfX = halfX;
    projection.halfY = halfY;
    projection.nearZ = nearZ;
    projection.inverseDepthRange = inverseDepthRange;
    projection.receiverDepthBias = receiverDepthBias;
    const auto rows = NativeOrthographicShadowTextureRows(projection);
    std::array<std::array<float, 4u>, 3u> result{};
    for (std::size_t index = 0u; index < rows.size(); ++index) {
        result[index] = {
                rows[index].x, rows[index].y,
                rows[index].z, rows[index].w};
    }
    return result;
}

float StandaloneLightMapPerspectiveReceiverDepthForTesting(
        float receiverZ, float nearZ, float inverseDepthRange,
        float receiverDepthBias) {
    return NativePerspectiveReceiverDepth(
            receiverZ, nearZ, inverseDepthRange, receiverDepthBias);
}

float StandaloneLightMapSpotReceiverShaderDepthForTesting(
        const std::array<float, 3u> &receiver,
        const std::array<float, 3u> &position,
        const std::array<float, 3u> &dov,
        float nearZ, float inverseDepthRange, float receiverDepthBias) {
    NativeSpotShadowProjection projection;
    projection.position = {position[0u], position[1u], position[2u]};
    projection.dov = {dov[0u], dov[1u], dov[2u]};
    projection.nearZ = nearZ;
    projection.inverseDepthRange = inverseDepthRange;
    projection.receiverDepthBias = receiverDepthBias;
    return NativeSpotReceiverShaderDepth(
            projection, {receiver[0u], receiver[1u], receiver[2u]});
}

bool StandaloneLightMapShadowViewportContainsForTesting(int x, int y) {
    return NativeShadowViewportContains(x, y);
}

std::array<std::array<float, 3u>, 2u>
StandaloneLightMapPreservedSpotAxesForTesting(
        const sandbox::PhysicsSandboxRenderLight &light) {
    Vec3 side{};
    Vec3 up{};
    if (!NativePreservedSpotAxes(light, &side, &up)) return {};
    return {{{side.x, side.y, side.z}, {up.x, up.y, up.z}}};
}

std::array<float, 2u> StandaloneLightMapSpotRaySlopesForTesting(
        const sandbox::PhysicsSandboxRenderLight &light,
        const std::array<float, 3u> &dovValues,
        float sampleX, float sampleY) {
    Vec3 side{};
    Vec3 up{};
    Vec3 direction{};
    const Vec3 dov{dovValues[0u], dovValues[1u], dovValues[2u]};
    if (!NativePreservedSpotAxes(light, &side, &up) ||
        !NativeSpotRayDirection(
                side, up, dov, sampleX, sampleY, &direction)) {
        return {};
    }
    const float forward = Dot(dov, direction);
    return {{Dot(side, direction) / forward,
             Dot(up, direction) / forward}};
}

std::vector<std::uint32_t>
StandaloneLightMapSpotReceiverInstancesForTesting(
        const sandbox::PhysicsSandboxRenderScene &scene,
        const sandbox::PhysicsSandboxRenderLight &light,
        const std::array<float, 3u> &samplePosition) {
    const NativeVpackerCullScene cullScene =
            BuildNativeVpackerCullScene(scene);
    std::unordered_set<std::uint32_t> instances;
    NativeSpotReceiverBounds(
            cullScene, light,
            {samplePosition[0], samplePosition[1], samplePosition[2]},
            &instances);
    std::vector<std::uint32_t> result(instances.begin(), instances.end());
    std::sort(result.begin(), result.end());
    return result;
}

std::vector<std::array<float, 6u>>
StandaloneLightMapAccumulatedSpotReceiverBoundsForTesting(
        const sandbox::PhysicsSandboxRenderScene &scene,
        const sandbox::PhysicsSandboxRenderLight &light,
        const std::vector<std::array<float, 3u>> &samplePositions) {
    const NativeVpackerCullScene cullScene =
            BuildNativeVpackerCullScene(scene);
    NativeAlignedBox accumulatedBounds;
    std::unordered_set<const NativeVpackerCullObject *> accumulatedObjects;
    std::vector<std::array<float, 6u>> result;
    result.reserve(samplePositions.size());
    for (const auto &samplePosition : samplePositions) {
        NativeSpotReceiverBounds(
                cullScene, light,
                {samplePosition[0u], samplePosition[1u],
                 samplePosition[2u]},
                nullptr, &accumulatedBounds, &accumulatedObjects);
        result.push_back({
                accumulatedBounds.center.x, accumulatedBounds.center.y,
                accumulatedBounds.center.z, accumulatedBounds.half.x,
                accumulatedBounds.half.y, accumulatedBounds.half.z});
    }
    return result;
}

std::array<float, 6u> StandaloneLightMapVpackerShadowBoundsForTesting(
        const sandbox::PhysicsSandboxRenderScene &scene) {
    const NativeAlignedBox bounds = NativeAllTreesHqShadowBounds(
            BuildNativeVpackerCullScene(scene));
    return {bounds.center.x, bounds.center.y, bounds.center.z,
            bounds.half.x, bounds.half.y, bounds.half.z};
}

std::vector<std::uint32_t>
StandaloneLightMapPackedReceiverInstancesForTesting(
        const sandbox::PhysicsSandboxRenderScene &scene) {
    return NativeVpackerPackedInstanceIndices(scene);
}

std::vector<std::array<float, 6u>>
StandaloneLightMapPackedBoundsForTesting(
        const sandbox::PhysicsSandboxRenderScene &scene) {
    const NativeVpackerCullScene cullScene =
            BuildNativeVpackerCullScene(scene);
    std::vector<std::array<float, 6u>> result;
    for (const auto &cell : cullScene.cells) {
        for (const auto &object : cell.packed) {
            result.push_back({object.center.x, object.center.y,
                              object.center.z, object.halfExtents.x,
                              object.halfExtents.y,
                              object.halfExtents.z});
        }
    }
    return result;
}

bool StandaloneLightMapPerspectiveRasterCoversForTesting(
        const std::array<std::array<float, 3u>, 3u> &positions,
        float nearZ, float farZ, int x, int y) {
    const auto point = [&](std::size_t vertex) {
        return Vec3{positions[vertex][0u], positions[vertex][1u],
                    positions[vertex][2u]};
    };
    TraceTriangle triangle;
    triangle.a = point(0u);
    triangle.edge1 = point(1u) - triangle.a;
    triangle.edge2 = point(2u) - triangle.a;
    triangle.bounds.Include(triangle.a);
    triangle.bounds.Include(triangle.a + triangle.edge1);
    triangle.bounds.Include(triangle.a + triangle.edge2);
    triangle.centroid = triangle.a +
            (triangle.edge1 + triangle.edge2) / 3.0f;
    triangle.doubleSided = true;
    triangle.vpackerCaster = true;
    TriangleBvh bvh({triangle});

    NativeSpotShadowProjection projection;
    projection.side = {1.0f, 0.0f, 0.0f};
    projection.up = {0.0f, 1.0f, 0.0f};
    projection.dov = {0.0f, 0.0f, 1.0f};
    projection.leftSlope = -1.0f;
    projection.rightSlope = 1.0f;
    projection.bottomSlope = -1.0f;
    projection.topSlope = 1.0f;
    projection.nearZ = nearZ;
    projection.farZ = farZ;
    projection.inverseDepthRange = 1.0f / (farZ - nearZ);
    projection.valid = farZ > nearZ;
    sandbox::PhysicsSandboxRenderScene scene;
    std::uint32_t hit = InvalidIndex;
    NativeSpotShadowSampleDepth(
            bvh, projection, x, y, scene, {}, InvalidIndex, &hit);
    return hit != InvalidIndex;
}

std::array<float, 2u> StandaloneLightMapLlvmPipePerspectiveUvForTesting(
        const std::array<std::array<float, 3u>, 3u> &clipPositions,
        const std::array<std::array<float, 2u>, 3u> &uvValues,
        int x, int y) {
    std::array<NativePerspectiveProjectedPoint, 3u> vertices{};
    std::array<Vec2, 3u> uv{};
    for (std::size_t vertex = 0u; vertex < vertices.size(); ++vertex) {
        const float clipX = clipPositions[vertex][0u];
        const float clipY = clipPositions[vertex][1u];
        const float clipW = clipPositions[vertex][2u];
        const float inverseW = 1.0f / clipW;
        const std::array<float, 2u> interpolationPosition =
                NativeLlvmPipeWindowPosition(clipX, clipY, clipW);
        vertices[vertex] = {
                0.0f, 0.0f, 0.0f, inverseW,
                interpolationPosition[0u], interpolationPosition[1u],
                clipX, clipY, 0.0f, clipW};
        uv[vertex] = {uvValues[vertex][0u], uvValues[vertex][1u]};
    }
    Vec2 result{};
    if (!NativeLlvmPipePerspectiveUvAtTexel(vertices, uv, x, y, &result)) {
        return {};
    }
    return {{result.x, result.y}};
}

std::array<float, 3u> StandaloneLightMapLlvmPipeAffineVec3ForTesting(
        const std::array<std::array<float, 2u>, 3u> &windowVertices,
        const std::array<std::array<float, 3u>, 3u> &values,
        int x, int y) {
    std::array<Vec2, 3u> nativeWindow{};
    std::array<Vec3, 3u> nativeValues{};
    for (std::size_t vertex = 0u; vertex < nativeWindow.size(); ++vertex) {
        nativeWindow[vertex] = {
                windowVertices[vertex][0u], windowVertices[vertex][1u]};
        nativeValues[vertex] = {
                values[vertex][0u], values[vertex][1u],
                values[vertex][2u]};
    }
    NativeLlvmPipeVec3Planes planes{};
    if (!NativeLlvmPipeAffineVec3Planes(
                nativeWindow, nativeValues, &planes)) {
        return {};
    }
    const Vec3 result = NativeLlvmPipeEvaluateVec3Planes(planes, x, y);
    return {{result.x, result.y, result.z}};
}

std::array<float, 3u> StandaloneLightMapLlvmPipeRectangleAffineVec3ForTesting(
        const std::array<std::array<float, 2u>, 6u> &windowVertices,
        const std::array<std::array<float, 3u>, 6u> &values,
        int x, int y) {
    std::array<Vec2, 6u> nativeWindow{};
    std::array<Vec3, 6u> nativeValues{};
    for (std::size_t vertex = 0u; vertex < nativeWindow.size(); ++vertex) {
        nativeWindow[vertex] = {
                windowVertices[vertex][0u], windowVertices[vertex][1u]};
        nativeValues[vertex] = {
                values[vertex][0u], values[vertex][1u], values[vertex][2u]};
    }
    NativeLlvmPipeVec3Planes planes{};
    NativeLlvmPipeVec3Planes duplicatePlanes{};
    if (!NativeLlvmPipeRectangleAffineVec3Planes(
                nativeWindow, nativeValues, nativeValues,
                &planes, &duplicatePlanes)) {
        return {};
    }
    const Vec3 result = NativeLlvmPipeEvaluateVec3Planes(planes, x, y);
    return {{result.x, result.y, result.z}};
}

std::array<float, 2u> StandaloneLightMapRasterPositionForTesting(
        const std::array<float, 2u> &sourceUv,
        const std::array<float, 4u> &mapping, float atlasSize,
        bool preconvertMultiBlock) {
    const Vec2 result = NativeLightMapRasterPosition(
            {sourceUv[0u], sourceUv[1u]}, mapping, atlasSize,
            preconvertMultiBlock);
    return {{result.x, result.y}};
}

std::array<float, 3u> StandaloneLightMapRasterVertexNormalForTesting(
        const std::array<float, 3u> &normal, std::uint32_t compression) {
    const Vec3 result = NativeRasterVertexNormal(
            {normal[0u], normal[1u], normal[2u]}, compression);
    return {{result.x, result.y, result.z}};
}

std::uint32_t StandaloneLightMapLlvmPipeBiasedD24ForTesting(
        const std::array<std::array<float, 3u>, 3u> &positions,
        const std::array<std::array<float, 4u>, 4u> &shaderRows,
        int x, int y) {
    std::array<NativePerspectiveProjectedPoint, 3u> vertices{};
    for (std::size_t vertex = 0u; vertex < vertices.size(); ++vertex) {
        const Vec3 point{
                positions[vertex][0u], positions[vertex][1u],
                positions[vertex][2u]};
        const auto dp4 = [&](std::size_t row) {
            return NativeShaderDp4(
                    point,
                    {shaderRows[row][0u], shaderRows[row][1u],
                     shaderRows[row][2u]},
                    shaderRows[row][3u]);
        };
        vertices[vertex] = NativeLlvmPipeProjectedPoint(
                dp4(0u), dp4(1u), dp4(2u), dp4(3u));
    }
    std::array<float, 3u> depthPlane{};
    if (!NativeLlvmPipePlaneCoefficients(
                vertices,
                {vertices[0u].depth, vertices[1u].depth,
                 vertices[2u].depth},
                &depthPlane)) {
        return 0x00ffffffu;
    }
    const float depth = NativeLlvmPipeEvaluatePlane(
                                depthPlane, static_cast<float>(x),
                                static_cast<float>(y)) +
            NativeLlvmPipeD24PolygonOffset(
                    vertices, 0.000009999999747378752f,
                    0.69999998807907104f);
    return NativeLlvmPipeD24Depth(depth);
}

bool StandaloneLightMapGpuShadowCullingForTesting() {
    std::uint32_t state = 0x7c9a184du;
    const auto random = [&]() {
        state = state * 1664525u + 1013904223u;
        return static_cast<float>(state >> 8u) * (1.0f / 16777216.0f);
    };
    std::size_t rejected = 0u;
    for (const auto size : {64u, 2048u, 8192u}) {
        for (unsigned iteration = 0u; iteration < 16384u; ++iteration) {
            const Vec3 center{random() * 4096.0f - 2048.0f,
                    random() * 4096.0f - 2048.0f, random() * 2048.0f - 32.0f};
            const float extent = random() * 64.0f;
            std::array<Vec3, 3u> points{};
            Aabb bounds;
            for (auto &point : points) {
                point = center + Vec3{(random() - 0.5f) * extent,
                        (random() - 0.5f) * extent, (random() - 0.5f) * extent};
                bounds.Include(point);
            }
            const std::array<NativeShaderRow, 4u> rows{{
                    {random() * 4.0f - 2.0f, random() - 0.5f, random() - 0.5f, random() * 512.0f},
                    {random() - 0.5f, random() * 4.0f - 2.0f, random() - 0.5f, random() * 512.0f},
                    {0.0f, 0.0f, 1.0001f, -0.1f}, {0.0f, 0.0f, 1.0f, 0.0f}}};
            if (GpuShadowBoundsMayIntersect(bounds, rows, size)) continue;
            ++rejected;
            std::array<NativeClipPoint, 3u> clip{};
            for (unsigned vertex = 0u; vertex < 3u; ++vertex) {
                const auto dp4 = [&](unsigned row) {
                    return NativeShaderDp4(points[vertex],
                            {rows[row].x, rows[row].y, rows[row].z}, rows[row].w);
                };
                clip[vertex] = {dp4(0u), dp4(1u), dp4(2u), dp4(3u)};
            }
            std::array<NativeClipPoint, 12u> polygon{};
            if (NativeD3DClipPolygon(clip, &polygon, size) >= 3u) return false;
        }
    }
    Aabb bounds;
    bounds.Include(Vec3{0.0f, 0.0f, 0.0f});
    auto nonfinite = std::array<NativeShaderRow, 4u>{};
    nonfinite[0u].x = std::numeric_limits<float>::quiet_NaN();
    return rejected > 10000u && GpuShadowBoundsMayIntersect(bounds, nonfinite, 2048u);
}

bool StandaloneLightMapPreparedPerspectiveIdentityForTesting() {
    constexpr std::array<std::array<Vec3, 3u>, 8u> fixtures{{
            {{{-2.0f, -2.0f, 2.0f}, {2.0f, -2.0f, 2.0f}, {0.0f, 2.0f, 2.0f}}},
            {{{-8.0f, -2.0f, 0.0001f}, {2.0f, -2.0f, 2.0f}, {0.0f, 5.0f, 2.0f}}},
            {{{-2.0f, -2.0f, 2.0f}, {2.0f, -2.0f, 2000.0f}, {0.0f, 2.0f, 2.0f}}},
            {{{-4.0f, -8.0f, -1.0f}, {4.0f, -2.0f, 3.0f}, {0.0f, 8.0f, 3.0f}}},
            {{{-0.5f, -0.5f, 1.0f}, {0.5f, -0.5f, 1.0f}, {0.0f, 0.5f, 1.0f}}},
            {{{-1.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 1.0f}, {1.0f, 0.0f, 1.0f}}},
            {{{-2.0f, -2.0f, -2.0f}, {2.0f, -2.0f, -2.0f}, {0.0f, 2.0f, -2.0f}}},
            {{{-0x1.000002p+0f, -1.0f, 1.0f}, {1.0f, -1.0f, 1.0f},
              {0.0f, 0x1.fffffep-1f, 1.0f}}}}};
    const auto same = [](float left, float right) {
        return std::memcmp(&left, &right, sizeof(float)) == 0;
    };
    for (const std::uint32_t size : {64u, 2048u, 8192u}) {
        for (const bool local : {false, true}) {
            AlphaRasterFootprint footprint;
            footprint.perspective = true;
            footprint.shadowMapSize = size;
            footprint.side = {1.0f, 0.0f, 0.0f};
            footprint.up = {0.0f, 1.0f, 0.0f};
            footprint.perspectiveDov = {0.0f, 0.0f, 1.0f};
            footprint.perspectiveNearZ = 0.001f;
            footprint.perspectiveFarZ = 1000.0f;
            footprint.perspectiveLeftSlope = footprint.perspectiveBottomSlope = -1.0f;
            footprint.perspectiveRightSlope = footprint.perspectiveTopSlope = 1.0f;
            footprint.constantDepthBias = 0.000009999999747378752f;
            footprint.slopeScaleDepthBias = 0.69999998807907104f;
            if (local) {
                footprint.perspectivePosition = {512.03125f, -32.0f, 64.0f};
                footprint.side = {0.0f, 0.0f, -1.0f};
                footprint.perspectiveDov = {1.0f, 0.0f, 0.0f};
            }
            // More triangles than slots exercises replacement as well as hits.
            std::vector<TraceTriangle> triangles(520u);
            for (std::size_t index = 0u; index < triangles.size(); ++index) {
                auto &triangle = triangles[index];
                const auto &points = fixtures[index % fixtures.size()];
                triangle.a = triangle.nativeLocalA = points[0u];
                triangle.edge1 = triangle.nativeLocalEdge1 = points[1u] - points[0u];
                triangle.edge2 = triangle.nativeLocalEdge2 = points[2u] - points[0u];
                triangle.uvA = {-0.125f, 0.75f};
                triangle.uvB = {2.03125f, -1.125f};
                triangle.uvC = {0.5625f, 3.25f};
                triangle.hasNativeLocalTransform = local;
                if (local) {
                    triangle.nativeWorldTransform.basisX = {0.0f, 0.0f, -1.0f};
                    triangle.nativeWorldTransform.basisY = {0.0f, 1.0f, 0.0f};
                    triangle.nativeWorldTransform.basisZ = {1.0f, 0.0f, 0.0f};
                    triangle.nativeWorldTransform.translation = {512.03125f, -32.0f, 64.0f};
                    triangle.a = {triangle.nativeLocalA.z + 512.03125f,
                            triangle.nativeLocalA.y - 32.0f,
                            -triangle.nativeLocalA.x + 64.0f};
                    triangle.edge1 = {triangle.nativeLocalEdge1.z,
                            triangle.nativeLocalEdge1.y, -triangle.nativeLocalEdge1.x};
                    triangle.edge2 = {triangle.nativeLocalEdge2.z,
                            triangle.nativeLocalEdge2.y, -triangle.nativeLocalEdge2.x};
                }
            }
            PreparedPerspectiveTriangles storage;
            auto otherProjection = footprint;
            otherProjection.perspectivePosition.x += 0.25f;
            otherProjection.perspectiveNearZ = 0.125f;
            otherProjection.perspectiveFarZ = 3.0f;
            otherProjection.perspectiveLeftSlope = -0.75f;
            otherProjection.perspectiveTopSlope = 1.25f;
            const std::array<int, 7u> texels{{0, 1, static_cast<int>(size / 4u),
                    static_cast<int>(size / 2u), static_cast<int>(3u * size / 4u),
                    static_cast<int>(size) - 2, static_cast<int>(size) - 1}};
            for (std::size_t pass = 0u; pass < 2u; ++pass) {
                for (std::size_t index = 0u; index < triangles.size(); ++index) {
                    const auto &triangle = triangles[pass == 0u
                            ? index : triangles.size() - 1u - index];
                    for (const int x : texels) {
                        for (const int y : texels) {
                            footprint.perspectiveTexelX = x;
                            footprint.perspectiveTexelY = y;
                            auto prepared = footprint;
                            prepared.preparedPerspective = &storage;
                            prepared.perspectiveProjection = &footprint;
                            auto *setup = PreparedPerspectiveFor(triangle, prepared);
                            const bool coverage = NativeD3DClipRasterCovers(
                                    setup->clip, x, y, size);
                            if (coverage != setup->Covers(x, y) ||
                                !same(NativePerspectiveRasterDepth(triangle, footprint),
                                      NativePerspectiveRasterDepth(triangle, prepared)) ||
                                !same(ShadowRasterDepthBias(triangle, footprint),
                                      ShadowRasterDepthBias(triangle, prepared))) {
                                return false;
                            }
                            for (const auto &sample : std::array<std::array<int, 2u>, 4u>{{
                                         {{x, y}}, {{x & ~1, y & ~1}},
                                         {{(x & ~1) + 1, y & ~1}},
                                         {{x & ~1, (y & ~1) + 1}}}}) {
                                Vec2 expected{}, actual{};
                                const bool expectedValid = PerspectiveTriangleUvAtTexel(
                                        triangle, footprint, sample[0u], sample[1u], &expected);
                                const bool actualValid = PerspectiveTriangleUvAtTexel(
                                        triangle, prepared, sample[0u], sample[1u], &actual);
                                if (expectedValid != actualValid || !same(expected.x, actual.x) ||
                                    !same(expected.y, actual.y)) return false;
                                if (!same(NativePerspectiveShadowColorDepthAtSample(
                                                  triangle, footprint, sample[0u], sample[1u]),
                                          NativePerspectiveShadowColorDepthAtSample(
                                                  triangle, prepared, sample[0u], sample[1u]))) {
                                    return false;
                                }
                            }
                            otherProjection.perspectiveTexelX = x;
                            otherProjection.perspectiveTexelY = y;
                            auto otherPrepared = otherProjection;
                            otherPrepared.preparedPerspective = &storage;
                            otherPrepared.perspectiveProjection = &otherProjection;
                            Vec2 expected{}, actual{};
                            const bool expectedValid = PerspectiveTriangleUvAtTexel(
                                    triangle, otherProjection, x, y, &expected);
                            const bool actualValid = PerspectiveTriangleUvAtTexel(
                                    triangle, otherPrepared, x, y, &actual);
                            if (expectedValid != actualValid || !same(expected.x, actual.x) ||
                                !same(expected.y, actual.y) ||
                                !same(NativePerspectiveRasterDepth(triangle, otherProjection),
                                      NativePerspectiveRasterDepth(triangle, otherPrepared)) ||
                                !same(NativePerspectiveShadowColorDepth(triangle, otherProjection),
                                      NativePerspectiveShadowColorDepth(triangle, otherPrepared))) {
                                return false;
                            }
                        }
                    }
                }
            }
        }
    }
    return true;
}

float StandaloneLightMapPerspectiveMipLevelForTesting(
        const std::array<std::array<float, 3u>, 3u> &positions,
        const std::array<std::array<float, 2u>, 3u> &uv,
        std::uint32_t textureWidth, std::uint32_t textureHeight,
        int x, int y) {
    const auto point = [&](std::size_t vertex) {
        return Vec3{positions[vertex][0u], positions[vertex][1u],
                    positions[vertex][2u]};
    };
    TraceTriangle triangle;
    triangle.a = point(0u);
    triangle.edge1 = point(1u) - triangle.a;
    triangle.edge2 = point(2u) - triangle.a;
    triangle.uvA = {uv[0u][0u], uv[0u][1u]};
    triangle.uvB = {uv[1u][0u], uv[1u][1u]};
    triangle.uvC = {uv[2u][0u], uv[2u][1u]};
    triangle.uvEdge1 = {
            uv[1u][0u] - uv[0u][0u],
            uv[1u][1u] - uv[0u][1u]};
    triangle.uvEdge2 = {
            uv[2u][0u] - uv[0u][0u],
            uv[2u][1u] - uv[0u][1u]};
    AlphaRasterFootprint footprint;
    footprint.side = {1.0f, 0.0f, 0.0f};
    footprint.up = {0.0f, 1.0f, 0.0f};
    footprint.perspectiveDov = {0.0f, 0.0f, 1.0f};
    footprint.perspective = true;
    footprint.perspectivePosition = {};
    footprint.perspectiveLeftSlope = -1.0f;
    footprint.perspectiveRightSlope = 1.0f;
    footprint.perspectiveBottomSlope = -1.0f;
    footprint.perspectiveTopSlope = 1.0f;
    footprint.perspectiveNearZ = 0.001f;
    footprint.perspectiveFarZ = 1000.0f;
    footprint.perspectiveTexelX = x;
    footprint.perspectiveTexelY = y;
    Vec2 centerUv{};
    if (!PerspectiveTriangleUvAtTexel(
                triangle, footprint, x, y, &centerUv)) {
        return 0.0f;
    }
    return PerspectiveTriangleMipLevel(
            PerspectiveTriangleUvDerivatives(triangle, footprint, centerUv),
            static_cast<float>(textureWidth),
            static_cast<float>(textureHeight));
}

float StandaloneLightMapPerspectiveRasterDepthForTesting(
        const std::array<std::array<float, 3u>, 3u> &positions,
        const std::array<float, 3u> &position,
        const std::array<float, 3u> &side,
        const std::array<float, 3u> &up,
        const std::array<float, 3u> &dov,
        float slope, float nearZ, float farZ, int x, int y) {
    const auto point = [&](std::size_t vertex) {
        return Vec3{positions[vertex][0u], positions[vertex][1u],
                    positions[vertex][2u]};
    };
    TraceTriangle triangle;
    triangle.a = point(0u);
    triangle.edge1 = point(1u) - triangle.a;
    triangle.edge2 = point(2u) - triangle.a;
    AlphaRasterFootprint footprint;
    footprint.side = {side[0u], side[1u], side[2u]};
    footprint.up = {up[0u], up[1u], up[2u]};
    footprint.perspective = true;
    footprint.perspectivePosition = {
            position[0u], position[1u], position[2u]};
    footprint.perspectiveDov = {dov[0u], dov[1u], dov[2u]};
    footprint.perspectiveNearZ = nearZ;
    footprint.perspectiveFarZ = farZ;
    footprint.perspectiveLeftSlope = -slope;
    footprint.perspectiveRightSlope = slope;
    footprint.perspectiveBottomSlope = -slope;
    footprint.perspectiveTopSlope = slope;
    footprint.perspectiveTexelX = x;
    footprint.perspectiveTexelY = y;
    return NativePerspectiveRasterDepth(triangle, footprint);
}

float StandaloneLightMapPerspectiveBiasedRasterDepthForTesting(
        const std::array<std::array<float, 3u>, 3u> &positions,
        const std::array<float, 3u> &position,
        const std::array<float, 3u> &side,
        const std::array<float, 3u> &up,
        const std::array<float, 3u> &dov,
        float slope, float nearZ, float farZ, int x, int y) {
    const auto point = [&](std::size_t vertex) {
        return Vec3{positions[vertex][0u], positions[vertex][1u],
                    positions[vertex][2u]};
    };
    TraceTriangle triangle;
    triangle.a = point(0u);
    triangle.edge1 = point(1u) - triangle.a;
    triangle.edge2 = point(2u) - triangle.a;
    AlphaRasterFootprint footprint;
    footprint.side = {side[0u], side[1u], side[2u]};
    footprint.up = {up[0u], up[1u], up[2u]};
    footprint.perspective = true;
    footprint.perspectivePosition = {
            position[0u], position[1u], position[2u]};
    footprint.perspectiveDov = {dov[0u], dov[1u], dov[2u]};
    footprint.perspectiveNearZ = nearZ;
    footprint.perspectiveFarZ = farZ;
    footprint.constantDepthBias = 0.000009999999747378752f;
    footprint.slopeScaleDepthBias = 0.69999998807907104f;
    footprint.perspectiveLeftSlope = -slope;
    footprint.perspectiveRightSlope = slope;
    footprint.perspectiveBottomSlope = -slope;
    footprint.perspectiveTopSlope = slope;
    footprint.perspectiveTexelX = x;
    footprint.perspectiveTexelY = y;
    return NativePerspectiveRasterDepth(triangle, footprint) +
            ShadowRasterDepthBias(triangle, footprint);
}

float StandaloneLightMapPerspectiveTransformedRasterDepthForTesting(
        const std::array<std::array<float, 3u>, 3u> &localPositions,
        const sandbox::PhysicsSandboxTransform &transform,
        const std::array<float, 3u> &position,
        const std::array<float, 3u> &side,
        const std::array<float, 3u> &up,
        const std::array<float, 3u> &dov,
        float slope, float nearZ, float farZ, int x, int y) {
    const auto localPoint = [&](std::size_t vertex) {
        return Vec3{localPositions[vertex][0u], localPositions[vertex][1u],
                    localPositions[vertex][2u]};
    };
    TraceTriangle triangle;
    triangle.nativeLocalA = localPoint(0u);
    triangle.nativeLocalEdge1 = localPoint(1u) - triangle.nativeLocalA;
    triangle.nativeLocalEdge2 = localPoint(2u) - triangle.nativeLocalA;
    triangle.nativeWorldTransform = transform;
    triangle.hasNativeLocalTransform = true;
    triangle.a = TransformPoint(transform, triangle.nativeLocalA);
    const Vec3 worldB = TransformPoint(transform, localPoint(1u));
    const Vec3 worldC = TransformPoint(transform, localPoint(2u));
    triangle.edge1 = worldB - triangle.a;
    triangle.edge2 = worldC - triangle.a;
    AlphaRasterFootprint footprint;
    footprint.side = {side[0u], side[1u], side[2u]};
    footprint.up = {up[0u], up[1u], up[2u]};
    footprint.perspective = true;
    footprint.perspectivePosition = {
            position[0u], position[1u], position[2u]};
    footprint.perspectiveDov = {dov[0u], dov[1u], dov[2u]};
    footprint.perspectiveNearZ = nearZ;
    footprint.perspectiveFarZ = farZ;
    footprint.perspectiveLeftSlope = -slope;
    footprint.perspectiveRightSlope = slope;
    footprint.perspectiveBottomSlope = -slope;
    footprint.perspectiveTopSlope = slope;
    footprint.perspectiveTexelX = x;
    footprint.perspectiveTexelY = y;
    return NativePerspectiveRasterDepth(triangle, footprint);
}

float StandaloneLightMapPerspectiveShadowColorDepthForTesting(
        const std::array<std::array<float, 3u>, 3u> &localTriangle,
        const std::array<std::array<float, 4u>, 4u> &shaderRows,
        float nearZ, float farZ, int x, int y) {
    std::array<NativeShaderRow, 4u> rows{};
    for (std::size_t row = 0u; row < rows.size(); ++row) {
        rows[row] = {
                shaderRows[row][0u], shaderRows[row][1u],
                shaderRows[row][2u], shaderRows[row][3u]};
    }
    const float inverseDepthRange = 1.0f / (farZ - nearZ);
    const float depthTranslation = -nearZ * inverseDepthRange;
    const float translatedW = rows[3u].w * inverseDepthRange;
    const NativeShaderRow colorDepthRow{
            rows[3u].x * inverseDepthRange,
            rows[3u].y * inverseDepthRange,
            rows[3u].z * inverseDepthRange,
            translatedW + depthTranslation};
    std::array<NativeClipPoint, 3u> clip{};
    for (std::size_t vertex = 0u; vertex < clip.size(); ++vertex) {
        const Vec3 point{
                localTriangle[vertex][0u], localTriangle[vertex][1u],
                localTriangle[vertex][2u]};
        const auto dp4 = [&](const NativeShaderRow &row) {
            return NativeShaderDp4(
                    point, {row.x, row.y, row.z}, row.w);
        };
        clip[vertex] = {
                dp4(rows[0u]), dp4(rows[1u]),
                dp4(rows[2u]), dp4(rows[3u]),
                dp4(colorDepthRow)};
    }
    return NativeLlvmPipeClippedPerspectiveScalarAtTexel(clip, x, y);
}

float StandaloneLightMapClippedPerspectiveShadowWithSlopeForTesting(
        const std::array<std::array<float, 5u>, 3u> &clipVertices,
        int x, int y) {
    std::array<NativeClipPoint, 3u> clip{};
    for (std::size_t vertex = 0u; vertex < clip.size(); ++vertex) {
        clip[vertex] = {
                clipVertices[vertex][0u], clipVertices[vertex][1u],
                clipVertices[vertex][2u], clipVertices[vertex][3u],
                clipVertices[vertex][4u]};
    }
    const auto depthAt = [&](int sampleX, int sampleY) {
        return NativeLlvmPipeClippedPerspectiveScalarAtSample(
                clip, x, y, sampleX, sampleY);
    };
    const int quadX = x & ~1;
    const int quadY = y & ~1;
    const float depth00 = depthAt(quadX, quadY);
    const float depth10 = depthAt(quadX + 1, quadY);
    const float depth01 = depthAt(quadX, quadY + 1);
    return depthAt(x, y) +
            NativeSlopeMipSampleFromQuad(depth00, depth10, depth01);
}

float StandaloneLightMapClippedPerspectiveScalarForTesting(
        const std::array<std::array<float, 3u>, 3u> &localTriangle,
        const std::array<std::array<float, 4u>, 5u> &shaderRows,
        int x, int y) {
    std::array<NativeClipPoint, 3u> clip{};
    for (std::size_t vertex = 0u; vertex < clip.size(); ++vertex) {
        const Vec3 point{
                localTriangle[vertex][0u], localTriangle[vertex][1u],
                localTriangle[vertex][2u]};
        const auto dp4 = [&](std::size_t row) {
            return NativeShaderDp4(
                    point,
                    {shaderRows[row][0u], shaderRows[row][1u],
                     shaderRows[row][2u]},
                    shaderRows[row][3u]);
        };
        clip[vertex] = {
                dp4(0u), dp4(1u), dp4(2u), dp4(3u), dp4(4u)};
    }
    return NativeLlvmPipeClippedPerspectiveScalarAtTexel(clip, x, y);
}

std::array<float, 2u>
StandaloneLightMapClippedPerspectiveUvForTesting(
        const std::array<std::array<float, 3u>, 3u> &localTriangle,
        const std::array<std::array<float, 4u>, 4u> &shaderRows,
        const std::array<std::array<float, 2u>, 3u> &vertexUv,
        int x, int y) {
    std::array<NativeClipPoint, 3u> clip{};
    for (std::size_t vertex = 0u; vertex < clip.size(); ++vertex) {
        const Vec3 point{
                localTriangle[vertex][0u], localTriangle[vertex][1u],
                localTriangle[vertex][2u]};
        const auto dp4 = [&](std::size_t row) {
            return NativeShaderDp4(
                    point,
                    {shaderRows[row][0u], shaderRows[row][1u],
                     shaderRows[row][2u]},
                    shaderRows[row][3u]);
        };
        clip[vertex] = {
                dp4(0u), dp4(1u), dp4(2u), dp4(3u),
                vertexUv[vertex][0u]};
    }
    const float u = NativeLlvmPipeClippedPerspectiveScalarAtTexel(
            clip, x, y);
    for (std::size_t vertex = 0u; vertex < clip.size(); ++vertex) {
        clip[vertex].value = vertexUv[vertex][1u];
    }
    const float v = NativeLlvmPipeClippedPerspectiveScalarAtTexel(
            clip, x, y);
    return {{u, v}};
}

bool StandaloneLightMapPerspectiveTransformedRasterCoversForTesting(
        const std::array<std::array<float, 3u>, 3u> &localPositions,
        const sandbox::PhysicsSandboxTransform &transform,
        const std::array<float, 3u> &position,
        const std::array<float, 3u> &side,
        const std::array<float, 3u> &up,
        const std::array<float, 3u> &dov,
        float slope, float nearZ, float farZ, int x, int y) {
    const auto localPoint = [&](std::size_t vertex) {
        return Vec3{localPositions[vertex][0u], localPositions[vertex][1u],
                    localPositions[vertex][2u]};
    };
    TraceTriangle triangle;
    triangle.nativeLocalA = localPoint(0u);
    triangle.nativeLocalEdge1 = localPoint(1u) - triangle.nativeLocalA;
    triangle.nativeLocalEdge2 = localPoint(2u) - triangle.nativeLocalA;
    triangle.nativeWorldTransform = transform;
    triangle.hasNativeLocalTransform = true;
    triangle.a = TransformPoint(transform, triangle.nativeLocalA);
    const Vec3 worldB = TransformPoint(transform, localPoint(1u));
    const Vec3 worldC = TransformPoint(transform, localPoint(2u));
    triangle.edge1 = worldB - triangle.a;
    triangle.edge2 = worldC - triangle.a;
    triangle.bounds.Include(triangle.a);
    triangle.bounds.Include(worldB);
    triangle.bounds.Include(worldC);
    triangle.centroid = triangle.a +
            (triangle.edge1 + triangle.edge2) / 3.0f;
    triangle.doubleSided = true;
    triangle.vpackerCaster = true;
    TriangleBvh bvh({triangle});

    NativeSpotShadowProjection projection;
    projection.position = {position[0u], position[1u], position[2u]};
    projection.side = {side[0u], side[1u], side[2u]};
    projection.up = {up[0u], up[1u], up[2u]};
    projection.dov = {dov[0u], dov[1u], dov[2u]};
    projection.leftSlope = -slope;
    projection.rightSlope = slope;
    projection.bottomSlope = -slope;
    projection.topSlope = slope;
    projection.nearZ = nearZ;
    projection.farZ = farZ;
    projection.inverseDepthRange = 1.0f / (farZ - nearZ);
    projection.valid = farZ > nearZ;
    sandbox::PhysicsSandboxRenderScene scene;
    std::uint32_t hit = InvalidIndex;
    NativeSpotShadowSampleDepth(
            bvh, projection, x, y, scene, {}, InvalidIndex, &hit);
    return hit != InvalidIndex;
}

std::array<std::array<float, 4u>, 4u>
StandaloneLightMapPerspectiveShaderRowsForTesting(
        const std::array<float, 3u> &position,
        const std::array<float, 3u> &side,
        const std::array<float, 3u> &up,
        const std::array<float, 3u> &dov,
        float slope, float nearZ, float farZ) {
    AlphaRasterFootprint footprint;
    footprint.side = {side[0u], side[1u], side[2u]};
    footprint.up = {up[0u], up[1u], up[2u]};
    footprint.perspectivePosition = {
            position[0u], position[1u], position[2u]};
    footprint.perspectiveDov = {dov[0u], dov[1u], dov[2u]};
    footprint.perspectiveNearZ = nearZ;
    footprint.perspectiveFarZ = farZ;
    footprint.perspectiveLeftSlope = -slope;
    footprint.perspectiveRightSlope = slope;
    footprint.perspectiveBottomSlope = -slope;
    footprint.perspectiveTopSlope = slope;
    const auto rows = NativePerspectiveShaderRows(footprint);
    std::array<std::array<float, 4u>, 4u> result{};
    for (std::size_t row = 0u; row < rows.size(); ++row) {
        result[row] = {
                rows[row].x, rows[row].y, rows[row].z, rows[row].w};
    }
    return result;
}

std::array<float, 2u>
StandaloneLightMapPerspectiveShadowTexturePixelForTesting(
        const std::array<float, 3u> &receiver,
        const std::array<std::array<float, 4u>, 4u> &projectionRows,
        std::uint32_t shadowMapSize) {
    std::array<NativeShaderRow, 4u> rows{};
    for (std::size_t row = 0u; row < rows.size(); ++row) {
        rows[row] = {
                projectionRows[row][0u], projectionRows[row][1u],
                projectionRows[row][2u], projectionRows[row][3u]};
    }
    return NativePerspectiveShadowTexturePixel(
            {receiver[0u], receiver[1u], receiver[2u]}, rows, shadowMapSize);
}

std::array<float, 2u>
StandaloneLightMapPerspectiveNativeTexturePixelForTesting(
        const std::array<float, 3u> &receiver,
        const std::array<float, 3u> &position,
        const std::array<float, 3u> &side,
        const std::array<float, 3u> &up,
        const std::array<float, 3u> &dov, float slope) {
    AlphaRasterFootprint footprint;
    footprint.side = {side[0u], side[1u], side[2u]};
    footprint.up = {up[0u], up[1u], up[2u]};
    footprint.perspectiveDov = {dov[0u], dov[1u], dov[2u]};
    footprint.perspectivePosition = {
            position[0u], position[1u], position[2u]};
    footprint.perspectiveLeftSlope = -slope;
    footprint.perspectiveRightSlope = slope;
    footprint.perspectiveBottomSlope = -slope;
    footprint.perspectiveTopSlope = slope;
    return NativePerspectiveShadowTexturePixel(
            {receiver[0u], receiver[1u], receiver[2u]}, footprint);
}

std::array<float, 2u> StandaloneLightMapAlignedSpotDepthRangeForTesting(
        const std::array<float, 3u> &position,
        const std::array<float, 3u> &dov,
        const std::array<float, 3u> &lightCenter,
        const std::array<float, 3u> &lightHalf,
        const std::array<float, 3u> &receiverCenter,
        const std::array<float, 3u> &receiverHalf) {
    NativeAlignedBox bounds{
            {lightCenter[0u], lightCenter[1u], lightCenter[2u]},
            {lightHalf[0u], lightHalf[1u], lightHalf[2u]}};
    const NativeAlignedBox receiver{
            {receiverCenter[0u], receiverCenter[1u], receiverCenter[2u]},
            {receiverHalf[0u], receiverHalf[1u], receiverHalf[2u]}};
    if (!bounds.Intersect(receiver)) {
        return {0.0f, 0.0f};
    }
    return NativeAlignedPerspectiveDepthRange(
            bounds,
            {position[0u], position[1u], position[2u]},
            {dov[0u], dov[1u], dov[2u]});
}

float StandaloneLightMapNativeShadowSortDistanceForTesting(
        const std::array<float, 3u> &center,
        const std::array<float, 3u> &position,
        const std::array<float, 3u> &side,
        const std::array<float, 3u> &up,
        const std::array<float, 3u> &dov) {
    AlphaRasterFootprint footprint;
    footprint.side = {side[0u], side[1u], side[2u]};
    footprint.up = {up[0u], up[1u], up[2u]};
    footprint.perspectivePosition = {
            position[0u], position[1u], position[2u]};
    footprint.perspectiveDov = {dov[0u], dov[1u], dov[2u]};
    return NativeShadowSortDistanceSquared(
            {center[0u], center[1u], center[2u]}, footprint);
}

float StandaloneLightMapNativeSpotTangentForTesting(float cosine) {
    return NativeMsvcSpotTangent(cosine);
}

std::array<float, 3u> StandaloneLightMapPreservedSpotDovForTesting(
        const sandbox::PhysicsSandboxRenderLight &light) {
    const Vec3 dov = NativePreservedSpotDov(light);
    return {dov.x, dov.y, dov.z};
}

std::array<float, 3u> StandaloneLightMapNativeNormalizeForTesting(
        const std::array<float, 3u> &value) {
    const Vec3 normalized = NativeX87Normalize(
            {value[0u], value[1u], value[2u]});
    return {normalized.x, normalized.y, normalized.z};
}

std::array<float, 9u> StandaloneLightMapNativeDovFrameForTesting(
        const std::array<float, 3u> &value) {
    const Vec3 direction{value[0u], value[1u], value[2u]};
    Vec3 side{};
    Vec3 up{};
    NativeSetDovFrame(direction, &side, &up);
    const Vec3 dov = NativeX87Normalize(direction);
    return {side.x, side.y, side.z,
            up.x, up.y, up.z,
            dov.x, dov.y, dov.z};
}

std::array<float, 6u> StandaloneLightMapAlignedPerspectiveFitForTesting(
        const std::array<float, 3u> &center,
        const std::array<float, 3u> &half,
        const std::array<float, 3u> &position,
        const std::array<float, 3u> &side,
        const std::array<float, 3u> &up,
        const std::array<float, 3u> &dov) {
    const NativeAlignedPerspectiveFit fit =
            NativeFitAlignedPerspectiveBounds(
                    {{center[0u], center[1u], center[2u]},
                     {half[0u], half[1u], half[2u]}},
                    {position[0u], position[1u], position[2u]},
                    {side[0u], side[1u], side[2u]},
                    {up[0u], up[1u], up[2u]},
                    {dov[0u], dov[1u], dov[2u]});
    return {fit.leftSlope, fit.rightSlope,
            fit.bottomSlope, fit.topSlope,
            fit.minimumZ, fit.maximumZ};
}
#endif

}  // namespace foreverviewer
