#pragma once

// The car as the crowd draws it: its parts' triangles in car space at
// levels of detail, cut into clusters.
//
// Levels: the finest (the car's own triangles), then the parts simplified
// (meshoptimizer: normals and texture coordinates weighed, borders kept) to
// growing error targets, each one's deviation from the finest measured (the
// largest distance of a vertex of either to the other's surface). A car
// draws at the coarsest level whose deviation projects below half a pixel.
// Every level's parts are cut into clusters of at most 128 triangles and
// 128 vertices; two clusters of a level are adjacent where their vertices
// meet (within a millimetre).

#include <glm/glm.hpp>

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace foreverviewer {

constexpr std::uint32_t CrowdLevels = 9u;
constexpr std::uint32_t CrowdClusterVertices = 128u, CrowdClusterTriangles = 128u;

// A part of the car: its vertices in car space (position, normal, texture
// coordinates: 8 floats each) and triangles (its own vertex indices).
struct CrowdPartSource {
    std::vector<float> vertices;
    std::vector<std::uint32_t> indices;
    // Whether its draws cull back faces (else they draw both); the vehicle
    // environment it draws in (0 both, 1 open air, 2 underground).
    bool cullBack = true;
    std::uint8_t environment = 0u;
    // Its group of animated parts (a wheel's: crowd_wheels.cpp), its number
    // + 1; 0: it moves with the car. An animated part hides nothing from
    // the rays (its group's box stands in).
    std::uint8_t group = 0u;
};

struct CrowdMesh {
    std::uint32_t levels = 0u;
    std::array<float, CrowdLevels> levelError{};
    std::array<std::uint64_t, CrowdLevels> levelTriangles{};
    // The words the kernels read (crowd_kernels.h): vertices (8 floats
    // each, all parts'), clusters (16 words), levels (first cluster and
    // count), parts (4 words: draw vertex offset, first command, commands,
    // cull | environment << 1 | group << 4), the clusters' vertex, triangle
    // and adjacency lists.
    std::vector<std::uint32_t> words;
    std::uint32_t clusterWord = 0u, levelWord = 0u, partWord = 0u, clusterCount = 0u;
    // The most clusters of one level.
    std::uint32_t levelSpan = 0u;
    // Per cluster, its triangles as its part's vertex indices (the draws'
    // index buffer), in cluster order.
    std::vector<std::uint32_t> drawIndices;
    // Per part: its first vertex in `words`' vertices, its commands (the
    // clusters of all its levels, consecutive), whether it culls back faces
    // and its environment (its word 3 in `words`' parts: cull | environment
    // << 1).
    struct Part {
        std::uint32_t firstVertex = 0u, vertexCount = 0u, firstCommand = 0u, commands = 0u;
        bool cullBack = true;
        std::uint8_t environment = 0u, group = 0u;
    };
    std::vector<Part> parts;
    // The car's box (car space).
    glm::vec3 boxCenter{0.0f}, boxHalf{0.0f};
    // The finest level for rays: positions (3 floats), triangles (vertex
    // indices), each triangle's cluster (its index within the level), in
    // classes of parts that cull alike and draw in the same environment
    // (animated parts left out); then, as a class of its own (`boxes`),
    // each group's box as 12 triangles, their cluster the group | 1 << 31.
    std::vector<float> positions;
    std::vector<std::uint32_t> rayTriangles, rayTriangleClusters;
    struct RayClass {
        bool cullBack = true;
        std::uint8_t environment = 0u;
        std::uint32_t first = 0u, count = 0u;
        bool boxes = false;
        // A group of animated parts' own class (its first part; -1: none),
        // its parts (one per cluster): their triangles at rest, their
        // cluster the group (0-based) | 1 << 31.
        std::int32_t animatedPart = -1;
        std::vector<std::uint32_t> parts;
    };
    std::vector<RayClass> rayClasses;
    // Transposed groups of 64 part-local triangles for crowd_caster_filter.h.
    struct SampleBlocks {
        std::uint32_t word = 0u, groups = 0u;
    };
    SampleBlocks clusterSamples;
    // The car as a shadow caster (crowd_shadows.cpp): its levels, each with
    // its deviation from the finest, its triangles and per part its
    // triangles in drawIndices (first index, index count). The shading
    // levels first (`shading`: the same triangles as their clusters), then
    // coarser ones of positions only (texture coordinates not kept).
    struct CasterLevel {
        float error = 0.0f;
        std::uint64_t triangles = 0u;
        bool shading = true;
        SampleBlocks samples;
        std::vector<std::array<std::uint32_t, 2>> ranges;
    };
    std::vector<CasterLevel> casterLevels;
};

bool BuildCrowdMesh(const std::vector<CrowdPartSource> &parts, CrowdMesh *mesh, std::string *error);

}  // namespace foreverviewer
