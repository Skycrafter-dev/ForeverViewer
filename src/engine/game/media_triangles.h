#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <vector>

#include "engine/core/gm_types.h"
#include "engine/game/material_render_definition.h"
#include "engine/rendering/plug_visual.h"

// CGameCtnMediaBlockTriangles' archive data, before Install creates a mobil.
struct CGameCtnMediaTriangles {
    std::vector<float> times;
    std::uint32_t keyCount = 0u;
    std::uint32_t vertexCount = 0u;
    std::vector<GmVec3> positions;
    std::vector<std::array<float, 4u>> colors;
    std::vector<std::array<std::uint32_t, 3u>> triangles;
    std::uint32_t field60 = 1u;
    std::array<float, 6u> fields64{{0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f}};

    struct Visual {
        std::vector<GxVertex> vertices;
        std::vector<std::uint16_t> indices;
        bool visible = false;
    };

    // Only well-formed, finite, ordered key data is admitted. The native
    // Update assumes valid array dimensions; do not read beyond bad archives.
    bool CanEvaluate() const;
    std::optional<Visual> Evaluate(float time) const;
    std::optional<GmBoxAligned> Bounds() const;
    // Install (00751890), including the generated shader's constructor state.
    static MaterialRenderDefinition Material();
};
