#include "app/vk/cull.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <string>

namespace foreverviewer::vk {

namespace {

const char *const HiZFirstSource = R"glsl(#version 450
layout(local_size_x = 8, local_size_y = 8) in;
uniform sampler2D uDepth;
layout(r32f, binding = 0) writeonly uniform image2D uLevel;
uniform ivec4 uSize;  // source width, height; level width, height
void main() {
    ivec2 texel = ivec2(gl_GlobalInvocationID.xy);
    if (any(greaterThanEqual(texel, uSize.zw))) return;
    float deepest = 0.0;
    for (int y = 0; y < 2; ++y) {
        for (int x = 0; x < 2; ++x) {
            ivec2 pixel = texel * 2 + ivec2(x, y);
            if (all(lessThan(pixel, uSize.xy))) deepest = max(deepest, texelFetch(uDepth, pixel, 0).r);
        }
    }
    imageStore(uLevel, texel, vec4(deepest));
}
)glsl";

const char *const HiZNextSource = R"glsl(#version 450
layout(local_size_x = 8, local_size_y = 8) in;
layout(r32f, binding = 0) readonly uniform image2D uSource;
layout(r32f, binding = 1) writeonly uniform image2D uLevel;
uniform ivec4 uSize;  // level width, height; source level width, height
void main() {
    ivec2 texel = ivec2(gl_GlobalInvocationID.xy);
    if (any(greaterThanEqual(texel, uSize.xy))) return;
    // A side already one texel wide repeats it.
    ivec2 low = min(texel * 2, uSize.zw - 1), high = min(texel * 2 + 1, uSize.zw - 1);
    float deepest = max(max(imageLoad(uSource, low).r, imageLoad(uSource, ivec2(high.x, low.y)).r),
                        max(imageLoad(uSource, ivec2(low.x, high.y)).r, imageLoad(uSource, high).r));
    imageStore(uLevel, texel, vec4(deepest));
}
)glsl";

// The cull kernels' shared part: the test of one box against a view
// (0 kept, 1 outside the frustum or a clip plane, 2 hidden behind Hi-Z),
// counting into `counters` when asked.
const char *const CullCommon = R"glsl(
layout(std430, binding = 4) buffer Counters { uint counters[]; };
uniform sampler2D uHiz;
uniform ivec4 uHizInfo;   // source width, height, levels, unused

struct CullView {
    mat4 clip;
    vec4 viewport;   // VkViewport x, y, width, height
    vec4 depth;      // minDepth, maxDepth, Hi-Z margin, 1 when clip z is -w..w
    vec4 planes[4];  // user clip planes, world space
    int planeCount;
    bool hiz;
    bool count;
    vec2 margin;     // NDC x, y the draws' positions may move by (times |w|)
    bool depthPlanes;
};

const float Relative = 1.0e-5;

// `value` beyond `limit` by more than rounding.
bool beyond(float value, float limit) { return value - limit > Relative * (abs(value) + abs(limit)); }

uint cullBox(vec3 center, vec3 half_, uint boxFlags, CullView view) {
    if ((boxFlags & 19u) == 0u) return 0u;
    if (view.count) atomicAdd(counters[0], 1u);
    // World-space clip planes need a world box.
    if ((boxFlags & 48u) == 16u) {
        for (int p = 0; p < view.planeCount; ++p) {
            vec4 plane = view.planes[p];
            // The box's largest distance to the plane.
            float centre = dot(plane.xyz, center), reach = dot(abs(plane.xyz), half_);
            if (beyond(-plane.w, centre + reach)) {
                if (view.count) atomicAdd(counters[1], 1u);
                return 1u;
            }
        }
    }
    vec4 corners[8];
    for (int k = 0; k < 8; ++k) {
        vec3 sign_ = vec3((k & 1) != 0 ? 1.0 : -1.0, (k & 2) != 0 ? 1.0 : -1.0, (k & 4) != 0 ? 1.0 : -1.0);
        corners[k] = view.clip * vec4(center + sign_ * half_, 1.0);
    }
    if ((boxFlags & 1u) != 0u) {
        bool nearZero = view.depth.w == 0.0 || (boxFlags & 64u) != 0u;
        bool outX0 = true, outX1 = true, outY0 = true, outY1 = true;
        bool outZ0 = view.depthPlanes, outZ1 = view.depthPlanes;
        // Beyond a plane by more than the margin: x - w > m |w| holds for
        // the whole hull when it holds at every corner, and then for the
        // moved position x + d w (|d| <= m) too.
        for (int k = 0; k < 8; ++k) {
            vec4 c = corners[k];
            vec2 slack = view.margin * abs(c.w);
            outX0 = outX0 && beyond(-c.w - slack.x, c.x);
            outX1 = outX1 && beyond(c.x - slack.x, c.w);
            outY0 = outY0 && beyond(-c.w - slack.y, c.y);
            outY1 = outY1 && beyond(c.y - slack.y, c.w);
            outZ0 = outZ0 && beyond(nearZero ? 0.0 : -c.w, c.z);
            outZ1 = outZ1 && beyond(c.z, c.w);
        }
        if (outX0 || outX1 || outY0 || outY1 || outZ0 || outZ1) {
            if (view.count) atomicAdd(counters[1], 1u);
            return 1u;
        }
    }
    if ((boxFlags & 6u) != 2u || !view.hiz) return 0u;
    float minX = 3.0e38, minY = 3.0e38, maxX = -3.0e38, maxY = -3.0e38, nearest = 3.0e38;
    for (int k = 0; k < 8; ++k) {
        vec4 c = corners[k];
        if (!(c.w > 1.0e-6)) return 0u;
        vec3 ndc = c.xyz / c.w;
        float x = view.viewport.x + (ndc.x + 1.0) * 0.5 * view.viewport.z;
        float y = view.viewport.y + (((boxFlags & 128u) != 0u ? -ndc.y : ndc.y) + 1.0) * 0.5 * view.viewport.w;
        float z = view.depth.w != 0.0 && (boxFlags & 64u) == 0u ? (ndc.z + 1.0) * 0.5 : ndc.z;
        z = view.depth.x + (view.depth.y - view.depth.x) * z;
        minX = min(minX, x); maxX = max(maxX, x);
        minY = min(minY, y); maxY = max(maxY, y);
        nearest = min(nearest, z);
    }
    // Pixels whose centres the rectangle can reach, one more each side.
    ivec2 size = uHizInfo.xy;
    if (maxX < -1.0 || maxY < -1.0 || minX > float(size.x) + 1.0 || minY > float(size.y) + 1.0) return 0u;
    // The margin in pixels, rounded up, widens it further.
    ivec2 extra = ivec2(ceil(view.margin * abs(view.viewport.zw) * 0.5));
    ivec2 low = clamp(ivec2(floor(vec2(minX, minY))) - 1 - extra, ivec2(0), size - 1);
    ivec2 high = clamp(ivec2(floor(vec2(maxX, maxY))) + 1 + extra, ivec2(0), size - 1);
    int level = 0;
    while (level + 1 < uHizInfo.z &&
            any(greaterThan((high >> (level + 1)) - (low >> (level + 1)), ivec2(3)))) ++level;
    ivec2 first = low >> (level + 1), last = high >> (level + 1);
    float deepest = 0.0;
    for (int y = first.y; y <= last.y; ++y)
        for (int x = first.x; x <= last.x; ++x)
            deepest = max(deepest, texelFetch(uHiz, ivec2(x, y), level).r);
    if (nearest - view.depth.z > deepest) {
        if (view.count) atomicAdd(counters[2], 1u);
        return 2u;
    }
    return 0u;
}
)glsl";

// Windows given at once: values in constants, buffers bound per window.
const char *const CullWindowCommon = R"glsl(
// VkDrawIndexedIndirectCommand: indexCount, instanceCount, firstIndex, vertexOffset, firstInstance.
layout(std430, binding = 0) readonly buffer Commands { uint inWords[]; };
layout(std430, binding = 1) readonly buffer Records { vec4 records[]; };
layout(std430, binding = 2) readonly buffer Flags { uint flags[]; };
layout(std430, binding = 3) buffer Output { uint outWords[]; };
uniform mat4 uClip;
uniform vec4 uViewport;
uniform vec4 uDepth;
uniform ivec4 uOptions;   // count, use Hi-Z, count results, clip planes
uniform ivec4 uRecord;    // stride and bounds offset in vec4, flags for all (no flags buffer), 1 with flags
uniform ivec4 uWords;     // first command word, first output word, first record vec4, first input slot
uniform vec4 uPlanes[4];
uniform vec4 uMargin;     // NDC margin x, y; 1 to test the depth planes

uint cullRecord(uint record) {
    CullView view = CullView(uClip, uViewport, uDepth, uPlanes, uOptions.w, uOptions.y != 0, uOptions.z != 0,
                             uMargin.xy, uMargin.z != 0.0);
    uint at = uint(uWords.z) + record * uint(uRecord.x) + uint(uRecord.y);
    uint boxFlags = uRecord.w != 0 ? flags[record] : uint(uRecord.z);
    // A record's own clip matrix: the four vec4 before its bounds.
    if ((boxFlags & 32u) != 0u) view.clip = mat4(records[at - 4u], records[at - 3u], records[at - 2u], records[at - 1u]);
    return cullBox(records[at].xyz, records[at + 1u].xyz, boxFlags, view);
}
)glsl";

// One command per invocation: firstInstance is the record.
const char *const CullMain = R"glsl(
layout(local_size_x = 64) in;
void main() {
    uint index = (gl_WorkGroupID.y * gl_NumWorkGroups.x + gl_WorkGroupID.x) * 64u + gl_LocalInvocationID.x;
    if (index >= uint(uOptions.x)) return;
    uint source = uint(uWords.x) + index * 5u;
    uint base = uint(uWords.y) + index * 5u;
    for (uint i = 0u; i < 5u; ++i) outWords[base + i] = inWords[source + i];
    // Its instances' records, firstInstance on: dropped when all are.
    uint instances = inWords[source + 1u], first = inWords[source + 4u];
    bool keep = instances == 0u;
    for (uint instance = 0u; instance < instances && !keep; ++instance) keep = cullRecord(first + instance) == 0u;
    if (!keep) outWords[base + 1u] = 0u;
}
)glsl";

// One command per workgroup: its instance slots name records; the kept
// ones are packed, in order, at the start of its slots in the output.
const char *const CullInstancedMain = R"glsl(
layout(local_size_x = 64) in;
layout(std430, binding = 5) readonly buffer Slots { uint slots[]; };
layout(std430, binding = 6) writeonly buffer OutputSlots { uint outSlots[]; };
shared uint sums[64];
void main() {
    uint lane = gl_LocalInvocationID.x;
    uint command = gl_WorkGroupID.y * gl_NumWorkGroups.x + gl_WorkGroupID.x;
    if (command >= uint(uOptions.x)) return;
    uint source = uint(uWords.x) + command * 5u;
    uint base = uint(uWords.y) + command * 5u;
    uint instances = inWords[source + 1u], firstInstance = inWords[source + 4u];
    uint written = 0u;
    for (uint chunk = 0u; chunk < instances; chunk += 64u) {
        uint index = chunk + lane;
        uint record = 0u;
        bool keep = false;
        if (index < instances) {
            record = slots[uint(uWords.w) + firstInstance + index];
            keep = cullRecord(record) == 0u;
        }
        sums[lane] = keep ? 1u : 0u;
        barrier();
        for (uint step = 1u; step < 64u; step <<= 1u) {
            uint add = lane >= step ? sums[lane - step] : 0u;
            barrier();
            sums[lane] += add;
            barrier();
        }
        if (keep) outSlots[firstInstance + written + sums[lane] - 1u] = record;
        written += sums[63];
        barrier();
    }
    if (lane < 5u) outWords[base + lane] = lane == 1u ? written : inWords[source + lane];
}
)glsl";

// Runs added while a pass records (Culler::Reserve/Add): one workgroup per
// run, reading its commands, records and flags by the addresses the run
// table gives; its kept commands packed, in order, into the output and
// their number into counts.
const char *const CullRunsHeader = "#version 450\n#extension GL_EXT_buffer_reference : require\n"
                                   "#extension GL_EXT_buffer_reference_uvec2 : require\n";
const char *const CullRunsMain = R"glsl(
layout(local_size_x = 64) in;
layout(buffer_reference, std430, buffer_reference_align = 4) readonly buffer Words { uint words[]; };
layout(buffer_reference, std430, buffer_reference_align = 16) readonly buffer Vectors { vec4 vectors[]; };
// Per run, 16 words: commands address (2), count, records address (2),
// stride, bounds offset, flags address (2; 0: none), flags for all, view,
// output command, count index, slots address (2; 0: identity), first
// output slot (~0: not instanced).
layout(std430, binding = 2) readonly buffer Runs { uint runs[]; };
// Per view, 12 vec4: clip (4), viewport, depth, planes (4), (plane count, hi-z, unused, unused),
// (NDC margin x, y, depth planes, unused).
layout(std430, binding = 3) readonly buffer Views { vec4 views[]; };
layout(std430, binding = 5) writeonly buffer Output { uint outWords[]; };
layout(std430, binding = 6) writeonly buffer Counts { uint counts[]; };
layout(std430, binding = 0) writeonly buffer OutputSlots { uint outSlots[]; };
// Per pass: dispatch size (3 words), first run, run count.
layout(std430, binding = 7) readonly buffer Pass { uint pass[]; };
uniform ivec4 uOptions;   // pass words offset, count results, unused, unused
shared uint sums[64];
void main() {
    uint lane = gl_LocalInvocationID.x;
    uint passWord = uint(uOptions.x);
    uint local = gl_WorkGroupID.y * gl_NumWorkGroups.x + gl_WorkGroupID.x;
    if (local >= pass[passWord + 4u]) return;
    uint run = (pass[passWord + 3u] + local) * 16u;
    Words commands = Words(uvec2(runs[run], runs[run + 1u]));
    uint count = runs[run + 2u];
    Vectors records = Vectors(uvec2(runs[run + 3u], runs[run + 4u]));
    uint stride = runs[run + 5u], boundsOffset = runs[run + 6u];
    uvec2 flagsAddress = uvec2(runs[run + 7u], runs[run + 8u]);
    bool hasFlags = flagsAddress != uvec2(0u);
    Words flags = Words(flagsAddress);
    uint allFlags = runs[run + 9u], viewBase = runs[run + 10u] * 12u, output_ = runs[run + 11u] * 5u;
    vec4 options = views[viewBase + 10u];
    CullView view = CullView(mat4(views[viewBase], views[viewBase + 1u], views[viewBase + 2u], views[viewBase + 3u]),
                             views[viewBase + 4u], views[viewBase + 5u],
                             vec4[4](views[viewBase + 6u], views[viewBase + 7u], views[viewBase + 8u],
                                     views[viewBase + 9u]),
                             int(options.x), options.y != 0.0, uOptions.y != 0, views[viewBase + 11u].xy,
                             views[viewBase + 11u].z != 0.0);
    uint written = 0u;
    uint outSlotBase = runs[run + 15u];
    if (outSlotBase != 0xffffffffu) {
        // Instanced: each command's instance slots name records (identity
        // without a slots buffer); kept ones packed from its firstInstance.
        uvec2 slotsAddress = uvec2(runs[run + 13u], runs[run + 14u]);
        Words slots = Words(slotsAddress);
        for (uint c = 0u; c < count; ++c) {
            uint instances = commands.words[c * 5u + 1u], firstInstance = commands.words[c * 5u + 4u];
            uint kept = 0u;
            for (uint chunk = 0u; chunk < instances; chunk += 64u) {
                uint index = chunk + lane;
                uint record = 0u;
                bool keep = false;
                if (index < instances) {
                    uint slot = firstInstance + index;
                    record = slotsAddress != uvec2(0u) ? slots.words[slot] : slot;
                    uint at = record * stride + boundsOffset;
                    uint boxFlags = hasFlags ? flags.words[record] : allFlags;
                    CullView own = view;
                    if ((boxFlags & 32u) != 0u)
                        own.clip = mat4(records.vectors[at - 4u], records.vectors[at - 3u], records.vectors[at - 2u],
                                        records.vectors[at - 1u]);
                    keep = cullBox(records.vectors[at].xyz, records.vectors[at + 1u].xyz, boxFlags, own) == 0u;
                }
                sums[lane] = keep ? 1u : 0u;
                barrier();
                for (uint step = 1u; step < 64u; step <<= 1u) {
                    uint add = lane >= step ? sums[lane - step] : 0u;
                    barrier();
                    sums[lane] += add;
                    barrier();
                }
                if (keep) outSlots[outSlotBase + firstInstance + kept + sums[lane] - 1u] = record;
                kept += sums[63];
                barrier();
            }
            if (kept != 0u) {
                if (lane < 5u)
                    outWords[output_ + written * 5u + lane] = lane == 1u ? kept : commands.words[c * 5u + lane];
                ++written;
            }
        }
        // The rest of the run's commands draw nothing (for drivers drawing
    // the output without its count).
    for (uint rest = written + lane; rest < count; rest += 64u)
        for (uint i = 0u; i < 5u; ++i) outWords[output_ + rest * 5u + i] = 0u;
    if (lane == 0u) counts[runs[run + 12u]] = written;
        return;
    }
    for (uint chunk = 0u; chunk < count; chunk += 64u) {
        uint index = chunk + lane;
        uint command[5];
        bool keep = false;
        if (index < count) {
            for (uint i = 0u; i < 5u; ++i) command[i] = commands.words[index * 5u + i];
            // Its instances' records, firstInstance on: dropped when all are.
            for (uint instance = 0u; instance < command[1] && !keep; ++instance) {
                uint record = command[4] + instance;
                uint at = record * stride + boundsOffset;
                uint boxFlags = hasFlags ? flags.words[record] : allFlags;
                CullView own = view;
                if ((boxFlags & 32u) != 0u)
                    own.clip = mat4(records.vectors[at - 4u], records.vectors[at - 3u], records.vectors[at - 2u],
                                    records.vectors[at - 1u]);
                keep = cullBox(records.vectors[at].xyz, records.vectors[at + 1u].xyz, boxFlags, own) == 0u;
            }
        }
        sums[lane] = keep ? 1u : 0u;
        barrier();
        for (uint step = 1u; step < 64u; step <<= 1u) {
            uint add = lane >= step ? sums[lane - step] : 0u;
            barrier();
            sums[lane] += add;
            barrier();
        }
        if (keep) {
            uint at = output_ + (written + sums[lane] - 1u) * 5u;
            for (uint i = 0u; i < 5u; ++i) outWords[at + i] = command[i];
        }
        written += sums[63];
        barrier();
    }
    // The rest of the run's commands draw nothing (for drivers drawing
    // the output without its count).
    for (uint rest = written + lane; rest < count; rest += 64u)
        for (uint i = 0u; i < 5u; ++i) outWords[output_ + rest * 5u + i] = 0u;
    if (lane == 0u) counts[runs[run + 12u]] = written;
}
)glsl";

// Packs each group's kept commands (instanceCount != 0) to its start, in
// order, and writes how many. In place: a chunk's commands are all read
// before any is written, and a command moves only to an earlier place.
const char *const CompactSource = R"glsl(#version 450
layout(local_size_x = 256) in;
layout(std430, binding = 0) buffer Output { uint words[]; };
layout(std430, binding = 1) readonly buffer Groups { uvec2 groups[]; };
layout(std430, binding = 2) writeonly buffer Counts { uint counts[]; };
uniform ivec4 uCompact;  // first output word, first group, first count, unused
shared uint sums[256];
void main() {
    uint lane = gl_LocalInvocationID.x;
    uvec2 group = groups[uint(uCompact.y) + gl_WorkGroupID.x];
    uint written = 0u;
    for (uint chunk = 0u; chunk < group.y; chunk += 256u) {
        uint index = chunk + lane;
        uint command[5];
        bool keep = false;
        if (index < group.y) {
            uint base = uint(uCompact.x) + (group.x + index) * 5u;
            for (uint i = 0u; i < 5u; ++i) command[i] = words[base + i];
            keep = command[1] != 0u;
        }
        sums[lane] = keep ? 1u : 0u;
        barrier();
        for (uint step = 1u; step < 256u; step <<= 1u) {
            uint add = lane >= step ? sums[lane - step] : 0u;
            barrier();
            sums[lane] += add;
            barrier();
        }
        if (keep) {
            uint base = uint(uCompact.x) + (group.x + written + sums[lane] - 1u) * 5u;
            for (uint i = 0u; i < 5u; ++i) words[base + i] = command[i];
        }
        written += sums[255];
        barrier();
    }
    if (lane == 0u) counts[uint(uCompact.z) + gl_WorkGroupID.x] = written;
}
)glsl";

std::unique_ptr<Program> BuildCompute(Gpu &gpu, const char *name, const char *source) {
    ProgramSources sources;
    sources.name = name;
    sources.compute = source;
    std::string error;
    auto program = Program::Build(gpu.GetDevice(), sources, &error);
    if (!program) throw std::runtime_error(std::string(name) + ": " + error);
    return program;
}

std::uint32_t PowerOfTwoAtLeast(std::uint32_t value) {
    std::uint32_t result = 1u;
    while (result < value) result <<= 1u;
    return result;
}

// Window depths a stored depth of `format` may stand for, with room for
// the difference between this projection and the vertex shaders'.
float FormatMargin(VkFormat format) {
    switch (format) {
    case VK_FORMAT_D16_UNORM:
    case VK_FORMAT_D16_UNORM_S8_UINT:
        return 4.0f / 65535.0f;
    case VK_FORMAT_X8_D24_UNORM_PACK32:
    case VK_FORMAT_D24_UNORM_S8_UINT:
        return 4.0f / 16777215.0f + 1.0e-6f;
    default:
        return 4.0e-6f;
    }
}

constexpr std::uint32_t CounterWords = 4u;

// The view's pixel margin in NDC units per axis.
std::array<float, 2> NdcMargin(const CullView &view) {
    const auto ndc = [&](float size) { return size != 0.0f ? 2.0f * view.marginPixels / std::fabs(size) : 0.0f; };
    return {ndc(view.viewport[2]), ndc(view.viewport[3])};
}
constexpr VkDeviceSize CommandBytes = sizeof(VkDrawIndexedIndirectCommand);
// Storage buffer offsets: a multiple of every device's minimum alignment.
constexpr VkDeviceSize OutputAlignment = 256u;

}  // namespace

// Every binding a kernel could read names a live buffer: earlier windows'
// buffers may be gone.
static void ClearStorage(Gpu &gpu, DrawState &values) {
    for (std::uint32_t binding = 0u; binding < StorageBufferBindings; ++binding)
        values.StorageBuffer(binding, gpu.Dummy());
}

HiZ::HiZ(Gpu &gpu) : gpu_(gpu), values_(gpu) {
    first_ = BuildCompute(gpu, "hi-z first level", HiZFirstSource);
    next_ = BuildCompute(gpu, "hi-z next level", HiZNextSource);
    firstSource_ = first_->Sampler("uDepth");
    firstSize_ = first_->Uniform("uSize");
    nextSize_ = next_->Uniform("uSize");
}

HiZ::~HiZ() {
    if (texture_ != 0u) gpu_.DestroyTexture(texture_);
}

bool HiZ::Fits(TextureId depth) const {
    Image &source = gpu_.ImageOf(depth);
    return texture_ != 0u && width_ == PowerOfTwoAtLeast((source.Width() + 1u) / 2u) &&
           height_ == PowerOfTwoAtLeast((source.Height() + 1u) / 2u);
}

void HiZ::Reserve(TextureId depth) {
    Image &source = gpu_.ImageOf(depth);
    const std::uint32_t width = PowerOfTwoAtLeast((source.Width() + 1u) / 2u);
    const std::uint32_t height = PowerOfTwoAtLeast((source.Height() + 1u) / 2u);
    if (texture_ != 0u && width == width_ && height == height_) return;
    if (texture_ != 0u) gpu_.DestroyTexture(texture_);
    levels_ = 1u;
    while ((std::max(width, height) >> (levels_ - 1u)) > 1u) ++levels_;
    ImageDesc desc;
    desc.format = VK_FORMAT_R32_SFLOAT;
    desc.width = width;
    desc.height = height;
    desc.mipLevels = levels_;
    desc.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT;
    texture_ = gpu_.CreateTexture(desc, "hi-z");
    width_ = width;
    height_ = height;
}

void HiZ::Build(TextureId depth) {
    Image &source = gpu_.ImageOf(depth);
    const std::uint32_t sourceWidth = source.Width(), sourceHeight = source.Height();
    if (source.Desc().samples != VK_SAMPLE_COUNT_1_BIT || !source.IsDepth())
        throw std::invalid_argument("Hi-Z needs a single-sample depth image");
    const std::uint32_t width = PowerOfTwoAtLeast((sourceWidth + 1u) / 2u);
    const std::uint32_t height = PowerOfTwoAtLeast((sourceHeight + 1u) / 2u);
    if (texture_ == 0u || width != width_ || height != height_) {
        if (texture_ != 0u) gpu_.DestroyTexture(texture_);
        levels_ = 1u;
        while ((std::max(width, height) >> (levels_ - 1u)) > 1u) ++levels_;
        ImageDesc desc;
        desc.format = VK_FORMAT_R32_SFLOAT;
        desc.width = width;
        desc.height = height;
        desc.mipLevels = levels_;
        desc.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT;
        texture_ = gpu_.CreateTexture(desc, "hi-z");
        width_ = width;
        height_ = height;
    }
    sourceWidth_ = sourceWidth;
    sourceHeight_ = sourceHeight;
    margin_ = FormatMargin(source.Desc().format);

    source.Transition(gpu_.Outside(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    SamplerDesc point;
    point.magFilter = point.minFilter = VK_FILTER_NEAREST;
    point.compare = false;
    Image &pyramid = gpu_.ImageOf(texture_);
    values_.UseProgram(first_.get());
    values_.SetTexture(firstSource_, depth, point);
    values_.Set(firstSize_, static_cast<int>(sourceWidth), static_cast<int>(sourceHeight),
                static_cast<int>(width), static_cast<int>(height));
    gpu_.Dispatch(*first_, values_, {{first_->StorageImage("uLevel"), &pyramid, 0u}}, (width + 7u) / 8u,
                  (height + 7u) / 8u);
    values_.UseProgram(next_.get());
    const int sourceSlot = next_->StorageImage("uSource"), levelSlot = next_->StorageImage("uLevel");
    for (std::uint32_t level = 1u; level < levels_; ++level) {
        const std::uint32_t w = std::max(1u, width >> level), h = std::max(1u, height >> level);
        values_.Set(nextSize_, static_cast<int>(w), static_cast<int>(h),
                    static_cast<int>(std::max(1u, width >> (level - 1u))),
                    static_cast<int>(std::max(1u, height >> (level - 1u))));
        gpu_.Dispatch(*next_, values_, {{sourceSlot, &pyramid, level - 1u}, {levelSlot, &pyramid, level}},
                      (w + 7u) / 8u, (h + 7u) / 8u);
    }
}

Culler::Culler(Gpu &gpu) : gpu_(gpu), values_(gpu) {
    VkPhysicalDeviceDriverProperties driver{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES};
    VkPhysicalDeviceProperties2 properties{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
    properties.pNext = &driver;
    vkGetPhysicalDeviceProperties2(gpu.GetDevice().Physical(), &properties);
    countDraws_ = driver.driverID != VK_DRIVER_ID_MESA_LLVMPIPE;
    const auto build = [&](CullProgram &cull, const char *name, const char *main) {
        cull.program = BuildCompute(gpu, name,
                                    (std::string("#version 450\n") + CullCommon + CullWindowCommon + main).c_str());
        cull.clip = cull.program->Uniform("uClip");
        cull.viewport = cull.program->Uniform("uViewport");
        cull.depth = cull.program->Uniform("uDepth");
        cull.options = cull.program->Uniform("uOptions");
        cull.record = cull.program->Uniform("uRecord");
        cull.words = cull.program->Uniform("uWords");
        cull.planes = cull.program->Uniform("uPlanes");
        cull.margin = cull.program->Uniform("uMargin");
        cull.hizTexture = cull.program->Sampler("uHiz");
        cull.hizInfo = cull.program->Uniform("uHizInfo");
    };
    build(program_, "draw cull", CullMain);
    build(instanced_, "instanced draw cull", CullInstancedMain);
    compact_ = BuildCompute(gpu, "draw compact", CompactSource);
    compactWords_ = compact_->Uniform("uCompact");
    // Pass runs are read by address and drawn with indirect counts.
    if (gpu.GetDevice().Capabilities().bufferDeviceAddress && gpu.GetDevice().Capabilities().drawIndirectCount) {
        runsProgram_ = BuildCompute(gpu, "pass draw cull",
                                    (std::string(CullRunsHeader) + CullCommon + CullRunsMain).c_str());
        runsOptions_ = runsProgram_->Uniform("uOptions");
        runsHiz_ = runsProgram_->Sampler("uHiz");
        runsHizInfo_ = runsProgram_->Uniform("uHizInfo");
    }
    counters_ = gpu.CreateBuffer(sizeof(std::uint32_t) * CounterWords * FramesInFlight,
                                 VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                 MemoryUse::Readback);
    std::memset(gpu.Buf(counters_).buffer.Mapped(), 0, sizeof(std::uint32_t) * CounterWords * FramesInFlight);
    gpu.Buf(counters_).buffer.Flush();
}

Culler::~Culler() {
    gpu_.DestroyBuffer(counters_);
    for (const auto *buffers : {&outputs_, &groups_, &counts_, &slots_})
        for (BufferId buffer : *buffers)
            if (buffer != 0u) gpu_.DestroyBuffer(buffer);
    for (RunFrame &frame : runFrames_)
        for (BufferId buffer : {frame.runs, frame.views, frame.passes, frame.output, frame.counts, frame.slots})
            if (buffer != 0u) gpu_.DestroyBuffer(buffer);
}

VkDeviceSize Culler::StartFrame(VkCommandBuffer commands, std::uint32_t slot, std::uint64_t number) {
    // Each frame counts in its slot; the frame FramesInFlight before this
    // one, which used it last, has retired: read its counts, then clear.
    const VkDeviceSize countersOffset = sizeof(std::uint32_t) * CounterWords * slot;
    if (counting_ && countedFrame_ != number) {
        countedFrame_ = number;
        if (slotCounted_[slot]) {
            const Buffer &buffer = gpu_.Buf(counters_).buffer;
            buffer.Invalidate();
            std::uint32_t words[CounterWords];
            std::memcpy(words, buffer.Mapped() + countersOffset, sizeof(words));
            lastCounts_ = {words[0], words[1], words[2]};
        }
        slotCounted_[slot] = true;
        vkCmdFillBuffer(commands, gpu_.Handle(counters_), countersOffset, sizeof(std::uint32_t) * CounterWords, 0u);
    }
    return countersOffset;
}

namespace {
constexpr std::uint32_t RunWords = 16u, ViewVectors = 12u, PassWords = 8u;
}

Culler::RunFrame &Culler::RunsOf(Frame &frame) {
    RunFrame &runs = runFrames_[frame.Number() % FramesInFlight];
    if (runs.number == frame.Number()) return runs;
    // This slot's last frame has retired: grow to what it asked for.
    const auto grow = [&](BufferId &buffer, std::uint32_t &capacity, std::uint32_t wanted, std::uint32_t floor,
                          VkDeviceSize unit, VkBufferUsageFlags usage, MemoryUse use) {
        if (buffer != 0u && wanted <= capacity) return;
        if (buffer != 0u) gpu_.DestroyBuffer(buffer);
        capacity = std::max(floor, wanted + wanted / 2u);
        buffer = gpu_.CreateBuffer(VkDeviceSize(capacity) * unit, usage, use);
    };
    const VkBufferUsageFlags storage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    std::uint32_t runCapacity = runs.runCapacity;
    grow(runs.runs, runs.runCapacity, runs.runCount.load(), 4096u, RunWords * 4u, storage, MemoryUse::Upload);
    grow(runs.counts, runCapacity, runs.runCount.load(), 4096u, 4u, storage | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT,
         MemoryUse::Device);
    grow(runs.views, runs.viewCapacity, runs.viewCount.load(), 256u, ViewVectors * 16u, storage, MemoryUse::Upload);
    grow(runs.output, runs.commandCapacity, runs.commandCount.load(), 65536u, CommandBytes,
         storage | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT, MemoryUse::Device);
    grow(runs.slots, runs.slotCapacity, runs.slotCount.load(), 65536u, 4u, storage, MemoryUse::Device);
    if (runs.passes == 0u)
        runs.passes = gpu_.CreateBuffer(VkDeviceSize(MaxPasses) * PassWords * 4u,
                                        storage | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT, MemoryUse::Upload);
    runs.number = frame.Number();
    runs.runCount = 0u;
    runs.viewCount = 0u;
    runs.commandCount = 0u;
    runs.slotCount = 0u;
    runs.passCount = 0u;
    return runs;
}

CullPass *Culler::Reserve(const HiZ *hiz) {
    Frame *frame = gpu_.CurrentFrame();
    if (frame == nullptr) throw std::logic_error("Culler::Reserve outside a frame");
    if (!runsProgram_) return nullptr;
    RunFrame &runs = RunsOf(*frame);
    if (runs.passCount >= MaxPasses) return nullptr;
    VkCommandBuffer commands = gpu_.Outside();
    const auto slot = static_cast<std::uint32_t>(frame->Number() % FramesInFlight);
    const VkDeviceSize countersOffset = StartFrame(commands, slot, frame->Number());
    Pass &pass = runs.passList[runs.passCount];
    pass = {&runs, runs.passCount++, runs.runCount.load(), hiz};
    // Nothing to do until Close says otherwise.
    const Buffer &passes = gpu_.Buf(runs.passes).buffer;
    const std::uint32_t words[PassWords] = {0u, 1u, 1u, pass.firstRun, 0u, 0u, 0u, 0u};
    std::memcpy(passes.Mapped() + VkDeviceSize(pass.index) * sizeof(words), words, sizeof(words));

    VkMemoryBarrier before{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    before.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_HOST_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    before.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_INDIRECT_COMMAND_READ_BIT;
    vkCmdPipelineBarrier(commands,
                         VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_HOST_BIT |
                                 VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT |
                                 VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT, 0u, 1u, &before,
                         0u, nullptr, 0u, nullptr);
    values_.UseProgram(runsProgram_.get());
    ClearStorage(gpu_, values_);
    values_.StorageBuffer(2u, runs.runs);
    values_.StorageBuffer(3u, runs.views);
    values_.StorageBuffer(4u, counters_, countersOffset, sizeof(std::uint32_t) * CounterWords);
    values_.StorageBuffer(5u, runs.output);
    values_.StorageBuffer(6u, runs.counts);
    values_.StorageBuffer(7u, runs.passes);
    values_.StorageBuffer(0u, runs.slots);
    values_.Set(runsOptions_, static_cast<int>(pass.index * PassWords), counting_ ? 1 : 0, 0, 0);
    if (hiz != nullptr) {
        SamplerDesc point;
        point.magFilter = point.minFilter = VK_FILTER_NEAREST;
        point.mipmap = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        values_.SetTexture(runsHiz_, hiz->Texture(), point);
        values_.Set(runsHizInfo_, static_cast<int>(hiz->SourceWidth()), static_cast<int>(hiz->SourceHeight()),
                    static_cast<int>(hiz->Levels()), 0);
    } else {
        values_.SetTexture(runsHiz_, 0u);
        values_.Set(runsHizInfo_, 1, 1, 1, 0);
    }
    gpu_.DispatchIndirect(*runsProgram_, values_, gpu_.Handle(runs.passes),
                          VkDeviceSize(pass.index) * PassWords * 4u);

    VkMemoryBarrier after{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    after.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    after.dstAccessMask = VK_ACCESS_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT |
                                 VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         0u, 1u, &after, 0u, nullptr, 0u, nullptr);
    return &pass;
}

std::uint32_t Culler::View(Pass *pass, const CullView &view) {
    if (pass == nullptr) return ~0u;
    RunFrame &runs = *static_cast<RunFrame *>(pass->frame);
    const std::uint32_t index = runs.viewCount.fetch_add(1u);
    if (index >= runs.viewCapacity) return ~0u;
    float vectors[ViewVectors * 4u] = {};
    std::memcpy(vectors, view.clip.data(), 64u);
    std::memcpy(vectors + 16, view.viewport.data(), 16u);
    vectors[20] = view.depthRange[0];
    vectors[21] = view.depthRange[1];
    vectors[22] = pass->hiz != nullptr ? pass->hiz->DepthMargin() : 0.0f;
    vectors[23] = view.negativeOneToOne ? 1.0f : 0.0f;
    std::memcpy(vectors + 24, view.planes.data(), 64u);
    vectors[40] = static_cast<float>(std::min(view.planeCount, 4u));
    vectors[41] = pass->hiz != nullptr ? 1.0f : 0.0f;
    const auto margin = NdcMargin(view);
    vectors[44] = margin[0];
    vectors[45] = margin[1];
    vectors[46] = view.depthPlanes ? 1.0f : 0.0f;
    std::memcpy(gpu_.Buf(runs.views).buffer.Mapped() + VkDeviceSize(index) * sizeof(vectors), vectors,
                sizeof(vectors));
    return index;
}

CullOutput Culler::Unculled(const CullRun &run) {
    CullOutput output{run.commands, run.commandsOffset};
    output.slots = run.slots;
    output.slotsOffset = run.slotsOffset;
    return output;
}

CullOutput Culler::Add(Pass *pass, const CullRun &run) {
    if (pass == nullptr || run.view == ~0u) return Unculled(run);
    if (run.commandsOffset % 4u != 0u || run.recordsOffset % 16u != 0u || run.flagsOffset % 4u != 0u)
        throw std::invalid_argument("Culler: misaligned run");
    RunFrame &runs = *static_cast<RunFrame *>(pass->frame);
    const std::uint32_t index = runs.runCount.fetch_add(1u);
    if (index >= runs.runCapacity) return Unculled(run);
    const std::uint32_t first = runs.commandCount.fetch_add(run.count);
    // Instanced runs' slots start where a storage binding may (256 bytes).
    const std::uint32_t slotWords = run.instanced ? (run.slotCount + 63u) / 64u * 64u : 0u;
    const std::uint32_t firstSlot = slotWords != 0u ? runs.slotCount.fetch_add(slotWords) : 0u;
    const bool room = std::uint64_t(first) + run.count <= runs.commandCapacity &&
            std::uint64_t(firstSlot) + slotWords <= runs.slotCapacity;
    const auto address = [&](VkBuffer buffer, VkDeviceSize offset) -> std::uint64_t {
        if (buffer == VK_NULL_HANDLE) return 0u;
        VkBufferDeviceAddressInfo info{VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO};
        info.buffer = buffer;
        return vkGetBufferDeviceAddress(gpu_.GetDevice().Handle(), &info) + offset;
    };
    const std::uint64_t commands = address(run.commands, run.commandsOffset);
    const std::uint64_t records = address(run.records, run.recordsOffset);
    const std::uint64_t flags = address(run.flags, run.flagsOffset);
    const std::uint64_t slots = address(run.slots, run.slotsOffset);
    const std::uint32_t words[RunWords] = {
            static_cast<std::uint32_t>(commands), static_cast<std::uint32_t>(commands >> 32u),
            room ? run.count : 0u, static_cast<std::uint32_t>(records), static_cast<std::uint32_t>(records >> 32u),
            run.recordStride, run.boundsOffset, static_cast<std::uint32_t>(flags),
            static_cast<std::uint32_t>(flags >> 32u), run.windowFlags, run.view, room ? first : 0u, index,
            static_cast<std::uint32_t>(slots), static_cast<std::uint32_t>(slots >> 32u),
            run.instanced ? firstSlot : ~0u};
    std::memcpy(gpu_.Buf(runs.runs).buffer.Mapped() + VkDeviceSize(index) * sizeof(words), words, sizeof(words));
    if (!room) return Unculled(run);
    CullOutput output{gpu_.Handle(runs.output), VkDeviceSize(first) * CommandBytes, gpu_.Handle(runs.counts),
                      VkDeviceSize(index) * 4u};
    if (run.instanced) {
        output.slots = gpu_.Handle(runs.slots);
        output.slotsOffset = VkDeviceSize(firstSlot) * 4u;
    }
    return output;
}

void Culler::Close(Pass *pass) {
    if (pass == nullptr) return;
    RunFrame &runs = *static_cast<RunFrame *>(pass->frame);
    const std::uint32_t end = std::min(runs.runCount.load(), runs.runCapacity);
    const std::uint32_t count = end > pass->firstRun ? end - pass->firstRun : 0u;
    const std::uint32_t across = std::max(1u, std::min(count, 32768u));
    const std::uint32_t words[PassWords] = {count == 0u ? 0u : across, (count + across - 1u) / across, 1u,
                                            pass->firstRun, count, 0u, 0u, 0u};
    const Buffer &passes = gpu_.Buf(runs.passes).buffer;
    std::memcpy(passes.Mapped() + VkDeviceSize(pass->index) * sizeof(words), words, sizeof(words));
    passes.Flush();
    gpu_.Buf(runs.runs).buffer.Flush();
    gpu_.Buf(runs.views).buffer.Flush();
}

std::vector<CullOutput> Culler::Cull(const std::vector<CullWindow> &windows) {
    std::vector<CullOutput> outputs(windows.size());
    if (windows.empty()) return outputs;
    Frame *frame = gpu_.CurrentFrame();
    if (frame == nullptr) throw std::logic_error("Culler::Cull outside a frame");
    VkCommandBuffer commands = gpu_.Outside();
    const auto slot = static_cast<std::uint32_t>(frame->Number() % FramesInFlight);
    const VkDeviceSize countersOffset = StartFrame(commands, slot, frame->Number());

    // Windows without an output buffer share this frame's.
    VkDeviceSize ownBytes = 0u;
    for (const CullWindow &window : windows) {
        if (window.output == VK_NULL_HANDLE)
            ownBytes += (VkDeviceSize(window.count) * CommandBytes + OutputAlignment - 1u) / OutputAlignment *
                    OutputAlignment;
    }
    if (ownBytes > outputSizes_[slot]) {
        if (outputs_[slot] != 0u) gpu_.DestroyBuffer(outputs_[slot]);
        outputSizes_[slot] = std::max<VkDeviceSize>(ownBytes + ownBytes / 2u, 64u * 1024u);
        outputs_[slot] = gpu_.CreateBuffer(outputSizes_[slot],
                                           VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT);
    }
    VkDeviceSize ownOffset = 0u;
    for (std::size_t i = 0; i < windows.size(); ++i) {
        if (windows[i].output != VK_NULL_HANDLE) {
            outputs[i] = {windows[i].output, windows[i].outputOffset};
        } else {
            outputs[i] = {gpu_.Handle(outputs_[slot]), ownOffset};
            ownOffset += (VkDeviceSize(windows[i].count) * CommandBytes + OutputAlignment - 1u) / OutputAlignment *
                    OutputAlignment;
        }
    }

    // Instanced windows' kept slots: this frame's buffer, each window's
    // slots at an aligned offset.
    VkDeviceSize slotBytes = 0u;
    for (const CullWindow &window : windows) {
        if (window.slots != VK_NULL_HANDLE)
            slotBytes += (VkDeviceSize(window.slotCount) * 4u + OutputAlignment - 1u) / OutputAlignment *
                    OutputAlignment;
    }
    if (slotBytes > slotsSizes_[slot]) {
        if (slots_[slot] != 0u) gpu_.DestroyBuffer(slots_[slot]);
        slotsSizes_[slot] = std::max<VkDeviceSize>(slotBytes + slotBytes / 2u, 64u * 1024u);
        slots_[slot] = gpu_.CreateBuffer(slotsSizes_[slot], VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    }
    for (std::size_t i = 0, offset = 0; i < windows.size(); ++i) {
        if (windows[i].slots == VK_NULL_HANDLE) continue;
        outputs[i].slots = gpu_.Handle(slots_[slot]);
        outputs[i].slotsOffset = offset;
        offset += (VkDeviceSize(windows[i].slotCount) * 4u + OutputAlignment - 1u) / OutputAlignment * OutputAlignment;
    }

    // Groups: uploaded to this frame's buffer, counts in another, each
    // window's at its first group.
    std::vector<std::uint32_t> groupWords;
    std::vector<std::uint32_t> firstGroups(windows.size(), 0u);
    for (std::size_t i = 0; i < windows.size(); ++i) {
        firstGroups[i] = static_cast<std::uint32_t>(groupWords.size() / 2u);
        if (windows[i].groups == nullptr) continue;
        for (const CullGroup &group : *windows[i].groups) {
            if (group.firstCommand + group.commandCount > windows[i].count)
                throw std::invalid_argument("Culler: group beyond the window's commands");
            groupWords.push_back(group.firstCommand);
            groupWords.push_back(group.commandCount);
        }
    }
    if (!groupWords.empty()) {
        const VkDeviceSize bytes = groupWords.size() * sizeof(std::uint32_t);
        if (bytes > groupsSizes_[slot]) {
            for (auto *buffers : {&groups_, &counts_})
                if ((*buffers)[slot] != 0u) gpu_.DestroyBuffer((*buffers)[slot]);
            groupsSizes_[slot] = std::max<VkDeviceSize>(bytes + bytes / 2u, 4096u);
            groups_[slot] = gpu_.CreateBuffer(groupsSizes_[slot], VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                                              MemoryUse::Upload);
            counts_[slot] = gpu_.CreateBuffer(groupsSizes_[slot] / 2u + OutputAlignment,
                                              VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT);
        }
        const Buffer &upload = gpu_.Buf(groups_[slot]).buffer;
        std::memcpy(upload.Mapped(), groupWords.data(), bytes);
        upload.Flush(0u, bytes);
        for (std::size_t i = 0; i < windows.size(); ++i) {
            if (windows[i].groups == nullptr) continue;
            outputs[i].counts = gpu_.Handle(counts_[slot]);
            outputs[i].countsOffset = VkDeviceSize(firstGroups[i]) * sizeof(std::uint32_t);
        }
    }

    VkMemoryBarrier before{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    before.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_HOST_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    before.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    vkCmdPipelineBarrier(commands,
                         VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_HOST_BIT |
                                 VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT |
                                 VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0u, 1u, &before, 0u, nullptr, 0u, nullptr);

    SamplerDesc point;
    point.magFilter = point.minFilter = VK_FILTER_NEAREST;
    point.mipmap = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    point.compare = false;
    for (std::size_t i = 0; i < windows.size(); ++i) {
        const CullWindow &window = windows[i];
        if (window.count == 0u) continue;
        const bool instanced = window.slots != VK_NULL_HANDLE;
        const CullProgram &cull = instanced ? instanced_ : program_;
        values_.UseProgram(cull.program.get());
        ClearStorage(gpu_, values_);
        values_.StorageBuffer(4u, counters_, countersOffset, sizeof(std::uint32_t) * CounterWords);
        const VkDeviceSize bytes = VkDeviceSize(window.count) * CommandBytes;
        // Bound at aligned offsets; the shader adds the rest.
        const auto aligned = [](VkDeviceSize offset) { return offset / OutputAlignment * OutputAlignment; };
        const VkDeviceSize commandsBase = aligned(window.commandsOffset), outputBase = aligned(outputs[i].offset);
        const VkDeviceSize recordsBase = aligned(window.recordsOffset), slotsBase = aligned(window.slotsOffset);
        if ((window.commandsOffset | outputs[i].offset | window.slotsOffset) % 4u != 0u ||
                window.recordsOffset % 16u != 0u)
            throw std::invalid_argument("Culler: misaligned window buffers");
        values_.StorageBuffer(0u, window.commands, commandsBase, window.commandsOffset - commandsBase + bytes);
        values_.StorageBuffer(1u, window.records, recordsBase);
        values_.StorageBuffer(2u, window.flags != VK_NULL_HANDLE ? window.flags : gpu_.Dummy());
        values_.StorageBuffer(3u, outputs[i].buffer, outputBase, outputs[i].offset - outputBase + bytes);
        if (instanced) {
            values_.StorageBuffer(5u, window.slots, slotsBase);
            values_.StorageBuffer(6u, outputs[i].slots, outputs[i].slotsOffset, VkDeviceSize(window.slotCount) * 4u);
        }
        values_.Set(cull.words, static_cast<int>((window.commandsOffset - commandsBase) / 4u),
                    static_cast<int>((outputs[i].offset - outputBase) / 4u),
                    static_cast<int>((window.recordsOffset - recordsBase) / 16u),
                    static_cast<int>((window.slotsOffset - slotsBase) / 4u));
        values_.Set(cull.record, static_cast<int>(window.recordStride), static_cast<int>(window.boundsOffset),
                    static_cast<int>(window.windowFlags), window.flags != VK_NULL_HANDLE ? 1 : 0);
        values_.SetMatrix4(cull.clip, window.view.clip.data());
        values_.Set(cull.viewport, window.view.viewport[0], window.view.viewport[1], window.view.viewport[2],
                    window.view.viewport[3]);
        values_.Set(cull.depth, window.view.depthRange[0], window.view.depthRange[1],
                    window.hiz != nullptr ? window.hiz->DepthMargin() : 0.0f,
                    window.view.negativeOneToOne ? 1.0f : 0.0f);
        values_.Set(cull.options, static_cast<int>(window.count), window.hiz != nullptr ? 1 : 0, counting_ ? 1 : 0,
                    static_cast<int>(std::min(window.view.planeCount, 4u)));
        values_.SetFloats(cull.planes, window.view.planes[0].data(), 4u, 4u);
        const auto margin = NdcMargin(window.view);
        values_.Set(cull.margin, margin[0], margin[1], window.view.depthPlanes ? 1.0f : 0.0f, 0.0f);
        if (window.hiz != nullptr) {
            values_.SetTexture(cull.hizTexture, window.hiz->Texture(), point);
            values_.Set(cull.hizInfo, static_cast<int>(window.hiz->SourceWidth()),
                        static_cast<int>(window.hiz->SourceHeight()), static_cast<int>(window.hiz->Levels()), 0);
        } else {
            values_.SetTexture(cull.hizTexture, 0u);
            values_.Set(cull.hizInfo, 1, 1, 1, 0);
        }
        const std::uint32_t groups = instanced ? window.count : (window.count + 63u) / 64u;
        const std::uint32_t across = std::min(groups, 32768u);
        gpu_.Dispatch(*cull.program, values_, {}, across, (groups + across - 1u) / across);
    }

    if (!groupWords.empty()) {
        VkMemoryBarrier culled{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        culled.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        culled.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
        vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0u,
                             1u, &culled, 0u, nullptr, 0u, nullptr);
        values_.UseProgram(compact_.get());
        ClearStorage(gpu_, values_);
        for (std::size_t i = 0; i < windows.size(); ++i) {
            const CullWindow &window = windows[i];
            if (window.groups == nullptr || window.groups->empty()) continue;
            const auto groupCount = static_cast<std::uint32_t>(window.groups->size());
            const VkDeviceSize outputBase = outputs[i].offset / OutputAlignment * OutputAlignment;
            const VkDeviceSize countsBase = outputs[i].countsOffset / OutputAlignment * OutputAlignment;
            values_.StorageBuffer(0u, outputs[i].buffer, outputBase,
                                  outputs[i].offset - outputBase + VkDeviceSize(window.count) * CommandBytes);
            values_.StorageBuffer(1u, gpu_.Handle(groups_[slot]));
            values_.StorageBuffer(2u, gpu_.Handle(counts_[slot]), countsBase);
            values_.Set(compactWords_, static_cast<int>((outputs[i].offset - outputBase) / 4u),
                        static_cast<int>(firstGroups[i]), static_cast<int>((outputs[i].countsOffset - countsBase) / 4u),
                        0);
            gpu_.Dispatch(*compact_, values_, {}, groupCount, 1u);
        }
    }

    VkMemoryBarrier after{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    after.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    after.dstAccessMask = VK_ACCESS_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_HOST_READ_BIT;
    vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT |
                                 VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_HOST_BIT,
                         0u, 1u, &after, 0u, nullptr, 0u, nullptr);
    return outputs;
}

}  // namespace foreverviewer::vk
