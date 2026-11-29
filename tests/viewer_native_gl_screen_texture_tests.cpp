#include "app/viewer/native_screen_texture.h"

#include <epoxy/gl.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>

#include <array>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
unsigned checks = 0;
void Check(bool value, const char *message) {
    ++checks;
    if (!value) throw std::runtime_error(message);
}
std::string Shader(const std::string &source, const char *name) {
    const std::string marker = std::string("constexpr const char *") + name + " = R\"glsl(";
    const auto start = source.find(marker);
    Check(start != std::string::npos, "Missing production shader");
    const auto begin = start + marker.size(), end = source.find(")glsl\";", begin);
    Check(end != std::string::npos, "Unterminated production shader");
    return source.substr(begin, end - begin);
}
GLuint Compile(GLenum stage, const std::string &source) {
    const auto shader = glCreateShader(stage);
    const char *text = source.c_str();
    glShaderSource(shader, 1, &text, nullptr); glCompileShader(shader);
    GLint success = 0; glGetShaderiv(shader, GL_COMPILE_STATUS, &success);
    if (!success) {
        char log[4096]{}; glGetShaderInfoLog(shader, sizeof log, nullptr, log);
        throw std::runtime_error(log);
    }
    return shader;
}
GLuint Program(const std::string &vertex, const std::string &fragment) {
    const auto vs = Compile(GL_VERTEX_SHADER, vertex), ps = Compile(GL_FRAGMENT_SHADER, fragment);
    const auto program = glCreateProgram();
    glAttachShader(program, vs); glAttachShader(program, ps);
    const char *varyings[]{"vWaterEyeVector", "vWaterBumpCoordinates"};
    glTransformFeedbackVaryings(program, 2, varyings, GL_INTERLEAVED_ATTRIBS);
    glLinkProgram(program);
    GLint success = 0; glGetProgramiv(program, GL_LINK_STATUS, &success);
    if (!success) {
        char log[4096]{}; glGetProgramInfoLog(program, sizeof log, nullptr, log);
        throw std::runtime_error(log);
    }
    glDeleteShader(vs); glDeleteShader(ps);
    return program;
}
// Direct stage translation of the archived RallyLake vertex/pixel programs.
// This checks GL transport and interpolation, not native GPU half precision.
constexpr const char *ReferenceVertex = R"glsl(
#version 330 core
layout(location=0) in vec3 aPosition;
layout(location=2) in vec4 aColor;
layout(location=11) in vec3 aPackedWorldPosition;
uniform mat4 uVisualProjection;
uniform int uVisualProjectionCoordinates;
uniform vec3 uWaterEyeInVisual;
uniform mat3 uWaterVisualToWorld;
uniform vec4 uWaterScreenProjection[3];
out vec3 vWaterEyeVector;
out vec4 vWaterBumpCoordinates;
out vec4 vColor;
void main() {
    vec3 position = uVisualProjectionCoordinates >= 2 ? aPackedWorldPosition : aPosition;
    vec4 vertex = vec4(position, 1.0);
    gl_Position = uVisualProjection * vertex;
    gl_Position.z = 2.0 * gl_Position.z - gl_Position.w;
    vColor = aColor;
    vWaterEyeVector = uWaterVisualToWorld * (uWaterEyeInVisual - position);
    vec3 texturePosition = vec3(dot(vertex, uWaterScreenProjection[0]),
                               dot(vertex, uWaterScreenProjection[1]),
                               dot(vertex, uWaterScreenProjection[2]));
    vWaterBumpCoordinates = texturePosition.xyzz;
}
)glsl";
constexpr const char *FragmentInputs = R"glsl(
#version 330 core
in vec3 vWaterEyeVector;
in vec4 vWaterBumpCoordinates;
in vec4 vColor;
uniform sampler2D uWaterReflectionTexture;
uniform int uMaterialMode;
out vec4 fragColor;
)glsl";
constexpr const char *ReferenceFragment = R"glsl(
void main() {
    float facing = clamp(vWaterEyeVector.y * inversesqrt(dot(vWaterEyeVector, vWaterEyeVector)), 0.0, 1.0);
    float fresnel = (1.0-facing)*(1.0-facing);
    vec4 reflected = textureProj(uWaterReflectionTexture, vWaterBumpCoordinates);
    vec4 base = vec4(0.22, 0.196, 0.1455, 0.6);
    fragColor = mix(base, reflected, base.a*fresnel) * vColor;
}
)glsl";

void Verify(const std::array<GLuint, 2> &programs) {
    GLuint vao = 0, positions = 0, feedback = 0, framebuffer = 0, textures[2]{};
    glGenVertexArrays(1, &vao); glBindVertexArray(vao);
    glGenBuffers(1, &positions); glBindBuffer(GL_ARRAY_BUFFER, positions);
    // Distinct local/packed streams; varying clip W exercises perspective interpolation.
    const float vertices[]{-1,-1,1, -1,-1,2, 2,-1,2, 3,-1,3, -1,2,2, -1,3,3};
    glBufferData(GL_ARRAY_BUFFER, sizeof vertices, vertices, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0); glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 6*sizeof(float), nullptr);
    glEnableVertexAttribArray(11); glVertexAttribPointer(11, 3, GL_FLOAT, GL_FALSE, 6*sizeof(float),
            reinterpret_cast<const void *>(3*sizeof(float)));
    glVertexAttrib4f(2, 0.75f, 0.875f, 0.625f, 1.0f);
    glGenBuffers(1, &feedback); glBindBuffer(GL_TRANSFORM_FEEDBACK_BUFFER, feedback);
    glBufferData(GL_TRANSFORM_FEEDBACK_BUFFER, 21*sizeof(float), nullptr, GL_STREAM_READ);
    glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, feedback);
    glGenTextures(2, textures); glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glBindTexture(GL_TEXTURE_2D, textures[0]);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, 64, 32, 0, GL_RGBA, GL_FLOAT, nullptr);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, textures[0], 0);
    Check(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE, "Screen framebuffer incomplete");
    glViewport(0, 0, 64, 32);
    std::array<unsigned char, 8*8*4> texels{};
    for (std::size_t i = 0; i < texels.size(); ++i) texels[i] = static_cast<unsigned char>((i*71+i/9) & 255);
    glBindTexture(GL_TEXTURE_2D, textures[1]);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 8, 8, 0, GL_RGBA, GL_UNSIGNED_BYTE, texels.data());
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    const NativeVisualTransform::Matrix projection{{1,0,0,0, 0,1,0,0, 0,0,0.5f,0, 0,0,1,0}};
    const float rotation[]{0.75f,0,0.5f, 0,1.25f,0, -0.5f,0,0.75f};
    const float identity[]{1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    unsigned populated = 0;
    for (int coordinates : {1, 2, 3}) for (bool top : {false, true})
        for (bool transform : {false, true}) for (unsigned dimension : {8u, 256u}) {
            const auto xy = transform ? std::make_optional(std::array<float, 6>{{0.75f,0.125f,-0.25f,1.0f,0.0625f,0.125f}})
                                      : std::nullopt;
            const auto rows = foreverviewer::NativeScreenTextureProjection(
                    projection, dimension, dimension, 1u, foreverviewer::NativeBitmapOrigin(0u, top), xy);
            std::array<std::array<float, 21>, 2> transported{};
            std::array<std::vector<float>, 2> pixels{{std::vector<float>(64*32*4), std::vector<float>(64*32*4)}};
            for (unsigned run = 0; run < programs.size(); ++run) {
                const auto program = programs[run]; glUseProgram(program);
                glUniform1i(glGetUniformLocation(program, "uMaterialMode"), 33);
                glUniform1i(glGetUniformLocation(program, "uNativeWaterEye"), 1);
                glUniform1i(glGetUniformLocation(program, "uVisualProjectionCoordinates"), coordinates);
                glUniformMatrix4fv(glGetUniformLocation(program, "uModel"), 1, GL_FALSE, identity);
                glUniformMatrix4fv(glGetUniformLocation(program, "uVisualProjection"), 1, GL_TRUE, projection.data());
                glUniform3f(glGetUniformLocation(program, "uWaterEyeInVisual"), 6.25f, 8.5f, -3.125f);
                glUniformMatrix3fv(glGetUniformLocation(program, "uWaterVisualToWorld"), 1, GL_TRUE, rotation);
                glUniform4fv(glGetUniformLocation(program, "uWaterScreenProjection"), 3, rows[0].data());
                glEnable(GL_RASTERIZER_DISCARD);
                glBeginTransformFeedback(GL_POINTS); glDrawArrays(GL_POINTS, 0, 3); glEndTransformFeedback();
                glGetBufferSubData(GL_TRANSFORM_FEEDBACK_BUFFER, 0, sizeof transported[run], transported[run].data());
                glDisable(GL_RASTERIZER_DISCARD);
                glClearColor(-1,-1,-1,-1); glClear(GL_COLOR_BUFFER_BIT);
                glDrawArrays(GL_TRIANGLES, 0, 3);
                glReadPixels(0, 0, 64, 32, GL_RGBA, GL_FLOAT, pixels[run].data());
                Check(glGetError() == GL_NO_ERROR, "Screen transport GL error");
            }
            for (std::size_t i = 0; i < transported[0].size(); ++i)
                Check(std::memcmp(&transported[0][i], &transported[1][i], sizeof(float)) == 0,
                        "Production vertex transport differs from archived stage contract");
            for (std::size_t i = 0; i < pixels[0].size(); ++i) {
                Check(std::memcmp(&pixels[0][i], &pixels[1][i], sizeof(float)) == 0,
                        "Production interpolation/projective sample differs from stage contract");
                if (pixels[0][i] != -1.0f) ++populated;
            }
        }
    Check(populated > 10000, "Screen transport raster remained blank");
    glDeleteTextures(2, textures); glDeleteFramebuffers(1, &framebuffer);
    glDeleteBuffers(1, &positions); glDeleteBuffers(1, &feedback); glDeleteVertexArrays(1, &vao);
}
} // namespace

int main(int argc, char **argv) {
    try {
        if (argc != 2) return 2;
        std::ifstream input(argv[1]);
        Check(static_cast<bool>(input), "Cannot read renderer");
        const std::string source{std::istreambuf_iterator<char>(input), {}};
        const auto fragment = Shader(source, "FragmentShader");
        const auto begin = fragment.find("    if (uMaterialMode == 33) {");
        const auto end = fragment.find("    if (uMaterialMode == 34) {", begin);
        Check(begin != std::string::npos && end != std::string::npos, "Missing Rally fragment branch");
        EGLDisplay display = eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
        Check(eglInitialize(display, nullptr, nullptr) && eglBindAPI(EGL_OPENGL_API), "EGL initialization failed");
        const EGLint attributes[]{EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 3,
            EGL_CONTEXT_OPENGL_PROFILE_MASK, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT, EGL_NONE};
        const auto context = eglCreateContext(display, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, attributes);
        Check(context != EGL_NO_CONTEXT && eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context), "EGL context failed");
        const std::array<GLuint, 2> programs{{
                Program(Shader(source, "VertexShader"), std::string(FragmentInputs) + "void main() {\n" + fragment.substr(begin, end-begin) + "}\n"),
                Program(ReferenceVertex, std::string(FragmentInputs) + ReferenceFragment)}};
        Verify(programs);
        for (auto program : programs) glDeleteProgram(program);
        eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        eglDestroyContext(display, context); eglTerminate(display);
        std::cout << "Screen texture GL stage transport: " << checks << " checks, 0 mismatches\n";
        return 0;
    } catch (const std::exception &error) { std::cerr << error.what() << '\n'; return 1; }
}
