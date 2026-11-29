#pragma once

#include <array>
#include <string_view>
#include <vector>
#include "engine/rendering/plug_vertex_declaration.h"

struct PlugGpuSemantic {
    std::uint32_t usage = 0u;
    std::uint32_t index = 0u;
};

// D3DDECLUSAGE names emitted by the legacy-bytecode signature scanner.
inline std::uint32_t PlugGpuSemanticUsage(std::string_view name) {
    constexpr std::array<std::string_view, 14> names{
        "POSITION", "BLENDWEIGHT", "BLENDINDICES", "NORMAL", "PSIZE", "TEXCOORD",
        "TANGENT", "BINORMAL", "TESSFACTOR", "POSITIONT", "COLOR", "FOG", "DEPTH", "SAMPLE"};
    for (std::size_t i = 0u; i < names.size(); ++i) if (name == names[i]) return static_cast<std::uint32_t>(i);
    return 0xffffffffu;
}

struct PlugGpuGeometry {
    // Vertex inputs use packed SPlugVDcls; all other signatures use semantic masks.
    std::uint32_t inputs = 0u;
    std::uint32_t outputs = 0u;
    std::uint32_t texCoordCount = 0u;
};

inline PlugGpuGeometry ReflectPlugGpuGeometry(bool vertex,
        const std::vector<PlugGpuSemantic> &inputs, const std::vector<PlugGpuSemantic> &outputs) {
    // UpdatePlugFromByteCode (008dc930), tables 00bbcf60/00bbd010/00d1a7b8.
    constexpr std::array<PlugGpuSemantic, 22> vertexInputs{{
        {0,0}, {0,1}, {9,0}, {1,0}, {2,0}, {3,0}, {3,1}, {4,0}, {10,0}, {10,1},
        {5,0}, {5,1}, {5,2}, {5,3}, {5,4}, {5,5}, {5,6}, {5,7}, {6,0}, {6,1}, {7,0}, {7,1}}};
    constexpr std::array<PlugGpuSemantic, 13> vertexPixel{{
        {10,0}, {10,1}, {11,0}, {0,0}, {4,0}, {5,0}, {5,1}, {5,2}, {5,3}, {5,4}, {5,5}, {5,6}, {5,7}}};
    constexpr std::array<PlugGpuSemantic, 5> pixelOutputs{{{10,0}, {10,1}, {10,2}, {10,3}, {12,0}}};
    const auto semanticMask = [](const auto &table, const auto &signature) {
        std::uint32_t mask = 0u;
        for (const auto &semantic : signature) {
            for (std::size_t i = 0u; i < table.size(); ++i) {
                if (semantic.usage == table[i].usage && semantic.index == table[i].index) {
                    mask |= 1u << i;
                    break;
                }
            }
        }
        return mask;
    };
    PlugGpuGeometry geometry;
    if (vertex) {
        for (const auto &semantic : inputs) {
            for (std::size_t i = 0u; i < vertexInputs.size(); ++i) {
                if (semantic.usage == vertexInputs[i].usage && semantic.index == vertexInputs[i].index) {
                    geometry.inputs |= PlugVDclDefaultMask(static_cast<EPlugVDcl>(i));
                    break;
                }
            }
        }
        geometry.outputs = semanticMask(vertexPixel, outputs);
        geometry.texCoordCount = PlugVDclsTexCoordCount(geometry.inputs);
    } else {
        geometry.inputs = semanticMask(vertexPixel, inputs);
        geometry.outputs = semanticMask(pixelOutputs, outputs);
    }
    // Native reports unknown/missing POSITION semantics but still publishes.
    return geometry;
}
