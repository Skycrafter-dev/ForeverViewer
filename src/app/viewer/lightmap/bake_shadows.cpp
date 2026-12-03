#include "app/viewer/lightmap/bake_internal.h"

namespace foreverviewer::lightmap_bake {

AlphaRasterFootprint NativeOrthographicShadowFootprint(
        const NativeShadowProjection &projection, int texelX, int texelY) {
    const float ShadowMapSize = static_cast<float>(projection.shadowMapSize);
    AlphaRasterFootprint footprint{
            projection.side, projection.up, projection.dov,
            (ShadowMapSize - 2.0f) / (2.0f * projection.halfX),
            (ShadowMapSize - 2.0f) / (2.0f * projection.halfY),
            projection.inverseDepthRange,
            0.000009999999747378752f,
            0.69999998807907104f};
    footprint.shadowMapSize = projection.shadowMapSize;
    const Vec3 inverseCenter = projection.center * -1.0f;
    const auto viewRow = [&](const Vec3 &axis) {
        return std::array<float, 4u>{
                axis.x, axis.y, axis.z,
                NativeFloatTransformComponent(inverseCenter, axis, 0.0f)};
    };
    footprint.orthographicViewX = viewRow(projection.side);
    footprint.orthographicViewY = viewRow(projection.up);
    footprint.orthographicViewZ = viewRow(projection.dov);
    footprint.orthographicScaleX = -1.0f / projection.halfX;
    footprint.orthographicScaleY = 1.0f / projection.halfY;
    footprint.orthographicScaleZ = projection.inverseDepthRange;
    footprint.orthographicTranslateZ =
            -projection.nearZ * projection.inverseDepthRange;
    footprint.orthographicVerticalScaleY =
            projection.verticalRasterScaleY;
    footprint.orthographicVerticalOffsetY =
            projection.verticalRasterOffsetY;
    footprint.orthographicExtendedVertical =
            projection.hasVerticalRasterProjection;
    footprint.orthographicTexelX = texelX;
    footprint.orthographicTexelY = texelY;
    footprint.orthographicShaderProjection = true;
    return footprint;
}

LightMapBakePasses::ShadowDraw GpuOrthographicCasterDraw(
        const GpuCasterGroup &group, const AlphaRasterFootprint &footprint,
        const sandbox::PhysicsSandboxRenderScene *meshScene) {
    auto draw = GpuCasterDraw(group, meshScene);
    const auto &triangle = *group.triangle;
    const auto row = [](const std::array<float, 4u> &values) {
        return NativeShaderRow{values[0u], values[1u], values[2u], values[3u]};
    };
    const auto values = [](const NativeShaderRow &r) {
        return std::array<float, 4u>{r.x, r.y, r.z, r.w};
    };
    const auto scale = [](const NativeShaderRow &r, float s) {
        return NativeShaderRow{r.x * s, r.y * s, r.z * s, r.w * s};
    };
    NativeShaderRow x = row(footprint.orthographicViewX);
    NativeShaderRow y = row(footprint.orthographicViewY);
    NativeShaderRow z = row(footprint.orthographicViewZ);
    const NativeShaderRow worldY = y;
    if (triangle.hasNativeLocalTransform) {
        x = NativeFloatComposeShaderRow(triangle.nativeWorldTransform, x);
        y = NativeFloatComposeShaderRow(triangle.nativeWorldTransform, y);
        z = NativeFloatComposeShaderRow(triangle.nativeWorldTransform, z);
    }
    x = scale(x, footprint.orthographicScaleX);
    y = scale(y, footprint.orthographicScaleY);
    draw.colorYRow = values(y);
    if (footprint.orthographicExtendedVertical) {
        const auto projected = [&](const Vec3 &basis, float translation, bool offset) {
            long double value = static_cast<long double>(basis.x) * worldY.x;
            value += static_cast<long double>(basis.y) * worldY.y;
            value += static_cast<long double>(basis.z) * worldY.z;
            value += translation;
            value *= footprint.orthographicVerticalScaleY;
            if (offset) value += footprint.orthographicVerticalOffsetY;
            return static_cast<float>(value);
        };
        if (triangle.hasNativeLocalTransform) {
            y = {projected(ToVec3(triangle.nativeWorldTransform.basisX), 0.0f, false),
                 projected(ToVec3(triangle.nativeWorldTransform.basisY), 0.0f, false),
                 projected(ToVec3(triangle.nativeWorldTransform.basisZ), 0.0f, false),
                 projected(ToVec3(triangle.nativeWorldTransform.translation), worldY.w, true)};
        } else {
            y = {projected({1.0f, 0.0f, 0.0f}, 0.0f, false),
                 projected({0.0f, 1.0f, 0.0f}, 0.0f, false),
                 projected({0.0f, 0.0f, 1.0f}, 0.0f, false),
                 projected({}, worldY.w, true)};
        }
    }
    z = scale(z, footprint.orthographicScaleZ);
    z.w += footprint.orthographicTranslateZ;
    z.w += triangle.shadowDepthOffset * footprint.orthographicScaleZ;
    draw.rows[0u] = values(x);
    draw.rows[1u] = values(y);
    draw.rows[2u] = values(z);
    draw.rows[3u] = {0.0f, 0.0f, 0.0f, 1.0f};
    draw.rows[4u] = values(z);
    draw.clockwise = Dot(Cross(footprint.side, footprint.up), footprint.depth) > 0.0f;
    return draw;
}

NativeShadowProjection BuildNativeShadowProjection(
        const NativeAlignedBox &worldBounds, const Vec3 &nativeDov,
        const NativeAlignedBox *fallbackCasterBounds,
        std::uint32_t shadowMapSize) {
    // CHmsPackLightMap::RenderLightDir/RenderLightAmbientDome copy the HQ-tree
    // world box into CPlugVolumeShadow. Shadow_ComputeWorldPrVolume centers
    // the shadow camera on that box, uses GmMat3::SetDOV(light DOV), transforms
    // the aligned box into light space. PackLightMap's private forced shadow
    // volume has flag 8 set; for its directional lights (including the
    // synthetic ambient-dome light) Shadow_ComputeWorldPrVolume extends the
    // far plane by 5 world units, then expands every frustum edge by
    // abs(edge)*1e-4.
    constexpr float DirectionalFarExtension = 5.0f;
    constexpr float FrustumExpansion = 0.00009999999747378752f;

    NativeShadowProjection result;
    result.shadowMapSize = shadowMapSize;
    result.center = worldBounds.center;
    const Vec3 worldHalfExtent = worldBounds.half;
    result.dov = Normalize(nativeDov);
    NativeSetDovFrame(result.dov, &result.side, &result.up);
    // Shadow_ComputeWorldPrVolume installs SetDOV's forward row with the
    // opposite transverse pair.  The 180-degree rotation is geometrically
    // equivalent away from raster edges, but it determines which shared
    // fixed-point edges satisfy D3D9's top-left fill convention.
    result.side = result.side * -1.0f;
    result.up = result.up * -1.0f;

    const auto transformedHalfExtent = [&](const Vec3 &axis) {
        // GmBoxAligned::SetMult evaluates the Y contribution before X.
        // Direct3D leaves x87 in 24-bit precision, so the addition order is
        // observable in the final orthographic projection scale.
        float value = std::fabs(axis.y) * worldHalfExtent.y;
        value += std::fabs(axis.x) * worldHalfExtent.x;
        value += std::fabs(axis.z) * worldHalfExtent.z;
        return value;
    };
    float halfX = transformedHalfExtent(result.side);
    float halfY = transformedHalfExtent(result.up);
    const float halfZ = transformedHalfExtent(result.dov);
    halfX = std::max(halfX, 1.0e-6f);
    halfY = std::max(halfY, 1.0e-6f);

    float minimumX = -halfX;
    float maximumX = halfX;
    float minimumY = -halfY;
    float maximumY = halfY;
    float minimumZ = -halfZ;
    float maximumZ = halfZ + DirectionalFarExtension;
    minimumX -= std::fabs(minimumX) * FrustumExpansion;
    maximumX += std::fabs(maximumX) * FrustumExpansion;
    minimumY -= std::fabs(minimumY) * FrustumExpansion;
    maximumY += std::fabs(maximumY) * FrustumExpansion;
    minimumZ -= std::fabs(minimumZ) * FrustumExpansion;
    maximumZ += std::fabs(maximumZ) * FrustumExpansion;

    const float width = maximumX - minimumX;
    const float height = maximumY - minimumY;
    result.halfX = std::max(width * 0.5f, 1.0e-6f);
    result.halfY = std::max(height * 0.5f, 1.0e-6f);
    if (result.up.x == 0.0f && result.up.z == 0.0f) {
        const float translation = NativeFloatTransformComponent(
                result.center * -1.0f, result.up, 0.0f);
        float minimum = std::numeric_limits<float>::infinity();
        float maximum = -std::numeric_limits<float>::infinity();
        for (unsigned corner = 0u; corner < 8u; ++corner) {
            const Vec3 point{
                    (corner & 1u) != 0u
                            ? worldBounds.center.x + worldBounds.half.x
                            : worldBounds.center.x - worldBounds.half.x,
                    (corner & 2u) != 0u
                            ? worldBounds.center.y + worldBounds.half.y
                            : worldBounds.center.y - worldBounds.half.y,
                    (corner & 4u) != 0u
                            ? worldBounds.center.z + worldBounds.half.z
                            : worldBounds.center.z - worldBounds.half.z};
            const float projected = NativeFloatTransformComponent(
                    point, result.up, translation);
            minimum = std::min(minimum, projected);
            maximum = std::max(maximum, projected);
        }
        // GmBoxAligned::SetMult retains its centered x87 result until the
        // orthographic matrix consumes it. For the exactly vertical SetDOV
        // frame both reconstructed endpoints land one binary32 step above
        // separately transformed and spilled corners.
        minimum = std::nextafter(
                minimum, std::numeric_limits<float>::infinity());
        maximum = std::nextafter(
                maximum, std::numeric_limits<float>::infinity());
        const long double expandedMinimum =
                static_cast<long double>(minimum) -
                std::fabs(static_cast<long double>(minimum)) *
                        FrustumExpansion;
        const long double expandedMaximum =
                static_cast<long double>(maximum) +
                std::fabs(static_cast<long double>(maximum)) *
                        FrustumExpansion;
        const long double height = expandedMaximum - expandedMinimum;
        result.verticalRasterScaleY = 2.0L / height;
        result.verticalRasterOffsetY =
                -(expandedMaximum + expandedMinimum) / height;
        result.hasVerticalRasterProjection = true;
    }
    result.nearZ = minimumZ;
    result.farZ = maximumZ;
    if (fallbackCasterBounds != nullptr && fallbackCasterBounds->IsValid()) {
        const Vec3 fallbackCenter = fallbackCasterBounds->center;
        const Vec3 fallbackHalfExtent = fallbackCasterBounds->half;
        const float viewZTranslation = NativeFloatTransformComponent(
                result.center * -1.0f, result.dov, 0.0f);
        const float fallbackCenterZ = NativeFloatTransformComponent(
                fallbackCenter, result.dov, viewZTranslation);
        const float fallbackHalfZ = NativeFloatTransformComponent(
                fallbackHalfExtent,
                {std::fabs(result.dov.x), std::fabs(result.dov.y),
                 std::fabs(result.dov.z)},
                0.0f);
        // Shadow_RenderCaster's StaticVision fallback expands only the near
        // plane to the minimum projected collision-corpus bound. The far
        // plane and XY framing remain those of PackLightMap's HQ-tree box.
        result.nearZ = std::min(
                result.nearZ, fallbackCenterZ - fallbackHalfZ);
    }
    const float depthRange = std::max(result.farZ - result.nearZ, 1.0e-6f);
    result.inverseDepthRange = 1.0f / depthRange;

    // Shadow_ComputeDepthRangeAndBias keeps GbxVisualToCameraZ01Custom itself
    // unbiased, but WorldPw01Shadow is a different matrix.  Its Z translation
    // is -v30 where, for PackLightMap's resolved color shadow target,
    //
    //   v23 = (2 / depthRange) /
    //         min(abs(orthoProjectionX), abs(orthoProjectionY))
    //   v30 = 2 * (DepthBias * 7) / (width + height) * v23.
    //
    // PackLightMap constructs its private CHmsShadowGroup with DepthBias=0.3.
    // This receiver-side term is distinct from both the caster color's
    // SlopeInMip addition and D3DRS_DEPTHBIAS used by the raster depth test.
    const float ShadowMapSize = static_cast<float>(shadowMapSize);
    constexpr float PackLightMapDepthBias = 0.30000001192092896f;
    constexpr float NativeDepthBiasScale = 7.0f;
    const float minimumProjectionScale = std::min(
            1.0f / result.halfX, 1.0f / result.halfY);
    const float v23 = 2.0f * result.inverseDepthRange /
            std::max(minimumProjectionScale, 1.0e-12f);
    result.receiverDepthBias =
            2.0f * (PackLightMapDepthBias * NativeDepthBiasScale) /
            (ShadowMapSize + ShadowMapSize) * v23;
    return result;
}

Vec3 NativeShadowLightSpace(
        const NativeShadowProjection &projection, const Vec3 &world) {
    const Vec3 relative = world - projection.center;
    return {Dot(projection.side, relative), Dot(projection.up, relative),
            Dot(projection.dov, relative)};
}

float NativeOrthographicShadowColorDepth(
        const NativeShadowProjection &projection,
        const TraceTriangle &triangle, int texelX, int texelY,
        std::array<float, 3u> *outputDepthPlane) {
    const Vec3 inverseCenter = projection.center * -1.0f;
    const auto viewRow = [&](const Vec3 &axis) {
        return NativeShaderRow{
                axis.x, axis.y, axis.z,
                NativeFloatTransformComponent(
                        inverseCenter, axis, 0.0f)};
    };
    const auto scaledRow = [](const NativeShaderRow &row, float scale) {
        return NativeShaderRow{
                row.x * scale, row.y * scale,
                row.z * scale, row.w * scale};
    };
    NativeShaderRow viewX = viewRow(projection.side);
    NativeShaderRow viewY = viewRow(projection.up);
    NativeShaderRow viewZ = viewRow(projection.dov);
    if (triangle.hasNativeLocalTransform) {
        // Native composes the object transform into the view matrix before
        // applying the orthographic projection. Scaling an already-composed
        // object-to-clip row is algebraically equivalent but not bit exact.
        viewX = NativeFloatComposeShaderRow(
                triangle.nativeWorldTransform, viewX);
        viewY = NativeFloatComposeShaderRow(
                triangle.nativeWorldTransform, viewY);
        viewZ = NativeFloatComposeShaderRow(
                triangle.nativeWorldTransform, viewZ);
    }
    NativeShaderRow clipX = scaledRow(
            viewX, -1.0f / projection.halfX);
    NativeShaderRow clipY = scaledRow(
            viewY, 1.0f / projection.halfY);
    NativeShaderRow clipZ = scaledRow(
            viewZ, projection.inverseDepthRange);
    clipZ.w += -projection.nearZ * projection.inverseDepthRange;
    clipZ.w += triangle.shadowDepthOffset * projection.inverseDepthRange;
    NativeShaderRow clipW{0.0f, 0.0f, 0.0f, 1.0f};
    const std::array<Vec3, 3u> world{{
            triangle.a,
            triangle.a + triangle.edge1,
            triangle.a + triangle.edge2}};
    const std::array<Vec3, 3u> local{{
            triangle.nativeLocalA,
            triangle.nativeLocalA + triangle.nativeLocalEdge1,
            triangle.nativeLocalA + triangle.nativeLocalEdge2}};
    std::array<NativePerspectiveProjectedPoint, 3u> projected{};
    std::array<float, 3u> colorDepth{};
    for (std::size_t vertex = 0u; vertex < projected.size(); ++vertex) {
        const Vec3 &point = triangle.hasNativeLocalTransform
                ? local[vertex]
                : world[vertex];
        const auto dp4 = [&](const NativeShaderRow &row) {
            return NativeShaderDp4(
                    point, {row.x, row.y, row.z}, row.w);
        };
        const float x = dp4(clipX);
        const float y = dp4(clipY);
        const float z = dp4(clipZ);
        const float w = dp4(clipW);
        projected[vertex] = NativeLlvmPipeProjectedPoint(
                x, y, z, w, projection.shadowMapSize);
        colorDepth[vertex] = NativeShaderDp4(
                point, {clipZ.x, clipZ.y, clipZ.z}, clipZ.w);
    }
    std::array<float, 3u> depthPlane{};
    if (!NativeLlvmPipePlaneCoefficients(
                projected, colorDepth, &depthPlane)) {
        return std::numeric_limits<float>::infinity();
    }
    if (outputDepthPlane != nullptr) *outputDepthPlane = depthPlane;
    return NativeLlvmPipeEvaluatePlane(
            depthPlane, static_cast<float>(texelX),
            static_cast<float>(texelY));
}

std::array<NativeShaderRow, 3u> NativeOrthographicShadowTextureRows(
        const NativeShadowProjection &projection) {
    const float ShadowMapSize = static_cast<float>(projection.shadowMapSize);
    const float BiasScale =
            (ShadowMapSize - 2.0f) * 0.5f / ShadowMapSize;
    const float BiasTranslate = 0.5f + 0.5f / ShadowMapSize;
    const Vec3 inverseCenter = projection.center * -1.0f;
    const auto viewRow = [&](const Vec3 &axis) {
        return NativeShaderRow{
                axis.x, axis.y, axis.z,
                NativeFloatTransformComponent(
                        inverseCenter, axis, 0.0f)};
    };
    const auto scaledRow = [](const NativeShaderRow &row, float scale) {
        return NativeShaderRow{
                row.x * scale, row.y * scale,
                row.z * scale, row.w * scale};
    };
    const auto textureRow = [BiasTranslate](const NativeShaderRow &row, float scale) {
        return NativeShaderRow{
                row.x * scale, row.y * scale, row.z * scale,
                row.w * scale + BiasTranslate};
    };
    // Native combines the projection and texture-bias scales before applying
    // them to the view rows. The grouping matters at texel boundaries.
    const float textureScaleX =
            (-1.0f / projection.halfX) * BiasScale;
    const float textureScaleY =
            (1.0f / projection.halfY) * -BiasScale;
    NativeShaderRow projectedZ = scaledRow(
            viewRow(projection.dov), projection.inverseDepthRange);
    projectedZ.w +=
            (-projection.nearZ * projection.inverseDepthRange) -
            projection.receiverDepthBias;
    return {{textureRow(viewRow(projection.side), textureScaleX),
             textureRow(viewRow(projection.up), textureScaleY), projectedZ}};
}

Vec2 NativeShadowTexturePixel(
        const NativeShadowProjection &projection, const Vec3 &world) {
    const float ShadowMapSize = static_cast<float>(projection.shadowMapSize);
    const auto rows = NativeOrthographicShadowTextureRows(projection);
    const auto dp4 = [&](const NativeShaderRow &row) {
        return NativeShaderDp4(world, {row.x, row.y, row.z}, row.w);
    };
    return {dp4(rows[0u]) * ShadowMapSize,
            dp4(rows[1u]) * ShadowMapSize};
}

bool NativeShadowTriangleMayCoverReceiverSample(
        const NativeShadowProjection &projection,
        const TraceTriangle &triangle, const Vec3 &receiverPosition) {
    const Vec2 receiverPixel = NativeShadowTexturePixel(
            projection, receiverPosition);
    const float sampleX = std::floor(receiverPixel.x) + 0.5f;
    const float sampleY = std::floor(receiverPixel.y) + 0.5f;
    const Vec2 p0 = NativeShadowTexturePixel(projection, triangle.a);
    const Vec2 p1 = NativeShadowTexturePixel(
            projection, triangle.a + triangle.edge1);
    const Vec2 p2 = NativeShadowTexturePixel(
            projection, triangle.a + triangle.edge2);

    // Diagnostic-only conservative cull. Any triangle hit by the point-sampled
    // shadow ray must contain the shadow texel center inside its projected
    // vertex AABB. Keep one extra texel on every side so this remains safe for
    // the optional linear-shadow diagnostic and raster edge conventions.
    constexpr float PixelPadding = 1.0f;
    const float minimumX = std::min({p0.x, p1.x, p2.x}) - PixelPadding;
    const float maximumX = std::max({p0.x, p1.x, p2.x}) + PixelPadding;
    const float minimumY = std::min({p0.y, p1.y, p2.y}) - PixelPadding;
    const float maximumY = std::max({p0.y, p1.y, p2.y}) + PixelPadding;
    if (sampleX < minimumX || sampleX > maximumX ||
        sampleY < minimumY || sampleY > maximumY) {
        return false;
    }

    const Vec3 l0 = NativeShadowLightSpace(projection, triangle.a);
    const Vec3 l1 = NativeShadowLightSpace(
            projection, triangle.a + triangle.edge1);
    const Vec3 l2 = NativeShadowLightSpace(
            projection, triangle.a + triangle.edge2);
    const float minimumZ = std::min({l0.z, l1.z, l2.z});
    const float maximumZ = std::max({l0.z, l1.z, l2.z});
    return maximumZ >= projection.nearZ && minimumZ <= projection.farZ;
}

float NativeShadowProjectedEdgeMarginPixels(
        const NativeShadowProjection &projection,
        const TraceTriangle &triangle, const Vec3 &receiverPosition) {
    const Vec2 p0 = NativeShadowTexturePixel(projection, triangle.a);
    const Vec2 p1 = NativeShadowTexturePixel(
            projection, triangle.a + triangle.edge1);
    const Vec2 p2 = NativeShadowTexturePixel(
            projection, triangle.a + triangle.edge2);
    const Vec2 receiverPixel = NativeShadowTexturePixel(
            projection, receiverPosition);
    const Vec2 sample{
            std::floor(receiverPixel.x) + 0.5f,
            std::floor(receiverPixel.y) + 0.5f};
    const auto lineDistance = [&sample](const Vec2 &a, const Vec2 &b) {
        const float ex = b.x - a.x;
        const float ey = b.y - a.y;
        const float length = std::sqrt(ex * ex + ey * ey);
        if (!(length > 1.0e-12f)) {
            return std::numeric_limits<float>::infinity();
        }
        return std::fabs(ex * (sample.y - a.y) -
                         ey * (sample.x - a.x)) / length;
    };
    return std::min({lineDistance(p0, p1), lineDistance(p1, p2),
                     lineDistance(p2, p0)});
}

float NativeSlopeMipLevelValue(unsigned level) {
    // CVisionViewportDx9::BitmapStdInitAll creates SlopeInMip as a 2048x1
    // D3DFMT_L16 texture with 12 mip levels. Mip zero is 0; mip n>0 is
    // filled with the raw 16-bit pattern 0xffff >> (12-n-1). L16 sampling
    // converts those patterns to unsigned-normalized values. A native device
    // capture confirms format 81 (L16), rather than R16F as previously
    // assumed.
    return NativeShadowSlopeMipValue(level);
}

float NativeHardwareMipLevel(float rho, float maximumLevel) {
    if (!(rho > 1.0f)) return 0.0f;
    int exponent = 0;
    const float mantissa = std::frexp(rho, &exponent) * 2.0f;
    const float squaredMantissa = mantissa * mantissa;
    // The NVIDIA texture unit used by the native D3D9 path approximates
    // log2 from the squared normalized footprint. A controlled L16 mip
    // probe gives these two exact parabolas, joined at sqrt(2).
    const float fractionalLod = squaredMantissa < 2.0f
            ? 0.5f * (squaredMantissa - 1.0f)
            : 0.25f * squaredMantissa;
    return std::clamp(
            static_cast<float>(exponent - 1) + fractionalLod,
            0.0f, maximumLevel);
}

float NativeSlopeMipSampleAtLod(float lod) {
    const unsigned lower = static_cast<unsigned>(std::floor(lod));
    const unsigned upper = std::min(lower + 1u, 11u);
    const float fraction = lod - static_cast<float>(lower);
    const float lowerValue = NativeSlopeMipLevelValue(lower);
    const float upperValue = NativeSlopeMipLevelValue(upper);
    return std::fma(fraction, upperValue - lowerValue, lowerValue);
}

float NativeSlopeMipSample(float rho) {
    return NativeSlopeMipSampleAtLod(
            NativeHardwareMipLevel(rho, 11.0f));
}

float NativeSlopeMipLevelFromSquaredFootprint(float squaredFootprint) {
    if (!(squaredFootprint > 1.0f)) return 0.0f;
    std::uint32_t bits = 0u;
    std::memcpy(&bits, &squaredFootprint, sizeof(bits));
    const int exponent = static_cast<int>((bits >> 23u) & 0xffu) - 128;
    bits = (bits & 0x007fffffu) | 0x3f800000u;
    float mantissa = 0.0f;
    std::memcpy(&mantissa, &bits, sizeof(mantissa));
    return std::clamp(
            (static_cast<float>(exponent) + mantissa) * 0.5f,
            0.0f, 11.0f);
}

float NativeSlopeMipSampleFromQuad(
        float depth00, float depth10, float depth01) {
    static constexpr float SlopeTextureWidth = 2048.0f;
    static constexpr float SlopeTextureHeight = 1.0f;
    constexpr float ShadowBiasConstSlopeY = 1.0499999523162842f;
    // llvmpipe first evaluates t0.x for every helper lane, multiplies each
    // coordinate by c0.y, and only then subtracts adjacent lanes. Its sampler
    // computes the squared footprint directly and derives the approximate LOD
    // from those bits; taking a rounded sqrt and squaring it again moves rare
    // perspective-shadow boundaries by one or two R32F ULPs.
    const float coordinate00 = depth00 * ShadowBiasConstSlopeY;
    const float coordinate10 = depth10 * ShadowBiasConstSlopeY;
    const float coordinate01 = depth01 * ShadowBiasConstSlopeY;
    const float derivativeX = coordinate10 - coordinate00;
    const float derivativeY = coordinate01 - coordinate00;
    const auto squaredFootprint = [](float derivative) {
        const float x = derivative * SlopeTextureWidth;
        const float y = derivative * SlopeTextureHeight;
        return x * x + y * y;
    };
    const float lod = NativeSlopeMipLevelFromSquaredFootprint(
            std::max(squaredFootprint(derivativeX),
                     squaredFootprint(derivativeY)));
    return NativeSlopeMipSampleAtLod(lod);
}

float NativeOrthographicShadowSlopeBias(
        const std::array<float, 3u> &depthPlane, int texelX, int texelY) {
    const int quadX = texelX & ~1;
    const int quadY = texelY & ~1;
    const auto depthAt = [&](int x, int y) {
        return NativeLlvmPipeEvaluatePlane(
                depthPlane, static_cast<float>(x), static_cast<float>(y));
    };
    return NativeSlopeMipSampleFromQuad(
            depthAt(quadX, quadY), depthAt(quadX + 1, quadY),
            depthAt(quadX, quadY + 1));
}

std::uint32_t NativeSpotSampleGridSide(std::uint32_t requestedCount) {
    // Compute2dPoints_Spot keeps sqrt(count) in x87 precision, adds 0.5,
    // converts with the default round-to-nearest mode, then forces the
    // result odd. In particular, the shipped request of 25 becomes 7x7.
    const auto roundedRoot = static_cast<std::uint32_t>(std::nearbyint(
            std::sqrt(static_cast<float>(requestedCount)) + 0.5));
    return 2u * (roundedRoot / 2u) + 1u;
}

Vec3 NativeSpotSamplePosition(
        const sandbox::PhysicsSandboxRenderLight &light,
        std::uint32_t side, std::uint32_t x, std::uint32_t y) {
    if (side <= 1u) return ToVec3(light.position);

    const std::int32_t center = static_cast<std::int32_t>(side - 1u) / 2;
    // RenderLightSpotMulti spills 2 / (side - 1), then the image-radius
    // product. GmVec3::SetMult returns the rotated vector before adding the
    // transform translation, so both stages round to binary32.
    const float normalizedStep = static_cast<float>(
            2.0L / static_cast<long double>(side - 1u));
    const float step = static_cast<float>(
            static_cast<long double>(normalizedStep) * light.imageRadius);
    const float sampleX = static_cast<float>(
            static_cast<long double>(
                    static_cast<std::int32_t>(x) - center) *
            step);
    const float sampleY = static_cast<float>(
            static_cast<long double>(
                    static_cast<std::int32_t>(y) - center) *
            step);
    const Vec3 sample{sampleX, sampleY, 0.0f};
    const Vec3 basisX = ToVec3(light.worldTransform.basisX);
    const Vec3 basisY = ToVec3(light.worldTransform.basisY);
    const Vec3 basisZ = ToVec3(light.worldTransform.basisZ);
    const Vec3 position = ToVec3(light.worldTransform.translation);
    return {
            NativeFloatTransformComponent(
                    sample, {basisX.x, basisY.x, basisZ.x}, position.x),
            NativeFloatTransformComponent(
                    sample, {basisX.y, basisY.y, basisZ.y}, position.y),
            NativeFloatTransformComponent(
                    sample, {basisX.z, basisY.z, basisZ.z}, position.z)};
}

float NativeShadowCasterSlopeBias(
        const NativeShadowProjection &projection,
        const TraceTriangle &triangle) {
    static constexpr float SlopeTextureWidth = 2048.0f;
    static constexpr float SlopeTextureHeight = 1.0f;
    const float ShadowMapWidth = static_cast<float>(projection.shadowMapSize);
    const float ShadowMapHeight = static_cast<float>(projection.shadowMapSize);
    const float ShadowViewportWidth = ShadowMapWidth - 2.0f;
    const float ShadowViewportHeight = ShadowMapHeight - 2.0f;

    const Vec3 p0 = NativeShadowLightSpace(projection, triangle.a);
    const Vec3 p1 = NativeShadowLightSpace(
            projection, triangle.a + triangle.edge1);
    const Vec3 p2 = NativeShadowLightSpace(
            projection, triangle.a + triangle.edge2);
    const float dx1 = p1.x - p0.x;
    const float dy1 = p1.y - p0.y;
    const float dz1 = p1.z - p0.z;
    const float dx2 = p2.x - p0.x;
    const float dy2 = p2.y - p0.y;
    const float dz2 = p2.z - p0.z;
    const float determinant = dx1 * dy2 - dy1 * dx2;
    if (std::fabs(determinant) < 1.0e-12f) return 0.0f;
    const float dzdx = (dz1 * dy2 - dy1 * dz2) / determinant;
    const float dzdy = (dx1 * dz2 - dz1 * dx2) / determinant;

    // StdGpuV shadow mode writes TcDepth as normalized orthographic camera Z.
    // The forced shadow viewport is inset to 2046x2046, so these are the
    // screen-pixel derivatives of that normalized depth.
    const float depthDx = dzdx *
            (2.0f * projection.halfX / ShadowViewportWidth) *
            projection.inverseDepthRange;
    const float depthDy = dzdy *
            (2.0f * projection.halfY / ShadowViewportHeight) *
            projection.inverseDepthRange;

    // StdGpuP shadow mode samples:
    //   tex2D(MapSlopeInMip, TcDepth.x * GbxShadowBiasConstSlope.y)
    // GPU load id 125 is ShadowBiasConstSlope. During shadow casting the
    // viewport points at the active CPlugVolumeShadow, whose CHmsShadowGroup
    // supplies (depthBias, slopeBias * 1.5, 0, 1). PackLightMap sets the
    // group to (0.3, 0.7), hence the exact coordinate multiplier below.
    constexpr float ShadowBiasConstSlopeY = 1.0499999523162842f;
    const float coordinateDx = depthDx * ShadowBiasConstSlopeY;
    const float coordinateDy = depthDy * ShadowBiasConstSlopeY;
    const float rhoX = std::hypot(
            coordinateDx * SlopeTextureWidth,
            coordinateDx * SlopeTextureHeight);
    const float rhoY = std::hypot(
            coordinateDy * SlopeTextureWidth,
            coordinateDy * SlopeTextureHeight);
    const float rho = std::max(rhoX, rhoY);
    // Bitmap-default filter mode 2 resolves to linear min/mag and linear
    // mip interpolation for StdShader 16's SlopeInMip sampler.
    return NativeSlopeMipSample(rho);
}

float NativeShadowSampleDepth(
        const TriangleBvh &bvh, const NativeShadowProjection &projection,
        int texelX, int texelY, bool includeRootVpackerCell,
        bool includeCasterSlopeBias, bool vpackerOnly,
        std::uint32_t ignoredInstance, float rasterPixelCenter,
        const sandbox::PhysicsSandboxRenderScene *mipScene,
        const std::vector<std::uint32_t> *activeMipLevels,
        std::uint32_t *hitTriangle,
        const PreparedOrthographicProjection *prepared) {
    const float ShadowMapSize = static_cast<float>(projection.shadowMapSize);
    static const bool diagnosticFullRasterProjection = std::getenv(
            "FOREVERVIEWER_LIGHTMAP_TRACE_FULL_RASTER_PROJECTION") != nullptr;
    const float textureScale = diagnosticFullRasterProjection
            ? -0.5f
            : -(ShadowMapSize - 2.0f) * 0.5f / ShadowMapSize;
    const float textureTranslate = diagnosticFullRasterProjection
            ? 0.5f
            : 0.5f / ShadowMapSize + 0.5f;
    const float depthRange = projection.farZ - projection.nearZ;
    texelX = std::clamp(texelX, 0, static_cast<int>(projection.shadowMapSize) - 1);
    texelY = std::clamp(texelY, 0, static_cast<int>(projection.shadowMapSize) - 1);
    if (!diagnosticFullRasterProjection &&
        (texelX == 0 || texelX == static_cast<int>(projection.shadowMapSize) - 1 ||
         texelY == 0 || texelY == static_cast<int>(projection.shadowMapSize) - 1)) {
        if (hitTriangle != nullptr) *hitTriangle = InvalidIndex;
        return 1.0f;
    }
    const float sampleU =
            (static_cast<float>(texelX) + rasterPixelCenter) / ShadowMapSize;
    const float sampleV =
            (static_cast<float>(texelY) + rasterPixelCenter) / ShadowMapSize;
    const float sampleNdcX =
            (sampleU - textureTranslate) / textureScale;
    const float sampleNdcY =
            (sampleV - textureTranslate) / textureScale;
    const float sampleLightX = sampleNdcX * projection.halfX;
    const float sampleLightY = sampleNdcY * projection.halfY;
    const Vec3 rayOrigin = projection.center +
            projection.side * sampleLightX +
            projection.up * sampleLightY +
            projection.dov * projection.nearZ;

    float hitDistance = depthRange;
    std::uint32_t nearestTriangle = InvalidIndex;
    float depth = 1.0f;
    AlphaRasterFootprint alphaFootprint = prepared != nullptr
            ? prepared->footprint
            : NativeOrthographicShadowFootprint(projection, texelX, texelY);
    alphaFootprint.orthographicTexelX = texelX;
    alphaFootprint.orthographicTexelY = texelY;
    if (bvh.NearestIntersection(
                rayOrigin, projection.dov, 0.0f, depthRange,
                &hitDistance, &nearestTriangle,
                includeRootVpackerCell, vpackerOnly, &alphaFootprint,
                ignoredInstance, mipScene, activeMipLevels, true,
                prepared)) {
        std::array<float, 3u> colorDepthPlane{};
        const float interpolatedDepth = NativeOrthographicShadowColorDepth(
                projection, bvh.Triangles()[nearestTriangle],
                texelX, texelY, &colorDepthPlane);
        const float casterDepth = std::clamp(
                std::isfinite(interpolatedDepth)
                        ? interpolatedDepth
                        : hitDistance * projection.inverseDepthRange,
                0.0f, 1.0f);
        const float slopeBias = includeCasterSlopeBias
                ? std::isfinite(interpolatedDepth)
                        ? NativeOrthographicShadowSlopeBias(
                                  colorDepthPlane, texelX, texelY)
                        : NativeShadowCasterSlopeBias(
                                  projection,
                                  bvh.Triangles()[nearestTriangle])
                : 0.0f;
        // Native's forced shadow pixel shader writes
        //   TcDepth + tex2D(MapSlopeInMip, ...).r
        // into the shadow render texture's color channel.  The D24
        // surface is only the raster depth-test surface and therefore
        // must not quantize the value later sampled as MapShadow.x.
        const float colorDepth = std::min(1.0f, casterDepth + slopeBias);
        // A native device capture confirms that PackLightMap's forced shadow
        // color target resolves to D3DFMT_R32F. Preserve the pixel shader's
        // float result; the independent D24 surface only selects the winner.
        depth = colorDepth;
    }
    if (hitTriangle != nullptr) *hitTriangle = nearestTriangle;
    return depth;
}

void NativeShadowSampleDepthTile(
        const TriangleBvh &bvh, const NativeShadowProjection &projection,
        int tileX, int tileY, bool includeCasterSlopeBias,
        float rasterPixelCenter,
        const PreparedOrthographicProjection &prepared,
        std::array<float, PreparedOrthographicProjection::
                                  TileSampleCount> *depths,
        std::array<std::uint32_t, PreparedOrthographicProjection::
                                          TileSampleCount> *hitTriangles) {
    static_assert(PreparedOrthographicProjection::TileSampleCount <= 64u);
    constexpr int TileSize = static_cast<int>(
            PreparedOrthographicProjection::TileSize);
    constexpr std::size_t TileSampleCount =
            PreparedOrthographicProjection::TileSampleCount;
    const float ShadowMapSize = static_cast<float>(projection.shadowMapSize);
    const float TextureScale =
            -(ShadowMapSize - 2.0f) * 0.5f / ShadowMapSize;
    const float TextureTranslate =
            0.5f / ShadowMapSize + 0.5f;
    const float depthRange = projection.farZ - projection.nearZ;
    std::array<Vec3, TileSampleCount> origins{};
    std::array<bool, TileSampleCount> active{};
    depths->fill(1.0f);
    hitTriangles->fill(InvalidIndex);
    for (std::size_t sample = 0u; sample < active.size(); ++sample) {
        const int texelX = tileX * TileSize +
                static_cast<int>(sample % TileSize);
        const int texelY = tileY * TileSize +
                static_cast<int>(sample / TileSize);
        if (texelX == 0 || texelX == static_cast<int>(projection.shadowMapSize) - 1 ||
            texelY == 0 || texelY == static_cast<int>(projection.shadowMapSize) - 1) {
            continue;
        }
        const float sampleU =
                (static_cast<float>(texelX) + rasterPixelCenter) /
                ShadowMapSize;
        const float sampleV =
                (static_cast<float>(texelY) + rasterPixelCenter) /
                ShadowMapSize;
        const float sampleNdcX =
                (sampleU - TextureTranslate) / TextureScale;
        const float sampleNdcY =
                (sampleV - TextureTranslate) / TextureScale;
        const float sampleLightX = sampleNdcX * projection.halfX;
        const float sampleLightY = sampleNdcY * projection.halfY;
        origins[sample] = projection.center +
                projection.side * sampleLightX +
                projection.up * sampleLightY +
                projection.dov * projection.nearZ;
        active[sample] = true;
    }

    std::array<float, TileSampleCount> hitDistances{};
    bvh.NearestOrthographicTile(
            origins, projection.dov, 0.0f, depthRange,
            active, static_cast<std::uint32_t>(tileX),
            static_cast<std::uint32_t>(tileY), prepared,
            &hitDistances, hitTriangles);
    std::array<std::array<float, 3u>, TileSampleCount> colorDepthPlanes{};
    std::array<bool, TileSampleCount> colorDepthPlaneValid{};
    for (std::size_t sample = 0u; sample < active.size(); ++sample) {
        const std::uint32_t nearestTriangle = (*hitTriangles)[sample];
        if (!active[sample] || nearestTriangle == InvalidIndex) continue;
        const int texelX = tileX * TileSize +
                static_cast<int>(sample % TileSize);
        const int texelY = tileY * TileSize +
                static_cast<int>(sample / TileSize);
        std::array<float, 3u> &colorDepthPlane = colorDepthPlanes[sample];
        float interpolatedDepth = std::numeric_limits<float>::infinity();
        for (std::size_t previous = 0u; previous < sample; ++previous) {
            if ((*hitTriangles)[previous] == nearestTriangle &&
                colorDepthPlaneValid[previous]) {
                colorDepthPlane = colorDepthPlanes[previous];
                interpolatedDepth = NativeLlvmPipeEvaluatePlane(
                        colorDepthPlane, static_cast<float>(texelX),
                        static_cast<float>(texelY));
                break;
            }
        }
        if (!std::isfinite(interpolatedDepth)) {
            interpolatedDepth = NativeOrthographicShadowColorDepth(
                    projection, bvh.Triangles()[nearestTriangle],
                    texelX, texelY, &colorDepthPlane);
        }
        colorDepthPlaneValid[sample] = std::isfinite(interpolatedDepth);
        const float casterDepth = std::clamp(
                std::isfinite(interpolatedDepth)
                        ? interpolatedDepth
                        : hitDistances[sample] *
                                projection.inverseDepthRange,
                0.0f, 1.0f);
        const float slopeBias = includeCasterSlopeBias
                ? std::isfinite(interpolatedDepth)
                        ? NativeOrthographicShadowSlopeBias(
                                  colorDepthPlane, texelX, texelY)
                        : NativeShadowCasterSlopeBias(
                                  projection,
                                  bvh.Triangles()[nearestTriangle])
                : 0.0f;
        (*depths)[sample] = std::min(1.0f, casterDepth + slopeBias);
    }
}

void NativeShadowPopulateCachedTile(
        const TriangleBvh &bvh, const NativeShadowProjection &projection,
        int tileX, int tileY, bool includeCasterSlopeBias,
        float rasterPixelCenter,
        const PreparedOrthographicProjection &prepared) {
    constexpr std::uint8_t Computing = 1u;
    constexpr std::uint8_t Computed = 2u;
    std::atomic<std::uint8_t> &state = prepared.shadowTileStates[
            static_cast<std::size_t>(tileY) *
                    prepared.tileCount + tileX];
    std::uint8_t status = state.load(std::memory_order_acquire);
    if (status == 0u && state.compare_exchange_strong(
                                status, Computing,
                                std::memory_order_acq_rel,
                                std::memory_order_acquire)) {
        std::array<float, PreparedOrthographicProjection::TileSampleCount>
                tileDepths{};
        std::array<std::uint32_t,
                   PreparedOrthographicProjection::TileSampleCount>
                tileHits{};
        NativeShadowSampleDepthTile(
                bvh, projection, tileX, tileY, includeCasterSlopeBias,
                rasterPixelCenter, prepared, &tileDepths, &tileHits);
        for (std::size_t sample = 0u; sample < tileDepths.size(); ++sample) {
            std::uint32_t depthBits = 0u;
            std::memcpy(&depthBits, &tileDepths[sample], sizeof(depthBits));
            const std::uint32_t encodedHit =
                    tileHits[sample] == InvalidIndex
                    ? 0u : tileHits[sample] + 1u;
            const std::size_t x = static_cast<std::size_t>(tileX) *
                            PreparedOrthographicProjection::TileSize +
                    (sample % PreparedOrthographicProjection::TileSize);
            const std::size_t y = static_cast<std::size_t>(tileY) *
                            PreparedOrthographicProjection::TileSize +
                    (sample / PreparedOrthographicProjection::TileSize);
            prepared.shadowTexelCache[y * projection.shadowMapSize + x] =
                    (static_cast<std::uint64_t>(encodedHit) << 32u) |
                    depthBits;
        }
        state.store(Computed, std::memory_order_release);
        return;
    }
    while (status != Computed) {
        std::this_thread::yield();
        status = state.load(std::memory_order_acquire);
    }
}

void NativeProjectPreparedShadowQueries4(
        const std::array<const Vec3 *, 4u> &positions,
        const std::array<NativeShaderRow, 3u> &rows,
        std::array<NativePreparedShadowQuery, 4u> *queries,
        std::uint32_t shadowMapSize) {
#if FOREVERVIEWER_STANDALONE_LIGHTMAP_SSE2
    const __m128 x = _mm_set_ps(
            positions[3u]->x, positions[2u]->x,
            positions[1u]->x, positions[0u]->x);
    const __m128 y = _mm_set_ps(
            positions[3u]->y, positions[2u]->y,
            positions[1u]->y, positions[0u]->y);
    const __m128 z = _mm_set_ps(
            positions[3u]->z, positions[2u]->z,
            positions[1u]->z, positions[0u]->z);
    const auto dp4 = [&](const NativeShaderRow &row) {
        const __m128 zAndW = _mm_add_ps(
                _mm_mul_ps(z, _mm_set1_ps(row.z)),
                _mm_set1_ps(row.w));
        const __m128 zWy = _mm_add_ps(
                zAndW, _mm_mul_ps(y, _mm_set1_ps(row.y)));
        return _mm_add_ps(zWy, _mm_mul_ps(x, _mm_set1_ps(row.x)));
    };
    const auto floorToInt = [](__m128 value) {
        const __m128i truncated = _mm_cvttps_epi32(value);
        const __m128 truncatedFloat = _mm_cvtepi32_ps(truncated);
        const __m128 below = _mm_cmplt_ps(value, truncatedFloat);
        return _mm_sub_epi32(
                truncated, _mm_and_si128(
                                   _mm_castps_si128(below),
                                   _mm_set1_epi32(1)));
    };
    const __m128 scale = _mm_set1_ps(static_cast<float>(shadowMapSize));
    alignas(16) std::array<std::int32_t, 4u> texelX{};
    alignas(16) std::array<std::int32_t, 4u> texelY{};
    alignas(16) std::array<float, 4u> receiverDepth{};
    _mm_store_si128(
            reinterpret_cast<__m128i *>(texelX.data()),
            floorToInt(_mm_mul_ps(dp4(rows[0u]), scale)));
    _mm_store_si128(
            reinterpret_cast<__m128i *>(texelY.data()),
            floorToInt(_mm_mul_ps(dp4(rows[1u]), scale)));
    _mm_store_ps(receiverDepth.data(), dp4(rows[2u]));
    for (std::size_t index = 0u; index < queries->size(); ++index) {
        (*queries)[index] = {
                std::clamp(texelX[index], 0, static_cast<int>(shadowMapSize) - 1),
                std::clamp(texelY[index], 0, static_cast<int>(shadowMapSize) - 1),
                receiverDepth[index]};
    }
#else
    for (std::size_t index = 0u; index < queries->size(); ++index) {
        const Vec3 &position = *positions[index];
        const auto dp4 = [&](const NativeShaderRow &row) {
            return NativeShaderDp4(
                    position, {row.x, row.y, row.z}, row.w);
        };
        (*queries)[index] = {
                std::clamp(static_cast<int>(std::floor(
                                   dp4(rows[0u]) * shadowMapSize)),
                           0, static_cast<int>(shadowMapSize) - 1),
                std::clamp(static_cast<int>(std::floor(
                                   dp4(rows[1u]) * shadowMapSize)),
                           0, static_cast<int>(shadowMapSize) - 1),
                dp4(rows[2u])};
    }
#endif
}

bool NativeShadowVisible(
        const TriangleBvh &bvh, const NativeShadowProjection &projection,
        const Vec3 &receiverPosition, std::uint32_t *hitTriangle,
        bool includeRootVpackerCell,
        int diagnosticTexelOffsetX,
        int diagnosticTexelOffsetY,
        bool diagnosticIncludeCasterSlopeBias,
        bool vpackerOnly,
        std::uint32_t ignoredInstance,
        float diagnosticRasterPixelCenter,
        const sandbox::PhysicsSandboxRenderScene *mipScene,
        const std::vector<std::uint32_t> *activeMipLevels,
        const PreparedOrthographicProjection *prepared) {
    static const bool noShadow =
            std::getenv("FOREVERVIEWER_LIGHTMAP_NO_SHADOW") != nullptr;
    static const bool fullRasterProjection = std::getenv(
            "FOREVERVIEWER_LIGHTMAP_TRACE_FULL_RASTER_PROJECTION") != nullptr;
    if (noShadow) {
        if (hitTriangle != nullptr) *hitTriangle = InvalidIndex;
        return true;
    }
    const float ShadowMapSize = static_cast<float>(projection.shadowMapSize);
    // Shadow_ComputeDepthRangeAndBias builds WorldPw01Shadow with the same
    // one-pixel-border mapping used by the shadow render target: scale the
    // projected XY range to width/height-2 and translate by half a texel.
    // Native folds that bias into the world-to-shadow rows before the pixel
    // shader's dp4. Re-evaluating the equivalent light-space divisions moves
    // receivers that lie exactly on a texel boundary to the adjacent sample.
    std::array<NativeShaderRow, 3u> fallbackTextureRows{};
    const std::array<NativeShaderRow, 3u> *textureRowsPointer =
            prepared != nullptr ? &prepared->textureRows : nullptr;
    if (textureRowsPointer == nullptr) {
        fallbackTextureRows = NativeOrthographicShadowTextureRows(projection);
        textureRowsPointer = &fallbackTextureRows;
    }
    const auto &textureRows = *textureRowsPointer;
    const auto dp4 = [&](const NativeShaderRow &row) {
        return NativeShaderDp4(
                receiverPosition, {row.x, row.y, row.z}, row.w);
    };
    const float u = dp4(textureRows[0u]);
    const float v = dp4(textureRows[1u]);

    // CHmsPackLightMap::InitBitmapsAndRaster explicitly sets the forced
    // shadow render texture's default filter to 0 (point). The slope-in-mip
    // texture is the distinct resource configured with filter 2.
    std::uint32_t diagnosticHit = InvalidIndex;
    const int texelX = static_cast<int>(std::floor(u * ShadowMapSize)) +
            diagnosticTexelOffsetX;
    const int texelY = static_cast<int>(std::floor(v * ShadowMapSize)) +
            diagnosticTexelOffsetY;
    const auto sampleDepth = [&]() {
        return NativeShadowSampleDepth(
                bvh, projection, texelX, texelY,
                includeRootVpackerCell, diagnosticIncludeCasterSlopeBias,
                vpackerOnly, ignoredInstance, diagnosticRasterPixelCenter,
                mipScene, activeMipLevels, &diagnosticHit, prepared);
    };
    float shadowDepth = 1.0f;
    const bool cacheable = prepared != nullptr &&
            prepared->shadowTexelCache != nullptr &&
            prepared->shadowTileStates != nullptr &&
            !fullRasterProjection &&
            ignoredInstance == InvalidIndex &&
            diagnosticTexelOffsetX == 0 && diagnosticTexelOffsetY == 0 &&
            diagnosticRasterPixelCenter == 0.5f;
    if (cacheable) {
        const int cacheX = std::clamp(texelX, 0, static_cast<int>(projection.shadowMapSize) - 1);
        const int cacheY = std::clamp(texelY, 0, static_cast<int>(projection.shadowMapSize) - 1);
        const int tileX = cacheX /
                static_cast<int>(PreparedOrthographicProjection::TileSize);
        const int tileY = cacheY /
                static_cast<int>(PreparedOrthographicProjection::TileSize);
        std::atomic<std::uint8_t> &state = prepared->shadowTileStates[
                static_cast<std::size_t>(tileY) *
                        prepared->tileCount + tileX];
        if (state.load(std::memory_order_acquire) != 2u) {
            NativeShadowPopulateCachedTile(
                    bvh, projection, tileX, tileY,
                    diagnosticIncludeCasterSlopeBias,
                    diagnosticRasterPixelCenter, *prepared);
        }
        const std::uint64_t packed = prepared->shadowTexelCache[
                static_cast<std::size_t>(cacheY) * projection.shadowMapSize + cacheX];
        const std::uint32_t depthBits = static_cast<std::uint32_t>(packed);
        std::memcpy(&shadowDepth, &depthBits, sizeof(shadowDepth));
        const std::uint32_t encodedHit = static_cast<std::uint32_t>(
                packed >> 32u);
        diagnosticHit = encodedHit == 0u
                ? InvalidIndex : encodedHit - 1u;
    } else {
        shadowDepth = sampleDepth();
    }
    if (hitTriangle != nullptr) *hitTriangle = diagnosticHit;
    const float receiverDepth = dp4(textureRows[2u]);
    // Lights.Phlsl.Inc.txt: return _TcShadow.z < tex2Dproj(MapShadow,...).x.
    return receiverDepth < shadowDepth;
}

NativeAlignedBox NativeSpotLightBounds(
        const Vec3 &position, const Vec3 &direction,
        float outerCosine, float radius) {
    const auto bounds = NativeWorldSpotRegistrationBounds(
            {{position.x, position.y, position.z}},
            {{direction.x, direction.y, direction.z}}, outerCosine, radius);
    return {{bounds[0], bounds[1], bounds[2]}, {bounds[3], bounds[4], bounds[5]}};
}

bool NativeSpotConeIntersectsSphere(
        const Vec3 &position, const Vec3 &direction,
        float outerCosine, float radius,
        const Vec3 &center, float sphereRadius) {
    const float cosine = std::clamp(outerCosine, -1.0f, 1.0f);
    const float sine = std::sqrt(std::max(0.0f, 1.0f - cosine * cosine));
    const Vec3 delta = center - position;
    const float distanceSquared = LengthSquared(delta);
    if (!(sine > 0.0f)) {
        return cosine > 0.0f && Dot(delta, direction) >= 0.0f &&
                distanceSquared <=
                        (radius + sphereRadius) * (radius + sphereRadius);
    }

    // Exact positive-cosine branch of
    // GmSphereCapCone3_Cull_Sphere::IsInterSphere3. Every archived local
    // spot used by the light-map baker takes this branch, but retaining the
    // cap checks matters for objects behind the light and beyond its radius.
    if (cosine > 0.0f) {
        const Vec3 expanded =
                delta + direction * (sphereRadius / sine);
        const float expandedAxial = Dot(direction, expanded);
        if (!(expandedAxial > 0.0f) ||
            LengthSquared(expanded) * cosine * cosine >
                    expandedAxial * expandedAxial) {
            return false;
        }
        const float axial = Dot(delta, direction);
        const float behind = -axial;
        if (behind > 0.0f &&
            behind * behind >= sine * sine * distanceSquared) {
            return sphereRadius * sphereRadius >= distanceSquared;
        }
        const float cappedRadius = radius + sphereRadius;
        return distanceSquared <= cappedRadius * cappedRadius;
    }

    // The native negative-cosine path represents cones wider than a
    // hemisphere. It is not present in the shipped static-light archives;
    // use the same conservative capped-sphere test should custom content
    // supply one.
    return distanceSquared <=
            (radius + sphereRadius) * (radius + sphereRadius);
}

}  // namespace foreverviewer::lightmap_bake
