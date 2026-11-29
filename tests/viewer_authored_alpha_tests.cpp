#include "app/viewer/authored_shader_pipeline.h"
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>

namespace {
using namespace foreverviewer;
constexpr unsigned Width = 24, Height = 256;
void Check(bool value, const std::string &message) { if (!value) throw std::runtime_error(message); }
float Float(std::uint32_t word) { float value; std::memcpy(&value, &word, 4); return value; }
std::uint32_t Word(float value) { std::uint32_t word; std::memcpy(&word, &value, 4); return word; }

struct Context {
    EGLDisplay display = EGL_NO_DISPLAY;
    EGLContext context = EGL_NO_CONTEXT;
    Context() {
        display = eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
        Check(eglInitialize(display, nullptr, nullptr) && eglBindAPI(EGL_OPENGL_API), "EGL initialization failed");
        const EGLint attributes[]{EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 3,
            EGL_CONTEXT_OPENGL_PROFILE_MASK, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT, EGL_NONE};
        context = eglCreateContext(display, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, attributes);
        Check(context != EGL_NO_CONTEXT && eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context), "GL context failed");
    }
    ~Context() {
        eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        eglDestroyContext(display, context); eglTerminate(display);
    }
};

struct Target {
    GLuint vao = 0, vertices = 0, framebuffer = 0, color = 0, depth = 0, alpha = 0;
    Target() {
        glGenVertexArrays(1, &vao); glBindVertexArray(vao);
        glGenBuffers(1, &vertices); glBindBuffer(GL_ARRAY_BUFFER, vertices);
        constexpr float triangle[]{-1,-1,0,1, 3,-1,0,1, -1,3,0,1};
        glBufferData(GL_ARRAY_BUFFER, sizeof(triangle), triangle, GL_STATIC_DRAW);
        glGenFramebuffers(1, &framebuffer); glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
        glGenRenderbuffers(1, &color); glBindRenderbuffer(GL_RENDERBUFFER, color);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA32F, Width, Height);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, color);
        glGenRenderbuffers(1, &depth); glBindRenderbuffer(GL_RENDERBUFFER, depth);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH32F_STENCIL8, Width, Height);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, depth);
        Check(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE, "Incomplete alpha target");
        glGenTextures(1, &alpha); glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, alpha);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glViewport(0, 0, Width, Height);
        glDisable(GL_DITHER); glDisable(GL_MULTISAMPLE); glDisable(GL_BLEND);
        glDisable(GL_FRAMEBUFFER_SRGB); glClampColor(GL_CLAMP_READ_COLOR, GL_FALSE);
        glEnable(GL_DEPTH_TEST); glDepthFunc(GL_ALWAYS); glDepthMask(GL_TRUE);
        glEnable(GL_STENCIL_TEST); glStencilFunc(GL_ALWAYS, 7, 255); glStencilOp(GL_KEEP, GL_KEEP, GL_REPLACE);
    }
    ~Target() {
        glDeleteTextures(1, &alpha); glDeleteRenderbuffers(1, &color); glDeleteRenderbuffers(1, &depth);
        glDeleteFramebuffers(1, &framebuffer); glDeleteBuffers(1, &vertices); glDeleteVertexArrays(1, &vao);
    }
    void Clear() {
        glDisable(GL_SCISSOR_TEST);
        constexpr float clear[]{0,0,0,0}; glClearBufferfv(GL_COLOR, 0, clear);
        glClearBufferfi(GL_DEPTH_STENCIL, 0, 0.75f, 3); glEnable(GL_SCISSOR_TEST);
    }
};

AuthoredShaderSource Vertex() {
    AuthoredShaderSource source;
    source.stage = AuthoredShaderStage::Vertex; source.profile = "vs_3_0"; source.entryPoint = "vsMain";
    source.text = R"hlsl(
struct O { float4 p:POSITION; float4 uv:TEXCOORD0; };
O vsMain(float4 p:POSITION) { O o; o.p=p; o.uv=float4(p.xy*0.5+0.5,0,1); return o; }
)hlsl";
    return source;
}

std::unique_ptr<AuthoredShaderPipeline> Pipeline(unsigned mode, Target &target) {
    AuthoredShaderSource pixel;
    pixel.stage = AuthoredShaderStage::Pixel; pixel.profile = "ps_3_0"; pixel.entryPoint = "psMain";
    pixel.text = R"hlsl(
sampler2D AlphaInput;
struct O { float4 c:COLOR0; float4 other:COLOR1; };
O psMain(float2 uv:TEXCOORD0) { O o; float a=tex2D(AlphaInput,uv).r;
    o.c=float4(1,0.25,0.5,a); o.other=float4(1,0,0,1); return o; }
)hlsl";
    if (mode == 1) {
        pixel.language = AuthoredShaderLanguage::Assembly; pixel.profile.clear(); pixel.entryPoint.clear();
        pixel.text = "ps_2_0\ndcl t0.xy\ndcl_2d s0\ndef c0, 1, 0.25, 0.5, 0\n"
            "texld r0, t0, s0\nmov r1, c0\nmov r1.w, r0.x\nmov oC0, r1\n";
    } else if (mode == 2) {
        // Returns from both sides of a branch must still execute the epilogue.
        pixel.text = R"hlsl(
sampler2D AlphaInput;
float4 psMain(float2 uv:TEXCOORD0):COLOR0 {
    float a=tex2D(AlphaInput,uv).r;
    if (uv.x < 0.5) return float4(1,0.25,0.5,a);
    return float4(1,0.25,0.5,-a);
})hlsl";
    }
    std::string error;
    auto shaders = CompileAuthoredShaderPair(Vertex(), pixel, &error);
    Check(bool(shaders), "mode=" + std::to_string(mode) + ": " + error);
    Check(shaders->pixel.alphaTest && !shaders->vertex.alphaTest, "Wrong alpha epilogue stage");
    const auto &source = shaders->pixel.glsl;
    Check(source.find("fv_alpha_compare") != std::string::npos && source.find("discard;") != std::string::npos,
            "Missing alpha epilogue");
    if (mode == 3) {
        std::ifstream renderer(FOREVERVIEWER_RENDERER_SOURCE);
        const std::string text{std::istreambuf_iterator<char>(renderer), {}};
        const auto begin = text.find("bool alphaComparePasses(float alpha) {");
        const auto end = text.find("\nfloat d3dIsotropicLod(", begin);
        Check(begin != std::string::npos && end != std::string::npos, "Missing live renderer alpha helper");
        const auto varying = std::find_if(shaders->vertex.outputs.begin(), shaders->vertex.outputs.end(),
                [](const auto &item) { return item.name == "TEXCOORD" && item.index == 0; });
        Check(varying != shaders->vertex.outputs.end(), "Missing UV varying");
        shaders->pixel.glsl = R"glsl(#version 330 core
#extension GL_ARB_separate_shader_objects : require
uniform uint fv_alpha_compare;
uniform uint fv_alpha_reference;
uniform uint fv_alpha_precision;
#define uAlphaCompare (int(fv_alpha_compare) - 2)
#define uAlphaReference (float(fv_alpha_reference) / 255.0)
uniform sampler2D fv_ps_sampler0;
layout(location=0) out vec4 fv_color_0;
)glsl" + std::string("layout(location=") + std::to_string(varying->location) + ") in vec4 uv;\n" +
            text.substr(begin, end - begin) + R"glsl(
void main() {
    float a = texture(fv_ps_sampler0, uv.xy).r;
    if (fv_alpha_compare == 1u || !alphaComparePasses(a)) discard;
    fv_color_0 = vec4(1,0.25,0.5,a);
})glsl";
    }
    glBindVertexArray(target.vao); glBindBuffer(GL_ARRAY_BUFFER, target.vertices);
    Check(shaders->vertex.inputs.size() == 1 && shaders->vertex.inputs[0].name == "POSITION", "Unexpected vertex input");
    const auto location = shaders->vertex.inputs[0].location;
    glEnableVertexAttribArray(location); glVertexAttribPointer(location, 4, GL_FLOAT, GL_FALSE, 16, nullptr);
    auto result = AuthoredShaderPipeline::Create(std::move(*shaders), &error);
    Check(bool(result), error); return result;
}

struct Batch { unsigned precision = 0; std::vector<std::uint32_t> words, masks; };
std::vector<Batch> Read(const char *path) {
    std::ifstream file(path); Check(bool(file), "Missing original alpha fixture");
    std::vector<Batch> batches;
    std::string line;
    while (std::getline(file, line)) {
        if (line.empty() || line.front() == '#') continue;
        unsigned precision, ref, word, mask;
        std::istringstream record(line); Check(bool(record >> std::hex >> precision >> ref >> word >> mask), "Malformed alpha record");
        if (batches.empty() || batches.back().precision != precision) batches.push_back({precision, {}, {}});
        auto &batch = batches.back();
        Check(ref == batch.words.size() / Width && (mask & 129) == 128, "Invalid original alpha controls");
        batch.words.push_back(word); batch.masks.push_back(mask);
    }
    Check(batches.size() == 5, "Missing alpha precision cases");
    for (const auto &batch : batches) Check(batch.words.size() == Width * Height, "Truncated alpha fixture");
    return batches;
}

std::size_t Verify(Target &target, AuthoredShaderPipeline &pipeline, const std::vector<Batch> &batches, unsigned mode) {
    AuthoredShaderStageBindings vertex, pixel;
    pixel.textures.push_back({0, target.alpha, 0});
    std::vector<float> colors(Width*Height*4), depths(Width*Height);
    std::vector<unsigned char> stencils(Width*Height);
    std::string error;
    std::size_t checks = 0;
    for (const auto &batch : batches) {
        if (batch.precision == 15) {
            pixel.alphaTest = {3, 3, batch.precision};
            Check(!pipeline.Bind(vertex, pixel, &error) && !error.empty(), "Unqualified float alpha comparison accepted");
            continue;
        }
        if (mode == 3 && batch.precision != 0) continue;
        auto input = batch.words;
        if (mode == 2) for (unsigned i = 0; i < input.size(); ++i)
            if (i % Width >= Width / 2) input[i] ^= 0x80000000u;
        glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, target.alpha);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_R32F, Width, Height, 0, GL_RED, GL_FLOAT, input.data());
        for (unsigned compare = 1; compare <= 8; ++compare) {
            target.Clear();
            for (unsigned ref = 0; ref < Height; ++ref) {
                pixel.alphaTest = {compare, ref, batch.precision};
                auto scope = pipeline.Bind(vertex, pixel, &error); Check(bool(scope), error);
                glScissor(0, ref, Width, 1); glDrawArrays(GL_TRIANGLES, 0, 3);
            }
            glReadPixels(0,0,Width,Height,GL_RGBA,GL_FLOAT,colors.data());
            glReadPixels(0,0,Width,Height,GL_DEPTH_COMPONENT,GL_FLOAT,depths.data());
            glReadPixels(0,0,Width,Height,GL_STENCIL_INDEX,GL_UNSIGNED_BYTE,stencils.data());
            for (unsigned i = 0; i < batch.words.size(); ++i) {
                const bool pass = (batch.masks[i] & (1u << (compare-1))) != 0;
                const float alpha = Float(batch.words[i]);
                const std::array<float,4> expected = pass ? std::array<float,4>{1,0.25,0.5,alpha} : std::array<float,4>{};
                for (unsigned c=0;c<4;++c) {
                    const float value=colors[i*4+c];
                    if (!(std::isnan(value) && std::isnan(expected[c])) && Word(value) != Word(expected[c]))
                        throw std::runtime_error("Alpha color mismatch: precision="+std::to_string(batch.precision)+
                            " compare="+std::to_string(compare)+" sample="+std::to_string(i)+" component="+std::to_string(c)+
                            " input="+std::to_string(batch.words[i])+" output_alpha="+std::to_string(Word(colors[i*4+3]))+
                            " pass_mask="+std::to_string(batch.masks[i]));
                    ++checks;
                }
                Check(depths[i] == (pass ? 0.5f : 0.75f), "Rejected alpha wrote depth");
                Check(stencils[i] == (pass ? 7 : 3), "Rejected alpha wrote stencil"); checks += 2;
            }
        }
    }
    Check(glGetError() == GL_NO_ERROR, "Alpha test GL error");
    return checks;
}

void InvalidState(AuthoredShaderPipeline &pipeline, Target &target) {
    std::string error;
    AuthoredShaderStageBindings vertex, pixel; pixel.textures.push_back({0, target.alpha, 0});
    for (const AuthoredShaderAlphaTest bad : {AuthoredShaderAlphaTest{0,0,0}, {9,0,0}, {3,256,0}, {3,0,9}, {3,0,15}, {3,0,16}}) {
        pixel.alphaTest = bad;
        GLint before = 0, after = 0; glGetIntegerv(GL_PROGRAM_PIPELINE_BINDING, &before);
        Check(!pipeline.Bind(vertex,pixel,&error) && !error.empty(), "Invalid alpha state accepted");
        glGetIntegerv(GL_PROGRAM_PIPELINE_BINDING, &after); Check(before == after, "Invalid bind changed pipeline");
    }
    pixel.alphaTest = {}; vertex.alphaTest.compare = 1;
    Check(!pipeline.Bind(vertex,pixel,&error), "Vertex alpha state accepted");
}

void MissingAlphaOutput() {
    auto pixel = Vertex(); pixel.stage = AuthoredShaderStage::Pixel; pixel.profile = "ps_3_0";
    pixel.entryPoint = "psMain"; pixel.text = "float4 psMain():COLOR1{return float4(1,0,0,1);}";
    std::string error;
    auto shaders = CompileAuthoredShaderPair(Vertex(), pixel, &error); Check(bool(shaders), error);
    Check(!shaders->pixel.alphaTest, "COLOR1 incorrectly selected for alpha testing");
    auto pipeline = AuthoredShaderPipeline::Create(std::move(*shaders), &error); Check(bool(pipeline), error);
    AuthoredShaderStageBindings vertex, resources;
    { auto scope = pipeline->Bind(vertex, resources, &error); Check(bool(scope), error); }
    resources.alphaTest = {5,127,0};
    Check(!pipeline->Bind(vertex, resources, &error) && !error.empty(), "Missing COLOR0 accepted for alpha testing");
}
}

int main(int argc, char **argv) {
    try {
        Check(argc == 2, "Expected original alpha fixture path");
        const auto batches = Read(argv[1]);
        Context context; Target target;
        std::size_t checks = 0;
        for (unsigned mode = 0; mode < 4; ++mode) {
            auto pipeline = Pipeline(mode, target);
            std::cout << "alpha mode=" << mode << '\n';
            checks += Verify(target, *pipeline, batches, mode); InvalidState(*pipeline, target);
        }
        MissingAlphaOutput();
        std::cout << "Authored alpha: " << checks << " color/depth/stencil checks against 196608 original-SPIR-V decisions; HLSL, assembly, MRT, returns, live legacy helper and invalid state passed. Float-reference precision remains rejected.\n";
    } catch (const std::exception &error) { std::cerr << error.what() << '\n'; return 1; }
}
