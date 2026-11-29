#include "engine/rendering/plug_visual_brother_merge.h"

#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

#include "engine/core/native_float.h"
#include "engine/rendering/plug_visual.h"

namespace {

bool HasSupportedGeometry(const CPlugVisualIndexedTriangles &destination,
                          const CPlugVisualIndexedTriangles &source) {
    if (&destination == &source || destination.IsSprite() || source.IsSprite() ||
        destination.VertexStreamCount() != 0u || source.VertexStreamCount() != 0u ||
        destination.SkinIndexCount() != 0u || source.SkinIndexCount() != 0u ||
        source.TexCoordSetCount() < destination.TexCoordSetCount()) {
        return false;
    }
    if (destination.NativeSplitCount() &&
        *destination.NativeSplitCount() != destination.NativeSplits().size()) {
        return false;
    }
    for (u32 index = 0u; index < destination.TexCoordSetCount(); ++index) {
        for (const CPlugVisual *visual : {&destination, &source}) {
            const GxTexCoordSet &uv = visual->TexCoordSetAt(index);
            if (uv.Dimension() != GxTexCoordDimension::Two ||
                uv.Count() != visual->GetTotalVertexCount()) {
                return false;
            }
        }
    }
    for (const CPlugVisualIndexedTriangles *visual : {&destination, &source}) {
        if ((!visual->tangents.empty() &&
             visual->tangents.size() != visual->positions.size()) ||
            (!visual->binormals.empty() &&
             visual->binormals.size() != visual->positions.size())) {
            return false;
        }
    }
    // Native 0088b6a0 derives both tangent declarations from the U-array count.
    // Keeping them requires an actual V array on both inputs, not synthesized data.
    return destination.tangents.empty() || source.tangents.empty() ||
           (!destination.binormals.empty() && !source.binormals.empty());
}

GmVec3 TransformIdentityPosition(const GmVec3 &value) {
    using namespace NativeFloat;
    const double x = Add(Add(Multiply(value.x, 1.0), Multiply(value.y, 0.0)),
                         Multiply(value.z, 0.0));
    const double y = Add(Add(Multiply(value.x, 0.0), Multiply(value.y, 1.0)),
                         Multiply(value.z, 0.0));
    const double z = Add(Add(Multiply(value.x, 0.0), Multiply(value.y, 0.0)),
                         Multiply(value.z, 1.0));
    return {static_cast<float>(Add(x, 0.0)),
            static_cast<float>(Add(y, 0.0)),
            static_cast<float>(Add(z, 0.0))};
}

GmVec3 TransformIdentityDirection(const GmVec3 &value) {
    using namespace NativeFloat;
    return {
        static_cast<float>(Add(Add(Multiply(value.y, 0.0), Multiply(value.x, 1.0)),
                               Multiply(value.z, 0.0))),
        static_cast<float>(Add(Add(Multiply(value.x, 0.0), Multiply(value.y, 1.0)),
                               Multiply(value.z, 0.0))),
        static_cast<float>(Add(Add(Multiply(value.x, 0.0), Multiply(value.y, 0.0)),
                               Multiply(value.z, 1.0)))};
}

GmBoxAligned ExtendStoredBounds(const GmBoxAligned &box,
                                const std::vector<GxVertex> &added) {
    using namespace NativeFloat;
    const float center[]{box.center.x, box.center.y, box.center.z};
    const float half[]{box.halfExtents.x, box.halfExtents.y, box.halfExtents.z};
    float minimum[3], maximum[3];
    for (unsigned axis = 0u; axis < 3u; ++axis) {
        minimum[axis] = static_cast<float>(Add(center[axis], -static_cast<double>(half[axis])));
        maximum[axis] = static_cast<float>(Add(center[axis], half[axis]));
    }
    for (const GxVertex &vertex : added) {
        const float point[]{vertex.position.x, vertex.position.y, vertex.position.z};
        for (unsigned axis = 0u; axis < 3u; ++axis) {
            if (minimum[axis] > point[axis]) minimum[axis] = point[axis];
            if (maximum[axis] < point[axis]) maximum[axis] = point[axis];
        }
    }
    float resultCenter[3], resultHalf[3];
    for (unsigned axis = 0u; axis < 3u; ++axis) {
        // AddMerge (0088db70) stores each sum/difference before halving it.
        const float sum = static_cast<float>(Add(maximum[axis], minimum[axis]));
        const float difference = static_cast<float>(
                Add(maximum[axis], -static_cast<double>(minimum[axis])));
        resultCenter[axis] = static_cast<float>(Multiply(sum, 0.5));
        resultHalf[axis] = static_cast<float>(Multiply(difference, 0.5));
    }
    return {{resultCenter[0], resultCenter[1], resultCenter[2]},
            {resultHalf[0], resultHalf[1], resultHalf[2]}};
}

void AppendDirections(std::vector<GmVec3> &destination,
                      const std::vector<GmVec3> &source) {
    for (const GmVec3 &value : source) {
        destination.push_back(TransformIdentityDirection(value));
    }
}

} // namespace

std::unique_ptr<CPlugVisual> MergeNativeBrotherVisuals(
        const CPlugVisualIndexedTriangles &destination,
        const CPlugVisualIndexedTriangles &source,
        int prelightTexCoordIndex) {
    if (!HasSupportedGeometry(destination, source)) {
        return nullptr;
    }
    std::unique_ptr<CPlugVisual> result = destination.CloneVisual();
    auto &merged = static_cast<CPlugVisualIndexedTriangles &>(*result);
    const std::size_t originalCount = destination.positions.size();
    std::vector<GxVertex> vertices = destination.CanonicalVertices(1, 1, 1);
    std::vector<GxVertex> added = source.CanonicalVertices(1, 1, 1);
    for (GxVertex &vertex : added) {
        // GxVertex::SetTransformByGmIso4 still performs identity arithmetic;
        // copying would retain signed zero where the native operation does not.
        vertex.position = TransformIdentityPosition(vertex.position);
        vertex.normal = TransformIdentityDirection(vertex.normal);
    }
    const GmBoxAligned box = ExtendStoredBounds(destination.BoundingBox(), added);
    if (destination.NativeSplitCount()) {
        auto splits = destination.NativeSplits();
        // 0088db70 seeds an empty destination and appends one source box,
        // not the source's own splits. 00882340 writes the old index count.
        if (splits.empty()) {
            splits.push_back({0u, 0u, destination.BoundingBox()});
        }
        const GmBoxAligned &sourceBox = source.BoundingBox();
        splits.push_back({static_cast<u32>(destination.indices.size()),
                static_cast<u32>(originalCount),
                {TransformIdentityPosition(sourceBox.center),
                 TransformIdentityDirection(sourceBox.halfExtents)}});
        const u32 splitCount = static_cast<u32>(splits.size());
        merged.SetNativeSplits(splitCount, std::move(splits));
    }
    vertices.insert(vertices.end(), added.begin(), added.end());
    std::vector<std::uint16_t> indices = destination.indices;
    for (std::uint16_t index : source.indices) {
        indices.push_back(static_cast<std::uint16_t>(index + originalCount));
    }
    merged.SetOwnedGeometry(std::move(vertices), std::move(indices));
    merged.SetBoundingBox(box);
    merged.EnableVertexNormal(destination.HasVertexNormal() || source.HasVertexNormal());
    merged.EnableVertexColor(destination.HasVertexColor() || source.HasVertexColor());
    for (u32 index = 0u; index < merged.TexCoordSetCount(); ++index) {
        GxTexCoordSet &uv = merged.TexCoordSetAt(index);
        uv.Resize(merged.positions.size());
        for (std::size_t vertex = 0u; vertex < source.positions.size(); ++vertex) {
            GxTexCoord4 value = source.TexCoordSetAt(index).Coordinate4At(vertex);
            if (static_cast<int>(index) == prelightTexCoordIndex) {
                value.u = static_cast<float>(NativeFloat::Add(
                        NativeFloat::Multiply(value.u, 1.0), 0.0));
                value.v = static_cast<float>(NativeFloat::Add(
                        NativeFloat::Multiply(value.v, 1.0), 0.0));
            }
            uv.SetCoordinate(originalCount + vertex, value);
        }
    }
    if (destination.tangents.empty() || source.tangents.empty()) {
        merged.tangents.clear();
        merged.binormals.clear();
    } else {
        AppendDirections(merged.tangents, source.tangents);
        AppendDirections(merged.binormals, source.binormals);
    }
    return result;
}
