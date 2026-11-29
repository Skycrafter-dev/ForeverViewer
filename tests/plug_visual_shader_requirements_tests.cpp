#include "engine/rendering/plug_shader.h"
#include "engine/rendering/plug_vertex_stream.h"
#include "engine/rendering/plug_visual.h"

#include <iostream>

namespace {

template <typename Base>
struct SpriteVisual : Base {
    bool IsSprite() const override { return true; }
};

int Update(CPlugVisual &visual, unsigned count) {
    CPlugShader shader;
    shader.Requirement().SetRequiresVertexNormal(false);
    shader.Requirement().SetTextureCoordinateCount(count);
    const CPlugShader *selected = &shader;
    const int changed = visual.UpdateVisualFromShaderRequirement(selected, nullptr);
    return selected == &shader ? changed : -1;
}

void AddStream(CPlugVisual &visual, EPlugVDcl uv, EPlugVDclType type) {
    auto stream = MakeMwNod<CPlugVertexStream>();
    stream->AllocateFromSources({
            {EPlugVDcl_Position, EPlugVDclType_Float3}, {uv, type}}, 9u);
    visual.VertexStreamAdd(stream.Get());
}

} // namespace

int main() {
    CPlugVisualIndexedTriangles indexed;
    indexed.positions.resize(9u);
    if (Update(indexed, 3u) != 1 || indexed.TexCoordSetCount() != 3u) return 1;
    // Original 0085d7e0 generates these nine-vertex endpoints, then copies
    // the first set for subsequent channels. No coordinate fitting is used.
    for (unsigned set = 0u; set < 3u; ++set) {
        const auto &uv = indexed.TexCoordSetAt(set);
        if (uv.Count() != 9u) return 2;
        const auto first = uv.Coordinate4At(0u);
        const auto middle = uv.Coordinate4At(4u);
        const auto last = uv.Coordinate4At(8u);
        if (first.u != 0.0f || first.v != 0.0f ||
                middle.u != 2.0f || middle.v != 0.5f ||
                last.u != 4.0f || last.v != 1.0f) return 3;
    }
    if (Update(indexed, 3u) != 0 || indexed.TexCoordSetCount() != 3u) return 4;

    CPlugVisual3D ordinary;
    ordinary.positions.resize(9u);
    if (Update(ordinary, 1u) != 1 || ordinary.TexCoordSetCount() != 1u) return 5;
    SpriteVisual<CPlugVisual3D> sprite;
    SpriteVisual<CPlugVisualIndexedTriangles> archiveSprite;
    sprite.positions.resize(9u);
    archiveSprite.positions.resize(9u);
    if (Update(sprite, 3u) != 0 || sprite.TexCoordSetCount() != 0u ||
            Update(archiveSprite, 3u) != 0 || archiveSprite.TexCoordSetCount() != 0u) return 6;

    CPlugVisualIndexedTriangles mixed;
    mixed.positions.resize(9u);
    auto original = GxTexCoordSet::Create(GxTexCoordDimension::Two, 9u);
    for (unsigned i = 0u; i < 9u; ++i) original.SetCoordinate(i, {3, 5, 0, 1});
    mixed.AddTexCoordSet(original);
    AddStream(mixed, EPlugVDcl_TexCoord2, EPlugVDclType_Float2);
    if (Update(mixed, 3u) != 0 || mixed.TexCoordSetCount() != 1u) return 7;
    // Native adds demand minus max(classic count, highest stream channel),
    // rather than padding the classic collection to the requested total.
    if (Update(mixed, 6u) != 1 || mixed.TexCoordSetCount() != 4u) return 8;
    for (unsigned set = 0u; set < 4u; ++set) {
        const auto uv = mixed.TexCoordSetAt(set).Coordinate4At(8u);
        if (uv.u != 3.0f || uv.v != 5.0f) return 9;
    }
    AddStream(mixed, EPlugVDcl_TexCoord7, EPlugVDclType_Float3);
    if (Update(mixed, 8u) != 0 || mixed.TexCoordSetCount() != 4u) return 10;

    CPlugVisualIndexedTriangles empty;
    if (Update(empty, 2u) != 1 || empty.TexCoordSetCount() != 2u) return 11;
    CPlugVisualIndexedTriangles capacity;
    capacity.positions.resize(9u);
    if (Update(capacity, 15u) != 1 || capacity.TexCoordSetCount() != 8u) return 12;
    if (Update(capacity, 15u) != 1 || capacity.TexCoordSetCount() != 8u) return 13;
    std::cout << "Native sprite exclusion, indexed UV completion and stream inference passed.\n";
    return 0;
}
