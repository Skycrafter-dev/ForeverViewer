#include "format/pack/block_info_catalog/blockinfo_leaves.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <utility>

#include "engine/rendering/plug_material.h"
#include "format/archive/tmnf_gbx_body_reader.h"
#include "format/materials/material_render_archive_decoder.h"
#include "format/pack/installed/plug_file_pack.h"

namespace {

constexpr u32 LeavesChunkWithCapacity = 0x0a05e003u;
constexpr u32 LeavesChunkWithoutCapacity = 0x0a05e002u;

u32 WordAt(const unsigned char *bytes, std::size_t offset) {
    u32 value = 0u;
    std::memcpy(&value, bytes + offset, sizeof value);
    return value;
}

float FloatAt(const unsigned char *bytes, std::size_t offset) {
    float value = 0.0f;
    std::memcpy(&value, bytes + offset, sizeof value);
    return value;
}

std::shared_ptr<const BlockInfoLeavesModel> Decode(
        const CPlugFilePack &pack, const std::string &managerPlainPath) {
    // The manager's plain path is relative to its pack's root folder.
    char selected[512]{};
    std::string plainPath = managerPlainPath;
    if (!pack.SelectedPathForPlainRef(plainPath.c_str(), selected, sizeof selected)) {
        plainPath = pack.PackName() + "\\" + managerPlainPath;
        if (!pack.SelectedPathForPlainRef(plainPath.c_str(), selected, sizeof selected)) return nullptr;
    }
    ByteBuffer bytes;
    if (!pack.ExtractPathWithStreamFeedbackStrict(selected, &bytes) || bytes.Empty() ||
        bytes.Size() > 0xffffffffu) return nullptr;
    const unsigned char *data = bytes.Data();
    const std::size_t size = bytes.Size();
    u32 classId = 0u;
    GbxBodyReferenceTable references;
    if (!GbxBodyOffsetReader::TryParseWithReferences(data, static_cast<u32>(size), &classId, &references))
        return nullptr;
    // The inline CSceneMobilLeaves follows the manager's and its own scene
    // object chunks: its last chunk carries the leaves' values.
    for (std::size_t at = references.bodyOffset; at + 8u <= size; ++at) {
        const u32 chunk = WordAt(data, at);
        if (chunk != LeavesChunkWithCapacity && chunk != LeavesChunkWithoutCapacity) continue;
        const bool capacity = chunk == LeavesChunkWithCapacity;
        const std::size_t valueCount = capacity ? 18u : 17u;
        if (at + 8u + valueCount * 4u > size) return nullptr;
        auto model = std::make_shared<BlockInfoLeavesModel>();
        model->managerPath = plainPath;
        const u32 shaderNode = WordAt(data, at + 4u);
        for (const auto &reference : references.externalReferences) {
            if (reference.nodeIndex != shaderNode) continue;
            std::string path;
            if (references.ResolvePlainPathForReference(plainPath, reference, &path)) model->shaderPath = path;
        }
        std::size_t v = at + 8u;
        const auto f = [&]() { const float value = FloatAt(data, v); v += 4u; return value; };
        const auto u = [&]() { const u32 value = WordAt(data, v); v += 4u; return value; };
        model->sizeMean = f();
        model->sizeSpread = f();
        model->leafCount = u();
        if (capacity) model->emitterCapacity = u();
        model->fallSpeedMean = f();
        model->fallSpeedSpread = f();
        model->spinRateA = f();
        model->spinRateB = f();
        model->swingRadiusMean = f();
        model->swingRadiusSpread = f();
        model->swingFrequencyMean = f();
        model->swingFrequencySpread = f();
        v += 3u * 4u;  // +88..+90: not read by the leaves
        model->lifetimeMs = f();
        model->radius = f();
        model->bend = f();
        if (model->leafCount > 100000u) return nullptr;
        if (!model->shaderPath.empty()) {
            if (auto render = DecodeShaderRenderArchive(pack, model->shaderPath.c_str())) {
                model->material = std::make_shared<CPlugMaterial>();
                model->material->SetReplayRenderDefinition(*render);
            }
        }
        if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr)
            std::fprintf(stderr, "leaves model %s shader=%s material=%d count=%u cap=%u life=%g radius=%g\n",
                         plainPath.c_str(), model->shaderPath.c_str(), model->material ? 1 : 0, model->leafCount,
                         model->emitterCapacity, model->lifetimeMs, model->radius);
        return model;
    }
    return nullptr;
}

}  // namespace

std::shared_ptr<const BlockInfoLeavesModel> DecodeBlockInfoLeavesManager(
        const CPlugFilePack &pack, const std::string &managerPlainPath) {
    static std::mutex mutex;
    static std::map<std::pair<const CPlugFilePack *, std::string>, std::shared_ptr<const BlockInfoLeavesModel>> cache;
    const auto key = std::make_pair(&pack, managerPlainPath);
    {
        std::lock_guard<std::mutex> lock(mutex);
        const auto found = cache.find(key);
        if (found != cache.end()) return found->second;
    }
    auto model = Decode(pack, managerPlainPath);
    std::lock_guard<std::mutex> lock(mutex);
    return cache.emplace(key, std::move(model)).first->second;
}
