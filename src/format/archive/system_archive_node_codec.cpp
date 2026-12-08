#include "format/archive/system_archive_node_codec.h"

#include "engine/core/fast_string.h"
#include "engine/rendering/plug_vertex_stream.h"
#include "format/archive/archive_class_ids.h"
#include "format/archive/system_archive_nod.h"
#include "format/vertex_stream/vertex_stream_archive.h"
#include "format/materials/material_node_archive_codec.h"
#include "format/materials/material_archive_schema.h"
#include "format/materials/material_custom_node_archive_codec.h"
#include "format/materials/shader_node_archive_codec.h"
#include "format/materials/shader_pass_archive_codec.h"
#include "format/materials/function_shader_archive_codec.h"
#include "format/materials/bitmap_sampler_archive_codec.h"
#include "format/materials/bitmap_archive_codec.h"
#include "format/materials/bitmap_render_archive_codec.h"
#include "engine/core/classic_buffer.h"
#include "engine/resources/plug_file_gpu.h"

namespace TmnfFormat {
namespace {
constexpr u32 MwNodClassId = 0x01001000u;
constexpr u32 NodeArchiveEnd = 0xfacade01u;
constexpr u32 SkipMarker = 0x534b4950u;
}

std::unique_ptr<CMwNod> SystemArchiveNodeCodec::Create(u32 classId) {
    switch (classId) {
    case TMNF_CLASS_CPlugBitmap: return std::make_unique<CPlugBitmap>();
    case TMNF_CLASS_CPlugBitmapShader: return std::make_unique<CPlugBitmapShader>();
    case TMNF_CLASS_CPlugBitmapRenderWater: return std::make_unique<CPlugBitmapRenderWater>();
    case TMNF_CLASS_CPlugBitmapRenderCubeMap: return std::make_unique<CPlugBitmapRenderCubeMap>();
    case TMNF_CLASS_CPlugBitmapRenderCamera: return std::make_unique<CPlugBitmapRenderCamera>();
    case TMNF_CLASS_CPlugBitmapRenderHemisphere: return std::make_unique<CPlugBitmapRenderHemisphere>();
    case TMNF_CLASS_CPlugBitmapRenderLightOcc: return std::make_unique<CPlugBitmapRenderLightOcc>();
    case TMNF_CLASS_CPlugBitmapRenderLightFromMap: return std::make_unique<CPlugBitmapRenderLightFromMap>();
    case TMNF_CLASS_CPlugBitmapRenderSub: return std::make_unique<CPlugBitmapRenderSub>();
    case TMNF_CLASS_CPlugFileGen: return std::make_unique<CPlugFileGen>();
    case TMNF_CLASS_CPlugBitmapSampler: return std::make_unique<CPlugBitmapSampler>();
    case TMNF_CLASS_CPlugBitmapAddress: return std::make_unique<CPlugBitmapAddress>();
    case TMNF_CLASS_CPlugBitmapApply: return std::make_unique<CPlugBitmapApply>();
    case TMNF_CLASS_CFuncShaders: return std::make_unique<CFuncShaders>();
    case TMNF_CLASS_CFuncShaderLayerUV: return std::make_unique<CFuncShaderLayerUV>();
    case TMNF_CLASS_CPlugVertexStream: return std::make_unique<CPlugVertexStream>();
    case TMNF_CLASS_CPlugMaterial: return std::make_unique<CPlugMaterial>();
    case TMNF_CLASS_CPlugMaterialCustom: return std::make_unique<CPlugMaterialCustom>();
    case TMNF_CLASS_CPlugShaderApply: return std::make_unique<CPlugShaderApply>();
    case TMNF_CLASS_CPlugShaderPass: return std::make_unique<CPlugShaderPass>();
    case TMNF_CLASS_CPlugFileText: return std::make_unique<CPlugFileText>();
    case TMNF_CLASS_CPlugFileVHlsl:
    case TMNF_CLASS_CPlugFilePsh:
    case TMNF_CLASS_CPlugFilePHlsl: return CPlugFileGPU::Create(classId);
    default: return nullptr;
    }
}

bool SystemArchiveNodeCodec::ReadBody(
        CSystemArchiveNod &archive, CMwNod &node, u32 classId) {
    if (archive.IsWriting()) return false;
    if (classId == TMNF_CLASS_CPlugFileGen) {
        auto *image = dynamic_cast<CPlugFileGen *>(&node);
        if (image == nullptr || !image->Archive(archive)) return false;
        node.OnNodLoaded();
        return archive.Good();
    }
    if (classId == TMNF_CLASS_CPlugFileText || classId == TMNF_CLASS_CPlugFileVHlsl ||
        classId == TMNF_CLASS_CPlugFilePHlsl || classId == TMNF_CLASS_CPlugFilePsh) {
        auto *text = dynamic_cast<CPlugFileText *>(&node);
        auto *gpu = dynamic_cast<CPlugFileGPU *>(&node);
        if (text == nullptr || (classId != TMNF_CLASS_CPlugFileText &&
            (gpu == nullptr || gpu->ClassId() != classId))) return false;
        // CPlugFileText::Archive is one raw DoString, not a chunk facade and
        // not Import: retain controls/NULs and do not scan source declarations.
        archive.DoString(&text->text_, 1u);
        if (!archive.Good()) return false;
        node.OnNodLoaded();
        return true;
    }
    auto *stream = classId == TMNF_CLASS_CPlugVertexStream
            ? dynamic_cast<CPlugVertexStream *>(&node) : nullptr;
    auto *material = classId == TMNF_CLASS_CPlugMaterial
            ? dynamic_cast<CPlugMaterial *>(&node) : nullptr;
    auto *custom = classId == TMNF_CLASS_CPlugMaterialCustom
            ? dynamic_cast<CPlugMaterialCustom *>(&node) : nullptr;
    auto *shader = classId == TMNF_CLASS_CPlugShaderApply
            ? dynamic_cast<CPlugShaderApply *>(&node) : nullptr;
    auto *pass = classId == TMNF_CLASS_CPlugShaderPass
            ? dynamic_cast<CPlugShaderPass *>(&node) : nullptr;
    CFuncPlug *function = nullptr;
    if (classId == TMNF_CLASS_CFuncShaders) function = dynamic_cast<CFuncShaders *>(&node);
    if (classId == TMNF_CLASS_CFuncShaderLayerUV) function = dynamic_cast<CFuncShaderLayerUV *>(&node);
    CPlugBitmapSampler *sampler = nullptr;
    auto *bitmap = classId == TMNF_CLASS_CPlugBitmap ? dynamic_cast<CPlugBitmap *>(&node) : nullptr;
    auto *bitmapShader = classId == TMNF_CLASS_CPlugBitmapShader ? dynamic_cast<CPlugBitmapShader *>(&node) : nullptr;
    auto *render = dynamic_cast<CPlugBitmapRender *>(&node);
    if (render != nullptr && (render->GetMwClassId() != classId ||
        (classId != TMNF_CLASS_CPlugBitmapRender && classId != TMNF_CLASS_CPlugBitmapRenderWater &&
         classId != TMNF_CLASS_CPlugBitmapRenderCubeMap && classId != TMNF_CLASS_CPlugBitmapRenderCamera &&
         classId != TMNF_CLASS_CPlugBitmapRenderHemisphere && classId != TMNF_CLASS_CPlugBitmapRenderLightOcc &&
         classId != TMNF_CLASS_CPlugBitmapRenderLightFromMap && classId != TMNF_CLASS_CPlugBitmapRenderSub))) return false;
    if (classId == TMNF_CLASS_CPlugBitmapSampler) sampler = dynamic_cast<CPlugBitmapSampler *>(&node);
    if (classId == TMNF_CLASS_CPlugBitmapAddress) sampler = dynamic_cast<CPlugBitmapAddress *>(&node);
    if (classId == TMNF_CLASS_CPlugBitmapApply) sampler = dynamic_cast<CPlugBitmapApply *>(&node);
    if (stream == nullptr && material == nullptr && custom == nullptr && shader == nullptr &&
        pass == nullptr && function == nullptr && sampler == nullptr && bitmap == nullptr && bitmapShader == nullptr && render == nullptr) return false;
    while (archive.Good()) {
        unsigned long chunk = 0u;
        archive.ReadNatural(&chunk, 1u, 1);
        if (!archive.Good()) return false;
        if (chunk == NodeArchiveEnd) {
            if (bitmap != nullptr) return BitmapArchiveCodec::OnNodLoaded(archive, *bitmap);
            if (shader != nullptr) return ShaderNodeArchiveCodec::OnNodLoaded(archive, *shader);
            if (pass != nullptr) return ShaderPassArchiveCodec::OnNodLoaded(archive, *pass);
            node.OnNodLoaded();
            return true;
        }
        if (chunk == MwNodClassId) {
            CFastString ignoredDevName;
            archive.DoString(&ignoredDevName, 1u);
        } else if (bitmap != nullptr && BitmapArchiveCodec::IsChunk(chunk)) {
            if (!BitmapArchiveCodec::ArchiveChunk(archive, *bitmap, chunk)) return false;
        } else if (bitmapShader != nullptr && BitmapArchiveCodec::IsShaderChunk(chunk)) {
            if (!BitmapArchiveCodec::ArchiveShaderChunk(archive, *bitmapShader, chunk)) return false;
        } else if (render != nullptr && BitmapRenderArchiveCodec::IsChunk(*render, chunk)) {
            if (!BitmapRenderArchiveCodec::FramedChunk(archive, *render, chunk)) return false;
        } else if (stream != nullptr && chunk == TMNF_CLASS_CPlugVertexStream) {
            if (!VertexStreamArchiveCodec::Archive(archive, *stream)) return false;
        } else if (material != nullptr && IsMaterialArchiveChunk(chunk)) {
            if (!MaterialNodeArchiveCodec::ReadChunk(archive, *material, chunk)) return false;
        } else if (shader != nullptr && ShaderNodeArchiveCodec::IsChunk(chunk)) {
            if (!ShaderNodeArchiveCodec::ReadChunk(archive, *shader, chunk)) return false;
        } else if (pass != nullptr && ShaderPassArchiveCodec::IsChunk(chunk)) {
            if (!ShaderPassArchiveCodec::ReadChunk(archive, *pass, chunk)) return false;
        } else if (function != nullptr && FunctionShaderArchiveCodec::IsChunk(*function, chunk)) {
            if (!FunctionShaderArchiveCodec::ReadChunk(archive, *function, chunk)) return false;
        } else if (sampler != nullptr && BitmapSamplerArchiveCodec::IsChunk(*sampler, chunk)) {
            if (!BitmapSamplerArchiveCodec::ReadChunk(archive, *sampler, chunk)) return false;
        } else if (custom != nullptr && MaterialCustomNodeArchiveCodec::IsChunk(chunk)) {
            unsigned long size = 0u;
            const bool hasEnvelope = chunk == 0x0903a009u;
            if (hasEnvelope) {
                unsigned long marker = 0u;
                archive.ReadNatural(&marker, 1u, 0);
                archive.ReadNatural(&size, 1u, 0);
                if (!archive.Good() || marker != SkipMarker) return false;
            }
            const auto *buffer = archive.ArchiveBuffer();
            if (buffer == nullptr) return false;
            const auto start = buffer->GetCurOffset();
            if (!MaterialCustomNodeArchiveCodec::ReadChunk(archive, *custom, chunk)) return false;
            if (hasEnvelope && buffer->GetCurOffset() - start != size) return false;
        } else {
            // CMwNod::GetChunkInfo returns FACADE01 for an unknown chunk.
            // CMwNod::Archive only skips it when it carries a SKIP block.
            unsigned long marker = 0u, size = 0u;
            archive.ReadNatural(&marker, 1u, 0);
            if (!archive.Good() || marker != SkipMarker) return false;
            archive.ReadNatural(&size, 1u, 0);
            archive.SkipData(size);
        }
    }
    return false;
}

}  // namespace TmnfFormat
