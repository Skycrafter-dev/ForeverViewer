#include <epoxy/gl.h>

#include <EGL/egl.h>
#include <EGL/eglext.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <stdexcept>
#include <string>

namespace {

constexpr const char *FixtureVertexShader = R"glsl(
#version 330 core
out vec2 vUv;
void main() {
    vec2 position = vec2(
            (gl_VertexID == 1) ? 3.0 : -1.0,
            (gl_VertexID == 2) ? 3.0 : -1.0);
    vUv = position * 0.5 + 0.5;
    gl_Position = vec4(position, 0.0, 1.0);
}
)glsl";

std::string EmbeddedShader(const std::string &source, const char *name) {
  const std::string declaration =
      std::string("constexpr const char *") + name + " = R\"glsl(";
  const auto declarationOffset = source.find(declaration);
  const auto begin = source.find("#version", declarationOffset);
  const auto end = source.find(")glsl\";", begin);
  if (declarationOffset == std::string::npos || begin == std::string::npos ||
      end == std::string::npos) {
    throw std::runtime_error(std::string("embedded ") + name + " not found");
  }
  return source.substr(begin, end - begin);
}

void ReplaceStatement(std::string &source, const char *prefix,
                      const char *replacement) {
  const auto begin = source.find(prefix);
  const auto end = source.find(';', begin);
  if (begin == std::string::npos || end == std::string::npos)
    throw std::runtime_error("Colors shader statement not found");
  source.replace(begin, end + 1 - begin, replacement);
}

GLuint Compile(GLenum kind, const std::string &source) {
  const GLuint shader = glCreateShader(kind);
  const char *text = source.c_str();
  glShaderSource(shader, 1, &text, nullptr);
  glCompileShader(shader);
  GLint okay = GL_FALSE;
  glGetShaderiv(shader, GL_COMPILE_STATUS, &okay);
  if (okay != GL_TRUE) {
    char log[4096]{};
    glGetShaderInfoLog(shader, sizeof(log), nullptr, log);
    throw std::runtime_error(log);
  }
  return shader;
}

GLuint Program(const std::string &fragmentSource) {
  const GLuint vertex = Compile(GL_VERTEX_SHADER, FixtureVertexShader);
  const GLuint fragment = Compile(GL_FRAGMENT_SHADER, fragmentSource);
  const GLuint program = glCreateProgram();
  glAttachShader(program, vertex);
  glAttachShader(program, fragment);
  glLinkProgram(program);
  GLint okay = GL_FALSE;
  glGetProgramiv(program, GL_LINK_STATUS, &okay);
  glDeleteShader(fragment);
  glDeleteShader(vertex);
  if (okay != GL_TRUE) {
    char log[4096]{};
    glGetProgramInfoLog(program, sizeof(log), nullptr, log);
    throw std::runtime_error(log);
  }
  return program;
}

float FloatBits(std::uint32_t bits) {
  float result = 0.0f;
  std::memcpy(&result, &bits, sizeof(result));
  return result;
}

std::uint32_t Bits(float value) {
  std::uint32_t result = 0;
  std::memcpy(&result, &value, sizeof(result));
  return result;
}

std::uint32_t UlpDistance(float left, float right) {
  if (!std::isfinite(left) || !std::isfinite(right) || left < 0.0f ||
      right < 0.0f) {
    return std::numeric_limits<std::uint32_t>::max();
  }
  const std::uint32_t a = Bits(left);
  const std::uint32_t b = Bits(right);
  return a > b ? a - b : b - a;
}

GLuint ByteTexture(const std::array<std::uint8_t, 4> &rgba) {
  GLuint texture = 0;
  glGenTextures(1, &texture);
  glBindTexture(GL_TEXTURE_2D, texture);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE,
               rgba.data());
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  return texture;
}

GLuint DepthTexture(float depth) {
  GLuint texture = 0;
  glGenTextures(1, &texture);
  glBindTexture(GL_TEXTURE_2D, texture);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_R32F, 1, 1, 0, GL_RED, GL_FLOAT, &depth);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  return texture;
}

void UniformRows(GLuint program, const char *name,
                 const std::array<float, 12> &rows) {
  glUniform4fv(glGetUniformLocation(program, name), 3, rows.data());
}

struct RenderTarget {
  GLuint framebuffer = 0;
  GLuint texture = 0;
};

RenderTarget Target(GLenum internalFormat) {
  RenderTarget result;
  glGenTextures(1, &result.texture);
  glBindTexture(GL_TEXTURE_2D, result.texture);
  glTexImage2D(GL_TEXTURE_2D, 0, internalFormat, 1, 1, 0, GL_RGBA,
               internalFormat == GL_RGBA32F ? GL_FLOAT : GL_UNSIGNED_BYTE,
               nullptr);
  glGenFramebuffers(1, &result.framebuffer);
  glBindFramebuffer(GL_FRAMEBUFFER, result.framebuffer);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                         result.texture, 0);
  if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
    throw std::runtime_error("Colors fixture framebuffer incomplete");
  return result;
}

void Destroy(RenderTarget target) {
  glDeleteFramebuffers(1, &target.framebuffer);
  glDeleteTextures(1, &target.texture);
}

void BindTextures(GLuint program, GLuint scene, GLuint bloom, GLuint depth) {
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, scene);
  glUniform1i(glGetUniformLocation(program, "uSceneTexture"), 0);
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_2D, bloom);
  glUniform1i(glGetUniformLocation(program, "uBloomTexture"), 1);
  glActiveTexture(GL_TEXTURE2);
  glBindTexture(GL_TEXTURE_2D, depth);
  glUniform1i(glGetUniformLocation(program, "uDepthTexture"), 2);
}

std::array<float, 4> DrawFloat(RenderTarget target) {
  glBindFramebuffer(GL_FRAMEBUFFER, target.framebuffer);
  glViewport(0, 0, 1, 1);
  glDrawArrays(GL_TRIANGLES, 0, 3);
  std::array<float, 4> result{};
  glReadPixels(0, 0, 1, 1, GL_RGBA, GL_FLOAT, result.data());
  return result;
}

std::array<std::uint8_t, 4> DrawBgra8(RenderTarget target) {
  glBindFramebuffer(GL_FRAMEBUFFER, target.framebuffer);
  glViewport(0, 0, 1, 1);
  glDrawArrays(GL_TRIANGLES, 0, 3);
  std::array<std::uint8_t, 4> result{};
  glReadPixels(0, 0, 1, 1, GL_BGRA, GL_UNSIGNED_BYTE, result.data());
  return result;
}

void SetCapturedConstants(GLuint program, const std::array<float, 2> &range) {
  const std::array<float, 12> rows{FloatBits(0x3f713a85), FloatBits(0x3cc1efd0),
                                   FloatBits(0x3cc1efd0), 0.0f,
                                   FloatBits(0x3cc1efd0), FloatBits(0x3f713a85),
                                   FloatBits(0x3cc1efd0), 0.0f,
                                   FloatBits(0x3cc1efd2), FloatBits(0x3cc1efd2),
                                   FloatBits(0x3f713a87), 0.0f};
  const float power = FloatBits(0x3fcca3b6);
  glUniform2f(glGetUniformLocation(program, "uNearFar"), 1.0f, 2.0f);
  glUniform2fv(glGetUniformLocation(program, "uDepthRange"), 1, range.data());
  glUniform3f(glGetUniformLocation(program, "uContrastPower"), power, power,
              power);
  glUniform3f(glGetUniformLocation(program, "uContrastPowerZFar"), power, power,
              power);
  UniformRows(program, "uLinearRows", rows);
  UniformRows(program, "uLinearRowsZFar", rows);
}

std::uint32_t TestCapturedOracles(GLuint program, GLuint bloom, GLuint depth,
                                  GLuint vao) {
  struct Oracle {
    std::array<std::uint8_t, 4> inputBgra;
    std::array<std::uint32_t, 3> interpreterBits;
    std::array<std::uint8_t, 4> outputBgra;
  };
  constexpr std::array<Oracle, 4> oracles{{
      {{{123, 76, 52, 0}},
       {{0x3e03c143, 0x3e614e72, 0x3ee7db3f}},
       {{115, 56, 33, 0}}},
      {{{65, 61, 59, 77}},
       {{0x3e1499a5, 0x3e1c1c74, 0x3e2b93fb}},
       {{43, 39, 37, 0}}},
      {{{114, 65, 44, 0}},
       {{0x3dcca22b, 0x3e30a8f5, 0x3ecce098}},
       {{102, 44, 25, 0}}},
      {{{81, 73, 70, 32}},
       {{0x3e43d1b4, 0x3e505530, 0x3e73369e}},
       {{61, 52, 49, 0}}},
  }};
  const RenderTarget floatTarget = Target(GL_RGBA32F);
  const RenderTarget byteTarget = Target(GL_RGBA8);
  std::uint32_t maximumUlps = 0;
  SetCapturedConstants(program, {{2.0f, 3.0f}}); // Native factor clamps to 0.
  for (const auto &oracle : oracles) {
    const std::array<std::uint8_t, 4> rgba{
        oracle.inputBgra[2], oracle.inputBgra[1], oracle.inputBgra[0],
        oracle.inputBgra[3]};
    const GLuint scene = ByteTexture(rgba);
    BindTextures(program, scene, bloom, depth);
    glBindVertexArray(vao);
    const auto actualFloat = DrawFloat(floatTarget);
    for (unsigned channel = 0; channel < 3; ++channel) {
      const float reference = FloatBits(oracle.interpreterBits[channel]);
      // This compares Mesa's GL execution with RenderDoc's software
      // SPIR-V interpreter. The independent native GPU authority is the
      // exact BGRA8 resource check below.
      const auto ulps = UlpDistance(actualFloat[channel], reference);
      maximumUlps = std::max(maximumUlps, ulps);
      if (ulps > 8u) {
        throw std::runtime_error(
            "Colors interpreter float exceeds 8 ULP: actual_bits=" +
            std::to_string(Bits(actualFloat[channel])) + " reference_bits=" +
            std::to_string(Bits(reference)) + " ulps=" + std::to_string(ulps));
      }
    }
    if (Bits(actualFloat[3]) != 0x80000000u)
      throw std::runtime_error("ColorsPC3 output alpha is not negative zero");
    const auto actualBytes = DrawBgra8(byteTarget);
    if (actualBytes != oracle.outputBgra)
      throw std::runtime_error("ColorsPC3 native GPU BGRA8 oracle mismatch");
    glDeleteTextures(1, &scene);
  }
  Destroy(byteTarget);
  Destroy(floatTarget);
  return maximumUlps;
}

std::uint32_t DifferentEndpointResult(GLuint program, GLuint bloom,
                                      GLuint depth, GLuint vao) {
  const RenderTarget target = Target(GL_RGBA32F);
  const std::array<std::uint8_t, 4> white{255, 255, 255, 255};
  const GLuint scene = ByteTexture(white);
  BindTextures(program, scene, bloom, depth);
  glBindVertexArray(vao);

  const float base = FloatBits(0x3fc4b82d);
  const float endpoint = FloatBits(0x3ec3cd0d);
  const std::array<float, 12> nearRows{base, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
  const std::array<float, 12> farRows{endpoint, 0, 0, 0, 0, 0,
                                      0,        0, 0, 0, 0, 0};
  glUniform2f(glGetUniformLocation(program, "uNearFar"), 1.0f, 2.0f);
  glUniform2f(glGetUniformLocation(program, "uDepthRange"), 0.0f, 8.0f);
  glUniform3f(glGetUniformLocation(program, "uContrastPower"), 1, 1, 1);
  glUniform3f(glGetUniformLocation(program, "uContrastPowerZFar"), 1, 1, 1);
  UniformRows(program, "uLinearRows", nearRows);
  UniformRows(program, "uLinearRowsZFar", farRows);
  const auto different = DrawFloat(target);
  glDeleteTextures(1, &scene);
  Destroy(target);
  return Bits(different[0]);
}

void TestEndpointOrder(GLuint program, GLuint bloom, GLuint depth, GLuint vao) {
  const RenderTarget target = Target(GL_RGBA32F);
  const std::array<std::uint8_t, 4> white{255, 255, 255, 255};
  const GLuint scene = ByteTexture(white);
  BindTextures(program, scene, bloom, depth);
  glBindVertexArray(vao);

  // Equal native endpoints must remain bit-identical for factor 0, 1/3 and
  // 1. GLSL mix may legally expand to x*(1-a)+x*a and lose one ULP at 1/3.
  SetCapturedConstants(program, {{2.0f, 3.0f}});
  const auto factor0 = DrawFloat(target);
  SetCapturedConstants(program, {{0.0f, 3.0f}});
  const auto factorThird = DrawFloat(target);
  SetCapturedConstants(program, {{0.0f, 1.0f}});
  const auto factor1 = DrawFloat(target);
  for (unsigned channel = 0; channel < 3; ++channel) {
    if (Bits(factor0[channel]) != Bits(factorThird[channel]) ||
        Bits(factor0[channel]) != Bits(factor1[channel])) {
      throw std::runtime_error("Colors equal endpoints were reassociated");
    }
  }
  glDeleteTextures(1, &scene);
  Destroy(target);

  // An intentionally different endpoint distinguishes native
  // base+factor*(endpoint-base) from mix's common expansion by one ULP.
  if (DifferentEndpointResult(program, bloom, depth, vao) != 0x3fb23f90u)
    throw std::runtime_error("Colors differing endpoint order mismatch");
}

void TestOldMixExpansionNegativeControl(const std::string &productionFragment,
                                        GLuint bloom, GLuint depth,
                                        GLuint vao) {
  std::string oldMix = productionFragment;
  oldMix.insert(oldMix.find('\n') + 1u,
                "#extension GL_ARB_gpu_shader5 : require\n");
  ReplaceStatement(oldMix, "    vec3 power = uContrastPower +",
                   "    precise vec3 power = uContrastPower * (1.0 - depthBlend) + "
                   "uContrastPowerZFar * depthBlend;");
  ReplaceStatement(
      oldMix,
      "    fragColor = vec4(nearColor + depthBlend * (farColor - nearColor),",
      "    precise vec3 oldColor = nearColor * (1.0 - depthBlend) + farColor * "
      "depthBlend; fragColor = vec4(oldColor, -0.0);");
  const GLuint oldProgram = Program(oldMix);
  glUseProgram(oldProgram);
  const auto oldBits = DifferentEndpointResult(oldProgram, bloom, depth, vao);
  glDeleteProgram(oldProgram);
  if (oldBits != 0x3fb23f8fu)
    throw std::runtime_error("old Colors mix expansion control mismatch");
}

} // namespace

int main(int argc, char **argv) {
  try {
    if (argc != 2)
      throw std::runtime_error("renderer source path required");
    std::ifstream input(argv[1]);
    if (!input)
      throw std::runtime_error("renderer source unreadable");
    const std::string source((std::istreambuf_iterator<char>(input)), {});
    EGLDisplay display = eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA,
                                               EGL_DEFAULT_DISPLAY, nullptr);
    if (display == EGL_NO_DISPLAY ||
        !eglInitialize(display, nullptr, nullptr) ||
        !eglBindAPI(EGL_OPENGL_API)) {
      throw std::runtime_error("headless EGL initialization failed");
    }
    const EGLint attributes[]{EGL_CONTEXT_MAJOR_VERSION,
                              3,
                              EGL_CONTEXT_MINOR_VERSION,
                              3,
                              EGL_CONTEXT_OPENGL_PROFILE_MASK,
                              EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT,
                              EGL_NONE};
    EGLContext context = eglCreateContext(display, EGL_NO_CONFIG_KHR,
                                          EGL_NO_CONTEXT, attributes);
    if (context == EGL_NO_CONTEXT ||
        !eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context)) {
      throw std::runtime_error("headless GL context failed");
    }
    glDisable(GL_DITHER);
    GLuint vao = 0;
    glGenVertexArrays(1, &vao);
    const std::string productionFragment =
        EmbeddedShader(source, "ColorsFragmentShader");
    const GLuint program = Program(productionFragment);
    glUseProgram(program);
    const GLuint bloom = ByteTexture({{0, 0, 0, 0}});
    const GLuint depth = DepthTexture(0.0f);
    const std::uint32_t maximumUlps =
        TestCapturedOracles(program, bloom, depth, vao);
    TestEndpointOrder(program, bloom, depth, vao);
    // Freeze the negative control's old arithmetic graph: without precise,
    // a driver may reassociate even this explicit expansion to native order.
    // Production shader assertions above retain their original tolerances.
    TestOldMixExpansionNegativeControl(productionFragment, bloom, depth, vao);
    if (glGetError() != GL_NO_ERROR)
      throw std::runtime_error("Colors shader fixture GL error");
    glDeleteTextures(1, &depth);
    glDeleteTextures(1, &bloom);
    glDeleteProgram(program);
    glDeleteVertexArrays(1, &vao);
    const auto *renderer =
        reinterpret_cast<const char *>(glGetString(GL_RENDERER));
    const std::string rendererName = renderer == nullptr ? "unknown" : renderer;
    eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    eglDestroyContext(display, context);
    eglTerminate(display);
    std::cout << "ColorsPC3 interpreter-float and native-GPU byte oracles "
                 "passed; max interpreter ULP="
              << maximumUlps << " renderer=" << rendererName << '\n';
    return 0;
  } catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
