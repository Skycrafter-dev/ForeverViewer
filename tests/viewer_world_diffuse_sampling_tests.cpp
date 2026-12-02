#include <epoxy/gl.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>

#include "app/viewer/world_light_binding.h"
#include "app/viewer/native_gl_sampler.h"
#include "app/viewer/native_directional_body.h"
#include "app/viewer/native_lightmap_layout.h"
#include "fixtures/native_world_sampler_fixtures.h"
#include "app/viewer/water_height_normal.h"
#include "app/viewer/vdep_fence.h"
#include "app/viewer/scene_animation_clock.h"
#include "app/viewer/native_warp_screen.h"
#include "app/viewer/native_world_specular.h"
#include "native_world_specular_fixtures.h"
#include "native_world_pixel_specular_fixtures.h"
#include "fixtures/native_tunnel_prelight_fixtures.h"
#include "fixtures/native_tunnel_reflection_fixtures.h"
#include "app/viewer/native_shader_uv.h"
#include "app/viewer/native_dxt_texture.h"
#include "app/viewer/native_water_eye.h"
#include "app/viewer/native_tunnel_reflection.h"
#include "format/config/system_config_display_gbx_reader.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>

namespace {

void TestVDepVisibility(const std::string &source) {
    const auto capture = source.find("vdepCaptureActive = true;");
    const auto end = source.find("vdepCaptureActive = false;", capture);
    const auto pass = source.substr(capture, end - capture);
    if (pass.find("NativeVDepInstanceVisible(vdepVisibleFilters_") == std::string::npos ||
        pass.find("instance->shaderVisibleId") == std::string::npos ||
        pass.find("materialModes_") != std::string::npos)
        throw std::runtime_error("VDep traversal no longer uses source visibility");
    constexpr std::array<std::uint16_t, 4u> parent{0x338u, 0u, 0xb38u, 0x800u};
    constexpr std::array<std::uint16_t, 4u> sub{0x338u, 0u, 0xb38u, 0x808u};
    for (unsigned id = 0u; id <= 0xffffu; ++id) {
        const bool expectedParent = (id & 0xb38u) == 0x800u;
        const bool expectedSub = (id & 0xb38u) == 0x808u;
        if (foreverviewer::NativeVDepInstanceVisible(parent, 1u, id) != expectedParent ||
            foreverviewer::NativeVDepInstanceVisible(sub, 1u, id) != expectedSub ||
            foreverviewer::NativeVDepInstanceVisible(parent, 0x20u, id))
            throw std::runtime_error("VDep item/shader filter predicate changed");
    }
    for (unsigned bit = 0u; bit < 16u; ++bit) {
        const auto mask = static_cast<std::uint16_t>(1u << bit);
        const std::array<std::uint16_t, 4u> filters{mask, mask, mask, mask};
        if (!foreverviewer::NativeVDepInstanceVisible(filters, mask, mask) ||
            !foreverviewer::NativeVDepInstanceVisible(filters, 0xffffu, 0xffffu) ||
            foreverviewer::NativeVDepInstanceVisible(filters, mask, 0u) ||
            foreverviewer::NativeVDepInstanceVisible(filters, 0u, mask))
            throw std::runtime_error("VDep nonzero expected or masked bits changed");
    }
    if (!foreverviewer::NativeVDepInstanceVisible({0u, 0xffffu, 0u, 0xffffu}, 0u, 0u))
        throw std::runtime_error("VDep zero masks did not disable rejection");
}

void TestVDepMipDistance(const std::string &source) {
    TestVDepVisibility(source);
    if (source.find("NativeVDepPerspectiveFrustum(") == std::string::npos ||
        source.find("vdepDiffuse->cameraRenderFlags.value_or(0u)") == std::string::npos)
        throw std::runtime_error("VDep projection lost decoded camera flags");
    for (float aspect : {0.75f, 1.0f, 4.0f / 3.0f, 16.0f / 9.0f}) {
        for (unsigned flags : {0u, 1u, 8u, 9u, 0xffu}) {
            if (foreverviewer::NativeVDepAspect(flags, aspect) !=
                    ((flags & 8u) != 0u ? 1.0f : aspect))
                throw std::runtime_error("VDep camera failed frustum aspect selection");
        }
    }
    const std::array<std::uint32_t, 6> nativeFrustumWords{{
            0xbfb2684eu, 0xbef52f38u, 0x3e4ccccdu, 0x3fb2684eu, 0x3ef52f38u, 0x47435000u}};
    NativeFrustumMath::Values nativeFrustum;
    std::memcpy(nativeFrustum.data(), nativeFrustumWords.data(), sizeof(nativeFrustum));
    for (unsigned flags : {0u, 1u, 5u, 8u, 9u, 0xffu}) {
        const auto actual = foreverviewer::NativeVDepPerspectiveFrustum(flags, nativeFrustum);
        const std::array<std::uint32_t, 6> forced{{
                0xbef52f39u, 0xbef52f39u, 0x3e4ccccdu, 0x3ef52f39u, 0x3ef52f39u, 0x47435000u}};
        const auto &expected = (flags & 8u) != 0u ? forced : nativeFrustumWords;
        if (std::memcmp(actual.data(), expected.data(), sizeof(actual)) != 0)
            throw std::runtime_error("VDep frustum lost native inherited bits or FOV recovery");
    }
    const auto horizontal = NativeFrustumMath::PerspectiveHorizontal(
            75.0f, 4.0f / 3.0f, 0.2f, 50000.0f);
    const std::array<std::uint32_t, 6> horizontalWords{{
            0xbf446f8cu, 0xbf1353a9u, 0x3e4ccccdu, 0x3f446f8cu, 0x3f1353a9u, 0x47435000u}};
    const auto square = foreverviewer::NativeVDepPerspectiveFrustum(8u, horizontal, true);
    const std::array<std::uint32_t, 6> squareWords{{
            0xbf446f8cu, 0xbf446f8cu, 0x3e4ccccdu, 0x3f446f8cu, 0x3f446f8cu, 0x47435000u}};
    if (std::memcmp(horizontal.data(), horizontalWords.data(), sizeof(horizontal)) != 0 ||
        std::memcmp(square.data(), squareWords.data(), sizeof(square)) != 0)
        throw std::runtime_error("VDep camera lost native horizontal FOV selection");
    const auto forced = foreverviewer::NativeVDepPerspectiveFrustum(
            8u, nativeFrustum, false, 0.760441243648529052734375f);
    const std::array<std::uint32_t, 6> forcedWords{{
            0xbeba72c9u, 0xbef52f39u, 0x3e4ccccdu, 0x3eba72c9u, 0x3ef52f39u, 0x47435000u}};
    if (std::memcmp(forced.data(), forcedWords.data(), sizeof(forced)) != 0)
        throw std::runtime_error("VDep camera ignored explicit forced aspect");
    if (source.find("foreverviewer::NativeVDepMipMaximum(") ==
            std::string::npos)
        throw std::runtime_error("VDep shader lost its native distance conversion");
    for (float fieldOfView : {40.0f, 75.0f, 90.0f, 120.0f}) {
        const float halfHeight = std::tan(glm::radians(fieldOfView) * 0.5f);
        for (float authoredMaximum : {16.0f, 32.0f, 64.0f}) {
            const float actual = foreverviewer::NativeVDepMipMaximum(
                    authoredMaximum, halfHeight);
            if (std::abs(actual * halfHeight - authoredMaximum) > 0.00001f)
                throw std::runtime_error("VDep range is not in camera distance");
        }
    }
    if (std::abs(foreverviewer::NativeVDepMipMaximum(
                         32.0f, std::tan(glm::radians(75.0f) * 0.5f)) -
                         41.70321f) > 0.00001f ||
        foreverviewer::NativeVDepMipMaximum(0.0f, 1.0f) !=
                std::numeric_limits<float>::max())
        throw std::runtime_error("VDep native capture or missing-TreeMip default changed");
}

void TestWaterHeightNormals(const std::string &source) {
    const auto capture = source.find("const auto drawWaterCapture =");
    const auto scope = source.find("const auto drawCapturedBackground =", capture);
    const auto clip = source.find("NativeWaterBackgroundClips(waterBitmap->waterFlags.value_or(0u))", scope);
    const auto background = source.find("drawAllCaptured(backgroundOpaque)", scope);
    const auto restore = source.find("bindWaterClipPlane(clipPlane.has_value())", background);
    if (capture == std::string::npos || scope == std::string::npos ||
        clip == std::string::npos || background == std::string::npos ||
        restore == std::string::npos || clip >= background || background >= restore)
        throw std::runtime_error("water background bypassed native clip planes");
    forevervalidator::config::SystemConfigDisplay display;
    for (bool geometry : {false, true}) {
        for (bool stadiumGeometry : {false, true}) {
            for (bool reflections : {false, true}) {
                display.waterGeometry = geometry;
                display.stadiumWaterGeometry = stadiumGeometry;
                display.treeAlwaysHighQuality = reflections;
                if (display.WaterGeometryEnabled(false) != geometry ||
                    display.WaterGeometryEnabled(true) !=
                            (geometry && stadiumGeometry))
                    throw std::runtime_error("water geometry native environment gate");
            }
        }
    }
    for (const auto *binding : {
            "UploadNativeHeightNormal(",
            "bytes, bitmapPolicy, bitmap.archivedBumpScale,",
            "bitmap.archivedBumpMipScale, mipmapped, installedMipSkip, &texture.name)",
            "texture(uNormalTexture, bump0).xyz +",
            "texture(uNormalTexture, bump1).xyz;",
            "NativeWaterCaptureFrustum(",
            "foreverviewer::NativeWaterUsesEnvironment(",
            "foreverviewer::NativeWaterEnvironmentProjection(",
            "foreverviewer::NativeWaterInstanceVisible(",
            "waterAddresses[address[0]]",
            "waterAddresses[address[1]]",
            "? textureMipSkipCount_ : 0u, material.water || nativeBayFresnel);",
            "waterGeometry_ = systemDisplay.WaterGeometryEnabled(",
            "? *waterCaptureViewProjection",
            "? *waterCaptureCameraPosition",
            "foreverviewer::NativeMaterialNormalTextureAllowed(",
            "NativeGpuTimeSeconds(presentationAdapterTimeMs)"}) {
        if (source.find(binding) == std::string::npos)
            throw std::runtime_error("water native math not bound to renderer");
    }
    if (source.find(
                "uploadBitmap(*normal, false, textureMipSkipCount_);") ==
                std::string::npos ||
        source.find("texture(uNormalTexture, bump0).xyz * 2.0 - 1.0") !=
                std::string::npos)
        throw std::runtime_error("water native normal binding regressed");
    const auto waterBegin = source.find(
            "if (uMaterialMode == 20 || uMaterialMode == 30)");
    const auto waterEnd = source.find("if (uMaterialMode == 55)", waterBegin);
    if (waterBegin == std::string::npos || waterEnd == std::string::npos)
        throw std::runtime_error("water shader branch is missing");
    const std::string water = source.substr(waterBegin, waterEnd - waterBegin);
    if (water.find("mix(refraction, reflection, fresnel) * vColor") ==
                std::string::npos ||
        water.find("shadowDiffuseFor") != std::string::npos)
        throw std::runtime_error("water incorrectly receives directional shadows");
    if (std::abs(foreverviewer::SceneAnimationElapsedSeconds(5.7, 2600) -
                 8.3) > 1e-12 ||
        std::abs(foreverviewer::SceneAnimationElapsedSeconds(0.0, 3000) -
                 3.0) > 1e-12)
        throw std::runtime_error("water shader clock omitted prestart");
    for (int mode = 0; mode <= 63; ++mode) {
        if (!foreverviewer::NativeMaterialNormalTextureAllowed(mode, true) ||
            foreverviewer::NativeMaterialNormalTextureAllowed(mode, false) !=
                    (mode == 20 || mode == 30 || mode == 53 || mode == 62))
            throw std::runtime_error("generated-basis normal binding");
    }
    // Native main VP row 0 / (2 * reflection cF0 - cF2) is 1.05.
    for (float wave : {0.0f, 0.05f, 0.2f}) {
        if (std::abs(foreverviewer::NativeWaterFrustumSpan(wave) -
                     (1.0f + wave)) > 1e-7f)
            throw std::runtime_error("water camera frustum contracted");
    }
    for (bool reflection : {false, true}) {
        for (std::uint32_t item : {0u, 0x10u, 0x20u, 0x30u}) {
            for (std::uint32_t shader : {0u, 4u, 8u, 12u}) {
                if (foreverviewer::NativeWaterInstanceVisible(
                            {0x30u, 0x10u, 8u, 0u}, reflection, item, shader) !=
                        (item == 0x10u && (shader & 8u) == 0u &&
                         (reflection || (shader & 4u) != 0u)))
                    throw std::runtime_error("water item/shader visibility filters");
            }
        }
    }
    for (std::uint32_t flags : {0x0fu, 0x18du, 0x40fu, 0u}) {
        for (bool geometry : {false, true}) {
            if (foreverviewer::NativeWaterUsesEnvironment(flags, geometry) !=
                    (flags == 0x0fu && !geometry))
                throw std::runtime_error("water geometry configuration/force flag");
        }
    }
    for (float nearZ : {0.2f, 1.0f}) {
        const float farZ = 500.0f;
        auto projection = glm::perspective(glm::radians(75.0f), 1.6f,
                                           nearZ, farZ);
        projection[0][0] = -projection[0][0];
        const auto rotation = glm::rotate(glm::mat4(1), 0.7f,
                                          glm::vec3(0, 1, 0));
        auto translated = rotation;
        translated[3] = glm::vec4(13, 7, -8, 1);
        const auto rays = foreverviewer::NativeWaterEnvironmentProjection(
                projection, translated);
        for (glm::vec2 xy : {glm::vec2(-1, 1), glm::vec2(0, 0),
                            glm::vec2(1, -1)}) {
            const auto expected = rotation * glm::vec4(
                    xy.x / projection[0][0], xy.y / projection[1][1],
                    -(farZ - nearZ) / farZ - nearZ, 0);
            if (glm::length(rays * glm::vec4(xy, 1, 1) - expected) > 1e-6f)
                throw std::runtime_error("water cube affine camera projection");
        }
    }
    const std::vector<std::uint8_t> heights{
            0, 20, 60, 10, 50, 110, 30, 100, 200};
    // Center derivatives are 100/255 and 80/255. Changing the center
    // height must not change either central derivative.
    for (float scale : {0.0f, 1.0f, 4.0f, 1.4f}) {
        const glm::vec3 expected = glm::normalize(glm::vec3(
                -200.0f / 255.0f * scale, 4.0f,
                160.0f / 255.0f * scale));
        auto altered = heights;
        altered[4] = 255;
        for (const auto &samples : {heights, altered}) {
            const auto result = foreverviewer::WaterHeightNormal(
                    samples, 3, 3, 1, 1, scale);
            if (glm::length(result - expected) > 1e-6f)
                throw std::runtime_error("water bump scale/central derivative");
        }
    }
    const auto edge = foreverviewer::WaterHeightNormal(heights, 3, 3, 0, 0, 4);
    // The original unsigned DIV wraps UINT32_MAX to zero for a 3-wide axis.
    const auto expected = glm::normalize(glm::vec3(-160.0f / 255.0f, 4.0f,
                                                  80.0f / 255.0f));
    if (glm::length(edge - expected) > 1e-6f ||
        foreverviewer::WaterHeightNormal({37}, 1, 1, 0, 0, 4) !=
                glm::vec3(0, 1, 0))
        throw std::runtime_error("water wrapped/mip-tail derivative");
}

std::string Between(const std::string &source, const std::string &first,
                    const std::string &last) {
    const auto begin = source.find(first);
    const auto end = source.find(last, begin);
    if (begin == std::string::npos || end == std::string::npos) {
        throw std::runtime_error("production shader section not found: " + first + " ... " + last);
    }
    return source.substr(begin, end - begin);
}

void TestWorldAlphaRejectionOrder(const std::string &source) {
    const auto body = Between(source,
            "    if (uMaterialMode == 5 || uMaterialMode == 36) {",
            "        if (uMaterialDebugMode == 1) {");
    const auto predicate = body.find(
            "bool worldAlphaPasses = alphaComparePasses(diffuseTexel.a);");
    const auto siblingReject = body.find(
            "if (uMaterialMode == 36 && !worldAlphaPasses) discard;");
    const auto siblingOverride = body.find("diffuseTexel.a = 1.0;");
    const auto finalSample = body.rfind("texture(");
    const auto finalColor = body.rfind("color += directionalSpecular");
    const auto nativeReject = body.find(
            "if (uMaterialMode == 5 && !worldAlphaPasses) discard;");
    if (predicate == std::string::npos || siblingReject == std::string::npos ||
        siblingOverride == std::string::npos || finalSample == std::string::npos ||
        finalColor == std::string::npos || nativeReject == std::string::npos ||
        !(predicate < siblingReject && siblingReject < siblingOverride &&
          finalSample < nativeReject && finalColor < nativeReject) ||
        body.find("discard;") != siblingReject +
                std::string("if (uMaterialMode == 36 && !worldAlphaPasses) ").size() ||
        body.find("discard;", siblingOverride) != nativeReject +
                std::string("if (uMaterialMode == 5 && !worldAlphaPasses) ").size()) {
        throw std::runtime_error("PC3 alpha rejection precedes native color/implicit samples");
    }
}

GLuint Compile(GLenum kind, const std::string &source) {
    const GLuint shader = glCreateShader(kind);
    const char *text = source.c_str();
    glShaderSource(shader, 1, &text, nullptr);
    glCompileShader(shader);
    GLint okay = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &okay);
    if (!okay) {
        char log[4096]{};
        glGetShaderInfoLog(shader, sizeof(log), nullptr, log);
        throw std::runtime_error(log);
    }
    return shader;
}

void TestWorldSpecularCoordinates(const std::string &source) {
    for (const auto &fixture : NativeSpecularContexts) {
        const auto *v = fixture.input;
        glm::mat4 model(1.0f);
        for (int row = 0; row < 3; ++row)
            for (int column = 0; column < 3; ++column)
                model[column][row] = v[3 + row * 3 + column];
        model[3] = glm::vec4(v[12], v[13], v[14], 1.0f);
        const auto light = foreverviewer::NativeWorldSpecularLightRotation(-glm::make_vec3(v));
        const auto context = foreverviewer::MakeNativeWorldSpecularContext(
                model, glm::make_vec3(v + 15), light);
        float actual[21]{};
        for (int row = 0; row < 3; ++row) {
            actual[9 + row] = context.eyeInVisual[row];
            for (int column = 0; column < 3; ++column) {
                actual[row * 3 + column] = light[column][row];
                actual[12 + row * 3 + column] = context.visualToLight[column][row];
            }
        }
        if (std::memcmp(actual, fixture.expected, sizeof(actual)) != 0)
            throw std::runtime_error("native CSpecL context differs from original x86 output");
    }
    for (const auto &fixture : NativePixelSpecularContexts) {
        const auto *v = fixture.input;
        glm::mat4 model(1.0f);
        for (int row = 0; row < 3; ++row)
            for (int column = 0; column < 3; ++column)
                model[column][row] = v[3 + row * 3 + column];
        model[3] = glm::vec4(v[12], v[13], v[14], 1.0f);
        const auto context = foreverviewer::MakeNativeWorldSpecularContext(
                model, glm::make_vec3(v + 15),
                foreverviewer::NativeWorldSpecularLightRotation(-glm::make_vec3(v)));
        if (std::memcmp(glm::value_ptr(context.lightDirectionInVisual),
                        fixture.expected, sizeof(fixture.expected)) != 0)
            throw std::runtime_error("native CSpecL pixel light direction differs from x86 output");
    }
    const auto vertexSource = Between(source,
            "constexpr const char *VertexShader = R\"glsl(", ")glsl\";");
    const GLuint shader = Compile(GL_VERTEX_SHADER,
            vertexSource.substr(vertexSource.find("#version")));
    const GLuint program = glCreateProgram();
    glAttachShader(program, shader);
    const char *varyings[]{"vSpecularCoordinate", "vSpecularEyeVector", "vSpecularNormal"};
    glTransformFeedbackVaryings(program, 3, varyings, GL_INTERLEAVED_ATTRIBS);
    glLinkProgram(program);
    GLint linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (!linked) throw std::runtime_error("CSpecL transform-feedback link failed");
    glUseProgram(program);
    GLuint vao = 0, buffer = 0, framebuffer = 0, color = 0;
    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glGenRenderbuffers(1, &color);
    glBindRenderbuffer(GL_RENDERBUFFER, color);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, 1, 1);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, color);
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    glGenBuffers(1, &buffer);
    glBindBuffer(GL_TRANSFORM_FEEDBACK_BUFFER, buffer);
    glBufferData(GL_TRANSFORM_FEEDBACK_BUFFER, 9 * sizeof(float), nullptr, GL_STREAM_READ);
    glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, buffer);
    glEnable(GL_RASTERIZER_DISCARD);
    glUniform1i(glGetUniformLocation(program, "uMaterialMode"), 13);
    glUniform1i(glGetUniformLocation(program, "uNativeVertexSpecular"), 1);
    for (const auto &fixture : NativeSpecularVertices) {
        const auto context = foreverviewer::MakeNativeWorldSpecularContext(
                fixture.packed ? glm::mat4(1.0f) : glm::make_mat4(fixture.model),
                glm::make_vec3(fixture.camera), foreverviewer::NativeWorldSpecularLightRotation(
                        glm::make_vec3(fixture.direction)));
        glUniformMatrix4fv(glGetUniformLocation(program, "uModel"), 1, GL_FALSE, fixture.model);
        glUniform1i(glGetUniformLocation(program, "uWorldSpaceSpecular"), fixture.packed);
        glUniform3fv(glGetUniformLocation(program, "uSpecularEyeVisual"), 1, glm::value_ptr(context.eyeInVisual));
        glUniformMatrix3fv(glGetUniformLocation(program, "uSpecularVisualToLight"), 1,
                          GL_FALSE, glm::value_ptr(context.visualToLight));
        glVertexAttrib3fv(0, fixture.position);
        glVertexAttrib3fv(1, fixture.normal);
        glBeginTransformFeedback(GL_POINTS);
        glDrawArrays(GL_POINTS, 0, 1);
        glEndTransformFeedback();
        float actual[3]{};
        glGetBufferSubData(GL_TRANSFORM_FEEDBACK_BUFFER, 0, sizeof(actual), actual);
        for (int channel = 0; channel < 3; ++channel) {
            // Separate graphics compilers can contract differently near zero.
            // This is an absolute float-operation bound, not a per-component ULP claim.
            if (!std::isfinite(actual[channel]) ||
                std::abs(actual[channel] - fixture.expected[channel]) > 4.0f *
                        std::numeric_limits<float>::epsilon())
                throw std::runtime_error("native CSpecL vertex reflection differs");
        }
    }
    for (const auto &fixture : NativeVariantSpecularVertices) {
        const auto context = foreverviewer::MakeNativeWorldSpecularContext(
                glm::make_mat4(fixture.model), glm::make_vec3(fixture.camera),
                foreverviewer::NativeWorldSpecularLightRotation(glm::make_vec3(fixture.direction)));
        glUniformMatrix4fv(glGetUniformLocation(program, "uModel"), 1, GL_FALSE, fixture.model);
        glUniform1i(glGetUniformLocation(program, "uMaterialMode"), fixture.mode);
        glUniform1i(glGetUniformLocation(program, "uNativeVertexSpecular"), fixture.mode == 15);
        glUniform1i(glGetUniformLocation(program, "uNativePixelSpecular"), fixture.mode == 14);
        glUniform1i(glGetUniformLocation(program, "uWorldSpaceSpecular"), 0);
        glUniform3fv(glGetUniformLocation(program, "uSpecularEyeVisual"), 1, glm::value_ptr(context.eyeInVisual));
        glUniformMatrix3fv(glGetUniformLocation(program, "uSpecularVisualToLight"), 1,
                          GL_FALSE, glm::value_ptr(context.visualToLight));
        glVertexAttrib3fv(0, fixture.position);
        glVertexAttrib3fv(1, fixture.normal);
        glBeginTransformFeedback(GL_POINTS);
        glDrawArrays(GL_POINTS, 0, 1);
        glEndTransformFeedback();
        float actual[9]{};
        glGetBufferSubData(GL_TRANSFORM_FEEDBACK_BUFFER, 0, sizeof(actual), actual);
        if (fixture.mode == 14) {
            if (std::memcmp(actual + 3, fixture.expected + 3, 6 * sizeof(float)) != 0)
                throw std::runtime_error("native CSpecL pixel eye/normal transport differs");
        } else for (int channel = 0; channel < 3; ++channel) {
            if (!std::isfinite(actual[channel]) || std::abs(actual[channel] - fixture.expected[channel]) >
                    4.0f * std::numeric_limits<float>::epsilon())
                throw std::runtime_error("native CSpecL translucent reflection differs");
        }
    }
    if (glGetError() != GL_NO_ERROR) throw std::runtime_error("CSpecL GL error");
    glDisable(GL_RASTERIZER_DISCARD);
    glDeleteBuffers(1, &buffer);
    glDeleteVertexArrays(1, &vao);
    glDeleteRenderbuffers(1, &color);
    glDeleteFramebuffers(1, &framebuffer);
    glDeleteProgram(program);
    glDeleteShader(shader);
    const auto fragment = Between(source,
            "    if (uMaterialMode >= 13 && uMaterialMode <= 15) {",
            "    if (uMaterialMode == 63) {");
    if (fragment.find("specularCoordinate = vSpecularCoordinate;") == std::string::npos)
        throw std::runtime_error("CSpecL no longer samples interpolated vertex reflection");
}

void TestWorldPixelSpecular(const std::string &source) {
    const auto body = Between(source,
            "vec3 eyeVector = normalize(vSpecularEyeVector);",
            "specular = texture(uSpecularTexture, vec2(coordinate)).r;");
    const GLuint vertex = Compile(GL_VERTEX_SHADER, R"glsl(#version 330 core
void main() {
    vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)glsl");
    const GLuint fragment = Compile(GL_FRAGMENT_SHADER, std::string(R"glsl(#version 330 core
uniform vec3 vSpecularEyeVector, vSpecularNormal, uSpecularLightDirectionVisual;
out vec4 fragColor;
void main() {
)glsl") + body + "fragColor = vec4(pixelReflection, coordinate);}\n");
    const GLuint program = glCreateProgram();
    glAttachShader(program, vertex);
    glAttachShader(program, fragment);
    glLinkProgram(program);
    GLint linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (!linked) throw std::runtime_error("CSpecL pixel-specular link failed");
    glUseProgram(program);
    GLuint vao = 0, framebuffer = 0, color = 0;
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glGenRenderbuffers(1, &color);
    glBindRenderbuffer(GL_RENDERBUFFER, color);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA32F, 1, 1);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, color);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        throw std::runtime_error("CSpecL pixel-specular framebuffer incomplete");
    glViewport(0, 0, 1, 1);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glDisable(GL_DITHER);
    for (const auto &fixture : NativePixelSpecularFragments) {
        glUniform3fv(glGetUniformLocation(program, "vSpecularEyeVector"), 1, fixture.eye);
        glUniform3fv(glGetUniformLocation(program, "vSpecularNormal"), 1, fixture.normal);
        glUniform3fv(glGetUniformLocation(program, "uSpecularLightDirectionVisual"), 1, fixture.direction);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        float actual[4]{};
        glReadPixels(0, 0, 1, 1, GL_RGBA, GL_FLOAT, actual);
        for (int channel = 0; channel < 4; ++channel) {
            const float expected = fixture.expected[channel];
            const float ulp = std::abs(std::nextafter(expected,
                    std::numeric_limits<float>::infinity()) - expected);
            if (!std::isfinite(actual[channel]) || std::abs(actual[channel] - expected) > 4.0f * ulp)
                throw std::runtime_error("native CSpecL pixel reflection exceeds four ULP");
        }
    }
    if (glGetError() != GL_NO_ERROR) throw std::runtime_error("CSpecL pixel-specular GL error");
    glDeleteVertexArrays(1, &vao);
    glDeleteRenderbuffers(1, &color);
    glDeleteFramebuffers(1, &framebuffer);
    glDeleteProgram(program);
    glDeleteShader(vertex);
    glDeleteShader(fragment);
}

void TestVertexPrelightRemap(const std::string &source) {
    const auto prelightBuilder = source.substr(source.find(
            "bool GlRenderer::BuildWorldVertexPrelight("));
    const auto diffuseGate = Between(prelightBuilder,
            "if (materialModes_[instance.materialIndex] == 16 &&",
            "\n            continue;");
    if (diffuseGate.find("packedGroup") != std::string::npos ||
        diffuseGate.find("material.shaderTransTreeMipEnabled") == std::string::npos ||
        prelightBuilder.find("(worldPackedInstances_[index] && !packedGroup)") == std::string::npos ||
        prelightBuilder.find("group.packingMode == 0u") == std::string::npos)
        throw std::runtime_error("packed TDiff activation lost its complete mode-0 or fade boundary");
    const auto vertexSource =
        Between(source, "constexpr const char *VertexShader = R\"glsl(", ")glsl\";");
    const GLuint vertex =
        Compile(GL_VERTEX_SHADER, vertexSource.substr(vertexSource.find("#version")));
    const GLuint program = glCreateProgram();
    glAttachShader(program, vertex);
    const char *varyings[] = {"vColor", "vWorldAmbientPrelight",
                              "vWorldDirectionalPrelight"};
    glTransformFeedbackVaryings(program, 3, varyings, GL_INTERLEAVED_ATTRIBS);
    glLinkProgram(program);
    GLint linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (!linked)
        throw std::runtime_error("prelight transform-feedback link failed");
    glUseProgram(program);
    GLuint vao = 0, buffer = 0;
    GLuint framebuffer = 0, colorBuffer = 0;
    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glGenRenderbuffers(1, &colorBuffer);
    glBindRenderbuffer(GL_RENDERBUFFER, colorBuffer);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, 1, 1);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER,
                              colorBuffer);
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    glGenBuffers(1, &buffer);
    glBindBuffer(GL_TRANSFORM_FEEDBACK_BUFFER, buffer);
    glBufferData(GL_TRANSFORM_FEEDBACK_BUFFER, sizeof(float) * 10, nullptr,
                 GL_STREAM_READ);
    glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, buffer);
    glEnable(GL_RASTERIZER_DISCARD);
    const std::array<std::array<float, 4>, 4> colors{
        {{1.0f, 1.0f, 1.0f, 1.0f},
         {1.0f, 0.0f, 0.0f, 0.75f},
         {175.0f / 255.0f, 176.0f / 255.0f, 176.0f / 255.0f, 1.0f},
         {-1.0f, 0.5f, 2.0f, 0.25f}}};
    const std::array<std::array<float, 2>, 3> ranges{
        {{0.65f, 1.0f}, {0.0f, 1.0f}, {2.0f, -2.0f}}};
    // Native 7156/7159 consume the independently generated COLOR0 bytes.
    const std::array<std::array<float, 4>, 2> generatedColors{
        {{122.0f / 255.0f, 124.0f / 255.0f, 130.0f / 255.0f, 1.0f},
         {0.9f, 0.1f, 0.2f, 0.5f}}};
    const std::array<float, 3> sun{0.8f, 0.4f, 0.2f};
    glUniform3fv(glGetUniformLocation(program, "uSunColor"), 1, sun.data());
    const glm::mat4 identity(1.0f);
    glUniformMatrix4fv(glGetUniformLocation(program, "uModel"), 1, GL_FALSE,
                       &identity[0][0]);
    glVertexAttrib3f(1, 0.0f, 1.0f, 0.0f);
    for (bool generated : {false, true}) {
        glUniform1i(glGetUniformLocation(program, "uHasGeneratedPrelight"), generated);
        for (float sunY : {-0.5f, 0.0f, 0.000005f, 0.00002f, 0.5f}) {
            glUniform3f(glGetUniformLocation(program, "uSunDirection"), 0.0f, sunY,
                        0.0f);
            for (const auto &prelight : generatedColors) {
                glVertexAttrib4fv(10, prelight.data());
                for (int mode : {0, 13, 14, 15, 16, 17, 18, 19, 38, 46, 48}) {
                    const bool nativePrelight =
                            ((mode >= 13 && mode <= 19) || mode == 38 || mode == 46 || mode == 48) && generated;
                    glUniform1i(glGetUniformLocation(program, "uMaterialMode"), mode);
                    for (const auto &range : ranges) {
                        const auto scaleTrans =
                            foreverviewer::NativeVertexPrelightScaleTrans(range);
                        glUniform2fv(
                            glGetUniformLocation(program, "uVertexPrelightScaleTrans"),
                            1, scaleTrans.data());
                        for (const auto &color : colors) {
                            glVertexAttrib4fv(2, color.data());
                            glBeginTransformFeedback(GL_POINTS);
                            glDrawArrays(GL_POINTS, 0, 1);
                            glEndTransformFeedback();
                            std::array<float, 10> actual{};
                            glGetBufferSubData(GL_TRANSFORM_FEEDBACK_BUFFER, 0,
                                               sizeof(actual), actual.data());
                            for (unsigned channel = 0; channel < 4; ++channel) {
                                const float expected =
                                    nativePrelight && channel < 3
                                        ? std::clamp(color[channel] * scaleTrans[0] +
                                                         scaleTrans[1],
                                                     0.0f, 1.0f)
                                        : mode == 17 && generated && channel == 3
                                                ? 1.0f : color[channel];
                                if (!std::isfinite(actual[channel]) ||
                                    std::abs(actual[channel] - expected) > 1e-7f)
                                    throw std::runtime_error(
                                        "native PC3 authored-color remap changed: "
                                        "mode=" +
                                        std::to_string(mode) +
                                        " channel=" + std::to_string(channel) +
                                        " actual=" + std::to_string(actual[channel]) +
                                        " expected=" + std::to_string(expected) +
                                        " GL=" + std::to_string(glGetError()));
                            }
                            for (unsigned channel = 0; channel < 3; ++channel) {
                                const float factor = actual[channel] * prelight[3];
                                const float ambient = nativePrelight
                                                          ? prelight[channel] * factor
                                                          : 0.0f;
                                const float directional =
                                    nativePrelight
                                        ? std::clamp(prelight[channel] +
                                                         sun[channel] *
                                                             std::max(((mode >= 13 && mode <= 18) || mode == 46 || mode == 48) &&
                                                                     sunY * sunY > 9.99999944e-11f
                                                                     ? std::copysign(1.0f, sunY)
                                                                     : sunY, 0.0f),
                                                     0.0f, 1.0f) *
                                              factor
                                        : 0.0f;
                                if (std::abs(actual[4 + channel] - ambient) > 1e-7f ||
                                    std::abs(actual[7 + channel] - directional) > 1e-7f)
                                    throw std::runtime_error(
                                        "native PC3 vertex color outputs changed");
                            }
                        }
                    }
                }
            }
        }
    }
    // Exercise the production BGRA stream binding, not only generic floats.
    GLuint packedBuffer = 0;
    // The Snow terrain permutation uses the actual, unnormalized local normal
    // and model-space sun, unlike NormY. Native VS_a007c373 performs the dot,
    // directional saturation and authored/generated multiplication per vertex.
    glUniform1i(glGetUniformLocation(program, "uHasGeneratedPrelight"), 1);
    glUniform3f(glGetUniformLocation(program, "uSunDirection"), 0.125f, 0.25f, -0.5f);
    glUniform2f(glGetUniformLocation(program, "uVertexPrelightScaleTrans"), 0.4f, 0.6f);
    glVertexAttrib4f(2, 0.25f, 0.5f, 0.75f, 1.0f);
    glVertexAttrib4fv(10, generatedColors[1].data());
    const glm::mat4 quarterTurn(0,0,-1,0, 0,1,0,0, 1,0,0,0, 0,0,0,1);
    glm::mat4 scaledQuarterTurn = quarterTurn;
    scaledQuarterTurn[0] *= 2.0f;
    scaledQuarterTurn[2] *= 4.0f;
    for (bool worldSpace : {false, true})
    for (int mode : {13,14,15,16,17,18,19,46,48}) for (const auto &model : {identity, quarterTurn, scaledQuarterTurn}) {
        glUniform1i(glGetUniformLocation(program, "uWorldSpacePrelight"), worldSpace);
        glUniform1i(glGetUniformLocation(program, "uMaterialMode"), mode);
        glUniformMatrix4fv(glGetUniformLocation(program, "uModel"), 1, GL_FALSE,
                           &model[0][0]);
        for (const glm::vec3 normal : {glm::vec3(1,0,0), glm::vec3(0,-1,0),
                                       glm::vec3(0,4,0)}) {
            glVertexAttrib3fv(1, &normal[0]);
            glBeginTransformFeedback(GL_POINTS);
            glDrawArrays(GL_POINTS, 0, 1);
            glEndTransformFeedback();
            std::array<float, 10> actual{};
            glGetBufferSubData(GL_TRANSFORM_FEEDBACK_BUFFER, 0, sizeof(actual), actual.data());
            glm::vec3 localSun = glm::transpose(glm::mat3(model)) *
                    glm::vec3(0.125f,0.25f,-0.5f);
            if ((mode >= 13 && mode <= 18) || mode == 46 || mode == 48) localSun = glm::normalize(
                    glm::inverse(glm::mat3(model)) * glm::vec3(0.125f,0.25f,-0.5f));
            const float directional = worldSpace
                    ? std::max(glm::dot(glm::mat3(model) * normal,
                            glm::normalize(glm::vec3(0.125f,0.25f,-0.5f))), 0.0f)
                    : std::max(glm::dot(normal, localSun), 0.0f);
            for (unsigned channel = 0; channel < 3; ++channel) {
                const float factor = (0.25f * (channel + 1) * 0.4f + 0.6f) * 0.5f;
                const float ambient = generatedColors[1][channel] * factor;
                const float lit = std::clamp(generatedColors[1][channel] +
                        sun[channel] * directional, 0.0f, 1.0f) * factor;
                if (std::abs(actual[4 + channel] - ambient) > 1e-7f ||
                    std::abs(actual[7 + channel] - lit) > 1e-7f)
                    throw std::runtime_error("native terrain normal-space prelight changed");
            }
        }
    }
    glUniform1i(glGetUniformLocation(program, "uWorldSpacePrelight"), 0);
    const std::uint32_t packed = 0xff7a7c82u;
    glGenBuffers(1, &packedBuffer);
    glBindBuffer(GL_ARRAY_BUFFER, packedBuffer);
    glBufferData(GL_ARRAY_BUFFER, sizeof(packed), &packed, GL_STATIC_DRAW);
    glEnableVertexAttribArray(10);
    glVertexAttribPointer(10, GL_BGRA, GL_UNSIGNED_BYTE, GL_TRUE, 4, nullptr);
    glVertexAttrib4f(2, 1.0f, 1.0f, 1.0f, 1.0f);
    glUniform2f(glGetUniformLocation(program, "uVertexPrelightScaleTrans"), 1.0f, 0.0f);
    glBeginTransformFeedback(GL_POINTS);
    glDrawArrays(GL_POINTS, 0, 1);
    glEndTransformFeedback();
    std::array<float, 10> packedActual{};
    glGetBufferSubData(GL_TRANSFORM_FEEDBACK_BUFFER, 0,
                      sizeof(packedActual), packedActual.data());
    for (unsigned channel = 0; channel < 3; ++channel) {
        if (std::abs(packedActual[4 + channel] - generatedColors[0][channel]) > 1e-7f)
            throw std::runtime_error("native generated BGRA stream channel mismatch");
    }
    // Individual native shaders 7156/7159 replace authored alpha with
    // GenColorAlpha; a parentless TreePacked supplies the default one.
    glVertexAttrib4f(2, 1.0f, 1.0f, 1.0f, 0.75f);
    for (int mode : {0, 17, 38}) {
        glUniform1i(glGetUniformLocation(program, "uMaterialMode"), mode);
        for (bool enabled : {false, true}) {
            glUniform1i(glGetUniformLocation(program, "uUseTransTreeMip"), enabled);
            for (float alpha : {0.0f, 0.6076563f, 0.22103345f, 1.0f}) {
                glUniform1f(glGetUniformLocation(program, "uTransTreeMipAlpha"), alpha);
                glBeginTransformFeedback(GL_POINTS);
                glDrawArrays(GL_POINTS, 0, 1);
                glEndTransformFeedback();
                std::array<float, 10> actual{};
                glGetBufferSubData(GL_TRANSFORM_FEEDBACK_BUFFER, 0,
                                  sizeof(actual), actual.data());
                const float expected = mode == 38 && enabled ? alpha
                        : mode == 17 ? 1.0f : 0.75f;
                if (actual[3] != expected)
                    throw std::runtime_error("native TransTreeMip output alpha mismatch");
            }
        }
    }
    glDeleteBuffers(1, &packedBuffer);
    glDisable(GL_RASTERIZER_DISCARD);
    if (glGetError() != GL_NO_ERROR)
        throw std::runtime_error("prelight transform-feedback GL error");
    glDeleteBuffers(1, &buffer);
    glDeleteRenderbuffers(1, &colorBuffer);
    glDeleteFramebuffers(1, &framebuffer);
    glDeleteVertexArrays(1, &vao);
    glDeleteProgram(program);
    glDeleteShader(vertex);
}

void TestWorldFragmentPrelight(const std::string &source, bool translucent,
                               bool specular = false, bool selfIllum = false,
                               bool projected = false) {
    const auto block = selfIllum ? Between(source,
            "    if (uMaterialMode == 46) {", "    if (uMaterialMode == 47) {") : projected ? Between(source,
            "    if (uMaterialMode == 48) {", "    if (uMaterialMode >= 49 && uMaterialMode <= 51) {") : specular ? Between(source,
            "    if (uMaterialMode >= 13 && uMaterialMode <= 15) {",
            "    if (uMaterialMode == 63) {") : translucent ? Between(source,
            "    if (uMaterialMode == 16 || uMaterialMode == 17 ||",
            "    if (uMaterialMode == 18 || uMaterialMode == 19) {") : Between(source,
            "    if (uMaterialMode == 18 || uMaterialMode == 19) {",
            "    if (uMaterialMode == 20 || uMaterialMode == 30) {");
    const GLuint vertex = Compile(GL_VERTEX_SHADER, R"glsl(#version 330 core
void main() {
    vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)glsl");
    const GLuint pixel = Compile(GL_FRAGMENT_SHADER, std::string(R"glsl(#version 330 core
#extension GL_ARB_gpu_shader5 : enable
uniform int uMaterialMode;
uniform bool uHasGeneratedPrelight;
const bool uNativeBaseDiffusePrelight = false;
const bool uNativeTwoSidedDiffusePrelight = false;
const bool uReceivesShadows = true;
uniform bool uVertexColorIsPrelight;
const bool uNativeVertexSpecular = false;
const vec3 vSpecularCoordinate = vec3(0.0);
const bool uNativePixelSpecular = false;
const vec3 vSpecularEyeVector = vec3(0.0);
const vec3 vSpecularNormal = vec3(0.0);
const vec3 uSpecularLightDirectionVisual = vec3(0.0);
uniform int uLocalLightCount;
uniform vec4 uLocalLightColorInvRadius2[32];
uniform float visibility;
uniform sampler2D uTexture, uBlend2Texture, uBlendMaskTexture, uStripeTexture, uCloudTexture;
uniform sampler2D uSpecularTexture;
uniform samplerCube uEnvironmentTexture;
const vec2 vGrassBlend1Uv = vec2(0.25), vUv = vec2(0.5), vCloudUv = vec2(0.5);
const vec2 vGrassBlend2Uv = vec2(0.75,0.25), vGrassBlendMaskUv = vec2(0.25,0.75);
const vec3 vWorldNormal = vec3(0,1,0), uSunDirection = vec3(0,1,0);
const vec4 vColor = vec4(0.25,0.5,0.75,0.4);
const vec3 uAmbientColor = vec3(0.01,0.02,0.03), vWorldPosition = vec3(0);
const vec3 uSunColor = vec3(0.2,0.3,0.4);
const vec3 uCameraPosition = vec3(0,0,2);
const vec3 vWorldAmbientPrelight = vec3(0.1,0.2,0.3);
const vec3 vWorldDirectionalPrelight = vec3(0.4,0.8,0.9);
float shadowDiffuseFor(vec3 normal) { return visibility; }
float shadowSpecularFor(vec3 normal) { return 0.0; }
vec3 d3dCubeDirection(vec3 direction) { return direction; }
bool alphaComparePasses(float value) { return true; }
float localLightAttenuation(int index, vec3 position, out vec3 toLight) {
    toLight = vec3(0,1,0);
    return 0.5;
}
out vec4 fragColor;
void main() {
)glsl") + block + "}\n");
    const GLuint program = glCreateProgram();
    glAttachShader(program, vertex);
    glAttachShader(program, pixel);
    glLinkProgram(program);
    GLint linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (!linked) throw std::runtime_error("terrain prelight fragment link failed");
    glUseProgram(program);
    GLuint textures[3]{}, framebuffer = 0, vao = 0;
    glGenTextures(3, textures);
    const float white[4]{1,1,1,0.5f};
    for (unsigned unit = 0; unit < 2; ++unit) {
        glActiveTexture(GL_TEXTURE0 + unit);
        glBindTexture(GL_TEXTURE_2D, textures[unit]);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, 1, 1, 0, GL_RGBA, GL_FLOAT,
                     unit == 0 ? white : nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    }
    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_CUBE_MAP, textures[2]);
    for (unsigned face = 0; face < 6; ++face)
        glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + face, 0, GL_RGBA32F,
                     1, 1, 0, GL_RGBA, GL_FLOAT, white);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glUniform1i(glGetUniformLocation(program, "uEnvironmentTexture"), 2);
    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, textures[1], 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        throw std::runtime_error("terrain prelight framebuffer incomplete");
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    glViewport(0,0,1,1);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    glUniform1i(glGetUniformLocation(program, "uLocalLightCount"), 1);
    glUniform4f(glGetUniformLocation(program, "uLocalLightColorInvRadius2[0]"),
                2.0f, 1.0f, 0.5f, 1.0f);
    const std::vector<int> modes = selfIllum ? std::vector<int>{46}
                                             : projected ? std::vector<int>{48}
                                             : specular ? std::vector<int>{13,14,15}
                                             : translucent ? std::vector<int>{16,17,38}
                                               : std::vector<int>{18,19};
    for (int mode : modes) for (bool generated : {false,true}) {
        const bool nativePrelight = generated;
        glUniform1i(glGetUniformLocation(program, "uMaterialMode"), mode);
        glUniform1i(glGetUniformLocation(program, "uHasGeneratedPrelight"), generated);
        for (float shadow : {0.0f,0.25f,1.0f}) {
            glUniform1f(glGetUniformLocation(program, "visibility"), shadow);
            glDrawArrays(GL_TRIANGLES, 0, 3);
            std::array<float,4> actual{};
            glReadPixels(0,0,1,1,GL_RGBA,GL_FLOAT,actual.data());
            for (unsigned c = 0; c < 3; ++c) {
                const float ambient = nativePrelight ? 0.1f * (c+1)
                        : 0.25f * (c+1) * 0.01f * (c+1);
                const float directional = nativePrelight
                        ? std::array<float,3>{0.4f,0.8f,0.9f}[c]
                        : 0.25f * (c+1) * (0.01f * (c+1) + 0.2f + 0.1f * c);
                const float local = (translucent || specular) && !nativePrelight
                        ? std::array<float,3>{0.5f,0.25f,0.125f}[c] : 0.0f;
                const float light = ambient + (directional-ambient)*shadow + local;
                const float expected = selfIllum ? light + 1.0f : 2.0f * light;
                if (std::abs(actual[c] - expected) > 3e-7f)
                    throw std::runtime_error("world fragment lost interpolated prelight");
            }
            const float alpha = mode == 14 || mode == 15 ? 0.5f
                    : mode == 17 || mode == 38 ? 0.2f : 0.0f;
            if (actual[3] != alpha) throw std::runtime_error("world output alpha changed");
        }
    }
    if (!selfIllum && !projected && !specular && !translucent) {
        // Original Diff Diff A [DiffA] X2 PC3 samples TcBlend1/2/I
        // independently. Distinct texels reject the former shared address.
        const std::array<std::array<float,4>,4> texels{{
                {{0.125f,0.25f,0.5f,0}}, {{0.5f,0.125f,0.25f,0}},
                {{0.25f,0.5f,0.75f,0.5f}}, {{0.75f,0.5f,0.25f,0.5f}}}};
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, textures[0]);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, 2, 2, 0, GL_RGBA, GL_FLOAT, texels.data());
        glUniform1i(glGetUniformLocation(program, "uHasGeneratedPrelight"), 1);
        glUniform1f(glGetUniformLocation(program, "visibility"), 1.0f);
        for (int mode : {18,19}) {
            glUniform1i(glGetUniformLocation(program, "uMaterialMode"), mode);
            glDrawArrays(GL_TRIANGLES, 0, 3);
            std::array<float,4> actual{};
            glReadPixels(0,0,1,1,GL_RGBA,GL_FLOAT,actual.data());
            for (unsigned c = 0; c < 3; ++c) {
                float surface = texels[0][c] * 0.75f + texels[1][c] * 0.25f;
                if (mode == 19) surface = surface * 0.5f + texels[3][c] * 0.5f;
                const float expected = std::array<float,3>{0.4f,0.8f,0.9f}[c] *
                        surface * 2.0f * texels[3][c];
                if (std::abs(actual[c] - expected) > 3e-7f)
                    throw std::runtime_error("terrain fragment aliased independent blend coordinates");
            }
        }
    }
    if (glGetError() != GL_NO_ERROR) throw std::runtime_error("terrain prelight GL error");
    glDeleteVertexArrays(1,&vao);
    glDeleteFramebuffers(1,&framebuffer);
    glDeleteTextures(3,textures);
    glDeleteProgram(program);
    glDeleteShader(vertex);
    glDeleteShader(pixel);
    glActiveTexture(GL_TEXTURE0);
}

void Test(const std::string &source) {
    // Exercise all three production world fetches against an implicit lookup.
    // Distinct mip colors expose extra filtering and alpha-only LOD overrides.
    const auto world = Between(source,
            "    if (uMaterialMode == 5 || uMaterialMode == 36) {",
            "    if (uMaterialMode == 52 || uMaterialMode == 53) {");
    const auto block = Between(world,
            "vec4 diffuseTexel = ",
            "        bool worldAlphaPasses = ");
    const auto normal = Between(source, "vec4 encodedNormal = ",
                               "        if (uMaterialMode == 5 || uMaterialMode == 36 ||");
    const auto specular = Between(source, "vec4 specularTexel = ",
                                 "        vec3 normalLow = ");
    const auto water = Between(source,
            "    if (uMaterialMode == 20 || uMaterialMode == 30) {",
            "    if (uMaterialMode == 55) {");
    const auto waterReflection = Between(water, "vec4 reflection = ",
                                        "        vec4 refraction = ");
    const auto coordinates = Between(source, "    vec2 materialUv = ",
                                    "    vec3 normal = ");
    const auto anisotropic = Between(source, "vec4 sampleD3dAnisotropic(",
                                     "vec4 sampleVehicleDiffuseGloss(");
    const auto isotropic = Between(source, "float d3dIsotropicLod(",
                                   "bool nativeWarpOverClearDepth()");
    const auto fragment = std::string(R"glsl(#version 330 core
uniform sampler2D uTexture;
uniform sampler2D uNormalTexture;
uniform sampler2D uSpecularTexture;
uniform sampler2D uWaterReflectionTexture;
uniform bvec3 uWorldTextureAnisotropic;
uniform bool uNativeStartLogo;
uniform bool uNativeWarpMaterial;
uniform bool uNativeRoadGrid;
uniform bool clearDepth;
out vec4 result;
bool nativeWarpOverClearDepth() { return clearDepth; }
)glsl") + anisotropic + isotropic + R"glsl(
void main() {
    vec2 vUv = mat2(1.0, 1.0, -1.0, 1.0) * gl_FragCoord.xy / 8.0;
)glsl" + coordinates + "    vec2 normalUv = vUv;\n" + block + normal + specular +
            "vec2 reflectionUv = vUv; float reflectionBias = 1.25;\n" +
            waterReflection + R"glsl(
    vec4 expected = texture(uTexture, vUv);
    result = max(abs(diffuseTexel - expected),
                 max(abs(encodedNormal - expected), abs(specularTexel - expected)));
    result = max(result, abs(reflection - texture(uTexture, vUv, reflectionBias)));
}
)glsl";
    const GLuint program = glCreateProgram();
    const GLuint vertex = Compile(GL_VERTEX_SHADER, R"glsl(#version 330 core
void main() {
    vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)glsl");
    const GLuint pixel = Compile(GL_FRAGMENT_SHADER, fragment);
    glAttachShader(program, vertex);
    glAttachShader(program, pixel);
    glLinkProgram(program);
    GLint linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (!linked) throw std::runtime_error("sampling program did not link");
    glUseProgram(program);
    glUniform1i(glGetUniformLocation(program, "uTexture"), 0);
    glUniform1i(glGetUniformLocation(program, "uNormalTexture"), 0);
    glUniform1i(glGetUniformLocation(program, "uSpecularTexture"), 0);
    glUniform1i(glGetUniformLocation(program, "uWaterReflectionTexture"), 0);

    GLuint texture = 0, output = 0, framebuffer = 0, vao = 0;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    for (int mip = 0; mip < 5; ++mip) {
        const int size = 16 >> mip;
        // The vertex output already converts authored DDS rows. Asymmetric
        // rows expose a second V flip in glass while retaining mip coverage.
        std::vector<float> texels(size * size * 4);
        for (int y = 0; y < size; ++y) {
            for (int x = 0; x < size; ++x) {
                for (int channel = 0; channel < 4; ++channel) {
                    texels[(y * size + x) * 4 + channel] =
                            float(mip) / 8.0f + float(y) / float(size) / 4.0f +
                            float(x) / float(size) / 8.0f + float(channel) / 32.0f;
                }
            }
        }
        glTexImage2D(GL_TEXTURE_2D, mip, GL_RGBA32F, size, size, 0,
                     GL_RGBA, GL_FLOAT, texels.data());
    }
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glGenTextures(1, &output);
    glBindTexture(GL_TEXTURE_2D, output);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, 8, 8, 0,
                 GL_RGBA, GL_FLOAT, nullptr);
    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                           GL_TEXTURE_2D, output, 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        throw std::runtime_error("sampling framebuffer incomplete");
    glBindTexture(GL_TEXTURE_2D, texture);
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    glViewport(0, 0, 8, 8);
    glClearColor(1.0f, 1.0f, 1.0f, 1.0f);
    for (int aniso : {0, 1}) {
        glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY_EXT,
                        aniso ? 4.0f : 1.0f);
        for (int logo : {0, 1}) {
            for (int clear : {0, 1}) {
                for (int warp : {0, 1}) {
                    glUniform3i(glGetUniformLocation(program, "uWorldTextureAnisotropic"),
                                aniso, 0, 0);
                    glUniform1i(glGetUniformLocation(program, "uNativeStartLogo"), logo);
                    glUniform1i(glGetUniformLocation(program, "clearDepth"), clear);
                    glUniform1i(glGetUniformLocation(program, "uNativeWarpMaterial"), warp);
                    glUniform1i(glGetUniformLocation(program, "uNativeRoadGrid"), warp);
                    glClear(GL_COLOR_BUFFER_BIT);
                    glDrawArrays(GL_TRIANGLES, 0, 3);
                    float differences[8 * 8 * 4]{};
                    glReadPixels(0, 0, 8, 8, GL_RGBA, GL_FLOAT, differences);
                    for (float difference : differences) {
                        if (!std::isfinite(difference) || difference > 1e-6f)
                            throw std::runtime_error("diffuse RGBA sampler mismatch: aniso=" +
                                    std::to_string(aniso) + " logo=" + std::to_string(logo) +
                                    " clear=" + std::to_string(clear) +
                                    " warp=" + std::to_string(warp));
                    }
                }
            }
        }
    }
    if (glGetError() != GL_NO_ERROR) throw std::runtime_error("GL sampling error");
    glDeleteVertexArrays(1, &vao);
    glDeleteFramebuffers(1, &framebuffer);
    glDeleteTextures(1, &output);
    glDeleteTextures(1, &texture);
    glDeleteProgram(program);
    glDeleteShader(vertex);
    glDeleteShader(pixel);
}

void TestWorldFresnelAddress(const std::string &source) {
    const auto binding = Between(source,
            "        const bool worldFresnelAddress =",
            "        if (materialMode == 7 || materialMode == 8) {");
    for (const auto *required : {
            "NativeWorldUsesClampedFresnel(materialMode)",
            "hasTextureIndex(fresnelTextureIndex)",
            "GL_TEXTURE_WRAP_S,\n                                &worldFresnelWrapS",
            "GL_TEXTURE_WRAP_T,\n                                &worldFresnelWrapT",
            "setTextureAddress(GL_TEXTURE7, fresnelTextureIndex,\n                              GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE)"}) {
        if (binding.find(required) == std::string::npos)
            throw std::runtime_error("world Fresnel sampler binding changed");
    }
    if (source.find("setTextureAddress(GL_TEXTURE7, fresnelTextureIndex,\n"
                    "                              worldFresnelWrapS, worldFresnelWrapT)") ==
            std::string::npos)
        throw std::runtime_error("world Fresnel sampler state is not restored");

    const auto world = Between(source,
            "    if (uMaterialMode == 5 || uMaterialMode == 36) {",
            "    if (uMaterialMode == 52 || uMaterialMode == 53) {");
    const auto packed = Between(world,
            "            reflectSoft = reflectSoftSample.rgb * lightGen.r;",
            "            float softIntensity =");
    const auto rgb = Between(world,
            "            // Full-RGB generated-light permutation",
            "        if (uMaterialDebugMode == 1) {");
    const GLuint vertex = Compile(GL_VERTEX_SHADER, R"glsl(#version 330 core
void main() {
    vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)glsl");
    for (bool day : {false, true}) {
        const auto fetch = Between(day ? packed : rgb,
                "            fresnel = texture(",
                "            softSpecular =");
        // The address-control lookup is in archived DDS coordinates;
        // both native permutations reverse that resource's vertical axis.
        const auto fragment = std::string(R"glsl(#version 330 core
uniform sampler2D uFresnelTexture;
uniform sampler2D expectedTexture;
uniform vec2 lookup;
out vec4 result;
void main() {
    vec3 normal = vec3(1.0, 0.0, 0.0);
    vec3 normalLow = normal;
    vec3 reflected = normal;
    vec3 eyeToPosition = vec3(-lookup.x, 0.0, 0.0);
    vec3 fresnel;
    vec4 specularTexel = vec4(0.0, 0.0, 0.0,
)glsl") + "1.0 - lookup.y);\n" + fetch + R"glsl(
    result = vec4(abs(fresnel - texture(expectedTexture, lookup).rgb), 0.0);
}
)glsl";
        const GLuint pixel = Compile(GL_FRAGMENT_SHADER, fragment);
        const GLuint program = glCreateProgram();
        glAttachShader(program, vertex);
        glAttachShader(program, pixel);
        glLinkProgram(program);
        GLint linked = 0;
        glGetProgramiv(program, GL_LINK_STATUS, &linked);
        if (!linked) throw std::runtime_error("world Fresnel program did not link");
        glUseProgram(program);
        glUniform1i(glGetUniformLocation(program, "uFresnelTexture"), 0);
        glUniform1i(glGetUniformLocation(program, "expectedTexture"), 1);

        float texels[4 * 4 * 4]{};
        for (int y = 0; y < 4; ++y) {
            for (int x = 0; x < 4; ++x) {
                for (int c = 0; c < 4; ++c)
                    texels[(y * 4 + x) * 4 + c] =
                            (x == 0 ? 0.8f : 0.1f * x) + 0.03f * y + 0.01f * c;
            }
        }
        GLuint textures[3]{}, framebuffer = 0, vao = 0;
        glGenTextures(3, textures);
        for (int unit = 0; unit < 2; ++unit) {
            glActiveTexture(GL_TEXTURE0 + unit);
            glBindTexture(GL_TEXTURE_2D, textures[unit]);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, 4, 4, 0,
                         GL_RGBA, GL_FLOAT, texels);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        }
        glActiveTexture(GL_TEXTURE2);
        glBindTexture(GL_TEXTURE_2D, textures[2]);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, 1, 1, 0,
                     GL_RGBA, GL_FLOAT, nullptr);
        glGenFramebuffers(1, &framebuffer);
        glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                               GL_TEXTURE_2D, textures[2], 0);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
            throw std::runtime_error("world Fresnel framebuffer incomplete");
        glGenVertexArrays(1, &vao);
        glBindVertexArray(vao);
        glViewport(0, 0, 1, 1);
        glActiveTexture(GL_TEXTURE0);
        for (int mode : {5, 36}) {
            const GLint address = foreverviewer::NativeWorldUsesClampedFresnel(mode)
                    ? GL_CLAMP_TO_EDGE : GL_MIRRORED_REPEAT;
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, address);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, address);
            for (float u : {-0.25f, -0.009279204f, 0.0f, 0.75f, 1.0f, 1.25f}) {
                for (float v : {-0.25f, 0.0f, 0.25069046f, 1.0f, 1.25f}) {
                    glUniform2f(glGetUniformLocation(program, "lookup"), u, v);
                    glDrawArrays(GL_TRIANGLES, 0, 3);
                    float differences[4]{};
                    glReadPixels(0, 0, 1, 1, GL_RGBA, GL_FLOAT, differences);
                    for (float difference : differences) {
                        if (!std::isfinite(difference) || difference > 1e-6f)
                            throw std::runtime_error("world Fresnel mirrored a clamped lookup");
                    }
                }
            }
        }
        if (glGetError() != GL_NO_ERROR) throw std::runtime_error("world Fresnel GL error");
        glDeleteVertexArrays(1, &vao);
        glDeleteFramebuffers(1, &framebuffer);
        glDeleteTextures(3, textures);
        glDeleteProgram(program);
        glDeleteShader(pixel);
        glActiveTexture(GL_TEXTURE0);
    }
    glDeleteShader(vertex);
}

void TestTweenFresnel(const std::string &source) {
    const auto tween = Between(source, "// Installed Tween TDiff_Spec",
                               "    vec3 sun = normalize(uSunDirection);");
    const auto fetch = Between(tween, "        vec3 fresnel = texture(",
                               "        vec3 softSpecular =");
    const auto fragment = std::string(R"glsl(#version 330 core
uniform sampler2D uFresnelTexture;
uniform vec2 lookup;
out vec4 result;
void main() {
    vec3 normal = vec3(0.0, 0.0, 1.0);
    vec3 normalLow = normal;
    vec3 eyeToPosition = vec3(sqrt(1.0 - lookup.x * lookup.x), 0.0, -lookup.x);
    vec3 reflected = reflect(eyeToPosition, normal);
    vec4 specularTexel = vec4(0.0, 0.0, 0.0, lookup.y);
)glsl") + fetch + R"glsl(
    result = vec4(fresnel, 1.0);
}
)glsl";
    const GLuint vertex = Compile(GL_VERTEX_SHADER, R"glsl(#version 330 core
void main() {
    vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)glsl");
    const GLuint pixel = Compile(GL_FRAGMENT_SHADER, fragment);
    const GLuint program = glCreateProgram();
    glAttachShader(program, vertex);
    glAttachShader(program, pixel);
    glLinkProgram(program);
    GLint linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (!linked) throw std::runtime_error("Tween Fresnel program did not link");
    glUseProgram(program);

    // Native reverses the authored DDS rows before binding FresnelSpec.
    // Asymmetric rows expose the missing V conversion, including both ends
    // of the gloss range and fractional, bilinearly interpolated lookups.
    const float rows[] = {0.9f, 0.6f, 0.2f, 0.05f};
    float texels[4 * 4]{};
    for (int row = 0; row < 4; ++row) {
        for (int channel = 0; channel < 3; ++channel)
            texels[row * 4 + channel] = rows[row];
        texels[row * 4 + 3] = 1.0f;
    }
    GLuint texture = 0, output = 0, framebuffer = 0, vao = 0;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, 1, 4, 0,
                 GL_RGBA, GL_FLOAT, texels);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glGenTextures(1, &output);
    glBindTexture(GL_TEXTURE_2D, output);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, 1, 1, 0,
                 GL_RGBA, GL_FLOAT, nullptr);
    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                           GL_TEXTURE_2D, output, 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        throw std::runtime_error("Tween Fresnel framebuffer incomplete");
    glBindTexture(GL_TEXTURE_2D, texture);
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    glViewport(0, 0, 1, 1);
    for (float cosine : {-0.5f, 0.0f, 0.5f, 1.0f}) {
        for (float gloss : {0.0f, 0.25f, 0.5f, 0.75f, 1.0f}) {
            glUniform2f(glGetUniformLocation(program, "lookup"), cosine, gloss);
            glDrawArrays(GL_TRIANGLES, 0, 3);
            float actual[4]{};
            glReadPixels(0, 0, 1, 1, GL_RGBA, GL_FLOAT, actual);
            // Sample the reversed native row order at the native gloss V.
            const float position = std::fmax(0.0f, std::fmin(3.0f, gloss * 4.0f - 0.5f));
            const int lo = static_cast<int>(position);
            const int hi = std::min(3, lo + 1);
            const float fraction = position - static_cast<float>(lo);
            const float visibility = std::fmax(0.0f, std::fmin(1.0f, (cosine + 0.3f) * 4.0f));
            const float expected = (rows[3 - lo] * (1.0f - fraction) +
                                    rows[3 - hi] * fraction) * visibility;
            for (int channel = 0; channel < 3; ++channel) {
                if (!std::isfinite(actual[channel]) ||
                    std::abs(actual[channel] - expected) > 1e-6f)
                    throw std::runtime_error("Tween Fresnel native row mismatch: gloss=" +
                            std::to_string(gloss) + " cosine=" + std::to_string(cosine));
            }
        }
    }
    if (glGetError() != GL_NO_ERROR) throw std::runtime_error("Tween Fresnel GL error");
    glDeleteVertexArrays(1, &vao);
    glDeleteFramebuffers(1, &framebuffer);
    glDeleteTextures(1, &output);
    glDeleteTextures(1, &texture);
    glDeleteProgram(program);
    glDeleteShader(vertex);
    glDeleteShader(pixel);
}

void TestGrassPreLightRows(const std::string &source) {
    const auto fetch = Between(source,
            "            vec2 prelightUv = uGeneratedLighting && uHasPreLightMapping",
            "            lightGen = decodeTerrainPreLightRgb");
    const auto fragment = std::string(R"glsl(#version 330 core
uniform sampler2D uPreLightTexture;
uniform bool uGeneratedLighting;
uniform bool uHasPreLightMapping;
uniform bool uPackedPreLightAD;
uniform vec2 vPreLightUv;
uniform vec2 vUv1;
out vec4 result;
void main() {
)glsl") + fetch + R"glsl(
    result = vec4(lightGen, 1.0);
}
)glsl";
    const GLuint vertex = Compile(GL_VERTEX_SHADER, R"glsl(#version 330 core
void main() {
    vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)glsl");
    const GLuint pixel = Compile(GL_FRAGMENT_SHADER, fragment);
    const GLuint program = glCreateProgram();
    glAttachShader(program, vertex);
    glAttachShader(program, pixel);
    glLinkProgram(program);
    GLint linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (!linked) throw std::runtime_error("Grass prelight program did not link");
    glUseProgram(program);

    // Distinct RGB rows expose the atlas representation; distinct columns
    // also verify mapped versus authored-UV selection and its fallback.
    const float texels[] = {0.1f, 0.2f, 0.3f, 1.0f, 0.4f, 0.5f, 0.6f, 1.0f,
                            0.6f, 0.7f, 0.8f, 1.0f, 0.9f, 0.3f, 0.1f, 1.0f};
    GLuint texture = 0, output = 0, framebuffer = 0, vao = 0;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, 2, 2, 0,
                 GL_RGBA, GL_FLOAT, texels);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glGenTextures(1, &output);
    glBindTexture(GL_TEXTURE_2D, output);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, 1, 1, 0,
                 GL_RGBA, GL_FLOAT, nullptr);
    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                           GL_TEXTURE_2D, output, 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        throw std::runtime_error("Grass prelight framebuffer incomplete");
    glBindTexture(GL_TEXTURE_2D, texture);
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    glViewport(0, 0, 1, 1);
    for (int generated : {0, 1}) {
        for (int mapped : {1, 0}) {
            for (int packed : {0, 1}) {
                for (int row : {0, 1}) {
                    glUniform1i(glGetUniformLocation(program, "uGeneratedLighting"), generated);
                    glUniform1i(glGetUniformLocation(program, "uHasPreLightMapping"), mapped);
                    glUniform1i(glGetUniformLocation(program, "uPackedPreLightAD"), packed);
                    glUniform2f(glGetUniformLocation(program, "vPreLightUv"), 0.25f,
                                row ? 0.75f : 0.25f);
                    glUniform2f(glGetUniformLocation(program, "vUv1"), 0.75f,
                                row ? 0.25f : 0.75f);
                    glDrawArrays(GL_TRIANGLES, 0, 3);
                    float actual[4]{};
                    glReadPixels(0, 0, 1, 1, GL_RGBA, GL_FLOAT, actual);
                    const int column = generated && mapped ? 0 : 1;
                    int sampledRow = column == 0 ? row : 1 - row;
                    const float *expected = texels + (sampledRow * 2 + column) * 4;
                    for (int channel = 0; channel < 4; ++channel) {
                        if (!std::isfinite(actual[channel]) ||
                            std::abs(actual[channel] - expected[channel]) > 1e-6f)
                            throw std::runtime_error("Grass prelight row mismatch: generated=" +
                                    std::to_string(generated) + " mapped=" + std::to_string(mapped) +
                                    " packed=" + std::to_string(packed));
                    }
                }
            }
        }
    }
    if (glGetError() != GL_NO_ERROR) throw std::runtime_error("Grass prelight GL error");
    glDeleteVertexArrays(1, &vao);
    glDeleteFramebuffers(1, &framebuffer);
    glDeleteTextures(1, &output);
    glDeleteTextures(1, &texture);
    glDeleteProgram(program);
    glDeleteShader(vertex);
    glDeleteShader(pixel);
}

void TestColdLightMapRows(const std::string &source) {
    const auto boundary = Between(source, "        // Cold raster rows", "        while (glGetError()");
    if (boundary.find("level < compressedLightMapLevels.size()") == std::string::npos ||
        boundary.find("NativeDxtFlipVertical(&compressedLightMapLevels[level], size, size,") == std::string::npos ||
        boundary.find("PackedAd") != std::string::npos)
        throw std::runtime_error("Cold atlas rows must convert every mip independently of channel meaning");
    const auto fetch = Between(source,
            "            vec2 prelightUv = uGeneratedLighting && uHasPreLightMapping",
            "            lightGen = decodeTerrainPreLightRgb");
    const GLuint vs = Compile(GL_VERTEX_SHADER, R"glsl(#version 330 core
void main() {
    vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)glsl");
    const GLuint ps = Compile(GL_FRAGMENT_SHADER, std::string(R"glsl(#version 330 core
uniform sampler2D uPreLightTexture, referenceTexture;
uniform bool uGeneratedLighting, uHasPreLightMapping, uPackedPreLightAD;
uniform vec2 vPreLightUv, vUv1, nativeUv;
out vec4 result;
void main() {
)glsl") + fetch + R"glsl(
    result = vec4(lightGen - texture(referenceTexture, nativeUv).rgb, 1);
}
)glsl");
    GLuint program = glCreateProgram();
    glAttachShader(program, vs); glAttachShader(program, ps); glLinkProgram(program);
    GLint linked = 0; glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (!linked) throw std::runtime_error("Cold atlas row test did not link");
    glUseProgram(program);
    glUniform1i(glGetUniformLocation(program, "uGeneratedLighting"), 1);
    glUniform1i(glGetUniformLocation(program, "uHasPreLightMapping"), 1);
    glUniform1i(glGetUniformLocation(program, "referenceTexture"), 1);
    GLuint textures[3], vao, framebuffer;
    glGenTextures(3, textures); glGenVertexArrays(1, &vao); glBindVertexArray(vao);
    glGenFramebuffers(1, &framebuffer); glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glBindTexture(GL_TEXTURE_2D, textures[2]);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, 1, 1, 0, GL_RGBA, GL_FLOAT, nullptr);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, textures[2], 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        throw std::runtime_error("Cold atlas row framebuffer incomplete");
    glViewport(0, 0, 1, 1); glDisable(GL_DEPTH_TEST); glDisable(GL_BLEND);
    for (unsigned mip = 0; mip < foreverviewer::NativeLightMapMipLevelCount(8192u); ++mip) {
        const unsigned width = 32u >> mip, height = 64u >> mip;
        std::vector<unsigned char> raw(width * height / 2u);
        for (unsigned block = 0; block < raw.size() / 8u; ++block) {
            raw[block * 8] = static_cast<unsigned char>(0xffu - block * 11u);
            raw[block * 8 + 1] = static_cast<unsigned char>(0xffu - block * 17u);
            for (unsigned row = 0; row < 4; ++row)
                raw[block * 8 + 4 + row] = static_cast<unsigned char>(row * 0x55u);
        }
        auto converted = raw;
        if (!foreverviewer::NativeDxtFlipVertical(&converted, width, height, 0x31545844u))
            throw std::runtime_error("Cold atlas row conversion rejected a mip");
        for (unsigned unit = 0; unit < 2; ++unit) {
            glActiveTexture(GL_TEXTURE0 + unit); glBindTexture(GL_TEXTURE_2D, textures[unit]);
            glCompressedTexImage2D(GL_TEXTURE_2D, 0, GL_COMPRESSED_RGBA_S3TC_DXT1_EXT,
                    width, height, 0, raw.size(), unit == 0 ? converted.data() : raw.data());
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        }
        for (int packed : {0, 1}) for (unsigned y = 0; y < height; ++y)
        for (unsigned x = 0; x < width; ++x) {
            const float u = (x + .5f) / width, v = (y + .5f) / height;
            glUniform1i(glGetUniformLocation(program, "uPackedPreLightAD"), packed);
            glUniform2f(glGetUniformLocation(program, "nativeUv"), u, v);
            glUniform2f(glGetUniformLocation(program, "vPreLightUv"), u, 1.0f - v);
            glDrawArrays(GL_TRIANGLES, 0, 3);
            std::array<float, 4> actual;
            glReadPixels(0, 0, 1, 1, GL_RGBA, GL_FLOAT, actual.data());
            if (actual != std::array<float, 4>{0, 0, 0, 1})
                throw std::runtime_error("Cold light-map row conversion disagrees with native-coordinate sampling");
        }
    }
    glDeleteTextures(3, textures); glDeleteVertexArrays(1, &vao); glDeleteFramebuffers(1, &framebuffer);
    glDeleteProgram(program); glDeleteShader(vs); glDeleteShader(ps); glActiveTexture(GL_TEXTURE0);
}

void TestGrassCloudSkipping(const std::string &source) {
    const auto branch = Between(source,
            "    if (uMaterialMode >= 1 && uMaterialMode <= 3) {",
            "    if (uMaterialMode == 4) {");
    const auto output = Between(branch, "        vec3 clouds =", "        return;");
    const auto fragment = std::string(R"glsl(#version 330 core
uniform sampler2D uCloudTexture, uStripeTexture, uFresnelTexture;
uniform bool uSkipCloudTexture;
uniform float uGrassLightingScale;
const vec2 vCloudUv = vec2(.25);
const vec2 vGrassStripeUv = vec2(.25);
const vec3 vWorldPosition = vec3(0);
const vec3 uCameraPosition = vec3(0,1,0);
out vec4 fragColor;
void main() {
    vec3 grass = vec3(.2, .3, .4);
    vec3 prelight = vec3(.4, .3, .2);
)glsl") + output + "}\n";
    const GLuint vertex = Compile(GL_VERTEX_SHADER, R"glsl(#version 330 core
void main() {
    vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    gl_Position = vec4(p * 2.0 - 1.0, 0, 1);
}
)glsl");
    const GLuint pixel = Compile(GL_FRAGMENT_SHADER, fragment);
    const GLuint program = glCreateProgram();
    glAttachShader(program, vertex);
    glAttachShader(program, pixel);
    glLinkProgram(program);
    GLint linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (!linked) throw std::runtime_error("Grass cloud program did not link");
    glUseProgram(program);
    GLuint textures[4]{}, framebuffer = 0, vao = 0;
    glGenTextures(4, textures);
    const float stripe[]{.25f,.5f,.75f,1};
    const float fresnel[]{.3f,.2f,.1f,1};
    const char *names[]{"uCloudTexture", "uStripeTexture", "uFresnelTexture"};
    for (unsigned index = 0u; index < 4u; ++index) {
        glActiveTexture(GL_TEXTURE0 + index);
        glBindSampler(index, 0);
        glBindTexture(GL_TEXTURE_2D, textures[index]);
        const float *values = index == 1u ? stripe : index == 2u ? fresnel : nullptr;
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, 1, 1, 0, GL_RGBA, GL_FLOAT, values);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        if (index < 3u) glUniform1i(glGetUniformLocation(program, names[index]), index);
    }
    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, textures[3], 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        throw std::runtime_error("Grass cloud framebuffer incomplete");
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    glViewport(0, 0, 1, 1);
    glDisable(GL_BLEND);
    const float grass[]{.2f,.3f,.4f}, light[]{.4f,.3f,.2f};
    for (const std::array<float, 4u> clouds : {
                std::array<float, 4u>{126.f/255.f,124.f/255.f,126.f/255.f,1.f},
                std::array<float, 4u>{.2f,.6f,.4f,1.f}}) {
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, textures[0]);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 1, 1, GL_RGBA, GL_FLOAT, clouds.data());
        for (unsigned passes : {0u, 1u, 2u}) {
            for (unsigned generator : {0u, 1u, 2u, 3u}) {
                const bool skip = foreverviewer::NativeWorldSkipsPlainSampler(passes, generator);
                glUniform1i(glGetUniformLocation(program, "uSkipCloudTexture"), skip);
                for (int mode : {1, 2, 3}) {
                    for (bool authored : {false, true}) {
                        glUniform1f(glGetUniformLocation(program, "uGrassLightingScale"),
                                    foreverviewer::NativeGrassLightingScale(mode, authored));
                        glDrawArrays(GL_TRIANGLES, 0, 3);
                        float actual[4]{};
                        glReadPixels(0, 0, 1, 1, GL_RGBA, GL_FLOAT, actual);
                        for (unsigned channel = 0u; channel < 4u; ++channel) {
                            const float expected = channel == 3u ? 1.f :
                                    grass[channel] * light[channel] * stripe[channel] * fresnel[channel] *
                                    (mode == 1 && authored ? 8.f : 4.f) *
                                    (passes == 1u && generator == 2u ? 1.f : clouds[channel] * 2.f);
                            if (!std::isfinite(actual[channel]) ||
                                std::abs(actual[channel] - expected) > 1e-6f)
                                throw std::runtime_error("Grass ignored the native plain-sampler permutation");
                        }
                    }
                }
            }
        }
    }
    if (glGetError() != GL_NO_ERROR) throw std::runtime_error("Grass cloud GL error");
    glDeleteVertexArrays(1, &vao);
    glDeleteFramebuffers(1, &framebuffer);
    glDeleteTextures(4, textures);
    glDeleteProgram(program);
    glDeleteShader(vertex);
    glDeleteShader(pixel);
}

void TestWorldSpecularCloudSkipping(const std::string &source, int family = 5) {
    const auto branch = family == 49 ? Between(source,
            "    if (uMaterialMode >= 49 && uMaterialMode <= 51) {",
            "    if (uMaterialMode == 40) {") : family == 52 ? Between(source,
            "    if (uMaterialMode == 52 || uMaterialMode == 53) {",
            "    if (uMaterialMode == 37) {") : Between(source,
            "    if (uMaterialMode == 5 || uMaterialMode == 36) {",
            "    if (uMaterialMode == 62) {");
    const auto cloudFetch = Between(
            branch, "        vec3 clouds =", family == 49 ? "        fragColor =" :
            family == 52 ? "        vec3 color =" : "        vec3 eyeToPosition");
    const auto fragment = std::string(R"glsl(#version 330 core
uniform sampler2D uCloudTexture;
uniform bool uSkipCloudTexture;
const bvec4 uWorldSpecularSamplerSkips = bvec4(false);
const vec2 vCloudUv = vec2(.25);
out vec4 fragColor;
void main() {
    vec3 diffuseTerm = vec3(.2, .3, .4);
)glsl") + cloudFetch + R"glsl(
    fragColor = vec4(diffuseTerm * clouds * 2.0 + vec3(.07, .08, .09), 1.0);
}
)glsl";
    const GLuint vertex = Compile(GL_VERTEX_SHADER, R"glsl(#version 330 core
void main() {
    vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    gl_Position = vec4(p * 2.0 - 1.0, 0, 1);
}
)glsl");
    const GLuint pixel = Compile(GL_FRAGMENT_SHADER, fragment);
    const GLuint program = glCreateProgram();
    glAttachShader(program, vertex);
    glAttachShader(program, pixel);
    glLinkProgram(program);
    GLint linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (!linked) throw std::runtime_error("World specular cloud program did not link");
    glUseProgram(program);

    GLuint textures[2]{}, framebuffer = 0, vao = 0;
    glGenTextures(2, textures);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, textures[0]);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, 1, 1, 0,
                 GL_RGBA, GL_FLOAT, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glUniform1i(glGetUniformLocation(program, "uCloudTexture"), 0);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, textures[1]);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, 1, 1, 0,
                 GL_RGBA, GL_FLOAT, nullptr);
    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                           GL_TEXTURE_2D, textures[1], 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        throw std::runtime_error("World specular cloud framebuffer incomplete");
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    glViewport(0, 0, 1, 1);

    constexpr float Diffuse[]{.2f, .3f, .4f};
    constexpr float Specular[]{.07f, .08f, .09f};
    for (const std::array<float, 4u> clouds : {
                std::array<float, 4u>{.2f, .6f, .4f, 1.f},
                std::array<float, 4u>{.8f, .3f, .7f, 1.f}}) {
        glActiveTexture(GL_TEXTURE0);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 1, 1,
                        GL_RGBA, GL_FLOAT, clouds.data());
        for (unsigned passes : {0u, 1u, 2u}) {
            for (unsigned generator : {0u, 1u, 2u, 3u}) {
                const bool skip = foreverviewer::NativeWorldSkipsPlainSampler(
                        passes, generator);
                glUniform1i(glGetUniformLocation(
                                    program, "uSkipCloudTexture"), skip);
                glDrawArrays(GL_TRIANGLES, 0, 3);
                float actual[4]{};
                glReadPixels(0, 0, 1, 1, GL_RGBA, GL_FLOAT, actual);
                for (unsigned channel = 0; channel < 3; ++channel) {
                    const float expected = Diffuse[channel] *
                            (skip ? 1.0f : clouds[channel] * 2.0f) +
                            Specular[channel];
                    if (!std::isfinite(actual[channel]) ||
                        std::abs(actual[channel] - expected) > 1e-6f) {
                        throw std::runtime_error(
                                "World specular shader sampled skipped GenPlain clouds");
                    }
                }
            }
        }
    }
    if (glGetError() != GL_NO_ERROR)
        throw std::runtime_error("World specular cloud GL error");
    glDeleteVertexArrays(1, &vao);
    glDeleteFramebuffers(1, &framebuffer);
    glDeleteTextures(2, textures);
    glDeleteProgram(program);
    glDeleteShader(vertex);
    glDeleteShader(pixel);
    glActiveTexture(GL_TEXTURE0);
}

void TestStadiumScreenDirectionalShadow(const std::string &source) {
    using foreverviewer::NativeWarpScreenUsesDirectionalShadow;
    if (source.find("instance.dynamicVehicle, materialMode == 4") ==
            std::string::npos) {
        throw std::runtime_error(
                "Stadium screen lost exact half-pixel raster dispatch");
    }
    if (!NativeWarpScreenUsesDirectionalShadow(
                "Stadium\\Media\\Material\\StadiumWarpScreen8x1C", false) ||
        NativeWarpScreenUsesDirectionalShadow(
                "Stadium\\Media\\Material\\StadiumWarpScreen8x1C", true) ||
        NativeWarpScreenUsesDirectionalShadow(
                "Stadium\\Media\\Material\\StadiumCircuitScreen", false)) {
        throw std::runtime_error(
                "Stadium screen lost its native light-context selection");
    }
    const auto branch = Between(source,
            "    if (uMaterialMode == 4) {",
            "    if (uMaterialMode == 10 || uMaterialMode == 11) {");
    const auto output = Between(
            branch, "        vec4 advert =", "        return;");
    if (output.find("uWorldTextureAnisotropic.y\n"
                    "                ? sampleD3dAnisotropic(uMaskTexture, vUv1)") ==
                std::string::npos ||
        source.find("worldSamples(screenMaterial ? \"Mask\" : \"Normal\"") ==
                std::string::npos ||
        source.find("screenMaterial ? maskTextureIndex\n"
                    "                                                : normalTextureIndex") ==
                std::string::npos) {
        throw std::runtime_error(
                "Stadium screen lost its D3D anisotropic mask dispatch");
    }
    const auto anisotropic = Between(
            source, "vec4 sampleD3dAnisotropic(",
            "vec4 sampleVehicleDiffuseGloss");
    const auto fragment = std::string(R"glsl(#version 330 core
uniform sampler2D uTexture, uMaskTexture, uCloudTexture;
uniform bvec3 uWorldTextureAnisotropic;
uniform bool uSkipCloudTexture;
uniform float visibility;
uniform bool uNativeWarpScreenShadow;
const vec2 vUv = vec2(0.5);
const vec2 vUv1 = vec2(0.5);
const vec2 vCloudUv = vec2(0.5);
out vec4 fragColor;
float shadowDiffuseFor(vec3 normal) { return visibility; }
)glsl") + anisotropic + R"glsl(
void main() {
)glsl" + output + "}\n";
    const GLuint vertex = Compile(GL_VERTEX_SHADER, R"glsl(#version 330 core
void main() {
    vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)glsl");
    const GLuint pixel = Compile(GL_FRAGMENT_SHADER, fragment);
    const GLuint program = glCreateProgram();
    glAttachShader(program, vertex);
    glAttachShader(program, pixel);
    glLinkProgram(program);
    GLint linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (!linked)
        throw std::runtime_error("Stadium screen program did not link");
    glUseProgram(program);

    constexpr float Advert[]{0.2f, 0.4f, 0.6f, 0.8f};
    constexpr float Mask[]{0.8f, 0.2f, 0.4f, 0.25f};
    constexpr float Clouds[]{0.5f, 0.25f, 1.0f, 1.0f};
    const float *texels[]{Advert, Mask, Clouds, nullptr};
    const char *names[]{"uTexture", "uMaskTexture", "uCloudTexture"};
    GLuint textures[4]{}, framebuffer = 0, vao = 0;
    glGenTextures(4, textures);
    for (unsigned index = 0u; index < 4u; ++index) {
        glActiveTexture(GL_TEXTURE0 + index);
        glBindTexture(GL_TEXTURE_2D, textures[index]);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, 1, 1, 0,
                     GL_RGBA, GL_FLOAT, texels[index]);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        if (index < 3u)
            glUniform1i(glGetUniformLocation(program, names[index]), index);
    }
    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                           GL_TEXTURE_2D, textures[3], 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        throw std::runtime_error("Stadium screen framebuffer incomplete");
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    glViewport(0, 0, 1, 1);
    glDisable(GL_BLEND);
    for (bool anisotropicMask : {false, true}) {
        glUniform3i(glGetUniformLocation(
                            program, "uWorldTextureAnisotropic"),
                    GL_FALSE, anisotropicMask, GL_FALSE);
        for (bool skipClouds : {false, true}) {
            glUniform1i(glGetUniformLocation(
                                program, "uSkipCloudTexture"), skipClouds);
            for (bool enabled : {false, true}) {
                glUniform1i(glGetUniformLocation(
                                    program, "uNativeWarpScreenShadow"), enabled);
                for (float shadow : {0.15f, 0.42f, 1.0f}) {
                    glUniform1f(glGetUniformLocation(program, "visibility"), shadow);
                    glDrawArrays(GL_TRIANGLES, 0, 3);
                    float actual[4]{};
                    glReadPixels(0, 0, 1, 1, GL_RGBA, GL_FLOAT, actual);
                    for (unsigned channel = 0u; channel < 3u; ++channel) {
                        const float blended =
                                Advert[channel] * (1.0f - Mask[3]) +
                                Mask[channel] * Mask[3];
                        const float expected = blended *
                                (skipClouds ? 127.0f / 255.0f : Clouds[channel]) *
                                (enabled ? shadow : 1.0f) * 2.0f;
                        if (!std::isfinite(actual[channel]) ||
                            std::abs(actual[channel] - expected) > 1e-6f)
                            throw std::runtime_error(
                                    "Stadium screen cloud or shadow context changed");
                    }
                    if (actual[3] != 1.0f)
                        throw std::runtime_error("Stadium screen alpha changed");
                }
            }
        }
    }
    if (glGetError() != GL_NO_ERROR)
        throw std::runtime_error("Stadium screen GL error");
    glDeleteVertexArrays(1, &vao);
    glDeleteFramebuffers(1, &framebuffer);
    glDeleteTextures(4, textures);
    glDeleteProgram(program);
    glDeleteShader(vertex);
    glDeleteShader(pixel);
}

void TestVDepTargetOrigin(const std::string &source) {
    if (source.find("foreverviewer::NativeVDepViewportOriginScale()") == std::string::npos ||
        source.find("? vdepViewportOrigin[0]") == std::string::npos ||
        source.find("? vdepViewportOrigin[1]") == std::string::npos)
        throw std::runtime_error("VDep target origin lost renderer dispatch");
    const auto correction = Between(source, "gl_Position.xy += gl_Position.w *",
                                    "    gl_ClipDistance[0]");
    const GLuint vertex = Compile(GL_VERTEX_SHADER, std::string(R"glsl(#version 330 core
uniform vec2 uInverseViewport;
uniform float uViewportOriginXScale;
uniform float uViewportOriginYScale;
uniform float homogeneousScale;
out vec2 vBaseUv;
void main() {
    vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    vBaseUv = p;
    gl_Position = vec4((p * 2.0 - 1.0) * homogeneousScale, 0.0, homogeneousScale);
)glsl") + correction + "}\n");
    const GLuint pixel = Compile(GL_FRAGMENT_SHADER, R"glsl(#version 330 core
in vec2 vBaseUv;
out vec4 fragColor;
void main() { fragColor = vec4(vBaseUv, 0.0, 1.0); }
)glsl");
    const GLuint program = glCreateProgram();
    glAttachShader(program, vertex);
    glAttachShader(program, pixel);
    glLinkProgram(program);
    GLint linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (!linked) throw std::runtime_error("VDep target-origin program did not link");
    glUseProgram(program);
    const auto origin = foreverviewer::NativeVDepViewportOriginScale();
    glUniform1f(glGetUniformLocation(program, "uViewportOriginXScale"), origin[0]);
    glUniform1f(glGetUniformLocation(program, "uViewportOriginYScale"), origin[1]);
    GLuint texture = 0u, framebuffer = 0u, vao = 0u;
    glGenTextures(1, &texture);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, texture);
    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    for (auto size : {std::array<int,2>{4,4}, {7,5}, {256,256}}) {
        const int width = size[0], height = size[1];
        glViewport(0, 0, width, height);
        glUniform2f(glGetUniformLocation(program, "uInverseViewport"), 1.0f/width, 1.0f/height);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, width, height, 0, GL_RGBA, GL_FLOAT, nullptr);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
            throw std::runtime_error("VDep target-origin framebuffer incomplete");
        for (float scale : {1.0f, 3.0f, 100.0f}) {
            glUniform1f(glGetUniformLocation(program, "homogeneousScale"), scale);
            glDrawArrays(GL_TRIANGLES, 0, 3);
            float actual[4]{};
            const int x = width/2, y = height/2;
            glReadPixels(x, y, 1, 1, GL_RGBA, GL_FLOAT, actual);
            // Native viewport (0.5, height+0.5, width, -height) with
            // reversed clip Y places the source corner at (+0.5,+0.5).
            if (std::abs(actual[0] - static_cast<float>(x)/width) > 1e-6f ||
                std::abs(actual[1] - static_cast<float>(y)/height) > 1e-6f)
                throw std::runtime_error("VDep source raster has a shifted texel origin");
        }
    }
    if (glGetError() != GL_NO_ERROR) throw std::runtime_error("VDep target-origin GL error");
    glDeleteVertexArrays(1, &vao);
    glDeleteFramebuffers(1, &framebuffer);
    glDeleteTextures(1, &texture);
    glDeleteProgram(program);
    glDeleteShader(vertex);
    glDeleteShader(pixel);
}

void TestVDepGutter(const std::string &source) {
    for (unsigned int count : {0u, 1u, 2u, 3u, 255u}) {
        for (unsigned int flags : {0u, 0x7800u, 0xffffff00u}) {
            if (foreverviewer::NativeVDepGutterPassCount(flags | count) !=
                    std::min(count, 2u))
                throw std::runtime_error("VDep gutter count ignored native low-byte cap");
        }
    }
    for (const auto *binding : {"vdepDiffuse->cameraRenderPostFlags.value_or(0x7800u)",
                                "pass < vdepGutterPassCount_",
                                "std::swap(vdepColorTexture_, vdepGutterTexture_)"}) {
        if (source.find(binding) == std::string::npos)
            throw std::runtime_error("VDep gutter lost decoded count or target swap");
    }
    const auto vertexSource = Between(source, "constexpr const char *PostVertexShader = R\"glsl(", ")glsl\";");
    const auto pixelSource = Between(source, "constexpr const char *VDepGutterFragmentShader = R\"glsl(", ")glsl\";");
    const GLuint vertex = Compile(GL_VERTEX_SHADER, vertexSource.substr(vertexSource.find("#version")));
    const GLuint pixel = Compile(GL_FRAGMENT_SHADER, pixelSource.substr(pixelSource.find("#version")));
    const GLuint program = glCreateProgram();
    glAttachShader(program, vertex);
    glAttachShader(program, pixel);
    glLinkProgram(program);
    GLint linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (!linked) throw std::runtime_error("VDep gutter program did not link");
    glUseProgram(program);
    glUniform1i(glGetUniformLocation(program, "uSource"), 0);
    GLuint textures[2]{}, framebuffer = 0u, vao = 0u;
    glGenTextures(2, textures);
    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    glActiveTexture(GL_TEXTURE0);
    glBindSampler(0u, 0u);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    for (auto size : {std::array<int,2>{1,1}, {7,5}, {8,8}}) {
        const int width = size[0], height = size[1];
        glViewport(0, 0, width, height);
        for (unsigned int seed = 0u; seed < 8u; ++seed) {
            std::vector<float> expected(width * height * 4u);
            constexpr float alpha[]{0.0f, 0.2f, 0.4f, 0.5f, 0.9f, 1.0f, 0.0f, 0.0f};
            for (std::size_t i = 0u; i < expected.size()/4u; ++i) {
                expected[i*4] = static_cast<float>((i*7u + seed) % 17u) / 16.0f;
                expected[i*4+1] = static_cast<float>((i*3u + seed) % 11u) / 10.0f;
                expected[i*4+2] = static_cast<float>((i*5u + seed) % 7u) / 6.0f;
                expected[i*4+3] = alpha[(i + seed) % 8u];
            }
            for (auto texture : textures) {
                glBindTexture(GL_TEXTURE_2D, texture);
                glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, width, height, 0,
                             GL_RGBA, GL_FLOAT, expected.data());
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
            }
            for (unsigned int pass = 0u; pass < 2u; ++pass) {
                const auto previous = expected;
                for (int y = 0; y < height; ++y) {
                    for (int x = 0; x < width; ++x) {
                        const auto index = (y * width + x) * 4u;
                        std::array<float,4> sum{};
                        for (auto offset : {std::array<int,2>{-1,0}, {1,0}, {0,-1}, {0,1}}) {
                            const auto neighbour = (std::clamp(y+offset[1],0,height-1)*width +
                                                    std::clamp(x+offset[0],0,width-1)) * 4u;
                            const float weight = previous[neighbour+3];
                            for (unsigned c = 0u; c < 3u; ++c)
                                sum[c] += previous[neighbour+c] * weight;
                            sum[3] += weight;
                        }
                        if (previous[index+3] < 0.9f && sum[3] > 0.9f) {
                            for (unsigned c = 0u; c < 3u; ++c) expected[index+c] = sum[c]/sum[3];
                            expected[index+3] = 1.0f;
                        }
                    }
                }
                glBindTexture(GL_TEXTURE_2D, textures[pass % 2u]);
                glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                                       GL_TEXTURE_2D, textures[(pass+1u) % 2u], 0);
                if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
                    throw std::runtime_error("VDep gutter framebuffer incomplete");
                glDrawArrays(GL_TRIANGLES, 0, 3);
                std::vector<float> actual(expected.size());
                glReadPixels(0, 0, width, height, GL_RGBA, GL_FLOAT, actual.data());
                for (std::size_t i = 0u; i < actual.size(); ++i) {
                    if (std::abs(actual[i]-expected[i]) > 1e-6f)
                        throw std::runtime_error("VDep gutter changed native coverage/color rule");
                }
            }
        }
    }
    if (glGetError() != GL_NO_ERROR) throw std::runtime_error("VDep gutter GL error");
    glDeleteVertexArrays(1, &vao);
    glDeleteFramebuffers(1, &framebuffer);
    glDeleteTextures(2, textures);
    glDeleteProgram(program);
    glDeleteShader(vertex);
    glDeleteShader(pixel);
}

void TestVDepSamplerDefaults(const std::string &source) {
    const auto binding = Between(source, "        struct FenceSamplerState {",
                                 "        if (worldSamplerAnisotropy) {");
    for (const auto *required : {"if (materialMode == 22)",
                                "bitmap.samplerName == binding.samplerName",
                                "NativeWorldSamplerAddress(",
                                "NativeWorldSamplerLodBias(",
                                "sampler->archivedBitmapMipMapLodBias"}) {
        if (binding.find(required) == std::string::npos)
            throw std::runtime_error("VDep lost its per-bitmap sampler defaults");
    }
    for (const auto *required : {
            "GL_TEXTURE_WRAP_S, saved.wrapS",
            "GL_TEXTURE_WRAP_T, saved.wrapT",
            "GL_TEXTURE_LOD_BIAS, saved.bias",
            "                                saved.anisotropy)"}) {
        if (source.find(required) == std::string::npos)
            throw std::runtime_error("VDep leaked shared texture sampler state");
    }
    const auto shader = Between(source, "        vec2 projected = vVDepDiffuse.xy /",
                                "    if (uMaterialMode == 23) {");
    const GLuint vertex = Compile(GL_VERTEX_SHADER, R"glsl(#version 330 core
void main() {
    vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)glsl");
    const GLuint pixel = Compile(GL_FRAGMENT_SHADER, std::string(R"glsl(#version 330 core
uniform sampler2D uVDepTexture;
uniform sampler2D uTexture;
uniform sampler2D uBlend2Texture;
uniform vec4 vVDepEyeXW;
uniform float verticalOffset;
out vec4 fragColor;
void main() {
    vec4 vVDepDiffuse = vec4(0.0, 0.0, 0.0, 1.0);
    vec2 vUv = gl_FragCoord.xy * 0.25 + vec2(0.0, verticalOffset);
)glsl") + shader);
    const GLuint program = glCreateProgram();
    glAttachShader(program, vertex);
    glAttachShader(program, pixel);
    glLinkProgram(program);
    GLint linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (!linked) throw std::runtime_error("VDep sampling program did not link");
    glUseProgram(program);
    glUniform1i(glGetUniformLocation(program, "uTexture"), 0);
    glUniform1i(glGetUniformLocation(program, "uBlend2Texture"), 9);
    glUniform1i(glGetUniformLocation(program, "uVDepTexture"), 21);
    GLuint textures[4]{}, framebuffer = 0u, vao = 0u;
    glGenTextures(4, textures);
    glActiveTexture(GL_TEXTURE0);
    glBindSampler(0u, 0u);
    glBindTexture(GL_TEXTURE_2D, textures[0]);
    for (int level = 0; level <= 6; ++level) {
        const int size = 64 >> level;
        std::vector<float> pixels(size * size * 4u);
        for (int y = 0; y < size; ++y) {
            for (int x = 0; x < size; ++x) {
                const auto index = (y * size + x) * 4u;
                pixels[index] = level / 16.0f;
                pixels[index + 1] = y == 0 ? 0.125f : 0.625f;
                pixels[index + 2] = 0.125f;
                pixels[index + 3] = 0.75f;
            }
        }
        glTexImage2D(GL_TEXTURE_2D, level, GL_RGBA32F, size, size, 0,
                     GL_RGBA, GL_FLOAT, pixels.data());
    }
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    constexpr std::array<GLint, 4u> addresses{
            GL_REPEAT, GL_MIRRORED_REPEAT, GL_CLAMP_TO_EDGE, GL_CLAMP_TO_BORDER};
    for (const auto &binding : foreverviewer::NativeWorldMaterialSamplerBindings(22)) {
        if (binding.samplerName.empty()) continue;
        const bool fence = binding.samplerName == "FenceA";
        glActiveTexture(GL_TEXTURE0 + binding.textureUnit);
        glBindSampler(binding.textureUnit, 0u);
        glBindTexture(GL_TEXTURE_2D, textures[fence ? 0u : 1u]);
        const auto address = foreverviewer::NativeWorldSamplerAddress(
                fence ? 0x1605u : 0x1755u, fence ? 0x11f40000u : 0x15940001u);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, addresses[address[0]]);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, addresses[address[1]]);
        if (!fence) {
            const float pixels[]{0.25f, 0.0f, 0.0f, 1.0f, 0.5f, 0.0f, 0.0f, 1.0f};
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, 2, 1, 0,
                         GL_RGBA, GL_FLOAT, pixels);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        }
    }
    glActiveTexture(GL_TEXTURE21);
    glBindSampler(21u, 0u);
    glBindTexture(GL_TEXTURE_2D, textures[2]);
    const float diffuse[]{0.5f, 0.5f, 0.5f, 1.0f};
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, 1, 1, 0, GL_RGBA, GL_FLOAT, diffuse);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, textures[3]);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, 8, 8, 0, GL_RGBA, GL_FLOAT, nullptr);
    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                           textures[3], 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        throw std::runtime_error("VDep sampler framebuffer incomplete");
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    glViewport(0, 0, 8, 8);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    for (auto flags : {0x1605u, 0x80001605u, 0x1685u, 0x80001685u, 0x1604u}) {
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, textures[0]);
        glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_LOD_BIAS,
                        foreverviewer::NativeWorldSamplerLodBias(flags, 0.0f, -1.0f));
        for (float fade : {-1.0f, 2.0f}) {
            glUniform4f(glGetUniformLocation(program, "vVDepEyeXW"), fade, 0.0f, 0.0f, 1.0f);
            for (float vertical : {-2.0f, 2.0f}) {
                glUniform1f(glGetUniformLocation(program, "verticalOffset"), vertical);
                glDrawArrays(GL_TRIANGLES, 0, 3);
                float actual[4]{};
                glReadPixels(0, 0, 1, 1, GL_RGBA, GL_FLOAT, actual);
                const float expected[]{
                        (flags == 0x1605u || flags == 0x80001605u ? 3.0f : 4.0f) / 16.0f,
                        vertical < 0.0f ? 0.125f : 0.625f, 0.125f,
                        fade < 0.0f ? 0.5f : 0.25f};
                for (unsigned component = 0; component < 4u; ++component) {
                    if (std::abs(actual[component] - expected[component]) > 1e-6f)
                        throw std::runtime_error("VDep bitmap LOD/address/alpha sampling changed");
                }
            }
        }
    }
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, textures[0]);
    const float neutral[]{0.5f, 0.5f, 0.5f, 1.0f};
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, 1, 1, 0, GL_RGBA, GL_FLOAT, neutral);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glUniform4f(glGetUniformLocation(program, "vVDepEyeXW"), -1.0f, 0.0f, 0.0f, 1.0f);
    glActiveTexture(GL_TEXTURE21);
    glBindTexture(GL_TEXTURE_2D, textures[2]);
    for (int size : {4, 16, 256}) {
        std::vector<float> pixels(size * size * 4u);
        for (int y = 0; y < size; ++y) {
            for (int x = 0; x < size; ++x) {
                const auto index = (y * size + x) * 4u;
                pixels[index] = static_cast<float>(x) / size;
                pixels[index + 1] = static_cast<float>(y) / size;
                pixels[index + 2] = 0.25f;
                pixels[index + 3] = 1.0f;
            }
        }
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, size, size, 0,
                     GL_RGBA, GL_FLOAT, pixels.data());
        glDrawArrays(GL_TRIANGLES, 0, 3);
        float actual[4]{};
        glReadPixels(0, 0, 1, 1, GL_RGBA, GL_FLOAT, actual);
        // Captured projective rows add half a texel on both target axes.
        const float expected[]{0.5f, 0.5f, 0.25f, 0.75f};
        for (unsigned component = 0; component < 4u; ++component) {
            if (std::abs(actual[component] - expected[component]) > 1e-6f)
                throw std::runtime_error("VDep projective texel centers changed");
        }
    }
    if (glGetError() != GL_NO_ERROR) throw std::runtime_error("VDep sampler GL error");
    glDeleteVertexArrays(1, &vao);
    glDeleteFramebuffers(1, &framebuffer);
    glDeleteTextures(4, textures);
    glDeleteProgram(program);
    glDeleteShader(vertex);
    glDeleteShader(pixel);
}

void TestBitmapMipMapping() {
    const GLuint vertex = Compile(GL_VERTEX_SHADER, R"glsl(#version 330 core
void main() {
    vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)glsl");
    const GLuint pixel = Compile(GL_FRAGMENT_SHADER, R"glsl(#version 330 core
uniform sampler2D image;
uniform float level;
out vec4 result;
void main() { result = textureLod(image, vec2(0.5), level); }
)glsl");
    const GLuint program = glCreateProgram();
    glAttachShader(program, vertex);
    glAttachShader(program, pixel);
    glLinkProgram(program);
    GLint linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (!linked) throw std::runtime_error("bitmap mip program did not link");
    glUseProgram(program);
    glUniform1i(glGetUniformLocation(program, "image"), 0);
    GLuint image = 0, output = 0, framebuffer = 0, vao = 0;
    glActiveTexture(GL_TEXTURE0);
    glBindSampler(0, 0);
    glGenTextures(1, &image);
    glBindTexture(GL_TEXTURE_2D, image);
    for (int level = 0; level < 8; ++level) {
        const int size = 128 >> level;
        std::vector<float> pixels(static_cast<std::size_t>(size * size * 4), 1.0f);
        for (std::size_t offset = 0; offset < pixels.size(); offset += 4u)
            pixels[offset] = static_cast<float>(level);
        glTexImage2D(GL_TEXTURE_2D, level, GL_RGBA32F, size, size, 0,
                     GL_RGBA, GL_FLOAT, pixels.data());
    }
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glGenTextures(1, &output);
    glBindTexture(GL_TEXTURE_2D, output);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, 1, 1, 0, GL_RGBA, GL_FLOAT, nullptr);
    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                           output, 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        throw std::runtime_error("bitmap mip framebuffer incomplete");
    glBindTexture(GL_TEXTURE_2D, image);
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    glViewport(0, 0, 1, 1);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    struct Case { std::uint32_t bitmapClass, flags; bool mipmapped; };
    for (const auto &test : {Case{0x09011000u, 0x15c40000u, false},
                            Case{0x09011000u, 0x15d40000u, true},
                            Case{0u, 0u, true}}) {
        const bool mipmapped = foreverviewer::NativeWorldBitmapUsesMipMaps(
                test.bitmapClass, test.flags);
        for (int requestedSkip : {0, 3}) {
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL,
                            mipmapped ? requestedSkip : 0);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, mipmapped ? 7 : 0);
            for (float level : {0.0f, 4.0f}) {
                glUniform1f(glGetUniformLocation(program, "level"), level);
                glDrawArrays(GL_TRIANGLES, 0, 3);
                float actual[4]{};
                glReadPixels(0, 0, 1, 1, GL_RGBA, GL_FLOAT, actual);
                const float expected = test.mipmapped
                        ? std::min(static_cast<float>(requestedSkip) + level, 7.0f)
                        : 0.0f;
                if (actual[0] != expected || actual[3] != 1.0f)
                    throw std::runtime_error("bitmap sampled an unauthorized mip level");
            }
        }
    }
    if (glGetError() != GL_NO_ERROR) throw std::runtime_error("bitmap mip GL error");
    glDeleteVertexArrays(1, &vao);
    glDeleteFramebuffers(1, &framebuffer);
    glDeleteTextures(1, &output);
    glDeleteTextures(1, &image);
    glDeleteProgram(program);
    glDeleteShader(vertex);
    glDeleteShader(pixel);
}

void TestCoplanarFaceLighting() {
    // The native roof authors opposite windings at identical positions, with
    // different lighting charts. Drawing both lets the back chart overwrite
    // the visible face even though its diffuse sample is unchanged.
    const GLuint vertex = Compile(GL_VERTEX_SHADER, R"glsl(#version 330 core
flat out vec2 lightingUv;
void main() {
    vec2 positions[6] = vec2[6](vec2(-1,-1), vec2(3,-1), vec2(-1,3),
                               vec2(-1,-1), vec2(-1,3), vec2(3,-1));
    gl_Position = vec4(positions[gl_VertexID], 0.0, 1.0);
    lightingUv = vec2(gl_VertexID < 3 ? 0.25 : 0.75, 0.5);
}
)glsl");
    const GLuint pixel = Compile(GL_FRAGMENT_SHADER, R"glsl(#version 330 core
uniform sampler2D lighting;
flat in vec2 lightingUv;
out vec4 result;
void main() { result = texture(lighting, lightingUv); }
)glsl");
    const GLuint program = glCreateProgram();
    glAttachShader(program, vertex);
    glAttachShader(program, pixel);
    glLinkProgram(program);
    GLint linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (!linked) throw std::runtime_error("face lighting program did not link");
    glUseProgram(program);
    GLuint texture = 0, output = 0, depth = 0, framebuffer = 0, vao = 0;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    const float charts[] = {1,0,0,1, 0,1,0,1};
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, 2, 1, 0,
                 GL_RGBA, GL_FLOAT, charts);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glGenTextures(1, &output);
    glBindTexture(GL_TEXTURE_2D, output);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, 1, 1, 0,
                 GL_RGBA, GL_FLOAT, nullptr);
    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                           GL_TEXTURE_2D, output, 0);
    glGenRenderbuffers(1, &depth);
    glBindRenderbuffer(GL_RENDERBUFFER, depth);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, 1, 1);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT,
                              GL_RENDERBUFFER, depth);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        throw std::runtime_error("face lighting framebuffer incomplete");
    glBindTexture(GL_TEXTURE_2D, texture);
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    glViewport(0, 0, 1, 1);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glCullFace(GL_BACK);
    glFrontFace(GL_CCW);
    struct Case { std::uint32_t requirement, pass; bool backChart; };
    for (const auto &test : {Case{0xb003f800u, 1u, false},
                            Case{0xb0038480u, 1u, true},
                            Case{0xb0038480u, 0x201u, false}}) {
        if (foreverviewer::NativeWorldDisablesFaceCulling(test.requirement, test.pass))
            glDisable(GL_CULL_FACE);
        else
            glEnable(GL_CULL_FACE);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        glDrawArrays(GL_TRIANGLES, 0, 6);
        float actual[4]{};
        glReadPixels(0, 0, 1, 1, GL_RGBA, GL_FLOAT, actual);
        const float *expected = charts + (test.backChart ? 4 : 0);
        for (int channel = 0; channel < 4; ++channel) {
            if (actual[channel] != expected[channel])
                throw std::runtime_error("coplanar face used the wrong lighting chart");
        }
    }
    if (glGetError() != GL_NO_ERROR) throw std::runtime_error("face lighting GL error");
    glDisable(GL_CULL_FACE);
    glDisable(GL_DEPTH_TEST);
    glDeleteVertexArrays(1, &vao);
    glDeleteRenderbuffers(1, &depth);
    glDeleteFramebuffers(1, &framebuffer);
    glDeleteTextures(1, &output);
    glDeleteTextures(1, &texture);
    glDeleteProgram(program);
    glDeleteShader(vertex);
    glDeleteShader(pixel);
}

void TestShadowAlphaPrecision(const std::string &source) {
    // Native TMUF RACE fixed-function depth draw 2458: reference 51,
    // six comparisons at zero, one, and +/-1 ULP around five thresholds.
    // Each mask records passing comparisons, not a recomputed float oracle.
    constexpr std::array<std::array<std::uint32_t, 2>, 17> cases{{
            {0u, 21u}, {1044957384u, 21u}, {1044957385u, 21u},
            {1044957386u, 21u}, {1045088970u, 21u}, {1045088971u, 21u},
            {1045088972u, 38u}, {1045220556u, 38u}, {1045220557u, 38u},
            {1045220558u, 38u}, {1045352142u, 38u}, {1045352143u, 56u},
            {1045352144u, 56u}, {1045483728u, 56u}, {1045483729u, 56u},
            {1045483730u, 56u}, {1065353216u, 56u}}};
    const auto fragment = Between(source,
            "constexpr const char *ShadowFragmentShader = R\"glsl(", ")glsl\";");
    const GLuint pixel = Compile(GL_FRAGMENT_SHADER,
            fragment.substr(fragment.find("#version")));
    const GLuint vertex = Compile(GL_VERTEX_SHADER, R"glsl(#version 330 core
out vec2 vUv;
void main() {
    vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
    vUv = vec2(0.5);
}
)glsl");
    const GLuint program = glCreateProgram();
    glAttachShader(program, vertex);
    glAttachShader(program, pixel);
    glLinkProgram(program);
    GLint linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (!linked) throw std::runtime_error("shadow alpha shader did not link");
    glUseProgram(program);
    glUniform1i(glGetUniformLocation(program, "uTexture"), 0);
    glUniform1f(glGetUniformLocation(program, "uAlphaReference"), 51.0f / 255.0f);
    const GLint compare = glGetUniformLocation(program, "uAlphaCompare");
    GLuint textures[2]{}, framebuffer = 0, vao = 0;
    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glGenTextures(2, textures);
    glActiveTexture(GL_TEXTURE0);
    glBindSampler(0, 0);
    glBindTexture(GL_TEXTURE_2D, textures[0]);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT16, 4, 4, 0,
                GL_DEPTH_COMPONENT, GL_UNSIGNED_SHORT, nullptr);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT,
                           GL_TEXTURE_2D, textures[0], 0);
    glDrawBuffer(GL_NONE);
    glReadBuffer(GL_NONE);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        throw std::runtime_error("shadow alpha framebuffer incomplete");
    glBindTexture(GL_TEXTURE_2D, textures[1]);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    glViewport(0, 0, 4, 4);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    glDisable(GL_SCISSOR_TEST);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_ALWAYS);
    glDepthMask(GL_TRUE);
    glClearDepth(1.0);
    for (const auto &test : cases) {
        float texel[4]{};
        std::memcpy(texel + 3, &test[0], sizeof(float));
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, 1, 1, 0,
                    GL_RGBA, GL_FLOAT, texel);
        for (unsigned mode = 0; mode < 7; ++mode) {
            glClear(GL_DEPTH_BUFFER_BIT);
            glUniform1i(compare, mode);
            glDrawArrays(GL_TRIANGLES, 0, 3);
            std::uint16_t depth[16]{};
            glReadPixels(0, 0, 4, 4, GL_DEPTH_COMPONENT, GL_UNSIGNED_SHORT, depth);
            const bool passes = mode == 6 || (test[1] & (1u << mode)) != 0;
            for (const auto value : depth) {
                if ((value != 65535u) != passes)
                    throw std::runtime_error("shadow alpha differs from native GPU decision");
            }
        }
    }
    if (glGetError() != GL_NO_ERROR) throw std::runtime_error("shadow alpha GL error");
    glDisable(GL_DEPTH_TEST);
    glDeleteVertexArrays(1, &vao);
    glDeleteFramebuffers(1, &framebuffer);
    glDeleteTextures(2, textures);
    glDeleteProgram(program);
    glDeleteShader(vertex);
    glDeleteShader(pixel);
}

void TestShadowSpriteTransport(const std::string &source) {
    const auto vertexSource = Between(source,
            "constexpr const char *ShadowVertexShader = R\"glsl(", ")glsl\";");
    const GLuint vertex = Compile(GL_VERTEX_SHADER, vertexSource.substr(vertexSource.find("#version")));
    const GLuint program = glCreateProgram();
    glAttachShader(program, vertex);
    const char *outputs[]{"gl_Position", "vUv"};
    glTransformFeedbackVaryings(program, 2, outputs, GL_INTERLEAVED_ATTRIBS);
    glLinkProgram(program);
    GLint linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (!linked) throw std::runtime_error("shadow sprite transport did not link");
    glUseProgram(program);
    GLuint vao = 0, buffer = 0, framebuffer = 0, color = 0;
    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glGenRenderbuffers(1, &color);
    glBindRenderbuffer(GL_RENDERBUFFER, color);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, 1, 1);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, color);
    glDrawBuffer(GL_COLOR_ATTACHMENT0);
    glReadBuffer(GL_COLOR_ATTACHMENT0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        throw std::runtime_error("shadow sprite transport framebuffer incomplete");
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    glGenBuffers(1, &buffer);
    glBindBuffer(GL_TRANSFORM_FEEDBACK_BUFFER, buffer);
    glBufferData(GL_TRANSFORM_FEEDBACK_BUFFER, 6 * sizeof(float), nullptr, GL_STREAM_READ);
    glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, buffer);
    glVertexAttrib3f(0, 1.0f, 2.0f, 3.0f);
    glVertexAttrib3f(8, 5.0f, 6.0f, 7.0f);
    glVertexAttrib3f(12, 3.0f, 5.0f, 7.0f);
    const glm::mat4 model = glm::translate(glm::mat4(1.0f), glm::vec3(2, 3, 4));
    const glm::mat4 identity(1.0f);
    const glm::mat4 sprite = glm::scale(glm::mat4(1.0f), glm::vec3(0.5f, 0.25f, 0.125f));
    glUniformMatrix4fv(glGetUniformLocation(program, "uModel"), 1, GL_FALSE, glm::value_ptr(model));
    glUniformMatrix4fv(glGetUniformLocation(program, "uLightViewProjection"), 1, GL_FALSE, glm::value_ptr(identity));
    glUniformMatrix4fv(glGetUniformLocation(program, "uSpriteProjection"), 1, GL_FALSE, glm::value_ptr(sprite));
    glUniform1f(glGetUniformLocation(program, "uSubVisualWeight"), 0.25f);
    glEnable(GL_RASTERIZER_DISCARD);
    for (bool prepared : {false, true}) {
        for (bool atlas : {false, true}) {
            for (std::uint32_t tile : {0u, 5u, 15u, 16u, 0xffffffffu}) {
                float payload;
                std::memcpy(&payload, &tile, sizeof(payload));
                glVertexAttrib3f(1, 8.0f, payload, 1.0f);
                glUniform1i(glGetUniformLocation(program, "uSpritePrepared"), prepared);
                glUniform1i(glGetUniformLocation(program, "uSpriteUseAtlas"), atlas);
                glUniform2ui(glGetUniformLocation(program, "uSpriteAtlasGrid"), 4u, 4u);
                for (unsigned corner = 0; corner < 4; ++corner) {
                    const float u = static_cast<float>(corner & 1u), v = static_cast<float>(corner >> 1u);
                    glVertexAttrib2f(3, u, v);
                    glBeginTransformFeedback(GL_POINTS);
                    glDrawArrays(GL_POINTS, 0, 1);
                    glEndTransformFeedback();
                    std::array<float, 6> actual{};
                    glGetBufferSubData(GL_TRANSFORM_FEEDBACK_BUFFER, 0, sizeof(actual), actual.data());
                    const auto index = atlas && tile < 16u ? tile : 0u;
                    const std::array<float, 6> expected = prepared
                            ? std::array<float, 6>{{1.5f, 1.25f, 0.875f, 1.0f,
                                    (static_cast<float>(index % 4u) + u) * 0.25f,
                                    1.0f - (static_cast<float>(index / 4u) + v) * 0.25f}}
                            : std::array<float, 6>{{4.0f, 6.0f, 8.0f, 1.0f, u, 1.0f - v}};
                    if (actual != expected) {
                        std::cerr << "shadow sprite prepared=" << prepared << " atlas=" << atlas
                                  << " tile=" << tile << " corner=" << corner << " actual=";
                        for (float value : actual) std::cerr << value << ',';
                        std::cerr << '\n';
                        throw std::runtime_error("shadow sprite position, projection, atlas or ordinary route changed");
                    }
                }
            }
        }
    }
    glDisable(GL_RASTERIZER_DISCARD);
    glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, 0);
    glDeleteBuffers(1, &buffer);
    glDeleteRenderbuffers(1, &color);
    glDeleteFramebuffers(1, &framebuffer);
    glDeleteVertexArrays(1, &vao);
    glDeleteProgram(program);
    glDeleteShader(vertex);
    if (glGetError() != GL_NO_ERROR) throw std::runtime_error("shadow sprite transport GL error");
}

void TestNativeWaterSamplers(const std::string &source) {
    for (const auto *required : {
            "NativeWorldWaterSamplerBindings(materialModes_[materialIndex])",
            "auto &sampler = materialWaterSamplers_[materialIndex][slot]",
            "NativeWorldWaterSamplerBindings(materialMode)",
            "glBindSampler(waterSamplerBindings[slot].textureUnit,",
            "for (const auto &binding : waterSamplerBindings)",
            "materialWaterSamplers_.assign(scene_->materials.size(), {})",
            "materialWaterSamplers_.clear()"}) {
        if (source.find(required) == std::string::npos)
            throw std::runtime_error("water keeper creation, binding or cleanup missing");
    }
    // Coast RACE event 1802, joined through the shader's bindless index table.
    // Original 0085ce30/0096b820 yield Wrap, Mirror, Clamp, Mirror respectively.
    constexpr std::array<std::array<unsigned, 3>, 4> archive{{
            {{0x1607u, 0x01d40005u, 0x5e640001u}},
            {{0x162du, 0x0bd60403u, 0x04440002u}},
            {{0x1755u, 0x15d40001u, 0x1e440001u}},
            {{0x162du, 0x0bd60403u, 0x04440002u}}}};
    constexpr GLenum addresses[]{GL_REPEAT, GL_MIRRORED_REPEAT, GL_CLAMP_TO_EDGE, GL_MIRRORED_REPEAT};
    GLuint samplers[4]{};
    glGenSamplers(4, samplers);
    const bool anisotropy = epoxy_has_gl_extension("GL_EXT_texture_filter_anisotropic");
    GLfloat maximum = 1.0f;
    if (anisotropy) glGetFloatv(GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT, &maximum);
    for (unsigned quality = 0; quality <= 6; ++quality) {
        for (unsigned slot = 0; slot < 4; ++slot) {
            const auto &a = archive[slot];
            const auto state = foreverviewer::NativeWorldSampler(a[0], a[1], a[2], 0u,
                    0.0f, 0.0f, 0u, foreverviewer::NativeWorldMaximumFiltering(quality));
            foreverviewer::ConfigureNativeWorldSampler(samplers[slot], state, anisotropy, 16.0f, maximum);
            for (GLenum parameter : {GL_TEXTURE_WRAP_S, GL_TEXTURE_WRAP_T}) {
                GLint actual = 0; glGetSamplerParameteriv(samplers[slot], parameter, &actual);
                if (static_cast<GLenum>(actual) != addresses[slot])
                    throw std::runtime_error("water keeper address differs from original instructions");
            }
            GLint minification = 0, magnification = 0;
            glGetSamplerParameteriv(samplers[slot], GL_TEXTURE_MIN_FILTER, &minification);
            glGetSamplerParameteriv(samplers[slot], GL_TEXTURE_MAG_FILTER, &magnification);
            GLfloat samples = 1, bias = 1, minimumLod = 1;
            if (anisotropy) glGetSamplerParameterfv(samplers[slot], GL_TEXTURE_MAX_ANISOTROPY_EXT, &samples);
            glGetSamplerParameterfv(samplers[slot], GL_TEXTURE_LOD_BIAS, &bias);
            glGetSamplerParameterfv(samplers[slot], GL_TEXTURE_MIN_LOD, &minimumLod);
            if (minification != (quality == 0 ? GL_LINEAR_MIPMAP_NEAREST : GL_LINEAR_MIPMAP_LINEAR) ||
                magnification != GL_LINEAR || bias != 0.0f || minimumLod != 0.0f ||
                samples != (anisotropy && slot == 0u && quality >= 2u ? std::min(16.0f, maximum) : 1.0f))
                throw std::runtime_error("water keeper filtering differs from original instructions");
        }
    }
    const GLuint vertex = Compile(GL_VERTEX_SHADER, R"glsl(#version 330 core
void main() { vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2); gl_Position=vec4(p*2.-1.,0.,1.); }
)glsl");
    const GLuint fragment = Compile(GL_FRAGMENT_SHADER, R"glsl(#version 330 core
uniform sampler2D image;
uniform float coordinate;
out vec4 color;
void main() { color=textureLod(image,vec2(coordinate,0.5),0.0); }
)glsl");
    const GLuint program = glCreateProgram();
    glAttachShader(program, vertex); glAttachShader(program, fragment); glLinkProgram(program);
    GLint linked = 0; glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (!linked) throw std::runtime_error("water keeper witness link failed");
    GLuint textures[2]{}, framebuffer = 0, vao = 0;
    glGenTextures(2, textures); glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, textures[0]);
    constexpr float pixels[]{0, 1, 2, 3};
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R32F, 4, 1, 0, GL_RED, GL_FLOAT, pixels);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_BORDER);
    glBindTexture(GL_TEXTURE_2D, textures[1]);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, 1, 1, 0, GL_RGBA, GL_FLOAT, nullptr);
    glGenFramebuffers(1, &framebuffer); glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, textures[1], 0);
    glGenVertexArrays(1, &vao); glBindVertexArray(vao); glUseProgram(program); glViewport(0, 0, 1, 1);
    glDisable(GL_BLEND); glDisable(GL_DEPTH_TEST);
    constexpr float expected[2][4]{{2.5f, 0.5f, 0.0f, 0.5f}, {0.5f, 2.5f, 3.0f, 2.5f}};
    for (int mode : {20, 30}) {
        const auto bindings = foreverviewer::NativeWorldWaterSamplerBindings(mode);
        for (unsigned slot = 0; slot < 4; ++slot) {
            const auto unit = bindings[slot].textureUnit;
            glActiveTexture(GL_TEXTURE0 + unit); glBindTexture(GL_TEXTURE_2D, textures[0]);
            glBindSampler(unit, samplers[slot]); glUniform1i(glGetUniformLocation(program, "image"), unit);
            for (unsigned side = 0; side < 2; ++side) {
                glUniform1f(glGetUniformLocation(program, "coordinate"), side ? 1.25f : -0.25f);
                glDrawArrays(GL_TRIANGLES, 0, 3);
                std::array<float, 4> actual{}; glReadPixels(0, 0, 1, 1, GL_RGBA, GL_FLOAT, actual.data());
                if (actual[0] != expected[side][slot])
                    throw std::runtime_error("water sample inherited shared texture addressing");
            }
            glBindSampler(unit, 0u);
            GLint bound = -1; glGetIntegeri_v(GL_SAMPLER_BINDING, unit, &bound);
            if (bound != 0) throw std::runtime_error("water keeper binding leaked");
        }
    }
    glDeleteSamplers(4, samplers); glDeleteTextures(2, textures); glDeleteFramebuffers(1, &framebuffer);
    glDeleteVertexArrays(1, &vao); glDeleteProgram(program); glDeleteShader(vertex); glDeleteShader(fragment);
    glActiveTexture(GL_TEXTURE0);
    if (glGetError() != GL_NO_ERROR) throw std::runtime_error("water keeper GL error");
}

void TestNativeShadowSampler() {
    GLuint samplers[2]{};
    glGenSamplers(2, samplers);
    const bool anisotropy = epoxy_has_gl_extension("GL_EXT_texture_filter_anisotropic");
    GLfloat maximumAnisotropy = 1.0f;
    if (anisotropy) glGetFloatv(GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT, &maximumAnisotropy);
    for (const auto &fixture : NativeWorldSamplerFixtures) {
        const auto &h = fixture.input;
        const auto &native = fixture.output;
        float bias, bitmapBias, minimumBias;
        std::memcpy(&bias, &h[2], sizeof(float));
        std::memcpy(&bitmapBias, &h[7], sizeof(float));
        std::memcpy(&minimumBias, &h[13], sizeof(float));
        const auto state = foreverviewer::NativeWorldSampler(
                h[1], h[4], h[5], h[6], bias, bitmapBias, h[3], h[12], minimumBias);
        foreverviewer::ConfigureNativeWorldSampler(samplers[0], state, anisotropy, 16.0f, maximumAnisotropy);
        constexpr GLenum addresses[]{GL_REPEAT, GL_MIRRORED_REPEAT, GL_CLAMP_TO_EDGE, GL_CLAMP_TO_BORDER};
        const bool point = native[5] == 1u;
        const GLenum minFilter = native[6] == 0u ? (point ? GL_NEAREST : GL_LINEAR)
                : native[6] == 1u ? (point ? GL_NEAREST_MIPMAP_NEAREST : GL_LINEAR_MIPMAP_NEAREST)
                : (point ? GL_NEAREST_MIPMAP_LINEAR : GL_LINEAR_MIPMAP_LINEAR);
        for (const auto &parameter : std::array<std::array<GLenum, 2>, 5>{{
                {{GL_TEXTURE_WRAP_S, addresses[native[1] - 1u]}},
                {{GL_TEXTURE_WRAP_T, addresses[native[2] - 1u]}},
                {{GL_TEXTURE_WRAP_R, GL_REPEAT}},
                {{GL_TEXTURE_MIN_FILTER, minFilter}},
                {{GL_TEXTURE_MAG_FILTER, point ? GL_NEAREST : GL_LINEAR}}}}) {
            GLint actual = 0;
            glGetSamplerParameteriv(samplers[0], parameter[0], &actual);
            if (static_cast<GLenum>(actual) != parameter[1])
                throw std::runtime_error("forced shadow sampler differs from native state");
        }
        GLfloat actualBias = 0, actualMinLod = 0, actualAnisotropy = 1;
        glGetSamplerParameterfv(samplers[0], GL_TEXTURE_LOD_BIAS, &actualBias);
        glGetSamplerParameterfv(samplers[0], GL_TEXTURE_MIN_LOD, &actualMinLod);
        if (anisotropy) glGetSamplerParameterfv(samplers[0], GL_TEXTURE_MAX_ANISOTROPY_EXT, &actualAnisotropy);
        float expectedBias;
        std::memcpy(&expectedBias, &native[7], sizeof(float));
        if (actualBias != expectedBias || actualMinLod != static_cast<float>(native[8]) ||
            actualAnisotropy != (anisotropy && native[5] == 3u ? std::min(16.0f, maximumAnisotropy) : 1.0f))
            throw std::runtime_error("forced shadow sampler lost native LOD or anisotropy");
        GLfloat actualBorder[4]{};
        glGetSamplerParameterfv(samplers[0], GL_TEXTURE_BORDER_COLOR, actualBorder);
        for (unsigned channel = 0; channel < 4u; ++channel) {
            constexpr unsigned shifts[]{16u, 8u, 0u, 24u};
            if (actualBorder[channel] != static_cast<float>((h[3] >> shifts[channel]) & 255u) / 255.0f)
                throw std::runtime_error("forced shadow sampler lost native BGRA border");
        }
    }

    // Two keepers may sample the same bitmap with different address and mip state.
    const GLuint vertex = Compile(GL_VERTEX_SHADER, R"glsl(#version 330 core
void main() {
    vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)glsl");
    const GLuint fragment = Compile(GL_FRAGMENT_SHADER, R"glsl(#version 330 core
uniform sampler2D image;
uniform vec2 uv;
out vec4 color;
void main() { color = texture(image, uv); }
)glsl");
    const GLuint program = glCreateProgram();
    glAttachShader(program, vertex);
    glAttachShader(program, fragment);
    glLinkProgram(program);
    GLint linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (!linked) throw std::runtime_error("native sampler shader did not link");
    glUseProgram(program);
    glUniform1i(glGetUniformLocation(program, "image"), 0);
    glUniform2f(glGetUniformLocation(program, "uv"), -0.25f, 0.25f);
    GLuint textures[2]{}, framebuffer = 0, vao = 0;
    glGenTextures(2, textures);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, textures[0]);
    constexpr GLfloat pixels[]{1, 0, 0, 1, 0, 1, 0, 1, 0, 0, 1, 1, 1, 1, 1, 1};
    constexpr GLfloat mip[]{0.25f, 0.5f, 0.75f, 1.0f};
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, 2, 2, 0, GL_RGBA, GL_FLOAT, pixels);
    glTexImage2D(GL_TEXTURE_2D, 1, GL_RGBA32F, 1, 1, 0, GL_RGBA, GL_FLOAT, mip);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 1);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_MIRRORED_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glBindTexture(GL_TEXTURE_2D, textures[1]);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, 1, 1, 0, GL_RGBA, GL_FLOAT, nullptr);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, textures[1], 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        throw std::runtime_error("native sampler framebuffer incomplete");
    glBindTexture(GL_TEXTURE_2D, textures[0]);
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    glViewport(0, 0, 1, 1);
    glDisable(GL_BLEND);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    const auto repeat = foreverviewer::NativeWorldSampler(0u, 0x100000u, 0u, 0u, 0, 0, 0, 3u);
    foreverviewer::ConfigureNativeWorldSampler(samplers[0], repeat, anisotropy, 16, maximumAnisotropy);
    for (unsigned mode = 0; mode < 5u; ++mode) {
        const auto flags = mode < 4u ? mode << 3u : 1u << 13u;
        const auto state = foreverviewer::NativeWorldSampler(flags, 0x100000u, 0u, 0u, 0, 0, 0x80402010u, 3u);
        foreverviewer::ConfigureNativeWorldSampler(samplers[1], state, anisotropy, 16, maximumAnisotropy);
        for (unsigned binding : {0u, 1u, 0u, 2u}) {
            glBindSampler(0, binding < 2u ? samplers[binding] : 0u);
            glDrawArrays(GL_TRIANGLES, 0, 3);
            GLfloat actual[4]{};
            glReadPixels(0, 0, 1, 1, GL_RGBA, GL_FLOAT, actual);
            const bool green = binding == 0u || (binding == 1u && mode == 0u);
            const GLfloat border[]{64.0f / 255.0f, 32.0f / 255.0f, 16.0f / 255.0f, 128.0f / 255.0f};
            const auto *expected = binding == 1u && mode == 4u ? mip
                    : binding == 1u && mode == 3u ? border : pixels + (green ? 4 : 0);
            for (unsigned channel = 0; channel < 4u; ++channel) {
                if (actual[channel] != expected[channel])
                    throw std::runtime_error("forced shadow sampler leaked across shared texture bindings");
            }
        }
    }
    if (glGetError() != GL_NO_ERROR) throw std::runtime_error("native sampler GL error");
    glBindSampler(0, 0);
    glDeleteSamplers(2, samplers);
    glDeleteVertexArrays(1, &vao);
    glDeleteFramebuffers(1, &framebuffer);
    glDeleteTextures(2, textures);
    glDeleteProgram(program);
    glDeleteShader(vertex);
    glDeleteShader(fragment);
}

void TestDefaultCloudAddress(const std::string &source) {
    const auto binding = Between(
            source,
            "    // The installed DefaultClouds sampler is repeat-addressed.",
            "    // The live GradientV replacement");
    if (std::count(binding.begin(), binding.end(), '\n') < 4 ||
        binding.find("GL_TEXTURE_WRAP_S, GL_REPEAT") == std::string::npos ||
        binding.find("GL_TEXTURE_WRAP_T, GL_REPEAT") == std::string::npos ||
        binding.find("GL_CLAMP_TO_EDGE") != std::string::npos) {
        throw std::runtime_error(
                "DefaultClouds lost its native repeat address state");
    }
}

void TestOriginalTunnelReflection(const std::string &source) {
    const NativeVisualTransform::Pose identity{1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0};
    for (float unsupported : {std::numeric_limits<float>::infinity(),
                              std::numeric_limits<float>::quiet_NaN(),
                              std::numeric_limits<float>::max()}) {
        if (foreverviewer::NativeTunnelPackedNormal({unsupported, 0, 0}, identity))
            throw std::runtime_error("unsupported tunnel normal escaped the packing guard");
    }
    for (const auto &fixture : NativeTunnelReflectionContexts) {
        std::array<float, 32> values{};
        std::memcpy(values.data(), fixture.data() + 1, sizeof(values));
        NativeVisualTransform::Pose world;
        std::copy_n(values.begin(), 12, world.begin());
        std::optional<std::array<float, 6>> xy;
        if (fixture[0]) {
            xy.emplace();
            std::copy_n(values.begin() + 15, 6, xy->begin());
        }
        const auto eye = foreverviewer::MakeNativeWaterEyeContext(world, glm::make_vec3(values.data() + 12));
        const auto rows = foreverviewer::NativeReflectionUvRows(world, xy);
        if (std::memcmp(glm::value_ptr(eye.eyeInVisual), fixture.data() + 22, 12) != 0 ||
            std::memcmp(rows.data(), fixture.data() + 25, 32) != 0)
            throw std::runtime_error("tunnel constants differ from original x86 output");
    }
    for (const auto &fixture : NativeTunnelReflectionNormals) {
        std::array<float, 15> values{};
        std::memcpy(values.data(), fixture.data(), sizeof(values));
        NativeVisualTransform::Pose world;
        std::copy_n(values.begin(), 12, world.begin());
        const auto packed = foreverviewer::NativeTunnelPackedNormal(
                {values[12], values[13], values[14]}, world);
        if (!packed || *packed != fixture[15])
            throw std::runtime_error("tunnel normal transform/packing differs from original x86 output");
    }
    const auto vertexSource = Between(source, "constexpr const char *VertexShader = R\"glsl(", ")glsl\";");
    const GLuint shader = Compile(GL_VERTEX_SHADER, vertexSource.substr(vertexSource.find("#version")));
    const GLuint program = glCreateProgram();
    glAttachShader(program, shader);
    const char *varying = "vSpecularCoordinate";
    glTransformFeedbackVaryings(program, 1, &varying, GL_INTERLEAVED_ATTRIBS);
    glLinkProgram(program);
    GLint linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (!linked) throw std::runtime_error("tunnel transform-feedback link failed");
    glUseProgram(program);
    GLuint vao = 0, buffers[2]{}, framebuffer = 0, color = 0;
    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glGenRenderbuffers(1, &color);
    glBindRenderbuffer(GL_RENDERBUFFER, color);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, 1, 1);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, color);
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    glGenBuffers(2, buffers);
    glBindBuffer(GL_ARRAY_BUFFER, buffers[0]);
    glBufferData(GL_ARRAY_BUFFER, 4, nullptr, GL_STREAM_DRAW);
    glEnableVertexAttribArray(13);
    glVertexAttribPointer(13, 4, GL_INT_2_10_10_10_REV, GL_TRUE, 4, nullptr);
    glBindBuffer(GL_TRANSFORM_FEEDBACK_BUFFER, buffers[1]);
    glBufferData(GL_TRANSFORM_FEEDBACK_BUFFER, 12, nullptr, GL_STREAM_READ);
    glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, buffers[1]);
    glEnable(GL_RASTERIZER_DISCARD);
    glUniform1i(glGetUniformLocation(program, "uMaterialMode"), 27);
    glUniform1i(glGetUniformLocation(program, "uVisualProjectionCoordinates"), 2);
    glUniform1i(glGetUniformLocation(program, "uNativeTunnelReflection"), 1);
    for (const auto &fixture : NativeTunnelReflectionVertices) {
        std::array<float, 17> values{};
        std::memcpy(values.data(), fixture.data(), sizeof(values));
        glVertexAttrib3fv(11, values.data());
        glBufferSubData(GL_ARRAY_BUFFER, 0, 4, fixture.data() + 3);
        glUniform3fv(glGetUniformLocation(program, "uTunnelEyeVisual"), 1, values.data() + 4);
        glUniform4fv(glGetUniformLocation(program, "uTunnelReflectionRows"), 2, values.data() + 7);
        glBeginTransformFeedback(GL_POINTS);
        glDrawArrays(GL_POINTS, 0, 1);
        glEndTransformFeedback();
        std::array<float, 3> actual{};
        glGetBufferSubData(GL_TRANSFORM_FEEDBACK_BUFFER, 0, sizeof(actual), actual.data());
        for (unsigned channel = 0; channel < 2; ++channel) {
            // Other GPUs use a different reciprocal-square-root approximation.
            // This portable absolute bound is not a per-UV ULP parity claim.
            if (!std::isfinite(actual[channel]) ||
                std::abs(actual[channel] - values[15 + channel]) > 4.0f * std::numeric_limits<float>::epsilon())
                throw std::runtime_error("tunnel vertex reflection differs from native graphics output");
        }
    }
    glDisable(GL_RASTERIZER_DISCARD);
    glDeleteBuffers(2, buffers);
    glDeleteVertexArrays(1, &vao);
    glDeleteRenderbuffers(1, &color);
    glDeleteFramebuffers(1, &framebuffer);
    glDeleteProgram(program);
    glDeleteShader(shader);
    std::cout << "OriginalTunnel reflection: " << NativeTunnelReflectionVertices.size()
              << " graphics fixtures; 32 native contexts; 64 packed normals\n";
}

void TestOriginalTunnelPrelight(const std::string &source) {
    const auto branch = Between(source,
            "    if (uMaterialMode == 27 || uMaterialMode == 28) {",
            "    if (uMaterialMode == 29) {");
    const auto attenuation = Between(source,
            "float localLightAttenuation(", "vec3 vehicleDiffuseLighting(");
    const auto fragment = std::string(R"glsl(#version 330 core
uniform int uMaterialMode, uLocalLightCount;
uniform bool uNativeTunnelReflection, uSkipFakeSpecTexture;
uniform vec3 vSpecularCoordinate;
uniform sampler2D uTexture, uLightingTexture, uBlend2Texture;
uniform vec4 uLocalLightPositionInvCosRange[32];
uniform vec4 uLocalLightColorInvRadius2[32];
uniform vec4 uLocalLightDirectionCosOuter[32];
uniform int uLocalLightIsSpot[32];
const vec2 vUv = vec2(0.5), vUv1 = vec2(0.5);
const vec3 vWorldNormal = vec3(0.0, 1.0, 0.0);
const vec3 vWorldPosition = vec3(0.0);
const vec3 uCameraPosition = vec3(0.0, 2.0, 3.0);
const vec3 uCameraRight = vec3(1.0, 0.0, 0.0);
const vec3 uCameraUp = vec3(0.0, 1.0, 0.0);
out vec4 fragColor;
)glsl") + attenuation + "void main() {\n" + branch + "}\n";
    const GLuint vertex = Compile(GL_VERTEX_SHADER, R"glsl(#version 330 core
void main() {
    vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)glsl");
    const GLuint pixel = Compile(GL_FRAGMENT_SHADER, fragment);
    const GLuint program = glCreateProgram();
    glAttachShader(program, vertex);
    glAttachShader(program, pixel);
    glLinkProgram(program);
    GLint linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (!linked) throw std::runtime_error("tunnel shader did not link");
    glUseProgram(program);
    glUniform1i(glGetUniformLocation(program, "uTexture"), 0);
    glUniform1i(glGetUniformLocation(program, "uLightingTexture"), 1);
    glUniform1i(glGetUniformLocation(program, "uBlend2Texture"), 2);
    for (int i = 0; i < 32; ++i) {
        const auto index = "[" + std::to_string(i) + "]";
        glUniform4f(glGetUniformLocation(program,
                ("uLocalLightPositionInvCosRange" + index).c_str()), 0, 2, 0, 1);
        glUniform4f(glGetUniformLocation(program,
                ("uLocalLightColorInvRadius2" + index).c_str()), .5f, .25f, .125f, .0625f);
    }
    GLuint textures[4]{}, framebuffer = 0, vao = 0;
    glGenTextures(4, textures);
    for (unsigned unit = 0; unit < 4; ++unit) {
        glActiveTexture(GL_TEXTURE0 + unit);
        glBindTexture(GL_TEXTURE_2D, textures[unit]);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, 1, 1, 0, GL_RGBA, GL_FLOAT, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    }
    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, textures[3], 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        throw std::runtime_error("tunnel framebuffer incomplete");
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    glViewport(0, 0, 1, 1);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_BLEND);
    glDisable(GL_DITHER);
    const std::array<std::array<float, 4>, 4> colors{{
            {{.125f, .25f, .5f, .75f}}, {{1, 0, .75f, 1}},
            {{0, 0, 0, 0}}, {{.5f, .25f, .75f, .875f}}}};
    const std::array<std::array<float, 4>, 4> lights{{
            {{.25f, .5f, 1, .5f}}, {{1.5f, 1.25f, 1, 1.75f}},
            {{0, 0, 0, 0}}, {{.125f, .25f, .75f, .875f}}}};
    const std::array<float, 4> fakeSpec{.125f, .25f, .5f, .75f};
    glActiveTexture(GL_TEXTURE2);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 1, 1, GL_RGBA, GL_FLOAT, fakeSpec.data());
    const auto render = [&](const float *diffuse, const float *prelight) {
        glActiveTexture(GL_TEXTURE0);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 1, 1, GL_RGBA, GL_FLOAT, diffuse);
        glActiveTexture(GL_TEXTURE1);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 1, 1, GL_RGBA, GL_FLOAT, prelight);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        std::array<float, 4> actual{};
        glReadPixels(0, 0, 1, 1, GL_RGBA, GL_FLOAT, actual.data());
        return actual;
    };
    // OriginalTunnelPC3 and the captured no-projector shader execute MIN
    // over all four PreLight components, then MUL. Local-light selection is
    // not an input. Constant FakeSpec isolates its unchanged additive term.
    for (int skip : {0, 1}) for (int mode : {27, 28}) for (int count : {0, 1, 3, 32}) {
        glUniform1i(glGetUniformLocation(program, "uSkipFakeSpecTexture"), skip);
        glUniform1i(glGetUniformLocation(program, "uMaterialMode"), mode);
        glUniform1i(glGetUniformLocation(program, "uLocalLightCount"), count);
        for (const auto &diffuse : colors) for (const auto &prelight : lights) {
            const auto actual = render(diffuse.data(), prelight.data());
            for (unsigned c = 0; c < 4; ++c) {
                const float expected = diffuse[c] * std::min(prelight[c], 1.25f) +
                        (mode == 27 && !skip ? fakeSpec[c] * diffuse[3] : 0.0f);
                if (actual[c] != expected)
                    throw std::runtime_error("tunnel baked-light product or static-light independence regressed");
            }
        }
    }
    glUniform1i(glGetUniformLocation(program, "uSkipFakeSpecTexture"), 1);
    for (int mode : {27, 28}) for (int count : {0, 1, 3, 32}) {
        glUniform1i(glGetUniformLocation(program, "uMaterialMode"), mode);
        glUniform1i(glGetUniformLocation(program, "uLocalLightCount"), count);
        for (const auto &fixture : NativeTunnelPrelightFixtures) {
            std::array<float, 12> values{};
            std::memcpy(values.data(), fixture.data(), sizeof(values));
            const auto actual = render(values.data(), values.data() + 4);
            if (std::memcmp(actual.data(), fixture.data() + 8, sizeof(actual)) != 0)
                throw std::runtime_error("tunnel output differs from captured native MIN/MUL bits");
        }
    }
    glActiveTexture(GL_TEXTURE2);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, 2, 2, 0, GL_RGBA, GL_FLOAT, colors.data());
    glUniform1i(glGetUniformLocation(program, "uNativeTunnelReflection"), 1);
    glUniform1i(glGetUniformLocation(program, "uSkipFakeSpecTexture"), 0);
    glUniform1i(glGetUniformLocation(program, "uMaterialMode"), 27);
    const std::array<float, 4> white{1, 1, 1, 1}, black{};
    for (unsigned index = 0; index < 4; ++index) {
        glUniform3f(glGetUniformLocation(program, "vSpecularCoordinate"),
                .25f + .5f * (index % 2), .75f - .5f * (index / 2), 0.0f);
        if (render(white.data(), black.data()) != colors[index])
            throw std::runtime_error("tunnel pixel shader ignored native UV or inverted V incorrectly");
    }
    if (glGetError() != GL_NO_ERROR) throw std::runtime_error("tunnel GL error");
    glDeleteTextures(4, textures);
    glDeleteFramebuffers(1, &framebuffer);
    glDeleteVertexArrays(1, &vao);
    glDeleteProgram(program);
    glDeleteShader(vertex);
    glDeleteShader(pixel);
    glActiveTexture(GL_TEXTURE0);
    std::cout << "OriginalTunnel: 412 cases / 1648 RGBA components exact\n";
}

void TestWorldFogColorAddress(const std::string &source) {
    const auto binding = Between(source,
            "    std::array<float, 3> moodFogColor{};",
            "    if (CACHED_GETENV(\"FOREVERVIEWER_DIAGNOSTICS\") != nullptr) {");
    // Native B05 resolves the Day ramp at imageSampleU=0.643478, giving
    // (196,209,218). Wrapped U=0 instead gives nighttime (53,56,63).
    if (binding.find("moodDirectory / \"CloudsMinColor.tga\",\n"
                     "                directionalState.imageSampleU,") ==
            std::string::npos) {
        throw std::runtime_error("world fog must sample the active mood coordinate");
    }
}

void TestWaterFog(const std::string &source) {
    for (std::uint32_t flags : {0u, 2u, 0x100u, 0x102u, 0x18du}) {
        if (foreverviewer::NativeWaterFogEnabled(flags) !=
                (flags == 0x100u || flags == 0x18du))
            throw std::runtime_error("water fog escaped refraction/enable flags");
    }
    const glm::vec4 plane{0, -1, 0, 8};
    if (glm::distance(foreverviewer::NativeWaterFogUv({0, 2, 0}, {0, 20, 0}, plane, 30, .15f),
            glm::vec2(.15f, .8f)) > 1.0e-7f ||
        glm::distance(foreverviewer::NativeWaterFogUv({0, 2, 0}, {0, 5, 0}, plane, 30, .15f),
            glm::vec2(.15f, .9f)) > 1.0e-7f)
        throw std::runtime_error("water fog omitted the submerged segment");
    const auto zeroDivisor = foreverviewer::NativeWaterFogUv({0, 8, 0}, {0, 5, 0}, plane, 30, .15f);
    if (!std::isnan(zeroDivisor.x) || !std::isnan(zeroDivisor.y))
        throw std::runtime_error("water fog invented a zero-divisor fallback");
    for (const auto *binding : {"drawWaterFog({&backgroundOpaque, &backgroundTransparent, &backgroundAdditive, &backgroundAlphaAdditive});",
            "drawWaterFog({&worldOpaque, &vehicleOpaque, &clouds, &transparent, &vehicleDistance,\n"
            "                          &additive, &vehicleAdditive, &alphaAdditive, &vehicleAlphaAdditive});",
            "waterFogDayTime_ = directionalState.imageSampleU;",
            "waterFogConstants.depth.data()",
            "1u, metadata->waterFogBitmapFlags4c"}) {
        if (source.find(binding) == std::string::npos)
            throw std::runtime_error("water fog state not bound to native inputs");
    }
    const auto branch = Between(source, "    if (uWaterFogPass) {",
                                "    materialMain();");
    const auto fragment = std::string(R"glsl(#version 330 core
uniform bool uWaterFogPass;
uniform bool uWaterFogHasAlpha;
uniform bool uWaterFogTiled;
uniform sampler2D uTexture;
uniform sampler2D uWaterFogTexture;
uniform vec3 vWorldPosition;
uniform vec3 uCameraPosition;
uniform vec4 uWaterFogPlane;
uniform vec4 uWaterFogDepth;
uniform vec4 uWaterFogFractionPlane;
uniform float uWaterFogDayTime;
const vec2 vWaterFogAlphaUv = vec2(0.5);
out vec4 fragColor;
void main() {
)glsl") + branch + "}\n";
    const GLuint vertex = Compile(GL_VERTEX_SHADER, R"glsl(#version 330 core
void main() {
    vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)glsl");
    const GLuint pixel = Compile(GL_FRAGMENT_SHADER, fragment);
    const GLuint program = glCreateProgram();
    glAttachShader(program, vertex);
    glAttachShader(program, pixel);
    glLinkProgram(program);
    GLint linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (!linked) throw std::runtime_error("water fog shader did not link");
    glUseProgram(program);
    glUniform1i(glGetUniformLocation(program, "uWaterFogPass"), 1);
    glUniform1i(glGetUniformLocation(program, "uWaterFogTexture"), 0);
    glUniform1i(glGetUniformLocation(program, "uTexture"), 1);
    glUniform4f(glGetUniformLocation(program, "uWaterFogPlane"), 0, -1, 0, 8);
    GLuint textures[3]{}, framebuffer = 0, vao = 0;
    glGenTextures(3, textures);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, textures[0]);
    float pixels[16 * 16 * 4]{};
    for (int y = 0; y < 16; ++y) for (int x = 0; x < 16; ++x) {
        const auto at = (y * 16 + x) * 4;
        pixels[at] = x / 15.0f;
        pixels[at + 1] = y / 15.0f;
        pixels[at + 2] = .3f;
        pixels[at + 3] = .75f;
    }
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, 16, 16, 0, GL_RGBA, GL_FLOAT, pixels);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, textures[1]);
    const float alphaPixel[]{1, 1, 1, .25f};
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, 1, 1, 0, GL_RGBA, GL_FLOAT, alphaPixel);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D, textures[2]);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, 1, 1, 0, GL_RGBA, GL_FLOAT, nullptr);
    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, textures[2], 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        throw std::runtime_error("water fog framebuffer incomplete");
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    glViewport(0, 0, 1, 1);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    for (bool alphaTest : {false, true}) for (float day : {.15f, .65f}) {
        for (float maximumDepth : {10.0f, 30.0f}) {
            for (glm::vec3 eye : {glm::vec3(0, 20, 0), glm::vec3(0, 5, 0)}) {
                for (glm::vec3 position : {glm::vec3(0, 8, 0), glm::vec3(0, 2, 0),
                        glm::vec3(40, 2, 0), glm::vec3(200, 0, 0)}) {
                    const auto uv = foreverviewer::NativeWaterFogUv(position, eye, plane, maximumDepth, day);
                    // Nonfinite projected sampling is compared against the native
                    // generated GPU program in viewer_native_water_fog_tests.
                    if (!std::isfinite(uv.x) || !std::isfinite(uv.y)) continue;
                    glUniform1i(glGetUniformLocation(program, "uWaterFogHasAlpha"), alphaTest);
                    glUniform1f(glGetUniformLocation(program, "uWaterFogDayTime"), day);
                    glUniform4f(glGetUniformLocation(program, "uWaterFogDepth"), maximumDepth, 1 / maximumDepth, 0, 0);
                    glUniform3f(glGetUniformLocation(program, "vWorldPosition"), position.x, position.y, position.z);
                    glUniform3f(glGetUniformLocation(program, "uCameraPosition"), eye.x, eye.y, eye.z);
                    glClearColor(.2f, .4f, .6f, .8f);
                    glClear(GL_COLOR_BUFFER_BIT);
                    glDrawArrays(GL_TRIANGLES, 0, 3);
                    float actual[4]{};
                    glReadPixels(0, 0, 1, 1, GL_RGBA, GL_FLOAT, actual);
                    const float fog[]{std::clamp(uv.x * 16 - .5f, 0.0f, 15.0f) / 15,
                            std::clamp(uv.y * 16 - .5f, 0.0f, 15.0f) / 15, .3f, .75f};
                    for (int c = 0; c < 4; ++c) {
                        const float clear = .2f * (c + 1);
                        const float expected = alphaTest ? clear : fog[c] * .75f + clear * .25f;
                        // Allow one 8-bit subtexel filtering step on the 16-texel ramp.
                        if (std::abs(actual[c] - expected) > .75f / (15 * 256))
                            throw std::runtime_error("water fog projection, alpha rejection or blending regressed: actual=" +
                                    std::to_string(actual[c]) + " expected=" + std::to_string(expected) +
                                    " channel=" + std::to_string(c) + " alpha=" + std::to_string(alphaTest) +
                                    " day=" + std::to_string(day) + " y=" + std::to_string(position.y));
                    }
                }
            }
        }
    }
    if (glGetError() != GL_NO_ERROR) throw std::runtime_error("water fog GL error");
    glDisable(GL_BLEND);
    glDeleteVertexArrays(1, &vao);
    glDeleteFramebuffers(1, &framebuffer);
    glDeleteTextures(3, textures);
    glDeleteProgram(program);
    glDeleteShader(vertex);
    glDeleteShader(pixel);
    glActiveTexture(GL_TEXTURE0);
}

void TestProjectedRgb(const std::string &source) {
    const auto branch = Between(source, "    if (uMaterialMode == 62) {",
                                "    if (uMaterialMode == 61) {");
    const auto alphaTest = Between(source, "bool alphaComparePasses(float alpha) {",
                                   "float d3dIsotropicLod(");
    const auto normalSampling = Between(source,
            "        vec2 normalUv =",
            "        } else {\n            vec3 tangent = normalize(vWorldTangent -");
    const auto fragment = std::string(R"glsl(#version 330 core
uniform sampler2D uTexture, uSpecularTexture, uPreLightTexture;
uniform sampler2D uFresnelTexture, uCloudTexture, uNormalTexture;
uniform samplerCube uAmbientCubeTexture, uEnvironmentTexture;
uniform bool uHasPreLightMapping, uSkipCloudTexture;
uniform int uAlphaCompare;
uniform float uAlphaReference;
uniform float vNativeIsLighted;
const int uMaterialMode = 62;
const vec2 vGrassBlend1Uv = vec2(.25, .25);
const vec2 vUv = vec2(.75, .25);
const vec2 vUv1 = vec2(.75, .75);
const vec2 vPreLightUv = vec2(.25, .75);
const vec2 vCloudUv = vec2(.25);
const vec3 vWorldPosition = vec3(0);
const vec3 uCameraPosition = vec3(0, 1, 0);
const vec3 vNativeLowNormal = vec3(0, 1, 0);
const vec3 vWorldNormal = vec3(0, 1, 0);
const vec3 vWorldTangent = vec3(0, 0, 1);
const vec3 vWorldBinormal = vec3(1, 0, 0);
const vec3 uSunColor = vec3(.2, .3, .4);
out vec4 fragColor;
vec3 d3dCubeDirection(vec3 direction) { return direction; }
)glsl") + alphaTest + "void main() {\nvec2 materialUv = vUv;\nvec3 normal = vWorldNormal;\n" +
            normalSampling + "}\n" + branch + "}\n";
    const GLuint vertex = Compile(GL_VERTEX_SHADER, R"glsl(#version 330 core
void main() {
    vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    gl_Position = vec4(p * 2.0 - 1.0, 0, 1);
}
)glsl");
    const GLuint pixel = Compile(GL_FRAGMENT_SHADER, fragment);
    const GLuint program = glCreateProgram();
    glAttachShader(program, vertex);
    glAttachShader(program, pixel);
    glLinkProgram(program);
    GLint linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (!linked) throw std::runtime_error("projected RGB program did not link");
    glUseProgram(program);
    const float diffuse[]{.2f,.3f,.4f,.7f};
    const float specular[]{.3f,.2f,.1f,.4f};
    const float fresnel[]{.2f,.3f,.4f,1};
    const float clouds[]{.25f,.3f,.35f,1};
    const float ambient[]{.1f,.2f,.3f,1};
    const float reflection[]{.4f,.3f,.2f,.5f};
    const float normalTexel[]{.1f,.5f,1,.5f};
    const float light[]{0,.05f,.1f,1, .2f,.3f,.4f,1,
                        .4f,.5f,.6f,1, .8f,.9f,1,1};
    const char *names[]{"uTexture", "uSpecularTexture", "uPreLightTexture",
                        "uFresnelTexture", "uCloudTexture", "uAmbientCubeTexture",
                        "uEnvironmentTexture", "uNormalTexture"};
    const float *values[]{diffuse, specular, light, fresnel, clouds, ambient, reflection, normalTexel};
    GLuint textures[9]{}, framebuffer = 0, vao = 0;
    glGenTextures(9, textures);
    for (unsigned index = 0; index < 8; ++index) {
        const GLenum target = index < 5 || index == 7 ? GL_TEXTURE_2D : GL_TEXTURE_CUBE_MAP;
        glActiveTexture(GL_TEXTURE0 + index);
        glBindSampler(index, 0);
        glBindTexture(target, textures[index]);
        glUniform1i(glGetUniformLocation(program, names[index]), index);
        if (target == GL_TEXTURE_2D) {
            float texels[16]{};
            for (unsigned cell = 0; cell < 4; ++cell)
                for (unsigned c = 0; c < 4; ++c)
                    texels[cell * 4 + c] = index == 2 ? light[cell * 4 + c]
                            : values[index][c] * ((index < 2) ? cell + 1 : 1);
            glTexImage2D(target, 0, GL_RGBA32F, 2, 2, 0, GL_RGBA, GL_FLOAT, texels);
        } else {
            for (unsigned face = 0; face < 6; ++face) {
                float texel[4];
                for (unsigned c = 0; c < 4; ++c)
                    texel[c] = values[index][c] + (index == 5 && c < 3 ? face * .01f * (c + 1) : 0);
                glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + face, 0,
                             GL_RGBA32F, 1, 1, 0, GL_RGBA, GL_FLOAT, texel);
            }
        }
        glTexParameteri(target, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(target, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(target, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(target, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }
    glActiveTexture(GL_TEXTURE8);
    glBindTexture(GL_TEXTURE_2D, textures[8]);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, 1, 1, 0, GL_RGBA, GL_FLOAT, nullptr);
    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, textures[8], 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        throw std::runtime_error("projected RGB framebuffer incomplete");
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    glViewport(0, 0, 1, 1);
    glDisable(GL_BLEND);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    for (bool cutout : {false, true}) {
    glUniform1i(glGetUniformLocation(program, "uAlphaCompare"), cutout ? 3 : 6);
    glUniform1f(glGetUniformLocation(program, "uAlphaReference"), .8f);
    for (bool mapped : {false, true}) for (bool skipClouds : {false, true}) {
        for (bool front : {false, true}) for (float lighted : {0.0f, 1.0f}) {
            glUniform1i(glGetUniformLocation(program, "uHasPreLightMapping"), mapped);
            glUniform1i(glGetUniformLocation(program, "uSkipCloudTexture"), skipClouds);
            float encodedNormals[16]{};
            for (unsigned cell = 0; cell < 4; ++cell) {
                const bool up = cell == 0 ? front : !front;
                encodedNormals[cell * 4] = .1f;
                encodedNormals[cell * 4 + 1] = (254.0f / 255) * .5f;
                encodedNormals[cell * 4 + 2] = ((up ? 1.0f : 0.0f) + 254.0f / 255) * .5f;
                encodedNormals[cell * 4 + 3] = ((up ? 0.0f : 1.0f) + 254.0f / 255) * .5f;
            }
            glActiveTexture(GL_TEXTURE7);
            glBindTexture(GL_TEXTURE_2D, textures[7]);
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 2, 2, GL_RGBA, GL_FLOAT, encodedNormals);
            glUniform1f(glGetUniformLocation(program, "vNativeIsLighted"), lighted);
            glClearColor(.1f, .2f, .3f, .4f);
            glClear(GL_COLOR_BUFFER_BIT);
            glDrawArrays(GL_TRIANGLES, 0, 3);
            float actual[4]{};
            glReadPixels(0, 0, 1, 1, GL_RGBA, GL_FLOAT, actual);
            for (unsigned c = 0; c < 4; ++c) {
                float expected = diffuse[3];
                if (c < 3) {
                    const float generated = light[(mapped ? 8 : 4) + c];
                    const float ambientFace = ambient[c] + (front ? .02f * (c + 1) : 0);
                    expected = diffuse[c] * (ambientFace + generated) *
                            (skipClouds ? 1 : clouds[c] * 2);
                    expected += fresnel[c] * reflection[c] * specular[c] * front *
                            std::clamp(.1f + 2.5f * generated, 0.0f, 1.0f);
                    expected += reflection[3] * lighted * specular[3] *
                            (.2f + .1f * c) * specular[c] *
                            std::clamp(.2f + 2.5f * generated, 0.0f, 1.0f);
                }
                if (cutout) expected = .1f * (c + 1);
                if (!std::isfinite(actual[c]) || std::abs(actual[c] - expected) > 1e-6f)
                    throw std::runtime_error("projected RGB coordinates or light/specular terms changed");
            }
        }
    }
    }
    if (glGetError() != GL_NO_ERROR) throw std::runtime_error("projected RGB GL error");
    glDeleteTextures(9, textures);
    glDeleteFramebuffers(1, &framebuffer);
    glDeleteVertexArrays(1, &vao);
    glDeleteProgram(program);
    glDeleteShader(vertex);
    glDeleteShader(pixel);
    glActiveTexture(GL_TEXTURE0);
}

void TestTerrainPackedPrelight(const std::string &source) {
    const auto producer = Between(source,
            "    if (uMaterialMode == 2 || uMaterialMode == 3 ||",
            "    vCloudLightOccProjection =");
    const auto decoder = Between(source, "vec3 decodeTerrainPreLightRgb(",
            "float shadowCascadeVisibility(");
    if (source.find("vWorldDirectionalPrelight, shadowDiffuse, 0.2)") == std::string::npos ||
        source.find("shadowDiffuseFor(normalize(vWorldNormal)) : 1.0, 0.0)") == std::string::npos ||
        source.find("nativeBaseDiffusePrelight || terrainMapPrelight ||") == std::string::npos)
        throw std::runtime_error("terrain prelight producer/consumer disconnected");
    const GLuint vertex = Compile(GL_VERTEX_SHADER, std::string(R"glsl(#version 330 core
uniform int uMaterialMode;
uniform bool uWorldSpaceSpecular;
uniform vec3 uSunColor, uSpecularLightDirectionVisual;
uniform vec3 testNormals[3], testWorldNormals[3];
out vec3 vWorldDirectionalPrelight;
void main() {
    vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
    vec3 localNormal = testNormals[gl_VertexID];
    vec3 vWorldNormal = testWorldNormals[gl_VertexID];
)glsl") + producer + "}\n");
    const GLuint pixel = Compile(GL_FRAGMENT_SHADER, std::string(R"glsl(#version 330 core
uniform bool uPackedPreLightAD, uReceivesShadows;
uniform vec4 uLightGenScaleTrans;
uniform vec3 stored;
uniform float shadowDiffuse, directionalMinimum;
in vec3 vWorldDirectionalPrelight;
out vec4 result;
)glsl") + decoder + R"glsl(
void main() {
    result = vec4(decodeTerrainPreLightRgb(stored, vWorldDirectionalPrelight,
                  shadowDiffuse, directionalMinimum), 1.0);
}
)glsl");
    const GLuint program = glCreateProgram();
    glAttachShader(program, vertex);
    glAttachShader(program, pixel);
    glLinkProgram(program);
    GLint linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (!linked) throw std::runtime_error("terrain prelight link failed");
    glUseProgram(program);
    GLuint texture = 0, framebuffer = 0, vao = 0;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, 1, 1, 0, GL_RGBA, GL_FLOAT, nullptr);
    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        throw std::runtime_error("terrain prelight framebuffer incomplete");
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    glViewport(0, 0, 1, 1);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    const auto integer = [&](const char *name, int value) {
        glUniform1i(glGetUniformLocation(program, name), value);
    };
    const auto scalar = [&](const char *name, float value) {
        glUniform1f(glGetUniformLocation(program, name), value);
    };
    // A non-unit normal, a back-facing vertex and a saturated vertex expose
    // normalizing/dotting after interpolation instead of COLOR0 transport.
    const float localNormals[9]{0, .5f, 0, 0, -1, 0, 0, 2, 0};
    const float worldNormals[9]{0, -1, 0, 0, 2, 0, 0, .25f, 0};
    glUniform3fv(glGetUniformLocation(program, "testNormals"), 3, localNormals);
    glUniform3fv(glGetUniformLocation(program, "testWorldNormals"), 3, worldNormals);
    glUniform3f(glGetUniformLocation(program, "uSpecularLightDirectionVisual"), 0, -1, 0);
    glUniform3f(glGetUniformLocation(program, "uSunColor"), .25f, .75f, 1.5f);
    const std::array<float, 3> sun{{.25f, .75f, 1.5f}};
    const std::array<float, 3> ambient{{.52f, .60f, .70f}};
    const float weights[3]{.5f, .25f, .25f};
    const float remaps[][4]{{1, 1, 0, 0}, {.75f, 1.25f, -.25f, .125f}};
    unsigned count = 0;
    for (int mode : {2, 3, 49, 50, 51})
    for (int world : {0, 1})
    for (int packed : {0, 1})
    for (int shadow : {0, 1})
    for (const auto &remap : remaps)
    for (float a : {-.5f, 0.0f, .25f, .75f, 1.5f})
    for (float d : {-.25f, 0.0f, .5f, 1.0f, 1.25f})
    for (float visibility : {0.0f, .15f, .625f, 1.0f}) {
        integer("uMaterialMode", mode);
        integer("uWorldSpaceSpecular", world);
        integer("uPackedPreLightAD", packed);
        integer("uReceivesShadows", shadow);
        const float minimum = mode < 49 ? .2f : 0.0f;
        scalar("directionalMinimum", minimum);
        scalar("shadowDiffuse", visibility);
        glUniform4fv(glGetUniformLocation(program, "uLightGenScaleTrans"), 1, remap);
        glUniform3f(glGetUniformLocation(program, "stored"), a, d, .375f);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        float actual[4]{};
        glReadPixels(0, 0, 1, 1, GL_RGBA, GL_FLOAT, actual);
        for (unsigned channel = 0; channel < 3; ++channel) {
            float directional = 0;
            const float *normals = world ? worldNormals : localNormals;
            for (unsigned vertexIndex = 0; vertexIndex < 3; ++vertexIndex)
                directional += weights[vertexIndex] * std::clamp(sun[channel] *
                        std::max(normals[vertexIndex * 3 + 1], 0.0f), 0.0f, 1.0f);
            const float decodedA = a * remap[0] + remap[3];
            const float decodedD = d * remap[1] + remap[2];
            const float selectedD = shadow ? visibility : minimum + (1 - minimum) * decodedD;
            const float expected = packed ? std::clamp(decodedA * ambient[channel] +
                    selectedD * directional, 0.0f, 1.0f) : channel == 0 ? a : channel == 1 ? d : .375f;
            if (std::abs(actual[channel] - expected) > 2e-6f)
                throw std::runtime_error("native terrain packed/color interpolation mismatch, mode " +
                        std::to_string(mode));
        }
        ++count;
    }
    if (glGetError() != GL_NO_ERROR) throw std::runtime_error("terrain prelight GL error");
    glDeleteTextures(1, &texture);
    glDeleteFramebuffers(1, &framebuffer);
    glDeleteVertexArrays(1, &vao);
    glDeleteProgram(program);
    glDeleteShader(vertex);
    glDeleteShader(pixel);
    std::cout << "Terrain prelight: " << count << " GPU cases passed\n";
}

void TestMaterialDirectionalTerms(const std::string &source) {
    const auto road = Between(source, "        } else if (uPackedPreLightAD) {",
            "        } else {\n            // Full-RGB generated-light permutation");
    const auto split = Between(source, "    if (uMaterialMode == 52 || uMaterialMode == 53) {",
            "    if (uMaterialMode == 37) {");
    const auto yachts = Between(source, "    if (uMaterialMode == 41 || uMaterialMode == 42) {",
            "    if (uMaterialMode == 43) {");
    const auto yacht41 = Between(yachts, "        if (uMaterialMode == 41) {", "        } else {");
    const auto yacht42 = yachts.substr(yachts.find("        } else {"));
    const auto fragment = std::string(R"glsl(#version 330 core
uniform int uMaterialMode;
uniform bool uReceivesShadows;
uniform float mask, visibility, ndotl;
const vec3 normal = vec3(0,1,0);
const vec3 uSunDirection = vec3(0,1,0);
const vec3 uSunColor = vec3(.25, .5, .75);
const float vNativeIsLighted = .625;
float shadowSpecularFor(vec3 n) { return uReceivesShadows ? visibility : 1.0; }
float shadowDiffuseFor(vec3 n) { return .15 + .85 * shadowSpecularFor(n); }
out vec4 fragColor;
void main() {
    vec3 lightGen = vec3(.375, mask, .875);
    if (uMaterialMode == 5 || uMaterialMode == 36) {
)glsl") + Between(road, "            float sunNdotL =", "            diffuseLighting =") + R"glsl(
        fragColor = vec4(directionalDiffuse, 1.0);
    } else if (uMaterialMode == 52 || uMaterialMode == 53) {
        vec4 ambient = vec4(0,0,0,ndotl);
)glsl" + Between(split, "        vec3 directional =", "        vec3 diffuseLighting =") + R"glsl(
        fragColor = vec4(directional, 1.0);
    } else {
        vec4 result = vec4(0);
        vec4 specular = vec4(.25, .5, .75, 1);
        float gloss = .375;
        float shadowDiffuse = shadowDiffuseFor(normal);
        float shadowSpecular = shadowSpecularFor(normal);
        if (uMaterialMode == 41) {
)glsl" + Between(yacht41, "            result +=", "            result.a =") + R"glsl(
        } else {
)glsl" + Between(yacht42, "            result +=", "            result.a =") + R"glsl(
        }
        fragColor = vec4(result.rgb, 1);
    }
}
)glsl";
    const GLuint vertex = Compile(GL_VERTEX_SHADER, R"glsl(#version 330 core
void main() {
    vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    gl_Position = vec4(p * 2.0 - 1.0, 0, 1);
}
)glsl");
    const GLuint pixel = Compile(GL_FRAGMENT_SHADER, fragment);
    const GLuint program = glCreateProgram();
    glAttachShader(program, vertex);
    glAttachShader(program, pixel);
    glLinkProgram(program);
    GLint linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (!linked) throw std::runtime_error("material directional link failed");
    glUseProgram(program);
    GLuint texture = 0, framebuffer = 0, vao = 0;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, 1, 1, 0, GL_RGBA, GL_FLOAT, nullptr);
    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        throw std::runtime_error("material directional framebuffer incomplete");
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    glViewport(0, 0, 1, 1);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    unsigned count = 0;
    for (int mode : {5, 36, 52, 53, 41, 42})
    for (int shadow : {0, 1})
    for (float mask : {0.0f, .25f, .75f, 1.0f})
    for (float visibility : {0.0f, .25f, .75f, 1.0f})
    for (float ndotl : {0.0f, .25f, 1.0f}) {
        glUniform1i(glGetUniformLocation(program, "uMaterialMode"), mode);
        glUniform1i(glGetUniformLocation(program, "uReceivesShadows"), shadow);
        glUniform1f(glGetUniformLocation(program, "mask"), mask);
        glUniform1f(glGetUniformLocation(program, "visibility"), visibility);
        glUniform1f(glGetUniformLocation(program, "ndotl"), ndotl);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        float actual[4]{};
        glReadPixels(0, 0, 1, 1, GL_RGBA, GL_FLOAT, actual);
        const float selectedShadow = shadow ? visibility : 1.0f;
        for (unsigned channel = 0; channel < 3; ++channel) {
            const float sun = .25f * (channel + 1);
            const float expected = mode == 41 || mode == 42 ? sun * sun *
                    (mode == 41 ? .625f : .375f) * selectedShadow :
                    (mode == 5 || mode == 36 ? 1.0f : ndotl) * .625f * sun *
                    (shadow ? .15f + .85f * selectedShadow : mask);
            if (std::abs(actual[channel] - expected) > 2e-6f)
                throw std::runtime_error("material used wrong directional mask, mode " + std::to_string(mode));
        }
        ++count;
    }
    if (glGetError() != GL_NO_ERROR) throw std::runtime_error("material directional GL error");
    glDeleteTextures(1, &texture);
    glDeleteFramebuffers(1, &framebuffer);
    glDeleteVertexArrays(1, &vao);
    glDeleteProgram(program);
    glDeleteShader(vertex);
    glDeleteShader(pixel);
    std::cout << "Directional masks: " << count << " GPU cases passed\n";
}

void TestProjectedLayerSampling(const std::string &source, bool soil) {
    std::string body;
    if (soil) {
        const auto branch = Between(source,
                "    if (uMaterialMode >= 49 && uMaterialMode <= 51) {",
                "    if (uMaterialMode == 40) {");
        body = Between(branch, "        vec4 soil;", "        vec2 prelightUv =") +
                "if (testOcclusion) {\n" +
                Between(branch, "        float occlusion =", "        vec3 clouds =") +
                "soil.rgb *= occlusion;\n}\nfragColor = soil;\n";
    } else {
        body = "vec2 materialUv = vUv;\n" + Between(source,
                "        vec2 normalUv =", "        if (uMaterialMode == 5 ||") +
                Between(source, "        vec2 diffuseUv = uMaterialMode == 53",
                        "        float occlusion = uMaterialMode == 52") +
                "fragColor = vec4(diffuseTexel.r, specularTexel.g, encodedNormal.b, 1.0);\n";
    }
    const GLuint vertex = Compile(GL_VERTEX_SHADER, R"glsl(#version 330 core
void main() {
    vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)glsl");
    const GLuint pixel = Compile(GL_FRAGMENT_SHADER, std::string(R"glsl(#version 330 core
uniform int uMaterialMode;
uniform sampler2D uTexture, uBlend2Texture, uBlendMaskTexture, uStripeTexture;
uniform sampler2D uSpecularTexture, uNormalTexture;
uniform sampler2D uOcclusionTexture;
uniform bool testOcclusion;
uniform vec2 vUv, vUv1, vGrassBlend1Uv, vGrassBlend2Uv, vGrassBlendMaskUv;
out vec4 fragColor;
void main() {
)glsl") + body + "}\n");
    const GLuint program = glCreateProgram();
    glAttachShader(program, vertex);
    glAttachShader(program, pixel);
    glLinkProgram(program);
    GLint linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (!linked) throw std::runtime_error("projected layer sampling link failed");
    glUseProgram(program);
    GLuint textures[2]{}, framebuffer = 0, vao = 0;
    glGenTextures(2, textures);
    const std::array<std::array<float, 4>, 4> texels{{
            {{0, .125f, .25f, .25f}}, {{.25f, .375f, .5f, .5f}},
            {{.5f, .625f, .75f, .75f}}, {{.75f, .875f, 1, 1}}}};
    for (unsigned unit = 0; unit < 2; ++unit) {
        glActiveTexture(GL_TEXTURE0 + unit);
        glBindTexture(GL_TEXTURE_2D, textures[unit]);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, unit == 0 ? 2 : 1,
                unit == 0 ? 2 : 1, 0, GL_RGBA, GL_FLOAT, unit == 0 ? texels.data() : nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    }
    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, textures[1], 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        throw std::runtime_error("projected layer sampling framebuffer incomplete");
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    glViewport(0, 0, 1, 1);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    const auto coordinate = [&](const char *name, unsigned texel) {
        glUniform2f(glGetUniformLocation(program, name),
                .25f + .5f * (texel % 2), .25f + .5f * (texel / 2));
    };
    // Original SoilGen21 samples three independent coordinates; PT Diff Spec
    // Nrm samples all surface maps at Tc0.xy, not the authored prelight UV.
    // SoilGen21 uses TEXCOORD0 for occlusion; the fixed families use TEXCOORD1.
    for (unsigned occlusion = 0; occlusion < (soil ? 2u : 1u); ++occlusion)
    for (int mode : soil ? std::vector<int>{49,50,51} : std::vector<int>{52,53}) {
        glUniform1i(glGetUniformLocation(program, "uMaterialMode"), mode);
        glUniform1i(glGetUniformLocation(program, "testOcclusion"), occlusion);
        for (unsigned a = 0; a < 4; ++a) for (unsigned b = 0; b < 4; ++b)
        for (unsigned c = 0; c < (soil ? 4u : 1u); ++c) for (unsigned d = 0; d < 4; ++d) {
            coordinate("vGrassBlend1Uv", a);
            coordinate("vGrassBlend2Uv", b);
            coordinate("vGrassBlendMaskUv", c);
            coordinate("vUv", d);
            coordinate("vUv1", b);
            glDrawArrays(GL_TRIANGLES, 0, 3);
            std::array<float, 4> actual{}, expected{};
            glReadPixels(0, 0, 1, 1, GL_RGBA, GL_FLOAT, actual.data());
            if (soil) {
                for (unsigned channel = 0; channel < 4; ++channel) {
                    expected[channel] = texels[a][channel] * (1 - texels[c][0]) +
                            texels[b][channel] * texels[c][0];
                    if (mode == 50) expected[channel] = texels[d][channel];
                    if (mode == 51) expected[channel] = expected[channel] * (1 - texels[d][3]) +
                            texels[d][channel] * texels[d][3];
                    if (occlusion && channel < 3)
                        expected[channel] *= texels[mode == 49 ? d : b][0];
                }
            } else {
                expected = {texels[mode == 53 ? a : d][0], texels[mode == 53 ? a : b][1],
                        texels[mode == 53 ? a : b][2], 1};
            }
            if (actual != expected) throw std::runtime_error(
                    soil ? "soil fragment aliased blend/soil/occlusion coordinates, mode " +
                            std::to_string(mode) :
                           "projected surface maps used authored coordinates");
        }
    }
    if (glGetError() != GL_NO_ERROR) throw std::runtime_error("projected layer sampling GL error");
    glDeleteTextures(2, textures);
    glDeleteFramebuffers(1, &framebuffer);
    glDeleteVertexArrays(1, &vao);
    glDeleteProgram(program);
    glDeleteShader(vertex);
    glDeleteShader(pixel);
    glActiveTexture(GL_TEXTURE0);
}

void TestDirectionalBody(const std::string &source) {
    for (unsigned phase = 0; phase < 5; ++phase) {
        for (bool moon : {false, true}) for (bool sunBitmap : {false, true})
        for (bool moonBitmap : {false, true}) {
            const auto state = foreverviewer::NativeDirectionalPresentationFor(
                    phase, moon, sunBitmap, moonBitmap);
            if (state.body != (phase == 0 && moon && moonBitmap) ||
                state.flare != (phase != 0 && !moon && sunBitmap))
                throw std::runtime_error("directional body and flare flags conflated");
        }
    }
    const auto shaderSource = [&](const char *name) {
        const auto begin = source.find("R\"glsl(", source.find(name));
        const auto end = source.find(")glsl\"", begin);
        if (begin == std::string::npos || end == std::string::npos)
            throw std::runtime_error("directional sprite shader missing");
        return source.substr(begin + 7, end - begin - 7);
    };
    const auto vs = Compile(GL_VERTEX_SHADER, shaderSource("VehicleFlareVertexShader"));
    const auto fs = Compile(GL_FRAGMENT_SHADER, shaderSource("VehicleFlareFragmentShader"));
    const GLuint program = glCreateProgram();
    glAttachShader(program, vs); glAttachShader(program, fs);
    const char *varyings[]{"gl_Position", "vUv"};
    glTransformFeedbackVaryings(program, 2, varyings, GL_INTERLEAVED_ATTRIBS);
    glLinkProgram(program);
    GLint linked = 0; glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (!linked) throw std::runtime_error("directional sprite shader link failed");
    glUseProgram(program);
    glUniform1i(glGetUniformLocation(program, "uDirectionalBody"), GL_TRUE);
    glUniform4f(glGetUniformLocation(program, "uBodyCenterHalf"), 0.25f, -0.25f, 0.5f, 0.25f);
    glUniform1f(glGetUniformLocation(program, "uBodyDepth"), 0.75f);
    glUniform2f(glGetUniformLocation(program, "uInverseViewport"), 0.125f, 0.25f);
    constexpr GLfloat corners[]{-1,-1,0,1, 1,-1,1,1, 1,1,1,0, -1,1,0,0};
    GLuint vao = 0, input = 0, output = 0;
    glGenVertexArrays(1, &vao); glBindVertexArray(vao);
    glGenBuffers(1, &input); glBindBuffer(GL_ARRAY_BUFFER, input);
    glBufferData(GL_ARRAY_BUFFER, sizeof corners, corners, GL_STATIC_DRAW);
    for (unsigned i = 0; i < 2; ++i) {
        glEnableVertexAttribArray(i);
        glVertexAttribPointer(i, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float),
                reinterpret_cast<void *>(i * 2 * sizeof(float)));
    }
    glGenBuffers(1, &output); glBindBuffer(GL_TRANSFORM_FEEDBACK_BUFFER, output);
    glBufferData(GL_TRANSFORM_FEEDBACK_BUFFER, 24 * sizeof(float), nullptr, GL_STREAM_READ);
    glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, output);
    GLuint framebuffer = 0, color = 0, depth = 0, sprite = 0;
    glGenFramebuffers(1, &framebuffer); glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glGenTextures(1, &color); glBindTexture(GL_TEXTURE_2D, color);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, 1, 1, 0, GL_RGBA, GL_FLOAT, nullptr);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, color, 0);
    glGenRenderbuffers(1, &depth); glBindRenderbuffer(GL_RENDERBUFFER, depth);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, 1, 1);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, depth);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        throw std::runtime_error("directional body framebuffer incomplete");
    glEnable(GL_RASTERIZER_DISCARD);
    glBeginTransformFeedback(GL_POINTS); glDrawArrays(GL_POINTS, 0, 4); glEndTransformFeedback();
    glDisable(GL_RASTERIZER_DISCARD);
    GLfloat actual[24]{};
    glGetBufferSubData(GL_TRANSFORM_FEEDBACK_BUFFER, 0, sizeof actual, actual);
    for (unsigned i = 0; i < 4; ++i) {
        const GLfloat expected[]{0.375f + corners[i*4] * 0.5f,
                -0.5f + corners[i*4+1] * 0.25f, 0.75f, 1,
                corners[i*4+2], corners[i*4+3]};
        for (unsigned c = 0; c < 6; ++c)
            if (actual[i*6+c] != expected[c])
                throw std::runtime_error("directional body mirrored or changed screen-space quad");
    }
    glViewport(0, 0, 1, 1);
    glUniform4f(glGetUniformLocation(program, "uBodyCenterHalf"), 0, 0, 1, 1);
    glUniform2f(glGetUniformLocation(program, "uInverseViewport"), 0, 0);
    glUniform3f(glGetUniformLocation(program, "uColor"), 1, 1, 1);
    glUniform1i(glGetUniformLocation(program, "uUseLightOcc"), GL_FALSE);
    glUniform1i(glGetUniformLocation(program, "uTexture"), 0);
    glActiveTexture(GL_TEXTURE0); glBindSampler(0, 0);
    glGenTextures(1, &sprite); glBindTexture(GL_TEXTURE_2D, sprite);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glDisable(GL_CULL_FACE); glEnable(GL_DEPTH_TEST); glDepthFunc(GL_LEQUAL);
    glEnable(GL_BLEND); glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    for (const auto alpha : {0.0f, 0.5f}) for (bool occluded : {false, true}) {
        const GLfloat texel[]{16.0f/255, 20.0f/255, 41.0f/255, alpha};
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, 1, 1, 0, GL_RGBA, GL_FLOAT, texel);
        glClearColor(0.25f, 0.5f, 0.75f, 1);
        glDepthMask(GL_TRUE); glClearDepth(occluded ? 0.5 : 1.0);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        glDepthMask(GL_FALSE); glDrawArrays(GL_TRIANGLE_FAN, 0, 4);
        GLfloat pixel[4]{}; glReadPixels(0, 0, 1, 1, GL_RGBA, GL_FLOAT, pixel);
        for (unsigned c = 0; c < 3; ++c) {
            const float background = 0.25f * (c + 1);
            const float expected = occluded ? background :
                    texel[c] * alpha + background * (1 - alpha);
            if (std::abs(pixel[c] - expected) > 0.000001f)
                throw std::runtime_error("directional body lost alpha or depth rejection");
        }
    }
    glDisable(GL_BLEND); glDisable(GL_DEPTH_TEST); glDepthMask(GL_TRUE);
    const auto body = source.find("if (directionalBodyEnabled_");
    const auto bodyEnd = source.find("// Native +415", body);
    const auto draw = source.substr(body, bodyEnd - body);
    if (body == std::string::npos || bodyEnd == std::string::npos ||
        draw.find("glUniform3f(vehicleFlareColorLocation_, 1, 1, 1)") == std::string::npos ||
        draw.find("glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA)") == std::string::npos ||
        draw.find("glEnable(GL_DEPTH_TEST)") == std::string::npos ||
        draw.find("glDepthFunc(GL_LEQUAL)") == std::string::npos ||
        draw.find("glDepthMask(GL_FALSE)") == std::string::npos ||
        draw.find("visibleIntensity") != std::string::npos)
        throw std::runtime_error("directional body lost native draw state or ordering");
    glDeleteBuffers(1, &input); glDeleteBuffers(1, &output);
    glDeleteTextures(1, &sprite); glDeleteTextures(1, &color);
    glDeleteRenderbuffers(1, &depth); glDeleteFramebuffers(1, &framebuffer);
    glDeleteVertexArrays(1, &vao); glDeleteProgram(program);
    glDeleteShader(vs); glDeleteShader(fs);
}

} // namespace

int main(int argc, char **argv) {
    try {
        if (argc != 2 && !(argc == 3 && (std::string(argv[2]) == "--soil-only" ||
                std::string(argv[2]) == "--material-audit")))
            throw std::runtime_error("renderer source path and optional --soil-only/--material-audit required");
        std::ifstream input(argv[1]);
        if (!input) throw std::runtime_error("renderer source unreadable");
        const std::string source((std::istreambuf_iterator<char>(input)), {});
        EGLDisplay display = eglGetPlatformDisplay(
                EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
        if (!eglInitialize(display, nullptr, nullptr) || !eglBindAPI(EGL_OPENGL_API))
            throw std::runtime_error("headless EGL initialization failed");
        const EGLint attributes[] = {EGL_CONTEXT_MAJOR_VERSION, 3,
                EGL_CONTEXT_MINOR_VERSION, 3, EGL_CONTEXT_OPENGL_PROFILE_MASK,
                EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT, EGL_NONE};
        EGLContext context = eglCreateContext(
                display, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, attributes);
        if (context == EGL_NO_CONTEXT ||
            !eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context))
            throw std::runtime_error("headless GL context failed");
        if (argc == 3) {
            TestProjectedLayerSampling(source, true);
            if (std::string(argv[2]) == "--material-audit") {
                TestTerrainPackedPrelight(source);
                TestMaterialDirectionalTerms(source);
                TestGrassPreLightRows(source);
                TestColdLightMapRows(source);
                TestGrassCloudSkipping(source);
                TestWorldSpecularCloudSkipping(source);
                TestWorldSpecularCloudSkipping(source, 49);
                TestWorldSpecularCloudSkipping(source, 52);
            }
            eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
            eglDestroyContext(display, context);
            eglTerminate(display);
            std::cout << "Soil sampling: 1536 independent blend/soil/occlusion cases passed\n";
            return 0;
        }
        TestWaterHeightNormals(source);
        TestDirectionalBody(source);
        TestWorldSpecularCoordinates(source);
        TestOriginalTunnelReflection(source);
        TestWorldPixelSpecular(source);
        TestVertexPrelightRemap(source);
        TestWorldFragmentPrelight(source, false);
        TestWorldFragmentPrelight(source, true);
        TestWorldFragmentPrelight(source, false, true);
        TestWorldFragmentPrelight(source, false, false, true);
        TestWorldFragmentPrelight(source, false, false, false, true);
        TestOriginalTunnelPrelight(source);
        TestWaterFog(source);
        TestProjectedRgb(source);
        TestProjectedLayerSampling(source, true);
        TestProjectedLayerSampling(source, false);
        Test(source);
        TestWorldFresnelAddress(source);
        TestDefaultCloudAddress(source);
        TestWorldFogColorAddress(source);
        TestTweenFresnel(source);
        TestGrassPreLightRows(source);
        TestColdLightMapRows(source);
        TestTerrainPackedPrelight(source);
        TestGrassCloudSkipping(source);
        TestWorldSpecularCloudSkipping(source);
        TestWorldAlphaRejectionOrder(source);
        TestStadiumScreenDirectionalShadow(source);
        TestVDepSamplerDefaults(source);
        TestVDepTargetOrigin(source);
        TestVDepGutter(source);
        TestVDepMipDistance(source);
        TestBitmapMipMapping();
        TestCoplanarFaceLighting();
        TestShadowAlphaPrecision(source);
        TestShadowSpriteTransport(source);
        TestNativeShadowSampler();
        TestNativeWaterSamplers(source);
        eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        eglDestroyContext(display, context);
        eglTerminate(display);
        std::cout << "World sampling: 48 world texture/UV, 120 clamped world Fresnel, 20 Tween Fresnel, 16 grass prelight, 144 grass cloud, 24 world specular cloud, 24 Stadium screen mask/cloud/shadow, 3 Stadium screen contexts, 32 projected RGB, 65536 VDep visibility IDs, 12 VDep sampler, 12 bitmap mip, and 3 coplanar face cases passed\n";
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
