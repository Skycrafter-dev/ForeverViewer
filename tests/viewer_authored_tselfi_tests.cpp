#include "app/viewer/authored_tselfi.h"
#include "app/viewer/native_main_raster.h"
#include "fixtures/native_packed_unit_vector_fixtures.h"

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <algorithm>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>

namespace {
using namespace foreverviewer;
void Check(bool value, const std::string &message) {
    if (!value) throw std::runtime_error(message);
}
std::string Read(const char *path) {
    std::ifstream file(path, std::ios::binary);
    Check(bool(file), "Missing qualification input");
    return {std::istreambuf_iterator<char>(file), {}};
}
void Replace(std::string &text, const std::string &before, const std::string &after) {
    const auto at = text.find(before);
    Check(at != std::string::npos, "Missing test substitution");
    text.replace(at, before.size(), after);
}
AuthoredTSelfI::Material Material() {
    AuthoredTSelfI::Material material;
    material.shaderPath = "Techno\\Media\\Shader\\TSelfI PX2 PC3.Shader.Gbx";
    material.shaderPassesComplete = true;
    material.bitmaps.resize(2);
    material.bitmaps[0].samplerName = "Diffuse";
    material.bitmaps[0].textureCoordinateIndex = 0;
    material.bitmaps[1].samplerName = "Clouds";
    material.bitmaps[1].imageSourcePath = "Techno\\Media\\Texture\\Image\\DefaultClouds.dds";
    material.bitmaps[1].generatedUv = 0xf800c;
    material.shaderPasses.resize(1);
    auto &pass = material.shaderPasses[0];
    pass.vertexProgram.usesFileReference = pass.pixelProgram.usesFileReference = true;
    pass.vertexProgram.sourcePath = "control.VHlsl.txt";
    pass.pixelProgram.sourcePath = "control.PHlsl.txt";
    pass.vertexProgram.source = R"hlsl(#include <Common.VHlsl.txt>
#if DGbxVersion != 2 || DVersion_vs != 0x0101
#error Incorrect native definitions
#endif
struct V { float4 p:POSITION; float3 n:NORMAL; float2 uv:TEXCOORD0; };
struct O { float4 p:POSITION; float4 c:COLOR0; float2 uv:TEXCOORD0; float2 cloud:TEXCOORD1; };
const float4x4 GbxVisualPrCamera;
const float4x2 GbxVPositionToTexCoord1;
vs_1_1 O vsMain(V v) { O o; o.p=mul(v.p,GbxVisualPrCamera); o.c=v.n.xyzz;
o.uv=v.uv; o.cloud=mul(v.p,GbxVPositionToTexCoord1); return o; }
)hlsl";
    pass.pixelProgram.source = R"hlsl(#include <Common.PHlsl.txt>
#if DGbxVersion != 2 || DVersion_ps != 0x0200
#error Incorrect native definitions
#endif
struct I { float2 uv:TEXCOORD0; float2 cloud:TEXCOORD1; };
sampler2D MapDiffuse;
sampler2D MapClouds;
ps_2_0 float4 psMain(I v):COLOR0 {
float4 c=tex2D(MapDiffuse,v.uv)*2*tex2D(MapClouds,v.cloud); c.a=0; return c; }
)hlsl";
    return material;
}

void NegativeControls() {
    std::string error;
    Check(AuthoredTSelfI::Supports(Material()), "Base material rejected");
    for (unsigned test = 0; test < 10; ++test) {
        auto material = Material();
        switch (test) {
        case 0: material.shaderPassesComplete = false; break;
        case 1: material.shaderPasses.push_back(material.shaderPasses[0]); break;
        case 2: material.shaderPasses[0].pixelProgram.skippedSamplers.push_back("Clouds"); break;
        case 3: material.bitmaps[1].generatedUv = 4; break;
        case 4: std::swap(material.bitmaps[0], material.bitmaps[1]); break;
        case 5: material.bitmaps[0].textureCoordinateIndex = 1; break;
        case 6: material.shaderPasses[0].parameterIds.push_back("Other"); break;
        case 7: material.shaderPasses[0].vertexProgram.usesFileReference = false; break;
        case 8: material.bitmaps[1].imageSourcePath = "Other.dds"; break;
        case 9: material.bitmaps[1].replacementImage.emplace(); break;
        }
        Check(!AuthoredTSelfI::Supports(material), "Unsupported material accepted");
        Check(!AuthoredTSelfI::Create(material, "// common", "// common", &error), "Unsupported creation accepted");
    }
    auto material = Material();
    material.shaderPasses[0].vertexProgram.source += "// vs_2_0\n";
    Check(!AuthoredTSelfI::Create(material, "// common", "// common", &error), "Alternate profile accepted");
    material = Material();
    Replace(material.shaderPasses[0].vertexProgram.source, "GbxVPositionToTexCoord1", "GbxVPositionToTexCoord2");
    Replace(material.shaderPasses[0].vertexProgram.source, "GbxVPositionToTexCoord1", "GbxVPositionToTexCoord2");
    Check(!AuthoredTSelfI::Create(material, "// common", "// common", &error), "Wrong address usage accepted");
    material = Material();
    Replace(material.shaderPasses[0].pixelProgram.source, "float2 uv:TEXCOORD0;", "float4 color:COLOR0; float2 uv:TEXCOORD0;");
    Replace(material.shaderPasses[0].pixelProgram.source, "c.a=0;", "c*=v.color; c.a=0;");
    Check(!AuthoredTSelfI::Create(material, "// common", "// common", &error), "Normal-dependent pixel accepted");
}

struct Vertex { float padding[2], position[3], normal[3], uv[2]; };
using Image = std::array<std::array<float, 4>, 256>;
struct Snapshot {
    std::array<GLint, 10> state{};
    Snapshot() {
        constexpr std::array<GLenum, 6> names{GL_VERTEX_ARRAY_BINDING, GL_ARRAY_BUFFER_BINDING,
            GL_ELEMENT_ARRAY_BUFFER_BINDING, GL_CURRENT_PROGRAM, GL_PROGRAM_PIPELINE_BINDING, GL_ACTIVE_TEXTURE};
        for (unsigned i = 0; i < names.size(); ++i) glGetIntegerv(names[i], &state[i]);
        for (unsigned i = 0; i < 2; ++i) {
            glGetIntegeri_v(GL_SAMPLER_BINDING, i, &state[6 + i]);
            glActiveTexture(GL_TEXTURE0 + i); glGetIntegerv(GL_TEXTURE_BINDING_2D, &state[8 + i]);
        }
        glActiveTexture(state[5]);
    }
    void Verify() const { Check(state == Snapshot().state, "TSelfI leaked GL bindings"); }
};

void Test(const AuthoredTSelfI::Material &material, const std::string &commonV,
        const std::string &commonP, const std::string &referenceV, const std::string &referenceP) {
    std::string error;
    auto product = AuthoredTSelfI::Create(material, commonV, commonP, &error);
    Check(bool(product), error);
    auto referenceShaders = product->Shaders();
    referenceShaders.vertex.glsl = referenceV;
    referenceShaders.pixel.glsl = referenceP;
    auto reference = AuthoredShaderPipeline::Create(referenceShaders, &error);
    Check(bool(reference), error);
    auto relocated = material;
    Replace(relocated.shaderPasses[0].vertexProgram.source, "GbxVisualPrCamera;", "GbxVisualPrCamera : register(c42);");
    Replace(relocated.shaderPasses[0].vertexProgram.source, "GbxVPositionToTexCoord1;", "GbxVPositionToTexCoord1 : register(c90);");
    Replace(relocated.shaderPasses[0].pixelProgram.source, "MapDiffuse;", "MapDiffuse : register(s7);");
    Replace(relocated.shaderPasses[0].pixelProgram.source, "MapClouds;", "MapClouds : register(s3);");
    auto relocatedProduct = AuthoredTSelfI::Create(relocated, commonV, commonP, &error);
    Check(bool(relocatedProduct), error);
    GLuint vao = 0, vbo = 0, positions = 0, normals = 0, indices = 0, target = 0, color = 0;
    std::array<GLuint, 2> textures{}, samplers{};
    glGenVertexArrays(1, &vao); glBindVertexArray(vao);
    glGenBuffers(1, &vbo); glGenBuffers(1, &positions); glGenBuffers(1, &indices);
    glGenBuffers(1, &normals);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, indices);
    constexpr std::array<unsigned, 3> triangle{2, 0, 1};
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(triangle), triangle.data(), GL_STATIC_DRAW);
    glGenFramebuffers(1, &target); glBindFramebuffer(GL_FRAMEBUFFER, target);
    glGenRenderbuffers(1, &color); glBindRenderbuffer(GL_RENDERBUFFER, color);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA32F, 16, 16);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, color);
    Check(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE, "Incomplete target");
    glGenTextures(2, textures.data()); glGenSamplers(2, samplers.data());
    for (unsigned t = 0; t < 2; ++t) {
        glActiveTexture(GL_TEXTURE0 + t); glBindTexture(GL_TEXTURE_2D, textures[t]);
        std::array<std::array<float, 4>, 64> pixels{};
        for (unsigned i = 0; i < pixels.size(); ++i)
            pixels[i] = {float((i * (t + 1)) % 17 + 1) / 32, float(i / 8 + 1) / 16, float(i % 8 + 1) / 16, 1};
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, 8, 8, 0, GL_RGBA, GL_FLOAT, pixels.data());
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
        glSamplerParameteri(samplers[t], GL_TEXTURE_WRAP_S, t ? GL_REPEAT : GL_CLAMP_TO_EDGE);
        glSamplerParameteri(samplers[t], GL_TEXTURE_WRAP_T, t ? GL_REPEAT : GL_CLAMP_TO_EDGE);
        glBindSampler(t, samplers[1 - t]);
    }
    glDisable(GL_BLEND); glDisable(GL_DEPTH_TEST); glDisable(GL_CULL_FACE);
    glDisable(GL_DITHER); glDisable(GL_FRAMEBUFFER_SRGB); glViewport(0, 0, 16, 16);
    Check(NativeMainRasterSupported(), "Native raster extensions unavailable");
    const NativeMainRasterScope raster(true, 16, 16);
    std::uint64_t words = 0, coverage = 0, wrongCloudPixels = 0;
    constexpr std::array<float, 4> clear{-100, -100, -100, -100};
    for (unsigned test = 0; test < 256; ++test) {
        std::array<Vertex, 3> vertices{};
        constexpr std::array<std::array<float, 3>, 3> p{{{-2,-2,0.5f},{6,-2,0.5f},{-2,6,0.5f}}};
        const float scale = test & 1 ? 0.5f : 1.0f, offset = test & 2 ? 0.25f : 0.0f;
        for (unsigned i = 0; i < 3; ++i) {
            vertices[i].position[0] = (p[i][0] - offset) / scale;
            vertices[i].position[1] = p[i][1] / scale;
            vertices[i].position[2] = p[i][2];
            vertices[i].normal[0] = test & 4 ? -5.0f : 2.0f;
            vertices[i].uv[0] = i == 1 ? 3 : -1;
            vertices[i].uv[1] = i == 2 ? 3 : -1;
        }
        glBindVertexArray(vao); glBindBuffer(GL_ARRAY_BUFFER, vbo);
        glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices.data(), GL_STREAM_DRAW);
        AuthoredTSelfI::Draw draw;
        draw.cameraRows = {{{scale,0,0,offset},{0,scale,0,0},{0,0,1,0},{0,0,0,1}}};
        draw.cloudRows = {{{0.25f,0.125f,0,float(test % 4) / 4}, {0.125f,0.25f,0,float(test % 8) / 8}}};
        draw.position = {vbo, sizeof(Vertex), offsetof(Vertex, position)};
        draw.normal = {vbo, sizeof(Vertex), offsetof(Vertex, normal)};
        draw.packedNormal = (test & 128) != 0;
        if (draw.packedNormal) {
            std::array<std::uint32_t, 16> data{};
            for (unsigned i = 0; i < 3; ++i)
                data[4 * i + 1] = NativePackedUnitVectorFixtures[(test + i) % 128][3];
            glBindBuffer(GL_ARRAY_BUFFER, normals);
            glBufferData(GL_ARRAY_BUFFER, sizeof(data), data.data(), GL_STREAM_DRAW);
            draw.normal = {normals, 4 * sizeof(std::uint32_t), sizeof(std::uint32_t)};
        }
        draw.uv = {vbo, sizeof(Vertex), offsetof(Vertex, uv)};
        draw.indices = indices; draw.count = 3;
        draw.diffuse = textures[0]; draw.clouds = textures[1];
        draw.diffuseSampler = samplers[0]; draw.cloudSampler = samplers[1];
        if (test & 8) {
            std::array<float, 12> data{};
            for (unsigned i = 0; i < 3; ++i) std::copy(std::begin(vertices[i].position), std::end(vertices[i].position), data.begin() + 3 + 3 * i);
            glBindBuffer(GL_ARRAY_BUFFER, positions); glBufferData(GL_ARRAY_BUFFER, sizeof(data), data.data(), GL_STREAM_DRAW);
            draw.position = {positions, 3 * sizeof(float), 3 * sizeof(float)};
        }
        for (auto sampler : samplers) {
            glSamplerParameteri(sampler, GL_TEXTURE_MIN_FILTER, test & 16 ? GL_LINEAR : GL_NEAREST);
            glSamplerParameteri(sampler, GL_TEXTURE_MAG_FILTER, test & 16 ? GL_LINEAR : GL_NEAREST);
        }
        for (const auto &input : referenceShaders.vertex.inputs) {
            const auto stream = input.name == "POSITION" ? draw.position : input.name == "NORMAL" ? draw.normal : draw.uv;
            glBindBuffer(GL_ARRAY_BUFFER, stream.buffer); glEnableVertexAttribArray(input.location);
            const bool packed = input.name == "NORMAL" && draw.packedNormal;
            glVertexAttribPointer(input.location, packed ? 4 : input.name == "TEXCOORD" ? 2 : 3,
                    packed ? GL_INT_2_10_10_10_REV : GL_FLOAT, packed ? GL_TRUE : GL_FALSE,
                    stream.stride, reinterpret_cast<const void *>(stream.offset));
        }
        AuthoredShaderConstantValues constants;
        std::copy(draw.cameraRows.begin(), draw.cameraRows.end(), constants.floating.begin());
        std::copy(draw.cloudRows.begin(), draw.cloudRows.end(), constants.floating.begin() + 4);
        Image expected{}, actual{}, wrong{};
        glClearBufferfv(GL_COLOR, 0, clear.data());
        {
            auto scope = reference->Bind({&constants, {}}, {nullptr, {{0,textures[0],samplers[0]}, {1,textures[1],samplers[1]}}}, &error);
            Check(bool(scope), error); glDrawElements(GL_TRIANGLES, 3, GL_UNSIGNED_INT, nullptr);
        }
        glReadPixels(0, 0, 16, 16, GL_RGBA, GL_FLOAT, expected.data());
        const Snapshot previous;
        glClearBufferfv(GL_COLOR, 0, clear.data());
        auto &selected = test & 32 ? relocatedProduct : product;
        Check(selected->DrawElements(draw, &error), error); previous.Verify();
        glReadPixels(0, 0, 16, 16, GL_RGBA, GL_FLOAT, actual.data());
        Check(std::memcmp(expected.data(), actual.data(), sizeof actual) == 0, "TSelfI differs from reference case " + std::to_string(test));
        words += 1024;
        const auto covered = std::count_if(actual.begin(), actual.end(), [&](const auto &pixel) { return pixel != clear; });
        Check(covered >= 225, "Unexpectedly empty coverage"); coverage += covered;
        auto rejected = draw; rejected.alphaTest = {1, 127, 0};
        glClearBufferfv(GL_COLOR, 0, clear.data());
        Check(selected->DrawElements(rejected, &error), error); previous.Verify();
        glReadPixels(0, 0, 16, 16, GL_RGBA, GL_FLOAT, actual.data());
        for (const auto &pixel : actual) Check(pixel == clear, "TSelfI draw dropped its alpha state");
        Check(selected->DrawElements(draw, &error), error); previous.Verify();
        glReadPixels(0, 0, 16, 16, GL_RGBA, GL_FLOAT, actual.data());
        Check(std::memcmp(actual.data(), expected.data(), sizeof(actual)) == 0, "TSelfI retained previous alpha state");
        auto invalid = draw; invalid.clouds = 0;
        Check(!selected->DrawElements(invalid, &error), "Missing Clouds accepted"); previous.Verify();
        auto wrongDraw = draw;
        if (test & 64) for (auto &value : wrongDraw.cloudRows[1]) value = -value;
        wrongDraw.cloudRows[test & 64 ? 1 : 0][3] += test & 64 ? 1.0f : 0.375f;
        glClearBufferfv(GL_COLOR, 0, clear.data());
        Check(selected->DrawElements(wrongDraw, &error), error); previous.Verify();
        glReadPixels(0, 0, 16, 16, GL_RGBA, GL_FLOAT, wrong.data());
        for (unsigned i = 0; i < wrong.size(); ++i) wrongCloudPixels += wrong[i] != expected[i];
    }
    Check(wrongCloudPixels > 1000, "Clock/row-orientation controls did not discriminate");
    Check(glGetError() == GL_NO_ERROR, "TSelfI generated GL errors");
    std::cout << "TSelfI cases=256 packed-normal-cases=128 words=" << words << " covered=" << coverage
              << " wrong-cloud-pixels=" << wrongCloudPixels << " different=0\n";
    glBindVertexArray(0); glDeleteVertexArrays(1, &vao);
    for (auto buffer : {vbo, positions, normals, indices}) glDeleteBuffers(1, &buffer);
    glDeleteTextures(2, textures.data()); glDeleteSamplers(2, samplers.data());
    glDeleteRenderbuffers(1, &color); glDeleteFramebuffers(1, &target);
}
} // namespace

int main(int argc, char **argv) {
    try {
        Check(argc == 1 || argc == 7, "Expected optional source VS/PS, CommonV/P, original translated VS/PS");
        const auto display = eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
        Check(eglInitialize(display, nullptr, nullptr) && eglBindAPI(EGL_OPENGL_API), "EGL initialization failed");
        const EGLint attributes[]{EGL_CONTEXT_MAJOR_VERSION,3,EGL_CONTEXT_MINOR_VERSION,3,
            EGL_CONTEXT_OPENGL_PROFILE_MASK,EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT,EGL_NONE};
        const auto context = eglCreateContext(display, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, attributes);
        Check(context != EGL_NO_CONTEXT && eglMakeCurrent(display,EGL_NO_SURFACE,EGL_NO_SURFACE,context), "GL context failed");
        std::cout << "GL renderer: " << glGetString(GL_RENDERER) << '\n';
        NegativeControls();
        auto material = Material();
        if (argc == 7) {
            material.shaderPasses[0].vertexProgram.source = Read(argv[1]);
            material.shaderPasses[0].pixelProgram.source = Read(argv[2]);
        }
        const std::string vertex = argc == 7 ? Read(argv[5]) : R"glsl(#version 330
#extension GL_ARB_separate_shader_objects : require
out gl_PerVertex { vec4 gl_Position; };
layout(std140) uniform fv_vs_constants0 { vec4 rows[6]; };
layout(location=0) in vec4 position;
layout(location=1) in vec3 normal;
layout(location=2) in vec2 uv;
layout(location=0) out vec2 diffuseUv;
layout(location=1) out vec2 cloudUv;
layout(location=8) out vec4 color;
void main() { gl_Position=vec4(dot(position,rows[0]),dot(position,rows[1]),dot(position,rows[2]),dot(position,rows[3]));
diffuseUv=uv; cloudUv=vec2(dot(position,rows[4]),dot(position,rows[5])); color=vec4(normal,normal.z); }
)glsl";
        const std::string pixel = argc == 7 ? Read(argv[6]) : R"glsl(#version 330
#extension GL_ARB_separate_shader_objects : require
uniform sampler2D fv_ps_sampler0;
uniform sampler2D fv_ps_sampler1;
layout(location=0) in vec2 diffuseUv;
layout(location=1) in vec2 cloudUv;
layout(location=0) out vec4 color;
void main() { color=texture(fv_ps_sampler0,diffuseUv)*2*texture(fv_ps_sampler1,cloudUv); color.a=0; }
)glsl";
        Test(material, argc == 7 ? Read(argv[3]) : "// common", argc == 7 ? Read(argv[4]) : "// common", vertex, pixel);
        eglMakeCurrent(display,EGL_NO_SURFACE,EGL_NO_SURFACE,EGL_NO_CONTEXT);
        eglDestroyContext(display,context); eglTerminate(display);
        return 0;
    } catch (const std::exception &error) { std::cerr << error.what() << '\n'; return 1; }
}
