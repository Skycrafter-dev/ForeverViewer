#include <epoxy/gl.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>

#include "fixtures/native_bay_prelight_fixtures.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {

void Require(bool okay, const char *message) {
    if (!okay) throw std::runtime_error(message);
}

std::uint32_t Ulps(std::uint32_t actual, std::uint32_t expected) {
    float a, b;
    std::memcpy(&a, &actual, 4); std::memcpy(&b, &expected, 4);
    Require(std::isfinite(a) && std::isfinite(b) && a >= 0 && b >= 0,
            "Nonfinite or negative native lighting result");
    if (a == b) return 0;
    return std::max(actual, expected) - std::min(actual, expected);
}

void TestLighting(const std::string &source, const std::vector<NativeBayPrelightFixture> &fixtures) {
    GLuint program = glCreateProgram();
    std::vector<GLuint> shaders;
    for (const auto stage : {GL_VERTEX_SHADER, GL_FRAGMENT_SHADER}) {
        const std::string marker = std::string("constexpr const char *") +
                (stage == GL_VERTEX_SHADER ? "VertexShader" : "FragmentShader") + " = R\"glsl(";
        const auto declaration = source.find(marker);
        Require(declaration != std::string::npos, "Production shader missing");
        const auto begin = declaration + marker.size(), end = source.find(")glsl\";", begin);
        Require(end != std::string::npos, "Production shader unterminated");
        const auto code = source.substr(begin, end - begin);
        const auto shader = glCreateShader(stage); shaders.push_back(shader);
        const char *text = code.c_str(); glShaderSource(shader, 1, &text, nullptr); glCompileShader(shader);
        GLint okay = GL_FALSE; glGetShaderiv(shader, GL_COMPILE_STATUS, &okay);
        if (!okay) {
            char log[4096]{}; glGetShaderInfoLog(shader, sizeof(log), nullptr, log);
            throw std::runtime_error(log);
        }
        glAttachShader(program, shader);
    }
    const char *varyings[] = {"vWorldAmbientPrelight", "vWorldDirectionalPrelight", "vColor"};
    glTransformFeedbackVaryings(program, 3, varyings, GL_INTERLEAVED_ATTRIBS);
    glLinkProgram(program); GLint okay = GL_FALSE; glGetProgramiv(program, GL_LINK_STATUS, &okay);
    Require(okay, "Production Bay lighting program link failed"); glUseProgram(program);

    GLint uniforms = 0; glGetProgramiv(program, GL_ACTIVE_UNIFORMS, &uniforms);
    for (int i = 0; i < uniforms; ++i) {
        char name[256]{}; GLint count; GLenum type;
        glGetActiveUniform(program, i, sizeof(name), nullptr, &count, &type, name);
        if (type != GL_SAMPLER_2D && type != GL_SAMPLER_CUBE && type != GL_SAMPLER_2D_SHADOW) continue;
        std::vector<GLint> units(count, type == GL_SAMPLER_CUBE ? 1 : type == GL_SAMPLER_2D_SHADOW ? 2 : 0);
        glUniform1iv(glGetUniformLocation(program, name), count, units.data());
    }
    const std::array<std::pair<const char *, int>, 8> samplers{{
        {"uTexture",0},{"uEnvironmentTexture",1},{"uSpecularTexture",3},{"uCloudTexture",4},
        {"uFresnelTexture",5},{"uSelfIllumTexture",6},{"uTranslucentTexture",7},{"uParaSphereTexture",8}}};
    for (const auto &sampler : samplers) glUniform1i(glGetUniformLocation(program, sampler.first), sampler.second);
    std::vector<GLuint> textures;
    const auto texture = [&](int unit, GLenum target) {
        GLuint name; glGenTextures(1, &name); textures.push_back(name);
        glActiveTexture(GL_TEXTURE0 + unit); glBindTexture(target, name);
        glTexParameteri(target, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(target, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        for (auto axis : {GL_TEXTURE_WRAP_S, GL_TEXTURE_WRAP_T, GL_TEXTURE_WRAP_R})
            glTexParameteri(target, axis, GL_CLAMP_TO_EDGE);
    };
    for (int unit : {0,3,4,5,6,7}) {
        texture(unit, GL_TEXTURE_2D);
        const int width = unit == 5 ? 64 : 1;
        std::vector<float> pixels(width * 4, 0);
        if (unit == 0) pixels = {0.625f,0.5f,0.75f,0.75f};
        if (unit == 4) std::fill(pixels.begin(), pixels.end(), 0.5f);
        if (unit == 5) for (int x = 0; x < width; ++x)
            for (int c = 0; c < 4; ++c) pixels[x * 4 + c] = float(x + 1) / 64;
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, width, 1, 0, GL_RGBA, GL_FLOAT, pixels.data());
    }
    for (int unit : {1,8}) {
        texture(unit, GL_TEXTURE_CUBE_MAP);
        for (unsigned face = 0; face < 6; ++face) {
            std::array<float, 8 * 8 * 4> pixels{};
            if (unit == 1) for (unsigned y = 0; y < 8; ++y) for (unsigned x = 0; x < 8; ++x) {
                const auto offset = (y * 8 + x) * 4;
                pixels[offset] = float(face + 1) / 8;
                pixels[offset + 1] = float(x + 1) / 16;
                pixels[offset + 2] = float(y + 1) / 16;
                pixels[offset + 3] = 1;
            }
            glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + face, 0, GL_RGBA32F,
                    8, 8, 0, GL_RGBA, GL_FLOAT, pixels.data());
        }
    }
    GLuint vao = 0, feedback = 0, framebuffer = 0, color = 0;
    glGenVertexArrays(1, &vao); glBindVertexArray(vao);
    glGenBuffers(1, &feedback); glBindBuffer(GL_TRANSFORM_FEEDBACK_BUFFER, feedback);
    glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, feedback);
    glBufferData(GL_TRANSFORM_FEEDBACK_BUFFER, 10 * sizeof(float), nullptr, GL_STREAM_READ);
    glGenFramebuffers(1, &framebuffer); glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glGenRenderbuffers(1, &color); glBindRenderbuffer(GL_RENDERBUFFER, color);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA32F, 1, 1);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, color);
    Require(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE, "Bay lighting framebuffer");
    glViewport(0, 0, 1, 1);
    const std::array<float,16> identity{{1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1}};
    const std::array<float,9> rotation{{1,0,0, 0,1,0, 0,0,1}};
    std::array<float,16> projection{}; projection[14] = 0.5f; projection[15] = 1;
    glUniformMatrix4fv(glGetUniformLocation(program,"uModel"),1,GL_FALSE,identity.data());
    glUniformMatrix4fv(glGetUniformLocation(program,"uVisualProjection"),1,GL_FALSE,projection.data());
    glUniformMatrix3fv(glGetUniformLocation(program,"uBayVisualToWorld"),1,GL_FALSE,rotation.data());
    glUniform1i(glGetUniformLocation(program,"uNativeBayEye"),1);
    glVertexAttrib2f(3,0.5f,0.5f);
    // Static local lights are already in COLOR0. A live pixel-light binding
    // must not add them again when the generated stream is selected.
    glUniform1i(glGetUniformLocation(program,"uLocalLightCount"),1);
    glUniform4f(glGetUniformLocation(program,"uLocalLightPositionInvCosRange[0]"),0,0,0,1);
    glUniform4f(glGetUniformLocation(program,"uLocalLightColorInvRadius2[0]"),2,3,4,0.000001f);

    std::uint32_t vertexMax = 0, pixelMax = 0;
    unsigned vertexDifferences = 0, pixelDifferences = 0, negativeDifferences = 0;
    unsigned reported = 0;
    for (bool enabled : {true,false}) {
        glUniform1i(glGetUniformLocation(program,"uHasGeneratedPrelight"),enabled);
        for (const auto &fixture : fixtures) {
            std::array<float,26> input; std::memcpy(input.data(),fixture.input.data(),sizeof(input));
            glVertexAttrib3fv(0,input.data()); glVertexAttrib3fv(11,input.data());
            glVertexAttrib3fv(1,input.data()+4); glVertexAttrib4fv(2,input.data()+8);
            glVertexAttrib4fv(10,input.data()+12);
            glUniform3fv(glGetUniformLocation(program,"uSunColor"),1,input.data()+16);
            glUniform3fv(glGetUniformLocation(program,"uSunDirection"),1,input.data()+20);
            glUniform2fv(glGetUniformLocation(program,"uVertexPrelightScaleTrans"),1,input.data()+24);
            for (int mode : {31,32}) for (int packed : {0,1}) {
                glUniform1i(glGetUniformLocation(program,"uMaterialMode"),mode);
                glUniform1i(glGetUniformLocation(program,"uWorldSpacePrelight"),packed);
                glUniform1i(glGetUniformLocation(program,"uVisualProjectionCoordinates"),packed ? 2 : 1);
                glBeginTransformFeedback(GL_POINTS); glDrawArrays(GL_POINTS,0,1); glEndTransformFeedback();
                std::array<std::uint32_t,10> vertex{};
                glGetBufferSubData(GL_TRANSFORM_FEEDBACK_BUFFER,0,sizeof(vertex),vertex.data());
                std::array<std::uint32_t,4> pixel{};
                glReadPixels(0,0,1,1,GL_RGBA,GL_FLOAT,pixel.data());
                if (enabled) {
                    for (unsigned c = 0; c < 6; ++c) {
                        const auto distance = Ulps(vertex[c],fixture.vertex[c < 3 ? c : c + 1]);
                        if (distance > 4 && reported++ < 8)
                            std::cerr << "Prelight case " << (&fixture - fixtures.data())
                                      << " mode " << mode << " packed " << packed << " component " << c
                                      << " actual/native " << std::hex << vertex[c] << '/'
                                      << fixture.vertex[c < 3 ? c : c + 1] << std::dec << '\n';
                        vertexMax = std::max(vertexMax,distance); vertexDifferences += distance != 0;
                    }
                    Require(vertex[9] == 0x3f800000u, "Bay vertex alpha must be one");
                }
                for (unsigned c = 0; c < 4; ++c) {
                    const auto distance = Ulps(pixel[c],fixture.pixel[mode - 31][c]);
                    if (enabled) {pixelMax = std::max(pixelMax,distance); pixelDifferences += distance != 0;}
                    else negativeDifferences += distance > 4;
                }
            }
        }
    }
    Require(glGetError() == GL_NO_ERROR,"Production Bay prelight GL error");
    std::cout << fixtures.size() << " native prelight cases; vertex max ULP " << vertexMax
              << ", pixel max ULP " << pixelMax << ", differing components " << vertexDifferences
              << '/' << pixelDifferences << ", disabled-stream failures " << negativeDifferences << '\n';
    Require(vertexMax <= 4 && pixelMax <= 4, "Native Bay prelight exceeds four ULP");
    Require(negativeDifferences > 0, "Disabled generated prelight must fail original pixel endpoints");
    glDeleteTextures(static_cast<GLsizei>(textures.size()),textures.data());
    glDeleteBuffers(1,&feedback); glDeleteVertexArrays(1,&vao);
    glDeleteRenderbuffers(1,&color); glDeleteFramebuffers(1,&framebuffer);
    glDeleteProgram(program); for (auto shader : shaders) glDeleteShader(shader);
}

} // namespace

int main(int argc, char **argv) {
    EGLDisplay display = EGL_NO_DISPLAY; EGLContext context = EGL_NO_CONTEXT; int result = 0;
    try {
        Require(argc == 2 || argc == 6, "Renderer path and optional four original fixture files required");
        std::ifstream sourceFile(argv[1]); Require(sourceFile.good(), "Missing renderer source");
        const std::string source((std::istreambuf_iterator<char>(sourceFile)),{});
        std::vector<NativeBayPrelightFixture> fixtures(NativeBayPrelightFixtures.begin(),NativeBayPrelightFixtures.end());
        if (argc == 6) {
            std::ifstream input(argv[2],std::ios::binary), vertex(argv[3],std::ios::binary);
            std::ifstream pixel0(argv[4],std::ios::binary), pixel1(argv[5],std::ios::binary);
            Require(input.good() && vertex.good() && pixel0.good() && pixel1.good(), "Missing native lighting fixtures");
            fixtures.clear(); NativeBayPrelightFixture fixture;
            while (input.read(reinterpret_cast<char *>(fixture.input.data()),sizeof(fixture.input))) {
                Require(static_cast<bool>(vertex.read(reinterpret_cast<char *>(fixture.vertex.data()),sizeof(fixture.vertex))), "Truncated vertex outputs");
                Require(static_cast<bool>(pixel0.read(reinterpret_cast<char *>(fixture.pixel[0].data()),sizeof(fixture.pixel[0]))), "Truncated building outputs");
                Require(static_cast<bool>(pixel1.read(reinterpret_cast<char *>(fixture.pixel[1].data()),sizeof(fixture.pixel[1]))), "Truncated interior outputs");
                fixtures.push_back(fixture);
            }
            Require(input.eof() && input.gcount() == 0 && !fixtures.empty() &&
                    vertex.peek() == std::char_traits<char>::eof() &&
                    pixel0.peek() == std::char_traits<char>::eof() &&
                    pixel1.peek() == std::char_traits<char>::eof(), "Native lighting fixture extent mismatch");
        }
        display = eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA,EGL_DEFAULT_DISPLAY,nullptr);
        Require(eglInitialize(display,nullptr,nullptr) && eglBindAPI(EGL_OPENGL_API), "Bay prelight EGL init failed");
        const EGLint attributes[] = {EGL_CONTEXT_MAJOR_VERSION,3,EGL_CONTEXT_MINOR_VERSION,3,
            EGL_CONTEXT_OPENGL_PROFILE_MASK,EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT,EGL_NONE};
        context = eglCreateContext(display,EGL_NO_CONFIG_KHR,EGL_NO_CONTEXT,attributes);
        Require(context != EGL_NO_CONTEXT && eglMakeCurrent(display,EGL_NO_SURFACE,EGL_NO_SURFACE,context), "Bay prelight GL context failed");
        std::cout << "Renderer: " << glGetString(GL_RENDERER) << '\n';
        TestLighting(source,fixtures);
    } catch (const std::exception &error) {std::cerr << error.what() << '\n'; result = 1;}
    if (context != EGL_NO_CONTEXT) {
        eglMakeCurrent(display,EGL_NO_SURFACE,EGL_NO_SURFACE,EGL_NO_CONTEXT); eglDestroyContext(display,context);
    }
    if (display != EGL_NO_DISPLAY) eglTerminate(display);
    return result;
}
