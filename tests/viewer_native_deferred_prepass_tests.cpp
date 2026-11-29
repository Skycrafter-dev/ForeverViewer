#include "app/viewer/native_deferred_prepass.h"
#include "app/viewer/native_deferred_prepass_constants.h"
#include "app/viewer/native_deferred_real_queue.h"
#include "fixtures/native_high_mip_visual_pose_fixtures.h"
#include "fixtures/native_world_keeper_history_fixtures.h"

#include <array>
#include <cstring>
#include <iostream>
#include <limits>

namespace {
using namespace foreverviewer;

bool PixelConstants() {
    struct Fixture {
        bool orthographic;
        float firstDepth, secondDepth;
        std::uint32_t reference;
        std::array<std::uint32_t, 8> expected;
    };
    // Original complete GPU_LoadCstFloats. The first row is also the Snow
    // RACE depth-alpha draw 2402; zero/high references cover unsigned x87 conversion.
    const std::array<Fixture, 4> fixtures{{
        {false, 0.2f, 50000.0f, 128u,
         {0x37a7c5d8u, 0xb68637e0u, 0u, 0x3f800000u, 0x3f008081u, 0x3f028283u, 0x3efcfcfdu, 0x3f800000u}},
        {true, 234.875f, 75.625f, 128u,
         {0x3bd8a5dfu, 0xbf86c52fu, 0u, 0x3f800000u, 0x3f008081u, 0x3f028283u, 0x3efcfcfdu, 0x3f800000u}},
        {false, 0.2f, 50000.0f, 0u,
         {0x37a7c5d8u, 0xb68637e0u, 0u, 0x3f800000u, 0u, 0x3c008081u, 0x4b808081u, 0x3f800000u}},
        {false, 0.2f, 50000.0f, 0x7fffffffu,
         {0x37a7c5d8u, 0xb68637e0u, 0u, 0x3f800000u, 0x4b008080u, 0x4b008081u, 0x4b008080u, 0x3f800000u}}
    }};
    for (const auto &fixture : fixtures) {
        const NativeFrustumMath::Values frustum{0, 0, fixture.firstDepth, 0, 0, fixture.secondDepth};
        const auto depth = BuildNativeDeferredPrepassPixelConstants(
                false, true, fixture.orthographic, frustum, fixture.reference);
        if (depth.count != 2u || std::memcmp(depth.registers.data(), fixture.expected.data(), 32) != 0)
            return false;
        const auto opaque = BuildNativeDeferredPrepassPixelConstants(
                false, false, fixture.orthographic, frustum, fixture.reference);
        const auto normal = BuildNativeDeferredPrepassPixelConstants(
                true, true, fixture.orthographic, frustum, fixture.reference);
        const auto normalOpaque = BuildNativeDeferredPrepassPixelConstants(
                true, false, fixture.orthographic, frustum, fixture.reference);
        if (opaque.count != 1u || normal.count != 1u || normalOpaque.count != 0u ||
                opaque.registers[0] != depth.registers[0] || normal.registers[0] != depth.registers[1])
            return false;
    }
    return true;
}

NativeDeferredPrepassRecord Record(std::uint32_t requirements, float distance) {
    NativeDeferredPrepassRecord record;
    record.preparedRequirementFlags = requirements;
    record.visualCenter = {distance, 0.0f, 0.0f};
    record.visualToCamera = {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0};
    return record;
}

bool Indices(const std::vector<NativeDeferredPrepassDraw> &draws,
             const std::vector<std::uint32_t> &expected) {
    if (draws.size() != expected.size()) return false;
    for (std::size_t i = 0; i < draws.size(); ++i)
        if (draws[i].recordIndex != expected[i]) return false;
    return true;
}

bool FrozenKeeperKeys() {
    std::size_t changedKeys = 0u, changedDraws = 0u, checked = 0u;
    for (const auto &fixture : NativeWorldKeeperHistoryFixtures::Cases) {
        NativeDeferredPrepassQueues collected, recomputed;
        for (const auto &row : fixture.records) {
            NativeDeferredPrepassRecord record;
            record.preparedRequirementFlags = fixture.viewportQueue == 415u ? 0x80u : 0u;
            record.collectedKeeperFlags = row[1];
            AppendNativeDeferredPrepassRecord(collected, row[0], record);
            // A later GetKeeper may re-sort the table while earlier draws wait.
            record.collectedKeeperFlags = row[2];
            AppendNativeDeferredPrepassRecord(recomputed, row[0], record);
        }
        const auto slot = fixture.viewportQueue == 415u ? 4u : 1u;
        auto &frozen = collected[slot];
        auto &late = recomputed[slot];
        if (frozen.size() != fixture.sortedKeys.size() || late.size() != frozen.size()) return false;
        for (std::size_t i = 0u; i < frozen.size(); ++i)
            changedKeys += frozen[i] != late[i];
        deferred_prepass_detail::SortPriority(frozen, 0, frozen.size() - 1u);
        deferred_prepass_detail::SortPriority(late, 0, late.size() - 1u);
        if (frozen != fixture.sortedKeys) return false;
        for (std::size_t i = 0u; i < frozen.size(); ++i)
            changedDraws += (frozen[i] >> 15u) != (late[i] >> 15u);
        checked += frozen.size();
    }
    return checked == 604u && changedKeys == 244u && changedDraws == 65u;
}

bool RealQueue() {
    const NativeVisualTransform::Pose identity{{1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0}};
    if (!NativeDeferredUsesRealKey(0x100) || !NativeDeferredUsesRealKey(0x180) ||
        NativeDeferredUsesRealKey(0x40000) || NativeDeferredUsesRealKey(0x40100) ||
        NativeDeferredUsesRealKey(0x80)) return false;
    const auto key = MakeNativeDeferredRealKey(42, {1, 2, 3}, identity);
    if (key.key != -14.0f || key.recordIndex != 42u) return false;
    std::vector<NativeDeferredRealKey> queue;
    SortNativeDeferredRealQueue(queue);
    queue = {{-1, 0}, {-9, 1}, {-4, 2}};
    SortNativeDeferredRealQueue(queue);
    if (queue[0].recordIndex != 1u || queue[1].recordIndex != 2u || queue[2].recordIndex != 0u)
        return false;
    // Full original RenderDelayeds/CRT outputs, not stable-sort expectations.
    const std::vector<std::vector<std::uint32_t>> ties{
            {0, 1, 2, 3, 4, 5, 6, 7}, {8, 4, 2, 3, 1, 5, 6, 7, 0},
            {16, 8, 0, 9, 2, 10, 4, 11, 6, 12, 5, 7, 3, 13, 14, 15, 1}};
    for (const auto &expected : ties) {
        for (float value : {1.0f, 0.0f, -0.0f, std::numeric_limits<float>::quiet_NaN()}) {
            queue.clear();
            for (std::uint32_t i = 0u; i < expected.size(); ++i) queue.push_back({value, i});
            SortNativeDeferredRealQueue(queue);
            for (std::size_t i = 0u; i < expected.size(); ++i)
                if (queue[i].recordIndex != expected[i]) return false;
        }
    }
    NativeWorldPlaneCullObject packed, ordinary;
    packed.sourceInstanceIndices = {2u, 0u};
    packed.visual = NativeWorldObjectVisual{{1, 2, 3}, std::nullopt};
    ordinary.sourceInstanceIndices = {1u};
    auto translated = identity;
    translated[9] = 10.0f;
    ordinary.visual = NativeWorldObjectVisual{{4, 5, 6}, translated};
    const std::vector<const NativeWorldPlaneCullObject *> objects{&packed, &ordinary};
    auto providers = BuildNativeDeferredWorldProviders(objects, {1, 1, 1, 0}, identity);
    if (!providers || providers->size() != 2u ||
        (*providers)[0].sources != std::vector<std::uint32_t>{2, 0} ||
        (*providers)[0].center != packed.visual->center || (*providers)[0].modelView != identity ||
        (*providers)[1].sources != std::vector<std::uint32_t>{1} ||
        (*providers)[1].modelView != translated) return false;
    if (BuildNativeDeferredWorldProviders(objects, {1, 1, 0, 0}, identity) ||
        BuildNativeDeferredWorldProviders(objects, {1, 1, 1, 1}, identity) ||
        BuildNativeDeferredWorldProviders({&packed, &packed}, {1, 0, 1, 0}, identity) ||
        BuildNativeDeferredWorldProviders(objects, {1}, identity)) return false;
    packed.visual.reset();
    if (BuildNativeDeferredWorldProviders(objects, {1, 1, 1, 0}, identity)) return false;
    return BuildNativeDeferredWorldProviders(objects, {0, 1, 0, 0}, identity).has_value();
}

bool HighMipProviderCameraStack() {
    const auto pose = [](const std::array<std::uint32_t, 12> &words) {
        NativeVisualTransform::Pose result;
        std::memcpy(result.data(), words.data(), sizeof result);
        return result;
    };
    for (const auto &fixture : NativeHighMipVisualPoseFixtures::Cases) {
        NativeWorldPlaneCullObject object;
        object.sourceInstanceIndices = {0u};
        object.visual = NativeWorldObjectVisual{{1, 2, 3}, pose(fixture.parent)};
        auto flattened = pose(fixture.parent);
        for (const auto &local : fixture.locals) {
            object.visual->localTransforms.push_back(pose(local));
            flattened = NativeVisualTransform::Compose(pose(local), flattened);
        }
        const auto camera = pose(fixture.camera);
        const auto expected = pose(fixture.expected);
        const auto providers = BuildNativeDeferredWorldProviders({&object}, {1u}, camera);
        if (!providers || providers->size() != 1u ||
                std::memcmp(providers->front().modelView.data(), expected.data(), sizeof expected) != 0)
            return false;
        flattened = NativeVisualTransform::Compose(flattened, camera);
        if (std::memcmp(flattened.data(), expected.data(), sizeof expected) == 0) return false;
        object.visual->world.reset();
        if (BuildNativeDeferredWorldProviders({&object}, {1u}, camera)) return false;
    }
    return true;
}

bool PackedMipProviderRuns() {
    NativeWorldPlaneCullObject packed;
    packed.sourceInstanceIndices = {0, 1, 2, 3, 4, 5, 6};
    packed.visual = NativeWorldObjectVisual{{7, 8, 9}, std::nullopt};
    packed.packedSubmission = NativeWorldPackedSubmission{1u,
            {{UINT32_MAX, 0}, {0, 1}, {1, 1}, {2, 1}, {3, 1}, {4, 1}, {5, 1}}};
    const NativeVisualTransform::Pose identity{{1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0}};
    std::vector<std::uint32_t> levels{1, 0, 1, 1, 0, 1};
    const std::vector<std::uint8_t> eligible{1, 1, 0, 1, 1, 0, 1};
    const auto providers = BuildNativeDeferredWorldProviders({&packed}, eligible, identity, &levels);
    if (!providers || providers->size() != 3u ||
            (*providers)[0].sources != std::vector<std::uint32_t>{0, 1} ||
            (*providers)[1].sources != std::vector<std::uint32_t>{3, 4} ||
            (*providers)[2].sources != std::vector<std::uint32_t>{6}) return false;
    for (const auto &provider : *providers)
        if (provider.center != packed.visual->center || provider.modelView != identity) return false;
    const std::vector<NativeWorldProviderDraw> draws{{&packed, {0, 2}, 3}, {&packed, {3, 2}, 5}, {&packed, {6, 1}, 7}};
    const auto collected = BuildNativeDeferredCollectedProviders(draws, eligible, identity);
    if (!collected || collected->size() != providers->size()) return false;
    for (std::size_t i = 0; i < providers->size(); ++i)
        if ((*collected)[i].sources != (*providers)[i].sources ||
                (*collected)[i].center != (*providers)[i].center ||
                (*collected)[i].modelView != (*providers)[i].modelView) return false;
    if (BuildNativeDeferredCollectedProviders({{&packed, {6, 2}, 0}}, eligible, identity) ||
            BuildNativeDeferredCollectedProviders({draws[0], draws[0]}, eligible, identity) ||
            BuildNativeDeferredCollectedProviders(draws, {1, 0, 0, 1, 1, 0, 1}, identity) ||
            BuildNativeDeferredCollectedProviders(draws, {1, 1, 1, 1, 1, 0, 1}, identity)) return false;
    if (BuildNativeDeferredWorldProviders({&packed}, eligible, identity) ||
            BuildNativeDeferredWorldProviders({&packed}, {1, 0, 0, 1, 1, 0, 1}, identity, &levels) ||
            BuildNativeDeferredWorldProviders({&packed}, {1, 1, 1, 1, 1, 0, 1}, identity, &levels)) return false;
    levels = {2, 0, 2, 1, 0, 1};
    const auto boundary = BuildNativeDeferredWorldProviders(
            {&packed}, {1, 1, 0, 0, 1, 0, 1}, identity, &levels);
    if (!boundary || boundary->size() != 3u ||
            (*boundary)[0].sources != std::vector<std::uint32_t>{0, 1} ||
            (*boundary)[1].sources != std::vector<std::uint32_t>{4}) return false;
    packed.packedSubmission->splitMips[0].selectorIndex = 0u;
    if (BuildNativeDeferredWorldProviders({&packed}, eligible, identity, &levels)) return false;
    packed.packedSubmission->splitMips[0].selectorIndex = UINT32_MAX;
    packed.packedSubmission->splitMips.pop_back();
    return !BuildNativeDeferredWorldProviders({&packed}, eligible, identity, &levels);
}
} // namespace

int main() {
    using namespace foreverviewer;
    if (!PixelConstants()) return 14;
    if (NativeDeferredPrepassQueue(1, 0) != 1u ||
        NativeDeferredPrepassQueue(1, 0x80) != 4u ||
        NativeDeferredPrepassQueue(1, 0x180) ||
        NativeDeferredPrepassQueue(1, 0x40180) != 0u ||
        NativeDeferredPrepassQueue(1, 0x4040180) != 3u ||
        NativeDeferredPrepassQueue(1, 0x8040000) ||
        NativeDeferredPrepassQueue(1, 0xc040000)) return 1;
    for (unsigned mode : {0u, 2u, 3u})
        if (NativeDeferredPrepassQueue(mode, 0)) return 2;
    for (unsigned mode : {4u, 5u, 0xffffffffu})
        if (NativeDeferredPrepassQueue(mode, 0xc040180) != 2u) return 3;

    std::vector<NativeDeferredPrepassRecord> records{
            Record(0x40000, 9), Record(0, 3), Record(0, 1),
            Record(0, 2), Record(0x4040000, 8), Record(0x80, 3),
            Record(0x80, 1), Record(0x80, 2), Record(0x8040000, 1),
            Record(0x180, 1), Record(0x40000, 1)};
    records[0].finalShaderFlags = 0x200000; // Basic path does not apply this gate.
    records[0].finalRequirementFlags = 0x10000000;
    records[2].finalShaderFlags = 0x200000;
    records[1].finalRequirementFlags = 0x400;
    records[4].collectedKeeperFlags = 7u << 29; // Basic emits once, not eight times.
    records[4].finalRequirementFlags = 0x20000000;
    // Equal queue sizes preserve ranks [1, 2, 0], including the skipped record.
    for (unsigned i = 5; i < 8; ++i) records[i].visualCenter[0] = 1;
    auto queues = BuildNativeDeferredPrepassQueues(records);
    if (queues[0] != std::vector<std::uint32_t>{63, (10u << 15) | 63u} ||
        queues[1] != std::vector<std::uint32_t>{1u << 15, 2u << 15, 3u << 15} ||
        !queues[2].empty() || queues[3] != std::vector<std::uint32_t>{(4u << 15) | 63u} ||
        queues[4] != std::vector<std::uint32_t>{5u << 15, 6u << 15, 7u << 15}) return 4;
    NativeRenderRadixSort sort;
    auto depth = BuildNativeDeferredPrepassDraws(records, queues, sort);
    if (!Indices(depth, {10, 0, 3, 1, 4, 6, 7, 5}) || sort.SortCalls() != 2u) return 5;
    if (depth[0].shader != NativeDeferredPrepassShader::Basic ||
        depth[0].disableFaceCulling ||
        !depth[1].depthState || !depth[1].depthState->lessEqual || depth[1].depthState->write ||
        !depth[4].depthState || depth[4].depthState->lessEqual || !depth[4].depthState->write ||
        depth[2].shader != NativeDeferredPrepassShader::Opaque ||
        depth[2].disableFaceCulling != false || depth[3].disableFaceCulling != true ||
        depth[5].shader != NativeDeferredPrepassShader::OutputAlpha) return 6;
    auto normal = BuildNativeDeferredPrepassDraws(records, queues, sort);
    if (!Indices(normal, {0, 10, 3, 1, 4, 6, 7, 5}) || sort.SortCalls() != 4u) return 7;

    records = {Record(0x80, 2), Record(0x100, 1), Record(0, 1)};
    records[0].collectedKeeperFlags = 2u << 29;
    records[0].finalRequirementFlags = 0x100; // Replacement cannot move the queue.
    records[2].collectionMode = 4;
    records[2].collectedKeeperFlags = 1u << 29;
    auto repeated = BuildNativeDeferredPrepassQueues(records);
    if (repeated[4] != std::vector<std::uint32_t>{0, 4096, 8192} ||
        repeated[2] != std::vector<std::uint32_t>{65536, 69632} ||
        !repeated[1].empty()) return 8;
    sort = {};
    if (!Indices(BuildNativeDeferredPrepassDraws(records, repeated, sort), {2, 2, 0, 0, 0})) return 9;

    records.assign(65537u, Record(0x100, 0));
    records.back().preparedRequirementFlags = 0;
    const auto narrowed = BuildNativeDeferredPrepassQueues(records);
    if (narrowed[1] != std::vector<std::uint32_t>{0}) return 10;

    // The CRT switches from shortsort to partitioning above eight keys.
    records.assign(8u, Record(0x40000, 1));
    queues = BuildNativeDeferredPrepassQueues(records);
    if (!Indices(BuildNativeDeferredPrepassDraws(records, queues, sort),
                 {1, 2, 3, 4, 5, 6, 7, 0}) ||
        !Indices(BuildNativeDeferredPrepassDraws(records, queues, sort),
                 {2, 3, 4, 5, 6, 7, 0, 1})) return 11;
    records.push_back(Record(0x40000, 1));
    queues = BuildNativeDeferredPrepassQueues(records);
    if (!Indices(BuildNativeDeferredPrepassDraws(records, queues, sort),
                 {0, 1, 2, 3, 4, 5, 6, 7, 8})) return 12;
    records = {Record(0x40000 | (64u << 19), 1), Record(0x40000, 1),
               Record(0x40000 | (65u << 19), 1), Record(0x40000 | (63u << 19), 1)};
    queues = BuildNativeDeferredPrepassQueues(records);
    if (!Indices(BuildNativeDeferredPrepassDraws(records, queues, sort), {2, 1, 3, 0})) return 13;
    if (!RealQueue()) return 14;
    if (!PackedMipProviderRuns()) return 16;
    if (!HighMipProviderCameraStack()) return 15;
    if (!FrozenKeeperKeys()) return 17;
    std::cout << "Native deferred prepass and real-key scheduling tests passed\n";
    return 0;
}
