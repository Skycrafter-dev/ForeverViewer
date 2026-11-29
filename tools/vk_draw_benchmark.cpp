// foreverviewer-vk-draw-benchmark: CPU cost of one draw through vk::DrawState.
//
//   foreverviewer-vk-draw-benchmark [--frames N] [--draws N] [--device N] [scenario...]
//
// Records draws on the frame thread into a small target and prints the
// thread CPU nanoseconds per draw of each scenario (recording only; frame
// submission is outside the timed part). Programs carry a ~2 KB constant
// block like the renderer's world programs.
//   static    same state each draw, nothing written
//   instance  one program and pipeline, a matrix and a vector written per draw
//   push      as instance, with those two values in push constants
//   mixed     4 programs x 2 blend states, values written per draw
//   replay    the mixed draws captured once, replayed with a matrix patched
//   workers   the mixed draws through a worker DrawState per 64-draw chunk
//             (CopyStateFrom + RecordInto, as world chunks start)

#include "app/vk/gpu.h"

#include <time.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

using namespace foreverviewer::vk;

namespace {

double ThreadNs() {
    timespec time{};
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &time);
    return static_cast<double>(time.tv_sec) * 1e9 + static_cast<double>(time.tv_nsec);
}

// A world-like program: two matrices, 96 vec4 constants (1.5 KB), a 32-vec4
// array (the large block) and two samplers.
std::string VertexSource(int variant) {
    std::string source = "#version 330 core\nlayout(location = 0) in vec3 aPosition;\n"
                         "layout(location = 1) in vec2 aUv;\n"
                         "uniform mat4 uViewProjection;\nuniform mat4 uModel;\n"
                         "uniform vec4 uRows[32];\n";
    for (int index = 0; index < 96; ++index) source += "uniform vec4 uK" + std::to_string(index) + ";\n";
    source += "out vec2 vUv;\nout vec4 vColor;\nvoid main() {\n  vec4 sum = vec4(0.0);\n";
    for (int index = 0; index < 96; ++index) source += "  sum += uK" + std::to_string(index) + ";\n";
    source += "  sum += uRows[gl_VertexID & 31];\n  vUv = aUv;\n  vColor = sum * " +
              std::to_string(variant + 1) + ".0;\n"
              "  gl_Position = uViewProjection * uModel * vec4(aPosition, 1.0);\n}\n";
    return source;
}

const char *FragmentSource = R"(#version 330 core
in vec2 vUv;
in vec4 vColor;
uniform sampler2D uDiffuse;
uniform sampler2D uLight;
uniform vec4 uTint;
out vec4 fragColor;
void main() {
    fragColor = texture(uDiffuse, vUv) * texture(uLight, vUv) * uTint + vColor * 0.0;
}
)";

struct Slots {
    Constant viewProjection, model, rows, tint, diffuse, light;
    std::vector<Constant> k;
};

}  // namespace

int main(int argc, char **argv) {
    int frames = 40;
    int drawsPerFrame = 4000;
    int deviceIndex = -1;
    std::vector<std::string> scenarios;
    for (int index = 1; index < argc; ++index) {
        const std::string argument = argv[index];
        if (argument == "--frames" && index + 1 < argc) frames = std::atoi(argv[++index]);
        else if (argument == "--draws" && index + 1 < argc) drawsPerFrame = std::atoi(argv[++index]);
        else if (argument == "--device" && index + 1 < argc) deviceIndex = std::atoi(argv[++index]);
        else scenarios.push_back(argument);
    }
    if (scenarios.empty()) scenarios = {"static", "instance", "push", "mixed", "replay", "workers"};

    DeviceOptions options;
    options.validation = std::getenv("FOREVERVIEWER_VK_VALIDATION") != nullptr;
    if (deviceIndex >= 0) options.physicalDeviceIndex = static_cast<std::uint32_t>(deviceIndex);
    Device device(options);
    std::printf("device: %s\n", device.Name().c_str());
    Context context(device, 2u);
    Gpu gpu(context);

    std::vector<std::unique_ptr<Program>> programs;
    std::vector<Slots> slots;
    // Programs 0-3 for the mixed draws; 4 keeps uModel and uTint in push constants.
    for (int variant = 0; variant < 5; ++variant) {
        ProgramSources sources;
        sources.name = "bench" + std::to_string(variant);
        sources.vertex = VertexSource(variant);
        sources.fragment = FragmentSource;
        if (variant == 4) sources.pushConstants = {"uModel", "uTint"};
        std::string error;
        auto program = Program::Build(device, sources, &error);
        if (!program) {
            std::fprintf(stderr, "%s\n", error.c_str());
            return 1;
        }
        context.GetPipelines().Register(*program);
        Slots slot;
        slot.viewProjection = program->Uniform("uViewProjection");
        slot.model = program->Uniform("uModel");
        slot.rows = program->Uniform("uRows");
        slot.tint = program->Uniform("uTint");
        slot.diffuse = program->Sampler("uDiffuse");
        slot.light = program->Sampler("uLight");
        for (int index = 0; index < 96; ++index) slot.k.push_back(program->Uniform("uK" + std::to_string(index)));
        if (variant == 0) {
            std::printf("constant block %u bytes, large arrays from %u\n", program->ConstantBytes(),
                        program->LargeOffset());
        }
        slots.push_back(std::move(slot));
        programs.push_back(std::move(program));
    }

    ImageDesc colorDesc;
    colorDesc.width = colorDesc.height = 64u;
    colorDesc.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    const TextureId color = gpu.CreateTexture(colorDesc, "color");
    ImageDesc depthDesc;
    depthDesc.format = VK_FORMAT_D32_SFLOAT;
    depthDesc.width = depthDesc.height = 64u;
    depthDesc.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    const TextureId depth = gpu.CreateTexture(depthDesc, "depth");
    ImageDesc small;
    small.width = small.height = 4u;
    const TextureId diffuse = gpu.CreateTexture(small, "diffuse");
    const TextureId light = gpu.CreateTexture(small, "light");
    const std::vector<std::uint32_t> texels(16u, 0xffffffffu);
    gpu.Upload(diffuse, 0u, 0u, 0u, 0u, 4u, 4u, texels.data(), texels.size() * 4u);
    gpu.Upload(light, 0u, 0u, 0u, 0u, 4u, 4u, texels.data(), texels.size() * 4u);
    const float vertices[] = {0, 0, 0, 0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1};
    const std::uint16_t indices[] = {0, 1, 2};
    const BufferId vertexBuffer = gpu.CreateBuffer(sizeof vertices, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                                                   MemoryUse::Device, vertices);
    const BufferId indexBuffer = gpu.CreateBuffer(sizeof indices, VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
                                                  MemoryUse::Device, indices);
    PassTarget target;
    target.colors[0] = &gpu.ImageOf(color);
    target.colorCount = 1u;
    target.depth = &gpu.ImageOf(depth);

    // The state every scenario starts from.
    const auto setUp = [&](DrawState &state) {
        state.Viewport(0.0f, 0.0f, 64.0f, 64.0f);
        state.Depth(true, true, VK_COMPARE_OP_LESS_OR_EQUAL);
        state.Cull(VK_CULL_MODE_BACK_BIT);
        state.Vertices().Clear();
        state.Vertices().Binding(0u, gpu.Handle(vertexBuffer), 0u, 20u);
        state.Vertices().Attribute(0u, 0u, VK_FORMAT_R32G32B32_SFLOAT, 0u);
        state.Vertices().Attribute(1u, 0u, VK_FORMAT_R32G32_SFLOAT, 12u);
        state.Vertices().indexBuffer = gpu.Handle(indexBuffer);
        state.Vertices().indexType = VK_INDEX_TYPE_UINT16;
        for (std::size_t variant = 0u; variant < programs.size(); ++variant) {
            state.UseProgram(programs[variant].get());
            const Slots &slot = slots[variant];
            float identity[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
            state.SetMatrix4(slot.viewProjection, identity);
            state.SetMatrix4(slot.model, identity);
            for (int index = 0; index < 96; ++index) state.Set(slot.k[index], 0.001f * index, 0.0f, 0.0f, 0.0f);
            state.Set(slot.tint, 1.0f, 1.0f, 1.0f, 1.0f);
            state.SetTexture(slot.diffuse, diffuse);
            state.SetTexture(slot.light, light);
        }
        state.UseProgram(programs[0].get());
    };
    float model[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    // The draw of index `draw` in the mixed scenario.
    const auto mixedDraw = [&](DrawState &state, int draw) {
        const int variant = draw & 3;
        state.UseProgram(programs[variant].get());
        state.Blend((draw >> 2) & 1, VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA);
        model[12] = static_cast<float>(draw) * 0.001f;
        state.SetMatrix4(slots[variant].model, model);
        state.Set(slots[variant].tint, 1.0f, 1.0f, 1.0f, static_cast<float>(draw & 7) * 0.1f);
        state.DrawIndexed(3u);
    };

    // Warm pipelines once.
    gpu.BeginFrame();
    gpu.SetTarget(target);
    setUp(gpu.Main());
    for (int draw = 0; draw < 16; ++draw) mixedDraw(gpu.Main(), draw);
    gpu.EndPass();
    gpu.EndFrame();

    for (const std::string &scenario : scenarios) {
        std::vector<DrawState::CapturedDraw> captured;
        if (scenario == "replay") {
            gpu.BeginFrame();
            gpu.SetTarget(target);
            DrawState &state = gpu.Main();
            setUp(state);
            state.Capture(&captured);
            for (int draw = 0; draw < 64; ++draw) mixedDraw(state, draw);
            state.Capture(nullptr);
            gpu.EndPass();
            gpu.EndFrame();
        }
        double total = 0.0;
        long draws = 0;
        for (int frame = 0; frame < frames; ++frame) {
            gpu.BeginFrame();
            gpu.SetTarget(target);
            DrawState &state = gpu.Main();
            setUp(state);
            state.DrawIndexed(3u);
            const double start = ThreadNs();
            if (scenario == "static") {
                for (int draw = 0; draw < drawsPerFrame; ++draw) state.DrawIndexed(3u);
            } else if (scenario == "instance") {
                for (int draw = 0; draw < drawsPerFrame; ++draw) {
                    model[12] = static_cast<float>(draw) * 0.001f;
                    state.SetMatrix4(slots[0].model, model);
                    state.Set(slots[0].tint, 1.0f, 1.0f, 1.0f, static_cast<float>(draw & 7) * 0.1f);
                    state.DrawIndexed(3u);
                }
            } else if (scenario == "push") {
                state.UseProgram(programs[4].get());
                for (int draw = 0; draw < drawsPerFrame; ++draw) {
                    model[12] = static_cast<float>(draw) * 0.001f;
                    state.SetMatrix4(slots[4].model, model);
                    state.Set(slots[4].tint, 1.0f, 1.0f, 1.0f, static_cast<float>(draw & 7) * 0.1f);
                    state.DrawIndexed(3u);
                }
            } else if (scenario == "mixed") {
                for (int draw = 0; draw < drawsPerFrame; ++draw) mixedDraw(state, draw);
            } else if (scenario == "replay") {
                for (int draw = 0; draw < drawsPerFrame; ++draw) {
                    const auto &capture = captured[static_cast<std::size_t>(draw) % captured.size()];
                    const int variant = draw & 3;
                    state.Replay(capture, [&](DrawState &replaying) {
                        model[13] = static_cast<float>(draw) * 0.001f;
                        replaying.SetMatrix4(slots[variant].viewProjection, model);
                    });
                }
            } else if (scenario == "workers") {
                Pass &pass = gpu.EnsurePass();
                DrawState &worker = gpu.Worker(1u);
                for (int first = 0; first < drawsPerFrame; first += 64) {
                    const std::vector<Recorder *> segment = pass.Segments(1u);
                    worker.CopyStateFrom(state);
                    worker.RecordInto(segment.front());
                    for (int draw = first; draw < std::min(first + 64, drawsPerFrame); ++draw) mixedDraw(worker, draw);
                    worker.RecordInto(nullptr);
                }
            } else {
                std::fprintf(stderr, "unknown scenario %s\n", scenario.c_str());
                return 1;
            }
            total += ThreadNs() - start;
            draws += drawsPerFrame;
            gpu.EndPass();
            gpu.EndFrame();
        }
        context.Drain();
        std::printf("%-9s %7.1f ns/draw  (%ld draws)\n", scenario.c_str(), total / static_cast<double>(draws), draws);
    }
    context.Drain();
    for (const auto &program : programs) context.GetPipelines().Unregister(*program);
    if (device.ValidationErrors() != 0u) {
        std::printf("validation errors: %u\n", static_cast<unsigned>(device.ValidationErrors()));
        return 1;
    }
    return 0;
}
