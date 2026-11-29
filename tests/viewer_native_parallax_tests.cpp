#include <epoxy/gl.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>

#include "fixtures/native_parallax_fixtures.h"
#include "fixtures/native_parallax_eye_fixtures.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>

namespace {

template<std::size_t N>
std::array<float, N> Floats(const std::array<std::uint32_t, N> &words) {
    std::array<float, N> values{};
    std::memcpy(values.data(), words.data(), sizeof(values));
    return values;
}

std::uint32_t Ulps(float actual, float expected) {
    if (actual == expected) return 0u;
    if (!std::isfinite(actual) || !std::isfinite(expected) ||
        std::signbit(actual) != std::signbit(expected)) return UINT32_MAX;
    std::uint32_t a = 0u, b = 0u;
    std::memcpy(&a, &actual, sizeof(a));
    std::memcpy(&b, &expected, sizeof(b));
    return a > b ? a - b : b - a;
}

void Test(const std::string &source) {
    const std::string marker = "constexpr const char *VertexShader = R\"glsl(";
    const auto declaration = source.find(marker);
    const auto begin = declaration + marker.size();
    const auto end = source.find(")glsl\";", begin);
    if (declaration == std::string::npos || end == std::string::npos)
        throw std::runtime_error("Production vertex shader not found");
    const auto vertexSource = source.substr(begin, end - begin);
    const GLuint shader = glCreateShader(GL_VERTEX_SHADER);
    const char *text = vertexSource.c_str();
    glShaderSource(shader, 1, &text, nullptr);
    glCompileShader(shader);
    GLint okay = GL_FALSE;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &okay);
    if (!okay) {
        char log[4096]{};
        glGetShaderInfoLog(shader, sizeof(log), nullptr, log);
        throw std::runtime_error(log);
    }
    const GLuint program = glCreateProgram();
    glAttachShader(program, shader);
    const char *varyings[] = {"vWorldAmbientPrelight", "vWorldDirectionalPrelight",
                             "vWorldTangent", "vWorldBinormal", "vWaterEyeVector"};
    glTransformFeedbackVaryings(program, 5, varyings, GL_INTERLEAVED_ATTRIBS);
    glLinkProgram(program);
    glGetProgramiv(program, GL_LINK_STATUS, &okay);
    if (!okay) throw std::runtime_error("Parallax feedback program did not link");
    glUseProgram(program);

    GLuint vao = 0, buffers[2]{}, framebuffer = 0, color = 0;
    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glGenRenderbuffers(1, &color);
    glBindRenderbuffer(GL_RENDERBUFFER, color);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, 1, 1);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, color);
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    glGenBuffers(2, buffers);
    glBindBuffer(GL_ARRAY_BUFFER, buffers[0]);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 32, nullptr);
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, 32, reinterpret_cast<void *>(12));
    glEnableVertexAttribArray(10);
    glVertexAttribPointer(10, GL_BGRA, GL_UNSIGNED_BYTE, GL_TRUE, 32, reinterpret_cast<void *>(28));
    glBindBuffer(GL_TRANSFORM_FEEDBACK_BUFFER, buffers[1]);
    glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, buffers[1]);
    glEnable(GL_RASTERIZER_DISCARD);
    glUniform1i(glGetUniformLocation(program, "uHasGeneratedPrelight"), GL_TRUE);
    for (const auto &fixture : NativeParallaxFixtures) {
        const auto model = Floats(fixture.model);
        const auto lighting = Floats(fixture.lighting);
        const auto expected = Floats(fixture.expected);
        glUniformMatrix4fv(glGetUniformLocation(program, "uModel"), 1, GL_FALSE, model.data());
        glUniform1i(glGetUniformLocation(program, "uMaterialMode"), fixture.mode);
        glUniform1i(glGetUniformLocation(program, "uWorldSpacePrelight"), fixture.packed);
        glUniform3fv(glGetUniformLocation(program, "uSunDirection"), 1, lighting.data());
        glUniform3fv(glGetUniformLocation(program, "uSunColor"), 1, lighting.data() + 3);
        glUniform2fv(glGetUniformLocation(program, "uVertexPrelightScaleTrans"), 1, lighting.data() + 6);
        glBufferData(GL_ARRAY_BUFFER, sizeof(fixture.vertex), fixture.vertex.data(), GL_STATIC_DRAW);
        std::array<float, 15> actual{};
        glBufferData(GL_TRANSFORM_FEEDBACK_BUFFER, sizeof(actual), nullptr, GL_STREAM_READ);
        glBeginTransformFeedback(GL_POINTS);
        glDrawArrays(GL_POINTS, 0, 1);
        glEndTransformFeedback();
        glGetBufferSubData(GL_TRANSFORM_FEEDBACK_BUFFER, 0, sizeof(actual), actual.data());
        for (std::size_t component = 0; component < expected.size(); ++component) {
            if (Ulps(actual[component], expected[component]) > 4u)
                throw std::runtime_error("Native parallax vertex output differs by more than four ULPs");
        }
    }
    // Native DXVK's D3D9 multiply guards zero operands even after rsq(0).
    const std::array<float, 16> identity{{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}};
    const std::array<float, 8> zeroBasis{{1, 0, 0, 1, 1, 1, 1, 0}};
    glUniformMatrix4fv(glGetUniformLocation(program, "uModel"), 1, GL_FALSE, identity.data());
    glBufferData(GL_ARRAY_BUFFER, sizeof(zeroBasis), zeroBasis.data(), GL_STATIC_DRAW);
    glBeginTransformFeedback(GL_POINTS);
    glDrawArrays(GL_POINTS, 0, 1);
    glEndTransformFeedback();
    std::array<float, 15> zeroOutput{};
    glGetBufferSubData(GL_TRANSFORM_FEEDBACK_BUFFER, 0, sizeof(zeroOutput), zeroOutput.data());
    for (std::size_t component = 6; component < 12; ++component)
        if (zeroOutput[component] != 0.0f)
            throw std::runtime_error("Native degenerate tangent basis must remain zero");
    glDisableVertexAttribArray(1);
    glDisableVertexAttribArray(2);
    glDisableVertexAttribArray(10);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 24, nullptr);
    glEnableVertexAttribArray(11);
    glVertexAttribPointer(11, 3, GL_FLOAT, GL_FALSE, 24, reinterpret_cast<void *>(12));
    for (const auto &fixture : NativeParallaxEyeFixtures) {
        const auto model = Floats(fixture.model);
        const auto camera = Floats(fixture.camera);
        const auto expected = Floats(fixture.expected);
        glUniformMatrix4fv(glGetUniformLocation(program, "uModel"), 1, GL_FALSE, model.data());
        glUniform3fv(glGetUniformLocation(program, "uCameraPosition"), 1, camera.data());
        glUniform1i(glGetUniformLocation(program, "uMaterialMode"), fixture.mode);
        glUniform1i(glGetUniformLocation(program, "uHasPackedWorldPosition"), fixture.packed);
        glBufferData(GL_ARRAY_BUFFER, sizeof(fixture.vertex), fixture.vertex.data(), GL_STATIC_DRAW);
        glBeginTransformFeedback(GL_POINTS);
        glDrawArrays(GL_POINTS, 0, 1);
        glEndTransformFeedback();
        std::array<float, 15> actual{};
        glGetBufferSubData(GL_TRANSFORM_FEEDBACK_BUFFER, 0, sizeof(actual), actual.data());
        for (std::size_t component = 0; component < expected.size(); ++component)
            if (Ulps(actual[12 + component], expected[component]) > 4u)
                throw std::runtime_error("Native parallax eye vector differs by more than four ULPs");
    }
    if (glGetError() != GL_NO_ERROR) throw std::runtime_error("Parallax GL error");
    glDeleteBuffers(2, buffers);
    glDeleteVertexArrays(1, &vao);
    glDeleteRenderbuffers(1, &color);
    glDeleteFramebuffers(1, &framebuffer);
    glDeleteProgram(program);
    glDeleteShader(shader);
}

} // namespace

int main(int argc, char **argv) {
    EGLDisplay display = EGL_NO_DISPLAY;
    EGLContext context = EGL_NO_CONTEXT;
    int result = 0;
    try {
        if (argc != 2) throw std::runtime_error("Renderer source path required");
        std::ifstream input(argv[1]);
        const std::string source((std::istreambuf_iterator<char>(input)), {});
        display = eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
        if (!eglInitialize(display, nullptr, nullptr) || !eglBindAPI(EGL_OPENGL_API))
            throw std::runtime_error("Parallax EGL initialization failed");
        const EGLint attributes[] = {EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 3,
            EGL_CONTEXT_OPENGL_PROFILE_MASK, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT, EGL_NONE};
        context = eglCreateContext(display, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, attributes);
        if (context == EGL_NO_CONTEXT || !eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context))
            throw std::runtime_error("Parallax EGL context failed");
        Test(source);
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        result = 1;
    }
    if (context != EGL_NO_CONTEXT) {
        eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        eglDestroyContext(display, context);
    }
    if (display != EGL_NO_DISPLAY) eglTerminate(display);
    return result;
}
