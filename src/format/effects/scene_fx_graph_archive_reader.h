#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "format/effects/scene_fx_graph_gbx_reader.h"

struct CPlugFilePack;

namespace forevervalidator::effects {

struct SceneFxGraphArchiveReference {
    std::uint32_t archiveNodeIndex = 0u;
    std::uint32_t classId = 0u;
    std::string declaredPath;
    std::string resolvedPlainPath;
    std::string selectedPath;
};

struct SceneFxGraphArchive {
    std::string graphPlainPath;
    std::string graphSelectedPath;
    SceneFxGraph graph;
    std::vector<SceneFxGraphArchiveReference> effectReferences;
};

// The graph path is selected by the caller. Effect paths and class IDs are
// resolved from the graph reference table and installed-pack descriptors.
bool DecodeSceneFxGraphArchive(
        const CPlugFilePack &pack,
        std::string_view graphPlainPath,
        SceneFxGraphArchive *archive,
        std::string *error = nullptr);

} // namespace forevervalidator::effects
