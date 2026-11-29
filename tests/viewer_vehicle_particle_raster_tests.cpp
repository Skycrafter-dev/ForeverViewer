#include "app/viewer/native_main_raster.h"
#include "fixtures/native_main_position_fixtures.h"

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <array>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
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
}

int main() {
    try {
        std::ifstream file(FOREVERVIEWER_RENDERER_SOURCE);
        const std::string source{std::istreambuf_iterator<char>(file), {}};
        const std::string marker = "constexpr const char *VehicleParticleVertexShader = R\"glsl(";
        const auto start = source.find(marker);
        if (start == std::string::npos ||
            source.find("NativeMainRasterScope raster(nativeParticleRaster,") == std::string::npos)
            throw std::runtime_error("Particle fallback raster contract missing");
        const auto end = source.find(")glsl\";", start);
        const auto vertex = source.substr(start + marker.size(), end - start - marker.size());
        const auto display = eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
        if (!eglInitialize(display, nullptr, nullptr) || !eglBindAPI(EGL_OPENGL_API))
            throw std::runtime_error("EGL initialization failed");
        const EGLint attributes[]{EGL_CONTEXT_MAJOR_VERSION, 4, EGL_CONTEXT_MINOR_VERSION, 5,
                EGL_CONTEXT_OPENGL_PROFILE_MASK, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT, EGL_NONE};
        const auto context = eglCreateContext(display, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, attributes);
        if (context == EGL_NO_CONTEXT || !eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context))
            throw std::runtime_error("GL initialization failed");
        const auto vs = Compile(GL_VERTEX_SHADER, vertex);
        const auto fs = Compile(GL_FRAGMENT_SHADER, "#version 330 core\nout vec4 color;void main(){color=vec4(1);}");
        const auto program = glCreateProgram();
        glAttachShader(program, vs); glAttachShader(program, fs);
        const char *varying = "gl_Position";
        glTransformFeedbackVaryings(program, 1, &varying, GL_INTERLEAVED_ATTRIBS);
        glLinkProgram(program);
        GLint linked = 0; glGetProgramiv(program, GL_LINK_STATUS, &linked);
        if (!linked) throw std::runtime_error("Particle shader link failed");
        glUseProgram(program);
        glUniform1i(glGetUniformLocation(program, "uNativeRaster"), GL_TRUE);
        glUniform2f(glGetUniformLocation(program, "uInverseViewport"), 1, 1);
        GLuint vao = 0, vertices = 0, feedback = 0;
        glGenVertexArrays(1, &vao); glBindVertexArray(vao);
        glGenBuffers(1, &vertices); glBindBuffer(GL_ARRAY_BUFFER, vertices);
        glEnableVertexAttribArray(0); glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 12, nullptr);
        glGenBuffers(1, &feedback); glBindBuffer(GL_TRANSFORM_FEEDBACK_BUFFER, feedback);
        glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, feedback);
        GLuint framebuffer = 0, color = 0;
        glGenFramebuffers(1, &framebuffer); glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
        glGenRenderbuffers(1, &color); glBindRenderbuffer(GL_RENDERBUFFER, color);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, 4, 4);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, color);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
            throw std::runtime_error("Feedback framebuffer incomplete");
        for (const auto &fixture : native_main_position_fixtures::kFixtures) {
            std::array<float, 16> matrix{};
            std::memcpy(matrix.data(), fixture.matrix.data(), sizeof matrix);
            glUniformMatrix4fv(glGetUniformLocation(program, "uViewProjection"), 1, GL_TRUE, matrix.data());
            glBufferData(GL_ARRAY_BUFFER, sizeof fixture.vertices, fixture.vertices.data(), GL_STATIC_DRAW);
            glBufferData(GL_TRANSFORM_FEEDBACK_BUFFER, sizeof fixture.expected, nullptr, GL_STREAM_READ);
            glEnable(GL_RASTERIZER_DISCARD); glBeginTransformFeedback(GL_POINTS);
            glDrawArrays(GL_POINTS, 0, 32);
            glEndTransformFeedback(); glDisable(GL_RASTERIZER_DISCARD);
            std::array<std::uint32_t, 128> result{};
            glGetBufferSubData(GL_TRANSFORM_FEEDBACK_BUFFER, 0, sizeof result, result.data());
            if (result != fixture.expected) {
                for (std::size_t i = 0; i < result.size(); ++i)
                    if (result[i] != fixture.expected[i]) {
                        std::cerr << "word " << i << " actual=" << std::hex << result[i]
                                  << " expected=" << fixture.expected[i] << std::dec << '\n';
                        break;
                    }
                throw std::runtime_error("Native particle DP4 words differ");
            }
        }
        if (glGetError() != GL_NO_ERROR) throw std::runtime_error("GL error");
        glDeleteBuffers(1, &feedback); glDeleteBuffers(1, &vertices); glDeleteVertexArrays(1, &vao);
        glDeleteRenderbuffers(1, &color); glDeleteFramebuffers(1, &framebuffer);
        glDeleteProgram(program); glDeleteShader(vs); glDeleteShader(fs);
        eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        eglDestroyContext(display, context); eglTerminate(display);
        std::cout << "Particle native DP4 fixtures pass\n";
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
