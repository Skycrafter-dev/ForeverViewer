#include "format/effects/scene_fx_graph_gbx_reader.h"

#include <limits>
#include <new>
#include <unordered_map>
#include <utility>

#include "format/archive/archive_binary.h"
#include "format/archive/tmnf_gbx_body_reader.h"

namespace forevervalidator::effects {
namespace {

using TmnfFormat::ArchiveBinary::ReadU32LE;

constexpr std::uint32_t SceneFxNodeClass = 0x0a03a000u;
constexpr std::uint32_t EffectChunk = 0x0a03a000u;
constexpr std::uint32_t InputsChunk = 0x0a03a001u;
constexpr std::uint32_t Facade = 0xfacade01u;

void SetError(std::string *error, const char *message) {
  if (error != nullptr) {
    *error = message;
  }
}

class SceneFxGraphCursor {
public:
  SceneFxGraphCursor(
      const std::uint8_t *bytes, std::size_t byteCount,
      const GbxBodyReferenceTable &references,
      const std::vector<SceneFxGraphReferenceClass> &referenceClasses)
      : bytes_(bytes), byteCount_(byteCount), offset_(references.bodyOffset),
        references_(references), seen_(references.nodeCount + 1u, false) {
    for (const SceneFxGraphReferenceClass &referenceClass : referenceClasses) {
      referenceClasses_.emplace(referenceClass.archiveNodeIndex,
                                referenceClass.classId);
    }
  }

  bool Ready() const { return ready_; }
  bool AtEnd() const { return offset_ == byteCount_; }

  bool ParseRoot(SceneFxGraph *graph) {
    if (!ready_ || graph == nullptr || references_.nodeCount == 0u) {
      return false;
    }
    seen_[0u] = true;
    graph->rootArchiveNodeIndex = 0u;
    std::vector<NodeFrame> stack;
    NodeFrame root;
    if (!ParseNodeHeader(0u, graph, &root)) {
      return false;
    }
    stack.push_back(root);
    while (!stack.empty()) {
      NodeFrame &frame = stack.back();
      if (frame.nextInput < frame.inputCount) {
        std::uint32_t inputNodeIndex = 0u;
        if (!ReadU32(&inputNodeIndex) || inputNodeIndex == 0u ||
            inputNodeIndex == std::numeric_limits<std::uint32_t>::max() ||
            inputNodeIndex > references_.nodeCount ||
            references_.IsExternalNode(inputNodeIndex)) {
          return false;
        }
        graph->nodes[frame.nodePosition].inputArchiveNodeIndices.push_back(
            inputNodeIndex);
        ++frame.nextInput;
        if (!seen_[inputNodeIndex]) {
          std::uint32_t classIdWord = 0u;
          if (!ReadU32(&classIdWord) || classIdWord != SceneFxNodeClass) {
            return false;
          }
          seen_[inputNodeIndex] = true;
          NodeFrame child;
          if (!ParseNodeHeader(inputNodeIndex, graph, &child)) {
            return false;
          }
          stack.push_back(child);
        }
        continue;
      }

      std::uint32_t selectedInput = 0u;
      std::uint32_t chunk = 0u;
      if (!ReadU32(&selectedInput) || !ReadU32(&chunk) || chunk != Facade) {
        return false;
      }
      SceneFxGraphNode &node = graph->nodes[frame.nodePosition];
      node.archivedSelectedInput = selectedInput;
      node.selectedInput =
          selectedInput < frame.inputCount ? selectedInput : 0u;
      stack.pop_back();
    }
    return true;
  }

private:
  struct NodeFrame {
    std::size_t nodePosition = 0u;
    std::uint32_t inputCount = 0u;
    std::uint32_t nextInput = 0u;
  };

  bool ReadU32(std::uint32_t *value) {
    if (value == nullptr || offset_ > byteCount_ ||
        byteCount_ - offset_ < sizeof(*value)) {
      return false;
    }
    *value = ReadU32LE(bytes_ + offset_);
    offset_ += sizeof(*value);
    return true;
  }

  const GbxBodyExternalReference *
  ExternalReference(std::uint32_t nodeIndex) const {
    for (const GbxBodyExternalReference &reference :
         references_.externalReferences) {
      if (reference.nodeIndex == nodeIndex) {
        return &reference;
      }
    }
    return nullptr;
  }

  bool ParseNodeHeader(std::uint32_t archiveNodeIndex, SceneFxGraph *graph,
                       NodeFrame *frame) {
    if (frame == nullptr) {
      return false;
    }
    std::uint32_t chunk = 0u;
    std::uint32_t effectReferenceNodeIndex = 0u;
    if (!ReadU32(&chunk) || chunk != EffectChunk ||
        !ReadU32(&effectReferenceNodeIndex)) {
      return false;
    }
    const GbxBodyExternalReference *effectReference =
        ExternalReference(effectReferenceNodeIndex);
    if (effectReference == nullptr || effectReference->IsResource()) {
      return false;
    }

    SceneFxGraphNode node;
    node.archiveNodeIndex = archiveNodeIndex;
    node.effectReferenceNodeIndex = effectReferenceNodeIndex;
    if (!references_.PlainPathForReference(*effectReference,
                                           &node.effectDeclaredPath)) {
      return false;
    }
    const auto classId = referenceClasses_.find(effectReferenceNodeIndex);
    if (classId != referenceClasses_.end()) {
      node.effectClassId = classId->second;
    }

    std::uint32_t version = 0u;
    std::uint32_t inputCount = 0u;
    if (!ReadU32(&chunk) || chunk != InputsChunk || !ReadU32(&version) ||
        !ReadU32(&inputCount) || inputCount > references_.nodeCount) {
      return false;
    }
    // ArchiveFastBuffer initializes this deprecated word to 10 but native
    // consumes it without branching on its value.
    (void)version;
    try {
      node.inputArchiveNodeIndices.reserve(inputCount);
    } catch (const std::bad_alloc &) {
      return false;
    }

    const std::size_t nodePosition = graph->nodes.size();
    try {
      graph->nodes.push_back(std::move(node));
    } catch (const std::bad_alloc &) {
      return false;
    }

    frame->nodePosition = nodePosition;
    frame->inputCount = inputCount;
    frame->nextInput = 0u;
    return true;
  }

  const std::uint8_t *bytes_ = nullptr;
  std::size_t byteCount_ = 0u;
  std::size_t offset_ = 0u;
  const GbxBodyReferenceTable &references_;
  std::vector<bool> seen_;
  std::unordered_map<std::uint32_t, std::uint32_t> referenceClasses_;
  bool ready_ = true;
};

} // namespace

bool DecodeSceneFxGraphGbx(
    const std::uint8_t *bytes, std::size_t byteCount,
    const std::vector<SceneFxGraphReferenceClass> &referenceClasses,
    SceneFxGraph *graph, std::string *error) {
  if (bytes == nullptr || graph == nullptr ||
      byteCount > std::numeric_limits<std::uint32_t>::max()) {
    SetError(error, "invalid SceneFx graph GBX input");
    return false;
  }

  std::uint32_t classId = 0u;
  GbxBodyReferenceTable references;
  if (!GbxBodyOffsetReader::TryParseWithReferences(
          bytes, static_cast<std::uint32_t>(byteCount), &classId,
          &references) ||
      classId != SceneFxNodeClass) {
    SetError(error, "GBX is not a CSceneFxNod graph");
    return false;
  }
  for (const SceneFxGraphReferenceClass &referenceClass : referenceClasses) {
    if (referenceClass.classId == 0u ||
        !references.IsExternalNode(referenceClass.archiveNodeIndex)) {
      SetError(error, "SceneFx reference class does not name an external node");
      return false;
    }
    for (const SceneFxGraphReferenceClass &earlier : referenceClasses) {
      if (&earlier == &referenceClass) {
        break;
      }
      if (earlier.archiveNodeIndex == referenceClass.archiveNodeIndex) {
        SetError(error, "SceneFx reference class node is duplicated");
        return false;
      }
    }
  }

  SceneFxGraph decoded;
  try {
    decoded.nodes.reserve(references.nodeCount -
                          references.externalNodeIndices.size());
    SceneFxGraphCursor cursor(bytes, byteCount, references, referenceClasses);
    if (!cursor.Ready() || !cursor.ParseRoot(&decoded) || !cursor.AtEnd()) {
      SetError(error, "SceneFx graph body is malformed");
      return false;
    }
  } catch (const std::bad_alloc &) {
    SetError(error, "SceneFx graph allocation failed");
    return false;
  }
  if (decoded.nodes.size() + references.externalNodeIndices.size() !=
      references.nodeCount) {
    SetError(error, "SceneFx graph does not define every archive node");
    return false;
  }

  *graph = std::move(decoded);
  if (error != nullptr) {
    error->clear();
  }
  return true;
}

} // namespace forevervalidator::effects
