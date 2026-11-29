// foreverviewer-interop-gl-benchmark: what an OpenGL host pays to show the
// renderer's frames, zero-copy (shared memory + semaphores) against reading
// them back through the CPU. The host is a headless EGL context on the GPU
// the renderer uses; each frame it copies the renderer's frame into its own
// back buffer (a blit, as a compositor would), so every mode ends with the
// frame in a GL image.
//
//   foreverviewer-interop-gl-benchmark --packs DIR [--game-data DIR] [--cache DIR]
//       [--width W] [--height H] [--seconds S] [--latency-frames N] [--slots N]
//       [--gl-first] [--modes vulkan,shared,raw,readback] REPLAY[::CHALLENGE]
//
// Modes:
//   vulkan    the renderer alone into its own image (no host): the reference
//   shared    vk::SharedFrames + GlSharedFrames: no copy, GPU-side waits only
//   raw       Vulkan readback of the RGBA rows (vk::Gpu::Read), glTextureSubImage2D
//   readback  embed::Renderer::ReadPixels (top-down RGB), glTextureSubImage2D
// Per mode: throughput (frames back to back), the host's CPU time per frame
// spent on getting the frame into GL, and latency (each frame waited for:
// from BeginFrame to the frame in the host's back buffer). Then a check that
// a shared frame reads in GL exactly as Vulkan wrote it.

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GL/glcorearb.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

#include <foreverviewer/embed.h>

#include "app/viewer/renderer.h"
#include "app/vk/gpu.h"
#include "app/vk/interop.h"
#include "interop/gl_shared_frames.h"

namespace fe = foreverviewer::embed;
namespace vk = foreverviewer::vk;
using foreverviewer::interop::GlSharedFrames;

namespace {

using Clock = std::chrono::steady_clock;
constexpr double CountdownMs = 2600.0;
constexpr double FrameMs = 1000.0 / 60.0;

double Ms(Clock::time_point from, Clock::time_point to) {
    return std::chrono::duration<double, std::milli>(to - from).count();
}

struct Arguments {
    std::string packs, gameData, cache, replay;
    int width = 1920, height = 1080;
    double seconds = 4.0;
    int latencyFrames = 120;
    int slots = 3;
    bool glFirst = false;
    std::vector<std::string> modes{"vulkan", "shared", "raw", "readback"};
};

std::optional<Arguments> Parse(int argc, char **argv) {
    Arguments a;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        const bool value = i + 1 < argc;
        if (arg == "--packs" && value) a.packs = argv[++i];
        else if (arg == "--game-data" && value) a.gameData = argv[++i];
        else if (arg == "--cache" && value) a.cache = argv[++i];
        else if (arg == "--width" && value) a.width = std::atoi(argv[++i]);
        else if (arg == "--height" && value) a.height = std::atoi(argv[++i]);
        else if (arg == "--seconds" && value) a.seconds = std::atof(argv[++i]);
        else if (arg == "--latency-frames" && value) a.latencyFrames = std::atoi(argv[++i]);
        else if (arg == "--slots" && value) a.slots = std::max(1, std::atoi(argv[++i]));
        else if (arg == "--gl-first") a.glFirst = true;
        else if (arg == "--modes" && value) {
            a.modes.clear();
            std::stringstream list(argv[++i]);
            for (std::string mode; std::getline(list, mode, ',');) a.modes.push_back(mode);
        } else if (!arg.empty() && arg[0] != '-' && a.replay.empty()) a.replay = arg;
        else return std::nullopt;
    }
    if (a.packs.empty() || a.replay.empty()) return std::nullopt;
    return a;
}

bool ReadFile(const std::filesystem::path &path, std::vector<std::uint8_t> *bytes) {
    std::ifstream file(path, std::ios::binary);
    if (!file) return false;
    bytes->assign(std::istreambuf_iterator<char>(file), {});
    return true;
}

struct Stats {
    double mean = 0.0, p50 = 0.0, p95 = 0.0, p99 = 0.0;
};

Stats Summarize(std::vector<double> values) {
    Stats s;
    if (values.empty()) return s;
    std::sort(values.begin(), values.end());
    for (double v : values) s.mean += v;
    s.mean /= static_cast<double>(values.size());
    const auto at = [&](double q) {
        return values[std::min(values.size() - 1, static_cast<std::size_t>(q * static_cast<double>(values.size())))];
    };
    s.p50 = at(0.5);
    s.p95 = at(0.95);
    s.p99 = at(0.99);
    return s;
}

// GL entry points the host uses beyond the interop ones.
struct Gl {
    PFNGLCREATEFRAMEBUFFERSPROC createFramebuffers;
    PFNGLNAMEDFRAMEBUFFERTEXTUREPROC framebufferTexture;
    PFNGLBLITNAMEDFRAMEBUFFERPROC blit;
    PFNGLCREATETEXTURESPROC createTextures;
    PFNGLTEXTURESTORAGE2DPROC textureStorage;
    PFNGLTEXTURESUBIMAGE2DPROC textureSubImage;
    PFNGLBINDFRAMEBUFFERPROC bindFramebuffer;
    PFNGLREADPIXELSPROC readPixels;
    PFNGLPIXELSTOREIPROC pixelStore;
    PFNGLFENCESYNCPROC fenceSync;
    PFNGLCLIENTWAITSYNCPROC clientWaitSync;
    PFNGLDELETESYNCPROC deleteSync;
    PFNGLFLUSHPROC flush;
    PFNGLFINISHPROC finish;
    PFNGLGETSTRINGPROC getString;
    PFNGLCHECKNAMEDFRAMEBUFFERSTATUSPROC checkFramebuffer;
    PFNGLGETERRORPROC getError;

    bool Load() {
        const auto load = [](auto &function, const char *name) {
            function = reinterpret_cast<std::remove_reference_t<decltype(function)>>(eglGetProcAddress(name));
            return function != nullptr;
        };
        return load(createFramebuffers, "glCreateFramebuffers") &&
               load(framebufferTexture, "glNamedFramebufferTexture") && load(blit, "glBlitNamedFramebuffer") &&
               load(createTextures, "glCreateTextures") && load(textureStorage, "glTextureStorage2D") &&
               load(textureSubImage, "glTextureSubImage2D") && load(bindFramebuffer, "glBindFramebuffer") &&
               load(readPixels, "glReadPixels") && load(pixelStore, "glPixelStorei") &&
               load(fenceSync, "glFenceSync") && load(clientWaitSync, "glClientWaitSync") &&
               load(deleteSync, "glDeleteSync") && load(flush, "glFlush") && load(finish, "glFinish") &&
               load(getString, "glGetString") && load(checkFramebuffer, "glCheckNamedFramebufferStatus") &&
               load(getError, "glGetError");
    }
};

void *EglProc(const char *name) { return reinterpret_cast<void *>(eglGetProcAddress(name)); }

// A surfaceless GL 4.5 core context on the EGL device that is the Vulkan device.
// Without a device (--gl-first), the first EGL device that is not a
// software renderer; SameDevice is checked once the device exists.
bool CreateGlContext(vk::Device *device, GlSharedFrames *interop, std::string *error) {
    const auto queryDevices = reinterpret_cast<PFNEGLQUERYDEVICESEXTPROC>(eglGetProcAddress("eglQueryDevicesEXT"));
    const auto platformDisplay =
            reinterpret_cast<PFNEGLGETPLATFORMDISPLAYEXTPROC>(eglGetProcAddress("eglGetPlatformDisplayEXT"));
    if (queryDevices == nullptr || platformDisplay == nullptr) {
        *error = "EGL lacks EXT_device_enumeration / EXT_platform_base";
        return false;
    }
    EGLDeviceEXT devices[16];
    EGLint count = 0;
    if (!queryDevices(16, devices, &count)) {
        *error = "eglQueryDevicesEXT failed";
        return false;
    }
    for (EGLint index = 0; index < count; ++index) {
        EGLDisplay display = platformDisplay(EGL_PLATFORM_DEVICE_EXT, devices[index], nullptr);
        if (display == EGL_NO_DISPLAY || !eglInitialize(display, nullptr, nullptr)) continue;
        eglBindAPI(EGL_OPENGL_API);
        const EGLint configAttributes[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT,
                                           EGL_NONE};
        EGLConfig config = nullptr;
        EGLint configs = 0;
        if (!eglChooseConfig(display, configAttributes, &config, 1, &configs) || configs == 0) continue;
        const EGLint contextAttributes[] = {EGL_CONTEXT_MAJOR_VERSION, 4, EGL_CONTEXT_MINOR_VERSION, 5,
                                            EGL_CONTEXT_OPENGL_PROFILE_MASK, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT,
                                            EGL_NONE};
        EGLContext context = eglCreateContext(display, config, EGL_NO_CONTEXT, contextAttributes);
        if (context == EGL_NO_CONTEXT) continue;
        if (!eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context)) continue;
        std::string why;
        if (interop->Load(&EglProc, &why)) {
            if (device != nullptr && interop->SameDevice(*device)) return true;
            const auto getString = reinterpret_cast<const GLubyte *(*)(GLenum)>(eglGetProcAddress("glGetString"));
            const char *renderer = reinterpret_cast<const char *>(getString(GL_RENDERER));
            if (device == nullptr && renderer != nullptr && std::strstr(renderer, "llvmpipe") == nullptr) return true;
        }
        eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        eglDestroyContext(display, context);
        *error = why.empty() ? "no EGL device is the Vulkan device" : why;
    }
    if (error->empty()) *error = "no EGL device";
    return false;
}

}  // namespace

int main(int argc, char **argv) {
    const std::optional<Arguments> parsed = Parse(argc, argv);
    if (!parsed) {
        std::fprintf(stderr,
                     "usage: %s --packs DIR [--game-data DIR] [--cache DIR] [--width W] [--height H] "
                     "[--seconds S] [--latency-frames N] [--slots N] [--gl-first] [--modes vulkan,shared,raw,readback] "
                     "REPLAY[::CHALLENGE]\n",
                     argv[0]);
        return 2;
    }
    const Arguments &args = *parsed;
    const int W = args.width, H = args.height;

    // --gl-first makes the GL context before any Vulkan device, as a host
    // that starts with its GL UI would.
    GlSharedFrames interop;
    std::string error;
    if (args.glFirst && !CreateGlContext(nullptr, &interop, &error)) {
        std::fprintf(stderr, "GL host: %s\n", error.c_str());
        return 1;
    }
    vk::DeviceOptions deviceOptions;
    deviceOptions.validation = std::getenv("FOREVERVIEWER_VK_VALIDATION") != nullptr;
    vk::Device device(deviceOptions);
    vk::Context context(device, foreverviewer::Renderer::RecordingThreads());
    vk::Gpu gpu(context);
    std::printf("device: %s; external memory fd %d, semaphore fd %d\n", device.Name().c_str(),
                device.Capabilities().externalMemoryFd, device.Capabilities().externalSemaphoreFd);

    if (args.glFirst ? !interop.SameDevice(device) : !CreateGlContext(&device, &interop, &error)) {
        std::fprintf(stderr, "GL host: %s\n", args.glFirst ? "the GL context is another GPU" : error.c_str());
        return 1;
    }
    Gl gl{};
    if (!gl.Load()) {
        std::fprintf(stderr, "GL host: entry points missing\n");
        return 1;
    }
    std::printf("GL host: %s, %s\n", reinterpret_cast<const char *>(gl.getString(GL_RENDERER)),
                reinterpret_cast<const char *>(gl.getString(GL_VERSION)));

    // The host's back buffer and an upload texture for the readback modes.
    GLuint hostTexture = 0u, hostFramebuffer = 0u, uploadTexture = 0u, uploadFramebuffer = 0u;
    gl.createTextures(GL_TEXTURE_2D, 1, &hostTexture);
    gl.textureStorage(hostTexture, 1, GL_RGBA8, W, H);
    gl.createFramebuffers(1, &hostFramebuffer);
    gl.framebufferTexture(hostFramebuffer, GL_COLOR_ATTACHMENT0, hostTexture, 0);
    gl.createTextures(GL_TEXTURE_2D, 1, &uploadTexture);
    gl.textureStorage(uploadTexture, 1, GL_RGBA8, W, H);
    gl.createFramebuffers(1, &uploadFramebuffer);
    gl.framebufferTexture(uploadFramebuffer, GL_COLOR_ATTACHMENT0, uploadTexture, 0);
    gl.pixelStore(GL_UNPACK_ALIGNMENT, 1);
    gl.pixelStore(GL_PACK_ALIGNMENT, 1);

    vk::SharedFrames ring(gpu, static_cast<std::uint32_t>(args.slots), static_cast<std::uint32_t>(W),
                          static_cast<std::uint32_t>(H));
    interop.Import(ring);
    // One read framebuffer per slot, made once (as a host would).
    std::vector<GLuint> slotFramebuffers(ring.Count());
    gl.createFramebuffers(static_cast<GLsizei>(ring.Count()), slotFramebuffers.data());
    for (std::uint32_t slot = 0u; slot < ring.Count(); ++slot) {
        gl.framebufferTexture(slotFramebuffers[slot], GL_COLOR_ATTACHMENT0, interop.Texture(slot), 0);
    }

    vk::ImageDesc colorDesc;
    colorDesc.format = VK_FORMAT_R8G8B8A8_UNORM;
    colorDesc.width = static_cast<std::uint32_t>(W);
    colorDesc.height = static_cast<std::uint32_t>(H);
    colorDesc.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    const vk::TextureId color = gpu.CreateTexture(colorDesc, "benchmark target");

    // The replay's race.
    fe::Options options;
    options.packDirectory = args.packs;
    options.gameDataDirectory = args.gameData;
    options.cacheDirectory = args.cache;
    options.gpu = &gpu;
    const std::size_t separator = args.replay.find("::");
    const std::filesystem::path replayFile = std::filesystem::u8path(args.replay.substr(0, separator));
    std::string stem = replayFile.filename().u8string();
    stem = stem.substr(0, stem.find('.'));
    const std::filesystem::path challengeFile = separator != std::string::npos
            ? std::filesystem::u8path(args.replay.substr(separator + 2u))
            : replayFile.parent_path() / std::filesystem::u8path(stem + ".Challenge.Gbx");
    std::vector<std::uint8_t> replay, challenge;
    if (!ReadFile(replayFile, &replay) || !ReadFile(challengeFile, &challenge)) {
        std::fprintf(stderr, "%s: replay or challenge unreadable\n", stem.c_str());
        return 1;
    }
    fe::ReplayRun run;
    if (!fe::ReadReplay(options, replay, &run, &error)) {
        std::printf("%s: replay without inputs (%s); holding accelerate\n", stem.c_str(), error.c_str());
        run.controls = {{0, fe::Control::Accelerate, 1}};
    }
    auto race = fe::Race::Create(options, challenge, &error);
    if (!race || !race->SetControls(run.controls, &error)) {
        std::fprintf(stderr, "%s: race: %s\n", stem.c_str(), error.c_str());
        return 1;
    }
    auto renderer = fe::Renderer::Create(options, &error);
    if (!renderer || !renderer->LoadRace(*race, &error)) {
        std::fprintf(stderr, "%s: load: %s\n", stem.c_str(), error.c_str());
        return 1;
    }
    const fe::Race::Snapshot start = race->Save();
    std::printf("%s: %dx%d, %d shared slots\n", stem.c_str(), W, H, args.slots);

    std::vector<unsigned char> rgb;
    // One frame of a mode; returns the host's CPU ms spent getting it into GL.
    // `sync` waits until the frame is in the host's back buffer.
    const auto frameOf = [&](const std::string &mode, int frame, bool sync) -> double {
        const double clockMs = frame * FrameMs;
        const double raceMs = std::max(0.0, clockMs - CountdownMs);
        const auto tick = static_cast<std::uint32_t>(raceMs / 10.0);
        if (race->State().timeMs / 10u < tick) race->Step(tick - race->State().timeMs / 10u, &error);
        fe::RaceFrame view;
        view.clockMs = clockMs;
        view.tickBlend = clockMs < CountdownMs ? 1.0f : static_cast<float>((raceMs - tick * 10.0) / 10.0);
        double hostMs = 0.0;
        gpu.BeginFrame();
        if (mode == "shared") {
            auto t = Clock::now();
            vk::Image &target = ring.Begin();
            hostMs += Ms(t, Clock::now());
            renderer->RenderRace(view, {&target, W, H});
            t = Clock::now();
            const std::uint32_t slot = ring.End();
            hostMs += Ms(t, Clock::now());
            gpu.EndFrame();
            t = Clock::now();
            interop.Acquire(slot);
            gl.blit(slotFramebuffers[slot], hostFramebuffer, 0, 0, W, H, 0, 0, W, H, GL_COLOR_BUFFER_BIT, GL_NEAREST);
            interop.Release(slot);
            ring.Released(slot);
            hostMs += Ms(t, Clock::now());
        } else {
            renderer->RenderRace(view, {&gpu.ImageOf(color), W, H});
            gpu.EndFrame();
            if (mode == "raw") {
                const auto t = Clock::now();
                const std::vector<std::byte> texels = gpu.Read(gpu.ImageOf(color), 0u, 0u, 0, 0,
                                                               static_cast<std::uint32_t>(W),
                                                               static_cast<std::uint32_t>(H));
                gl.textureSubImage(uploadTexture, 0, 0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, texels.data());
                gl.blit(uploadFramebuffer, hostFramebuffer, 0, 0, W, H, 0, 0, W, H, GL_COLOR_BUFFER_BIT,
                        GL_NEAREST);
                gl.flush();
                hostMs += Ms(t, Clock::now());
            } else if (mode == "readback") {
                const auto t = Clock::now();
                int w = 0, h = 0;
                renderer->ReadPixels(&rgb, &w, &h, &error);
                gl.textureSubImage(uploadTexture, 0, 0, 0, w, h, GL_RGB, GL_UNSIGNED_BYTE, rgb.data());
                // Top-down rows: flip while composing.
                gl.blit(uploadFramebuffer, hostFramebuffer, 0, 0, W, H, 0, H, W, 0, GL_COLOR_BUFFER_BIT,
                        GL_NEAREST);
                gl.flush();
                hostMs += Ms(t, Clock::now());
            }
        }
        if (sync) {
            if (mode == "vulkan") {
                gpu.Vulkan().Drain();
            } else {
                GLsync fence = gl.fenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
                gl.clientWaitSync(fence, GL_SYNC_FLUSH_COMMANDS_BIT, ~GLuint64(0));
                gl.deleteSync(fence);
            }
        }
        return hostMs;
    };

    const int throughputFrames = std::max(1, static_cast<int>(args.seconds * 1000.0 / FrameMs));
    constexpr int Warmup = 30;
    for (const std::string &mode : args.modes) {
        if (!race->Restore(start, &error)) {
            std::fprintf(stderr, "restore: %s\n", error.c_str());
            return 1;
        }
        renderer->ResetRacePresentation();
        std::vector<double> frameMs, hostMs, latencyMs;
        Clock::time_point steady;
        Clock::time_point last = Clock::now();
        int frame = 0;
        for (; frame < Warmup + throughputFrames; ++frame) {
            if (frame == Warmup) {
                gpu.Vulkan().Drain();
                gl.finish();
                steady = Clock::now();
                last = steady;
            }
            const double host = frameOf(mode, frame, false);
            const auto now = Clock::now();
            if (frame >= Warmup) {
                frameMs.push_back(Ms(last, now));
                hostMs.push_back(host);
            }
            last = now;
        }
        gpu.Vulkan().Drain();
        gl.finish();
        const double steadyMs = Ms(steady, Clock::now());
        for (int index = 0; index < args.latencyFrames; ++index, ++frame) {
            const auto t = Clock::now();
            frameOf(mode, frame, true);
            latencyMs.push_back(Ms(t, Clock::now()));
        }
        const Stats f = Summarize(frameMs), h = Summarize(hostMs), l = Summarize(latencyMs);
        std::printf("%-8s %7.1f fps | frame ms p50 %5.2f p95 %5.2f p99 %5.2f | host ms mean %5.2f p95 %5.2f | "
                    "latency ms mean %5.2f p50 %5.2f p95 %5.2f\n",
                    mode.c_str(), 1000.0 * throughputFrames / steadyMs, f.p50, f.p95, f.p99, h.mean, h.p95, l.mean,
                    l.p50, l.p95);
        std::fflush(stdout);
    }

    // Exactness: a frame Vulkan drew, copied into a shared slot, as GL reads it.
    {
        const std::vector<std::byte> expected = gpu.Read(gpu.ImageOf(color), 0u, 0u, 0, 0,
                                                         static_cast<std::uint32_t>(W),
                                                         static_cast<std::uint32_t>(H));
        gpu.BeginFrame();
        vk::Image &target = ring.Begin();
        gpu.CopyImage(gpu.ImageOf(color), 0u, 0u, 0, 0, target, 0u, 0u, 0, 0, static_cast<std::uint32_t>(W),
                      static_cast<std::uint32_t>(H));
        const std::uint32_t slot = ring.End();
        gpu.EndFrame();
        interop.Acquire(slot);
        std::vector<unsigned char> seen(static_cast<std::size_t>(W) * H * 4u);
        gl.bindFramebuffer(GL_READ_FRAMEBUFFER, slotFramebuffers[slot]);
        gl.readPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, seen.data());
        gl.bindFramebuffer(GL_READ_FRAMEBUFFER, 0);
        interop.Release(slot);
        ring.Released(slot);
        std::size_t differing = 0u;
        for (std::size_t i = 0u; i < seen.size(); ++i) {
            differing += seen[i] != static_cast<unsigned char>(expected[i]);
        }
        std::printf("check: shared frame in GL %s Vulkan's (%zu of %zu bytes differ), GL error 0x%x\n",
                    differing == 0u ? "matches" : "DIFFERS from", differing, seen.size(), gl.getError());
        if (differing != 0u) return 1;
    }
    gpu.Vulkan().Drain();
    gl.finish();
    if (device.ValidationErrors() != 0u) {
        std::printf("validation errors: %u\n", device.ValidationErrors());
        return 1;
    }
    return 0;
}
