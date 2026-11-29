#include "engine/game/media_triangles.h"

#include <algorithm>
#include <cmath>

#include "engine/core/native_float.h"

namespace {

bool Finite(const GmVec3 &point) {
    return std::isfinite(point.x) && std::isfinite(point.y) && std::isfinite(point.z);
}

float Blend(float first, float second, float coefficient) {
    // Update (0075d180) stores each subtraction, then each product, before
    // adding the first key. Neither mix() nor fused multiply-add is equivalent.
    const float delta = static_cast<float>(NativeFloat::Add(second, -double(first)));
    const float product = static_cast<float>(NativeFloat::Multiply(delta, coefficient));
    return static_cast<float>(NativeFloat::Add(product, first));
}

} // namespace

bool CGameCtnMediaTriangles::CanEvaluate() const {
    if (times.empty() || keyCount != times.size() ||
            std::uint64_t(keyCount) * vertexCount != positions.size() ||
            colors.size() < vertexCount || !std::is_sorted(times.begin(), times.end())) return false;
    return std::all_of(times.begin(), times.end(), [](float time) { return std::isfinite(time); }) &&
            std::all_of(positions.begin(), positions.end(), Finite);
}

std::optional<CGameCtnMediaTriangles::Visual> CGameCtnMediaTriangles::Evaluate(float time) const {
    if (!CanEvaluate() || !std::isfinite(time)) return std::nullopt;
    constexpr float epsilon = 1.0e-5f;
    std::size_t first = 0u, second = 0u;
    if (times.size() > 1u && time >= NativeFloat::Add(times.front(), -double(epsilon))) {
        if (time > NativeFloat::Add(times.back(), epsilon)) {
            first = second = times.size() - 1u;
        } else {
            // StridedArrayReal_GetBoundingIndices (00911430), clamped mode 1.
            for (; first < times.size(); ++first) {
                second = (first + 1u) % times.size();
                if (NativeFloat::Add(times[first], -double(epsilon)) <= time &&
                        time <= NativeFloat::Add(times[second], epsilon)) break;
            }
            if (first == times.size()) return std::nullopt;
        }
    }
    const double span = NativeFloat::Add(times[second], -double(times[first]));
    const float coefficient = first == second || std::abs(static_cast<float>(span)) < epsilon
            ? 0.0f : static_cast<float>(NativeFloat::Divide(
                    NativeFloat::Add(time, -double(times[first])), span));
    Visual result;
    result.vertices.resize(vertexCount);
    for (std::size_t i = 0u; i < vertexCount; ++i) {
        const auto &a = positions[first * vertexCount + i];
        const auto &b = positions[second * vertexCount + i];
        auto &vertex = result.vertices[i];
        vertex.position = {Blend(a.x, b.x, coefficient), Blend(a.y, b.y, coefficient),
                           Blend(a.z, b.z, coefficient)};
        vertex.normal = {0.0f, 0.0f, -1.0f};
        std::copy(colors[i].begin(), colors[i].end(), vertex.color);
    }
    result.indices.reserve(triangles.size() * 3u);
    for (const auto &triangle : triangles)
        for (const auto index : triangle) result.indices.push_back(static_cast<std::uint16_t>(index));
    result.visible = !result.indices.empty();
    return result;
}

std::optional<GmBoxAligned> CGameCtnMediaTriangles::Bounds() const {
    if (positions.empty() || !std::all_of(positions.begin(), positions.end(), Finite)) return std::nullopt;
    auto minimum = positions.front(), maximum = minimum;
    for (const auto &point : positions) {
        minimum.x = std::min(minimum.x, point.x);
        minimum.y = std::min(minimum.y, point.y);
        minimum.z = std::min(minimum.z, point.z);
        maximum.x = std::max(maximum.x, point.x);
        maximum.y = std::max(maximum.y, point.y);
        maximum.z = std::max(maximum.z, point.z);
    }
    GmBoxAligned bounds;
    bounds.SetMinMax(minimum, maximum);
    return bounds;
}

MaterialRenderDefinition CGameCtnMediaTriangles::Material() {
    MaterialRenderDefinition material;
    material.SetShaderClassId(0x09026000u);
    // Shader ctor 0086d700: b003f800. Install enables double-sided (400)
    // and disables bit 1000; the constructor already has no texture slots.
    material.SetShaderRequirementFlags((0xb003f800u | 0x400u) & ~0x1000u);
    material.SetShaderFlags(0u); // Receiver group mask is zero.
    material.SetShaderRenderDeviceWord(64u);
    material.SetShaderApplyState(0x06000001u, 0x007f007fu, 0x01010101u);
    material.SetShaderTextureApplyMetadata(0u, true);
    material.SetShaderPassesComplete(true);
    // Generic ctor 00858010, SetVertexColor(1,0), SetLighting(0,0).
    material.SetGenericMaterial({{1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f,
            1.0f, 1.0f, 1.0f, 20.0f, 1.0f, 1.0f, 1.0f,
            0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f, 1.0f}, 0xau});
    return material;
}
