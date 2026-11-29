#include "app/viewer/authored_shader_pipeline.h"
#include "app/viewer/native_fixed_sky.h"
#include "app/viewer/native_main_raster.h"

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <algorithm>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <map>
#include <sstream>
#include <stdexcept>

namespace {
using namespace foreverviewer;
using Material = forevervalidator::experimental::PhysicsSandboxRenderMaterial;
using Color = std::array<float, 4>;
using Image = std::array<Color, 16>;
using Stage = std::array<unsigned, 12>;
void Check(bool condition, const std::string &message) {
    if (!condition) throw std::runtime_error(message);
}
std::string Read(const std::string &path) {
    std::ifstream file(path, std::ios::binary);
    Check(bool(file), "Missing test input: " + path);
    return {std::istreambuf_iterator<char>(file), {}};
}
Material BaseMaterial() {
    Material material;
    material.hasGenericMaterial = true;
    material.genericMaterialFlags = 0x324;
    return material;
}
void Qualification() {
    auto material = BaseMaterial();
    material.genericMaterialValues[3] = -0.0f;
    Check(NativeFixedSkyColor(material).has_value(), "Signed zero rejected");
    for (unsigned bit : {1u, 2u, 4u, 8u, 0x20u, 0x40u}) {
        auto other = material; other.genericMaterialFlags ^= bit;
        Check(!NativeFixedSkyColor(other), "Unsupported lighting flags accepted");
    }
    for (unsigned index : {3u, 4u, 5u}) {
        auto other = material; other.genericMaterialValues[index] = 0.25f;
        Check(!NativeFixedSkyColor(other), "Nonzero diffuse RGB accepted");
    }
    for (unsigned index : {3u, 4u, 5u, 6u, 11u, 12u, 13u}) {
        auto other = material;
        other.genericMaterialValues[index] = std::numeric_limits<float>::quiet_NaN();
        Check(!NativeFixedSkyColor(other), "Nonfinite material accepted");
    }
    material.hasGenericMaterial = false;
    Check(!NativeFixedSkyColor(material), "Missing material accepted");
}
std::map<unsigned, Stage> Stages() {
    std::istringstream input(Read(std::string(FOREVERVIEWER_FIXTURES) + "/fixed_sky_native.tsv"));
    std::map<unsigned, Stage> stages;
    std::string line;
    unsigned count = 0;
    while (std::getline(input, line)) {
        if (line.empty() || line.front() == '#') continue;
        std::istringstream row(line); row >> std::hex;
        Stage stage{};
        for (auto &value : stage) Check(bool(row >> value), "Invalid native stage record");
        Check(stage[1] == 0 && stage[2] == 0 && stage[3] < 2 && stage[11] == 1,
                "Unexpected native stage context");
        if (stage[3] == 0) stages.emplace(stage[0], stage);
        else {
            const auto &previous = stages.at(stage[0]);
            Check(std::equal(stage.begin() + 4, stage.end(), previous.begin() + 4),
                    "Stage index changes the native sky operation");
        }
        ++count;
    }
    Check(count == 6 && stages.size() == 3, "Incomplete native stage fixture");
    return stages;
}
Color ApplyStage(const Stage &stage, const Color &diffuse, const Color &current, const Color &texture) {
    const std::array<Color, 3> arguments{diffuse, current, texture};
    Color result{};
    for (unsigned channel = 0; channel < 4; ++channel) {
        const unsigned offset = channel == 3 ? 8 : 5;
        const float a = arguments.at(stage[offset + 1])[channel];
        const float b = arguments.at(stage[offset + 2])[channel];
        switch (stage[offset]) {
        case 2: result[channel] = a; break; // D3DTOP_SELECTARG1
        case 3: result[channel] = b; break; // D3DTOP_SELECTARG2
        case 4: result[channel] = a * b; break; // D3DTOP_MODULATE
        case 13: result[channel] = a * texture[3] + b * (1.0f - texture[3]); break;
        default: throw std::runtime_error("Unqualified native stage operation");
        }
        result[channel] = std::clamp(result[channel], 0.0f, 1.0f);
    }
    return result;
}
GLuint ProductProgram(const std::string &renderer) {
    const GLuint program = glCreateProgram();
    for (GLenum stage : {GL_VERTEX_SHADER, GL_FRAGMENT_SHADER}) {
        const std::string marker = std::string("constexpr const char *") +
                (stage == GL_VERTEX_SHADER ? "VertexShader" : "FragmentShader") + " = R\"glsl(";
        const auto begin = renderer.find(marker);
        Check(begin != std::string::npos, "Product shader missing");
        const auto offset = begin + marker.size(), end = renderer.find(")glsl\";", offset);
        Check(end != std::string::npos, "Product shader unterminated");
        const auto source = renderer.substr(offset, end - offset);
        const char *text = source.c_str();
        const GLuint shader = glCreateShader(stage);
        glShaderSource(shader, 1, &text, nullptr); glCompileShader(shader);
        GLint okay = 0; glGetShaderiv(shader, GL_COMPILE_STATUS, &okay);
        char log[2048]{}; glGetShaderInfoLog(shader, sizeof(log), nullptr, log);
        Check(okay, std::string("Product shader compilation: ") + log);
        glAttachShader(program, shader); glDeleteShader(shader);
    }
    glLinkProgram(program);
    GLint okay = 0; glGetProgramiv(program, GL_LINK_STATUS, &okay);
    Check(okay, "Product shader link failed");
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
    for (const auto *name : {"uNativeFixedSkyColor", "uNativeRaster", "uVisualProjectionCoordinates"})
        glUniform1i(glGetUniformLocation(program, name), 1);
    glUniform1i(glGetUniformLocation(program, "uMaterialMode"), 43);
    glUniform1i(glGetUniformLocation(program, "uBlend2Texture"), 4);
    glUniform3f(glGetUniformLocation(program, "uSkyGradientU"), 1, 0, 0);
    glUniform3f(glGetUniformLocation(program, "uSkyGradientV"), 0, 1, 0);
    constexpr std::array<float, 16> identity{1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1};
    for (const auto *name : {"uModel", "uVisualProjection"})
        glUniformMatrix4fv(glGetUniformLocation(program, name), 1, GL_FALSE, identity.data());
    glUseProgram(0);
    return program;
}
void Test() {
    const auto renderer = Read(FOREVERVIEWER_RENDERER_SOURCE);
    for (const auto *binding : {"? NativeFixedSkyColor(genericMaterial) : std::nullopt;",
            "setUniform1i(nativeFixedSkyColorLocation_, fixedSkyColor.has_value());",
            "glUniform4fv(fixedSkyColorLocation_, 1, fixedSkyColor->data());"})
        Check(renderer.find(binding) != std::string::npos, "Product color binding missing");
    const auto stages = Stages();
    AuthoredShaderSource vertex, pixel;
    vertex.name = "native-fixed-sky";
    vertex.text = Read(std::string(FOREVERVIEWER_FIXTURES) + "/fixed_sky_native.vhlsl");
    vertex.profile = "vs_2_0"; vertex.entryPoint = "vsMain";
    vertex.include = [](std::string_view name, bool, std::string_view) -> std::optional<std::string> {
        if (name != "Common.VHlsl.txt") return std::nullopt;
        // This qualification observes COLOR0, not the independent fog output.
        return "float GetFogInvIntens(float4 p, float3 e, float4 h) { return 1; }\n";
    };
    pixel.stage = AuthoredShaderStage::Pixel; pixel.name = "color-observer";
    pixel.text = "float4 main(float4 color:COLOR0):COLOR0 { return color; }";
    pixel.profile = "ps_2_0"; pixel.entryPoint = "main";
    std::string error;
    auto shaders = CompileAuthoredShaderPair(vertex, pixel, &error);
    Check(bool(shaders), error);
    auto native = AuthoredShaderPipeline::Create(*shaders, &error);
    Check(bool(native), error);
    const GLuint product = ProductProgram(renderer);
    AuthoredShaderConstantValues constants;
    const auto reg = [&](const char *name) {
        for (const auto &constant : shaders->vertex.constants)
            if (constant.name == name) return constant.firstRegister;
        throw std::runtime_error(std::string("Native constant missing: ") + name);
    };
    for (unsigned i = 0; i < 4; ++i) constants.floating[reg("GbxVisualPrCamera") + i][i] = 1;
    GLuint vao[2]{}, buffer = 0, framebuffer = 0, target = 0, textures[2]{};
    glGenVertexArrays(2, vao); glGenBuffers(1, &buffer);
    glBindBuffer(GL_ARRAY_BUFFER, buffer);
    constexpr std::array<float, 9> positions{-2,-2,0.5f, 6,-2,0.5f, -2,6,0.5f};
    glBufferData(GL_ARRAY_BUFFER, sizeof(positions), positions.data(), GL_STATIC_DRAW);
    Check(shaders->vertex.inputs.size() == 1, "Unexpected native sky input");
    for (unsigned i = 0; i < 2; ++i) {
        glBindVertexArray(vao[i]);
        const auto location = i == 0 ? shaders->vertex.inputs[0].location : 0;
        glEnableVertexAttribArray(location); glVertexAttribPointer(location, 3, GL_FLOAT, GL_FALSE, 0, nullptr);
    }
    glVertexAttrib4f(2, 0.125f, 0.25f, 0.5f, 0.75f);
    glGenFramebuffers(1, &framebuffer); glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glGenRenderbuffers(1, &target); glBindRenderbuffer(GL_RENDERBUFFER, target);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA32F, 4, 4);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, target);
    Check(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE, "Incomplete target");
    glGenTextures(2, textures);
    glDisable(GL_BLEND); glDisable(GL_DEPTH_TEST); glDisable(GL_CULL_FACE);
    glDisable(GL_DITHER); glDisable(GL_FRAMEBUFFER_SRGB);
    Check(NativeMainRasterSupported(), "Native raster unavailable");
    const NativeMainRasterScope raster(true, 4, 4);
    std::size_t words = 0, oldColorErrors = 0, oldBlendErrors = 0;
    for (unsigned test = 0; test < 256; ++test) {
        auto material = BaseMaterial();
        const Color values{float(test % 9) / 4 - 0.5f, float((test / 3) % 9) / 4 - 0.5f,
                float((test / 7) % 9) / 4 - 0.5f, float((test / 11) % 9) / 4 - 0.5f};
        for (unsigned c = 0; c < 3; ++c) material.genericMaterialValues[11 + c] = values[c];
        material.genericMaterialValues[6] = values[3];
        const auto color = NativeFixedSkyColor(material);
        Check(color && *color == values, "Material constant producer changed values");
        constants.floating[reg("GbxMaterialDiffuseRGBA")] = {0, 0, 0, values[3]};
        constants.floating[reg("GbxMaterialEmissiveRGB1")] = {values[0], values[1], values[2], 1};
        Image nativeColor{}, actual{};
        glUseProgram(0); glBindVertexArray(vao[0]);
        glClearColor(-1, -1, -1, -1); glClear(GL_COLOR_BUFFER_BIT);
        {
            auto draw = native->Bind({&constants, {}, {}}, {}, &error);
            Check(bool(draw), error); glDrawArrays(GL_TRIANGLES, 0, 3);
            glReadPixels(0, 0, 4, 4, GL_RGBA, GL_FLOAT, nativeColor.data());
        }
        const std::array<Color, 2> texels{{{0.25f, 0.5f, 0.75f, float(test % 5) / 4},
                {0.75f, 0.25f, 0.5f, float((test / 5) % 5) / 4}}};
        for (unsigned i = 0; i < 2; ++i) {
            glActiveTexture(i == 0 ? GL_TEXTURE0 : GL_TEXTURE4);
            glBindTexture(GL_TEXTURE_2D, textures[i]);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, 1, 1, 0, GL_RGBA, GL_FLOAT, texels[i].data());
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        }
        glUseProgram(product); glBindVertexArray(vao[1]);
        glUniform4fv(glGetUniformLocation(product, "uFixedSkyColor"), 1, color->data());
        glClear(GL_COLOR_BUFFER_BIT); glDrawArrays(GL_TRIANGLES, 0, 3);
        glReadPixels(0, 0, 4, 4, GL_RGBA, GL_FLOAT, actual.data());
        Check(glGetError() == GL_NO_ERROR, "GL error in sky qualification");
        for (unsigned p = 0; p < actual.size(); ++p) {
            if (nativeColor[p] == Color{-1, -1, -1, -1}) {
                Check(actual[p] == nativeColor[p], "Native/product coverage differs");
                continue;
            }
            for (unsigned c = 0; c < 4; ++c)
                Check(nativeColor[p][c] == std::clamp(values[c], 0.0f, 1.0f),
                        "Native COLOR0/coverage mismatch: case=" + std::to_string(test) +
                        " pixel=" + std::to_string(p) + " channel=" + std::to_string(c) +
                        " actual=" + std::to_string(nativeColor[p][c]) + " input=" + std::to_string(values[c]));
            auto expected = ApplyStage(stages.at(0), nativeColor[p], {}, texels[0]);
            expected = ApplyStage(stages.at(4), nativeColor[p], expected, texels[1]);
            expected = ApplyStage(stages.at(0x801), nativeColor[p], expected, {});
            Check(actual[p] == expected, "Product differs from native generated color/stage states");
            const float oldAlpha = (texels[0][3] * (1 - texels[1][3]) +
                    texels[1][3] * texels[1][3]) * nativeColor[p][3];
            oldBlendErrors += oldAlpha != expected[3];
            oldColorErrors += texels[0][3] * 0.75f != expected[3];
            words += 4;
        }
    }
    Check(words == 12288, "Unexpected native viewport coverage");
    Check(oldColorErrors > 0 && oldBlendErrors > 0, "Negative controls did not distinguish both fixes");
    std::cout << words << " exact float components; old vertex-alpha errors=" << oldColorErrors
              << "; old BlendAlpha errors=" << oldBlendErrors << '\n';
    glUseProgram(0); glBindVertexArray(0); glDeleteVertexArrays(2, vao); glDeleteBuffers(1, &buffer);
    glDeleteTextures(2, textures); glDeleteFramebuffers(1, &framebuffer); glDeleteRenderbuffers(1, &target);
    glDeleteProgram(product);
}
} // namespace

int main() {
    try {
        Qualification();
        const auto display = eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
        Check(eglInitialize(display, nullptr, nullptr) && eglBindAPI(EGL_OPENGL_API), "EGL initialization failed");
        const EGLint attributes[]{EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 3,
                EGL_CONTEXT_OPENGL_PROFILE_MASK, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT, EGL_NONE};
        const auto context = eglCreateContext(display, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, attributes);
        Check(context != EGL_NO_CONTEXT && eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context),
                "GL context creation failed");
        Test();
        eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        eglDestroyContext(display, context); eglTerminate(display);
        return 0;
    } catch (const std::exception &error) { std::cerr << error.what() << '\n'; return 1; }
}
