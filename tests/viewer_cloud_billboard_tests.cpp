#include <epoxy/gl.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include "fixtures/native_sprite_geometry_fixtures.h"
#include "fixtures/native_cloud_light_occ_fixtures.h"
#include "fixtures/native_cloud_light_occ_graphics_fixtures.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <sstream>
#include <stdexcept>
#include <string>

namespace {

std::string Section(const std::string &source, const std::string &first,
                    const std::string &last) {
    const auto begin = source.find(first);
    const auto end = source.find(last, begin);
    if (begin == std::string::npos || end == std::string::npos)
        throw std::runtime_error("production billboard section not found");
    return source.substr(begin, end - begin);
}

void Test(const std::string &source) {
    // The GPU probe exercises consecutive camera changes. The draw path must
    // not overwrite those frame uniforms with a weather-held camera basis.
    if (source.find("cloudSpriteCamera") != std::string::npos ||
        source.find("NativeCloudSpriteCameraEpoch") != std::string::npos) {
        throw std::runtime_error("cloud draw still holds the camera on weather epochs");
    }
    // Native local RACE draw 2311, generated quad 37. Input size/ratio and
    // center come from the decoded solid; positions and UVs are captured VB0.
    const std::string shaderSource = std::string(R"glsl(#version 330 core
uniform int uMaterialMode;
uniform int uSample;
uniform uvec2 uSpriteAtlasGrid;
uniform bool uSpriteUseAtlas;
out vec4 observedPosition;
out vec2 vUv;
void main() {
    bool uSprite = true;
    bool uSpritePrepared = false;
    vec2 corners[4] = vec2[4](vec2(0,0), vec2(1,0), vec2(0,1), vec2(1,1));
    vec2 aUv = corners[gl_VertexID];
    vec3 aNormal = uSample == 0
            ? vec3(2876.6101, uintBitsToFloat(7u), 1.0155461)
            : vec3(2973.72998, uintBitsToFloat(6u), 0.935232818);
    vec3 uCameraRight = uSample == 0
            ? vec3(0.1863460, 0.0, -0.9824842)
            : vec3(-0.517499626, 0.0, 0.855683446);
    vec3 uCameraUp = uSample == 0
            ? vec3(0.19082716, 0.98095614, 0.03619390)
            : vec3(-0.166198805, 0.980956137, -0.100513592);
    mat4 uModel = mat4(1.0);
    vec3 localNormal = vec3(0,1,0);
    vec3 vWorldNormal;
    vec4 world = uSample == 0
            ? vec4(3465.02246, 923.63086, 5687.24805, 1.0)
            : vec4(-5088.80713, -335.744141, 1758.77625, 1.0);
    vec3 localPosition = world.xyz;
)glsl") + Section(source, "    if (uSprite && !uSpritePrepared) {",
                   "    // The native road permutation") + R"glsl(
    vUv = vec2(aUv.x, 1.0 - aUv.y);
)glsl" + Section(source, "    if (uSprite && uMaterialMode == 60) {",
                   "    vUv1 =") + R"glsl(
    observedPosition = world;
    gl_Position = world;
}
)glsl";
    const GLuint shader = glCreateShader(GL_VERTEX_SHADER);
    const char *text = shaderSource.c_str();
    glShaderSource(shader, 1, &text, nullptr);
    glCompileShader(shader);
    GLint okay = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &okay);
    if (!okay) {
        char log[4096]{};
        glGetShaderInfoLog(shader, sizeof(log), nullptr, log);
        throw std::runtime_error(log);
    }
    const GLuint program = glCreateProgram();
    glAttachShader(program, shader);
    const char *varyings[] = {"observedPosition", "vUv"};
    glTransformFeedbackVaryings(program, 2, varyings, GL_INTERLEAVED_ATTRIBS);
    glLinkProgram(program);
    glGetProgramiv(program, GL_LINK_STATUS, &okay);
    if (!okay) throw std::runtime_error("billboard transform program did not link");
    glUseProgram(program);
    GLuint vao = 0, buffer = 0;
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    glGenBuffers(1, &buffer);
    glBindBuffer(GL_TRANSFORM_FEEDBACK_BUFFER, buffer);
    glBufferData(GL_TRANSFORM_FEEDBACK_BUFFER, 24 * sizeof(float), nullptr, GL_STREAM_READ);
    glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, buffer);
    GLuint framebuffer = 0, color = 0;
    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glGenRenderbuffers(1, &color);
    glBindRenderbuffer(GL_RENDERBUFFER, color);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, 1, 1);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, color);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        throw std::runtime_error("billboard framebuffer incomplete");
    glEnable(GL_RASTERIZER_DISCARD);
    // The second quad is native frame 6779, draw 2957, quad 31. Its axes
    // match the independently captured 17000 ms camera, not the 16840 ms one.
    const float nativeCases[2][4][5] = {
        {{3462.74365f, -487.283203f, 4200.10938f, 0.75f, 0.25f},
         {2918.36548f, -487.283203f, 7070.27002f, 1.00f, 0.25f},
         {4011.67896f, 2334.54492f, 4304.22510f, 0.75f, 0.50f},
         {3467.30078f, 2334.54492f, 7174.38574f, 1.00f, 0.50f}},
        {{-5561.30908f, -1794.29346f, 3098.10962f, 0.50f, 0.25f},
         {-4122.07520f, -1794.29346f, 718.343262f, 0.75f, 0.25f},
         {-6055.53906f, 1122.80518f, 2799.20923f, 0.50f, 0.50f},
         {-4616.30518f, 1122.80518f, 419.442993f, 0.75f, 0.50f}}};
    for (int draw : {0, 1, 2, 3, 0, 1}) {
        const int sample = draw / 2;
        const int mode = (draw & 1) == 0 ? 60 : 0;
        glUniform1i(glGetUniformLocation(program, "uSample"), sample);
        const auto &native = nativeCases[sample];
        glUniform1i(glGetUniformLocation(program, "uMaterialMode"), mode);
        float result[4][6]{};
        glBeginTransformFeedback(GL_POINTS);
        glDrawArrays(GL_POINTS, 0, 4);
        glEndTransformFeedback();
        glGetBufferSubData(GL_TRANSFORM_FEEDBACK_BUFFER, 0, sizeof(result), result);
        for (int vertex = 0; vertex < 4; ++vertex) {
            // Non-cloud sprites keep their pre-existing camera-right mapping.
            const int expectedVertex = mode == 60 ? vertex : (vertex ^ 1);
            for (int axis = 0; axis < 3; ++axis) {
                if (!std::isfinite(result[vertex][axis]) ||
                    std::abs(result[vertex][axis] - native[expectedVertex][axis]) > 0.005f) {
                    std::cerr << "mode=" << mode << " vertex=" << vertex
                              << " axis=" << axis << " got=" << result[vertex][axis]
                              << " expected=" << native[expectedVertex][axis]
                              << " GL=" << glGetError() << '\n';
                    throw std::runtime_error("billboard position/UV handedness mismatch");
                }
            }
            const float expectedU = mode == 60 ? native[vertex][3] : float(vertex & 1);
            const float expectedV = mode == 60 ? native[vertex][4] : float(1 - vertex / 2);
            if (result[vertex][3] != 1.0f ||
                result[vertex][4] != expectedU || result[vertex][5] != expectedV)
                throw std::runtime_error("billboard atlas mapping mismatch");
        }
    }
    if (glGetError() != GL_NO_ERROR) throw std::runtime_error("billboard GL error");
    glDisable(GL_RASTERIZER_DISCARD);
    glDeleteBuffers(1, &buffer);
    glDeleteRenderbuffers(1, &color);
    glDeleteFramebuffers(1, &framebuffer);
    glDeleteVertexArrays(1, &vao);
    glDeleteProgram(program);
    glDeleteShader(shader);
}

void TestPrepared(const std::string &source, const char *projectionFixture) {
    const std::string marker = "constexpr const char *VertexShader = R\"glsl(";
    const auto begin = source.find(marker);
    if (begin == std::string::npos) throw std::runtime_error("production vertex shader not found");
    const auto start = begin + marker.size(), end = source.find(")glsl\";", start);
    if (end == std::string::npos) throw std::runtime_error("production vertex shader incomplete");
    const auto shaderSource = source.substr(start, end - start);
    const auto shader = glCreateShader(GL_VERTEX_SHADER);
    const char *text = shaderSource.c_str();
    glShaderSource(shader, 1, &text, nullptr);
    glCompileShader(shader);
    GLint okay = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &okay);
    if (!okay) throw std::runtime_error("production sprite vertex shader did not compile");
    const auto program = glCreateProgram();
    glAttachShader(program, shader);
    const char *varyings[] = {"vLocalPosition", "gl_Position", "vNativeFogFactor", "vCloudLightOccProjection"};
    glTransformFeedbackVaryings(program, 4, varyings, GL_INTERLEAVED_ATTRIBS);
    glLinkProgram(program);
    glGetProgramiv(program, GL_LINK_STATUS, &okay);
    if (!okay) throw std::runtime_error("production sprite transform feedback did not link");
    glUseProgram(program);
    GLuint vao = 0, positions = 0, feedback = 0, framebuffer = 0, color = 0;
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    glGenBuffers(1, &positions);
    glBindBuffer(GL_ARRAY_BUFFER, positions);
    glBufferData(GL_ARRAY_BUFFER, 12 * sizeof(float), nullptr, GL_STREAM_DRAW);
    glEnableVertexAttribArray(12);
    glVertexAttribPointer(12, 3, GL_FLOAT, GL_FALSE, 3 * sizeof(float), nullptr);
    glGenBuffers(1, &feedback);
    glBindBuffer(GL_TRANSFORM_FEEDBACK_BUFFER, feedback);
    glBufferData(GL_TRANSFORM_FEEDBACK_BUFFER, 44 * sizeof(float), nullptr, GL_STREAM_READ);
    glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, feedback);
    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glGenRenderbuffers(1, &color);
    glBindRenderbuffer(GL_RENDERBUFFER, color);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, 1, 1);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, color);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        throw std::runtime_error("prepared sprite framebuffer incomplete");
    glEnable(GL_RASTERIZER_DISCARD);
    const float identity[16] = {1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    const float model[16] = {3,0,0,0, 0,3,0,0, 0,0,3,0, 100,200,300,1};
    glUniformMatrix4fv(glGetUniformLocation(program,"uVisualProjection"),1,GL_FALSE,identity);
    glUniformMatrix4fv(glGetUniformLocation(program,"uModel"),1,GL_FALSE,model);
    glUniform1i(glGetUniformLocation(program,"uVisualProjectionCoordinates"),1);
    glUniform4f(glGetUniformLocation(program,"uNativeFogPlane"),0,0,1.0f/65536,0);
    glUniform2ui(glGetUniformLocation(program,"uSpriteAtlasGrid"),1,1);
    // The first three fixtures are live reflection, shadow-camera and main
    // RACE records. Read their exact native positions through the full shader.
    for (unsigned sample : {0u,1u,2u,0u}) {
        const auto &fixture = NativeSpriteGeometryFixtures[sample];
        float corners[4][3], point[5];
        std::memcpy(corners,fixture.expected.data()+6,sizeof corners);
        std::memcpy(point,fixture.point.data(),sizeof point);
        glBindBuffer(GL_ARRAY_BUFFER,positions);
        glBufferSubData(GL_ARRAY_BUFFER,0,sizeof corners,corners);
        glVertexAttrib3fv(0,point);
        for (int mode : {63,60,0,63}) {
            const bool prepared = mode != 0;
            glUniform1i(glGetUniformLocation(program,"uMaterialMode"),mode);
            glUniform1i(glGetUniformLocation(program,"uSprite"),prepared);
            glUniform1i(glGetUniformLocation(program,"uSpritePrepared"),prepared);
            glBeginTransformFeedback(GL_POINTS);
            glDrawArrays(GL_POINTS,0,4);
            glEndTransformFeedback();
            float actual[4][11];
            glGetBufferSubData(GL_TRANSFORM_FEEDBACK_BUFFER,0,sizeof actual,actual);
            for (unsigned vertex = 0; vertex < 4; ++vertex) {
                const float *expected = prepared ? corners[vertex] : point;
                if (std::memcmp(actual[vertex],expected,3*sizeof(float)) != 0 ||
                    actual[vertex][3] != expected[0] || actual[vertex][4] != expected[1] ||
                    actual[vertex][5] != 2.0f*expected[2]-1.0f || actual[vertex][6] != 1.0f ||
                    actual[vertex][7] != std::min(1.0f,std::max(0.0f,expected[2]/65536.0f))) {
                    throw std::runtime_error("prepared sprite changed native position, clip or fog coordinates");
                }
            }
        }
    }
    // At the prepared visual origin the native projection returns its three
    // translation words exactly. A second world transform would change them.
    std::ifstream projections(projectionFixture);
    if (!projections) throw std::runtime_error("native projection fixture unreadable");
    const float origin[12]{};
    glBindBuffer(GL_ARRAY_BUFFER, positions);
    glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof origin, origin);
    glUniform1i(glGetUniformLocation(program, "uMaterialMode"), 60);
    glUniform1i(glGetUniformLocation(program, "uSprite"), 1);
    glUniform1i(glGetUniformLocation(program, "uSpritePrepared"), 1);
    glUniform1i(glGetUniformLocation(program, "uCloudLightOccLocal"), 1);
    std::size_t projectionCases = 0;
    std::string line;
    while (std::getline(projections, line)) {
        if (line.size() < 2 || line[0] != 'O') continue;
        std::istringstream record(line.substr(2));
        unsigned id, count, valid;
        if (!(record >> std::hex >> id >> count >> valid)) throw std::runtime_error("invalid projection record");
        if (id != 179 || !valid) continue;
        if (count != 3) throw std::runtime_error("invalid LightOcc register count");
        float rows[16]{};
        for (unsigned row : {0u, 1u, 3u}) for (unsigned column = 0; column < 4; ++column) {
            std::uint32_t bits;
            if (!(record >> bits)) throw std::runtime_error("incomplete LightOcc matrix");
            std::memcpy(rows + row * 4 + column, &bits, sizeof bits);
        }
        glUniformMatrix4fv(glGetUniformLocation(program, "uCloudLightOccProjection"), 1, GL_TRUE, rows);
        glBeginTransformFeedback(GL_POINTS);
        glDrawArrays(GL_POINTS, 0, 1);
        glEndTransformFeedback();
        float actual[11];
        glGetBufferSubData(GL_TRANSFORM_FEEDBACK_BUFFER, 0, sizeof actual, actual);
        const float expected[]{rows[3], rows[7], rows[15]};
        if (std::memcmp(actual + 8, expected, sizeof expected) != 0)
            throw std::runtime_error("LightOcc native visual-space projection transport differs");
        ++projectionCases;
    }
    if (projectionCases != 220) throw std::runtime_error("incomplete LightOcc transport coverage");
    if (glGetError() != GL_NO_ERROR) throw std::runtime_error("prepared sprite GL error");
    glDisable(GL_RASTERIZER_DISCARD);
    glDeleteRenderbuffers(1,&color);
    glDeleteFramebuffers(1,&framebuffer);
    glDeleteBuffers(1,&feedback);
    glDeleteBuffers(1,&positions);
    glDeleteVertexArrays(1,&vao);
    glDeleteProgram(program);
    glDeleteShader(shader);
}

void TestLightOcc(const std::string &source) {
    const std::string marker = "constexpr const char *CloudLightOccVertexShader = R\"glsl(";
    const auto begin = source.find(marker);
    if (begin == std::string::npos) throw std::runtime_error("LightOcc vertex shader not found");
    const auto start = begin + marker.size(), end = source.find(")glsl\";", start);
    if (end == std::string::npos) throw std::runtime_error("LightOcc vertex shader incomplete");
    const auto code = source.substr(start, end - start);
    const char *text = code.c_str();
    GLuint shader = glCreateShader(GL_VERTEX_SHADER);
    glShaderSource(shader, 1, &text, nullptr);
    glCompileShader(shader);
    GLint okay = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &okay);
    if (!okay) throw std::runtime_error("LightOcc vertex shader did not compile");
    GLuint program = glCreateProgram();
    glAttachShader(program, shader);
    const char *varyings[] = {"gl_Position", "vUv"};
    glTransformFeedbackVaryings(program, 2, varyings, GL_INTERLEAVED_ATTRIBS);
    glLinkProgram(program);
    glGetProgramiv(program, GL_LINK_STATUS, &okay);
    if (!okay) throw std::runtime_error("LightOcc transform feedback did not link");
    glUseProgram(program);
    GLuint vao, positions, uv, feedback, framebuffer, color;
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    glGenBuffers(1, &positions);
    glBindBuffer(GL_ARRAY_BUFFER, positions);
    glBufferData(GL_ARRAY_BUFFER, 48, nullptr, GL_STREAM_DRAW);
    glEnableVertexAttribArray(12);
    glVertexAttribPointer(12, 3, GL_FLOAT, GL_FALSE, 12, nullptr);
    glGenBuffers(1, &uv);
    glBindBuffer(GL_ARRAY_BUFFER, uv);
    const float corners[] = {0,0, 1,0, 0,1, 1,1};
    glBufferData(GL_ARRAY_BUFFER, sizeof corners, corners, GL_STATIC_DRAW);
    glEnableVertexAttribArray(3);
    glVertexAttribPointer(3, 2, GL_FLOAT, GL_FALSE, 8, nullptr);
    glGenBuffers(1, &feedback);
    glBindBuffer(GL_TRANSFORM_FEEDBACK_BUFFER, feedback);
    glBufferData(GL_TRANSFORM_FEEDBACK_BUFFER, 96, nullptr, GL_STREAM_READ);
    glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, feedback);
    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glGenRenderbuffers(1, &color);
    glBindRenderbuffer(GL_RENDERBUFFER, color);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, 1, 1);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, color);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        throw std::runtime_error("LightOcc framebuffer incomplete");
    const float identity[] = {1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    glUniformMatrix4fv(glGetUniformLocation(program, "uModel"), 1, GL_FALSE, identity);
    glUniform1i(glGetUniformLocation(program, "uSpritePrepared"), 1);
    glEnable(GL_RASTERIZER_DISCARD);
    static_assert(NativeLightOccSpriteFixtures.size() == NativeLightOccGraphicsClip.size());
    for (std::size_t fixtureIndex = 0; fixtureIndex < NativeLightOccSpriteFixtures.size(); ++fixtureIndex) {
        const auto &fixture = NativeLightOccSpriteFixtures[fixtureIndex];
        float input[67], native[41];
        std::memcpy(input, fixture.input.data(), sizeof input);
        std::memcpy(native, fixture.output.data(), sizeof native);
        glBindBuffer(GL_ARRAY_BUFFER, positions);
        glBufferSubData(GL_ARRAY_BUFFER, 0, 48, native + 29);
        glVertexAttrib3fv(0, input + 41);
        glVertexAttrib3f(1, input[44], input[45], input[46]);
        glUniformMatrix4fv(glGetUniformLocation(program, "uVisualProjection"), 1, GL_TRUE, native + 13);
        glUniform2f(glGetUniformLocation(program, "uInverseViewport"),
                1.0f / fixture.input[53], 1.0f / fixture.input[54]);
        glBeginTransformFeedback(GL_POINTS);
        glDrawArrays(GL_POINTS, 0, 4);
        glEndTransformFeedback();
        std::array<std::uint32_t, 24> actual{};
        glGetBufferSubData(GL_TRANSFORM_FEEDBACK_BUFFER, 0, sizeof actual, actual.data());
        for (std::size_t vertex = 0; vertex < 4; ++vertex) {
            for (std::size_t component = 0; component < 4; ++component)
                if (actual[vertex * 6 + component] != NativeLightOccGraphicsClip[fixtureIndex][vertex * 4 + component])
                    throw std::runtime_error("LightOcc clip differs from original native graphics output");
            for (std::size_t component = 0; component < 2; ++component)
                if (actual[vertex * 6 + 4 + component] != fixture.uv[vertex * 2 + component])
                    throw std::runtime_error("LightOcc UV differs from native vertex input");
        }
    }
    float guardPositions[12], guardRows[16];
    std::memcpy(guardPositions, NativeLightOccGuardPositions.data(), sizeof guardPositions);
    std::memcpy(guardRows, NativeLightOccGuardRows.data(), sizeof guardRows);
    glBindBuffer(GL_ARRAY_BUFFER, positions);
    glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof guardPositions, guardPositions);
    glUniformMatrix4fv(glGetUniformLocation(program, "uVisualProjection"), 1, GL_TRUE, guardRows);
    glUniform2f(glGetUniformLocation(program, "uInverseViewport"), 1.0f / 256, 1.0f / 256);
    glBeginTransformFeedback(GL_POINTS);
    glDrawArrays(GL_POINTS, 0, 4);
    glEndTransformFeedback();
    std::array<std::uint32_t, 24> guarded{};
    glGetBufferSubData(GL_TRANSFORM_FEEDBACK_BUFFER, 0, sizeof guarded, guarded.data());
    for (std::size_t vertex = 0; vertex < 4; ++vertex)
        for (std::size_t component = 0; component < 4; ++component)
            if (guarded[vertex * 6 + component] != NativeLightOccGuardClip[vertex * 4 + component])
                throw std::runtime_error("LightOcc zero-product guard differs from native graphics");
    if (glGetError() != GL_NO_ERROR) throw std::runtime_error("LightOcc GL error");
    glDisable(GL_RASTERIZER_DISCARD);
    glDeleteRenderbuffers(1, &color);
    glDeleteFramebuffers(1, &framebuffer);
    glDeleteBuffers(1, &feedback);
    glDeleteBuffers(1, &uv);
    glDeleteBuffers(1, &positions);
    glDeleteVertexArrays(1, &vao);
    glDeleteProgram(program);
    glDeleteShader(shader);
}

} // namespace

int main(int argc, char **argv) {
    try {
        if (argc != 3) throw std::runtime_error("renderer source and native projection fixture paths required");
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
        Test(source);
        TestPrepared(source, argv[2]);
        TestLightOcc(source);
        eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        eglDestroyContext(display, context);
        eglTerminate(display);
        std::cout << "Legacy billboard, native prepared position/clip/fog, LightOcc clip/UV and 660 native projection words passed\n";
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
