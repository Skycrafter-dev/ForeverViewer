#include "app/viewer/native_gl_vertex_color.h"
#include "engine/rendering/native_classic_vertex_color.h"
#include "fixtures/native_classic_color_fixtures.h"

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using Fixture = std::array<std::uint32_t, 6u>;
using Color = std::array<std::uint32_t, 4u>;
void Require(bool okay, const char *message) {
    if (!okay) throw std::runtime_error(message);
}

void Test(const std::string &source, const std::vector<Fixture> &fixtures) {
    Require(source.find("bool packedColor = false;") != std::string::npos &&
            source.find("mesh.packedColor = nativeClassicColor;") != std::string::npos &&
            source.find("draw.packedColor = mesh.packedColor;") != std::string::npos,
            "Authored COLOR0 must retain its upload format, not dynamic update eligibility");
    const std::string marker = "constexpr const char *VertexShader = R\"glsl(";
    const auto declaration = source.find(marker);
    Require(declaration != std::string::npos, "Production vertex shader missing");
    const auto start = declaration + marker.size();
    const auto end = source.find(")glsl\";", start);
    Require(end != std::string::npos, "Production vertex shader unterminated");
    const auto code = source.substr(start, end - start);
    const char *text = code.c_str();
    const GLuint shader = glCreateShader(GL_VERTEX_SHADER);
    glShaderSource(shader, 1, &text, nullptr);
    glCompileShader(shader);
    GLint okay{};
    glGetShaderiv(shader, GL_COMPILE_STATUS, &okay);
    if (!okay) {
        char log[4096]{};
        glGetShaderInfoLog(shader, sizeof log, nullptr, log);
        throw std::runtime_error(log);
    }
    const GLuint program = glCreateProgram();
    glAttachShader(program, shader);
    const char *varying = "vColor";
    glTransformFeedbackVaryings(program, 1, &varying, GL_INTERLEAVED_ATTRIBS);
    glLinkProgram(program);
    glGetProgramiv(program, GL_LINK_STATUS, &okay);
    Require(okay, "Classic color transform feedback link failed");
    glUseProgram(program);
    GLuint vao{}, buffers[2]{}, framebuffer{}, color{};
    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glGenRenderbuffers(1, &color);
    glBindRenderbuffer(GL_RENDERBUFFER, color);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, 1, 1);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, color);
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    glGenBuffers(2, buffers);
    glBindBuffer(GL_TRANSFORM_FEEDBACK_BUFFER, buffers[1]);
    glBufferData(GL_TRANSFORM_FEEDBACK_BUFFER, static_cast<GLsizeiptr>(fixtures.size() * sizeof(Color)),
                 nullptr, GL_STREAM_READ);
    glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, buffers[1]);
    glEnable(GL_RASTERIZER_DISCARD);
    glEnableVertexAttribArray(2);
    std::size_t words = 0u, priorDifferences = 0u;
    for (const bool dynamic : {false, true}) {
        std::vector<std::array<std::uint32_t, 6u>> input(fixtures.size());
        for (std::size_t i = 0u; i < fixtures.size(); ++i) {
            std::array<float, 4u> rgba;
            std::memcpy(rgba.data(), fixtures[i].data(), sizeof rgba);
            input[i] = fixtures[i];
            input[i][4] = fixtures[i][dynamic ? 5u : 4u];
            input[i][5] = NativeClassicVertexColor::Pack(rgba, dynamic);
            Require(input[i][4] == input[i][5], "Classic packing differs from original native upload");
        }
        glBindBuffer(GL_ARRAY_BUFFER, buffers[0]);
        glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(input.size() * sizeof(input[0])),
                     input.data(), GL_STATIC_DRAW);
        std::vector<Color> expected(fixtures.size()), actual(fixtures.size());
        for (unsigned path = 0u; path < 3u; ++path) {
            if (path == 0u) glVertexAttribPointer(2, GL_BGRA, GL_UNSIGNED_BYTE, GL_TRUE,
                    sizeof(input[0]), reinterpret_cast<void *>(4u * sizeof(std::uint32_t)));
            else if (path == 1u) foreverviewer::BindNativeClassicVertexColor(2, sizeof(input[0]),
                    reinterpret_cast<void *>(5u * sizeof(std::uint32_t)));
            else glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, sizeof(input[0]), nullptr);
            glBeginTransformFeedback(GL_POINTS);
            glDrawArrays(GL_POINTS, 0, static_cast<GLsizei>(input.size()));
            glEndTransformFeedback();
            auto &result = path == 0u ? expected : actual;
            glGetBufferSubData(GL_TRANSFORM_FEEDBACK_BUFFER, 0,
                    static_cast<GLsizeiptr>(result.size() * sizeof(Color)), result.data());
            if (path == 0u) continue;
            for (std::size_t i = 0u; i < fixtures.size(); ++i) {
                for (unsigned c = 0u; c < 4u; ++c) {
                    if (path == 1u) {
                        Require(actual[i][c] == expected[i][c], "GPU color attribute differs from native bytes");
                        ++words;
                    } else priorDifferences += actual[i][c] != expected[i][c];
                }
            }
        }
    }
    Require(glGetError() == GL_NO_ERROR, "Classic vertex color GL error");
    Require(priorDifferences > 0u, "Color corpus did not reject original unquantized float input");
    std::cout << fixtures.size() * 2u << " native packed words; " << words
              << " exact GPU words; prior float differences " << priorDifferences << '\n';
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
        Require(argc == 2 || argc == 3, "Expected renderer source and optional native color corpus");
        std::ifstream file(argv[1]);
        Require(file.good(), "Renderer source missing");
        const std::string source((std::istreambuf_iterator<char>(file)), {});
        std::vector<Fixture> fixtures(NativeClassicColorFixtures.begin(), NativeClassicColorFixtures.end());
        if (argc == 3) {
            std::ifstream input(argv[2], std::ios::binary);
            Require(input.good(), "Original color corpus missing");
            fixtures.clear();
            Fixture fixture;
            while (input.read(reinterpret_cast<char *>(&fixture), sizeof fixture)) fixtures.push_back(fixture);
            Require(input.eof() && input.gcount() == 0 && !fixtures.empty(), "Truncated native color corpus");
        }
        display = eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
        Require(eglInitialize(display, nullptr, nullptr) && eglBindAPI(EGL_OPENGL_API), "Color EGL initialization failed");
        const EGLint attributes[]{EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 3,
                EGL_CONTEXT_OPENGL_PROFILE_MASK, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT, EGL_NONE};
        context = eglCreateContext(display, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, attributes);
        Require(context != EGL_NO_CONTEXT && eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context),
                "Color EGL context failed");
        Test(source, fixtures);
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
