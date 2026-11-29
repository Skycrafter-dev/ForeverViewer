#include <epoxy/gl.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>

#include "app/viewer/native_deferred_prepass_shader.h"
#include "app/viewer/native_deferred_prepass_constants.h"
#include "fixtures/native_deferred_prepass_fixtures.h"

#include <array>
#include <cmath>
#include <cstring>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
float FromBits(std::uint32_t bits) { float value; std::memcpy(&value, &bits, sizeof(value)); return value; }
std::uint32_t Bits(float value) { std::uint32_t bits; std::memcpy(&bits, &value, sizeof(bits)); return bits; }

float CameraCoordinate(const std::array<float, 4> &position, const float *row) {
    std::array<float, 4> a{}, b{};
    for (unsigned i = 0; i < 4; ++i) {
        a[i] = row[i] == 0.0f ? 0.0f : position[i];
        b[i] = position[i] == 0.0f ? 0.0f : row[i];
    }
    // The recovered graphics ISA contracts Y + offset, then X, then Z.
    const float y = std::fma(a[1], b[1], a[3] * b[3]);
    const float x = std::fma(a[0], b[0], y);
    return std::fma(a[2], b[2], x);
}

void VerifyCameraCancellation(GLuint program, bool normals) {
    struct Case { std::array<float, 3> position; std::array<float, 4> row; float expected; };
    // Analytic cancellation cases, not fitted scene constants: operation
    // order, fused rounding, and the D3D zero-times-infinity rule.
    const Case cases[]{
        {{-0x1p24f, 0x1p24f, 1.0f}, {1, 1, 1, 1}, 1.0f},
        {{0, 0x1.000002p0f, 0}, {0, 0x1.000002p0f, 0, -0x1.000004p0f}, 0x1p-46f},
        {{0, 1, 0}, {std::numeric_limits<float>::infinity(), 1, 0, 2}, 3.0f},
    };
    const unsigned components = normals ? 3u : 1u;
    for (const auto &test : cases) {
        std::array<float, 32> constants{};
        constants[0] = constants[5] = constants[10] = constants[15] = 1.0f;
        for (unsigned i = 0; i < components; ++i)
            std::memcpy(constants.data() + 16u + i * 4u, test.row.data(), sizeof(test.row));
        glUniform4fv(glGetUniformLocation(program, "nativeVertex"), 8, constants.data());
        const std::array<float, 5> vertex{test.position[0], test.position[1], test.position[2], 0, 0};
        glBufferData(GL_ARRAY_BUFFER, sizeof(vertex), vertex.data(), GL_STATIC_DRAW);
        std::array<std::uint32_t, 7> result{};
        glBufferData(GL_TRANSFORM_FEEDBACK_BUFFER, sizeof(result), nullptr, GL_STREAM_READ);
        glEnable(GL_RASTERIZER_DISCARD);
        glBeginTransformFeedback(GL_POINTS);
        glDrawArrays(GL_POINTS, 0, 1);
        glEndTransformFeedback();
        glDisable(GL_RASTERIZER_DISCARD);
        glGetBufferSubData(GL_TRANSFORM_FEEDBACK_BUFFER, 0, sizeof(result), result.data());
        for (unsigned component = 0; component < components; ++component)
            if (result[4u + component] != Bits(test.expected))
                throw std::runtime_error("Native camera cancellation contract changed");
    }
}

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

void VerifyAlphaDepth(GLuint color) {
    using namespace foreverviewer;
    const NativeFrustumMath::Values frustum{0, 0, 0.2f, 0, 0, 50000.0f};
    const auto reference = BuildNativeDeferredPrepassPixelConstants(false, true, false, frustum, 128u);
    const float threshold = reference.registers[1][0];
    // The third sample is the original Snow primitive-840 shader-debug value.
    const std::array<float, 16> texels{0, 0, 0, std::nextafter(threshold, 0.0f),
            0, 0, 0, threshold, 0, 0, 0, 0.5037573575973511f, 0, 0, 0, 1};
    GLuint alphaMap = 0, depth = 0;
    glGenTextures(1, &alphaMap);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, alphaMap);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, 4, 1, 0, GL_RGBA, GL_FLOAT, texels.data());
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glGenRenderbuffers(1, &depth);
    glBindRenderbuffer(GL_RENDERBUFFER, depth);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT32F, 4, 4);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, depth);
    glBindRenderbuffer(GL_RENDERBUFFER, color);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA32F, 4, 4);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        throw std::runtime_error("Incomplete prepass depth framebuffer");
    const std::array<float, 15> triangle{-1, -1, 0.25f, 0, 0,
            3, -1, 0.25f, 2, 0, -1, 3, 0.25f, 0, 2};
    glBufferData(GL_ARRAY_BUFFER, sizeof(triangle), triangle.data(), GL_STATIC_DRAW);
    glViewport(0, 0, 4, 4);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glDepthMask(GL_TRUE);
    glClearDepth(1.0);
    for (bool normals : {false, true}) {
        for (bool alpha : {false, true}) {
            const GLuint vs = Compile(GL_VERTEX_SHADER, NativeDeferredPrepassVertexShader(normals, alpha));
            const GLuint ps = Compile(GL_FRAGMENT_SHADER, NativeDeferredPrepassFragmentShader(normals, alpha));
            const GLuint program = glCreateProgram();
            glAttachShader(program, vs);
            glAttachShader(program, ps);
            glLinkProgram(program);
            GLint linked = 0;
            glGetProgramiv(program, GL_LINK_STATUS, &linked);
            if (!linked) throw std::runtime_error("Prepass depth shader link failed");
            glUseProgram(program);
            std::array<float, 32> vertex{};
            vertex[0] = vertex[5] = vertex[10] = vertex[15] = 1.0f;
            if (normals) vertex[16] = vertex[21] = vertex[26] = 1.0f;
            else vertex[18] = 1.0f;
            const auto pixel = BuildNativeDeferredPrepassPixelConstants(normals, alpha, false, frustum, 128u);
            glUniform1i(glGetUniformLocation(program, "upperLeftOrigin"), GL_TRUE);
            glUniform1i(glGetUniformLocation(program, "alphaMap"), 0);
            glUniform4fv(glGetUniformLocation(program, "nativeVertex"), 8, vertex.data());
            if (pixel.count != 0u)
                glUniform4fv(glGetUniformLocation(program, "nativePixel"), pixel.count, pixel.registers[0].data());
            glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
            glDrawArrays(GL_TRIANGLES, 0, 3);
            std::array<float, 16> result{};
            glReadPixels(0, 0, 4, 4, GL_DEPTH_COMPONENT, GL_FLOAT, result.data());
            for (std::size_t i = 0; i < result.size(); ++i) {
                const float expected = alpha && i % 4u == 0u ? 1.0f : 0.25f;
                if (result[i] != expected)
                    throw std::runtime_error("Native raw-alpha prepass depth boundary changed");
            }
            if (glGetError() != GL_NO_ERROR) throw std::runtime_error("Native prepass depth GL error");
            glDeleteProgram(program);
            glDeleteShader(vs);
            glDeleteShader(ps);
        }
    }
    glDeleteTextures(1, &alphaMap);
    glDeleteRenderbuffers(1, &depth);
}
} // namespace

int main() {
    try {
        const EGLDisplay display = eglGetPlatformDisplay(
                EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
        if (!eglInitialize(display, nullptr, nullptr) || !eglBindAPI(EGL_OPENGL_API))
            throw std::runtime_error("Headless EGL initialization failed");
        const EGLint attributes[] = {EGL_CONTEXT_MAJOR_VERSION, 4, EGL_CONTEXT_MINOR_VERSION, 5,
            EGL_CONTEXT_OPENGL_PROFILE_MASK, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT, EGL_NONE};
        const EGLContext context = eglCreateContext(display, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, attributes);
        if (context == EGL_NO_CONTEXT || !eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context))
            throw std::runtime_error("Headless GL context failed");
        glClipControl(GL_UPPER_LEFT, GL_ZERO_TO_ONE);

        GLuint vao = 0, vertices = 0, feedback = 0, framebuffer = 0, color = 0;
        glGenVertexArrays(1, &vao);
        glBindVertexArray(vao);
        glGenBuffers(1, &vertices);
        glBindBuffer(GL_ARRAY_BUFFER, vertices);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 20, nullptr);
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 20, reinterpret_cast<void *>(12));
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

        for (const auto &fixture : native_deferred_prepass_fixtures::kVertices) for (bool fused : {false, true}) {
            const auto vertex = fused ? foreverviewer::NativeDeferredPrepassVertexShaderForDevice(fixture.normals, fixture.alpha,
                foreverviewer::NativeDeferredPrepassCameraArithmetic::FusedYXZ)
                : foreverviewer::NativeDeferredPrepassVertexShader(fixture.normals, fixture.alpha);
            const auto fragment = foreverviewer::NativeDeferredPrepassFragmentShader(fixture.normals, fixture.alpha);
            if (vertex.find("invariant gl_Position;") == std::string::npos ||
                    (vertex.find("precise ") != std::string::npos) != fused ||
                    (vertex.find("fma(") != std::string::npos) != fused ||
                    (fragment.find("discard;") != std::string::npos) != fixture.alpha ||
                    fragment.find("demote") != std::string::npos ||
                    (fragment.find("dFdx(") != std::string::npos) != fixture.normals ||
                    (fragment.find("texture(alphaMap,") != std::string::npos) != fixture.alpha)
                throw std::runtime_error("Native prepass instruction contract changed");
            const GLuint vs = Compile(GL_VERTEX_SHADER, vertex);
            const GLuint ps = Compile(GL_FRAGMENT_SHADER, fragment);
            const GLuint program = glCreateProgram();
            glAttachShader(program, vs);
            glAttachShader(program, ps);
            const char *varyings[] = {"gl_Position", fixture.normals ? "positionInCamera" : "cameraDepth"};
            glTransformFeedbackVaryings(program, fused ? 2 : 1, varyings, GL_INTERLEAVED_ATTRIBS);
            glLinkProgram(program);
            GLint linked = 0;
            glGetProgramiv(program, GL_LINK_STATUS, &linked);
            if (!linked) throw std::runtime_error("Native prepass shader link failed");
            glUseProgram(program);
            glUniform1i(glGetUniformLocation(program, "upperLeftOrigin"), GL_TRUE);
            std::array<float, 32> constants{};
            std::memcpy(constants.data(), fixture.constants.data(), sizeof(constants));
            glUniform4fv(glGetUniformLocation(program, "nativeVertex"), 8, constants.data());
            glBufferData(GL_ARRAY_BUFFER, sizeof(fixture.vertices), fixture.vertices.data(), GL_STATIC_DRAW);
            const unsigned cameraComponents = fused ? (fixture.normals ? 3u : 1u) : 0u;
            const unsigned stride = 4u + cameraComponents;
            std::vector<std::uint32_t> result(32u * stride);
            glBufferData(GL_TRANSFORM_FEEDBACK_BUFFER, result.size() * sizeof(std::uint32_t), nullptr, GL_STREAM_READ);
            glEnable(GL_RASTERIZER_DISCARD);
            glBeginTransformFeedback(GL_POINTS);
            glDrawArrays(GL_POINTS, 0, 32);
            glEndTransformFeedback();
            glDisable(GL_RASTERIZER_DISCARD);
            glGetBufferSubData(GL_TRANSFORM_FEEDBACK_BUFFER, 0, result.size() * sizeof(std::uint32_t), result.data());
            if (glGetError() != GL_NO_ERROR) throw std::runtime_error("Prepass feedback GL error");
            for (unsigned i = 0; i < 32u; ++i) {
                for (unsigned component = 0; component < 4u; ++component)
                    if (result[i * stride + component] != fixture.expected[i * 4u + component])
                        throw std::runtime_error("Native invariant position words changed");
                const std::array<float, 4> position{FromBits(fixture.vertices[i * 5u]),
                    FromBits(fixture.vertices[i * 5u + 1u]), FromBits(fixture.vertices[i * 5u + 2u]), 1.0f};
                for (unsigned component = 0; component < cameraComponents; ++component)
                    if (result[i * stride + 4u + component] != Bits(CameraCoordinate(position, constants.data() + 16u + component * 4u)))
                        throw std::runtime_error("Native camera FMA schedule changed");
            }
            if (fused) VerifyCameraCancellation(program, fixture.normals);
            glDeleteProgram(program);
            glDeleteShader(vs);
            glDeleteShader(ps);
        }
        VerifyAlphaDepth(color);
        glDeleteRenderbuffers(1, &color);
        glDeleteFramebuffers(1, &framebuffer);
        glDeleteBuffers(1, &feedback);
        glDeleteBuffers(1, &vertices);
        glDeleteVertexArrays(1, &vao);
        eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        eglDestroyContext(display, context);
        eglTerminate(display);
        std::cout << "Eight prepass pairs compile; 1024 position, 280 camera-FMA and 64 alpha-depth words match.\n";
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
