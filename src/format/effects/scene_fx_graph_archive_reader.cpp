#include "format/effects/scene_fx_graph_archive_reader.h"

#include <array>
#include <limits>
#include <new>
#include <unordered_set>
#include <utility>

#include "format/archive/archive_class_ids.h"
#include "format/archive/tmnf_gbx_body_reader.h"
#include "format/pack/installed/plug_file_pack.h"

namespace forevervalidator::effects {
namespace {

void SetError(std::string *error, const char *message) {
    if (error != nullptr) {
        *error = message;
    }
}

const GbxBodyExternalReference *FindExternalReference(
        const GbxBodyReferenceTable &references,
        std::uint32_t archiveNodeIndex) {
    for (const GbxBodyExternalReference &reference :
         references.externalReferences) {
        if (reference.nodeIndex == archiveNodeIndex) {
            return &reference;
        }
    }
    return nullptr;
}

} // namespace

bool DecodeSceneFxGraphArchive(
        const CPlugFilePack &pack,
        std::string_view graphPlainPath,
        SceneFxGraphArchive *archive,
        std::string *error) {
    if (archive == nullptr || graphPlainPath.empty() ||
        graphPlainPath.find('\0') != std::string_view::npos ||
        graphPlainPath.size() > std::numeric_limits<std::uint32_t>::max()) {
        SetError(error, "invalid installed SceneFx graph input");
        return false;
    }

    SceneFxGraphArchive decoded;
    try {
        decoded.graphPlainPath.assign(graphPlainPath.data(),
                                      graphPlainPath.size());
    } catch (const std::bad_alloc &) {
        SetError(error, "installed SceneFx graph allocation failed");
        return false;
    }

    std::array<char, 2048> selectedPath{};
    ByteBuffer graphBytes;
    if (!pack.SelectedPathForPlainRef(decoded.graphPlainPath.c_str(),
                                      selectedPath.data(),
                                      selectedPath.size())) {
        SetError(error, "installed SceneFx graph is absent from the pack");
        return false;
    }
    if (!pack.ExtractPathWithStreamFeedbackStrict(selectedPath.data(),
                                                  &graphBytes) ||
        graphBytes.Empty() ||
        graphBytes.Size() > std::numeric_limits<std::uint32_t>::max()) {
        SetError(error, "installed SceneFx graph could not be extracted");
        return false;
    }
    try {
        decoded.graphSelectedPath = selectedPath.data();
    } catch (const std::bad_alloc &) {
        SetError(error, "installed SceneFx graph allocation failed");
        return false;
    }

    std::uint32_t graphClassId = 0u;
    GbxBodyReferenceTable references;
    if (!GbxBodyOffsetReader::TryParseWithReferences(
                graphBytes.Data(),
                static_cast<std::uint32_t>(graphBytes.Size()),
                &graphClassId, &references) ||
        graphClassId != TMNF_CLASS_CSceneFxNod) {
        SetError(error, "installed SceneFx graph reference table is malformed");
        return false;
    }

    SceneFxGraph unclassified;
    std::string decodeError;
    if (!DecodeSceneFxGraphGbx(graphBytes.Data(), graphBytes.Size(),
                               &unclassified, &decodeError)) {
        if (error != nullptr) {
            *error = decodeError;
        }
        return false;
    }

    std::vector<SceneFxGraphReferenceClass> referenceClasses;
    std::unordered_set<std::uint32_t> resolvedReferenceNodes;
    try {
        referenceClasses.reserve(unclassified.nodes.size());
        decoded.effectReferences.reserve(unclassified.nodes.size());
        resolvedReferenceNodes.reserve(unclassified.nodes.size());
        for (const SceneFxGraphNode &node : unclassified.nodes) {
            if (!resolvedReferenceNodes.insert(
                        node.effectReferenceNodeIndex).second) {
                continue;
            }
            const GbxBodyExternalReference *reference =
                    FindExternalReference(references,
                                          node.effectReferenceNodeIndex);
            SceneFxGraphArchiveReference resolved;
            resolved.archiveNodeIndex = node.effectReferenceNodeIndex;
            if (reference == nullptr || reference->IsResource() ||
                !references.PlainPathForReference(
                        *reference, &resolved.declaredPath) ||
                !references.ResolvePlainPathForReference(
                        decoded.graphPlainPath, *reference,
                        &resolved.resolvedPlainPath)) {
                SetError(error,
                         "SceneFx effect reference path could not be resolved");
                return false;
            }

            std::array<char, 2048> effectSelectedPath{};
            if (!pack.SelectedPathForPlainRef(
                        resolved.resolvedPlainPath.c_str(),
                        effectSelectedPath.data(),
                        effectSelectedPath.size())) {
                SetError(error,
                         "SceneFx effect reference is absent from the pack");
                return false;
            }
            const CPlugFileFidContainer_SFileDesc *descriptor =
                    pack.FindFileDescByPath(effectSelectedPath.data());
            if (descriptor == nullptr || descriptor->classId == 0u) {
                SetError(error,
                         "SceneFx effect reference has no class descriptor");
                return false;
            }
            resolved.classId = descriptor->classId;
            resolved.selectedPath = effectSelectedPath.data();
            referenceClasses.push_back(
                    {resolved.archiveNodeIndex, resolved.classId});
            decoded.effectReferences.push_back(std::move(resolved));
        }
    } catch (const std::bad_alloc &) {
        SetError(error, "installed SceneFx graph allocation failed");
        return false;
    }

    if (!DecodeSceneFxGraphGbx(graphBytes.Data(), graphBytes.Size(),
                               referenceClasses, &decoded.graph,
                               &decodeError)) {
        if (error != nullptr) {
            *error = decodeError;
        }
        return false;
    }

    *archive = std::move(decoded);
    if (error != nullptr) {
        error->clear();
    }
    return true;
}

} // namespace forevervalidator::effects
