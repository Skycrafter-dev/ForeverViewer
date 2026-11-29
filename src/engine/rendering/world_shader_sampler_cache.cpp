#include "engine/rendering/world_shader_sampler_cache.h"
#include "format/materials/shader_node_archive_codec.h"

void CPlugShaderApply::SetAlphaCmpPass(u32 comparison, unsigned char reference) {
    archivedApplyFields_[0] = (archivedApplyFields_[0] & 0xf8c03fffu) |
        ((static_cast<u32>(reference) | ((comparison & 7u) << 10u)) << 14u);
    SetDirty(1, 1);
}

void CPlugShaderApply::SetApplyField2(u32 fields) {
    archivedApplyFields_[1] = fields;
    SetDirty(1, 1);
}

CPlugShaderApply *CWorldShaderSamplerCache::Get(CPlugShaderApply &replacement, u32 samplerIndex,
        CPlugShaderApply &source, u32 sourceLayer) {
    for (const auto &entry : entries_) {
        if (entry.replacement.Get() == &replacement && entry.samplerIndex == samplerIndex &&
            entry.source == &source && entry.sourceLayer == sourceLayer) return entry.specialized.Get();
    }
    if (replacement.GetLayer(samplerIndex) == nullptr || source.GetLayer(sourceLayer) == nullptr) return nullptr;
    entries_.emplace_back();
    auto &entry = entries_.back();
    entry.replacement = &replacement;
    entry.samplerIndex = samplerIndex;
    entry.source = &source;
    entry.sourceLayer = sourceLayer;
    auto duplicate = TmnfFormat::ShaderNodeArchiveCodec::Duplicate(replacement);
    if (duplicate == nullptr || duplicate->GetLayer(samplerIndex) == nullptr) {
        // Unsupported archive graphs fail explicitly, never alias the source.
        entries_.pop_back();
        return nullptr;
    }
    duplicate->GetLayer(samplerIndex)->CopyFromBitmapAddress(*source.GetLayer(sourceLayer));
    const auto fields = source.ApplyFields();
    const u32 comparison = (fields[0] >> 24u) & 7u;
    if (comparison != 6u) {
        if (state.overrideAlphaTest) duplicate->SetAlphaCmpPass(3u, state.alphaReference);
        else if ((state.renderFlags & 4u) != 0u && (fields[1] & 0x80u) != 0u) {
            duplicate->SetAlphaCmpPass(comparison, static_cast<unsigned char>(fields[1] >> 8u));
            duplicate->SetApplyField2(fields[1] ^ ((fields[1] ^ (fields[1] >> 16u)) & 0x7fu));
        } else duplicate->SetAlphaCmpPass(comparison, static_cast<unsigned char>(fields[0] >> 14u));
    }
    entry.specialized = duplicate.release();
    return entry.specialized.Get();
}
