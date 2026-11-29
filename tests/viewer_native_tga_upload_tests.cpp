#include "app/viewer/native_gl_tga_image.h"
#include "format/materials/material_render_archive_decoder.h"
#ifdef TGA_UPLOAD_BASELINE
#include "legacy_tga_upload.h"
#endif

#include <EGL/egl.h>
#include <EGL/eglext.h>

#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <stdexcept>

namespace {
using namespace foreverviewer;
using Bytes = std::vector<unsigned char>;
std::map<std::string, Bytes> blobs;
std::map<std::string, std::size_t> failedFields;
std::size_t checks = 0u, failures = 0u, cases = 0u, pixelBytes = 0u;
std::string record;
GLuint sampleProgram = 0u, sampleFramebuffer = 0u, sampleTarget = 0u, sampleVao = 0u;
void Require(bool pass, const char *message) { if (!pass) throw std::runtime_error(record + ": " + message); }
void Check(bool pass, const char *message) {
    ++checks;
    if (!pass) { ++failedFields[message]; if (++failures <= 20u) std::cerr << record << ": " << message << '\n'; }
}
std::uint32_t Bits(float value) { std::uint32_t bits; std::memcpy(&bits, &value, 4u); return bits; }
float Real(std::uint32_t bits) { float value; std::memcpy(&value, &bits, 4u); return value; }
Bytes Decode(const std::string &text) {
    if (text == "-") return {};
    Require(text.size() % 2u == 0u, "odd hex"); Bytes bytes(text.size() / 2u);
    for (std::size_t i = 0u; i < bytes.size(); ++i) bytes[i] = std::stoul(text.substr(i * 2u, 2u), nullptr, 16);
    return bytes;
}
struct Row {
    std::istringstream stream;
    explicit Row(const std::string &line) : stream(line) {}
    std::uint32_t Word() { std::uint32_t value; Require(bool(stream >> std::hex >> value), "missing word"); return value; }
    Bytes Blob() {
        std::string token; Require(bool(stream >> token), "missing blob");
        return token[0] == '@' ? blobs.at(token) : Decode(token);
    }
};
void Equal(const Bytes &actual, const Bytes &expected, const char *message) {
    Check(actual.size() == expected.size(), "pixel extent");
    for (std::size_t i = 0u; i < std::min(actual.size(), expected.size()); ++i) {
        Check(actual[i] == expected[i], message); ++pixelBytes;
    }
}
void SamplerSetup() {
    const auto shader = [](GLenum kind, const char *source) {
        const GLuint name = glCreateShader(kind); glShaderSource(name, 1, &source, nullptr); glCompileShader(name);
        GLint compiled = 0; glGetShaderiv(name, GL_COMPILE_STATUS, &compiled); Require(compiled, "sample shader"); return name;
    };
    const GLuint vertex = shader(GL_VERTEX_SHADER, "#version 330 core\nvoid main(){vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);gl_Position=vec4(p*2.-1.,0.,1.);}");
    const GLuint fragment = shader(GL_FRAGMENT_SHADER, "#version 330 core\nuniform sampler2D image;uniform int level;out vec4 color;void main(){color=texelFetch(image,ivec2(0),level);}");
    sampleProgram = glCreateProgram(); glAttachShader(sampleProgram, vertex); glAttachShader(sampleProgram, fragment); glLinkProgram(sampleProgram);
    GLint linked = 0; glGetProgramiv(sampleProgram, GL_LINK_STATUS, &linked); Require(linked, "sample link");
    glDeleteShader(vertex); glDeleteShader(fragment); glUseProgram(sampleProgram);
    glGenVertexArrays(1, &sampleVao); glBindVertexArray(sampleVao);
    glGenTextures(1, &sampleTarget); glBindTexture(GL_TEXTURE_2D, sampleTarget);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glGenFramebuffers(1, &sampleFramebuffer); glBindFramebuffer(GL_FRAMEBUFFER, sampleFramebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, sampleTarget, 0);
    Require(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE, "sample framebuffer");
    glViewport(0, 0, 1, 1); glDisable(GL_DITHER);
}
void Case(Row &row) {
    record = std::to_string(row.Word());
    NativeBitmapMips::Policy policy{};
    policy.flags4c = row.Word(); policy.flags50 = row.Word(); policy.flags54 = row.Word();
    policy.lowerAlpha = Real(row.Word()); policy.borderColor = row.Word();
    for (auto count = row.Word(); count; --count) policy.alphaFactors.push_back(Real(row.Word()));
    const auto request = row.Word(); const auto input = row.Blob();
    CPlugFileTga image;
    Require(image.ImportFromMemory(input.data(), input.size()), "native TGA import rejected");
    Check(image.NativeLayout().flags == row.Word(), "import flags");
    Equal(image.PixelBytes(), row.Blob(), "original TGA decode byte");
    const auto archive = row.Blob();
    const auto definition = DecodeBitmapRenderArchive(archive.data(), archive.size(), "Native.Texture.Gbx");
    Require(bool(definition), "bitmap archive decode");
    Check(definition->archivedBitmapBorderColor == policy.borderColor, "archived border color");
    Check(Bits(definition->archivedMipMapLowerAlpha) == Bits(policy.lowerAlpha), "archived lower alpha");
    Check(definition->archivedMipAlphaFadeFactors.size() == policy.alphaFactors.size(), "archived fade count");
    for (std::size_t i = 0u; i < std::min(policy.alphaFactors.size(), definition->archivedMipAlphaFadeFactors.size()); ++i)
        Check(Bits(definition->archivedMipAlphaFadeFactors[i]) == Bits(policy.alphaFactors[i]), "archived fade word");
    if (cases == 1u) {
        for (std::size_t end = 0u; end < archive.size(); ++end)
            Check(!DecodeBitmapRenderArchive(archive.data(), end, "Native.Texture.Gbx"), "truncated policy archive accepted");
        const Bytes chunk{0x20u, 0x10u, 0x01u, 0x09u};
        const auto at = std::search(archive.begin() + 25u, archive.end(), chunk.begin(), chunk.end()) - archive.begin();
        Require(at + 8u <= archive.size(), "native alpha chunk missing");
        auto invalid = archive;
        for (auto count : {0x100001u, 0x100000u, 0xffffffffu}) {
            for (unsigned i = 0u; i < 4u; ++i) invalid[at + 4u + i] = count >> (i * 8u);
            Check(!DecodeBitmapRenderArchive(invalid.data(), invalid.size(), "Native.Texture.Gbx"), "invalid fade array accepted");
        }
    }
    const bool mipmapped = (policy.flags4c & 0x100000u) != 0u;
    CPlugBitmap bitmap;
    Require(PrepareNativeTga(bitmap, input, policy, mipmapped), "TGA preparation rejected");
    for (auto flags : bitmap.NativeFlags()) Check(flags == row.Word(), "native bitmap flags");
    Check(bitmap.BorderColor().value == row.Word(), "native mutated border color");
    Check(bitmap.Image()->NativeLayout().flags == row.Word(), "processed image flags");
    Check(bitmap.Image()->PixelDataByteSize() == row.Word(), "cached byte count");
    Equal(bitmap.Image()->PixelBytes(), row.Blob(), "original processed pixel byte");
    const auto format = row.Word(), skip = row.Word(), levels = row.Word();
    Check(NativeImageMipSkip(image.Width(), image.Height(), policy.flags50, request) >= skip, "physical skip");
    GLuint texture = 0u;
    glPixelStorei(GL_UNPACK_ALIGNMENT, 8);
    bool uploaded = true;
#ifdef TGA_UPLOAD_BASELINE
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    uploaded = UploadTgaBytes(input, false, &texture, request);
    Check(uploaded, "previous TGA decoder rejected native input");
    if (uploaded && !mipmapped) {
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, 0);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
    }
#else
    Require(UploadNativeTga(input, policy, mipmapped, request, &texture), "native upload rejected");
#endif
    GLint alignment = 0, maximum = -1, base = -1;
    glGetIntegerv(GL_UNPACK_ALIGNMENT, &alignment);
    glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, &maximum);
    glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, &base);
    Check(alignment == 8, "unpack alignment leaked"); Check(base == 0, "physical mip base");
    Check(maximum + 1 == static_cast<GLint>(levels), "physical mip count");
    if (format == 50u) {
        GLint swizzle[4]; glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_RGBA, swizzle);
        Check(swizzle[0] == GL_RED && swizzle[1] == GL_RED && swizzle[2] == GL_RED && swizzle[3] == GL_ONE, "native L8 swizzle");
    }
    for (std::uint32_t level = 0u; level < levels; ++level) {
        const auto width = row.Word(), height = row.Word(), pitch = row.Word(); const auto expected = row.Blob();
        if (!uploaded) continue;
        GLint actualWidth = 0, actualHeight = 0, storage = 0;
        glGetTexLevelParameteriv(GL_TEXTURE_2D, level, GL_TEXTURE_WIDTH, &actualWidth);
        glGetTexLevelParameteriv(GL_TEXTURE_2D, level, GL_TEXTURE_HEIGHT, &actualHeight);
        glGetTexLevelParameteriv(GL_TEXTURE_2D, level, GL_TEXTURE_INTERNAL_FORMAT, &storage);
        Check(actualWidth == static_cast<GLint>(width) && actualHeight == static_cast<GLint>(height), "GPU mip extent");
        if (actualWidth != static_cast<GLint>(width) || actualHeight != static_cast<GLint>(height)) continue;
        Check(storage == (format == 50u ? GL_R8 : format == 22u ? GL_RGB8 : GL_RGBA8), "native surface format");
        Bytes pixels(width * height * 4u);
        glGetTexImage(GL_TEXTURE_2D, level, GL_BGRA, GL_UNSIGNED_BYTE, pixels.data());
        for (std::uint32_t y = 0u; y < height; ++y) for (std::uint32_t x = 0u; x < width; ++x) {
            const auto at = (y * width + x) * 4u;
            if (format == 50u) Check(pixels[at + 2u] == expected[y * pitch + x], "original L8 upload byte");
            else for (unsigned c = 0u; c < (format == 22u ? 3u : 4u); ++c) {
                Check(pixels[at + c] == expected[y * pitch + x * 4u + c], "original GPU upload byte"); ++pixelBytes;
            }
            if (format != 21u) Check(pixels[at + 3u] == 255u, "unused X became alpha");
            if (format == 22u) Check(expected[y * pitch + x * 4u + 3u] == 0xcdu, "original X initialization changed");
        }
        for (unsigned y = 0u; y < height; ++y) for (unsigned x = width * (format == 50u ? 1u : 4u); x < pitch; ++x)
            Check(expected[y * pitch + x] == 0xcdu, "original row padding overwritten");
        if (format == 50u) {
            glUniform1i(glGetUniformLocation(sampleProgram, "level"), level);
            glDrawArrays(GL_TRIANGLES, 0, 3);
            std::array<unsigned char, 4> sample{};
            glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, sample.data());
            Check(sample == std::array<unsigned char, 4>{expected[0], expected[0], expected[0], 255u}, "native L8 shader sample");
        }
    }
    std::string tail; Require(!(row.stream >> tail), "unused fixture data");
    glDeleteTextures(1, &texture);
#ifdef TGA_UPLOAD_BASELINE
    while (glGetError() != GL_NO_ERROR) {}
#else
    Require(glGetError() == GL_NO_ERROR, "TGA GL error");
#endif
    ++cases;
}
void Guards() {
    record = "bounds";
    Bytes tga(18u + 4u * 4u * 4u, 127u);
    std::fill_n(tga.begin(), 18u, 0u); tga[2] = 2u; tga[12] = 4u; tga[14] = 4u; tga[16] = 32u;
    CPlugFileTga image;
    Check(!image.ImportFromMemory(nullptr, 0u), "null TGA accepted");
    for (unsigned i = 0u; i < tga.size(); ++i) Check(!image.ImportFromMemory(tga.data(), i), "short TGA accepted");
    for (unsigned descriptor : {1u, 4u, 16u, 64u, 128u}) {
        auto invalid = tga; invalid[17] = descriptor;
        Check(!image.ImportFromMemory(invalid.data(), invalid.size()), "unsupported descriptor accepted");
    }
    for (unsigned type : {0u, 1u, 9u, 10u, 11u}) {
        auto invalid = tga; invalid[2] = type;
        Check(!image.ImportFromMemory(invalid.data(), invalid.size()), "uninitialized native TGA path accepted");
    }
    auto invalid = tga; invalid[16] = 15u;
    Check(!image.ImportFromMemory(invalid.data(), invalid.size()), "uninitialized 15-bit path accepted");
    NativeBitmapMips::Policy policy{};
    const auto key = NativeTgaBitmapKey(policy);
    policy.lowerAlpha = -0.0f; Check(NativeTgaBitmapKey(policy) != key, "signed zero cache alias");
    policy.lowerAlpha = 0.0f; policy.alphaFactors = {1.0f}; Check(NativeTgaBitmapKey(policy) != key, "fade factor cache alias");
    policy.alphaFactors.clear(); policy.borderColor = 1u; Check(NativeTgaBitmapKey(policy) != key, "border cache alias");
    policy.borderColor = 0u; policy.flags54 = 0x1000000u; Check(NativeTgaBitmapKey(policy) != key, "alpha mode cache alias");
    for (auto flags : {5u, 19u, 0x100u}) {
        policy.flags4c = flags; GLuint texture = 0u;
        Check(!UploadNativeTga(tga, policy, true, 0u, &texture) && texture == 0u, "unproved pipeline accepted");
    }
    policy = {}; Check(!UploadNativeTga(tga, policy, false, 0u, nullptr), "null texture output accepted");
}
void Bindings(const char *rendererPath, const char *sessionPath) {
    const auto read = [](const char *path) {
        std::ifstream input(path); Require(bool(input), "binding source open");
        return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
    };
    record = "bindings";
    const auto renderer = read(rendererPath), session = read(sessionPath);
    Check(renderer.find("UploadNativeTga(bytes, *bitmapPolicy, mipmapped,") != std::string::npos, "native dispatch missing");
    Check(renderer.find("NativeTgaBitmapKey(bitmapPolicy)") != std::string::npos, "native cache identity missing");
    const std::string archiveCall = "&texture.nativeBlendFromOpacityEligible, nativeTgaPolicy, mipmapped)";
    const auto first = renderer.find(archiveCall);
    Check(first != std::string::npos && renderer.find(archiveCall, first + 1u) != std::string::npos, "replacement or packed upload policy missing");
    Check(renderer.find("installedMipSkip, &texture.nativeBlendFromOpacityEligible,\n                                  nativeTgaPolicy, mipmapped)") != std::string::npos, "installed upload policy missing");
    Check(renderer.find("bitmap.bitmapClassId != 0u && bitmap.archivedFlags54\n                ? &bitmapPolicy : nullptr") != std::string::npos, "missing metadata used as native policy");
    for (const char *field : {"archivedBitmapBorderColor", "archivedMipMapLowerAlpha", "archivedMipAlphaFadeFactors"})
        Check(session.find(std::string("outputBitmap.") + field + " = bitmap." + field) != std::string::npos &&
              renderer.find(std::string("bitmap.") + field) != std::string::npos, "image policy transport missing");
}
} // namespace

int main(int argc, char **argv) {
    try {
        Require(argc == 4, "expected fixture and binding sources");
        const auto display = eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
        Require(display != EGL_NO_DISPLAY && eglInitialize(display, nullptr, nullptr) && eglBindAPI(EGL_OPENGL_API), "EGL initialization");
        const EGLint attributes[]{EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 3,
            EGL_CONTEXT_OPENGL_PROFILE_MASK, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT, EGL_NONE};
        const auto context = eglCreateContext(display, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, attributes);
        Require(context != EGL_NO_CONTEXT && eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context), "GL context");
        std::cout << "GL renderer: " << glGetString(GL_RENDERER) << '\n';
        SamplerSetup();
        std::ifstream input(argv[1]); Require(bool(input), "fixture open"); std::string line;
        while (std::getline(input, line)) {
            Row row(line); std::string tag; row.stream >> tag;
            if (tag == "D") { std::string id, bytes; row.stream >> id >> bytes; blobs.emplace(id, Decode(bytes)); }
            else { Require(tag == "T", "fixture tag"); Case(row); }
        }
        Check(cases == 1261u, "fixture coverage"); Guards(); Bindings(argv[2], argv[3]);
        glDeleteProgram(sampleProgram); glDeleteTextures(1, &sampleTarget);
        glDeleteVertexArrays(1, &sampleVao); glDeleteFramebuffers(1, &sampleFramebuffer);
        eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        eglDestroyContext(display, context); eglTerminate(display);
        std::cout << "Native TGA: " << cases << " cases, " << pixelBytes << " pixel bytes, " << checks << " checks, " << failures << " mismatches\n";
        for (const auto &[field, count] : failedFields) std::cerr << field << ": " << count << '\n';
        return failures ? 1 : 0;
    } catch (const std::exception &error) { std::cerr << error.what() << '\n'; return 1; }
}
