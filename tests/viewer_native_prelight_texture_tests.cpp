#include "app/viewer/native_dxt_texture.h"

#include <epoxy/gl.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <array>
#include <cstdint>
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

std::string Read(const char *path) {
    std::ifstream file(path);
    Require(bool(file), "Shader source unavailable");
    return {std::istreambuf_iterator<char>(file), {}};
}

GLuint Program(const std::string &vertex, const std::string &pixel) {
    const GLuint program = glCreateProgram();
    for (const auto stage : {GL_VERTEX_SHADER, GL_FRAGMENT_SHADER}) {
        const GLuint shader = glCreateShader(stage);
        const char *source = stage == GL_VERTEX_SHADER ? vertex.c_str() : pixel.c_str();
        glShaderSource(shader, 1, &source, nullptr);
        glCompileShader(shader);
        GLint okay = GL_FALSE;
        glGetShaderiv(shader, GL_COMPILE_STATUS, &okay);
        if (!okay) {
            std::array<char, 4096> log{};
            glGetShaderInfoLog(shader, log.size(), nullptr, log.data());
            throw std::runtime_error(log.data());
        }
        glAttachShader(program, shader);
        glDeleteShader(shader);
    }
    glLinkProgram(program);
    GLint okay = GL_FALSE;
    glGetProgramiv(program, GL_LINK_STATUS, &okay);
    if (!okay) {
        std::array<char, 4096> log{};
        glGetProgramInfoLog(program, log.size(), nullptr, log.data());
        throw std::runtime_error(log.data());
    }
    return program;
}

std::string Stage(const std::string &renderer, const char *name) {
    const std::string marker = std::string("constexpr const char *") + name + " = R\"glsl(";
    const auto start = renderer.find(marker);
    Require(start != std::string::npos, "Production shader missing");
    const auto begin = start + marker.size(), end = renderer.find(")glsl\";", begin);
    Require(end != std::string::npos, "Production shader unterminated");
    return renderer.substr(begin, end - begin);
}

std::vector<unsigned char> Pattern(std::uint32_t id, std::size_t size) {
    std::vector<unsigned char> bytes(size);
    for (std::size_t i = 0; i < size; ++i)
        bytes[i] = static_cast<unsigned char>(i * 37u + (i >> 2u) * 13u + id * 17u);
    return bytes;
}

void VerifyOriginalImport(const char *path) {
    std::ifstream input(path, std::ios::binary);
    Require(bool(input), "Original DDS execution results unavailable");
    std::size_t count = 0;
    std::array<std::uint32_t, 5> header{};
    while (input.read(reinterpret_cast<char *>(header.data()), sizeof(header))) {
        Require(header[4] < 1024u * 1024u, "DDS oracle record exceeds bound");
        std::vector<unsigned char> expected(header[4]);
        Require(bool(input.read(reinterpret_cast<char *>(expected.data()), expected.size())),
                "Truncated DDS execution result");
        auto actual = Pattern(header[0], header[4]);
        Require(foreverviewer::NativeDxtFlipVertical(&actual, header[1], header[2], header[3]),
                "DDS flip rejected original descriptor");
        Require(actual == expected, "DDS bytes differ from original game execution");
        ++count;
    }
    Require(input.eof() && input.gcount() == 0 && count != 0, "Invalid DDS oracle records");
    std::cout << "Original DDS imports: " << count << " exact\n";
}

void Test(const std::string &renderer, const std::string &referenceVertex,
          const std::string &referencePixel) {
    const GLuint product = Program(Stage(renderer, "VertexShader"), Stage(renderer, "FragmentShader"));
    std::array<GLuint, 2> reference{};
    GLuint referencePipeline = 0;
    glGenProgramPipelines(1, &referencePipeline);
    for (unsigned stage = 0; stage < 2; ++stage) {
        const char *source = stage == 0 ? referenceVertex.c_str() : referencePixel.c_str();
        reference[stage] = glCreateShaderProgramv(stage == 0 ? GL_VERTEX_SHADER : GL_FRAGMENT_SHADER, 1, &source);
        GLint linked = GL_FALSE;
        glGetProgramiv(reference[stage], GL_LINK_STATUS, &linked);
        if (!linked) {
            std::array<char, 4096> log{};
            glGetProgramInfoLog(reference[stage], log.size(), nullptr, log.data());
            throw std::runtime_error(log.data());
        }
        glUseProgramStages(referencePipeline, stage == 0 ? GL_VERTEX_SHADER_BIT : GL_FRAGMENT_SHADER_BIT, reference[stage]);
    }
    const std::array<float, 16> identity{1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    glUseProgram(product);
    GLint count = 0;
    glGetProgramiv(product, GL_ACTIVE_UNIFORMS, &count);
    // The production program declares other material samplers too. Separate
    // their types even though PreLight's early return does not read them.
    for (GLint i = 0; i < count; ++i) {
        char name[256]{};
        GLint size = 0;
        GLenum type = 0;
        glGetActiveUniform(product, i, sizeof(name), nullptr, &size, &type, name);
        int unit = -1;
        if (type == GL_SAMPLER_2D) unit = 0;
        if (type == GL_SAMPLER_CUBE) unit = 1;
        if (type == GL_SAMPLER_2D_SHADOW) unit = 2;
        if (type == GL_SAMPLER_3D) unit = 3;
        if (unit >= 0) {
            std::vector<GLint> units(size, unit);
            glUniform1iv(glGetUniformLocation(product, name), size, units.data());
        }
    }
    glUniform1i(glGetUniformLocation(product, "uMaterialMode"), 39);
    glUniform1i(glGetUniformLocation(product, "uVisualProjectionCoordinates"), 1);
    glUniform1i(glGetUniformLocation(product, "uNativeRaster"), 1);
    glUniformMatrix4fv(glGetUniformLocation(product, "uVisualProjection"), 1, GL_FALSE, identity.data());
    glUniformMatrix4fv(glGetUniformLocation(product, "uModel"), 1, GL_FALSE, identity.data());
    const GLint rows = glGetUniformLocation(product, "uNativeDiffuseRows");
    Require(rows >= 0, "Production DDS coordinate selection missing");
    glProgramUniform1i(reference[1], glGetUniformLocation(reference[1], "fv_ps_sampler0"), 0);
    GLuint constants = 0;
    glGenBuffers(1, &constants);
    glBindBuffer(GL_UNIFORM_BUFFER, constants);
    glBufferData(GL_UNIFORM_BUFFER, sizeof(identity), identity.data(), GL_STATIC_DRAW);
    const GLuint block = glGetUniformBlockIndex(reference[0], "fv_vs_constants0");
    if (block != GL_INVALID_INDEX) {
        glUniformBlockBinding(reference[0], block, 0);
        glBindBufferBase(GL_UNIFORM_BUFFER, 0, constants);
    }

    constexpr int Width = 37, Height = 29;
    GLuint framebuffer = 0, color = 0, vertices = 0;
    std::array<GLuint, 2> vaos{}, textures{};
    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glGenRenderbuffers(1, &color);
    glBindRenderbuffer(GL_RENDERBUFFER, color);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA32F, Width, Height);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, color);
    Require(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE, "RGBA32F target incomplete");
    glViewport(0, 0, Width, Height);
    glGenBuffers(1, &vertices);
    glGenVertexArrays(vaos.size(), vaos.data());
    struct Vertex { float position[3], color[4], uv[2]; };
    for (unsigned vao = 0; vao < vaos.size(); ++vao) {
        glBindVertexArray(vaos[vao]);
        glBindBuffer(GL_ARRAY_BUFFER, vertices);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex), nullptr);
        const unsigned colorAttribute = vao == 0 ? 2 : 1, uvAttribute = vao == 0 ? 3 : 2;
        glEnableVertexAttribArray(colorAttribute);
        glVertexAttribPointer(colorAttribute, 4, GL_FLOAT, GL_FALSE, sizeof(Vertex),
                reinterpret_cast<void *>(offsetof(Vertex, color)));
        glEnableVertexAttribArray(uvAttribute);
        glVertexAttribPointer(uvAttribute, 2, GL_FLOAT, GL_FALSE, sizeof(Vertex),
                reinterpret_cast<void *>(offsetof(Vertex, uv)));
    }
    glGenTextures(textures.size(), textures.data());
    glActiveTexture(GL_TEXTURE0);
    std::uint64_t legacyDifferences = 0, correctedDifferences = 0, checkedWords = 0;
    std::uint64_t powerOfTwoLegacyDifferences = 0;
    std::uint32_t id = 0;
    for (const auto format : {GL_COMPRESSED_RGBA_S3TC_DXT1_EXT,
                             GL_COMPRESSED_RGBA_S3TC_DXT3_EXT, GL_COMPRESSED_RGBA_S3TC_DXT5_EXT}) {
        const std::uint32_t fourCc = format == GL_COMPRESSED_RGBA_S3TC_DXT1_EXT ? 0x31545844u
                : format == GL_COMPRESSED_RGBA_S3TC_DXT3_EXT ? 0x33545844u : 0x35545844u;
        const unsigned blockBytes = fourCc == 0x31545844u ? 8u : 16u;
        for (const auto dimensions : {std::array<unsigned, 2>{4,1}, {4,2}, {8,8}, {12,12}, {16,8}, {32,32}}) {
            const auto original = Pattern(id++, ((dimensions[0]+3u)/4u) * ((dimensions[1]+3u)/4u) * blockBytes);
            auto native = original;
            Require(foreverviewer::NativeDxtFlipVertical(&native, dimensions[0], dimensions[1], fourCc), "DXT flip failed");
            for (unsigned i = 0; i < textures.size(); ++i) {
                glBindTexture(GL_TEXTURE_2D, textures[i]);
                const auto &bytes = i == 0 ? original : native;
                glCompressedTexImage2D(GL_TEXTURE_2D, 0, format, dimensions[0], dimensions[1], 0, bytes.size(), bytes.data());
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
            }
            for (const auto filter : {GL_NEAREST, GL_LINEAR}) {
                for (const auto texture : textures) {
                    glBindTexture(GL_TEXTURE_2D, texture);
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
                }
                for (unsigned sample = 0; sample < 8; ++sample) {
                    const float u = float(sample) / 71.0f, v = float(sample) / 113.0f;
                    const Vertex quad[] = {
                        {{-1,-1,0.5f},{0.625f,0.5f,0.75f,1},{u,v}},
                        {{ 1,-1,0.5f},{0.625f,0.5f,0.75f,1},{u+1.1f,v+0.013f}},
                        {{-1, 1,0.5f},{0.625f,0.5f,0.75f,1},{u+0.031f,v+1.2f}},
                        {{ 1, 1,0.5f},{0.625f,0.5f,0.75f,1},{u+1.131f,v+1.213f}}};
                    glBindBuffer(GL_ARRAY_BUFFER, vertices);
                    glBufferData(GL_ARRAY_BUFFER, sizeof(quad), quad, GL_STREAM_DRAW);
                    std::array<std::array<std::uint32_t, Width*Height*4>, 3> results{};
                    for (unsigned variant = 0; variant < results.size(); ++variant) {
                        glUseProgram(variant == 2 ? 0 : product);
                        glBindProgramPipeline(variant == 2 ? referencePipeline : 0);
                        if (variant != 2) glUniform1i(rows, variant);
                        glBindVertexArray(vaos[variant == 2 ? 1 : 0]);
                        glBindTexture(GL_TEXTURE_2D, textures[variant == 0 ? 0 : 1]);
                        glClearColor(-1, -1, -1, -1);
                        glClear(GL_COLOR_BUFFER_BIT);
                        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
                        glReadPixels(0, 0, Width, Height, GL_RGBA, GL_FLOAT, results[variant].data());
                    }
                    for (std::size_t word = 0; word < results[2].size(); ++word) {
                        if (word % 4 == 3) Require(results[2][word] == 0, "Reference coverage incomplete");
                        legacyDifferences += results[0][word] != results[2][word];
                        if ((dimensions[0] & (dimensions[0]-1u)) == 0 &&
                                (dimensions[1] & (dimensions[1]-1u)) == 0)
                            powerOfTwoLegacyDifferences += results[0][word] != results[2][word];
                        correctedDifferences += results[1][word] != results[2][word];
                        ++checkedWords;
                    }
                    Require(glGetError() == GL_NO_ERROR, "PreLight texture draw GL error");
                }
            }
        }
    }
    std::cout << "RGBA32F words=" << checkedWords << " legacy-different=" << legacyDifferences
              << " pot-legacy-different=" << powerOfTwoLegacyDifferences
              << " corrected-different=" << correctedDifferences << '\n';
    Require(legacyDifferences != 0, "Legacy UV-flip negative control did not discriminate");
    Require(correctedDifferences == 0, "Native-oriented production texture differs from reference");
    glUseProgram(0);
    glDeleteProgram(product);
    glBindProgramPipeline(0);
    for (const auto program : reference) glDeleteProgram(program);
    glDeleteProgramPipelines(1, &referencePipeline);
    glDeleteBuffers(1, &constants);
    glDeleteBuffers(1, &vertices);
    glDeleteVertexArrays(vaos.size(), vaos.data());
    glDeleteTextures(textures.size(), textures.data());
    glDeleteFramebuffers(1, &framebuffer);
    glDeleteRenderbuffers(1, &color);
}
} // namespace

int main(int argc, char **argv) {
    try {
        if (argc == 5) VerifyOriginalImport(argv[4]);
        const EGLDisplay display = eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
        Require(eglInitialize(display, nullptr, nullptr) && eglBindAPI(EGL_OPENGL_API), "EGL initialization failed");
        const EGLint attributes[] = {EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 3,
            EGL_CONTEXT_OPENGL_PROFILE_MASK, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT, EGL_NONE};
        const EGLContext context = eglCreateContext(display, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, attributes);
        Require(context != EGL_NO_CONTEXT && eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context), "GL context failed");
        std::cout << "GL renderer: " << glGetString(GL_RENDERER)
                  << "; version: " << glGetString(GL_VERSION) << '\n';
        // Readable PreLight contract. External qualification can substitute
        // GLSL translated from the game's original VS/PS without changing it.
        const std::string vertex = argc >= 4 ? Read(argv[2]) : R"glsl(#version 330
#extension GL_ARB_separate_shader_objects : require
out gl_PerVertex { vec4 gl_Position; };
layout(location=0) in vec3 position;
layout(location=1) in vec4 color;
layout(location=2) in vec2 uv;
layout(location=8) out vec4 vertexColor;
layout(location=0) out vec2 textureUv;
void main() { gl_Position=vec4(position,1); vertexColor=clamp(color,0,1); textureUv=uv; }
)glsl";
        const std::string pixel = argc >= 4 ? Read(argv[3]) : R"glsl(#version 330
#extension GL_ARB_separate_shader_objects : require
uniform sampler2D fv_ps_sampler0;
layout(location=8) in vec4 vertexColor;
layout(location=0) in vec2 textureUv;
layout(location=0) out vec4 color;
void main() { color=vertexColor*texture(fv_ps_sampler0,textureUv); color.a=0; }
)glsl";
        Test(Read(argc >= 2 ? argv[1] : FOREVERVIEWER_RENDERER_SOURCE), vertex, pixel);
        eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        eglDestroyContext(display, context);
        eglTerminate(display);
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
