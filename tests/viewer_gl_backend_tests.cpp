#include "app/viewer/gl_backend.h"

#include <iostream>
#include <optional>
#include <string>

namespace {

bool Check(bool condition, const char *message) {
    if (!condition) std::cerr << message << '\n';
    return condition;
}

#if defined(__linux__)
struct SavedEnvironment {
    const char *name;
    std::optional<std::string> value;
    explicit SavedEnvironment(const char *key) : name(key) {
        if (const char *text = std::getenv(key)) value = text;
    }
    ~SavedEnvironment() {
        if (value) setenv(name, value->c_str(), 1);
        else unsetenv(name);
    }
};
#endif

} // namespace

int main() {
    using namespace foreverviewer;
    bool ok = Check(ParseGlBackend("auto") == GlBackend::Auto,
                    "auto backend was not parsed") &&
              Check(ParseGlBackend("zink") == GlBackend::Zink,
                    "Zink backend was not parsed");
    for (const auto *invalid : {"", "vulkan", "Zink", "zink ", "auto,zink"}) {
        ok &= Check(!ParseGlBackend(invalid), "invalid backend was accepted");
    }
    for (const auto *renderer : {"NVIDIA GeForce RTX 5060/PCIe/SSE2",
                                "llvmpipe (LLVM)", "not zink Vulkan", "zink", ""}) {
        ok &= Check(!GlBackendMatchesRenderer(GlBackend::Zink, renderer),
                    "explicit Zink silently accepted another renderer");
        ok &= Check(GlBackendMatchesRenderer(GlBackend::Auto, renderer),
                    "automatic backend constrained the existing renderer");
    }
    ok &= Check(!GlBackendMatchesRenderer(GlBackend::Zink, nullptr),
                "explicit Zink accepted an absent renderer");
    ok &= Check(GlBackendMatchesRenderer(GlBackend::Zink,
                    "zink Vulkan 1.4(NVIDIA GeForce RTX 5060 (NVIDIA_PROPRIETARY))"),
                "native-reference Zink renderer was rejected");
    ok &= Check(GlBackendMatchesRenderer(GlBackend::Zink, "zink (other device)"),
                "backend selection was incorrectly tied to one device");
    std::string error = "unchanged";
#if defined(__linux__)
    SavedEnvironment vendor("__EGL_VENDOR_LIBRARY_FILENAMES");
    SavedEnvironment loader("MESA_LOADER_DRIVER_OVERRIDE");
    SavedEnvironment gallium("GALLIUM_DRIVER");
    setenv(vendor.name, "/custom/mesa-vendor.json", 1);
    setenv(loader.name, "existing-loader", 1);
    setenv(gallium.name, "existing-driver", 1);
    ok &= Check(PrepareGlBackendEnvironment(GlBackend::Auto, &error) &&
                error == "unchanged" &&
                std::string(std::getenv(loader.name)) == "existing-loader" &&
                std::string(std::getenv(gallium.name)) == "existing-driver" &&
                std::string(std::getenv(vendor.name)) == "/custom/mesa-vendor.json",
                "automatic selection changed the process environment");
    ok &= Check(PrepareGlBackendEnvironment(GlBackend::Zink, &error) &&
                std::string(std::getenv(loader.name)) == "zink" &&
                std::string(std::getenv(gallium.name)) == "zink" &&
                std::string(std::getenv(vendor.name)) == "/custom/mesa-vendor.json",
                "explicit selection lost its driver or custom vendor path");
#else
    ok &= Check(PrepareGlBackendEnvironment(GlBackend::Auto, &error),
                "automatic selection failed");
    ok &= Check(!PrepareGlBackendEnvironment(GlBackend::Zink, &error) &&
                error != "unchanged",
                "unsupported platform silently accepted Zink");
#endif
    return ok ? 0 : 1;
}
