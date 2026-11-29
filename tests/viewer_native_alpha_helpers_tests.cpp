#include <epoxy/gl.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>

#include "app/viewer/native_deferred_prepass_shader.h"
#include "app/viewer/native_shadow_caster_shader.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
constexpr unsigned kSize = 8, kPixels = kSize * kSize;
const std::array<float, 4> kClear{{-11, -12, -13, -14}};

void Check(bool value, const char *message) {
    if (!value) throw std::runtime_error(message);
}

std::uint32_t Bits(float value) {
    std::uint32_t bits;
    std::memcpy(&bits, &value, sizeof(bits));
    return bits;
}

GLuint Compile(GLenum stage, const std::string &source) {
    const GLuint shader = glCreateShader(stage);
    const char *text = source.c_str();
    glShaderSource(shader, 1, &text, nullptr);
    glCompileShader(shader);
    GLint compiled = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &compiled);
    if (!compiled) {
        std::array<char, 4096> log{};
        glGetShaderInfoLog(shader, log.size(), nullptr, log.data());
        throw std::runtime_error(log.data());
    }
    return shader;
}

GLuint Program(unsigned mode, bool alpha) {
    using namespace foreverviewer;
    const auto fragment = mode < 3 ? NativeDeferredPrepassFragmentShaderForDevice(mode != 0, alpha,
        mode == 2 ? NativeDeferredPrepassNormalExport::FusedRgBiasRtzHalf : NativeDeferredPrepassNormalExport::ShaderDefined)
        : NativeShadowCasterFragmentShader(alpha, mode == 4 ? NativeShadowCasterExport::FusedBiasRtzHalf
                                                            : NativeShadowCasterExport::Float32);
    Check(fragment.find("demote") == std::string::npos, "Native alpha shader still requires helper demotion");
    const auto discard = fragment.find("discard;");
    Check((discard != std::string::npos) == alpha, "Native alpha termination missing or applied to opaque shader");
    if (alpha) {
        for (const char *operation : {"texture(", "dFdx(", "dFdy("}) {
            const auto position = fragment.rfind(operation);
            Check(position == std::string::npos || position < discard, "Native alpha termination precedes a quad operation");
        }
    }
    const GLuint vertex = Compile(GL_VERTEX_SHADER, R"glsl(#version 450 core
uniform float orientation;
uniform float variation;
out vec3 positionInCamera;
out float cameraDepth;
out float shadowDepth;
out vec2 alphaCoord;
void main() {
    vec2 position = vec2(gl_VertexID == 1 ? 3.0 : -1.0, gl_VertexID == 2 ? 3.0 : -1.0);
    gl_Position = vec4(position, 0.25 + 0.0625 * position.x, 1.0);
    positionInCamera = vec3(position.x * orientation, position.y, 0.125 * position.x + variation * position.y);
    cameraDepth = 0.5 + 0.125 * position.x + 0.25 * position.y;
    shadowDepth = cameraDepth;
    alphaCoord = 0.5 * position + 0.5;
}
)glsl");
    const GLuint pixel = Compile(GL_FRAGMENT_SHADER, fragment);
    const GLuint program = glCreateProgram();
    glAttachShader(program, vertex);
    glAttachShader(program, pixel);
    glLinkProgram(program);
    GLint linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    glDeleteShader(vertex);
    glDeleteShader(pixel);
    Check(linked, "Native alpha helper program link failed");
    return program;
}

struct Result {
    std::array<float, kPixels * 4> color{};
    std::array<float, kPixels> depth{};
    std::array<unsigned char, kPixels> stencil{};
};

Result Draw(GLuint program, unsigned mode, bool alpha, float orientation, float scale) {
    glUseProgram(program);
    glUniform1f(glGetUniformLocation(program, "orientation"), orientation);
    glUniform1f(glGetUniformLocation(program, "variation"), scale * 0.0625f);
    glUniform1f(glGetUniformLocation(program, "slopeCoordinateScale"), scale);
    glUniform1i(glGetUniformLocation(program, "alphaMap"), 0);
    glUniform1i(glGetUniformLocation(program, "slopeMap"), 1);
    const std::array<float, 8> constants = mode == 0
        ? std::array<float, 8>{{0.25f, 0.5f, 0, 0, 0.5f, 0, 0, 0}}
        : std::array<float, 8>{{0.5f, 0, 0, 0, 0, 0, 0, 0}};
    const unsigned count = mode == 0 ? (alpha ? 2u : 1u) : (mode < 3 && alpha ? 1u : 0u);
    if (count) glUniform4fv(glGetUniformLocation(program, "nativePixel"), count, constants.data());
    glClearBufferfv(GL_COLOR, 0, kClear.data());
    glClearBufferfi(GL_DEPTH_STENCIL, 0, 1.0f, 37);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    Result result;
    glReadPixels(0, 0, kSize, kSize, GL_RGBA, GL_FLOAT, result.color.data());
    glReadPixels(0, 0, kSize, kSize, GL_DEPTH_COMPONENT, GL_FLOAT, result.depth.data());
    glReadPixels(0, 0, kSize, kSize, GL_STENCIL_INDEX, GL_UNSIGNED_BYTE, result.stencil.data());
    Check(glGetError() == GL_NO_ERROR, "Native alpha helper draw GL error");
    return result;
}

unsigned Verify() {
    GLuint vao = 0, framebuffer = 0, textures[4]{};
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    glGenTextures(4, textures);
    for (unsigned index = 0; index < 4; ++index) {
        glBindTexture(GL_TEXTURE_2D, textures[index]);
        glTexStorage2D(GL_TEXTURE_2D, index == 1 ? 7 : 1,
            index == 3 ? GL_DEPTH32F_STENCIL8 : GL_RGBA32F, index == 1 ? 64 : kSize, index == 1 ? 64 : kSize);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, index == 1 ? GL_NEAREST_MIPMAP_NEAREST : GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    }
    glBindTexture(GL_TEXTURE_2D, textures[1]);
    for (unsigned level = 0; level < 7; ++level) {
        const unsigned size = 64u >> level;
        std::vector<float> values(size * size * 4, 0);
        for (unsigned pixel = 0; pixel < size * size; ++pixel)
            values[4 * pixel] = float(level + 1) * 0.03125f;
        glTexSubImage2D(GL_TEXTURE_2D, level, 0, 0, size, size, GL_RGBA, GL_FLOAT, values.data());
    }
    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, textures[2], 0);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D, textures[3], 0);
    Check(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE, "Native alpha helper framebuffer incomplete");
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, textures[1]);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, textures[0]);
    glViewport(0, 0, kSize, kSize);
    glClipControl(GL_LOWER_LEFT, GL_ZERO_TO_ONE);
    glDisable(GL_DITHER);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    glEnable(GL_STENCIL_TEST);
    glStencilFunc(GL_ALWAYS, 91, 255);
    glStencilOp(GL_KEEP, GL_KEEP, GL_REPLACE);
    unsigned checks = 0;
    for (unsigned mode = 0; mode < 5; ++mode) {
        const GLuint opaque = Program(mode, false), alpha = Program(mode, true);
        for (float orientation : {-1.0f, 1.0f}) for (float scale : {1.0f, 4.0f, 16.0f}) {
            const auto reference = Draw(opaque, mode, false, orientation, scale);
            for (unsigned mask = 0; mask < 16; ++mask) {
                const float threshold = mode < 3 ? 0.5f : 0.2f;
                std::array<float, kPixels * 4> texels{};
                for (unsigned pixel = 0; pixel < kPixels; ++pixel) {
                    const unsigned lane = (pixel % kSize % 2) + 2 * (pixel / kSize % 2);
                    const unsigned variant = (pixel / 2) % 4;
                    texels[4 * pixel + 3] = mask & (1u << lane)
                        ? variant == 0 ? threshold : variant == 1 ? std::nextafter(threshold, 1.0f)
                            : variant == 2 ? std::numeric_limits<float>::quiet_NaN() : std::numeric_limits<float>::infinity()
                        : variant % 2 ? -std::numeric_limits<float>::infinity() : std::nextafter(threshold, 0.0f);
                }
                glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, kSize, kSize, GL_RGBA, GL_FLOAT, texels.data());
                const auto result = Draw(alpha, mode, true, orientation, scale);
                for (unsigned pixel = 0; pixel < kPixels; ++pixel) {
                    const unsigned lane = (pixel % kSize % 2) + 2 * (pixel / kSize % 2);
                    const bool kept = mask & (1u << lane);
                    Check(reference.depth[pixel] < 1.0f && reference.stencil[pixel] == 91, "Opaque helper control did not cover the target");
                    for (unsigned component = 0; component < 4; ++component) {
                        const unsigned offset = 4 * pixel + component;
                        const auto expected = Bits(kept ? reference.color[offset] : kClear[component]);
                        if (Bits(result.color[offset]) != expected) {
                            std::cerr << "mode=" << mode << " orientation=" << orientation << " scale=" << scale
                                << " mask=" << mask << " pixel=" << pixel << " component=" << component
                                << " actual=" << std::hex << Bits(result.color[offset]) << " expected=" << expected
                                << std::dec << '\n';
                            throw std::runtime_error("Native alpha changed retained color/derivatives/LOD or wrote a rejected lane");
                        }
                        ++checks;
                    }
                    Check(Bits(result.depth[pixel]) == Bits(kept ? reference.depth[pixel] : 1.0f), "Native alpha depth rejection changed");
                    Check(result.stencil[pixel] == (kept ? 91 : 37), "Native alpha stencil rejection changed");
                    checks += 2;
                }
            }
        }
        glDeleteProgram(opaque);
        glDeleteProgram(alpha);
    }
    glUseProgram(0);
    glDeleteFramebuffers(1, &framebuffer);
    glDeleteTextures(4, textures);
    glDeleteVertexArrays(1, &vao);
    return checks;
}
} // namespace

int main() {
    try {
        const EGLDisplay display = eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
        Check(eglInitialize(display, nullptr, nullptr) && eglBindAPI(EGL_OPENGL_API), "Headless alpha EGL initialization failed");
        const EGLint attributes[]{EGL_CONTEXT_MAJOR_VERSION, 4, EGL_CONTEXT_MINOR_VERSION, 5,
            EGL_CONTEXT_OPENGL_PROFILE_MASK, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT, EGL_NONE};
        const EGLContext context = eglCreateContext(display, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, attributes);
        Check(context != EGL_NO_CONTEXT && eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context), "Headless alpha context failed");
        const auto checks = Verify();
        eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        eglDestroyContext(display, context);
        eglTerminate(display);
        std::cout << "480 alpha quad masks; " << checks << " exact color/depth/stencil checks.\n";
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
