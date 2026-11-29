#include <epoxy/gl.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>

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
#include <vector>

namespace {
using Vec4 = std::array<float, 4>;
using Image = std::array<Vec4, 256>;
void Require(bool value, const char *message) {
    if (!value) throw std::runtime_error(message);
}
std::string Read(const char *path) {
    std::ifstream file(path, std::ios::binary);
    Require(bool(file), "Missing shader input");
    return {std::istreambuf_iterator<char>(file), {}};
}
std::string Shader(const std::string &source, const char *name) {
    const auto marker = std::string("constexpr const char *") + name + " = R\"glsl(";
    const auto start = source.find(marker);
    Require(start != std::string::npos, "Production shader missing");
    const auto end = source.find(")glsl\";", start + marker.size());
    Require(end != std::string::npos, "Production shader unterminated");
    return source.substr(start + marker.size(), end - start - marker.size());
}
GLuint Program(const std::string &vertex, const std::string &pixel, bool reference) {
    const auto program = glCreateProgram();
    for (unsigned stage = 0; stage < 2; ++stage) {
        const char *text = (stage ? pixel : vertex).c_str();
        const auto shader = glCreateShader(stage ? GL_FRAGMENT_SHADER : GL_VERTEX_SHADER);
        glShaderSource(shader, 1, &text, nullptr); glCompileShader(shader);
        GLint okay = 0; glGetShaderiv(shader, GL_COMPILE_STATUS, &okay);
        if (!okay) {
            char log[4096]{}; glGetShaderInfoLog(shader, sizeof log, nullptr, log);
            throw std::runtime_error(log);
        }
        glAttachShader(program, shader); glDeleteShader(shader);
    }
    const char *native[] = {"fv_varying_8", "fv_varying_9"};
    const char *product[] = {"vWorldAmbientPrelight", "vWorldDirectionalPrelight", "vColor"};
    glTransformFeedbackVaryings(program, reference ? 2 : 3, reference ? native : product, GL_INTERLEAVED_ATTRIBS);
    glLinkProgram(program);
    GLint okay = 0; glGetProgramiv(program, GL_LINK_STATUS, &okay);
    if (!okay) {
        char log[4096]{}; glGetProgramInfoLog(program, sizeof log, nullptr, log);
        throw std::runtime_error(log);
    }
    return program;
}
unsigned Ulps(float a, float b) {
    Require(std::isfinite(a) && std::isfinite(b) && a >= 0 && b >= 0, "Invalid lighting result");
    if (a == b) return 0;
    std::uint32_t x, y; std::memcpy(&x, &a, 4); std::memcpy(&y, &b, 4);
    return std::max(x, y) - std::min(x, y);
}
const char *FixtureVertex = R"glsl(#version 330 core
#extension GL_ARB_separate_shader_objects : require
layout(location=0) in vec4 position;
layout(location=4) in vec4 ambient;
layout(location=5) in vec4 directional;
layout(location=8) out vec4 fv_varying_8;
layout(location=9) out vec4 fv_varying_9;
void main() { gl_Position=position; fv_varying_8=ambient; fv_varying_9=directional; }
)glsl";
const char *FixturePixel = R"glsl(#version 330 core
#extension GL_ARB_separate_shader_objects : require
#extension GL_ARB_gpu_shader5 : require
layout(location=9) in vec4 fv_varying_9;
uniform sampler2D diffuseMap, cloudMap;
out vec4 color;
void main() {
    vec4 diffuse=texture(diffuseMap,vec2(0));
    precise vec3 lit=diffuse.rgb*fv_varying_9.rgb;
    precise vec3 cloud=texture(cloudMap,vec2(0)).rgb*lit;
    color=vec4(cloud+cloud,diffuse.a);
}
)glsl";

void Test(const std::string &source, const std::array<std::string, 2> &nativeVertices,
        const std::string &nativePixel) {
    const bool original = !nativePixel.empty();
    const auto product = Program(Shader(source, "VertexShader"), Shader(source, "FragmentShader"), false);
    const std::array<GLuint, 2> references{
        Program(original ? nativeVertices[0] : FixtureVertex, original ? nativePixel : FixturePixel, true),
        Program(original ? nativeVertices[1] : FixtureVertex, original ? nativePixel : FixturePixel, true)};
    GLuint vao = 0, buffers[3]{}, framebuffer = 0, color = 0, textures[2]{};
    glGenVertexArrays(1, &vao); glBindVertexArray(vao); glGenBuffers(3, buffers);
    glBindBuffer(GL_TRANSFORM_FEEDBACK_BUFFER, buffers[1]);
    glBufferData(GL_TRANSFORM_FEEDBACK_BUFFER, 30 * sizeof(float), nullptr, GL_STREAM_READ);
    glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, buffers[1]);
    glGenFramebuffers(1, &framebuffer); glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glGenRenderbuffers(1, &color); glBindRenderbuffer(GL_RENDERBUFFER, color);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA32F, 16, 16);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, color);
    Require(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE, "Incomplete target");
    glViewport(0, 0, 16, 16);
    glDisable(GL_BLEND); glDisable(GL_DEPTH_TEST); glDisable(GL_CULL_FACE);
    glDisable(GL_DITHER); glDisable(GL_FRAMEBUFFER_SRGB);
    glUseProgram(product);
    GLint uniforms = 0; glGetProgramiv(product, GL_ACTIVE_UNIFORMS, &uniforms);
    for (int i = 0; i < uniforms; ++i) {
        char name[256]{}; GLint count; GLenum type;
        glGetActiveUniform(product, i, sizeof name, nullptr, &count, &type, name);
        if (type != GL_SAMPLER_2D && type != GL_SAMPLER_CUBE && type != GL_SAMPLER_2D_SHADOW) continue;
        std::vector<GLint> units(count, type == GL_SAMPLER_CUBE ? 1 : type == GL_SAMPLER_2D_SHADOW ? 2 : 0);
        glUniform1iv(glGetUniformLocation(product, name), count, units.data());
    }
    const auto location = [&](const char *name) { return glGetUniformLocation(product, name); };
    glUniform1i(location("uCloudTexture"), 3);
    glUniform1i(location("uAlphaCompare"), 6);
    glUniform1i(location("uMaterialMode"), 17);
    const std::array<float, 16> identity{1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    for (const auto name : {"uModel", "uViewProjection"})
        glUniformMatrix4fv(location(name), 1, GL_FALSE, identity.data());
    glUniform3f(location("uSunDirection"), 0, 1, 0);
    glUniform3f(location("uSunColor"), 0.875f, 0.625f, 0.25f);
    glGenTextures(2, textures);
    for (unsigned i = 0; i < 2; ++i) {
        glActiveTexture(GL_TEXTURE0 + (i ? 3 : 0)); glBindTexture(GL_TEXTURE_2D, textures[i]);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    }
    for (const auto reference : references) {
        glUseProgram(reference);
        glUniform1i(glGetUniformLocation(reference, original ? "fv_ps_sampler0" : "diffuseMap"), 0);
        glUniform1i(glGetUniformLocation(reference, original ? "fv_ps_sampler1" : "cloudMap"), 3);
        if (original) {
            const auto block = glGetUniformBlockIndex(reference, "fv_vs_constants0");
            Require(block != GL_INVALID_INDEX, "Native constant block missing");
            glUniformBlockBinding(reference, block, 0);
        }
    }
    glBindBuffer(GL_UNIFORM_BUFFER, buffers[2]);
    glBufferData(GL_UNIFORM_BUFFER, 8 * sizeof(Vec4), nullptr, GL_STREAM_DRAW);
    glBindBufferBase(GL_UNIFORM_BUFFER, 0, buffers[2]);
    struct Vertex { Vec4 position, normal, color, uv, ambient, directional, generated; };
    const auto bind = [&](bool reference, bool generated) {
        for (unsigned a = 0; a < 11; ++a) glDisableVertexAttribArray(a);
        const auto attribute = [&](unsigned location, unsigned field) {
            glEnableVertexAttribArray(location);
            glVertexAttribPointer(location, 4, GL_FLOAT, GL_FALSE, sizeof(Vertex),
                    reinterpret_cast<void *>(field * sizeof(Vec4)));
        };
        attribute(0, 0);
        if (reference && original) {
            attribute(1, generated ? 6 : 2); attribute(2, generated ? 2 : 3);
            if (generated) attribute(3, 3);
        } else {
            for (unsigned a = 1; a < 6; ++a) attribute(a, a);
            attribute(10, 6);
        }
    };
    constexpr std::array<Vec4, 3> positions{{{-1,-1,0.5f,1}, {3,-1,0.5f,1}, {-1,3,0.5f,1}}};
    std::uint64_t vertexWords = 0, pixelWords = 0, oldVertexDifferences = 0, oldPixelDifferences = 0;
    unsigned maximumUlp = 0;
    std::uint32_t state = 0x75bc1a29u;
    const auto random = [&]() { state = state * 1664525u + 1013904223u; return float(state >> 8u) / 16777216.0f; };
    forevervalidator::experimental::PhysicsSandboxRenderMaterial material;
    material.shaderPath = "Techno\\Media\\Shader\\TDiff PX2 Trans 2Sided PC3.Shader.Gbx";
    material.shaderPassesComplete = true;
    material.shaderPasses.resize(1);
    auto &pass = material.shaderPasses.front();
    pass.vertexProgram.classId = 0x09074000u;
    pass.pixelProgram.classId = 0x09077000u;
    pass.vertexProgram.sourcePath = "Techno\\Media\\Text\\VHLSL\\TexPos 2Sided PC3.VHlsl.Txt";
    pass.pixelProgram.sourcePath = "Techno\\Media\\Text\\PHLSL\\Diff X2 2Sided Trans PC3.PHlsl.Txt";
    pass.vertexProgram.source = "DGbxVGenCodePC3_Prelight_NoDot;";
    pass.pixelProgram.source = "qualification source";
    pass.vertexProgram.usesFileReference = pass.pixelProgram.usesFileReference = true;
    for (unsigned test = 0; test < (original ? 1024u : 256u); ++test) {
        material.shaderTransTreeMipEnabled = (test & 1u) != 0u;
        const bool qualified = foreverviewer::NativeWorldTwoSidedDiffusePrelightShader(material);
        Require(qualified, "NoDot source must ignore an undeclared TransTreeMip request");
        Vec4 ambient{}, twoSided{}, scale{random(), random() - 0.25f, 0, 0};
        for (unsigned c = 0; c < 3; ++c) {
            ambient[c] = random() * 1.25f; twoSided[c] = random() * 1.5f - 0.25f;
        }
        for (unsigned i = 0; i < 2; ++i) {
            glActiveTexture(GL_TEXTURE0 + (i ? 3 : 0));
            const Vec4 rgba{random(),random(),random(),random() * 0.75f + 0.25f};
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, 1, 1, 0, GL_RGBA, GL_FLOAT, rgba.data());
        }
        for (const bool generated : {false, true}) {
            std::array<Vertex, 3> vertices{};
            for (unsigned v = 0; v < 3; ++v) {
                auto &vertex = vertices[v]; vertex.position = positions[v];
                vertex.color[3] = random(); vertex.generated[3] = random() * 1.5f;
                for (unsigned c = 0; c < 3; ++c) {
                    vertex.normal[c] = random() * 4 - 2;
                    vertex.color[c] = random() * 2 - 0.25f;
                    vertex.generated[c] = random() * 2 - 0.25f;
                    const float a = generated ? vertex.generated[c] : ambient[c];
                    const float factor = generated ? std::clamp(std::fma(scale[0], vertex.color[c], scale[1]),
                            0.0f, 1.0f) * vertex.generated[3] : vertex.color[c];
                    vertex.ambient[c] = std::clamp(factor * a, 0.0f, 1.0f);
                    vertex.directional[c] = std::clamp(factor * std::clamp(a + twoSided[c], 0.0f, 1.0f), 0.0f, 1.0f);
                }
                vertex.ambient[3] = vertex.directional[3] = 1;
            }
            glBindBuffer(GL_ARRAY_BUFFER, buffers[0]);
            glBufferData(GL_ARRAY_BUFFER, sizeof vertices, vertices.data(), GL_STREAM_DRAW);
            std::array<Vec4, 8> constants{};
            for (unsigned row = 0; row < 4; ++row) constants[row][row] = 1;
            constants[6] = generated ? twoSided : ambient;
            constants[7] = generated ? scale : twoSided;
            glBindBuffer(GL_UNIFORM_BUFFER, buffers[2]);
            glBufferSubData(GL_UNIFORM_BUFFER, 0, sizeof constants, constants.data());
            bind(true, generated); glUseProgram(references[generated]);
            glBeginTransformFeedback(GL_TRIANGLES); glDrawArrays(GL_TRIANGLES, 0, 3); glEndTransformFeedback();
            std::array<float, 24> expected{};
            glGetBufferSubData(GL_TRANSFORM_FEEDBACK_BUFFER, 0, sizeof expected, expected.data());
            Image expectedPixels{}; glReadPixels(0, 0, 16, 16, GL_RGBA, GL_FLOAT, expectedPixels.data());
            Require(expectedPixels[0][3] >= 0.25f, "Reference triangle did not render");
            Require(glGetError() == GL_NO_ERROR, "Reference draw failed");
            bind(false, generated); glUseProgram(product);
            glUniform3fv(location("uAmbientColor"), 1, ambient.data());
            glUniform3fv(location("uDoubleSidedLightColor"), 1, twoSided.data());
            glUniform2fv(location("uVertexPrelightScaleTrans"), 1, scale.data());
            glUniform1i(location("uHasGeneratedPrelight"), generated);
            for (const bool enabled : {true, false}) {
                glUniform1i(location("uNativeTwoSidedDiffusePrelight"), enabled && qualified);
                glBeginTransformFeedback(GL_TRIANGLES); glDrawArrays(GL_TRIANGLES, 0, 3); glEndTransformFeedback();
                std::array<float, 30> actual{};
                glGetBufferSubData(GL_TRANSFORM_FEEDBACK_BUFFER, 0, sizeof actual, actual.data());
                for (unsigned v = 0; v < 3; ++v) for (unsigned c = 0; c < 7; ++c) {
                    const float a = actual[v*10 + (c == 6 ? 9 : c)];
                    const float e = expected[v*8 + (c == 6 ? 3 : c + (c >= 3))];
                    if (enabled) {
                        if (a != e) std::cerr << "case " << test << " generated " << generated << " vertex " << v
                                << " component " << c << " actual " << a << " expected " << e << '\n';
                        Require(a == e, "Two-sided vertex output differs"); ++vertexWords;
                    } else oldVertexDifferences += a != e;
                }
                Image pixels{}; glReadPixels(0, 0, 16, 16, GL_RGBA, GL_FLOAT, pixels.data());
                for (unsigned p = 0; p < pixels.size(); ++p) for (unsigned c = 0; c < 4; ++c) {
                    if (enabled) {
                        const auto distance = Ulps(pixels[p][c], expectedPixels[p][c]);
                        maximumUlp = std::max(maximumUlp, distance);
                        Require(distance <= 4, "Two-sided diffuse pixel differs"); ++pixelWords;
                    } else oldPixelDifferences += pixels[p][c] != expectedPixels[p][c];
                }
            }
        }
    }
    std::cout << vertexWords << " exact vertex words; " << pixelWords << " pixel words, max " << maximumUlp
              << " ULP; prior differences " << oldVertexDifferences << " vertex, " << oldPixelDifferences << " pixel\n";
    Require(oldVertexDifferences > 1000 && oldPixelDifferences > 1000, "Negative controls did not discriminate");
    Require(glGetError() == GL_NO_ERROR, "Two-sided prelight GL error");
    glDeleteTextures(2, textures); glDeleteBuffers(3, buffers); glDeleteVertexArrays(1, &vao);
    glDeleteRenderbuffers(1, &color); glDeleteFramebuffers(1, &framebuffer); glDeleteProgram(product);
    for (const auto reference : references) glDeleteProgram(reference);
}
} // namespace

int main(int argc, char **argv) {
    EGLDisplay display = EGL_NO_DISPLAY;
    EGLContext context = EGL_NO_CONTEXT;
    int result = 0;
    try {
        Require(argc == 2 || argc == 5, "Expected renderer source and optional original base/generated/pixel GLSL");
        display = eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
        Require(eglInitialize(display, nullptr, nullptr) && eglBindAPI(EGL_OPENGL_API), "EGL initialization failed");
        const EGLint attributes[]{EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 3,
                EGL_CONTEXT_OPENGL_PROFILE_MASK, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT, EGL_NONE};
        context = eglCreateContext(display, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, attributes);
        Require(context != EGL_NO_CONTEXT && eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context),
                "EGL context failed");
        std::cout << "Renderer: " << glGetString(GL_RENDERER) << '\n';
        Test(Read(argv[1]), argc == 5 ? std::array<std::string, 2>{Read(argv[2]),Read(argv[3])}
                : std::array<std::string, 2>{}, argc == 5 ? Read(argv[4]) : "");
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n'; result = 1;
    }
    if (context != EGL_NO_CONTEXT) {
        eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        eglDestroyContext(display, context);
    }
    if (display != EGL_NO_DISPLAY) eglTerminate(display);
    return result;
}
