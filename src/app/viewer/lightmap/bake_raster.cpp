#include "app/viewer/lightmap/bake_internal.h"

namespace foreverviewer::lightmap_bake {

float NativeExtendedTransformComponent(
        const Vec3 &point, const Vec3 &row, float translation) {
    long double value =
            static_cast<long double>(point.y) * row.y;
    value += static_cast<long double>(point.x) * row.x;
    value += static_cast<long double>(point.z) * row.z;
    value += translation;
    return static_cast<float>(value);
}

float NativeFloatTransformComponent(
        const Vec3 &point, const Vec3 &row, float translation) {
    float value = point.x * row.x;
    value += point.y * row.y;
    value += point.z * row.z;
    return value + translation;
}

float NativeShadowSortDistanceSquared(
        const Vec3 &center, const AlphaRasterFootprint &footprint) {
    const Vec3 inversePosition = footprint.perspectivePosition * -1.0f;
    const auto component = [&](const Vec3 &row) {
        const float translation = NativeFloatTransformComponent(
                inversePosition, row, 0.0f);
        return NativeExtendedTransformComponent(center, row, translation);
    };
    const float x = component(footprint.side);
    const float y = component(footprint.up);
    const float z = component(footprint.perspectiveDov);
    long double distance = static_cast<long double>(y) * y;
    distance += static_cast<long double>(x) * x;
    distance += static_cast<long double>(z) * z;
    return static_cast<float>(distance);
}

bool NativeShadowSubmissionPrecedes(
        const TraceTriangle &candidate, const TraceTriangle &current,
        const AlphaRasterFootprint &footprint) {
    if (candidate.nativeShadowAlphaSortKey !=
        current.nativeShadowAlphaSortKey) {
        return !candidate.nativeShadowAlphaSortKey;
    }
    const float candidateDistance = NativeShadowSortDistanceSquared(
            candidate.nativeShadowGroupCenter, footprint);
    const float currentDistance = NativeShadowSortDistanceSquared(
            current.nativeShadowGroupCenter, footprint);
    if (candidateDistance != currentDistance) {
        return candidateDistance < currentDistance;
    }
    if (candidate.nativeShadowGroupOrdinal !=
        current.nativeShadowGroupOrdinal) {
        return candidate.nativeShadowGroupOrdinal <
                current.nativeShadowGroupOrdinal;
    }
    if (candidate.nativeShadowMemberOrdinal !=
        current.nativeShadowMemberOrdinal) {
        return candidate.nativeShadowMemberOrdinal <
                current.nativeShadowMemberOrdinal;
    }
    return candidate.sourceTriangleIndex < current.sourceTriangleIndex;
}

NativeShaderRow NativeFloatComposeShaderRow(
        const sandbox::PhysicsSandboxTransform &transform,
        const NativeShaderRow &row) {
    const Vec3 basisX = ToVec3(transform.basisX);
    const Vec3 basisY = ToVec3(transform.basisY);
    const Vec3 basisZ = ToVec3(transform.basisZ);
#if FOREVERVIEWER_STANDALONE_LIGHTMAP_SSE2
    const Vec3 translation = ToVec3(transform.translation);
    __m128 composed = _mm_mul_ps(
            _mm_set_ps(translation.x, basisZ.x, basisY.x, basisX.x),
            _mm_set1_ps(row.x));
    composed = _mm_add_ps(
            composed,
            _mm_mul_ps(
                    _mm_set_ps(
                            translation.y, basisZ.y, basisY.y, basisX.y),
                    _mm_set1_ps(row.y)));
    composed = _mm_add_ps(
            composed,
            _mm_mul_ps(
                    _mm_set_ps(
                            translation.z, basisZ.z, basisY.z, basisX.z),
                    _mm_set1_ps(row.z)));
    composed = _mm_add_ps(composed, _mm_set_ps(row.w, 0.0f, 0.0f, 0.0f));
    alignas(16) std::array<float, 4u> values{};
    _mm_store_ps(values.data(), composed);
    return {values[0u], values[1u], values[2u], values[3u]};
#else
    return {
            NativeFloatTransformComponent(basisX, {row.x, row.y, row.z},
                                          0.0f),
            NativeFloatTransformComponent(basisY, {row.x, row.y, row.z},
                                          0.0f),
            NativeFloatTransformComponent(basisZ, {row.x, row.y, row.z},
                                          0.0f),
            NativeFloatTransformComponent(
                    ToVec3(transform.translation),
                    {row.x, row.y, row.z}, row.w)};
#endif
}

std::array<NativeShaderRow, 4u> NativePerspectiveProjectionRows(
        const AlphaRasterFootprint &footprint,
        const NativeShaderRow &viewX, const NativeShaderRow &viewY,
        const NativeShaderRow &viewZ, bool extendedComposition) {
    const float width = footprint.perspectiveRightSlope -
            footprint.perspectiveLeftSlope;
    const float height = footprint.perspectiveTopSlope -
            footprint.perspectiveBottomSlope;
    const float depthRange = footprint.perspectiveFarZ -
            footprint.perspectiveNearZ;
    if (!(width > 0.0f) || !(height > 0.0f) || !(depthRange > 0.0f)) {
        return {};
    }

    const float scaleX = -2.0f / width;
    const float offsetX =
            (footprint.perspectiveRightSlope +
             footprint.perspectiveLeftSlope) / width;
    const float scaleY = 2.0f / height;
    const float offsetY =
            -(footprint.perspectiveTopSlope +
              footprint.perspectiveBottomSlope) / height;
    const float depthScale = footprint.perspectiveFarZ / depthRange;
    const float depthTranslation =
            -footprint.perspectiveNearZ * depthScale;
    const auto combine = [&](const NativeShaderRow &a, float aScale,
                             const NativeShaderRow &b, float bScale,
                             bool useExtendedComposition) {
        const auto component = [&](float av, float bv) {
            if (useExtendedComposition) {
                return static_cast<float>(
                        static_cast<long double>(av) * aScale +
                        static_cast<long double>(bv) * bScale);
            }
            const float aProduct = av * aScale;
            const float bProduct = bv * bScale;
            return aProduct + bProduct;
        };
        return NativeShaderRow{
                component(a.x, b.x), component(a.y, b.y),
                component(a.z, b.z), component(a.w, b.w)};
    };
    const NativeShaderRow identityW{0.0f, 0.0f, 0.0f, 1.0f};
    return {
            combine(viewX, scaleX, viewZ, offsetX, extendedComposition),
            combine(viewY, scaleY, viewZ, offsetY, extendedComposition),
            // Native's projection depth row rounds each multiply before the
            // add. This is observable when a near-clamped spot volume makes
            // two packed surfaces tie in D24.
            combine(viewZ, depthScale, identityW, depthTranslation, false),
            viewZ};
}

std::array<NativeShaderRow, 4u> NativePerspectiveShaderRows(
        const AlphaRasterFootprint &footprint) {
    const Vec3 inversePosition = footprint.perspectivePosition * -1.0f;
    const NativeShaderRow viewX{
            footprint.side.x, footprint.side.y, footprint.side.z,
            NativeFloatTransformComponent(
                    inversePosition, footprint.side, 0.0f)};
    const NativeShaderRow viewY{
            footprint.up.x, footprint.up.y, footprint.up.z,
            NativeFloatTransformComponent(
                    inversePosition, footprint.up, 0.0f)};
    const NativeShaderRow viewZ{
            footprint.perspectiveDov.x, footprint.perspectiveDov.y,
            footprint.perspectiveDov.z,
            NativeFloatTransformComponent(
                    inversePosition, footprint.perspectiveDov, 0.0f)};
    return NativePerspectiveProjectionRows(
            footprint, viewX, viewY, viewZ, false);
}

std::array<NativeShaderRow, 3u> NativePerspectiveViewRows(
        const AlphaRasterFootprint &footprint) {
    const Vec3 inversePosition = footprint.perspectivePosition * -1.0f;
    const auto row = [&](const Vec3 &axis) {
        return NativeShaderRow{
                axis.x, axis.y, axis.z,
                NativeFloatTransformComponent(
                        inversePosition, axis, 0.0f)};
    };
    return {{row(footprint.side), row(footprint.up),
             row(footprint.perspectiveDov)}};
}

std::array<NativeShaderRow, 3u> NativePerspectiveShadowTextureRows(
        const AlphaRasterFootprint &footprint) {
    const float ShadowMapSize = static_cast<float>(footprint.shadowMapSize);
    const float BiasScale =
            (ShadowMapSize - 2.0f) * 0.5f / ShadowMapSize;
    const float BiasTranslate = 0.5f + 0.5f / ShadowMapSize;
    const float width = footprint.perspectiveRightSlope -
            footprint.perspectiveLeftSlope;
    const float height = footprint.perspectiveTopSlope -
            footprint.perspectiveBottomSlope;
    if (!(width > 0.0f) || !(height > 0.0f)) return {};

    const float scaleX = -2.0f / width;
    const float offsetX =
            (footprint.perspectiveRightSlope +
             footprint.perspectiveLeftSlope) / width;
    const float scaleY = 2.0f / height;
    const float offsetY =
            -(footprint.perspectiveTopSlope +
              footprint.perspectiveBottomSlope) / height;
    const float textureScaleX = scaleX * BiasScale;
    const float textureDepthX = offsetX * BiasScale + BiasTranslate;
    const float textureScaleY = scaleY * -BiasScale;
    const float textureDepthY = offsetY * -BiasScale + BiasTranslate;
    const auto view = NativePerspectiveViewRows(footprint);
    const auto combine = [](const NativeShaderRow &axis, float axisScale,
                            const NativeShaderRow &depth,
                            float depthScale) {
        const auto component = [&](float axisValue, float depthValue) {
            const float axisProduct = axisValue * axisScale;
            const float depthProduct = depthValue * depthScale;
            return axisProduct + depthProduct;
        };
        return NativeShaderRow{
                component(axis.x, depth.x),
                component(axis.y, depth.y),
                component(axis.z, depth.z),
                component(axis.w, depth.w)};
    };
    return {{
            combine(view[0u], textureScaleX,
                    view[2u], textureDepthX),
            combine(view[1u], textureScaleY,
                    view[2u], textureDepthY),
            view[2u]}};
}

[[maybe_unused]] std::array<float, 2u> NativePerspectiveShadowTexturePixel(
        const Vec3 &world,
        const std::array<NativeShaderRow, 4u> &projectionRows,
        std::uint32_t shadowMapSize) {
    const float ShadowMapSize = static_cast<float>(shadowMapSize);
    const float BiasScale =
            (ShadowMapSize - 2.0f) * 0.5f / ShadowMapSize;
    const float BiasTranslate = 0.5f + 0.5f / ShadowMapSize;
    const auto textureRow = [&](const NativeShaderRow &projection,
                                float scale) {
        const auto component = [&](float projected, float depth) {
            return projected * scale + depth * BiasTranslate;
        };
        return NativeShaderRow{
                component(projection.x, projectionRows[3u].x),
                component(projection.y, projectionRows[3u].y),
                component(projection.z, projectionRows[3u].z),
                component(projection.w, projectionRows[3u].w)};
    };
    // WorldPw01Shadow folds the D3D texture bias into the projection before
    // the accumulation shader executes its dp4 instructions. Re-evaluating
    // the mathematically equivalent slopes moves exact texel-boundary
    // receivers to the adjacent point sample.
    const NativeShaderRow textureX = textureRow(
            projectionRows[0u], BiasScale);
    const NativeShaderRow textureY = textureRow(
            projectionRows[1u], -BiasScale);
    const auto dp4 = [&](const NativeShaderRow &row) {
        return NativeShaderDp4(world, {row.x, row.y, row.z}, row.w);
    };
    const float homogeneousW = dp4(projectionRows[3u]);
    if (homogeneousW == 0.0f) {
        return {{-1.0f, -1.0f}};
    }
    const float inverseW = 1.0f / homogeneousW;
    const std::array<float, 2u> result{{
            (dp4(textureX) * inverseW) * ShadowMapSize,
            (dp4(textureY) * inverseW) * ShadowMapSize}};
    return result;
}

std::array<float, 2u> NativePerspectiveShadowTexturePixel(
        const Vec3 &world, const AlphaRasterFootprint &footprint) {
    const float ShadowMapSize = static_cast<float>(footprint.shadowMapSize);
    const auto rows = NativePerspectiveShadowTextureRows(footprint);
    const auto dp4 = [&](const NativeShaderRow &row) {
        return NativeShaderDp4(world, {row.x, row.y, row.z}, row.w);
    };
    const float homogeneousW = dp4(rows[2u]);
    if (homogeneousW == 0.0f) return {{-1.0f, -1.0f}};
    const float inverseW = 1.0f / homogeneousW;
    return {{
            (dp4(rows[0u]) * inverseW) * ShadowMapSize,
            (dp4(rows[1u]) * inverseW) * ShadowMapSize}};
}

std::array<NativeShaderRow, 4u> NativePerspectiveLocalShaderRows(
        const AlphaRasterFootprint &footprint,
        const sandbox::PhysicsSandboxTransform &transform) {
    const Vec3 inversePosition = footprint.perspectivePosition * -1.0f;
    const auto localViewRow = [&](const Vec3 &row) {
        const NativeShaderRow view{
                row.x, row.y, row.z,
                NativeFloatTransformComponent(
                        inversePosition, row, 0.0f)};
        return NativeFloatComposeShaderRow(transform, view);
    };

    // Ordinary visuals keep local vertices. Native first multiplies their
    // object transform into the view matrix at float precision, then applies
    // the projection. Composing an already-rounded object-to-clip row moves
    // edge vertices by several D3D9 subpixels.
    const NativeShaderRow viewX = localViewRow(footprint.side);
    const NativeShaderRow viewY = localViewRow(footprint.up);
    const NativeShaderRow viewZ = localViewRow(footprint.perspectiveDov);
    return NativePerspectiveProjectionRows(
            footprint, viewX, viewY, viewZ, false);
}

std::array<float, 2u> NativeLlvmPipeWindowPosition(
        float clipX, float clipY, float clipW,
        std::uint32_t shadowMapSize) {
    const float ViewportCenter = static_cast<float>(shadowMapSize) * 0.5f;
    const float ViewportHalf = ViewportCenter - 1.0f;
    const float WinePositionFixup = 1.0f / (shadowMapSize - 2.0f);
    const float inverseW = 1.0f / clipW;
    const float fixedX = clipX + clipW * WinePositionFixup;
    const float fixedY = -clipY + clipW * WinePositionFixup;
    return {{
            std::fma(fixedX * inverseW,
                     ViewportHalf, ViewportCenter),
            std::fma(fixedY * inverseW,
                     ViewportHalf, ViewportCenter)}};
}

NativePerspectiveProjectedPoint NativeLlvmPipeProjectedPoint(
        float clipX, float clipY, float clipZ, float clipW,
        std::uint32_t shadowMapSize) {
    const float ViewportCenter = static_cast<float>(shadowMapSize) * 0.5f;
    const float ViewportHalf = ViewportCenter - 1.0f;
    const float inverseW = 1.0f / clipW;
    const std::array<float, 2u> interpolationPosition =
            NativeLlvmPipeWindowPosition(clipX, clipY, clipW, shadowMapSize);
    const float wineClipZ = 2.0f * clipZ - clipW;
    const float interpolationDepth =
            std::fma(wineClipZ * inverseW, 0.5f, 0.5f);
    return {
            ViewportCenter + ViewportHalf * (clipX * inverseW),
            ViewportCenter - ViewportHalf * (clipY * inverseW),
            interpolationDepth,
            inverseW,
            interpolationPosition[0u],
            interpolationPosition[1u],
            clipX,
            clipY,
            clipZ,
            clipW};
}

std::int64_t NativeLlvmPipeRasterCoordinate(
        float windowPosition, int targetTexel) {
    constexpr float SubpixelScale = 256.0f;
    const float pixelCoordinate = windowPosition - 0.5f;
    const float fixedCoordinate = pixelCoordinate * SubpixelScale;
    return static_cast<std::int64_t>(std::nearbyint(fixedCoordinate)) -
            static_cast<std::int64_t>(targetTexel) * 256;
}

bool NativePrepareTriangleRasterEdges(
        const std::array<NativeRasterPoint, 12u> &polygon,
        std::array<NativeRasterEdge, 3u> *edges) {
    const NativeRasterPoint &a = polygon[0u];
    const NativeRasterPoint &b = polygon[1u];
    const NativeRasterPoint &c = polygon[2u];
    const auto orient = [](const NativeRasterPoint &from,
                           const NativeRasterPoint &to,
                           const NativeRasterPoint &point) {
        return (to.x - from.x) * (point.y - from.y) -
                (to.y - from.y) * (point.x - from.x);
    };
    const std::int64_t area = orient(a, b, c);
    if (area == 0) return false;
    const bool positive = area > 0;
    const auto prepare = [&](std::size_t index,
                             const NativeRasterPoint &from,
                             const NativeRasterPoint &to) {
        const NativeRasterPoint &edgeFrom = positive ? from : to;
        const NativeRasterPoint &edgeTo = positive ? to : from;
        const std::int64_t dx = edgeTo.x - edgeFrom.x;
        const std::int64_t dy = edgeTo.y - edgeFrom.y;
        (*edges)[index] = {
                dy * edgeFrom.x - dx * edgeFrom.y,
                -dy, dx, dy < 0 || (dy == 0 && dx > 0)};
    };
    prepare(0u, b, c);
    prepare(1u, c, a);
    prepare(2u, a, b);
    return true;
}

bool NativeTriangleRasterTileSpan(
        const std::array<NativeRasterEdge, 3u> &edges,
        std::uint32_t tileY, std::uint32_t tileSize,
        std::uint32_t *minimumTileX, std::uint32_t *maximumTileX) {
    const std::int64_t y = static_cast<std::int64_t>(tileY) * tileSize * 256;
    const std::int64_t span = static_cast<std::int64_t>(tileSize - 1u) * 256;
    const auto floorDiv = [](std::int64_t numerator,
                             std::int64_t denominator) {
        return numerator >= 0
                ? numerator / denominator
                : -((-numerator + denominator - 1) / denominator);
    };
    const auto ceilDiv = [](std::int64_t numerator,
                            std::int64_t denominator) {
        return numerator >= 0
                ? (numerator + denominator - 1) / denominator
                : -((-numerator) / denominator);
    };
    std::int64_t minimum = *minimumTileX;
    std::int64_t maximum = *maximumTileX;
    for (const NativeRasterEdge &edge : edges) {
        std::int64_t constant = edge.origin + edge.coefficientY * y;
        if (edge.coefficientX > 0) constant += edge.coefficientX * span;
        if (edge.coefficientY > 0) constant += edge.coefficientY * span;
        const std::int64_t threshold = edge.includesZero ? 0 : 1;
        const std::int64_t coefficient =
                edge.coefficientX * static_cast<std::int64_t>(tileSize) * 256;
        if (coefficient > 0) {
            minimum = std::max(
                    minimum, ceilDiv(threshold - constant, coefficient));
        } else if (coefficient < 0) {
            maximum = std::min(
                    maximum, floorDiv(constant - threshold, -coefficient));
        } else if (constant < threshold) {
            return false;
        }
    }
    if (minimum > maximum) return false;
    *minimumTileX = static_cast<std::uint32_t>(minimum);
    *maximumTileX = static_cast<std::uint32_t>(maximum);
    return true;
}

bool NativeD3DTriangleRequiresClipping(
        const std::array<NativeClipPoint, 3u> &d3dVertices,
        std::uint32_t shadowMapSize) {
    const float PositionFixup = 1.0f / (shadowMapSize - 2.0f);
    for (const NativeClipPoint &point : d3dVertices) {
        const float x = point.x + point.w * PositionFixup;
        const float y = -point.y + point.w * PositionFixup;
        const float z = 2.0f * point.z - point.w;
        if (-x + point.w < 0.0f || x + point.w < 0.0f ||
            -y + point.w < 0.0f || y + point.w < 0.0f ||
            z + point.w < 0.0f || -z + point.w < 0.0f) {
            return true;
        }
    }
    return false;
}

std::size_t NativeD3DClipPolygon(
        const std::array<NativeClipPoint, 3u> &d3dVertices,
        std::array<NativeClipPoint, 12u> *polygon,
        std::uint32_t shadowMapSize) {
    // Wined3D converts D3D's integer pixel centers, top-down clip Y, and
    // [0,w] depth interval to OpenGL clip space before Mesa clips the
    // primitive. Attributes are clipped in the same linear operation.
    const float PositionFixup = 1.0f / (shadowMapSize - 2.0f);
    bool requiresClipping = false;
    for (std::size_t index = 0u; index < d3dVertices.size(); ++index) {
        const NativeClipPoint &point = d3dVertices[index];
        (*polygon)[index] = {
                point.x + point.w * PositionFixup,
                -point.y + point.w * PositionFixup,
                2.0f * point.z - point.w,
                point.w,
                point.value};
        const NativeClipPoint &transformed = (*polygon)[index];
        requiresClipping = requiresClipping ||
                -transformed.x + transformed.w < 0.0f ||
                transformed.x + transformed.w < 0.0f ||
                -transformed.y + transformed.w < 0.0f ||
                transformed.y + transformed.w < 0.0f ||
                transformed.z + transformed.w < 0.0f ||
                -transformed.z + transformed.w < 0.0f;
    }
    if (!requiresClipping) return d3dVertices.size();
    std::size_t vertexCount = d3dVertices.size();
    const auto distanceToPlane = [](const NativeClipPoint &point,
                                    unsigned plane) {
        switch (plane) {
            case 0u: return -point.x + point.w;
            case 1u: return point.x + point.w;
            case 2u: return -point.y + point.w;
            case 3u: return point.y + point.w;
            case 4u: return point.z + point.w;
            default: return -point.z + point.w;
        }
    };
    const auto interpolate = [](const NativeClipPoint &outside,
                                const NativeClipPoint &inside, float t) {
        const auto component = [t](float out, float in) {
            return out + t * (in - out);
        };
        return NativeClipPoint{
                component(outside.x, inside.x),
                component(outside.y, inside.y),
                component(outside.z, inside.z),
                component(outside.w, inside.w),
                outside.value + t * (inside.value - outside.value)};
    };
    std::array<NativeClipPoint, 12u> clipped{};
    for (unsigned plane = 0u; plane < 6u; ++plane) {
        if (vertexCount < 3u) return 0u;
        std::size_t clippedCount = 0u;
        NativeClipPoint previous = (*polygon)[0u];
        float previousDistance = distanceToPlane(previous, plane);
        for (std::size_t index = 1u; index <= vertexCount; ++index) {
            const NativeClipPoint current = (*polygon)[index % vertexCount];
            const float currentDistance = distanceToPlane(current, plane);
            if (previousDistance >= 0.0f) {
                clipped[clippedCount++] = previous;
            }
            const bool differentSign = previousDistance >= 0.0f
                    ? currentDistance < 0.0f
                    : currentDistance >= 0.0f;
            if (differentSign) {
                const float denominator =
                        currentDistance - previousDistance;
                if (currentDistance < 0.0f) {
                    if (-currentDistance < previousDistance) {
                        const float t = currentDistance / denominator;
                        clipped[clippedCount++] = interpolate(
                                current, previous, t);
                    } else {
                        const float t = -previousDistance / denominator;
                        clipped[clippedCount++] = interpolate(
                                previous, current, t);
                    }
                } else if (-previousDistance < currentDistance) {
                    const float t = -previousDistance / denominator;
                    clipped[clippedCount++] = interpolate(
                            previous, current, t);
                } else {
                    const float t = currentDistance / denominator;
                    clipped[clippedCount++] = interpolate(
                            current, previous, t);
                }
            }
            previous = current;
            previousDistance = currentDistance;
        }
        *polygon = clipped;
        vertexCount = clippedCount;
    }
    return vertexCount;
}

bool NativeFixedPolygonCoversSample(
        const std::array<NativeRasterPoint, 12u> &polygon,
        std::size_t vertexCount,
        NativeRasterPoint sample) {
    const auto orient = [](const NativeRasterPoint &a,
                           const NativeRasterPoint &b,
                           const NativeRasterPoint &point) {
        return (b.x - a.x) * (point.y - a.y) -
                (b.y - a.y) * (point.x - a.x);
    };
    if (vertexCount == 3u) {
        const NativeRasterPoint &a = polygon[0u];
        const NativeRasterPoint &b = polygon[1u];
        const NativeRasterPoint &c = polygon[2u];
        const std::int64_t area = orient(a, b, c);
        if (area == 0) return false;
        const bool positive = area > 0;
        const auto coveredByEdge = [&](const NativeRasterPoint &from,
                                       const NativeRasterPoint &to) {
            const NativeRasterPoint &edgeFrom = positive ? from : to;
            const NativeRasterPoint &edgeTo = positive ? to : from;
            const std::int64_t value = orient(edgeFrom, edgeTo, sample);
            if (value < 0) return false;
            if (value > 0) return true;
            const std::int64_t dx = edgeTo.x - edgeFrom.x;
            const std::int64_t dy = edgeTo.y - edgeFrom.y;
            return dy < 0 || (dy == 0 && dx > 0);
        };
        return coveredByEdge(b, c) && coveredByEdge(c, a) &&
                coveredByEdge(a, b);
    }
    for (std::size_t index = 1u; index + 1u < vertexCount; ++index) {
        const NativeRasterPoint &a = polygon[0u];
        const NativeRasterPoint &b = polygon[index];
        const NativeRasterPoint &c = polygon[index + 1u];
        const std::int64_t area = orient(a, b, c);
        if (area == 0) continue;
        const bool positive = area > 0;
        const auto coveredByEdge = [&](const NativeRasterPoint &from,
                                       const NativeRasterPoint &to) {
            const NativeRasterPoint &edgeFrom = positive ? from : to;
            const NativeRasterPoint &edgeTo = positive ? to : from;
            const std::int64_t value = orient(edgeFrom, edgeTo, sample);
            if (value < 0) return false;
            if (value > 0) return true;
            const std::int64_t dx = edgeTo.x - edgeFrom.x;
            const std::int64_t dy = edgeTo.y - edgeFrom.y;
            return dy < 0 || (dy == 0 && dx > 0);
        };
        if (coveredByEdge(b, c) && coveredByEdge(c, a) &&
            coveredByEdge(a, b)) {
            return true;
        }
    }
    return false;
}

bool NativeD3DClipRasterCovers(
        const std::array<NativeClipPoint, 3u> &d3dVertices,
        int texelX, int texelY, std::uint32_t shadowMapSize) {
    std::array<NativeClipPoint, 12u> polygon{};
    const std::size_t vertexCount =
            NativeD3DClipPolygon(d3dVertices, &polygon, shadowMapSize);
    if (vertexCount < 3u) return false;

    std::array<NativeRasterPoint, 12u> rasterPolygon{};
    for (std::size_t index = 0u; index < vertexCount; ++index) {
        const float inverseW = 1.0f / polygon[index].w;
        const float windowX = std::fma(
                polygon[index].x * inverseW, shadowMapSize * 0.5f - 1.0f,
                shadowMapSize * 0.5f);
        const float windowY = std::fma(
                polygon[index].y * inverseW, shadowMapSize * 0.5f - 1.0f,
                shadowMapSize * 0.5f);
        rasterPolygon[index] = {
                NativeLlvmPipeRasterCoordinate(windowX, texelX),
                NativeLlvmPipeRasterCoordinate(windowY, texelY)};
    }
    return NativeFixedPolygonCoversSample(rasterPolygon, vertexCount);
}

bool NativeShadowRasterDistanceAccepted(
        const AlphaRasterFootprint *footprint, float distance,
        float minimumDistance, float maximumDistance) {
    return (footprint != nullptr && footprint->perspective) ||
            (distance > minimumDistance && distance < maximumDistance);
}

bool GpuShadowBoundsMayIntersect(
        const Aabb &bounds, const std::array<NativeShaderRow, 4u> &rows,
        std::uint32_t shadowMapSize) {
    struct Range { float minimum, maximum; };
    const auto range = [&](const NativeShaderRow &row) {
        const Vec3 minimum{row.x < 0.0f ? bounds.maximum.x : bounds.minimum.x,
                row.y < 0.0f ? bounds.maximum.y : bounds.minimum.y,
                row.z < 0.0f ? bounds.maximum.z : bounds.minimum.z};
        const Vec3 maximum{row.x < 0.0f ? bounds.minimum.x : bounds.maximum.x,
                row.y < 0.0f ? bounds.minimum.y : bounds.maximum.y,
                row.z < 0.0f ? bounds.minimum.z : bounds.maximum.z};
        return Range{NativeShaderDp4(minimum, {row.x, row.y, row.z}, row.w),
                     NativeShaderDp4(maximum, {row.x, row.y, row.z}, row.w)};
    };
    if (!bounds.IsValid() || shadowMapSize < 4u) return true;
    const Range x = range(rows[0u]), y = range(rows[1u]);
    const Range z = range(rows[2u]), w = range(rows[3u]);
    const float fixup = 1.0f / (shadowMapSize - 2.0f);
    const Range clipX{x.minimum + w.minimum * fixup, x.maximum + w.maximum * fixup};
    const Range clipY{-y.maximum + w.minimum * fixup, -y.minimum + w.maximum * fixup};
    const Range clipZ{2.0f * z.minimum - w.maximum, 2.0f * z.maximum - w.minimum};
    const std::array<float, 6u> maximumDistance{{
            -clipX.minimum + w.maximum, clipX.maximum + w.maximum,
            -clipY.minimum + w.maximum, clipY.maximum + w.maximum,
            clipZ.maximum + w.maximum, -clipZ.minimum + w.maximum}};
    // Monotone float interval operations enclose every actual vertex shader
    // result, including Wine's clip fixup. Never reject non-finite bounds.
    return std::any_of(maximumDistance.begin(), maximumDistance.end(),
                   [](float value) { return !std::isfinite(value); }) ||
            std::none_of(maximumDistance.begin(), maximumDistance.end(),
                    [](float value) { return value < 0.0f; });
}

// Whether casters inside `bounds` may cover a texel of `rect` (inclusive
// x0, y0, x1, y1) in a shadow pass with these unfixed clip rows: the
// rectangle, two texels wider, as four clip-space half-planes. A box wholly
// outside one of them has no visible point (w > 0) inside the rectangle.
bool GpuShadowBoundsMayCoverRect(
        const Aabb &bounds, const std::array<NativeShaderRow, 4u> &rows,
        std::uint32_t shadowMapSize, const std::array<std::int32_t, 4u> &rect) {
    if (!bounds.IsValid() || shadowMapSize < 4u) return true;
    const double half = shadowMapSize * 0.5, scale = half - 1.0;
    const double fixup = 1.0 / (shadowMapSize - 2.0);
    constexpr double Margin = 2.0;
    const double left = (rect[0] - Margin - half) / scale, right = (rect[2] + 1.0 + Margin - half) / scale;
    const double bottom = (rect[1] - Margin - half) / scale, top = (rect[3] + 1.0 + Margin - half) / scale;
    using Row = std::array<double, 4u>;
    const auto row = [](const NativeShaderRow &r) { return Row{r.x, r.y, r.z, r.w}; };
    const auto combine = [](const Row &a, double sa, const Row &b, double sb) {
        return Row{a[0] * sa + b[0] * sb, a[1] * sa + b[1] * sb, a[2] * sa + b[2] * sb, a[3] * sa + b[3] * sb};
    };
    const Row w = row(rows[3u]);
    const Row clipX = combine(row(rows[0u]), 1.0, w, fixup);
    const Row clipY = combine(row(rows[1u]), -1.0, w, fixup);
    const std::array<Row, 4u> planes{{combine(clipX, 1.0, w, -left), combine(clipX, -1.0, w, right),
                                      combine(clipY, 1.0, w, -bottom), combine(clipY, -1.0, w, top)}};
    for (const Row &plane : planes) {
        const double maximum = plane[0] * (plane[0] < 0.0 ? bounds.minimum.x : bounds.maximum.x) +
                plane[1] * (plane[1] < 0.0 ? bounds.minimum.y : bounds.maximum.y) +
                plane[2] * (plane[2] < 0.0 ? bounds.minimum.z : bounds.maximum.z) + plane[3];
        if (std::isfinite(maximum) && maximum < 0.0) return false;
    }
    return true;
}

// Whether casters inside `bounds` may cover a queried tile: bit y * 64 + x
// of `tiles`, tiles of max(1, size / 64) texels. Every box corner in front
// of the light (w > 0) bounds the box's projection by its corners', two
// texels wider.
bool GpuShadowBoundsMayCoverTiles(
        const Aabb &bounds, const std::array<NativeShaderRow, 4u> &rows,
        std::uint32_t shadowMapSize, const std::array<std::uint32_t, 128u> &tiles) {
    if (!bounds.IsValid() || shadowMapSize < 4u) return true;
    const double half = shadowMapSize * 0.5, scale = half - 1.0;
    const double fixup = 1.0 / (shadowMapSize - 2.0);
    double minimumX = std::numeric_limits<double>::infinity(), maximumX = -minimumX;
    double minimumY = minimumX, maximumY = -minimumX;
    for (unsigned corner = 0u; corner < 8u; ++corner) {
        const double p[3] = {corner & 1u ? bounds.maximum.x : bounds.minimum.x,
                             corner & 2u ? bounds.maximum.y : bounds.minimum.y,
                             corner & 4u ? bounds.maximum.z : bounds.minimum.z};
        const auto dot = [&](const NativeShaderRow &r) { return r.x * p[0] + r.y * p[1] + r.z * p[2] + r.w; };
        const double w = dot(rows[3u]);
        if (!(w > 1.0e-6) || !std::isfinite(w)) return true;
        const double x = (dot(rows[0u]) + fixup * w) / w * scale + half;
        const double y = (-dot(rows[1u]) + fixup * w) / w * scale + half;
        if (!std::isfinite(x) || !std::isfinite(y)) return true;
        minimumX = std::min(minimumX, x);
        maximumX = std::max(maximumX, x);
        minimumY = std::min(minimumY, y);
        maximumY = std::max(maximumY, y);
    }
    constexpr double Margin = 2.0;
    const double last = shadowMapSize - 1.0;
    const double x0 = std::clamp(std::floor(minimumX - Margin), 0.0, last);
    const double x1 = std::clamp(std::floor(maximumX + Margin), 0.0, last);
    const double y0 = std::clamp(std::floor(minimumY - Margin), 0.0, last);
    const double y1 = std::clamp(std::floor(maximumY + Margin), 0.0, last);
    if (minimumX - Margin > last || maximumX + Margin < 0.0 || minimumY - Margin > last ||
        maximumY + Margin < 0.0) return false;
    const std::uint32_t tileSize = std::max(1u, shadowMapSize / 64u);
    const std::uint32_t tx0 = std::min(63u, std::uint32_t(x0) / tileSize);
    const std::uint32_t tx1 = std::min(63u, std::uint32_t(x1) / tileSize);
    const std::uint32_t ty0 = std::min(63u, std::uint32_t(y0) / tileSize);
    const std::uint32_t ty1 = std::min(63u, std::uint32_t(y1) / tileSize);
    const std::uint64_t columns = (tx1 >= 63u ? ~0ull : ((1ull << (tx1 + 1u)) - 1ull)) & ~((1ull << tx0) - 1ull);
    for (std::uint32_t ty = ty0; ty <= ty1; ++ty) {
        const std::uint64_t row = std::uint64_t(tiles[ty * 2u]) | (std::uint64_t(tiles[ty * 2u + 1u]) << 32u);
        if ((row & columns) != 0u) return true;
    }
    return false;
}

bool NativeLlvmPipePlaneCoefficients(
        const std::array<NativePerspectiveProjectedPoint, 3u> &vertices,
        const std::array<float, 3u> &values,
        std::array<float, 3u> *plane) {
    const NativePerspectiveProjectedPoint &a = vertices[0u];
    const NativePerspectiveProjectedPoint &b = vertices[1u];
    const NativePerspectiveProjectedPoint &c = vertices[2u];
    const float dx01 = a.interpolationX - b.interpolationX;
    const float dy01 = a.interpolationY - b.interpolationY;
    const float dx20 = c.interpolationX - a.interpolationX;
    const float dy20 = c.interpolationY - a.interpolationY;
    const float area = dx01 * dy20 - dy01 * dx20;
    if (area == 0.0f || !std::isfinite(area)) return false;
    const float inverseArea = 1.0f / area;
    const float dx01InverseArea = dx01 * inverseArea;
    const float dy01InverseArea = dy01 * inverseArea;
    const float dx20InverseArea = dx20 * inverseArea;
    const float dy20InverseArea = dy20 * inverseArea;
    const float delta01 = values[0u] - values[1u];
    const float delta20 = values[2u] - values[0u];
    const float dx = delta01 * dy20InverseArea -
            delta20 * dy01InverseArea;
    const float dy = delta20 * dx01InverseArea -
            delta01 * dx20InverseArea;
    const float originX = a.interpolationX - 0.5f;
    const float originY = a.interpolationY - 0.5f;
    const float originTerm = dx * originX + dy * originY;
    *plane = {values[0u] - originTerm, dx, dy};
    return true;
}

float NativeLlvmPipeEvaluatePlane(
        const std::array<float, 3u> &plane, float sampleX, float sampleY) {
    const float xValue = std::fma(plane[1u], sampleX, plane[0u]);
    return std::fma(plane[2u], sampleY, xValue);
}

float NativeLlvmPipePerspectiveScalarAtTexel(
        const std::array<NativePerspectiveProjectedPoint, 3u> &vertices,
        const std::array<float, 3u> &values,
        int texelX, int texelY) {
    std::array<float, 3u> inverseW{};
    std::array<float, 3u> valueOverW{};
    for (std::size_t vertex = 0u; vertex < vertices.size(); ++vertex) {
        inverseW[vertex] = vertices[vertex].inverseW;
        valueOverW[vertex] = values[vertex] * inverseW[vertex];
    }
    std::array<float, 3u> inverseWPlane{};
    std::array<float, 3u> valuePlane{};
    if (!NativeLlvmPipePlaneCoefficients(
                vertices, inverseW, &inverseWPlane) ||
        !NativeLlvmPipePlaneCoefficients(
                vertices, valueOverW, &valuePlane)) {
        return std::numeric_limits<float>::infinity();
    }
    const float sampleX = static_cast<float>(texelX);
    const float sampleY = static_cast<float>(texelY);
    const float interpolatedInverseW = NativeLlvmPipeEvaluatePlane(
            inverseWPlane, sampleX, sampleY);
    if (interpolatedInverseW == 0.0f ||
        !std::isfinite(interpolatedInverseW)) {
        return std::numeric_limits<float>::infinity();
    }
    const float perspectiveW = 1.0f / interpolatedInverseW;
    return NativeLlvmPipeEvaluatePlane(
                   valuePlane, sampleX, sampleY) *
            perspectiveW;
}

float NativeLlvmPipeClippedPerspectiveScalarAtSample(
        const std::array<NativeClipPoint, 3u> &d3dVertices,
        int coverageTexelX, int coverageTexelY,
        int sampleTexelX, int sampleTexelY,
        std::uint32_t shadowMapSize) {
    std::array<NativeClipPoint, 12u> polygon{};
    const std::size_t vertexCount =
            NativeD3DClipPolygon(d3dVertices, &polygon, shadowMapSize);
    for (std::size_t index = 1u; index + 1u < vertexCount; ++index) {
        // Wined3D selects GL's first-vertex convention to reproduce D3D9
        // flat shading. Mesa therefore emits each clipped fan with polygon[0]
        // first. Equivalent rotations produce observably different float
        // attribute planes at alpha-test boundaries.
        const std::array<NativeClipPoint, 3u> fan{{
                polygon[0u], polygon[index], polygon[index + 1u]}};
        std::array<NativeRasterPoint, 12u> raster{};
        std::array<NativePerspectiveProjectedPoint, 3u> projected{};
        std::array<float, 3u> values{};
        for (std::size_t vertex = 0u; vertex < fan.size(); ++vertex) {
            const float inverseW = 1.0f / fan[vertex].w;
            const float windowX = std::fma(
                    fan[vertex].x * inverseW, shadowMapSize * 0.5f - 1.0f,
                    shadowMapSize * 0.5f);
            const float windowY = std::fma(
                    fan[vertex].y * inverseW, shadowMapSize * 0.5f - 1.0f,
                    shadowMapSize * 0.5f);
            raster[vertex] = {
                    NativeLlvmPipeRasterCoordinate(
                            windowX, coverageTexelX),
                    NativeLlvmPipeRasterCoordinate(
                            windowY, coverageTexelY)};
            projected[vertex].inverseW = inverseW;
            projected[vertex].interpolationX = windowX;
            projected[vertex].interpolationY = windowY;
            values[vertex] = fan[vertex].value;
        }
        if (NativeFixedPolygonCoversSample(raster, fan.size())) {
            return NativeLlvmPipePerspectiveScalarAtTexel(
                    projected, values, sampleTexelX, sampleTexelY);
        }
    }
    return std::numeric_limits<float>::infinity();
}

[[maybe_unused]] float NativeLlvmPipeClippedPerspectiveScalarAtTexel(
        const std::array<NativeClipPoint, 3u> &d3dVertices,
        int texelX, int texelY) {
    return NativeLlvmPipeClippedPerspectiveScalarAtSample(
            d3dVertices, texelX, texelY, texelX, texelY);
}

float NativeLlvmPipeClippedRasterDepthAtTexel(
        const std::array<NativeClipPoint, 3u> &d3dVertices,
        int texelX, int texelY, std::uint32_t shadowMapSize) {
    std::array<NativeClipPoint, 12u> polygon{};
    const std::size_t vertexCount = NativeD3DClipPolygon(
            d3dVertices, &polygon, shadowMapSize);
    for (std::size_t index = 1u; index + 1u < vertexCount; ++index) {
        const std::array<NativeClipPoint, 3u> fan{{
                polygon[0u], polygon[index], polygon[index + 1u]}};
        std::array<NativeRasterPoint, 12u> raster{};
        std::array<NativePerspectiveProjectedPoint, 3u> projected{};
        std::array<float, 3u> depth{};
        for (std::size_t vertex = 0u; vertex < fan.size(); ++vertex) {
            const float inverseW = 1.0f / fan[vertex].w;
            const float windowX = std::fma(
                    fan[vertex].x * inverseW, shadowMapSize * 0.5f - 1.0f,
                    shadowMapSize * 0.5f);
            const float windowY = std::fma(
                    fan[vertex].y * inverseW, shadowMapSize * 0.5f - 1.0f,
                    shadowMapSize * 0.5f);
            raster[vertex] = {
                    NativeLlvmPipeRasterCoordinate(windowX, texelX),
                    NativeLlvmPipeRasterCoordinate(windowY, texelY)};
            projected[vertex].interpolationX = windowX;
            projected[vertex].interpolationY = windowY;
            depth[vertex] = std::fma(
                    fan[vertex].z * inverseW, 0.5f, 0.5f);
        }
        if (!NativeFixedPolygonCoversSample(raster, fan.size())) continue;
        std::array<float, 3u> depthPlane{};
        if (!NativeLlvmPipePlaneCoefficients(
                    projected, depth, &depthPlane)) {
            return std::numeric_limits<float>::infinity();
        }
        return NativeLlvmPipeEvaluatePlane(
                depthPlane, static_cast<float>(texelX),
                static_cast<float>(texelY));
    }
    return std::numeric_limits<float>::infinity();
}

bool NativeLlvmPipeRectanglePlaneVertices(
        const std::array<Vec2, 6u> &windowVertices,
        const std::array<Vec3, 6u> &firstValues,
        const std::array<Vec3, 6u> &secondValues,
        std::array<std::size_t, 3u> *planeVertices) {
    const auto winding = [&](std::size_t a, std::size_t b,
                             std::size_t c) {
        const float ex = windowVertices[a].x - windowVertices[c].x;
        const float ey = windowVertices[a].y - windowVertices[c].y;
        const float fx = windowVertices[b].x - windowVertices[c].x;
        const float fy = windowVertices[b].y - windowVertices[c].y;
        const float determinant = ex * fy - ey * fx;
        return determinant < 0.0f ? -1 : determinant > 0.0f ? 1 : 0;
    };
    const int firstWinding = winding(0u, 1u, 2u);
    const int secondWinding = winding(3u, 4u, 5u);
    if (firstWinding == 0 || firstWinding != secondWinding) return false;

    // lp_setup_draw_elements tests triangle pairs as rectangles. Its
    // rectangle path first presents both triangles counter-clockwise.
    std::array<std::size_t, 6u> vertices{{0u, 1u, 2u, 3u, 4u, 5u}};
    if (firstWinding > 0) {
        std::swap(vertices[1u], vertices[2u]);
        std::swap(vertices[4u], vertices[5u]);
    }
    const auto samePosition = [&](std::size_t left, std::size_t right) {
        return windowVertices[left].x == windowVertices[right].x &&
                windowVertices[left].y == windowVertices[right].y;
    };

    const std::size_t v0 = vertices[0u];
    const std::size_t v1 = vertices[1u];
    const std::size_t v2 = vertices[2u];
    const std::size_t v3 = vertices[3u];
    const std::size_t v4 = vertices[4u];
    const std::size_t v5 = vertices[5u];
    std::array<std::size_t, 4u> rectangle{};
    if (samePosition(v0, v3)) {
        if (samePosition(v2, v4)) {
            rectangle = {{v5, v0, v1, v2}};
        } else if (samePosition(v1, v5)) {
            rectangle = {{v4, v1, v2, v0}};
        } else {
            return false;
        }
    } else if (samePosition(v0, v5)) {
        if (samePosition(v2, v3)) {
            rectangle = {{v4, v0, v1, v2}};
        } else if (samePosition(v1, v4)) {
            rectangle = {{v3, v1, v2, v0}};
        } else {
            return false;
        }
    } else if (samePosition(v0, v4)) {
        if (samePosition(v2, v5)) {
            rectangle = {{v3, v0, v1, v2}};
        } else if (samePosition(v1, v3)) {
            rectangle = {{v5, v1, v2, v0}};
        } else {
            return false;
        }
    } else if (samePosition(v2, v3) && samePosition(v1, v4)) {
        rectangle = {{v5, v2, v0, v1}};
    } else if (samePosition(v2, v5) && samePosition(v1, v3)) {
        rectangle = {{v4, v2, v0, v1}};
    } else if (samePosition(v2, v4) && samePosition(v1, v5)) {
        rectangle = {{v3, v2, v0, v1}};
    } else {
        return false;
    }

    if (windowVertices[rectangle[0u]].y ==
        windowVertices[rectangle[1u]].y) {
        rectangle = {{rectangle[1u], rectangle[2u], rectangle[3u],
                      rectangle[0u]}};
    }
    if (windowVertices[rectangle[0u]].x !=
                    windowVertices[rectangle[1u]].x ||
        windowVertices[rectangle[2u]].x !=
                    windowVertices[rectangle[3u]].x ||
        windowVertices[rectangle[0u]].y !=
                    windowVertices[rectangle[3u]].y ||
        windowVertices[rectangle[1u]].y !=
                    windowVertices[rectangle[2u]].y) {
        return false;
    }

    const auto coplanar = [&](const std::array<Vec3, 6u> &values) {
        for (unsigned component = 0u; component < 3u; ++component) {
            const auto value = [&](std::size_t vertex) {
                if (component == 0u) return values[vertex].x;
                if (component == 1u) return values[vertex].y;
                return values[vertex].z;
            };
            if (value(rectangle[0u]) - value(rectangle[3u]) !=
                            value(rectangle[1u]) - value(rectangle[2u]) ||
                value(rectangle[0u]) - value(rectangle[1u]) !=
                            value(rectangle[3u]) - value(rectangle[2u])) {
                return false;
            }
        }
        return true;
    };
    if (!coplanar(firstValues) || !coplanar(secondValues)) return false;

    // do_rect_ccw ultimately calls lp_rect_cw(rv0, rv2, rv1). The choice is
    // mathematically equivalent to either source triangle, but its float a0
    // coefficient can differ by one ULP.
    *planeVertices = {{rectangle[0u], rectangle[2u], rectangle[1u]}};
    return true;
}

bool NativeLlvmPipeAffineVec3Planes(
        const std::array<Vec2, 3u> &windowVertices,
        const std::array<Vec3, 3u> &values,
        NativeLlvmPipeVec3Planes *planes) {
    std::array<NativePerspectiveProjectedPoint, 3u> vertices{};
    for (std::size_t vertex = 0u; vertex < vertices.size(); ++vertex) {
        vertices[vertex].interpolationX = windowVertices[vertex].x;
        vertices[vertex].interpolationY = windowVertices[vertex].y;
    }
    for (std::size_t component = 0u; component < planes->size(); ++component) {
        const auto componentValue = [&](std::size_t vertex) {
            if (component == 0u) return values[vertex].x;
            if (component == 1u) return values[vertex].y;
            return values[vertex].z;
        };
        if (!NativeLlvmPipePlaneCoefficients(
                    vertices,
                    {componentValue(0u), componentValue(1u),
                     componentValue(2u)},
                    &(*planes)[component])) {
            return false;
        }
    }
    return true;
}

bool NativeLlvmPipeRectangleAffineVec3Planes(
        const std::array<Vec2, 6u> &windowVertices,
        const std::array<Vec3, 6u> &firstValues,
        const std::array<Vec3, 6u> &secondValues,
        NativeLlvmPipeVec3Planes *firstPlanes,
        NativeLlvmPipeVec3Planes *secondPlanes) {
    std::array<std::size_t, 3u> planeVertices{};
    if (!NativeLlvmPipeRectanglePlaneVertices(
                windowVertices, firstValues, secondValues,
                &planeVertices)) {
        return false;
    }
    std::array<Vec2, 3u> selectedWindow{};
    std::array<Vec3, 3u> selectedFirst{};
    std::array<Vec3, 3u> selectedSecond{};
    for (std::size_t vertex = 0u; vertex < planeVertices.size(); ++vertex) {
        selectedWindow[vertex] = windowVertices[planeVertices[vertex]];
        selectedFirst[vertex] = firstValues[planeVertices[vertex]];
        selectedSecond[vertex] = secondValues[planeVertices[vertex]];
    }
    return NativeLlvmPipeAffineVec3Planes(
                   selectedWindow, selectedFirst, firstPlanes) &&
            NativeLlvmPipeAffineVec3Planes(
                    selectedWindow, selectedSecond, secondPlanes);
}

Vec3 NativeLlvmPipeEvaluateVec3Planes(
        const NativeLlvmPipeVec3Planes &planes,
        int texelX, int texelY) {
    const float sampleX = static_cast<float>(texelX);
    const float sampleY = static_cast<float>(texelY);
    return {
            NativeLlvmPipeEvaluatePlane(planes[0u], sampleX, sampleY),
            NativeLlvmPipeEvaluatePlane(planes[1u], sampleX, sampleY),
            NativeLlvmPipeEvaluatePlane(planes[2u], sampleX, sampleY)};
}

float NativeLlvmPipeD24PolygonOffset(
        const std::array<NativePerspectiveProjectedPoint, 3u> &vertices,
        float constantDepthBias, float slopeScaleDepthBias) {
    const NativePerspectiveProjectedPoint &a = vertices[0u];
    const NativePerspectiveProjectedPoint &b = vertices[1u];
    const NativePerspectiveProjectedPoint &c = vertices[2u];
    const float dx01 = a.interpolationX - b.interpolationX;
    const float dy01 = a.interpolationY - b.interpolationY;
    const float dz01 = a.depth - b.depth;
    const float dx20 = c.interpolationX - a.interpolationX;
    const float dy20 = c.interpolationY - a.interpolationY;
    const float dz20 = c.depth - a.depth;
    const float area = dx01 * dy20 - dy01 * dx20;
    if (area == 0.0f || !std::isfinite(area)) return constantDepthBias;

    // llvmpipe calculates polygon-offset gradients from the position cross
    // product, independently of its attribute-plane coefficients. Keeping
    // this operation order matters at adjacent D24 samples.
    const float inverseArea = 1.0f / area;
    const float dzdx = std::fabs(
            (dz20 * dy01 - dy20 * dz01) * inverseArea);
    const float dzdy = std::fabs(
            (dx20 * dz01 - dz20 * dx01) * inverseArea);
    const float slopeOffset =
            (dzdx > dzdy ? dzdx : dzdy) * slopeScaleDepthBias;

    // Wine scales D3D's normalized constant bias by 2^24 before calling
    // glPolygonOffset. For a fixed-point target llvmpipe adds half a unit,
    // then converts those units back with the exact D24 MRD.
    constexpr float WineDepthBiasScale = 16777216.0f;
    constexpr double D24Maximum = 16777215.0;
    const float polygonOffsetUnits =
            constantDepthBias * WineDepthBiasScale;
    const float adjustment = polygonOffsetUnits > 0.0f
            ? 0.5f
            : (polygonOffsetUnits < 0.0f ? -0.5f : 0.0f);
    const float unitOffset = static_cast<float>(
            static_cast<double>(polygonOffsetUnits + adjustment) /
            D24Maximum);
    return unitOffset + slopeOffset;
}

std::uint32_t NativeLlvmPipeD24Depth(float depth) {
    constexpr float D24Maximum = 16777215.0f;
    if (!(depth > 0.0f)) return 0u;
    if (depth >= 1.0f) return 0x00ffffffu;
    return static_cast<std::uint32_t>(
            std::nearbyint(depth * D24Maximum));
}

[[maybe_unused]] bool NativeLlvmPipePerspectiveUvAtTexel(
        const std::array<NativePerspectiveProjectedPoint, 3u> &vertices,
        const std::array<Vec2, 3u> &vertexUv,
        int texelX, int texelY, Vec2 *uv) {
    const NativePerspectiveProjectedPoint &a = vertices[0u];
    const NativePerspectiveProjectedPoint &b = vertices[1u];
    const NativePerspectiveProjectedPoint &c = vertices[2u];

    const float sampleX = static_cast<float>(texelX);
    const float sampleY = static_cast<float>(texelY);
    std::array<float, 3u> inverseWPlane{};
    std::array<float, 3u> uPlane{};
    std::array<float, 3u> vPlane{};
    if (!NativeLlvmPipePlaneCoefficients(
                vertices, {a.inverseW, b.inverseW, c.inverseW},
                &inverseWPlane) ||
        !NativeLlvmPipePlaneCoefficients(
                vertices,
                {vertexUv[0u].x * a.inverseW,
                 vertexUv[1u].x * b.inverseW,
                 vertexUv[2u].x * c.inverseW},
                &uPlane) ||
        !NativeLlvmPipePlaneCoefficients(
                vertices,
                {vertexUv[0u].y * a.inverseW,
                 vertexUv[1u].y * b.inverseW,
                 vertexUv[2u].y * c.inverseW},
                &vPlane)) {
        return false;
    }
    const float inverseW = NativeLlvmPipeEvaluatePlane(
            inverseWPlane, sampleX, sampleY);
    if (inverseW == 0.0f || !std::isfinite(inverseW)) return false;
    const float perspectiveW = 1.0f / inverseW;
    uv->x = NativeLlvmPipeEvaluatePlane(uPlane, sampleX, sampleY) *
            perspectiveW;
    uv->y = NativeLlvmPipeEvaluatePlane(vPlane, sampleX, sampleY) *
            perspectiveW;
    return true;
}

PreparedPerspectiveTriangle *PreparedPerspectiveFor(
        const TraceTriangle &triangle, const AlphaRasterFootprint &footprint) {
    return footprint.preparedPerspective != nullptr
            ? footprint.preparedPerspective->Get(triangle, footprint) : nullptr;
}

bool PerspectiveTriangleUvAtTexel(
        const TraceTriangle &triangle,
        const AlphaRasterFootprint &footprint,
        int texelX, int texelY, Vec2 *uv) {
    if (auto *prepared = PreparedPerspectiveFor(triangle, footprint)) {
        if (!prepared->uvReady) {
            auto clip = prepared->clip;
            clip[0u].value = triangle.uvA.x;
            clip[1u].value = triangle.uvB.x;
            clip[2u].value = triangle.uvC.x;
            prepared->u.PrepareClipped(clip, footprint.shadowMapSize);
            clip[0u].value = triangle.uvA.y;
            clip[1u].value = triangle.uvB.y;
            clip[2u].value = triangle.uvC.y;
            prepared->v.PrepareClipped(clip, footprint.shadowMapSize);
            prepared->uvReady = true;
        }
        uv->x = prepared->u.Sample(footprint.perspectiveTexelX,
                footprint.perspectiveTexelY, texelX, texelY);
        uv->y = prepared->v.Sample(footprint.perspectiveTexelX,
                footprint.perspectiveTexelY, texelX, texelY);
        return std::isfinite(uv->x) && std::isfinite(uv->y);
    }
    const NativePerspectiveProjector projector(triangle, footprint);
    const NativePerspectiveProjectedPoint a =
            projector.Project(triangle.a, triangle.nativeLocalA);
    const NativePerspectiveProjectedPoint b = projector.Project(
            triangle.a + triangle.edge1,
            triangle.nativeLocalA + triangle.nativeLocalEdge1);
    const NativePerspectiveProjectedPoint c = projector.Project(
            triangle.a + triangle.edge2,
            triangle.nativeLocalA + triangle.nativeLocalEdge2);
    // Native runs D3D9 through 32-bit Wine/llvmpipe. Wine applies its half-pixel
    // position fixup in clip space, then llvmpipe constructs float attribute
    // planes relative to the framebuffer origin. Fragment evaluation uses
    // fused multiply-adds before the perspective divide. Recasting a world ray
    // or using mathematical barycentrics loses enough rounding to cross alpha
    // test boundaries.
    std::array<NativeClipPoint, 3u> clip{{
            {a.clipX, a.clipY, a.clipZ, a.clipW, triangle.uvA.x},
            {b.clipX, b.clipY, b.clipZ, b.clipW, triangle.uvB.x},
            {c.clipX, c.clipY, c.clipZ, c.clipW, triangle.uvC.x}}};
    uv->x = NativeLlvmPipeClippedPerspectiveScalarAtSample(
            clip,
            footprint.perspectiveTexelX,
            footprint.perspectiveTexelY,
            texelX, texelY, footprint.shadowMapSize);
    clip[0u].value = triangle.uvA.y;
    clip[1u].value = triangle.uvB.y;
    clip[2u].value = triangle.uvC.y;
    uv->y = NativeLlvmPipeClippedPerspectiveScalarAtSample(
            clip,
            footprint.perspectiveTexelX,
            footprint.perspectiveTexelY,
            texelX, texelY, footprint.shadowMapSize);
    return std::isfinite(uv->x) && std::isfinite(uv->y);
}

float NativePerspectiveRasterDepth(
        const TraceTriangle &triangle,
        const AlphaRasterFootprint &footprint) {
    const float depthRange =
            footprint.perspectiveFarZ - footprint.perspectiveNearZ;
    if (!(depthRange > 0.0f)) {
        return std::numeric_limits<float>::infinity();
    }

    if (auto *prepared = PreparedPerspectiveFor(triangle, footprint)) {
        if (!prepared->depthReady) {
            if (NativeD3DTriangleRequiresClipping(
                        prepared->clip, footprint.shadowMapSize)) {
                prepared->depth.PrepareClipped(
                        prepared->clip, footprint.shadowMapSize, true);
            } else {
                const auto &vertices = prepared->vertices;
                prepared->depth.PrepareOriginal(vertices,
                        {vertices[0u].depth, vertices[1u].depth,
                         vertices[2u].depth}, false);
            }
            prepared->depthReady = true;
        }
        return prepared->depth.Sample(footprint.perspectiveTexelX,
                footprint.perspectiveTexelY, footprint.perspectiveTexelX,
                footprint.perspectiveTexelY);
    }

    // The native D3D9 dp4 instruction rounds each product separately, then
    // accumulates z, w, y, x. A hardware probe using these captured shadow
    // vertices reproduces that order bit-for-bit; ordinary C++ left-to-right
    // accumulation reverses close D24 winners after world-space cancellation.
    const NativePerspectiveProjector projector(triangle, footprint);
    const NativePerspectiveProjectedPoint a =
            projector.Project(triangle.a, triangle.nativeLocalA);
    const NativePerspectiveProjectedPoint b = projector.Project(
            triangle.a + triangle.edge1,
            triangle.nativeLocalA + triangle.nativeLocalEdge1);
    const NativePerspectiveProjectedPoint c = projector.Project(
            triangle.a + triangle.edge2,
            triangle.nativeLocalA + triangle.nativeLocalEdge2);
    // Mesa clips the position before triangle setup. Clip-plane intersections
    // can move the D24 plane enough to change which overlapping caster owns
    // the R32F shadow texel, so the three original vertices are insufficient.
    const std::array<NativeClipPoint, 3u> clip{{
            {a.clipX, a.clipY, a.clipZ, a.clipW},
            {b.clipX, b.clipY, b.clipZ, b.clipW},
            {c.clipX, c.clipY, c.clipZ, c.clipW}}};
    if (NativeD3DTriangleRequiresClipping(clip, footprint.shadowMapSize)) {
        return NativeLlvmPipeClippedRasterDepthAtTexel(
                clip, footprint.perspectiveTexelX,
                footprint.perspectiveTexelY, footprint.shadowMapSize);
    }
    const std::array<NativePerspectiveProjectedPoint, 3u> vertices{{a, b, c}};
    std::array<float, 3u> depthPlane{};
    if (!NativeLlvmPipePlaneCoefficients(
                vertices, {a.depth, b.depth, c.depth}, &depthPlane)) {
        return std::numeric_limits<float>::infinity();
    }
    return NativeLlvmPipeEvaluatePlane(
            depthPlane,
            static_cast<float>(footprint.perspectiveTexelX),
            static_cast<float>(footprint.perspectiveTexelY));
}

float NativePerspectiveShadowColorDepthAtSample(
        const TraceTriangle &triangle,
        const AlphaRasterFootprint &footprint,
        int sampleTexelX, int sampleTexelY) {
    const float depthRange =
            footprint.perspectiveFarZ - footprint.perspectiveNearZ;
    if (!(depthRange > 0.0f)) {
        return std::numeric_limits<float>::infinity();
    }

    auto *prepared = PreparedPerspectiveFor(triangle, footprint);
    if (prepared != nullptr && prepared->colorReady) {
        return prepared->color.Sample(footprint.perspectiveTexelX,
                footprint.perspectiveTexelY, sampleTexelX, sampleTexelY);
    }

    const NativePerspectiveProjector projector(triangle, footprint);
    const std::array<Vec3, 3u> world{{
            triangle.a,
            triangle.a + triangle.edge1,
            triangle.a + triangle.edge2}};
    const std::array<Vec3, 3u> local{{
            triangle.nativeLocalA,
            triangle.nativeLocalA + triangle.nativeLocalEdge1,
            triangle.nativeLocalA + triangle.nativeLocalEdge2}};
    std::array<NativePerspectiveProjectedPoint, 3u> projected{};
    for (std::size_t vertex = 0u; vertex < projected.size(); ++vertex) {
        projected[vertex] = prepared != nullptr
                ? prepared->vertices[vertex]
                : projector.Project(world[vertex], local[vertex]);
    }

    // The R32F shadow color is not the D24 raster depth. The vertex shader
    // writes normalized view Z to an interpolant, which llvmpipe divides by W
    // through float attribute planes before the pixel shader adds its bias.
    const float inverseDepthRange = 1.0f / depthRange;
    const float depthTranslation =
            -footprint.perspectiveNearZ * inverseDepthRange;
    const NativeShaderRow &viewZ = projector.Rows()[3u];
    const float translatedW = viewZ.w * inverseDepthRange;
    const NativeShaderRow colorDepthRow{
            viewZ.x * inverseDepthRange,
            viewZ.y * inverseDepthRange,
            viewZ.z * inverseDepthRange,
            translatedW + depthTranslation};

    std::array<float, 3u> colorDepth{};
    for (std::size_t vertex = 0u; vertex < colorDepth.size(); ++vertex) {
        colorDepth[vertex] = projector.Transform(
                colorDepthRow, world[vertex], local[vertex]);
    }
    // The depth varying is clipped together with the homogeneous position.
    // Reusing the original triangle's attribute plane is not equivalent at
    // float precision when a caster crosses a clip plane.
    const std::array<NativeClipPoint, 3u> clip{{
            {projected[0u].clipX, projected[0u].clipY,
             projected[0u].clipZ, projected[0u].clipW, colorDepth[0u]},
            {projected[1u].clipX, projected[1u].clipY,
             projected[1u].clipZ, projected[1u].clipW, colorDepth[1u]},
            {projected[2u].clipX, projected[2u].clipY,
             projected[2u].clipZ, projected[2u].clipW, colorDepth[2u]}}};
    if (prepared != nullptr) {
        if (NativeD3DTriangleRequiresClipping(clip, footprint.shadowMapSize)) {
            prepared->color.PrepareClipped(clip, footprint.shadowMapSize);
        } else {
            prepared->color.PrepareOriginal(projected, colorDepth, true);
        }
        prepared->colorReady = true;
        return prepared->color.Sample(footprint.perspectiveTexelX,
                footprint.perspectiveTexelY, sampleTexelX, sampleTexelY);
    }
    if (NativeD3DTriangleRequiresClipping(clip, footprint.shadowMapSize)) {
        return NativeLlvmPipeClippedPerspectiveScalarAtSample(
                clip, footprint.perspectiveTexelX,
                footprint.perspectiveTexelY, sampleTexelX, sampleTexelY,
                footprint.shadowMapSize);
    }
    return NativeLlvmPipePerspectiveScalarAtTexel(
            projected, colorDepth, sampleTexelX, sampleTexelY);
}

float NativePerspectiveShadowColorDepth(
        const TraceTriangle &triangle,
        const AlphaRasterFootprint &footprint) {
    return NativePerspectiveShadowColorDepthAtSample(
            triangle, footprint, footprint.perspectiveTexelX,
            footprint.perspectiveTexelY);
}

float ShadowRasterDepthBias(
        const TraceTriangle &triangle,
        const AlphaRasterFootprint &footprint) {
    if (footprint.perspective) {
        if (auto *prepared = PreparedPerspectiveFor(triangle, footprint)) {
            if (!prepared->biasReady) {
                auto unprepared = footprint;
                unprepared.preparedPerspective = nullptr;
                prepared->bias = ShadowRasterDepthBias(triangle, unprepared);
                prepared->biasReady = true;
            }
            return prepared->bias;
        }
        std::array<Vec3, 4u> polygon{{
                triangle.a, triangle.a + triangle.edge1,
                triangle.a + triangle.edge2}};
        std::array<Vec3, 4u> localPolygon{{
                triangle.nativeLocalA,
                triangle.nativeLocalA + triangle.nativeLocalEdge1,
                triangle.nativeLocalA + triangle.nativeLocalEdge2}};
        std::size_t vertexCount = 3u;
        std::array<Vec3, 4u> clipped{};
        std::array<Vec3, 4u> localClipped{};
        std::size_t clippedCount = 0u;
        Vec3 previous = polygon[vertexCount - 1u];
        Vec3 previousLocal = localPolygon[vertexCount - 1u];
        float previousZ = Dot(
                previous - footprint.perspectivePosition,
                footprint.perspectiveDov);
        bool previousInside = previousZ >= footprint.perspectiveNearZ;
        for (std::size_t index = 0u; index < vertexCount; ++index) {
            const Vec3 current = polygon[index];
            const Vec3 currentLocal = localPolygon[index];
            const float currentZ = Dot(
                    current - footprint.perspectivePosition,
                    footprint.perspectiveDov);
            const bool currentInside =
                    currentZ >= footprint.perspectiveNearZ;
            if (previousInside != currentInside) {
                const float interpolation =
                        (previousZ - footprint.perspectiveNearZ) /
                        (previousZ - currentZ);
                clipped[clippedCount] = previous +
                        (current - previous) * interpolation;
                localClipped[clippedCount] = previousLocal +
                        (currentLocal - previousLocal) * interpolation;
                ++clippedCount;
            }
            if (currentInside) {
                clipped[clippedCount] = current;
                localClipped[clippedCount] = currentLocal;
                ++clippedCount;
            }
            previous = current;
            previousLocal = currentLocal;
            previousZ = currentZ;
            previousInside = currentInside;
        }
        polygon = clipped;
        localPolygon = localClipped;
        vertexCount = clippedCount;
        if (vertexCount < 3u) return footprint.constantDepthBias;

        const NativePerspectiveProjector projector(triangle, footprint);
        const NativePerspectiveProjectedPoint a =
                projector.Project(polygon[0u], localPolygon[0u]);
        const NativePerspectiveProjectedPoint b =
                projector.Project(polygon[1u], localPolygon[1u]);
        const NativePerspectiveProjectedPoint c =
                projector.Project(polygon[2u], localPolygon[2u]);
        std::array<float, 3u> depthPlane{};
        if (!NativeLlvmPipePlaneCoefficients(
                    {{a, b, c}}, {a.depth, b.depth, c.depth},
                    &depthPlane)) {
            return footprint.constantDepthBias;
        }
        return NativeLlvmPipeD24PolygonOffset(
                {{a, b, c}}, footprint.constantDepthBias,
                footprint.slopeScaleDepthBias);
    }
    const float x1 = Dot(triangle.edge1, footprint.side) *
            footprint.pixelsPerWorldX;
    const float y1 = Dot(triangle.edge1, footprint.up) *
            footprint.pixelsPerWorldY;
    const float z1 = Dot(triangle.edge1, footprint.depth) *
            footprint.inverseDepthRange;
    const float x2 = Dot(triangle.edge2, footprint.side) *
            footprint.pixelsPerWorldX;
    const float y2 = Dot(triangle.edge2, footprint.up) *
            footprint.pixelsPerWorldY;
    const float z2 = Dot(triangle.edge2, footprint.depth) *
            footprint.inverseDepthRange;
    const float determinant = x1 * y2 - y1 * x2;
    if (std::fabs(determinant) < 1.0e-12f) {
        return footprint.constantDepthBias;
    }
    const float dzdx = (z1 * y2 - y1 * z2) / determinant;
    const float dzdy = (x1 * z2 - z1 * x2) / determinant;
    return footprint.constantDepthBias +
            footprint.slopeScaleDepthBias *
                    std::max(std::fabs(dzdx), std::fabs(dzdy));
}

void NativePreparedOpaqueDistances4(
        const TraceTriangle &triangle,
        const PreparedOrthographicTriangle &prepared,
        const std::array<const Vec3 *, 4u> &origins,
        std::array<float, 4u> *distances) {
#if FOREVERVIEWER_STANDALONE_LIGHTMAP_SSE2
    const __m128 fromX = _mm_sub_ps(
            _mm_set_ps(
                    origins[3u]->x, origins[2u]->x,
                    origins[1u]->x, origins[0u]->x),
            _mm_set1_ps(triangle.a.x));
    const __m128 fromY = _mm_sub_ps(
            _mm_set_ps(
                    origins[3u]->y, origins[2u]->y,
                    origins[1u]->y, origins[0u]->y),
            _mm_set1_ps(triangle.a.y));
    const __m128 fromZ = _mm_sub_ps(
            _mm_set_ps(
                    origins[3u]->z, origins[2u]->z,
                    origins[1u]->z, origins[0u]->z),
            _mm_set1_ps(triangle.a.z));
    const __m128 qx = _mm_sub_ps(
            _mm_mul_ps(fromY, _mm_set1_ps(triangle.edge1.z)),
            _mm_mul_ps(fromZ, _mm_set1_ps(triangle.edge1.y)));
    const __m128 qy = _mm_sub_ps(
            _mm_mul_ps(fromZ, _mm_set1_ps(triangle.edge1.x)),
            _mm_mul_ps(fromX, _mm_set1_ps(triangle.edge1.z)));
    const __m128 qz = _mm_sub_ps(
            _mm_mul_ps(fromX, _mm_set1_ps(triangle.edge1.y)),
            _mm_mul_ps(fromY, _mm_set1_ps(triangle.edge1.x)));
    const __m128 xy = _mm_add_ps(
            _mm_mul_ps(qx, _mm_set1_ps(triangle.edge2.x)),
            _mm_mul_ps(qy, _mm_set1_ps(triangle.edge2.y)));
    const __m128 dot = _mm_add_ps(
            xy, _mm_mul_ps(qz, _mm_set1_ps(triangle.edge2.z)));
    const __m128 distance = _mm_add_ps(
            _mm_mul_ps(dot, _mm_set1_ps(prepared.inverseDeterminant)),
            _mm_set1_ps(triangle.shadowDepthOffset));
    _mm_storeu_ps(distances->data(), distance);
#else
    for (std::size_t index = 0u; index < distances->size(); ++index) {
        const Vec3 fromA = *origins[index] - triangle.a;
        const Vec3 q = Cross(fromA, triangle.edge1);
        (*distances)[index] =
                Dot(triangle.edge2, q) * prepared.inverseDeterminant +
                triangle.shadowDepthOffset;
    }
#endif
}

}  // namespace foreverviewer::lightmap_bake
