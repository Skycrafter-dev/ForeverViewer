#include "app/viewer/native_gl_water_stencil.h"
#include "app/viewer/native_gl_water_multisample.h"

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <fstream>
#include <iostream>

namespace {
void Check(bool value, const char *message) { if (!value) throw std::runtime_error(message); }
template<class T> T Read(std::istream &input) {
    T value; input.read(reinterpret_cast<char *>(&value), sizeof value);
    Check(bool(input), "truncated native geometry"); return value;
}
GLuint Compute(const char *source) {
    const auto shader = glCreateShader(GL_COMPUTE_SHADER);
    glShaderSource(shader, 1, &source, nullptr); glCompileShader(shader);
    GLint okay = 0; glGetShaderiv(shader, GL_COMPILE_STATUS, &okay); Check(okay, "stencil readback shader");
    const auto program = glCreateProgram(); glAttachShader(program, shader); glLinkProgram(program); glDeleteShader(shader);
    glGetProgramiv(program, GL_LINK_STATUS, &okay); Check(okay, "stencil readback link"); return program;
}
}

int main(int argc, char **argv) {
    const bool stateOnly = argc == 4 && std::string(argv[3]) == "--state-only";
    if (argc != 3 && !stateOnly) return 2;
    try {
        using namespace foreverviewer;
        std::ifstream input(argv[1], std::ios::binary), expectedFile(argv[2], std::ios::binary);
        Check(bool(input) && bool(expectedFile), "missing native stencil fixtures");
        const auto draws = Read<std::uint32_t>(input); Check(draws == 6, "native mask draw count");
        const std::vector<unsigned char> expected{std::istreambuf_iterator<char>(expectedFile), {}};
        Check(expected.size() == 256u*256u*4u, "native stencil sample extent");
        const auto display = eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
        Check(eglInitialize(display, nullptr, nullptr) && eglBindAPI(EGL_OPENGL_API), "EGL initialization");
        const EGLint attributes[]{EGL_CONTEXT_MAJOR_VERSION,4,EGL_CONTEXT_MINOR_VERSION,5,
                EGL_CONTEXT_OPENGL_PROFILE_MASK,EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT,EGL_NONE};
        const auto context = eglCreateContext(display, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, attributes);
        Check(context != EGL_NO_CONTEXT && eglMakeCurrent(display,EGL_NO_SURFACE,EGL_NO_SURFACE,context), "EGL context");
        std::cout<<"Renderer: "<<glGetString(GL_RENDERER)<<'\n';
        NativeWaterMultisampleTarget target;
        Check(EnsureNativeWaterMultisampleTarget(target,256,256,4), "four-sample depth/stencil target");
        glBindFramebuffer(GL_FRAMEBUFFER,target.framebuffer); glViewport(0,0,256,256);
        glDisable(GL_DITHER); glDisable(GL_SCISSOR_TEST); glDisable(GL_FRAMEBUFFER_SRGB);
        // Vulkan's standard four-sample locations. GL sample IDs are not
        // portable; compare the same physical location rather than its ID.
        constexpr std::array<std::array<float,2>,4> nativeLocations{{
            {{.375f,.125f}},{{.875f,.375f}},{{.125f,.625f}},{{.625f,.875f}}}};
        std::array<unsigned,4> nativeSample{};
        for (unsigned sample=0;sample<4;++sample) {
            std::array<float,2> position{};glGetMultisamplefv(GL_SAMPLE_POSITION,sample,position.data());
            const auto found=std::find(nativeLocations.begin(),nativeLocations.end(),position);
            Check(found!=nativeLocations.end(),"unqualified multisample positions");
            nativeSample[sample]=static_cast<unsigned>(found-nativeLocations.begin());
        }
        const auto expectedSample=[&](std::size_t index) {
            return expected[nativeSample[index/65536]*65536+index%65536];
        };
        glColorMask(GL_TRUE,GL_TRUE,GL_TRUE,GL_TRUE); glDepthMask(GL_TRUE); glStencilMask(0xffu);
        constexpr GLfloat clear[]{1,0,0,0}; glClearBufferfv(GL_COLOR,0,clear); glClearBufferfi(GL_DEPTH_STENCIL,0,1,0);
        GLuint vertices=0,indices=0,readback=0;
        glGenBuffers(1,&vertices); glGenBuffers(1,&indices); glGenBuffers(1,&readback);
        constexpr const char *readSource=R"glsl(#version 450 core
layout(local_size_x=8,local_size_y=8) in;
layout(binding=0) uniform usampler2DMS stencil;
layout(binding=1) uniform sampler2DMS color;
layout(std430,binding=0) buffer Values { uvec2 values[]; };
void main() {
    uvec3 p=gl_GlobalInvocationID;
    values[(p.z*256u+p.y)*256u+p.x]=uvec2(texelFetch(stencil,ivec2(p.xy),int(p.z)).r,
            packUnorm4x8(texelFetch(color,ivec2(p.xy),int(p.z))));
})glsl";
        const auto readProgram=Compute(readSource);
        const auto readSamples=[&]() {
            glUseProgram(readProgram);
            glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D_MULTISAMPLE,target.depth);
            glTexParameteri(GL_TEXTURE_2D_MULTISAMPLE,GL_DEPTH_STENCIL_TEXTURE_MODE,GL_STENCIL_INDEX);
            glActiveTexture(GL_TEXTURE1); glBindTexture(GL_TEXTURE_2D_MULTISAMPLE,target.color);
            glBindBuffer(GL_SHADER_STORAGE_BUFFER,readback);
            glBufferData(GL_SHADER_STORAGE_BUFFER,expected.size()*2u*sizeof(unsigned),nullptr,GL_STREAM_READ);
            glBindBufferBase(GL_SHADER_STORAGE_BUFFER,0,readback);
            glDispatchCompute(32,32,4); glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
            std::vector<std::array<unsigned,2>> values(expected.size());
            glGetBufferSubData(GL_SHADER_STORAGE_BUFFER,0,values.size()*sizeof(values[0]),values.data());
            return values;
        };
        {
            NativeGlWaterStencil stencil;
            const NativeWaterMultisampleScope samples(true);
            for (unsigned draw=0;draw<draws;++draw) {
                const auto count=Read<unsigned>(input), vertexCount=Read<unsigned>(input), reference=Read<unsigned>(input);
                const auto projection=Read<NativeVisualTransform::Matrix>(input);
                std::vector<std::array<float,3>> positions(vertexCount);
                for (auto &position:positions) position=Read<std::array<float,3>>(input);
                std::vector<unsigned> elements(count);
                for (auto &index:elements) { index=Read<unsigned>(input); Check(index<vertexCount,"native index range"); }
                glBindBuffer(GL_ARRAY_BUFFER,vertices); glBufferData(GL_ARRAY_BUFFER,positions.size()*sizeof(positions[0]),positions.data(),GL_STATIC_DRAW);
                glBindBuffer(GL_ARRAY_BUFFER,indices); glBufferData(GL_ARRAY_BUFFER,elements.size()*sizeof(unsigned),elements.data(),GL_STATIC_DRAW);
                stencil.DrawMask(vertices,12,0,indices,count,projection,reference,256,256,true);
                Check(glIsEnabled(GL_DEPTH_TEST) && glIsEnabled(GL_STENCIL_TEST) &&
                        !glIsEnabled(GL_CULL_FACE) && !glIsEnabledi(GL_BLEND,0),"native mask enables");
                constexpr GLenum names[]{GL_DEPTH_FUNC,GL_STENCIL_FUNC,GL_STENCIL_REF,GL_STENCIL_PASS_DEPTH_PASS};
                const GLint wanted[]{GL_LEQUAL,GL_ALWAYS,static_cast<GLint>(reference),GL_REPLACE};
                for (unsigned index=0;index<4;++index) { GLint value=0;glGetIntegerv(names[index],&value);Check(value==wanted[index],"native mask raster state"); }
            }
            Check(input.peek()==EOF,"extra native geometry data");
            auto values=readSamples(); unsigned mismatches=0;
            Check(std::any_of(values.begin(),values.end(),[](const auto &value){return value[0]!=0;}),
                    "original mask geometry produced no stencil coverage");
            for (std::size_t i=0;i<values.size();++i) {
                if (values[i][0]!=expectedSample(i)) {
                    if(!stateOnly && mismatches<12)std::cerr<<"mismatch "<<i%256<<','<<(i/256)%256<<" sample "<<i/65536<<" expected "<<unsigned(expectedSample(i))<<" actual "<<values[i][0]<<'\n';
                    ++mismatches;
                }
                Check(values[i][1]==255u,"mask pass changed color");
            }
            if (mismatches && !stateOnly) {
                std::cerr<<mismatches<<" of "<<expected.size()<<" native stencil samples differ\n";
                for (unsigned sample=0;sample<4;++sample) {
                    unsigned actualCount=0,expectedCount=0;
                    std::array<unsigned,4> differences{};
                    for (unsigned pixel=0;pixel<65536;++pixel) {
                        actualCount+=values[sample*65536+pixel][0]!=0;
                        expectedCount+=expected[sample*65536+pixel]!=0;
                        for(unsigned other=0;other<4;++other)
                            differences[other]+=values[sample*65536+pixel][0]!=expected[other*65536+pixel];
                    }
                    std::array<float,2> position{};glGetMultisamplefv(GL_SAMPLE_POSITION,sample,position.data());
                    std::cerr<<"sample "<<sample<<" position "<<position[0]<<','<<position[1]<<" actual "<<actualCount<<" expected "<<expectedCount<<" differences";
                    for(auto difference:differences)std::cerr<<' '<<difference;
                    std::cerr<<'\n';
                }
            }
            if (!stateOnly) Check(mismatches==0,"native geometry stencil coverage");
            // This mode qualifies state transitions, not native raster edges.
            // Keep the strict coverage mode separate; never fit a tolerance.
            const auto beforeAlpha=values;
            stencil.FillAlpha(256,256,true);
            values=readSamples();
            for (std::size_t i=0;i<values.size();++i) {
                Check(values[i][0]==0,"final alpha quad must replace admitted stencil IDs with zero");
                Check(values[i][1]==(beforeAlpha[i][0] ? 0xff0000ffu : 0x000000ffu),"native final alpha coverage/RGB preservation");
            }
            glStencilFuncSeparate(GL_FRONT,GL_GREATER,19,0x35); glStencilFuncSeparate(GL_BACK,GL_LESS,29,0x53);
            glStencilMaskSeparate(GL_FRONT,0x45); glStencilMaskSeparate(GL_BACK,0x54);
            glStencilOpSeparate(GL_FRONT,GL_ZERO,GL_INCR,GL_DECR); glStencilOpSeparate(GL_BACK,GL_REPLACE,GL_INVERT,GL_KEEP);
            for (bool enabled:{false,true}) {
                if(enabled)glEnable(GL_STENCIL_TEST);else glDisable(GL_STENCIL_TEST);
                { NativeWaterStencilScope state; glStencilFunc(GL_ALWAYS,0,0xff);glStencilMask(0xff);glStencilOp(GL_KEEP,GL_KEEP,GL_REPLACE);glDisable(GL_STENCIL_TEST); }
                Check(bool(glIsEnabled(GL_STENCIL_TEST))==enabled,"stencil enable restoration");
                constexpr GLenum names[]{GL_STENCIL_FUNC,GL_STENCIL_REF,GL_STENCIL_VALUE_MASK,GL_STENCIL_WRITEMASK,
                    GL_STENCIL_FAIL,GL_STENCIL_PASS_DEPTH_FAIL,GL_STENCIL_PASS_DEPTH_PASS,GL_STENCIL_BACK_FUNC,GL_STENCIL_BACK_REF,
                    GL_STENCIL_BACK_VALUE_MASK,GL_STENCIL_BACK_WRITEMASK,GL_STENCIL_BACK_FAIL,GL_STENCIL_BACK_PASS_DEPTH_FAIL,GL_STENCIL_BACK_PASS_DEPTH_PASS};
                constexpr GLint wanted[]{GL_GREATER,19,0x35,0x45,GL_ZERO,GL_INCR,GL_DECR,GL_LESS,29,0x53,0x54,GL_REPLACE,GL_INVERT,GL_KEEP};
                for (unsigned i=0;i<14;++i) { GLint value=0;glGetIntegerv(names[i],&value);Check(value==wanted[i],"independent front/back stencil restoration"); }
            }
        }
        Check(glGetError()==GL_NO_ERROR,"water stencil GL error");
        glDeleteProgram(readProgram); glDeleteBuffers(1,&vertices);glDeleteBuffers(1,&indices);glDeleteBuffers(1,&readback);
        ReleaseNativeWaterMultisampleTarget(target);
        eglMakeCurrent(display,EGL_NO_SURFACE,EGL_NO_SURFACE,EGL_NO_CONTEXT);eglDestroyContext(display,context);eglTerminate(display);
        std::cout<<(stateOnly ? "6 original draws: state-only qualification; " : "6 original draws: 262144 exact stencil samples; ")
                 <<"exact alpha mask and independent state restoration\n";
    } catch (const std::exception &error) { std::cerr<<error.what()<<'\n';return 1; }
}
