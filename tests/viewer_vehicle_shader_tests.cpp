#include <epoxy/gl.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>

#include "app/viewer/native_directional_shadow.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <iostream>
#include <iterator>
#include <regex>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

const char *rendererSource = FOREVERVIEWER_RENDERER_SOURCE_PATH;

std::string ShaderLiteral(const std::string &name) {
    std::ifstream input(rendererSource);
    const std::string source{std::istreambuf_iterator<char>(input), {}};
    const std::string marker = "constexpr const char *" + name + " = R\"glsl(";
    const auto declaration = source.find(marker);
    if (declaration == std::string::npos) throw std::runtime_error("scene shader declaration missing");
    const auto start = declaration + marker.size();
    const auto end = source.find(")glsl\";", start);
    if (end == std::string::npos) throw std::runtime_error("scene shader literal is unterminated");
    return source.substr(start, end - start);
}

GLuint Compile(GLenum kind, const std::string &source) {
    const GLuint shader = glCreateShader(kind);
    const char *text = source.c_str();
    glShaderSource(shader, 1, &text, nullptr);
    glCompileShader(shader);
    GLint okay = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &okay);
    if (!okay) {
        std::array<char, 4096> log{};
        glGetShaderInfoLog(shader, log.size(), nullptr, log.data());
        throw std::runtime_error(log.data());
    }
    return shader;
}

GLuint Link(const std::string &vertex, const std::string &fragment) {
    const GLuint vs = Compile(GL_VERTEX_SHADER, vertex);
    const GLuint fs = Compile(GL_FRAGMENT_SHADER, fragment);
    const GLuint program = glCreateProgram();
    glAttachShader(program, vs);
    glAttachShader(program, fs);
    glLinkProgram(program);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint okay = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &okay);
    if (!okay) {
        std::array<char, 4096> log{};
        glGetProgramInfoLog(program, log.size(), nullptr, log.data());
        throw std::runtime_error(log.data());
    }
    return program;
}

GLuint Program(const std::string &fragment, const std::string &overrides = {}) {
    // Use the production fragment shader verbatim. Supply deterministic
    // interpolants instead of duplicating its lighting equations in GLSL.
    std::string vertex = "#version 330 core\n";
    std::string assignments;
    const std::regex varying("\\bin (float|vec[234]) (v\\w+);");
    for (std::sregex_iterator i(fragment.begin(), fragment.end(), varying), end;
         i != end; ++i) {
        const std::string type = (*i)[1], name = (*i)[2];
        vertex += "out " + type + " " + name + ";\n";
        assignments += name + " = " + type + "(0.0);\n";
    }
    vertex += "void main() {\n" + assignments + R"glsl(
        vWorldNormal = vec3(0, 1, 0);
        vWorldPosition = vec3(0, 0, 0.5);
        vUv = vec2(0.5);
        vVehicleLocalLighting = vec3(0.2);
        vVehicleDiffuseLighting = vec3(0.6);
        vec2 vertices[3] = vec2[3](vec2(-1,-1), vec2(3,-1), vec2(-1,3));
        gl_Position = vec4(vertices[gl_VertexID], 0, 1);
    })glsl";
    vertex.insert(vertex.rfind('}'), overrides);
    return Link(vertex, fragment);
}

GLuint ColorTexture(unsigned unit, const std::array<float, 4> &color, bool cube = false) {
    GLuint texture = 0;
    glGenTextures(1, &texture);
    glActiveTexture(GL_TEXTURE0 + unit);
    const GLenum target = cube ? GL_TEXTURE_CUBE_MAP : GL_TEXTURE_2D;
    glBindTexture(target, texture);
    for (unsigned face = 0; face < (cube ? 6u : 1u); ++face) {
        glTexImage2D(cube ? GL_TEXTURE_CUBE_MAP_POSITIVE_X + face : target,
                     0, GL_RGBA32F, 1, 1, 0, GL_RGBA, GL_FLOAT, color.data());
    }
    glTexParameteri(target, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(target, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(target, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(target, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    return texture;
}

bool CheckVehicleShaders() {
    const GLuint program = Program(ShaderLiteral("FragmentShader"));
    GLint active = 0;
    GLint samplerLimit = 0;
    glGetProgramiv(program, GL_ACTIVE_UNIFORMS, &active);
    glGetIntegerv(GL_MAX_TEXTURE_IMAGE_UNITS, &samplerLimit);
    GLint samplerSlots = 0;
    for (GLint index = 0; index < active; ++index) {
        char name[256]{};
        GLint size = 0;
        GLenum type = 0;
        glGetActiveUniform(program, static_cast<GLuint>(index), sizeof(name),
                           nullptr, &size, &type, name);
        if (type == GL_SAMPLER_2D || type == GL_SAMPLER_CUBE ||
            type == GL_SAMPLER_2D_SHADOW) samplerSlots += size;
    }
    if (samplerSlots > 32 || samplerSlots > samplerLimit ||
        glGetUniformLocation(program, "uLightingTexture") < 0 ||
        glGetUniformLocation(program, "uLightFromMapTexture") >= 0) {
        throw std::runtime_error("main shader exceeded its sampler budget or lost the shared lighting binding");
    }
    glUseProgram(program);
    const auto integer = [program](const char *name, int value) {
        glUniform1i(glGetUniformLocation(program, name), value);
    };
    GLint count = 0;
    glGetProgramiv(program, GL_ACTIVE_UNIFORMS, &count);
    for (GLint i = 0; i < count; ++i) {
        std::array<char, 256> name{};
        GLint size = 0;
        GLenum type = 0;
        glGetActiveUniform(program, i, name.size(), nullptr, &size, &type, name.data());
        if (type == GL_SAMPLER_2D || type == GL_SAMPLER_CUBE || type == GL_SAMPLER_2D_SHADOW) {
            std::vector<GLint> units(size, type == GL_SAMPLER_CUBE ? 1 :
                                              type == GL_SAMPLER_2D_SHADOW ? 2 : 0);
            glUniform1iv(glGetUniformLocation(program, name.data()), size, units.data());
        }
    }
    std::vector<GLuint> textures;
    textures.push_back(ColorTexture(0, {0, 0, 0, 0}));
    textures.push_back(ColorTexture(1, {0, 0, 0, 0}, true));
    GLuint depth = 0;
    glGenTextures(1, &depth);
    textures.push_back(depth);
    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D, depth);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);
    const GLuint diffuse = ColorTexture(3, {0.2f, 0.3f, 0.4f, 0});
    textures.push_back(diffuse);
    const std::array<float, 4> cloudColor{0.25f, 0.4f, 0.75f, 1};
    textures.push_back(ColorTexture(4, cloudColor));
    const GLuint lightMap = ColorTexture(5, {0.5f, 0.25f, 0.75f, 1});
    textures.push_back(lightMap);
    textures.push_back(ColorTexture(6, {0.1f, 0.2f, 0.3f, 0.4f}));
    integer("uTexture", 3);
    integer("uCloudTexture", 4);
    integer("uLightingTexture", 5);
    integer("uHemiSpecTexture", 6);
    for (const char *name : {"uHasTexture", "uHasCloudTexture", "uHasLightFromMap", "uHasHemiSpec"}) integer(name, 1);
    integer("uAlphaCompare", 6);
    glUniform3f(glGetUniformLocation(program, "uAmbientColor"), 0.1f, 0.1f, 0.1f);
    glUniform3f(glGetUniformLocation(program, "uCameraPosition"), 0, 0, 2);
    glUniform3f(glGetUniformLocation(program, "uCameraForward"), 0, 0, -1);
    glUniform3f(glGetUniformLocation(program, "uVehicleHemiPosition"), 0, 0, 0);
    glUniform3f(glGetUniformLocation(program, "uSunDirection"), 0, 1, 0);
    glUniform4f(glGetUniformLocation(program, "uVehicleLightFromMapScaleAdTransDa"), 1, 1, 0, 0);
    const float identity3[9]{1,0,0, 0,1,0, 0,0,1};
    glUniformMatrix3fv(glGetUniformLocation(program, "uWorldToHemi"), 1, GL_FALSE, identity3);
    std::array<float, 96> projections{};
    for (unsigned cascade = 0; cascade < 6; ++cascade) {
        for (unsigned diagonal = 0; diagonal < 4; ++diagonal) projections[cascade*16 + diagonal*5] = 1;
    }
    glUniformMatrix4fv(glGetUniformLocation(program, "uLightViewProjections[0]"), 6, GL_FALSE, projections.data());
    GLuint framebuffer = 0, vertexArray = 0;
    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    const GLuint output = ColorTexture(7, {0, 0, 0, 0});
    textures.push_back(output);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, output, 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) throw std::runtime_error("test framebuffer incomplete");
    glGenVertexArrays(1, &vertexArray);
    glBindVertexArray(vertexArray);
    glViewport(0, 0, 1, 1);
    bool okay = true;
    unsigned cases = 0;
    for (int mode : {6, 7}) for (bool rgb : {false, true})
    for (bool receives : {false, true}) for (bool skipClouds : {false, true})
    for (float shadow : {0.0f, 1.0f})
    for (float directional : {0.25f, 0.75f}) for (float alpha : {0.0f, 0.2f, 0.75f}) {
        integer("uMaterialMode", mode);
        integer("uVehicleRgbLightFromMap", rgb);
        integer("uReceivesShadows", receives);
        integer("uSkipCloudTexture", skipClouds);
        glActiveTexture(GL_TEXTURE2);
        glBindTexture(GL_TEXTURE_2D, depth);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT16, 1, 1, 0, GL_DEPTH_COMPONENT, GL_FLOAT, &shadow);
        const std::array<float, 4> diffuseColor{0.2f, 0.3f, 0.4f, alpha};
        glActiveTexture(GL_TEXTURE3);
        glBindTexture(GL_TEXTURE_2D, diffuse);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 1, 1, GL_RGBA, GL_FLOAT, diffuseColor.data());
        const std::array<float, 4> mapColor{0.5f, directional, 0.75f, 1};
        glActiveTexture(GL_TEXTURE5);
        glBindTexture(GL_TEXTURE_2D, lightMap);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 1, 1, GL_RGBA, GL_FLOAT, mapColor.data());
        glDrawArrays(GL_TRIANGLES, 0, 3);
        std::array<float, 4> actual{};
        glReadPixels(0, 0, 1, 1, GL_RGBA, GL_FLOAT, actual.data());
        const float shadowSpecular = !rgb && receives ? shadow : 1.0f;
        const float shadowDiffuse = 0.15f + 0.85f * shadowSpecular;
        const float dir = rgb ? 1.0f : receives ? shadowDiffuse : directional;
        for (unsigned channel = 0; channel < 3; ++channel) {
            const float ambient = rgb ? (mode == 6 ? 0.1f : 0.1f*(0.5f+0.5f*mapColor[channel])) : 0.05f;
            const float direct = 0.6f * (rgb ? mapColor[channel] : dir);
            const float hemi = 0.1f * (channel + 1);
            const float gloss = std::min(2.0f * alpha, 1.0f);
            const float metal = std::max(2.0f * alpha - 1.0f, 0.0f);
            const float lit = mode == 6
                    ? diffuseColor[channel]*(ambient+direct) + alpha*hemi*dir
                    : diffuseColor[channel]*(ambient+direct*(1-metal)) +
                      diffuseColor[channel]*metal*hemi*shadowDiffuse*dir +
                      gloss*2*hemi*0.4f*shadowSpecular*dir;
            const float expected = lit *
                    (skipClouds ? 1.0f : 2.0f*cloudColor[channel]);
            if (!std::isfinite(actual[channel]) || std::abs(actual[channel]-expected) > 2e-5f) {
                std::cerr << "vehicle shader mode=" << mode << " rgb=" << rgb
                          << " receives=" << receives << " skipClouds=" << skipClouds
                          << " shadow=" << shadow
                          << " mapD=" << directional << " alpha=" << alpha
                          << " channel=" << channel << " expected=" << expected
                          << " actual=" << actual[channel] << '\n';
                okay = false;
            }
        }
        ++cases;
    }
    const std::array<float, 4> translucentColor{0.3f, 0.5f, 0.7f, 0.6f};
    textures.push_back(ColorTexture(8, translucentColor));
    textures.push_back(ColorTexture(9, {0.4f, 0.4f, 0.4f, 1}));
    integer("uTranslucentTexture", 8);
    integer("uFresnelTexture", 9);
    integer("uMaterialMode", 8);
    integer("uVehicleGlassPass", 1);
    integer("uHasTranslucentTexture", 1);
    for (bool skipClouds : {false, true}) {
        integer("uSkipCloudTexture", skipClouds);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        std::array<float, 4> actual{};
        glReadPixels(0, 0, 1, 1, GL_RGBA, GL_FLOAT, actual.data());
        for (unsigned channel = 0; channel < 4; ++channel) {
            const float cloudFactor = channel == 3 || skipClouds
                    ? 1.0f : 2.0f*cloudColor[channel];
            const float expected = translucentColor[channel] * 0.4f *
                    cloudFactor;
            if (!std::isfinite(actual[channel]) ||
                std::abs(actual[channel]-expected) > 2e-5f) {
                std::cerr << "vehicle glass skipClouds=" << skipClouds
                          << " channel=" << channel << " expected=" << expected
                          << " actual=" << actual[channel] << '\n';
                okay = false;
            }
        }
        ++cases;
    }
    okay &= glGetError() == GL_NO_ERROR;
    glDeleteVertexArrays(1, &vertexArray);
    glDeleteFramebuffers(1, &framebuffer);
    glDeleteTextures(textures.size(), textures.data());
    glDeleteProgram(program);
    if (okay) std::cout << cases << " production vehicle shader cases passed\n";
    return okay;
}

bool CheckSeparateSpecularRgb() {
    std::ifstream renderer(rendererSource);
    const std::string source{std::istreambuf_iterator<char>(renderer), {}};
    const auto ambientBinding = source.find("glActiveTexture(GL_TEXTURE15);");
    const auto ambientBindingEnd = source.find("glUniform1i(ambientCubeTextureLocation_", ambientBinding);
    if (ambientBinding == std::string::npos || ambientBindingEnd == std::string::npos ||
        source.substr(ambientBinding, ambientBindingEnd-ambientBinding).find(
                "NativeWorldUsesSoftEnvironment(materialMode)") == std::string::npos) {
        throw std::runtime_error("separate RGB world ambient cube is not bound");
    }
    const GLuint program = Program(ShaderLiteral("FragmentShader"), R"glsl(
        vUv = vec2(0.25);
        vUv1 = vec2(0.75);
        vPreLightUv = vec2(0.25);
        vNativeIsLighted = 1.0;
        vNativeLowNormal = vec3(0, 1, 0);
        vWorldTangent = vec3(1, 0, 0);
        vWorldBinormal = vec3(0, 0, 1);
    )glsl");
    glUseProgram(program);
    const auto integer = [program](const char *name, int value) {
        glUniform1i(glGetUniformLocation(program, name), value);
    };
    GLint count = 0;
    glGetProgramiv(program, GL_ACTIVE_UNIFORMS, &count);
    for (GLint i = 0; i < count; ++i) {
        std::array<char, 256> name{};
        GLint size = 0;
        GLenum type = 0;
        glGetActiveUniform(program, i, name.size(), nullptr, &size, &type, name.data());
        if (type == GL_SAMPLER_2D || type == GL_SAMPLER_CUBE || type == GL_SAMPLER_2D_SHADOW) {
            std::vector<GLint> units(size, type == GL_SAMPLER_CUBE ? 1 :
                                              type == GL_SAMPLER_2D_SHADOW ? 2 : 0);
            glUniform1iv(glGetUniformLocation(program, name.data()), size, units.data());
        }
    }
    std::vector<GLuint> textures;
    const auto texture = [&](unsigned unit, const char *name,
                             std::array<float, 4> color, bool cube = false) {
        textures.push_back(ColorTexture(unit, color, cube));
        integer(name, unit);
        return textures.back();
    };
    const std::array<float, 4> diffuse{0.3f, 0.6f, 0.9f, 0.7f};
    const std::array<float, 4> specular{0.2f, 0.4f, 0.7f, 0.8f};
    const std::array<float, 4> ambient{0.1f, 0.2f, 0.3f, 1};
    const std::array<float, 4> reflection{0.3f, 0.1f, 0.2f, 0.4f};
    const std::array<float, 4> fresnel{0.4f, 0.3f, 0.2f, 1};
    texture(0, "uTexture", diffuse);
    texture(1, "uAmbientCubeTexture", ambient, true);
    texture(2, "uNormalTexture", {0, 127.0f/255, 1, 127.0f/255});
    texture(3, "uSpecularTexture", specular);
    // Distinct texels fail if the separate-detail shader uses diffuse UV0.
    const std::array<std::array<float, 4>, 2> specularTexels{{{0, 0, 0, 0}, specular}};
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, 2, 1, 0, GL_RGBA, GL_FLOAT, specularTexels.data());
    const GLuint prelight = texture(4, "uPreLightTexture", {0, 0, 0, 1});
    texture(5, "uFresnelTexture", fresnel);
    const GLuint lighting = texture(6, "uLightingTexture", {0, 0, 0, 1});
    texture(7, "uEnvironmentTexture", reflection, true);
    const GLuint cloud = texture(8, "uCloudTexture", {0.5f, 0.5f, 0.5f, 1});
    integer("uMaterialMode", 61);
    integer("uHasTexture", 1);
    integer("uHasNormalTexture", 1);
    integer("uHasPreLightMapping", 1);
    integer("uAlphaCompare", 6);
    glUniform3f(glGetUniformLocation(program, "uCameraPosition"), 0, 1, 0.5f);
    glUniform3f(glGetUniformLocation(program, "uSunColor"), 0.2f, 0.2f, 0.2f);
    GLuint framebuffer = 0, vertexArray = 0;
    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    textures.push_back(ColorTexture(9, {0, 0, 0, 0}));
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, textures.back(), 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        throw std::runtime_error("RGB world framebuffer incomplete");
    glGenVertexArrays(1, &vertexArray);
    glBindVertexArray(vertexArray);
    glViewport(0, 0, 1, 1);
    bool okay = true;
    unsigned cases = 0;
    for (bool skipClouds : {false, true})
    for (float generated : {0.0f, 0.3f, 0.9f})
    for (float authored : {0.0f, 0.2f, 0.6f})
    for (float occlusion : {0.0f, 0.4f, 1.0f})
    for (float clouds : {0.25f, 0.5f, 0.8f}) {
        integer("uSkipCloudTexture", skipClouds);
        const auto set = [](unsigned unit, GLuint texture, std::array<float, 4> value) {
            glActiveTexture(GL_TEXTURE0 + unit);
            glBindTexture(GL_TEXTURE_2D, texture);
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 1, 1, GL_RGBA, GL_FLOAT, value.data());
        };
        set(4, prelight, {generated, generated, generated, 1});
        set(6, lighting, {authored, authored, authored, occlusion});
        set(8, cloud, {clouds, clouds, clouds, 1});
        glDrawArrays(GL_TRIANGLES, 0, 3);
        std::array<float, 4> actual{};
        glReadPixels(0, 0, 1, 1, GL_RGBA, GL_FLOAT, actual.data());
        for (unsigned channel = 0; channel < 4; ++channel) {
            const float expected = channel == 3 ? diffuse[3] :
                    diffuse[channel] * ((ambient[channel] + generated) * occlusion + authored) * (skipClouds ? 1.0f : clouds * 2) +
                    fresnel[channel] * reflection[channel] * specular[channel] +
                    reflection[3] * specular[3] * 0.2f * specular[channel];
            if (!std::isfinite(actual[channel]) || std::abs(actual[channel] - expected) > 2e-5f) {
                std::cerr << "separate RGB world case=" << cases << " channel=" << channel
                          << " expected=" << expected << " actual=" << actual[channel] << '\n';
                okay = false;
            }
        }
        ++cases;
    }
    okay &= glGetError() == GL_NO_ERROR;
    glDeleteVertexArrays(1, &vertexArray);
    glDeleteFramebuffers(1, &framebuffer);
    glDeleteTextures(textures.size(), textures.data());
    glDeleteProgram(program);
    if (okay) std::cout << cases << " production separate RGB world shader cases passed\n";
    return okay;
}

bool CheckWorldFresnelRows() {
    const GLuint program = Program(ShaderLiteral("FragmentShader"));
    glUseProgram(program);
    const auto integer = [program](const char *name, int value) {
        glUniform1i(glGetUniformLocation(program, name), value);
    };
    GLint count = 0;
    glGetProgramiv(program, GL_ACTIVE_UNIFORMS, &count);
    for (GLint i = 0; i < count; ++i) {
        std::array<char, 256> name{};
        GLint size = 0;
        GLenum type = 0;
        glGetActiveUniform(program, i, name.size(), nullptr, &size, &type, name.data());
        if (type == GL_SAMPLER_2D || type == GL_SAMPLER_CUBE || type == GL_SAMPLER_2D_SHADOW) {
            std::vector<GLint> units(size, type == GL_SAMPLER_CUBE ? 1 :
                                              type == GL_SAMPLER_2D_SHADOW ? 2 : 0);
            glUniform1iv(glGetUniformLocation(program, name.data()), size, units.data());
        }
    }
    std::vector<GLuint> textures;
    textures.push_back(ColorTexture(0, {0, 0, 0, 1}));
    textures.push_back(ColorTexture(1, {1, 1, 1, 0}, true));
    textures.push_back(ColorTexture(2, {1, 1, 1, 1}));
    const GLuint specular = ColorTexture(3, {1, 1, 1, 0});
    textures.push_back(specular);
    textures.push_back(ColorTexture(4, {1, 1, 1, 1}));
    const GLuint fresnel = ColorTexture(5, {0, 0, 0, 0});
    textures.push_back(fresnel);
    const std::array<std::array<float, 4>, 4> rows{{
        {0.1f, 0.2f, 0.3f, 1}, {0.3f, 0.4f, 0.2f, 1},
        {0.6f, 0.1f, 0.7f, 1}, {0.9f, 0.8f, 0.4f, 1}}};
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, 1, 4, 0, GL_RGBA, GL_FLOAT, rows.data());
    integer("uSpecularTexture", 3);
    integer("uPreLightTexture", 4);
    integer("uFresnelTexture", 5);
    integer("uHasTexture", 1);
    integer("uGeneratedLighting", 1);
    integer("uAlphaCompare", 6);
    glUniform3f(glGetUniformLocation(program, "uCameraPosition"), 0, 1, 0.5f);
    glUniform3f(glGetUniformLocation(program, "uSunDirection"), 0, 1, 0);
    glUniform4f(glGetUniformLocation(program, "uLightGenScaleTrans"), 1, 1, 0, 0);
    GLuint framebuffer = 0, vertexArray = 0;
    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    textures.push_back(ColorTexture(6, {0, 0, 0, 0}));
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, textures.back(), 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) throw std::runtime_error("world test framebuffer incomplete");
    glGenVertexArrays(1, &vertexArray);
    glBindVertexArray(vertexArray);
    glViewport(0, 0, 1, 1);
    bool okay = true;
    unsigned cases = 0;
    for (int mode : {5, 36, 52, 53, 61, 62}) for (bool packed : {false, true})
    for (float alpha : {0.0f, 0.125f, 0.375f, 0.625f, 0.875f, 1.0f}) {
        integer("uMaterialMode", mode);
        integer("uPackedPreLightAD", packed);
        const std::array<float, 4> color{1, 1, 1, alpha};
        glActiveTexture(GL_TEXTURE3);
        glBindTexture(GL_TEXTURE_2D, specular);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 1, 1, GL_RGBA, GL_FLOAT, color.data());
        glDrawArrays(GL_TRIANGLES, 0, 3);
        std::array<float, 4> actual{};
        glReadPixels(0, 0, 1, 1, GL_RGBA, GL_FLOAT, actual.data());
        // Native Specular.a addresses a vertically reversed resource; the
        // production upload keeps DDS rows in archive order.
        const auto &expected = rows[std::min(3, static_cast<int>((1.0f-alpha)*4))];
        for (unsigned channel = 0; channel < 3; ++channel) {
            if (!std::isfinite(actual[channel]) || std::abs(actual[channel]-expected[channel]) > 2e-5f) {
                std::cerr << "world Fresnel mode=" << mode << " packed=" << packed
                          << " alpha=" << alpha << " channel=" << channel
                          << " expected=" << expected[channel] << " actual=" << actual[channel] << '\n';
                okay = false;
            }
        }
        ++cases;
    }
    okay &= glGetError() == GL_NO_ERROR;
    glDeleteVertexArrays(1, &vertexArray);
    glDeleteFramebuffers(1, &framebuffer);
    glDeleteTextures(textures.size(), textures.data());
    glDeleteProgram(program);
    if (okay) std::cout << cases << " production world Fresnel cases passed\n";
    return okay;
}

bool CheckLightFromMapEncoding() {
    const std::string lightFromMapVertex =
            ShaderLiteral("LightFromMapVertexShader");
    const bool rawToWhiteVarying = lightFromMapVertex.find(
            "vToWhite = cameraDepth * uCameraToWhite.x + uCameraToWhite.y;") !=
            std::string::npos;
    const GLuint program = Link(R"glsl(
        #version 330 core
        uniform float uTestToWhite;
        out vec2 vPreLightUv;
        out float vToWhite;
        void main() {
            vPreLightUv = vec2(0.5);
            vToWhite = uTestToWhite;
            vec2 vertices[3] = vec2[3](vec2(-1,-1), vec2(3,-1), vec2(-1,3));
            gl_Position = vec4(vertices[gl_VertexID], 0, 1);
        }
    )glsl", ShaderLiteral("LightFromMapFragmentShader"));
    glUseProgram(program);
    glUniform1i(glGetUniformLocation(program, "uPreLightTexture"), 0);
    glUniform4f(glGetUniformLocation(program, "uLightGenScaleTrans"), 0.6f, 1.2f, 0, 0.5f);
    const GLuint source = ColorTexture(0, {0, 0, 0, 1});
    const GLuint target = ColorTexture(1, {0, 0, 0, 0});
    GLuint framebuffer = 0, vertexArray = 0;
    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, target, 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) throw std::runtime_error("LightFromMap framebuffer incomplete");
    glGenVertexArrays(1, &vertexArray);
    glBindVertexArray(vertexArray);
    glViewport(0, 0, 1, 1);
    bool okay = rawToWhiteVarying;
    if (!rawToWhiteVarying) {
        std::cerr << "LightFromMap vertex shader saturated VisualToWhite "
                     "before interpolation\n";
    }
    unsigned cases = 0;
    // Native B05 draw 107 retains PreLight R/G independently, then lerps
    // toward white. Include RGB night input and both ends of that fade.
    const std::array<std::array<float, 4>, 4> colors{{
        {0.2f, 0.8f, 0, 1}, {0.9f, 0.1f, 0, 1},
        {0.25f, 0.6f, 0.4f, 1}, {1, 1, 1, 1}}};
    for (bool packed : {false, true}) for (const auto &color : colors)
    for (float fade : {-0.25f, 0.0f, 0.25f, 0.5f, 0.75f, 1.0f, 1.25f}) {
        glUniform1i(glGetUniformLocation(program, "uPackedPreLightAD"), packed);
        glUniform1f(glGetUniformLocation(program, "uTestToWhite"), fade);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, source);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 1, 1, GL_RGBA, GL_FLOAT, color.data());
        glDrawArrays(GL_TRIANGLES, 0, 3);
        std::array<float, 4> actual{};
        glReadPixels(0, 0, 1, 1, GL_RGBA, GL_FLOAT, actual.data());
        const float fragmentFade = std::clamp(fade, 0.0f, 1.0f);
        for (unsigned channel = 0; channel < 4; ++channel) {
            const float expected = channel == 3 ? 1.0f :
                    color[channel] + fragmentFade * (1.0f - color[channel]);
            if (!std::isfinite(actual[channel]) || std::abs(actual[channel]-expected) > 2e-5f) {
                std::cerr << "LightFromMap packed=" << packed << " fade=" << fade
                          << " channel=" << channel << " expected=" << expected
                          << " actual=" << actual[channel] << '\n';
                okay = false;
            }
        }
        ++cases;
    }
    okay &= glGetError() == GL_NO_ERROR;
    glDeleteVertexArrays(1, &vertexArray);
    glDeleteFramebuffers(1, &framebuffer);
    glDeleteTextures(1, &source);
    glDeleteTextures(1, &target);
    glDeleteProgram(program);
    if (okay) std::cout << cases << " production LightFromMap encoding cases passed\n";
    return okay;
}

bool CheckHudFontSupersampling() {
    std::ifstream input(rendererSource);
    const std::string renderer{std::istreambuf_iterator<char>(input), {}};
    const std::string fragment = ShaderLiteral("HudFragmentShader");
    const auto occurrences = [&fragment](const std::string &text) {
        std::size_t count = 0;
        for (std::size_t offset = 0;
             (offset = fragment.find(text, offset)) != std::string::npos;
             offset += text.size()) {
            ++count;
        }
        return count;
    };
    bool okay = renderer.find("texture == ledFontTexture_ ||") !=
                    std::string::npos &&
            renderer.find("hudFontSupersampleLocation_,") !=
                    std::string::npos &&
            fragment.find("vec2 gradientDx = 0.5 * uvDx;") !=
                    std::string::npos &&
            fragment.find("vec2 gradientDy = 0.5 * uvDy;") !=
                    std::string::npos &&
            occurrences("textureGrad(uTexture") == 4u &&
            occurrences("0.25 * uvDx") == 4u &&
            occurrences("0.25 * uvDy") == 4u;
    if (!okay) {
        std::cerr << "HUD font textures lost the native sampling path\n";
    }

    const GLuint program = Link(ShaderLiteral("HudVertexShader"), fragment);
    glUseProgram(program);
    glUniform1i(glGetUniformLocation(program, "uTexture"), 0);
    glUniform1i(glGetUniformLocation(program, "uHasTexture"), 1);
    glUniform1i(glGetUniformLocation(program, "uFontSupersample"), 1);
    glUniform4f(glGetUniformLocation(program, "uColor"), 1, 1, 1, 1);
    glUniform2f(glGetUniformLocation(program, "uSize"), 1, 1);
    glUniform1f(glGetUniformLocation(program, "uRadius"), 0);

    GLuint source = 0;
    glGenTextures(1, &source);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, source);
    const std::array<float, 16> texels{
        0.1f, 0.2f, 0.3f, 0.4f,
        0.3f, 0.4f, 0.5f, 0.6f,
        0.5f, 0.6f, 0.7f, 0.8f,
        0.7f, 0.8f, 0.9f, 1.0f,
    };
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, 2, 2, 0,
                 GL_RGBA, GL_FLOAT, texels.data());
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    const GLuint target = ColorTexture(1, {0, 0, 0, 0});
    GLuint framebuffer = 0;
    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                           GL_TEXTURE_2D, target, 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        throw std::runtime_error("HUD font framebuffer incomplete");
    }

    const std::array<float, 24> vertices{
        -1, -1, 0, 0, 1, -1, 1, 0, 1, 1, 1, 1,
        -1, -1, 0, 0, 1, 1, 1, 1, -1, 1, 0, 1,
    };
    GLuint vertexArray = 0;
    GLuint vertexBuffer = 0;
    glGenVertexArrays(1, &vertexArray);
    glBindVertexArray(vertexArray);
    glGenBuffers(1, &vertexBuffer);
    glBindBuffer(GL_ARRAY_BUFFER, vertexBuffer);
    glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices.data(),
                 GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), nullptr);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float),
                          reinterpret_cast<void *>(2 * sizeof(float)));
    glViewport(0, 0, 1, 1);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    std::array<float, 4> actual{};
    glReadPixels(0, 0, 1, 1, GL_RGBA, GL_FLOAT, actual.data());
    const std::array<float, 4> expected{0.4f, 0.5f, 0.6f, 0.7f};
    for (unsigned channel = 0; channel < actual.size(); ++channel) {
        if (std::abs(actual[channel] - expected[channel]) > 2.0e-5f) {
            std::cerr << "HUD font supersample channel=" << channel
                      << " expected=" << expected[channel]
                      << " actual=" << actual[channel] << '\n';
            okay = false;
        }
    }
    okay &= glGetError() == GL_NO_ERROR;
    glDeleteBuffers(1, &vertexBuffer);
    glDeleteVertexArrays(1, &vertexArray);
    glDeleteFramebuffers(1, &framebuffer);
    glDeleteTextures(1, &source);
    glDeleteTextures(1, &target);
    glDeleteProgram(program);
    if (okay) std::cout << "Production HUD font 2x2 sampling passed\n";
    return okay;
}

bool CheckCasterDepth() {
    const GLuint program = Link(ShaderLiteral("ShadowVertexShader"),
                                ShaderLiteral("ShadowFragmentShader"));
    glUseProgram(program);
    glUniform1i(glGetUniformLocation(program, "uAlphaCompare"), 6);
    const glm::mat4 native(1.0f);
    const auto caster = foreverviewer::NativeDirectionalShadowCasterProjection(native);
    glUniformMatrix4fv(glGetUniformLocation(program, "uModel"), 1, GL_FALSE, &native[0][0]);
    glUniformMatrix4fv(glGetUniformLocation(program, "uLightViewProjection"), 1, GL_FALSE, &caster[0][0]);
    const GLuint alphaTexture = ColorTexture(1, {1, 1, 1, 1});
    glUniform1i(glGetUniformLocation(program, "uTexture"), 1);
    GLuint texture = 0, framebuffer = 0, vao = 0, buffer = 0;
    glGenTextures(1, &texture);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT16, 4, 4, 0, GL_DEPTH_COMPONENT, GL_FLOAT, nullptr);
    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, texture, 0);
    glDrawBuffer(GL_NONE);
    glReadBuffer(GL_NONE);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) throw std::runtime_error("depth framebuffer incomplete");
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    glGenBuffers(1, &buffer);
    glBindBuffer(GL_ARRAY_BUFFER, buffer);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 3*sizeof(float), nullptr);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_ALWAYS);
    glViewport(0, 0, 4, 4);
    bool okay = true;
    for (float depth : {0.0f, 0.125f, 0.5f, 0.875f, 1.0f}) {
        const float vertices[]{-1,-1,depth, 3,-1,depth, -1,3,depth};
        glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices, GL_STATIC_DRAW);
        glClear(GL_DEPTH_BUFFER_BIT);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        float actual = -1.0f;
        glReadPixels(2, 2, 1, 1, GL_DEPTH_COMPONENT, GL_FLOAT, &actual);
        if (std::abs(actual-depth) > 2.0f/65535.0f) {
            std::cerr << "D16 caster expected=" << depth << " actual=" << actual << '\n';
            okay = false;
        }
    }
    okay &= glGetError() == GL_NO_ERROR;
    glDisable(GL_DEPTH_TEST);
    glDeleteBuffers(1, &buffer);
    glDeleteVertexArrays(1, &vao);
    glDeleteFramebuffers(1, &framebuffer);
    glDeleteTextures(1, &texture);
    glDeleteTextures(1, &alphaTexture);
    glDeleteProgram(program);
    if (okay) std::cout << "Five production D16 caster depth cases passed\n";
    return okay;
}

} // namespace

int main(int argc, char **argv) {
    if (argc == 2) rendererSource = argv[1];
    EGLDisplay display = eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
    if (display == EGL_NO_DISPLAY || !eglInitialize(display, nullptr, nullptr) || !eglBindAPI(EGL_OPENGL_API)) return 1;
    const EGLint attributes[]{EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 3,
        EGL_CONTEXT_OPENGL_PROFILE_MASK, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT, EGL_NONE};
    EGLContext context = eglCreateContext(display, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, attributes);
    bool okay = context != EGL_NO_CONTEXT && eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context);
    try {
        if (okay) okay = CheckCasterDepth() && CheckVehicleShaders() &&
                CheckWorldFresnelRows() && CheckSeparateSpecularRgb() &&
                CheckLightFromMapEncoding() && CheckHudFontSupersampling();
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        okay = false;
    }
    eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    if (context != EGL_NO_CONTEXT) eglDestroyContext(display, context);
    eglTerminate(display);
    return okay ? 0 : 1;
}
