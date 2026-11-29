#include "format/effects/scene_fx_graph_gbx_reader.h"

#include <cstdint>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

#include "format/archive/tmnf_gbx_body_reader.h"

namespace {

using forevervalidator::effects::SceneFxGraph;
using forevervalidator::effects::SceneFxGraphReferenceClass;

void U32(std::vector<std::uint8_t> *bytes, std::uint32_t value) {
  for (unsigned shift = 0u; shift < 32u; shift += 8u) {
    bytes->push_back(static_cast<std::uint8_t>(value >> shift));
  }
}

void String(std::vector<std::uint8_t> *bytes, const std::string &value) {
  U32(bytes, static_cast<std::uint32_t>(value.size()));
  bytes->insert(bytes->end(), value.begin(), value.end());
}

struct FixtureNode {
  std::uint32_t archiveNode = 0u;
  std::uint32_t effectNode = 0u;
  std::vector<FixtureNode> inputs;
  std::uint32_t selected = 0u;
};

void NodeBody(std::vector<std::uint8_t> *bytes, const FixtureNode &node) {
  U32(bytes, 0x0a03a000u);
  U32(bytes, node.effectNode);
  U32(bytes, 0x0a03a001u);
  U32(bytes, 10u);
  U32(bytes, static_cast<std::uint32_t>(node.inputs.size()));
  for (const FixtureNode &input : node.inputs) {
    U32(bytes, input.archiveNode);
    U32(bytes, 0x0a03a000u);
    NodeBody(bytes, input);
  }
  U32(bytes, node.selected);
  U32(bytes, 0xfacade01u);
}

std::vector<std::uint8_t>
GraphGbx(const FixtureNode &root,
         const std::vector<std::pair<std::uint32_t, std::string>> &effects) {
  std::vector<std::uint8_t> bytes{'G', 'B', 'X', 6, 0, 'B', 'U', 'U', 'R'};
  U32(&bytes, 0x0a03a000u);
  U32(&bytes, 0u);
  U32(&bytes, static_cast<std::uint32_t>(effects.size() * 2u));
  U32(&bytes, static_cast<std::uint32_t>(effects.size()));
  U32(&bytes, 1u);
  U32(&bytes, 1u);
  String(&bytes, "SceneFx");
  U32(&bytes, 0u);
  for (const auto &[nodeIndex, name] : effects) {
    U32(&bytes, 1u);
    String(&bytes, name);
    U32(&bytes, nodeIndex);
    U32(&bytes, 0u);
    U32(&bytes, 1u);
  }
  NodeBody(&bytes, root);
  return bytes;
}

std::vector<std::uint8_t> DeepGraphGbx(std::uint32_t depth) {
  std::vector<std::uint8_t> bytes{'G', 'B', 'X', 6, 0, 'B', 'U', 'U', 'R'};
  U32(&bytes, 0x0a03a000u);
  U32(&bytes, 0u);
  U32(&bytes, depth + 1u);
  U32(&bytes, 1u);
  U32(&bytes, 1u);
  U32(&bytes, 1u);
  String(&bytes, "SceneFx");
  U32(&bytes, 0u);
  U32(&bytes, 1u);
  String(&bytes, "Unsupported.SceneFx.Gbx");
  U32(&bytes, 1u);
  U32(&bytes, 0u);
  U32(&bytes, 1u);
  for (std::uint32_t level = 0u; level < depth; ++level) {
    U32(&bytes, 0x0a03a000u);
    U32(&bytes, 1u);
    U32(&bytes, 0x0a03a001u);
    U32(&bytes, 10u);
    const bool hasChild = level + 1u < depth;
    U32(&bytes, hasChild ? 1u : 0u);
    if (hasChild) {
      U32(&bytes, level + 2u);
      U32(&bytes, 0x0a03a000u);
    }
  }
  for (std::uint32_t level = 0u; level < depth; ++level) {
    U32(&bytes, 0u);
    U32(&bytes, 0xfacade01u);
  }
  return bytes;
}

FixtureNode InstalledShape() {
  return {0u,
          1u,
          {{2u,
            3u,
            {{4u,
              5u,
              {{6u,
                7u,
                {{8u, 9u, {{10u, 11u, {}, 0u}, {12u, 13u, {}, 0u}}, 0u}},
                0u}},
              0u}},
            0u}},
          0u};
}

bool Check(bool value, const char *message) {
  if (!value) {
    std::cerr << message << '\n';
  }
  return value;
}

} // namespace

int main(int argc, char **argv) {
  using forevervalidator::effects::DecodeSceneFxGraphGbx;

  const std::vector<std::pair<std::uint32_t, std::string>> effects{
      {1u, "HeadTrack.SceneFx.Gbx"},     {3u, "SSAA.SceneFx.Gbx"},
      {5u, "Stereoscopy.SceneFx.Gbx"},   {7u, "Bloom.SceneFx.Gbx"},
      {9u, "Colors.SceneFx.Gbx"},        {11u, "DepthOfFieldMRT.SceneFx.Gbx"},
      {13u, "MotionBlurMRT.SceneFx.Gbx"}};
  const std::vector<SceneFxGraphReferenceClass> classes{
      {1u, 0x0a044000u}, {3u, 0x0a035000u}, {5u, 0x0a043000u},
      {7u, 0x0a03b000u}, {9u, 0x0a034000u}, {11u, 0x0a077000u},
      {13u, 0x0a078000u}};
  const std::vector<std::uint8_t> installed =
      GraphGbx(InstalledShape(), effects);
  SceneFxGraph graph;
  std::string error;
  bool okay = Check(DecodeSceneFxGraphGbx(installed.data(), installed.size(),
                                          classes, &graph, &error),
                    "installed SceneFx graph shape was rejected");
  const std::vector<std::uint32_t> expectedNodes{0u, 2u, 4u, 6u, 8u, 10u, 12u};
  okay &= Check(graph.rootArchiveNodeIndex == 0u &&
                    graph.nodes.size() == expectedNodes.size(),
                "SceneFx graph root/node count differs");
  for (std::size_t index = 0u; okay && index < expectedNodes.size(); ++index) {
    const auto &node = graph.nodes[index];
    okay &= Check(node.archiveNodeIndex == expectedNodes[index] &&
                      node.effectReferenceNodeIndex == index * 2u + 1u &&
                      node.effectClassId == classes[index].classId,
                  "SceneFx node/reference/class order differs");
  }
  okay &= Check(graph.nodes[4].inputArchiveNodeIndices ==
                        std::vector<std::uint32_t>({10u, 12u}) &&
                    graph.nodes[4].selectedInput == 0u &&
                    graph.nodes[4].effectDeclaredPath ==
                        "SceneFx\\Colors.SceneFx.Gbx",
                "SceneFx ordered inputs, selection, or declared path differ");

  const auto normalized =
      GraphGbx({0u, 1u, {{2u, 3u, {}, 0u}}, 9u},
               {{1u, "Root.SceneFx.Gbx"}, {3u, "Child.SceneFx.Gbx"}});
  SceneFxGraph normalizedGraph;
  okay &= Check(DecodeSceneFxGraphGbx(normalized.data(), normalized.size(),
                                      &normalizedGraph, &error) &&
                    normalizedGraph.nodes[0].archivedSelectedInput == 9u &&
                    normalizedGraph.nodes[0].selectedInput == 0u,
                "native out-of-range selected-input normalization differs");

  SceneFxGraph unchanged = graph;
  for (std::size_t size = 0u; size < installed.size(); ++size) {
    SceneFxGraph output = unchanged;
    if (DecodeSceneFxGraphGbx(installed.data(), size, classes, &output,
                              nullptr) ||
        output.nodes.size() != unchanged.nodes.size()) {
      std::cerr << "truncated SceneFx graph changed its output\n";
      return 1;
    }
  }

  std::vector<std::uint8_t> malformed = installed;
  std::uint32_t classId = 0u;
  GbxBodyReferenceTable references;
  if (!GbxBodyOffsetReader::TryParseWithReferences(
          malformed.data(), static_cast<std::uint32_t>(malformed.size()),
          &classId, &references)) {
    return 1;
  }
  const std::size_t body = references.bodyOffset;
  SceneFxGraph output = unchanged;
  auto alternateVersion = installed;
  alternateVersion[body + 12u] = 42u;
  okay &= Check(DecodeSceneFxGraphGbx(alternateVersion.data(),
                                      alternateVersion.size(), classes, &output,
                                      nullptr),
                "deprecated SceneFx buffer word was treated as a version");
  // Root input count is the fifth word of its body.
  for (std::size_t byte = 0u; byte < 4u; ++byte) {
    malformed[body + 16u + byte] = 0xffu;
  }
  okay &= Check(!DecodeSceneFxGraphGbx(malformed.data(), malformed.size(),
                                       classes, &output, nullptr) &&
                    output.nodes.size() == unchanged.nodes.size(),
                "malformed SceneFx input count was accepted");

  malformed = installed;
  // Root's first input node reference follows the count.
  malformed[body + 20u] = 1u;
  malformed[body + 21u] = 0u;
  malformed[body + 22u] = 0u;
  malformed[body + 23u] = 0u;
  okay &= Check(!DecodeSceneFxGraphGbx(malformed.data(), malformed.size(),
                                       classes, &output, nullptr),
                "external SceneFx node was accepted as an inline input");

  auto badClasses = classes;
  badClasses[0].archiveNodeIndex = 2u;
  okay &= Check(!DecodeSceneFxGraphGbx(installed.data(), installed.size(),
                                       badClasses, &output, nullptr),
                "class metadata for an internal node was accepted");
  badClasses = classes;
  badClasses.push_back(classes.front());
  okay &= Check(!DecodeSceneFxGraphGbx(installed.data(), installed.size(),
                                       badClasses, &output, nullptr),
                "duplicate SceneFx class metadata was accepted");

  constexpr std::uint32_t DeepNodeCount = 32768u;
  const std::vector<std::uint8_t> deepBytes = DeepGraphGbx(DeepNodeCount);
  SceneFxGraph deepGraph;
  okay &= Check(
      DecodeSceneFxGraphGbx(deepBytes.data(), deepBytes.size(), &deepGraph,
                            &error) &&
          deepGraph.nodes.size() == DeepNodeCount &&
          deepGraph.nodes.front().inputArchiveNodeIndices ==
              std::vector<std::uint32_t>({2u}) &&
          deepGraph.nodes.back().inputArchiveNodeIndices.empty(),
      "deep valid SceneFx GBX exhausted recursive decoding");
  if (argc == 2) {
    std::ifstream stream(argv[1], std::ios::binary);
    const std::vector<std::uint8_t> realBytes(
        std::istreambuf_iterator<char>(stream), {});
    SceneFxGraph realGraph;
    const bool realDecoded =
        stream.is_open() && !realBytes.empty() &&
        DecodeSceneFxGraphGbx(realBytes.data(), realBytes.size(), classes,
                              &realGraph, &error);
    if (!realDecoded) {
      std::cerr << "strict installed graph decode: " << error << '\n';
    } else if (realGraph.nodes.size() != 7u ||
               realGraph.nodes[4].inputArchiveNodeIndices !=
                   std::vector<std::uint32_t>({10u, 12u}) ||
               realGraph.nodes[4].selectedInput != 0u) {
      std::cerr << "strict installed graph nodes=" << realGraph.nodes.size();
      for (const auto &node : realGraph.nodes) {
        std::cerr << " [" << node.archiveNodeIndex << ':';
        for (const auto input : node.inputArchiveNodeIndices) {
          std::cerr << input << ',';
        }
        std::cerr << " sel=" << node.selectedInput << ']';
      }
      std::cerr << '\n';
    }
    okay &= Check(realDecoded && realGraph.nodes.size() == 7u &&
                      realGraph.nodes[4].inputArchiveNodeIndices ==
                          std::vector<std::uint32_t>({10u, 12u}) &&
                      realGraph.nodes[4].selectedInput == 0u,
                  "strict installed SceneFx graph fixture differs");
  }
  return okay ? 0 : 1;
}
