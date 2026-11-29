#include <epoxy/gl.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>

#include "fixtures/native_bay_specular_lut_fixtures.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>

namespace {

std::string Between(const std::string &source, const char *begin, const char *end) {
    const auto first = source.find(begin);
    const auto last = source.find(end, first);
    if (first == std::string::npos || last == std::string::npos)
        throw std::runtime_error("Missing Bay specular source section");
    return source.substr(first, last - first);
}

GLuint Compile(GLenum type, const std::string &source) {
    const auto shader = glCreateShader(type);
    const char *text = source.c_str();
    glShaderSource(shader, 1, &text, nullptr);
    glCompileShader(shader);
    GLint success = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &success);
    if (!success) {
        char log[4096]{};
        glGetShaderInfoLog(shader, sizeof(log), nullptr, log);
        throw std::runtime_error(log);
    }
    return shader;
}

void TestBindings(const std::string &source) {
    const auto selection = Between(source, "        if (exactBayFlatProgram", "        const bool exactOriginalTunnelProgram");
    const auto fallback = Between(source, "            (materialMode == 32 &&", "            (materialMode == 34 &&");
    if (selection.find("specularLut != nullptr") == std::string::npos ||
        fallback.find("!hasTextureIndex(specularTextureIndex)") == std::string::npos)
        throw std::runtime_error("Bay lookup mode must require a generated specular texture");
    if (source.find("uploadGeneratedSpecularLut(*specularLut)") == std::string::npos ||
        source.find("bindMaterialTexture(GL_TEXTURE3, specularTextureIndex,") == std::string::npos)
        throw std::runtime_error("Bay lookup lost its generated texture upload or binding");
}

bool TestLookup(const std::string &source) {
    namespace fixture = native_bay_specular_lut_fixtures;
    const std::string renderer = reinterpret_cast<const char *>(glGetString(GL_RENDERER));
    const auto *expectedBits = renderer.find("llvmpipe") != std::string::npos
            ? fixture::SoftwareExpectedBits : fixture::ExpectedBits;
    static_assert(std::size(fixture::ExpectedBits) == std::size(fixture::SoftwareExpectedBits));
    const auto mode = Between(source, "    if (uMaterialMode == 32) {", "    if (uMaterialMode == 33) {");
    const auto expression = Between(mode, "        float specular =", "        float fresnelCoordinate =");
    const auto vs = Compile(GL_VERTEX_SHADER, R"glsl(#version 330 core
void main() {
    vec2 p = gl_VertexID == 0 ? vec2(-1,-1) :
            gl_VertexID == 1 ? vec2(3,-1) : vec2(-1,3);
    gl_Position = vec4(p, 0, 1);
})glsl");
    const auto fs = Compile(GL_FRAGMENT_SHADER, std::string(R"glsl(#version 330 core
uniform float reflectDotLight;
uniform sampler2D uSpecularTexture;
out vec4 fragColor;
void main() {
)glsl") + expression + "fragColor = vec4(vec3(specular), 0.0);\n}\n");
    const auto program = glCreateProgram();
    glAttachShader(program, vs); glAttachShader(program, fs); glLinkProgram(program);
    GLint linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (!linked) throw std::runtime_error("Bay lookup program did not link");
    glUseProgram(program);
    glUniform1i(glGetUniformLocation(program, "uSpecularTexture"), 0);
    GLuint textures[2]{}, framebuffer = 0, vao = 0;
    glGenTextures(2, textures);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, textures[0]);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, std::size(fixture::Texels), 1, 0,
                GL_RED, GL_UNSIGNED_BYTE, fixture::Texels);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, textures[1]);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, 1, 1, 0, GL_RGBA, GL_FLOAT, nullptr);
    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, textures[1], 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        throw std::runtime_error("Bay lookup framebuffer incomplete");
    glGenVertexArrays(1, &vao); glBindVertexArray(vao);
    glViewport(0, 0, 1, 1);
    const auto coordinateLocation = glGetUniformLocation(program, "reflectDotLight");
    unsigned failures = 0, maximumUlps = 0, changed = 0;
    float maximumError = 0.0f;
    constexpr float outside[]{-2.0f, -0.5f, -1.0f / 2048.0f, 0.0f, 1.0f, 1.000244140625f, 2.0f};
    for (std::size_t i = 0; i < std::size(fixture::ExpectedBits); ++i) {
        const float coordinate = i < 4 ? outside[i] :
                i < 4099 ? static_cast<float>(i - 3) / 4096.0f : outside[i - 4095];
        glUniform1f(coordinateLocation, coordinate);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        float actual[4]{};
        glReadPixels(0, 0, 1, 1, GL_RGBA, GL_FLOAT, actual);
        float expected;
        const auto bits = expectedBits[i];
        std::memcpy(&expected, &bits, sizeof(expected));
        std::uint32_t actualBits = 0;
        std::memcpy(&actualBits, actual, sizeof(actualBits));
        const auto ulps = actualBits > bits ? actualBits - bits : bits - actualBits;
        maximumUlps = std::max(maximumUlps, ulps);
        maximumError = std::max(maximumError, std::abs(actual[0] - expected));
        changed += actualBits != bits;
        if (ulps > 2 && failures < 8)
            std::cerr << "sample=" << i << " coordinate=" << coordinate
                      << " native=" << expected << " viewer=" << actual[0] << '\n';
        failures += !std::isfinite(actual[0]) || actual[0] < 0 || ulps > 2 ||
                actual[0] != actual[1] || actual[0] != actual[2] || actual[3] != 0;
    }
    if (glGetError() != GL_NO_ERROR) throw std::runtime_error("Bay lookup GL error");
    std::cout << "Native Bay lookup: " << std::size(fixture::ExpectedBits)
              << " samples, " << failures << " failures, " << changed
              << " nonidentical, max " << maximumUlps << " ULP, " << maximumError << " absolute\n";
    glDeleteVertexArrays(1, &vao); glDeleteFramebuffers(1, &framebuffer);
    glDeleteTextures(2, textures); glDeleteProgram(program); glDeleteShader(vs); glDeleteShader(fs);
    return failures == 0;
}

} // namespace

int main(int argc, char **argv) {
    try {
        if (argc < 2 || argc > 3 || (argc == 3 && std::string(argv[2]) != "--lookup-only"))
            throw std::runtime_error("Expected renderer source and optional --lookup-only");
        std::ifstream input(argv[1]);
        if (!input) throw std::runtime_error("Cannot read renderer source");
        const std::string source{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
        if (argc == 2) TestBindings(source);
        const auto display = eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
        if (display == EGL_NO_DISPLAY || !eglInitialize(display, nullptr, nullptr) || !eglBindAPI(EGL_OPENGL_API))
            throw std::runtime_error("Cannot initialize headless EGL");
        const EGLint attributes[]{EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 3,
            EGL_CONTEXT_OPENGL_PROFILE_MASK, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT, EGL_NONE};
        const auto context = eglCreateContext(display, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, attributes);
        if (context == EGL_NO_CONTEXT || !eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context))
            throw std::runtime_error("Cannot create headless GL context");
        std::cout << "GL renderer: " << glGetString(GL_RENDERER) << '\n';
        const bool success = TestLookup(source);
        eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        eglDestroyContext(display, context); eglTerminate(display);
        return success ? 0 : 1;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
