#include "app/viewer/authored_prelight.h"
#include "app/viewer/native_authored_common.h"
#include "app/viewer/native_main_raster.h"
#include "app/viewer/native_gl_vertex_color.h"
#include "engine/rendering/native_classic_vertex_color.h"
#include "fixtures/native_classic_color_fixtures.h"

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
void Check(bool condition, const std::string &message) {
    if (!condition) throw std::runtime_error(message);
}
std::string Read(const char *path) {
    std::ifstream file(path, std::ios::binary);
    Check(bool(file), "Missing qualification input");
    return {std::istreambuf_iterator<char>(file), {}};
}
void Replace(std::string &text, const std::string &from, const std::string &to) {
    const auto at = text.find(from);
    Check(at != std::string::npos, "Missing test substitution");
    text.replace(at, from.size(), to);
}

GLuint LegacyProgram() {
    const auto renderer = Read(FOREVERVIEWER_RENDERER_SOURCE);
    const auto program = glCreateProgram();
    for (const auto stage : {GL_VERTEX_SHADER, GL_FRAGMENT_SHADER}) {
        const std::string marker = std::string("constexpr const char *") +
                (stage == GL_VERTEX_SHADER ? "VertexShader" : "FragmentShader") + " = R\"glsl(";
        const auto begin = renderer.find(marker);
        Check(begin != std::string::npos, "Legacy shader source missing");
        const auto offset = begin + marker.size(), end = renderer.find(")glsl\";", offset);
        Check(end != std::string::npos, "Legacy shader source unterminated");
        const auto source = renderer.substr(offset, end - offset);
        const auto shader = glCreateShader(stage);
        const char *bytes = source.c_str();
        glShaderSource(shader, 1, &bytes, nullptr); glCompileShader(shader);
        GLint okay = 0; glGetShaderiv(shader, GL_COMPILE_STATUS, &okay);
        Check(okay, "Legacy shader compilation failed");
        glAttachShader(program, shader); glDeleteShader(shader);
    }
    glLinkProgram(program);
    GLint okay = 0; glGetProgramiv(program, GL_LINK_STATUS, &okay);
    Check(okay, "Legacy shader link failed");
    glUseProgram(program);
    GLint count = 0; glGetProgramiv(program, GL_ACTIVE_UNIFORMS, &count);
    for (GLint i = 0; i < count; ++i) {
        char name[256]{}; GLint size = 0; GLenum type = 0;
        glGetActiveUniform(program, i, sizeof(name), nullptr, &size, &type, name);
        const GLint unit = type == GL_SAMPLER_2D ? 0 : type == GL_SAMPLER_CUBE ? 1 :
                type == GL_SAMPLER_2D_SHADOW ? 2 : type == GL_SAMPLER_3D ? 3 : -1;
        if (unit >= 0) {
            std::vector<GLint> units(size, unit);
            glUniform1iv(glGetUniformLocation(program, name), size, units.data());
        }
    }
    for (const auto name : {"uVisualProjectionCoordinates", "uNativeRaster", "uNativeDiffuseRows"})
        glUniform1i(glGetUniformLocation(program, name), 1);
    glUniform1i(glGetUniformLocation(program, "uMaterialMode"), 39);
    constexpr std::array<float, 16> identity{1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1};
    glUniformMatrix4fv(glGetUniformLocation(program, "uModel"), 1, GL_FALSE, identity.data());
    glUseProgram(0);
    return program;
}

AuthoredPreLight::Material Material() {
    AuthoredPreLight::Material material;
    material.shaderPath = "Techno\\Media\\Shader\\PreLight PC3.Shader.Gbx";
    material.shaderPassesComplete = true;
    material.shaderPasses.resize(1);
    auto &pass = material.shaderPasses.front();
    pass.vertexProgram.usesFileReference = pass.pixelProgram.usesFileReference = true;
    pass.vertexProgram.sourcePath = "control.VHlsl.txt";
    pass.pixelProgram.sourcePath = "control.PHlsl.txt";
    pass.vertexProgram.source = R"hlsl(#include <Common.VHlsl.txt>
#if DGbxVersion != 2 || DVersion_vs != 0x0101
#error Incorrect native vertex definitions
#endif
struct V { float4 p:POSITION; float4 c:COLOR0; float2 uv:TEXCOORD0; };
struct O { float4 p:POSITION; float4 c:COLOR0; float2 uv:TEXCOORD0; };
const float4x4 GbxVisualPrCamera;
vs_1_1 O vsMain(V v) { O o; o.p=mul(v.p,GbxVisualPrCamera); o.c=v.c; o.uv=v.uv; return o; }
)hlsl";
    pass.pixelProgram.source = R"hlsl(#include <Common.PHlsl.txt>
#if DGbxVersion != 2 || DVersion_ps != 0x0200
#error Incorrect native pixel definitions
#endif
struct I { float4 c:COLOR0; float2 uv:TEXCOORD0; };
sampler2D MapDiffuse;
ps_2_0 float4 psMain(I v):COLOR0 { float4 c=v.c*tex2D(MapDiffuse,v.uv); c.a=0; return c; }
)hlsl";
    return material;
}

void NegativeControls() {
    auto material = Material();
    Check(AuthoredPreLight::Supports(material), "Control material rejected");
    material.shaderPassesComplete = false;
    Check(!AuthoredPreLight::Supports(material), "Incomplete passes accepted");
    material = Material();
    material.shaderPasses[0].parameterIds.push_back("Projector");
    Check(!AuthoredPreLight::Supports(material), "Specialized context accepted");
    material = Material();
    material.shaderPasses[0].pixelProgram.skippedSamplers.push_back("Diffuse");
    Check(!AuthoredPreLight::Supports(material), "Skipped Diffuse accepted");
    material = Material();
    material.shaderPasses[0].vertexProgram.loads.push_back({});
    Check(!AuthoredPreLight::Supports(material), "Custom binding accepted");
    std::string error;
    material = Material();
    Check(!AuthoredPreLight::Create(material, "", "// common\n", &error) && !error.empty(), "Missing Common accepted");
    material.shaderPasses[0].vertexProgram.source += "// vs_3_0\n";
    Check(!AuthoredPreLight::Create(material, "// common\n", "// common\n", &error), "Raw profile walk changed");
    material = Material();
    Replace(material.shaderPasses[0].pixelProgram.source, "MapDiffuse", "MapUnknown");
    Replace(material.shaderPasses[0].pixelProgram.source, "MapDiffuse", "MapUnknown");
    Check(!AuthoredPreLight::Create(material, "// common\n", "// common\n", &error), "Unknown sampler binding accepted");
    material = Material();
    Replace(material.shaderPasses[0].vertexProgram.source, "<Common.VHlsl.txt>", "\"Common.VHlsl.txt\"");
    Check(!AuthoredPreLight::Create(material, "// common\n", "// common\n", &error), "Unqualified local include accepted");
}

struct Vertex { float padding[2], position[3], color[4], uv[2]; };
struct Snapshot {
    std::array<GLint, 6> values{};
    Snapshot() {
        constexpr std::array<GLenum, 6> names{GL_VERTEX_ARRAY_BINDING, GL_ARRAY_BUFFER_BINDING,
            GL_ELEMENT_ARRAY_BUFFER_BINDING, GL_CURRENT_PROGRAM, GL_PROGRAM_PIPELINE_BINDING, GL_ACTIVE_TEXTURE};
        for (std::size_t i = 0; i < names.size(); ++i) glGetIntegerv(names[i], &values[i]);
    }
    void Verify() const {
        Check(values == Snapshot().values, "Authored draw leaked geometry or program state");
        Check(glGetError() == GL_NO_ERROR, "Authored draw raised a GL error");
    }
};

void Test(const AuthoredPreLight::Material &material, const std::string &commonV,
        const std::string &commonP, const std::string &referenceV, const std::string &referenceP) {
    std::string error;
    auto product = AuthoredPreLight::Create(material, commonV, commonP, &error);
    Check(bool(product), error);
    auto referenceShaders = product->Shaders();
    referenceShaders.vertex.glsl = referenceV;
    referenceShaders.pixel.glsl = referenceP;
    auto reference = AuthoredShaderPipeline::Create(referenceShaders, &error);
    Check(bool(reference), error);
    auto relocated = Material();
    Replace(relocated.shaderPasses[0].vertexProgram.source, "GbxVisualPrCamera;", "GbxVisualPrCamera : register(c13);");
    Replace(relocated.shaderPasses[0].pixelProgram.source, "MapDiffuse;", "MapDiffuse : register(s7);");
    Replace(relocated.shaderPasses[0].vertexProgram.source,
            "float4 p:POSITION; float4 c:COLOR0; float2 uv:TEXCOORD0;",
            "float2 uv:TEXCOORD0; float4 c:COLOR0; float4 p:POSITION;");
    auto relocatedProduct = AuthoredPreLight::Create(relocated, commonV, commonP, &error);
    Check(bool(relocatedProduct), error);
    const GLuint legacy = LegacyProgram();
    GLuint legacyVao = 0;
    glGenVertexArrays(1, &legacyVao);
    GLuint vao = 0, vbo = 0, packedPositions = 0, indices = 0, target = 0, color = 0, diffuse = 0;
    glGenVertexArrays(1, &vao); glBindVertexArray(vao);
    glGenBuffers(1, &vbo); glGenBuffers(1, &packedPositions); glGenBuffers(1, &indices);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, indices);
    const std::array<unsigned, 3> triangle{2, 0, 1};
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(triangle), triangle.data(), GL_STATIC_DRAW);
    glGenFramebuffers(1, &target); glBindFramebuffer(GL_FRAMEBUFFER, target);
    glGenRenderbuffers(1, &color); glBindRenderbuffer(GL_RENDERBUFFER, color);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA32F, 16, 16);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, color);
    Check(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE, "Incomplete float target");
    glGenTextures(1, &diffuse); glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, diffuse);
    std::array<std::array<float, 4>, 16> texels{};
    for (unsigned i = 0; i < texels.size(); ++i)
        texels[i] = {float(i + 1) / 32, float(16 - i) / 32, float(i % 4 + 1) / 8, 0.75f};
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, 4, 4, 0, GL_RGBA, GL_FLOAT, texels.data());
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glDisable(GL_BLEND); glDisable(GL_DEPTH_TEST); glDisable(GL_CULL_FACE);
    glDisable(GL_DITHER); glDisable(GL_FRAMEBUFFER_SRGB);
    glViewport(0, 0, 16, 16);
    Check(NativeMainRasterSupported(), "Native raster extensions unavailable");
    const NativeMainRasterScope raster(true, 16, 16);
    using Image = std::array<std::array<float, 4>, 256>;
    std::uint64_t words = 0, coverage = 0, legacyDifferent = 0, wrongFormatDifferent = 0;
    constexpr std::array<float, 4> clear{-100, -100, -100, -100};
    for (unsigned test = 0; test < 192; ++test) {
        std::array<Vertex, 3> vertices{};
        const float scale = test & 1 ? 0.5f : 1.0f;
        const float offset = test & 2 ? 0.25f : 0.0f;
        const std::array<std::array<float, 3>, 3> positions{{{-2, -2, 0.5f}, {6, -2, 0.5f}, {-2, 6, 0.5f}}};
        const bool nativeUpload = test >= 64;
        const bool packedColor = nativeUpload || (test & 4) != 0;
        const bool separatePosition = (test & 8) != 0;
        for (unsigned i = 0; i < vertices.size(); ++i) {
            auto &v = vertices[i];
            v.position[0] = (positions[i][0] - offset) / scale;
            v.position[1] = positions[i][1] / scale;
            v.position[2] = positions[i][2];
            const std::array<float, 4> value = test & 16
                    ? std::array<float, 4>{-0.25f, 1.5f, i == 0 ? -0.5f : 1.25f, 0.75f}
                    : std::array<float, 4>{0.25f, 0.5f, 0.75f, 1.0f};
            std::copy(value.begin(), value.end(), v.color);
            if (packedColor) {
                std::uint32_t bytes = 0x80402010u + i * 0x00101010u;
                if (nativeUpload) {
                    const auto &fixture = NativeClassicColorFixtures[(test + i) % NativeClassicColorFixtures.size()];
                    std::array<float, 4> rgba;
                    std::memcpy(rgba.data(), fixture.data(), sizeof(rgba));
                    const bool dynamic = test >= 128;
                    bytes = NativeClassicVertexColor::Pack(rgba, dynamic);
                    Check(bytes == fixture[dynamic ? 5 : 4], "Packed PreLight COLOR0 differs from original upload");
                    std::copy(rgba.begin(), rgba.end(), v.color);
                }
                std::memcpy(v.color, &bytes, sizeof(bytes));
            }
            v.uv[0] = i == 1 ? 3.0f : -1.0f;
            v.uv[1] = i == 2 ? 3.0f : -1.0f;
        }
        glBindBuffer(GL_ARRAY_BUFFER, vbo);
        glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices.data(), GL_STREAM_DRAW);
        AuthoredPreLight::Draw draw;
        draw.cameraRows = {{{scale, 0, 0, offset}, {0, scale, 0, 0}, {0, 0, 1, 0}, {0, 0, 0, 1}}};
        draw.position = {vbo, sizeof(Vertex), offsetof(Vertex, position)};
        draw.color = {vbo, sizeof(Vertex), offsetof(Vertex, color)};
        draw.uv = {vbo, sizeof(Vertex), offsetof(Vertex, uv)};
        draw.packedColor = packedColor; draw.indices = indices; draw.diffuse = diffuse; draw.count = 3;
        if (separatePosition) {
            std::array<float, 12> data{};
            for (unsigned i = 0; i < vertices.size(); ++i)
                std::copy(std::begin(vertices[i].position), std::end(vertices[i].position), data.begin() + 3 + i * 3);
            glBindBuffer(GL_ARRAY_BUFFER, packedPositions);
            glBufferData(GL_ARRAY_BUFFER, sizeof(data), data.data(), GL_STREAM_DRAW);
            draw.position = {packedPositions, 3 * sizeof(float), 3 * sizeof(float)};
        }
        for (const auto &input : referenceShaders.vertex.inputs) {
            const auto &stream = input.name == "POSITION" ? draw.position : input.name == "COLOR" ? draw.color : draw.uv;
            glBindBuffer(GL_ARRAY_BUFFER, stream.buffer); glEnableVertexAttribArray(input.location);
            const auto *address = reinterpret_cast<void *>(stream.offset);
            if (input.name == "COLOR" && packedColor) BindNativeClassicVertexColor(input.location, stream.stride, address);
            else glVertexAttribPointer(input.location, input.name == "POSITION" ? 3 : input.name == "COLOR" ? 4 : 2,
                    GL_FLOAT, GL_FALSE, stream.stride, address);
        }
        AuthoredShaderConstantValues constants;
        std::copy(draw.cameraRows.begin(), draw.cameraRows.end(), constants.floating.begin());
        Image expected{}, actual{};
        glClearBufferfv(GL_COLOR, 0, clear.data());
        {
            auto scope = reference->Bind({&constants, {}}, {nullptr, {{0, diffuse, 0}}}, &error);
            Check(bool(scope), error);
            glDrawElements(GL_TRIANGLES, 3, GL_UNSIGNED_INT, nullptr);
        }
        glReadPixels(0, 0, 16, 16, GL_RGBA, GL_FLOAT, expected.data());
        glBindVertexArray(legacyVao);
        const std::array<AuthoredPreLight::Stream, 3> legacyStreams{draw.position, draw.color, draw.uv};
        constexpr std::array<GLuint, 3> legacyAttributes{0, 2, 3};
        for (std::size_t i = 0; i < legacyStreams.size(); ++i) {
            const auto &stream = legacyStreams[i];
            glBindBuffer(GL_ARRAY_BUFFER, stream.buffer); glEnableVertexAttribArray(legacyAttributes[i]);
            const auto *offsetPointer = reinterpret_cast<void *>(stream.offset);
            if (i == 1 && packedColor) BindNativeClassicVertexColor(legacyAttributes[i], stream.stride, offsetPointer);
            else glVertexAttribPointer(legacyAttributes[i], i == 0 ? 3 : i == 1 ? 4 : 2,
                    GL_FLOAT, GL_FALSE, stream.stride, offsetPointer);
        }
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, indices);
        glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, diffuse);
        glUseProgram(legacy);
        glUniformMatrix4fv(glGetUniformLocation(legacy, "uVisualProjection"), 1, GL_TRUE, draw.cameraRows[0].data());
        glClearBufferfv(GL_COLOR, 0, clear.data());
        glDrawElements(GL_TRIANGLES, 3, GL_UNSIGNED_INT, nullptr);
        glReadPixels(0, 0, 16, 16, GL_RGBA, GL_FLOAT, actual.data());
        Check(glGetError() == GL_NO_ERROR, "Legacy negative control GL error");
        for (std::size_t i = 0; i < actual.size(); ++i)
            for (std::size_t component = 0; component < 4; ++component) {
                if (!(test & 16) || packedColor)
                    Check(actual[i][component] == expected[i][component],
                            "Legacy control differs outside the float COLOR clamp boundary");
                legacyDifferent += actual[i][component] != expected[i][component];
            }
        glUseProgram(0); glBindVertexArray(vao);
        glActiveTexture(GL_TEXTURE5);
        const Snapshot previous;
        glClearBufferfv(GL_COLOR, 0, clear.data());
        Check((test & 32 ? relocatedProduct : product)->DrawElements(draw, &error), error);
        previous.Verify();
        glReadPixels(0, 0, 16, 16, GL_RGBA, GL_FLOAT, actual.data());
        std::size_t covered = 0;
        for (std::size_t i = 0; i < actual.size(); ++i) {
            covered += expected[i] != clear;
            Check(actual[i] == expected[i], "Source-compiled PreLight differs from reference in case " + std::to_string(test));
            Check(std::memcmp(actual[i].data(), expected[i].data(), sizeof(actual[i])) == 0,
                    "PreLight float words differ from reference");
            words += 4;
        }
        Check(covered >= 225, "Reference coverage unexpectedly empty");
        coverage += covered;
        if (packedColor) {
            auto wrongFormat = draw;
            wrongFormat.packedColor = false;
            glClearBufferfv(GL_COLOR, 0, clear.data());
            Check(product->DrawElements(wrongFormat, &error), error); previous.Verify();
            glReadPixels(0, 0, 16, 16, GL_RGBA, GL_FLOAT, actual.data());
            for (std::size_t i = 0; i < actual.size(); ++i)
                for (unsigned component = 0; component < 4; ++component)
                    wrongFormatDifferent += std::memcmp(&actual[i][component], &expected[i][component], sizeof(float)) != 0;
        }
        auto rejected = draw; rejected.alphaTest = {1, 127, 0};
        glClearBufferfv(GL_COLOR, 0, clear.data());
        Check(product->DrawElements(rejected, &error), error); previous.Verify();
        glReadPixels(0, 0, 16, 16, GL_RGBA, GL_FLOAT, actual.data());
        for (const auto &pixel : actual) Check(pixel == clear, "PreLight draw dropped its alpha state");
        Check(product->DrawElements(draw, &error), error); previous.Verify();
        glReadPixels(0, 0, 16, 16, GL_RGBA, GL_FLOAT, actual.data());
        Check(std::memcmp(actual.data(), expected.data(), sizeof(actual)) == 0, "PreLight retained previous alpha state");
        auto invalid = draw; invalid.indices = 0;
        Check(!product->DrawElements(invalid, &error), "Incomplete draw accepted"); previous.Verify();
    }
    Check(legacyDifferent != 0, "Legacy COLOR clamp negative control did not discriminate");
    Check(wrongFormatDifferent != 0, "Packed COLOR0 interpreted as FLOAT4 did not discriminate");
    std::cout << "PreLight cases=192 RGBA32F-words=" << words << " covered-fragments=" << coverage
              << " legacy-different=" << legacyDifferent << " wrong-format-different=" << wrongFormatDifferent
              << " different=0\n";
    glBindVertexArray(0); glDeleteVertexArrays(1, &vao);
    glDeleteVertexArrays(1, &legacyVao); glDeleteProgram(legacy);
    for (GLuint buffer : {vbo, packedPositions, indices}) glDeleteBuffers(1, &buffer);
    glDeleteTextures(1, &diffuse); glDeleteRenderbuffers(1, &color); glDeleteFramebuffers(1, &target);
}
} // namespace

int main(int argc, char **argv) {
    try {
        Check(argc == 1 || argc == 7 || argc == 9, "Expected optional VS, PS, CommonV, CommonP, reference VS/PS, prefixes");
        const auto display = eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
        Check(eglInitialize(display, nullptr, nullptr) && eglBindAPI(EGL_OPENGL_API), "EGL initialization failed");
        const EGLint attributes[]{EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 3,
            EGL_CONTEXT_OPENGL_PROFILE_MASK, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT, EGL_NONE};
        const auto context = eglCreateContext(display, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, attributes);
        Check(context != EGL_NO_CONTEXT && eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context), "GL context failed");
        std::cout << "GL renderer: " << glGetString(GL_RENDERER) << "; version: " << glGetString(GL_VERSION) << '\n';
        NegativeControls();
        auto material = Material();
        if (argc >= 7) {
            material.shaderPasses[0].vertexProgram.source = Read(argv[1]);
            material.shaderPasses[0].pixelProgram.source = Read(argv[2]);
        }
        if (argc == 9) {
            Check(NativeAuthoredVertexCommonPrefix() == Read(argv[7]), "Generated vertex prefix differs from original execution");
            Check(NativeAuthoredPixelCommonPrefix() == Read(argv[8]), "Generated pixel prefix differs from original execution");
        }
        const std::string vertex = argc >= 7 ? Read(argv[5]) : R"glsl(#version 330
#extension GL_ARB_separate_shader_objects : require
out gl_PerVertex { vec4 gl_Position; };
layout(std140) uniform fv_vs_constants0 { vec4 rows[4]; };
layout(location=0) in vec4 position;
layout(location=1) in vec4 color;
layout(location=2) in vec2 uv;
layout(location=8) out vec4 vertexColor;
layout(location=0) out vec2 textureUv;
void main() {
    gl_Position=vec4(dot(position,rows[0]),dot(position,rows[1]),dot(position,rows[2]),dot(position,rows[3]));
    vertexColor=clamp(color,0,1); textureUv=uv;
}
)glsl";
        const std::string pixel = argc >= 7 ? Read(argv[6]) : R"glsl(#version 330
#extension GL_ARB_separate_shader_objects : require
uniform sampler2D fv_ps_sampler0;
layout(location=8) in vec4 vertexColor;
layout(location=0) in vec2 textureUv;
layout(location=0) out vec4 color;
void main() { color=vertexColor*texture(fv_ps_sampler0,textureUv); color.a=0; }
)glsl";
        Test(material, argc >= 7 ? Read(argv[3]) : "// common\n", argc >= 7 ? Read(argv[4]) : "// common\n", vertex, pixel);
        eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        eglDestroyContext(display, context); eglTerminate(display);
        return 0;
    } catch (const std::exception &error) { std::cerr << error.what() << '\n'; return 1; }
}
