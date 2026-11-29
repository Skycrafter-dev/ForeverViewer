#include "app/viewer/native_gl_dds_texture.h"
#include "fixtures/native_dds_mip_fixtures.h"

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <array>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>

namespace {
using namespace foreverviewer;
void Check(bool value, const char *message) {
    if (!value) throw std::runtime_error(message);
}
std::uint64_t Hash(const std::vector<unsigned char> &bytes) {
    std::uint64_t result = 0xcbf29ce484222325ull;
    for (auto byte : bytes) result = (result ^ byte) * 0x100000001b3ull;
    return result;
}
void Word(std::vector<unsigned char> &bytes, unsigned offset, unsigned value) {
    for (unsigned i = 0; i < 4; ++i) bytes.at(offset + i) = value >> (8 * i);
}
std::vector<unsigned char> Dds(unsigned id) {
    const auto &f = NativeDdsMipFixtures.at(id);
    std::vector<unsigned char> bytes(128);
    Word(bytes, 0, 0x20534444u); Word(bytes, 4, 124); Word(bytes, 8, 0x21007u);
    Word(bytes, 12, f.height); Word(bytes, 16, f.width); Word(bytes, 28, f.levels);
    Word(bytes, 76, 32); Word(bytes, 80, 4); Word(bytes, 84, f.fourCc);
    Word(bytes, 108, 0x401008u);
    unsigned w = f.width, h = f.height;
    for (unsigned level = 0; level < f.levels; ++level) {
        const unsigned n = ((w + 3) / 4) * ((h + 3) / 4) * (f.fourCc == 0x31545844u ? 8 : 16);
        for (unsigned i = 0; i < n; ++i)
            bytes.push_back(i * 37u + (i >> 2u) * 13u + id * 17u + level * 29u);
        w = std::max(w / 2, 1u); h = std::max(h / 2, 1u);
    }
    return bytes;
}
void Mips() {
    unsigned checks = 0;
    for (unsigned id = 0; id < NativeDdsMipFixtures.size(); ++id) {
        const auto bytes = Dds(id);
        const auto &f = NativeDdsMipFixtures[id];
        for (bool rows : {false, true}) for (bool rebase : {false, true})
            for (bool narrow : {false, true}) for (unsigned requested : {0u, 1u, 3u, 31u}) {
                GLuint name = 0;
                bool nativeRows = !rows;
                std::optional<bool> opacity;
                Check(UploadNativeDdsBytes(bytes, true, &name, requested, narrow, rebase, rows,
                        &opacity, &nativeRows), "Authored DDS upload failed");
                Check(nativeRows == rows && opacity.has_value(), "DDS provenance/opacity not published");
                const unsigned skip = narrow || (f.width > 64 && f.height > 64)
                        ? std::min(requested, f.levels - 1) : 0;
                GLint base = -1, maximum = -1;
                glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, &base);
                glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, &maximum);
                Check(base == static_cast<int>(rebase ? 0 : skip) &&
                        maximum == static_cast<int>(f.levels - (rebase ? skip : 0) - 1), "Physical mip range");
                unsigned width = f.width, height = f.height, offset = 128;
                for (unsigned level = 0; level < f.levels; ++level) {
                    const unsigned count = ((width + 3) / 4) * ((height + 3) / 4) *
                            (f.fourCc == 0x31545844u ? 8 : 16);
                    if (!rebase || level >= skip) {
                        const unsigned target = rebase ? level - skip : level;
                        GLint w = 0, h = 0, size = 0;
                        glGetTexLevelParameteriv(GL_TEXTURE_2D, target, GL_TEXTURE_WIDTH, &w);
                        glGetTexLevelParameteriv(GL_TEXTURE_2D, target, GL_TEXTURE_HEIGHT, &h);
                        glGetTexLevelParameteriv(GL_TEXTURE_2D, target, GL_TEXTURE_COMPRESSED_IMAGE_SIZE, &size);
                        Check(w == static_cast<int>(width) && h == static_cast<int>(height) &&
                                size == static_cast<int>(count), "Uploaded mip descriptor");
                        std::vector<unsigned char> actual(count);
                        glGetCompressedTexImage(GL_TEXTURE_2D, target, actual.data());
                        const std::vector<unsigned char> raw(bytes.begin() + offset, bytes.begin() + offset + count);
                        Check(Hash(actual) == (rows ? f.nativeHashes[level] : Hash(raw)), "Original DDS mip bytes differ");
                        ++checks;
                    }
                    offset += count; width = std::max(width / 2, 1u); height = std::max(height / 2, 1u);
                }
                glDeleteTextures(1, &name);
                Check(glGetError() == GL_NO_ERROR, "DDS upload GL error");
            }
    }
    GLuint sentinel = 123;
    bool rows = false;
    auto truncated = Dds(0); truncated.pop_back();
    Check(!UploadNativeDdsBytes(truncated, false, &sentinel, 0, false, false, true, nullptr, &rows) &&
            sentinel == 123 && !rows, "Failed upload published resource provenance");
    for (unsigned channels : {3u, 4u}) {
        auto rgb = Dds(0);
        rgb.resize(128 + channels);
        Word(rgb, 80, 0x40u); Word(rgb, 84, 0); Word(rgb, 88, channels * 8);
        Word(rgb, 92, 0xff0000); Word(rgb, 96, 0xff00); Word(rgb, 100, 0xff);
        Word(rgb, 104, channels == 4 ? 0xff000000u : 0u);
        rgb[128] = 11; rgb[129] = 23; rgb[130] = 37;
        if (channels == 4) rgb[131] = 41;
        GLuint name = 0;
        rows = true;
        Check(UploadNativeDdsBytes(rgb, false, &name, 0, false, false, true, nullptr, &rows) && !rows,
                "Legacy RGB fallback incorrectly claims compressed native rows");
        std::array<unsigned char, 4> pixel{};
        glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixel.data());
        Check(pixel == std::array<unsigned char, 4>{37,23,11,static_cast<unsigned char>(channels == 4 ? 41 : 255)},
                "Legacy RGB fallback changed");
        glDeleteTextures(1, &name);
    }
    std::cout << checks << " original DDS mip checks\n";
}
std::string Stage(const std::string &renderer, const char *name) {
    const std::string marker = std::string("constexpr const char *") + name + " = R\"glsl(";
    const auto begin = renderer.find(marker);
    Check(begin != std::string::npos, "Production shadow shader missing");
    const auto start = begin + marker.size(), end = renderer.find(")glsl\";", start);
    Check(end != std::string::npos, "Production shadow shader end missing");
    return renderer.substr(start, end - start);
}
GLuint Program(const std::string &vertex, const std::string &fragment) {
    const GLuint result = glCreateProgram();
    for (auto stage : {GL_VERTEX_SHADER, GL_FRAGMENT_SHADER}) {
        const GLuint shader = glCreateShader(stage);
        const char *text = stage == GL_VERTEX_SHADER ? vertex.c_str() : fragment.c_str();
        glShaderSource(shader, 1, &text, nullptr); glCompileShader(shader);
        GLint okay = 0; glGetShaderiv(shader, GL_COMPILE_STATUS, &okay);
        if (!okay) { char log[4096]{}; glGetShaderInfoLog(shader, sizeof(log), nullptr, log); throw std::runtime_error(log); }
        glAttachShader(result, shader); glDeleteShader(shader);
    }
    glLinkProgram(result);
    GLint okay = 0; glGetProgramiv(result, GL_LINK_STATUS, &okay);
    Check(okay, "Shadow program link failed");
    return result;
}
void Coverage() {
    std::ifstream input(FOREVERVIEWER_SOURCE_DIR "/src/app/viewer/gl_renderer.cpp");
    Check(bool(input), "Production renderer unavailable");
    const std::string renderer{std::istreambuf_iterator<char>(input), {}};
    // The captured forced depth vertex program copies TexCoord0 unchanged.
    // Projection, alpha comparison and raster state are held identical here.
    const char *reference = R"glsl(#version 330 core
layout(location=0) in vec3 aPosition;
layout(location=3) in vec2 aUv;
out vec2 vUv;
void main() { gl_Position=vec4(aPosition,1.0); vUv=aUv; }
)glsl";
    const GLuint product = Program(Stage(renderer, "ShadowVertexShader"), Stage(renderer, "ShadowFragmentShader"));
    const GLuint native = Program(reference, Stage(renderer, "ShadowFragmentShader"));
    constexpr std::array<float, 16> identity{1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1};
    glUseProgram(product);
    glUniformMatrix4fv(glGetUniformLocation(product, "uModel"), 1, false, identity.data());
    glUniformMatrix4fv(glGetUniformLocation(product, "uLightViewProjection"), 1, false, identity.data());
    const GLint nativeRows = glGetUniformLocation(product, "uNativeDxtRows");
    Check(nativeRows >= 0, "Native shadow texture selection missing");
    constexpr unsigned Width = 37, Height = 29;
    GLuint vao = 0, buffer = 0, framebuffer = 0, depth = 0;
    glGenVertexArrays(1, &vao); glBindVertexArray(vao);
    glGenBuffers(1, &buffer); glBindBuffer(GL_ARRAY_BUFFER, buffer);
    glEnableVertexAttribArray(0); glVertexAttribPointer(0, 3, GL_FLOAT, false, 5 * sizeof(float), nullptr);
    glEnableVertexAttribArray(3); glVertexAttribPointer(3, 2, GL_FLOAT, false, 5 * sizeof(float), reinterpret_cast<void *>(3 * sizeof(float)));
    glGenFramebuffers(1, &framebuffer); glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glGenTextures(1, &depth); glBindTexture(GL_TEXTURE_2D, depth);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT32F, Width, Height, 0, GL_DEPTH_COMPONENT, GL_FLOAT, nullptr);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, depth, 0);
    glDrawBuffer(GL_NONE); glReadBuffer(GL_NONE);
    Check(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE, "Shadow coverage target");
    glViewport(0, 0, Width, Height); glEnable(GL_DEPTH_TEST); glDepthFunc(GL_LESS); glClearDepth(1);
    std::uint64_t checked = 0, before = 0;
    for (unsigned id = 0; id < NativeDdsMipFixtures.size(); ++id) {
        const auto &f = NativeDdsMipFixtures[id];
        const auto bytes = Dds(id);
        std::array<GLuint, 2> textures{};
        for (unsigned rows = 0; rows < 2; ++rows)
            Check(UploadNativeDdsBytes(bytes, false, &textures[rows], 0, false, false, rows), "Coverage DDS upload");
        for (unsigned level = 0; level < f.levels; ++level) for (auto filter : {GL_NEAREST, GL_LINEAR}) {
            for (auto texture : textures) {
                glBindTexture(GL_TEXTURE_2D, texture);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, level);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, level);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
            }
            for (unsigned sample = 0; sample < 4; ++sample) {
                const float u = float(sample) / 71.0f, v = float(sample) / 113.0f;
                const float vertices[]{-1,-1,0,u,v, 1,-1,0,u+1.1f,v+.013f,
                        -1,1,0,u+.031f,v+1.2f, 1,1,0,u+1.131f,v+1.213f};
                glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices, GL_STREAM_DRAW);
                std::array<std::array<float, Width * Height>, 3> images{};
                for (unsigned variant = 0; variant < 3; ++variant) {
                    const GLuint program = variant == 2 ? native : product;
                    glUseProgram(program);
                    glUniform1i(glGetUniformLocation(program, "uTexture"), 0);
                    glUniform1i(glGetUniformLocation(program, "uAlphaCompare"), 3);
                    glUniform1f(glGetUniformLocation(program, "uAlphaReference"), 127.0f / 255.0f);
                    if (variant != 2) glUniform1i(nativeRows, variant);
                    glBindTexture(GL_TEXTURE_2D, textures[variant == 0 ? 0 : 1]);
                    glClear(GL_DEPTH_BUFFER_BIT); glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
                    glReadPixels(0, 0, Width, Height, GL_DEPTH_COMPONENT, GL_FLOAT, images[variant].data());
                }
                Check(images[1] == images[2], "Native shadow alpha coverage differs");
                for (unsigned i = 0; i < Width * Height; ++i) before += images[0][i] != images[2][i];
                checked += Width * Height;
            }
        }
        glDeleteTextures(2, textures.data());
    }
    Check(before != 0, "Legacy UV-flip control did not discriminate");
    Check(glGetError() == GL_NO_ERROR, "Shadow coverage GL error");
    std::cout << checked << " coverage pixels: " << before << " legacy differences -> 0\n";
    glDeleteTextures(1, &depth); glDeleteFramebuffers(1, &framebuffer);
    glDeleteBuffers(1, &buffer); glDeleteVertexArrays(1, &vao);
    glDeleteProgram(product); glDeleteProgram(native);
}
}  // namespace

int main() {
    try {
        EGLDisplay display = eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
        EGLint major = 0, minor = 0;
        Check(eglInitialize(display, &major, &minor) && eglBindAPI(EGL_OPENGL_API), "EGL initialization");
        const EGLint attributes[]{EGL_CONTEXT_MAJOR_VERSION, 4, EGL_CONTEXT_MINOR_VERSION, 5,
                EGL_CONTEXT_OPENGL_PROFILE_MASK, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT, EGL_NONE};
        EGLContext context = eglCreateContext(display, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, attributes);
        Check(context != EGL_NO_CONTEXT && eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context), "EGL context");
        Mips(); Coverage();
        eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        eglDestroyContext(display, context); eglTerminate(display);
        return 0;
    } catch (const std::exception &error) { std::cerr << error.what() << '\n'; return 1; }
}
