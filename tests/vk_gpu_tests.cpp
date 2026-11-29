// End to end through the native layer: a program with constants and a
// texture draws into a target, and the pixels read back as GL would place
// them (bottom-up rows, GL's -1..1 depth, CCW front faces).

#include "app/vk/gpu.h"

#include <cstdio>
#include <cstring>

using namespace foreverviewer::vk;

static int failures = 0;
#define EXPECT(condition)                                                          \
    do {                                                                           \
        if (!(condition)) {                                                        \
            std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #condition);   \
            ++failures;                                                            \
        }                                                                          \
    } while (false)

int main() {
    Device device(DeviceOptions{});
    std::printf("device: %s\n", device.Name().c_str());
    Context context(device, 2u);
    Gpu gpu(context);

    ProgramSources sources;
    sources.name = "test";
    sources.vertex = R"(#version 330 core
layout(location = 0) in vec2 aPosition;
uniform vec2 uOffset;
uniform float uDepth;
out vec2 vUv;
void main() {
    vUv = aPosition * 0.5 + 0.5;
    gl_Position = vec4(aPosition + uOffset, uDepth, 1.0);
}
)";
    sources.fragment = R"(#version 330 core
in vec2 vUv;
uniform sampler2D uTexture;
uniform vec4 uTint;
uniform bool uUseTexture;
out vec4 fragColor;
void main() {
    fragColor = uUseTexture ? texture(uTexture, vUv) * uTint : uTint;
}
)";
    std::string error;
    auto program = Program::Build(device, sources, &error);
    if (!program) {
        std::fprintf(stderr, "%s\n", error.c_str());
        return 1;
    }
    context.GetPipelines().Register(*program);
    const Constant &offset = program->Uniform("uOffset");
    const Constant &depth = program->Uniform("uDepth");
    const Constant &tint = program->Uniform("uTint");
    const Constant &useTexture = program->Uniform("uUseTexture");
    const Constant &texture = program->Sampler("uTexture");
    EXPECT(offset.Valid() && tint.Valid() && texture.Valid() && useTexture.Valid());

    ImageDesc colorDesc;
    colorDesc.width = 64u;
    colorDesc.height = 32u;
    colorDesc.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    const TextureId color = gpu.CreateTexture(colorDesc, "color");
    ImageDesc depthDesc;
    depthDesc.format = VK_FORMAT_D24_UNORM_S8_UINT;
    if (!device.FormatSupports(depthDesc.format, VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT)) {
        depthDesc.format = VK_FORMAT_D32_SFLOAT_S8_UINT;
    }
    depthDesc.width = 64u;
    depthDesc.height = 32u;
    depthDesc.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    const TextureId depthTexture = gpu.CreateTexture(depthDesc, "depth");

    ImageDesc red;
    red.width = red.height = 2u;
    const TextureId redTexture = gpu.CreateTexture(red, "red");
    const std::uint32_t texels[] = {0xff0000ffu, 0xff0000ffu, 0xff0000ffu, 0xff0000ffu};
    gpu.Upload(redTexture, 0u, 0u, 0u, 0u, 2u, 2u, texels, sizeof(texels));

    // A quad in the lower-left quarter (GL: x,y in -1..0) as two CCW
    // triangles, and a back-facing triangle that culling drops.
    const float quad[] = {-1.0f, -1.0f, 0.0f, -1.0f, 0.0f, 0.0f, -1.0f, -1.0f, 0.0f, 0.0f, -1.0f, 0.0f};
    const BufferId vertices = gpu.CreateBuffer(sizeof(quad), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                                               MemoryUse::Device, quad);

    gpu.BeginFrame();
    PassTarget target;
    target.colors[0] = &gpu.ImageOf(color);
    target.colorCount = 1u;
    target.depth = &gpu.ImageOf(depthTexture);
    gpu.SetTarget(target);
    DrawState &state = gpu.Main();
    state.Viewport(0.0f, 0.0f, 64.0f, 32.0f);
    state.ClearColor(0.0f, 0.0f, 1.0f, 1.0f);
    state.ClearDepthStencil(true, 1.0f, true, 0u);
    state.UseProgram(program.get());
    state.Set(offset, 0.0f, 0.0f);
    state.Set(depth, 0.5f);
    state.Set(tint, 1.0f, 1.0f, 1.0f, 1.0f);
    state.Set(useTexture, true);
    state.SetTexture(texture, redTexture);
    state.Depth(true, true, VK_COMPARE_OP_LESS);
    state.Cull(VK_CULL_MODE_BACK_BIT, VK_FRONT_FACE_COUNTER_CLOCKWISE);
    state.Vertices().Binding(0u, gpu.Handle(vertices), 0u, 8u);
    state.Vertices().Attribute(0u, 0u, VK_FORMAT_R32G32_SFLOAT, 0u);
    state.Draw(6u);
    // Behind the first (depth 0.75 > 0.5 in GL's -1..1): hidden.
    state.Set(depth, 0.75f);
    state.Set(useTexture, false);
    state.Set(tint, 0.0f, 1.0f, 0.0f, 1.0f);
    state.Draw(6u);
    // Moved right into the empty lower-right quarter: green.
    state.Set(offset, 1.0f, 0.0f);
    state.Draw(6u);
    gpu.EndFrame();
    context.Drain();

    const auto pixels = gpu.Read(gpu.ImageOf(color), 0u, 0u, 0, 0, 64u, 32u);
    const auto pixel = [&](int x, int y) {
        std::uint32_t value = 0u;
        std::memcpy(&value, pixels.data() + (static_cast<std::size_t>(y) * 64u + x) * 4u, 4u);
        return value;
    };
    std::printf("lower-left %08x lower-right %08x top %08x\n", pixel(8, 4), pixel(40, 4), pixel(8, 28));
    // Row 0 is the bottom, as GL stores it.
    EXPECT(pixel(8, 4) == 0xff0000ffu);    // red quad, not the green behind it
    EXPECT(pixel(40, 4) == 0xff00ff00u);   // green quad, lower right
    EXPECT(pixel(8, 28) == 0xffff0000u);   // clear blue above

    // The same drawing with values in push constants (a texture index, a
    // vec2 and a vec4) reads the same pixels.
    ProgramSources pushSources = sources;
    pushSources.name = "test push";
    pushSources.pushConstants = {"uOffset", "uTint", "uTexture"};
    auto pushProgram = Program::Build(device, pushSources, &error);
    EXPECT(pushProgram != nullptr);
    if (pushProgram) {
        EXPECT(pushProgram->PushBytes() == 28u);
        EXPECT(pushProgram->Uniform("uTint").offset >= pushProgram->PushOffset());
        const Constant &pushOffset = pushProgram->Uniform("uOffset");
        const Constant &pushDepth = pushProgram->Uniform("uDepth");
        const Constant &pushTint = pushProgram->Uniform("uTint");
        const Constant &pushUseTexture = pushProgram->Uniform("uUseTexture");
        const Constant &pushTexture = pushProgram->Sampler("uTexture");
        gpu.BeginFrame();
        gpu.SetTarget(target);
        state.ClearColor(0.0f, 0.0f, 1.0f, 1.0f);
        state.ClearDepthStencil(true, 1.0f, true, 0u);
        state.UseProgram(pushProgram.get());
        state.Set(pushOffset, 0.0f, 0.0f);
        state.Set(pushDepth, 0.5f);
        state.Set(pushTint, 1.0f, 1.0f, 1.0f, 1.0f);
        state.Set(pushUseTexture, true);
        state.SetTexture(pushTexture, redTexture);
        state.Draw(6u);
        state.Set(pushDepth, 0.75f);
        state.Set(pushUseTexture, false);
        state.Set(pushTint, 0.0f, 1.0f, 0.0f, 1.0f);
        state.Draw(6u);
        state.Set(pushOffset, 1.0f, 0.0f);
        state.Draw(6u);
        gpu.EndFrame();
        context.Drain();
        const auto pushed = gpu.Read(gpu.ImageOf(color), 0u, 0u, 0, 0, 64u, 32u);
        EXPECT(pushed == pixels);
        context.GetPipelines().Unregister(*pushProgram);
    }
    EXPECT(device.ValidationErrors() == 0u);
    context.GetPipelines().Unregister(*program);
    std::printf("%s (%d failures)\n", failures == 0 ? "PASS" : "FAIL", failures);
    return failures == 0 ? 0 : 1;
}
