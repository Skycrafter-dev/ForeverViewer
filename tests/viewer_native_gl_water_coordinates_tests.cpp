#include "app/viewer/native_gl_water_coordinates.h"

#include <EGL/egl.h>
#include <EGL/eglext.h>

#include <array>
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace {
unsigned checks = 0;
void Check(bool value, const char *message) {
    ++checks;
    if (!value) throw std::runtime_error(message);
}
void Verify(int width, int height, bool scissor) {
    std::vector<std::uint8_t> source(static_cast<std::size_t>(width * height * 4)), actual(source.size());
    for (std::size_t byte = 0; byte < source.size(); ++byte)
        source[byte] = static_cast<std::uint8_t>((byte * 73u + byte / 17u + height * 19u) & 255u);
    GLuint textures[2]{}, framebuffers[2]{};
    glGenTextures(2, textures); glGenFramebuffers(2, framebuffers);
    for (unsigned index = 0; index < 2; ++index) {
        glBindTexture(GL_TEXTURE_2D, textures[index]);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE,
                index == 0 ? source.data() : nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glBindFramebuffer(GL_FRAMEBUFFER, framebuffers[index]);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, textures[index], 0);
        Check(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE, "Water framebuffer incomplete");
    }
    glBindFramebuffer(GL_READ_FRAMEBUFFER, framebuffers[1]);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, framebuffers[0]);
    glScissor(1, 1, 1, 1);
    if (scissor) glEnable(GL_SCISSOR_TEST); else glDisable(GL_SCISSOR_TEST);
    glColorMask(GL_FALSE, GL_TRUE, GL_FALSE, GL_TRUE);
    glEnable(GL_BLEND);
    foreverviewer::CopyNativeWaterTextureRows(framebuffers[0], framebuffers[1], width, height);
    GLint read = 0, draw = 0;
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &read);
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &draw);
    Check(static_cast<GLuint>(read) == framebuffers[1] && static_cast<GLuint>(draw) == framebuffers[0],
            "Water publication changed framebuffer bindings");
    Check((glIsEnabled(GL_SCISSOR_TEST) != 0) == scissor, "Water publication changed scissor enable");
    std::array<GLint, 4> rectangle{}; glGetIntegerv(GL_SCISSOR_BOX, rectangle.data());
    Check(rectangle == std::array<GLint, 4>{1, 1, 1, 1}, "Water publication changed scissor rectangle");
    std::array<GLboolean, 4> mask{}; glGetBooleanv(GL_COLOR_WRITEMASK, mask.data());
    Check(mask == std::array<GLboolean, 4>{GL_FALSE, GL_TRUE, GL_FALSE, GL_TRUE} && glIsEnabled(GL_BLEND),
            "Water publication changed fragment state");
    glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, actual.data());
    for (int row = 0; row < height; ++row)
        for (int byte = 0; byte < width * 4; ++byte)
            Check(actual[static_cast<std::size_t>(row * width * 4 + byte)] ==
                    source[static_cast<std::size_t>((height - 1 - row) * width * 4 + byte)],
                    "Native water texel row changed");
    glBindFramebuffer(GL_READ_FRAMEBUFFER, framebuffers[0]);
    glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, actual.data());
    Check(actual == source, "Native publication modified the legacy capture");
    Check(glGetError() == GL_NO_ERROR, "Water publication GL error");
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDeleteTextures(2, textures); glDeleteFramebuffers(2, framebuffers);
    glDisable(GL_SCISSOR_TEST); glDisable(GL_BLEND); glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
}
} // namespace

int main() {
    try {
        EGLDisplay display = eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
        Check(eglInitialize(display, nullptr, nullptr) && eglBindAPI(EGL_OPENGL_API), "EGL initialization failed");
        const EGLint attributes[]{EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 3,
            EGL_CONTEXT_OPENGL_PROFILE_MASK, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT, EGL_NONE};
        EGLContext context = eglCreateContext(display, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, attributes);
        Check(context != EGL_NO_CONTEXT && eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context),
                "EGL context failed");
        for (bool scissor : {false, true})
            for (const auto &size : {std::array<int, 2>{1, 1}, {7, 13}, {32, 32}, {127, 65}, {256, 128}})
                Verify(size[0], size[1], scissor);
        eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        eglDestroyContext(display, context); eglTerminate(display);
        std::cout << "Native water texture rows: " << checks << " checks, 0 mismatches\n";
        return 0;
    } catch (const std::exception &error) { std::cerr << error.what() << '\n'; return 1; }
}
