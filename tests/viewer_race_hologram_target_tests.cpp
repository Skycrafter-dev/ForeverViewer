#include "app/viewer/race_hologram_overlay.h"

#include <EGL/egl.h>
#include <EGL/eglext.h>

#include <iostream>
#include <stdexcept>

namespace {
void Check(bool value, const char *message) {
    if (!value) throw std::runtime_error(message);
}
}

int main() {
    try {
        EGLDisplay display = eglGetPlatformDisplay(
                EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
        Check(eglInitialize(display, nullptr, nullptr) &&
                      eglBindAPI(EGL_OPENGL_API), "EGL initialization failed");
        const EGLint attributes[]{EGL_CONTEXT_MAJOR_VERSION, 3,
                EGL_CONTEXT_MINOR_VERSION, 3, EGL_CONTEXT_OPENGL_PROFILE_MASK,
                EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT, EGL_NONE};
        EGLContext context = eglCreateContext(
                display, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, attributes);
        Check(context != EGL_NO_CONTEXT && eglMakeCurrent(
                      display, EGL_NO_SURFACE, EGL_NO_SURFACE, context),
              "EGL context failed");
        foreverviewer::RaceHologramOverlay overlay;
        std::string error;
        Check(overlay.Build(&error), error.c_str());
        GLuint target = 0;
        glGenFramebuffers(1, &target);
        for (int width : {1280, 1280, 1920}) {
            glBindFramebuffer(GL_FRAMEBUFFER, target);
            glViewport(3, 4, width, 960);
            overlay.DrawCarMask(glm::mat4(1.0f), {}, width, 960);
            GLint bound = 0, viewport[4]{};
            glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &bound);
            glGetIntegerv(GL_VIEWPORT, viewport);
            Check(static_cast<GLuint>(bound) == target,
                  "first paint or resize redirected the countdown HUD to the car mask");
            Check(viewport[0] == 3 && viewport[1] == 4 &&
                          viewport[2] == width && viewport[3] == 960,
                  "car mask changed the presentation viewport");
        }
        Check(glGetError() == GL_NO_ERROR, "car mask GL error");
        overlay.Release();
        glDeleteFramebuffers(1, &target);
        eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        eglDestroyContext(display, context);
        eglTerminate(display);
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
