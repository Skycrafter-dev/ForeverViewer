#include <cstdio>
#include <cstdlib>
#include "format/archive/system_archive_nod.h"
#include "format/materials/shader_node_archive_codec.h"
#include "engine/rendering/plug_bitmap.h"
#include <algorithm>
#include <atomic>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>

#include "engine/resources/plug_file.h"
#include "engine/resources/plug_file_text.h"
#include "engine/resources/plug_file_gpu.h"
#include "engine/core/func_shader.h"
#include "engine/physics/geometry/plug_surface.h"
#include "engine/rendering/plug_visual.h"
#include "engine/rendering/plug_material.h"
#include "engine/resources/system_fid.h"
#include "engine/resources/system_fid_file.h"
#include "engine/resources/system_fid_memory.h"
#include "engine/resources/system_engine.h"
#include "engine/resources/system_fid_parameter_types.h"
#include "engine/resources/system_file_name.h"
#include "format/archive/asset_type_archive_codec.h"
#include "format/archive/system_archive_node_codec.h"
#include "format/materials/bitmap_archive_codec.h"
#include "format/vertex_stream/vertex_stream_archive.h"
#include <new>
namespace {
std::atomic<u32> nextParametrizedFidId{0u};
}

CSystemArchiveNod::EngineScope::EngineScope(CSystemEngine &engine)
        : scope(engine) {}

CSystemArchiveNod::EngineScope::~EngineScope() = default;

CSystemArchiveNod::CSystemArchiveNod(void)
        : systemEngine(CSystemEngine::GetCurrent()) {
    SetMemoryArchive(true);
}

CSystemArchiveNod::~CSystemArchiveNod(void) = default;

CSystemArchiveNod::BodyNodeLifetime::~BodyNodeLifetime() { Clear(); }
bool CSystemArchiveNod::BodyNodeLifetime::Contains(const CMwNod *node) const {
    return std::find(children.begin(), children.end(), node) != children.end();
}
bool CSystemArchiveNod::BodyNodeLifetime::Claim(CMwNod &node) {
    if (Contains(&node)) return false;
    children.push_back(&node);
    node.MwAddDependant(this);
    return true;
}
void CSystemArchiveNod::BodyNodeLifetime::Clear() {
    for (auto *node : children) node->MwSubDependant(this);
    children.clear();
}
void CSystemArchiveNod::BodyNodeLifetime::MwIsKilled(CMwNod *node) {
    for (auto &reference : archive.bodyRefs) {
        if (reference.node == node) {
            reference.node = nullptr;
            reference.expired = true;
        }
    }
    children.erase(std::remove(children.begin(), children.end(), node), children.end());
}
void CSystemArchiveNod::BodyNodeLifetime::MwIsUnreferenced(CMwNod *node) {
    MwIsKilled(node);
    CMwNod::MwIsUnreferenced(node);
}
void CSystemArchiveNod::DoShaderChildAlias(CMwNod *&node) {
    const bool previous = readingShaderChildAlias;
    readingShaderChildAlias = true;
    try { DoNodPtr(node); }
    catch (...) { readingShaderChildAlias = previous; throw; }
    readingShaderChildAlias = previous;
}

CSystemArchiveNod::CSystemArchiveNod(CSystemFid *sourceFid, EArchive mode)
        : CSystemArchiveNod() {
    fid = sourceFid;
    archiveMode = mode;
}

void CSystemArchiveNod::ParametrizedFindOrAddFid(
        CSystemFid *sourceFid,
        CMwNod &node) {
    if (systemEngine == nullptr || sourceFid == nullptr) {
        throw std::logic_error("FID admission requires a System engine and source FID");
    }
    const auto &current = CSystemFidParameters::GetCurrentParameters();
    CSystemFid *selected = sourceFid;
    auto *file = dynamic_cast<CSystemFidFile *>(sourceFid);
    if (file != nullptr &&
        (file->ArchiveFlags() == 1u || file->ArchiveFlags() == 3u)) {
        selected = sourceFid->ParametrizedGetFid(current);
        const bool created = selected == nullptr;
        if (created) {
            auto *loadable = static_cast<CSystemFidFile *>(
                    sourceFid->ParametrizedGetLoadableFid());
            const u32 serial = nextParametrizedFidId.fetch_add(1u);
            const std::int64_t signedSerial = serial < 0x80000000u
                    ? serial : static_cast<std::int64_t>(serial) - 0x100000000LL;
            CFastStringInt name(loadable->FileName());
            name.Concat('?');
            name.Concat(CFastStringInt(std::to_string(signedSerial).c_str()).Param());
            selected = systemEngine->FindOrAddFidAt(sourceFid->Location(), name);
            selected->SetVirtualLoader(&CSystemFid::s_DefaultLoaderParametrized, 0u);
            selected->SetAssetType(sourceFid->GetAssetType());
        }
        collectedParameters = CSystemFidParameters::None;
        activeCollectedParameters = &collectedParameters;
        if (created) {
            selected->Parameters() = current;
            const AssetType type = sourceFid->GetAssetType();
            selected->Parameters().SimplifyForAudience(type == AssetType::Unknown
                    ? AnyAssetAudience() : AssetAudience(type));
            sourceFid->ParametrizedAddFid(selected);
        }
    } else {
        activeCollectedParameters = nullptr;
    }
    systemEngine->AddFidNod(&node, selected, selected->Parameters());
}

void CSystemArchiveNod::ParametrizedFinalization(
        CMwNod &node,
        const ParameterSetter &setParameter) {
    ParametrizedFinalization(node, activeCollectedParameters,
                            deferredFids, childFids, setParameter);
}

void CSystemArchiveNod::ParametrizedFinalization(
        CMwNod &node,
        CSystemFidParameters *&collectedParameters,
        CFastBuffer<CSystemFid *> &deferredFids,
        CFastBuffer<CSystemFid *> &childFids,
        const ParameterSetter &setParameter) {
    CSystemFid *const ownerFid = node.fid;
    if (ownerFid == nullptr) {
        throw std::invalid_argument("resource finalization requires a bound FID");
    }
    if (collectedParameters == nullptr) {
        ownerFid->Parameters() = CSystemFidParameters::None;
        return;
    }

    const auto &current = CSystemFidParameters::GetCurrentParameters();
    const AssetType ownerType = ownerFid->GetAssetType();
    if (ownerType == AssetType::Unknown) {
        throw std::logic_error("resource finalization requires decoded class metadata");
    }
    const AssetAudience audience(ownerType);
    for (const auto &parameter : current.parameters) {
        if (parameter->Category() != CSystemFidParameters::SParam::ECategory::Set ||
            parameter->IsDefault() != 0 ||
            parameter->MatchesAudience(audience) == 0) {
            continue;
        }
        collectedParameters->AddParam(*parameter);
        const auto &assignment =
                static_cast<const CSystemFidParameters::SParam_Set &>(*parameter);
        if (assignment.fid == ownerFid->ParametrizedGetLoadableFid()) {
            // The decoder must supply its reflected-property implementation;
            // dropping an unsupported assignment would corrupt cache identity.
            if (!setParameter) {
                throw std::logic_error("resource parameter reflection is unavailable");
            }
            setParameter(node, assignment.paramName, assignment.value);
        }
    }
    InternalApplyFidParameters(
            node, current, *collectedParameters, deferredFids, childFids);

    const auto exclusive = std::find_if(
            childFids.begin(), childFids.end(),
            [](CSystemFid *child) { return !child->Parameters().inclusive; });
    if (exclusive != childFids.end()) {
        std::iter_swap(childFids.begin(), exclusive);
    }
    for (CSystemFid *child : childFids) {
        // Native MergeForChildFid filters by the parent's class, not the child.
        collectedParameters->MergeForAudience(child->Parameters(), audience);
    }
    childFids.clear();
    if (!deferredFids.empty()) {
        collectedParameters->MergeForClassIds(current, deferredFids);
        deferredFids.clear();
    }
    if (!collectedParameters->inclusive) {
        collectedParameters->MergeForAudience(current, audience);
    }
    collectedParameters->SimplifyForAudience(audience);
    ownerFid->Parameters() = *collectedParameters;
    collectedParameters = nullptr;
}

void CSystemArchiveNod::InternalApplyFidParameters(
        CMwNod &node,
        const CSystemFidParameters &currentParameters,
        CSystemFidParameters &collectedParameters,
        CFastBuffer<CSystemFid *> &deferredFids,
        CFastBuffer<CSystemFid *> &childFids) {
    CFastBuffer<CMwNod::SManuallyLoadedFid> manuallyLoadedFids;
    node.ApplyFidParameters(
            &currentParameters, &collectedParameters, manuallyLoadedFids);
    for (const auto &report : manuallyLoadedFids) {
        if (report.skipChild == 0u &&
            std::find(childFids.begin(), childFids.end(), report.fid) ==
                    childFids.end()) {
            childFids.push_back(report.fid);
        }
        // Native keeps the actual child identity, but retires only the first
        // deferred occurrence of its loadable FID, replacing it by the last.
        CSystemFid *loadable = report.fid->ParametrizedGetLoadableFid();
        const auto found =
                std::find(deferredFids.begin(), deferredFids.end(), loadable);
        if (found != deferredFids.end()) {
            *found = deferredFids.back();
            deferredFids.Values().pop_back();
        }
    }
}

int CSystemArchiveNod::DoFidLoadRefs(
        EArchive loadMode,
        CClassicBuffer *buffer) {
    if (fid == nullptr) {
        return 0;
    }
    fid->ClearAssetType();
    archiveMode = loadMode;

    if (buffer != nullptr) {
        SetArchiveBuffer(buffer);
        const int ok = DoLoadAllRef();
        ClearArchiveBuffer();
        return ok != 0;
    }

    if (auto *memoryFid = dynamic_cast<CSystemFidMemory *>(fid)) {
        CClassicBufferMemory *memory = memoryFid->MemoryBuffer();
        if (memory == nullptr) {
            return 0;
        }
        SetArchiveBuffer(memory);
        const int ok = DoLoadAllRef();
        ClearArchiveBuffer();
        return ok != 0;
    }

    auto *loadableFid = dynamic_cast<CSystemFidFile *>(
            fid->ParametrizedGetLoadableFid());
    if (loadableFid == nullptr) {
        return 0;
    }
    const CFastStringInt &filename = loadableFid->FileName();
    if (CSystemFileName::IsExtensionGbx(filename) != 0) {
        CClassicBuffer *openedBuffer = fid->BufferOpen(
                CClassicBuffer::EMode::Read, true);
        if (openedBuffer == nullptr) {
            return 0;
        }
        SetArchiveBuffer(openedBuffer);
        const int ok = DoLoadAllRef();
        fid->BufferClose(openedBuffer);
        ClearArchiveBuffer();
        return ok;
    }

    fid->SetAssetType(CPlugFile::GetAssetTypeFromFid(loadableFid));
    return 1;
}

int CSystemArchiveNod::DoLoadAllRef(void) {
    SetWriting(false);
    if (DoLoadHeader() == 0) {
        return 0;
    }
    if (archiveMode == Archive_Header) {
        return 1;
    }
    return DoLoadRef();
}

int CSystemArchiveNod::DoLoadHeader(void) {
    unsigned char magic[3]{};
    unsigned char versionBytes[2]{};
    DoData(magic, sizeof(magic));
    if (!Good() || magic[0] != 'G' || magic[1] != 'B' || magic[2] != 'X') {
        return 0;
    }
    DoData(versionBytes, sizeof(versionBytes));
    const u32 version = static_cast<u32>(versionBytes[0]) |
            (static_cast<u32>(versionBytes[1]) << 8u);
    if (!Good() || version < 3u || version > 6u) {
        return 0;
    }
    return LoadCurrentHeader(version);
}

int CSystemArchiveNod::LoadCurrentHeader(unsigned long version) {
    if (fid == nullptr) {
        return 0;
    }
    archiveVersion = static_cast<u32>(version);
    unsigned char format = 0u;
    DoData(&format, 1u);
    if (!Good() || (format != 'B' && format != 'T')) {
        return 0;
    }
    SetTextMode(format == 'T');
    unsigned char compression = 0u;
    DoData(&compression, 1u);
    if (!Good() || (compression != 'C' && compression != 'U')) {
        return 0;
    }
    referencesCompressed = compression == 'C';
    DoData(&compression, 1u);
    if (!Good() || (compression != 'C' && compression != 'U')) {
        return 0;
    }
    bodyCompressed = compression == 'C';
    referenceArchive = false;
    if (version >= 4u) {
        unsigned char reference = 0u;
        DoData(&reference, 1u);
        if (!Good() || (reference != 'R' && reference != 'E')) {
            return 0;
        }
        referenceArchive = reference == 'R';
    }
    unsigned long classId = 0xffffffffu;
    ReadNatural(&classId, 1u, 1);
    if (!Good()) {
        return 0;
    }
    rootClassId = static_cast<u32>(classId);
    if (version < 6u) {
        fid->SetNoHeaderUserDatas();
    } else if (fid->ReadHeaderUserData(*this) == 0) {
        return 0;
    }
    unsigned long nodeCount = 0u;
    ReadNatural(&nodeCount, 1u, 0);
    if (!Good() || nodeCount > 50000u) {
        return 0;
    }
    if (nodeCount != 0u) {
        internalRefs.assign(nodeCount, CMwNodRef<CMwNod>{});
    }
    bodyNodeCount = static_cast<u32>(nodeCount);
    fid->SetAssetType(TmnfFormat::AssetTypeArchiveCodec::Decode(rootClassId));
    fid->archiveIsText = IsTextMode();
    fid->archiveBodyIsCompressed = bodyCompressed;
    return 1;
}

int CSystemArchiveNod::DoFindNod(
        CMwNod *&outNod,
        CSystemFid *sourceFid) {
    CSystemFid *canonical = systemEngine != nullptr
            ? systemEngine->FindFid(sourceFid) : nullptr;
    if (canonical == nullptr) {
        return 0;
    }
    CMwNod *node = canonical->GetNod(
            CSystemFidParameters::GetCurrentParameters());
    if (node == nullptr) {
        return 0;
    }
    outNod = node;
    return 1;
}

int CSystemArchiveNod::DoFidLoadFile(CMwNod *&outNod) {
    if (fid == nullptr) {
        outNod = nullptr;
        return 0;
    }
    if (DoFindNod(outNod, fid) != 0) {
        return 1;
    }
    outNod = nullptr;
    // FOREVERVIEWER_TRACE_ARCHIVE_LOAD (diagnostic): why a FID loads nothing.
    static const bool traceLoad = std::getenv("FOREVERVIEWER_TRACE_ARCHIVE_LOAD") != nullptr;
    auto *loadable = dynamic_cast<CSystemFidFile *>(
            fid->ParametrizedGetLoadableFid());
    if (loadable == nullptr) {
        if (traceLoad) std::fprintf(stderr, "archive-load: no loadable FID for the current parameters\n");
        return 0;
    }
    if (!CSystemFileName::IsExtensionGbx(loadable->FileName())) {
        if (systemEngine == nullptr) return 0;
        auto file = CPlugFile::CreateFromFid(dynamic_cast<CSystemFidFile *>(fid));
        if (file == nullptr) {
            if (traceLoad) {
                CFastString name;
                loadable->FileName().GetUtf8(name, 0);
                std::fprintf(stderr, "archive-load: no file class for %s\n", name.String());
            }
            return 0;
        }
        loadable->SetAssetType(TmnfFormat::AssetTypeArchiveCodec::Decode(
                CPlugFile::GetClassIdFromFileName(loadable->FileName())));
        // Native exposes the new pointer before admission/import (0041a639).
        outNod = file.get();
        try {
            ParametrizedFindOrAddFid(fid, *file);
            const int result = file->Import(fid);
            if (traceLoad && !result) {
                CFastString name;
                loadable->FileName().GetUtf8(name, 0);
                std::fprintf(stderr, "archive-load: import of %s failed\n", name.String());
            }
            ParametrizedFinalization(*file);
            // Registered files have no replacement-node fallback. Image
            // imports generate their checker in place; even a failed text
            // import retains its finalized cache identity (0041a659).
            file.release();
            return result;
        } catch (...) {
            outNod = nullptr;
            throw;
        }
    }
    CClassicBuffer *buffer = fid->BufferOpen(CClassicBuffer::EMode::Read, false);
    if (buffer == nullptr) {
        if (traceLoad) std::fprintf(stderr, "archive-load: buffer did not open\n");
        return 0;
    }
    const auto close = [this](CClassicBuffer *opened) {
        fid->BufferClose(opened);
        ClearArchiveBuffer();
    };
    std::unique_ptr<CClassicBuffer, decltype(close)> opened(buffer, close);
    SetArchiveBuffer(buffer);
    const int loaded = DoLoadAll(outNod);
    if (traceLoad && !loaded) std::fprintf(stderr, "archive-load: archive did not load\n");
    return loaded;
}

int CSystemArchiveNod::AddInternalRef(
        CMwNod *nod,
        unsigned long &outRefIndex,
        const char *contextName) {
    (void)contextName;
    for (u32 index = 0u; index < internalRefs.size(); ++index) {
        if (internalRefs[index].Get() == nod) {
            outRefIndex = index;
            return 0;
        }
    }
    outRefIndex = static_cast<unsigned long>(internalRefs.size());
    internalRefs.emplace_back(nod);
    return 1;
}

void CSystemArchiveNod::DoNodPtr(CMwNod *&nod) {
    const bool allowShaderChildAlias = std::exchange(readingShaderChildAlias, false);
    if (readingBody) {
        unsigned long index = 0xffffffffu;
        ReadNatural(&index, 1u, 0);
        nod = nullptr;
        if (!Good() || index == 0xffffffffu) return;
        if (index >= bodyRefs.size()) { Fail(); return; }
        BodyReference &reference = bodyRefs[index];
        if (reference.expired) { Fail(); return; }
        if (reference.node != nullptr) {
            if (shaderChildren.Contains(reference.node) && !allowShaderChildAlias) { Fail(); return; }
            // Typed resource bodies cannot form cycles. Reject a back-edge
            // before a temporary intrusive reference can delete an unfinished
            // zero-refcount ancestor on the malformed-input failure path.
            if ((dynamic_cast<CPlugVertexStream *>(reference.node) != nullptr ||
                 dynamic_cast<CPlugMaterial *>(reference.node) != nullptr ||
                 dynamic_cast<CPlugMaterialCustom *>(reference.node) != nullptr ||
                 dynamic_cast<CPlugFileText *>(reference.node) != nullptr ||
                 dynamic_cast<CPlugShaderPass *>(reference.node) != nullptr ||
                 dynamic_cast<CPlugBitmapSampler *>(reference.node) != nullptr ||
                 dynamic_cast<CPlugBitmap *>(reference.node) != nullptr ||
                 dynamic_cast<CPlugBitmapRender *>(reference.node) != nullptr ||
                 dynamic_cast<CPlugBitmapShader *>(reference.node) != nullptr ||
                 dynamic_cast<CPlugFileImg *>(reference.node) != nullptr ||
                 dynamic_cast<CPlugShader *>(reference.node) != nullptr ||
                 dynamic_cast<CFuncPlug *>(reference.node) != nullptr) &&
                std::any_of(bodyRefs.begin(), bodyRefs.end(),
                    [&reference](const BodyReference &entry) {
                        return entry.decoding && entry.node == reference.node;
                    })) {
                Fail();
                return;
            }
            nod = reference.node;
            return;
        }
        unsigned long classId = 0xffffffffu;
        ReadNatural(&classId, 1u, 1);
        if (!Good()) return;
        auto created = TmnfFormat::SystemArchiveNodeCodec::Create(classId);
        if (!created) {
            if (std::getenv("FOREVERVIEWER_TRACE_ARCHIVE_LOAD") != nullptr)
                std::fprintf(stderr, "archive-load: no codec for class %08lx\n", static_cast<unsigned long>(classId));
            Fail();
            return;
        }
        reference.node = created.get();
        reference.decoding = true;
        if (!TmnfFormat::SystemArchiveNodeCodec::ReadBody(
                    *this, *created, classId)) {
            reference.node = nullptr;
            Fail();
            return;
        }
        reference.decoding = false;
        // Embedded images/bitmaps are not native archive pins. Replacing the
        // final owner can delete them before the body finishes decoding.
        if (dynamic_cast<CPlugBitmap *>(created.get()) != nullptr ||
            dynamic_cast<CPlugBitmapRender *>(created.get()) != nullptr ||
            dynamic_cast<CPlugBitmapShader *>(created.get()) != nullptr ||
            dynamic_cast<CPlugFileImg *>(created.get()) != nullptr)
            bitmapNodes.Claim(*created);
        if (activeCollectedParameters != nullptr) {
            InternalApplyFidParameters(*created,
                    CSystemFidParameters::GetCurrentParameters(),
                    *activeCollectedParameters, deferredFids, childFids);
        }
        if (dynamic_cast<CPlugFileGPU *>(created.get()) != nullptr ||
            dynamic_cast<CFuncPlug *>(created.get()) != nullptr) {
            // A pass can replace a GPU; a function group retains children only
            // after all slots decode. Pin both through body success or failure.
            created->MwAddRef();
            reference.retained = true;
        }
        nod = created.release();
        return;
    }
    VertexStreamArchiveCodec::ArchiveReference(*this, nod, internalRefs);
}

int CSystemArchiveNod::Compare(
        CMwNod *leftNod,
        CMwNod *rightNod,
        int &isEqualOut) {
    isEqualOut = leftNod == rightNod ? 1 : 0;
    return 1;
}

int CSystemArchiveNod::Duplicate(CMwNod *&target, int branchSelector) {
    if (branchSelector != 0 || target == nullptr) {
        return 0;
    }
    try {
        if (auto *shader = dynamic_cast<CPlugShaderApply *>(target)) {
            auto duplicate = TmnfFormat::ShaderNodeArchiveCodec::Duplicate(*shader);
            if (duplicate == nullptr) return 0;
            target = duplicate.release();
            return 1;
        }
        if (auto *bitmap = dynamic_cast<CPlugBitmap *>(target)) {
            auto duplicate = TmnfFormat::BitmapArchiveCodec::Duplicate(*bitmap);
            if (duplicate == nullptr) return 0;
            target = duplicate.release();
            return 1;
        }
        if (auto *visual = dynamic_cast<CPlugVisual *>(target)) {
            std::unique_ptr<CPlugVisual> duplicate = visual->CloneVisual();
            if (duplicate != nullptr) {
                target = duplicate.release();
                return 1;
            }
        }
        if (auto *surface = dynamic_cast<CPlugSurface *>(target)) {
            std::unique_ptr<CPlugSurface> duplicate =
                    surface->CloneMeshSurface();
            if (duplicate != nullptr) {
                target = duplicate.release();
                return 1;
            }
        }
    } catch (const std::bad_alloc &) {
        return 0;
    }
    return 0;
}

int CSystemArchiveNod::DoLoadResource(
        unsigned long resourceId,
        CMwNod *&outNod) {
    outNod = nullptr;
    if (systemEngine == nullptr || resourceId > 0xfffffffful) return 0;
    const u32 id = static_cast<u32>(resourceId);
    if (auto *cached = systemEngine->GetResourceFromId(id)) {
        outNod = cached;
        return 1;
    }
    fid = systemEngine->GetFidFromResource(id);
    archiveMode = Archive_Default;
    return DoFidLoadFile(outNod);
}

int CSystemArchiveNod::LoadResource(
        unsigned long resourceId,
        CMwNod *&outNod) {
    CSystemArchiveNod archive;
    return archive.DoLoadResource(resourceId, outNod);
}

int CSystemArchiveNod::DoLoadFromFid(CMwNod *&outNod) {
    return DoFidLoadFile(outNod);
}

int CSystemArchiveNod::LoadFromFid(
        CMwNod *&outNod,
        CSystemFid *activeFid,
        EArchive mode) {
    CSystemArchiveNod archive;
    archive.fid = activeFid;
    archive.archiveMode = mode;
    return archive.DoLoadFromFid(outNod);
}

int CSystemFid::LoadNode(CMwNod *&outNode) {
    return CSystemArchiveNod::LoadFromFid(
            outNode,
            this,
            CSystemArchiveNod::Archive_Default);
}
