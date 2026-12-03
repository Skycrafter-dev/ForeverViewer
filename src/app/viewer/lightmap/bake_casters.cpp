#include "app/viewer/lightmap/bake_internal.h"

namespace foreverviewer::lightmap_bake {

std::vector<TraceTriangle> NativeActiveShadowTriangles(
        const std::vector<TraceTriangle> &triangles,
        const sandbox::PhysicsSandboxRenderScene &scene,
        bool vpackerOnly, bool includeRootVpackerCell, bool highestDetailOnly) {
    std::vector<TraceTriangle> active;
    active.reserve(triangles.size());
    for (const TraceTriangle &triangle : triangles) {
        if (!includeRootVpackerCell && triangle.rootVpackerCell) continue;
        if (vpackerOnly ? !triangle.vpackerCaster
                        : !triangle.staticVisionCaster) continue;
        if (vpackerOnly && highestDetailOnly &&
            triangle.instanceIndex < scene.instances.size()) {
            const auto &instance = scene.instances[triangle.instanceIndex];
            const bool highestDetail = std::all_of(
                    instance.mipBindings.begin(), instance.mipBindings.end(),
                    [&](const auto &binding) {
                        return binding.selectorIndex <
                                       scene.mipSelectors.size() &&
                                binding.level == 0u;
                    });
            if (!highestDetail) continue;
        }
        active.push_back(triangle);
    }
    return active;
}

GpuCasterGeometry BuildGpuCasterGeometry(const TriangleBvh &bvh, bool orthographic, bool meshCasters) {
    GpuCasterGeometry geometry;
    if (meshCasters) {
        // One group per instance; the GPU builds the triangles from the mesh.
        for (const auto &triangle : bvh.Triangles()) {
            geometry.groups.push_back({&triangle, 0u, 0u, triangle.drawBounds});
        }
        std::sort(geometry.groups.begin(), geometry.groups.end(), [&](const auto &a, const auto &b) {
            return orthographic ? a.triangle->instanceIndex > b.triangle->instanceIndex
                                : a.triangle->instanceIndex < b.triangle->instanceIndex;
        });
        return geometry;
    }
    std::vector<const TraceTriangle *> sourceOrder;
    sourceOrder.reserve(bvh.Triangles().size());
    for (const auto &triangle : bvh.Triangles()) sourceOrder.push_back(&triangle);
    // BVH order is spatial, whereas equal D24 values retain the authored
    // primitive order (and descending instance order for orthographic draws).
    std::sort(sourceOrder.begin(), sourceOrder.end(), [&](const auto *a, const auto *b) {
        if (a->instanceIndex != b->instanceIndex)
            return orthographic ? a->instanceIndex > b->instanceIndex : a->instanceIndex < b->instanceIndex;
        return a->sourceTriangleIndex < b->sourceTriangleIndex;
    });
    geometry.vertices.reserve(sourceOrder.size() * 3u);
    if (orthographic) geometry.triangles.reserve(sourceOrder.size());
    for (const auto *source : sourceOrder) {
        const auto &triangle = *source;
        if (geometry.groups.empty() || geometry.groups.back().triangle->instanceIndex != triangle.instanceIndex)
            geometry.groups.push_back({&triangle, static_cast<std::uint32_t>(geometry.vertices.size()), 0u, {}});
        const Vec3 a = triangle.hasNativeLocalTransform ? triangle.nativeLocalA : triangle.a;
        const Vec3 b = triangle.hasNativeLocalTransform
                ? triangle.nativeLocalA + triangle.nativeLocalEdge1 : triangle.a + triangle.edge1;
        const Vec3 c = triangle.hasNativeLocalTransform
                ? triangle.nativeLocalA + triangle.nativeLocalEdge2 : triangle.a + triangle.edge2;
        geometry.vertices.push_back({{a.x, a.y, a.z}, {triangle.uvA.x, triangle.uvA.y}});
        geometry.vertices.push_back({{b.x, b.y, b.z}, {triangle.uvB.x, triangle.uvB.y}});
        geometry.vertices.push_back({{c.x, c.y, c.z}, {triangle.uvC.x, triangle.uvC.y}});
        auto &group = geometry.groups.back();
        group.count += 3u;
        group.bounds.Include(a);
        group.bounds.Include(b);
        group.bounds.Include(c);
        if (orthographic) {
            geometry.triangles.push_back({{triangle.a.x, triangle.a.y, triangle.a.z},
                    {triangle.edge1.x, triangle.edge1.y, triangle.edge1.z},
                    {triangle.edge2.x, triangle.edge2.y, triangle.edge2.z},
                    {triangle.uvA.x, triangle.uvA.y}, {triangle.uvEdge1.x, triangle.uvEdge1.y},
                    {triangle.uvEdge2.x, triangle.uvEdge2.y}, triangle.shadowDepthOffset});
        }
    }
    return geometry;
}

LightMapBakePasses::ShadowDraw GpuCasterDraw(const GpuCasterGroup &group,
        const sandbox::PhysicsSandboxRenderScene *meshScene) {
    const auto &triangle = *group.triangle;
    LightMapBakePasses::ShadowDraw draw;
    draw.first = group.first;
    draw.count = group.count;
    if (meshScene != nullptr) {
        const auto &instance = meshScene->instances[triangle.instanceIndex];
        draw.mesh = &meshScene->meshes[instance.meshIndex];
        const auto &t = instance.worldTransform;
        draw.transform = {t.basisX.x, t.basisX.y, t.basisX.z, t.basisY.x, t.basisY.y, t.basisY.z,
                          t.basisZ.x, t.basisZ.y, t.basisZ.z, t.translation.x, t.translation.y, t.translation.z};
        draw.uvIndex = triangle.alphaUvIndex;
        draw.depthOffset = triangle.shadowDepthOffset;
        draw.localTransform = triangle.hasNativeLocalTransform;
        draw.count = triangle.meshTriangles;
        draw.casterId = triangle.instanceIndex;
    }
    draw.alpha = triangle.alphaTexture;
    draw.alphaCompare = triangle.alphaCompare;
    draw.alphaReference = static_cast<float>(triangle.alphaReference) / 255.0f;
    draw.address = triangle.alphaAddress;
    draw.lodBias = triangle.alphaMipLodBias;
    draw.anisotropic = triangle.alphaAnisotropic;
    draw.doubleSided = triangle.doubleSided;
    return draw;
}

// Any FOREVERVIEWER_LIGHTMAP_TRACE_* diagnostic: those read the CPU
// raster's per-texel records.
bool LightMapTraceRequested() {
#ifdef _WIN32
    char **const variables = _environ;
#else
    char **const variables = environ;
#endif
    for (char **entry = variables; entry != nullptr && *entry != nullptr; ++entry) {
        if (std::strncmp(*entry, "FOREVERVIEWER_LIGHTMAP_TRACE_", 29u) == 0) return true;
    }
    return false;
}

bool NativeRasterCoversTexel(
        const std::array<Vec2, 3u> &triangle, int x, int y) {
    struct Point {
        std::int64_t x;
        std::int64_t y;
    };
    static constexpr double SubpixelScale = 256.0;
    const auto fixed = [](double value) {
        return static_cast<std::int64_t>(std::nearbyint(
                value * SubpixelScale));
    };
    const std::array<Point, 3u> vertices{{
            {fixed(triangle[0].x), fixed(triangle[0].y)},
            {fixed(triangle[1].x), fixed(triangle[1].y)},
            {fixed(triangle[2].x), fixed(triangle[2].y)}}};
    const Point sample{
            fixed(static_cast<double>(x) + 0.5),
            fixed(static_cast<double>(y) + 0.5)};
    const auto orient = [](const Point &a, const Point &b, const Point &p) {
        return (b.x - a.x) * (p.y - a.y) -
                (b.y - a.y) * (p.x - a.x);
    };
    const std::int64_t area = orient(vertices[0], vertices[1], vertices[2]);
    if (area == 0) return false;
    const bool positive = area > 0;
    const auto coveredByEdge = [&](const Point &from, const Point &to) {
        const Point &edgeFrom = positive ? from : to;
        const Point &edgeTo = positive ? to : from;
        const std::int64_t value = orient(edgeFrom, edgeTo, sample);
        if (value < 0) return false;
        if (value > 0) return true;
        const std::int64_t dx = edgeTo.x - edgeFrom.x;
        const std::int64_t dy = edgeTo.y - edgeFrom.y;
        return dy < 0 || (dy == 0 && dx > 0);
    };
    return coveredByEdge(vertices[1], vertices[2]) &&
            coveredByEdge(vertices[2], vertices[0]) &&
            coveredByEdge(vertices[0], vertices[1]);
}

std::vector<Vec3> UniformSphereSamples(std::uint32_t count) {
    std::vector<Vec3> samples;
    samples.reserve(count);
    // Native obtains a fixed, approximately uniform full-sphere point set
    // from CPlugPointsInSphereOpt.  A full-sphere sequence is important here:
    // CHmsPackLightMap::RenderLightAmbientDome accumulates it with total
    // weight 4, while the light shader contributes max(N.D, 0).
    constexpr float GoldenRatioConjugate = 0.6180339887498948482f;
    for (std::uint32_t index = 0u; index < count; ++index) {
        const float y = 1.0f - 2.0f *
                (static_cast<float>(index) + 0.5f) /
                        static_cast<float>(count);
        const float radius = std::sqrt(std::max(0.0f, 1.0f - y * y));
        const float phase = 2.0f * Pi * std::fmod(
                static_cast<float>(index) * GoldenRatioConjugate, 1.0f);
        samples.push_back({radius * std::cos(phase), y,
                           radius * std::sin(phase)});
    }
    return samples;
}

void NativeSetDovFrame(const Vec3 &direction, Vec3 *side, Vec3 *up) {
    // GmMat3::SetDOV(dov, 0) starts from world +Y and only falls back to
    // +X when the first cross product is below flt_D1A840 (1e-5).
    Vec3 helper{0.0f, 1.0f, 0.0f};
    // SetDOV crosses the unnormalized input first, then normalizes that
    // transverse vector and the input independently. Normalizing the DOV
    // before the cross changes a transverse component by one ULP at spot
    // shadow texel boundaries.
    Vec3 nativeSide = Cross(direction, helper);
    if (Dot(nativeSide, nativeSide) < 1.0e-5f) {
        helper = {1.0f, 0.0f, 0.0f};
        nativeSide = Cross(direction, helper);
    }
    *side = NativeX87Normalize(nativeSide);
    const Vec3 dov = NativeX87Normalize(direction);
    *up = Cross(dov, *side);
}

}  // namespace foreverviewer::lightmap_bake
