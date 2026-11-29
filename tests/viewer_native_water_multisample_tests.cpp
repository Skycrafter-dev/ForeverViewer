#include "app/viewer/native_gl_water_multisample.h"
#include "app/viewer/native_gl_water_coordinates.h"
#include "app/viewer/native_main_raster.h"
#include "app/viewer/native_water_resolve_shader.h"

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>

namespace {
void Check(bool value, const char *message) {
    if (!value) throw std::runtime_error(message);
}
GLuint Shader(GLenum stage, const char *source) {
    const auto shader = glCreateShader(stage);
    glShaderSource(shader, 1, &source, nullptr); glCompileShader(shader);
    GLint okay = 0; glGetShaderiv(shader, GL_COMPILE_STATUS, &okay);
    Check(okay, "shader compilation failed");
    return shader;
}
void State(GLint origin, GLint depth, float x, float y, int width, int height) {
    GLint o = 0, d = 0; std::array<float, 4> viewport{};
    glGetIntegerv(GL_CLIP_ORIGIN, &o); glGetIntegerv(GL_CLIP_DEPTH_MODE, &d);
    glGetFloatv(GL_VIEWPORT, viewport.data());
    Check(o == origin && d == depth && viewport == std::array<float,4>{x,y,float(width),float(height)},
            "water raster origin/depth/viewport");
}
}

int main(int argc, char **argv) {
    if (argc != 3) return 2;
    try {
        std::ifstream input(argv[1]); Check(bool(input), "missing resolve fixture");
        std::vector<std::array<unsigned,3>> triples;
        std::string line;
        while (std::getline(input,line)) {
            if (line.empty() || line[0] == '#') continue;
            std::istringstream row(line); std::array<unsigned,3> values{};
            for (auto &value : values) row >> value;
            Check(bool(row) && *std::max_element(values.begin(),values.end()) <= 255, "invalid resolve fixture");
            row >> std::ws; Check(row.eof(), "extra resolve fields"); triples.push_back(values);
        }
        Check(triples.size() == 1410, "native resolve corpus extent");
        std::ifstream input4(argv[2]); Check(bool(input4), "missing four-sample resolve fixture");
        std::vector<std::array<unsigned,5>> quadruples;
        while (std::getline(input4,line)) {
            if (line.empty() || line[0] == '#') continue;
            std::istringstream row(line); std::array<unsigned,5> values{};
            for (auto &value : values) row >> value;
            Check(bool(row) && *std::max_element(values.begin(),values.end()) <= 255, "invalid four-sample fixture");
            row >> std::ws; Check(row.eof(), "extra four-sample fields"); quadruples.push_back(values);
        }
        Check(quadruples.size() == 2114, "native four-sample corpus extent");
        constexpr int width = 64;
        const int height = static_cast<int>((std::max(triples.size(),quadruples.size())+width-1)/width);
        const auto display = eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA,EGL_DEFAULT_DISPLAY,nullptr);
        Check(eglInitialize(display,nullptr,nullptr) && eglBindAPI(EGL_OPENGL_API), "EGL initialization");
        const EGLint attributes[]{EGL_CONTEXT_MAJOR_VERSION,4,EGL_CONTEXT_MINOR_VERSION,5,
                EGL_CONTEXT_OPENGL_PROFILE_MASK,EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT,EGL_NONE};
        const auto context = eglCreateContext(display,EGL_NO_CONFIG_KHR,EGL_NO_CONTEXT,attributes);
        Check(context != EGL_NO_CONTEXT && eglMakeCurrent(display,EGL_NO_SURFACE,EGL_NO_SURFACE,context), "EGL context");
        const auto supported = foreverviewer::NativeWaterSupportedSamples();
        Check(!supported.empty() && supported.front()==0 && std::is_sorted(supported.begin(),supported.end()), "sample capability order");
        std::array<GLuint,2> framebuffers{}, textures{};
        glGenFramebuffers(2,framebuffers.data()); glGenTextures(2,textures.data());
        for (unsigned index=0;index<2;++index) {
            glBindFramebuffer(GL_FRAMEBUFFER,framebuffers[index]); glBindTexture(GL_TEXTURE_2D,textures[index]);
            glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,width,height,0,GL_RGBA,GL_UNSIGNED_BYTE,nullptr);
            glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,textures[index],0);
            Check(glCheckFramebufferStatus(GL_FRAMEBUFFER)==GL_FRAMEBUFFER_COMPLETE, "single-sample target");
        }
        std::vector<unsigned char> pixels(static_cast<std::size_t>(width)*height*16);
        GLuint source=0,vao=0; glGenTextures(1,&source); glBindTexture(GL_TEXTURE_2D,source);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST); glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
        glGenVertexArrays(1,&vao); glBindVertexArray(vao);
        const auto vs=Shader(GL_VERTEX_SHADER,"#version 430 core\nvoid main(){vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);gl_Position=vec4(p*2.0-1.0,0,1);}");
        const auto fs=Shader(GL_FRAGMENT_SHADER,"#version 430 core\nuniform sampler2D source;uniform int offset;out vec4 color;void main(){color=texelFetch(source,ivec2(gl_FragCoord.xy)+ivec2(0,offset),0);}");
        const auto program=glCreateProgram(); glAttachShader(program,vs); glAttachShader(program,fs); glLinkProgram(program);
        GLint linked=0; glGetProgramiv(program,GL_LINK_STATUS,&linked); Check(linked,"program link"); glUseProgram(program);
        const auto compute=Shader(GL_COMPUTE_SHADER,foreverviewer::NativeWaterResolveShader().c_str());
        const auto resolveProgram=glCreateProgram(); glAttachShader(resolveProgram,compute); glLinkProgram(resolveProgram);
        glGetProgramiv(resolveProgram,GL_LINK_STATUS,&linked); Check(linked,"resolve program link");
        glDisable(GL_DITHER); glDisable(GL_DEPTH_TEST); glDisable(GL_CULL_FACE); glDisable(GL_BLEND);
        constexpr std::array<GLenum,6> sampleStates{{GL_MULTISAMPLE,GL_SAMPLE_ALPHA_TO_COVERAGE,
                GL_SAMPLE_ALPHA_TO_ONE,GL_SAMPLE_COVERAGE,GL_SAMPLE_MASK,GL_SAMPLE_SHADING}};
        glViewport(0,0,width,height);
        for (unsigned bits=0;bits<64;++bits) {
            for (unsigned index=0;index<sampleStates.size();++index) {
                if (bits&(1u<<index)) glEnable(sampleStates[index]);
                else glDisable(sampleStates[index]);
            }
            for (bool enabled:{false,true}) {
                {
                    foreverviewer::NativeWaterMultisampleScope scope(enabled);
                    for (unsigned index=0;index<sampleStates.size();++index)
                        Check(bool(glIsEnabled(sampleStates[index]))==(enabled ? index==0 : bool(bits&(1u<<index))),"sample scope entry");
                    State(enabled?GL_UPPER_LEFT:GL_LOWER_LEFT,GL_NEGATIVE_ONE_TO_ONE,0,0,width,height);
                }
                for (unsigned index=0;index<sampleStates.size();++index)
                    Check(bool(glIsEnabled(sampleStates[index]))==bool(bits&(1u<<index)),"sample scope exit");
                State(GL_LOWER_LEFT,GL_NEGATIVE_ONE_TO_ONE,0,0,width,height);
            }
        }
        for (auto capability:sampleStates) glDisable(capability);
        glViewport(0,0,width,height); glDisable(GL_MULTISAMPLE); glEnable(GL_SAMPLE_ALPHA_TO_COVERAGE);
        foreverviewer::NativeWaterMultisampleTarget target, independent;
        unsigned checked=0;
        for (const auto samples:supported) {
            if (samples!=2u && samples!=4u) continue;
            std::vector<std::array<unsigned,5>> cases;
            if (samples==4u) cases=quadruples;
            else for (const auto &triple:triples) cases.push_back({triple[0],triple[1],0,0,triple[2]});
            for (unsigned sample=0;sample<samples;++sample) for (std::size_t i=0;i<cases.size();++i)
                for (unsigned channel=0;channel<4;++channel) pixels[(sample*width*height+i)*4+channel]=cases[i][sample];
            glBindTexture(GL_TEXTURE_2D,source);
            glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,width,height*4,0,GL_RGBA,GL_UNSIGNED_BYTE,pixels.data());
            glBindFramebuffer(GL_FRAMEBUFFER,framebuffers[0]);
            Check(foreverviewer::EnsureNativeWaterMultisampleTarget(target,width,height,samples),"multisample target allocation");
            const auto first=target.framebuffer;
            Check(foreverviewer::EnsureNativeWaterMultisampleTarget(target,width,height,samples) && first==target.framebuffer,"target cache");
            Check(!foreverviewer::EnsureNativeWaterMultisampleTarget(target,0,height,samples) && first==target.framebuffer,"failed resize preserves target");
            Check(!foreverviewer::ResolveNativeWaterMultisampleTarget(target,textures[0],0),"failed resolve must report failure");
            GLint restoredProgram=0; glGetIntegerv(GL_CURRENT_PROGRAM,&restoredProgram);
            Check(GLuint(restoredProgram)==program,"failed resolve program restoration");
            Check(foreverviewer::EnsureNativeWaterMultisampleTarget(independent,4,4,samples) && independent.framebuffer!=target.framebuffer,"independent targets");
            GLint bound=0; glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING,&bound); Check(GLuint(bound)==framebuffers[0],"allocation binding restore");
            {
                foreverviewer::NativeWaterMultisampleScope scope(true);
                State(GL_UPPER_LEFT,GL_NEGATIVE_ONE_TO_ONE,0,0,width,height);
                Check(glIsEnabled(GL_MULTISAMPLE) && !glIsEnabled(GL_SAMPLE_ALPHA_TO_COVERAGE) &&
                        !glIsEnabled(GL_SAMPLE_ALPHA_TO_ONE) && !glIsEnabled(GL_SAMPLE_COVERAGE) &&
                        !glIsEnabled(GL_SAMPLE_MASK) && !glIsEnabled(GL_SAMPLE_SHADING),"native sample state");
                {
                    foreverviewer::NativeMainRasterScope raster(true,width,height,true);
                    State(GL_UPPER_LEFT,GL_ZERO_TO_ONE,.5f,.5f,width,height);
                }
                State(GL_UPPER_LEFT,GL_NEGATIVE_ONE_TO_ONE,0,0,width,height);
                glBindFramebuffer(GL_FRAMEBUFFER,target.framebuffer); glDisable(GL_SCISSOR_TEST);
                glEnable(GL_SAMPLE_MASK);
                for (unsigned sample=0;sample<samples;++sample) {
                    glSampleMaski(0,1u<<sample);
                    glUniform1i(glGetUniformLocation(program,"offset"),static_cast<int>(sample)*height);
                    glDrawArrays(GL_TRIANGLES,0,3);
                }
                glEnable(GL_SCISSOR_TEST); glScissor(0,0,0,0);
                Check(foreverviewer::ResolveNativeWaterMultisampleTarget(target,textures[0],resolveProgram),"native resolve operation");
                glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING,&bound);
                Check(GLuint(bound)==target.framebuffer && glIsEnabled(GL_SCISSOR_TEST),"resolve binding/scissor restoration");
                foreverviewer::CopyNativeWaterTextureRows(framebuffers[0],framebuffers[1],width,height);
                glBindFramebuffer(GL_READ_FRAMEBUFFER,framebuffers[0]);
                std::vector<unsigned char> actual(width*height*4),flipped(actual.size());
                glReadPixels(0,0,width,height,GL_RGBA,GL_UNSIGNED_BYTE,actual.data());
                glBindFramebuffer(GL_READ_FRAMEBUFFER,framebuffers[1]);
                glReadPixels(0,0,width,height,GL_RGBA,GL_UNSIGNED_BYTE,flipped.data());
                unsigned mismatches=0;
                for (std::size_t i=0;i<cases.size();++i) for (unsigned c=0;c<4;++c) {
                    if (c==0 && actual[i*4]!=cases[i][4] && mismatches<24) {
                        std::cerr << samples << "-sample resolve";
                        for (unsigned sample=0;sample<samples;++sample) std::cerr << ' ' << cases[i][sample];
                        std::cerr << " expected " << cases[i][4] << " actual " << unsigned(actual[i*4]) << '\n';
                    }
                    mismatches+=actual[i*4+c]!=cases[i][4];
                    const auto reversed=(height-1-i/width)*width+i%width;
                    Check(flipped[reversed*4+c]==actual[i*4+c],"legacy publication row copy");
                }
                if (mismatches) throw std::runtime_error(std::to_string(samples)+" samples: "+std::to_string(mismatches)+" native resolved byte mismatches");
                glDisable(GL_SAMPLE_MASK); glDisable(GL_SCISSOR_TEST);
            }
            State(GL_LOWER_LEFT,GL_NEGATIVE_ONE_TO_ONE,0,0,width,height);
            Check(!glIsEnabled(GL_MULTISAMPLE) && glIsEnabled(GL_SAMPLE_ALPHA_TO_COVERAGE),"sample state restoration");
            glBindFramebuffer(GL_FRAMEBUFFER,framebuffers[0]);
            Check(foreverviewer::EnsureNativeWaterMultisampleTarget(target,width+1,height+1,samples) && !glIsFramebuffer(first),"resize releases old target");
            Check(foreverviewer::EnsureNativeWaterMultisampleTarget(target,width,height,0) && target.framebuffer==0 && target.samples==0,"single-sample transition");
            ++checked;
        }
        Check(checked>0,"no qualified sample count");
        foreverviewer::ReleaseNativeWaterMultisampleTarget(target); foreverviewer::ReleaseNativeWaterMultisampleTarget(independent);
        glDeleteTextures(2,textures.data()); glDeleteFramebuffers(2,framebuffers.data()); glDeleteTextures(1,&source);
        glDeleteVertexArrays(1,&vao); glUseProgram(0); glDeleteProgram(program); glDeleteShader(vs); glDeleteShader(fs);
        glDeleteProgram(resolveProgram); glDeleteShader(compute);
        Check(glGetError()==GL_NO_ERROR,"GL error");
        eglMakeCurrent(display,EGL_NO_SURFACE,EGL_NO_SURFACE,EGL_NO_CONTEXT); eglDestroyContext(display,context); eglTerminate(display);
        std::cout<<checked<<" sample counts; 1,410 two-sample / 2,114 four-sample native tuples; lifecycle, origin, state and publication passed\n";
    } catch (const std::exception &error) {
        std::cerr<<error.what()<<'\n'; return 1;
    }
}
