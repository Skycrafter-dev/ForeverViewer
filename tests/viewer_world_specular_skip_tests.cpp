#include <epoxy/gl.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>

#include "fixtures/native_world_specular_skip_fixtures.h"
#include "app/viewer/world_light_binding.h"

#include <algorithm>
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

void TestDispatch(const std::string &source) {
    forevervalidator::experimental::PhysicsSandboxRenderMaterial material;
    material.shaderPasses.resize(1);
    auto &pixel = material.shaderPasses.front().pixelProgram;
    pixel.classId = 0x09077000u;
    pixel.sourcePath = "Techno2\\Media\\Text\\PHLSL\\TDiff_Spec_Nrm TOcc CSpecSoft PC3.PHlsl.Txt";
    const auto path = pixel.sourcePath;
    constexpr std::array<const char *, 4> names{"PreLightGen", "Occlusion", "Clouds", "Normal"};
    for (unsigned mask = 0; mask != 16; ++mask) {
        pixel.skippedSamplers = {"prelightgen", "NormalSuffix", "FakeSpec"};
        for (unsigned bit = 0; bit != 4; ++bit)
            if (mask & (1u << bit)) pixel.skippedSamplers.push_back(names[bit]);
        const auto actual = foreverviewer::NativeWorldDaySpecularSamplerSkips(material);
        for (unsigned bit = 0; bit != 4; ++bit)
            if (actual[bit] != ((mask & (1u << bit)) != 0))
                throw std::runtime_error("Day-specular sampler mask lost exact names");
    }
    const auto expectUnsupported = [&] {
        if (foreverviewer::NativeWorldUsesDaySpecularShader(material) ||
            foreverviewer::NativeWorldDaySpecularSamplerSkips(material) != std::array<bool, 4>{})
            throw std::runtime_error("Day-specular skips escaped the proven source/stage/pass boundary");
    };
    pixel.classId = 0x09074000u; expectUnsupported();
    pixel.classId = 0x09077000u;
    pixel.sourcePath = "Unknown.PHlsl.Txt"; expectUnsupported();
    pixel.sourcePath = path;
    pixel.skippedSamplers.clear();
    material.shaderPasses.front().vertexProgram.skippedSamplers = {"PreLightGen", "Normal"};
    if (foreverviewer::NativeWorldDaySpecularSamplerSkips(material) != std::array<bool, 4>{})
        throw std::runtime_error("Vertex sampler flags leaked into the pixel program");
    material.shaderPasses.push_back(material.shaderPasses.front()); expectUnsupported();
    material.shaderPasses.clear(); expectUnsupported();
    for (const auto *binding : {"NativeWorldUsesDaySpecularShader(\n",
            "NativeWorldDaySpecularSamplerSkips(\n",
            "glUniform4i(worldSpecularSamplerSkipsLocation_, 0, 0, 0, 0);",
            "materialMode == 5 && worldSpecularSamplerSkips[0]",
            "materialMode == 5 && worldSpecularSamplerSkips[1]",
            "materialMode == 5 && worldSpecularSamplerSkips[2]",
            "materialMode == 5 && worldSpecularSamplerSkips[3]",
            "nativeDaySpecular || nativeAmbientOcclusion ||",
            "(nativeDaySpecular || !nativeAmbientOcclusion) &&"})
        if (source.find(binding) == std::string::npos)
            throw std::runtime_error("Missing day-specular renderer binding");
}

std::string Between(const std::string &source, const char *begin, const char *end) {
    const auto first = source.find(begin);
    const auto last = source.find(end, first);
    if (first == std::string::npos || last == std::string::npos)
        throw std::runtime_error("Missing production shader section");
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

std::uint32_t Ulps(float a, float b) {
    if (a == b) return 0;
    if (!std::isfinite(a) || !std::isfinite(b) || std::signbit(a) != std::signbit(b))
        return UINT32_MAX;
    std::uint32_t x = 0, y = 0;
    std::memcpy(&x, &a, sizeof(x));
    std::memcpy(&y, &b, sizeof(y));
    return x > y ? x - y : y - x;
}

bool Test(const std::string &source) {
    const std::string fragment = std::string(R"glsl(#version 330 core
uniform vec4 uLowLight, uLightGenScaleTrans;
uniform vec3 vWorldPosition, uSunDirection, uSunColor;
uniform bool uReceivesShadows;
uniform bvec4 uWorldSpecularSamplerSkips;
uniform sampler2D uTexture, uSpecularTexture, uNormalTexture, uOcclusionTexture;
uniform sampler2D uFresnelTexture, uCloudTexture, uPreLightTexture;
uniform samplerCube uAmbientCubeTexture, uEnvironmentTexture;
const int uMaterialMode = 5, uMaterialDebugMode = 0;
const bool uHasNormalTexture = true, uGeneratedLighting = true;
const bool uHasPreLightMapping = true, uSkipCloudTexture = false;
const bool uNativeWarpLighting = false, uPackedPreLightAD = true;
const vec3 uTurboRouletteRgb = vec3(0.0), uCameraPosition = vec3(0.0);
const vec3 vWorldNormal = vec3(0.0, 0.0, 1.0);
const vec3 vWorldTangent = vec3(1.0, 0.0, 0.0);
const vec3 vWorldBinormal = vec3(0.0, 1.0, 0.0);
const float vTangentSign = 1.0;
const vec2 vUv = vec2(0.5), vUv1 = vec2(0.5), vPreLightUv = vec2(0.5);
const vec2 vCloudUv = vec2(0.5), vGrassBlend1Uv = vec2(0.5);
out vec4 fragColor;
vec3 d3dCubeDirection(vec3 value) { return value; }
bool alphaComparePasses(float value) { return true; }
float shadowDiffuseFor(vec3 normal) { return uReceivesShadows ? 0.625 : 1.0; }
float shadowSpecularFor(vec3 normal) { return uReceivesShadows ? 0.375 : 1.0; }
void main() {
    vec3 vNativeLowNormal = uLowLight.xyz * 2.0 - 1.0;
    float vNativeIsLighted = uLowLight.w;
)glsl") + Between(source, "    vec2 materialUv = vUv;", "    if (uMaterialMode >= 6 && uMaterialMode <= 8) {") +
        Between(source, "    if (uMaterialMode == 5 || uMaterialMode == 36) {", "    if (uMaterialMode == 62) {") + "}\n";
    const auto vs = Compile(GL_VERTEX_SHADER, R"glsl(#version 330 core
void main() {
    vec2 p = gl_VertexID == 0 ? vec2(-1,-1) :
            gl_VertexID == 1 ? vec2(3,-1) : vec2(-1,3);
    gl_Position = vec4(p, 0, 1);
})glsl");
    const auto fs = Compile(GL_FRAGMENT_SHADER, fragment);
    const auto program = glCreateProgram();
    glAttachShader(program, vs); glAttachShader(program, fs); glLinkProgram(program);
    GLint linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (!linked) throw std::runtime_error("Day-specular test program did not link");
    glUseProgram(program);
    const char *samplers[]{"uTexture", "uSpecularTexture", "uNormalTexture", "uOcclusionTexture",
        "uAmbientCubeTexture", "uEnvironmentTexture", "uFresnelTexture", "uCloudTexture", "uPreLightTexture"};
    GLuint textures[10]{}, framebuffer = 0, vao = 0;
    glGenTextures(10, textures);
    for (unsigned i = 0; i != 10; ++i) {
        glActiveTexture(GL_TEXTURE0 + i);
        const auto type = i == 4 || i == 5 ? GL_TEXTURE_CUBE_MAP : GL_TEXTURE_2D;
        glBindTexture(type, textures[i]);
        for (unsigned face = 0; face != (type == GL_TEXTURE_CUBE_MAP ? 6u : 1u); ++face)
            glTexImage2D(type == GL_TEXTURE_CUBE_MAP ? GL_TEXTURE_CUBE_MAP_POSITIVE_X + face : type,
                0, GL_RGBA32F, 1, 1, 0, GL_RGBA, GL_FLOAT, nullptr);
        glTexParameteri(type, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(type, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        if (i != 9) glUniform1i(glGetUniformLocation(program, samplers[i]), i);
    }
    glGenFramebuffers(1, &framebuffer); glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, textures[9], 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        throw std::runtime_error("Day-specular test framebuffer incomplete");
    glGenVertexArrays(1, &vao); glBindVertexArray(vao); glViewport(0, 0, 1, 1);
    // Native D3D MAD/normalization and GLSL can contract/reassociate differently.
    // This is a few-ULP arithmetic allowance, never a color or scene-fit tolerance.
    constexpr unsigned MaxOperationOrderUlps = 8;
    unsigned mismatches = 0, components = 0, exact = 0, maximum = 0;
    for (unsigned variant = 0; variant != 32; ++variant) {
        const auto mask = variant & 15u;
        glUniform1i(glGetUniformLocation(program, "uReceivesShadows"), variant / 16);
        glUniform4i(glGetUniformLocation(program, "uWorldSpecularSamplerSkips"),
            (mask & 1u) != 0, (mask & 2u) != 0, (mask & 4u) != 0, (mask & 8u) != 0);
        unsigned variantMismatches = 0, variantMaximum = 0;
        for (unsigned row = 0; row != 24; ++row) {
            const auto &in = native_world_specular_skip_fixtures::Inputs[row];
            glUniform4fv(glGetUniformLocation(program, "uLowLight"), 1, in.lowLight);
            glUniform4fv(glGetUniformLocation(program, "uLightGenScaleTrans"), 1, in.scale);
            glUniform3fv(glGetUniformLocation(program, "vWorldPosition"), 1, in.eye);
            glUniform3fv(glGetUniformLocation(program, "uSunColor"), 1, in.sunColor);
            glUniform3f(glGetUniformLocation(program, "uSunDirection"),
                -in.sunDirection[0], -in.sunDirection[1], -in.sunDirection[2]);
            for (unsigned i = 0; i != 9; ++i) {
                glActiveTexture(GL_TEXTURE0 + i);
                const auto type = i == 4 || i == 5 ? GL_TEXTURE_CUBE_MAP : GL_TEXTURE_2D;
                for (unsigned face = 0; face != (type == GL_TEXTURE_CUBE_MAP ? 6u : 1u); ++face)
                    glTexSubImage2D(type == GL_TEXTURE_CUBE_MAP ? GL_TEXTURE_CUBE_MAP_POSITIVE_X + face : type,
                        0, 0, 0, 1, 1, GL_RGBA, GL_FLOAT, in.samples[i]);
            }
            glDrawArrays(GL_TRIANGLES, 0, 3);
            float actual[4]{};
            glReadPixels(0, 0, 1, 1, GL_RGBA, GL_FLOAT, actual);
            for (unsigned c = 0; c != 4; ++c) {
                const auto ulps = Ulps(actual[c], native_world_specular_skip_fixtures::Outputs[variant][row][c]);
                exact += ulps == 0; ++components;
                maximum = std::max(maximum, ulps);
                variantMaximum = std::max(variantMaximum, ulps);
                variantMismatches += ulps > MaxOperationOrderUlps;
            }
        }
        mismatches += variantMismatches;
        if (variantMismatches) std::cout << "variant " << variant << ": " << variantMismatches
            << " components over " << MaxOperationOrderUlps << " ULP; maximum " << variantMaximum << '\n';
    }
    if (glGetError() != GL_NO_ERROR) throw std::runtime_error("Day-specular GL error");
    glDeleteVertexArrays(1, &vao); glDeleteFramebuffers(1, &framebuffer);
    glDeleteTextures(10, textures); glDeleteProgram(program); glDeleteShader(vs); glDeleteShader(fs);
    std::cout << "Native day specular: 768 cases / " << components << " components; " << exact
        << " exact; " << mismatches << " over " << MaxOperationOrderUlps
        << " ULP; maximum " << maximum << " ULP\n";
    return mismatches == 0;
}

} // namespace

int main(int argc, char **argv) {
    try {
        if (argc < 2 || argc > 3 || (argc == 3 && std::string(argv[2]) != "--arithmetic-only"))
            throw std::runtime_error("Expected renderer source path and optional --arithmetic-only");
        std::ifstream input(argv[1]);
        if (!input) throw std::runtime_error("Cannot read renderer source");
        const std::string source{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
        if (argc == 2) TestDispatch(source);
        const auto display = eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
        if (display == EGL_NO_DISPLAY || !eglInitialize(display, nullptr, nullptr) || !eglBindAPI(EGL_OPENGL_API))
            throw std::runtime_error("Cannot initialize headless EGL");
        const EGLint attributes[]{EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 3,
            EGL_CONTEXT_OPENGL_PROFILE_MASK, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT, EGL_NONE};
        const auto context = eglCreateContext(display, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, attributes);
        if (context == EGL_NO_CONTEXT || !eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context))
            throw std::runtime_error("Cannot create headless GL context");
        std::cout << "GL renderer: " << glGetString(GL_RENDERER) << '\n';
        const bool success = Test(source);
        eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        eglDestroyContext(display, context); eglTerminate(display);
        return success ? 0 : 1;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
