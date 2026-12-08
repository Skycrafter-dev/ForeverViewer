#include "format/materials/bitmap_archive_codec.h"
#include "format/materials/bitmap_render_archive_codec.h"
#include "format/materials/shader_node_archive_codec.h"
#include "format/materials/shader_pass_archive_codec.h"
#include "format/materials/bitmap_sampler_archive_codec.h"
#include "format/materials/function_shader_archive_codec.h"

#include <algorithm>
#include <stdexcept>
#include <typeinfo>
#include <unordered_map>

#include "engine/core/classic_buffer.h"
#include "engine/resources/system_fid_file.h"
#include "engine/resources/system_fid_memory.h"
#include "engine/resources/plug_file_gpu.h"
#include "format/archive/archive_class_ids.h"
#include "format/archive/system_archive_nod.h"

namespace TmnfFormat {
namespace {
constexpr u32 NodeEnd = 0xfacade01u;

u32 PlugGraphClass(const CMwNod &node) {
    if (typeid(node) == typeid(CPlugShaderApply)) return TMNF_CLASS_CPlugShaderApply;
    if (typeid(node) == typeid(CPlugShaderPass)) return TMNF_CLASS_CPlugShaderPass;
    if (typeid(node) == typeid(CPlugBitmapApply)) return TMNF_CLASS_CPlugBitmapApply;
    if (typeid(node) == typeid(CPlugBitmapAddress)) return TMNF_CLASS_CPlugBitmapAddress;
    if (typeid(node) == typeid(CPlugBitmapSampler)) return TMNF_CLASS_CPlugBitmapSampler;
    if (typeid(node) == typeid(CFuncShaders)) return TMNF_CLASS_CFuncShaders;
    if (typeid(node) == typeid(CFuncShaderLayerUV)) return TMNF_CLASS_CFuncShaderLayerUV;
    if (auto *gpu = dynamic_cast<const CPlugFileGPU *>(&node)) {
        const u32 id = gpu->ClassId();
        if (id == TMNF_CLASS_CPlugFileVHlsl || id == TMNF_CLASS_CPlugFilePHlsl || id == TMNF_CLASS_CPlugFilePsh) return id;
        return 0u;
    }
    if (typeid(node) == typeid(CPlugBitmap)) return TMNF_CLASS_CPlugBitmap;
    if (typeid(node) == typeid(CPlugFileGen)) return TMNF_CLASS_CPlugFileGen;
    if (typeid(node) == typeid(CPlugBitmapRender)) return TMNF_CLASS_CPlugBitmapRender;
    if (typeid(node) == typeid(CPlugBitmapRenderWater)) return TMNF_CLASS_CPlugBitmapRenderWater;
    if (typeid(node) == typeid(CPlugBitmapRenderCubeMap)) return TMNF_CLASS_CPlugBitmapRenderCubeMap;
    if (typeid(node) == typeid(CPlugBitmapRenderCamera)) return TMNF_CLASS_CPlugBitmapRenderCamera;
    if (typeid(node) == typeid(CPlugBitmapRenderHemisphere)) return TMNF_CLASS_CPlugBitmapRenderHemisphere;
    if (typeid(node) == typeid(CPlugBitmapRenderLightOcc)) return TMNF_CLASS_CPlugBitmapRenderLightOcc;
    if (typeid(node) == typeid(CPlugBitmapRenderLightFromMap)) return TMNF_CLASS_CPlugBitmapRenderLightFromMap;
    if (typeid(node) == typeid(CPlugBitmapRenderSub)) return TMNF_CLASS_CPlugBitmapRenderSub;
    return 0u;
}

struct PlugGraphWriter : CSystemArchiveNod {
    std::unordered_map<CMwNod *, u32> indices;
    std::vector<CMwNod *> ancestors;
    std::vector<CSystemArchiveNod::ExternalReference> externalRefs;
    bool requireRoundTrip;

    explicit PlugGraphWriter(bool roundTrip) : requireRoundTrip(roundTrip) {
        SetWriting(true);
        SetMemoryArchive(true);
    }

    void Natural(u32 value) {
        const unsigned long wire = value;
        WriteNatural(&wire, 1u, 0);
    }

    bool Validate(CMwNod &node, bool root = false) {
        if (ancestors.size() >= 128u ||
            std::find(ancestors.begin(), ancestors.end(), &node) != ancestors.end()) return false;
        // Flags-8 temporary saves suppress only the root FID. External nodes
        // need no inline codec; the reference loader resolves their own FIDs.
        if (!root && node.fid != nullptr)
            return dynamic_cast<CSystemFidFile *>(node.fid) != nullptr;
        const u32 classId = PlugGraphClass(node);
        if (classId == 0u) return false;
        if (auto *shader = dynamic_cast<CPlugShaderApply *>(&node)) {
            ancestors.push_back(&node);
            bool good = shader->GetFuncShader() == nullptr || Validate(*shader->GetFuncShader());
            const u32 passCount = ShaderNodeArchiveCodec::WritesPasses(*shader) ? shader->GetPassToRenderCount() : 0u;
            for (u32 i = 0u; i < passCount; ++i) {
                auto *pass = const_cast<CPlugShaderPass *>(shader->GetPassToRender(i));
                if (pass == nullptr || !Validate(*pass)) good = false;
            }
            for (u32 i = 0u; i < shader->GetBitmapAdrToRenderCount(); ++i) {
                auto *layer = shader->GetLayer(i);
                if (layer == nullptr || !Validate(*layer)) good = false;
            }
            for (u32 i = 0u; i < 6u; ++i) if (auto *custom = shader->CustomShader(i))
                if (!Validate(*custom)) good = false;
            ancestors.pop_back();
            return good;
        }
        if (auto *pass = dynamic_cast<CPlugShaderPass *>(&node)) {
            ancestors.push_back(&node);
            bool good = true;
            for (u32 i = 0u; i < 2u; ++i) if (auto *gpu = pass->FileGpu(i))
                if (!gpu->IsRuntimeGenerated() && !Validate(*gpu)) good = false;
            ancestors.pop_back();
            return good;
        }
        if (auto *sampler = dynamic_cast<CPlugBitmapSampler *>(&node)) {
            if (auto *address = dynamic_cast<CPlugBitmapAddress *>(sampler))
                if ((address->UvState() & 0xffu) >= 24u) return false;
            ancestors.push_back(&node);
            const bool good = sampler->Bitmap() == nullptr || Validate(*sampler->Bitmap());
            ancestors.pop_back();
            return good;
        }
        if (auto *group = dynamic_cast<CFuncShaders *>(&node)) {
            ancestors.push_back(&node);
            bool good = true;
            for (u32 i = 0u; i < group->Count(); ++i)
                if (group->At(i) != nullptr && !Validate(*group->At(i))) good = false;
            ancestors.pop_back();
            return good;
        }
        if (auto *uv = dynamic_cast<CFuncShaderLayerUV *>(&node)) {
            // Non-null animated bitmap copying is not qualified by the reader.
            return (uv->SignalFlags() & 0xffu) != 5u || FunctionShaderArchiveCodec::BitmapToCopy(*uv) == nullptr;
        }
        if (dynamic_cast<CPlugFileGPU *>(&node) != nullptr) return true;
        if (classId == TMNF_CLASS_CPlugFileGen) {
            auto &image = static_cast<CPlugFileGen &>(node);
            if (!requireRoundTrip || image.GeneratorKind() != 9u) return true;
            auto baseLevel = image.NativeLayout();
            baseLevel.flags = (baseLevel.flags & ~0xf8000u) | 0x8000u;
            u32 stored = 0u, loaded = 0u;
            // 00873710 stores only level zero; 008735f0 reads the regenerated
            // extent. A disagreement is not a safe native serialization clone.
            return baseLevel.ByteCount(true, &stored) &&
                    image.NativeLayout().ByteCount(true, &loaded) && stored == loaded;
        }
        if (classId == TMNF_CLASS_CPlugBitmapRender || classId == TMNF_CLASS_CPlugBitmapRenderWater ||
            classId == TMNF_CLASS_CPlugBitmapRenderCubeMap || classId == TMNF_CLASS_CPlugBitmapRenderCamera ||
            classId == TMNF_CLASS_CPlugBitmapRenderHemisphere || classId == TMNF_CLASS_CPlugBitmapRenderLightOcc ||
            classId == TMNF_CLASS_CPlugBitmapRenderSub) {
            // 00b0c340 registers the base with no MwNew callback.
            if (requireRoundTrip && classId == TMNF_CLASS_CPlugBitmapRender) return false;
            ancestors.push_back(&node);
            const auto refs = BitmapRenderArchiveCodec::References(static_cast<CPlugBitmapRender &>(node));
            bool good = true;
            // Water chunk 07 is read-only; those runtime references are not cloned.
            const std::size_t count = classId == TMNF_CLASS_CPlugBitmapRenderCubeMap ||
                    classId == TMNF_CLASS_CPlugBitmapRenderLightOcc || classId == TMNF_CLASS_CPlugBitmapRenderSub ? 3u : 2u;
            for (std::size_t i = 0u; i < count; ++i) if (refs[i] != nullptr && !Validate(*refs[i])) good = false;
            ancestors.pop_back();
            return good;
        }
        if (classId != TMNF_CLASS_CPlugBitmap) return false;
        auto &bitmap = static_cast<CPlugBitmap &>(node);
        ancestors.push_back(&node);
        bool good = bitmap.Image() != nullptr ? Validate(*bitmap.Image()) : !requireRoundTrip;
        if (bitmap.RenderPayload() != nullptr && !Validate(*bitmap.RenderPayload())) good = false;
        if (auto *shader = bitmap.ShaderPayload()) {
            if (shader->ShaderFid() != nullptr &&
                dynamic_cast<CSystemFidFile *>(shader->ShaderFid()) == nullptr) good = false;
            if (shader->BitmapToSwap() != nullptr && !Validate(*shader->BitmapToSwap())) good = false;
        }
        ancestors.pop_back();
        return good;
    }

    void Body(CMwNod &node) {
        if (!Good()) return;
        if (auto *shader = dynamic_cast<CPlugShaderApply *>(&node)) {
            for (u32 chunk : {0x0900200eu, 0x09002016u, 0x09004003u, 0x09026002u, 0x09026004u, 0x09026008u}) {
                Natural(chunk);
                if (!ShaderNodeArchiveCodec::WriteChunk(*this, *shader, chunk)) { Fail(); return; }
            }
            Natural(NodeEnd); return;
        }
        if (auto *pass = dynamic_cast<CPlugShaderPass *>(&node)) {
            for (u32 chunk : {0x09067006u, 0x09067007u, 0x0906700au}) {
                Natural(chunk);
                if (!ShaderPassArchiveCodec::WriteChunk(*this, *pass, chunk)) { Fail(); return; }
            }
            Natural(NodeEnd); return;
        }
        if (auto *sampler = dynamic_cast<CPlugBitmapSampler *>(&node)) {
            std::vector<u32> chunks{TMNF_CLASS_CPlugBitmapSampler + 8u};
            if (dynamic_cast<CPlugBitmapAddress *>(sampler) != nullptr) {
                chunks.push_back(TMNF_CLASS_CPlugBitmapAddress + 7u);
                chunks.push_back(TMNF_CLASS_CPlugBitmapAddress + 9u);
            }
            if (dynamic_cast<CPlugBitmapApply *>(sampler) != nullptr) chunks.push_back(TMNF_CLASS_CPlugBitmapApply + 4u);
            for (u32 chunk : chunks) {
                Natural(chunk);
                if (!BitmapSamplerArchiveCodec::WriteChunk(*this, *sampler, chunk)) { Fail(); return; }
            }
            Natural(NodeEnd); return;
        }
        if (auto *function = dynamic_cast<CFuncPlug *>(&node)) {
            for (u32 chunk : FunctionShaderArchiveCodec::CurrentChunks(*function)) {
                Natural(chunk);
                if (!FunctionShaderArchiveCodec::WriteChunk(*this, *function, chunk)) { Fail(); return; }
            }
            Natural(NodeEnd); return;
        }
        if (auto *gpu = dynamic_cast<CPlugFileGPU *>(&node)) {
            auto source = gpu->Text();
            DoString(&source, 1u); return;
        }
        if (auto *image = dynamic_cast<CPlugFileGen *>(&node)) {
            if (!image->Archive(*this)) Fail();
            return;
        }
        if (auto *render = dynamic_cast<CPlugBitmapRender *>(&node)) {
            for (u32 chunk : BitmapRenderArchiveCodec::CurrentChunks(*render)) {
                Natural(chunk);
                if (!BitmapRenderArchiveCodec::FramedChunk(*this, *render, chunk)) { Fail(); return; }
            }
            Natural(NodeEnd);
            return;
        }
        auto &bitmap = static_cast<CPlugBitmap &>(node);
        // 00924120 emits current writable chunks in GetChunkId order. Chunk
        // 23 has flags 7 and is excluded for a memory archive (mask 4).
        constexpr u32 chunks[]{0x19u, 0x1cu, 0x1eu, 0x20u, 0x22u, 0x24u};
        for (u32 chunk : chunks) {
            Natural(TMNF_CLASS_CPlugBitmap + chunk);
            if (!BitmapArchiveCodec::ArchiveChunk(*this, bitmap, TMNF_CLASS_CPlugBitmap + chunk)) {
                Fail();
                return;
            }
        }
        Natural(NodeEnd);
    }

    void DoNodPtr(CMwNod *&node) override {
        if (!Good()) return;
        if (node == nullptr) { Natural(0xffffffffu); return; }
        const auto found = indices.find(node);
        if (found != indices.end()) { Natural(found->second); return; }
        if (indices.size() >= 50000u) { Fail(); return; }
        const u32 index = static_cast<u32>(indices.size());
        indices.emplace(node, index);
        Natural(index);
        if (node->fid != nullptr) {
            externalRefs.push_back({node->fid, index, 0xffffffffu, false});
            return;
        }
        Natural(PlugGraphClass(*node));
        Body(*node);
    }

    void DoFid(CSystemFid *&fid) override {
        if (!Good()) return;
        if (fid == nullptr) { Natural(0xffffffffu); return; }
        const auto found = indices.find(fid);
        if (found != indices.end()) { Natural(found->second); return; }
        if (indices.size() >= 50000u) { Fail(); return; }
        const u32 index = static_cast<u32>(indices.size());
        indices.emplace(fid, index);
        Natural(index);
        externalRefs.push_back({fid, index, 0xffffffffu, true});
    }
};

bool WriteGraph(CClassicBufferMemory &buffer, CMwNod &root, bool roundTrip,
                CSystemArchiveNod::MemoryReferenceContext *context = nullptr) {
    PlugGraphWriter archive(roundTrip);
    if (!archive.Validate(root, true)) return false;
    CClassicBufferMemory body;
    archive.SetArchiveBuffer(&body);
    archive.indices.emplace(&root, 0u);
    archive.Body(root);
    if (!archive.Good()) return false;
    CClassicBufferMemory output;
    archive.SetArchiveBuffer(&output);
    constexpr unsigned char header[]{'G', 'B', 'X', 6u, 0u, 'B', 'U', 'U', 'R'};
    archive.WriteData(header, sizeof(header));
    archive.Natural(PlugGraphClass(root));
    archive.Natural(0u);  // Temporary saves omit header user data.
    archive.Natural(static_cast<u32>(archive.indices.size()));
    if (!CSystemArchiveNod::WriteMemoryReferences(archive, archive.externalRefs, context)) return false;
    archive.WriteData(body.Data(), body.GetActualSize());
    if (!archive.Good()) return false;
    buffer = std::move(output);
    return true;
}
}

bool BitmapArchiveCodec::WriteMemory(CClassicBufferMemory &buffer, CPlugBitmap &bitmap) {
    try { return WriteGraph(buffer, bitmap, false); }
    catch (const std::bad_alloc &) { return false; }
    catch (const std::length_error &) { return false; }
}

std::unique_ptr<CPlugBitmap> BitmapArchiveCodec::Duplicate(CPlugBitmap &bitmap) {
    try {
        CClassicBufferMemory buffer;
        CSystemArchiveNod::MemoryReferenceContext context;
        if (!WriteGraph(buffer, bitmap, true, &context)) return nullptr;
        buffer.Reset();
        CSystemFidMemory temporary;
        CSystemArchiveNod archive(&temporary, CSystemArchiveNod::Archive_Default);
        archive.SetMemoryReferenceContext(&context);
        archive.SetArchiveBuffer(&buffer);
        if (!archive.DoLoadHeader() || !archive.DoLoadRef()) return nullptr;
        auto duplicate = std::make_unique<CPlugBitmap>();
        CMwNod *root = duplicate.get();
        if (!archive.DoLoadBody(root) || buffer.GetCurOffset() != buffer.GetActualSize()) return nullptr;
        return duplicate;
    } catch (const std::bad_alloc &) { return nullptr; }
    catch (const std::length_error &) { return nullptr; }
}

bool ShaderNodeArchiveCodec::WriteMemory(CClassicBufferMemory &buffer, CPlugShaderApply &shader) {
    try { return WriteGraph(buffer, shader, false); }
    catch (const std::bad_alloc &) { return false; }
    catch (const std::length_error &) { return false; }
}

std::unique_ptr<CPlugShaderApply> ShaderNodeArchiveCodec::Duplicate(CPlugShaderApply &shader) {
    try {
        CClassicBufferMemory buffer;
        CSystemArchiveNod::MemoryReferenceContext context;
        if (!WriteGraph(buffer, shader, true, &context)) return nullptr;
        buffer.Reset();
        CSystemFidMemory temporary;
        CSystemArchiveNod archive(&temporary, CSystemArchiveNod::Archive_Default);
        archive.SetMemoryReferenceContext(&context);
        archive.SetArchiveBuffer(&buffer);
        if (!archive.DoLoadHeader() || !archive.DoLoadRef()) return nullptr;
        auto duplicate = std::make_unique<CPlugShaderApply>();
        CMwNod *root = duplicate.get();
        if (!archive.DoLoadBody(root) || buffer.GetCurOffset() != buffer.GetActualSize()) return nullptr;
        return duplicate;
    } catch (const std::bad_alloc &) { return nullptr; }
    catch (const std::length_error &) { return nullptr; }
}
}  // namespace TmnfFormat
