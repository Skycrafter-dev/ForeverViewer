#include <epoxy/gl.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>

#include "app/viewer/native_deferred_blur_shader.h"
#include "fixtures/native_deferred_blur_fixtures.h"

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

GLuint Link(GLuint vertex, GLuint fragment, bool feedback) {
    const GLuint program = glCreateProgram();
    glAttachShader(program, vertex);
    glAttachShader(program, fragment);
    if (feedback) {
        const char *varyings[] = {"gl_Position", "depthCoord"};
        glTransformFeedbackVaryings(program, 2, varyings, GL_INTERLEAVED_ATTRIBS);
    }
    glLinkProgram(program);
    GLint linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (!linked) throw std::runtime_error("Native blur shader link failed");
    return program;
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
        for (const int count : {0, 3, 14, 16, 20, 22}) {
            bool rejected = false;
            try { (void)foreverviewer::NativeDeferredBlurFragmentShader(count); }
            catch (const std::invalid_argument &) { rejected = true; }
            if (!rejected) throw std::runtime_error("Unaudited blur variant accepted");
        }
        const EGLDisplay display = eglGetPlatformDisplay(
                EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
        if (!eglInitialize(display, nullptr, nullptr) || !eglBindAPI(EGL_OPENGL_API))
            throw std::runtime_error("Headless EGL initialization failed");
        const EGLint attributes[] = {EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 3,
            EGL_CONTEXT_OPENGL_PROFILE_MASK, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT, EGL_NONE};
        const EGLContext context = eglCreateContext(display, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, attributes);
        if (context == EGL_NO_CONTEXT || !eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context))
            throw std::runtime_error("Headless GL context failed");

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
        glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA32F, 4, 4);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, color);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
            throw std::runtime_error("Incomplete blur test framebuffer");
        const auto vertex = foreverviewer::NativeDeferredBlurVertexShader();
        if (vertex.find("invariant gl_Position;") == std::string::npos)
            throw std::runtime_error("Native blur position invariance lost");
        const GLuint vs = Compile(GL_VERTEX_SHADER, vertex);
        for (const int count : {15, 21}) {
            const auto fragment = foreverviewer::NativeDeferredBlurFragmentShader(count);
            if (Count(fragment, "texture(colorMap,") != static_cast<std::size_t>(count) ||
                    Count(fragment, "texture(depthMap,") != static_cast<std::size_t>(count - 2) ||
                    Count(fragment, "nativeDepthPrediction(") != static_cast<std::size_t>(count - 2) ||
                    Count(fragment, "precise ") != 2u || Count(fragment, "fma(") != 1u)
                throw std::runtime_error("Native blur arithmetic or sampling contract changed");
            const GLuint ps = Compile(GL_FRAGMENT_SHADER, fragment);
            const GLuint program = Link(vs, ps, true);
            glUseProgram(program);
            for (std::size_t i = 0; i < native_deferred_blur_fixtures::kVertices.size(); ++i) {
                if ((count == 21) != (i < 2)) continue;
                const auto &fixture = native_deferred_blur_fixtures::kVertices[i];
                std::array<float, 32> constants{};
                std::memcpy(constants.data(), fixture.constants.data(), sizeof(constants));
                glUniform4fv(glGetUniformLocation(program, "nativeVertex"), 8, constants.data());
                glBufferData(GL_ARRAY_BUFFER, sizeof(fixture.vertices), fixture.vertices.data(), GL_STATIC_DRAW);
                glBufferData(GL_TRANSFORM_FEEDBACK_BUFFER, sizeof(fixture.expected), nullptr, GL_STREAM_READ);
                glEnable(GL_RASTERIZER_DISCARD);
                glBeginTransformFeedback(GL_POINTS);
                glDrawArrays(GL_POINTS, 0, 4);
                glEndTransformFeedback();
                glDisable(GL_RASTERIZER_DISCARD);
                std::array<std::uint32_t, 24> result{};
                glGetBufferSubData(GL_TRANSFORM_FEEDBACK_BUFFER, 0, sizeof(result), result.data());
                if (glGetError() != GL_NO_ERROR || result != fixture.expected)
                    throw std::runtime_error("Native blur vertex words changed");
            }
            glDeleteProgram(program);
            glDeleteShader(ps);
        }

        const GLuint prediction_vs = Compile(GL_VERTEX_SHADER, R"glsl(#version 330 core
void main() {
    gl_Position = vec4(gl_VertexID == 1 ? 3.0 : -1.0, gl_VertexID == 2 ? 3.0 : -1.0, 0.0, 1.0);
}
)glsl");
        const auto prediction = std::string("#version 330 core\n#extension GL_ARB_gpu_shader5 : require\n") +
            foreverviewer::NativeDeferredBlurDepthPredictionShader() + R"glsl(
uniform float inputs[5];
out vec4 fragColor;
void main() {
    fragColor = vec4(nativeDepthPrediction(inputs[0], inputs[1], inputs[2], inputs[3], inputs[4]));
}
)glsl";
        const GLuint prediction_ps = Compile(GL_FRAGMENT_SHADER, prediction);
        const GLuint program = Link(prediction_vs, prediction_ps, false);
        glUseProgram(program);
        glViewport(0, 0, 4, 4);
        glDisable(GL_DITHER);
        for (const auto &fixture : native_deferred_blur_fixtures::kPredictions) {
            std::array<float, 5> inputs{};
            std::memcpy(inputs.data(), fixture.inputs.data(), sizeof(inputs));
            glUniform1fv(glGetUniformLocation(program, "inputs"), inputs.size(), inputs.data());
            glDrawArrays(GL_TRIANGLES, 0, 3);
            std::array<std::uint32_t, 4> result{};
            glReadPixels(1, 1, 1, 1, GL_RGBA, GL_FLOAT, result.data());
            if (glGetError() != GL_NO_ERROR || result != std::array<std::uint32_t, 4>{
                    fixture.expected, fixture.expected, fixture.expected, fixture.expected})
                throw std::runtime_error("Native depth-prediction rounding changed");
        }
        glDeleteProgram(program);
        glDeleteShader(prediction_ps);
        glDeleteShader(prediction_vs);
        glDeleteShader(vs);
        glDeleteRenderbuffers(1, &color);
        glDeleteFramebuffers(1, &framebuffer);
        glDeleteBuffers(1, &feedback);
        glDeleteBuffers(1, &vertices);
        glDeleteVertexArrays(1, &vao);
        eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        eglDestroyContext(display, context);
        eglTerminate(display);
        std::cout << "Native blur: 192 vertex words and 32 prediction cases match.\n";
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
