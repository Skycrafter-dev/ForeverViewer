#include <epoxy/gl.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>

#include "native_world_pixel_specular_fixtures.h"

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
    std::array<GLuint, 2> shaders{};
    for (unsigned i = 0; i < 2; ++i) {
        const auto &code = i ? pixel : vertex;
        const char *text = code.c_str();
        shaders[i] = glCreateShader(i ? GL_FRAGMENT_SHADER : GL_VERTEX_SHADER);
        glShaderSource(shaders[i], 1, &text, nullptr); glCompileShader(shaders[i]);
        GLint okay = 0; glGetShaderiv(shaders[i], GL_COMPILE_STATUS, &okay);
        if (!okay) {
            char log[4096]{}; glGetShaderInfoLog(shaders[i], sizeof log, nullptr, log);
            throw std::runtime_error(log);
        }
        glAttachShader(program, shaders[i]);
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
    for (const auto shader : shaders) glDeleteShader(shader);
    return program;
}
unsigned Ulps(float a, float b) {
    Require(std::isfinite(a) && std::isfinite(b), "Nonfinite lighting result");
    if (a == b) return 0;
    Require(a >= 0 && b >= 0, "Negative lighting result");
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
layout(location=8) in vec4 fv_varying_8;
layout(location=9) in vec4 fv_varying_9;
uniform int mode;
uniform sampler2D diffuseMap, cloudMap;
out vec4 color;
void main() {
    vec4 diffuse=texture(diffuseMap,vec2(0));
    precise vec3 lit=diffuse.rgb*fv_varying_9.rgb;
    precise vec3 cloud=texture(cloudMap,vec2(0)).rgb*lit;
    color=vec4(cloud+cloud,mode!=16?diffuse.a*fv_varying_8.a:0.0);
}
)glsl";

bool Test(const std::string &source, const std::string &nativeVertex,
        const std::array<std::string, 2> &nativePixels, bool generated, bool normY = false) {
    const auto product = Program(Shader(source, "VertexShader"), Shader(source, "FragmentShader"), false);
    const std::array<GLuint, 2> references{
        Program(nativeVertex.empty() ? FixtureVertex : nativeVertex,
                nativePixels[0].empty() ? FixturePixel : nativePixels[0], true),
        Program(nativeVertex.empty() ? FixtureVertex : nativeVertex,
                nativePixels[1].empty() ? FixturePixel : nativePixels[1], true)};
    GLuint vao = 0, buffers[3]{}, framebuffer = 0, color = 0;
    glGenVertexArrays(1, &vao); glBindVertexArray(vao);
    glGenBuffers(3, buffers);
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
    glUniform1i(glGetUniformLocation(product, "uCloudTexture"), 3);
    glUniform1i(glGetUniformLocation(product, "uAlphaCompare"), 6);
    const std::array<float, 16> identity{1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    const std::array<float, 16> tilted{1,0,0,0, 0,0,1,0, 0,-1,0,0, 0,0,0,1};
    const std::array<float, 16> inverseTilt{1,0,0,0, 0,0,-1,0, 0,1,0,0, 0,0,0,1};
    glUniformMatrix4fv(glGetUniformLocation(product, "uModel"), 1, GL_FALSE,
            (normY ? tilted : identity).data());
    glUniformMatrix4fv(glGetUniformLocation(product, "uViewProjection"), 1, GL_FALSE,
            (normY ? inverseTilt : identity).data());
    GLuint textures[2]{}; glGenTextures(2, textures);
    for (unsigned i = 0; i < 2; ++i) {
        glActiveTexture(GL_TEXTURE0 + (i ? 3 : 0)); glBindTexture(GL_TEXTURE_2D, textures[i]);
        const Vec4 rgba = i ? Vec4{0.5f,0.5f,0.5f,0.5f} : Vec4{0.75f,0.625f,0.5f,0.25f};
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, 1, 1, 0, GL_RGBA, GL_FLOAT, rgba.data());
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    }
    if (!nativeVertex.empty()) {
        for (const auto reference : references) {
            const auto block = glGetUniformBlockIndex(reference, "fv_vs_constants0");
            Require(block != GL_INVALID_INDEX, "Native constant block missing");
            glUniformBlockBinding(reference, block, 0);
            glUseProgram(reference);
            glUniform1i(glGetUniformLocation(reference, "fv_ps_sampler0"), 0);
            glUniform1i(glGetUniformLocation(reference, "fv_ps_sampler1"), 3);
        }
        glBindBuffer(GL_UNIFORM_BUFFER, buffers[2]);
        glBufferData(GL_UNIFORM_BUFFER, 10 * sizeof(Vec4), nullptr, GL_STREAM_DRAW);
        glBindBufferBase(GL_UNIFORM_BUFFER, 0, buffers[2]);
    }
    for (const auto reference : references) {
        glUseProgram(reference);
        glUniform1i(glGetUniformLocation(reference, "diffuseMap"), 0);
        glUniform1i(glGetUniformLocation(reference, "cloudMap"), 3);
    }
    struct Vertex { Vec4 position, normal, color, uv, ambient, directional, prelight; };
    constexpr std::array<Vec4, 3> positions{{{-1,-1,0.5f,1}, {3,-1,0.5f,1}, {-1,3,0.5f,1}}};
    std::uint64_t vertexWords = 0, pixelWords = 0, oldPixelDifferences = 0, oldAlphaDifferences = 0;
    std::uint64_t vertexDifferences = 0, pixelDifferences = 0, oldVertexDifferences = 0;
    unsigned maximumUlp = 0, maximumVertexUlp = 0;
    std::uint64_t nativeDirectionVertices = 0, nativeDirectionVertexDifferences = 0;
    std::uint64_t nativeDirectionPixels = 0, nativeDirectionPixelDifferences = 0;
    unsigned nativeDirectionVertexUlp = 0, nativeDirectionPixelUlp = 0;
    std::uint64_t fadeWords = 0;
    const auto location = [&](const char *name) { return glGetUniformLocation(product, name); };
    std::uint32_t randomState = 0x75bc1a29u;
    const auto random = [&]() {
        randomState = randomState * 1664525u + 1013904223u;
        return float(randomState >> 8u) / 16777216.0f;
    };
    // The standalone fixtures use exact axis directions. The optional original
    // program also checks oblique lights and full-mantissa inputs independently.
    for (unsigned test = 0; test < (nativeVertex.empty() ? 256u : 1024u); ++test) {
        Vec4 ambient{float(test % 7) / 16, float(test % 11) / 16, float(test % 13) / 16, 0};
        Vec4 sun{float(test % 5 + 1) / 8, float(test % 9 + 1) / 8, float(test % 3 + 1) / 4, 0};
        Vec4 direction{}; direction[test % 3] = test & 1 ? -1.0f : 1.0f;
        const float minimum = test < 128 ? float(test % 9) / 8 : random();
        const float maximum = test < 128 ? float(test % 5) / 4 : random();
        const std::array<float, 2> scaleTrans{maximum - minimum, minimum};
        if (test >= 128) for (unsigned c = 0; c < 3; ++c) {
            ambient[c] = random(); sun[c] = random() * 1.25f;
            if (test >= 256) direction[c] = random() * 2 - 1;
        }
        // Half the oblique cases use original CPU producer outputs, not
        // arbitrary shader constants. The other half stress the raw contract.
        const bool nativeDirection = test >= 256 && (test & 1u) != 0u;
        if (nativeDirection) {
            const auto &fixture = NativePixelSpecularContexts[(test / 2) % std::size(NativePixelSpecularContexts)];
            std::copy_n(fixture.expected, 3, direction.begin());
        }
        std::array<Vertex, 3> vertices{};
        for (unsigned v = 0; v < 3; ++v) {
            auto &vertex = vertices[v]; vertex.position = positions[v];
            vertex.color[3] = float((test + v) % 7) / 8;
            vertex.prelight[3] = float((test + v * 3) % 9) / 8;
            if (test >= 128) vertex.prelight[3] = random();
            for (unsigned c = 0; c < 3; ++c) {
                vertex.normal[c] = float(int((test * 3 + v * 19 + c * 7) % 65) - 32) / 16;
                vertex.color[c] = float(int((test * 7 + v * 11 + c * 3) % 33) - 4) / 16;
                vertex.prelight[c] = float((test * 11 + v * 5 + c * 7) % 17) / 16;
                if (test >= 128) {
                    vertex.normal[c] = random() * 4 - 2;
                    vertex.color[c] = random() * 2 - 0.25f;
                    vertex.prelight[c] = random();
                }
            }
            const float dot = normY ? std::max(-direction[1], 0.0f)
                    : std::max(-vertex.normal[test % 3] * direction[test % 3], 0.0f);
            for (unsigned c = 0; c < 3; ++c) {
                const float base = generated ? vertex.prelight[c] : ambient[c];
                const float light = std::clamp(std::fma(sun[c], dot, base), 0.0f, 1.0f);
                const float factor = generated ? std::clamp(std::fma(scaleTrans[0], vertex.color[c],
                        scaleTrans[1]), 0.0f, 1.0f) * vertex.prelight[3] : vertex.color[c];
                vertex.ambient[c] = std::clamp(factor * base, 0.0f, 1.0f);
                vertex.directional[c] = std::clamp(factor * light, 0.0f, 1.0f);
            }
            vertex.ambient[3] = vertex.directional[3] = 1;
        }
        glBindBuffer(GL_ARRAY_BUFFER, buffers[0]);
        glBufferData(GL_ARRAY_BUFFER, sizeof vertices, vertices.data(), GL_STREAM_DRAW);
        const auto attributes = [&](bool reference) {
            for (unsigned a = 0; a < 6; ++a) {
                unsigned field = a;
                if (reference && !nativeVertex.empty()) {
                    if (normY) {
                        if (a == 1) field = generated ? 6 : 2;
                        if (a == 2) field = generated ? 2 : 3;
                        if (a == 3) field = 3;
                    } else if (generated) {
                        if (a == 2) field = 6;
                        if (a == 3) field = 2;
                        if (a == 4) field = 3;
                    }
                }
                glEnableVertexAttribArray(a);
                glVertexAttribPointer(a, 4, GL_FLOAT, GL_FALSE, sizeof(Vertex),
                        reinterpret_cast<void *>(field * sizeof(Vec4)));
            }
            glEnableVertexAttribArray(10);
            glVertexAttribPointer(10, 4, GL_FLOAT, GL_FALSE, sizeof(Vertex),
                    reinterpret_cast<void *>(6 * sizeof(Vec4)));
        };
        Vec4 diffuse{0.75f,0.625f,0.5f,0.25f}, clouds{0.5f,0.5f,0.5f,0.5f};
        if (test >= 128) for (unsigned c = 0; c < 3; ++c) {
            diffuse[c] = random() * 1.25f; clouds[c] = random();
        }
        for (unsigned i = 0; i < 2; ++i) {
            glActiveTexture(GL_TEXTURE0 + (i ? 3 : 0));
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 1, 1, GL_RGBA, GL_FLOAT,
                    (i ? clouds : diffuse).data());
        }
        if (!nativeVertex.empty()) {
            std::array<Vec4, 10> constants{};
            for (unsigned row = 0; row < 4; ++row) constants[row][row] = 1;
            if (generated) {
                constants[6] = sun; constants[7] = direction;
                constants[9] = {scaleTrans[0], scaleTrans[1], 0, 0};
            } else {
                constants[6] = ambient; constants[7] = sun; constants[8] = direction;
            }
            glBindBuffer(GL_UNIFORM_BUFFER, buffers[2]);
            glBufferSubData(GL_UNIFORM_BUFFER, 0, sizeof constants, constants.data());
        }
        glUseProgram(product);
        glUniform3fv(location("uAmbientColor"), 1, ambient.data());
        glUniform3fv(location("uSunColor"), 1, sun.data());
        glUniform3fv(location("uSpecularLightDirectionVisual"), 1, direction.data());
        glUniform3f(location("uSunDirection"), -direction[0],
                normY ? direction[2] : -direction[1], normY ? -direction[1] : -direction[2]);
        glUniform1i(location("uHasGeneratedPrelight"), generated);
        // Identity-packed NormY has no normal input. Its native light
        // context and generated colors use the same +Y program contract.
        glUniform1i(location("uWorldSpaceSpecular"), normY && (test & 1u));
        glUniform1i(location("uWorldSpacePrelight"), normY && (test & 1u));
        glUniform2fv(location("uVertexPrelightScaleTrans"), 1, scaleTrans.data());
        glUniform1i(location("uNativeBaseDiffusePrelight"), 1);
        for (int variant : {16, 17}) {
            if (normY && variant == 16) continue;
            const int mode = normY ? 38 : variant;
            const auto reference = references[variant - 16];
            constexpr Vec4 clear{-100,-100,-100,-100};
            glUseProgram(reference); glUniform1i(glGetUniformLocation(reference, "mode"), mode);
            attributes(true);
            glClearBufferfv(GL_COLOR, 0, clear.data());
            glBeginTransformFeedback(GL_TRIANGLES); glDrawArrays(GL_TRIANGLES, 0, 3); glEndTransformFeedback();
            std::array<float, 24> expected{};
            glGetBufferSubData(GL_TRANSFORM_FEEDBACK_BUFFER, 0, sizeof expected, expected.data());
            Image expectedPixels{}; glReadPixels(0, 0, 16, 16, GL_RGBA, GL_FLOAT, expectedPixels.data());
            Require(glGetError() == GL_NO_ERROR, "Reference draw failed");
            if (mode != 16) Require(expectedPixels[0][3] == 0.25f, "Reference triangle did not render");
            glUseProgram(product); glUniform1i(location("uMaterialMode"), mode);
            glUniform1i(location("uNativeBaseDiffusePrelight"), 1);
            attributes(false);
            glClearBufferfv(GL_COLOR, 0, clear.data());
            glBeginTransformFeedback(GL_TRIANGLES); glDrawArrays(GL_TRIANGLES, 0, 3); glEndTransformFeedback();
            std::array<float, 30> actual{};
            glGetBufferSubData(GL_TRANSFORM_FEEDBACK_BUFFER, 0, sizeof actual, actual.data());
            for (unsigned v = 0; v < 3; ++v) {
                for (unsigned c = 0; c < 6; ++c) {
                    const auto difference = Ulps(actual[v * 10 + c], expected[v * 8 + c + (c >= 3)]);
                    vertexDifferences += difference != 0;
                    maximumVertexUlp = std::max(maximumVertexUlp, difference);
                    if (nativeDirection) {
                        ++nativeDirectionVertices;
                        nativeDirectionVertexDifferences += difference != 0;
                        nativeDirectionVertexUlp = std::max(nativeDirectionVertexUlp, difference);
                    }
                    ++vertexWords;
                }
                vertexDifferences += actual[v * 10 + 9] != expected[v * 8 + 3];
                ++vertexWords;
            }
            Image actualPixels{}; glReadPixels(0, 0, 16, 16, GL_RGBA, GL_FLOAT, actualPixels.data());
            Require(glGetError() == GL_NO_ERROR, "Production draw failed");
            for (unsigned p = 0; p < actualPixels.size(); ++p) for (unsigned c = 0; c < 4; ++c) {
                const auto distance = Ulps(actualPixels[p][c], expectedPixels[p][c]);
                maximumUlp = std::max(maximumUlp, distance);
                pixelDifferences += distance != 0;
                if (nativeDirection) {
                    ++nativeDirectionPixels;
                    nativeDirectionPixelDifferences += distance != 0;
                    nativeDirectionPixelUlp = std::max(nativeDirectionPixelUlp, distance);
                }
                ++pixelWords;
            }
            glUniform1i(location("uNativeBaseDiffusePrelight"), 0);
            glClearBufferfv(GL_COLOR, 0, clear.data());
            glBeginTransformFeedback(GL_TRIANGLES); glDrawArrays(GL_TRIANGLES, 0, 3); glEndTransformFeedback();
            glGetBufferSubData(GL_TRANSFORM_FEEDBACK_BUFFER, 0, sizeof actual, actual.data());
            for (unsigned v = 0; v < 3; ++v) for (unsigned c = 0; c < 6; ++c)
                oldVertexDifferences += actual[v * 10 + c] != expected[v * 8 + c + (c >= 3)];
            glReadPixels(0, 0, 16, 16, GL_RGBA, GL_FLOAT, actualPixels.data());
            for (unsigned p = 0; p < actualPixels.size(); ++p) for (unsigned c = 0; c < 4; ++c) {
                const bool different = actualPixels[p][c] != expectedPixels[p][c];
                oldPixelDifferences += different;
                if (c == 3) oldAlphaDifferences += different;
            }
            if (normY) {
                // Original RACE shader 7159 replaces both COLOR alphas and
                // the D3D COLOR output clamps before interpolation.
                const float alpha = (int(test % 33) - 8) / 16.0f;
                glUniform1i(location("uNativeBaseDiffusePrelight"), 1);
                glUniform1i(location("uUseTransTreeMip"), 1);
                glUniform1f(location("uTransTreeMipAlpha"), alpha);
                glBeginTransformFeedback(GL_TRIANGLES); glDrawArrays(GL_TRIANGLES, 0, 3); glEndTransformFeedback();
                glGetBufferSubData(GL_TRANSFORM_FEEDBACK_BUFFER, 0, sizeof actual, actual.data());
                for (unsigned v = 0; v < 3; ++v) {
                    Require(actual[v * 10 + 9] == std::clamp(alpha, 0.0f, 1.0f), "Native NormY fade alpha lost");
                    ++fadeWords;
                }
                glUniform1i(location("uUseTransTreeMip"), 0);
            }
        }
    }
    std::cout << (normY ? "NormY " : "") << (generated ? "Generated" : "Base") << ": " << vertexWords << " vertex words, "
              << vertexDifferences << " differences, max " << maximumVertexUlp << " ULP; "
              << pixelWords << " pixel words, " << pixelDifferences << " differences, max "
              << maximumUlp << " ULP; unqualified fallback differences " << oldVertexDifferences << " vertex, "
              << oldPixelDifferences << " pixel including " << oldAlphaDifferences << " alpha\n";
    if (nativeDirectionVertices)
        std::cout << "Native direction " << (normY ? "NormY " : "") << (generated ? "Generated" : "Base") << ": "
                  << nativeDirectionVertices << " RGB vertex words, " << nativeDirectionVertexDifferences
                  << " differences, max " << nativeDirectionVertexUlp << " ULP; " << nativeDirectionPixels
                  << " pixel words, " << nativeDirectionPixelDifferences << " differences, max "
                  << nativeDirectionPixelUlp << " ULP\n";
    if (fadeWords) std::cout << "NormY " << (generated ? "generated" : "base") << " fade: " << fadeWords << " exact alpha words\n";
    Require(oldPixelDifferences > 1000 && (generated || oldAlphaDifferences > 1000),
            "Negative controls did not discriminate");
    Require(glGetError() == GL_NO_ERROR, "Diffuse prelight GL error");
    glDeleteTextures(2, textures); glDeleteBuffers(3, buffers); glDeleteVertexArrays(1, &vao);
    glDeleteRenderbuffers(1, &color); glDeleteFramebuffers(1, &framebuffer);
    glDeleteProgram(product);
    for (const auto reference : references) glDeleteProgram(reference);
    return vertexDifferences == 0 && pixelDifferences == 0;
}

bool TestShadowConsumer(const std::string &source, const std::array<std::string, 3> &nativePixels) {
    const auto fragment = Shader(source, "FragmentShader");
    std::string vertex = "#version 330 core\nuniform vec4 inputAmbient, inputDirectional;\n";
    std::string initialize;
    const std::regex inputs(R"(\bin (float|vec[234]) (v\w+);)");
    for (auto it = std::sregex_iterator(fragment.begin(), fragment.end(), inputs);
            it != std::sregex_iterator(); ++it) {
        const auto type = (*it)[1].str(), name = (*it)[2].str();
        vertex += "out " + type + " " + name + ";\n";
        initialize += name + "=" + type + "(0);\n";
    }
    vertex += "void main(){\n" + initialize + R"glsl(
    vec2 p=gl_VertexID==0?vec2(-1,-1):gl_VertexID==1?vec2(3,-1):vec2(-1,3);
    gl_Position=vec4(p,0,1);
    vWorldNormal=vec3(0,1,0);
    vWorldAmbientPrelight=inputAmbient.rgb;
    vWorldDirectionalPrelight=inputDirectional.rgb;
    vColor=inputAmbient;
})glsl";
    const char *referenceVertex = R"glsl(#version 330 core
#extension GL_ARB_separate_shader_objects : require
uniform vec4 inputAmbient, inputDirectional;
uniform vec4 shadowCoordinate;
layout(location=0) out vec4 fv_varying_0;
layout(location=1) out vec4 fv_varying_1;
layout(location=2) out vec4 fv_varying_2;
layout(location=8) out vec4 fv_varying_8;
layout(location=9) out vec4 fv_varying_9;
void main(){
    vec2 p=gl_VertexID==0?vec2(-1,-1):gl_VertexID==1?vec2(3,-1):vec2(-1,3);
    gl_Position=vec4(p,0,1);
    fv_varying_0=fv_varying_1=vec4(0,0,0,1);
    fv_varying_2=shadowCoordinate;
    fv_varying_8=inputAmbient; fv_varying_9=inputDirectional;
})glsl";
    const char *referencePixel = R"glsl(#version 330 core
#extension GL_ARB_separate_shader_objects : require
#extension GL_ARB_gpu_shader5 : require
layout(location=2) in vec4 fv_varying_2;
layout(location=8) in vec4 fv_varying_8;
layout(location=9) in vec4 fv_varying_9;
uniform sampler2D fv_ps_sampler0, fv_ps_sampler1, fv_ps_sampler2;
uniform int mode;
out vec4 color;
void main(){
    vec4 diffuse=texture(fv_ps_sampler0,vec2(0));
    float visibility=texture(fv_ps_sampler2,fv_varying_2.xy).r;
    float shadow=clamp(fma(visibility,0.85,0.15),0.0,1.0);
    precise vec3 delta=fv_varying_9.rgb-fv_varying_8.rgb;
    vec3 light=fma(delta,vec3(shadow),fv_varying_8.rgb);
    precise vec3 lit=diffuse.rgb*light;
    precise vec3 cloud=texture(fv_ps_sampler1,vec2(0)).rgb*lit;
    color=vec4(cloud+cloud,mode==16?0.0:diffuse.a*fv_varying_8.a);
})glsl";
    const auto product = Program(vertex, fragment, false);
    std::array<GLuint, 3> references{};
    for (unsigned i = 0; i < references.size(); ++i)
        references[i] = Program(referenceVertex, nativePixels[i].empty() ? referencePixel : nativePixels[i], true);
    GLuint vao = 0, framebuffer = 0, color = 0, textures[4]{};
    glGenVertexArrays(1, &vao); glBindVertexArray(vao);
    glGenFramebuffers(1, &framebuffer); glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glGenRenderbuffers(1, &color); glBindRenderbuffer(GL_RENDERBUFFER, color);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA32F, 16, 16);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, color);
    Require(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE, "Incomplete shadow target");
    glViewport(0, 0, 16, 16);
    glDisable(GL_BLEND); glDisable(GL_DEPTH_TEST); glDisable(GL_CULL_FACE);
    glDisable(GL_DITHER); glDisable(GL_FRAMEBUFFER_SRGB);
    glUseProgram(product);
    GLint uniforms = 0; glGetProgramiv(product, GL_ACTIVE_UNIFORMS, &uniforms);
    for (int i = 0; i < uniforms; ++i) {
        char name[256]{}; GLint count; GLenum type;
        glGetActiveUniform(product, i, sizeof name, nullptr, &count, &type, name);
        if (type != GL_SAMPLER_2D && type != GL_SAMPLER_CUBE && type != GL_SAMPLER_2D_SHADOW) continue;
        const std::vector<GLint> units(count, type == GL_SAMPLER_CUBE ? 1 : type == GL_SAMPLER_2D_SHADOW ? 2 : 0);
        glUniform1iv(glGetUniformLocation(product, name), count, units.data());
    }
    glUniform1i(glGetUniformLocation(product, "uCloudTexture"), 3);
    glUniform1i(glGetUniformLocation(product, "uAlphaCompare"), 6);
    glUniform1i(glGetUniformLocation(product, "uReceivesShadows"), 1);
    glUniform1i(glGetUniformLocation(product, "uShadowFirstSplit"), 5);
    glUniform3f(glGetUniformLocation(product, "uSunDirection"), 0, 1, 0);
    glGenTextures(4, textures);
    const std::array<unsigned, 4> units{0, 3, 2, 4};
    for (unsigned i = 0; i < 4; ++i) {
        glActiveTexture(GL_TEXTURE0 + units[i]); glBindTexture(GL_TEXTURE_2D, textures[i]);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, i >= 2 ? GL_LINEAR : GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, i >= 2 ? GL_LINEAR : GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        if (i == 2) {
            const std::array<std::uint16_t, 2> depths{0, 65535};
            glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT16, 2, 1, 0, GL_DEPTH_COMPONENT, GL_UNSIGNED_SHORT, depths.data());
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);
        } else if (i == 3) {
            // Isolate consumer arithmetic from native BGRA8 target/filter
            // quantization, which is a separate deferred-pipeline contract.
            const std::array<float, 8> shadow{0,0,0,1, 1,1,1,1};
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, 2, 1, 0, GL_RGBA, GL_FLOAT, shadow.data());
        } else glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, 1, 1, 0, GL_RGBA, GL_FLOAT, nullptr);
    }
    for (const auto reference : references) {
        glUseProgram(reference);
        glUniform1i(glGetUniformLocation(reference, "fv_ps_sampler0"), 0);
        glUniform1i(glGetUniformLocation(reference, "fv_ps_sampler1"), 3);
        glUniform1i(glGetUniformLocation(reference, "fv_ps_sampler2"), 4);
    }
    std::uint32_t randomState = 0x749acd82;
    const auto random = [&]() {
        randomState = randomState * 1664525u + 1013904223u;
        return float(randomState >> 8u) / 16777216.0f;
    };
    bool matches = true;
    for (unsigned family = 0; family < 4; ++family) {
        const int mode = family == 0 ? 16 : family == 2 ? 38 : 17;
        const auto reference = references[family == 0 ? 0 : family == 3 ? 2 : 1];
        std::uint64_t words = 0, differences = 0;
        unsigned maximumUlp = 0;
        for (unsigned test = 0; test < 1024; ++test) {
            Vec4 ambient{}, directional{}, diffuse{}, clouds{};
            for (unsigned c = 0; c < 4; ++c) {
                ambient[c] = random();
                directional[c] = test & 1 ? random() : ambient[c] + (1 - ambient[c]) * random();
                diffuse[c] = random(); clouds[c] = random();
            }
            // Ordinary/NoDot vertex programs force alpha one. NormY may fade.
            if (family != 2) ambient[3] = 1;
            const float visibility = float(test % 257) / 256;
            const std::array<Vec4, 2> texels{diffuse, clouds};
            for (unsigned i = 0; i < 2; ++i) {
                glActiveTexture(GL_TEXTURE0 + units[i]);
                glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 1, 1, GL_RGBA, GL_FLOAT, texels[i].data());
            }
            // The two D16 comparisons are zero/one. Their exact binary
            // bilinear weight equals the full-precision reference input here.
            std::array<float, 16> matrix{};
            matrix[12] = 0.25f + visibility * 0.5f; matrix[13] = matrix[14] = 0.5f; matrix[15] = 1;
            glUseProgram(product);
            glUniformMatrix4fv(glGetUniformLocation(product, "uLightViewProjections[0]"), 1, GL_FALSE, matrix.data());
            glUniform1i(glGetUniformLocation(product, "uMaterialMode"), mode);
            glUniform1i(glGetUniformLocation(product, "uNativeBaseDiffusePrelight"), family != 3);
            glUniform1i(glGetUniformLocation(product, "uNativeTwoSidedDiffusePrelight"), family == 3);
            const auto draw = [&](GLuint program) {
                glUseProgram(program);
                glUniform1i(glGetUniformLocation(program, "mode"), mode);
                glUniform4fv(glGetUniformLocation(program, "inputAmbient"), 1, ambient.data());
                glUniform4fv(glGetUniformLocation(program, "inputDirectional"), 1, directional.data());
                glUniform4f(glGetUniformLocation(program, "shadowCoordinate"), matrix[12], matrix[13], 0, 1);
                constexpr Vec4 clear{-100,-100,-100,-100}; glClearBufferfv(GL_COLOR, 0, clear.data());
                glDrawArrays(GL_TRIANGLES, 0, 3);
                Image pixels{}; glReadPixels(0, 0, 16, 16, GL_RGBA, GL_FLOAT, pixels.data());
                Require(glGetError() == GL_NO_ERROR, "Shadow consumer draw failed");
                Require(pixels[0][0] >= 0, "Shadow consumer triangle missing");
                return pixels;
            };
            const auto expected = draw(reference), actual = draw(product);
            for (unsigned p = 0; p < expected.size(); ++p) for (unsigned c = 0; c < 4; ++c) {
                const auto distance = Ulps(expected[p][c], actual[p][c]);
                ++words; differences += distance != 0; maximumUlp = std::max(maximumUlp, distance);
            }
        }
        std::cout << "Shadow family " << family << ": " << words << " pixel words, "
                  << differences << " differences, max " << maximumUlp << " ULP\n";
        matches = matches && differences == 0;
    }
    glDeleteTextures(4, textures); glDeleteRenderbuffers(1, &color); glDeleteFramebuffers(1, &framebuffer);
    glDeleteVertexArrays(1, &vao); glDeleteProgram(product);
    for (const auto reference : references) glDeleteProgram(reference);
    return matches;
}
} // namespace

int main(int argc, char **argv) {
    EGLDisplay display = EGL_NO_DISPLAY;
    EGLContext context = EGL_NO_CONTEXT;
    int result = 0;
    try {
        Require(argc == 2 || argc == 3 || argc == 5 || argc == 6 || argc == 8 || argc == 11,
                "Expected renderer source and optional original prelight programs and three shadow pixel programs");
        display = eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
        Require(eglInitialize(display, nullptr, nullptr) && eglBindAPI(EGL_OPENGL_API), "EGL initialization failed");
        const EGLint attributes[]{EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 3,
                EGL_CONTEXT_OPENGL_PROFILE_MASK, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT, EGL_NONE};
        context = eglCreateContext(display, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, attributes);
        Require(context != EGL_NO_CONTEXT && eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context),
                "EGL context failed");
        std::cout << "Renderer: " << glGetString(GL_RENDERER) << '\n';
        const auto source = Read(argv[1]);
        const auto pixels = argc >= 5 ? std::array<std::string, 2>{Read(argv[3]), Read(argv[4])}
                                     : std::array<std::string, 2>{};
        bool matches = Test(source, argc >= 3 ? Read(argv[2]) : "", pixels, false);
        if (argc == 2 || argc >= 6)
            matches = Test(source, argc >= 6 ? Read(argv[5]) : "", pixels, true) && matches;
        if (argc == 2 || argc >= 8) {
            matches = Test(source, argc >= 8 ? Read(argv[6]) : "", pixels, false, true) && matches;
            matches = Test(source, argc >= 8 ? Read(argv[7]) : "", pixels, true, true) && matches;
        }
        if (argc == 2 || argc == 11)
            matches = TestShadowConsumer(source, argc == 11
                    ? std::array<std::string, 3>{Read(argv[8]), Read(argv[9]), Read(argv[10])}
                    : std::array<std::string, 3>{}) && matches;
        Require(matches, "Diffuse prelight differs from native vertex/pixel outputs");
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
