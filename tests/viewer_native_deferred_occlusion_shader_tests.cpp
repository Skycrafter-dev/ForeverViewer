#include <epoxy/gl.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>

#include "app/viewer/native_deferred_occlusion_shader.h"
#include "fixtures/native_deferred_occlusion_fixtures.h"

#include <array>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
GLuint Compile(GLenum stage, const std::string &source) {
    const GLuint shader = glCreateShader(stage);
    const char *text = source.c_str();
    glShaderSource(shader, 1, &text, nullptr);
    glCompileShader(shader);
    GLint compiled = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &compiled);
    if (!compiled) {
        std::array<char, 4096> log{};
        glGetShaderInfoLog(shader, log.size(), nullptr, log.data());
        throw std::runtime_error(log.data());
    }
    return shader;
}

std::size_t Count(const std::string &source, const std::string &needle) {
    std::size_t result = 0;
    for (std::size_t position = 0; (position = source.find(needle, position)) != std::string::npos;
            position += needle.size()) ++result;
    return result;
}
} // namespace

int main() {
    try {
        const auto vertex = foreverviewer::NativeDeferredOcclusionVertexShader();
        const auto fragment = foreverviewer::NativeDeferredOcclusionFragmentShader();
        if (vertex.find("invariant gl_Position;") == std::string::npos ||
                Count(fragment, "texture(depthMap,") != 17u ||
                Count(fragment, "texture(normalMap,") != 1u ||
                Count(fragment, "texture(randomMap,") != 1u ||
                fragment.find("precise ") != std::string::npos ||
                fragment.find("fma(") != std::string::npos ||
                vertex.find("precise ") != std::string::npos ||
                vertex.find("dot(") != std::string::npos)
            throw std::runtime_error("Native AO sampling or arithmetic contract changed");

        const EGLDisplay display = eglGetPlatformDisplay(
                EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
        if (!eglInitialize(display, nullptr, nullptr) || !eglBindAPI(EGL_OPENGL_API))
            throw std::runtime_error("Headless EGL initialization failed");
        const EGLint attributes[] = {EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 3,
            EGL_CONTEXT_OPENGL_PROFILE_MASK, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT, EGL_NONE};
        const EGLContext context = eglCreateContext(display, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, attributes);
        if (context == EGL_NO_CONTEXT || !eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context))
            throw std::runtime_error("Headless GL context failed");
        const GLuint vs = Compile(GL_VERTEX_SHADER, vertex);
        const GLuint ps = Compile(GL_FRAGMENT_SHADER, fragment);
        const GLuint program = glCreateProgram();
        glAttachShader(program, vs);
        glAttachShader(program, ps);
        const char *varyings[] = {"gl_Position", "depthCoord", "randomCoord", "depthScale", "depthTranslation"};
        glTransformFeedbackVaryings(program, 5, varyings, GL_INTERLEAVED_ATTRIBS);
        glLinkProgram(program);
        GLint linked = 0;
        glGetProgramiv(program, GL_LINK_STATUS, &linked);
        if (!linked) throw std::runtime_error("Native AO shader link failed");
        glUseProgram(program);

        GLuint vao = 0, vertices = 0, feedback = 0, framebuffer = 0, color = 0;
        glGenVertexArrays(1, &vao);
        glBindVertexArray(vao);
        glGenBuffers(1, &vertices);
        glBindBuffer(GL_ARRAY_BUFFER, vertices);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 24, nullptr);
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 24, reinterpret_cast<void *>(16));
        glGenBuffers(1, &feedback);
        glBindBuffer(GL_TRANSFORM_FEEDBACK_BUFFER, feedback);
        glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, feedback);
        glGenFramebuffers(1, &framebuffer);
        glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
        glGenRenderbuffers(1, &color);
        glBindRenderbuffer(GL_RENDERBUFFER, color);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, 4, 4);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, color);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
            throw std::runtime_error("Incomplete feedback framebuffer");

        for (const auto &fixture : native_deferred_occlusion_fixtures::kVertices) {
            std::array<float, 64> constants{};
            std::memcpy(constants.data(), fixture.constants.data(), sizeof(constants));
            glUniform4fv(glGetUniformLocation(program, "nativeVertex"), 16, constants.data());
            glBufferData(GL_ARRAY_BUFFER, sizeof(fixture.vertices), fixture.vertices.data(), GL_STATIC_DRAW);
            glBufferData(GL_TRANSFORM_FEEDBACK_BUFFER, sizeof(fixture.expected), nullptr, GL_STREAM_READ);
            glEnable(GL_RASTERIZER_DISCARD);
            glBeginTransformFeedback(GL_POINTS);
            glDrawArrays(GL_POINTS, 0, 4);
            glEndTransformFeedback();
            glDisable(GL_RASTERIZER_DISCARD);
            std::array<std::uint32_t, 56> result{};
            glGetBufferSubData(GL_TRANSFORM_FEEDBACK_BUFFER, 0, sizeof(result), result.data());
            if (glGetError() != GL_NO_ERROR || result != fixture.expected)
                throw std::runtime_error("Native AO vertex words changed");
        }
        glDeleteRenderbuffers(1, &color);
        glDeleteFramebuffers(1, &framebuffer);
        glDeleteBuffers(1, &feedback);
        glDeleteBuffers(1, &vertices);
        glDeleteVertexArrays(1, &vao);
        glDeleteProgram(program);
        glDeleteShader(vs);
        glDeleteShader(ps);
        eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        eglDestroyContext(display, context);
        eglTerminate(display);
        std::cout << "Native AO shaders compile; all 224 native vertex words match.\n";
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
