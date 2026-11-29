#include "app/viewer/native_gl_scene_target.h"

#include <EGL/egl.h>
#include <EGL/eglext.h>

#include <array>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
void Check(bool condition, const char *message) {
    if (!condition) throw std::runtime_error(message);
}

void CheckProductionBindings() {
    std::ifstream file(FOREVERVIEWER_RENDERER_SOURCE);
    const std::string source{std::istreambuf_iterator<char>(file), {}};
    for (const auto *texture : {"sceneDepthTexture_", "backgroundDepthTexture_"}) {
        Check(source.find(std::string("glBindTexture(GL_TEXTURE_2D, ") + texture +
                ");\n    AllocateNativeSceneDepthTexture(width, height);") != std::string::npos,
                "Production scene depth allocation bypasses the native format");
        Check(source.find(std::string("glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT,\n") +
                "                           GL_TEXTURE_2D, " + texture + ", 0);") != std::string::npos,
                "Production scene stencil attachment missing");
    }
    Check(source.find("glBindFramebuffer(GL_FRAMEBUFFER, sceneFramebuffer_);\n"
                      "    glViewport(0, 0, width, height);\n"
                      "    ClearNativeSceneTarget(width, height);") != std::string::npos,
            "Production scene clear bypasses native state");
}
} // namespace

int main() {
    try {
        CheckProductionBindings();
        const EGLDisplay display = eglGetPlatformDisplay(
                EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
        Check(eglInitialize(display, nullptr, nullptr) && eglBindAPI(EGL_OPENGL_API),
                "EGL initialization failed");
        const EGLint attributes[] = {EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 3,
            EGL_CONTEXT_OPENGL_PROFILE_MASK, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT, EGL_NONE};
        const EGLContext context = eglCreateContext(display, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, attributes);
        Check(context != EGL_NO_CONTEXT && eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context),
                "GL initialization failed");
        GLuint framebuffer = 0, color = 0;
        std::array<GLuint, 2> depth{};
        glGenFramebuffers(1, &framebuffer);
        glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
        glGenTextures(1, &color);
        glGenTextures(depth.size(), depth.data());
        glPixelStorei(GL_PACK_ALIGNMENT, 1);
        unsigned cases = 0, pixels = 0;
        for (const auto size : {std::array<int, 2>{7, 5}, {1, 1}, {16, 9}}) {
            const auto count = static_cast<std::size_t>(size[0] * size[1]);
            glBindTexture(GL_TEXTURE_2D, color);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, size[0], size[1], 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, color, 0);
            for (const auto texture : depth) {
                glBindTexture(GL_TEXTURE_2D, texture);
                foreverviewer::AllocateNativeSceneDepthTexture(size[0], size[1]);
                GLint format = 0, depthBits = 0, stencilBits = 0;
                glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_INTERNAL_FORMAT, &format);
                glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_DEPTH_SIZE, &depthBits);
                glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_STENCIL_SIZE, &stencilBits);
                Check(format == GL_DEPTH24_STENCIL8 && depthBits == 24 && stencilBits == 8,
                        "Native D24S8 storage changed");
            }
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D, depth[0], 0);
            Check(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE,
                    "Scene target incomplete after resize");
            glViewport(0, 0, size[0], size[1]);
            for (unsigned test = 0; test < 128; ++test) {
                const unsigned state = test & 63u;
                const bool clearColor = (test & 64u) != 0u;
                glDisable(GL_SCISSOR_TEST);
                glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
                glDepthMask(GL_TRUE);
                glStencilMask(~0u);
                constexpr std::array<GLfloat, 4> poison{0.39f, 0.62f, 0.82f, 1.0f};
                glClearBufferfv(GL_COLOR, 0, poison.data());
                glClearBufferfi(GL_DEPTH_STENCIL, 0, 0.25f, 173);
                std::uint32_t poisonedDepthStencil = 0u;
                glReadPixels(0, 0, 1, 1, GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8, &poisonedDepthStencil);
                const std::array<GLboolean, 4> mask{bool(state & 1), bool(state & 2),
                        bool(state & 4), bool(state & 8)};
                const GLboolean depthMask = (state & 16u) != 0;
                const GLuint front = (state * 13u) & 255u, back = (state * 29u) & 255u;
                glColorMask(mask[0], mask[1], mask[2], mask[3]);
                glDepthMask(depthMask);
                glStencilMaskSeparate(GL_FRONT, front);
                glStencilMaskSeparate(GL_BACK, back);
                glScissor(0, 0, 0, 0);
                if (state & 32u) glEnable(GL_SCISSOR_TEST);
                if (clearColor) foreverviewer::ClearNativeSceneTarget(size[0], size[1]);
                else foreverviewer::ClearNativeSceneDepthStencil(size[0], size[1]);
                std::array<GLboolean, 4> actualMask{};
                GLboolean actualDepth = GL_FALSE;
                GLint actualFront = 0, actualBack = 0;
                glGetBooleanv(GL_COLOR_WRITEMASK, actualMask.data());
                glGetBooleanv(GL_DEPTH_WRITEMASK, &actualDepth);
                glGetIntegerv(GL_STENCIL_WRITEMASK, &actualFront);
                glGetIntegerv(GL_STENCIL_BACK_WRITEMASK, &actualBack);
                Check(actualMask == mask && actualDepth == depthMask &&
                        static_cast<GLuint>(actualFront) == front && static_cast<GLuint>(actualBack) == back &&
                        bool(glIsEnabled(GL_SCISSOR_TEST)) == bool(state & 32u),
                        "Native clear changed draw state");
                std::vector<std::uint32_t> rgba(count), depthStencil(count);
                glReadPixels(0, 0, size[0], size[1], GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
                glReadPixels(0, 0, size[0], size[1], GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8, depthStencil.data());
                for (std::size_t i = 0; i < count; ++i) {
                    const bool clipped = (state & 32u) != 0u;
                    Check(rgba[i] == (clearColor && !clipped ? 0u : 0xffd19e63u) &&
                            depthStencil[i] == (clipped ? poisonedDepthStencil : 0xffffff00u),
                            "Native scene clear left incorrect color/depth/stencil values");
                }
                pixels += static_cast<unsigned>(count);
                ++cases;
            }
            glDisable(GL_SCISSOR_TEST);
            foreverviewer::ClearNativeSceneDepthStencil(size[0], size[1]);
            // The renderer copies scene depth into the fog/background target.
            glCopyImageSubData(depth[0], GL_TEXTURE_2D, 0, 0, 0, 0,
                    depth[1], GL_TEXTURE_2D, 0, 0, 0, 0, size[0], size[1], 1);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D, depth[1], 0);
            Check(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE,
                    "Background target incomplete after resize");
            std::vector<float> sampledDepth(count);
            glReadPixels(0, 0, size[0], size[1], GL_DEPTH_COMPONENT, GL_FLOAT, sampledDepth.data());
            for (const float value : sampledDepth) Check(value == 1.0f, "Background depth copy changed");
            Check(glGetError() == GL_NO_ERROR, "Native scene target GL error");
        }
        glDeleteTextures(depth.size(), depth.data());
        glDeleteTextures(1, &color);
        glDeleteFramebuffers(1, &framebuffer);
        eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        eglDestroyContext(display, context);
        eglTerminate(display);
        std::cout << "Native scene target: " << cases << " masked clears, " << pixels
                  << " exact color/depth/stencil pixels, three resize/copy cases.\n";
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
