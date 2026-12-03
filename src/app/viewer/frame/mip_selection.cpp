#include "app/viewer/frame/mip_selection.h"

#include "app/viewer/native_world_frame_collection.h"
#include "app/viewer/render_diagnostics.h"
#include "app/viewer/renderer.h"
#include "app/viewer/standalone_lightmap_baker.h"
#include "engine/rendering/plug_tree_visual_mip_selection.h"

#include <algorithm>
#include <cstdlib>
#include <limits>

namespace foreverviewer {


void Renderer::SelectMipLevels(const FrameCamera &frameCamera, const FrameScheduler &scheduler,
                               MipSelection &mips) {
    mips.active.assign(scene_->mipSelectors.size(), 0u);
    mips.freshPackedAlphas.assign(scene_->mipSelectors.size(), 1.0f);
    // Selectors write their own entries in parallel: bytes, not bits.
    mips.hasFreshPackedAlpha.assign(scene_->mipSelectors.size(), 0u);
    freshPackedMipDepths_.assign(scene_->mipSelectors.size(), 0u);
    // The packed records and selectors of the scene's mips, the same from
    // frame to frame.
    if (mipPackedScene_ != scene_.get() || mipPackedRecords_.size() != scene_->mipSelectors.size()) {
        mipPackedScene_ = scene_.get();
        mipPackedRecords_.assign(scene_->mipSelectors.size(), nullptr);
        mipPackedSelectors_.assign(scene_->mipSelectors.size(), 0u);
        for (const auto &cell : worldMipRefreshCells_) {
            if (!cell.supported) continue;
            for (const auto &record : cell.records) {
                if (record.selectorIndex < mipPackedRecords_.size())
                    mipPackedRecords_[record.selectorIndex] = &record;
            }
        }
        for (const auto &object : scene_->vpackerObjects) {
            if (object.mipRecord &&
                object.mipSelectorIndex < mipPackedSelectors_.size()) {
                mipPackedSelectors_[object.mipSelectorIndex] = 1u;
            }
        }
        mipSourceRequirements_.clear();
        mipSourceRequirements_.reserve(scene_->instances.size());
        for (const auto &instance : scene_->instances)
            mipSourceRequirements_.push_back(instance.materialIndex < materialPreparedShaderRequirements_.size()
                    ? materialPreparedShaderRequirements_[instance.materialIndex] : std::nullopt);
        // The collection's resolved providers read them.
        worldBaseFrameCache_ = {};
    }
    mips.nearPlane = GmVec4{
            frameCamera.view[0][2], frameCamera.view[1][2], frameCamera.view[2][2],
            frameCamera.view[3][2] + frameCamera.nearDistance};
    mips.projectionFactor = frameCamera.frustum[4];
    const GmVec4 &mipNearPlane = mips.nearPlane;
    const float mipProjectionFactor = mips.projectionFactor;
    NativeVpackerMarkFreshMipSelectors(worldMipRefreshCells_,
                                       {mipNearPlane.x, mipNearPlane.y, mipNearPlane.z, mipNearPlane.w},
                                       mipProjectionFactor, treeMipScaleZ_, freshPackedMipDepths_);
    // The selectors of supported cells, which take their last level unless
    // fresh (made once per scene).
    if (mipCellSelectorsScene_ != scene_.get() || mipCellSelectors_.size() != scene_->mipSelectors.size()) {
        mipCellSelectorsScene_ = scene_.get();
        mipCellSelectors_.assign(scene_->mipSelectors.size(), 0u);
        for (const auto &cell : worldMipRefreshCells_) {
            if (!cell.supported) continue;
            for (const auto selectorIndex : cell.selectorIndices) {
                if (selectorIndex < mipCellSelectors_.size()) mipCellSelectors_[selectorIndex] = 1u;
            }
        }
    }
    const char *forcedMipLevel = RenderDiagnostics::Get().forceMipLevel;
    // Selectors are independent: they select in parallel.
    scheduler.Chunks(scene_->mipSelectors.size(), 512u, [&](std::size_t, std::size_t firstSelector,
                                                          std::size_t lastSelector) {
    for (std::size_t selectorIndex = firstSelector;
         selectorIndex < lastSelector; ++selectorIndex) {
        const auto &selector = scene_->mipSelectors[selectorIndex];
        const auto *packedRecord = mipPackedRecords_[selectorIndex];
        const std::size_t levelCount = selector.levelFarDistances.size();
        // CellCullAndRenderObjects dispatches physical low members of
        // supported cells on the broad all-low path without writing
        // selector state: their last level, but for those fresh.
        if (forcedMipLevel == nullptr && mipCellSelectors_[selectorIndex] != 0u &&
            freshPackedMipDepths_[selectorIndex] == 0u && levelCount != 0u) {
            mips.active[selectorIndex] = static_cast<std::uint32_t>(levelCount - 1u);
            continue;
        }
        if ((!selector.hasBounds && packedRecord == nullptr) || levelCount <= 1u) {
            continue;
        }
        float minimumDepth = std::numeric_limits<float>::max();
        if (packedRecord != nullptr) {
            // Physical AddTreeMip uses the aggregate last-level placement
            // box, not the selector's original all-level box.
            minimumDepth = PackedPlugTreeVisualMipMinimumDepth(
                    {packedRecord->center[0], packedRecord->center[1],
                     packedRecord->center[2]},
                    {packedRecord->halfExtents[0], packedRecord->halfExtents[1],
                     packedRecord->halfExtents[2]},
                    mipNearPlane);
        } else if (mipPackedSelectors_[selectorIndex] && selector.hasAlignedBounds) {
            minimumDepth = PackedPlugTreeVisualMipMinimumDepth(
                    {selector.boundsCenter.x, selector.boundsCenter.y,
                     selector.boundsCenter.z},
                    {selector.boundsHalfExtents.x, selector.boundsHalfExtents.y,
                     selector.boundsHalfExtents.z},
                    mipNearPlane);
        } else {
            for (unsigned corner = 0u; corner < 8u; ++corner) {
                const glm::vec4 cameraCorner = frameCamera.view * glm::vec4(
                        (corner & 1u) != 0u ? selector.boundsMax.x
                                            : selector.boundsMin.x,
                        (corner & 2u) != 0u ? selector.boundsMax.y
                                            : selector.boundsMin.y,
                        (corner & 4u) != 0u ? selector.boundsMax.z
                                            : selector.boundsMin.z,
                        1.0f);
                minimumDepth = std::min(minimumDepth, -cameraCorner.z);
            }
        }
        mips.active[selectorIndex] = SelectPlugTreeVisualMipLevel(
                selector.levelFarDistances, minimumDepth, treeMipScaleZ_,
                mipProjectionFactor);
        if (packedRecord != nullptr &&
            freshPackedMipDepths_[selectorIndex]) {
            // CellAreAllMipLow updates even a low-level selector after its
            // broad test fails. Preserve unsupported/stale cases separately.
            const float projectedDepth = minimumDepth * mipProjectionFactor;
            mips.freshPackedAlphas[selectorIndex] = PlugTreeVisualMipAlpha(
                    treeMipScaleZ_ * projectedDepth,
                    selector.levelFarDistances.front());
            mips.hasFreshPackedAlpha[selectorIndex] = 1u;
        }
        if (forcedMipLevel != nullptr) {
            mips.active[selectorIndex] = std::min<std::uint32_t>(
                    static_cast<std::uint32_t>(
                            std::strtoul(forcedMipLevel, nullptr, 10)),
                    static_cast<std::uint32_t>(levelCount - 1u));
        }
    }
    });
    mips.main = mips.active;
    if (worldMipRuntime_ && forcedMipLevel == nullptr) {
        const NativeWorldMipRefreshState state{0u,
                {mipNearPlane.x, mipNearPlane.y, mipNearPlane.z, mipNearPlane.w},
                mipProjectionFactor, treeMipScaleZ_};
        auto frame = CollectNativeWorldBaseFrame(*worldPlaneCullScene_, *worldMipRuntime_,
                {frameCamera.worldPlanes.begin(), frameCamera.worldPlanes.end()}, 0u, false, state, mipSourceRequirements_,
                worldBaseFrameCache_, [&](std::size_t count, const auto &job) {
                    scheduler.Chunks(count, 1u, [&](std::size_t, std::size_t first, std::size_t last) {
                        for (std::size_t at = first; at < last; ++at) job(at);
                    });
                });
        mips.mainFrame = std::move(frame.mips);
        mips.mainWorldDraws = std::move(frame.draws);
        for (std::size_t index = 0; index < mips.main.size(); ++index)
            if (worldMipRuntime_->registered[index]) mips.main[index] = mips.mainFrame->levels[index];
    }
}

}  // namespace foreverviewer
