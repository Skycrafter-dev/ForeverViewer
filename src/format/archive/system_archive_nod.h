#pragma once

#include "engine/core/engine_types.h"
#include <functional>
#include <vector>

#include "format/archive/classic_archive.h"
#include "format/archive/mw_id_archive_codec.h"
#include "engine/core/cmw_nod.h"
#include "engine/resources/system_engine.h"
#include "engine/resources/system_fid_parameters.h"
struct CSystemFid;
struct CSystemEngine;
struct CSystemFids;
struct CFastString;
struct CFastStringInt;
namespace TmnfFormat { struct ShaderNodeArchiveCodec; }

struct CSystemArchiveNod : CClassicArchive {
    // Portable host binding for the native main engine's System engine slot.
    class EngineScope {
    public:
        explicit EngineScope(CSystemEngine &engine);
        ~EngineScope();
        EngineScope(const EngineScope &) = delete;
        EngineScope &operator=(const EngineScope &) = delete;

    private:
        CSystemEngine::Scope scope;
    };

    using ParameterSetter = std::function<void(
            CMwNod &, const CFastString &, const CFastStringInt &)>;

    enum EArchive : u32 {
        Archive_Header = 1u,
        Archive_Default = 7u,
    };

    enum EVersion : u32 {
        Version_6 = 6u,
    };

    CSystemArchiveNod(void);
    CSystemArchiveNod(CSystemFid *sourceFid, EArchive mode);
    ~CSystemArchiveNod(void) override;
    void DoNodPtr(CMwNod *&nod) override;
    void DoFid(CSystemFid *&reference) override;
    void DoId(CMwId &id);
    int DoLoadAll(CMwNod *&outNod);
    int DoLoadBody(CMwNod *&outNod);
    int DoLoadAllRef(void);
    int DoLoadRef(void);
    struct ExternalReference {
        CSystemFid *fid = nullptr;
        u32 nodeIndex = 0u;
        u32 folderIndex = 0xffffffffu;
        bool useFile = false;
    };
    // Native memory archives encode foreign-drive locations as process-local
    // pointers. The portable equivalent requires this explicit, borrowed table;
    // ordinary GBX input must never resolve a serialized integer as a pointer.
    struct MemoryReferenceContext {
        std::vector<CSystemFids *> foreignLocations;
    };
    static bool WriteMemoryReferences(
            CClassicArchive &archive,
            const std::vector<ExternalReference> &references,
            MemoryReferenceContext *context = nullptr);
    void SetMemoryReferenceContext(const MemoryReferenceContext *context);
    const std::vector<ExternalReference> &ExternalReferences(void) const;
    u32 BodyOffset(void) const;
    u32 BodySize(void) const;
    const CClassicBufferMemory *RawBodyBuffer(void) const;
    int DoLoadHeader(void);
    int LoadCurrentHeader(unsigned long version);
    int DoFindNod(CMwNod *&outNod, CSystemFid *sourceFid);
    void ParametrizedFindOrAddFid(CSystemFid *sourceFid, CMwNod &node);
    void ParametrizedFinalization(
            CMwNod &node,
            const ParameterSetter &setParameter = {});
    int DoFidLoadFile(CMwNod *&outNod);
    int AddInternalRef(
            CMwNod *nod,
            unsigned long &outRefIndex,
            const char *contextName);
    int DoFidLoadRefs(EArchive loadMode, CClassicBuffer *buffer);
    int DoLoadFromFid(CMwNod *&outNod);
    int DoLoadResource(unsigned long resourceId, CMwNod *&outNod);
    static int LoadFromFid(
            CMwNod *&outNod,
            CSystemFid *fid,
            EArchive archiveMode);
    static int Compare(CMwNod *leftNod, CMwNod *rightNod, int &isEqualOut);
    static int Duplicate(CMwNod *&target, int branchSelector);
    static int LoadResource(unsigned long resourceId, CMwNod *&outNod);
    static void InternalApplyFidParameters(
            CMwNod &node,
            const CSystemFidParameters &currentParameters,
            CSystemFidParameters &collectedParameters,
            CFastBuffer<CSystemFid *> &deferredFids,
            CFastBuffer<CSystemFid *> &childFids);
    // The archive supplies decoded owner/known deferred classes. Reflected
    // SParam_Set writes require the decoder's property setter, when applicable.
    static void ParametrizedFinalization(
            CMwNod &node,
            CSystemFidParameters *&collectedParameters,
            CFastBuffer<CSystemFid *> &deferredFids,
            CFastBuffer<CSystemFid *> &childFids,
            const ParameterSetter &setParameter = {});

private:
    friend struct CSystemFid;
    friend struct TmnfFormat::ShaderNodeArchiveCodec;
    static bool IsLoadingShader(const CMwNod *node);

    std::vector<CMwNodRef<CMwNod>> internalRefs;
    // Full resource loads use native non-owning slots. The legacy standalone
    // vertex-stream reader/writer above retains its existing ownership model.
    struct BodyReference {
        CMwNod *node = nullptr;
        bool isFid = false;
        bool decoding = false;
        bool retained = false;
        bool expired = false;
    };
    std::vector<BodyReference> bodyRefs;
    // Shader arrays own children directly; bitmap/image references can also die
    // on replacement. Observe deaths without extending those native lifetimes.
    struct BodyNodeLifetime : CMwNod {
        explicit BodyNodeLifetime(CSystemArchiveNod &archive) : archive(archive) {}
        ~BodyNodeLifetime() override;
        void MwIsKilled(CMwNod *node) override;
        void MwIsUnreferenced(CMwNod *node) override;
        bool Contains(const CMwNod *node) const;
        bool Claim(CMwNod &node);
        void Clear();
        CSystemArchiveNod &archive;
        std::vector<CMwNod *> children;
    } shaderChildren{*this}, bitmapNodes{*this}, customShaderNodes{*this};
    void DoShaderChildAlias(CMwNod *&node);
    bool readingShaderChildAlias = false;
    TmnfFormat::ArchiveIdentifierState identifierState;
    u32 bodyNodeCount = 0u;
    bool readingBody = false;
    std::unique_ptr<CClassicBufferMemory> rawBodyBuffer;
    std::vector<ExternalReference> externalRefs;
    std::vector<std::unique_ptr<CSystemFid>> unresolvedFids;
    std::vector<CSystemFids *> externalLocations;
    const MemoryReferenceContext *memoryReferenceContext = nullptr;
    bool ReadExternalFolders(
            std::vector<std::unique_ptr<CSystemFids>> &folders,
            u32 &remaining, u32 depth);
    void InsertExternalLocations(
            CSystemFids &base,
            std::vector<std::unique_ptr<CSystemFids>> &folders);
    CSystemEngine *systemEngine = nullptr;
    CSystemFid *fid = nullptr;
    CSystemFidParameters collectedParameters;
    CSystemFidParameters *activeCollectedParameters = nullptr;
    CFastBuffer<CSystemFid *> deferredFids;
    CFastBuffer<CSystemFid *> childFids;
    EArchive archiveMode = Archive_Default;
    bool referencesCompressed = false;
    bool bodyCompressed = false;
    bool referenceArchive = false;
    u32 rootClassId = 0xffffffffu;
    u32 archiveVersion = Version_6;
    u32 bodyOffset = 0u;
    u32 bodySize = 0u;
};
