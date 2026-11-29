#include <epoxy/gl.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>

#include "app/viewer/native_bay_interior.h"
#include "fixtures/native_bay_interior_fixtures.h"
#include "fixtures/native_bay_optics_fixtures.h"
#include "fixtures/native_bay_lookup_fixtures.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <utility>

namespace {

void Require(bool value, const char *message) {
    if (!value) throw std::runtime_error(message);
}

void TestParameters() {
    using namespace foreverviewer;
    using forevervalidator::experimental::PhysicsSandboxShaderPass;
    const auto defaults = NativeBayInteriorParametersFor({});
    Require(defaults.gridOffset == std::array<float, 3>{0, 0, 0} &&
            defaults.inverseGridSize == std::array<float, 3>{0.0625f, 0.25f, 0.0625f} &&
            defaults.sphereScale == 0.6f, "Installed Bay shader defaults");
    PhysicsSandboxShaderPass pass;
    pass.vertexProgram.sourcePath = "Techno\\Media\\Text\\VHLSL\\Tex Pos Spec FCOut Tex FCInSph PC3.VHlsl.Txt";
    pass.pixelProgram.sourcePath = "Techno\\Media\\Text\\PHLSL\\DiffG X2 Spec FCOut Trans FCInSph PC3.PHlsl.Txt";
    forevervalidator::experimental::PhysicsSandboxRenderMaterial material;
    material.shaderPasses = {pass};
    material.shaderPassesComplete = true;
    material.effectiveShaderRequirementFlags = 0xb003d800u;
    material.shaderApplyField = 0x06000001u;
    material.transparent = true;
    Require(NativeBayInteriorHasOpaqueState(material),
            "Interior translucency is shader composition, not framebuffer blending");
    const auto opaque = material;
    for (const auto flags : {0xb003d880u, 0xb003d900u, 0xb003d980u}) {
        material.effectiveShaderRequirementFlags = flags;
        Require(!NativeBayInteriorHasOpaqueState(material), "Alpha/blend requirements are not overridden");
    }
    material = opaque;
    material.effectiveShaderRequirementFlags.reset();
    Require(!NativeBayInteriorHasOpaqueState(material), "Unknown requirements remain unknown");
    material = opaque; material.shaderPassesComplete = false;
    Require(!NativeBayInteriorHasOpaqueState(material), "Incomplete pass selection remains unchanged");
    material = opaque; material.shaderPasses.push_back(pass);
    Require(!NativeBayInteriorHasOpaqueState(material), "Multipass state is not inferred from the first pass");
    material = opaque; material.shaderPasses[0].pixelProgram.sourcePath = "unrelated.PHlsl.Txt";
    Require(!NativeBayInteriorHasOpaqueState(material), "Unrelated pixel programs remain unchanged");
    material = opaque; material.shaderPasses[0].vertexProgram.sourcePath = "unrelated.VHlsl.Txt";
    Require(!NativeBayInteriorHasOpaqueState(material), "Unrelated vertex programs remain unchanged");
    material = opaque; material.water = true;
    Require(!NativeBayInteriorHasOpaqueState(material), "Water stays on its separate route");
    for (const auto apply : {0x060000a4u, 0x06400001u, 0x05000001u, 0x06000021u}) {
        material = opaque; material.shaderApplyField = apply;
        Require(!NativeBayInteriorHasOpaqueState(material), "Nonneutral authored state remains unchanged");
    }
    pass.vertexProgram.loads = {{"GridSize", {3, 1, 1, 0}}, {"GridOffset", {3, 1, 1, 2}}};
    pass.vertexProgram.values = {{0.0625f, 0.375f, 0.0625f, 999}, {99, 99, 99, 99}, {0.1f, 0, 0.1f, -999}};
    pass.pixelProgram.loads = {{"SphereScale", {1, 1, 1, 1}}};
    pass.pixelProgram.values = {{99, 99, 99, 99}, {0.4f, 1, 2, 3}};
    const auto value = NativeBayInteriorParametersFor({pass});
    Require(value.gridOffset == std::array<float, 3>{0.1f, 0, 0.1f} &&
            value.inverseGridSize == std::array<float, 3>{0.0625f, 0.375f, 0.0625f} &&
            value.sphereScale == 0.4f, "Pass values, not hard-coded defaults or reciprocal GridSize");
    auto decoy = pass;
    decoy.vertexProgram.sourcePath = "unrelated.VHlsl.Txt";
    decoy.vertexProgram.values[0] = {17, 17, 17, 17};
    Require(NativeBayInteriorParametersFor({decoy, pass}).inverseGridSize == value.inverseGridSize,
            "Program identity, not material names or pass position");
    pass.vertexProgram.loads.insert(pass.vertexProgram.loads.begin(), {"GridSize", {4, 1, 1, 1}});
    Require(NativeBayInteriorParametersFor({pass}).inverseGridSize == value.inverseGridSize,
            "Mismatched prior shape is not retained by native constant refresh");
    pass.vertexProgram.loads[1].descriptorWords[3] = 200;
    Require(NativeBayInteriorParametersFor({pass}).inverseGridSize == defaults.inverseGridSize,
            "Malformed offset does not index beyond retained values");
    pass.pixelProgram.sourcePath = "unrelated.PHlsl.Txt";
    Require(NativeBayInteriorParametersFor({pass}).sphereScale == defaults.sphereScale,
            "Different pixel permutation is not admitted");
    pass.pixelProgram.sourcePath = "Techno\\Media\\Text\\PHLSL\\DiffG X2 Spec FCOut Trans FCInSph PC3.PHlsl.Txt";
    for (int coordinates = 0; coordinates <= 4; ++coordinates)
        Require(NativeBayUsesVertexEye({pass}, 32, coordinates) ==
                (coordinates == 1 || coordinates == 2), "Only proven ordinary/world visual frames");
    Require(!NativeBayUsesVertexEye({pass}, 31, 1), "Building and interior vertex identities differ");
    pass.vertexProgram.sourcePath = "Techno\\Media\\Text\\VHLSL\\Tex Pos Spec FCOut PC3.VHlsl.Txt";
    pass.pixelProgram.sourcePath = "Techno\\Media\\Text\\PHLSL\\DiffG_SelfI X2 Spec FCOut PC3.PHlsl.Txt";
    Require(NativeBayUsesVertexEye({pass}, 31, 1) && NativeBayUsesVertexEye({pass}, 31, 2),
            "Building eye transport uses its exact installed pair");
    Require(!NativeBayUsesVertexEye({pass}, 32, 1) && !NativeBayUsesVertexEye({}, 31, 1),
            "Unproven shader pairs remain on their existing path");
    Require(NativeBayProgramPairMatches({pass}, 31) &&
            !NativeBayProgramPairMatches({pass}, 32) &&
            !NativeBayProgramPairMatches({pass}, 30), "Prelight uses the exact optical pair");
    pass.pixelProgram.sourcePath = "unrelated.PHlsl.Txt";
    Require(!NativeBayProgramPairMatches({pass}, 31), "Vertex identity alone does not select Bay prelight");
}

void TestOpticsVertex(const std::string &source, const std::vector<NativeBayOpticsFixture> &fixtures) {
    const std::string marker = "constexpr const char *VertexShader = R\"glsl(";
    const auto begin = source.find(marker) + marker.size();
    const auto vertexSource = source.substr(begin, source.find(")glsl\";", begin) - begin);
    const GLuint shader = glCreateShader(GL_VERTEX_SHADER);
    const char *text = vertexSource.c_str();
    glShaderSource(shader, 1, &text, nullptr); glCompileShader(shader);
    GLint okay = GL_FALSE; glGetShaderiv(shader, GL_COMPILE_STATUS, &okay);
    Require(okay, "Bay optical vertex compile failed");
    const GLuint program = glCreateProgram(); glAttachShader(program, shader);
    const char *varyings[] = {"vWorldNormal", "vWaterEyeVector"};
    glTransformFeedbackVaryings(program, 2, varyings, GL_INTERLEAVED_ATTRIBS);
    glLinkProgram(program); glGetProgramiv(program, GL_LINK_STATUS, &okay);
    Require(okay, "Bay optical transform feedback link failed"); glUseProgram(program);
    GLuint vao = 0, buffers[2]{}, framebuffer = 0, color = 0;
    glGenFramebuffers(1, &framebuffer); glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glGenRenderbuffers(1, &color); glBindRenderbuffer(GL_RENDERBUFFER, color);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, 1, 1);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, color);
    glGenVertexArrays(1, &vao); glBindVertexArray(vao);
    glGenBuffers(2, buffers); glBindBuffer(GL_ARRAY_BUFFER, buffers[0]);
    for (int attribute : {0, 11}) {
        glEnableVertexAttribArray(attribute);
        glVertexAttribPointer(attribute, 3, GL_FLOAT, GL_FALSE, 0, nullptr);
    }
    glBindBuffer(GL_TRANSFORM_FEEDBACK_BUFFER, buffers[1]);
    glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, buffers[1]);
    glBufferData(GL_TRANSFORM_FEEDBACK_BUFFER, 24, nullptr, GL_STREAM_READ);
    glEnable(GL_RASTERIZER_DISCARD);
    glUniform1i(glGetUniformLocation(program, "uNativeBayEye"), GL_TRUE);
    unsigned differences = 0;
    unsigned packedConversionDifferences = 0;
    float maxError = 0;
    for (const auto &fixture : fixtures) {
        std::array<float, 26> input; std::memcpy(input.data(), fixture.input.data(), sizeof(input));
        std::array<float, 16> model{}; model[15] = 1;
        for (unsigned c = 0; c < 4; ++c) for (unsigned r = 0; r < 3; ++r)
            model[c * 4 + r] = input[12 + c * 3 + r];
        glUniformMatrix4fv(glGetUniformLocation(program, "uModel"), 1, GL_FALSE, model.data());
        glUniformMatrix3fv(glGetUniformLocation(program, "uBayVisualToWorld"), 1, GL_FALSE, input.data() + 12);
        glUniform3fv(glGetUniformLocation(program, "uBayEyeInVisual"), 1, input.data() + 8);
        glUniform1i(glGetUniformLocation(program, "uVisualProjectionCoordinates"), fixture.input[25] ? 2 : 1);
        glBufferData(GL_ARRAY_BUFFER, sizeof(input), input.data(), GL_STATIC_DRAW);
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, fixture.input[25] ? 4 : 3,
                fixture.input[25] ? GL_INT_2_10_10_10_REV : GL_FLOAT,
                fixture.input[25] ? GL_TRUE : GL_FALSE, 0,
                reinterpret_cast<void *>((fixture.input[25] ? 24u : 4u) * sizeof(float)));
        for (int mode : {31, 32}) {
            glUniform1i(glGetUniformLocation(program, "uMaterialMode"), mode);
            glBeginTransformFeedback(GL_POINTS); glDrawArrays(GL_POINTS, 0, 1); glEndTransformFeedback();
            std::array<std::uint32_t, 6> actual{};
            glGetBufferSubData(GL_TRANSFORM_FEEDBACK_BUFFER, 0, sizeof(actual), actual.data());
            for (unsigned c = 0; c < actual.size(); ++c) {
                differences += actual[c] != fixture.expected[c];
                const auto ulps = std::max(actual[c], fixture.expected[c]) - std::min(actual[c], fixture.expected[c]);
                if (fixture.input[25] && c < 3) {
                    packedConversionDifferences += actual[c] != fixture.expected[c];
                    Require(ulps <= 1, "DEC3N conversion differs by more than one ULP");
                } else {
                    Require(actual[c] == fixture.expected[c], "Native floating-point optical vertex arithmetic differs");
                }
                float a, b; std::memcpy(&a, &actual[c], 4); std::memcpy(&b, &fixture.expected[c], 4);
                maxError = std::max(maxError, std::abs(a - b));
            }
        }
    }
    Require(glGetError() == GL_NO_ERROR, "Bay optical transform feedback GL error");
    glDeleteBuffers(2, buffers); glDeleteVertexArrays(1, &vao);
    glDeleteRenderbuffers(1, &color); glDeleteFramebuffers(1, &framebuffer);
    glDeleteProgram(program); glDeleteShader(shader);
    std::cout << fixtures.size() << " native optical vertices, " << differences
              << " differing components (two materials), max error " << maxError << '\n';
    Require(differences == packedConversionDifferences,
            "Only the native DEC3N input conversion may differ by one ULP across drivers");
}

void TestOpticsPixels(const std::string &source, const std::vector<NativeBayOpticsFixture> &fixtures,
                      bool spatialLookups = false) {
    const auto shaderText = [&](const char *name) {
        const std::string marker = std::string("constexpr const char *") + name + " = R\"glsl(";
        const auto begin = source.find(marker) + marker.size();
        return source.substr(begin, source.find(")glsl\";", begin) - begin);
    };
    std::vector<GLuint> textures;
    const auto texture = [&](int unit, GLenum target) {
        GLuint name; glGenTextures(1, &name); textures.push_back(name);
        glActiveTexture(GL_TEXTURE0 + unit); glBindTexture(target, name);
        glTexParameteri(target, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(target, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        for (auto axis : {GL_TEXTURE_WRAP_S, GL_TEXTURE_WRAP_T, GL_TEXTURE_WRAP_R})
            glTexParameteri(target, axis, GL_CLAMP_TO_EDGE);
        return name;
    };
    for (int unit : {0, 3, 4, 5, 6, 7}) {
        texture(unit, GL_TEXTURE_2D);
        const int width = unit == 5 ? 64 : spatialLookups && unit == 3 ? 8 : 1;
        const int height = spatialLookups ? (unit == 5 ? 128 : unit == 3 ? 32 : 1) : 1;
        std::vector<float> pixels(width * height * 4, 0);
        if (unit == 0) pixels[3] = 0.75f;
        if (unit == 4) std::fill(pixels.begin(), pixels.end(), 0.5f);
        if (unit == 5 || (spatialLookups && unit == 3))
            for (int y = 0; y < height; ++y) for (int x = 0; x < width; ++x)
                for (int c = 0; c < 4; ++c) pixels[(y * width + x) * 4 + c] = !spatialLookups
                        ? float(x + 1) / 64 : unit == 5 ? float(x + y + 2) / 256
                        : float(x + 3 * y + 1) / 128;
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, width, height, 0, GL_RGBA, GL_FLOAT, pixels.data());
    }
    for (int unit : {1, 8}) {
        texture(unit, GL_TEXTURE_CUBE_MAP);
        for (unsigned face = 0; face < 6; ++face) {
            std::array<float, 8 * 8 * 4> pixels{};
            if (unit == 1) for (unsigned y = 0; y < 8; ++y) for (unsigned x = 0; x < 8; ++x) {
                const unsigned index = (y * 8 + x) * 4;
                pixels[index] = float(face + 1) / 8;
                pixels[index + 1] = float(x + 1) / 16;
                pixels[index + 2] = float(y + 1) / 16;
                pixels[index + 3] = 1;
            }
            glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + face, 0, GL_RGBA32F, 8, 8, 0, GL_RGBA, GL_FLOAT, pixels.data());
        }
    }
    GLuint vao = 0, framebuffer = 0, color = 0;
    glGenVertexArrays(1, &vao); glBindVertexArray(vao);
    glGenFramebuffers(1, &framebuffer); glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glGenRenderbuffers(1, &color); glBindRenderbuffer(GL_RENDERBUFFER, color);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA32F, 1, 1);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, color);
    glDisable(GL_RASTERIZER_DISCARD); glViewport(0, 0, 1, 1);
    for (int negativeControl = 0; negativeControl < (spatialLookups ? 3 : 2); ++negativeControl) {
        GLuint program = glCreateProgram(); std::vector<GLuint> shaders;
        for (auto stage : {GL_VERTEX_SHADER, GL_FRAGMENT_SHADER}) {
            auto code = shaderText(stage == GL_VERTEX_SHADER ? "VertexShader" : "FragmentShader");
            if (stage == GL_FRAGMENT_SHADER && negativeControl == 1) {
                auto begin = code.find("if (uMaterialMode == 31)");
                const auto end = code.find("if (uMaterialMode == 33)", begin);
                unsigned edits = 0;
                while ((begin = code.find("vec3 normal = vWorldNormal;", begin)) < end) {
                    code.replace(begin, std::strlen("vec3 normal = vWorldNormal;"), "vec3 normal = normalize(vWorldNormal);");
                    ++edits; ++begin;
                }
                Require(edits == 2, "Normalization negative control must affect both Bay branches");
            }
            if (stage == GL_FRAGMENT_SHADER && negativeControl == 2) {
                for (const char *coordinate : {"reflectDotLight", "fresnelCoordinate"}) {
                    const std::string from = std::string("vec2(") + coordinate + ")";
                    const std::string to = std::string("vec2(") + coordinate + ", 0.5)";
                    auto begin = code.find("if (uMaterialMode == 31)");
                    unsigned edits = 0;
                    while ((begin = code.find(from, begin)) < code.find("if (uMaterialMode == 33)")) {
                        code.replace(begin, from.size(), to); begin += to.size(); ++edits;
                    }
                    Require(edits == 2, "Lookup negative control must affect both Bay branches");
                }
            }
            const auto shader = glCreateShader(stage); shaders.push_back(shader);
            const char *text = code.c_str(); glShaderSource(shader, 1, &text, nullptr); glCompileShader(shader);
            GLint okay; glGetShaderiv(shader, GL_COMPILE_STATUS, &okay);
            if (!okay) { char log[4096]{}; glGetShaderInfoLog(shader, sizeof(log), nullptr, log); throw std::runtime_error(log); }
            glAttachShader(program, shader);
        }
        glLinkProgram(program); GLint okay; glGetProgramiv(program, GL_LINK_STATUS, &okay);
        Require(okay, "Bay production optical pixel program link failed"); glUseProgram(program);
        GLint uniforms; glGetProgramiv(program, GL_ACTIVE_UNIFORMS, &uniforms);
        for (int i = 0; i < uniforms; ++i) {
            char name[256]{}; GLint count; GLenum type;
            glGetActiveUniform(program, i, sizeof(name), nullptr, &count, &type, name);
            if (type != GL_SAMPLER_2D && type != GL_SAMPLER_CUBE && type != GL_SAMPLER_2D_SHADOW) continue;
            std::vector<GLint> units(count, type == GL_SAMPLER_CUBE ? 1 : type == GL_SAMPLER_2D_SHADOW ? 2 : 0);
            glUniform1iv(glGetUniformLocation(program, name), count, units.data());
        }
        const std::array<std::pair<const char *, int>, 8> samplers{{
            {"uTexture",0},{"uEnvironmentTexture",1},{"uSpecularTexture",3},{"uCloudTexture",4},
            {"uFresnelTexture",5},{"uSelfIllumTexture",6},{"uTranslucentTexture",7},{"uParaSphereTexture",8}}};
        for (const auto &sampler : samplers) glUniform1i(glGetUniformLocation(program, sampler.first), sampler.second);
        const std::array<float,16> identity{{1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1}};
        const std::array<float,9> rotation{{1,0,0, 0,1,0, 0,0,1}};
        std::array<float,16> projection{}; projection[14] = 0.5f; projection[15] = 1;
        glUniformMatrix4fv(glGetUniformLocation(program, "uModel"),1,GL_FALSE,identity.data());
        glUniformMatrix4fv(glGetUniformLocation(program, "uViewProjection"),1,GL_FALSE,projection.data());
        glUniformMatrix4fv(glGetUniformLocation(program, "uVisualProjection"),1,GL_FALSE,projection.data());
        glUniformMatrix3fv(glGetUniformLocation(program, "uBayVisualToWorld"),1,GL_FALSE,rotation.data());
        glUniform1i(glGetUniformLocation(program, "uNativeBayEye"),1);
        glUniform1i(glGetUniformLocation(program, "uVisualProjectionCoordinates"),1);
        glUniform3f(glGetUniformLocation(program, "uSunDirection"),0,1,0);
        if (spatialLookups) glUniform3f(glGetUniformLocation(program, "uSunColor"),0.25f,0.5f,0.75f);
        glVertexAttrib2f(3,0.5f,0.5f);
        unsigned differences = 0;
        bool reportedDifference = false;
        for (const auto &fixture : fixtures) {
            std::array<float,6> input; std::memcpy(input.data(),fixture.expected.data(),sizeof(input));
            glVertexAttrib3fv(1,input.data()); glVertexAttrib3fv(0,input.data()+3);
            for (int mode : {31,32}) {
                glUniform1i(glGetUniformLocation(program,"uMaterialMode"),mode);
                glDrawArrays(GL_POINTS,0,1);
                std::array<std::uint32_t,4> actual{};
                glReadPixels(0,0,1,1,GL_RGBA,GL_FLOAT,actual.data());
                for (unsigned c=0;c<4;++c) differences += actual[c] != fixture.pixel[c];
                if (negativeControl == 0 && actual != fixture.pixel && !reportedDifference) {
                    std::cerr << "Optical pixel mode " << mode << " words:" << std::hex;
                    for (unsigned c=0;c<4;++c) std::cerr << ' ' << actual[c] << '/' << fixture.pixel[c];
                    std::cerr << std::dec << '\n'; reportedDifference = true;
                }
            }
        }
        Require(glGetError() == GL_NO_ERROR,"Bay production optical pixel GL error");
        std::cout << fixtures.size() << " native optical pixels, " << differences
                  << " differing components (two materials, spatial lookups " << spatialLookups
                  << ", negative control " << negativeControl << ")\n";
        Require(negativeControl != 0 ? differences != 0 : differences == 0,
                "Original pixel response must match and reject altered normals or lookup coordinates");
        glDeleteProgram(program); for (auto shader : shaders) glDeleteShader(shader);
    }
    glDeleteTextures(static_cast<GLsizei>(textures.size()),textures.data());
    glDeleteRenderbuffers(1,&color); glDeleteFramebuffers(1,&framebuffer); glDeleteVertexArrays(1,&vao);
}

void TestVertex(const std::string &source, const std::vector<NativeBayInteriorFixture> &fixtures) {
    const std::string marker = "constexpr const char *VertexShader = R\"glsl(";
    const auto declaration = source.find(marker);
    Require(declaration != std::string::npos, "Production vertex shader not found");
    const auto begin = declaration + marker.size();
    const auto end = source.find(")glsl\";", begin);
    Require(end != std::string::npos, "Production vertex shader not terminated");
    const auto vertexSource = source.substr(begin, end - begin);
    const GLuint shader = glCreateShader(GL_VERTEX_SHADER);
    const char *text = vertexSource.c_str();
    glShaderSource(shader, 1, &text, nullptr); glCompileShader(shader);
    GLint okay = GL_FALSE; glGetShaderiv(shader, GL_COMPILE_STATUS, &okay);
    if (!okay) {
        char log[4096]{}; glGetShaderInfoLog(shader, sizeof(log), nullptr, log);
        throw std::runtime_error(log);
    }
    const GLuint program = glCreateProgram(); glAttachShader(program, shader);
    const char *varyings[] = {"vWaterBumpCoordinates"};
    glTransformFeedbackVaryings(program, 1, varyings, GL_INTERLEAVED_ATTRIBS);
    glLinkProgram(program); glGetProgramiv(program, GL_LINK_STATUS, &okay);
    Require(okay, "Bay transform feedback link failed"); glUseProgram(program);
    GLuint vao = 0, buffers[2]{}, framebuffer = 0, color = 0;
    glGenFramebuffers(1, &framebuffer); glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glGenRenderbuffers(1, &color); glBindRenderbuffer(GL_RENDERBUFFER, color);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, 1, 1);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, color);
    glGenVertexArrays(1, &vao); glBindVertexArray(vao);
    glGenBuffers(2, buffers); glBindBuffer(GL_ARRAY_BUFFER, buffers[0]);
    glEnableVertexAttribArray(0); glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 16, nullptr);
    glEnableVertexAttribArray(11); glVertexAttribPointer(11, 3, GL_FLOAT, GL_FALSE, 16, nullptr);
    glBindBuffer(GL_TRANSFORM_FEEDBACK_BUFFER, buffers[1]);
    glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, buffers[1]);
    glBufferData(GL_TRANSFORM_FEEDBACK_BUFFER, 16, nullptr, GL_STREAM_READ);
    glEnable(GL_RASTERIZER_DISCARD);
    glUniform1i(glGetUniformLocation(program, "uMaterialMode"), 32);
    const std::array<float, 16> identity{{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}};
    glUniformMatrix4fv(glGetUniformLocation(program, "uModel"), 1, GL_FALSE, identity.data());
    unsigned differences = 0, beforeDifferences = 0;
    for (const auto &fixture : fixtures) {
        std::array<float, 12> input; std::memcpy(input.data(), fixture.input.data(), sizeof(input));
        glUniform3fv(glGetUniformLocation(program, "uBayGridOffset"), 1, input.data() + 4);
        glUniform3fv(glGetUniformLocation(program, "uBayInvGridSize"), 1, input.data() + 8);
        glBufferData(GL_ARRAY_BUFFER, 16, input.data(), GL_STATIC_DRAW);
        for (int packed : {0, 1}) {
            glUniform1i(glGetUniformLocation(program, "uHasPackedWorldPosition"), packed);
            glBeginTransformFeedback(GL_POINTS); glDrawArrays(GL_POINTS, 0, 1); glEndTransformFeedback();
            std::array<std::uint32_t, 4> actual{};
            glGetBufferSubData(GL_TRANSFORM_FEEDBACK_BUFFER, 0, sizeof(actual), actual.data());
            for (unsigned component = 0; component < 3; ++component)
                differences += actual[component] != fixture.expected[component];
        }
        for (unsigned component = 0; component < 3; ++component) {
            const float old = input[component] * (component == 1 ? 0.25f : 0.0625f);
            std::uint32_t bits; std::memcpy(&bits, &old, 4);
            beforeDifferences += bits != fixture.expected[component];
        }
    }
    Require(glGetError() == GL_NO_ERROR, "Bay transform feedback GL error");
    glDeleteBuffers(2, buffers); glDeleteVertexArrays(1, &vao);
    glDeleteRenderbuffers(1, &color); glDeleteFramebuffers(1, &framebuffer);
    glDeleteProgram(program); glDeleteShader(shader);
    std::cout << fixtures.size() << " native vertices, " << differences
              << " differing components (two input paths), prior formula " << beforeDifferences << '\n';
    Require(differences == 0, "Production Bay grid differs from original vertex shader");
    Require(beforeDifferences != 0, "Native corpus fails to reject prior hard-coded grid");
}

} // namespace

int main(int argc, char **argv) {
    EGLDisplay display = EGL_NO_DISPLAY; EGLContext context = EGL_NO_CONTEXT;
    int result = 0;
    try {
        Require(argc == 2 || argc == 4 || argc == 6 || argc == 7 || argc == 8,
                "Renderer path, optional grid, optical vertex and optical pixel native fixtures required");
        TestParameters();
        std::ifstream input(argv[1]);
        const std::string source((std::istreambuf_iterator<char>(input)), {});
        std::vector<NativeBayInteriorFixture> fixtures(NativeBayInteriorFixtures.begin(), NativeBayInteriorFixtures.end());
        if (argc >= 4) {
            std::ifstream in(argv[2], std::ios::binary), out(argv[3], std::ios::binary);
            Require(in.good() && out.good(), "Missing native fixtures"); fixtures.clear();
            NativeBayInteriorFixture fixture;
            while (in.read(reinterpret_cast<char *>(fixture.input.data()), sizeof(fixture.input))) {
                std::array<std::uint32_t, 4> words{};
                Require(static_cast<bool>(out.read(reinterpret_cast<char *>(words.data()), sizeof(words))), "Truncated native output");
                std::copy_n(words.begin(), 3, fixture.expected.begin()); fixtures.push_back(fixture);
            }
            Require(in.eof() && out.peek() == std::char_traits<char>::eof(), "Fixture extent mismatch");
        }
        display = eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
        Require(eglInitialize(display, nullptr, nullptr) && eglBindAPI(EGL_OPENGL_API), "Bay EGL initialization failed");
        const EGLint attributes[] = {EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 3,
            EGL_CONTEXT_OPENGL_PROFILE_MASK, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT, EGL_NONE};
        context = eglCreateContext(display, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, attributes);
        Require(context != EGL_NO_CONTEXT && eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context), "Bay EGL context failed");
        TestVertex(source, fixtures);
        std::vector<NativeBayOpticsFixture> optics(NativeBayOpticsFixtures.begin(), NativeBayOpticsFixtures.end());
        if (argc >= 6) {
            std::ifstream in(argv[4], std::ios::binary), out(argv[5], std::ios::binary);
            std::ifstream pixels;
            if (argc >= 7) pixels.open(argv[6], std::ios::binary);
            Require(in.good() && out.good(), "Missing optical fixtures"); optics.clear();
            NativeBayOpticsFixture fixture;
            while (in.read(reinterpret_cast<char *>(fixture.input.data()), sizeof(fixture.input))) {
                std::array<std::uint32_t, 8> words{};
                Require(static_cast<bool>(out.read(reinterpret_cast<char *>(words.data()), sizeof(words))), "Truncated optical output");
                std::copy_n(words.begin(), 3, fixture.expected.begin());
                std::copy_n(words.begin() + 4, 3, fixture.expected.begin() + 3); optics.push_back(fixture);
                if (argc >= 7)
                    Require(static_cast<bool>(pixels.read(reinterpret_cast<char *>(optics.back().pixel.data()),
                            sizeof(optics.back().pixel))), "Truncated optical pixel output");
            }
            Require(in.eof() && out.peek() == std::char_traits<char>::eof(), "Optical fixture extent mismatch");
            Require(argc < 7 || pixels.peek() == std::char_traits<char>::eof(), "Optical pixel extent mismatch");
        }
        TestOpticsVertex(source, optics);
        // The compact original pixel corpus is independent of optional vertex-only fixtures.
        TestOpticsPixels(source, argc >= 7 ? optics :
                std::vector<NativeBayOpticsFixture>(NativeBayOpticsFixtures.begin(), NativeBayOpticsFixtures.end()));
        auto lookups = argc == 8 ? optics :
                std::vector<NativeBayOpticsFixture>(NativeBayOpticsFixtures.begin(), NativeBayOpticsFixtures.end());
        if (argc == 8) {
            std::ifstream pixels(argv[7], std::ios::binary);
            for (auto &fixture : lookups)
                Require(static_cast<bool>(pixels.read(reinterpret_cast<char *>(fixture.pixel.data()),
                        sizeof(fixture.pixel))), "Truncated lookup pixel output");
            Require(pixels.peek() == std::char_traits<char>::eof(), "Lookup pixel extent mismatch");
        } else {
            Require(lookups.size() == NativeBayLookupPixels.size(), "Lookup fixture count changed");
            for (std::size_t i = 0; i < lookups.size(); ++i) lookups[i].pixel = NativeBayLookupPixels[i];
        }
        TestOpticsPixels(source, lookups, true);
    } catch (const std::exception &error) { std::cerr << error.what() << '\n'; result = 1; }
    if (context != EGL_NO_CONTEXT) {
        eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT); eglDestroyContext(display, context);
    }
    if (display != EGL_NO_DISPLAY) eglTerminate(display);
    return result;
}
