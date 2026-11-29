#include "app/viewer/native_gl_deferred_effects.h"
#include "app/viewer/native_deferred_occlusion.h"

#include <EGL/egl.h>
#include <EGL/eglext.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <vector>

namespace {
using namespace foreverviewer;
constexpr int kWidth = 64, kHeight = 48;
void Check(bool condition, const char *message) { if (!condition) throw std::runtime_error(message); }
GLuint Compile(GLenum stage, const std::string &source) {
    GLuint shader = glCreateShader(stage);
    const char *text = source.c_str(); glShaderSource(shader, 1, &text, nullptr); glCompileShader(shader);
    GLint success = 0; glGetShaderiv(shader, GL_COMPILE_STATUS, &success);
    Check(success, "Reference effect shader compile failed"); return shader;
}
GLuint ReferenceProgram(unsigned index, NativeDeferredOcclusionArithmetic ao, NativeDeferredBlurArithmetic blur) {
    GLuint vertex = Compile(GL_VERTEX_SHADER, index == 0 ? NativeDeferredOcclusionVertexShader() : NativeDeferredBlurVertexShader());
    GLuint pixel = Compile(GL_FRAGMENT_SHADER, index == 0 ? NativeDeferredOcclusionFragmentShaderForDevice(ao)
        : NativeDeferredBlurFragmentShaderForDevice(index == 1 ? 15 : 21, blur));
    GLuint program = glCreateProgram(); glAttachShader(program, vertex); glAttachShader(program, pixel); glLinkProgram(program);
    GLint success = 0; glGetProgramiv(program, GL_LINK_STATUS, &success);
    Check(success, "Reference effect link failed"); glDeleteShader(vertex); glDeleteShader(pixel); return program;
}
GLuint Texture(GLint internal, GLenum format, GLenum type, const void *data) {
    GLuint texture = 0; glGenTextures(1, &texture); glBindTexture(GL_TEXTURE_2D, texture);
    glTexImage2D(GL_TEXTURE_2D, 0, internal, kWidth, kHeight, 0, format, type, data);
    // Intentionally different from the prepared sampler object.
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    return texture;
}
std::vector<unsigned char> Read() {
    std::vector<unsigned char> result(kWidth * kHeight * 4);
    glReadPixels(0, 0, kWidth, kHeight, GL_RGBA, GL_UNSIGNED_BYTE, result.data()); return result;
}
constexpr std::array<GLenum, 17> kDisabled{{GL_DEPTH_TEST, GL_STENCIL_TEST, GL_BLEND, GL_DITHER,
    GL_FRAMEBUFFER_SRGB, GL_RASTERIZER_DISCARD, GL_PRIMITIVE_RESTART, GL_PRIMITIVE_RESTART_FIXED_INDEX,
    GL_COLOR_LOGIC_OP, GL_SAMPLE_ALPHA_TO_COVERAGE, GL_SAMPLE_ALPHA_TO_ONE, GL_SAMPLE_COVERAGE,
    GL_SAMPLE_MASK, GL_DEPTH_CLAMP, GL_POLYGON_OFFSET_FILL, GL_CLIP_DISTANCE0, GL_CLIP_DISTANCE7}};
void ReferenceState() {
    glClipControl(GL_LOWER_LEFT, GL_NEGATIVE_ONE_TO_ONE);
    glFrontFace(GL_CCW); glProvokingVertex(GL_FIRST_VERTEX_CONVENTION);
    for (auto state : kDisabled) glDisable(state);
    for (unsigned plane = 0; plane < 8; ++plane) glDisable(GL_CLIP_DISTANCE0 + plane);
    glPolygonMode(GL_FRONT_AND_BACK, GL_FILL); glDepthMask(GL_FALSE);
    if (epoxy_has_gl_extension("GL_EXT_depth_bounds_test")) glDisable(GL_DEPTH_BOUNDS_TEST_EXT);
}
void Clear(GLuint texture) {
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
    glDisable(GL_SCISSOR_TEST); glDisable(GL_RASTERIZER_DISCARD); glDisable(GL_FRAMEBUFFER_SRGB); glDisable(GL_DITHER);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    const GLfloat color[]{0.2f, 0.4f, 0.6f, 0.3f}; glClearBufferfv(GL_COLOR, 0, color);
}
void ReferenceDraw(GLuint program, const NativeGlDeferredEffectGeometry &geometry,
        const NativeGlDeferredEffectParameters &parameters, const NativeGlDeferredEffectRaster &raster) {
    const unsigned index = static_cast<unsigned>(parameters.effect);
    ReferenceState();
    glUseProgram(program);
    glUniform4fv(glGetUniformLocation(program, "nativeVertex"), index == 0 ? 13 : 8, parameters.vertex[0].data());
    glUniform4fv(glGetUniformLocation(program, "nativePixel"), index == 0 ? 12 : index == 1 ? 9 : 11, parameters.pixel[0].data());
    glUniform1i(glGetUniformLocation(program, "depthMap"), 0);
    glUniform1i(glGetUniformLocation(program, index == 0 ? "normalMap" : "colorMap"), 1);
    if (index == 0) glUniform1i(glGetUniformLocation(program, "randomMap"), 2);
    for (unsigned unit = 0; unit < (index == 0 ? 3u : 2u); ++unit) {
        glActiveTexture(GL_TEXTURE0 + unit); glBindTexture(GL_TEXTURE_2D, parameters.textures[unit].texture);
        glBindSampler(unit, parameters.textures[unit].sampler);
    }
    if (raster.cullFace) { glEnable(GL_CULL_FACE); glCullFace(raster.cullFace); }
    else glDisable(GL_CULL_FACE);
    glViewportIndexedf(0, raster.viewport[0], raster.viewport[1], raster.viewport[2], raster.viewport[3]);
    glDepthRange(raster.depthRange[0], raster.depthRange[1]);
    glEnable(GL_SCISSOR_TEST); glScissor(raster.scissor[0], raster.scissor[1], raster.scissor[2], raster.scissor[3]);
    glColorMask(raster.colorMask & 1, raster.colorMask & 2, raster.colorMask & 4, raster.colorMask & 8);
    glBindVertexArray(geometry.vertexArray);
    if (geometry.indexType) glDrawElementsBaseVertex(geometry.primitive, geometry.count, geometry.indexType,
        reinterpret_cast<const void *>(geometry.offset), geometry.baseVertex);
    else glDrawArrays(geometry.primitive, static_cast<GLint>(geometry.offset), geometry.count);
}
void Poison(GLuint sampler, GLuint texture) {
    glClipControl(GL_UPPER_LEFT, GL_ZERO_TO_ONE); glFrontFace(GL_CW);
    glProvokingVertex(GL_LAST_VERTEX_CONVENTION); glPolygonMode(GL_FRONT_AND_BACK, GL_LINE);
    for (auto state : kDisabled) glEnable(state);
    for (unsigned plane = 0; plane < 8; ++plane) glEnable(GL_CLIP_DISTANCE0 + plane);
    glDepthFunc(GL_NEVER); glDepthMask(GL_TRUE); glBlendFunc(GL_ZERO, GL_ZERO);
    if (epoxy_has_gl_extension("GL_EXT_depth_bounds_test")) glEnable(GL_DEPTH_BOUNDS_TEST_EXT);
    glLogicOp(GL_CLEAR); glPrimitiveRestartIndex(1); glSampleMaski(0, 0); glSampleCoverage(0, GL_FALSE);
    glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE); glDisable(GL_SCISSOR_TEST);
    glScissor(0, 0, 0, 0); glViewport(0, 0, 1, 1); glDepthRange(0.25, 0.75);
    glCullFace(GL_FRONT_AND_BACK); glEnable(GL_CULL_FACE);
    for (unsigned unit = 0; unit < 7; ++unit) {
        glActiveTexture(GL_TEXTURE0 + unit); glBindTexture(GL_TEXTURE_2D, texture); glBindSampler(unit, sampler);
    }
    glBindVertexArray(0); glUseProgram(0);
}

GLuint ShadowReferenceProgram(unsigned count) {
    GLuint vertex = Compile(GL_VERTEX_SHADER, NativeDeferredManualShadowVertexShader(count));
    GLuint pixel = Compile(GL_FRAGMENT_SHADER, NativeDeferredManualShadowFragmentShader(count));
    GLuint program = glCreateProgram(); glAttachShader(program, vertex); glAttachShader(program, pixel); glLinkProgram(program);
    GLint success = 0; glGetProgramiv(program, GL_LINK_STATUS, &success);
    Check(success, "Reference manual shadow link failed"); glDeleteShader(vertex); glDeleteShader(pixel); return program;
}
void ShadowReferenceDraw(GLuint program, const NativeGlDeferredEffectGeometry &geometry,
        const NativeGlDeferredManualShadowParameters &p, const NativeGlDeferredEffectRaster &raster) {
    ReferenceState(); glUseProgram(program);
    auto uniform = [&](const char *name, unsigned count, const float *data) {
        glUniform4fv(glGetUniformLocation(program, name), count, data);
    };
    uniform("uProjection", 4, p.projection[0].data()); uniform("uDepthTexCoord", 2, p.depthTexCoord[0].data());
    uniform("uShadowOrigin", p.shadowCount, p.constants.origin[0].data());
    uniform("uShadowU", p.shadowCount, p.constants.u[0].data()); uniform("uShadowV", p.shadowCount, p.constants.v[0].data());
    uniform("uShadowTranslation", p.shadowCount, p.constants.translation[0].data());
    uniform("uDepthRange", 1, p.constants.depthRange.data());
    if (p.shadowCount > 1) uniform("uShadowWeights", p.shadowCount / 2, p.constants.weights[0].data());
    uniform("uShadowCorners", p.shadowCount * 2, p.corners[0].data());
    uniform("uShadowDimensions", p.shadowCount, p.dimensions[0].data());
    glUniform1i(glGetUniformLocation(program, "uDepth"), 0);
    const GLint units[]{1,2,3,4,5,6}; glUniform1iv(glGetUniformLocation(program, "uShadows"), p.shadowCount, units);
    for (unsigned unit = 0; unit <= p.shadowCount; ++unit) {
        const auto &t = unit ? p.shadows[unit - 1] : p.depth;
        glActiveTexture(GL_TEXTURE0 + unit); glBindTexture(GL_TEXTURE_2D, t.texture); glBindSampler(unit, t.sampler);
    }
    glViewportIndexedf(0, raster.viewport[0], raster.viewport[1], raster.viewport[2], raster.viewport[3]);
    glDepthRange(raster.depthRange[0], raster.depthRange[1]);
    glEnable(GL_SCISSOR_TEST); glScissor(raster.scissor[0], raster.scissor[1], raster.scissor[2], raster.scissor[3]);
    glColorMask(raster.colorMask & 1, raster.colorMask & 2, raster.colorMask & 4, raster.colorMask & 8);
    if (raster.cullFace) { glEnable(GL_CULL_FACE); glCullFace(raster.cullFace); } else glDisable(GL_CULL_FACE);
    glBindVertexArray(geometry.vertexArray);
    if (geometry.indexType) glDrawElementsBaseVertex(geometry.primitive, geometry.count, geometry.indexType,
        reinterpret_cast<const void *>(geometry.offset), geometry.baseVertex);
    else glDrawArrays(geometry.primitive, static_cast<GLint>(geometry.offset), geometry.count);
}

float ShadowCpu(const NativeGlDeferredManualShadowParameters &p, const std::array<std::vector<float>, 6> &maps) {
    const float z = std::fma(0.5f, p.constants.depthRange[3], p.constants.depthRange[0]);
    float light = 0;
    for (unsigned i = 0; i < p.shadowCount; ++i) {
        std::array<float, 3> tc{};
        for (unsigned j = 0; j < 3; ++j) tc[j] = std::fma(p.constants.origin[i][j], z, p.constants.translation[i][j]);
        const auto sample = [&](float x, float y) {
            // Keep this CPU point-sampler oracle away from driver coordinate
            // rounding boundaries; native full-frame targets test the GPU path.
            Check(std::floor(double(x) * kWidth) == std::floor(x * kWidth) &&
                std::floor(double(y) * kHeight) == std::floor(y * kHeight), "Ambiguous CPU point-sampler input");
            const int column = std::clamp(static_cast<int>(std::floor(x * kWidth)), 0, kWidth - 1);
            const int row = std::clamp(static_cast<int>(std::floor(y * kHeight)), 0, kHeight - 1);
            const float delta = maps[i][row * kWidth + column] - tc[2];
            return -delta >= 0 ? 0.0f : 1.0f;
        };
        const auto &top = p.corners[2 * i], &bottom = p.corners[2 * i + 1], &d = p.dimensions[i];
        const float tl = sample(tc[0] + top[0], tc[1] + top[1]);
        const float tr = sample(tc[0] + top[3], tc[1] + top[2]);
        const float bl = sample(tc[0] + bottom[0], tc[1] + bottom[1]);
        const float br = sample(tc[0] + bottom[3], tc[1] + bottom[2]);
        const float sx = std::fma(tc[0], d[0], d[2]), sy = std::fma(tc[1], d[1], d[2]);
        const float x = sx - std::floor(sx), y = sy - std::floor(sy);
        const float upper = std::fma(x, tr - tl, tl), lower = std::fma(x, br - bl, bl);
        const float value = std::fma(y, lower - upper, upper);
        if (i == 0) light = value;
        else {
            const auto &w = p.constants.weights[(i - 1) / 2];
            const unsigned offset = ((i - 1) % 2) * 2;
            const float weight = std::clamp(std::fma(z, w[offset], w[offset + 1]), 0.0f, 1.0f);
            light = std::fma(weight, value - light, light);
        }
    }
    int exponent = 0;
    std::frexp(light, &exponent);
    const double quantum = std::ldexp(1.0, std::max(-24, exponent - 11));
    return static_cast<float>(std::floor(light / quantum) * quantum);
}

void VerifyShadowFma(GLuint vao) {
    std::array<std::vector<float>, 3> values;
    std::array<GLuint, 3> textures{};
    std::uint32_t seed = 0x9157ab3u;
    for (unsigned i = 0; i < 3; ++i) {
        values[i].resize(kWidth * kHeight * 4);
        for (auto &value : values[i]) {
            seed = seed * 1664525u + 1013904223u;
            const std::uint32_t bits = (seed & 0x807fffffu) | (static_cast<std::uint32_t>(120 + (seed >> 24) % 10) << 23);
            std::memcpy(&value, &bits, sizeof(value));
        }
        if (i < 2) {
            const float inf = std::numeric_limits<float>::infinity(), nan = std::numeric_limits<float>::quiet_NaN();
            const std::array<float, 4> special = i == 0 ? std::array<float,4>{0,inf,0,nan} : std::array<float,4>{inf,0,nan,0};
            std::copy(special.begin(), special.end(), values[i].begin());
        }
        textures[i] = Texture(GL_RGBA32F, GL_RGBA, GL_FLOAT, values[i].data());
        glActiveTexture(GL_TEXTURE0 + i); glBindTexture(GL_TEXTURE_2D, textures[i]); glBindSampler(i, 0);
    }
    const GLuint output = Texture(GL_RGBA32F, GL_RGBA, GL_FLOAT, nullptr);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, output, 0);
    // Texture() changes the currently active binding.
    for (unsigned i = 0; i < 3; ++i) { glActiveTexture(GL_TEXTURE0 + i); glBindTexture(GL_TEXTURE_2D, textures[i]); }
    const GLuint vertex = Compile(GL_VERTEX_SHADER, "#version 330 core\nlayout(location=0) in vec3 p; void main(){gl_Position=vec4(p,1);}");
    const GLuint pixel = Compile(GL_FRAGMENT_SHADER, std::string("#version 330 core\n#extension GL_ARB_gpu_shader5 : require\n") +
        "uniform sampler2D aMap,bMap,cMap; out vec4 color;\n" + NativeDeferredManualShadowArithmeticShader() + R"glsl(
void main() {
    ivec2 p = ivec2(gl_FragCoord.xy);
    vec4 a = texelFetch(aMap,p,0), b = texelFetch(bMap,p,0), c = texelFetch(cMap,p,0);
    color = vec4(shadowFma(a.xyz,b.xyz,c.xyz), shadowFma(a.w,b.w,c.w));
}
)glsl");
    const GLuint program = glCreateProgram(); glAttachShader(program, vertex); glAttachShader(program, pixel); glLinkProgram(program);
    GLint success = 0; glGetProgramiv(program, GL_LINK_STATUS, &success); Check(success, "Shadow FMA helper link failed");
    glUseProgram(program);
    glUniform1i(glGetUniformLocation(program, "aMap"), 0); glUniform1i(glGetUniformLocation(program, "bMap"), 1);
    glUniform1i(glGetUniformLocation(program, "cMap"), 2);
    ReferenceState(); glDisable(GL_CULL_FACE); glDisable(GL_SCISSOR_TEST);
    glViewport(0,0,kWidth,kHeight); glDepthRange(0,1); glColorMask(GL_TRUE,GL_TRUE,GL_TRUE,GL_TRUE);
    glBindVertexArray(vao); glDrawArrays(GL_TRIANGLE_STRIP,1,4);
    std::vector<float> actual(values[0].size()); glReadPixels(0,0,kWidth,kHeight,GL_RGBA,GL_FLOAT,actual.data());
    unsigned roundedProducts = 0;
    for (unsigned i = 0; i < actual.size(); ++i) {
        const float a = values[0][i], b = values[1][i], c = values[2][i];
        const float expected = std::fma(b == 0 ? 0 : a, a == 0 ? 0 : b, c);
        Check(actual[i] == expected, "Manual shadow FMA differs from independent CPU FMA");
        volatile float product = a * b;
        roundedProducts += product + c != expected;
    }
    Check(roundedProducts > 500, "Shadow FMA test lacks contraction-sensitive cases");
    glUseProgram(0); glDeleteProgram(program); glDeleteShader(vertex); glDeleteShader(pixel);
    glDeleteTextures(3, textures.data()); glDeleteTextures(1, &output);
    Check(glGetError() == GL_NO_ERROR, "Shadow FMA GL error");
}

std::size_t VerifyShadow() {
    Check(NativeDeferredManualShadowVertexShader(0).empty() && NativeDeferredManualShadowFragmentShader(7).empty(),
        "Invalid manual shadow shader count accepted");
    std::vector<float> depth(kWidth * kHeight, 0.5f);
    std::array<std::vector<float>, 6> maps;
    std::array<GLuint, 7> textures{};
    textures[0] = Texture(GL_R32F, GL_RED, GL_FLOAT, depth.data());
    for (unsigned i = 0; i < maps.size(); ++i) {
        maps[i].resize(depth.size());
        for (unsigned j = 0; j < depth.size(); ++j) maps[i][j] = float((j * (i + 1) + j / kWidth + i) % 3) * 0.5f;
        textures[i + 1] = Texture(i % 2 ? GL_R16F : GL_R32F, GL_RED, GL_FLOAT, maps[i].data());
    }
    const GLuint outputs[]{Texture(GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, nullptr),
        Texture(GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, nullptr), Texture(GL_R32F, GL_RED, GL_FLOAT, nullptr)};
    GLuint samplers[2]{}; glGenSamplers(2, samplers);
    for (unsigned i = 0; i < 2; ++i) {
        glSamplerParameteri(samplers[i], GL_TEXTURE_MIN_FILTER, i ? GL_LINEAR : GL_NEAREST);
        glSamplerParameteri(samplers[i], GL_TEXTURE_MAG_FILTER, i ? GL_LINEAR : GL_NEAREST);
        glSamplerParameteri(samplers[i], GL_TEXTURE_WRAP_S, i ? GL_REPEAT : GL_CLAMP_TO_EDGE);
        glSamplerParameteri(samplers[i], GL_TEXTURE_WRAP_T, i ? GL_REPEAT : GL_CLAMP_TO_EDGE);
    }
    GLuint fbo = 0, vao = 0, vbo = 0, ibo = 0;
    glGenFramebuffers(1, &fbo); glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glGenVertexArrays(1, &vao); glBindVertexArray(vao); glGenBuffers(1, &vbo); glGenBuffers(1, &ibo);
    glBindBuffer(GL_ARRAY_BUFFER, vbo); glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ibo);
    const float vertices[][5]{{0,0,0,0,0}, {-1,-1,0,0,0}, {1,-1,0,1,0}, {-1,1,0,0,1}, {1,1,0,1,1}};
    glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0); glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(vertices[0]), nullptr);
    glEnableVertexAttribArray(1); glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(vertices[0]), reinterpret_cast<void *>(12));
    VerifyShadowFma(vao);
    NativeGlDeferredEffectGeometry geometry;
    geometry.vertexArray = vao; geometry.primitive = GL_TRIANGLE_STRIP; geometry.count = 4; geometry.offset = 1;
    NativeGlDeferredEffectRaster raster;
    raster.viewport = {0,0,kWidth,kHeight}; raster.scissor = {0,0,kWidth,kHeight};
    std::array<GLuint, 6> programs{};
    std::size_t cases = 0, partial = 0, mixed = 0;
    {
        NativeGlDeferredEffects backend(NativeDeferredOcclusionArithmetic::FusedProjectionRtzExport,
            NativeDeferredBlurArithmetic::FusedCenterPrediction);
        for (unsigned count = 1; count <= 6; ++count) {
            NativeGlDeferredManualShadowParameters p;
            p.shadowCount = count; p.depth = {textures[0], samplers[0]};
            p.projection = {{{1,0,0,0}, {0,-1,0,0}, {0,0,0,0.5f}, {0,0,0,1}}};
            p.depthTexCoord = {{{1,0,0,0}, {0,1,0,0}}};
            p.constants.depthRange = {0.125f,0,0,1.25f};
            for (unsigned i = 0; i < count; ++i) {
                p.shadows[i] = {textures[i + 1], samplers[0]};
                p.corners[2 * i] = {-0.5f/kWidth,-0.5f/kHeight,-0.5f/kHeight,0.5f/kWidth};
                p.corners[2 * i + 1] = {-0.5f/kWidth,0.5f/kHeight,0.5f/kHeight,0.5f/kWidth};
                p.dimensions[i] = {kWidth,kHeight,0.5f,1};
                if (i) {
                    p.constants.weights[(i - 1) / 2][((i - 1) % 2) * 2] = 0.625f;
                    p.constants.weights[(i - 1) / 2][((i - 1) % 2) * 2 + 1] = 0.09375f;
                }
            }
            for (unsigned sample = 0; sample < 32; ++sample) {
                for (unsigned i = 0; i < count; ++i) {
                    p.constants.origin[i] = {0.125f, -0.25f, sample % 3 == 0 ? 0.0f : 0.125f, 0};
                    p.constants.translation[i] = {float(sample + 2 * i) / 32.0f + 0.001953125f,
                        float(sample * 3 + i) / 32.0f - 0.3125f + 0.001953125f, sample % 3 == 0 ? 0.5f : 0.3125f, 9};
                }
                Clear(outputs[2]); backend.DrawManualShadow(geometry, p, raster);
                std::vector<float> actual(depth.size()); glReadPixels(0, 0, kWidth, kHeight, GL_RED, GL_FLOAT, actual.data());
                const float expected = ShadowCpu(p, maps);
                for (unsigned pixel = 0; pixel < actual.size(); ++pixel) {
                    if (actual[pixel] != expected)
                        std::cerr << "Shadow count " << count << ", sample " << sample << ", pixel " << pixel
                                  << ": " << std::hexfloat << actual[pixel] << " != " << expected << '\n';
                    Check(actual[pixel] == expected, "Manual shadow differs from CPU comparison/filter/export arithmetic");
                }
                Check(glGetError() == GL_NO_ERROR, "Manual shadow CPU comparison GL error");
                partial += expected > 0 && expected < 1; ++cases;
            }
            const auto reference = ShadowReferenceProgram(count);
            // Nonconstant varyings and asymmetric corners expose binding/order mistakes.
            for (unsigned i = 0; i < count; ++i) {
                p.constants.origin[i] = {0,0,0.125f,0};
                p.constants.u[i] = {1.25f,0,0,0}; p.constants.v[i] = {0,1.5f,0,0};
                p.constants.translation[i] = {-0.0625f * i,0.03125f * i,0.375f,0};
                p.corners[2 * i][2] -= 1.0f / kHeight;
            }
            for (unsigned shape = 0; shape < 4; ++shape) {
                geometry.indexType = shape == 0 ? 0 : shape == 2 ? GL_UNSIGNED_INT : GL_UNSIGNED_SHORT;
                geometry.primitive = shape == 0 ? GL_TRIANGLE_STRIP : GL_TRIANGLES;
                geometry.count = shape == 0 ? 4 : 6;
                geometry.offset = shape == 0 ? 1 : shape == 2 ? 4 : 2;
                geometry.baseVertex = shape == 0 ? 0 : shape == 3 ? -4 : 1;
                const unsigned add = shape == 3 ? 5 : 0;
                const std::array<std::uint32_t, 7> indices{{999,add,add+1,add+2,add+1,add+3,add+2}};
                glBindVertexArray(vao); glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ibo);
                if (shape == 2) glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(indices), indices.data(), GL_STATIC_DRAW);
                else {
                    std::array<std::uint16_t, 7> shorts{}; std::copy(indices.begin(), indices.end(), shorts.begin());
                    glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(shorts), shorts.data(), GL_STATIC_DRAW);
                }
                for (unsigned mask : {0u,7u,8u,15u}) for (GLenum cull : {GLenum(0), GLenum(GL_FRONT), GLenum(GL_BACK)}) {
                    raster.viewport = {0.25f,0.5f,kWidth-0.5f,kHeight-0.25f}; raster.scissor = {3,2,kWidth-7,kHeight-5};
                    raster.colorMask = mask; raster.cullFace = cull;
                    Clear(outputs[0]); ShadowReferenceDraw(reference, geometry, p, raster); const auto expected = Read();
                    Clear(outputs[1]); Poison(samplers[1], textures[0]); backend.DrawManualShadow(geometry, p, raster);
                    const auto actual = Read();
                    Check(actual == expected, "Prepared shadow differs from independent GL binding");
                    for (unsigned pixel = 0; pixel < depth.size(); ++pixel) mixed += actual[pixel * 4] != actual[0];
                    Check(glGetError() == GL_NO_ERROR, "Manual shadow binding GL error");
                    GLint program = 0; glGetIntegerv(GL_CURRENT_PROGRAM, &program);
                    if (programs[count - 1]) Check(programs[count - 1] == static_cast<GLuint>(program), "Shadow program was not reused");
                    programs[count - 1] = program; ++cases;
                }
            }
            glDeleteProgram(reference);
            auto bad = p; bad.shadows[count - 1].sampler = 0;
            bool rejected = false;
            try { backend.DrawManualShadow(geometry, bad, raster); } catch (const std::invalid_argument &) { rejected = true; }
            Check(rejected, "Missing shadow sampler accepted");
            for (unsigned invalid : {0u, 7u}) {
                bad = p; bad.shadowCount = invalid; rejected = false;
                try { backend.DrawManualShadow(geometry, bad, raster); } catch (const std::invalid_argument &) { rejected = true; }
                Check(rejected, "Invalid shadow count accepted");
            }
            geometry.indexType = 0; geometry.primitive = GL_TRIANGLE_STRIP; geometry.count = 4; geometry.offset = 1; geometry.baseVertex = 0;
            raster.viewport = {0,0,kWidth,kHeight}; raster.scissor = {0,0,kWidth,kHeight}; raster.colorMask = 15; raster.cullFace = 0;
        }
    }
    glUseProgram(0);
    for (auto program : programs) Check(!glIsProgram(program), "Native shadow program leaked");
    Check(partial > 50 && mixed > 10000, "Shadow tests lack partial light/spatial coverage");
    for (auto texture : textures) Check(glIsTexture(texture), "Shadow backend deleted caller texture");
    for (auto sampler : samplers) Check(glIsSampler(sampler), "Shadow backend deleted caller sampler");
    glDeleteTextures(textures.size(), textures.data()); glDeleteTextures(3, outputs); glDeleteSamplers(2, samplers);
    glDeleteFramebuffers(1, &fbo); glDeleteVertexArrays(1, &vao); glDeleteBuffers(1, &vbo); glDeleteBuffers(1, &ibo);
    Check(glGetError() == GL_NO_ERROR, "Shadow cleanup GL error");
    return cases;
}

std::size_t Verify() {
    std::vector<float> depth(kWidth * kHeight);
    std::vector<std::uint32_t> normals(depth.size());
    std::vector<unsigned char> color(depth.size() * 4), noise(color.size());
    for (unsigned i = 0; i < depth.size(); ++i) {
        depth[i] = float(1 + (i * 17) % 53) / 64.0f;
        normals[i] = 512u | (1023u << 10u) | (512u << 20u);
        for (unsigned channel = 0; channel < 4; ++channel) {
            color[i * 4 + channel] = static_cast<unsigned char>(i * (3 + channel * 2) + channel * 29);
            noise[i * 4 + channel] = static_cast<unsigned char>(i * 37 + channel * 59);
        }
    }
    const GLuint textures[]{Texture(GL_R32F, GL_RED, GL_FLOAT, depth.data()),
        Texture(GL_RGB10_A2, GL_RGBA, GL_UNSIGNED_INT_2_10_10_10_REV, normals.data()),
        Texture(GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, noise.data()),
        Texture(GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, color.data()),
        Texture(GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, nullptr), Texture(GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, nullptr)};
    GLuint samplers[3]{}; glGenSamplers(3, samplers);
    for (unsigned i = 0; i < 3; ++i) {
        glSamplerParameteri(samplers[i], GL_TEXTURE_MIN_FILTER, i == 2 ? GL_LINEAR : GL_NEAREST);
        glSamplerParameteri(samplers[i], GL_TEXTURE_MAG_FILTER, i == 2 ? GL_LINEAR : GL_NEAREST);
        glSamplerParameteri(samplers[i], GL_TEXTURE_WRAP_S, i == 1 ? GL_REPEAT : GL_CLAMP_TO_EDGE);
        glSamplerParameteri(samplers[i], GL_TEXTURE_WRAP_T, i == 1 ? GL_REPEAT : GL_CLAMP_TO_EDGE);
    }
    GLuint framebuffer = 0, vao = 0, vbo = 0, ibo = 0;
    glGenFramebuffers(1, &framebuffer); glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glGenVertexArrays(1, &vao); glBindVertexArray(vao); glGenBuffers(1, &vbo); glGenBuffers(1, &ibo);
    glBindBuffer(GL_ARRAY_BUFFER, vbo); glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ibo);
    const float vertices[][5]{{0,0,0,0,0}, {1,-1,0,0,0}, {-1,-1,0,1,0}, {1,1,0,0,1}, {-1,1,0,1,1}};
    glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0); glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(vertices[0]), nullptr);
    glEnableVertexAttribArray(1); glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(vertices[0]), reinterpret_cast<void *>(3 * sizeof(float)));
    NativeGlDeferredEffectGeometry geometry;
    geometry.vertexArray = vao;
    Clear(textures[4]);
    const auto background = Read();
    std::size_t cases = 0, changedPixels = 0;
    for (unsigned contract = 0; contract < 2; ++contract) {
        const auto ao = contract ? NativeDeferredOcclusionArithmetic::FusedProjectionRtzExport : NativeDeferredOcclusionArithmetic::ShaderDefined;
        const auto blur = contract ? NativeDeferredBlurArithmetic::FusedCenterPrediction : NativeDeferredBlurArithmetic::ShaderDefined;
        std::array<GLuint, 3> programs{};
        {
            NativeGlDeferredEffects backend(ao, blur);
            for (unsigned stage = 0; stage < 3; ++stage) {
                NativeGlDeferredEffectParameters p;
                p.effect = static_cast<NativeGlDeferredEffect>(stage);
                p.vertex[0] = {-1,0,0,0}; p.vertex[1] = {0,stage == 0 ? 1.0f : -1.0f,0,0};
                p.vertex[2] = {0,0,0.5f,0.5f}; p.vertex[3] = {0,0,0,1};
                p.vertex[4] = {1,0,0,0.5f / kWidth};
                p.vertex[5] = {0,stage == 0 ? -1.0f : 1.0f,0,stage == 0 ? 1.0f + 0.5f / kHeight : 0.5f / kHeight};
                p.textures[0] = {textures[0], samplers[0]};
                p.textures[1] = {textures[stage == 0 ? 1 : 3], samplers[0]};
                p.textures[2] = {textures[2], samplers[1]};
                if (stage == 0) {
                    p.vertex[6] = {kWidth,kHeight,0.5f,1}; p.vertex[7] = {kWidth,kHeight,0.5f,1};
                    const auto constants = BuildNativeDeferredOcclusionConstants({0,-0.8f,-0.6f,0.1f,0.8f,0.6f,100},
                        kWidth, kHeight, false, true, 1.0f);
                    std::copy(constants.vertex.begin(), constants.vertex.end(), p.vertex.begin() + 8);
                    std::copy(constants.pixel.begin(), constants.pixel.end(), p.pixel.begin() + 8);
                } else {
                    p.vertex[6] = p.vertex[4]; p.vertex[7] = {0,-1,0,1.0f - 0.5f / kHeight};
                    const auto constants = BuildNativeDeferredBlurConstants(stage == 1 ? 15 : 21, kWidth,kHeight,100,0.1f,1.5f,contract != 0);
                    std::copy(constants.begin(), constants.end(), p.pixel.begin());
                }
                const auto reference = ReferenceProgram(stage, ao, blur);
                for (unsigned shape = 0; shape < 4; ++shape) {
                    glBindVertexArray(vao); glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ibo);
                    if (shape == 0) {
                        geometry.primitive = GL_TRIANGLE_STRIP; geometry.count = 4;
                        geometry.indexType = 0; geometry.offset = 1; geometry.baseVertex = 0;
                    } else {
                        geometry.primitive = GL_TRIANGLES; geometry.count = 6;
                        geometry.indexType = shape == 2 ? GL_UNSIGNED_INT : GL_UNSIGNED_SHORT;
                        geometry.offset = shape == 2 ? 4 : 2; geometry.baseVertex = shape == 3 ? -4 : 1;
                        const unsigned add = shape == 3 ? 5 : 0;
                        const std::array<std::uint32_t, 7> indices{{999,add,add+1,add+2,add+1,add+3,add+2}};
                        if (shape == 2) glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(indices), indices.data(), GL_STATIC_DRAW);
                        else {
                            std::array<std::uint16_t, 7> shorts{};
                            std::copy(indices.begin(), indices.end(), shorts.begin());
                            glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(shorts), shorts.data(), GL_STATIC_DRAW);
                        }
                    }
                    for (unsigned mask : {0u, 8u, 15u}) for (GLenum cull : {GLenum(0), GLenum(GL_FRONT), GLenum(GL_BACK)}) {
                        NativeGlDeferredEffectRaster raster;
                        raster.viewport = {0.25f,0.5f,kWidth - 0.5f,kHeight - 0.25f};
                        raster.scissor = {3,2,kWidth-7,kHeight-5}; raster.colorMask = mask; raster.cullFace = cull;
                        Clear(textures[4]); ReferenceDraw(reference, geometry, p, raster);
                        const auto expected = Read();
                        Clear(textures[5]); Poison(samplers[2], textures[3]);
                        backend.Draw(geometry, p, raster);
                        const auto actual = Read();
                        Check(expected == actual, "Prepared GPU effect differs from independent state binding");
                        Check(glGetError() == GL_NO_ERROR, "Prepared effect GL error");
                        for (auto state : kDisabled) Check(!glIsEnabled(state), "Native effect left inherited state enabled");
                        GLboolean depthWrite = GL_TRUE;
                        glGetBooleanv(GL_DEPTH_WRITEMASK, &depthWrite);
                        Check(!depthWrite, "Native effect left depth writes enabled");
                        if (epoxy_has_gl_extension("GL_EXT_depth_bounds_test"))
                            Check(!glIsEnabled(GL_DEPTH_BOUNDS_TEST_EXT), "Native effect left depth bounds enabled");
                        GLint program = 0; glGetIntegerv(GL_CURRENT_PROGRAM, &program);
                        if (programs[stage]) Check(programs[stage] == static_cast<GLuint>(program), "Native effect program was not reused");
                        programs[stage] = program;
                        for (unsigned pixel = 0; pixel < depth.size(); ++pixel)
                            changedPixels += std::memcmp(actual.data() + pixel * 4, background.data() + pixel * 4, 4) != 0;
                        ++cases;
                    }
                }
                auto bad = p; bad.textures[0].sampler = 0;
                bool rejected = false;
                try { backend.Draw(geometry, bad, {}); } catch (const std::invalid_argument &) { rejected = true; }
                Check(rejected, "Missing prepared sampler accepted");
                bad = p; bad.effect = static_cast<NativeGlDeferredEffect>(99); rejected = false;
                try { backend.Draw(geometry, bad, {}); } catch (const std::invalid_argument &) { rejected = true; }
                Check(rejected, "Unknown prepared effect accepted");
                glDeleteProgram(reference);
            }
        }
        glUseProgram(0);
        for (auto program : programs) Check(!glIsProgram(program), "Native effect program leaked");
    }
    Check(changedPixels > 10000, "Effect test has no output coverage");
    for (auto texture : textures) Check(glIsTexture(texture), "Native effect deleted caller texture");
    for (auto sampler : samplers) Check(glIsSampler(sampler), "Native effect deleted caller sampler");
    glDeleteSamplers(3, samplers); glDeleteTextures(6, textures);
    glDeleteFramebuffers(1, &framebuffer); glDeleteVertexArrays(1, &vao); glDeleteBuffers(1, &vbo); glDeleteBuffers(1, &ibo);
    Check(glGetError() == GL_NO_ERROR, "Effect test cleanup GL error");
    return cases;
}
} // namespace

int main() {
    try {
        EGLDisplay display = eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
        Check(eglInitialize(display, nullptr, nullptr) && eglBindAPI(EGL_OPENGL_API), "EGL initialization failed");
        const EGLint attributes[]{EGL_CONTEXT_MAJOR_VERSION,4,EGL_CONTEXT_MINOR_VERSION,5,
            EGL_CONTEXT_OPENGL_PROFILE_MASK,EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT,EGL_NONE};
        EGLContext context = eglCreateContext(display, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, attributes);
        Check(context != EGL_NO_CONTEXT && eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context), "EGL context failed");
        const auto cases = Verify();
        const auto shadows = VerifyShadow();
        eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        eglDestroyContext(display, context); eglTerminate(display);
        std::cout << cases << " prepared GPU effect binding cases; shader arithmetic has separate native oracles.\n";
        std::cout << shadows << " manual shadow cases (192 CPU arithmetic, 288 independent bindings).\n";
        std::cout << "12288 independent shadow FMA comparisons.\n";
        return 0;
    } catch (const std::exception &error) { std::cerr << error.what() << '\n'; return 1; }
}
