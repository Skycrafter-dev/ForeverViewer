#include "app/viewer/native_gl_shadow_caster.h"
#include "app/viewer/native_shadow_caster_constants.h"
#include "app/viewer/native_shadow_caster_scene.h"

#include <EGL/egl.h>
#include <EGL/eglext.h>

#include <cmath>
#include <cstring>
#include <iostream>
#include <limits>
#include <vector>

namespace {
using namespace foreverviewer;
void Check(bool value, const char *message) { if (!value) throw std::runtime_error(message); }
std::uint32_t Bits(float f) { std::uint32_t bits; std::memcpy(&bits, &f, 4); return bits; }
float Product(float a, float b) { return (b == 0.0f ? 0.0f : a) * (a == 0.0f ? 0.0f : b); }
float Fma(float a, float b, float c) { return std::fma(b == 0.0f ? 0.0f : a, a == 0.0f ? 0.0f : b, c); }
GLuint Texture(GLint internal, GLenum format, GLenum type, int w, int h, const void *data = nullptr) {
    GLuint id = 0; glGenTextures(1, &id); glBindTexture(GL_TEXTURE_2D, id);
    glTexImage2D(GL_TEXTURE_2D, 0, internal, w, h, 0, format, type, data);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    return id;
}

unsigned Arithmetic() {
    const GLuint color = Texture(GL_R32F, GL_RED, GL_FLOAT, 1, 1);
    GLuint fbo = 0; glGenFramebuffers(1, &fbo); glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, color, 0);
    GLuint vao = 0, vbo = 0, feedback = 0;
    glGenVertexArrays(1, &vao); glBindVertexArray(vao);
    glGenBuffers(1, &vbo); glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glEnableVertexAttribArray(0); glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 16, nullptr);
    glGenBuffers(1, &feedback); glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, feedback);
    unsigned checks = 0;
    std::uint32_t random = 0x493812u;
    auto next = [&]() {
        random = random * 1664525u + 1013904223u;
        return float(int(random >> 9) - 4194304) / 65536.0f;
    };
    for (bool alpha : {false, true}) {
        const auto source = NativeShadowCasterVertexShader(alpha);
        const char *text = source.c_str();
        GLuint shader = glCreateShader(GL_VERTEX_SHADER); glShaderSource(shader, 1, &text, nullptr); glCompileShader(shader);
        GLint success = 0; glGetShaderiv(shader, GL_COMPILE_STATUS, &success); Check(success, "Arithmetic shader compile");
        GLuint program = glCreateProgram(); glAttachShader(program, shader);
        const char *varyings[]{"gl_Position", "shadowDepth"};
        glTransformFeedbackVaryings(program, 2, varyings, GL_INTERLEAVED_ATTRIBS); glLinkProgram(program);
        glGetProgramiv(program, GL_LINK_STATUS, &success); Check(success, "Arithmetic shader link"); glUseProgram(program);
        for (unsigned batch = 0; batch < 64; ++batch) {
            std::array<std::array<float, 4>, 5> rows;
            for (auto &row : rows) for (auto &f : row) f = next();
            if (batch % 8 == 0) rows[4][batch % 4] = 0.0f;
            if (batch % 8 == 1) rows[4][batch % 4] = std::numeric_limits<float>::infinity();
            if (batch % 8 == 2) rows[4][batch % 4] = std::numeric_limits<float>::quiet_NaN();
            std::array<std::array<float, 4>, 32> vertices;
            for (auto &p : vertices) { for (auto &f : p) f = next(); p[3] = 1.0f; }
            vertices[0][batch % 3] = 0.0f;
            vertices[1][batch % 3] = -0.0f;
            vertices[2][batch % 3] = std::numeric_limits<float>::infinity();
            vertices[3][batch % 3] = std::numeric_limits<float>::quiet_NaN();
            glBindBuffer(GL_ARRAY_BUFFER, vbo); glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices.data(), GL_STREAM_DRAW);
            glUniform4fv(glGetUniformLocation(program, "nativeVertex"), 5, rows[0].data());
            std::array<std::array<float, 5>, 32> actual{};
            glBindBuffer(GL_TRANSFORM_FEEDBACK_BUFFER, feedback);
            glBufferData(GL_TRANSFORM_FEEDBACK_BUFFER, sizeof(actual), nullptr, GL_STREAM_READ);
            glEnable(GL_RASTERIZER_DISCARD); glBeginTransformFeedback(GL_POINTS);
            glDrawArrays(GL_POINTS, 0, vertices.size()); glEndTransformFeedback(); glDisable(GL_RASTERIZER_DISCARD);
            Check(glGetError() == GL_NO_ERROR, "Arithmetic transform feedback draw");
            glGetBufferSubData(GL_TRANSFORM_FEEDBACK_BUFFER, 0, sizeof(actual), actual.data());
            for (unsigned i = 0; i < vertices.size(); ++i) for (unsigned j = 0; j < 5; ++j) {
                const auto &p = vertices[i], &r = rows[j];
                const float expected = j == 4 ? Fma(p[2], r[2], Fma(p[0], r[0], Fma(p[1], r[1], Product(p[3], r[3]))))
                    : ((Product(p[0], r[0]) + Product(p[1], r[1])) + Product(p[2], r[2])) + Product(p[3], r[3]);
                if (!(std::isnan(expected) ? std::isnan(actual[i][j]) : Bits(expected) == Bits(actual[i][j]))) {
                    std::cerr << "alpha=" << alpha << " batch=" << batch << " vertex=" << i << " row=" << j
                        << " expected=" << std::hex << Bits(expected) << " actual=" << Bits(actual[i][j]) << std::dec << '\n';
                    throw std::runtime_error("Native invariant position or fused Y/X/Z depth arithmetic changed");
                }
                ++checks;
            }
        }
        glUseProgram(0); glDeleteProgram(program); glDeleteShader(shader);
    }
    glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, 0);
    glDeleteBuffers(1, &feedback); glDeleteBuffers(1, &vbo); glDeleteVertexArrays(1, &vao);
    glDeleteFramebuffers(1, &fbo); glDeleteTextures(1, &color);
    return checks;
}

unsigned Draws() {
    const float threshold = 0.2f;
    const std::array<float, 16> alphaData{0,0,0,std::nextafter(threshold,0.0f), 0,0,0,threshold,
        0,0,0,std::numeric_limits<float>::quiet_NaN(), 0,0,0,1};
    const std::array<float, 8> alphaMip{0,0,0,threshold, 0,0,0,0.1f};
    const GLuint alpha = Texture(GL_RGBA32F, GL_RGBA, GL_FLOAT, 4, 1, alphaData.data());
    glTexImage2D(GL_TEXTURE_2D, 1, GL_RGBA32F, 2, 1, 0, GL_RGBA, GL_FLOAT, alphaMip.data());
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 1);
    const std::array<float, 4> slopeData{0.03125f,0.0625f,0.125f,0.25f};
    const std::array<float, 2> slopeMip{0.375f,0.5f};
    const GLuint slope = Texture(GL_R32F, GL_RED, GL_FLOAT, 4, 1, slopeData.data());
    glTexImage2D(GL_TEXTURE_2D, 1, GL_R32F, 2, 1, 0, GL_RED, GL_FLOAT, slopeMip.data());
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 1);
    const GLuint color = Texture(GL_RGBA32F, GL_RGBA, GL_FLOAT, 4, 4);
    const GLuint depth = Texture(GL_DEPTH_COMPONENT32F, GL_DEPTH_COMPONENT, GL_FLOAT, 4, 4);
    GLuint fbo = 0; glGenFramebuffers(1, &fbo); glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, color, 0);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, depth, 0);
    Check(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE, "Caster test framebuffer");
    GLuint vao = 0, vbo = 0, ibo = 0, samplers[2]{};
    glGenVertexArrays(1, &vao); glBindVertexArray(vao); glGenBuffers(1, &vbo); glBindBuffer(GL_ARRAY_BUFFER, vbo);
    const std::array<float, 20> vertices{-10,-10,0.25f,0,0, -2,-2,0.25f,-0.5f,-0.5f,
        4,-2,0.25f,2.5f,-0.5f, -2,4,0.25f,-0.5f,2.5f};
    glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices.data(), GL_STATIC_DRAW);
    glEnableVertexAttribArray(0); glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 20, nullptr);
    glEnableVertexAttribArray(1); glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 20, reinterpret_cast<void *>(12));
    glGenBuffers(1, &ibo); glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ibo);
    glGenSamplers(2, samplers);
    for (auto sampler : samplers) {
        glSamplerParameteri(sampler, GL_TEXTURE_MIN_FILTER, GL_NEAREST_MIPMAP_NEAREST);
        glSamplerParameteri(sampler, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glSamplerParameteri(sampler, GL_TEXTURE_WRAP_S, GL_REPEAT);
        glSamplerParameteri(sampler, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }
    unsigned cases = 0;
    {
        NativeGlShadowCaster backend;
        for (auto mode : {NativeShadowCasterExport::Float32, NativeShadowCasterExport::FusedBiasRtzHalf})
        for (bool sceneSubmission : {false, true})
        for (float slopeScale : {3.0f, 6.0f})
        for (unsigned indexed = 0; indexed < 3; ++indexed) for (bool clip : {false,true})
        for (bool write : {false,true}) for (bool enabled : {false,true}) for (bool alphaTest : {false,true})
        for (bool mip : {false,true}) for (bool biased : {true,false}) for (bool pass : {false,true}) {
            Check(NativeGlShadowCaster::Supported(alphaTest), "Prepared caster capabilities unavailable");
            NativeGlDeferredPrepassGeometry geometry{vao, GL_TRIANGLES, 3,
                indexed == 1 ? GLenum(GL_UNSIGNED_SHORT) : indexed == 2 ? GLenum(GL_UNSIGNED_INT) : 0u,
                indexed == 1 ? 2u : indexed == 2 ? 4u : 1u, indexed ? -2 : 0};
            if (indexed == 1) {
                const std::uint16_t indices[]{65535,3,4,5}; glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(indices), indices, GL_STREAM_DRAW);
            } else if (indexed == 2) {
                const std::uint32_t indices[]{65535,3,4,5}; glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(indices), indices, GL_STREAM_DRAW);
            }
            NativeGlShadowCasterParameters p;
            p.exportMode = mode;
            const NativeVisualTransform::Pose identity{{1,0,0,0,1,0,0,0,1,0,0,0}};
            auto camera = identity;
            NativeWorldObjectVisual visual;
            NativeShadowCasterLight light;
            if (indexed) {
                visual.world = identity;
                (*visual.world)[9] = 1.0f;
                visual.localTransforms.push_back(identity);
                visual.localTransforms.back()[9] = 1.0f;
                camera[9] = -4.0f;
                light = {8u, false, {{1,0,0}}, 2.0f};
            }
            // Both unlocated and retained-tree + deferred-bias paths yield
            // the same identity draw, so the pixel checks cover both joins.
            const auto location = BuildNativeShadowCasterSceneLocation(visual, camera, 0x10000u, light);
            if (!location) throw std::runtime_error("Prepared shadow provider was rejected");
            p.vertex = BuildNativeShadowCasterVertexConstants(
                location->modelView,
                {{1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1}}, {{0,0,0,0.1875f}});
            // Interior and wrapped coordinates must both differ from a lost
            // scale; testing only 1.125 also samples texel zero at scale zero.
            p.slopeCoordinateScale = slopeScale;
            p.slopeTexture = slope; p.slopeSampler = samplers[0]; p.alphaTest = alphaTest;
            p.alphaTexture = alpha; p.alphaSampler = samplers[1];
            for (unsigned slot = 0; slot < 2; ++slot) {
                const float level = (slot ? !mip : mip) ? 1.0f : 0.0f;
                glSamplerParameterf(samplers[slot], GL_TEXTURE_MIN_LOD, level);
                glSamplerParameterf(samplers[slot], GL_TEXTURE_MAX_LOD, level);
            }
            NativeGlDeferredPrepassRaster raster;
            raster.viewport = {0.25f,0.25f,4,4}; raster.cullFace = 0;
            raster.scissor = clip ? std::array<GLint,4>{1,1,2,2} : std::array<GLint,4>{0,0,4,4};
            raster.depthWrite = write; raster.depthFunction = pass ? GL_LESS : GL_GREATER;
            raster.colorMask = enabled ? 15u : 0u;
            const NativeGlShadowCasterBias bias{biased, 1.5f, 256.0f, 0.0f};
            glDisable(GL_SCISSOR_TEST); glDepthMask(GL_TRUE); glColorMask(GL_TRUE,GL_TRUE,GL_TRUE,GL_TRUE);
            const float clear[]{1,1,1,1}, clearDepth = 0.75f;
            glClearBufferfv(GL_COLOR,0,clear); glClearBufferfv(GL_DEPTH,0,&clearDepth);
            glEnable(GL_BLEND); glEnable(GL_DITHER); glEnable(GL_FRAMEBUFFER_SRGB); glEnable(GL_DEPTH_CLAMP);
            glEnable(GL_PRIMITIVE_RESTART); glEnable(GL_PRIMITIVE_RESTART_FIXED_INDEX);
            const bool clamp = epoxy_gl_version() >= 46 || epoxy_has_gl_extension("GL_ARB_polygon_offset_clamp");
            if (clamp) glPolygonOffsetClamp(2.0f, 5.0f, 0.125f);
            if (sceneSubmission) {
                NativeDirectionalShadowCasterPass scene;
                scene.view = camera; scene.projection.flags = light.volumeFlags | 2u;
                scene.projection.activeProjection = {{1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1}};
                scene.projection.cameraDepthPlane = {{0,0,0,0.1875f}};
                scene.lightDirection = light.direction; scene.group = {0,slopeScale / 1.5f,light.extraBias};
                Check(backend.DrawScene(geometry, visual, 0x10000u, scene,
                    {alphaTest,slope,samplers[0],alpha,samplers[1],mode},raster,bias), "Scene resources rejected");
            } else backend.Draw(geometry, p, raster, bias);
            Check(bool(glIsEnabled(GL_POLYGON_OFFSET_FILL)) == biased, "Bias enable leaked between draws");
            if (biased) {
                float factor = 0, units = 0; glGetFloatv(GL_POLYGON_OFFSET_FACTOR,&factor); glGetFloatv(GL_POLYGON_OFFSET_UNITS,&units);
                Check(factor == bias.slope && units == bias.units, "Resolved bias was rescaled by the backend");
                if (clamp) {
                    float value = 1.0f; glGetFloatv(GL_POLYGON_OFFSET_CLAMP, &value);
                    Check(value == 0.0f, "An unrelated nonzero bias clamp leaked into casters");
                }
            }
            std::array<std::array<float,4>,16> pixels;
            std::array<float,16> depths;
            glReadPixels(0,0,4,4,GL_RGBA,GL_FLOAT,pixels.data());
            glReadPixels(0,0,4,4,GL_DEPTH_COMPONENT,GL_FLOAT,depths.data());
            for (unsigned y = 0; y < 4; ++y) for (unsigned x = 0; x < 4; ++x) {
                const bool accepted = pass && (!clip || (x>=1 && x<3 && y>=1 && y<3)) &&
                    (!alphaTest || (!mip ? x < 2 : x != 0));
                const float expected = 0.1875f + (mip ? slopeMip[slopeScale == 3.0f ? 1u : 0u]
                                                                    : slopeData[slopeScale == 3.0f ? 2u : 0u]);
                for (unsigned c = 0; c < 4; ++c)
                    Check(pixels[y*4+x][c] == (accepted && enabled ? (c ? 0.0f : expected) : 1.0f),
                        "Caster depth, mip sampler, alpha threshold, scissor or color mask");
                if (accepted && write && biased) Check(depths[y*4+x] > 0.25f && depths[y*4+x] < 0.75f, "Positive bias lost");
                else Check(depths[y*4+x] == (accepted && write ? 0.25f : 0.75f), "Depth compare/write or unbiased reset");
            }
            ++cases;
        }
        NativeGlDeferredPrepassGeometry invalid;
        bool rejected = false;
        try { backend.Draw(invalid, {}, {}, {}); } catch (const std::invalid_argument &) { rejected = true; }
        Check(rejected, "Unprepared caster accepted");
        NativeGlShadowCasterParameters invalidMode;
        invalidMode.slopeTexture = slope; invalidMode.slopeSampler = samplers[0];
        invalidMode.exportMode = static_cast<NativeShadowCasterExport>(2);
        rejected = false;
        try { backend.Draw({vao,GL_TRIANGLES,3,0,1,0}, invalidMode, {}, {}); }
        catch (const std::invalid_argument &) { rejected = true; }
        Check(rejected, "Unqualified export mode accepted");
        const std::array<float,16> opaque{0,0,0,1,0,0,0,1,0,0,0,1,0,0,0,1};
        glTextureSubImage2D(alpha,0,0,0,4,1,GL_RGBA,GL_FLOAT,opaque.data());
        for (auto sampler : samplers) {
            glSamplerParameterf(sampler,GL_TEXTURE_MIN_LOD,0); glSamplerParameterf(sampler,GL_TEXTURE_MAX_LOD,0);
        }
        for (bool sceneSubmission : {false,true}) for (bool alphaTest : {false,true}) {
            Check(NativeGlShadowCaster::Supported(alphaTest), "Scene caster capabilities unavailable");
            for (auto mode : {NativeShadowCasterExport::Float32, NativeShadowCasterExport::FusedBiasRtzHalf,
                    NativeShadowCasterExport::Float32, NativeShadowCasterExport::FusedBiasRtzHalf}) {
                NativeGlShadowCasterParameters p;
                p.exportMode = mode; p.alphaTest = alphaTest;
                p.vertex[0][0] = p.vertex[1][1] = p.vertex[2][2] = p.vertex[3][3] = 1;
                p.vertex[4][3] = std::nextafter(0.5f,0.0f);
                p.slopeTexture = slope; p.slopeSampler = samplers[0];
                p.alphaTexture = alpha; p.alphaSampler = samplers[1];
                NativeGlDeferredPrepassRaster raster;
                raster.viewport = {0,0,4,4}; raster.scissor = {0,0,4,4}; raster.cullFace = 0;
                raster.depthTest = false; raster.depthWrite = false; raster.colorMask = 15;
                if (sceneSubmission) {
                    NativeDirectionalShadowCasterPass scene;
                    scene.view = {{1,0,0,0,1,0,0,0,1,0,0,0}}; scene.projection.flags = 2;
                    scene.projection.activeProjection = {{1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1}};
                    scene.projection.cameraDepthPlane = {{0,0,0,std::nextafter(0.5f,0.0f)}};
                    Check(backend.DrawScene({vao,GL_TRIANGLES,3,0,1,0},{},0,scene,
                        {alphaTest,slope,samplers[0],alpha,samplers[1],mode},raster,{}), "Scene export mode rejected");
                } else backend.Draw({vao,GL_TRIANGLES,3,0,1,0},p,raster,{});
                float value = 0; glReadPixels(2,2,1,1,GL_RED,GL_FLOAT,&value);
                Check(Bits(value) == (mode == NativeShadowCasterExport::Float32 ? 0x3f080000u : 0x3f07e000u),
                    "Fused half boundary or per-export program cache");
                ++cases;
            }
        }
    }
    glUseProgram(0); glDeleteSamplers(2,samplers); glDeleteBuffers(1,&vbo); glDeleteBuffers(1,&ibo);
    glDeleteVertexArrays(1,&vao); glDeleteFramebuffers(1,&fbo);
    const GLuint textures[]{alpha,slope,color,depth}; glDeleteTextures(4,textures);
    return cases;
}
} // namespace

int main() {
    try {
        EGLDisplay display = eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA,EGL_DEFAULT_DISPLAY,nullptr);
        Check(eglInitialize(display,nullptr,nullptr) && eglBindAPI(EGL_OPENGL_API), "EGL initialization");
        const EGLint attributes[]{EGL_CONTEXT_MAJOR_VERSION,4,EGL_CONTEXT_MINOR_VERSION,5,
            EGL_CONTEXT_OPENGL_PROFILE_MASK,EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT,EGL_NONE};
        EGLContext context = eglCreateContext(display,EGL_NO_CONFIG_KHR,EGL_NO_CONTEXT,attributes);
        Check(context != EGL_NO_CONTEXT && eglMakeCurrent(display,EGL_NO_SURFACE,EGL_NO_SURFACE,context), "EGL context");
        const auto arithmetic = Arithmetic(), draws = Draws();
        Check(glGetError() == GL_NO_ERROR, "Caster test GL error");
        eglMakeCurrent(display,EGL_NO_SURFACE,EGL_NO_SURFACE,EGL_NO_CONTEXT);
        eglDestroyContext(display,context); eglTerminate(display);
        std::cout << arithmetic << " exact arithmetic checks; " << draws << " prepared caster cases.\n";
        return 0;
    } catch (const std::exception &error) { std::cerr << error.what() << '\n'; return 1; }
}
