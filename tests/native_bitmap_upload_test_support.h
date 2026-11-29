#pragma once

#include "app/viewer/native_gl_bitmap_surface.h"
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <glm/gtc/packing.hpp>
#include <array>
#include <cmath>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>

namespace {
using namespace foreverviewer;
using F = NativeBitmapSurface::Format;
using Bytes = std::vector<unsigned char>;
std::map<std::string, Bytes> blobs;
std::map<std::string, std::size_t> failedFields;
std::size_t checks = 0u, failures = 0u, cases = 0u, cpuBytes = 0u, gpuChannels = 0u;
std::string record;
GLuint program = 0u, framebuffer = 0u, target = 0u, vao = 0u;
void Require(bool condition, const char *message) { if (!condition) throw std::runtime_error(record + ": " + message); }
void Check(bool condition, const char *message) {
    ++checks;
    if (!condition) { ++failedFields[message]; if (++failures <= 12u) std::cerr << record << ": " << message << '\n'; }
}
Bytes Decode(const std::string &text) {
    if (text == "-") return {};
    Require(text.size() % 2u == 0u, "odd hex"); Bytes bytes(text.size() / 2u);
    for (std::size_t i = 0u; i < bytes.size(); ++i) bytes[i] = std::stoul(text.substr(i * 2u, 2u), nullptr, 16);
    return bytes;
}
struct Row {
    std::istringstream stream;
    explicit Row(const std::string &line) : stream(line) {}
    std::uint32_t Word() { std::uint32_t word; Require(bool(stream >> std::hex >> word), "missing word"); return word; }
    Bytes Blob() { std::string token; Require(bool(stream >> token), "missing blob"); return token[0] == '@' ? blobs.at(token) : Decode(token); }
};
void Equal(const Bytes &actual, const Bytes &expected) {
    Check(actual.size() == expected.size(), "CPU byte extent");
    for (std::size_t i = 0u; i < std::min(actual.size(), expected.size()); ++i) { Check(actual[i] == expected[i], "original CPU surface byte"); ++cpuBytes; }
}
void Setup() {
    const auto shader = [](GLenum type, const char *source) {
        GLuint name = glCreateShader(type); glShaderSource(name, 1, &source, nullptr); glCompileShader(name);
        GLint compiled = 0; glGetShaderiv(name, GL_COMPILE_STATUS, &compiled); Require(compiled, "sample shader"); return name;
    };
    const auto vs = shader(GL_VERTEX_SHADER, "#version 330 core\nvoid main(){vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);gl_Position=vec4(p*2.-1.,0.,1.);}");
    const auto fs = shader(GL_FRAGMENT_SHADER, "#version 330 core\nuniform sampler2D image;uniform int level;out vec4 color;void main(){color=texelFetch(image,ivec2(gl_FragCoord.xy),level);}");
    program = glCreateProgram(); glAttachShader(program, vs); glAttachShader(program, fs); glLinkProgram(program);
    GLint linked = 0; glGetProgramiv(program, GL_LINK_STATUS, &linked); Require(linked, "sample link");
    glDeleteShader(vs); glDeleteShader(fs); glUseProgram(program);
    glGenVertexArrays(1, &vao); glBindVertexArray(vao);
    glGenTextures(1, &target); glGenFramebuffers(1, &framebuffer);
    glPixelStorei(GL_PACK_ALIGNMENT, 1); glDisable(GL_DITHER);
}
unsigned Stride(unsigned format) {
    switch (format) { case 20: return 3; case 23: case 24: case 25: case 26: case 60: return 2; case 50: return 1; default: return 4; }
}
std::array<float, 4> Sample(unsigned format, const unsigned char *p) {
    if (format == 31u || format == 67u) {
        const auto packed = NativeBitmapSurface::Word(p) | (NativeBitmapSurface::Word(p + 2u) << 16u);
        std::array<float, 4> out{};
        for (unsigned c = 0u; c < 3u; ++c) {
            const int value = (packed >> (10u * c)) & 1023u;
            out[c] = format == 31u ? float(value) / 1023.0f :
                    glm::unpackHalf1x16(glm::packHalf1x16(std::max(float(value >= 512 ? value - 1024 : value) / 511.0f, -1.0f)));
        }
        out[3] = float(packed >> 30u) / 3.0f;
        return out;
    }
    if (format == 34u || format == 60u || format == 64u) {
        std::array<float, 4> out{0.0f, 0.0f, 1.0f, 1.0f};
        for (unsigned c = 0u; c < 2u; ++c) {
            const int word = format == 60u ? p[c] : NativeBitmapSurface::Word(p + 2u * c);
            out[c] = format == 34u ? float(word) / 65535.0f : format == 60u ?
                    std::max(float(word >= 128 ? word - 256 : word) / 127.0f, -1.0f) :
                    std::max(float(word >= 32768 ? word - 65536 : word) / 32767.0f, -1.0f);
        }
        return out;
    }
    if (format == 63u) {
        std::array<float, 4> out{};
        for (unsigned c = 0u; c < 4u; ++c) out[c] = std::max(-1.0f, float(p[c] < 128u ? int(p[c]) : int(p[c]) - 256) / 127.0f);
        return out;
    }
    if (format == 50u) return {p[0] / 255.0f, p[0] / 255.0f, p[0] / 255.0f, 1.0f};
    if (format == 20u || format == 21u || format == 22u) return {p[2] / 255.0f, p[1] / 255.0f, p[0] / 255.0f, format == 21u ? p[3] / 255.0f : 1.0f};
    const unsigned word = p[0] | (unsigned(p[1]) << 8u);
    if (format == 23u) return {float((word >> 11u) & 31u) / 31.0f, float((word >> 5u) & 63u) / 63.0f, float(word & 31u) / 31.0f, 1.0f};
    if (format == 26u) return {float((word >> 8u) & 15u) / 15.0f, float((word >> 4u) & 15u) / 15.0f, float(word & 15u) / 15.0f, float(word >> 12u) / 15.0f};
    return {float((word >> 10u) & 31u) / 31.0f, float((word >> 5u) & 31u) / 31.0f, float(word & 31u) / 31.0f, format == 25u ? float(word >> 15u) : 1.0f};
}
bool WithinUlp(float actual, float expected) {
    if (actual == expected) return true;
    if (!std::isfinite(actual) || std::signbit(actual) != std::signbit(expected)) return false;
    std::uint32_t a, b; std::memcpy(&a, &actual, 4u); std::memcpy(&b, &expected, 4u);
    return a > b ? a - b <= 2u : b - a <= 2u;
}
void Gpu(GLuint texture, unsigned format, unsigned level, unsigned width, unsigned height,
         unsigned pitch, const Bytes &expected, bool undefinedW = false) {
    glBindTexture(GL_TEXTURE_2D, texture);
    GLint w = 0, h = 0; glGetTexLevelParameteriv(GL_TEXTURE_2D, level, GL_TEXTURE_WIDTH, &w); glGetTexLevelParameteriv(GL_TEXTURE_2D, level, GL_TEXTURE_HEIGHT, &h);
    Check(w == int(width) && h == int(height), "GPU mip dimensions");
    if (w != int(width) || h != int(height)) return;
    glBindTexture(GL_TEXTURE_2D, target); glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, width, height, 0, GL_RGBA, GL_FLOAT, nullptr);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer); glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, target, 0);
    Require(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE, "sample framebuffer");
    glBindTexture(GL_TEXTURE_2D, texture); glViewport(0, 0, width, height); glUseProgram(program);
    glUniform1i(glGetUniformLocation(program, "level"), level); glDrawArrays(GL_TRIANGLES, 0, 3);
    std::vector<float> actual(std::size_t(width) * height * 4u); glReadPixels(0, 0, width, height, GL_RGBA, GL_FLOAT, actual.data());
    for (unsigned y = 0u; y < height; ++y) for (unsigned x = 0u; x < width; ++x) {
        const auto sample = Sample(format, expected.data() + y * pitch + x * Stride(format));
        for (unsigned c = 0u; c < (undefinedW ? 3u : 4u); ++c) {
            Check(WithinUlp(actual[(y * width + x) * 4u + c], sample[c]), "original GPU sampled channel"); ++gpuChannels;
        }
    }
}
} // namespace
