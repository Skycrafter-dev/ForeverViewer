#include "app/viewer/native_gl_specular_lut.h"
#include "app/viewer/native_gl_sampler.h"
#include "fixtures/native_generated_mip_fixtures.h"

#include <EGL/egl.h>
#include <EGL/eglext.h>

#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <stdexcept>

namespace {
using namespace foreverviewer;
namespace fixture = native_generated_mip_fixtures;

void Require(bool condition, const char *message) {
    if (!condition) throw std::runtime_error(message);
}

void TestStorage() {
    std::size_t bytes = 0u;
    for (const auto &test : fixture::Cases) {
        float exponent;
        std::memcpy(&exponent, &test.exponentBits, sizeof(exponent));
        GLuint texture = 0;
        Require(UploadNativeSpecularLut(test.size, exponent, test.flags4c, test.flags50, &texture),
                "Native lookup upload failed");
        std::uint64_t hash = 14695981039346656037ull;
        unsigned level = 0u;
        for (unsigned width = test.size; width; width >>= 1u, ++level) {
            GLint actualWidth = 0;
            glGetTexLevelParameteriv(GL_TEXTURE_2D, level, GL_TEXTURE_WIDTH, &actualWidth);
            Require(actualWidth == static_cast<GLint>(width), "Missing generated mip level");
            std::vector<std::uint8_t> actual(width);
            glGetTexImage(GL_TEXTURE_2D, level, GL_RED, GL_UNSIGNED_BYTE, actual.data());
            for (const auto value : actual) hash = (hash ^ value) * 1099511628211ull;
            bytes += width;
        }
        Require(hash == test.hash, "Generated mip bytes differ from native producer");
        GLint maximum = -1;
        glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, &maximum);
        Require(maximum == static_cast<GLint>(level - 1u), "Generated mip range changed");
        glDeleteTextures(1, &texture);
    }
    std::cout << "Native generated mip storage: " << std::size(fixture::Cases)
              << " cases, " << bytes << " bytes exact\n";
}

GLuint Compile(GLenum type, const std::string &source) {
    const GLuint shader = glCreateShader(type);
    const char *text = source.c_str();
    glShaderSource(shader, 1, &text, nullptr);
    glCompileShader(shader);
    GLint status = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &status);
    Require(status != 0, "Generated mip shader did not compile");
    return shader;
}

void TestSampling(const std::string &source, std::uint32_t samplerFlags) {
    const auto mode = source.find("    if (uMaterialMode == 32) {");
    const auto begin = source.find("        float specular =", mode);
    const auto end = source.find("        float fresnelCoordinate =", begin);
    Require(mode != std::string::npos && begin != std::string::npos && end != std::string::npos,
            "Missing production specular expression");
    const auto vs = Compile(GL_VERTEX_SHADER, R"glsl(#version 330 core
void main() {
    vec2 p = gl_VertexID == 0 ? vec2(-1,-1) : gl_VertexID == 1 ? vec2(3,-1) : vec2(-1,3);
    gl_Position = vec4(p, 0, 1);
})glsl");
    const auto fs = Compile(GL_FRAGMENT_SHADER, std::string(R"glsl(#version 330 core
uniform float reflectDotLight;
uniform sampler2D uSpecularTexture;
out vec4 fragColor;
void main() {
)glsl") + source.substr(begin, end - begin) + "fragColor = vec4(vec3(specular), 0.0);\n}\n");
    const auto program = glCreateProgram();
    glAttachShader(program, vs); glAttachShader(program, fs); glLinkProgram(program);
    GLint linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    Require(linked != 0, "Generated mip shader did not link");
    glUseProgram(program);
    glUniform1i(glGetUniformLocation(program, "uSpecularTexture"), 0);
    GLuint texture = 0, target = 0, sampler = 0, framebuffer = 0, vao = 0;
    glActiveTexture(GL_TEXTURE0);
    Require(UploadNativeSpecularLut(1024, 20, 366215169, 507772929, &texture), "Lookup upload failed");
    const auto state = NativeWorldSampler(samplerFlags, 366215169, 507772929, 33556992, 0, 0, 0, 3);
    Require(state.address[0] == 2 && state.address[1] == 2 && state.filtering == 2 &&
            state.mipFiltering == 2 && state.lodBias == 0 && state.minimumMipLevel == 0,
            "Captured specular sampler contract changed");
    glGenSamplers(1, &sampler);
    ConfigureNativeWorldSampler(sampler, state, false, 1, 1);
    glBindSampler(0, NativeGeneratedSpecularSamplerSupported(
            1024, 366215169, 507772929, samplerFlags) ? sampler : 0);
    glActiveTexture(GL_TEXTURE1);
    glGenTextures(1, &target); glBindTexture(GL_TEXTURE_2D, target);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, 1, 1, 0, GL_RGBA, GL_FLOAT, nullptr);
    glGenFramebuffers(1, &framebuffer); glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, target, 0);
    Require(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE, "Incomplete mip framebuffer");
    glGenVertexArrays(1, &vao); glBindVertexArray(vao);
    glViewport(0, 0, 1, 1);
    const std::string renderer = reinterpret_cast<const char *>(glGetString(GL_RENDERER));
    const bool software = renderer.find("llvmpipe") != std::string::npos;
    const auto coordinateLocation = glGetUniformLocation(program, "reflectDotLight");
    unsigned mismatches = 0, maximumUlps = 0;
    for (const auto &test : fixture::Pixels) {
        glSamplerParameterf(sampler, GL_TEXTURE_MIN_LOD, static_cast<float>(test.level));
        glUniform1f(coordinateLocation, test.coordinate);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        float actual[4]{};
        glReadPixels(0, 0, 1, 1, GL_RGBA, GL_FLOAT, actual);
        std::uint32_t bits;
        std::memcpy(&bits, actual, sizeof(bits));
        const auto expected = software ? test.softwareBits : test.referenceBits;
        const auto ulps = bits > expected ? bits - expected : expected - bits;
        maximumUlps = std::max(maximumUlps, ulps);
        mismatches += bits != expected || actual[0] != actual[1] || actual[0] != actual[2] || actual[3] != 0;
    }
    std::cout << "Native generated mip sampling: " << std::size(fixture::Pixels)
              << " samples, " << mismatches << " mismatches, max " << maximumUlps
              << " ULP, sampler flags " << samplerFlags << '\n';
    glBindSampler(0, 0);
    glDeleteSamplers(1, &sampler); glDeleteTextures(1, &texture); glDeleteTextures(1, &target);
    glDeleteVertexArrays(1, &vao); glDeleteFramebuffers(1, &framebuffer);
    glDeleteProgram(program); glDeleteShader(vs); glDeleteShader(fs);
    Require(mismatches == 0, "Generated mip sampling differs from native bytecode");
}

void TestGuards(const std::string &source) {
    Require(NativeGeneratedSpecularSamplerSupported(1024, 366215169, 507772929, 5973) &&
            NativeGeneratedSpecularSamplerSupported(1024, 366215169, 507772929, 0xcdcc0754u) &&
            !NativeGeneratedSpecularSamplerSupported(1024, 366215169, 507772929, 5973 | 0x80u) &&
            !NativeGeneratedSpecularSamplerSupported(1024, 366215169, 507772929, 0xcdcc07d4u) &&
            !NativeGeneratedSpecularSamplerSupported(3, 366215169, 507772929, 0xcdcc0754u) &&
            !NativeGeneratedSpecularSamplerSupported(1024, 366215169, 0x80000u, 0xcdcc0754u),
            "Generated lookup sampler eligibility differs from the native keeper");
    Require(!NativeGeneratedL8MipmapsSupported(3, 0x100001, 0) &&
            !NativeGeneratedL8MipmapsSupported(8, 1, 0) &&
            !NativeGeneratedL8MipmapsSupported(8, 0x100001 | (3u << 25u), 0) &&
            !NativeGeneratedL8MipmapsSupported(8, 0x100001 | (3u << 27u), 0) &&
            !NativeGeneratedL8MipmapsSupported(8, 0x100001, 0x80000), "Unsupported mip storage accepted");
    GLuint texture = 0;
    Require(!UploadNativeSpecularLut(0, 20, 0, 0, &texture) &&
            !UploadNativeSpecularLut(1024, -1, 0, 0, &texture) &&
            !UploadNativeSpecularLut(1024, std::numeric_limits<float>::infinity(), 0, 0, &texture) &&
            !UploadNativeSpecularLut(1024, 20, 0, 0, nullptr), "Invalid lookup parameters accepted");
    const auto key = NativeGeneratedSpecularLutKey(1024, 0.25f, 0x100001, 0);
    Require(key != NativeGeneratedSpecularLutKey(1024, std::nextafter(0.25f, 1.0f), 0x100001, 0) &&
            key != NativeGeneratedSpecularLutKey(1024, 0.25f, 0x100001 | (2u << 25u), 0) &&
            key != NativeGeneratedSpecularLutKey(1024, 0.25f, 0x100001, 0x80000), "Different mip inputs alias in cache");
    Require(source.find("glBindSampler(3u, materialGeneratedSpecularSamplers_[instance.materialIndex])") != std::string::npos &&
            source.find("glBindSampler(3u, 0u)") != std::string::npos &&
            source.find("NativeGeneratedSpecularSamplerSupported(specularLut->fileGenIntegerParameters[0],") != std::string::npos &&
            source.find("NativeGeneratedSpecularLutKey(\n                size, exponent, bitmap.archivedFlags4c, bitmap.archivedFlags50)") != std::string::npos,
            "Generated lookup lost its material sampler or storage identity");
}
} // namespace

int main(int argc, char **argv) {
    try {
        Require(argc == 2, "Expected renderer source");
        std::ifstream input(argv[1]);
        Require(static_cast<bool>(input), "Cannot read renderer source");
        const std::string source{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
        const auto display = eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
        Require(display != EGL_NO_DISPLAY && eglInitialize(display, nullptr, nullptr) && eglBindAPI(EGL_OPENGL_API),
                "Cannot initialize headless EGL");
        const EGLint attributes[]{EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 3,
            EGL_CONTEXT_OPENGL_PROFILE_MASK, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT, EGL_NONE};
        const auto context = eglCreateContext(display, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, attributes);
        Require(context != EGL_NO_CONTEXT && eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context),
                "Cannot create headless GL context");
        glPixelStorei(GL_PACK_ALIGNMENT, 1); glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        std::cout << "GL renderer: " << glGetString(GL_RENDERER) << '\n';
        TestGuards(source); TestStorage();
        TestSampling(source, 5973);
        TestSampling(source, 0xcdcc0754u);
        Require(glGetError() == GL_NO_ERROR, "Generated mip GL error");
        eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        eglDestroyContext(display, context); eglTerminate(display);
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
