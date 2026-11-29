#include <epoxy/gl.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>

#include "fixtures/native_packed_unit_vector_fixtures.h"
#include "app/viewer/native_unit_vectors.h"

#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using Fixture = std::array<std::uint32_t, 4>;
using Output = std::array<std::uint32_t, 10>;

void Require(bool value, const char *message) {
    if (!value) throw std::runtime_error(message);
}

void Test(const std::string &source, const std::vector<Fixture> &fixtures) {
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
    GLint okay = GL_FALSE;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &okay);
    if (!okay) {
        char log[4096]{};
        glGetShaderInfoLog(shader, sizeof log, nullptr, log);
        throw std::runtime_error(log);
    }
    const GLuint program = glCreateProgram();
    glAttachShader(program, shader);
    const char *varyings[]{"vWorldNormal", "vWorldTangent", "vWorldBinormal", "vTangentSign"};
    glTransformFeedbackVaryings(program, 4, varyings, GL_INTERLEAVED_ATTRIBS);
    glLinkProgram(program);
    glGetProgramiv(program, GL_LINK_STATUS, &okay);
    Require(okay, "Unit vector transform feedback link failed");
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
    std::vector<std::array<Fixture, 2>> input(fixtures.size());
    for (std::size_t i = 0; i < fixtures.size(); ++i) {
        input[i] = {fixtures[i], fixtures[(i + 1) % fixtures.size()]};
        std::array<float, 3> vector;
        std::memcpy(vector.data(), fixtures[i].data(), sizeof vector);
        const auto packed = foreverviewer::NativePackUnitVector(vector);
        Require(packed && *packed == fixtures[i][3], "CPU packing differs from original SNormalDec3N");
    }
    glBindBuffer(GL_ARRAY_BUFFER, buffers[0]);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(input.size() * sizeof(input[0])), input.data(), GL_STATIC_DRAW);
    glBindBuffer(GL_TRANSFORM_FEEDBACK_BUFFER, buffers[1]);
    glBufferData(GL_TRANSFORM_FEEDBACK_BUFFER,
            static_cast<GLsizeiptr>(fixtures.size() * sizeof(Output)), nullptr, GL_STREAM_READ);
    glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, buffers[1]);
    glEnable(GL_RASTERIZER_DISCARD);
    const float identity[]{1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    glUniformMatrix4fv(glGetUniformLocation(program, "uModel"), 1, GL_FALSE, identity);
    glUniform1f(glGetUniformLocation(program, "uSubVisualWeight"), 0.375f);
    glVertexAttrib1f(14, -1.0f);
    std::vector<Output> expected(fixtures.size()), actual(fixtures.size());
    std::size_t differences = 0, priorDifferences = 0, comparisons = 0;
    for (const int mode : {0, 37}) {
        glUniform1i(glGetUniformLocation(program, "uMaterialMode"), mode);
        for (const int path : {0, 1, 2}) {
            for (const unsigned attribute : {1u, 4u, 6u, 9u}) {
                const auto offset = (attribute == 9 ? sizeof(Fixture) : 0u) + (path != 2 ? 12u : 0u);
                glEnableVertexAttribArray(attribute);
                glVertexAttribPointer(attribute, path != 2 ? 4 : 3,
                        path != 2 ? GL_INT_2_10_10_10_REV : GL_FLOAT,
                        path != 2 ? GL_TRUE : GL_FALSE, sizeof(input[0]),
                        reinterpret_cast<const void *>(offset));
            }
            glUniform1i(glGetUniformLocation(program, "uNativeUnitVectorCompression"), path == 1);
            glBeginTransformFeedback(GL_POINTS);
            glDrawArrays(GL_POINTS, 0, static_cast<GLsizei>(fixtures.size()));
            glEndTransformFeedback();
            auto &result = path == 0 ? expected : actual;
            glGetBufferSubData(GL_TRANSFORM_FEEDBACK_BUFFER, 0,
                    static_cast<GLsizeiptr>(result.size() * sizeof(Output)), result.data());
            if (path == 0) continue;
            if (path == 1)
                for (const auto &value : actual)
                    Require(value[9] == 0xbf800000u, "Packed attributes lost the original tangent handedness");
            for (std::size_t i = 0; i < fixtures.size(); ++i)
                for (unsigned component = 0; component < 9; ++component) {
                    const bool different = actual[i][component] != expected[i][component];
                    if (path == 1 && different && differences < 8)
                        std::cerr << "mode " << mode << " input " << i << " component " << component
                                  << " actual " << std::hex << actual[i][component]
                                  << " native " << expected[i][component] << std::dec << '\n';
                    (path == 1 ? differences : priorDifferences) += different;
                }
            if (path == 1) comparisons += fixtures.size() * 9;
        }
    }
    Require(glGetError() == GL_NO_ERROR, "Unit vector transform feedback GL error");
    std::cout << fixtures.size() << " original packed vectors; " << comparisons
              << " component comparisons; " << differences << " differences; prior float inputs "
              << priorDifferences << '\n';
    glDeleteBuffers(2, buffers);
    glDeleteVertexArrays(1, &vao);
    glDeleteRenderbuffers(1, &color);
    glDeleteFramebuffers(1, &framebuffer);
    glDeleteProgram(program);
    glDeleteShader(shader);
    Require(differences == 0, "Production unit vectors differ from original DEC3N inputs");
    Require(priorDifferences != 0, "Unit vector corpus failed to reject uncompressed inputs");
}

} // namespace

int main(int argc, char **argv) {
    EGLDisplay display = EGL_NO_DISPLAY;
    EGLContext context = EGL_NO_CONTEXT;
    int result = 0;
    try {
        Require(argc == 2 || argc == 3, "Expected renderer source and optional original vector corpus");
        std::ifstream file(argv[1]);
        Require(file.good(), "Renderer source missing");
        const std::string source((std::istreambuf_iterator<char>(file)), {});
        std::vector<Fixture> fixtures(NativePackedUnitVectorFixtures.begin(), NativePackedUnitVectorFixtures.end());
        if (argc == 3) {
            std::ifstream input(argv[2], std::ios::binary);
            Require(input.good(), "Original vector corpus missing");
            fixtures.clear();
            Fixture fixture;
            while (input.read(reinterpret_cast<char *>(&fixture), sizeof fixture)) fixtures.push_back(fixture);
            Require(input.eof() && input.gcount() == 0 && !fixtures.empty(), "Truncated original vector corpus");
        }
        display = eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
        Require(eglInitialize(display, nullptr, nullptr) && eglBindAPI(EGL_OPENGL_API), "Unit vector EGL initialization failed");
        const EGLint attributes[]{EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 3,
                EGL_CONTEXT_OPENGL_PROFILE_MASK, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT, EGL_NONE};
        context = eglCreateContext(display, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, attributes);
        Require(context != EGL_NO_CONTEXT && eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context),
                "Unit vector EGL context failed");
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
