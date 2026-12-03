#include "app/viewer/standalone_lightmap_baker.h"

#include "app/viewer/lightmap/bake_internal.h"

namespace foreverviewer {
using namespace lightmap_bake;

std::vector<std::array<float, 4u>> BuildPreLightMappings(
        const sandbox::PhysicsSandboxRenderScene &scene,
        std::uint32_t atlasSize) {
    struct Group {
        std::vector<std::size_t> instanceIndices;
        std::string key;
        std::string blockName;
        std::string descriptorPath;
        std::string sceneObjectId;
        sandbox::PhysicsSandboxScenePurpose purpose =
                sandbox::PhysicsSandboxScenePurpose::Generated;
        glm::vec3 boundsMin{std::numeric_limits<float>::max()};
        glm::vec3 boundsMax{std::numeric_limits<float>::lowest()};
        glm::vec3 boundsCenter{};
        glm::vec3 boundsHalfExtents{};
        std::uint32_t blockCount = 1u;
        std::uint32_t archivedBlockCount = 0u;
        bool packedGeometry = false;
        float maximumU = 0.0f;
        float maximumV = 0.0f;
    };
    std::vector<Group> groups;
    std::unordered_map<std::string, std::size_t> groupIndices;
    for (const auto &corpus : scene.preLightCorpuses) {
        if (corpus.lightMapBlockCount == 0u) continue;
        const std::string key = "c:" + std::to_string(corpus.identity);
        const std::size_t groupIndex = groups.size();
        groupIndices.emplace(key, groupIndex);
        groups.emplace_back();
        Group &group = groups.back();
        group.key = key;
        group.blockName = corpus.provenance.blockName;
        group.descriptorPath = corpus.provenance.descriptorPath;
        group.sceneObjectId = corpus.provenance.sceneObjectId;
        // BlockAdd replaces only a one-block Warp corpus with the reserved
        // rectangle. A name alone does not make an ordinary span packed.
        group.packedGeometry = group.sceneObjectId == "Warp" &&
                corpus.lightMapBlockCount == 1u;
        group.purpose = corpus.purpose;
        group.boundsMin = {corpus.boundsMin.x, corpus.boundsMin.y,
                           corpus.boundsMin.z};
        group.boundsMax = {corpus.boundsMax.x, corpus.boundsMax.y,
                           corpus.boundsMax.z};
        if (corpus.hasAlignedBounds) {
            group.boundsCenter = {
                    corpus.boundsCenter.x,
                    corpus.boundsCenter.y,
                    corpus.boundsCenter.z};
            group.boundsHalfExtents = {
                    corpus.boundsHalfExtents.x,
                    corpus.boundsHalfExtents.y,
                    corpus.boundsHalfExtents.z};
        } else {
            group.boundsCenter = (group.boundsMin + group.boundsMax) * 0.5f;
            group.boundsHalfExtents =
                    (group.boundsMax - group.boundsMin) * 0.5f;
        }
        group.blockCount = corpus.lightMapBlockCount;
        group.archivedBlockCount = corpus.lightMapBlockCount;
    }
    for (std::size_t instanceIndex = 0u;
         instanceIndex < scene.instances.size(); ++instanceIndex) {
        const auto &instance = scene.instances[instanceIndex];
        const auto found = groupIndices.find(
                "c:" + std::to_string(instance.corpusIdentity));
        if (found == groupIndices.end()) {
            continue;
        }
        Group &group = groups[found->second];
        group.instanceIndices.push_back(instanceIndex);
        if (instance.meshIndex >= scene.meshes.size()) {
            continue;
        }
        const auto &mesh = scene.meshes[instance.meshIndex];
        if (!mesh.hasUv2) {
            continue;
        }
        for (const auto &vertex : mesh.vertices) {
            group.maximumU = std::max(group.maximumU, vertex.uv2.x);
            group.maximumV = std::max(group.maximumV, vertex.uv2.y);
        }
    }

    std::vector<std::array<float, 4u>> result(scene.instances.size());
    if (groups.empty() || atlasSize == 0u) {
        return result;
    }
    std::vector<std::size_t> order;
    order.reserve(groups.size());
    for (std::size_t index = 0u; index < groups.size(); ++index) {
        if (!groups[index].packedGeometry) {
            order.push_back(index);
        }
    }
    const auto stableSort = [&](auto coordinate) {
        std::stable_sort(order.begin(), order.end(),
                         [&](std::size_t lhs, std::size_t rhs) {
            return coordinate(groups[lhs]) < coordinate(groups[rhs]);
        });
    };
    // UpdateMapping performs six stable radix sorts over GmBoxAligned in
    // storage order: half extents first, then center. The last center-Z pass
    // is therefore the dominant key.
    stableSort([&](const Group &group) { return group.boundsHalfExtents.x; });
    stableSort([&](const Group &group) { return group.boundsHalfExtents.y; });
    stableSort([&](const Group &group) { return group.boundsHalfExtents.z; });
    stableSort([&](const Group &group) { return group.boundsCenter.x; });
    stableSort([&](const Group &group) { return group.boundsCenter.y; });
    stableSort([&](const Group &group) { return group.boundsCenter.z; });

    std::uint32_t totalBlocks = 0u;
    for (const Group &group : groups) {
        if (!group.packedGeometry) {
            totalBlocks += group.blockCount;
        }
    }
    // The decoration's solid is named "Warp" in TMUF. BlockAdd replaces its
    // single ordinary light-map span with the cache's packed-geometry area.
    // These are the native D67614/D67618 cache globals.
    constexpr std::uint32_t packedGeometryWidth = 6u;
    constexpr std::uint32_t packedGeometryHeight = 10u;
    constexpr std::uint32_t packedGeometryBlocks =
            packedGeometryWidth * packedGeometryHeight;
    const auto packedCount = static_cast<std::uint32_t>(std::count_if(
            groups.begin(), groups.end(), [](const Group &group) {
                return group.packedGeometry;
            }));
    totalBlocks += packedGeometryBlocks * packedCount;
    // CHmsPackLightMapAlloc::Reset rounds sqrt(blockCount) to obtain the
    // column count, starts one row shorter, then grows until every block fits.
    const auto root = static_cast<std::uint32_t>(std::nearbyint(
            std::sqrt(static_cast<double>(totalBlocks)) + 0.5));
    const std::uint32_t columnCount = root;
    std::uint32_t rowCount = root > 0u ? root - 1u : 0u;
    while (columnCount * rowCount < totalBlocks) {
        ++rowCount;
    }
    if (columnCount == 0u || rowCount == 0u) {
        return result;
    }
    // UpdateMapping passes a footprint only when exactly one packed corpus
    // exists. Reject inconsistent producer inputs before partition indexing;
    // enlarging the native grid would silently move every other UV island.
    if (packedCount > 1u || (packedCount == 1u &&
            (packedGeometryWidth > columnCount || packedGeometryHeight > rowCount))) {
        return {};
    }
    // CHmsPackLightMapAlloc::Reset (TMUF 0x55b2a0) aligns to 1 <<
    // GetMipMapLevelCount (0x55b230): 2 + floor(log2(size)) - 11 above 2048.
    // PC3's 8192 atlas therefore needs 16-pixel, not 4-pixel partitions.
    const std::uint32_t alignment = 1u << NativeLightMapMipLevelCount(atlasSize);
    // Reset's x87 integer store obeys round-to-nearest.
    const auto makePartitions = [=](std::uint32_t count) {
        std::vector<std::uint32_t> starts(count);
        std::vector<std::uint32_t> widths(count);
        for (std::uint32_t index = 0u; index < count; ++index) {
            const float unaligned = static_cast<float>(index) /
                    static_cast<float>(count) * static_cast<float>(atlasSize) /
                    static_cast<float>(alignment);
            starts[index] = alignment * static_cast<std::uint32_t>(
                    std::nearbyint(unaligned));
            if (index != 0u) {
                widths[index - 1u] = starts[index] - starts[index - 1u];
            }
        }
        widths.back() = atlasSize - starts.back();
        return std::make_pair(std::move(starts), std::move(widths));
    };
    auto columns = makePartitions(columnCount);
    auto rows = makePartitions(rowCount);
    for (Group &group : groups) {
        if (!group.packedGeometry) {
            continue;
        }
        std::uint32_t packedWidth = 0u;
        std::uint32_t packedHeight = 0u;
        for (std::uint32_t x = 0u; x < packedGeometryWidth; ++x) {
            packedWidth += columns.second[x];
        }
        for (std::uint32_t y = 0u; y < packedGeometryHeight; ++y) {
            packedHeight += rows.second[y];
        }
        const std::array<float, 4u> mapping{
                static_cast<float>(packedWidth - 2u) /
                        static_cast<float>(atlasSize),
                static_cast<float>(packedHeight - 2u) /
                        static_cast<float>(atlasSize),
                1.0f / atlasSize,
                1.0f / atlasSize};
        for (std::size_t instanceIndex : group.instanceIndices) {
            result[instanceIndex] = mapping;
        }
        if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
            std::fprintf(stderr,
                         "prelight packed key=%s id=%s count=%u area=%ux%u "
                         "mapping=%g,%g,%g,%g\n",
                         group.key.c_str(), group.sceneObjectId.c_str(),
                         packedGeometryBlocks,
                         packedGeometryWidth, packedGeometryHeight,
                         mapping[0], mapping[1], mapping[2], mapping[3]);
        }
    }
    struct FreeBlock {
        std::uint32_t x;
        std::uint32_t y;
        std::uint32_t length;
    };
    std::vector<FreeBlock> freeBlocks;
    const auto addFreeBlock = [&](std::uint32_t x, std::uint32_t y,
                                  std::uint32_t length) {
        if (length == 0u) return;
        for (FreeBlock &block : freeBlocks) {
            if (block.y != y) continue;
            if (block.x == x + length) {
                block.x = x;
                block.length += length;
                return;
            }
            if (block.x + block.length == x) {
                block.length += length;
                return;
            }
        }
        freeBlocks.push_back({x, y, length});
    };
    const std::uint32_t reservedWidth = packedCount == 1u ? packedGeometryWidth : 0u;
    const std::uint32_t reservedHeight = packedCount == 1u ? packedGeometryHeight : 0u;
    std::uint32_t cursorX = reservedWidth;
    std::uint32_t cursorY = 0u;
    const auto beginNextRow = [&]() {
        ++cursorY;
        cursorX = cursorY < reservedHeight ? reservedWidth : 0u;
    };
    for (std::size_t groupIndex : order) {
        Group &group = groups[groupIndex];
        std::uint32_t x = 0u;
        std::uint32_t y = 0u;
        std::size_t bestFree = freeBlocks.size();
        std::uint32_t bestLength = std::numeric_limits<std::uint32_t>::max();
        for (std::size_t index = 0u; index < freeBlocks.size(); ++index) {
            if (group.blockCount <= freeBlocks[index].length &&
                freeBlocks[index].length < bestLength) {
                bestFree = index;
                bestLength = freeBlocks[index].length;
            }
        }
        if (bestFree != freeBlocks.size()) {
            x = freeBlocks[bestFree].x;
            y = freeBlocks[bestFree].y;
            freeBlocks[bestFree].x += group.blockCount;
            freeBlocks[bestFree].length -= group.blockCount;
            if (freeBlocks[bestFree].length == 0u) {
                freeBlocks[bestFree] = freeBlocks.back();
                freeBlocks.pop_back();
            }
        } else {
            if (cursorX + group.blockCount > columnCount) {
                addFreeBlock(cursorX, cursorY, columnCount - cursorX);
                beginNextRow();
            }
            if (cursorY >= rowCount || group.blockCount > columnCount) {
                continue;
            }
            x = cursorX;
            y = cursorY;
            cursorX += group.blockCount;
            if (cursorX >= columnCount) {
                beginNextRow();
            }
        }
        std::uint32_t packedWidth = 0u;
        for (std::uint32_t column = 0u; column < group.blockCount; ++column) {
            packedWidth += columns.second[x + column];
        }
        const std::array<float, 4u> mapping{
                static_cast<float>(packedWidth - 2u) /
                        static_cast<float>(atlasSize * group.blockCount),
                static_cast<float>(rows.second[y] - 2u) / atlasSize,
                static_cast<float>(columns.first[x] + 1u) / atlasSize,
                static_cast<float>(rows.first[y] + 1u) / atlasSize};
        for (std::size_t instanceIndex : group.instanceIndices) {
            result[instanceIndex] = mapping;
        }
        if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
            const bool hasInstance = !group.instanceIndices.empty();
            const std::size_t firstIndex = hasInstance
                    ? group.instanceIndices.front()
                    : std::numeric_limits<std::size_t>::max();
            const glm::vec3 diagnosticPosition = hasInstance
                    ? glm::vec3(
                              scene.instances[firstIndex]
                                      .worldTransform.translation.x,
                              scene.instances[firstIndex]
                                      .worldTransform.translation.y,
                              scene.instances[firstIndex]
                                      .worldTransform.translation.z)
                    : group.boundsCenter;
            std::fprintf(
                    stderr,
                    "prelight group key=%s block=%s descriptor=%s purpose=%u "
                    "count=%u archived=%u "
                    "maxUv=%g,%g cell=%u,%u "
                    "bounds=%g,%g,%g:%g,%g,%g first=%zu "
                    "position=%g,%g,%g mapping=%g,%g,%g,%g\n",
                    group.key.c_str(), group.blockName.c_str(),
                    group.descriptorPath.c_str(),
                    static_cast<unsigned>(group.purpose),
                    group.blockCount, group.archivedBlockCount,
                    group.maximumU, group.maximumV, x, y,
                    group.boundsMin.x, group.boundsMin.y, group.boundsMin.z,
                    group.boundsMax.x, group.boundsMax.y, group.boundsMax.z,
                    firstIndex,
                    diagnosticPosition.x,
                    diagnosticPosition.y,
                    diagnosticPosition.z,
                    mapping[0], mapping[1], mapping[2], mapping[3]);
        }
    }
    if (std::getenv("FOREVERVIEWER_DIAGNOSTICS") != nullptr) {
        std::fprintf(stderr,
                     "prelight pack groups=%zu blocks=%u ordinary=%u "
                     "packed=%ux%u grid=%ux%u atlas=%u\n",
                     groups.size(), totalBlocks,
                     totalBlocks - packedGeometryBlocks * packedCount,
                     reservedWidth, reservedHeight,
                     columnCount, rowCount, atlasSize);
    }
    return result;
}

}  // namespace foreverviewer
