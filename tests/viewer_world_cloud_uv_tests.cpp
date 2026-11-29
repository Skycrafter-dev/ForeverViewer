#include "app/viewer/native_shader_uv.h"
#include "fixtures/native_cloud_rows_fixtures.h"

#include <epoxy/gl.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <array>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>

namespace {
void Require(bool value, const char *message) {
    if (!value) throw std::runtime_error(message);
}

std::string Read(const char *path) {
    std::ifstream input(path);
    Require(bool(input), "Missing shader control input");
    return {std::istreambuf_iterator<char>(input), {}};
}

GLuint Program(const std::string &source, const char *output) {
    const auto shader = glCreateShader(GL_VERTEX_SHADER);
    const char *text = source.c_str();
    glShaderSource(shader, 1, &text, nullptr);
    glCompileShader(shader);
    GLint okay = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &okay);
    if (!okay) {
        char log[4096]{};
        glGetShaderInfoLog(shader, sizeof(log), nullptr, log);
        throw std::runtime_error(log);
    }
    const auto program = glCreateProgram();
    glAttachShader(program, shader);
    glTransformFeedbackVaryings(program, 1, &output, GL_INTERLEAVED_ATTRIBS);
    glLinkProgram(program);
    glGetProgramiv(program, GL_LINK_STATUS, &okay);
    Require(okay, "Cloud UV transform-feedback link failed");
    glDeleteShader(shader);
    return program;
}

void Test(const std::string &renderer, const std::string &reference, const char *referenceOutput) {
    // Numeric controls below exercise the shader. These guards keep the
    // independently qualified material/cache and VPacker inputs connected.
    for (const char *binding : {
            "if (!mesh.sprite && !instance.dynamicVehicle && !instance.dynamicCloud &&",
            "NativeShaderUvGenerateMode(*bitmap.generatedUv) == 12u;",
            "(materialMode == 63 || materialMode == 64 || (programmable && !sourceMesh.sprite &&",
            "const auto cloudWorld = visualCoordinates == 2 || packedLowQualitySprite ? NativeVisualWorldPose(glm::mat4(1.0f))",
            ": visualCoordinates == 3 ? *worldPackedPositionFrames_[instanceIndex]",
            "const auto rows = NativeProjectedCloudUvRows(cloudWorld, *cloudUv);",
            "glUniform4fv(cloudUvRowsLocation_, 2, rows[0].data());"}) {
        Require(renderer.find(binding) != std::string::npos, "World cloud producer binding missing");
    }
    const std::string marker = "constexpr const char *VertexShader = R\"glsl(";
    const auto first = renderer.find(marker);
    Require(first != std::string::npos, "Production vertex shader missing");
    const auto start = first + marker.size(), end = renderer.find(")glsl\";", start);
    Require(end != std::string::npos, "Production vertex shader unterminated");
    const auto product = Program(renderer.substr(start, end - start), "vCloudUv");
    const auto native = Program(reference, referenceOutput);
    GLuint vao, feedback, constants, framebuffer, color;
    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glGenRenderbuffers(1, &color);
    glBindRenderbuffer(GL_RENDERBUFFER, color);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, 1, 1);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, color);
    Require(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE, "Incomplete control target");
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    glGenBuffers(1, &feedback);
    glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, feedback);
    glBufferData(GL_TRANSFORM_FEEDBACK_BUFFER, 2 * sizeof(float), nullptr, GL_STREAM_READ);
    glGenBuffers(1, &constants);
    glBindBufferBase(GL_UNIFORM_BUFFER, 0, constants);
    glUniformBlockBinding(native, glGetUniformBlockIndex(native, "fv_vs_constants0"), 0);
    glEnable(GL_RASTERIZER_DISCARD);
    const std::array<float, 16> identity{1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1};
    glUseProgram(product);
    glUniformMatrix4fv(glGetUniformLocation(product, "uModel"), 1, GL_FALSE, identity.data());
    glUniform1i(glGetUniformLocation(product, "uUseNativeCloudUv"), 1);
    glUniform1f(glGetUniformLocation(product, "uCloudPhase"), 0.125f);
    auto capture = [&](GLuint program) {
        glUseProgram(program);
        glBeginTransformFeedback(GL_POINTS);
        glDrawArrays(GL_POINTS, 0, 1);
        glEndTransformFeedback();
        std::array<float, 2> result;
        glGetBufferSubData(GL_TRANSFORM_FEEDBACK_BUFFER, 0, sizeof(result), result.data());
        return result;
    };
    std::size_t checked = 0, legacyDifferent = 0;
    for (const auto &fixture : NativeCloudRowsFixtures) {
        std::array<float, 12> world;
        std::array<float, 6> transform;
        std::memcpy(world.data(), fixture.input.data(), sizeof(world));
        std::memcpy(transform.data(), fixture.input.data() + 12, sizeof(transform));
        const auto rows = foreverviewer::NativeProjectedCloudUvRows(world, transform);
        Require(std::memcmp(rows.data(), fixture.expected.data(), sizeof(rows)) == 0,
                "Projected cloud rows differ from original constant loader");
        std::array<std::array<float, 4>, 6> bank{{{1,0,0,0},{0,1,0,0},{0,0,1,0},{0,0,0,1},rows[0],rows[1]}};
        glBindBuffer(GL_UNIFORM_BUFFER, constants);
        glBufferData(GL_UNIFORM_BUFFER, sizeof(bank), bank.data(), GL_STREAM_DRAW);
        glUseProgram(product);
        glUniform4fv(glGetUniformLocation(product, "uCloudUvRows"), 2, rows[0].data());
        for (int coordinates = 0; coordinates < 4; ++coordinates) {
            glUseProgram(product);
            glUniform1i(glGetUniformLocation(product, "uVisualProjectionCoordinates"), coordinates);
            for (unsigned vertex = 0; vertex < 32; ++vertex) {
                const std::array<float, 4> local{float(vertex) * 13.25f - 64, float(vertex % 7) * 8.5f,
                        float(vertex % 11) * -31.25f + 20, 1};
                const std::array<float, 4> packed{local[0] - 211.5f, local[1] + 73.25f, local[2] + 977, 1};
                const auto &submitted = coordinates >= 2 ? packed : local;
                glVertexAttrib4fv(0, submitted.data());
                auto expected = capture(native);
                // Legacy cloud storage has inverted rows; this test does not
                // qualify that texture path as an exact native DDS importer.
                expected[1] = 1.0f - expected[1];
                glVertexAttrib4fv(0, local.data());
                glVertexAttrib4fv(11, packed.data());
                const auto actual = capture(product);
                Require(std::memcmp(actual.data(), expected.data(), sizeof(actual)) == 0,
                        "World cloud UV differs from the original submitted-position program");
                checked += 2;
                glUniform1i(glGetUniformLocation(product, "uUseNativeCloudUv"), 0);
                const auto legacy = capture(product);
                for (unsigned component = 0; component < 2; ++component)
                    legacyDifferent += std::memcmp(&legacy[component], &expected[component], sizeof(float)) != 0;
                glUniform1i(glGetUniformLocation(product, "uUseNativeCloudUv"), 1);
            }
        }
    }
    Require(legacyDifferent != 0, "Shared default cloud transform did not discriminate");
    Require(glGetError() == GL_NO_ERROR, "Cloud UV GL error");
    std::cout << "cloud-uv words=" << checked << " legacy-different=" << legacyDifferent << " different=0\n";
    glDeleteBuffers(1, &constants);
    glDeleteBuffers(1, &feedback);
    glDeleteVertexArrays(1, &vao);
    glDeleteProgram(product);
    glDeleteProgram(native);
    glDeleteRenderbuffers(1, &color);
    glDeleteFramebuffers(1, &framebuffer);
}
} // namespace

int main(int argc, char **argv) {
    EGLDisplay display = EGL_NO_DISPLAY;
    EGLContext context = EGL_NO_CONTEXT;
    int result = 0;
    try {
        Require(argc == 2 || argc == 3, "Expected renderer and optional original vertex shader");
        display = eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
        Require(eglInitialize(display, nullptr, nullptr) && eglBindAPI(EGL_OPENGL_API), "EGL initialization failed");
        const EGLint attributes[]{EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 3,
                EGL_CONTEXT_OPENGL_PROFILE_MASK, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT, EGL_NONE};
        context = eglCreateContext(display, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, attributes);
        Require(context != EGL_NO_CONTEXT && eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context),
                "EGL context failed");
        const char *control = R"glsl(#version 330
layout(std140) uniform fv_vs_constants0 { vec4 rows[6]; };
layout(location=0) in vec4 position;
out vec2 uv;
void main() { gl_Position=position; uv=vec2(dot(position,rows[4]),dot(position,rows[5])); }
)glsl";
        Test(Read(argv[1]), argc == 3 ? Read(argv[2]) : control, argc == 3 ? "fv_varying_1" : "uv");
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
