#include <epoxy/gl.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <regex>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {
using Vec4 = std::array<float, 4>;
using Image = std::array<Vec4, 16>;
void Check(bool value, const char *message) {
    if (!value) throw std::runtime_error(message);
}
std::string Read(const char *path) {
    std::ifstream input(path, std::ios::binary);
    Check(bool(input), "Missing specular consumer input");
    return {std::istreambuf_iterator<char>(input), {}};
}
GLuint Program(const std::string &vertex, const std::string &pixel) {
    const auto program = glCreateProgram();
    for (unsigned stage = 0; stage < 2; ++stage) {
        const auto shader = glCreateShader(stage ? GL_FRAGMENT_SHADER : GL_VERTEX_SHADER);
        const char *text = (stage ? pixel : vertex).c_str();
        glShaderSource(shader, 1, &text, nullptr); glCompileShader(shader);
        GLint okay = 0; glGetShaderiv(shader, GL_COMPILE_STATUS, &okay);
        if (!okay) {
            char log[4096]{}; glGetShaderInfoLog(shader, sizeof log, nullptr, log);
            throw std::runtime_error(log);
        }
        glAttachShader(program, shader); glDeleteShader(shader);
    }
    glLinkProgram(program);
    GLint okay = 0; glGetProgramiv(program, GL_LINK_STATUS, &okay);
    if (!okay) {
        char log[4096]{}; glGetProgramInfoLog(program, sizeof log, nullptr, log);
        throw std::runtime_error(log);
    }
    return program;
}
void Integer(GLuint program, const char *name, int value) {
    glUniform1i(glGetUniformLocation(program, name), value);
}
unsigned Ulps(float a, float b) {
    Check(std::isfinite(a) && std::isfinite(b) && a >= 0 && b >= 0,
          "Invalid specular consumer result");
    if (a == b) return 0;
    std::uint32_t x, y; std::memcpy(&x, &a, 4); std::memcpy(&y, &b, 4);
    return std::max(x, y) - std::min(x, y);
}
const char *ReferenceVertex = R"glsl(#version 330 core
#extension GL_ARB_separate_shader_objects : require
uniform vec4 inputAmbient, inputDirectional, shadowCoordinate;
uniform int mode;
layout(location=0) out vec4 fv_varying_0;
layout(location=1) out vec4 fv_varying_1;
layout(location=2) out vec4 fv_varying_2;
layout(location=3) out vec4 fv_varying_3;
layout(location=4) out vec4 fv_varying_4;
layout(location=8) out vec4 fv_varying_8;
layout(location=9) out vec4 fv_varying_9;
void main() {
    vec2 p=gl_VertexID==0?vec2(-1,-1):gl_VertexID==1?vec2(3,-1):vec2(-1,3);
    gl_Position=vec4(p,0,1);
    fv_varying_0=vec4(0,0,0,1);
    fv_varying_1=mode==13?vec4(0,0,1,1):vec4(0,0,0,1);
    fv_varying_2=mode==13?vec4(0,0,0,1):vec4(0,1,0,1);
    fv_varying_3=mode==13?shadowCoordinate:vec4(0,1,0,1);
    fv_varying_4=shadowCoordinate;
    fv_varying_8=inputAmbient; fv_varying_9=inputDirectional;
})glsl";

// Readable regression oracle for the two retained D3DX programs. External
// qualification supplies their translated, unchanged bytecode instead.
const char *ReferencePixel = R"glsl(#version 330 core
#extension GL_ARB_separate_shader_objects : require
#extension GL_ARB_gpu_shader5 : require
layout(location=3) in vec4 fv_varying_3;
layout(location=4) in vec4 fv_varying_4;
layout(location=8) in vec4 fv_varying_8;
layout(location=9) in vec4 fv_varying_9;
uniform int mode;
uniform vec3 sun;
uniform sampler2D diffuseMap, cloudMap, specularMap, shadowMap;
out vec4 color;
void main() {
    vec4 diffuse=texture(diffuseMap,vec2(0));
    float visibility=textureProj(shadowMap,mode==13?fv_varying_3:fv_varying_4).r;
    float strength=clamp(fma(visibility,0.85,0.15),0.0,1.0);
    precise vec3 delta=fv_varying_9.rgb-fv_varying_8.rgb;
    vec3 light=fma(delta,vec3(strength),fv_varying_8.rgb);
    precise vec3 lit=diffuse.rgb*light;
    precise vec3 cloudy=texture(cloudMap,vec2(0)).rgb*lit;
    precise vec3 doubled=cloudy+cloudy;
    precise vec3 colored=texture(specularMap,vec2(0)).r*sun;
    precise vec3 glossy=diffuse.a*colored;
    color=vec4(fma(glossy,vec3(visibility),doubled),mode==13?0.0:diffuse.a);
})glsl";

bool Test(const std::string &source, const std::array<std::string, 2> &native) {
    const std::string marker = "constexpr const char *FragmentShader = R\"glsl(";
    const auto start = source.find(marker), end = source.find(")glsl\";", start);
    Check(start != std::string::npos && end != std::string::npos, "Missing production pixel shader");
    const auto pixel = source.substr(start + marker.size(), end - start - marker.size());
    std::string vertex = "#version 330 core\nuniform vec4 inputAmbient, inputDirectional;\n", initialize;
    const std::regex inputs(R"(\bin (float|vec[234]) (v\w+);)");
    for (auto i = std::sregex_iterator(pixel.begin(), pixel.end(), inputs); i != std::sregex_iterator(); ++i) {
        const auto type = (*i)[1].str(), name = (*i)[2].str();
        vertex += "out " + type + " " + name + ";\n";
        initialize += name + "=" + type + "(0);\n";
    }
    vertex += "void main(){\n" + initialize + R"glsl(
    vec2 p=gl_VertexID==0?vec2(-1,-1):gl_VertexID==1?vec2(3,-1):vec2(-1,3);
    gl_Position=vec4(p,0,1);
    vWorldNormal=vSpecularNormal=vSpecularEyeVector=vec3(0,1,0);
    vSpecularCoordinate=vec3(0,0,1);
    vWorldAmbientPrelight=inputAmbient.rgb;
    vWorldDirectionalPrelight=inputDirectional.rgb;
    vColor=inputAmbient;
})glsl";
    const GLuint product = Program(vertex, pixel);
    std::array<GLuint, 2> references{};
    for (unsigned i = 0; i < references.size(); ++i)
        references[i] = Program(ReferenceVertex, native[i].empty() ? ReferencePixel : native[i]);
    GLuint vao = 0, framebuffer = 0, target = 0, constants = 0;
    glGenVertexArrays(1, &vao); glBindVertexArray(vao);
    glGenFramebuffers(1, &framebuffer); glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glGenRenderbuffers(1, &target); glBindRenderbuffer(GL_RENDERBUFFER, target);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA32F, 4, 4);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, target);
    Check(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE, "Incomplete consumer target");
    glViewport(0, 0, 4, 4);
    glDisable(GL_BLEND); glDisable(GL_DEPTH_TEST); glDisable(GL_CULL_FACE);
    glDisable(GL_DITHER); glDisable(GL_FRAMEBUFFER_SRGB);
    glGenBuffers(1, &constants); glBindBuffer(GL_UNIFORM_BUFFER, constants);
    glBufferData(GL_UNIFORM_BUFFER, 256 * sizeof(Vec4), nullptr, GL_DYNAMIC_DRAW);
    glBindBufferBase(GL_UNIFORM_BUFFER, 0, constants);
    glUseProgram(product);
    GLint count = 0; glGetProgramiv(product, GL_ACTIVE_UNIFORMS, &count);
    for (GLint i = 0; i < count; ++i) {
        char name[256]{}; GLint size = 0; GLenum type = 0;
        glGetActiveUniform(product, i, sizeof name, nullptr, &size, &type, name);
        if (type != GL_SAMPLER_2D && type != GL_SAMPLER_CUBE && type != GL_SAMPLER_2D_SHADOW) continue;
        const std::vector<GLint> units(size, type == GL_SAMPLER_CUBE ? 3 : type == GL_SAMPLER_2D_SHADOW ? 6 : 0);
        glUniform1iv(glGetUniformLocation(product, name), size, units.data());
    }
    Integer(product, "uCloudTexture", 2); Integer(product, "uSpecularTexture", 4);
    Integer(product, "uAlphaCompare", 6); Integer(product, "uReceivesShadows", 1);
    Integer(product, "uShadowFirstSplit", 5); Integer(product, "uHasGeneratedPrelight", 1);
    Integer(product, "uNativeVertexSpecular", 1); Integer(product, "uNativePixelSpecular", 1);
    glUniform3f(glGetUniformLocation(product, "uSunDirection"), 0, 1, 0);
    glUniform3f(glGetUniformLocation(product, "uSpecularLightDirectionVisual"), 0, 1, 0);
    std::array<GLuint, 7> textures{}; glGenTextures(textures.size(), textures.data());
    for (unsigned unit : {0u, 2u, 3u, 4u, 5u, 6u}) {
        glActiveTexture(GL_TEXTURE0 + unit);
        const GLenum type = unit == 3 ? GL_TEXTURE_CUBE_MAP : GL_TEXTURE_2D;
        glBindTexture(type, textures[unit]);
        if (unit == 6) {
            const std::array<std::uint16_t, 2> depth{0, 65535};
            glTexImage2D(type, 0, GL_DEPTH_COMPONENT16, 2, 1, 0, GL_DEPTH_COMPONENT, GL_UNSIGNED_SHORT, depth.data());
            glTexParameteri(type, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
            glTexParameteri(type, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);
        } else if (unit == 5) {
            const std::array<Vec4, 2> mask{{{0, 0, 0, 1}, {1, 1, 1, 1}}};
            glTexImage2D(type, 0, GL_RGBA32F, 2, 1, 0, GL_RGBA, GL_FLOAT, mask.data());
        } else if (unit == 3) {
            for (unsigned face = 0; face < 6; ++face)
                glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + face, 0, GL_RGBA32F, 1, 1, 0, GL_RGBA, GL_FLOAT, nullptr);
        } else glTexImage2D(type, 0, GL_RGBA32F, 1, 1, 0, GL_RGBA, GL_FLOAT, nullptr);
        glTexParameteri(type, GL_TEXTURE_MIN_FILTER, GL_LINEAR); glTexParameteri(type, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(type, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); glTexParameteri(type, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        if (unit == 3) glTexParameteri(type, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
    }
    bool matches = true;
    std::uint32_t seed = 0x287f5a31u;
    const auto random = [&] { seed = seed * 1664525u + 1013904223u; return float(seed >> 8u) / 16777216.0f; };
    for (unsigned mode : {13u, 14u}) {
        const auto reference = references[mode - 13];
        glUseProgram(reference);
        const auto block = glGetUniformBlockIndex(reference, "fv_ps_constants0");
        if (block != GL_INVALID_INDEX) glUniformBlockBinding(reference, block, 0);
        Integer(reference, "fv_ps_sampler0", 0);
        Integer(reference, "fv_ps_sampler1", mode == 13 ? 3 : 2);
        Integer(reference, "fv_ps_sampler2", mode == 13 ? 2 : 4);
        Integer(reference, "fv_ps_sampler3", 5);
        Integer(reference, "diffuseMap", 0); Integer(reference, "cloudMap", 2);
        Integer(reference, "specularMap", 4); Integer(reference, "shadowMap", 5);
        unsigned differences = 0, maximum = 0, words = 0;
        for (unsigned test = 0; test < 4096; ++test) {
            Vec4 ambient{}, directional{}, diffuse{}, cloud{}, sun{}, specular{};
            for (unsigned c = 0; c < 4; ++c) {
                ambient[c] = random(); directional[c] = random();
                diffuse[c] = random(); cloud[c] = random(); sun[c] = random();
            }
            specular.fill(random());
            if (test % 17 == 0) diffuse[3] = 0;
            if (test % 19 == 0) specular.fill(0);
            if (test % 29 == 0) ambient.fill(0);
            if (test % 31 == 0) cloud.fill(1);
            if (test % 37 == 0) sun.fill(0);
            // Supply identical post-VS colors to isolate composition after
            // lighting. AO/non-AO permutations have different light-blend MADs;
            // this test does not claim that unresolved producer/consumer path.
            directional = ambient;
            for (auto [unit, value] : {std::pair{0u, diffuse}, {2u, cloud}, {4u, specular}}) {
                glActiveTexture(GL_TEXTURE0 + unit);
                glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 1, 1, GL_RGBA, GL_FLOAT, value.data());
            }
            glActiveTexture(GL_TEXTURE3);
            for (unsigned face = 0; face < 6; ++face)
                glTexSubImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + face, 0, 0, 0, 1, 1, GL_RGBA, GL_FLOAT, specular.data());
            const float visibility = float(test % 257) / 256.0f;
            std::array<float, 16> matrix{};
            matrix[12] = 0.25f + 0.5f * visibility; matrix[13] = matrix[14] = 0.5f; matrix[15] = 1;
            glUseProgram(product);
            glUniformMatrix4fv(glGetUniformLocation(product, "uLightViewProjections[0]"), 1, GL_FALSE, matrix.data());
            Integer(product, "uMaterialMode", mode);
            glUniform3fv(glGetUniformLocation(product, "uSunColor"), 1, sun.data());
            const std::array<Vec4, 4> registers{sun,
                mode == 13 ? Vec4{0.5f, 0.5f, 0.5f, 0.5f} : Vec4{0, 1, 0, 1},
                Vec4{1, 0, 0, 0}, Vec4{0.5f, 0.5f, 0.5f, 0.5f}};
            glBufferSubData(GL_UNIFORM_BUFFER, 0, sizeof registers, registers.data());
            const auto draw = [&](GLuint program) {
                glUseProgram(program); Integer(program, "mode", mode);
                glUniform3fv(glGetUniformLocation(program, "sun"), 1, sun.data());
                glUniform4fv(glGetUniformLocation(program, "inputAmbient"), 1, ambient.data());
                glUniform4fv(glGetUniformLocation(program, "inputDirectional"), 1, directional.data());
                glUniform4f(glGetUniformLocation(program, "shadowCoordinate"), matrix[12], matrix[13], 0, 1);
                glDrawArrays(GL_TRIANGLES, 0, 3);
                Image result{}; glReadPixels(0, 0, 4, 4, GL_RGBA, GL_FLOAT, result.data());
                return result;
            };
            const auto actual = draw(product), expected = draw(reference);
            for (unsigned p = 0; p < actual.size(); ++p) for (unsigned c = 0; c < 4; ++c) {
                const auto distance = Ulps(actual[p][c], expected[p][c]);
                differences += distance != 0; maximum = std::max(maximum, distance); ++words;
            }
        }
        std::cout << "Specular mode " << mode << ": 4096 cases, " << words << " words, "
                  << differences << " differences, max " << maximum << " ULP\n";
        matches = matches && differences == 0;
    }
    Check(glGetError() == GL_NO_ERROR, "Specular consumer GL error");
    glDeleteTextures(textures.size(), textures.data()); glDeleteBuffers(1, &constants);
    glDeleteRenderbuffers(1, &target); glDeleteFramebuffers(1, &framebuffer); glDeleteVertexArrays(1, &vao);
    glDeleteProgram(product); for (const auto reference : references) glDeleteProgram(reference);
    return matches;
}
} // namespace

int main(int argc, char **argv) {
    EGLDisplay display = EGL_NO_DISPLAY; EGLContext context = EGL_NO_CONTEXT;
    int result = 1;
    try {
        Check(argc == 2 || argc == 4, "Expected renderer source and optional original CSpecL pixel programs");
        display = eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
        Check(eglInitialize(display, nullptr, nullptr) && eglBindAPI(EGL_OPENGL_API), "EGL initialization failed");
        const EGLint attributes[]{EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 3,
            EGL_CONTEXT_OPENGL_PROFILE_MASK, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT, EGL_NONE};
        context = eglCreateContext(display, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, attributes);
        Check(context != EGL_NO_CONTEXT && eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context),
              "Specular consumer context failed");
        std::cout << "Renderer: " << glGetString(GL_RENDERER) << '\n';
        const std::array<std::string, 2> references{argc == 4 ? Read(argv[2]) : "", argc == 4 ? Read(argv[3]) : ""};
        result = Test(Read(argv[1]), references) ? 0 : 1;
    } catch (const std::exception &error) { std::cerr << error.what() << '\n'; }
    if (display != EGL_NO_DISPLAY) {
        eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        if (context != EGL_NO_CONTEXT) eglDestroyContext(display, context);
        eglTerminate(display);
    }
    return result;
}
