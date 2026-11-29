#include "app/viewer/native_gl_water_targets.h"

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <type_traits>

static_assert(!std::is_move_constructible_v<foreverviewer::NativeGlWaterTargets>);
static_assert(!std::is_copy_constructible_v<foreverviewer::NativeGlWaterTargets>);

namespace {
void Check(bool value, const char *message) {
    if (!value) throw std::runtime_error(message);
}
}

int main(int argc, char **argv) {
    if (argc != 2) return 2;
    try {
        const auto display = eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
        Check(eglInitialize(display, nullptr, nullptr) && eglBindAPI(EGL_OPENGL_API), "EGL initialization");
        const EGLint attributes[]{EGL_CONTEXT_MAJOR_VERSION, 4, EGL_CONTEXT_MINOR_VERSION, 5,
                EGL_CONTEXT_OPENGL_PROFILE_MASK, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT, EGL_NONE};
        const auto context = eglCreateContext(display, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, attributes);
        Check(context != EGL_NO_CONTEXT && eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context), "EGL context");
        std::array<GLuint, 6> names{};
        std::vector<GLuint> ownedTextures, ownedFramebuffers;
        std::array<unsigned, 6> identities{}; // Equal contents, distinct addresses.
        unsigned records = 0;
        {
            foreverviewer::NativeGlWaterTargets targets;
            GLuint read = 0, draw = 0, texture = 0;
            glGenFramebuffers(1, &read); glGenFramebuffers(1, &draw); glGenTextures(1, &texture);
            glBindFramebuffer(GL_READ_FRAMEBUFFER, read); glBindFramebuffer(GL_DRAW_FRAMEBUFFER, draw);
            glActiveTexture(GL_TEXTURE7); glBindTexture(GL_TEXTURE_2D, texture);
            for (unsigned i = 0; i < identities.size(); ++i) {
                auto &target = targets.Get(&identities[i]);
                Check(target.Ensure(8 + i, 9 + i), "independent target allocation");
                Check(target.color != target.nativeColor && target.depth != target.color &&
                        target.depth != target.nativeColor && target.framebuffer != target.nativeFramebuffer,
                        "capture and publication resources aliased");
                names[i] = target.nativeColor;
                GLint r = 0, d = 0, t = 0, active = 0;
                glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &r); glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &d);
                glGetIntegerv(GL_TEXTURE_BINDING_2D, &t); glGetIntegerv(GL_ACTIVE_TEXTURE, &active);
                Check(r == GLint(read) && d == GLint(draw) && t == GLint(texture) && active == GL_TEXTURE7,
                        "allocation changed caller bindings");
                const auto oldName = target.nativeColor;
                Check(target.Ensure(8 + i, 9 + i) && target.nativeColor == oldName, "unchanged target recreated");
                glBindFramebuffer(GL_DRAW_FRAMEBUFFER, target.nativeFramebuffer);
                const std::array<float, 4> color{float(i) / 255.0f, 0.0f, 1.0f, 1.0f};
                glClearBufferfv(GL_COLOR, 0, color.data());
                glBindFramebuffer(GL_DRAW_FRAMEBUFFER, draw);
            }
            Check(targets.Size() == 6, "distinct equal-content bitmap identities collapsed");
            std::ifstream fixture(argv[1]); Check(bool(fixture), "missing native binding fixture");
            std::string line;
            while (std::getline(fixture, line)) {
                if (line.empty() || line[0] == '#') continue;
                std::array<unsigned, 9> row{}; std::istringstream input(line); input >> std::hex;
                for (auto &value : row) input >> value;
                Check(bool(input), "truncated binding row"); input >> std::ws;
                Check(input.eof() && row[3] < 4 && row[4] < 6 && row[7] < 6, "invalid binding row");
                auto &target = targets.Get(&identities[row[4]]);
                glActiveTexture(GL_TEXTURE0 + row[3]); glBindTexture(GL_TEXTURE_2D, target.nativeColor);
                GLint bound = 0; glGetIntegerv(GL_TEXTURE_BINDING_2D, &bound);
                Check(bound == GLint(names[row[7]]), "consumer bound another bitmap's target");
                ++records;
            }
            Check(records == 49152 && targets.Size() == 6, "native binding corpus extent or alias reuse");
            auto &fallbackReflection = targets.Get(nullptr, 0u);
            auto &fallbackRefraction = targets.Get(nullptr, 1u);
            Check(&fallbackReflection != &fallbackRefraction, "legacy fallback pair aliased");
            for (unsigned material = 0; material < 1024; ++material) {
                Check(&targets.Get(nullptr, 0u) == &fallbackReflection &&
                        &targets.Get(nullptr, 1u) == &fallbackRefraction, "legacy targets allocated per material");
                Check(&targets.Get(&identities[0], material & 1u) == &targets.Get(&identities[0]),
                        "native bitmap identity changed with sampler role");
            }
            Check(targets.Size() == 8, "fallback target count exceeds the legacy pair");
            auto &resized = targets.Get(&identities[0]);
            Check(!resized.Ensure(0, 3) && resized.width == 8 && resized.height == 9,
                    "invalid resize changed valid target");
            Check(resized.Ensure(31, 19), "target resize");
            Check(resized.Ensure(31, 23) && resized.width == 31 && resized.height == 23,
                    "height-only target resize");
            for (unsigned i = 1; i < identities.size(); ++i) {
                auto &target = targets.Get(&identities[i]);
                Check(target.width == int(8 + i) && target.height == int(9 + i), "resize changed sibling size");
                glBindFramebuffer(GL_READ_FRAMEBUFFER, target.nativeFramebuffer);
                std::array<unsigned char, 4> pixel{};
                glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel.data());
                Check(pixel == std::array<unsigned char, 4>{static_cast<unsigned char>(i), 0, 255, 255},
                        "resize overwrote sibling publication");
            }
            const auto supported = foreverviewer::NativeWaterSupportedSamples();
            if (supported.size() > 1) {
                glBindFramebuffer(GL_FRAMEBUFFER, resized.framebuffer);
                Check(foreverviewer::EnsureNativeWaterMultisampleTarget(resized.multisample, 31, 23, supported.back()),
                        "per-target multisample allocation");
                Check(targets.Get(&identities[1]).multisample.framebuffer == 0, "multisample target aliased");
            }
            Check(glGetError() == GL_NO_ERROR, "target lifecycle GL error");
            for (auto &identity : identities) {
                const auto &target = targets.Get(&identity);
                for (auto name : {target.color, target.depth, target.nativeColor,
                        target.multisample.color, target.multisample.depth})
                    if (name) ownedTextures.push_back(name);
                for (auto name : {target.framebuffer, target.nativeFramebuffer, target.multisample.framebuffer})
                    if (name) ownedFramebuffers.push_back(name);
            }
            glBindFramebuffer(GL_FRAMEBUFFER, 0); glBindTexture(GL_TEXTURE_2D, 0);
            glDeleteTextures(1, &texture); glDeleteFramebuffers(1, &read); glDeleteFramebuffers(1, &draw);
        }
        for (auto name : ownedTextures) Check(!glIsTexture(name), "target texture leaked");
        for (auto name : ownedFramebuffers) Check(!glIsFramebuffer(name), "target framebuffer leaked");
        Check(glGetError() == GL_NO_ERROR, "target destruction GL error");
        eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        eglDestroyContext(display, context); eglTerminate(display);
        std::cout << records << " native identity bindings; independent allocation, resize, pixels and release\n";
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n'; return 1;
    }
}
