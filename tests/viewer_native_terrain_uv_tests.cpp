#include <epoxy/gl.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>

#include "app/viewer/stadium_grass_mapping.h"
#include "fixtures/native_terrain_gpu_fixtures.h"
#include "fixtures/native_projected_uv_fixtures.h"

#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

void Require(bool value, const char *message) {
    if (!value) throw std::runtime_error(message);
}

void Test(const std::string &source, const std::vector<NativeProjectedUvFixture> &fixtures) {
    const std::string marker = "constexpr const char *VertexShader = R\"glsl(";
    const auto declaration = source.find(marker);
    Require(declaration != std::string::npos, "Production vertex shader not found");
    const auto start = declaration + marker.size();
    const auto end = source.find(")glsl\";", start);
    Require(end != std::string::npos, "Production vertex shader not terminated");
    const auto code = source.substr(start, end - start);
    GLuint shader = glCreateShader(GL_VERTEX_SHADER);
    const char *text = code.c_str();
    glShaderSource(shader, 1, &text, nullptr);
    glCompileShader(shader);
    GLint okay = GL_FALSE;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &okay);
    if (!okay) {
        char log[4096]{};
        glGetShaderInfoLog(shader, sizeof log, nullptr, log);
        throw std::runtime_error(log);
    }
    GLuint program = glCreateProgram();
    glAttachShader(program, shader);
    const char *varyings[]{"vGrassBlend1Uv", "vGrassBlend2Uv", "vGrassBlendMaskUv", "vGrassStripeUv"};
    glTransformFeedbackVaryings(program, 4, varyings, GL_INTERLEAVED_ATTRIBS);
    glLinkProgram(program);
    glGetProgramiv(program, GL_LINK_STATUS, &okay);
    Require(okay, "Terrain transform feedback link failed");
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
    glBindBuffer(GL_ARRAY_BUFFER, buffers[0]);
    for (unsigned attribute : {0u, 11u}) {
        glEnableVertexAttribArray(attribute);
        glVertexAttribPointer(attribute, 3, GL_FLOAT, GL_FALSE, 32,
                attribute == 0 ? nullptr : reinterpret_cast<const void *>(16));
    }
    glBindBuffer(GL_TRANSFORM_FEEDBACK_BUFFER, buffers[1]);
    glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, buffers[1]);
    glEnable(GL_RASTERIZER_DISCARD);
    const float identity[]{1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    glUniformMatrix4fv(glGetUniformLocation(program, "uModel"), 1, GL_FALSE, identity);
    glUniform4fv(glGetUniformLocation(program, "uGrassUvRows[0]"), 8,
            foreverviewer::NativeStadiumGrassUvRows.data());
    std::size_t differences = 0, priorDifferences = 0, comparisons = 0;
    for (std::size_t begin = 0; begin < fixtures.size();) {
        const auto &fixture = fixtures[begin];
        Require(fixture.layers == 1 || fixture.layers == 3 || fixture.layers == 4,
                "Invalid native projected layer count");
        std::size_t endGroup = begin + 1;
        while (endGroup < fixtures.size() && fixtures[endGroup].mode == fixture.mode &&
                fixtures[endGroup].layers == fixture.layers && std::memcmp(
                    fixtures[endGroup].words.data() + 4, fixture.words.data() + 4, 128) == 0)
            ++endGroup;
        const auto count = endGroup - begin;
        std::array<float, 32> rows;
        std::memcpy(rows.data(), fixture.words.data() + 4, sizeof rows);
        const int rowCount = glGetUniformLocation(program, "uTerrainUvRows[6]") == -1 ? 6 : 8;
        glUniform4fv(glGetUniformLocation(program, "uTerrainUvRows[0]"), rowCount, rows.data());
        glUniform1i(glGetUniformLocation(program, "uMaterialMode"), static_cast<int>(fixture.mode));
        glBindBuffer(GL_TRANSFORM_FEEDBACK_BUFFER, buffers[1]);
        glBufferData(GL_TRANSFORM_FEEDBACK_BUFFER, static_cast<GLsizeiptr>(count * 32), nullptr, GL_STREAM_READ);
        std::vector<std::array<float, 8>> positions(count);
        std::vector<std::array<std::uint32_t, 8>> actual(count);
        for (int coordinates : {1, 2, 3}) {
            for (std::size_t i = 0; i < count; ++i) {
                positions[i] = {-77,12,99,1, -77,12,99,1};
                std::memcpy(positions[i].data() + (coordinates >= 2 ? 4 : 0),
                        fixtures[begin + i].words.data(), 16);
            }
            glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(count * 32), positions.data(), GL_STATIC_DRAW);
            glUniform1i(glGetUniformLocation(program, "uVisualProjectionCoordinates"), coordinates);
            for (int native : {1, 0}) {
                glUniform1i(glGetUniformLocation(program, "uNativeTerrainUv"),
                        native ? static_cast<int>(fixture.layers) : 0);
                glBeginTransformFeedback(GL_POINTS);
                glDrawArrays(GL_POINTS, 0, static_cast<GLsizei>(count));
                glEndTransformFeedback();
                glGetBufferSubData(GL_TRANSFORM_FEEDBACK_BUFFER, 0,
                        static_cast<GLsizeiptr>(count * 32), actual.data());
                for (std::size_t i = 0; i < count; ++i)
                    for (unsigned component = 0; component < 2 * fixture.layers; ++component) {
                        const auto expected = fixtures[begin + i].words[36 + component];
                        if (native && actual[i][component] != expected && differences < 12)
                            std::cerr << "fixture " << begin + i << " mode " << fixture.mode
                                      << " path " << coordinates << " component " << component
                                      << " actual " << std::hex << actual[i][component]
                                      << " expected " << expected << std::dec << '\n';
                        (native ? differences : priorDifferences) += actual[i][component] != expected;
                    }
                if (native) comparisons += count * 2 * fixture.layers;
            }
        }
        begin = endGroup;
    }
    Require(glGetError() == GL_NO_ERROR, "Terrain transform feedback GL error");
    std::cout << fixtures.size() << " native vertices, " << differences
              << " differing components in " << comparisons
              << " comparisons (three coordinate paths), fallback mapping " << priorDifferences << '\n';
    glDeleteBuffers(2, buffers);
    glDeleteVertexArrays(1, &vao);
    glDeleteRenderbuffers(1, &color);
    glDeleteFramebuffers(1, &framebuffer);
    glDeleteProgram(program);
    glDeleteShader(shader);
    Require(differences == 0, "Production terrain coordinates differ from original RACE vertices");
    Require(priorDifferences != 0, "Native corpus failed to reject the prior Stadium mapping");
    const auto fragment = source.substr(source.find("    if (uMaterialMode == 18 || uMaterialMode == 19) {"));
    Require(fragment.find("texture(uBlend2Texture, vGrassBlend2Uv)") < 512 &&
            fragment.find("uBlendMaskTexture, vGrassBlendMaskUv") < 512,
            "Terrain pixel samplers must consume their separate native coordinates");
}

} // namespace

int main(int argc, char **argv) {
    EGLDisplay display = EGL_NO_DISPLAY;
    EGLContext context = EGL_NO_CONTEXT;
    int result = 0;
    try {
        Require(argc == 2 || argc == 3, "Expected renderer source and optional native vertex corpus");
        std::ifstream sourceFile(argv[1]);
        Require(sourceFile.good(), "Renderer source missing");
        const std::string source((std::istreambuf_iterator<char>(sourceFile)), {});
        std::vector<NativeProjectedUvFixture> fixtures;
        for (const auto &original : NativeTerrainGpuFixtures) for (unsigned mode : {18u,19u}) {
            NativeProjectedUvFixture fixture{mode, 3, {}};
            std::memcpy(fixture.words.data(), original.words.data(), 28 * 4);
            std::memcpy(fixture.words.data() + 36, original.words.data() + 28, 6 * 4);
            fixtures.push_back(fixture);
        }
        fixtures.insert(fixtures.end(), NativeProjectedUvFixtures.begin(), NativeProjectedUvFixtures.end());
        if (argc == 3) {
            std::ifstream input(argv[2], std::ios::binary);
            Require(input.good(), "Native vertex corpus missing");
            fixtures.clear();
            NativeProjectedUvFixture fixture;
            while (input.read(reinterpret_cast<char *>(&fixture), sizeof fixture)) fixtures.push_back(fixture);
            Require(input.eof() && input.gcount() == 0 && !fixtures.empty(), "Truncated native vertex corpus");
        }
        display = eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
        Require(eglInitialize(display, nullptr, nullptr) && eglBindAPI(EGL_OPENGL_API), "Terrain EGL initialization failed");
        const EGLint attributes[]{EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 3,
                EGL_CONTEXT_OPENGL_PROFILE_MASK, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT, EGL_NONE};
        context = eglCreateContext(display, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, attributes);
        Require(context != EGL_NO_CONTEXT && eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context),
                "Terrain EGL context failed");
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
