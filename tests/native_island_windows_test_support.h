#pragma once

#include "app/viewer/native_normalization_cube.h"
#include <epoxy/gl.h>
#include <glm/gtc/packing.hpp>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <cstring>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace cube_test {
using Vec = std::array<float, 4>;
inline void Require(bool value, const std::string &message) {
    if (!value) throw std::runtime_error(message);
}
inline std::string Read(const char *path) {
    std::ifstream file(path, std::ios::binary);
    Require(bool(file), "Missing test input");
    return {std::istreambuf_iterator<char>(file), {}};
}
inline std::uint32_t Bits(float value) {
    std::uint32_t result; std::memcpy(&result, &value, 4); return result;
}
inline float Float(std::uint32_t value) {
    float result; std::memcpy(&result, &value, 4); return result;
}
struct Context {
    EGLDisplay display = EGL_NO_DISPLAY;
    EGLContext context = EGL_NO_CONTEXT;
    Context() {
        display = eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
        Require(eglInitialize(display, nullptr, nullptr) && eglBindAPI(EGL_OPENGL_API), "EGL initialization");
        const EGLint attributes[]{EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 3,
            EGL_CONTEXT_OPENGL_PROFILE_MASK, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT, EGL_NONE};
        context = eglCreateContext(display, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, attributes);
        Require(context != EGL_NO_CONTEXT && eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context), "GL context");
        glDisable(GL_DITHER); glDisable(GL_MULTISAMPLE); glDisable(GL_TEXTURE_CUBE_MAP_SEAMLESS);
        glPixelStorei(GL_PACK_ALIGNMENT, 1);
    }
    ~Context() {
        eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        eglDestroyContext(display, context); eglTerminate(display);
    }
};
inline GLuint Program(const std::string &vertex, const std::string &pixel) {
    const GLuint program = glCreateProgram();
    for (const auto type : {GL_VERTEX_SHADER, GL_FRAGMENT_SHADER}) {
        const char *source = (type == GL_VERTEX_SHADER ? vertex : pixel).c_str();
        const GLuint shader = glCreateShader(type);
        glShaderSource(shader, 1, &source, nullptr); glCompileShader(shader);
        GLint okay = 0; glGetShaderiv(shader, GL_COMPILE_STATUS, &okay);
        char error[4096]{}; glGetShaderInfoLog(shader, sizeof(error), nullptr, error);
        Require(okay, error); glAttachShader(program, shader); glDeleteShader(shader);
    }
    glLinkProgram(program);
    GLint okay = 0; glGetProgramiv(program, GL_LINK_STATUS, &okay);
    char error[4096]{}; glGetProgramInfoLog(program, sizeof(error), nullptr, error);
    Require(okay, error); return program;
}
struct Target {
    GLuint vao = 0, framebuffer = 0, color = 0;
    Target() {
        glGenVertexArrays(1, &vao); glBindVertexArray(vao);
        glGenFramebuffers(1, &framebuffer); glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
        glGenRenderbuffers(1, &color); glBindRenderbuffer(GL_RENDERBUFFER, color);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA32F, 1, 1);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, color);
        Require(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE, "Float target");
        glViewport(0, 0, 1, 1); glClampColor(GL_CLAMP_READ_COLOR, GL_FALSE);
    }
    ~Target() {
        glDeleteRenderbuffers(1, &color); glDeleteFramebuffers(1, &framebuffer); glDeleteVertexArrays(1, &vao);
    }
    Vec Draw() const {
        constexpr Vec clear{-99, -99, -99, -99};
        glClearBufferfv(GL_COLOR, 0, clear.data()); glDrawArrays(GL_TRIANGLES, 0, 3);
        Vec result; glReadPixels(0, 0, 1, 1, GL_RGBA, GL_FLOAT, result.data());
        Require(glGetError() == GL_NO_ERROR && result != clear, "Draw coverage or GL error"); return result;
    }
};
struct Textures {
    std::array<GLuint, 5> names{};
    explicit Textures(unsigned filtering) {
        glGenTextures(names.size(), names.data());
        glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_CUBE_MAP, names[0]);
        for (unsigned face = 0; face < 6; ++face) {
            std::array<std::array<std::uint16_t, 4>, 32 * 32> pixels{};
            for (unsigned y = 0; y < 32; ++y) for (unsigned x = 0; x < 32; ++x) {
                const auto value = foreverviewer::NativeCubeUnpack(foreverviewer::NativeCubePack(
                        foreverviewer::NativeCubeNormal(face, x, y, 32)));
                for (unsigned c = 0; c < 4; ++c) pixels[y * 32 + x][c] = glm::packHalf1x16(value[c]);
            }
            glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + face, 0, GL_RGBA16F, 32, 32, 0,
                    GL_RGBA, GL_HALF_FLOAT, pixels.data());
        }
        glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MIN_FILTER, filtering ? GL_LINEAR : GL_NEAREST);
        glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAG_FILTER, filtering ? GL_LINEAR : GL_NEAREST);
        for (GLenum axis : {GL_TEXTURE_WRAP_S, GL_TEXTURE_WRAP_T, GL_TEXTURE_WRAP_R})
            glTexParameteri(GL_TEXTURE_CUBE_MAP, axis, GL_CLAMP_TO_EDGE);
        for (unsigned image = 1; image < 5; ++image) {
            const GLenum target = image == 2 ? GL_TEXTURE_CUBE_MAP : GL_TEXTURE_2D;
            glActiveTexture(GL_TEXTURE0 + image); glBindTexture(target, names[image]);
            for (unsigned face = 0; face < (image == 2 ? 6u : 1u); ++face) {
                std::array<Vec, 64> pixels{};
                for (unsigned y = 0; y < 8; ++y) for (unsigned x = 0; x < 8; ++x) {
                    // Diagnostic textures expose both LUT axes and cube orientation.
                    pixels[y * 8 + x] = {float(1 + x + 3 * y + face) / 64,
                        float(2 + 2 * x + y + face) / 64, float(3 + x + y + 2 * face) / 64,
                        float(1 + x + y) / 32};
                }
                glTexImage2D(image == 2 ? GL_TEXTURE_CUBE_MAP_POSITIVE_X + face : target,
                        0, GL_RGBA32F, 8, 8, 0, GL_RGBA, GL_FLOAT, pixels.data());
            }
            glTexParameteri(target, GL_TEXTURE_MIN_FILTER, filtering ? GL_LINEAR : GL_NEAREST);
            glTexParameteri(target, GL_TEXTURE_MAG_FILTER, filtering ? GL_LINEAR : GL_NEAREST);
            glTexParameteri(target, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(target, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            if (image == 2) glTexParameteri(target, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
        }
    }
    ~Textures() { glDeleteTextures(names.size(), names.data()); }
};
struct Input {
    unsigned filtering = 0;
    Vec normal{}, eye{}, sun{}, light{}, cloudShadow{};
};
inline Input Case(unsigned index) {
    Input result; result.filtering = (index / 256) & 1;
    for (unsigned c = 0; c < 3; ++c) {
        result.normal[c] = float(int((index * (17 + c * 12) + c * 31) % 127) - 63) / 16;
        result.eye[c] = float(int((index * (29 + c * 18) + c * 41 + 19) % 251) - 125) / 8;
    }
    // Both exact axes and non-unit constants detect unwanted light normalization.
    result.sun[(index / 8) % 3] = index & 1 ? 1 : -1;
    if (index & 4) result.sun = {0.3f, -0.4f, 0.5f, 0};
    result.light = {0.79f, 0.53f, 0.29f, 0};
    result.cloudShadow = {float(index % 13) / 16, float(index % 17) / 16,
        float(index % 9) / 8, 0};
    return result;
}
inline void Uniform(GLuint program, const char *name, const Vec &value, unsigned count = 3) {
    const GLint location = glGetUniformLocation(program, name);
    if (count == 3) glUniform3fv(location, 1, value.data());
    else glUniform2fv(location, 1, value.data());
}
inline GLuint Consumer(const std::string &renderer) {
    const auto begin = renderer.find("    if (uMaterialMode == 55) {");
    const auto end = renderer.find("    // The vertex stage already converts authored UVs", begin);
    Require(begin != std::string::npos && end != std::string::npos, "Island consumer branch");
    const std::string vertex = "#version 330 core\nvoid main(){vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);gl_Position=vec4(p*2.-1.,0.,1.);}";
    const std::string pixel = R"glsl(#version 330 core
#extension GL_ARB_gpu_shader5 : require
uniform int uMaterialMode;
uniform bool uNativeWaterEye;
uniform vec3 vWorldNormal, vWaterEyeVector, uCameraPosition, vWorldPosition, uSunDirection, uSunColor;
uniform vec2 vCloudUv;
uniform float shadow;
uniform samplerCube uCubeInvHemiTexture, uEnvironmentTexture;
uniform sampler2D uFresnelTexture, uCloudTexture, uSpecularTexture;
out vec4 fragColor;
float shadowSpecularFor(vec3 n) { return shadow; }
vec3 d3dCubeDirection(vec3 d) { return d; }
void main() {
)glsl" + renderer.substr(begin, end - begin) + "}\n";
    return Program(vertex, pixel);
}
inline Vec DrawConsumer(GLuint program, const Input &input, const Textures &textures, const Target &target) {
    glUseProgram(program);
    glUniform1i(glGetUniformLocation(program, "uMaterialMode"), 55);
    glUniform1i(glGetUniformLocation(program, "uNativeWaterEye"), 1);
    Uniform(program, "vWorldNormal", input.normal); Uniform(program, "vWaterEyeVector", input.eye);
    Uniform(program, "uCameraPosition", input.eye); Uniform(program, "uSunDirection", input.sun);
    Uniform(program, "uSunColor", input.light); Uniform(program, "vCloudUv", input.cloudShadow, 2);
    glUniform1f(glGetUniformLocation(program, "shadow"), input.cloudShadow[2]);
    const char *samplers[]{"uCubeInvHemiTexture", "uFresnelTexture", "uEnvironmentTexture", "uCloudTexture", "uSpecularTexture"};
    for (unsigned i = 0; i < 5; ++i) {
        glActiveTexture(GL_TEXTURE0 + i); glBindTexture(i == 0 || i == 2 ? GL_TEXTURE_CUBE_MAP : GL_TEXTURE_2D, textures.names[i]);
        glUniform1i(glGetUniformLocation(program, samplers[i]), i);
    }
    return target.Draw();
}
} // namespace cube_test
