// A minimal OpenGL host: a GLFW window with a GL 4.5 context shows a replay
// that ForeverViewer renders with Vulkan, without copying frames through the
// CPU. The renderer draws into shared images (vk::SharedFrames); GL imports
// them once (GlSharedFrames) and each frame waits for the renderer's
// semaphore on the GPU, blits the frame to the window and signals back.
//
//   foreverviewer-example-glfw-gl --packs DIR [--game-data DIR] [--cache DIR]
//       [--frames N] REPLAY[::CHALLENGE]
//
// GL keeps rows bottom-up, as the renderer does, so frames show upright with
// no flip. A host drawing them on a quad samples them with v up as usual.

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

#include <foreverviewer/embed.h>

#include "app/viewer/renderer.h"
#include "app/vk/gpu.h"
#include "app/vk/interop.h"
#include "interop/gl_shared_frames.h"

namespace fe = foreverviewer::embed;
namespace vk = foreverviewer::vk;

namespace {

constexpr unsigned GL_COLOR_BUFFER_BIT_ = 0x00004000u;
constexpr unsigned GL_NEAREST_ = 0x2600u;
constexpr unsigned GL_COLOR_ATTACHMENT0_ = 0x8CE0u;
using CreateFramebuffers = void(FV_GL_API *)(int, unsigned *);
using NamedFramebufferTexture = void(FV_GL_API *)(unsigned, unsigned, unsigned, int);
using BlitNamedFramebuffer = void(FV_GL_API *)(unsigned, unsigned, int, int, int, int, int, int, int, int, unsigned,
                                              unsigned);

void *GlfwProc(const char *name) { return reinterpret_cast<void *>(glfwGetProcAddress(name)); }

bool ReadFile(const std::filesystem::path &path, std::vector<std::uint8_t> *bytes) {
    std::ifstream file(path, std::ios::binary);
    if (!file) return false;
    bytes->assign(std::istreambuf_iterator<char>(file), {});
    return true;
}

}  // namespace

int main(int argc, char **argv) {
    fe::Options options;
    std::string replayArgument;
    int frames = 0;  // 0: until the window closes
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--packs" && i + 1 < argc) options.packDirectory = argv[++i];
        else if (arg == "--game-data" && i + 1 < argc) options.gameDataDirectory = argv[++i];
        else if (arg == "--cache" && i + 1 < argc) options.cacheDirectory = argv[++i];
        else if (arg == "--frames" && i + 1 < argc) frames = std::atoi(argv[++i]);
        else replayArgument = arg;
    }
    if (options.packDirectory.empty() || replayArgument.empty()) {
        std::fprintf(stderr, "usage: %s --packs DIR [--game-data DIR] [--cache DIR] [--frames N] REPLAY\n", argv[0]);
        return 2;
    }

    // The host's window and GL context.
    if (glfwInit() != GLFW_TRUE) return 1;
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 4);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 5);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    GLFWwindow *window = glfwCreateWindow(1280, 720, "ForeverViewer in OpenGL", nullptr, nullptr);
    if (window == nullptr) {
        std::fprintf(stderr, "no GL 4.5 window\n");
        return 1;
    }
    glfwMakeContextCurrent(window);
    glfwSwapInterval(1);
    const auto createFramebuffers = reinterpret_cast<CreateFramebuffers>(GlfwProc("glCreateFramebuffers"));
    const auto framebufferTexture = reinterpret_cast<NamedFramebufferTexture>(GlfwProc("glNamedFramebufferTexture"));
    const auto blit = reinterpret_cast<BlitNamedFramebuffer>(GlfwProc("glBlitNamedFramebuffer"));

    // The renderer's device; it must be the GPU the GL context runs on.
    vk::Device device(vk::DeviceOptions{});
    vk::Context context(device, foreverviewer::Renderer::RecordingThreads());
    vk::Gpu gpu(context);
    foreverviewer::interop::GlSharedFrames interop;
    std::string error;
    if (!interop.Load(&GlfwProc, &error)) {
        std::fprintf(stderr, "GL interop: %s\n", error.c_str());
        return 1;
    }
    if (!interop.SameDevice(device)) {
        std::fprintf(stderr, "the GL context and Vulkan device are different GPUs\n");
        return 1;
    }

    // The track and its replay's driving.
    options.gpu = &gpu;
    const std::size_t separator = replayArgument.find("::");
    const std::filesystem::path replayFile = std::filesystem::u8path(replayArgument.substr(0, separator));
    std::string stem = replayFile.filename().u8string();
    stem = stem.substr(0, stem.find('.'));
    const std::filesystem::path challengeFile = separator != std::string::npos
            ? std::filesystem::u8path(replayArgument.substr(separator + 2u))
            : replayFile.parent_path() / std::filesystem::u8path(stem + ".Challenge.Gbx");
    std::vector<std::uint8_t> replay, challenge;
    if (!ReadFile(replayFile, &replay) || !ReadFile(challengeFile, &challenge)) {
        std::fprintf(stderr, "replay or challenge unreadable\n");
        return 1;
    }
    fe::ReplayRun run;
    if (!fe::ReadReplay(options, replay, &run, &error)) run.controls = {{0, fe::Control::Accelerate, 1}};
    auto race = fe::Race::Create(options, challenge, &error);
    auto renderer = race ? fe::Renderer::Create(options, &error) : nullptr;
    if (!race || !race->SetControls(run.controls, &error) || !renderer || !renderer->LoadRace(*race, &error)) {
        std::fprintf(stderr, "load: %s\n", error.c_str());
        return 1;
    }

    int width = 0, height = 0;
    glfwGetFramebufferSize(window, &width, &height);
    auto ring = std::make_unique<vk::SharedFrames>(gpu, 2u, width, height);
    interop.Import(*ring);
    unsigned framebuffer = 0u;
    createFramebuffers(1, &framebuffer);

    const double startSeconds = glfwGetTime();
    for (int frame = 0; !glfwWindowShouldClose(window) && (frames == 0 || frame < frames); ++frame) {
        glfwPollEvents();
        int w = 0, h = 0;
        glfwGetFramebufferSize(window, &w, &h);
        if (w > 0 && h > 0 && (w != width || h != height)) {
            // A new size: new shared images (after both sides are done with the old).
            gpu.Vulkan().Drain();
            interop.Destroy();
            ring = std::make_unique<vk::SharedFrames>(gpu, 2u, w, h);
            interop.Import(*ring);
            width = w;
            height = h;
        }
        const double clockMs = (glfwGetTime() - startSeconds) * 1000.0;
        const double raceMs = std::max(0.0, clockMs - 2600.0);
        const auto tick = static_cast<std::uint32_t>(raceMs / 10.0);
        if (race->State().timeMs / 10u < tick) race->Step(tick - race->State().timeMs / 10u, &error);
        fe::RaceFrame view;
        view.clockMs = clockMs;
        view.tickBlend = static_cast<float>((raceMs - tick * 10.0) / 10.0);

        gpu.BeginFrame();
        vk::Image &target = ring->Begin();
        renderer->RenderRace(view, {&target, width, height});
        const std::uint32_t slot = ring->End();
        gpu.EndFrame();

        const unsigned texture = interop.Acquire(slot);
        framebufferTexture(framebuffer, GL_COLOR_ATTACHMENT0_, texture, 0);
        blit(framebuffer, 0u, 0, 0, width, height, 0, 0, width, height, GL_COLOR_BUFFER_BIT_, GL_NEAREST_);
        interop.Release(slot);
        ring->Released(slot);
        glfwSwapBuffers(window);
    }
    gpu.Vulkan().Drain();
    interop.Destroy();
    ring.reset();
    renderer.reset();
    glfwDestroyWindow(window);
    glfwTerminate();
    return 0;
}
