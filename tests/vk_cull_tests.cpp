// GPU draw culling (app/vk/cull.h) against the rasterizer itself:
// - a draw the culler removes must have no sample in the target (frustum:
//   with no depth test; occlusion: with the depth test it draws with), by
//   occlusion queries over random boxes in front of, inside, behind and
//   touching occluders, partly behind the eye, on odd target sizes and on
//   D16 and D24/D32 depth;
// - the image of the culled indirect draws is bit-identical to the image
//   of all of them.

#include "app/vk/cull.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <cstdio>
#include <cstring>
#include <random>
#include <vector>

using namespace foreverviewer::vk;

static int failures = 0;
#define EXPECT(condition)                                                          \
    do {                                                                           \
        if (!(condition)) {                                                        \
            std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #condition);   \
            ++failures;                                                            \
        }                                                                          \
    } while (false)

namespace {

using Matrix = std::array<float, 16>;  // column-major

Matrix Multiply(const Matrix &a, const Matrix &b) {
    Matrix r{};
    for (int c = 0; c < 4; ++c)
        for (int row = 0; row < 4; ++row) {
            float sum = 0.0f;
            for (int k = 0; k < 4; ++k) sum += a[k * 4 + row] * b[c * 4 + k];
            r[c * 4 + row] = sum;
        }
    return r;
}

// GL perspective (-1..1 depth), looking down -Z.
Matrix Perspective(float fovY, float aspect, float nearZ, float farZ) {
    const float f = 1.0f / std::tan(fovY * 0.5f);
    Matrix m{};
    m[0] = f / aspect;
    m[5] = f;
    m[10] = (farZ + nearZ) / (nearZ - farZ);
    m[11] = -1.0f;
    m[14] = 2.0f * farZ * nearZ / (nearZ - farZ);
    return m;
}

// Rotation about Y by `yaw`, then the eye moved to `eye`.
Matrix View(float yaw, float pitch, float ex, float ey, float ez) {
    const float cy = std::cos(yaw), sy = std::sin(yaw), cp = std::cos(pitch), sp = std::sin(pitch);
    // World -> view: R^T (p - eye), R = Ry(yaw) * Rx(pitch).
    const float r[3][3] = {{cy, sy * sp, sy * cp}, {0.0f, cp, -sp}, {-sy, cy * sp, cy * cp}};
    Matrix m{};
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) m[j * 4 + i] = r[j][i];
    for (int i = 0; i < 3; ++i) m[12 + i] = -(m[i] * ex + m[4 + i] * ey + m[8 + i] * ez);
    m[15] = 1.0f;
    return m;
}

const char *const BoxVertex = R"(#version 450
layout(location = 0) in vec3 aCorner;
layout(std430, binding = 0) readonly buffer Bounds { vec4 bounds[]; };
layout(std430, binding = 1) readonly buffer Slots { uint slots[]; };
uniform mat4 uViewProjection;
uniform vec4 uPlane;
uniform int uSlots;
uniform vec2 uShift;  // NDC, times w: a subpixel origin the cull view lacks
out float gl_ClipDistance[1];
flat out uint vRecord;
void main() {
    uint record = uSlots != 0 ? slots[gl_InstanceIndex] : uint(gl_InstanceIndex);
    vec3 center = bounds[record * 2u].xyz, half_ = bounds[record * 2u + 1u].xyz;
    vec4 world = vec4(center + aCorner * half_, 1.0);
    gl_Position = uViewProjection * world;
    gl_Position.xy += gl_Position.w * uShift;
    gl_ClipDistance[0] = dot(uPlane, world);
    vRecord = record;
}
)";
const char *const BoxFragment = R"(#version 450
flat in uint vRecord;
out vec4 fragColor;
void main() {
    uint h = vRecord * 2654435761u;
    fragColor = vec4(float(h & 255u), float((h >> 8u) & 255u), float((h >> 16u) & 255u), 255.0) / 255.0;
}
)";

struct Box { float center[4], half[4]; };

struct Scene {
    std::vector<Box> occluders;
    std::vector<Box> boxes;
    Matrix viewProjection{};
};

Scene MakeScene(std::uint32_t seed, std::uint32_t count, float aspect) {
    std::mt19937 random(seed);
    std::uniform_real_distribution<float> unit(0.0f, 1.0f);
    const auto range = [&](float low, float high) { return low + (high - low) * unit(random); };
    Scene scene;
    const Matrix view = View(range(-0.3f, 0.3f), range(-0.15f, 0.15f), range(-2.0f, 2.0f), range(0.0f, 2.0f),
                             range(-2.0f, 2.0f));
    scene.viewProjection = Multiply(Perspective(1.1f, aspect, 0.5f, 300.0f), view);
    // Walls and a floor, as flat boxes.
    scene.occluders = {
            {{-2.0f, 0.0f, -10.0f, 0.0f}, {4.0f, 3.5f, 0.0f, 0.0f}},
            {{14.0f, 0.0f, -25.0f, 0.0f}, {15.0f, 20.0f, 0.0f, 0.0f}},
            {{-30.0f, 2.0f, -40.0f, 0.0f}, {12.0f, 10.0f, 0.0f, 0.0f}},
            {{0.0f, -2.0f, -100.0f, 0.0f}, {200.0f, 0.0f, 99.0f, 0.0f}},
    };
    for (std::uint32_t i = 0; i < count; ++i) {
        Box box{};
        for (int a = 0; a < 3; ++a) box.half[a] = std::exp(range(std::log(0.02f), std::log(4.0f)));
        box.center[0] = range(-45.0f, 45.0f);
        box.center[1] = range(-6.0f, 18.0f);
        box.center[2] = range(-140.0f, 6.0f);
        const float kind = unit(random);
        if (kind < 0.15f) {
            // Touching a wall from behind, or straddling it.
            const Box &wall = scene.occluders[random() % 3u];
            box.center[0] = wall.center[0] + range(-1.0f, 1.0f) * wall.half[0];
            box.center[1] = wall.center[1] + range(-1.0f, 1.0f) * wall.half[1];
            box.center[2] = wall.center[2] - box.half[2] * (kind < 0.1f ? 1.0f : range(-1.0f, 1.0f));
        } else if (kind < 0.25f) {
            // Under the floor, or touching it.
            box.center[1] = -2.0f - box.half[1] * (kind < 0.2f ? 1.0f : range(0.9f, 3.0f));
        }
        scene.boxes.push_back(box);
    }
    return scene;
}

struct Rig {
    Device &device;
    Context &context;
    Gpu &gpu;
    std::unique_ptr<Program> program;
    Constant viewProjection, plane, useSlots, shift;
    BufferId corners = 0u, indices = 0u;
    std::array<float, 4> clipPlane{0.0f, 0.0f, 0.0f, 1.0f};
    std::array<float, 2> shiftNdc{0.0f, 0.0f};
};

void UseBoxes(Rig &rig, DrawState &state, BufferId bounds, const Matrix &viewProjection) {
    state.UseProgram(rig.program.get());
    state.SetMatrix4(rig.viewProjection, viewProjection.data());
    state.Set(rig.plane, rig.clipPlane[0], rig.clipPlane[1], rig.clipPlane[2], rig.clipPlane[3]);
    state.ClipPlanes(1u);
    state.Set(rig.useSlots, 0);
    state.Set(rig.shift, rig.shiftNdc[0], rig.shiftNdc[1]);
    state.StorageBuffer(0u, bounds);
    state.Vertices().Clear();
    state.Vertices().Binding(0u, rig.gpu.Handle(rig.corners), 0u, 12u);
    state.Vertices().Attribute(0u, 0u, VK_FORMAT_R32G32B32_SFLOAT, 0u);
    state.Vertices().indexBuffer = rig.gpu.Handle(rig.indices);
    state.Vertices().indexType = VK_INDEX_TYPE_UINT32;
    state.Cull(VK_CULL_MODE_NONE);
}

struct Targets {
    TextureId color = 0u, depth = 0u;
    std::uint32_t width = 0u, height = 0u;
    PassTarget Target(Gpu &gpu) const {
        PassTarget target;
        target.colors[0] = &gpu.ImageOf(color);
        target.colorCount = 1u;
        target.depth = &gpu.ImageOf(depth);
        return target;
    }
};

// Draws the occluders with depth writes after a clear.
void DrawOccluders(Rig &rig, const Targets &targets, BufferId occluderBounds, std::uint32_t occluders,
                   const Matrix &viewProjection) {
    rig.gpu.SetTarget(targets.Target(rig.gpu));
    DrawState &state = rig.gpu.Main();
    state.Viewport(0.0f, 0.0f, float(targets.width), float(targets.height));
    state.ClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    state.ClearDepthStencil(true, 1.0f, true, 0u);
    UseBoxes(rig, state, occluderBounds, viewProjection);
    state.ClipPlanes(0u);
    state.ColorMask(true, true, true, true);
    state.Depth(true, true, VK_COMPARE_OP_LESS);
    state.DrawIndexed(36u, 0u, 0, occluders, 0u);
}

CullView ViewOf(const Targets &targets, const Matrix &viewProjection) {
    CullView view;
    view.clip = viewProjection;
    view.viewport = {0.0f, 0.0f, float(targets.width), float(targets.height)};
    view.negativeOneToOne = true;
    return view;
}

struct Inputs {
    BufferId commands = 0u, bounds = 0u, flags = 0u, output = 0u, occluders = 0u;
    std::uint32_t count = 0u;
};

Inputs Upload(Gpu &gpu, const Scene &scene) {
    Inputs inputs;
    inputs.count = static_cast<std::uint32_t>(scene.boxes.size());
    std::vector<VkDrawIndexedIndirectCommand> commands;
    std::vector<std::uint32_t> flags;
    for (std::uint32_t i = 0; i < inputs.count; ++i) {
        // Every 17th draw is off on the CPU; it must stay off.
        commands.push_back({36u, i % 17u == 5u ? 0u : 1u, 0u, 0, i});
        flags.push_back((i % 13u == 3u ? CullFrustum : CullFrustum | CullOcclusion) | CullClipPlanes);
    }
    const VkBufferUsageFlags storage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
    inputs.commands = gpu.CreateBuffer(commands.size() * sizeof(commands[0]),
                                       storage | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT, MemoryUse::Device,
                                       commands.data());
    inputs.bounds = gpu.CreateBuffer(scene.boxes.size() * sizeof(Box), storage, MemoryUse::Device,
                                     scene.boxes.data());
    inputs.flags = gpu.CreateBuffer(flags.size() * 4u, storage, MemoryUse::Device, flags.data());
    inputs.output = gpu.CreateBuffer(commands.size() * sizeof(commands[0]),
                                     storage | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT, MemoryUse::Readback);
    inputs.occluders = gpu.CreateBuffer(scene.occluders.size() * sizeof(Box), storage, MemoryUse::Device,
                                        scene.occluders.data());
    return inputs;
}

void Release(Gpu &gpu, const Inputs &inputs) {
    for (BufferId buffer : {inputs.commands, inputs.bounds, inputs.flags, inputs.output, inputs.occluders})
        gpu.DestroyBuffer(buffer);
}

void RunCase(Rig &rig, VkFormat depthFormat, std::uint32_t width, std::uint32_t height, std::uint32_t seed) {
    Gpu &gpu = rig.gpu;
    Targets targets;
    targets.width = width;
    targets.height = height;
    ImageDesc colorDesc;
    colorDesc.width = width;
    colorDesc.height = height;
    colorDesc.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    targets.color = gpu.CreateTexture(colorDesc, "cull test color");
    ImageDesc depthDesc;
    depthDesc.format = depthFormat;
    depthDesc.width = width;
    depthDesc.height = height;
    depthDesc.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    targets.depth = gpu.CreateTexture(depthDesc, "cull test depth");

    const std::uint32_t count = 2000u;
    const Scene scene = MakeScene(seed, count, float(width) / float(height));
    const Inputs inputs = Upload(gpu, scene);
    HiZ hiz(gpu);
    Culler culler(gpu);

    // 1: occluders, Hi-Z, cull, then each box's samples with and without the depth test.
    Frame &frame = gpu.BeginFrame();
    const std::uint64_t number = frame.Number();
    DrawOccluders(rig, targets, inputs.occluders, std::uint32_t(scene.occluders.size()), scene.viewProjection);
    gpu.EndPass();
    hiz.Build(targets.depth);
    CullWindow window;
    window.commands = gpu.Handle(inputs.commands);
    window.records = gpu.Handle(inputs.bounds);
    window.flags = gpu.Handle(inputs.flags);
    window.output = gpu.Handle(inputs.output);
    window.count = count;
    window.view = ViewOf(targets, scene.viewProjection);
    // Odd seeds clip above a tilted plane (world y about 2.5 up).
    rig.clipPlane = seed % 2u ? std::array<float, 4>{0.1f, 1.0f, 0.05f, -2.5f}
                              : std::array<float, 4>{0.0f, 0.0f, 0.0f, 1.0f};
    if (seed % 2u) {
        window.view.planeCount = 1u;
        window.view.planes[0] = rig.clipPlane;
    }
    // Seeds 3 and 6: the draws move by up to 0.9 pixel that the view's
    // matrix lacks, covered by its margin; no depth planes.
    rig.shiftNdc = {0.0f, 0.0f};
    if (seed % 3u == 0u) {
        rig.shiftNdc = {1.4f / float(width), -1.8f / float(height)};
        window.view.marginPixels = 1.0f;
        window.view.depthPlanes = false;
    }
    window.hiz = &hiz;
    culler.Cull({window});
    gpu.SetTarget(targets.Target(gpu));
    DrawState &state = gpu.Main();
    state.Viewport(0.0f, 0.0f, float(width), float(height));
    UseBoxes(rig, state, inputs.bounds, scene.viewProjection);
    state.ColorMask(false, false, false, false);
    std::vector<std::uint32_t> depthQueries(count), anyQueries(count);
    for (std::uint32_t i = 0; i < count; ++i) {
        state.Depth(true, false, VK_COMPARE_OP_LESS);
        depthQueries[i] = frame.OcclusionQuery();
        state.BeginQuery(depthQueries[i]);
        state.DrawIndexed(36u, 0u, 0, 1u, i);
        state.EndQuery(depthQueries[i]);
    }
    for (std::uint32_t i = 0; i < count; ++i) {
        state.Depth(false, false, VK_COMPARE_OP_ALWAYS);
        anyQueries[i] = frame.OcclusionQuery();
        state.BeginQuery(anyQueries[i]);
        state.DrawIndexed(36u, 0u, 0, 1u, i);
        state.EndQuery(anyQueries[i]);
    }
    gpu.EndFrame();
    // Read while the frame is submitted (a drained frame's results are gone).
    std::vector<std::uint64_t> depthSamples(count), anySamples(count);
    for (std::uint32_t i = 0; i < count; ++i) {
        depthSamples[i] = *rig.context.OcclusionResult(number, depthQueries[i], true);
        anySamples[i] = *rig.context.OcclusionResult(number, anyQueries[i], true);
    }
    rig.context.Drain();

    Buffer &output = gpu.Buf(inputs.output).buffer;
    output.Invalidate();
    std::vector<VkDrawIndexedIndirectCommand> culled(count);
    std::memcpy(culled.data(), output.Mapped(), count * sizeof(culled[0]));
    std::uint32_t removed = 0u, hidden = 0u, offscreen = 0u, wrong = 0u, keptOff = 0u;
    for (std::uint32_t i = 0; i < count; ++i) {
        const std::uint64_t withDepth = depthSamples[i], any = anySamples[i];
        const VkDrawIndexedIndirectCommand &c = culled[i];
        EXPECT(c.indexCount == 36u && c.firstIndex == 0u && c.vertexOffset == 0 && c.firstInstance == i);
        const bool cpuOff = i % 17u == 5u;
        if (cpuOff) { EXPECT(c.instanceCount == 0u); continue; }
        if (withDepth == 0u) ++hidden;
        if (any == 0u) ++offscreen;
        if (c.instanceCount == 0u) {
            ++removed;
            if (withDepth != 0u) {
                if (++wrong <= 5u)
                    std::fprintf(stderr, "box %u removed with %llu samples (center %g %g %g half %g %g %g)\n", i,
                                 static_cast<unsigned long long>(withDepth), scene.boxes[i].center[0],
                                 scene.boxes[i].center[1], scene.boxes[i].center[2], scene.boxes[i].half[0],
                                 scene.boxes[i].half[1], scene.boxes[i].half[2]);
            }
            if (i % 13u == 3u && any != 0u) ++wrong;  // frustum only
        } else {
            EXPECT(c.instanceCount == 1u);
            if (withDepth == 0u) ++keptOff;
        }
    }
    EXPECT(wrong == 0u);
    const Culler::Counts counts = culler.LastCounts();
    (void)counts;
    std::printf("  depth %d %ux%u seed %u: %u boxes, %u hidden (%u outside), removed %u, hidden but kept %u, "
                "wrong %u\n", int(depthFormat), width, height, seed, count, hidden, offscreen, removed, keptOff,
                wrong);
    EXPECT(removed > 0u);

    // 2: the same image with every draw and with the culled ones.
    // Groups of every size around the compaction's chunk of 256.
    std::vector<CullGroup> groups;
    std::uint32_t groupFirst = 0u;
    for (std::uint32_t size : {1u, 7u, 255u, 256u, 257u, 0u, 300u, 513u}) {
        groups.push_back({groupFirst, size});
        groupFirst += size;
    }
    groups.push_back({groupFirst, count - groupFirst});
    std::vector<std::byte> images[3];
    for (int pass = 0; pass < 3; ++pass) {
        gpu.BeginFrame();
        DrawOccluders(rig, targets, inputs.occluders, std::uint32_t(scene.occluders.size()),
                      scene.viewProjection);
        // Culled into the culler's own buffer after another window.
        CullOutput culledOutput;
        if (pass != 0) {
            gpu.EndPass();
            hiz.Build(targets.depth);
            CullWindow own = window;
            own.output = VK_NULL_HANDLE;
            if (pass == 2) own.groups = &groups;
            CullWindow first = own;
            first.count = 3u;
            first.groups = nullptr;
            culledOutput = culler.Cull({first, own})[1];
            gpu.SetTarget(targets.Target(gpu));
        }
        DrawState &draw = gpu.Main();
        draw.Viewport(0.0f, 0.0f, float(width), float(height));
        UseBoxes(rig, draw, inputs.bounds, scene.viewProjection);
        draw.ColorMask(true, true, true, true);
        draw.Depth(true, true, VK_COMPARE_OP_LESS);
        const std::uint32_t stride = sizeof(VkDrawIndexedIndirectCommand);
        if (pass == 0) {
            draw.DrawIndexedIndirect(gpu.Handle(inputs.commands), 0u, count, stride);
        } else if (pass == 1) {
            draw.DrawIndexedIndirect(culledOutput.buffer, culledOutput.offset, count, stride);
        } else {
            for (std::size_t g = 0; g < groups.size(); ++g)
                draw.DrawIndexedIndirectCount(culledOutput.buffer,
                                              culledOutput.offset + VkDeviceSize(groups[g].firstCommand) * stride,
                                              culledOutput.counts, culledOutput.countsOffset + 4u * g,
                                              groups[g].commandCount, stride);
        }
        gpu.EndFrame();
        rig.context.Drain();
        images[pass] = gpu.Read(gpu.ImageOf(targets.color), 0u, 0u, 0, 0, width, height);
    }
    for (int pass = 1; pass < 3; ++pass) {
        std::size_t differing = 0u;
        for (std::size_t i = 0; i < images[0].size(); ++i) differing += images[0][i] != images[pass][i];
        if (differing != 0u) std::fprintf(stderr, "  image %d bytes differing: %zu\n", pass, differing);
        EXPECT(differing == 0u);
    }

    // Instanced: commands of 1 to 130 instances over shuffled records.
    std::vector<std::uint32_t> slotRecords(count);
    for (std::uint32_t i = 0; i < count; ++i) slotRecords[i] = i;
    std::shuffle(slotRecords.begin(), slotRecords.end(), std::mt19937(seed));
    std::vector<VkDrawIndexedIndirectCommand> instancedCommands;
    const std::uint32_t sizes[] = {1u, 3u, 64u, 65u, 130u, 7u, 0u, 2u};
    for (std::uint32_t first = 0u, k = 0u; first < count; ++k) {
        const std::uint32_t size = std::min(sizes[k % 8u], count - first);
        instancedCommands.push_back({36u, size, 0u, 0, first});
        first += size;
    }
    const auto instancedCount = static_cast<std::uint32_t>(instancedCommands.size());
    const BufferId slotsBuffer = gpu.CreateBuffer(
            count * 4u, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
            MemoryUse::Device, slotRecords.data());
    const BufferId instancedBuffer = gpu.CreateBuffer(
            instancedCount * sizeof(VkDrawIndexedIndirectCommand),
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT |
                    VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
            MemoryUse::Device, instancedCommands.data());
    std::vector<std::byte> instancedImages[2];
    for (int pass = 0; pass < 2; ++pass) {
        gpu.BeginFrame();
        DrawOccluders(rig, targets, inputs.occluders, std::uint32_t(scene.occluders.size()),
                      scene.viewProjection);
        CullOutput culledOutput{gpu.Handle(instancedBuffer), 0u};
        culledOutput.slots = gpu.Handle(slotsBuffer);
        if (pass == 1) {
            gpu.EndPass();
            hiz.Build(targets.depth);
            CullWindow instanced = window;
            instanced.commands = gpu.Handle(instancedBuffer);
            instanced.count = instancedCount;
            instanced.output = VK_NULL_HANDLE;
            instanced.slots = gpu.Handle(slotsBuffer);
            instanced.slotCount = count;
            CullWindow first = window;
            first.output = VK_NULL_HANDLE;
            first.count = 5u;
            culledOutput = culler.Cull({first, instanced})[1];
            gpu.SetTarget(targets.Target(gpu));
        }
        DrawState &draw = gpu.Main();
        draw.Viewport(0.0f, 0.0f, float(width), float(height));
        UseBoxes(rig, draw, inputs.bounds, scene.viewProjection);
        draw.Set(rig.useSlots, 1);
        draw.StorageBuffer(1u, culledOutput.slots, culledOutput.slotsOffset);
        draw.ColorMask(true, true, true, true);
        draw.Depth(true, true, VK_COMPARE_OP_LESS);
        draw.DrawIndexedIndirect(culledOutput.buffer, culledOutput.offset, instancedCount,
                                 sizeof(VkDrawIndexedIndirectCommand));
        gpu.EndFrame();
        rig.context.Drain();
        instancedImages[pass] = gpu.Read(gpu.ImageOf(targets.color), 0u, 0u, 0, 0, width, height);
    }
    std::size_t instancedDiffering = 0u;
    for (std::size_t i = 0; i < instancedImages[0].size(); ++i)
        instancedDiffering += instancedImages[0][i] != instancedImages[1][i];
    if (instancedDiffering != 0u) std::fprintf(stderr, "  instanced image bytes differing: %zu\n", instancedDiffering);
    EXPECT(instancedDiffering == 0u);
    // Instanced draws draw something, and what the per-draw pass drew.
    std::size_t lit = 0u;
    for (std::size_t i = 0; i < instancedImages[0].size(); i += 4u)
        lit += instancedImages[0][i] != std::byte{0} || instancedImages[0][i + 1u] != std::byte{0};
    EXPECT(lit > 0u);
    // The same instanced commands as pass runs, with the slots buffer and
    // with slot = record (each against its unculled image).
    std::vector<std::byte> identityImage;
    for (int mode = 0; mode < 3; ++mode) {
        const bool identity = mode != 1;
        Frame &frame = gpu.BeginFrame();
        DrawOccluders(rig, targets, inputs.occluders, std::uint32_t(scene.occluders.size()),
                      scene.viewProjection);
        // Mode 1 reserves by hand; mode 2 through the Gpu's pass hook.
        Culler &runCuller = mode == 2 ? gpu.Culling() : culler;
        Culler::Pass *passCull = nullptr;
        if (mode != 0) {
            gpu.EndPass();
            hiz.Build(targets.depth);
            if (mode == 1) passCull = culler.Reserve(&hiz);
            else gpu.CullNextPass(&hiz);
            gpu.SetTarget(targets.Target(gpu));
            if (mode == 2) {
                gpu.EnsurePass();
                passCull = gpu.CurrentCullPass();
                EXPECT(passCull != nullptr);
            }
        }
        Ring &ring = frame.Data();
        const RingSpan boundsSpan = ring.Allocate(scene.boxes.size() * sizeof(Box), 16u);
        std::memcpy(boundsSpan.data, scene.boxes.data(), scene.boxes.size() * sizeof(Box));
        DrawState &draw = gpu.Main();
        draw.Viewport(0.0f, 0.0f, float(width), float(height));
        UseBoxes(rig, draw, inputs.bounds, scene.viewProjection);
        draw.ColorMask(true, true, true, true);
        draw.Depth(true, true, VK_COMPARE_OP_LESS);
        const std::uint32_t stride = sizeof(VkDrawIndexedIndirectCommand);
        if (mode == 0) {
            draw.DrawIndexedIndirect(gpu.Handle(instancedBuffer), 0u, instancedCount, stride);
        } else {
            CullRun run;
            run.commands = gpu.Handle(instancedBuffer);
            run.count = instancedCount;
            run.records = boundsSpan.buffer;
            run.recordsOffset = boundsSpan.offset;
            run.flags = gpu.Handle(inputs.flags);
            run.view = runCuller.View(passCull, window.view);
            run.instanced = true;
            run.slots = identity ? VK_NULL_HANDLE : gpu.Handle(slotsBuffer);
            run.slotCount = count;
            // Two runs: the first 3 commands, then the rest.
            CullRun head = run, tail = run;
            head.count = 3u;
            tail.commandsOffset = 3u * stride;
            tail.count = instancedCount - 3u;
            for (const CullRun &part : {head, tail}) {
                const CullOutput out = runCuller.Add(passCull, part);
                EXPECT(out.counts != VK_NULL_HANDLE && out.slots != VK_NULL_HANDLE);
                draw.Set(rig.useSlots, 1);
                draw.StorageBuffer(1u, out.slots, out.slotsOffset);
                draw.DrawIndexedIndirectCount(out.buffer, out.offset, out.counts, out.countsOffset, part.count,
                                              stride);
            }
        }
        // Before the pass ends: ending it may submit the frame's part.
        if (mode == 1) culler.Close(passCull);
        gpu.EndPass();
        gpu.EndFrame();
        rig.context.Drain();
        std::vector<std::byte> image = gpu.Read(gpu.ImageOf(targets.color), 0u, 0u, 0, 0, width, height);
        if (mode == 0) {
            identityImage = std::move(image);
            continue;
        }
        const std::vector<std::byte> &reference = identity ? identityImage : instancedImages[0];
        std::size_t differing = 0u;
        for (std::size_t i = 0; i < image.size(); ++i) differing += image[i] != reference[i];
        if (differing != 0u)
            std::fprintf(stderr, "  seed %u instanced pass-run (%s) image bytes differing: %zu\n", seed,
                         identity ? "identity" : "slots", differing);
        EXPECT(differing == 0u);
    }
    gpu.DestroyBuffer(slotsBuffer);
    gpu.DestroyBuffer(instancedBuffer);

    // Runs added while the pass records, culled by the dispatch recorded
    // before it began (against the Hi-Z of the occluders' pass).
    // Pass 2: each record carries its own clip matrix (view * the box's
    // placement) and a unit box; the view's matrix is left wrong.
    // Pass 3: as 2 with the clip's rows flipped (CullFlipY) and its depth
    // made 0..w (CullDepthDirect): the same decisions.
    // Pass 4: commands of 1 to 9 instances over consecutive records, drawn
    // without the count.
    std::vector<std::byte> runImages[5];
    for (int pass = 0; pass < 5; ++pass) {
        Frame &frame = gpu.BeginFrame();
        DrawOccluders(rig, targets, inputs.occluders, std::uint32_t(scene.occluders.size()),
                      scene.viewProjection);
        Culler::Pass *passCull = nullptr;
        if (pass != 0) {
            gpu.EndPass();
            hiz.Build(targets.depth);
            passCull = culler.Reserve(&hiz);
            EXPECT(passCull != nullptr);
            gpu.SetTarget(targets.Target(gpu));
        }
        // What the pass writes as it records: commands, bounds and flags in the ring.
        const bool ownClip = pass == 2 || pass == 3;
        std::vector<VkDrawIndexedIndirectCommand> commands;
        std::vector<std::uint32_t> flags;
        for (std::uint32_t i = 0; i < count; ++i) {
            flags.push_back((i % 13u == 3u ? CullFrustum : CullFrustum | CullOcclusion) | CullClipPlanes |
                            (ownClip ? CullRecordClip : 0u) | (pass == 3 ? CullFlipY | CullDepthDirect : 0u));
            const std::uint32_t instances = i % 17u == 5u ? 0u : 1u;
            // Consecutive records join the last command (never one the CPU removed).
            if (pass == 4 && instances != 0u && !commands.empty() && commands.back().instanceCount != 0u &&
                commands.back().instanceCount < 1u + (commands.size() * 7u) % 9u) {
                ++commands.back().instanceCount;
                continue;
            }
            commands.push_back({36u, instances, 0u, 0, i});
        }
        const auto commandCount = static_cast<std::uint32_t>(commands.size());
        if (pass == 4) EXPECT(commandCount < count);
        std::vector<float> ownRecords;
        for (const Box &box : scene.boxes) {
            Matrix placement{};
            for (int a = 0; a < 3; ++a) {
                placement[a * 5] = box.half[a];
                placement[12 + a] = box.center[a];
            }
            placement[15] = 1.0f;
            Matrix clip = Multiply(scene.viewProjection, placement);
            if (pass == 3) {
                // Column-major: rows are every 4th element from 1 (y) and 2 (z).
                for (int column = 0; column < 4; ++column) {
                    clip[column * 4 + 1] = -clip[column * 4 + 1];
                    clip[column * 4 + 2] = 0.5f * (clip[column * 4 + 2] + clip[column * 4 + 3]);
                }
            }
            ownRecords.insert(ownRecords.end(), clip.begin(), clip.end());
            ownRecords.insert(ownRecords.end(), {0.0f, 0.0f, 0.0f, 0.0f, 1.0f + 1e-5f, 1.0f + 1e-5f, 1.0f + 1e-5f, 0.0f});
        }
        // Separate spans (maybe separate ring blocks); commands one command in.
        Ring &ring = frame.Data();
        const RingSpan commandSpan = ring.Allocate((commands.size() + 1u) * sizeof(commands[0]), 16u);
        const RingSpan boundsSpan = ring.Allocate(std::max(scene.boxes.size() * sizeof(Box), ownRecords.size() * 4u), 16u);
        const RingSpan flagsSpan = ring.Allocate(flags.size() * 4u + 4u, 16u);
        const VkDeviceSize commandsAt = commandSpan.offset + sizeof(commands[0]);
        std::memcpy(commandSpan.data + sizeof(commands[0]), commands.data(), commands.size() * sizeof(commands[0]));
        if (ownClip) std::memcpy(boundsSpan.data, ownRecords.data(), ownRecords.size() * 4u);
        else std::memcpy(boundsSpan.data, scene.boxes.data(), scene.boxes.size() * sizeof(Box));
        std::memcpy(flagsSpan.data + 4u, flags.data(), flags.size() * 4u);
        CullView view = window.view;
        if (ownClip) view.clip = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
        const std::uint32_t viewIndex = culler.View(passCull, view);
        DrawState &draw = gpu.Main();
        draw.Viewport(0.0f, 0.0f, float(width), float(height));
        UseBoxes(rig, draw, inputs.bounds, scene.viewProjection);
        draw.ColorMask(true, true, true, true);
        draw.Depth(true, true, VK_COMPARE_OP_LESS);
        const std::uint32_t stride = sizeof(VkDrawIndexedIndirectCommand);
        // Pass 4's commands as two runs (the groups index pass 0..3's).
        std::vector<CullGroup> runGroups = groups;
        if (pass == 4) runGroups = {{0u, 5u}, {5u, commandCount - 5u}};
        for (const CullGroup &group : runGroups) {
            CullRun run;
            run.commands = commandSpan.buffer;
            run.commandsOffset = commandsAt + VkDeviceSize(group.firstCommand) * stride;
            run.count = group.commandCount;
            run.records = boundsSpan.buffer;
            run.recordsOffset = boundsSpan.offset;
            if (ownClip) {
                run.recordStride = 6u;
                run.boundsOffset = 4u;
            }
            run.flags = flagsSpan.buffer;
            run.flagsOffset = flagsSpan.offset + 4u;
            run.view = viewIndex;
            if (pass == 0) {
                draw.DrawIndexedIndirect(run.commands, run.commandsOffset, run.count, stride);
                continue;
            }
            const CullOutput out = culler.Add(passCull, run);
            EXPECT(out.counts != VK_NULL_HANDLE);
            // Pass 4 without the count: the commands after the kept ones draw nothing.
            if (pass == 4)
                draw.DrawIndexedIndirect(out.buffer, out.offset, run.count, stride);
            else
                draw.DrawIndexedIndirectCount(out.buffer, out.offset, out.counts, out.countsOffset, run.count, stride);
        }
        culler.Close(passCull);
        gpu.EndPass();
        gpu.EndFrame();
        rig.context.Drain();
        runImages[pass] = gpu.Read(gpu.ImageOf(targets.color), 0u, 0u, 0, 0, width, height);
    }
    for (int pass = 1; pass < 5; ++pass) {
        std::size_t runDiffering = 0u;
        for (std::size_t i = 0; i < runImages[0].size(); ++i) runDiffering += runImages[0][i] != runImages[pass][i];
        if (runDiffering != 0u)
            std::fprintf(stderr, "  seed %u pass-run %d image bytes differing: %zu\n", seed, pass, runDiffering);
        EXPECT(runDiffering == 0u);
    }
    EXPECT(runImages[0] == images[0]);

    Release(gpu, inputs);
    gpu.DestroyTexture(targets.color);
    gpu.DestroyTexture(targets.depth);
}

// GPU time of the Hi-Z build and of culling `count` draws (median of
// frames), at 1080p on D24/D32 depth.
void Bench(Rig &rig, VkFormat depthFormat, std::uint32_t count) {
    Gpu &gpu = rig.gpu;
    Targets targets;
    targets.width = 1920u;
    targets.height = 1080u;
    ImageDesc colorDesc;
    colorDesc.width = targets.width;
    colorDesc.height = targets.height;
    colorDesc.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    targets.color = gpu.CreateTexture(colorDesc, "cull bench color");
    ImageDesc depthDesc;
    depthDesc.format = depthFormat;
    depthDesc.width = targets.width;
    depthDesc.height = targets.height;
    depthDesc.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    targets.depth = gpu.CreateTexture(depthDesc, "cull bench depth");
    const Scene scene = MakeScene(99u, count, 16.0f / 9.0f);
    const Inputs inputs = Upload(gpu, scene);
    std::vector<CullGroup> groups;
    for (std::uint32_t first = 0u; first < count; first += 64u) groups.push_back({first, std::min(64u, count - first)});
    HiZ hiz(gpu);
    Culler culler(gpu);
    CullWindow window;
    window.commands = gpu.Handle(inputs.commands);
    window.records = gpu.Handle(inputs.bounds);
    window.flags = gpu.Handle(inputs.flags);
    window.count = count;
    window.view = ViewOf(targets, scene.viewProjection);
    window.hiz = &hiz;
    std::vector<double> hizMs, cullMs, compactMs;
    std::vector<std::pair<std::uint64_t, std::array<std::uint32_t, 4>>> stamps;
    const double period = rig.device.Capabilities().timestampPeriodNs * 1.0e-6;
    for (int f = 0; f < 28; ++f) {
        // Timed frames count nothing (counting's atomics cost time).
        culler.Count(f >= 24);
        Frame &frame = gpu.BeginFrame();
        for (const auto &[number, query] : stamps) {
            const auto t0 = rig.context.TimestampResult(number, query[0]);
            const auto t1 = rig.context.TimestampResult(number, query[1]);
            const auto t2 = rig.context.TimestampResult(number, query[2]);
            const auto t3 = rig.context.TimestampResult(number, query[3]);
            if (t0 && t1 && t2 && t3 && number >= 4u) {
                hizMs.push_back(double(*t1 - *t0) * period);
                cullMs.push_back(double(*t2 - *t1) * period);
                compactMs.push_back(double(*t3 - *t2) * period);
            }
        }
        stamps.erase(std::remove_if(stamps.begin(), stamps.end(), [&](const auto &entry) {
            return rig.context.TimestampResult(entry.first, entry.second[3]).has_value();
        }), stamps.end());
        DrawOccluders(rig, targets, inputs.occluders, std::uint32_t(scene.occluders.size()), scene.viewProjection);
        gpu.Outside();
        std::array<std::uint32_t, 4> query{};
        for (auto &q : query) q = frame.TimestampQuery();
        frame.WriteTimestamp(query[0], VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
        hiz.Build(targets.depth);
        gpu.Outside();
        frame.WriteTimestamp(query[1], VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
        CullWindow plain = window;
        plain.output = VK_NULL_HANDLE;
        culler.Cull({plain});
        frame.WriteTimestamp(query[2], VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
        CullWindow grouped = plain;
        grouped.groups = &groups;
        culler.Cull({grouped});
        frame.WriteTimestamp(query[3], VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
        if (f < 24) stamps.push_back({frame.Number(), query});
        gpu.EndFrame();
    }
    rig.context.Drain();
    const auto median = [](std::vector<double> values) {
        if (values.empty()) return -1.0;
        std::sort(values.begin(), values.end());
        return values[values.size() / 2u];
    };
    const Culler::Counts counts = culler.LastCounts();
    std::printf("bench 1920x1080 depth %d, %u draws: hi-z %.3f ms, cull %.3f ms, cull + pack %u groups %.3f ms "
                "(%zu frames); per frame tested %llu, frustum %llu, occlusion %llu\n",
                int(depthFormat), count, median(hizMs), median(cullMs), unsigned(groups.size()), median(compactMs),
                cullMs.size(), static_cast<unsigned long long>(counts.tested),
                static_cast<unsigned long long>(counts.frustum), static_cast<unsigned long long>(counts.occlusion));
    Release(gpu, inputs);
    gpu.DestroyTexture(targets.color);
    gpu.DestroyTexture(targets.depth);
}

}  // namespace

int main(int argc, char **argv) {
    Device device(DeviceOptions{});
    std::printf("device: %s\n", device.Name().c_str());
    Context context(device, 2u);
    Gpu gpu(context);
    Rig rig{device, context, gpu, nullptr, {}, 0u, 0u};
    ProgramSources sources;
    sources.name = "cull test boxes";
    sources.vertex = BoxVertex;
    sources.fragment = BoxFragment;
    std::string error;
    rig.program = Program::Build(device, sources, &error);
    if (!rig.program) {
        std::fprintf(stderr, "%s\n", error.c_str());
        return 1;
    }
    context.GetPipelines().Register(*rig.program);
    rig.viewProjection = rig.program->Uniform("uViewProjection");
    rig.plane = rig.program->Uniform("uPlane");
    rig.useSlots = rig.program->Uniform("uSlots");
    rig.shift = rig.program->Uniform("uShift");
    std::vector<float> corners;
    for (int k = 0; k < 8; ++k)
        for (int a = 0; a < 3; ++a) corners.push_back((k >> a) & 1 ? 1.0f : -1.0f);
    const std::uint32_t faces[36] = {0, 1, 3, 0, 3, 2, 4, 6, 7, 4, 7, 5, 0, 4, 5, 0, 5, 1,
                                     2, 3, 7, 2, 7, 6, 0, 2, 6, 0, 6, 4, 1, 5, 7, 1, 7, 3};
    rig.corners = gpu.CreateBuffer(corners.size() * 4u, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, MemoryUse::Device,
                                   corners.data());
    rig.indices = gpu.CreateBuffer(sizeof(faces), VK_BUFFER_USAGE_INDEX_BUFFER_BIT, MemoryUse::Device, faces);

    VkFormat combined = VK_FORMAT_D24_UNORM_S8_UINT;
    if (!device.FormatSupports(combined, VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT))
        combined = VK_FORMAT_D32_SFLOAT_S8_UINT;
    if (argc > 1 && std::string(argv[1]) == "--bench") {
        const std::uint32_t count = argc > 2 ? static_cast<std::uint32_t>(std::stoul(argv[2])) : 100000u;
        Bench(rig, combined, count);
        gpu.DestroyBuffer(rig.corners);
        gpu.DestroyBuffer(rig.indices);
        context.GetPipelines().Unregister(*rig.program);
        return failures == 0 ? 0 : 1;
    }
    std::uint32_t seed = 1u;
    for (VkFormat format : {combined, VK_FORMAT_D16_UNORM}) {
        RunCase(rig, format, 301u, 173u, seed++);
        RunCase(rig, format, 640u, 360u, seed++);
        RunCase(rig, format, 97u, 211u, seed++);
    }
    EXPECT(device.ValidationErrors() == 0u);
    gpu.DestroyBuffer(rig.corners);
    gpu.DestroyBuffer(rig.indices);
    context.GetPipelines().Unregister(*rig.program);
    std::printf("%s (%d failures)\n", failures == 0 ? "PASS" : "FAIL", failures);
    return failures == 0 ? 0 : 1;
}
