// A crowd's glass (see crowd.h): the ghost car's transparent parts, drawn
// for every listed car where the vehicles' glass draws (after the world's
// transparent instances), each part of each car one draw, far to near by
// the squared distance of the part's centre to the eye (as the main
// queue keys a provider: RenderVisual's distance), then by car and part.
//
// After the visibility, GlassList makes the entries of the listed cars,
// a stable radix sort orders them and GlassDraws makes each its indexed
// draw and its block's owner. In the pass, the ghost car's glass parts are
// drawn once and captured (a group's parts, those of one environment, as
// many draws each, their n-th draws of one program and state), the
// entries' blocks made, and per group and draw one counted multi-draw
// draws the entries in order (none of the other groups' parts), each
// instance an entry (crowd_glsl.h's GlassLoader). (Where two entries meet on screen, their
// draws compose draw by draw: the ghost car's glass would compose part by
// part. Its draws multiply, then add.)

#include "app/viewer/crowd/crowd.h"
#include "app/viewer/crowd/crowd_kernels.h"

#include <glm/gtc/type_ptr.hpp>

#include <cstdio>
#include <cstdlib>

namespace foreverviewer {

using namespace crowd;
namespace K = crowd_kernels;

void Renderer::CrowdGlassLists(vk::DrawState &ds, vk::TextureId backgroundDepth) {
    Crowd &c = *crowd_;
    c.glassListed = false;
    if (c.glass.empty() || c.glassWords == 0u) return;
    if (!gpu_->GetDevice().Capabilities().drawIndirectCount) {
        if (!c.glassSaid) std::fprintf(stderr, "crowd: the car's glass is not drawn: the device has no counted draws\n");
        c.glassSaid = true;
        return;
    }
    auto &k = *c.kernels;
    vk::DrawState &values = *k.values;
    const std::uint32_t parts = static_cast<std::uint32_t>(c.glass.size());
    VkCommandBuffer commands = gpu_->Outside();
    // The previous draws and the readback copy may still read this count.
    Barrier(commands, DrawStages | VK_PIPELINE_STAGE_TRANSFER_BIT, DrawAccess | VK_ACCESS_TRANSFER_READ_BIT,
            VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
    vkCmdFillBuffer(commands, gpu_->Handle(c.glassWords), 0u, 8u, 0u);
    Barrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, ComputeStages, ComputeAccess);
    // The entries.
    {
        vk::Program &program = *k.glassList;
        CrowdValues(program, 0u);
        std::array<float, 32u> glass{};
        for (std::uint32_t part = 0u; part < parts; ++part) {
            glass[part * 4u] = c.glass[part].center.x;
            glass[part * 4u + 1u] = c.glass[part].center.y;
            glass[part * 4u + 2u] = c.glass[part].center.z;
            glass[part * 4u + 3u] = static_cast<float>(c.glass[part].environment);
        }
        values.SetFloats(program.Uniform("uGlass"), glass.data(), 4u, 8u);
        // (The opaque depth so far, as the glass's draws test it: its Hi-Z.)
        const bool test = backgroundDepth != 0u && c.glassHiz && c.glassHiz->Fits(backgroundDepth);
        std::array<float, 64u> boxes{};
        for (std::uint32_t part = 0u; part < parts; ++part) {
            const Crowd::GlassPart &glass = c.glass[part];
            for (int k = 0; k < 3; ++k) {
                boxes[part * 8u + k] = glass.boxCenter[k];
                boxes[part * 8u + 4u + k] = glass.boxHalf[k];
            }
        }
        values.SetFloats(program.Uniform("uGlassBox"), boxes.data(), 4u, 16u);
        if (test) {
            const auto viewport = ds.CurrentViewport();
            vk::SamplerDesc point;
            point.magFilter = point.minFilter = VK_FILTER_NEAREST;
            point.compare = false;
            values.SetTexture(program.Sampler("uHiz"), c.glassHiz->Texture(), point);
            values.Set(program.Uniform("uHizInfo"), static_cast<int>(c.glassHiz->SourceWidth()),
                       static_cast<int>(c.glassHiz->SourceHeight()), static_cast<int>(c.glassHiz->Levels()), 0);
            values.Set(program.Uniform("uViewport"), viewport.x, viewport.y, viewport.width, viewport.height);
            values.Set(program.Uniform("uDepth"), 0.0f, 1.0f, c.glassHiz->DepthMargin(), ds.IsTopOrigin() ? 1.0f : 0.0f);
        }
        values.Set(program.Uniform("uGlassInfo"), static_cast<int>(parts), static_cast<int>(c.glassLimit),
                   static_cast<int>(c.glassEntryWord), test ? 1 : 0);
        values.StorageBuffer(5u, c.glassWords);
        CrowdDispatch(program, c.carCount, 0u, true);
    }
    // Sorted: the second key word's eight digits, then the first's.
    const std::uint32_t tiles = (c.glassLimit + K::GlassTile - 1u) / K::GlassTile;
    std::uint32_t from = c.glassEntryWord, to = c.glassSortWord;
    for (std::uint32_t pass = 0u; pass < 16u; ++pass) {
        const std::uint32_t key = (pass < 8u ? 1u : 0u) | (pass % 8u) * 4u << 8u;
        for (vk::Program *program : {k.sortCount.get(), k.sortPlaces.get(), k.sortMove.get()}) {
            CrowdValues(*program, 0u);
            values.Set(program->Uniform("uSort"), static_cast<int>(from), static_cast<int>(to), static_cast<int>(key), 0);
            values.Set(program->Uniform("uSortInfo"), static_cast<int>(c.glassLimit), 0, 0, 0);
            values.StorageBuffer(5u, c.glassWords);
            CrowdDispatch(*program, program == k.sortPlaces.get() ? 1u : tiles * 64u, 0u, true);
        }
        std::swap(from, to);
    }
    // (An even number of passes: the sorted entries are back in their place.)
    static_assert(16u % 2u == 0u);
    {
        vk::Program &program = *k.glassDraws;
        CrowdValues(program, 0u);
        std::array<std::int32_t, 32u> ranges{};
        for (std::uint32_t part = 0u; part < parts; ++part) {
            ranges[part * 4u] = static_cast<std::int32_t>(c.glass[part].indexCount);
            ranges[part * 4u + 1u] = static_cast<std::int32_t>(c.glass[part].firstIndex);
            ranges[part * 4u + 2u] = static_cast<std::int32_t>(c.glass[part].group);
        }
        values.SetInts(program.Uniform("uGlassRanges"), ranges.data(), 4u, 8u);
        values.Set(program.Uniform("uGlassInfo"), static_cast<int>(parts), static_cast<int>(c.glassLimit),
                   static_cast<int>(c.glassEntryWord), static_cast<int>(c.glassDrawWord));
        values.Set(program.Uniform("uGlassMore"), static_cast<int>(c.glassOwnerWord), static_cast<int>(c.glassGroups), 0, 0);
        values.StorageBuffer(5u, c.glassWords);
        CrowdDispatch(program, c.glassLimit, 0u, true);
    }
    // The draws' ranges (crowd_slices.h): the frames measured since, this
    // frame's ranges and their counts, the entries drawn read back.
    {
        vk::Frame &frame = *gpu_->CurrentFrame();
        const auto *counts = reinterpret_cast<const std::uint32_t *>(gpu_->Buf(c.sliceCounts).buffer.Mapped());
        c.glassSlicing.Measure(gpu_->Vulkan(), frame.Number(), gpu_->GetDevice().Capabilities().timestampPeriodNs,
                               counts != nullptr ? counts + CrowdSliceGlassDraws * CrowdSliceCounts : nullptr, c.glassLimit);
        c.glassRanges = c.glassSlicing.Ranges(c.glassLimit, &c.glassRangeEntries);
        vk::Program &program = *k.glassRangeCounts;
        CrowdValues(program, 0u);
        values.Set(program.Uniform("uGlassRanges"), static_cast<int>(c.glassRanges), static_cast<int>(c.glassRangeEntries), 0, 0);
        values.StorageBuffer(5u, c.glassWords);
        values.StorageBuffer(7u, c.glassRangeCounts);
        CrowdDispatch(program, c.glassRanges, 0u, true);
        VkCommandBuffer copying = gpu_->Outside();
        Barrier(copying, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_ACCESS_TRANSFER_READ_BIT);
        const VkBufferCopy count{4u, (CrowdSliceGlassDraws * CrowdSliceCounts + c.glassSlicing.nextCount) * 4u, 4u};
        vkCmdCopyBuffer(copying, gpu_->Handle(c.glassWords), gpu_->Handle(c.sliceCounts), 1u, &count);
    }
    CrowdOverflowBack();
    Barrier(gpu_->Outside(), VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, DrawStages, DrawAccess);
    c.glassListed = true;
    CrowdSubmit();
}

void Renderer::CrowdGlass(vk::DrawState &ds, const FrameContext &frame) {
    crowdGlassFrame_.made = false;
    if (!crowdOptions_.glass || !crowd_ || !crowd_->culled || crowd_->failed || !crowd_->visible) return;
    Crowd &c = *crowd_;
    // The entries, after every opaque draw: the parts whose boxes lie wholly
    // behind the opaque depth (its copy, the background depth) left out.
    {
        const vk::TextureId depth = targets_.backgroundDepthTexture;
        if (depth != 0u) {
            if (!c.glassHiz) c.glassHiz = std::make_unique<vk::HiZ>(*gpu_);
            c.glassHiz->Reserve(depth);
            gpu_->Outside();
            c.glassHiz->Build(depth);
            Barrier(gpu_->Outside(), ComputeStages, ComputeAccess, ComputeStages, ComputeAccess);
        }
        CrowdGlassLists(ds, depth);
    }
    if (!c.glassListed) return;
    const auto refuse = [&](const char *why) {
        if (!c.glassSaid) std::fprintf(stderr, "crowd: the car's glass is not drawn: %s\n", why);
        c.glassSaid = true;
    };
    // The pass's state as it was, whichever way this returns: the draws
    // below leave the ghost car's captured states behind, and the next
    // frame takes the state it set as still standing where nothing changed
    // (a paused race).
    struct Kept {
        vk::DrawState &ds;
        const vk::DrawState::Saved saved;
        const vk::VertexInputState input;
        ~Kept() {
            ds.Vertices() = input;
            ds.Restore(saved);
        }
    } kept{ds, ds.Save(), ds.Vertices()};
    c.glassDraws.assign(c.glass.size(), {});
    CrowdLocalLightsActive(frame);
    for (std::size_t part = 0u; part < c.glass.size(); ++part) {
        const Crowd::GlassPart &glass = c.glass[part];
        if (!CrowdKeepPart(ds, frame, glass.instance, glass.rest, glass.environment, std::nullopt, true, c.glassDraws[part]))
            return;
    }
    // A group's parts draw alike: as many draws, the n-th of one program,
    // state and registers.
    std::vector<std::size_t> leaders(c.glassGroups, c.glass.size());
    for (std::size_t part = 0u; part < c.glass.size(); ++part) {
        std::size_t &leader = leaders[c.glass[part].group];
        if (leader == c.glass.size()) leader = part;
        if (c.glassDraws[part].size() != c.glassDraws[leader].size()) return refuse("its parts draw different numbers of times");
        for (std::size_t draw = 0u; draw < c.glassDraws[part].size(); ++draw) {
            const CrowdPartDraw &mine = c.glassDraws[part][draw], &first = c.glassDraws[leader][draw];
            if (mine.program != first.program || mine.signature != first.signature || mine.captured.state != first.captured.state ||
                mine.offset != first.offset)
                return refuse("its parts draw with different programs or states");
        }
    }
    const CrowdTable table = CrowdPassTable(ds, c.glassDraws);
    if (table.words == 0u) return;
    if (!CrowdBlockValues(table, c.glassWords, c.glassOwnerWord, c.glassLimit, 1u,
                          c.blockLimit * c.valueStrides.active.opaque, c.valueStrides.active.glass)) return;
    // (The table's slots: part by part, draw by draw.)
    std::vector<std::uint32_t> firstSlot(c.glass.size(), 0u);
    for (std::size_t part = 1u; part < c.glass.size(); ++part)
        firstSlot[part] = firstSlot[part - 1u] + static_cast<std::uint32_t>(c.glassDraws[part - 1u].size());
    crowdGlassFrame_ = {true, table, std::move(leaders), std::move(firstSlot)};
    CrowdGlassDraws(ds, false);
}

// This frame's crowd glass draws (CrowdGlass made them): as they draw in the
// transparent pass, or depth only (writing depth: the flares', where the
// cars' glass hides them).
void Renderer::CrowdGlassDraws(vk::DrawState &ds, bool depthOnly) {
    if (!crowd_ || !crowdGlassFrame_.made) return;
    Crowd &c = *crowd_;
    const CrowdTable &table = crowdGlassFrame_.table;
    vk::Frame &frame = *gpu_->CurrentFrame();
    CrowdSlicing::Pending measured;
    measured.frame = frame.Number();
    measured.cars = c.glassRangeEntries;
    measured.countWord = c.glassSlicing.nextCount;
    const std::vector<std::size_t> &leaders = crowdGlassFrame_.leaders;
    const std::vector<std::uint32_t> &firstSlot = crowdGlassFrame_.firstSlot;
    for (std::uint32_t group = 0u; group < c.glassGroups; ++group) {
        const std::size_t leader = leaders[group];
        for (std::size_t draw = 0u; draw < c.glassDraws[leader].size(); ++draw) {
            const CrowdPartDraw &first = c.glassDraws[leader][draw];
            const GameBatchProgram &program = *first.program;
            ds.Restore(*first.captured.state);
            if (depthOnly) {
                ds.BlendEnable(false);
                ds.DepthWrite(true);
                ds.ColorMask(false, false, false, false);
            }
            ds.UseProgram(program.Program());
            vk::VertexInputState &vertices = ds.Vertices();
            vertices.Clear();
            vertices.indexBuffer = gpu_->Handle(c.drawIndices);
            vertices.indexOffset = 0u;
            vertices.indexType = VK_INDEX_TYPE_UINT32;
            ds.Topology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
            if (program.DsySign().Valid()) {
                const float sign = ds.IsTopOrigin() ? 1.0f : -1.0f;
                ds.SetFloats(program.DsySign(), &sign, 1u, 1);
            }
            if (program.TableBinding() >= 0)
                ds.StorageBuffer(static_cast<std::uint32_t>(program.TableBinding()), program.Table(), 0u, program.TableBytes());
            ds.StorageBuffer(static_cast<std::uint32_t>(program.SlotBinding()), table.slots.buffer, table.slots.offset,
                             table.slotWords * sizeof(std::uint32_t));
            ds.StorageBuffer(static_cast<std::uint32_t>(program.CrowdListsBinding()), c.glassWords);
            ds.StorageBuffer(static_cast<std::uint32_t>(program.CrowdValuesBinding()), c.values);
            // (Per part of the group, its n-th draw's slot and first register.)
            std::array<std::int32_t, 32u> parts{};
            for (std::size_t part = 0u; part < c.glass.size(); ++part) {
                if (c.glass[part].group != group) continue;
                parts[part * 4u] = static_cast<std::int32_t>(table.slotBases[firstSlot[part] + draw]);
                parts[part * 4u + 3u] = static_cast<std::int32_t>(c.glassDraws[part][draw].offset | c.valueStrides.active.glass << 16u);
            }
            ds.SetInts(program.Program()->Uniform("fvCrowdGlass"), parts.data(), 4u, 8u);
            ds.Set(program.Program()->Uniform("fvCrowdGlassAt"), static_cast<int>(c.glassEntryWord),
                   static_cast<int>(c.blockLimit * c.valueStrides.active.opaque), 0, 0);
            // (In ranges of entries, in their order, each submitted on its
            // own; timed where drawn in colour.)
            for (std::uint32_t range = 0u; range < c.glassRanges; ++range) {
                const std::uint32_t first = range * c.glassRangeEntries;
                if (first >= c.glassLimit) break;
                const std::uint32_t most = range + 1u == c.glassRanges ? c.glassLimit - first
                                                                         : std::min(c.glassRangeEntries, c.glassLimit - first);
                gpu_->Outside();
                std::array<std::uint32_t, 2> queries{depthOnly ? ~0u : frame.SpareTimestamp(), ~0u};
                if (queries[0] != ~0u) frame.WriteTimestamp(queries[0], VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT);
                ds.DrawIndexedIndirectCount(
                        gpu_->Handle(c.glassWords),
                        (c.glassDrawWord + static_cast<std::uint64_t>(group) * c.glassLimit * 5u + static_cast<std::uint64_t>(first) * 5u) * 4u,
                        gpu_->Handle(c.glassRangeCounts), static_cast<VkDeviceSize>(range) * 4u, most, 20u);
                gpu_->Outside();
                if (queries[0] != ~0u) {
                    queries[1] = frame.SpareTimestamp();
                    if (queries[1] != ~0u) {
                        frame.WriteTimestamp(queries[1], VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
                        measured.queries.push_back(queries);
                    }
                }
                gpu_->Vulkan().Kick();
            }
        }
    }
    if (!depthOnly) {
        c.glassSlicing.nextCount = (c.glassSlicing.nextCount + 1u) % CrowdSliceCounts;
        if (c.glassSlicing.pending.size() < 32u) c.glassSlicing.pending.push_back(std::move(measured));
    }
    CrowdSubmit();
}

}  // namespace foreverviewer
