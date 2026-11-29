#include "app/viewer/native_shadow_caster_export.h"

#include <epoxy/gl.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>

#include <array>
#include <cfenv>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <vector>

namespace {
void Check(bool value, const char *message) { if (!value) throw std::runtime_error(message); }
std::uint32_t Bits(float value) { std::uint32_t bits; std::memcpy(&bits, &value, 4); return bits; }
float Value(std::uint32_t bits) { float value; std::memcpy(&value, &bits, 4); return value; }
float HalfValue(unsigned bits) {
    if (bits < 1024u) return std::ldexp(float(bits), -24);
    return std::ldexp(float(1024u + (bits & 1023u)), int(bits >> 10u) - 25);
}

float Reference(float a, float b) {
    // The test sets FE_TOWARDZERO. A wider directed sum followed by a
    // same-direction binary16 search cannot cross a binary16 boundary.
    // This avoids the product's F32 FastTwoSum and bit-truncation algorithm.
    volatile long double left = a, right = b;
    const long double sum = left + right;
    if (!std::isfinite(sum)) return static_cast<float>(sum);
    const long double magnitude = std::fabs(sum);
    unsigned low = 0, high = 0x7bffu;
    while (low < high) {
        const unsigned middle = (low + high + 1u) / 2u;
        if (HalfValue(middle) <= magnitude) low = middle;
        else high = middle - 1u;
    }
    return std::copysign(HalfValue(low), static_cast<float>(sum));
}

std::size_t Verify() {
    std::vector<std::array<std::uint32_t,2>> inputs;
    const auto add = [&](float a, float b) {
        // The native SPIR-V does not request F32 input-denormal preservation.
        if (std::fpclassify(a) != FP_SUBNORMAL && std::fpclassify(b) != FP_SUBNORMAL)
            inputs.push_back({Bits(a), Bits(b)});
    };
    for (unsigned half = 0; half <= 0x7bffu; ++half) {
        for (float slope : {0.0f, 1.0f / 65535.0f, 0.5f, 1.0f}) {
            const float boundary = HalfValue(half) - slope;
            for (float depth : {std::nextafter(boundary, -INFINITY), boundary, std::nextafter(boundary, INFINITY)}) {
                add(slope, depth); add(-slope, -depth);
            }
        }
    }
    const float large = std::numeric_limits<float>::max();
    for (float small : {1.0f/65535.0f,std::numeric_limits<float>::min()}) {
        add(-small,65504.0f); add(small,-65504.0f);
        add(65504.0f,-small); add(-65504.0f,small);
    }
    for (float a : {0.0f, -0.0f, 65504.0f, -65504.0f, large, -large, INFINITY, -INFINITY,
            std::numeric_limits<float>::quiet_NaN()}) {
        for (float b : {0.0f, -0.0f, 1.0f, -1.0f, large, -large, INFINITY, -INFINITY}) add(a,b);
    }
    std::uint32_t state = 0x3bcd2981u;
    for (unsigned i = 0; i < 65536; ++i) {
        state = state * 1664525u + 1013904223u;
        const float a = Value(state);
        state = state * 1664525u + 1013904223u;
        add(a, Value(state));
    }
    const std::string source = std::string("#version 450 core\n") + foreverviewer::NativeShadowCasterHalfExportShader() + R"glsl(
layout(location=0) in uvec2 inputWords;
out float result;
void main() {
    result = nativeShadowBiasRtz(uintBitsToFloat(inputWords.x), uintBitsToFloat(inputWords.y));
    gl_Position = vec4(0.0,0.0,0.0,1.0);
}
)glsl";
    const char *text = source.c_str();
    GLuint shader = glCreateShader(GL_VERTEX_SHADER);
    glShaderSource(shader, 1, &text, nullptr); glCompileShader(shader);
    GLint success = 0; glGetShaderiv(shader, GL_COMPILE_STATUS, &success);
    if (!success) {
        std::array<char,4096> log{}; glGetShaderInfoLog(shader, log.size(), nullptr, log.data());
        throw std::runtime_error(log.data());
    }
    GLuint program = glCreateProgram(); glAttachShader(program, shader);
    const char *varyings[]{"result"}; glTransformFeedbackVaryings(program, 1, varyings, GL_INTERLEAVED_ATTRIBS);
    glLinkProgram(program); glGetProgramiv(program, GL_LINK_STATUS, &success);
    Check(success, "Shadow export link"); glUseProgram(program);
    GLuint vao = 0, input = 0, output = 0, framebuffer = 0, color = 0;
    glGenFramebuffers(1, &framebuffer); glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glGenRenderbuffers(1, &color); glBindRenderbuffer(GL_RENDERBUFFER, color);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, 1, 1);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, color);
    Check(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE, "Shadow export framebuffer");
    glGenVertexArrays(1, &vao); glBindVertexArray(vao);
    glGenBuffers(1, &input); glBindBuffer(GL_ARRAY_BUFFER, input);
    glBufferData(GL_ARRAY_BUFFER, inputs.size()*sizeof(inputs[0]), inputs.data(), GL_STATIC_DRAW);
    glEnableVertexAttribArray(0); glVertexAttribIPointer(0, 2, GL_UNSIGNED_INT, sizeof(inputs[0]), nullptr);
    glGenBuffers(1, &output); glBindBuffer(GL_TRANSFORM_FEEDBACK_BUFFER, output);
    glBufferData(GL_TRANSFORM_FEEDBACK_BUFFER, inputs.size()*4, nullptr, GL_STREAM_READ);
    glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, output);
    glEnable(GL_RASTERIZER_DISCARD); glBeginTransformFeedback(GL_POINTS);
    glDrawArrays(GL_POINTS, 0, static_cast<GLsizei>(inputs.size())); glEndTransformFeedback(); glDisable(GL_RASTERIZER_DISCARD);
    std::vector<std::uint32_t> results(inputs.size());
    glGetBufferSubData(GL_TRANSFORM_FEEDBACK_BUFFER, 0, results.size()*4, results.data());
    Check(glGetError() == GL_NO_ERROR, "Shadow export GL error");
    const int rounding = std::fegetround();
    Check(std::fesetround(FE_TOWARDZERO) == 0, "Directed reference rounding");
    std::size_t failed = inputs.size();
    std::uint32_t expected = 0;
    for (std::size_t i = 0; i < inputs.size(); ++i) {
        const float reference = Reference(Value(inputs[i][0]), Value(inputs[i][1]));
        if (std::isnan(reference) ? !std::isnan(Value(results[i])) : results[i] != Bits(reference)) {
            failed = i; expected = Bits(reference); break;
        }
    }
    Check(std::fesetround(rounding) == 0, "Restore reference rounding");
    glDeleteBuffers(1, &input); glDeleteBuffers(1, &output); glDeleteVertexArrays(1, &vao);
    glDeleteRenderbuffers(1, &color); glDeleteFramebuffers(1, &framebuffer);
    glDeleteProgram(program); glDeleteShader(shader);
    if (failed != inputs.size()) {
        std::cerr << "Inputs " << std::hex << inputs[failed][0] << ' ' << inputs[failed][1]
            << " produced " << results[failed] << ", expected " << expected << std::dec << '\n';
        throw std::runtime_error("Fused shadow export differs at a binary16 boundary");
    }
    return inputs.size();
}
} // namespace

int main() {
    try {
        EGLDisplay display = eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
        Check(eglInitialize(display, nullptr, nullptr) && eglBindAPI(EGL_OPENGL_API), "EGL initialization");
        const EGLint attributes[]{EGL_CONTEXT_MAJOR_VERSION,4,EGL_CONTEXT_MINOR_VERSION,5,
            EGL_CONTEXT_OPENGL_PROFILE_MASK,EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT,EGL_NONE};
        EGLContext context = eglCreateContext(display, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, attributes);
        Check(context != EGL_NO_CONTEXT && eglMakeCurrent(display,EGL_NO_SURFACE,EGL_NO_SURFACE,context), "EGL context");
        const auto count = Verify();
        eglMakeCurrent(display,EGL_NO_SURFACE,EGL_NO_SURFACE,EGL_NO_CONTEXT);
        eglDestroyContext(display,context); eglTerminate(display);
        std::cout << count << " shadow export pairs; all finite binary16 boundaries, F32 input denormals excluded.\n";
        return 0;
    } catch (const std::exception &error) { std::cerr << error.what() << '\n'; return 1; }
}
