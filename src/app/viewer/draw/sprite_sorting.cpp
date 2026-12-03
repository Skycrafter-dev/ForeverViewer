#include "app/viewer/draw/sprite_sorting.h"

#include "app/viewer/cloud_composition.h"
#include "app/viewer/native_sprite_order.h"

#include <algorithm>
#include <atomic>
#include <numeric>

namespace foreverviewer {

namespace sandbox = forevervalidator::experimental;

namespace {

struct PendingIndices {
    const void *mesh = nullptr;
    vk::RingSpan span{};
    std::uint64_t frame = 0u;
};

PendingIndices &Pending() {
    thread_local PendingIndices pending{};
    return pending;
}

}  // namespace

std::uint64_t SortedSpriteIndices::NextFrame() {
    static std::atomic<std::uint64_t> next{0u};
    return next.fetch_add(1u, std::memory_order_relaxed) + 1u;
}

void SortedSpriteIndices::Set(const void *mesh, const vk::RingSpan &span, std::uint64_t frame) {
    Pending() = {mesh, span, frame};
}

void SortedSpriteIndices::Apply(const void *mesh, vk::VertexInputState &input, std::uint64_t frame) {
    auto &pending = Pending();
    if (pending.mesh != mesh) return;
    pending.mesh = nullptr;
    if (pending.frame != frame) return;
    input.indexBuffer = pending.span.buffer;
    input.indexOffset = pending.span.offset;
    input.indexType = VK_INDEX_TYPE_UINT32;
}

void SpriteSortKeys(const sandbox::PhysicsSandboxRenderMesh &sourceMesh,
                    const NativeVisualTransform::Pose &modelView, bool dynamicCloud,
                    std::vector<float> *keys) {
    const bool sortPoints = dynamicCloud || (sourceMesh.spriteFlags & 0x10u) != 0u;
    const std::size_t spriteCount = sourceMesh.indices.size() / 6u;
    const auto context = NativeSpriteOrder::Initialize(modelView);
    keys->resize(sortPoints ? spriteCount : 0u);
    for (std::size_t sprite = 0; sprite < keys->size(); ++sprite) {
        const auto &point = sourceMesh.vertices[sourceMesh.indices[sprite * 6u]].position;
        (*keys)[sprite] = NativeSpriteOrder::Key(context, {point.x, point.y, point.z});
    }
}

void UploadSortedSprites(vk::DrawState &ds, const void *mesh,
                         const sandbox::PhysicsSandboxRenderMesh &sourceMesh,
                         const float *keys, std::size_t keyCount, std::uint64_t frame) {
    const std::size_t spriteCount = sourceMesh.indices.size() / 6u;
    const bool sortPoints = keyCount != 0u;
    thread_local NativeSpriteOrder::RadixSort spriteOrder;
    const auto &order = spriteOrder.Sort(keys, keyCount);
    std::vector<std::uint32_t> sortedIndices;
    sortedIndices.reserve(sourceMesh.indices.size());
    for (std::size_t i = 0; i < spriteCount; ++i) {
        const auto sprite = sortPoints ? order[i] : i;
        const auto triangles = NativeCloudSpriteTriangleIndices(sourceMesh.indices[sprite * 6u]);
        sortedIndices.insert(sortedIndices.end(), triangles.begin(), triangles.end());
    }
    SortedSpriteIndices::Set(mesh, ds.Stream(sortedIndices.data(), sortedIndices.size() * sizeof(std::uint32_t), 4u),
                             frame);
}

void SortSpriteMesh(vk::DrawState &ds, const void *mesh,
                    const sandbox::PhysicsSandboxRenderMesh &sourceMesh,
                    const NativeVisualTransform::Pose &modelView, bool dynamicCloud, std::uint64_t frame) {
    thread_local std::vector<float> keys;
    SpriteSortKeys(sourceMesh, modelView, dynamicCloud, &keys);
    UploadSortedSprites(ds, mesh, sourceMesh, keys.data(), keys.size(), frame);
}

void SortLegacySpriteMesh(vk::DrawState &ds, const void *mesh, bool sprite,
                          const sandbox::PhysicsSandboxRenderMesh &sourceMesh,
                          const glm::mat4 &model, const glm::vec3 &forward, const glm::vec3 &cameraPosition,
                          std::uint64_t frame) {
    constexpr std::size_t IndicesPerSprite = 6u;
    if (!sprite || sourceMesh.indices.size() % IndicesPerSprite != 0u) return;
    const std::size_t spriteCount = sourceMesh.indices.size() / IndicesPerSprite;
    std::vector<std::size_t> order(spriteCount);
    std::iota(order.begin(), order.end(), 0u);
    std::vector<float> depths(spriteCount);
    for (std::size_t index = 0; index < spriteCount; ++index) {
        const std::uint32_t vertexIndex = sourceMesh.indices[index * IndicesPerSprite];
        const auto &center = sourceMesh.vertices[vertexIndex].position;
        const glm::vec3 world = glm::vec3(model * glm::vec4(center.x, center.y, center.z, 1.0f));
        depths[index] = glm::dot(world - cameraPosition, forward);
    }
    std::stable_sort(order.begin(), order.end(),
                     [&](std::size_t left, std::size_t right) { return depths[left] > depths[right]; });
    std::vector<std::uint32_t> sortedIndices;
    sortedIndices.reserve(sourceMesh.indices.size());
    for (const std::size_t index : order) {
        const auto triangles = NativeCloudSpriteTriangleIndices(sourceMesh.indices[index * IndicesPerSprite]);
        sortedIndices.insert(sortedIndices.end(), triangles.begin(), triangles.end());
    }
    SortedSpriteIndices::Set(mesh, ds.Stream(sortedIndices.data(), sortedIndices.size() * sizeof(std::uint32_t), 4u),
                             frame);
}

}  // namespace foreverviewer
