#include "app/viewer/native_deferred_normal_export.h"
#include "app/viewer/native_deferred_prepass_shader.h"

#include <epoxy/gl.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>

#include <array>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <vector>

namespace {
void Check(bool value, const char *message) { if (!value) throw std::runtime_error(message); }
std::uint32_t Bits(float value) { std::uint32_t bits; std::memcpy(&bits, &value, sizeof(bits)); return bits; }
float Value(std::uint32_t bits) { float value; std::memcpy(&value, &bits, sizeof(value)); return value; }

float HalfValue(unsigned bits) {
    if (bits < 1024u) return std::ldexp(float(bits), -24);
    return std::ldexp(float(1024u + (bits & 1023u)), int(bits >> 10u) - 25);
}

float Reference(float scaledNormal) {
    if (!(scaledNormal > -0.5f)) return 0.0f;
    if (scaledNormal >= 0.5f) return 1.0f;
    // Every binary16 boundary minus 0.5 is exactly representable in F32.
    // Search those boundaries without performing the bias addition, half
    // truncation or FastTwoSum used by the product shader.
    unsigned low = 0, high = 0x3c00u;
    while (low < high) {
        const unsigned middle = (low + high + 1u) / 2u;
        if (HalfValue(middle) - 0.5f <= scaledNormal) low = middle;
        else high = middle - 1u;
    }
    return HalfValue(low);
}

std::array<std::size_t, 2> Verify() {
    for (bool alpha : {false, true}) {
        const auto qualified = foreverviewer::NativeDeferredPrepassFragmentShaderForDevice(true, alpha,
                foreverviewer::NativeDeferredPrepassNormalExport::FusedRgBiasRtzHalf);
        Check(qualified.find("nativeNormalBlueBias(ssa_") != std::string::npos,
                "Qualified face-normal shader bypasses the separate blue bias");
        const auto original = foreverviewer::NativeDeferredPrepassFragmentShader(true, alpha);
        Check(original.find("float nativeNormalBlueBias(") == std::string::npos,
                "Shader-defined export silently acquired the device contract");
    }
    std::vector<std::uint32_t> inputs;
    for (unsigned half = 0; half <= 0x3c00u; ++half) {
        const float boundary = HalfValue(half) - 0.5f;
        for (float value : {std::nextafter(boundary, -INFINITY), boundary, std::nextafter(boundary, INFINITY)}) {
            // Native SPIR-V does not request F32 denorm preservation. This
            // arithmetic contract does not assign a cross-driver subnormal mode.
            if (std::fpclassify(value) != FP_SUBNORMAL) inputs.push_back(Bits(value));
        }
    }
    for (float value : {0.0f, -0.0f, -0.5f, 0.5f, -1.0f, 1.0f,
            std::numeric_limits<float>::min(), -std::numeric_limits<float>::min(),
            -INFINITY, INFINITY, std::numeric_limits<float>::quiet_NaN()}) inputs.push_back(Bits(value));
    std::uint32_t state = 0x7c21ad49u;
    for (unsigned i = 0; i < 65536u; ++i) {
        state = state * 1664525u + 1013904223u;
        const unsigned exponent = (state >> 23u) & 255u;
        if (exponent > 0u && exponent < 255u) inputs.push_back(state);
    }
    const std::string source = std::string("#version 450 core\n") + foreverviewer::NativeDeferredNormalExportShader() + R"glsl(
layout(location=0) in uint inputWord;
out float result;
out float blueResult;
uniform float blueScale;
void main() {
    result = nativeNormalBiasRtz(uintBitsToFloat(inputWord));
    blueResult = nativeNormalBlueBias(uintBitsToFloat(inputWord) * blueScale);
    gl_Position = vec4(0.0, 0.0, 0.0, 1.0);
}
)glsl";
    const char *text = source.c_str();
    GLuint shader = glCreateShader(GL_VERTEX_SHADER);
    glShaderSource(shader, 1, &text, nullptr); glCompileShader(shader);
    GLint success = 0; glGetShaderiv(shader, GL_COMPILE_STATUS, &success);
    if (!success) {
        std::array<char, 4096> log{}; glGetShaderInfoLog(shader, log.size(), nullptr, log.data());
        throw std::runtime_error(log.data());
    }
    GLuint program = glCreateProgram(); glAttachShader(program, shader);
    const char *varyings[]{"result", "blueResult"}; glTransformFeedbackVaryings(program, 2, varyings, GL_INTERLEAVED_ATTRIBS);
    glLinkProgram(program); glGetProgramiv(program, GL_LINK_STATUS, &success);
    Check(success, "Native normal export program did not link"); glUseProgram(program);
    // A non-power-of-two product exposes fusion across the bias boundary.
    constexpr float BlueScale = 0.8125f;
    glUniform1f(glGetUniformLocation(program, "blueScale"), BlueScale);
    GLuint vao = 0, input = 0, output = 0, framebuffer = 0, color = 0;
    glGenFramebuffers(1, &framebuffer); glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glGenRenderbuffers(1, &color); glBindRenderbuffer(GL_RENDERBUFFER, color);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, 1, 1);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, color);
    Check(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE, "Native export framebuffer incomplete");
    glGenVertexArrays(1, &vao); glBindVertexArray(vao);
    glGenBuffers(1, &input); glBindBuffer(GL_ARRAY_BUFFER, input);
    glBufferData(GL_ARRAY_BUFFER, inputs.size() * sizeof(std::uint32_t), inputs.data(), GL_STATIC_DRAW);
    glEnableVertexAttribArray(0); glVertexAttribIPointer(0, 1, GL_UNSIGNED_INT, sizeof(std::uint32_t), nullptr);
    glGenBuffers(1, &output); glBindBuffer(GL_TRANSFORM_FEEDBACK_BUFFER, output);
    glBufferData(GL_TRANSFORM_FEEDBACK_BUFFER, inputs.size() * sizeof(std::array<std::uint32_t, 2>), nullptr, GL_STREAM_READ);
    glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, output);
    glEnable(GL_RASTERIZER_DISCARD); glBeginTransformFeedback(GL_POINTS);
    glDrawArrays(GL_POINTS, 0, static_cast<GLsizei>(inputs.size())); glEndTransformFeedback(); glDisable(GL_RASTERIZER_DISCARD);
    std::vector<std::array<std::uint32_t, 2>> results(inputs.size());
    glGetBufferSubData(GL_TRANSFORM_FEEDBACK_BUFFER, 0, results.size() * sizeof(results[0]), results.data());
    Check(glGetError() == GL_NO_ERROR, "Native export GL error");
    std::size_t blueCases = 0;
    for (std::size_t i = 0; i < inputs.size(); ++i) {
        if (results[i][0] != Bits(Reference(Value(inputs[i])))) {
            std::cerr << "Input " << std::hex << inputs[i] << " produced " << results[i][0]
                << ", expected " << Bits(Reference(Value(inputs[i]))) << std::dec << '\n';
            throw std::runtime_error("Fused RTZ normal bias differs at a binary16 boundary");
        }
        // Match the two native F32 rounding boundaries, not an FMA. NaNs and
        // subnormal products have no cross-driver qualification in this test.
        volatile float product = Value(inputs[i]) * BlueScale;
        if (std::isfinite(product) && std::fpclassify(product) != FP_SUBNORMAL) {
            volatile float biased = product + 0.5f;
            const float expected = std::clamp(float(biased), 0.0f, 1.0f);
            if (results[i][1] != Bits(expected)) {
                std::cerr << "Blue input " << std::hex << inputs[i] << " produced " << results[i][1]
                    << ", expected " << Bits(expected) << std::dec << '\n';
                throw std::runtime_error("Separate F32 normal blue bias was contracted");
            }
            ++blueCases;
        }
    }
    glDeleteBuffers(1, &input); glDeleteBuffers(1, &output); glDeleteVertexArrays(1, &vao);
    glDeleteRenderbuffers(1, &color); glDeleteFramebuffers(1, &framebuffer);
    glDeleteProgram(program); glDeleteShader(shader);
    return {inputs.size(), blueCases};
}
} // namespace

int main() {
    try {
        EGLDisplay display = eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
        Check(eglInitialize(display, nullptr, nullptr) && eglBindAPI(EGL_OPENGL_API), "EGL initialization failed");
        const EGLint attributes[]{EGL_CONTEXT_MAJOR_VERSION, 4, EGL_CONTEXT_MINOR_VERSION, 5,
            EGL_CONTEXT_OPENGL_PROFILE_MASK, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT, EGL_NONE};
        EGLContext context = eglCreateContext(display, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, attributes);
        Check(context != EGL_NO_CONTEXT && eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context), "EGL context failed");
        const auto count = Verify();
        eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        eglDestroyContext(display, context); eglTerminate(display);
        std::cout << count[0] << " exact fused R/G normal-export values and " << count[1]
            << " separate F32 blue-bias values; F32 denormals excluded.\n";
        return 0;
    } catch (const std::exception &error) { std::cerr << error.what() << '\n'; return 1; }
}
