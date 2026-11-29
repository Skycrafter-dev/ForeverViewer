// Shows a map in a GLFW window the module presents to, through the C++
// wrapper (include/foreverviewer/render.hpp).
//
//   foreverviewer-example-glfw-window --packs DIR [--game-data DIR]
//       [--cache DIR] [--no-vsync] [--frames N] MAP.Challenge.Gbx
//
// The camera circles the car at the map's start. Escape or closing the
// window quits; --frames N quits after N frames.

#include <foreverviewer/render.hpp>

// GLFW makes the window without a client API; the module creates the
// Vulkan surface and swapchain on it from its native handles.
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#if defined(_WIN32)
#define GLFW_EXPOSE_NATIVE_WIN32
#else
#define GLFW_EXPOSE_NATIVE_X11
#if GLFW_VERSION_MAJOR > 3 || (GLFW_VERSION_MAJOR == 3 && GLFW_VERSION_MINOR >= 4)
#if __has_include(<wayland-client.h>)
#define GLFW_EXPOSE_NATIVE_WAYLAND
#endif
#endif
#endif
#include <GLFW/glfw3native.h>

#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

namespace {

// The window's native handles, as fvr_context_desc.window takes them.
bool DescribeWindow(GLFWwindow *window, fvr_window_desc *out) {
    *out = FVR_INIT(fvr_window_desc);
#if defined(_WIN32)
    out->platform = FVR_WINDOW_WIN32;
    out->display = GetModuleHandleW(nullptr);
    out->window = reinterpret_cast<std::uintptr_t>(glfwGetWin32Window(window));
    return true;
#else
#if defined(GLFW_EXPOSE_NATIVE_WAYLAND)
    if (glfwGetPlatform() == GLFW_PLATFORM_WAYLAND) {
        out->platform = FVR_WINDOW_WAYLAND;
        out->display = glfwGetWaylandDisplay();
        out->window = reinterpret_cast<std::uintptr_t>(glfwGetWaylandWindow(window));
        return true;
    }
#endif
    out->platform = FVR_WINDOW_XLIB;
    out->display = glfwGetX11Display();
    out->window = static_cast<std::uint64_t>(glfwGetX11Window(window));
    return out->display != nullptr;
#endif
}

int Fail(const char *what) {
    std::fprintf(stderr, "%s: %s\n", what, fvr_last_error());
    return 1;
}

}  // namespace

int main(int argc, char **argv) {
    const char *packs = nullptr, *gameData = nullptr, *cache = nullptr, *mapPath = nullptr;
    bool vsync = true;
    long frameLimit = 0;
    for (int i = 1; i < argc; ++i) {
        const std::string argument = argv[i];
        const bool hasValue = i + 1 < argc;
        if (argument == "--packs" && hasValue) packs = argv[++i];
        else if (argument == "--game-data" && hasValue) gameData = argv[++i];
        else if (argument == "--cache" && hasValue) cache = argv[++i];
        else if (argument == "--frames" && hasValue) frameLimit = std::strtol(argv[++i], nullptr, 10);
        else if (argument == "--no-vsync") vsync = false;
        else mapPath = argv[i];
    }
    if (packs == nullptr || mapPath == nullptr) {
        std::fprintf(stderr,
                     "usage: %s --packs DIR [--game-data DIR] [--cache DIR] [--no-vsync] [--frames N] "
                     "MAP.Challenge.Gbx\n",
                     argv[0]);
        return 2;
    }

    if (glfwInit() != GLFW_TRUE) {
        std::fprintf(stderr, "glfw: no display\n");
        return 1;
    }
    glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
    GLFWwindow *window = glfwCreateWindow(1280, 720, "ForeverViewer", nullptr, nullptr);
    fvr_window_desc windowDesc;
    if (window == nullptr || !DescribeWindow(window, &windowDesc)) {
        std::fprintf(stderr, "glfw: no window\n");
        glfwTerminate();
        return 1;
    }

    int status = 0;
    {
        // The context makes its device for the window.
        fvr_context_desc desc = FVR_INIT(fvr_context_desc);
        desc.packs_directory = packs;
        desc.game_data_directory = gameData;
        desc.cache_directory = cache;
        desc.window = &windowDesc;
        fvr::Context context = fvr::Context::Create(desc);
        if (!context) {
            status = Fail("context");
        } else {
            std::printf("device: %s\n", context.Vulkan().device_name);
        }

        fvr::Scene scene;
        if (status == 0) {
            const auto start = std::chrono::steady_clock::now();
            // Shown at once; a light map still to bake fills in as frames are drawn.
            fvr_map_desc map = FVR_INIT(fvr_map_desc);
            map.path = mapPath;
            map.flags = FVR_SCENE_LIGHTING_IN_BACKGROUND;
            scene = fvr::Scene::LoadMap(context, map);
            if (!scene) status = Fail("map");
            else
                std::printf("map \"%s\" loaded in %.0f ms\n", scene.Info().name,
                            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
                                    .count());
        }

        int width = 0, height = 0;
        glfwGetFramebufferSize(window, &width, &height);
        fvr::Target target;
        if (status == 0) {
            target = fvr::Target::ForWindow(context, static_cast<std::uint32_t>(width),
                                            static_cast<std::uint32_t>(height), vsync);
            if (!target) status = Fail("window target");
        }

        if (status == 0) {
            const fvr_scene_info info = scene.Info();
            fvr_vehicle car = FVR_INIT(fvr_vehicle);
            std::memcpy(car.position, info.start_position, sizeof car.position);
            std::memcpy(car.rotation, info.start_rotation, sizeof car.rotation);

            const auto begin = std::chrono::steady_clock::now();
            auto lastTitle = begin;
            long frames = 0, framesSinceTitle = 0;
            while (!glfwWindowShouldClose(window) && (frameLimit <= 0 || frames < frameLimit)) {
                glfwPollEvents();
                if (glfwGetKey(window, GLFW_KEY_ESCAPE) == GLFW_PRESS) break;

                int newWidth = 0, newHeight = 0;
                glfwGetFramebufferSize(window, &newWidth, &newHeight);
                if (newWidth == 0 || newHeight == 0) {  // minimised
                    glfwWaitEvents();
                    continue;
                }
                if (newWidth != width || newHeight != height) {
                    width = newWidth;
                    height = newHeight;
                    target.Resize(static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height));
                }

                const double seconds =
                        std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count();
                const double angle = 0.3 * seconds;
                fvr_camera camera = FVR_INIT(fvr_camera);
                camera.position[0] = car.position[0] + 9.0f * static_cast<float>(std::sin(angle));
                camera.position[1] = car.position[1] + 3.0f;
                camera.position[2] = car.position[2] + 9.0f * static_cast<float>(std::cos(angle));
                std::memcpy(camera.target, car.position, sizeof camera.target);
                fvr_view view = FVR_INIT(fvr_view);
                view.camera = &camera;
                view.time_seconds = seconds;
                view.vehicles = &car;
                view.vehicle_count = 1u;
                // Draws, then presents to the window.
                if (!scene.Render(target, view)) {
                    status = Fail("render");
                    break;
                }
                ++frames;
                ++framesSinceTitle;

                const auto now = std::chrono::steady_clock::now();
                const double sinceTitle = std::chrono::duration<double>(now - lastTitle).count();
                if (sinceTitle >= 1.0) {
                    const std::string title =
                            "ForeverViewer - " + std::to_string(static_cast<int>(framesSinceTitle / sinceTitle)) +
                            " fps";
                    glfwSetWindowTitle(window, title.c_str());
                    lastTitle = now;
                    framesSinceTitle = 0;
                }
            }
            context.WaitIdle();
            const double seconds =
                    std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count();
            std::printf("%ld frames presented in %.1f s (%.0f fps)\n", frames, seconds,
                        static_cast<double>(frames) / seconds);
        }
        // Target, scene and context are destroyed here, before the window.
    }
    glfwDestroyWindow(window);
    glfwTerminate();
    return status;
}
