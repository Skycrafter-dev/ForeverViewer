#ifndef FOREVERVALIDATOR_SCENE_FX_GRAPH_GBX_READER_H
#define FOREVERVALIDATOR_SCENE_FX_GRAPH_GBX_READER_H

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace forevervalidator::effects {

struct SceneFxGraphReferenceClass {
  std::uint32_t archiveNodeIndex = 0u;
  std::uint32_t classId = 0u;
};

struct SceneFxGraphNode {
  std::uint32_t archiveNodeIndex = 0u;
  std::uint32_t effectReferenceNodeIndex = 0u;
  std::string effectDeclaredPath;
  std::optional<std::uint32_t> effectClassId;
  std::vector<std::uint32_t> inputArchiveNodeIndices;
  std::uint32_t archivedSelectedInput = 0u;
  std::uint32_t selectedInput = 0u;
};

struct SceneFxGraph {
  std::uint32_t rootArchiveNodeIndex = 0u;
  std::vector<SceneFxGraphNode> nodes;
};

// External class IDs are pack-file metadata, not bytes in a GBX NodRef.
// Supplying them is optional and keyed by the reference-table node index.
bool DecodeSceneFxGraphGbx(
    const std::uint8_t *bytes, std::size_t byteCount,
    const std::vector<SceneFxGraphReferenceClass> &referenceClasses,
    SceneFxGraph *graph, std::string *error = nullptr);

inline bool DecodeSceneFxGraphGbx(const std::uint8_t *bytes,
                                  std::size_t byteCount, SceneFxGraph *graph,
                                  std::string *error = nullptr) {
  return DecodeSceneFxGraphGbx(bytes, byteCount, {}, graph, error);
}

} // namespace forevervalidator::effects

#endif
