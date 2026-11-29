#include "app/viewer/authored_shader_pipeline.h"
#include "app/viewer/authored_shader_gpu.h"
#include "app/viewer/authored_world_pass.h"
#include "app/viewer/native_shader_uv.h"
#include "app/viewer/native_world_resources.h"
#include "app/viewer/native_world_fixed_state.h"
#include "app/viewer/native_world_shader_constants.h"
#include "engine/rendering/plug_shader.h"
#include "engine/rendering/plug_visual.h"
#include "engine/rendering/plug_material_custom_parameters.h"
#include "engine/rendering/world_shader_sampler_cache.h"
#include "format/materials/shader_pass_archive_codec.h"
#include "engine/core/classic_buffer.h"
#include "engine/resources/system_fid_file.h"
#include "engine/resources/system_fids.h"
#include "engine/resources/system_manager_file.h"
#include "format/archive/system_archive_nod.h"
#include "format/archive/asset_type_archive_codec.h"
#include "format/pack/installed/installed_pack_fid_source.h"
#include "format/pack/installed/plug_file_pack.h"
#include <EGL/egl.h>
#include <EGL/eglext.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <fstream>
#include <sstream>
#include <set>
#include <stdexcept>

namespace {
using namespace foreverviewer;

void Check(bool value, const char *message) {
    if (!value) throw std::runtime_error(message);
}

GLint Get(GLenum name) {
    GLint value = 0;
    glGetIntegerv(name, &value);
    return value;
}

struct Context {
    EGLDisplay display = EGL_NO_DISPLAY;
    EGLContext context = EGL_NO_CONTEXT;
    Context() {
        display = eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
        Check(eglInitialize(display, nullptr, nullptr) && eglBindAPI(EGL_OPENGL_API), "EGL initialization failed");
        const EGLint attributes[]{EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 3,
            EGL_CONTEXT_OPENGL_PROFILE_MASK, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT, EGL_NONE};
        context = eglCreateContext(display, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, attributes);
        Check(context != EGL_NO_CONTEXT && eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context),
                "Headless GL3.3 context failed");
    }
    ~Context() {
        eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        eglDestroyContext(display, context);
        eglTerminate(display);
    }
};

AuthoredShaderSource Source(bool pixel, std::string text) {
    AuthoredShaderSource source;
    source.stage = pixel ? AuthoredShaderStage::Pixel : AuthoredShaderStage::Vertex;
    source.name = pixel ? "control.PHlsl.Txt" : "control.VHlsl.Txt";
    source.entryPoint = pixel ? "psMain" : "vsMain";
    source.profile = pixel ? "ps_3_0" : "vs_3_0";
    source.text = std::move(text);
    return source;
}

CompiledAuthoredShaderPair Compile(const AuthoredShaderSource &vertex, const AuthoredShaderSource &pixel) {
    std::string error;
    auto result = CompileAuthoredShaderPair(vertex, pixel, &error);
    if (!result) throw std::runtime_error(error);
    Check(error.empty(), "Successful compilation retained an error");
    return std::move(*result);
}

std::unique_ptr<AuthoredShaderPipeline> Create(CompiledAuthoredShaderPair shaders) {
    std::string error;
    auto result = AuthoredShaderPipeline::Create(std::move(shaders), &error);
    if (!result) throw std::runtime_error(error);
    Check(error.empty(), "Successful pipeline creation retained an error");
    return result;
}

struct Target {
    GLuint vao = 0, vertices = 0, framebuffer = 0, color = 0;
    Target() {
        glGenVertexArrays(1, &vao);
        glBindVertexArray(vao);
        glGenBuffers(1, &vertices);
        glBindBuffer(GL_ARRAY_BUFFER, vertices);
        constexpr std::array<float, 12> triangle{-1, -1, 0, 1, 3, -1, 0, 1, -1, 3, 0, 1};
        glBufferData(GL_ARRAY_BUFFER, sizeof(triangle), triangle.data(), GL_STATIC_DRAW);
        glGenFramebuffers(1, &framebuffer);
        glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
        glGenRenderbuffers(1, &color);
        glBindRenderbuffer(GL_RENDERBUFFER, color);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA32F, 8, 8);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, color);
        Check(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE, "Incomplete target");
        glViewport(0, 0, 8, 8);
        glDisable(GL_DITHER);
        glDisable(GL_MULTISAMPLE);
        glDisable(GL_FRAMEBUFFER_SRGB);
        glClampColor(GL_CLAMP_READ_COLOR, GL_FALSE);
    }
    ~Target() {
        glDeleteRenderbuffers(1, &color);
        glDeleteFramebuffers(1, &framebuffer);
        glDeleteBuffers(1, &vertices);
        glDeleteVertexArrays(1, &vao);
    }
    void Geometry(const CompiledAuthoredShaderPair &pair) const {
        glBindVertexArray(vao);
        glBindBuffer(GL_ARRAY_BUFFER, vertices);
        for (GLuint location = 0; location < 16; ++location) glDisableVertexAttribArray(location);
        for (const auto &input : pair.vertex.inputs) {
            if (input.name == "POSITION") {
                glEnableVertexAttribArray(input.location);
                glVertexAttribPointer(input.location, 4, GL_FLOAT, GL_FALSE, 16, nullptr);
            } else {
                Check(input.name == "TEXCOORD" && input.index == 0, "Unexpected control input");
                glVertexAttrib4f(input.location, 0.25f, 0.5f, 0.0f, 1.0f);
            }
        }
    }
    void Draw(const std::array<float, 4> &expected) const {
        constexpr std::array<float, 4> clear{-12345.5f, -12345.5f, -12345.5f, -12345.5f};
        glClearBufferfv(GL_COLOR, 0, clear.data());
        glDrawArrays(GL_TRIANGLES, 0, 3);
        std::array<std::array<float, 4>, 64> pixels{};
        glReadPixels(0, 0, 8, 8, GL_RGBA, GL_FLOAT, pixels.data());
        Check(glGetError() == GL_NO_ERROR, "OpenGL draw error");
        for (const auto &pixel : pixels) {
            if (std::memcmp(pixel.data(), expected.data(), sizeof(expected)) != 0) {
                std::cerr << "Actual " << pixel[0] << ' ' << pixel[1] << ' ' << pixel[2] << ' ' << pixel[3]
                          << "; expected " << expected[0] << ' ' << expected[1] << ' ' << expected[2] << ' ' << expected[3] << '\n';
                throw std::runtime_error("GPU arithmetic or coverage mismatch");
            }
        }
    }
};

struct BindingSnapshot {
    struct Buffer { GLint object = 0; GLint64 offset = 0, bytes = 0; };
    std::array<Buffer, 6> buffers{};
    std::array<GLint, 4> globals{};
    std::array<std::array<GLint, 2>, 20> textures{};
    BindingSnapshot() {
        globals = {Get(GL_CURRENT_PROGRAM), Get(GL_PROGRAM_PIPELINE_BINDING),
            Get(GL_UNIFORM_BUFFER_BINDING), Get(GL_ACTIVE_TEXTURE)};
        for (unsigned index = 0; index < buffers.size(); ++index) {
            glGetIntegeri_v(GL_UNIFORM_BUFFER_BINDING, index, &buffers[index].object);
            glGetInteger64i_v(GL_UNIFORM_BUFFER_START, index, &buffers[index].offset);
            glGetInteger64i_v(GL_UNIFORM_BUFFER_SIZE, index, &buffers[index].bytes);
        }
        for (unsigned index = 0; index < textures.size(); ++index) {
            glActiveTexture(GL_TEXTURE0 + index);
            glGetIntegerv(GL_TEXTURE_BINDING_2D, &textures[index][0]);
            glGetIntegeri_v(GL_SAMPLER_BINDING, index, &textures[index][1]);
        }
        glActiveTexture(globals[3]);
    }
    void Verify() const {
        const BindingSnapshot actual;
        Check(globals == actual.globals && textures == actual.textures, "Program/texture state not restored");
        for (unsigned index = 0; index < buffers.size(); ++index)
            Check(buffers[index].object == actual.buffers[index].object &&
                    buffers[index].offset == actual.buffers[index].offset &&
                    buffers[index].bytes == actual.buffers[index].bytes, "Uniform buffer range not restored");
        Check(glGetError() == GL_NO_ERROR, "OpenGL binding error");
    }
};

struct PreviousBindings {
    GLuint program = 0, pipeline = 0, buffer = 0, texture = 0, sampler = 0;
    PreviousBindings() {
        const char *source = "#version 330 core\nvoid main(){gl_Position=vec4(0,0,0,1);}";
        program = glCreateShaderProgramv(GL_VERTEX_SHADER, 1, &source);
        GLint linked = GL_FALSE;
        glGetProgramiv(program, GL_LINK_STATUS, &linked);
        Check(linked == GL_TRUE, "Previous program creation failed");
        glUseProgram(program);
        glGenProgramPipelines(1, &pipeline);
        glBindProgramPipeline(pipeline);
        glGenBuffers(1, &buffer);
        glBindBuffer(GL_UNIFORM_BUFFER, buffer);
        const GLint alignment = Get(GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT);
        glBufferData(GL_UNIFORM_BUFFER, alignment + 4096, nullptr, GL_STREAM_DRAW);
        for (unsigned binding = 0; binding < 6; ++binding)
            glBindBufferRange(GL_UNIFORM_BUFFER, binding, buffer, alignment, 2048);
        glGenTextures(1, &texture);
        glGenSamplers(1, &sampler);
        for (unsigned unit = 0; unit < 20; ++unit) {
            glActiveTexture(GL_TEXTURE0 + unit);
            glBindTexture(GL_TEXTURE_2D, texture);
            glBindSampler(unit, sampler);
        }
        glActiveTexture(GL_TEXTURE7);
    }
    ~PreviousBindings() {
        glUseProgram(0);
        glBindProgramPipeline(0);
        glDeleteProgram(program);
        glDeleteProgramPipelines(1, &pipeline);
        glDeleteBuffers(1, &buffer);
        glDeleteTextures(1, &texture);
        glDeleteSamplers(1, &sampler);
    }
};

void TestBooleanAndBanks(Target &target) {
    const auto vertex = Source(false, R"hlsl(
const bool Enabled : register(b0);
float4 VertexValue : register(c0);
struct Result { float4 position:POSITION; float3 value:TEXCOORD5; };
vs_3_0 Result vsMain(float4 position:POSITION, float2 uv:TEXCOORD0) {
    Result result;
    result.position = position;
    if (Enabled) result.value.xy = uv * 3;
    else result.value.xy = uv;
    result.value.xy += VertexValue.xy;
    result.value.z = VertexValue.z;
    return result;
})hlsl");
    const auto pixel = Source(true, R"hlsl(
float4 PixelValue : register(c0);
ps_3_0 float4 psMain(float3 value:TEXCOORD5):COLOR0 {
    return float4(value, 1) * PixelValue;
})hlsl");
    const BindingSnapshot before;
    auto compiled = Compile(vertex, pixel);
    auto invalid = compiled;
    Check(!invalid.vertex.uniformBlocks.empty(), "Control constant block missing");
    invalid.vertex.uniformBlocks.front().bytes += 16;
    std::string error;
    Check(!AuthoredShaderPipeline::Create(std::move(invalid), &error) && !error.empty(),
            "Incorrect constant bank extent accepted");
    before.Verify();
    auto pipeline = Create(std::move(compiled));
    before.Verify();
    target.Geometry(pipeline->Shaders());
    AuthoredShaderConstantValues vs, ps;
    vs.floating[0] = {0.125f, 0.25f, 0.5f, 0.0f};
    ps.floating[0] = {2, 4, 8, 16};
    Check(!pipeline->Bind({}, {&ps, {}}, &error) && !error.empty(), "Missing constants accepted");
    before.Verify();
    for (const auto enabled : {0u, 1u, 0xffffffffu, 0u}) {
        vs.boolean[0][0] = enabled;
        auto scope = pipeline->Bind({&vs, {}}, {&ps, {}}, &error);
        if (!scope) throw std::runtime_error(error);
        const BindingSnapshot bound;
        Check(!pipeline->Bind({&vs, {}}, {&ps, {}}, &error) && error.find("active draw scope") != std::string::npos,
                "Nested binding overwrote active constants");
        bound.Verify();
        target.Draw(enabled ? std::array<float, 4>{1.75f, 7, 4, 16} : std::array<float, 4>{0.75f, 3, 4, 16});
        scope.reset();
        before.Verify();
    }
    auto scope = pipeline->Bind({&vs, {}}, {&ps, {}}, &error);
    Check(bool(scope), "Final scope binding failed");
    pipeline.reset();
    target.Draw({0.75f, 3, 4, 16});
    scope.reset();
    before.Verify();
}

void TestTexturesAndFailures(Target &target) {
    const auto vertex = Source(false, R"hlsl(
struct Result { float4 position:POSITION; float2 uv:TEXCOORD2; };
vs_3_0 Result vsMain(float4 position:POSITION, float2 uv:TEXCOORD0) {
    Result result; result.position = position; result.uv = uv; return result;
})hlsl");
    const auto pixel = Source(true, R"hlsl(
sampler2D MapDiffuse : register(s3);
ps_3_0 float4 psMain(float2 uv:TEXCOORD2):COLOR0 {return tex2D(MapDiffuse, uv);}
)hlsl");
    auto compiled = Compile(vertex, pixel);
    auto invalid = compiled;
    invalid.pixel.glsl = "#version 330 core\nINVALID";
    std::string error;
    const BindingSnapshot initial;
    Check(!AuthoredShaderPipeline::Create(std::move(invalid), &error) && !error.empty(), "Invalid GLSL accepted");
    initial.Verify();
    auto pipeline = Create(std::move(compiled));
    initial.Verify();
    target.Geometry(pipeline->Shaders());
    GLuint texture = 0, sampler = 0;
    glGenTextures(1, &texture);
    glActiveTexture(GL_TEXTURE7);
    glBindTexture(GL_TEXTURE_2D, texture);
    constexpr std::array<float, 4> texel{0.125f, 0.25f, 0.5f, 1.0f};
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, 1, 1, 0, GL_RGBA, GL_FLOAT, texel.data());
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glGenSamplers(1, &sampler);
    glSamplerParameteri(sampler, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glSamplerParameteri(sampler, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    GLuint wrongTarget = 0;
    glGenTextures(1, &wrongTarget);
    glBindTexture(GL_TEXTURE_CUBE_MAP, wrongTarget);
    const BindingSnapshot before;
    for (const auto &bindings : std::vector<std::vector<AuthoredShaderTextureBinding>>{
            {}, {{2, texture, sampler}}, {{3, 0, sampler}}, {{3, wrongTarget, sampler}},
            {{3, texture, sampler}, {3, texture, sampler}}}) {
        Check(!pipeline->Bind({}, {nullptr, bindings}, &error) && !error.empty(), "Invalid texture bindings accepted");
        before.Verify();
    }
    for (const auto samplerObject : {sampler, 0u}) {
        auto scope = pipeline->Bind({}, {nullptr, {{3, texture, samplerObject}}}, &error);
        if (!scope) throw std::runtime_error(error);
        target.Draw(texel);
        scope.reset();
        before.Verify();
    }
    glDeleteSamplers(1, &sampler);
    glDeleteTextures(1, &texture);
    glDeleteTextures(1, &wrongTarget);
}

void TestNativeBindings(Target &target) {
    const auto vertex = Source(false, R"hlsl(
float4x4 GbxVisualPrCamera : register(c9);
float4 GbxLightDirRgb1 : register(c2);
bool GbxV2Fog_Enable : register(b14);
struct Result { float4 position:POSITION; float4 value:TEXCOORD1; float2 uv:TEXCOORD2; };
vs_3_0 Result vsMain(float4 position:POSITION, float2 uv:TEXCOORD0) {
    Result result;
    result.position = mul(position, GbxVisualPrCamera);
    result.value = GbxLightDirRgb1;
    if (GbxV2Fog_Enable) result.value *= 2;
    result.uv = uv;
    return result;
})hlsl");
    const auto pixel = Source(true, R"hlsl(
sampler2D MapDiffuse : register(s3);
uniform float4 InvComp3Tint : register(c7) = float4(2,4,8,16);
ps_3_0 float4 psMain(float4 value:TEXCOORD1, float2 uv:TEXCOORD2):COLOR0 {
    return value * tex2D(MapDiffuse, uv) * InvComp3Tint;
})hlsl");
    auto compiled = Compile(vertex, pixel);
    std::string error;
    const auto vs = BuildNativeAuthoredBindings(compiled.vertex.constants, AuthoredShaderStage::Vertex, &error);
    const auto ps = BuildNativeAuthoredBindings(compiled.pixel.constants, AuthoredShaderStage::Pixel, &error);
    Check(vs && ps && vs->fixed.size() == 1 && ps->parameters.size() == 1, "Native control layout missing");
    auto pipeline = Create(std::move(compiled));
    target.Geometry(pipeline->Shaders());
    GLuint texture = 0;
    glGenTextures(1, &texture);
    glActiveTexture(GL_TEXTURE7);
    glBindTexture(GL_TEXTURE_2D, texture);
    const std::array<float, 4> texel{0.5f, 0.25f, 0.125f, 0.0625f};
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, 1, 1, 0, GL_RGBA, GL_FLOAT, texel.data());
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    const BindingSnapshot before;
    bool enabled = false, overrideTint = false, omitLight = false;
    NativeAuthoredStageResources vertexResources, pixelResources;
    vertexResources.value = [&](const auto &request, NativeAuthoredWords *destination, std::size_t count) {
        if (request.name == "VisualPrCamera") {
            Check(count == 4 && request.usage == 0, "Native matrix request changed");
            for (unsigned i = 0; i < 4; ++i) { destination[i].fill(0); destination[i][i] = 0x3f800000u; }
        } else if (request.name == "LightDirRgb" && !omitLight) {
            Check(count == 1 && request.usage == 1, "Native light usage changed");
            destination[0] = {0x3e000000u, 0x3e800000u, 0x3f000000u, 0x3f800000u};
        } else if (request.name == "V2Fog_Enable") {
            Check(count == 1 && request.bank == AuthoredConstantBank::Boolean, "Native keeper bank changed");
            destination[0] = {enabled ? 1u : 0u, 0, 0, 0};
        } else return false;
        return true;
    };
    pixelResources.value = [&](const auto &request, NativeAuthoredWords *destination, std::size_t count) {
        Check(request.name == "Tint" && request.parameter && request.parameter->components == 3 &&
                request.parameter->valueKind == 2 && count == 1, "Native custom request changed");
        if (!overrideTint) return false;
        destination[0] = {0x40800000u, 0x41000000u, 0x41800000u, 0x42000000u};
        return true;
    };
    pixelResources.texture = [&](const auto &sampler) -> std::optional<AuthoredShaderTextureBinding> {
        if (sampler.name != "Diffuse" || sampler.dimension != 1) return {};
        return AuthoredShaderTextureBinding{15, texture, 0};
    };
    Check(!pipeline->BindNative(*vs, {}, *ps, pixelResources, &error), "Missing native values accepted");
    before.Verify();
    Check(!pipeline->BindNative(*vs, vertexResources, *ps, {}, &error), "Missing native texture accepted");
    before.Verify();
    omitLight = true;
    Check(!pipeline->BindNative(*vs, vertexResources, *ps, pixelResources, &error), "Partial native values accepted");
    before.Verify();
    omitLight = false;
    for (unsigned seed = 0; seed < 4; ++seed) {
        enabled = (seed & 1) != 0;
        overrideTint = (seed & 2) != 0;
        auto scope = pipeline->BindNative(*vs, vertexResources, *ps, pixelResources, &error);
        if (!scope) throw std::runtime_error(error);
        const BindingSnapshot active;
        Check(!pipeline->BindNative(*vs, vertexResources, *ps, pixelResources, &error), "Nested native bind accepted");
        active.Verify();
        const float factor = (enabled ? 2.0f : 1.0f) * (overrideTint ? 2.0f : 1.0f);
        target.Draw({0.125f * factor, 0.25f * factor, 0.5f * factor, factor});
        scope.reset();
        before.Verify();
    }
    glDeleteTextures(1, &texture);
}

void TestBooleanValues(Target &target) {
    const auto vertex = Source(false, R"hlsl(
const bool First : register(b3);
const bool Second : register(b15);
struct Result { float4 position:POSITION; float4 value:TEXCOORD0; };
vs_3_0 Result vsMain(float4 position:POSITION) {
    Result result;
    result.position = position;
    result.value = float4(First, Second, First ? 2 : -2, Second ? 4 : -4);
    return result;
})hlsl");
    const auto pixel = Source(true,
            "ps_3_0 float4 psMain(float4 value:TEXCOORD0):COLOR0{return value;}");
    auto pipeline = Create(Compile(vertex, pixel));
    target.Geometry(pipeline->Shaders());
    const BindingSnapshot before;
    AuthoredShaderConstantValues constants;
    std::string error;
    for (const auto first : {0u, 1u, 2u, 0xffffffffu}) {
        for (const auto second : {0u, 1u, 2u, 0xffffffffu}) {
            constants.boolean[3][0] = first;
            constants.boolean[15][0] = second;
            auto scope = pipeline->Bind({&constants, {}}, {}, &error);
            if (!scope) throw std::runtime_error(error);
            target.Draw({first ? 1.0f : 0.0f, second ? 1.0f : 0.0f,
                    first ? 2.0f : -2.0f, second ? 4.0f : -4.0f});
            scope.reset();
            before.Verify();
        }
    }
}
void TestLegacyArithmetic(Target &target) {
    struct Case {
        const char *name, *hlsl, *glsl;
        const char *packing = "column_major", *matrixType = "float4x4";
        bool varying = false;
        const char *body = "";
        unsigned maxUlp = 4;
    };
    // These operation trees are original D3DX 9.12 compiler controls, not
    // fitted scene colors. Partial NRM and scalar/vector POW are distinct.
    const std::array<Case, 54> cases{{
        {"normalize-scalar", "normalize(v.x).xxxx", "return vec4(float(v.x>0)-float(v.x<0));"},
        {"normalize-full", "float4(normalize(v.xyz),1)", "float q=dot(v.xyz,v.xyz);return vec4(FULL_NORMAL,1);"},
        {"normalize-partial", "normalize(v.xyz).zzzz", "float q=dot(v.xyz,v.xyz);return vec4(inversesqrt(q)*v.z);"},
        {"power-zero", "pow(v.x,0).xxxx", "return vec4(1);"},
        {"power-three", "pow(v.x,3).xxxx", "precise float q=v.x*v.x;return vec4(q*v.x);"},
        {"power-four", "pow(v.x,4).xxxx", "precise float q=v.x*v.x;return vec4(q*q);"},
        {"power-six", "pow(v.x,6).xxxx", "precise float q=v.x*v.x;precise float r=q*q;return vec4(q*r);"},
        {"power-eight", "pow(v.x,8).xxxx", "precise float q=v.x*v.x;precise float r=q*q;return vec4(r*r);"},
        {"power-sixteen", "pow(v.x,16).xxxx", "POWER_SIXTEEN"},
        {"power-variable", "pow(v.x,v.y).xxxx", "POWER_VARIABLE"},
        {"power-vector", "pow(v,float4(2,3,4,5))", "return exp2(log2(v)*vec4(2,3,4,5));"},
        {"mad-half-cast", "float4(v.yzw-half(v.x)*half3(v.xyz),1)", "return vec4(fma(vec3(-v.x),v.xyz,v.yzw),1);"},
        {"matrix-left-column", "mul(v,M)", "return vec4(dot(v,c[4]),dot(v,c[5]),dot(v,c[6]),dot(v,c[7]));"},
        {"matrix-left-row", "mul(v,M)", "precise vec4 q=v.y*c[5];q=fma(vec4(v.x),c[4],q);q=fma(vec4(v.z),c[6],q);return fma(vec4(v.w),c[7],q);", "row_major"},
        {"matrix-right-column", "mul(M,v)", "precise vec4 q=v.y*c[5];q=fma(vec4(v.x),c[4],q);q=fma(vec4(v.z),c[6],q);return fma(vec4(v.w),c[7],q);"},
        {"matrix-right-row", "mul(M,v)", "return vec4(dot(v,c[4]),dot(v,c[5]),dot(v,c[6]),dot(v,c[7]));", "row_major"},
        {"normalize-shared-length", "float4(normalize(v.xyz),dot(v.xyz,v.xyz))", "float q=dot(v.xyz,v.xyz);return vec4(inversesqrt(q)*v.xyz,q);"},
        {"normalize-half-shared-length", "float4(normalize(half3(v.xyz)),dot(half3(v.xyz),half3(v.xyz)))", "float q=dot(v.xyz,v.xyz);return vec4(inversesqrt(q)*v.xyz,q);"},
        {"matrix-half-left-column", "mul(half4(v),M)", "return vec4(dot(v,c[4]),dot(v,c[5]),dot(v,c[6]),dot(v,c[7]));", "column_major", "half4x4"},
        {"matrix-half-left-row", "mul(half4(v),M)", "precise vec4 q=v.y*c[5];q=fma(vec4(v.x),c[4],q);q=fma(vec4(v.z),c[6],q);return fma(vec4(v.w),c[7],q);", "row_major", "half4x4"},
        {"matrix-half-right-column", "mul(M,half4(v))", "precise vec4 q=v.y*c[5];q=fma(vec4(v.x),c[4],q);q=fma(vec4(v.z),c[6],q);return fma(vec4(v.w),c[7],q);", "column_major", "half4x4"},
        {"matrix-half-right-row", "mul(M,half4(v))", "return vec4(dot(v,c[4]),dot(v,c[5]),dot(v,c[6]),dot(v,c[7]));", "row_major", "half4x4"},
        {"matrix-truncated", "mul(v.xyz,M)", "return vec4(dot(v.xyz,c[4].xyz),dot(v.xyz,c[5].xyz),dot(v.xyz,c[6].xyz),dot(v.xyz,c[7].xyz));"},
        {"matrix-half-truncated", "mul(half3(v.xyz),M)", "return vec4(dot(v.xyz,c[4].xyz),dot(v.xyz,c[5].xyz),dot(v.xyz,c[6].xyz),dot(v.xyz,c[7].xyz));", "column_major", "half4x4"},
        {"scale-add", "v*float4(1.27389,-0.8975,0.137,-1.987)*0.5+Endpoint", "return fma(v,vec4(0.636945009,-0.448749989,0.0684999973,-0.993499994),c[1]);"},
        {"scale-half-add", "half4(v)*half4(1.27389,-0.8975,0.137,-1.987)*0.5+half4(Endpoint)", "return fma(v,vec4(0.636945009,-0.448749989,0.0684999973,-0.993499994),c[1]);"},
        {"scale-subtract", "Endpoint-v*float4(1.27389,-0.8975,0.137,-1.987)*0.5", "return fma(-v,vec4(0.636945009,-0.448749989,0.0684999973,-0.993499994),c[1]);"},
        {"literal-product", "v*float4(1.27389,-0.8975,0.137,-1.987)*1.2345+Endpoint", "return fma(v,vec4(1.57261717,-1.1079638,0.169126496,-2.45295143),c[1]);"},
        {"literal-float-suffix", "v*float4(1.27389f,-0.8975f,0.137f,-1.987f)*1.2345f+Endpoint", "return fma(v,vec4(1.57261717,-1.1079638,0.169126496,-2.45295143),c[1]);"},
        {"literal-half-suffix", "half4(v)*half4(1.27389h,-0.8975h,0.137h,-1.987h)*1.2345h+half4(Endpoint)", "return fma(v,vec4(1.57261717,-1.1079638,0.169126496,-2.45295143),c[1]);"},
        {"literal-division", "v*((1.0/(6+1))*3)+Endpoint", "return fma(v,vec4(0.428571433),c[1]);"},
        {"literal-addition", "v*((1.27389+0.137)*1.2345)+Endpoint", "return fma(v,vec4(1.74174368),c[1]);"},
        {"literal-subtraction", "v*((1.27389-0.137)*1.2345)+Endpoint", "return fma(v,vec4(1.40349066),c[1]);"},
        {"mad-shared-left", "float4(p+q,dot(p,p))", "precise vec3 p=v.xyz*c[1].xyz;return vec4(fma(v.yzw,c[2].xyz,p),dot(p,p));", "column_major", "float4x4", false, "float3 p=v.xyz*Endpoint.xyz;float3 q=v.yzw*Second.xyz;"},
        {"mad-shared-right", "float4(p+q,dot(q,q))", "precise vec3 q=v.yzw*c[2].xyz;return vec4(fma(v.xyz,c[1].xyz,q),dot(q,q));", "column_major", "float4x4", false, "float3 p=v.xyz*Endpoint.xyz;float3 q=v.yzw*Second.xyz;"},
        {"mad-shared-both", "float4(p+q,dot(p,q))", "precise vec3 p=v.xyz*c[1].xyz;precise vec3 q=v.yzw*c[2].xyz;return vec4(fma(v.xyz,c[1].xyz,q),dot(p,q));", "column_major", "float4x4", false, "float3 p=v.xyz*Endpoint.xyz;float3 q=v.yzw*Second.xyz;"},
        {"mad-unshared", "float4(p+q,1)", "precise vec3 q=v.yzw*c[2].xyz;return vec4(fma(v.xyz,c[1].xyz,q),1);", "column_major", "float4x4", false, "float3 p=v.xyz*Endpoint.xyz;float3 q=v.yzw*Second.xyz;"},
        {"cancel-left", "v+(Endpoint-v)", "return c[1];"},
        {"cancel-right", "(Endpoint-v)+v", "return c[1];"},
        {"cancel-subtract", "v-(v-Endpoint)", "precise vec4 q=v-c[1];return v-q;"},
        {"lerp-input-uniform", "lerp(v,Endpoint,v.w)", "INTERPOLATE", "column_major", "float4x4", true},
        {"lerp-two-uniforms", "lerp(v,Endpoint,v.w)", "INTERPOLATE"},
        {"dynamic-scale-right", "v*(Endpoint*1.25)", "precise vec4 p=v*c[1];return p*1.25;", "column_major", "float4x4", false, "", 0},
        {"dynamic-scale-middle", "(v*1.25)*Endpoint", "precise vec4 p=v*c[1];return p*1.25;", "column_major", "float4x4", false, "", 0},
        {"dynamic-scale-left", "(v*Endpoint)*1.25", "precise vec4 p=v*c[1];return p*1.25;", "column_major", "float4x4", false, "", 0},
        {"dynamic-scale-half", "half4(v)*(half4(Endpoint)*1.25)", "precise vec4 p=v*c[1];return p*1.25;", "column_major", "float4x4", false, "", 0},
        {"dynamic-scale-decimal", "v*(Endpoint*1.2345)", "precise vec4 p=v*c[1];return p*1.2345;", "column_major", "float4x4", false, "", 0},
        {"dynamic-scale-shared", "float4(p*v.x,p,0,1)", "precise float p=c[1].x*1.25;return vec4(p*v.x,p,0,1);", "column_major", "float4x4", false, "float p=Endpoint.x*1.25;", 0},
        {"repeated-product-double", "p+p", "precise vec4 p=v*c[1];return p+p;", "column_major", "float4x4", false, "float4 p=v*Endpoint;", 0},
        {"repeated-product-average", "(p+p)*0.5", "return v*c[1];", "column_major", "float4x4", false, "float4 p=v*Endpoint;", 0},
        {"repeated-product-scale", "(p+p)*1.25", "precise vec4 p=v*c[1];return p*2.5;", "column_major", "float4x4", false, "float4 p=v*Endpoint;", 0},
        {"repeated-half-double", "p+p", "precise vec4 p=v*c[1];return p+p;", "column_major", "float4x4", false, "half4 p=half4(v)*half4(Endpoint);", 0},
        {"repeated-half-average", "(p+p)*0.5", "return v*c[1];", "column_major", "float4x4", false, "half4 p=half4(v)*half4(Endpoint);", 0},
        {"repeated-half-scale", "(p+p)*1.25", "precise vec4 p=v*c[1];return p*2.5;", "column_major", "float4x4", false, "half4 p=half4(v)*half4(Endpoint);", 0},
    }};
    std::size_t checked = 0;
    for (const auto *profile : {"vs_1_1", "vs_2_0", "vs_3_0", "ps_2_0", "ps_3_0"}) {
        const bool pixelStage = profile[0] == 'p';
        const unsigned model = unsigned(profile[3] - '0');
        for (const auto &control : cases) {
            auto vertex = Source(false, "float4 vsMain(float4 p:POSITION):POSITION{return p;}");
            auto pixel = Source(true, "float4 psMain(float4 value:TEXCOORD0):COLOR0{return value;}");
            auto &source = pixelStage ? pixel : vertex;
            source.profile = profile;
            source.text = "float4 Value:register(c0);float4 Endpoint:register(c1);float4 Second:register(c2);" +
                    std::string(control.packing) + " " + control.matrixType + " M:register(c4);";
            if (pixelStage) {
                if (control.varying) {
                    vertex.text = "float4 Value:register(c0);struct Result{float4 position:POSITION;float4 value:TEXCOORD0;};"
                            "Result vsMain(float4 p:POSITION){Result r;r.position=p;r.value=Value;return r;}";
                    source.text += "float4 psMain(float4 v:TEXCOORD0):COLOR0{";
                } else {
                    source.text += "float4 psMain():COLOR0{float4 v=Value;";
                }
                source.text += std::string(control.body) + "return " + control.hlsl + ";}";
            } else {
                source.text += "struct Result{float4 position:POSITION;float4 value:TEXCOORD0;};"
                        "Result vsMain(float4 position:POSITION){Result r;r.position=position;float4 v=Value;" +
                        std::string(control.body) + "r.value=" +
                        std::string(control.hlsl) + ";return r;}";
            }
            auto compiled = Compile(vertex, pixel);
            auto reference = compiled;
            auto &stage = pixelStage ? reference.pixel : reference.vertex;
            std::string equation = control.glsl;
            const auto substitute = [&](const char *token, const std::string &value) {
                const auto start = equation.find(token);
                if (start != std::string::npos) equation.replace(start, std::strlen(token), value);
            };
            substitute("FULL_NORMAL", model == 2 ? "(q==0?vec3(0):inversesqrt(q)*v.xyz)" : "inversesqrt(q)*v.xyz");
            substitute("POWER_SIXTEEN", model == 1 ?
                    "precise float q=v.x*v.x;precise float r=q*q;precise float s=r*r;return vec4(s*s);" :
                    "return vec4(exp2(log2(abs(v.x))*16.0));");
            substitute("POWER_VARIABLE", model == 1 ? "return vec4(exp2(log2(v.x)*v.y));" :
                    "float b=abs(v.x);float l=v.y==0?b:log2(b);return vec4(exp2(l*v.y));");
            substitute("INTERPOLATE", pixelStage && model == 2 && control.varying
                    ? "return fma(vec4(v.w),c[1],fma(vec4(-v.w),v,v));"
                    : "precise vec4 q=c[1]-v;return fma(vec4(v.w),q,v);");
            const auto result = equation.find("return ");
            Check(result != std::string::npos && equation.find("return ", result + 7) == std::string::npos,
                    "Arithmetic reference must have one result");
            equation.replace(result, 7, "precise vec4 result=");
            equation += "return result;";
            stage.glsl = "#version 330\n#extension GL_ARB_gpu_shader5 : require\n"
                    "#extension GL_ARB_separate_shader_objects : require\n"
                    "layout(std140) uniform ReferenceConstants{vec4 c[8];};\n"
                    "vec4 evaluate(){vec4 v=c[0];" + equation + "}\n";
            if (pixelStage) {
                stage.glsl += "layout(location=0) out vec4 color;void main(){color=evaluate();}\n";
            } else {
                const auto &inputs = compiled.vertex.inputs;
                const auto position = std::find_if(inputs.begin(), inputs.end(), [](const auto &input) { return input.name == "POSITION"; });
                const auto &outputs = compiled.vertex.outputs;
                const auto value = std::find_if(outputs.begin(), outputs.end(), [](const auto &output) { return output.name == "TEXCOORD"; });
                Check(position != inputs.end() && value != outputs.end(), "Arithmetic semantics missing");
                stage.glsl += "layout(location=" + std::to_string(position->location) + ") in vec4 position;"
                        "layout(location=" + std::to_string(value->location) + ") out vec4 value;"
                        "out gl_PerVertex{vec4 gl_Position;};void main(){gl_Position=position;value=evaluate();}\n";
            }
            stage.uniformBlocks = {{"ReferenceConstants", AuthoredConstantBank::Float, pixelStage ? 3u : 0u, 128}};
            auto actualPipeline = Create(std::move(compiled));
            auto referencePipeline = Create(std::move(reference));
            target.Geometry(actualPipeline->Shaders());
            const BindingSnapshot before;
            for (unsigned seed = 0; seed < 24; ++seed) {
                AuthoredShaderConstantValues constants;
                for (unsigned row = 0; row < 8; ++row)
                    for (unsigned lane = 0; lane < 4; ++lane)
                        constants.floating[row][lane] = float(int((seed * 19 + row * 7 + lane * 11) % 31) - 15) / 13.0f;
                if (seed == 0) constants.floating[0] = {0, 0, 0, 0};
                if (seed == 1) constants.floating[0] = {1, -1, 0, 1};
                std::array<std::array<float, 256>, 2> pixels{};
                unsigned index = 0;
                for (auto *pipeline : {referencePipeline.get(), actualPipeline.get()}) {
                    std::string error;
                    auto scope = pipeline->Bind({&constants, {}},
                            {pixelStage ? &constants : nullptr, {}}, &error);
                    if (!scope) throw std::runtime_error(error);
                    constexpr std::array<float, 4> clear{-12345.5f, -12345.5f, -12345.5f, -12345.5f};
                    glClearBufferfv(GL_COLOR, 0, clear.data());
                    glDrawArrays(GL_TRIANGLES, 0, 3);
                    glReadPixels(0, 0, 8, 8, GL_RGBA, GL_FLOAT, pixels[index++].data());
                    Check(glGetError() == GL_NO_ERROR, "Arithmetic draw failed");
                }
                before.Verify();
                for (unsigned component = 0; component < 256; ++component) {
                    const float expected = pixels[0][component], actual = pixels[1][component];
                    ++checked;
                    if (actual == expected || (std::isnan(actual) && std::isnan(expected))) continue;
                    const auto ordered = [](float value) -> std::int64_t {
                        std::uint32_t bits = 0;
                        std::memcpy(&bits, &value, sizeof(bits));
                        return bits & 0x80000000u ? 0x80000000ll - (bits & 0x7fffffffu) : 0x80000000ll + bits;
                    };
                    if (std::isfinite(actual) && std::isfinite(expected) && std::abs(ordered(actual) - ordered(expected)) <= control.maxUlp) continue;
                    throw std::runtime_error(std::string(profile) + " " + control.name + " arithmetic mismatch at seed " +
                            std::to_string(seed) + ": expected " + std::to_string(expected) + ", got " + std::to_string(actual));
                }
            }
        }
    }
    std::cout << "Legacy arithmetic: " << checked << " color words within per-case ULP limits (at most four)\n";
}
} // namespace

void TestCompileCapabilityPixels(Target &target) {
    auto vertex = Source(false,
        "vs_3_0 float4 vsMain(float4 p:POSITION):POSITION{return p;}");
    auto pixel = Source(true, R"hlsl(
#if DGbxVersion != 2 || DVersion_ps != 0x0300
#error Incorrect native compile definitions
#endif
#ifndef DVersion_ps_3_0
#error Missing native profile macro
#endif
ps_3_0 float4 psMain():COLOR0 {
#ifdef DShadow_NeedCmp
    return float4(0.25, 0.5, 1, 1);
#else
    return float4(1, 0.5, 0.25, 1);
#endif
})hlsl");
    vertex.profile.clear();
    pixel.profile.clear();
    PlugGpuCompileCapabilities caps;
    caps.deviceType = 1;
    caps.vertexShaderVersion = 0xfffe0300u;
    caps.pixelShaderVersion = 0xffff0300u;
    caps.shaderQuality = 3;
    caps.shadowQuality = 2;
    caps.supportedDevice = 0x30004u;
    caps.formats[5].push_back({114, 0});
    for (const bool depth : {false, true}) {
        if (depth) caps.formats[3].push_back({75, 0});
        PlugGpuCompileState vs, ps;
        std::string error;
        auto compiled = CompileNativeAuthoredShaderPair(vertex, pixel, vs, ps, caps, &error);
        if (!compiled) throw std::runtime_error(error);
        auto pipeline = Create(std::move(*compiled));
        target.Geometry(pipeline->Shaders());
        const BindingSnapshot before;
        auto scope = pipeline->Bind({}, {}, &error);
        if (!scope) throw std::runtime_error(error);
        target.Draw(depth ? std::array<float, 4>{1, 0.5f, 0.25f, 1} :
                            std::array<float, 4>{0.25f, 0.5f, 1, 1});
        scope.reset();
        before.Verify();
    }
}

void TestSharedStagePixels(Target &target) {
    const auto vertexA = Source(false, R"hlsl(
struct Result { float4 p:POSITION; float4 value:TEXCOORD0; float4 spare:TEXCOORD1; };
vs_3_0 Result vsMain(float4 p:POSITION) {
    Result r; r.p=p; r.value=float4(0.25,0.5,1,1); r.spare=0; return r;
})hlsl");
    const auto vertexB = Source(false, R"hlsl(
struct Result { float4 p:POSITION; float4 spare:TEXCOORD1; float4 value:TEXCOORD0; };
vs_3_0 Result vsMain(float4 p:POSITION) {
    Result r; r.p=p; r.spare=0; r.value=float4(1,0.5,0.25,1); return r;
})hlsl");
    std::string error;
    auto first = CompileAuthoredShaderStage(vertexA, &error);
    auto second = CompileAuthoredShaderStage(vertexB, &error);
    auto pixel = CompileAuthoredShaderStage(Source(true,
        "ps_3_0 float4 psMain(float4 value:TEXCOORD0):COLOR0{return value;}"), &error);
    if (!first || !second || !pixel) throw std::runtime_error(error);
    const auto location = pixel->Reflection().inputs.at(0).location;
    auto pipelineA = AuthoredShaderPipeline::Create(*first, *pixel, &error);
    auto pipelineB = AuthoredShaderPipeline::Create(*second, *pixel, &error);
    if (!pipelineA || !pipelineB) throw std::runtime_error(error);
    Check(pipelineA->Shaders().pixel.inputs.at(0).location != pipelineB->Shaders().pixel.inputs.at(0).location,
          "Shared stage control did not exercise different semantic register mappings");
    Check(pixel->Reflection().inputs.at(0).location == location, "Pair link edited the shared pixel stage");
    first.reset(); second.reset(); pixel.reset();
    for (unsigned index : {0u, 1u, 0u}) {
        const auto &pipeline = index ? pipelineB : pipelineA;
        target.Geometry(pipeline->Shaders());
        const BindingSnapshot before;
        auto scope = pipeline->Bind({}, {}, &error);
        if (!scope) throw std::runtime_error(error);
        target.Draw(index ? std::array<float, 4>{1, 0.5f, 0.25f, 1} :
                            std::array<float, 4>{0.25f, 0.5f, 1, 1});
        scope.reset();
        before.Verify();
    }
}

void TestPassValuePixels(Target &target) {
    std::string error;
    auto vertex = CompileAuthoredShaderStage(Source(false,
        "vs_3_0 float4 vsMain(float4 p:POSITION):POSITION{return p;}"), &error);
    auto first = CompileAuthoredShaderStage(Source(true,
        "float4 RgbTint; ps_3_0 float4 psMain():COLOR0{return RgbTint;}"), &error);
    auto second = CompileAuthoredShaderStage(Source(true,
        "float4 AAAdded; float4 InvTint;"
        "ps_3_0 float4 psMain():COLOR0{return float4(AAAdded.rgb+InvTint.rgb, InvTint.a);}"), &error);
    if (!vertex || !first || !second) throw std::runtime_error(error);
    const auto vs = BuildNativeAuthoredBindings(vertex->Reflection().constants, AuthoredShaderStage::Vertex, &error);
    const auto ps1 = BuildNativeAuthoredBindings(first->Reflection().constants, AuthoredShaderStage::Pixel, &error);
    const auto ps2 = BuildNativeAuthoredBindings(second->Reflection().constants, AuthoredShaderStage::Pixel, &error);
    if (!vs || !ps1 || !ps2) throw std::runtime_error(error);
    auto values = BuildNativeAuthoredFxState(*ps1, &error);
    const auto defaults = BuildNativeAuthoredFxState(*ps2, &error);
    if (!values || !defaults) throw std::runtime_error(error);
    Check(values->loads.size() == 1 && defaults->loads.size() == 2 &&
          (defaults->loads[1].fields >> 19u) == 1u, "Pixel control did not relocate the retained Tint");
    values->values.at(0) = {0.25f, 0.5f, 1, 1};
    auto pipeline1 = AuthoredShaderPipeline::Create(*vertex, *first, &error);
    auto pipeline2 = AuthoredShaderPipeline::Create(*vertex, *second, &error);
    if (!pipeline1 || !pipeline2) throw std::runtime_error(error);
    const auto draw = [&](auto &pipeline, const auto &bindings, const auto &pass, std::array<float, 4> expected) {
        target.Geometry(pipeline->Shaders());
        const BindingSnapshot before;
        NativeAuthoredStageResources pixelResources;
        pixelResources.passFx = &pass;
        auto scope = pipeline->BindNative(*vs, {}, bindings, pixelResources, &error);
        if (!scope) throw std::runtime_error(error);
        target.Draw(expected);
        scope.reset(); before.Verify();
    };
    draw(pipeline1, *ps1, *values, {0.25f, 0.5f, 1, 1});
    draw(pipeline2, *ps2, *defaults, {0, 0, 0, 1});
    NativeAuthoredStageResources stale;
    stale.passFx = &*values;
    const BindingSnapshot before;
    Check(!pipeline2->BindNative(*vs, {}, *ps2, stale, &error), "Stale shader-pass values were rendered");
    before.Verify();
    const auto oldValues = *values;
    Check(UpdatePlugGpuFx(*values, &*defaults, true) == PlugGpuFxUpdate::Updated, "Native pass migration failed");
    draw(pipeline2, *ps2, *values, {0.25f, 0.5f, 1, 1});
    draw(pipeline1, *ps1, oldValues, {0.25f, 0.5f, 1, 1});
}

void TestGpuGeometry() {
    PlugGpuCompileCapabilities caps;
    caps.deviceType = 1; caps.vertexShaderVersion = 0xfffe0300u; caps.pixelShaderVersion = 0xffff0300u;
    const std::array<std::pair<const char *, u32>, 22> inputs{{
        {"POSITION",0}, {"POSITION",1}, {"POSITIONT",0}, {"BLENDWEIGHT",0}, {"BLENDINDICES",0},
        {"NORMAL",0}, {"NORMAL",1}, {"PSIZE",0}, {"COLOR",0}, {"COLOR",1}, {"TEXCOORD",0},
        {"TEXCOORD",1}, {"TEXCOORD",2}, {"TEXCOORD",3}, {"TEXCOORD",4}, {"TEXCOORD",5},
        {"TEXCOORD",6}, {"TEXCOORD",7}, {"TANGENT",0}, {"TANGENT",1}, {"BINORMAL",0}, {"BINORMAL",1}}};
    for (unsigned i = 0; i < inputs.size(); ++i) {
        const auto semantic = std::string(inputs[i].first) + std::to_string(inputs[i].second);
        const auto declaration = static_cast<EPlugVDcl>(i);
        auto source = Source(false, "vs_3_0 float4 vsMain(float4 p:POSITION" +
                (i ? ",float4 value:" + semantic : std::string{}) + "):POSITION{return p" +
                (i ? "+value*0.25" : std::string{}) + ";}");
        source.profile.clear();
        auto gpu = MakeMwNod<AuthoredShaderGpu>(source, caps);
        auto pass = MakeMwNod<CPlugShaderPass>(); std::string error;
        if (!pass->SetFileGpu(0u, gpu.Get(), &error)) throw std::runtime_error(semantic + ": " + error);
        Check(gpu->Geometry().inputs == (1u | PlugVDclDefaultMask(declaration)) &&
              gpu->Geometry().outputs == 8u && !gpu->IsFixedFunction(), "Real compiler semantic mapping differs");
        CPlugShaderGeneric shader; shader.AddPass(pass.Get()); shader.CheckGeometryRequirement();
        Check(shader.Requirement().GeometryDeclarations() == gpu->Geometry().inputs &&
              shader.RequiredTexCoordCount() == gpu->Geometry().texCoordCount,
              "Real compiled declarations did not reach geometry requirements");
        if (declaration >= EPlugVDcl_TexCoord0 && declaration <= EPlugVDcl_TexCoord7) {
            CPlugVisualIndexedTriangles visual; visual.positions.resize(9u); visual.EnableVertexNormal(0);
            const CPlugShader *selected = &shader;
            Check(visual.UpdateVisualFromShaderRequirement(selected, nullptr) == 1 && selected == &shader &&
                  visual.TexCoordSetCount() == i - EPlugVDcl_TexCoord0 + 1u && !visual.HasVertexNormal(),
                  "Real compiled UV requirements did not reach visual allocation");
        }
        const auto geometry = gpu->Geometry(); const auto program = gpu->CompiledProgram();
        gpu->SetSourceText("vs_3_0 float4 vsMain():POSITION{return broken();}");
        Check(!gpu->Compile(1, &error) && gpu->CompiledProgram() == program &&
              gpu->Geometry().inputs == geometry.inputs && gpu->Geometry().outputs == geometry.outputs &&
              gpu->Geometry().texCoordCount == geometry.texCoordCount, "Failed compilation replaced geometry metadata");
    }
    auto source = Source(true, "struct Output{float4 color:COLOR2;float depth:DEPTH;};"
        "ps_3_0 Output psMain(float4 value:TEXCOORD7,float4 color:COLOR1){"
        "Output o;o.color=value+color;o.depth=value.x;return o;}");
    source.profile.clear(); AuthoredShaderGpu gpu(source, caps); std::string error;
    if (!gpu.Compile(1, &error)) throw std::runtime_error(error);
    Check(gpu.Geometry().inputs == 0x1002u && gpu.Geometry().outputs == 0x14u && gpu.Geometry().texCoordCount == 0u,
          "Real pixel signature masks differ");
    auto point = Source(false, "struct Output{float4 position:POSITION;float size:PSIZE;};"
        "vs_3_0 Output vsMain(float4 position:POSITION){Output o;o.position=position;o.size=2;return o;}");
    point.profile.clear(); AuthoredShaderGpu pointGpu(point, caps);
    if (!pointGpu.Compile(1, &error)) throw std::runtime_error(error);
    Check(pointGpu.Geometry().inputs == 1u && pointGpu.Geometry().outputs == 0x18u,
          "Point-size output was lost when distinguishing input declarations");
}

void TestGpuSamplerNames() {
    PlugGpuCompileCapabilities caps;
    caps.deviceType = 1; caps.pixelShaderVersion = 0xffff0300u;
    auto source = Source(true,
        "sampler2D MapLayers[2]:register(s3); sampler2D MapBase:register(s9);"
        "ps_3_0 float4 psMain(float2 uv:TEXCOORD0):COLOR0 {"
        "return tex2D(MapLayers[0],uv)+tex2D(MapLayers[1],uv)+tex2D(MapBase,uv);}");
    source.profile.clear();
    auto gpu = MakeMwNod<AuthoredShaderGpu>(source, caps);
    struct Observer : CMwNod {
        AuthoredShaderGpu *gpu;
        std::vector<std::string> expected;
        u32 count = 0;
        void MwReceiveMessage(u32 *message, CMwNod *sender, u32 *) override {
            Check(*message == CPlugFileGPU::ChangedMessage && sender == gpu, "Unexpected sampler notification");
            Check(gpu->SamplerNames().size() == expected.size(), "Notification preceded sampler publication");
            for (u32 i = 0; i < expected.size(); ++i) {
                const auto id = CMwId::CreateFromLocalName(expected[i].c_str());
                Check(gpu->SamplerNames()[i] == id && gpu->FindSamplerIndex(id) == i,
                      "Sampler names are not in native reflected order");
            }
            ++count;
        }
    } observer;
    observer.gpu = gpu.Get(); observer.expected = {"Layer0", "Layer1", "Base"};
    gpu->MwAddReceiver(&observer);
    std::string error;
    if (!gpu->Compile(1, &error)) throw std::runtime_error(error);
    Check(observer.count == 1 && gpu->OutputAlphaTextureApplyIndex() == 0u &&
            gpu->FindSamplerIndex(CMwId{}) == 0xffffffffu, "Native pixel sampler defaults differ");
    const auto names = gpu->SamplerNames();
    gpu->SetSourceText("ps_3_0 float4 psMain():COLOR0{return broken();}");
    Check(!gpu->Compile(1, &error) && gpu->SamplerNames() == names && observer.count == 1,
          "Failed compilation replaced the sampler table");
    observer.expected = {"Only"};
    gpu->SetSourceText("sampler2D MapOnly; ps_3_0 float4 psMain(float2 uv:TEXCOORD0):COLOR0{return tex2D(MapOnly,uv);}");
    if (!gpu->Compile(1, &error)) throw std::runtime_error(error);
    Check(observer.count == 2 && gpu->FindSamplerIndex(CMwId::CreateFromLocalName("Base")) == 0xffffffffu,
          "Recompilation retained stale sampler names");
    gpu->MwSubReceiver(&observer);
}

void TestAssemblyGpuPublication() {
    AuthoredShaderSource source;
    source.stage = AuthoredShaderStage::Pixel;
    source.language = AuthoredShaderLanguage::Assembly;
    source.name = "publication.Psh.Txt";
    source.text = "ps.1.1\n#if defined(Absent)\nps.257.1\n#endif\n"
                  "#if defined(Enabled)\n// Decl(t2, Scale, Opacity)\n#endif\n"
                  "// Decl(t0, PreLight)\n// LoadFx(Tint,c0,0.25,0.5,0.75,1)\n"
                  "def c1,DGbxVersion,1,1,1\n"
                  "tex t0\ntexm3x2pad t1,t0\ntexm3x2tex t2,t0\nmul r0,t2,c0\nmul r0,r0,c1\n";
    PlugGpuCompileState state{0x101u, {{CMwId::CreateFromLocalName("Enabled"), "0"}}};
    auto gpu = MakeMwNod<AuthoredShaderGpu>(source, PlugGpuCompileCapabilities{}, state);
    struct Observer : CMwNod {
        AuthoredShaderGpu *gpu = nullptr;
        unsigned count = 0;
        void MwReceiveMessage(u32 *message, CMwNod *sender, u32 *) override {
            Check(*message == CPlugFileGPU::ChangedMessage && sender == gpu && gpu->IsReady() &&
                  gpu->CompiledProgram() && gpu->Version() == 0x10101u, "Psh notification preceded publication");
            Check(gpu->SamplerNames().size() == 2 && gpu->OutputAlphaTextureApplyIndex() == 2 &&
                  gpu->FxState().values.at(0) == std::array<float, 4>{0.25f, 0.5f, 0.75f, 1},
                  "Psh notification saw HLSL reflection instead of assembly metadata");
            ++count;
        }
    } observer;
    observer.gpu = gpu.Get(); gpu->MwAddReceiver(&observer);
    std::string error;
    if (!gpu->Compile(0, &error)) throw std::runtime_error(error);
    const auto program = gpu->CompiledProgram();
    Check(gpu->ClassId() == 0x09045000u && observer.count == 1 &&
          program->bindings.samplers[0].name == "Scale" && program->bindings.samplers[0].slot == 2 &&
          program->bindings.samplers[1].name == "PreLight" && program->bindings.samplers[1].slot == 0 &&
          gpu->FindSamplerIndex(CMwId::CreateFromLocalName("Scale")) == 0,
          "Assembly declaration order was confused with physical texture slots");
    gpu->SetSourceText("ps.1.3\n// Decl(t3,Other)\ninvalid_opcode\n");
    Check(!gpu->Compile(1, &error) && !error.empty() && gpu->Version() == 0x103u &&
          gpu->CompiledProgram() == program && observer.count == 1 && gpu->OutputAlphaTextureApplyIndex() == 2,
          "Failed Psh compilation lost old publication or retained the old parsed version");
    gpu->SetSourceText(source.text);
    if (!gpu->Compile(1, &error)) throw std::runtime_error(error);
    Check(observer.count == 2 && gpu->CompiledProgram() != program && program->stage.Profile() == "ps_1_1",
          "Assembly replacement mutated an existing program");
    gpu->MwSubReceiver(&observer);
    source.stage = AuthoredShaderStage::Vertex;
    bool rejected = false;
    try { AuthoredShaderGpu unimplemented(source, {}); }
    catch (const std::invalid_argument &) { rejected = true; }
    Check(rejected, "Raw vertex assembly was mistaken for native CPlugFileVsh generation");
}

unsigned TestAssemblyPixels(Target &target, const char *fixture) {
    const auto vertex = Source(false,
        "struct O{float4 p:POSITION;float4 a:TEXCOORD0;float4 b:TEXCOORD1;float4 c:TEXCOORD2;float4 d:TEXCOORD3;};"
        "O vsMain(float4 p:POSITION,float4 a:TEXCOORD0,float4 b:TEXCOORD1,float4 c:TEXCOORD2,float4 d:TEXCOORD3){"
        "O o;o.p=p;o.a=a;o.b=b;o.c=c;o.d=d;return o;}");
    const auto assembly = [](const std::string &kind) {
        const std::string profile = kind == "pair_12" ? "ps.1.2" : kind == "pair_13" ? "ps.1.3" : "ps.1.1";
        const std::string src = kind == "source_1" ? "t1" : "t0";
        const bool upper = kind == "pair_23" || kind == "source_1";
        const std::string pad = upper ? "t2" : "t1", tex = upper ? "t3" : "t2";
        const std::string sign = kind == "neg" || kind == "neg_bias" || kind == "neg_bx2" ? "-" : "";
        const std::string suffix = kind == "bias" || kind == "neg_bias" ? "_bias" :
                kind == "bx2" || kind == "neg_bx2" ? "_bx2" : "";
        return profile + "\ntex " + src + "\ntexm3x2pad " + pad + "," + sign + src + suffix + "\n" +
                (kind == "nops" ? "nop\n" : "") + "texm3x2tex " + tex + "," + sign + src + suffix + "\n" +
                (kind == "glow" ? "mul r0,t0,t2\n" : "mov r0," + tex + "\n");
    };
    std::array<GLuint, 4> textures{}; glGenTextures(4, textures.data());
    std::ifstream input(fixture); Check(bool(input), "Missing original D3D dependent-texture fixture");
    std::string line, previous;
    std::unique_ptr<AuthoredShaderPipeline> pipeline;
    unsigned draws = 0, programs = 0;
    while (std::getline(input, line)) {
        if (line.empty() || line.front() == '#') continue;
        std::istringstream row(line); std::string kind; unsigned linear;
        row >> kind >> linear;
        std::array<float, 20> values{}; std::array<float, 4> expected{};
        for (float &value : values) { u32 word; row >> std::hex >> word; std::memcpy(&value, &word, 4); }
        for (float &value : expected) { u32 word; row >> std::hex >> word; std::memcpy(&value, &word, 4); }
        Check(bool(row), "Malformed original D3D dependent-texture row");
        if (kind != previous) {
            AuthoredShaderSource pixel;
            pixel.stage = AuthoredShaderStage::Pixel; pixel.language = AuthoredShaderLanguage::Assembly;
            pixel.name = kind + ".Psh.Txt"; pixel.text = assembly(kind);
            pipeline = Create(Compile(vertex, pixel)); previous = kind; ++programs;
        }
        for (unsigned slot = 0; slot < textures.size(); ++slot) {
            const unsigned size = slot < 2 ? 1 : 8;
            std::vector<std::array<float, 4>> image(size * size);
            for (unsigned y = 0; y < size; ++y) for (unsigned x = 0; x < size; ++x) {
                auto &color = image[y * size + x];
                color = {(x + 1) / 16.f, (y + 1) / 16.f, (x + y + 1) / 32.f, 0.75f};
                if (slot < 2) std::copy_n(values.begin(), 4, color.begin());
                if (slot == 3) std::swap(color[0], color[2]);
            }
            glActiveTexture(GL_TEXTURE7); glBindTexture(GL_TEXTURE_2D, textures[slot]);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, size, size, 0, GL_RGBA, GL_FLOAT, image.data());
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, linear ? GL_LINEAR : GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, linear ? GL_LINEAR : GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        }
        glBindVertexArray(target.vao); glBindBuffer(GL_ARRAY_BUFFER, target.vertices);
        for (GLuint index = 0; index < 16; ++index) glDisableVertexAttribArray(index);
        for (const auto &attribute : pipeline->Shaders().vertex.inputs) {
            if (attribute.name == "POSITION") {
                glEnableVertexAttribArray(attribute.location);
                glVertexAttribPointer(attribute.location, 4, GL_FLOAT, GL_FALSE, 16, nullptr);
            } else {
                Check(attribute.name == "TEXCOORD" && attribute.index < 4, "Unexpected assembly control input");
                glVertexAttrib4fv(attribute.location, values.data() + 4 + 4 * attribute.index);
            }
        }
        AuthoredShaderStageBindings pixel;
        for (const auto &sampler : pipeline->Shaders().pixel.samplers) {
            Check(sampler.slot < textures.size(), "Assembly texture register overflow");
            pixel.textures.push_back({sampler.slot, textures[sampler.slot], 0});
        }
        std::string error; const BindingSnapshot before;
        auto bound = pipeline->Bind({}, pixel, &error);
        if (!bound) throw std::runtime_error(error);
        target.Draw(expected); ++draws; bound.reset(); before.Verify();
    }
    glDeleteTextures(4, textures.data());
    Check(draws == 1056 && programs == 11, "Incomplete original dependent-texture fixture");
    return draws;
}

void TestGpuPublicationPixels(Target &target) {
    PlugGpuCompileCapabilities caps;
    caps.deviceType = 1; caps.vertexShaderVersion = 0xfffe0300u; caps.pixelShaderVersion = 0xffff0300u;
    auto vertex = Source(false, "// vs_3_0\n#include <identity.h>\n"); vertex.profile.clear();
    unsigned includes = 0;
    vertex.include = [&](auto, auto, auto) -> std::optional<std::string> {
        ++includes; return "float4 vsMain(float4 p:POSITION):POSITION{return p;}";
    };
    auto pixel = Source(true, "float4 RgbTint; ps_3_0 float4 psMain():COLOR0{return RgbTint;}");
    pixel.profile.clear();
    auto vs = MakeMwNod<AuthoredShaderGpu>(vertex, caps);
    auto ps = MakeMwNod<AuthoredShaderGpu>(pixel, caps, PlugGpuCompileState{0x12345678u, {}});
    CPlugShader shaderA, shaderB;
    CPlugShaderPass a, b;
    a.AttachShader(&shaderA, 0); b.AttachShader(&shaderB, 0);
    struct Notifications : CMwNod {
        unsigned count = 0;
        void MwReceiveMessage(u32 *message, CMwNod *, u32 *) override {
            Check(*message == 0x09002000u, "Wrong GPU owner notification"); ++count;
        }
    } notifiedA, notifiedB;
    shaderA.MwAddReceiver(&notifiedA); shaderB.MwAddReceiver(&notifiedB);
    std::string error;
    for (auto *pass : {&a, &b})
        if (!pass->SetFileGpu(0, vs.Get(), &error) || !pass->SetFileGpu(1, ps.Get(), &error))
            throw std::runtime_error(error);
    Check(includes == 1 && vs->Version() == (vs->CompiledProgram()->stage.BytecodeVersion() & 0xffffu) &&
          ps->Version() == 0x0300u && ps->Version() == (ps->CompiledProgram()->stage.BytecodeVersion() & 0xffffu),
          "GPU sharing or emitted-version publication failed");
    const std::array<float, 4> colorA{0.25f, 0.5f, 1, 1}, colorB{1, 0.5f, 0.25f, 1};
    a.FxState(1).values.at(0) = colorA; b.FxState(1).values.at(0) = colorB;
    auto first = AuthoredShaderPipeline::Create(a, &error);
    if (!first) throw std::runtime_error(error);
    const auto draw = [&](auto &pipeline, auto &pass, const auto &color) {
        target.Geometry(pipeline->Shaders());
        const BindingSnapshot before;
        auto scope = pipeline->BindNative(pass, {}, {}, &error);
        if (!scope) throw std::runtime_error(error);
        target.Draw(color); scope.reset(); before.Verify();
    };
    draw(first, a, colorA); draw(first, b, colorB);
    auto failed = MakeMwNod<AuthoredShaderGpu>(pixel, caps);
    failed->SetSourceText("ps_3_0 float4 psMain():COLOR0{return broken();}");
    const auto oldProgram = ps->CompiledProgram();
    struct ProgramObserver : CMwNod {
        AuthoredShaderGpu *gpu = nullptr;
        std::shared_ptr<const AuthoredShaderGpu::Program> previous;
        unsigned count = 0;
        void MwReceiveMessage(u32 *message, CMwNod *sender, u32 *data) override {
            Check(*message == CPlugFileGPU::ChangedMessage && sender == gpu && data == nullptr && gpu->IsReady(),
                  "GPU notification preceded readiness");
            Check(gpu->CompiledProgram() && gpu->CompiledProgram() != previous &&
                  gpu->Version() == (gpu->CompiledProgram()->stage.BytecodeVersion() & 0xffffu),
                  "GPU notification preceded bytecode/version publication");
            Check(gpu->FxState().loads.size() == gpu->CompiledProgram()->bindings.parameters.size(),
                  "GPU notification preceded reflection publication");
            Check(gpu->Geometry().outputs == 1u, "GPU notification preceded output semantic publication");
            previous = gpu->CompiledProgram(); ++count;
        }
    } published;
    published.gpu = ps.Get(); published.previous = oldProgram; ps->MwAddReceiver(&published);
    Check(!a.SetFileGpu(1, failed.Get(), &error) && a.FileGpu(1) == ps.Get() && !failed->IsReady() &&
          (TmnfFormat::ShaderPassArchiveCodec::RenderState(a) & 0x40000u), "Failed replacement damaged pass identity");
    draw(first, a, colorA);
    notifiedA.count = notifiedB.count = 0; shaderA.SetDirty(0, 0); shaderB.SetDirty(0, 0);
    ps->SetSourceText("ps_3_0 float4 psMain():COLOR0{return broken();}");
    Check(!ps->Compile(1, &error) && ps->IsReady() && ps->CompiledProgram() == oldProgram &&
          notifiedA.count == 0 && notifiedB.count == 0 && !shaderA.IsDirty() && !shaderB.IsDirty(),
          "Failed recompile cleared the published resource or notified receivers");
    Check(a.SetFileGpu(1, ps.Get(), &error), "Same identity retried a failed source");
    draw(first, b, colorB);
    ps->SetSourceText("float4 AAAdded; float4 InvTint;"
        "ps_3_0 float4 psMain():COLOR0{return float4(AAAdded.rgb+InvTint.rgb,InvTint.a);}");
    if (!ps->Compile(0, &error)) throw std::runtime_error(error);
    Check(notifiedA.count == 1 && notifiedB.count == 1 && shaderA.IsDirty() && shaderB.IsDirty() &&
          a.FxState(1).values.size() == 2 && b.FxState(1).values.size() == 2 &&
          a.FxState(1).values[1] == colorA && b.FxState(1).values[1] == colorB,
          "GPU publication did not migrate each pass independently");
    const BindingSnapshot before;
    Check(!first->BindNative(a, {}, {}, &error) && !error.empty(), "Stale linked GPU pair was drawn");
    before.Verify();
    auto second = AuthoredShaderPipeline::Create(a, &error);
    if (!second) throw std::runtime_error(error);
    draw(second, a, colorA); draw(second, b, colorB);
    notifiedA.count = notifiedB.count = 0; shaderA.SetDirty(0, 0); shaderB.SetDirty(0, 0);
    if (!ps->Compile(1, &error)) throw std::runtime_error(error);
    Check(notifiedA.count == 0 && notifiedB.count == 0 && shaderA.IsDirty() && shaderB.IsDirty(),
          "Unchanged FX layout did not preserve native dirty-only notification");
    Check(!second->BindNative(b, {}, {}, &error), "Same-layout bytecode replacement reused stale GL programs");
    before.Verify();
    auto third = AuthoredShaderPipeline::Create(b, &error);
    if (!third) throw std::runtime_error(error);
    Check(published.count == 2, "Failed compile or same identity published a new program");
    ps->MwSubReceiver(&published);
    vs = nullptr; ps = nullptr;
    draw(third, a, colorA); draw(third, b, colorB);
    Check(includes == 1 && oldProgram->stage.BytecodeVersion() == 0xffff0300u,
          "Resource publication consumed another owner's immutable artifact");
    shaderA.MwSubReceiver(&notifiedA); shaderB.MwSubReceiver(&notifiedB);
}

void TestRetainedSamplerPixels(Target &target) {
    PlugGpuCompileCapabilities caps;
    caps.deviceType = 1; caps.vertexShaderVersion = 0xfffe0300u; caps.pixelShaderVersion = 0xffff0300u;
    auto vertex = Source(false, "vs_3_0 float4 vsMain(float4 p:POSITION):POSITION{return p;}");
    auto pixel = Source(true, "float4 GbxVPositionToTexCoord_MapDetail[2];"
        "ps_3_0 float4 psMain():COLOR0{return GbxVPositionToTexCoord_MapDetail[0]+GbxVPositionToTexCoord_MapDetail[1];}");
    vertex.profile.clear(); pixel.profile.clear();
    auto vs = MakeMwNod<AuthoredShaderGpu>(vertex, caps);
    auto ps = MakeMwNod<AuthoredShaderGpu>(pixel, caps);
    CPlugShaderApply shaderA, shaderB;
    for (auto *shader : {&shaderA, &shaderB})
        for (unsigned i = 0; i < 3; ++i) shader->AddTextureApply(nullptr, 1, i);
    const auto set = [](CPlugShaderApply &shader, unsigned layer, const char *name) {
        shader.GetLayer(layer)->SetSamplerName(CMwId::CreateFromLocalName(name));
    };
    set(shaderA, 2, "Detail"); set(shaderB, 1, "Detail");
    CPlugShaderPass a, b;
    a.AttachShader(&shaderA, 0); b.AttachShader(&shaderB, 0);
    std::string error;
    for (auto *pass : {&a, &b})
        Check(pass->SetFileGpu(0, vs.Get(), &error) && pass->SetFileGpu(1, ps.Get(), &error), "Late sampler GPU rejected");
    auto pipeline = AuthoredShaderPipeline::Create(a, &error);
    if (!pipeline) throw std::runtime_error(error);
    unsigned calls = 0, selected = UINT32_MAX;
    NativeAuthoredStageResources resources;
    resources.value = [&](const NativeAuthoredValueRequest &request, NativeAuthoredWords *words, std::size_t count) {
        ++calls; selected = request.usage;
        Check(request.definition == 152 && request.sampler.empty() && count == 2, "GPU owner left the late name unresolved");
        const std::array<float, 8> values{float(request.usage), 0.25f, 0.5f, 1, 0, 0, 0, 0};
        std::memcpy(words, values.data(), sizeof values);
        return true;
    };
    const auto draw = [&](CPlugShaderPass &pass, unsigned usage) {
        target.Geometry(pipeline->Shaders()); const BindingSnapshot before;
        auto scope = pipeline->BindNative(pass, {}, resources, &error);
        if (!scope) throw std::runtime_error(error);
        Check(selected == usage, "GPU resource did not retain its first name resolution");
        target.Draw({float(usage), 0.25f, 0.5f, 1}); scope.reset(); before.Verify();
    };
    draw(a, 2);
    Check(ps->CompiledProgram()->bindings.loads[2].at(0).lateSampler, "Runtime state mutated immutable compiler reflection");
    set(shaderA, 2, "Moved"); set(shaderA, 0, "Detail");
    draw(a, 2); draw(b, 2);
    ps->SetSourceText("invalid program");
    draw(a, 2);
    Check(!ps->Compile(1, &error), "Invalid program compiled");
    draw(b, 2);
    ps->SetSourceText(pixel.text);
    Check(ps->Compile(1, &error), "Republication failed");
    const unsigned beforeCalls = calls;
    const BindingSnapshot before;
    Check(!pipeline->BindNative(b, {}, resources, &error) && error.find("Stale") != std::string::npos && calls == beforeCalls,
            "Stale pipeline resolved the new GPU before rejection");
    before.Verify();
    pipeline = AuthoredShaderPipeline::Create(a, &error);
    if (!pipeline) throw std::runtime_error(error);
    draw(a, 0); draw(b, 0);

    // Independent GPU identity, a sticky miss and a failed provider call.
    auto separate = MakeMwNod<AuthoredShaderGpu>(pixel, caps);
    Check(b.SetFileGpu(1, separate.Get(), &error), "Independent GPU rejected");
    set(shaderB, 1, "detail");
    pipeline = AuthoredShaderPipeline::Create(b, &error);
    if (!pipeline) throw std::runtime_error(error);
    auto unavailable = resources;
    unavailable.value = [](const auto &, auto *, auto) { return false; };
    Check(!pipeline->BindNative(b, {}, unavailable, &error), "Unresolved values accepted");
    before.Verify();
    set(shaderB, 2, "Detail"); draw(b, 0);
    Check(separate->Compile(1, &error), "Independent GPU republication failed");
    pipeline = AuthoredShaderPipeline::Create(b, &error);
    if (!pipeline) throw std::runtime_error(error);
    draw(b, 2);
    Check(calls == 9, "Late sampler pixel coverage changed");
}

void TestGpuFilePixels(Target &target) {
    struct Loader : CSystemFid::CLoader {
        CClassicBufferMemory buffer;
        mutable unsigned opens = 0, closes = 0;
        bool allowReferences = false;
        CClassicBuffer *OpenBuffer(const CSystemFid *, CClassicBuffer::EMode mode, int refs) const override {
            Check(mode == CClassicBuffer::EMode::Read && (refs == 0 || (refs == 1 && allowReferences)),
                  "GPU file used an unexpected buffer mode");
            ++opens; auto &bytes = const_cast<CClassicBufferMemory &>(buffer); bytes.Reset(); return &bytes;
        }
        void CloseBuffer(const CSystemFid *, CClassicBuffer *bytes) const override {
            Check(bytes == &buffer, "GPU file closed another buffer"); ++closes;
        }
        void UpdateFidProps(CSystemFid *) const override {}
        CSystemFid *GetRealFileOnDisk(CSystemFid *fid) const override { return fid; }
    } vertexFile, pixelFile;
    CSystemEngine engine; CSystemEngine::Scope scope(engine);
    engine.SetLocationDataShortName(CFastStringInt("Data"));
    const auto file = [&](const char *name, Loader &loader) {
        std::unique_ptr<CSystemFid> owned(engine.GetManagerFile().CreateFidFromArchiveFlags(1));
        auto *fid = static_cast<CSystemFidFile *>(owned.get());
        fid->SetFileName(CFastStringInt(name)); fid->SetVirtualLoader(&loader, 0);
        engine.GetLocationData()->AdoptLeave(std::move(owned)); return fid;
    };
    const auto natural = [](CClassicBufferMemory &bytes, u32 word) {
        const unsigned char data[]{static_cast<unsigned char>(word), static_cast<unsigned char>(word >> 8),
            static_cast<unsigned char>(word >> 16), static_cast<unsigned char>(word >> 24)};
        bytes.WriteAll(data, 4);
    };
    auto *vertexFid = file("FileVertex.VHlsl.Txt", vertexFile);
    const std::string vertex = "// vs_3_0\n// DGbxVDefinedPC3_RenderPath_PlaneDToAlpha\n#include <position.h>\n";
    vertexFile.buffer.WriteAll(vertex.data(), vertex.size());
    const std::string pixel = "// DTwkPQualityLess_High\nps_3_0 float4 psMain():COLOR0{\n"
        "#if DTwkPQualityLess_High\nreturn float4(0.25,0.5,1,1);\n"
        "#else\nreturn float4(1,0.5,0.25,1);\n#endif\n}";
    PlugGpuCompileCapabilities caps;
    caps.deviceType = 1; caps.vertexShaderVersion = 0xfffe0300u; caps.pixelShaderVersion = 0xffff0300u;
    PlugGpuParameterContext parameters; parameters.supportedDevice = 1;
    unsigned includes = 0, created = 0;
    CPlugFileGPU::FactoryScope factory([&](u32 type, CSystemFid *origin) {
        ++created; auto source = Source(type == 0x09077000u || type == 0x09045000u, ""); source.profile.clear();
        if (type == 0x09045000u) {
            source.language = AuthoredShaderLanguage::Assembly;
            source.entryPoint.clear();
        }
        source.include = [&, origin](std::string_view name, bool local, std::string_view) -> std::optional<std::string> {
            Check(origin == vertexFid && name == "position.h" && !local,
                  "Imported GPU include lost its source context");
            ++includes; return "float4 vsMain(float4 p:POSITION):POSITION{return p;}";
        };
        return std::make_unique<AuthoredShaderGpu>(std::move(source), caps, PlugGpuCompileState{0x101u, {}}, parameters);
    });
    CMwNod *rawVertex = nullptr; Check(vertexFid->LoadNode(rawVertex) == 1, "Real vertex file loader failed");
    CMwNodRef<CPlugFileGPU> vs(dynamic_cast<CPlugFileGPU *>(rawVertex));
    Check(vs && !vs->IsReady() && vs->Text().String() == vertex, "File loading compiled or lost vertex text");
    for (unsigned mode = 0; mode < 4; ++mode) {
        pixelFile.buffer.Empty();
        if (mode == 0) pixelFile.buffer.WriteAll(pixel.data(), pixel.size());
        else if (mode == 1) {
            constexpr std::uint64_t seed = 0xcf08317c90460052ull;
            const unsigned rotation = pixel.size() & 63u;
            const auto key = rotation == 0 ? seed : (seed << rotation) | (seed >> (64 - rotation));
            std::string encoded = pixel;
            for (std::size_t i = 0; i < encoded.size(); ++i) encoded[i] ^= static_cast<unsigned char>(key >> ((i & 7u) * 8u));
            CClassicBufferMemory payload; payload.WriteAll(encoded.data(), encoded.size()); pixelFile.buffer.AddCompressedBlock(payload);
        } else {
            const unsigned char header[]{'G','B','X',6,0,'B','U',static_cast<unsigned char>(mode == 3 ? 'C' : 'U'),'R'};
            pixelFile.buffer.WriteAll(header, sizeof header); natural(pixelFile.buffer, 0x09077000u);
            natural(pixelFile.buffer, 0); natural(pixelFile.buffer, 1); natural(pixelFile.buffer, 0);
            CClassicBufferMemory body; natural(body, pixel.size()); body.WriteAll(pixel.data(), pixel.size());
            if (mode == 3) pixelFile.buffer.AddCompressedBlock(body);
            else pixelFile.buffer.WriteAll(body.Data(), body.GetActualSize());
        }
        const char *names[]{"FilePixel.PHlsl.Txt", "FilePixel.PHlsl.Cry", "FilePixel.Gbx", "FilePixelCompressed.Gbx"};
        auto *fid = file(names[mode], pixelFile); CMwNod *raw = nullptr;
        Check(fid->LoadNode(raw) == 1, "Real pixel file loader failed");
        CMwNodRef<CPlugFileGPU> ps(dynamic_cast<CPlugFileGPU *>(raw));
        Check(ps && !ps->IsReady() && ps->Text().String() == pixel &&
              ps->Compilation().definitions.size() == (mode < 2 ? 1u : 0u),
              "Imported/archive GPU text or parameter finalization mismatch");
        CMwNod *again = nullptr; const auto beforeCreated = created;
        Check(fid->LoadNode(again) == 1 && again == ps.Get() && beforeCreated == created, "GPU file cache reconstructed its program");
        CPlugShaderPass pass; std::string error;
        pass.SetSourceFid(0, vertexFid); pass.SetSourceFid(1, fid); pass.LoadGpuFromFiles();
        Check(pass.FileGpu(0) == vs.Get() && pass.FileGpu(1) == ps.Get(), "Pass did not use loaded file identities");
        auto pipeline = AuthoredShaderPipeline::Create(pass, &error);
        if (!pipeline) throw std::runtime_error(error);
        target.Geometry(pipeline->Shaders()); const BindingSnapshot before;
        auto bound = pipeline->BindNative(pass, {}, {}, &error);
        if (!bound) throw std::runtime_error(error);
        target.Draw(mode < 2 ? std::array<float, 4>{0.25f, 0.5f, 1, 1} : std::array<float, 4>{1, 0.5f, 0.25f, 1});
        bound.reset(); before.Verify(); fid->SetVirtualLoader(nullptr, 0);
    }
    Check(created == 5 && includes == 1 && vertexFile.opens == 1 && vertexFile.closes == 1 &&
          pixelFile.opens == 4 && pixelFile.closes == 4, "GPU file graph lost sharing or buffer ownership");
    for (unsigned mode = 0; mode < 4; ++mode) {
        const std::string assembly = "ps.1.1\n// LoadFx(Tint,c0,0.25,0.5,0.75,1)\n"
                "def c1,DGbxVersion,1,1,1\nmul r0,c0,c1\n";
        pixelFile.buffer.Empty();
        if (mode == 0) pixelFile.buffer.WriteAll(assembly.data(), assembly.size());
        else if (mode == 1) {
            constexpr std::uint64_t seed = 0xcf08317c90460052ull;
            const unsigned rotation = assembly.size() & 63u;
            const auto key = rotation == 0 ? seed : (seed << rotation) | (seed >> (64 - rotation));
            std::string encoded = assembly;
            for (std::size_t i = 0; i < encoded.size(); ++i)
                encoded[i] ^= static_cast<unsigned char>(key >> ((i & 7u) * 8u));
            CClassicBufferMemory payload; payload.WriteAll(encoded.data(), encoded.size()); pixelFile.buffer.AddCompressedBlock(payload);
        } else {
            const unsigned char header[]{'G','B','X',6,0,'B','U',static_cast<unsigned char>(mode == 3 ? 'C' : 'U'),'R'};
            pixelFile.buffer.WriteAll(header, sizeof header); natural(pixelFile.buffer, 0x09045000u);
            natural(pixelFile.buffer, 0); natural(pixelFile.buffer, 1); natural(pixelFile.buffer, 0);
            CClassicBufferMemory body; natural(body, assembly.size()); body.WriteAll(assembly.data(), assembly.size());
            if (mode == 3) pixelFile.buffer.AddCompressedBlock(body);
            else pixelFile.buffer.WriteAll(body.Data(), body.GetActualSize());
        }
        const char *names[]{"LegacyPixel.Psh.Txt", "LegacyPixel.Psh.Cry", "LegacyPixel.Gbx", "LegacyPixelCompressed.Gbx"};
        auto *fid = file(names[mode], pixelFile); CMwNod *raw = nullptr;
        Check(fid->LoadNode(raw) == 1, "Psh file/archive loader failed");
        CMwNodRef<CPlugFileGPU> ps(dynamic_cast<CPlugFileGPU *>(raw));
        Check(ps && ps->ClassId() == 0x09045000u && ps->IsReady() &&
              ps->Text().String() == assembly, "Psh import compiled at the wrong lifecycle step");
        CPlugShaderPass pass; std::string error;
        pass.SetSourceFid(0, vertexFid); pass.SetSourceFid(1, fid); pass.LoadGpuFromFiles();
        Check(pass.FileGpu(0) == vs.Get() && pass.FileGpu(1) == ps.Get(), "Psh pass lost file identities");
        auto pipeline = AuthoredShaderPipeline::Create(pass, &error);
        if (!pipeline) throw std::runtime_error(error);
        target.Geometry(pipeline->Shaders()); const BindingSnapshot before;
        auto bound = pipeline->BindNative(pass, {}, {}, &error);
        if (!bound) throw std::runtime_error(error);
        target.Draw({0.25f, 0.5f, 0.75f, 1});
        bound.reset(); before.Verify(); fid->SetVirtualLoader(nullptr, 0);
    }
    Check(created == 9 && pixelFile.opens == 8 && pixelFile.closes == 8,
          "Psh file graph lost buffer ownership");
    const auto string = [&](CClassicBufferMemory &bytes, const std::string &value) {
        natural(bytes, value.size()); bytes.WriteAll(value.data(), value.size());
    };
    const auto id = [&](CClassicBufferMemory &bytes, const char *value) {
        natural(bytes, 0x40000000u); string(bytes, value);
    };
    const std::array<float, 4> customColor{0.25f, 0.5f, 1, 1}, archivedColor{1, 0.5f, 0.25f, 1};
    for (unsigned mode = 0; mode < 4; ++mode) {
        const bool inlinePrograms = mode >= 2, compressed = mode & 1;
        Loader passFile;
        passFile.allowReferences = true;
        const std::string pixelName = "PassPixel" + std::to_string(mode) + ".PHlsl.Txt";
        CSystemFidFile *pixelFid = nullptr;
        if (!inlinePrograms) {
            pixelFile.buffer.Empty();
            const std::string source = "// DTwkPSkipMap_Diffuse\nfloat4 RgbTint; ps_3_0 float4 psMain():COLOR0{\n"
                "#if DTwkPSkipMap_Diffuse\nreturn RgbTint;\n#else\nreturn float4(1,0,1,1);\n#endif\n}";
            pixelFile.buffer.WriteAll(source.data(), source.size()); pixelFid = file(pixelName.c_str(), pixelFile);
        }
        const std::string passName = "AuthoredPass" + std::to_string(mode) + ".Gbx";
        auto *passFid = file(passName.c_str(), passFile);
        const unsigned char header[]{'G','B','X',6,0,'B','U',static_cast<unsigned char>(compressed ? 'C' : 'U'),'R'};
        passFile.buffer.WriteAll(header, sizeof header);
        for (u32 word : {0x09067000u, 0u, 3u, inlinePrograms ? 0u : 2u}) natural(passFile.buffer, word);
        if (!inlinePrograms) {
            natural(passFile.buffer, 0); natural(passFile.buffer, 0);
            unsigned index = 0;
            for (const auto &name : {std::string("FileVertex.VHlsl.Txt"), pixelName}) {
                natural(passFile.buffer, 1); string(passFile.buffer, name);
                natural(passFile.buffer, ++index); natural(passFile.buffer, 1); natural(passFile.buffer, 0);
            }
        }
        CClassicBufferMemory body;
        for (u32 word : {0x0906700au, 1u, 3u}) natural(body, word);
        id(body, "Diffuse");
        for (unsigned stage = 0; stage < 2; ++stage) {
            natural(body, inlinePrograms ? 0 : 1); natural(body, stage + 1);
            if (inlinePrograms) {
                natural(body, stage ? 0x09077000u : 0x09074000u);
                string(body, stage ? "float4 RgbTint; ps_3_0 float4 psMain():COLOR0{return RgbTint;}" :
                       "vs_3_0 float4 vsMain(float4 p:POSITION):POSITION{return p;}");
            }
            natural(body, inlinePrograms && stage ? 1 : 0);
            if (inlinePrograms && stage) {
                id(body, "Tint"); for (u32 word : {4u, 1u, 1u, 0u}) natural(body, word);
            }
            natural(body, inlinePrograms && stage ? 1 : 0);
            if (inlinePrograms && stage) body.WriteAll(archivedColor.data(), sizeof archivedColor);
        }
        natural(body, 0xfacade01u);
        if (compressed) passFile.buffer.AddCompressedBlock(body);
        else passFile.buffer.WriteAll(body.Data(), body.GetActualSize());
        CPlugMaterialCustom::SGpuFx tint;
        tint.SetId(CMwId::CreateFromLocalName("Tint")); tint.SetDefault(false);
        tint.SetComponentCount(1); tint.RegisterAt(0) = customColor;
        CSystemFidParameters parameters; parameters.AddParam(tint);
        CMwNod *raw = nullptr;
        {
            CSystemFidParameters::Scope scope(parameters, 1);
            Check(passFid->LoadNode(raw) == 1, "Parameterized GPU pass archive failed");
        }
        CMwNodRef<CPlugShaderPass> pass(dynamic_cast<CPlugShaderPass *>(raw));
        Check(bool(pass), "Archive did not produce a shader pass");
        pass->LoadGpuFromFiles();
        Check(pass->FileGpu(0) && pass->FileGpu(1) && pass->FileGpu(0)->IsReady() && pass->FileGpu(1)->IsReady(),
              "Archived pass did not compile its GPU graph");
        {
            CPlugShaderGeneric shader; shader.AddPass(pass.Get());
            CSystemFidParameters collected; collected.SetInclusiveDefaultsOnly();
            CFastBuffer<CMwNod::SManuallyLoadedFid> dependencies;
            shader.ApplyFidParameters(&CSystemFidParameters::Empty, &collected, dependencies);
            shader.CheckGeometryRequirement();
            Check(shader.Requirement().GeometryDeclarations() == 1u && !shader.RequiresVertexNormal(),
                  "Archived authored shaders retained guessed fixed-function normals");
            Check(!shader.ParamId_CanPreLightV() && !shader.ParamId_CanShadow(),
                  "Real imported GPU capability queries invented declarations");
            Check(shader.ParamId_CanParameterize(CMwId::CreateFromLocalName("PlaneDToAlpha")) == !inlinePrograms,
                  "Real source declaration did not control vertex-only parameterization");
            Check(dependencies.size() == (inlinePrograms ? 0u : 2u), "Archive GPU dependency count");
            if (!inlinePrograms)
                Check(dependencies[0].fid == vertexFid && dependencies[1].fid == pixelFid &&
                      dependencies[0].skipChild == 0u && dependencies[1].skipChild == 0u,
                      "Real archive GPUs did not report their bound file dependencies");
        }
        std::string error; auto pipeline = AuthoredShaderPipeline::Create(*pass, &error);
        if (!pipeline) throw std::runtime_error(error);
        target.Geometry(pipeline->Shaders()); const BindingSnapshot before;
        auto binding = pipeline->BindNative(*pass, {}, {}, &error);
        if (!binding) throw std::runtime_error(error);
        target.Draw(inlinePrograms ? archivedColor : customColor);
        binding.reset(); before.Verify();
        pass = nullptr; passFid->SetVirtualLoader(nullptr, 0);
        if (pixelFid) pixelFid->SetVirtualLoader(nullptr, 0);
    }
    vertexFid->SetVirtualLoader(nullptr, 0);
}

NativeWorldResources::Options ResourceOptions() {
    NativeWorldResources::Options options;
    options.capabilities.deviceType = 1;
    options.capabilities.vertexShaderVersion = 0xfffe0300u;
    options.capabilities.pixelShaderVersion = 0xffff0300u;
    options.capabilities.supportedDevice = 0x3ff04u;
    options.parameters.supportedDevice = 3;
    options.supportedDevice = {PlugRenderDevice_PC3, 0xffu, PlugRenderQuality_VHigh};
    return options;
}

void TestResourceScopes() {
    const auto deviceWord = [] {
        const auto d = CPlugMaterial::SupportedDevice();
        return (u32(d.device) << 16u) | (d.subDevice << 8u) | u32(d.quality);
    };
    auto *outerEngine = CSystemEngine::GetCurrent();
    const auto outerDevice = deviceWord(), outerShadow = CPlugShaderApply::ShadowQuality();
    auto options = ResourceOptions();
    auto first = std::make_unique<NativeWorldResources>(std::vector<NativeWorldResources::Mount>{}, options);
    options.supportedDevice = {PlugRenderDevice_PC1, 0x42u, PlugRenderQuality_Low};
    options.shadowQuality = 7;
    NativeWorldResources second({}, options);
    {
        auto scope = first->Enter();
        auto *engine = CSystemEngine::GetCurrent();
        Check(engine != outerEngine && deviceWord() == 0x3ff04u && CPlugShaderApply::ShadowQuality() == 0,
              "World resource settings not installed");
        auto moved = std::move(scope);
        first.reset();
        try {
            auto nested = second.Enter();
            Check(CSystemEngine::GetCurrent() != engine && deviceWord() == 0x14201u && CPlugShaderApply::ShadowQuality() == 7,
                  "Nested resource settings leaked between owners");
            throw std::runtime_error("scope unwind");
        } catch (const std::runtime_error &error) {
            Check(std::string(error.what()) == "scope unwind", error.what());
        }
        Check(CSystemEngine::GetCurrent() == engine && deviceWord() == 0x3ff04u && CPlugShaderApply::ShadowQuality() == 0,
              "Moved resource scope lost lifetime or unwind restoration");
    }
    Check(CSystemEngine::GetCurrent() == outerEngine && deviceWord() == outerDevice &&
          CPlugShaderApply::ShadowQuality() == outerShadow, "Resource scope altered legacy globals");
    NativeWorldResources::Material empty;
    Check(!empty && !empty.Shader(), "Empty material handle state");
    bool rejected = false;
    try { auto invalid = empty.Enter(); } catch (const std::logic_error &) { rejected = true; }
    Check(rejected, "Empty material admitted a resource scope");
}

std::size_t worldUvWords = 0;
std::size_t worldGridCases = 0, worldLegacyGridMismatches = 0;
std::size_t worldSamplerWords = 0;
void TestRetainedWorldSamplers(Target &target, NativeWorldResources::Material material) {
    if (worldSamplerWords) return;
    auto owner = material.Enter();
    auto *shader = dynamic_cast<CPlugShaderApply *>(material.Shader());
    Check(shader != nullptr, "World sampler shader type");
    shader->RemovePasses(); shader->RemoveTextureApplys(); shader->SetFuncShader(nullptr);
    auto caps = ResourceOptions().capabilities;
    auto vertexSource = Source(false, "vs_3_0 float4 vsMain(float4 p:POSITION):POSITION{return p;}");
    auto pixelSource = Source(true,
        "sampler2D MapShared:register(s5); ps_3_0 float4 psMain():COLOR0{return tex2D(MapShared,float2(.5,.5));}");
    vertexSource.profile.clear(); pixelSource.profile.clear();
    auto vertex = MakeMwNod<AuthoredShaderGpu>(std::move(vertexSource), caps);
    auto pixel = MakeMwNod<AuthoredShaderGpu>(std::move(pixelSource), caps);
    std::string error;
    if (!vertex->Compile(0, &error) || !pixel->Compile(0, &error)) throw std::runtime_error(error);
    std::array<CMwNodRef<CPlugBitmap>, 2> bitmaps;
    std::array<std::unique_ptr<AuthoredWorldPass>, 2> world;
    for (unsigned i = 0; i < 2; ++i) {
        auto pass = MakeMwNod<CPlugShaderPass>();
        if (!pass->SetFileGpu(0u, vertex, &error) || !pass->SetFileGpu(1u, pixel, &error)) throw std::runtime_error(error);
        shader->AddPass(pass);
        bitmaps[i] = new CPlugBitmap;
        shader->AddTextureApply(bitmaps[i], 1u, 0u)->SetSamplerName(CMwId::CreateFromLocalName("Shared"));
        world[i] = AuthoredWorldPass::Create(material, i, &error);
        Check(bool(world[i]), error.c_str());
        const auto &contract = world[i]->Inputs();
        Check(contract.precedingSamplers == i && contract.samplers.size() == 1 &&
              contract.samplers[0].declaration == 0 && contract.samplers[0].bitmapIndex == i &&
              contract.samplers[0].reflected.slot == 5 && contract.samplers[0].reflected.name == "Shared",
              "Typed world contract lost declaration order or used a hardware slot as an ordinal");
        Check(contract.stages[0].inputs.size() == 1 &&
              contract.stages[0].inputs[0].name == "POSITION" &&
              contract.stages[1].bindings.samplers.size() == 1,
              "Typed world contract lost compiled stream/resource requirements");
    }
    auto uv = MakeMwNod<CFuncShaderLayerUV>();
    uv->SetSignalType(4u); uv->SetLayerName("Shared");
    uv->Parameters() = {0x3f800000u, 0x40000000u, 0u, 0u, 0x3f000000u, 0x3e800000u};
    shader->SetFuncShader(uv);
    Check(world[0]->UpdateUvFunctions(0u, &error), error.c_str());
    NativeAuthoredValueRequest request;
    request.definition = 154u; request.name = NativeAuthoredBuiltinRegistry()[154].name;
    request.bank = AuthoredConstantBank::Float;
    std::array<NativeAuthoredWords, 2> words;
    Check(world[1]->LoadUvConstants(request, words.data(), 2), "Second pass UV load");
    Check(words == std::array<NativeAuthoredWords, 2>{{{0x3f800000u,0,0,0},{0,0x3f800000u,0,0}}},
          "Second pass reused the first pass's UV matrix");
    const auto retainedUv = words;
    uv->SetSignalType(5u);
    Check(!world[0]->UpdateUvFunctions(42u, &error), "Unqualified world UV signal accepted");
    uv->SetSignalType(4u); uv->SetInputId(CMwId::CreateFromLocalName("ExternalInput"));
    Check(!world[0]->UpdateUvFunctions(42u, &error), "Missing external world UV input accepted");
    uv->SetInputId(CMwId());
    Check(world[1]->LoadUvConstants(request, words.data(), 2) && words == retainedUv,
          "Rejected UV function changed another pass's transform");
    GLuint indices = 0; std::array<GLuint, 2> textures{};
    glGenBuffers(1, &indices); glBindVertexArray(target.vao); glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, indices);
    constexpr std::uint32_t triangle[]{0,1,2};
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof triangle, triangle, GL_STATIC_DRAW);
    glGenTextures(2, textures.data());
    const std::array<std::array<float, 4>, 2> colors{{{1,.5f,.25f,1},{.25f,.75f,1,.5f}}};
    for (unsigned i = 0; i < 2; ++i) {
        glActiveTexture(GL_TEXTURE7); glBindTexture(GL_TEXTURE_2D, textures[i]);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, 1, 1, 0, GL_RGBA, GL_FLOAT, colors[i].data());
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    }
    const AuthoredVertexStream stream{EPlugVDcl_Position, EPlugVDclType_Float4, target.vertices, 16, 0};
    AuthoredWorldPass::Draw draw;
    draw.streams = &stream; draw.streamCount = 1; draw.indices = indices; draw.count = 3;
    unsigned selected = 0;
    draw.texture = [&](const NativeAuthoredSampler &sampler, CPlugBitmapAddress &address)
            -> std::optional<AuthoredShaderTextureBinding> {
        Check(sampler.slot == 5u && sampler.name == "Shared" && address.Bitmap() == bitmaps[selected],
              "World sampler confused a reflected slot, a repeated name or a preceding pass");
        return AuthoredShaderTextureBinding{0u, textures[selected], 0u};
    };
    const BindingSnapshot before;
    for (selected = 0; selected < 2; ++selected) {
        glClearBufferfv(GL_COLOR, 0, std::array<float, 4>{-1,-1,-1,-1}.data());
        if (!world[selected]->DrawElements(draw, &error)) throw std::runtime_error(error);
        before.Verify();
        std::array<std::array<float, 4>, 64> pixels;
        glReadPixels(0, 0, 8, 8, GL_RGBA, GL_FLOAT, pixels.data());
        for (const auto &value : pixels)
            Check(std::memcmp(value.data(), colors[selected].data(), sizeof value) == 0, "Wrong pass texture reached the GPU");
        worldSamplerWords += 256;
    }
    pixel->SetSourceText("ps_3_0 float4 psMain():COLOR0{return 1;}");
    Check(pixel->Compile(1, &error), error.c_str());
    Check(!world[0]->DrawElements(draw, &error), "Stale world program publication accepted"); before.Verify();
    shader->RemovePasses();
    const auto unchanged = words;
    Check(!world[0]->DrawElements(draw, &error) && !world[0]->UpdateUvFunctions(0u, &error) &&
          !world[0]->LoadUvConstants(request, words.data(), 2) && words == unchanged,
          "Removed world pass remained usable"); before.Verify();
    glDeleteBuffers(1, &indices); glDeleteTextures(2, textures.data());
}
void TestRetainedWorldUv(AuthoredWorldPass &world, const char *fixture) {
    if (!fixture || worldUvWords) return;
    auto *shader = dynamic_cast<CPlugShaderApply *>(&world.Shader());
    Check(shader != nullptr, "Retained UV requires an apply shader fixture");
    const bool addedLayer = shader->GetBitmapAdrToRenderCount() == 0u;
    if (addedLayer) shader->AddTextureApply(nullptr, 1u, 0u);
    auto *layer = world.Shader().GetBitmapAdrToRenderFromId(0u);
    if (!layer || (layer->UvState() & 255u) == 13u) return;
    std::ifstream input(fixture); Check(bool(input), "Missing world function fixture");
    std::vector<std::vector<u32>> records;
    std::map<u32, std::array<u32, 2>> clocks;
    std::string line;
    while (std::getline(input, line)) {
        if (line.size() < 2 || (line[0] != 'T' && line[0] != 'U')) continue;
        std::istringstream fields(line.substr(2)); std::vector<u32> words; u32 word;
        while (fields >> std::hex >> word) words.push_back(word);
        if (line[0] == 'U') records.push_back(std::move(words));
        else {
            Check(words.size() == 9, "World time fixture length");
            if (words[4] == 0 && std::isfinite(NativeFunctionShaderUv::Real(words[2])) &&
                    NativeFunctionShaderUv::Real(words[2]) > 0)
                clocks.emplace(words[6], std::array<u32, 2>{words[1], words[2]});
        }
    }
    CMwNodRef<CFuncShader> previous(world.Shader().GetFuncShader());
    const auto name = layer->SamplerName();
    layer->SetSamplerName(CMwId::CreateFromLocalName("WorldUvQualification"));
    for (const auto &w : records) {
        Check(w.size() == 66, "World UV fixture length");
        const auto clock = clocks.find(w[2]);
        if ((w[1] & 255u) > 4u || !w[4] || w[5] >= w[3] || clock == clocks.end()) continue;
        auto function = MakeMwNod<CFuncShaderLayerUV>();
        function->SetSignalType(w[1] & 255u); function->SetSignalModifiers(w[1]);
        std::copy_n(w.begin() + 6, 6, function->Parameters().begin());
        function->PreComputeWhenDirty(); function->SetLayerName("WorldUvQualification");
        function->SetPeriod(NativeFunctionShaderUv::Real(clock->second[1]));
        world.Shader().SetFuncShader(function);
        std::string error;
        if (!world.UpdateUvFunctions(clock->second[0], &error)) throw std::runtime_error(error);
        NativeAuthoredValueRequest request;
        request.definition = 154u; request.bank = AuthoredConstantBank::Float;
        request.name = NativeAuthoredBuiltinRegistry()[154].name;
        std::array<NativeAuthoredWords, 2> actual;
        Check(world.LoadUvConstants(request, actual.data(), actual.size()), "Retained UV load failed");
        const std::array<NativeAuthoredWords, 2> expected{{{w[44], w[45], 0u, w[48]}, {w[46], w[47], 0u, w[49]}}};
        Check(actual == expected, "Retained UV clock/function/register words differ from original instructions");
        worldUvWords += 8;
        if ((w[1] & 255u) == 3u) {
            ++worldGridCases;
            // The previous world GLSL fixes its atlas to 4 columns, 1 row.
            // Native payloads, not a fitted replacement, determine this shape.
            worldLegacyGridMismatches += w[44] != 0x3e800000u || w[47] != 0x3f800000u;
        }
        const auto unchanged = actual; request.definition = 43u;
        Check(!world.LoadUvConstants(request, actual.data(), actual.size()) && actual == unchanged,
              "Unavailable world light silently became a UV constant");
    }
    world.Shader().SetFuncShader(previous); layer->SetSamplerName(name);
    if (addedLayer) shader->RemoveTextureApplyAt(0u);
    Check(worldUvWords != 0, "No native time/UV pairs tested");
    Check(worldGridCases && worldLegacyGridMismatches, "Hardcoded atlas negative control did not distinguish native data");
}

unsigned TestOwnedGraphPixels(Target &target, const std::array<std::string_view, 5> &blobs, unsigned passes,
                             const char *uvFixture) {
    auto pack = std::make_shared<CPlugFilePack>();
    pack->folders = {{UINT32_MAX, "Graphs\\"}};
    auto commonPack = std::make_shared<CPlugFilePack>();
    commonPack->folders = {{UINT32_MAX, "Media\\"}, {0, "Text\\"}, {1, "VHlsl\\"}, {1, "PHlsl\\"}};
    const auto append = [&](CPlugFilePack &archive, u32 folder, const char *name, u32 type, std::string_view bytes, bool hashed = false) {
        CPlugFileFidContainer_SFileDesc file;
        file.folderIndex = folder; file.name = name; file.classId = type;
        file.flags = CPlugFileFidContainer_SFileDesc::ForceNoCryptFlag | u32(hashed);
        if (hashed) {
            CFastString hash;
            InstalledPackFidSource::HashFileName(CFastStringInt(name)).GetUtf8(hash, 0); file.name = hash.String();
        }
        file.offsetRel = static_cast<u32>(archive.bytes.Size());
        file.uncompressedSize = file.compressedSize = static_cast<u32>(bytes.size());
        Check(archive.bytes.Append(bytes.data(), bytes.size()), "Owned pack payload");
        archive.files.push_back(std::move(file));
    };
    append(*pack, 0, "Root0.Shader.Gbx", 0x09026000u, blobs[0]);
    append(*pack, 0, "Root1.Shader.Gbx", 0x09026000u, blobs[1], true);
    append(*pack, 0, "Source.VHlsl.Txt", 0x09074000u,
        "#include <Common.VHlsl.Txt>\n#include \"Local.txt\"\n"
        "// DGbxGenCodePC3_VS_Shadow\n"
        "vs_3_0 float4 vsMain(float4 p:POSITION):POSITION{return Local(CommonVertex(p));}");
    append(*pack, 0, "Source.PHlsl.Txt", 0x09077000u,
        "#include <Common.PHlsl.Txt>\n// DGbxPDefinedPC3_IsNight\nfloat4 RgbTint;\n"
        "// DGbxGenCodePC3_PS_Shadow\n#if DGbxPDefinedPC3_Shadow\nsampler2D MapGbxShadow0;\n#endif\n"
        "ps_3_0 float4 psMain():COLOR0{\n#if DGbxPDefinedPC3_Shadow\n"
        "return tex2D(MapGbxShadow0, float2(0.5,0.5));\n#elif DGbxPDefinedPC3_IsNight\n"
        "return CommonPixel(float4(1,0.25,0.5,1));\n#else\nreturn CommonPixel(RgbTint);\n#endif\n}", true);
    append(*pack, 0, "Replacement.Texture.Gbx", 0x09011000u, blobs[4]);
    append(*pack, 0, "Local.txt", 0x09031000u, "#include \"Leaf.txt\"\nfloat4 Local(float4 p){return Leaf(p);}");
    append(*pack, 0, "Leaf.txt", 0x09031000u, "float4 Leaf(float4 p){return p;}", true);
    append(*commonPack, 2, "Common.VHlsl.txt", 0x09074000u, "float4 CommonVertex(float4 p){return p;}");
    commonPack->files.back().flags |= 2u;
    append(*commonPack, 3, "Common.PHlsl.txt", 0x09077000u, "float4 CommonPixel(float4 p){return p;}");
    commonPack->files.back().flags |= 2u;
    for (unsigned index = 0; index < 2; ++index) {
        CClassicBufferMemory material;
        const auto word = [&](u32 value) {
            unsigned char bytes[4]; for (unsigned i = 0; i < 4; ++i) bytes[i] = value >> (8 * i);
            material.WriteAll(bytes, sizeof bytes);
        };
        const unsigned char header[] = {'G','B','X',6,0,'B','U','U','R'};
        material.WriteAll(header, sizeof header); word(0x09079000u); word(0); word(3);
        word(2); word(0); word(0);
        const std::string shader = "Root" + std::to_string(index) + ".Shader.Gbx";
        for (u32 ref = 1; ref <= 2; ++ref) {
            word(1); word(shader.size()); material.WriteAll(shader.data(), shader.size()); word(ref); word(1); word(0);
        }
        // Material+13 and device record layout are independently native-proven
        // by material_node_archive_native.tsv; the child graphs are native saves.
        for (u32 value : {0x0907900du, UINT32_MAX, 1u, 0x04ab0003u, 1u, 1u, 1u, 2u, 0u, 0xfacade01u}) word(value);
        append(*pack, 0, index ? "Custom.Material.Gbx" : "Main.Material.Gbx", 0x09079000u,
               {reinterpret_cast<const char *>(material.Data()), material.GetActualSize()}, index != 0);
    }
    std::weak_ptr<const CPlugFilePack> retained = pack, retainedCommon = commonPack;
    auto owner = std::make_unique<NativeWorldResources>(
        std::vector<NativeWorldResources::Mount>{{commonPack, true}, {pack, false}}, ResourceOptions());
    auto other = std::make_unique<NativeWorldResources>(
        std::vector<NativeWorldResources::Mount>{{commonPack, true}, {pack, false}}, ResourceOptions());
    pack.reset(); commonPack.reset();
    std::string error;
    Check(!owner->LoadMaterial("Graphs\\Missing.Material.Gbx", &error) && !error.empty(), "Missing owned material accepted");
    Check(!owner->LoadMaterial("Graphs\\Root0.Shader.Gbx", &error) && !error.empty(), "Non-material resource accepted");
    CSystemFidParameters empty, customized, night;
    CPlugMaterialCustom::SGpuFx tint;
    tint.SetId(CMwId::CreateFromLocalName("Tint")); tint.SetDefault(false); tint.SetComponentCount(4);
    tint.RegisterAt(0) = {1, 0.5f, 0.25f, 1}; customized.AddParam(tint);
    night.AddParam(CSystemFidParameters::SParam_Id(CMwId::CreateFromLocalName("IsNight"), 1u, AnyAssetAudience(), 0));
    const auto load = [&](const char *path, const CSystemFidParameters &parameters) {
        CSystemFidParameters::Scope scope(parameters, 0);
        auto material = owner->LoadMaterial(path, &error);
        Check(bool(material) && error.empty(), error.c_str());
        return material;
    };
    auto day = load("Graphs\\Main.Material.Gbx", empty);
    auto custom = load("Graphs\\Custom.Material.Gbx", customized);
    auto dark = load("Graphs\\Main.Material.Gbx", night);
    auto repeated = load("graphs\\MAIN.material.gbx", empty);
    Check(day.Get() == repeated.Get() && day.Get() != dark.Get(), "Owner bypassed native parameterized material identity");
    auto separate = other->LoadMaterial("Graphs\\Main.Material.Gbx", &error);
    Check(separate && separate.Get() != day.Get(), "World owners shared canonical identities");
    for (const auto &material : {day, dark, repeated}) {
        auto *shader = material.Shader();
        Check(shader && owner->IsSource(shader->fid, "graphs\\ROOT0.shader.gbx"),
              "Parameterized shader lost its canonical source");
        Check(!owner->IsSource(shader->fid, "Graphs\\Root1.Shader.Gbx") &&
              !owner->IsSource(shader->fid, "Graphs\\Missing.Shader.Gbx") &&
              !owner->IsSource(shader->fid, "Root0.Shader.Gbx") &&
              !owner->IsSource(shader->fid, ""), "Different shader source admitted");
        for (u32 stage = 0; stage < 2; ++stage) {
            const auto *pass = shader->GetPassToRender(0);
            const char *source = stage ? "Graphs\\Source.PHlsl.Txt" : "Graphs\\Source.VHlsl.Txt";
            Check(owner->IsSource(pass->SourceFid(stage), source) &&
                  owner->IsSource(pass->FileGpu(stage)->fid, source),
                  "Parameterized GPU lost its canonical source");
        }
    }
    Check(owner->IsSource(custom.Shader()->fid, "Graphs\\Root1.Shader.Gbx") &&
          !owner->IsSource(custom.Shader()->fid, "Graphs\\Root0.Shader.Gbx") &&
          !owner->IsSource(separate.Shader()->fid, "Graphs\\Root0.Shader.Gbx") &&
          !owner->IsSource(nullptr, "Graphs\\Root0.Shader.Gbx"),
          "Source validation confused hashed, foreign or missing FIDs");
    CFastString selectedHash;
    InstalledPackFidSource::HashFileName(CFastStringInt("Root1.Shader.Gbx")).GetUtf8(selectedHash, 0);
    const auto selectedSource = std::string("Graphs\\") + selectedHash.String();
    Check(owner->IsSelectedSource(custom.Shader()->fid, selectedSource) &&
          !owner->IsSource(custom.Shader()->fid, selectedSource) &&
          !owner->IsSelectedSource(custom.Shader()->fid, "Graphs\\Root1.Shader.Gbx") &&
          owner->IsSelectedSource(day.Shader()->fid, "Graphs\\Root0.Shader.Gbx") &&
          owner->IsSelectedSource(dark.Shader()->fid, "Graphs\\Root0.Shader.Gbx") &&
          !owner->IsSelectedSource(separate.Shader()->fid, "Graphs\\Root0.Shader.Gbx") &&
          !owner->IsSelectedSource(custom.Shader()->fid, "Graphs\\Root0.Shader.Gbx") &&
          !owner->IsSelectedSource(nullptr, selectedSource),
          "Selected source validation confused logical names, parameters or foreign owners");
    // Draw after the load-time parameter scopes have gone away, including in
    // the presence of a conflicting caller: the selected graph is retained.
    const auto draw = [&](const NativeWorldResources::Material &material, const std::array<float, 4> &color) {
        CSystemFidParameters::Scope conflicting(night, 0);
        auto scope = material.Enter();
        auto *shader = material.Shader();
        Check(shader && shader->GetPassToRenderCount() == passes, "Owned graph pass count");
        const auto &pass = *shader->GetPassToRender(0);
        for (unsigned stage = 0; stage < 2; ++stage) {
            if (!pass.FileGpu(stage)) {
                auto *source = dynamic_cast<CSystemFidFile *>(TmnfFormat::ShaderPassArchiveCodec::Pipelines(pass)[stage].source);
                CFastStringInt name; if (source) source->GetFullName(name, 1, 0);
                CFastString text; name.GetUtf8(text, 0);
                CMwNod *raw = nullptr;
                const int result = source ? source->LoadNode(raw) : 0;
                CMwNodRef<CMwNod> diagnostic(raw);
                if (auto *gpu = dynamic_cast<AuthoredShaderGpu *>(raw)) gpu->Compile(1, &error);
                throw std::runtime_error("Owned GPU missing: " + std::string(text.String()) + " result=" +
                    std::to_string(result) + " raw=" + std::to_string(raw != nullptr) + " compiler=" + error);
            }
            Check(dynamic_cast<AuthoredShaderGpu *>(pass.FileGpu(stage)) != nullptr, "Owned GPU factory was not used");
            if (auto *gpu = dynamic_cast<AuthoredShaderGpu *>(pass.FileGpu(stage)); gpu && !gpu->IsReady()) {
                gpu->Compile(1, &error);
                throw std::runtime_error("Owned stage " + std::to_string(stage) + " was not ready: " + error);
            }
        }
        auto pipeline = AuthoredShaderPipeline::Create(pass, &error);
        if (!pipeline) throw std::runtime_error(error);
        target.Geometry(pipeline->Shaders()); const BindingSnapshot before;
        auto binding = pipeline->BindNative(pass, {}, {}, &error);
        if (!binding) throw std::runtime_error(error);
        target.Draw(color); binding.reset(); before.Verify();
        auto *vertex = dynamic_cast<AuthoredShaderGpu *>(pass.FileGpu(0));
        auto *pixel = dynamic_cast<AuthoredShaderGpu *>(pass.FileGpu(1));
        Check(vertex && pixel && vertex->Includes().dependencies.size() == 2 && pixel->Includes().dependencies.empty() &&
              vertex->Includes().missing.empty() && pixel->Includes().missing.empty(), "Owned local/common include tracking");
        auto world = AuthoredWorldPass::Create(material, 0u, &error);
        Check(bool(world), error.c_str());
        TestRetainedWorldUv(*world, uvFixture);
        Check(!AuthoredWorldPass::Create(material, passes, &error), "Missing world pass accepted");
        Check(world->UpdateUvFunctions(1000u, &error), error.c_str());
        GLuint indices = 0; glGenBuffers(1, &indices);
        const auto previousIndices = Get(GL_ELEMENT_ARRAY_BUFFER_BINDING);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, indices);
        constexpr std::uint32_t triangle[]{UINT32_MAX, 0, 1, 2};
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof triangle, triangle, GL_STATIC_DRAW);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLuint>(previousIndices));
        const AuthoredVertexStream stream{EPlugVDcl_Position, EPlugVDclType_Float4, target.vertices, 16, 0};
        AuthoredWorldPass::Draw indexed;
        indexed.streams = &stream; indexed.streamCount = 1;
        indexed.indices = indices; indexed.count = 3; indexed.indexByteOffset = sizeof(std::uint32_t);
        const BindingSnapshot saved;
        const auto savedVao = Get(GL_VERTEX_ARRAY_BINDING), savedArray = Get(GL_ARRAY_BUFFER_BINDING);
        glClearBufferfv(GL_COLOR, 0, std::array<float, 4>{-1,-1,-1,-1}.data());
        Check(world->DrawElements(indexed, &error), error.c_str()); saved.Verify();
        Check(Get(GL_VERTEX_ARRAY_BINDING) == savedVao && Get(GL_ARRAY_BUFFER_BINDING) == savedArray,
              "World draw did not restore geometry");
        std::array<std::array<float, 4>, 64> pixels;
        glReadPixels(0, 0, 8, 8, GL_RGBA, GL_FLOAT, pixels.data());
        for (const auto &value : pixels)
            Check(std::memcmp(value.data(), color.data(), sizeof color) == 0, "World draw lost retained custom/night FX");
        indexed.indexByteOffset = 1;
        Check(!world->DrawElements(indexed, &error), "Misaligned world indices accepted"); saved.Verify();
        indexed.indexByteOffset = 0; indexed.streamCount = 0;
        Check(!world->DrawElements(indexed, &error), "Missing world geometry accepted"); saved.Verify();
        Check(Get(GL_VERTEX_ARRAY_BINDING) == savedVao && Get(GL_ARRAY_BUFFER_BINDING) == savedArray,
              "Failed world draw changed geometry");
        glDeleteBuffers(1, &indices);
    };
    draw(day, {0.25f, 0.5f, 1, 1}); draw(custom, {1, 0.5f, 0.25f, 1}); draw(dark, {1, 0.25f, 0.5f, 1});
    unsigned shadowDraws = 0;
    if (passes == 1) {
        auto scope = owner->Enter();
        auto *source = day.Shader();
        Check(source->ParamId_CanShadow(), "Owned source lacks shadow parameter capability");
        std::array<CMwNodRef<CPlugBitmap>, 2> maps;
        std::array<GLuint, 2> textures{};
        const std::array<std::array<float, 4>, 2> colors{{{0.25f, 0.5f, 0.75f, 1}, {1, 0.75f, 0.5f, 0.25f}}};
        glGenTextures(2, textures.data());
        for (unsigned i = 0; i < 2; ++i) {
            maps[i] = new CPlugBitmap;
            auto *image = new CPlugFileGen; image->GenPixels(1, 1, 4, 0, 1); maps[i]->SetImage(image);
            glActiveTexture(GL_TEXTURE7); glBindTexture(GL_TEXTURE_2D, textures[i]);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, 1, 1, 0, GL_RGBA, GL_FLOAT, colors[i].data());
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        }
        CWorldShaderShadowCache::SVolume volume{0x02345000u, 1u, maps[0], maps[1]};
        CWorldShaderShadowCache::SViewport viewport;
        viewport.shadowQuality = 1;
        auto *specialized = owner->CreateShadowShader(*source, 3u, *source, volume, viewport);
        Check(specialized && specialized != source, "Owned shadow context did not reload its FID");
        Check(specialized->fid && specialized->fid->Parameters().GetParamIdValue(CMwId::CreateFromLocalName("Shadow")) == 0x02345001u,
              "Shadow reload dropped native identity bits");
        auto *layer = specialized->GetLayer(specialized->FindLayerIndexByName(CMwId::CreateFromLocalName("GbxShadow0")));
        Check(layer && layer->Bitmap() == maps[1] && ((layer->SamplerFlags() >> 1u) & 3u) == 1u,
              "Specialized layer did not receive native bitmap/filter");
        const auto &pass = *specialized->GetPassToRender(0);
        Check(pass.FileGpu(0) != source->GetPassToRender(0)->FileGpu(0) &&
              pass.FileGpu(1) != source->GetPassToRender(0)->FileGpu(1), "Shadow reload reused unparameterized GPUs");
        auto pipeline = AuthoredShaderPipeline::Create(pass, &error);
        if (!pipeline) throw std::runtime_error(error);
        target.Geometry(pipeline->Shaders());
        for (unsigned i = 0; i < 2; ++i) {
            volume.flags = i;
            Check(owner->ShadowCache().Bind(*source, 3u, {&volume}, viewport) == specialized,
                  "Rebinding lost specialized shader identity");
            NativeAuthoredStageResources pixel;
            pixel.texture = [&](const auto &sampler) -> std::optional<AuthoredShaderTextureBinding> {
                Check(sampler.name == "GbxShadow0" && sampler.dimension == 1, "Shadow sampler publication");
                const auto index = specialized->FindLayerIndexByName(CMwId::CreateFromLocalName(sampler.name.c_str()));
                Check(owner->ShadowCache().Keeper(*specialized).boundBitmaps.at(index) == maps[i],
                      "Shadow draw used stale archived bitmap");
                return AuthoredShaderTextureBinding{15, textures[i], 0};
            };
            const BindingSnapshot before;
            auto binding = pipeline->BindNative(pass, {}, pixel, &error);
            if (!binding) throw std::runtime_error(error);
            target.Draw(colors[i]); binding.reset(); before.Verify(); ++shadowDraws;
        }
        Check(owner->CreateShadowShader(*source, 3u, *source, volume, viewport) == specialized &&
              owner->ShadowCache().ContextCount(*source) == 1, "Repeated shadow FID load did not preserve cache identity");
        Check(other->ShadowCache().ContextCount(*source) == 0, "World owners shared shadow contexts");
        Check(CSystemFidParameters::ActiveScopeCount() == 0, "Owned shadow reload leaked parameter scope");
        glDeleteTextures(2, textures.data());
        // Bound volume pointers belong to the render submission, not the cache.
        owner->ShadowCache().Bind(*source, 3u, {}, viewport);
    }
    CMwNodRef<AuthoredShaderGpu> orphan(dynamic_cast<AuthoredShaderGpu *>(day.Shader()->GetPassToRender(0)->FileGpu(0)));
    {
        auto scope = owner->Enter();
        auto *source = dynamic_cast<CPlugShaderApply *>(day.Shader());
        auto *replacement = dynamic_cast<CPlugShaderApply *>(custom.Shader());
        Check(source && replacement, "Owner shader subtype");
        const bool hasLayers = source->GetLayer(0) && replacement->GetLayer(0);
        Check(bool(owner->SamplerCache().Get(*replacement, 0, *source, 0)) == hasLayers &&
              owner->SamplerCache().Size() == unsigned(hasLayers), "Owner sampler graph retention");
        Check(other->SamplerCache().Size() == 0, "Viewport sampler caches shared entries");
    }
    TestRetainedWorldSamplers(target, separate);
    owner.reset(); other.reset();
    Check(!retained.expired(), "Material handles lost mounted source ownership");
    draw(repeated, {0.25f, 0.5f, 1, 1});
    day = {}; custom = {}; dark = {}; repeated = {};
    Check(!retained.expired(), "Separate owner lost its mounted pack");
    separate = {};
    Check(retained.expired() && retainedCommon.expired() && !orphan->fid, "Resource owner leaked through GPU callbacks or sampler cache");
    Check(!orphan->Compile(1, &error) && !error.empty(), "Expired owner accessed detached include origins");
    return 8 + shadowDraws;
}

unsigned TestGpuGraphPixels(Target &target, const char *fixture, bool packed = false, bool owned = false,
                            const char *uvFixture = nullptr) {
    struct Loader : CSystemFid::CLoader {
        CClassicBufferMemory bytes;
        CClassicBuffer *OpenBuffer(const CSystemFid *, CClassicBuffer::EMode mode, int refs) const override {
            Check(mode == CClassicBuffer::EMode::Read && refs == 0, "Graph buffer mode");
            auto &buffer = const_cast<CClassicBufferMemory &>(bytes); buffer.Reset(); return &buffer;
        }
        void CloseBuffer(const CSystemFid *, CClassicBuffer *buffer) const override { Check(buffer == &bytes, "Graph buffer ownership"); }
        void UpdateFidProps(CSystemFid *) const override {}
        CSystemFid *GetRealFileOnDisk(CSystemFid *fid) const override { return fid; }
    };
    std::ifstream input(fixture); Check(bool(input), "Missing native GPU graph fixture");
    unsigned draws = 0, graphs = 0;
    std::string line;
    while (std::getline(input, line)) {
        std::istringstream header(line); char kind; unsigned seed, mode, passes;
        if (!(header >> kind) || kind != 'B') continue;
        Check(bool(header >> std::hex >> seed >> mode >> passes), "Graph fixture header");
        if (seed > 1) break;
        if (mode != 0) continue;
        std::array<Loader, 5> loaders;
        for (unsigned i = 0; i < loaders.size(); ++i) {
            Check(bool(std::getline(input, line)), "Graph fixture data");
            std::istringstream row(line); unsigned index; std::string hex;
            Check(bool(row >> kind >> std::hex >> index >> hex) && kind == 'D' && index == i && hex.size() % 2 == 0,
                  "Graph fixture asset order");
            std::string bytes;
            for (std::size_t offset = 0; offset < hex.size(); offset += 2)
                bytes.push_back(static_cast<char>(std::stoul(hex.substr(offset, 2), nullptr, 16)));
            loaders[i].bytes.WriteAll(bytes.data(), bytes.size());
        }
        // Native-saved graph and images, with an executable synthetic source
        // branch instead of the oracle's supplied reflection endpoint.
        const std::string pixel = "// DGbxPDefinedPC3_IsNight\nfloat4 RgbTint;\n"
            "ps_3_0 float4 psMain():COLOR0{\n#if DGbxPDefinedPC3_IsNight\n"
            "return float4(1,0.25,0.5,1);\n#else\nreturn RgbTint;\n#endif\n}";
        loaders[3].bytes.Empty(); loaders[3].bytes.WriteAll(pixel.data(), pixel.size());
        if (owned) {
            std::array<std::string_view, 5> blobs;
            for (unsigned i = 0; i < blobs.size(); ++i)
                blobs[i] = {reinterpret_cast<const char *>(loaders[i].bytes.Data()), loaders[i].bytes.GetActualSize()};
            draws += TestOwnedGraphPixels(target, blobs, passes, uvFixture); ++graphs; continue;
        }
        CSystemEngine engine; CSystemEngine::Scope scope(engine);
        engine.SetLocationDataShortName(CFastStringInt("Data"));
        std::array<CSystemFidFile *, 5> fids{};
        const char *names[]{"Root0.Shader.Gbx", "Root1.Shader.Gbx", "Source.VHlsl.Txt", "Source.PHlsl.Txt", "Replacement.Texture.Gbx"};
        const AssetType types[]{AssetType::PlugShaderApply, AssetType::PlugShaderApply,
            AssetType::PlugFileVHlsl, AssetType::PlugFilePHlsl, AssetType::PlugBitmap};
        const u32 classes[]{0x09026000u, 0x09026000u, 0x09074000u, 0x09077000u, 0x09011000u};
        CPlugFilePack pack;
        std::unique_ptr<InstalledPackFidSource> mounted;
        if (packed) {
            pack.folders.push_back({UINT32_MAX, "Graphs\\"});
            for (unsigned i = 0; i < fids.size(); ++i) {
                CPlugFileFidContainer_SFileDesc entry;
                entry.name = names[i];
                entry.classId = classes[i];
                Check(TmnfFormat::AssetTypeArchiveCodec::Decode(entry.classId) == types[i], "Graph pack resource class");
                entry.flags = CPlugFileFidContainer_SFileDesc::ForceNoCryptFlag | (i & 1u);
                if (i & 1u) {
                    CFastString hash;
                    InstalledPackFidSource::HashFileName(CFastStringInt(names[i])).GetUtf8(hash, 0);
                    entry.name = hash.String();
                }
                entry.offsetRel = static_cast<u32>(pack.bytes.Size());
                entry.uncompressedSize = entry.compressedSize = static_cast<u32>(loaders[i].bytes.GetActualSize());
                Check(pack.bytes.Append(loaders[i].bytes.Data(), entry.uncompressedSize), "Graph pack bytes");
                pack.files.push_back(std::move(entry));
            }
            mounted = std::make_unique<InstalledPackFidSource>(engine, pack);
        }
        for (unsigned i = 0; i < fids.size(); ++i) {
            if (packed) {
                fids[i] = mounted->Resolve(CFastStringInt((std::string("Graphs\\") + names[i]).c_str()));
                continue;
            }
            std::unique_ptr<CSystemFid> owned(engine.GetManagerFile().CreateFidFile());
            fids[i] = static_cast<CSystemFidFile *>(owned.get());
            fids[i]->SetFileName(CFastStringInt(names[i])); fids[i]->SetAssetType(types[i]);
            fids[i]->SetVirtualLoader(&loaders[i], 0); engine.GetLocationData()->AdoptLeave(std::move(owned));
        }
        PlugGpuCompileCapabilities caps;
        caps.deviceType = 1; caps.vertexShaderVersion = 0xfffe0300u; caps.pixelShaderVersion = 0xffff0300u;
        PlugGpuParameterContext parameters; parameters.supportedDevice = 3;
        CPlugFileGPU::FactoryScope factory([&](u32 type, CSystemFid *) {
            auto source = Source(type == 0x09077000u, ""); source.profile.clear();
            return std::make_unique<AuthoredShaderGpu>(std::move(source), caps, PlugGpuCompileState{0x101u, {}}, parameters);
        });
        const auto load = [&](unsigned index, const CSystemFidParameters &parameters) {
            CSystemFidParameters::Scope parametersScope(parameters, 0); CMwNod *raw = nullptr;
            Check(fids[index]->LoadNode(raw) == 1, "Native-saved shader graph failed to load");
            CMwNodRef<CPlugShaderApply> shader(dynamic_cast<CPlugShaderApply *>(raw));
            Check(shader && shader->GetPassToRenderCount() == passes, "Loaded shader graph type/passes");
            return shader;
        };
        const auto draw = [&](const CPlugShader &shader, const std::array<float, 4> &expected) {
            const auto &pass = *shader.GetPassToRender(0); std::string error;
            auto pipeline = AuthoredShaderPipeline::Create(pass, &error);
            if (!pipeline) throw std::runtime_error(error);
            target.Geometry(pipeline->Shaders()); const BindingSnapshot before;
            auto binding = pipeline->BindNative(pass, {}, {}, &error);
            if (!binding) throw std::runtime_error(error);
            target.Draw(expected); ++draws; binding.reset(); before.Verify();
        };
        CSystemFidParameters empty, customized, night;
        CPlugMaterialCustom::SGpuFx tint;
        tint.SetId(CMwId::CreateFromLocalName("Tint")); tint.SetDefault(false); tint.SetComponentCount(4);
        tint.RegisterAt(0) = {1.0f, 0.5f, 0.25f, 1.0f}; customized.AddParam(tint);
        night.AddParam(CSystemFidParameters::SParam_Id(CMwId::CreateFromLocalName("IsNight"), 1u, AnyAssetAudience(), 0));
        auto dayShader = load(0, empty), customShader = load(1, customized), nightShader = load(0, night);
        Check(dayShader.Get() != nightShader.Get() &&
              dayShader->GetPassToRender(0)->FileGpu(1) != nightShader->GetPassToRender(0)->FileGpu(1),
              "Night scope reused the day shader/program");
        draw(*dayShader, {0.25f, 0.5f, 1, 1}); draw(*customShader, {1, 0.5f, 0.25f, 1});
        draw(*nightShader, {1, 0.25f, 0.5f, 1});
        auto repeated = load(0, empty); Check(repeated.Get() == dayShader.Get(), "Day graph cache identity changed");
        draw(*repeated, {0.25f, 0.5f, 1, 1});
        repeated = nullptr; nightShader = nullptr; customShader = nullptr; dayShader = nullptr;
        for (auto *fid : fids) {
            Check(!fid->LoadedNode(), "Expired graph retained in cache");
            if (!packed) fid->SetVirtualLoader(nullptr, 0);
        }
        ++graphs;
    }
    Check(graphs == 4 && draws == (owned ? 36u : 16u), "Complete real compiled graph controls");
    return draws * 64u * 4u;
}

unsigned TestFunctionShaderPixels(Target &target, const char *fixture) {
    const auto vertex = Source(false, "vs_3_0 float4 vsMain(float4 p:POSITION):POSITION { return p; }");
    const auto pixel = Source(true, R"hlsl(
float4 PixelValue : register(c0);
ps_3_0 float4 psMain():COLOR0 { return PixelValue; }
)hlsl");
    auto pipeline = Create(Compile(vertex, pixel));
    target.Geometry(pipeline->Shaders());
    std::ifstream input(fixture); Check(input.good(), "Function shader fixture missing");
    std::string line, error; unsigned draws = 0;
    while (std::getline(input, line)) {
        if (line.size() < 2 || line[0] != 'U') continue;
        std::istringstream stream(line.substr(2));
        std::vector<u32> w; u32 word;
        while (stream >> std::hex >> word) w.push_back(word);
        Check(w.size() == 66, "Function UV record length changed");
        if ((w[1] & 0xffu) != 4 || !w[4] || w[5] >= w[3]) continue;
        using NativeFunctionShaderUv::Real;
        const auto xy = NativeShaderUvType4Transform({Real(w[6]), Real(w[7])},
                {Real(w[8]), Real(w[9])}, {Real(w[10]), Real(w[11])}, Real(w[2]), w[1]);
        Check(xy.has_value(), "Viewer rejected a native UV envelope");
        AuthoredShaderConstantValues values;
        values.floating[0] = {(*xy)[0], (*xy)[3], (*xy)[4], (*xy)[5]};
        const BindingSnapshot before;
        auto binding = pipeline->Bind({}, {&values, {}}, &error);
        if (!binding) throw std::runtime_error(error);
        target.Draw({Real(w[44]), Real(w[47]), Real(w[48]), Real(w[49])});
        binding.reset(); before.Verify(); ++draws;
    }
    Check(draws != 0, "No native UV cases reached the GPU");
    return draws * 64u * 4u;
}

std::size_t TestFixedWorldPixels(Target &target, const char *path) {
    const auto vertex = Source(false, R"hlsl(
bool GbxV2CameraIsOrtho : register(b15);
bool GbxV2Fog_Enable : register(b14);
bool GbxV2Fog_UseLength : register(b13);
bool GbxV2Fog_UseExp : register(b12);
bool GbxV2Fog_UseRangeY : register(b11);
float4 GbxV2Fog_DepthST_Exp : register(c255);
float4 GbxV2Fog_MulY_Out_MinMax : register(c254);
float4 GbxV2LightAmbient : register(c253);
float4 GbxV2LightDirRgb0 : register(c252);
float4 GbxV2LightDirRgbDblSided0 : register(c251);
uniform float Comp1FixedSelect;
struct Result { float4 position:POSITION; float4 value:TEXCOORD0; };
vs_3_0 Result vsMain(float4 position:POSITION) {
    Result result;
    result.position = position;
    result.value = GbxV2Fog_DepthST_Exp;
    if (Comp1FixedSelect == 1) result.value = GbxV2Fog_MulY_Out_MinMax;
    if (Comp1FixedSelect == 2) result.value = GbxV2LightAmbient;
    if (Comp1FixedSelect == 3) result.value = GbxV2LightDirRgb0;
    if (Comp1FixedSelect == 4) result.value = GbxV2LightDirRgbDblSided0;
    if (Comp1FixedSelect == 5) result.value = float4(GbxV2CameraIsOrtho ? 1.0 : 0.0,
        GbxV2Fog_Enable ? 1.0 : 0.0, GbxV2Fog_UseLength ? 1.0 : 0.0, GbxV2Fog_UseExp ? 1.0 : 0.0);
    if (Comp1FixedSelect == 6) result.value = float4(GbxV2Fog_UseRangeY ? 1.0 : 0.0, 1, 1, 1);
    return result;
})hlsl");
    const auto pixel = Source(true, R"hlsl(
float4 GbxP3Fog_RGB : register(c223);
float4 GbxP3WorldToCamera[3] : register(c220);
uniform float Comp1FixedSelect;
ps_3_0 float4 psMain(float4 value:TEXCOORD0):COLOR0 {
    if (Comp1FixedSelect == 7) return GbxP3Fog_RGB;
    if (Comp1FixedSelect == 8) return GbxP3WorldToCamera[0];
    if (Comp1FixedSelect == 9) return GbxP3WorldToCamera[1];
    if (Comp1FixedSelect == 10) return GbxP3WorldToCamera[2];
    return value;
})hlsl");
    struct Program {
        std::unique_ptr<AuthoredShaderPipeline> pipeline;
        NativeAuthoredBindings vertex, pixel;
    };
    std::array<Program, 11> programs;
    std::set<std::uint32_t> definitions;
    std::string error;
    for (std::size_t selection = 0; selection < programs.size(); ++selection) {
        auto vsSource = vertex, psSource = pixel;
        // Compile independent constant-transport programs. A dynamic numeric
        // selector can compile to subtraction/mad, which tests cancellation
        // rather than the register binding being qualified here.
        const std::string declaration = "uniform float Comp1FixedSelect;";
        for (auto *source : {&vsSource, &psSource})
            source->text.replace(source->text.find(declaration), declaration.size(),
                    "static const float Comp1FixedSelect = " + std::to_string(selection) + ";");
        auto compiled = Compile(vsSource, psSource);
        auto vs = BuildNativeAuthoredBindings(compiled.vertex.constants, AuthoredShaderStage::Vertex, &error);
        auto ps = BuildNativeAuthoredBindings(compiled.pixel.constants, AuthoredShaderStage::Pixel, &error);
        Check(vs && ps, error.c_str());
        for (const auto *bindings : {&*vs, &*ps})
            for (const auto &load : bindings->fixed) definitions.insert(load.definition);
        programs[selection] = {Create(std::move(compiled)), std::move(*vs), std::move(*ps)};
    }
    Check(definitions.size() == 12, "Fixed world reflection incomplete");
    NativeWorldFixedState fixed;
    NativeWorldShaderInputs inputs; inputs.fixedState = &fixed;
    NativeWorldShaderConstants provider(inputs);
    NativeAuthoredStageResources resources;
    resources.value = [&](const auto &request, NativeAuthoredWords *destination, std::size_t count) {
        return provider(request, destination, count);
    };
    std::ifstream file(path); Check(bool(file), "Missing fixed world fixture");
    std::string line; std::getline(file, line);
    std::array<std::size_t, 11> coverage{};
    std::size_t draws = 0;
    while (std::getline(file, line)) {
        std::istringstream row(line.substr(2)); row >> std::hex;
        std::vector<std::uint32_t> w; std::uint32_t word;
        while (row >> word) w.push_back(word);
        Check(w.size() == 114, "Fixed world trace layout changed");
        const auto real = [&](std::size_t index) { float v; std::memcpy(&v, &w[index], 4); return v; };
        NativeWorldShaderFog fog;
        fog.enabled = w[10]; fog.mode = w[11]; fog.start = real(12); fog.end = real(13); fog.exponent = real(14);
        fog.heightStart = real(15); fog.heightEnd = real(16); fog.heightMultiplierStart = real(17);
        fog.heightMultiplierEnd = real(18); fog.outputStart = real(19); fog.outputEnd = real(20);
        NativeWorldFixedState::Capabilities caps{w[2], static_cast<std::uint16_t>(w[3])};
        fixed.SetFog(w[1] ? &fog : nullptr, {real(21), real(22), real(23)}, caps);
        NativeVisualTransform::Pose camera;
        for (std::size_t i = 0; i < camera.size(); ++i) camera[i] = real(24 + i);
        fixed.BeginCamera(w[4] ? std::optional<std::uint32_t>(w[5]) : std::nullopt, camera, caps);
        NativeWorldFixedState::AmbientLight ambient{w[9], {real(36), real(37), real(38)}, real(39)};
        const std::array<NativeWorldFixedState::DirectionalLight, 2> directional{{
            {w[40], {real(41), real(42), real(43)}, {real(44), real(45), real(46)}},
            {w[47], {real(48), real(49), real(50)}, {real(51), real(52), real(53)}}}};
        fixed.SetLighting(w[6] ? &ambient : nullptr, w[7] != 0, directional.data(), w[8]);
        if (w[0] % 37u != 1u || w[54] != 0x3fffu) continue;
        for (std::size_t selection = 0; selection < coverage.size(); ++selection) {
            std::array<float, 4> expected;
            if (selection == 5) for (std::size_t i = 0; i < 4; ++i) expected[i] = w[56 + i * 4] ? 1.0f : 0.0f;
            else if (selection == 6) expected = {w[72] ? 1.0f : 0.0f, 1, 1, 1};
            else {
                const auto sourceRow = selection < 5 ? selection + 5 : selection + 3;
                for (std::size_t i = 0; i < 4; ++i) expected[i] = real(56 + sourceRow * 4 + i);
                // The CPU corpus covers exceptional values and subnormals.
                // This GPU check isolates normal finite constant transport
                // from shader flush-to-zero and raster interpolation rules.
                if (std::any_of(expected.begin(), expected.end(), [](float value) {
                        return !std::isfinite(value) || std::fpclassify(value) == FP_SUBNORMAL ||
                                (value == 0 && std::signbit(value)); })) continue;
            }
            auto &program = programs[selection];
            target.Geometry(program.pipeline->Shaders());
            const BindingSnapshot before;
            auto scope = program.pipeline->BindNative(program.vertex, resources, program.pixel, resources, &error);
            if (!scope) throw std::runtime_error(error);
            try { target.Draw(expected); }
            catch (const std::exception &) {
                throw std::runtime_error("Fixed world GPU mismatch case " + std::to_string(w[0]) +
                        " selection " + std::to_string(selection));
            }
            scope.reset(); before.Verify(); ++coverage[selection]; ++draws;
        }
    }
    Check(std::all_of(coverage.begin(), coverage.end(), [](auto count) { return count > 0; }), "Fixed world GPU coverage missing");
    return draws * 64u * 4u;
}

int main(int argc, char **argv) {
    try {
        Context context;
        Target target;
        PreviousBindings previous;
        TestBooleanAndBanks(target);
        TestTexturesAndFailures(target);
        TestNativeBindings(target);
        TestBooleanValues(target);
        TestLegacyArithmetic(target);
        TestCompileCapabilityPixels(target);
        TestSharedStagePixels(target);
        TestPassValuePixels(target);
        TestGpuPublicationPixels(target);
        TestRetainedSamplerPixels(target);
        TestGpuGeometry();
        TestGpuSamplerNames();
        TestAssemblyGpuPublication();
        TestGpuFilePixels(target);
        TestResourceScopes();
        if (argc >= 2) std::cout << "Function UV constants: " << TestFunctionShaderPixels(target, argv[1])
                << " exact native-reference color words.\n";
        if (argc >= 3) std::cout << "Native-saved resource graphs: " << TestGpuGraphPixels(target, argv[2])
                << " exact synthetic color words through the Wine-free compiler.\n";
        if (argc >= 3) std::cout << "Mounted pack resource graphs: " << TestGpuGraphPixels(target, argv[2], true)
                << " exact synthetic color words through the Wine-free compiler.\n";
        if (argc >= 3) std::cout << "Owned parameterized material graphs: " << TestGpuGraphPixels(target, argv[2], true, true, argv[1])
                << " exact synthetic color words, common/local includes, isolated settings and retained lifetimes.\n";
        if (argc >= 3) std::cout << "Retained world functions: " << worldUvWords
                << " exact original time/UV/register words; " << worldLegacyGridMismatches << "/" << worldGridCases
                << " native grids distinguish the previous hardcoded atlas shape.\n";
        if (argc >= 3) Check(worldUvWords && worldLegacyGridMismatches, "World UV controls did not execute");
        if (argc >= 3) {
            Check(worldSamplerWords == 512, "World sampler controls did not execute");
            std::cout << "Retained world samplers: " << worldSamplerWords
                      << " exact GPU words, repeated names, nonzero slots, pass offsets and stale-publication rejection.\n";
        }
        if (argc >= 4) std::cout << "Dependent texture assembly: " << TestAssemblyPixels(target, argv[3])
                << " draws matching original D3D float words.\n";
        if (argc >= 5) std::cout << "Fixed world state: " << TestFixedWorldPixels(target, argv[4])
                << " exact native-reference color words through all 12 fixed definitions.\n";
        std::cout << "Authored pipeline: 12,288 exact color words; 22 compiled vertex declaration classes and pixel masks, visual UV allocation, compressed/raw shader-pass archives, inline/file GPU loading, sampler scopes/custom values, Text/Cry/GBX finalization, GPU publication/ownership, pass value migration, shared stage relinking, native compile capability branches, Boolean branches/values, separate banks, semantic linkage, textures, scope lifetime and state restoration passed\n";
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
