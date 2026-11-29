#include "app/viewer/native_deferred_occlusion_arithmetic.h"
#include "app/viewer/native_deferred_blur_arithmetic.h"

#include <epoxy/gl.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>

#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <vector>

namespace {
void Check(bool value, const char *message) { if (!value) throw std::runtime_error(message); }
std::uint32_t Bits(float value) { std::uint32_t result; std::memcpy(&result, &value, sizeof(result)); return result; }
float Value(std::uint32_t bits) { float result; std::memcpy(&result, &bits, sizeof(result)); return result; }
float HalfValue(unsigned bits) {
    if (bits < 1024u) return std::ldexp(float(bits), -24);
    return std::ldexp(float(1024u + (bits & 1023u)), int(bits >> 10u) - 25);
}
float AlphaReference(float total) {
    if (std::isnan(total) || total >= 16.0f) return 0.0f;
    if (total <= 0.0f) return 1.0f;
    // Search exactly representable input boundaries, independently of the
    // product's subtraction residual and IEEE exponent/fraction conversion.
    unsigned low = 0, high = 0x3c00u;
    while (low < high) {
        const unsigned middle = (low + high + 1u) / 2u;
        if (total <= 16.0f * (1.0f - HalfValue(middle))) low = middle;
        else high = middle - 1u;
    }
    return HalfValue(low);
}
float Product(float a, float b) {
    volatile float result = (b == 0.0f ? 0.0f : a) * (a == 0.0f ? 0.0f : b);
    return result;
}
float Add(float a, float b) { volatile float result = a + b; return result; }
float Fma(float a, float b, float c) {
    return std::fma(b == 0.0f ? 0.0f : a, a == 0.0f ? 0.0f : b, c);
}

std::size_t Verify() {
    using Case = std::array<float, 10>;
    std::vector<Case> inputs;
    for (unsigned half = 0; half <= 0x3c00u; ++half) {
        const float boundary = 16.0f * (1.0f - HalfValue(half));
        for (float value : {std::nextafter(boundary, -INFINITY), boundary, std::nextafter(boundary, INFINITY)}) {
            if (std::fpclassify(value) != FP_SUBNORMAL) inputs.push_back({0, 0, 0, value});
        }
    }
    for (float value : {0.0f, -0.0f, 16.0f, -1.0f, 32.0f,
            std::numeric_limits<float>::min(), -std::numeric_limits<float>::min(),
            INFINITY, -INFINITY, std::numeric_limits<float>::quiet_NaN()}) inputs.push_back({0, 0, 0, value});
    std::uint32_t state = 0x71af658bu;
    auto random = [&]() { state = state * 1664525u + 1013904223u; return state; };
    for (unsigned i = 0; i < 65536u; ++i) {
        const auto word = random();
        const unsigned exponent = (word >> 23u) & 255u;
        if (exponent > 0u && exponent < 255u) inputs.push_back({0, 0, 0, Value(word)});
    }
    // Finite cancellation and separate-divisor cases distinguish the native
    // multiply/FMA order from its algebraically equal reversed contraction.
    for (unsigned i = 0; i < 8192u; ++i) {
        Case row{};
        for (float &value : row) value = float(int(random() % 2000001u) - 1000000) / 1024.0f;
        row[3] = 0.0f;
        if (i % 8u == 0u) row[i % row.size()] = 0.0f;
        inputs.push_back(row);
    }
    inputs.push_back({0, 1, 2, 0, INFINITY, 0, 1, 0, INFINITY, -1});
    inputs.push_back({1, 0, 0, 0, 0, INFINITY, 1, INFINITY, -INFINITY, -1});
    const std::string source = std::string("#version 450 core\n") +
        foreverviewer::NativeDeferredOcclusionArithmeticShader() +
        foreverviewer::NativeDeferredBlurArithmeticShader() + R"glsl(
layout(location=0) in vec4 pointAndTotal;
layout(location=1) in vec3 scale;
layout(location=2) in vec3 offset;
out vec4 projected;
out float alpha;
out vec4 firstPair;
out float predicted;
void main() {
    projected = nativeOcclusionProjection(vec4(pointAndTotal.xy, pointAndTotal.zz), scale, offset);
    alpha = nativeOcclusionAlphaRtz(pointAndTotal.w);
    firstPair = nativeBlurFirstPair(pointAndTotal, vec4(offset, scale.z), scale.x, scale.y);
    predicted = nativeDepthPrediction(pointAndTotal.x, scale.x, pointAndTotal.y, scale.y, pointAndTotal.z);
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
    const char *varyings[]{"projected", "alpha", "firstPair", "predicted"};
    glTransformFeedbackVaryings(program, 4, varyings, GL_INTERLEAVED_ATTRIBS);
    glLinkProgram(program); glGetProgramiv(program, GL_LINK_STATUS, &success);
    Check(success, "Native AO arithmetic program did not link"); glUseProgram(program);
    GLuint vao = 0, input = 0, output = 0, framebuffer = 0, color = 0;
    glGenFramebuffers(1, &framebuffer); glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glGenRenderbuffers(1, &color); glBindRenderbuffer(GL_RENDERBUFFER, color);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, 1, 1);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, color);
    Check(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE, "Native AO arithmetic framebuffer incomplete");
    glGenVertexArrays(1, &vao); glBindVertexArray(vao);
    glGenBuffers(1, &input); glBindBuffer(GL_ARRAY_BUFFER, input);
    glBufferData(GL_ARRAY_BUFFER, inputs.size() * sizeof(Case), inputs.data(), GL_STATIC_DRAW);
    for (unsigned i = 0; i < 3; ++i) {
        glEnableVertexAttribArray(i);
        glVertexAttribPointer(i, i == 0 ? 4 : 3, GL_FLOAT, GL_FALSE, sizeof(Case),
            reinterpret_cast<void *>((i == 0 ? 0u : i == 1 ? 4u : 7u) * sizeof(float)));
    }
    glGenBuffers(1, &output); glBindBuffer(GL_TRANSFORM_FEEDBACK_BUFFER, output);
    glBufferData(GL_TRANSFORM_FEEDBACK_BUFFER, inputs.size() * 10 * sizeof(float), nullptr, GL_STREAM_READ);
    glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, output);
    glEnable(GL_RASTERIZER_DISCARD); glBeginTransformFeedback(GL_POINTS);
    glDrawArrays(GL_POINTS, 0, static_cast<GLsizei>(inputs.size())); glEndTransformFeedback(); glDisable(GL_RASTERIZER_DISCARD);
    std::vector<std::array<float, 10>> results(inputs.size());
    glGetBufferSubData(GL_TRANSFORM_FEEDBACK_BUFFER, 0, results.size() * sizeof(results[0]), results.data());
    Check(glGetError() == GL_NO_ERROR, "Native AO arithmetic GL error");
    for (std::size_t i = 0; i < inputs.size(); ++i) {
        const auto &p = inputs[i];
        const float divisor = Product(p[2], Add(p[6], p[9]));
        const std::array<float, 10> expected{{Fma(p[0], p[4], Product(p[2], p[7])),
            Fma(p[1], p[5], Product(p[2], p[8])), divisor, divisor, AlphaReference(p[3]),
            Fma(p[0], p[4], Product(p[7], p[5])), Fma(p[1], p[4], Product(p[8], p[5])),
            Fma(p[2], p[4], Product(p[9], p[5])), Fma(p[3], p[4], Product(p[6], p[5])),
            std::fma(p[1], p[5], std::fma(p[0], p[4], p[2]))}};
        for (unsigned component = 0; component < expected.size(); ++component) {
            const auto a = results[i][component], b = expected[component];
            if (Bits(a) == Bits(b) || (a == 0.0f && b == 0.0f) || (std::isnan(a) && std::isnan(b))) continue;
            std::cerr << "Case " << i << " component " << component << ": " << std::hex << Bits(a)
                << " != " << Bits(b) << std::dec << '\n';
            throw std::runtime_error("Native AO arithmetic contract changed");
        }
    }
    glDeleteBuffers(1, &input); glDeleteBuffers(1, &output); glDeleteVertexArrays(1, &vao);
    glDeleteRenderbuffers(1, &color); glDeleteFramebuffers(1, &framebuffer);
    glDeleteProgram(program); glDeleteShader(shader);
    return inputs.size();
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
        std::cout << count << " native AO/blur arithmetic cases; F32 denormals and signed-zero identity excluded.\n";
        return 0;
    } catch (const std::exception &error) { std::cerr << error.what() << '\n'; return 1; }
}
