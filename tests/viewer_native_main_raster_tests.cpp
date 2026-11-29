#include "app/viewer/native_main_raster.h"
#include "fixtures/native_main_position_fixtures.h"
#include "fixtures/native_water_position_fixtures.h"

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

void CheckState(float x, float y, int width, int height, GLint depth) {
    std::array<float, 4> viewport{};
    GLint origin = 0, actualDepth = 0;
    glGetFloatv(GL_VIEWPORT, viewport.data());
    glGetIntegerv(GL_CLIP_ORIGIN, &origin);
    glGetIntegerv(GL_CLIP_DEPTH_MODE, &actualDepth);
    if (viewport != std::array<float, 4>{x, y, float(width), float(height)} ||
            origin != GL_LOWER_LEFT || actualDepth != depth)
        throw std::runtime_error("Native main raster state or restoration changed");
}
} // namespace

int main(int argc, char **argv) {
    try {
        std::ifstream file(argc == 2 ? argv[1] : FOREVERVIEWER_RENDERER_SOURCE);
        const std::string source{std::istreambuf_iterator<char>(file), {}};
        const std::string marker = "constexpr const char *VertexShader = R\"glsl(";
        const auto start = source.find(marker);
        if (start == std::string::npos) throw std::runtime_error("Production vertex shader missing");
        const auto end = source.find(")glsl\";", start);
        const auto vertex = source.substr(start + marker.size(), end - start - marker.size());
        if (vertex.find("invariant gl_Position;") == std::string::npos ||
                vertex.find("precise float coordinate") == std::string::npos ||
                source.find("const bool nativeScenePass = mainSceneColorPass || waterCaptureViewProjection != nullptr;") == std::string::npos ||
                source.find("nativeScenePass && visualCoordinates != 0") == std::string::npos ||
                source.find("waterCaptureWidth = target.width;") == std::string::npos ||
                source.find("waterCaptureHeight = target.height;") == std::string::npos ||
                source.find("NativeMainRasterScope nativeRasterScope(nativeRaster,\n"
                            "                waterCaptureViewProjection != nullptr ? waterCaptureWidth : width,\n"
                            "                waterCaptureViewProjection != nullptr ? waterCaptureHeight : height,\n"
                            "                waterCaptureTopOrigin)") == std::string::npos ||
                source.find("authored && mainSceneColorPass && nativeRaster") == std::string::npos ||
                source.find("materialMode == 47 && mainSceneColorPass && nativeRaster") == std::string::npos)
            throw std::runtime_error("Native main raster activation contract changed");
        const EGLDisplay display = eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
        if (!eglInitialize(display, nullptr, nullptr) || !eglBindAPI(EGL_OPENGL_API))
            throw std::runtime_error("EGL initialization failed");
        const EGLint attributes[] = {EGL_CONTEXT_MAJOR_VERSION, 4, EGL_CONTEXT_MINOR_VERSION, 5,
            EGL_CONTEXT_OPENGL_PROFILE_MASK, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT, EGL_NONE};
        const EGLContext context = eglCreateContext(display, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, attributes);
        if (context == EGL_NO_CONTEXT || !eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context))
            throw std::runtime_error("GL initialization failed");
        if (!foreverviewer::NativeMainRasterSupported()) throw std::runtime_error("Native raster extensions unavailable");
        for (const auto dimensions : {std::array<int, 2>{1280, 960}, {1279, 959}, {320, 240},
                {512, 512}, {256, 256}, {1024, 1024}}) {
            glViewport(0, 0, dimensions[0], dimensions[1]);
            {
                const foreverviewer::NativeMainRasterScope state(true, dimensions[0], dimensions[1]);
                CheckState(0.5f, -0.5f, dimensions[0], dimensions[1], GL_ZERO_TO_ONE);
                { const foreverviewer::NativeMainRasterScope disabled(false, 1, 1); }
                CheckState(0.5f, -0.5f, dimensions[0], dimensions[1], GL_ZERO_TO_ONE);
            }
            CheckState(0.0f, 0.0f, dimensions[0], dimensions[1], GL_NEGATIVE_ONE_TO_ONE);
        }
        GLuint vao = 0, vertices = 0, feedback = 0, framebuffer = 0, color = 0;
        glGenVertexArrays(1, &vao); glBindVertexArray(vao);
        glGenBuffers(1, &vertices); glBindBuffer(GL_ARRAY_BUFFER, vertices);
        for (const auto attribute : {0u, 11u}) {
            glEnableVertexAttribArray(attribute);
            glVertexAttribPointer(attribute, 3, GL_FLOAT, GL_FALSE, 12, nullptr);
        }
        glGenBuffers(1, &feedback); glBindBuffer(GL_TRANSFORM_FEEDBACK_BUFFER, feedback);
        glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, feedback);
        glGenFramebuffers(1, &framebuffer); glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
        glGenRenderbuffers(1, &color); glBindRenderbuffer(GL_RENDERBUFFER, color);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, 4, 4);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, color);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
            throw std::runtime_error("Feedback framebuffer incomplete");
        const GLuint vs = Compile(GL_VERTEX_SHADER, vertex);
        const GLuint ps = Compile(GL_FRAGMENT_SHADER, "#version 330 core\nout vec4 color;void main(){color=vec4(1.0);}");
        const GLuint program = glCreateProgram();
        glAttachShader(program, vs); glAttachShader(program, ps);
        const char *varying = "gl_Position";
        glTransformFeedbackVaryings(program, 1, &varying, GL_INTERLEAVED_ATTRIBS);
        glLinkProgram(program);
        GLint linked = 0; glGetProgramiv(program, GL_LINK_STATUS, &linked);
        if (!linked) throw std::runtime_error("Production shader link failed");
        glUseProgram(program);
        glUniform1i(glGetUniformLocation(program, "uNativeRaster"), GL_TRUE);
        // These legacy offsets must not perturb the native branch.
        glUniform2f(glGetUniformLocation(program, "uInverseViewport"), 1.0f / 1280, 1.0f / 960);
        glUniform1f(glGetUniformLocation(program, "uViewportOriginXScale"), 63.0f / 64);
        glUniform1f(glGetUniformLocation(program, "uViewportOriginYScale"), 63.0f / 64);
        for (const auto &fixture : native_main_position_fixtures::kFixtures) {
            std::array<float, 16> matrix{};
            std::memcpy(matrix.data(), fixture.matrix.data(), sizeof(matrix));
            glUniformMatrix4fv(glGetUniformLocation(program, "uVisualProjection"), 1, GL_TRUE, matrix.data());
            glBufferData(GL_ARRAY_BUFFER, sizeof(fixture.vertices), fixture.vertices.data(), GL_STATIC_DRAW);
            for (int coordinates = 1; coordinates <= 3; ++coordinates) {
                glUniform1i(glGetUniformLocation(program, "uVisualProjectionCoordinates"), coordinates);
                glBufferData(GL_TRANSFORM_FEEDBACK_BUFFER, sizeof(fixture.expected), nullptr, GL_STREAM_READ);
                glEnable(GL_RASTERIZER_DISCARD); glBeginTransformFeedback(GL_POINTS);
                glDrawArrays(GL_POINTS, 0, 32);
                glEndTransformFeedback(); glDisable(GL_RASTERIZER_DISCARD);
                std::array<std::uint32_t, 128> result{};
                glGetBufferSubData(GL_TRANSFORM_FEEDBACK_BUFFER, 0, sizeof(result), result.data());
                if (result != fixture.expected) throw std::runtime_error("Native main position words changed");
            }
        }
        {
            using namespace native_water_position_fixtures;
            std::array<float, 16> matrix{};
            std::memcpy(matrix.data(), kMatrix.data(), sizeof matrix);
            glUniformMatrix4fv(glGetUniformLocation(program, "uVisualProjection"), 1, GL_TRUE, matrix.data());
            glBufferData(GL_ARRAY_BUFFER, sizeof kVertices, kVertices.data(), GL_STATIC_DRAW);
            for (int coordinates = 1; coordinates <= 3; ++coordinates) {
                glUniform1i(glGetUniformLocation(program, "uVisualProjectionCoordinates"), coordinates);
                glBufferData(GL_TRANSFORM_FEEDBACK_BUFFER, sizeof kExpected, nullptr, GL_STREAM_READ);
                glEnable(GL_RASTERIZER_DISCARD); glBeginTransformFeedback(GL_POINTS);
                glDrawArrays(GL_POINTS, 0, kVertices.size() / 3);
                glEndTransformFeedback(); glDisable(GL_RASTERIZER_DISCARD);
                std::array<std::uint32_t, kExpected.size()> result{};
                glGetBufferSubData(GL_TRANSFORM_FEEDBACK_BUFFER, 0, sizeof result, result.data());
                if (result != kUncontracted) throw std::runtime_error("Water position arithmetic changed");
                // The captured RADV shader permits contraction; these eight
                // words differ from its explicit, uncontracted graph by 1-2 ULP.
                unsigned differing = 0;
                for (std::size_t i = 0; i < result.size(); ++i) {
                    const auto distance = result[i] >= kExpected[i]
                            ? result[i] - kExpected[i] : kExpected[i] - result[i];
                    if (distance > 2) throw std::runtime_error("Native water position exceeds two ULPs");
                    differing += distance != 0;
                }
                if (differing != 8) throw std::runtime_error("Water contraction control changed");
            }
        }
        if (glGetError() != GL_NO_ERROR) throw std::runtime_error("GL error");
        glDeleteProgram(program); glDeleteShader(vs); glDeleteShader(ps);
        glDeleteRenderbuffers(1, &color); glDeleteFramebuffers(1, &framebuffer);
        glDeleteBuffers(1, &feedback); glDeleteBuffers(1, &vertices); glDeleteVertexArrays(1, &vao);
        eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        eglDestroyContext(display, context); eglTerminate(display);
        std::cout << "Native main/water projection: 1656 exact arithmetic words; "
                     "water native GPU positions within two ULPs; six raster sizes restored.\n";
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
