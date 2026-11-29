#include "format/archive/system_archive_nod.h"

#include "engine/rendering/plug_bitmap.h"
#include "engine/rendering/plug_shader.h"
#include "engine/resources/system_fid.h"
#include "engine/resources/plug_file_gpu.h"
#include "engine/core/func_shader.h"
#include "format/archive/system_archive_node_codec.h"

#include <algorithm>

namespace {
thread_local std::vector<const CMwNod *> loadingShaders;
}

bool CSystemArchiveNod::IsLoadingShader(const CMwNod *node) {
    return std::find(loadingShaders.begin(), loadingShaders.end(), node) != loadingShaders.end();
}

void CSystemArchiveNod::DoId(CMwId &id) {
    const bool good = IsWriting()
        ? TmnfFormat::CMwIdArchiveCodec::Write(*this, identifierState, id)
        : TmnfFormat::CMwIdArchiveCodec::Read(*this, identifierState, id);
    if (!good) Fail();
}

void CSystemArchiveNod::DoFid(CSystemFid *&reference) {
    reference = nullptr;
    if (!readingBody || IsWriting()) { Fail(); return; }
    unsigned long index = 0xffffffffu;
    ReadNatural(&index, 1u, 0);
    if (!Good() || index == 0xffffffffu) return;
    if (index >= bodyRefs.size() || !bodyRefs[index].isFid) {
        Fail();
        return;
    }
    auto *stored = static_cast<CSystemFid *>(bodyRefs[index].node);
    if (stored == nullptr) { Fail(); return; }
    reference = stored->ParametrizedGetLoadableFid();
}

int CSystemArchiveNod::DoLoadAll(CMwNod *&outNod) {
    outNod = nullptr;
    SetWriting(false);
    // Native's mode-3 raw-copy path has no root node, but DoLoadAll still
    // dereferences it during finalization. Use DoLoadAllRef + DoLoadBody for
    // that contract rather than reproduce the invalid full-load combination.
    if (systemEngine == nullptr || fid == nullptr ||
        archiveMode == static_cast<EArchive>(3u) || !DoLoadHeader()) return 0;
    auto root = TmnfFormat::SystemArchiveNodeCodec::Create(rootClassId);
    if (!root) { Fail(); return 0; }
    // Native cache admission precedes external loading. Do not let an unfinished
    // cached shader become an intrusive custom child through another archive.
    auto *shader = dynamic_cast<CPlugShader *>(root.get());
    if (shader != nullptr) loadingShaders.push_back(shader);
    const auto finishShader = [](void *) { loadingShaders.pop_back(); };
    std::unique_ptr<void, decltype(finishShader)> shaderScope(shader, finishShader);
    ParametrizedFindOrAddFid(fid, *root);
    if (!DoLoadRef()) return 0;
    CMwNod *bodyRoot = root.get();
    if ((static_cast<u32>(archiveMode) & 7u) != 0u &&
        !DoLoadBody(bodyRoot)) return 0;
    ParametrizedFinalization(*root);
    outNod = root.release();
    return 1;
}

int CSystemArchiveNod::DoLoadBody(CMwNod *&outNod) {
    CClassicBuffer *const outer = ArchiveBuffer();
    if (!Good() || IsWriting() || outer == nullptr || readingBody ||
        outer->GetCurOffset() > outer->GetActualSize()) {
        Fail();
        return 0;
    }
    bodySize = static_cast<u32>(outer->GetActualSize() - outer->GetCurOffset());
    if (archiveMode == static_cast<EArchive>(3u)) {
        outNod = nullptr;
        rawBodyBuffer = std::make_unique<CClassicBufferMemory>();
        if (rawBodyBuffer->WriteCopy(outer, bodySize) != bodySize) {
            rawBodyBuffer.reset();
            Fail();
            return 0;
        }
        rawBodyBuffer->Reset();
        return 1;
    }
    if (outNod == nullptr || bodyNodeCount == 0u) { Fail(); return 0; }
    std::unique_ptr<CClassicBufferMemory> uncompressed;
    if (bodyCompressed) {
        uncompressed.reset(outer->CreateUncompressedBlock());
        if (!uncompressed) { Fail(); return 0; }
        SetArchiveBuffer(uncompressed.get());
    }
    const auto restore = [this, outer, decoded = uncompressed.get()](void *) {
        // Native releases bitmap pins by internal slot, not table entry order.
        for (auto &reference : bodyRefs) {
            if (reference.retained) reference.node->MwRelease();
        }
        CClassicBuffer *current = ArchiveBuffer();
        if (current != outer && current != decoded) delete current;
        SetArchiveBuffer(outer);
        readingBody = false;
        shaderChildren.Clear();
        bitmapNodes.Clear();
        customShaderNodes.Clear();
        bodyRefs.clear();
    };
    std::unique_ptr<void, decltype(restore)> bodyScope(this, restore);
    bodyRefs.assign(bodyNodeCount, BodyReference{});
    identifierState = {};
    for (const auto &external : externalRefs) {
        if (external.nodeIndex == 0u || external.nodeIndex >= bodyRefs.size() ||
            external.fid == nullptr) { Fail(); return 0; }
        BodyReference &reference = bodyRefs[external.nodeIndex];
        if (reference.node != nullptr) { Fail(); return 0; }
        if (external.useFile) {
            reference = {external.fid, true};
        } else {
            reference.node = external.fid->LoadedNode();
            // GPU pins also protect replacements/failures until body teardown.
            if (auto *gpu = dynamic_cast<CPlugFileGPU *>(reference.node)) {
                gpu->MwAddRef();
                reference.retained = true;
            }
            if (auto *function = dynamic_cast<CFuncPlug *>(reference.node)) {
                function->MwAddRef();
                reference.retained = true;
            }
            // 00417b09 tests CPlugBitmap (09011000), not CPlugFile.
            if (auto *bitmap = dynamic_cast<CPlugBitmap *>(reference.node)) {
                bitmap->MwAddRef();
                reference.retained = true;
            }
        }
    }
    bodyRefs[0u].node = outNod;
    bodyRefs[0u].decoding = true;
    readingBody = true;
    const bool decoded = TmnfFormat::SystemArchiveNodeCodec::ReadBody(
            *this, *outNod, rootClassId);
    if (!decoded) Fail();
    return Good() ? 1 : 0;
}

u32 CSystemArchiveNod::BodySize(void) const { return bodySize; }

const CClassicBufferMemory *CSystemArchiveNod::RawBodyBuffer(void) const {
    return rawBodyBuffer.get();
}
