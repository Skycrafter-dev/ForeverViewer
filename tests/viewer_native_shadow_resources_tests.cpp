#include "app/viewer/native_gl_shadow_slope.h"
#include "app/viewer/native_shadow_caster_constants.h"

#include <EGL/egl.h>
#include <EGL/eglext.h>

#include <array>
#include <cstring>
#include <iostream>
#include <limits>
#include <vector>

namespace {
using namespace foreverviewer;
void Check(bool value, const char *message) { if (!value) throw std::runtime_error(message); }
std::uint32_t Bits(float value) { std::uint32_t bits; std::memcpy(&bits, &value, 4); return bits; }
float Float(std::uint32_t bits) { float value; std::memcpy(&value, &bits, 4); return value; }

void Constants() {
    const auto fallback = BuildNativeShadowCasterPixelConstants();
    Check(fallback == std::array<float,4>{1.0e-5f,1,0,1}, "Missing-group fallback");
    for (const auto collection : {"Stadium", "Snow", "Desert", "Rally", "Island", "Coast", "Bay"}) {
        const auto group = NativeDefaultDirectionalShadowBias(collection);
        const auto result = BuildNativeShadowCasterPixelConstants(&group);
        Check(result == std::array<float,4>{group.receiver, collection == std::string_view("Stadium")
                ? 0.75f : 1.125f, 0, 1}, "Directional group constant");
    }
    // GPU_LoadCstFloats load 125, executed unmodified with x87 PC24.
    // Input bias/slope and output bias/slope words preserve subnormals,
    // signed zeros, ties, overflow, and NaN payloads (including quieting).
    constexpr std::array<std::array<std::uint32_t,4>,12> cases{{
        {0x80000000u,0x00000001u,0x80000000u,0x00000002u},
        {0x80000000u,0x80000001u,0x80000000u,0x80000002u},
        {0x80000000u,0x007fffffu,0x80000000u,0x00bffffeu},
        {0x7f7fffffu,0x7f7fffffu,0x7f7fffffu,0x7f800000u},
        {0x7f812345u,0x7f812345u,0x7fc12345u,0x7fc12345u},
        {0xff812345u,0xff812345u,0xffc12345u,0xffc12345u},
        {0x3f333333u,0x3f333333u,0x3f333333u,0x3f866666u},
        {0x3f333333u,0x3f800001u,0x3f333333u,0x3fc00002u},
        {0x3f800000u,0x80000000u,0x3f800000u,0x80000000u},
        {0x7f800000u,0x7f800000u,0x7f800000u,0x7f800000u},
        {0xff800000u,0xff800000u,0xff800000u,0xff800000u},
        {0x7fc12345u,0x7fc12345u,0x7fc12345u,0x7fc12345u},
    }};
    for (const auto &row : cases) {
        const NativeDirectionalShadowBiasSettings group{Float(row[0]),Float(row[1])};
        const auto result = BuildNativeShadowCasterPixelConstants(&group);
        Check(Bits(result[0]) == row[2] && Bits(result[1]) == row[3] &&
                Bits(result[2]) == 0 && Bits(result[3]) == 0x3f800000u, "Native constant arithmetic");
    }
}

void Texture() {
    constexpr std::array<std::uint16_t,12> expected{0,63,127,255,511,1023,2047,4095,8191,16383,32767,65535};
    Check(NativeShadowSlopeWidth == 2048 && NativeShadowSlopeLevels == expected.size(), "Slope dimensions");
    Check(NativeShadowSlopeMipTexel(12) == 65535 &&
            NativeShadowSlopeMipTexel(std::numeric_limits<unsigned>::max()) == 65535, "CPU mip clamp");
    GLuint other = 0, buffer = 0, sampler = 0;
    glCreateTextures(GL_TEXTURE_2D,1,&other);
    glActiveTexture(GL_TEXTURE3); glBindTexture(GL_TEXTURE_2D,other);
    glGenSamplers(1,&sampler); glBindSampler(3,sampler);
    glCreateBuffers(1,&buffer); glNamedBufferData(buffer,8,nullptr,GL_STATIC_DRAW);
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER,buffer);
    const std::array<GLenum,8> state{GL_UNPACK_ALIGNMENT,GL_UNPACK_ROW_LENGTH,GL_UNPACK_IMAGE_HEIGHT,
        GL_UNPACK_SKIP_PIXELS,GL_UNPACK_SKIP_ROWS,GL_UNPACK_SKIP_IMAGES,GL_UNPACK_SWAP_BYTES,GL_UNPACK_LSB_FIRST};
    const std::array<GLint,8> values{8,4096,3,5,7,9,1,1};
    for (unsigned i = 0; i < state.size(); ++i) glPixelStorei(state[i],values[i]);
    glEnable(GL_SCISSOR_TEST); glScissor(0,0,0,0); glColorMask(GL_FALSE,GL_FALSE,GL_FALSE,GL_FALSE);
    GLuint created = 0;
    {
        NativeGlShadowSlopeTexture resource;
        created = resource.Texture();
        Check(created != 0 && created != other && resource.Texture() == created, "Context resource reuse");
        GLint active = 0, bound = 0, unpack = 0, boundSampler = 0;
        glGetIntegerv(GL_ACTIVE_TEXTURE,&active); glGetIntegerv(GL_TEXTURE_BINDING_2D,&bound);
        glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING,&unpack); glGetIntegeri_v(GL_SAMPLER_BINDING,3,&boundSampler);
        Check(active == GL_TEXTURE3 && bound == static_cast<GLint>(other) && unpack == static_cast<GLint>(buffer) &&
                boundSampler == static_cast<GLint>(sampler), "Resource creation changes bindings");
        for (unsigned i = 0; i < state.size(); ++i) {
            GLint actual = 0; glGetIntegerv(state[i],&actual);
            Check(actual == values[i], "Resource creation changes unpack state");
        }
        for (unsigned level = 0; level < expected.size(); ++level) {
            GLint width = 0, height = 0, format = 0;
            glGetTextureLevelParameteriv(created,level,GL_TEXTURE_WIDTH,&width);
            glGetTextureLevelParameteriv(created,level,GL_TEXTURE_HEIGHT,&height);
            glGetTextureLevelParameteriv(created,level,GL_TEXTURE_INTERNAL_FORMAT,&format);
            Check(width == static_cast<GLint>(2048 >> level) && height == 1 && format == GL_R16, "Physical mip format");
            std::vector<std::uint16_t> texels(width);
            glGetTextureImage(created,level,GL_RED,GL_UNSIGNED_SHORT,texels.size()*sizeof(texels[0]),texels.data());
            Check(std::all_of(texels.begin(),texels.end(),[&](auto value) { return value == expected[level]; }),
                "Native GPU mip texels");
            Check(NativeShadowSlopeMipTexel(level) == expected[level] &&
                Bits(NativeShadowSlopeMipValue(level)) == Bits(float(expected[level])/65535.0f), "Shared CPU mip texel");
        }
        const std::array<GLenum,6> names{GL_TEXTURE_MAX_LEVEL,GL_TEXTURE_IMMUTABLE_LEVELS,GL_TEXTURE_MIN_FILTER,
            GL_TEXTURE_MAG_FILTER,GL_TEXTURE_WRAP_S,GL_TEXTURE_WRAP_T};
        const std::array<GLint,6> parameters{11,12,GL_LINEAR_MIPMAP_LINEAR,GL_LINEAR,GL_REPEAT,GL_REPEAT};
        for (unsigned i = 0; i < names.size(); ++i) {
            GLint actual = 0; glGetTextureParameteriv(created,names[i],&actual);
            Check(actual == parameters[i], "Native standard bitmap defaults");
        }
        { NativeGlShadowSlopeTexture second; Check(second.Texture() != created, "Independent resource ownership"); }
        Check(glIsTexture(created), "Another resource destroyed this texture");
    }
    Check(!glIsTexture(created) && glIsTexture(other), "Resource destruction ownership");
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER,0); glBindSampler(3,0);
    glDeleteTextures(1,&other); glDeleteBuffers(1,&buffer); glDeleteSamplers(1,&sampler);
}
} // namespace

int main() {
    try {
        Constants();
        EGLDisplay display = eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA,EGL_DEFAULT_DISPLAY,nullptr);
        Check(eglInitialize(display,nullptr,nullptr) && eglBindAPI(EGL_OPENGL_API), "EGL initialization");
        const EGLint attributes[]{EGL_CONTEXT_MAJOR_VERSION,4,EGL_CONTEXT_MINOR_VERSION,5,
            EGL_CONTEXT_OPENGL_PROFILE_MASK,EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT,EGL_NONE};
        EGLContext context = eglCreateContext(display,EGL_NO_CONFIG_KHR,EGL_NO_CONTEXT,attributes);
        Check(context != EGL_NO_CONTEXT && eglMakeCurrent(display,EGL_NO_SURFACE,EGL_NO_SURFACE,context), "EGL context");
        Texture();
        Check(glGetError() == GL_NO_ERROR, "Shadow resource GL error");
        eglMakeCurrent(display,EGL_NO_SURFACE,EGL_NO_SURFACE,EGL_NO_CONTEXT);
        eglDestroyContext(display,context); eglTerminate(display);
        std::cout << "4095 exact GPU texels; 20 native constant cases; isolated GL resource lifecycle.\n";
        return 0;
    } catch (const std::exception &error) { std::cerr << error.what() << '\n'; return 1; }
}
