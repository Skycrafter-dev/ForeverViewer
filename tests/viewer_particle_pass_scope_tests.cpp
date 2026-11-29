#include "app/viewer/particle_pass_scope.h"
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <stdexcept>

int main() {
    const auto display = eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
    if (!eglInitialize(display, nullptr, nullptr) || !eglBindAPI(EGL_OPENGL_API)) return 1;
    const EGLint attributes[]{EGL_CONTEXT_MAJOR_VERSION,3,EGL_CONTEXT_MINOR_VERSION,3,
        EGL_CONTEXT_OPENGL_PROFILE_MASK,EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT,EGL_NONE};
    const auto context = eglCreateContext(display,EGL_NO_CONFIG_KHR,EGL_NO_CONTEXT,attributes);
    if (!eglMakeCurrent(display,EGL_NO_SURFACE,EGL_NO_SURFACE,context)) return 2;
    glEnable(GL_BLEND);
    epoxy_glBlendFuncSeparate(GL_SRC_ALPHA,GL_ONE_MINUS_SRC_ALPHA,GL_ONE,GL_ZERO);
    epoxy_glBlendEquationSeparate(GL_FUNC_SUBTRACT,GL_MAX);
    glDepthMask(GL_TRUE);
    glDisable(GL_CULL_FACE);
    foreverviewer::GlRelay::Get().RunFrame([] {
        const foreverviewer::ParticlePassScope scope;
        glDisable(GL_BLEND);
        glBlendFunc(GL_ONE,GL_ONE);
        glBlendEquation(GL_MIN);
        glDepthMask(GL_FALSE);
        glEnable(GL_CULL_FACE);
    });
    const auto value = [](GLenum name) { GLint result; glGetIntegerv(name,&result); return result; };
    const bool restored = glIsEnabled(GL_BLEND) && !glIsEnabled(GL_CULL_FACE) &&
        value(GL_BLEND_SRC_RGB) == GL_SRC_ALPHA && value(GL_BLEND_DST_RGB) == GL_ONE_MINUS_SRC_ALPHA &&
        value(GL_BLEND_SRC_ALPHA) == GL_ONE && value(GL_BLEND_DST_ALPHA) == GL_ZERO &&
        value(GL_BLEND_EQUATION_RGB) == GL_FUNC_SUBTRACT && value(GL_BLEND_EQUATION_ALPHA) == GL_MAX &&
        value(GL_DEPTH_WRITEMASK) == GL_TRUE && glGetError() == GL_NO_ERROR;
    eglMakeCurrent(display,EGL_NO_SURFACE,EGL_NO_SURFACE,EGL_NO_CONTEXT);
    eglDestroyContext(display,context);
    eglTerminate(display);
    return restored ? 0 : 3;
}
