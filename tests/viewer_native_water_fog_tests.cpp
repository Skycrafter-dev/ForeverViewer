#include "app/viewer/authored_shader_pipeline.h"
#include "app/viewer/native_main_raster.h"
#include "app/viewer/world_light_binding.h"
#include "app/viewer/world_texture_units.h"
#include "engine/rendering/native_water_fog.h"
#include "engine/rendering/plug_bitmap_render.h"

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <sstream>
#include <stdexcept>

namespace {
using namespace foreverviewer;
using Material = forevervalidator::experimental::PhysicsSandboxRenderMaterial;
using Color = std::array<float, 4>;
using Image = std::array<Color, 64>;
void Check(bool condition, const std::string &message) {
    if (!condition) throw std::runtime_error(message);
}
std::string Read(const std::string &path) {
    std::ifstream input(path, std::ios::binary);
    Check(bool(input), "Missing input: " + path);
    return {std::istreambuf_iterator<char>(input), {}};
}
std::string Fixture(const std::string &name) { return Read(std::string(FOREVERVIEWER_FIXTURES) + "/" + name); }
void Selection() {
    std::istringstream input(Fixture("fog.tsv"));
    std::string line;
    unsigned cases = 0, changedAlpha = 0;
    while (std::getline(input, line)) {
        if (line.empty() || line.front() == '#') continue;
        unsigned queue, gpu, zone, tileBits, alphaFlag, components, layers, index, shader, bindings, alpha;
        std::istringstream row(line);
        Check(bool(row >> queue >> gpu >> zone >> std::hex >> tileBits >> std::dec >> alphaFlag
                >> components >> layers >> std::hex >> index >> std::dec >> shader >> bindings >> alpha),
                "Invalid native fog row");
        float tile; std::memcpy(&tile, &tileBits, 4);
        Material material;
        material.shaderTextureApplyCount = layers;
        material.shaderTextureApplySlotsComplete = material.shaderPassesComplete = true;
        material.shaderPasses.resize(1);
        material.shaderPasses[0].pixelProgram.outputAlphaTextureApplyIndex = index;
        material.bitmaps.resize(layers);
        for (unsigned i = 0; i < layers; ++i) material.bitmaps[i].shaderTextureApplyIndex = i;
        const auto *selected = NativeWorldOutputAlphaBitmap(material);
        const auto selectedLayer = selected ? unsigned(selected - material.bitmaps.data()) : 999u;
        const bool eligible = selected && (selectedLayer == 1u || components >= 4u);
        const auto actual = NativeWaterFog::Shader(gpu, NativeWaterFog::Tiled(zone, tile),
                alphaFlag ? 0x80u : 0u, eligible);
        Check(actual == shader, "Native shader selection mismatch at " + std::to_string(cases));
        Check(bindings == 1u + (actual & 1u), "Native bitmap count mismatch");
        Check(alpha == ((actual & 1u) ? selectedLayer : 999u), "Native output-alpha identity mismatch");
        changedAlpha += bool(alphaFlag) != bool(actual & 1u);
        ++cases;
    }
    Check(cases == 4096 && changedAlpha != 0, "Incomplete selection/negative control corpus");
    CPlugBitmapRenderWater render;
    Check(render.FogDepthParameters() == std::array<float, 2>{1.0f, 0.1f}, "Native constructor parameters");
    std::cout << cases << " native selections; old alpha decisions differ in " << changedAlpha << " cases\n";
}
GLuint Product(const std::string &renderer) {
    const GLuint program = glCreateProgram();
    for (GLenum stage : {GL_VERTEX_SHADER, GL_FRAGMENT_SHADER}) {
        const auto marker = std::string("constexpr const char *") +
                (stage == GL_VERTEX_SHADER ? "VertexShader" : "FragmentShader") + " = R\"glsl(";
        const auto begin = renderer.find(marker);
        Check(begin != std::string::npos, "Product shader missing");
        const auto offset = begin + marker.size(), end = renderer.find(")glsl\";", offset);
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
    char log[2048]{}; glGetProgramInfoLog(program, sizeof(log), nullptr, log);
    Check(okay, std::string("Product shader link failed: ") + log);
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
    for (const auto *name : {"uWaterFogPass", "uNativeRaster", "uVisualProjectionCoordinates"})
        glUniform1i(glGetUniformLocation(program, name), 1);
    std::array<GLint, WorldTextureUnits::ShadowCount> shadowUnits{};
    for (std::size_t i = 0; i < shadowUnits.size(); ++i)
        shadowUnits[i] = WorldTextureUnits::ShadowFirst + static_cast<GLint>(i);
    glUniform1iv(glGetUniformLocation(program, "uShadowTextures"), shadowUnits.size(), shadowUnits.data());
    glUniform1i(glGetUniformLocation(program, "uWaterFogTexture"), WorldTextureUnits::WaterFog);
    constexpr std::array<float, 16> identity{1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1};
    glUniformMatrix4fv(glGetUniformLocation(program, "uVisualProjection"), 1, GL_FALSE, identity.data());
    return program;
}
std::array<GLuint, WorldTextureUnits::ShadowCount> ShadowBindings(GLuint fogTexture) {
    std::array<GLuint, WorldTextureUnits::ShadowCount> shadows{};
    glGenTextures(shadows.size(), shadows.data());
    constexpr float depth = 0.75f;
    for (std::size_t i = 0; i < shadows.size(); ++i) {
        glActiveTexture(GL_TEXTURE0 + WorldTextureUnits::ShadowFirst + i);
        glBindTexture(GL_TEXTURE_2D, shadows[i]);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT16, 1, 1, 0,
                GL_DEPTH_COMPONENT, GL_FLOAT, &depth);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);
    }
    const auto retained = [&] {
        unsigned count = 0;
        for (std::size_t i = 0; i < shadows.size(); ++i) {
            glActiveTexture(GL_TEXTURE0 + WorldTextureUnits::ShadowFirst + i);
            GLint texture = 0;
            glGetIntegerv(GL_TEXTURE_BINDING_2D, &texture);
            count += static_cast<GLuint>(texture) == shadows[i];
        }
        return count;
    };
    glActiveTexture(GL_TEXTURE0 + WorldTextureUnits::ShadowFirst);
    glBindTexture(GL_TEXTURE_2D, fogTexture);
    Check(retained() == shadows.size() - 1, "Old fog binding must replace the base shadow");
    glActiveTexture(GL_TEXTURE0 + WorldTextureUnits::ShadowFirst);
    glBindTexture(GL_TEXTURE_2D, shadows[0]);
    glActiveTexture(GL_TEXTURE0 + WorldTextureUnits::WaterFog);
    glBindTexture(GL_TEXTURE_2D, fogTexture);
    Check(retained() == shadows.size(), "Fog binding replaced a shadow texture");
    Check(glGetError() == GL_NO_ERROR, "Shadow/fog binding GL error");
    return shadows;
}
unsigned Register(const CompiledAuthoredShader &shader, const char *name) {
    for (const auto &constant : shader.constants) if (constant.name == name) return constant.firstRegister;
    throw std::runtime_error(std::string("Native constant missing: ") + name);
}
void Test() {
    const auto renderer = Read(FOREVERVIEWER_RENDERER_SOURCE);
    for (const auto *binding : {"NativeWorldOutputAlphaBitmap(material)", "NativeWaterFog::Load(",
            "NativeWaterFog::Shader(", "waterFogConstants.fractionPlane.data()",
            "waterFogConstants.depth.data()", "materialWaterFogAlphaSamplers_[instance.materialIndex]",
            "glActiveTexture(GL_TEXTURE0 + WorldTextureUnits::WaterFog)",
            "glUniform1i(waterFogTextureLocation_, WorldTextureUnits::WaterFog)",
            "WorldTextureUnits::ShadowFirst + static_cast<GLint>(cascade)"})
        Check(renderer.find(binding) != std::string::npos, "Product fog binding missing");
    const GLuint product = Product(renderer);
    GLuint vao[2]{}, buffer = 0, framebuffer = 0, target = 0, textures[2]{};
    glGenVertexArrays(2, vao); glGenBuffers(1, &buffer);
    glBindBuffer(GL_ARRAY_BUFFER, buffer);
    constexpr std::array<float, 15> vertices{-2,-2,0.5f,-0.5f,-0.5f,
            6,-2,0.5f,3.5f,-0.5f, -2,6,0.5f,-0.5f,3.5f};
    glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices.data(), GL_STATIC_DRAW);
    glBindVertexArray(vao[1]);
    glEnableVertexAttribArray(0); glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 20, nullptr);
    glEnableVertexAttribArray(3); glVertexAttribPointer(3, 2, GL_FLOAT, GL_FALSE, 20, reinterpret_cast<void *>(12));
    glGenFramebuffers(1, &framebuffer); glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glGenRenderbuffers(1, &target); glBindRenderbuffer(GL_RENDERBUFFER, target);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA32F, 8, 8);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, target);
    Check(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE, "Incomplete target");
    glGenTextures(2, textures);
    std::array<Color, 256> fog{}, alpha{};
    for (unsigned i = 0; i < fog.size(); ++i) {
        fog[i] = {float(i % 16) / 16, float(i / 16) / 16, float((i * 7) % 19) / 32, 0.75f};
        const float thresholds[]{0.0f, std::nextafter(0.5f, 0.0f), 0.5f, std::nextafter(0.5f, 1.0f), 1.0f};
        alpha[i] = {0, 0, 0, thresholds[(i * 13 + i / 16) % 5]};
    }
    for (unsigned i = 0; i < 2; ++i) {
        glActiveTexture(i ? GL_TEXTURE4 : GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, textures[i]);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, 16, 16, 0, GL_RGBA, GL_FLOAT,
                i ? alpha.data() : fog.data());
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, i ? GL_NEAREST : GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, i ? GL_NEAREST : GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }
    glDisable(GL_BLEND); glDisable(GL_DEPTH_TEST); glDisable(GL_CULL_FACE);
    const auto shadows = ShadowBindings(textures[0]);
    glDisable(GL_DITHER); glDisable(GL_FRAMEBUFFER_SRGB);
    Check(NativeMainRasterSupported(), "Native raster unavailable");
    const NativeMainRasterScope raster(true, 8, 8);
    std::size_t words = 0, discarded = 0;
    float maximumError = 0;
    for (unsigned standard : {26u, 27u, 28u, 29u, 30u, 31u}) {
        AuthoredShaderSource vertex, pixel;
        vertex.name = "native-water-fog";
        // 28/29 have a fixed-function vertex producer. Only their pixel
        // programs are qualified here, using the identical TEXCOORD contract.
        vertex.text = Fixture("native-std-" + std::to_string(standard == 28 ? 26 : standard == 29 ? 27 : standard) + "-vertex.hlsl");
        vertex.profile = "vs_1_1"; vertex.entryPoint = "vsMain";
        pixel.stage = AuthoredShaderStage::Pixel; pixel.name = "native-water-fog";
        pixel.text = Fixture("native-std-" + std::to_string(standard) + "-pixel.hlsl");
        pixel.profile = "ps_2_0"; pixel.entryPoint = "psMain";
        pixel.include = [](std::string_view name, bool, std::string_view) -> std::optional<std::string> {
            return name == "Common.PHlsl.txt" ? std::optional<std::string>(Fixture("Common.PHlsl.txt")) : std::nullopt;
        };
        std::string error;
        auto shaders = CompileAuthoredShaderPair(vertex, pixel, &error);
        Check(bool(shaders), error);
        auto native = AuthoredShaderPipeline::Create(*shaders, &error);
        Check(bool(native), error);
        AuthoredShaderConstantValues vc, pc;
        const auto projection = Register(shaders->vertex, "GbxVisualPrCamera");
        const auto model = Register(shaders->vertex, "GbxVisualToWorld");
        for (unsigned i = 0; i < 4; ++i) vc.floating[projection + i][i] = 1;
        glBindVertexArray(vao[0]);
        for (unsigned i = 0; i < 16; ++i) glDisableVertexAttribArray(i);
        for (const auto &attribute : shaders->vertex.inputs) {
            const bool uv = attribute.name == "TEXCOORD";
            glEnableVertexAttribArray(attribute.location);
            glVertexAttribPointer(attribute.location, uv ? 2 : 3, GL_FLOAT, GL_FALSE, 20,
                    uv ? reinterpret_cast<void *>(12) : nullptr);
        }
        std::vector<AuthoredShaderTextureBinding> bindings;
        const auto alphaSlot = (standard & 1u) ? Register(shaders->pixel, "MapAlpha") : UINT32_MAX;
        for (const auto &sampler : shaders->pixel.samplers) {
            bindings.push_back({sampler.slot, textures[sampler.slot == alphaSlot ? 1 : 0], 0});
        }
        for (unsigned test = 0; test < 64; ++test) {
            const std::array<float, 16> matrix{1,0,0,0, 0,1,0,0, 0,0,1,0,
                    float(test % 5) * 0.25f, float(test % 13) * 0.5f - 2, 2.0f,1};
            // HLSL constants are row-major register vectors for these matrices.
            for (unsigned row = 0; row < 4; ++row)
                for (unsigned column = 0; column < 4; ++column)
                    vc.floating[model + row][column] = matrix[column * 4 + row];
            const auto constants = NativeWaterFog::Load(true, {0, 3, 0}, {0, 1, 0},
                    float(test % 7 + 1), std::array<float, 2>{float(test % 5 + 1), 0.1f});
            const Color eye{float(test % 3) - 1, float(test % 9) - 2, -1, 1};
            pc.floating[Register(shaders->pixel, "GbxEyeInWorld")] = eye;
            pc.floating[Register(shaders->pixel, "GbxWorldToWaterDepth")] = constants.plane;
            pc.floating[Register(shaders->pixel, "GbxWaterDepthMax_yInv_FracST")] = constants.depth;
            pc.floating[Register(shaders->pixel, "GbxDayTime")] = {0, float(test % 17) / 16, 0, 0};
            if (standard >= 30) pc.floating[Register(shaders->pixel, "GbxWorldToWaterFrac")] = constants.fractionPlane;
            Image expected{}, actual{};
            glUseProgram(0); glBindVertexArray(vao[0]);
            glClearColor(-1,-1,-1,-1); glClear(GL_COLOR_BUFFER_BIT);
            {
                auto draw = native->Bind({&vc, {}, {}}, {&pc, bindings, {}}, &error);
                Check(bool(draw), error); glDrawArrays(GL_TRIANGLES, 0, 3);
                glReadPixels(0, 0, 8, 8, GL_RGBA, GL_FLOAT, expected.data());
            }
            glUseProgram(product); glBindVertexArray(vao[1]);
            glUniformMatrix4fv(glGetUniformLocation(product, "uModel"), 1, GL_FALSE, matrix.data());
            glUniform3fv(glGetUniformLocation(product, "uCameraPosition"), 1, eye.data());
            glUniform4fv(glGetUniformLocation(product, "uWaterFogPlane"), 1, constants.plane.data());
            glUniform4fv(glGetUniformLocation(product, "uWaterFogFractionPlane"), 1, constants.fractionPlane.data());
            glUniform4fv(glGetUniformLocation(product, "uWaterFogDepth"), 1, constants.depth.data());
            glUniform1f(glGetUniformLocation(product, "uWaterFogDayTime"), float(test % 17) / 16);
            glUniform1i(glGetUniformLocation(product, "uWaterFogTiled"), standard >= 30);
            glUniform1i(glGetUniformLocation(product, "uWaterFogHasAlpha"), standard & 1u);
            for (unsigned i = 0; i < 2; ++i) {
                glActiveTexture(i ? GL_TEXTURE0 : GL_TEXTURE0 + WorldTextureUnits::WaterFog);
                glBindTexture(GL_TEXTURE_2D, textures[i]);
            }
            glClear(GL_COLOR_BUFFER_BIT); glDrawArrays(GL_TRIANGLES, 0, 3);
            glReadPixels(0, 0, 8, 8, GL_RGBA, GL_FLOAT, actual.data());
            Check(glGetError() == GL_NO_ERROR, "Fog qualification GL error");
            for (unsigned p = 0; p < actual.size(); ++p) {
                const bool empty = expected[p][0] == -1;
                Check((actual[p][0] == -1) == empty, "Fog alpha/coverage differs: standard=" +
                        std::to_string(standard) + " test=" + std::to_string(test) + " pixel=" +
                        std::to_string(p) + " expected=" + std::to_string(expected[p][0]) +
                        " actual=" + std::to_string(actual[p][0]));
                if (empty) { ++discarded; continue; }
                for (unsigned c = 0; c < 4; ++c) {
                    const float difference = std::abs(expected[p][c] - actual[p][c]);
                    maximumError = std::max(maximumError, difference);
                    Check(difference <= 0.000001f, "Fog pixel differs: standard=" + std::to_string(standard) +
                            " test=" + std::to_string(test) + " pixel=" + std::to_string(p) +
                            " expected=" + std::to_string(expected[p][c]) + " actual=" + std::to_string(actual[p][c]));
                    ++words;
                }
            }
        }
    }
    Check(words > 40000 && discarded > 0, "Fog raster corpus too small");
    std::cout << words << " float components; " << discarded << " discarded pixels; maximum error=" << maximumError << '\n';
    glUseProgram(0); glBindVertexArray(0); glDeleteVertexArrays(2, vao); glDeleteBuffers(1, &buffer);
    glDeleteTextures(2, textures); glDeleteFramebuffers(1, &framebuffer); glDeleteRenderbuffers(1, &target);
    glDeleteTextures(shadows.size(), shadows.data());
    glDeleteProgram(product);
}
}
int main() {
    try {
        Selection();
        const auto display = eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
        Check(eglInitialize(display, nullptr, nullptr) && eglBindAPI(EGL_OPENGL_API), "EGL initialization failed");
        const EGLint attributes[]{EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 3,
                EGL_CONTEXT_OPENGL_PROFILE_MASK, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT, EGL_NONE};
        const auto context = eglCreateContext(display, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, attributes);
        Check(context != EGL_NO_CONTEXT && eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context), "GL context failed");
        Test();
        eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        eglDestroyContext(display, context); eglTerminate(display);
        return 0;
    } catch (const std::exception &error) { std::cerr << error.what() << '\n'; return 1; }
}
