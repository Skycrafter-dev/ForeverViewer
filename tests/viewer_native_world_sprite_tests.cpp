#include <epoxy/gl.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>

#include "app/viewer/native_world_sprite.h"

namespace {

std::string EmbeddedShader(const std::string &source, const char *name) {
    const std::string declaration =
            std::string("constexpr const char *") + name + " = R\"glsl(";
    const auto declarationOffset = source.find(declaration);
    const auto begin = source.find("#version", declarationOffset);
    const auto end = source.find(")glsl\";", begin);
    if (declarationOffset == std::string::npos || begin == std::string::npos ||
        end == std::string::npos) {
        throw std::runtime_error(std::string("embedded ") + name + " not found");
    }
    return source.substr(begin, end - begin);
}

std::string Between(const std::string &source, const char *first,
                    const char *last) {
    const auto begin = source.find(first);
    const auto end = source.find(last, begin);
    if (begin == std::string::npos || end == std::string::npos)
        throw std::runtime_error("production sprite shader section not found");
    return source.substr(begin, end - begin);
}

GLuint Compile(GLenum kind, const std::string &source) {
    const GLuint shader = glCreateShader(kind);
    const char *text = source.c_str();
    glShaderSource(shader, 1, &text, nullptr);
    glCompileShader(shader);
    GLint okay = GL_FALSE;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &okay);
    if (okay != GL_TRUE) {
        char log[4096]{};
        glGetShaderInfoLog(shader, sizeof(log), nullptr, log);
        throw std::runtime_error(log);
    }
    return shader;
}

void RequireClose(float actual, float expected, float tolerance,
                  const char *label) {
    if (!std::isfinite(actual) || std::abs(actual - expected) > tolerance) {
        throw std::runtime_error(std::string(label) + ": actual=" +
                std::to_string(actual) + " expected=" +
                std::to_string(expected));
    }
}

void RequireNoGlError(const char *label) {
    const GLenum error = glGetError();
    if (error != GL_NO_ERROR) {
        throw std::runtime_error(std::string(label) + ": GL=" +
                                 std::to_string(error));
    }
}

void UniformIdentity(GLuint program, const char *name) {
    constexpr std::array<float, 16u> identity{
            1, 0, 0, 0,
            0, 1, 0, 0,
            0, 0, 1, 0,
            0, 0, 0, 1};
    glUniformMatrix4fv(glGetUniformLocation(program, name), 1, GL_FALSE,
                       identity.data());
}

float FloatBits(std::uint32_t bits) {
    float result = 0.0f;
    std::memcpy(&result, &bits, sizeof(result));
    return result;
}

void TestVertexShader(const std::string &vertexSource) {
    const GLuint vertex = Compile(GL_VERTEX_SHADER, vertexSource);
    const GLuint program = glCreateProgram();
    glAttachShader(program, vertex);
    const char *varyings[]{"vWorldPosition", "vColor", "vUv", "vCloudUv"};
    glTransformFeedbackVaryings(program, 4, varyings, GL_INTERLEAVED_ATTRIBS);
    glLinkProgram(program);
    GLint linked = GL_FALSE;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (linked != GL_TRUE)
        throw std::runtime_error("native sprite vertex shader did not link");
    glUseProgram(program);

    GLuint vao = 0;
    GLuint feedback = 0;
    GLuint framebuffer = 0;
    GLuint colorBuffer = 0;
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    glGenBuffers(1, &feedback);
    glBindBuffer(GL_TRANSFORM_FEEDBACK_BUFFER, feedback);
    glBufferData(GL_TRANSFORM_FEEDBACK_BUFFER, 11 * sizeof(float), nullptr,
                 GL_STREAM_READ);
    glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, feedback);
    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glGenRenderbuffers(1, &colorBuffer);
    glBindRenderbuffer(GL_RENDERBUFFER, colorBuffer);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, 1, 1);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                              GL_RENDERBUFFER, colorBuffer);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        throw std::runtime_error("native sprite feedback framebuffer incomplete");
    glEnable(GL_RASTERIZER_DISCARD);

    UniformIdentity(program, "uModel");
    UniformIdentity(program, "uViewProjection");
    glUniform1i(glGetUniformLocation(program, "uMaterialMode"), 63);
    glUniform1i(glGetUniformLocation(program, "uSprite"), GL_TRUE);
    glUniform2ui(glGetUniformLocation(program, "uSpriteAtlasGrid"), 4u, 4u);
    glUniform1i(glGetUniformLocation(program, "uSpriteUseAtlas"), GL_TRUE);
    glUniform3f(glGetUniformLocation(program, "uCameraRight"), 1, 0, 0);
    glUniform3f(glGetUniformLocation(program, "uCameraUp"), 0, 1, 0);
    glUniform3f(glGetUniformLocation(program, "uCloudBBoxScale"), .1f, .2f,
                .25f);
    glUniform3f(glGetUniformLocation(program, "uCloudBBoxOffset"), -.2f,
                .1f, -.5f);
    glUniform3f(glGetUniformLocation(program, "uVDepEyeVisual"), 2, 3, 4);
    const std::array<float, 8u> cloudRows{
            .125f, -.25f, .5f, .75f,
            -.375f, .625f, .25f, -.5f};
    glUniform4fv(glGetUniformLocation(program, "uCloudUvRows"), 2,
                 cloudRows.data());
    glUniform1i(glGetUniformLocation(program, "uUseNativeCloudUv"), GL_TRUE);
    glVertexAttrib3f(0, 4, 2, 6);
    glVertexAttrib3f(1, 2, FloatBits(7u), .5f);
    glVertexAttrib4f(2, .2f, .3f, .4f, .5f);
    glVertexAttrib4f(4, 0, 0, 0, 1);

    const std::array<std::array<float, 2u>, 4u> corners{{
            {{0, 0}}, {{1, 0}}, {{0, 1}}, {{1, 1}}}};
    const std::array<float, 3u> center{4, 2, 6};
    const std::array<float, 3u> scale{.1f, .2f, .25f};
    const std::array<float, 3u> offset{-.2f, .1f, -.5f};
    const std::array<float, 3u> eye{2, 3, 4};
    float eyeLengthSquared = 0;
    for (unsigned axis = 0; axis < 3; ++axis) {
        const float value = (eye[axis] * scale[axis] + offset[axis]) * 2 - 1;
        eyeLengthSquared += value * value;
    }
    const float expectedAlpha = std::clamp(
            1.0f - std::sqrt(eyeLengthSquared) / 15.0f, 0.0f, 1.0f);

    for (const auto &corner : corners) {
        glVertexAttrib2fv(3, corner.data());
        glBeginTransformFeedback(GL_POINTS);
        glDrawArrays(GL_POINTS, 0, 1);
        glEndTransformFeedback();
        RequireNoGlError("ordinary sprite transform feedback");
        std::array<float, 11u> actual{};
        glGetBufferSubData(GL_TRANSFORM_FEEDBACK_BUFFER, 0, sizeof(actual),
                           actual.data());
        const std::array<float, 3u> expanded{
                center[0] + (1.0f - 2.0f * corner[0]) * .5f,
                center[1] + (2.0f * corner[1] - 1.0f), center[2]};
        for (unsigned axis = 0; axis < 3; ++axis) {
            RequireClose(actual[axis], expanded[axis], 1e-6f,
                         "ordinary sprite expanded position");
            RequireClose(actual[3 + axis],
                         std::clamp(expanded[axis] * scale[axis] +
                                            offset[axis],
                                    0.0f, 1.0f),
                         1e-6f, "ordinary sprite bbox COLOR0");
        }
        RequireClose(actual[6], expectedAlpha, 1e-6f,
                     "ordinary sprite eye COLOR0 alpha");
        const float atlasU = (3.0f + corner[0]) * .25f;
        const float atlasV = 1.0f - (1.0f + corner[1]) * .25f;
        RequireClose(actual[7], atlasU, 1e-7f, "ordinary sprite atlas U");
        RequireClose(actual[8], atlasV, 1e-7f, "ordinary sprite atlas V");
        const float cloudU = expanded[0] * cloudRows[0] +
                expanded[1] * cloudRows[1] + expanded[2] * cloudRows[2] +
                cloudRows[3];
        const float cloudV = 1.0f - (expanded[0] * cloudRows[4] +
                expanded[1] * cloudRows[5] + expanded[2] * cloudRows[6] +
                cloudRows[7]);
        RequireClose(actual[9], cloudU, 1e-6f,
                     "ordinary sprite expanded cloud U");
        RequireClose(actual[10], cloudV, 1e-6f,
                     "ordinary sprite expanded cloud V");
    }

    // Native treats a selector outside the authored atlas as tile zero, and
    // a sprite without UseTextureAtlas ignores the selector altogether.
    glVertexAttrib2f(3, 1, 1);
    for (const auto &test : std::array<std::array<unsigned, 2u>, 2u>{{
                 {{17u, GL_TRUE}}, {{7u, GL_FALSE}}}}) {
        glVertexAttrib3f(1, 2, FloatBits(test[0]), .5f);
        glUniform1i(glGetUniformLocation(program, "uSpriteUseAtlas"), test[1]);
        glBeginTransformFeedback(GL_POINTS);
        glDrawArrays(GL_POINTS, 0, 1);
        glEndTransformFeedback();
        std::array<float, 11u> actual{};
        glGetBufferSubData(GL_TRANSFORM_FEEDBACK_BUFFER, 0, sizeof(actual),
                           actual.data());
        RequireClose(actual[7], .25f, 1e-7f, "sprite atlas fallback U");
        RequireClose(actual[8], .75f, 1e-7f, "sprite atlas fallback V");
    }

    // Init reads the LocalToCamera rows directly, even with scale. Replacing
    // them with inverse-model axes or expanding in world space is different.
    constexpr std::array<float, 16u> scaledModel{
            2, 0, 0, 0, 0, 3, 0, 0, 0, 0, 4, 0, 10, 20, 30, 1};
    glUniformMatrix4fv(glGetUniformLocation(program, "uModel"), 1, GL_FALSE,
                       scaledModel.data());
    glVertexAttrib3f(1, 2, 0, .5f);
    glVertexAttrib2f(3, 0, 0);
    glBeginTransformFeedback(GL_POINTS);
    glDrawArrays(GL_POINTS, 0, 1);
    glEndTransformFeedback();
    std::array<float, 11u> scaledActual{};
    glGetBufferSubData(GL_TRANSFORM_FEEDBACK_BUFFER, 0, sizeof(scaledActual),
                       scaledActual.data());
    constexpr std::array<float, 3u> scaledWorld{20, 17, 54};
    for (unsigned axis = 0; axis < 3; ++axis) {
        RequireClose(scaledActual[axis], scaledWorld[axis], 1e-6f,
                     "native LocalToCamera scaled sprite axes");
    }
    RequireClose(scaledActual[9], 4.625f, 1e-6f,
                 "scaled sprite expanded local cloud U");
    RequireClose(scaledActual[10], 2.5f, 1e-6f,
                 "scaled sprite expanded local cloud V");
    UniformIdentity(program, "uModel");

    // Event 5573's cF10/cF11/cF12 fixture proves that the HighQ COLOR0 path
    // is independent of billboard enablement and saturates after expansion.
    constexpr std::array<float, 3u> positionM11{
            .01216590404510498f, -.32288658618927f, -.45618027448654175f};
    constexpr std::array<float, 3u> eventScale{
            .0484161302447319f, .0493837408721447f, .03930269181728363f};
    constexpr std::array<float, 3u> eventOffset{
            -.6542482972145081f, -.157871276140213f, -.4506687819957733f};
    std::array<float, 3u> eventPosition{};
    for (unsigned axis = 0; axis < 3; ++axis) {
        eventPosition[axis] = ((positionM11[axis] + 1.0f) * .5f -
                               eventOffset[axis]) / eventScale[axis];
    }
    glUniform1i(glGetUniformLocation(program, "uSprite"), GL_FALSE);
    glUniform3fv(glGetUniformLocation(program, "uCloudBBoxScale"), 1,
                 eventScale.data());
    glUniform3fv(glGetUniformLocation(program, "uCloudBBoxOffset"), 1,
                 eventOffset.data());
    glUniform3f(glGetUniformLocation(program, "uVDepEyeVisual"), 208.0f,
                3.1000022888183594f, -220.29998779296875f);
    glVertexAttrib3fv(0, eventPosition.data());
    glBeginTransformFeedback(GL_POINTS);
    glDrawArrays(GL_POINTS, 0, 1);
    glEndTransformFeedback();
    std::array<float, 11u> eventActual{};
    glGetBufferSubData(GL_TRANSFORM_FEEDBACK_BUFFER, 0, sizeof(eventActual),
                       eventActual.data());
    for (unsigned axis = 0; axis < 3; ++axis) {
        RequireClose(eventActual[3 + axis], (positionM11[axis] + 1.0f) * .5f,
                     2e-6f, "event 5573 bbox COLOR0");
    }
    RequireClose(eventActual[6], 0.0f, 1e-7f,
                 "event 5573 eye COLOR0 alpha");

    // LowQ's captured graphics ISA uses a clamped XYZ FMA chain for COLOR0
    // alpha and Y-X-Z FMA chains for cloud coordinates. It has no bbox term.
    glUniform1i(glGetUniformLocation(program, "uMaterialMode"), 64);
    glUniform1i(glGetUniformLocation(program, "uSprite"), GL_TRUE);
    glUniform1i(glGetUniformLocation(program, "uSpritePrepared"), GL_TRUE);
    std::uint32_t random = 0x42135678u;
    const auto next = [&]() {
        random = random * 1664525u + 1013904223u;
        return static_cast<float>(random >> 8u) / 16777216.0f;
    };
    for (unsigned sample = 0; sample < 512; ++sample) {
        const std::array<float, 3> color{next(), next(), next()};
        const std::array<float, 3> light{next() * 2 - 1, next() * 2 - 1, next() * 2 - 1};
        const std::array<float, 3> position{next() * 3000, next() * 500, next() * 3000};
        std::array<float, 8> rows;
        for (auto &value : rows) value = next() - .5f;
        glVertexAttrib4f(15, color[0], color[1], color[2], 1);
        glVertexAttrib3fv(12, position.data());
        const unsigned selector = sample % 20u;
        const bool atlas = (sample & 1u) != 0u;
        glVertexAttrib3f(1, 2, FloatBits(selector), .5f);
        glVertexAttrib2f(3, (sample >> 1u) & 1u, (sample >> 2u) & 1u);
        glUniform1i(glGetUniformLocation(program, "uSpriteUseAtlas"), atlas);
        glUniform3fv(glGetUniformLocation(program, "uSpecularLightDirectionVisual"), 1, light.data());
        glUniform4fv(glGetUniformLocation(program, "uCloudUvRows"), 2, rows.data());
        glBeginTransformFeedback(GL_POINTS);
        glDrawArrays(GL_POINTS, 0, 1);
        glEndTransformFeedback();
        std::array<float, 11> actual{};
        glGetBufferSubData(GL_TRANSFORM_FEEDBACK_BUFFER, 0, sizeof actual, actual.data());
        float intensity = .5f;
        for (unsigned axis = 0; axis < 3; ++axis) {
            intensity = std::fma(-light[axis], std::fma(color[axis], 2.0f, -1.0f), intensity);
            RequireClose(actual[axis], position[axis], 0, "LowQ prepared position");
        }
        RequireClose(actual[6], std::clamp(intensity, 0.0f, 1.0f), 0, "LowQ vertex intensity");
        const unsigned tile = atlas && selector < 16u ? selector : 0u;
        RequireClose(actual[7], float((tile % 4u) + ((sample >> 1u) & 1u)) * .25f,
                     0, "LowQ atlas U");
        RequireClose(actual[8], 1.0f - float((tile / 4u) + ((sample >> 2u) & 1u)) * .25f,
                     0, "LowQ atlas V");
        for (unsigned row = 0; row < 2; ++row) {
            const auto *r = rows.data() + row * 4;
            const float y = std::fma(position[1], r[1], r[3]);
            const float x = std::fma(position[0], r[0], y);
            const float z = std::fma(position[2], r[2], x);
            RequireClose(actual[9 + row], row == 0 ? z : 1.0f - z, 0, "LowQ cloud projection");
        }
    }

    glDisable(GL_RASTERIZER_DISCARD);
    if (glGetError() != GL_NO_ERROR)
        throw std::runtime_error("native sprite vertex GL error");
    glDeleteRenderbuffers(1, &colorBuffer);
    glDeleteFramebuffers(1, &framebuffer);
    glDeleteBuffers(1, &feedback);
    glDeleteVertexArrays(1, &vao);
    glDeleteProgram(program);
    glDeleteShader(vertex);
}

constexpr const char *FixtureVertex = R"glsl(#version 330 core
uniform float uFixtureAlpha;
out float vNativeFogFactor;
out vec3 vWorldNormal; out vec3 vNativeLowNormal; out float vNativeIsLighted;
out vec3 vWorldPosition; out vec3 vLocalPosition; out vec4 vColor;
out vec3 vWorldAmbientPrelight; out vec3 vWorldDirectionalPrelight;
out vec2 vUv; out vec2 vUv1; out vec2 vUv2; out vec2 vPreLightUv;
out vec2 vCloudUv; out vec2 vGrassBlend1Uv; out vec2 vGrassBlend2Uv;
out vec2 vGrassBlendMaskUv; out vec2 vGrassStripeUv;
out vec3 vWorldTangent; out vec3 vWorldBinormal; out float vTangentSign;
out vec2 vLightFromMapUv; out vec3 vVehicleLocalLighting;
out vec3 vVehicleDiffuseLighting; out vec4 vGhostOverlayColor;
out vec4 vVDepDiffuse; out vec4 vVDepEyeXW; out vec3 vCloudLightOccProjection;
void main() {
    vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    gl_Position = vec4(p * 2.0 - 1.0, 0.5, 1.0);
    vNativeFogFactor = 1.0; vWorldNormal = vec3(0,1,0);
    vNativeLowNormal = vec3(0,1,0); vNativeIsLighted = 1.0;
    vWorldPosition = vec3(0.5); vLocalPosition = vec3(0.0);
    vColor = vec4(vec3(0.5060829520225525, 0.338556706905365,
                       0.2719098627567291), uFixtureAlpha);
    vWorldAmbientPrelight = vec3(0); vWorldDirectionalPrelight = vec3(0);
    vUv = vec2(0.5); vUv1 = vec2(0); vUv2 = vec2(0); vPreLightUv = vec2(0);
    vCloudUv = vec2(0.5); vGrassBlend1Uv = vec2(0);
    vGrassBlend2Uv = vec2(0); vGrassBlendMaskUv = vec2(0);
    vGrassStripeUv = vec2(0); vWorldTangent = vec3(1,0,0);
    vWorldBinormal = vec3(0,0,1); vTangentSign = 1.0;
    vLightFromMapUv = vec2(0); vVehicleLocalLighting = vec3(0);
    vVehicleDiffuseLighting = vec3(0); vGhostOverlayColor = vec4(0);
    vVDepDiffuse = vec4(0); vVDepEyeXW = vec4(0);
    vCloudLightOccProjection = vec3(0,0,1);
}
)glsl";

GLuint ColorTexture(const std::array<float, 4u> &color) {
    GLuint texture = 0;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, 1, 1, 0, GL_RGBA, GL_FLOAT,
                 color.data());
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, 0);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
    return texture;
}

GLuint ShadowTexture(float depth) {
    GLuint texture = 0;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT16, 1, 1, 0,
                 GL_DEPTH_COMPONENT, GL_FLOAT, &depth);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE,
                    GL_COMPARE_REF_TO_TEXTURE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);
    return texture;
}

std::array<float, 4u> DrawFixture(GLuint program, GLuint framebuffer) {
    glUseProgram(program);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glClear(GL_COLOR_BUFFER_BIT);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    RequireNoGlError("HighQ sprite fixture draw");
    std::array<float, 4u> result{};
    glReadPixels(0, 0, 1, 1, GL_RGBA, GL_FLOAT, result.data());
    return result;
}

void TestFragmentShader(const std::string &fragmentSource) {
    const GLuint vertex = Compile(GL_VERTEX_SHADER, FixtureVertex);
    const std::string testedFragment = std::string(R"glsl(#version 330 core
#extension GL_ARB_gpu_shader5 : enable
in vec3 vWorldNormal;
in vec3 vWorldPosition;
in vec4 vColor;
in vec2 vUv;
in vec2 vCloudUv;
uniform sampler2D uTexture;
uniform sampler2D uCloudTexture;
uniform int uMaterialMode;
uniform int uAlphaCompare;
uniform float uAlphaReference;
uniform vec3 uSpriteSunDirection;
uniform vec3 uAmbientColor;
uniform vec3 uSunColor;
uniform vec3 uSunDirection;
uniform bool uReceivesShadows;
uniform mat4 uLightViewProjections[6];
uniform sampler2DShadow uShadowTextures[6];
out vec4 fragColor;
)glsl") +
            Between(fragmentSource, "float shadowCascadeVisibility(",
                    "float shadowSpecularFor(") +
            Between(fragmentSource, "bool alphaComparePasses(",
                    "float d3dIsotropicLod(") +
            "void main() {\n" +
            Between(fragmentSource, "    if (uMaterialMode == 64) {",
                    "    if (uMaterialMode == 16 || uMaterialMode == 17 ||") +
            "    fragColor = vec4(-1.0);\n}\n";
    const GLuint fragment = Compile(GL_FRAGMENT_SHADER, testedFragment);
    const GLuint program = glCreateProgram();
    glAttachShader(program, vertex);
    glAttachShader(program, fragment);
    glLinkProgram(program);
    GLint linked = GL_FALSE;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (linked != GL_TRUE) {
        char log[4096]{};
        glGetProgramInfoLog(program, sizeof(log), nullptr, log);
        throw std::runtime_error(log);
    }
    glUseProgram(program);

    GLuint vao = 0;
    GLuint framebuffer = 0;
    GLuint output = 0;
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    glGenTextures(1, &output);
    glBindTexture(GL_TEXTURE_2D, output);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, 1, 1, 0, GL_RGBA, GL_FLOAT,
                 nullptr);
    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                           GL_TEXTURE_2D, output, 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        throw std::runtime_error("native sprite framebuffer incomplete");
    glViewport(0, 0, 1, 1);

    constexpr std::array<float, 4u> diffuse{
            .4928358793258667f, .42032501101493835f,
            .13353170454502106f, 1.0f};
    constexpr std::array<float, 4u> cloud{
            .45111772418022156f, .443274587392807f,
            .45111772418022156f, 1.0f};
    const GLuint diffuseTexture = ColorTexture(diffuse);
    const GLuint cloudTexture = ColorTexture(cloud);
    std::array<GLuint, 6u> shadows{};
    for (GLuint &shadow : shadows) shadow = ShadowTexture(1.0f);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, diffuseTexture);
    glUniform1i(glGetUniformLocation(program, "uTexture"), 0);
    std::array<float, 4u> diffuseReadback{};
    glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_FLOAT, diffuseReadback.data());
    for (unsigned channel = 0; channel < 4; ++channel)
        RequireClose(diffuseReadback[channel], diffuse[channel], 1e-7f,
                     "sprite diffuse fixture upload");
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, cloudTexture);
    glUniform1i(glGetUniformLocation(program, "uCloudTexture"), 1);
    std::array<GLint, 6u> shadowUnits{};
    for (unsigned index = 0; index < shadows.size(); ++index) {
        shadowUnits[index] = static_cast<GLint>(index + 2u);
        glActiveTexture(GL_TEXTURE0 + shadowUnits[index]);
        glBindTexture(GL_TEXTURE_2D, shadows[index]);
    }
    glUniform1iv(glGetUniformLocation(program, "uShadowTextures"), 6,
                 shadowUnits.data());
    std::array<float, 16u * 6u> projections{};
    for (unsigned index = 0; index < 6; ++index) {
        projections[index * 16u + 0u] = 1;
        projections[index * 16u + 5u] = 1;
        projections[index * 16u + 10u] = 1;
        projections[index * 16u + 15u] = 1;
    }
    glUniformMatrix4fv(glGetUniformLocation(program, "uLightViewProjections"),
                       6, GL_FALSE, projections.data());
    const std::array<float, 10u> splitWeights{
            -0.005f, 0.5f, -0.005f, 0.5f, -0.005f, 0.5f,
            -0.005f, 0.5f, -0.005f, 0.5f};
    glUniform2fv(glGetUniformLocation(program, "uShadowSplitWeights"), 5,
                 splitWeights.data());
    glUniform1i(glGetUniformLocation(program, "uShadowFirstSplit"), 0);
    glUniform3f(glGetUniformLocation(program, "uCameraPosition"), 0, 0, 0);
    glUniform3f(glGetUniformLocation(program, "uCameraForward"), 0, 0, 1);
    glUniform1i(glGetUniformLocation(program, "uMaterialMode"), 63);
    glUniform1i(glGetUniformLocation(program, "uHasTexture"), GL_TRUE);
    glUniform1i(glGetUniformLocation(program, "uAlphaCompare"), 6);
    glUniform1i(glGetUniformLocation(program, "uHasCloudTexture"), GL_TRUE);
    glUniform1i(glGetUniformLocation(program, "uUseAlpha"), GL_FALSE);
    glUniform1i(glGetUniformLocation(program, "uReceivesShadows"), GL_TRUE);
    glUniform3f(glGetUniformLocation(program, "uAmbientColor"),
                FloatBits(0x3ed8d8dau), FloatBits(0x3eececeeu),
                FloatBits(0x3efafafcu));
    glUniform3f(glGetUniformLocation(program, "uSunColor"), 1, 1, 1);
    glUniform3f(glGetUniformLocation(program, "uSpriteSunDirection"),
                FloatBits(0xbea6423eu), FloatBits(0xbf0ffbfbu),
                FloatBits(0x3f42a9f4u));
    GLint materialMode = 0;
    glGetUniformiv(program, glGetUniformLocation(program, "uMaterialMode"),
                   &materialMode);
    if (materialMode != 63)
        throw std::runtime_error("HighQ sprite material uniform was not set");
    const auto setShadowDepth = [&](unsigned index, float depth) {
        glActiveTexture(GL_TEXTURE0 + shadowUnits[index]);
        glBindTexture(GL_TEXTURE_2D, shadows[index]);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 1, 1,
                        GL_DEPTH_COMPONENT, GL_FLOAT, &depth);
    };
    setShadowDepth(0, 0.0f);
    for (unsigned index = 1; index < shadows.size(); ++index)
        setShadowDepth(index, 1.0f);
    const auto native = DrawFixture(program, framebuffer);
    constexpr std::array<float, 4u> captured{
            .30648717284202576f, .26676368713378906f,
            .08849060535430908f, 1.0f};
    for (unsigned channel = 0; channel < 4; ++channel)
        RequireClose(native[channel], captured[channel], 3e-6f,
                     "event 5573 HighQ sprite pixel");

    // Changing all five PSSM maps must not affect this permutation.
    for (unsigned index = 1; index < shadows.size(); ++index)
        setShadowDepth(index, 0.0f);
    const auto pssmChanged = DrawFixture(program, framebuffer);
    for (unsigned channel = 0; channel < 4; ++channel)
        RequireClose(pssmChanged[channel], native[channel], 1e-7f,
                     "HighQ sprite sampled a PSSM split");

    // Conversely the 4096 base-volume binding directly controls the sample.
    setShadowDepth(0, 1.0f);
    const auto baseLit = DrawFixture(program, framebuffer);
    if (!(baseLit[0] > native[0] && baseLit[1] > native[1] &&
          baseLit[2] > native[2])) {
        throw std::runtime_error("HighQ sprite ignored base directional shadow");
    }

    // Native compares the rounded eight-bit operands, not the source float.
    // In particular, ties-to-even keeps 128.5 at 128 for GREATER 128.
    glUniform1i(glGetUniformLocation(program, "uAlphaCompare"), 3);
    glUniform1f(glGetUniformLocation(program, "uAlphaReference"),
                128.0f / 255.0f);
    glClearColor(0, 0, 0, 0);
    struct AlphaCase {
        float quantizedInput;
        bool passes;
    };
    constexpr std::array<AlphaCase, 9u> alphaCases{{
            {0.0f, false},
            {79.0f, false},
            {127.0f, false},
            {128.0f, false},
            {128.25f, false},
            {128.5f, false},
            {128.75f, true},
            {129.0f, true},
            {255.0f, true},
    }};
    for (const auto &alphaCase : alphaCases) {
        auto pixel = diffuse;
        pixel[3] = alphaCase.quantizedInput / 255.0f;
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, diffuseTexture);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 1, 1, GL_RGBA, GL_FLOAT,
                        pixel.data());
        const auto result = DrawFixture(program, framebuffer);
        const bool passed = result[3] != 0.0f;
        if (passed != alphaCase.passes) {
            throw std::runtime_error(
                    "HighQ sprite round-even alpha compare mismatch at " +
                    std::to_string(alphaCase.quantizedInput));
        }
    }

    // Restoring the authored ALWAYS state must retain even zero output alpha.
    glUniform1i(glGetUniformLocation(program, "uAlphaCompare"), 6);
    auto transparentPixel = diffuse;
    transparentPixel[3] = 0.0f;
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, diffuseTexture);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 1, 1, GL_RGBA, GL_FLOAT,
                    transparentPixel.data());
    const auto always = DrawFixture(program, framebuffer);
    if (always[0] == 0.0f && always[1] == 0.0f && always[2] == 0.0f)
        throw std::runtime_error("HighQ sprite retained automatic alpha after ALWAYS");

    glUniform1i(glGetUniformLocation(program, "uMaterialMode"), 64);
    std::uint32_t random = 0x97441243u;
    const auto next = [&]() {
        random = random * 1664525u + 1013904223u;
        return static_cast<float>(random >> 8u) / 16777216.0f;
    };
    for (unsigned sample = 0; sample < 512; ++sample) {
        const float intensity = next();
        std::array<float, 4> color{next(), next(), next(), next()};
        const std::array<float, 3> ambient{next(), next(), next()};
        const std::array<float, 3> sun{next(), next(), next()};
        glUniform1f(glGetUniformLocation(program, "uFixtureAlpha"), intensity);
        glUniform3fv(glGetUniformLocation(program, "uAmbientColor"), 1, ambient.data());
        glUniform3fv(glGetUniformLocation(program, "uSunColor"), 1, sun.data());
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, diffuseTexture);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 1, 1, GL_RGBA, GL_FLOAT, color.data());
        const auto actual = DrawFixture(program, framebuffer);
        for (unsigned channel = 0; channel < 3; ++channel) {
            const float difference = std::min(ambient[channel] + sun[channel], 1.25f) - ambient[channel];
            const float light = std::fma(intensity, difference, ambient[channel]);
            const float lit = color[channel] * light;
            const float doubled = lit * 2.0f;
            RequireClose(actual[channel], cloud[channel] * doubled, 0, "LowQ fragment arithmetic");
        }
        RequireClose(actual[3], color[3], 0, "LowQ diffuse alpha");
    }

    if (glGetError() != GL_NO_ERROR)
        throw std::runtime_error("native sprite fragment GL error");
    glActiveTexture(GL_TEXTURE0);
    glDeleteTextures(6, shadows.data());
    glDeleteTextures(1, &cloudTexture);
    glDeleteTextures(1, &diffuseTexture);
    glDeleteFramebuffers(1, &framebuffer);
    glDeleteTextures(1, &output);
    glDeleteVertexArrays(1, &vao);
    glDeleteProgram(program);
    glDeleteShader(fragment);
    glDeleteShader(vertex);
}

} // namespace

int main(int argc, char **argv) {
    try {
        using foreverviewer::NativeOrdinaryWorldSpriteParameters;
        using foreverviewer::NativeHighQualityWorldSpriteShader;
        static_assert(NativeHighQualityWorldSpriteShader(
                "Techno\\Media\\Shader\\TDiff PX2 Sprite HighQ PC3.Shader.Gbx"));
        static_assert(!NativeHighQualityWorldSpriteShader(
                "Techno\\Media\\Shader\\TDiff PX2 Sprite LowQ PC3.Shader.Gbx"));
        static_assert(foreverviewer::NativeLowQualityWorldSpriteShader(
                "Techno\\Media\\Shader\\TDiff PX2 Sprite LowQ PC3.Shader.Gbx"));
        static_assert(!foreverviewer::NativeLowQualityWorldSpriteShader(
                "Techno\\Media\\Shader\\TDiff PX2 Sprite HighQ PC3.Shader.Gbx"));
        static_assert(foreverviewer::NativeWorldSpriteColorMode(0x0120fff1u) == 1u);
        for (std::uint32_t mode = 0; mode < 8u; ++mode) {
            if (foreverviewer::NativeWorldSpriteColorMode(mode << 24u) != mode ||
                foreverviewer::NativeWorldSpriteColorMode((mode << 24u) | 0xf8ffffffu) != mode)
                throw std::runtime_error("native sprite color mode mismatch");
        }
        static_assert(NativeOrdinaryWorldSpriteParameters(0x01u, 0, 0));
        static_assert(NativeOrdinaryWorldSpriteParameters(0x41u, 0, 0));
        static_assert(NativeOrdinaryWorldSpriteParameters(0xc1u, 0, 0));
        static_assert(NativeOrdinaryWorldSpriteParameters(0x141u, 0, 0));
        static_assert(!NativeOrdinaryWorldSpriteParameters(0x00u, 0, 0));
        static_assert(!NativeOrdinaryWorldSpriteParameters(0x49u, 0, 0));
        static_assert(!NativeOrdinaryWorldSpriteParameters(0x51u, 0, 0));
        static_assert(!NativeOrdinaryWorldSpriteParameters(0x61u, 0, 0));
        static_assert(!NativeOrdinaryWorldSpriteParameters(0x41u, 1, 0));
        if (argc != 2) throw std::runtime_error("renderer source path required");
        std::ifstream input(argv[1]);
        if (!input) throw std::runtime_error("renderer source unreadable");
        const std::string source((std::istreambuf_iterator<char>(input)), {});
        EGLDisplay display = eglGetPlatformDisplay(
                EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
        if (!eglInitialize(display, nullptr, nullptr) ||
            !eglBindAPI(EGL_OPENGL_API)) {
            throw std::runtime_error("headless EGL initialization failed");
        }
        const EGLint attributes[]{EGL_CONTEXT_MAJOR_VERSION, 3,
                EGL_CONTEXT_MINOR_VERSION, 3, EGL_CONTEXT_OPENGL_PROFILE_MASK,
                EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT, EGL_NONE};
        EGLContext context = eglCreateContext(
                display, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, attributes);
        if (context == EGL_NO_CONTEXT ||
            !eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context)) {
            throw std::runtime_error("headless GL context failed");
        }
        TestVertexShader(EmbeddedShader(source, "VertexShader"));
        TestFragmentShader(EmbeddedShader(source, "FragmentShader"));
        eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        eglDestroyContext(display, context);
        eglTerminate(display);
        std::cout << "Native HighQ fixtures and 1024 exact LowQ shader arithmetic cases passed\n";
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
