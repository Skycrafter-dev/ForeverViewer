#include "app/viewer/authored_shader_geometry.h"
#include "app/viewer/native_unit_vectors.h"
#include "fixtures/native_packed_unit_vector_fixtures.h"

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <set>
#include <stdexcept>

namespace {
using namespace foreverviewer;
using Value = std::array<float, 4>;
void Check(bool value, const char *message) {
    if (!value) throw std::runtime_error(message);
}
std::string Read(const char *path) {
    std::ifstream file(path, std::ios::binary);
    Check(bool(file), "Missing geometry control input");
    return {std::istreambuf_iterator<char>(file), {}};
}
GLuint Program(const std::string &source, const char *output) {
    const auto shader = glCreateShader(GL_VERTEX_SHADER);
    const char *text = source.c_str();
    glShaderSource(shader, 1, &text, nullptr);
    glCompileShader(shader);
    GLint okay = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &okay);
    if (!okay) {
        char log[4096]{}; glGetShaderInfoLog(shader, sizeof(log), nullptr, log);
        throw std::runtime_error(log);
    }
    const auto program = glCreateProgram();
    glAttachShader(program, shader);
    glTransformFeedbackVaryings(program, 1, &output, GL_INTERLEAVED_ATTRIBS);
    glLinkProgram(program);
    glGetProgramiv(program, GL_LINK_STATUS, &okay);
    Check(okay, "Geometry feedback link failed");
    glDeleteShader(shader);
    return program;
}

struct Snapshot {
    GLint array = 0, buffer = 0;
    Snapshot() { glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &array); glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &buffer); }
    void CheckRestored() const {
        Snapshot after;
        Check(array == after.array && buffer == after.buffer, "Geometry scope changed caller state");
    }
};

struct Record {
    unsigned caseId, packed, compression, caps, stream, declaration, order, offset, type, deviceType, usage, index;
    std::size_t source = 0;
    GLsizei stride = 0;
};

Value StoreValue(unsigned type, unsigned second, unsigned char *out) {
    Value result{0, 0, 0, 1};
    if (type <= 3) {
        const Value values = second ? Value{-0.5f, 0.75f, -1, 0.5f} : Value{0.25f, -0.5f, 0.75f, 1};
        std::memcpy(out, values.data(), (type + 1) * sizeof(float));
        std::copy_n(values.begin(), type + 1, result.begin());
    } else if (type == 4 || type == 5) {
        const std::array<unsigned char, 4> bytes = second ? std::array<unsigned char, 4>{255,0,0,255}
                : std::array<unsigned char, 4>{0,0,255,255};
        std::memcpy(out, bytes.data(), bytes.size());
        result = type == 4 ? (second ? Value{0,0,1,1} : Value{1,0,0,1})
                : (second ? Value{255,0,0,255} : Value{0,0,255,255});
    } else if (type == 10) {
        const std::array<std::int16_t, 4> values = second ? std::array<std::int16_t, 4>{32767,0,32767,-32768}
                : std::array<std::int16_t, 4>{0,32767,-32768,32767};
        std::memcpy(out, values.data(), sizeof(values));
        result = second ? Value{1,0,1,-1} : Value{0,1,-1,1};
    } else {
        Check(type == 14, "Unexpected original declaration type");
        const std::uint32_t packed = second ? (511u | (512u << 10)) : ((511u << 10) | (513u << 20));
        std::memcpy(out, &packed, sizeof(packed));
        result = second ? Value{1,-1,0,1} : Value{0,1,-1,1};
    }
    return result;
}

CompiledAuthoredShader Vertex(std::string name, unsigned index, unsigned location, unsigned usedMask) {
    CompiledAuthoredShader shader;
    shader.inputs.push_back({std::move(name), index, location, 15, usedMask, 0});
    return shader;
}

void Declarations(const char *path, GLuint indices) {
    constexpr std::array<const char *, 14> names{"POSITION", "BLENDWEIGHT", "BLENDINDICES", "NORMAL", "PSIZE",
        "TEXCOORD", "TANGENT", "BINORMAL", "TESSFACTOR", "POSITIONT", "COLOR", "FOG", "DEPTH", "SAMPLE"};
    std::ifstream file(path);
    Check(bool(file), "Missing original declarations");
    std::vector<Record> records;
    std::vector<unsigned char> bytes;
    std::vector<Value> expected;
    Record row{};
    while (file >> row.caseId >> std::hex >> row.packed >> std::dec >> row.compression >> row.caps >> row.stream
            >> row.declaration >> row.order >> row.offset >> row.type >> row.deviceType >> row.usage >> row.index) {
        Check(row.declaration < 22 && row.usage < names.size(), "Invalid original declaration fixture");
        row.stride = static_cast<GLsizei>(row.offset + 32);
        row.source = bytes.size() + 8 + row.offset;
        bytes.resize(bytes.size() + 2 * row.stride, 0xcd);
        const auto first = StoreValue(row.deviceType, 0, bytes.data() + row.source);
        const auto second = StoreValue(row.deviceType, 1, bytes.data() + row.source + row.stride);
        expected.push_back(second); expected.push_back(first);
        records.push_back(row);
    }
    Check(file.eof() && records.size() == 54752, "Incomplete original declaration fixture");
    GLuint buffers[2]{};
    glGenBuffers(2, buffers);
    glBindBuffer(GL_ARRAY_BUFFER, buffers[0]);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(bytes.size()), bytes.data(), GL_STATIC_DRAW);
    glBindBuffer(GL_TRANSFORM_FEEDBACK_BUFFER, buffers[1]);
    glBufferData(GL_TRANSFORM_FEEDBACK_BUFFER, static_cast<GLsizeiptr>(expected.size() * sizeof(Value)), nullptr, GL_STREAM_READ);
    std::array<std::array<GLuint, 16>, 2> programs{};
    for (unsigned packed = 0; packed < 2; ++packed) for (unsigned location = 0; location < 16; ++location) {
        const auto source = "#version 330\nlayout(location=" + std::to_string(location) +
                ") in vec4 inputValue; out vec4 result; void main(){gl_Position=vec4(0,0,0,1); result=" +
                (packed ? std::string("vec4(inputValue.xyz,1)") : "inputValue") + ";}";
        programs[packed][location] = Program(source, "result");
    }
    std::set<std::array<unsigned, 2>> coverage;
    for (std::size_t i = 0; i < records.size(); ++i) {
        const auto &record = records[i];
        const unsigned location = (record.declaration * 7 + record.deviceType * 3) % 16;
        const bool packed = record.deviceType == 14;
        auto vertex = Vertex(names[record.usage], record.index, location, packed ? 7 : 15);
        vertex.inputs.push_back({"UnusedUnknown", 0, UINT32_MAX, 15, 0, 0});
        std::string error;
        auto geometry = AuthoredShaderGeometry::Create(vertex, &error);
        Check(bool(geometry), error.c_str());
        const AuthoredVertexStream stream{static_cast<EPlugVDcl>(record.declaration),
                static_cast<EPlugVDclType>(record.deviceType), buffers[0], record.stride, record.source};
        glBindBuffer(GL_ARRAY_BUFFER, buffers[1]);
        const Snapshot before;
        {
            auto scope = geometry->Bind(&stream, 1, indices, &error);
            Check(bool(scope), error.c_str());
            if (coverage.insert({record.declaration, record.deviceType}).second) {
                GLint buffer = 0, stride = 0, enabled = 0; void *offset = nullptr;
                glGetVertexAttribiv(location, GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING, &buffer);
                glGetVertexAttribiv(location, GL_VERTEX_ATTRIB_ARRAY_STRIDE, &stride);
                glGetVertexAttribiv(location, GL_VERTEX_ATTRIB_ARRAY_ENABLED, &enabled);
                glGetVertexAttribPointerv(location, GL_VERTEX_ATTRIB_ARRAY_POINTER, &offset);
                Check(static_cast<GLuint>(buffer) == stream.buffer && stride == stream.stride && enabled &&
                        reinterpret_cast<std::size_t>(offset) == stream.offset, "Native semantic routed to the wrong stream");
            }
            glUseProgram(programs[packed][location]);
            glBindBufferRange(GL_TRANSFORM_FEEDBACK_BUFFER, 0, buffers[1],
                    static_cast<GLintptr>(i * 2 * sizeof(Value)), 2 * sizeof(Value));
            glBeginTransformFeedback(GL_POINTS);
            glDrawElements(GL_POINTS, 2, GL_UNSIGNED_INT, nullptr);
            glEndTransformFeedback();
        }
        before.CheckRestored();
    }
    std::vector<Value> actual(expected.size());
    glGetBufferSubData(GL_TRANSFORM_FEEDBACK_BUFFER, 0,
            static_cast<GLsizeiptr>(actual.size() * sizeof(Value)), actual.data());
    Check(std::memcmp(actual.data(), expected.data(), actual.size() * sizeof(Value)) == 0,
            "Native declaration routing or endpoint conversion differs");
    Check(glGetError() == GL_NO_ERROR, "Declaration feedback GL error");
    std::cout << "native-elements=" << records.size() << " declaration-format-pairs=" << coverage.size()
              << " fetched-words=" << actual.size() * 4 << " different=0\n";
    for (const auto &group : programs) for (auto program : group) glDeleteProgram(program);
    glDeleteBuffers(2, buffers);
}

void Lifetime(GLuint indices) {
    std::string error;
    auto vertex = Vertex("POSITION", 0, 4, 15);
    auto geometry = AuthoredShaderGeometry::Create(vertex, &error);
    Check(bool(geometry), error.c_str());
    GLuint buffer = 0; glGenBuffers(1, &buffer); glBindBuffer(GL_ARRAY_BUFFER, buffer);
    const Value position{0,0,0,1}; glBufferData(GL_ARRAY_BUFFER, sizeof(position), position.data(), GL_STATIC_DRAW);
    const AuthoredVertexStream stream{EPlugVDcl_Position, EPlugVDclType_Float4, buffer, sizeof(Value), 0};
    glBindBuffer(GL_ARRAY_BUFFER, indices);
    const Snapshot initial;
    Check(!geometry->Bind(nullptr, 1, indices, &error), "Null stream array accepted"); initial.CheckRestored();
    auto missing = stream; missing.buffer = 0;
    Check(!geometry->Bind(&missing, 1, indices, &error), "Missing stream accepted"); initial.CheckRestored();
    auto unsupported = stream; unsupported.type = EPlugVDclType_Unused;
    Check(!geometry->Bind(&unsupported, 1, indices, &error), "Unsupported format accepted"); initial.CheckRestored();
    unsupported.type = EPlugVDclType_Dec3N;
    Check(!geometry->Bind(&unsupported, 1, indices, &error), "Unqualified packed W consumption accepted"); initial.CheckRestored();
    const std::array<AuthoredVertexStream, 2> duplicate{stream, stream};
    Check(!geometry->Bind(duplicate.data(), duplicate.size(), indices, &error), "Ambiguous streams accepted"); initial.CheckRestored();
    auto scope = geometry->Bind(&stream, 1, indices, &error);
    Check(bool(scope), error.c_str());
    const Snapshot active;
    Check(!geometry->Bind(&stream, 1, indices, &error), "Reentrant geometry scope accepted"); active.CheckRestored();
    auto nestedGeometry = AuthoredShaderGeometry::Create(vertex, &error);
    { auto nested = nestedGeometry->Bind(&stream, 1, indices, &error); Check(bool(nested), error.c_str()); }
    active.CheckRestored();
    geometry.reset(); Check(glIsVertexArray(static_cast<GLuint>(active.array)), "Active scope lost its VAO");
    scope.reset(); initial.CheckRestored();
    Check(!glIsVertexArray(static_cast<GLuint>(active.array)), "Geometry scope leaked its VAO");
    vertex.inputs.push_back(vertex.inputs.front());
    Check(!AuthoredShaderGeometry::Create(vertex, &error), "Conflicting attribute locations accepted"); initial.CheckRestored();
    vertex.inputs.resize(1); vertex.inputs[0].name = "Unknown";
    Check(!AuthoredShaderGeometry::Create(vertex, &error), "Unknown used semantic accepted"); initial.CheckRestored();
    vertex.inputs[0].name = "POSITION"; vertex.stage = AuthoredShaderStage::Pixel;
    Check(!AuthoredShaderGeometry::Create(vertex, &error), "Pixel geometry accepted"); initial.CheckRestored();
    glDeleteBuffers(1, &buffer);
}

void PackedNormals(const std::string &reference) {
    for (const auto &fixture : NativePackedUnitVectorFixtures) {
        std::array<float, 3> normal{};
        std::memcpy(normal.data(), fixture.data(), sizeof(normal));
        Check(NativePackUnitVector(normal) == fixture[3], "Packed normal producer differs from original");
    }
    const auto program = Program(reference, "fv_varying_8");
    GLuint vao = 0, buffers[4]{};
    glGenVertexArrays(1, &vao); glBindVertexArray(vao);
    glGenBuffers(4, buffers);
    glBindBuffer(GL_ARRAY_BUFFER, buffers[0]);
    glBufferData(GL_ARRAY_BUFFER, sizeof(NativePackedUnitVectorFixtures), NativePackedUnitVectorFixtures.data(), GL_STATIC_DRAW);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, buffers[1]);
    std::array<unsigned, NativePackedUnitVectorFixtures.size()> indices{};
    for (unsigned i = 0; i < indices.size(); ++i) indices[i] = i;
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(indices), indices.data(), GL_STATIC_DRAW);
    glBindBuffer(GL_TRANSFORM_FEEDBACK_BUFFER, buffers[2]);
    glBufferData(GL_TRANSFORM_FEEDBACK_BUFFER, indices.size() * sizeof(Value), nullptr, GL_STREAM_READ);
    glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, buffers[2]);
    glBindBuffer(GL_UNIFORM_BUFFER, buffers[3]);
    const std::array<Value, 6> rows{{{1,0,0,0},{0,1,0,0},{0,0,1,0},{0,0,0,1},{0,0,0,0},{0,0,0,0}}};
    glBufferData(GL_UNIFORM_BUFFER, sizeof(rows), rows.data(), GL_STATIC_DRAW);
    glBindBufferBase(GL_UNIFORM_BUFFER, 0, buffers[3]);
    const auto block = glGetUniformBlockIndex(program, "fv_vs_constants0");
    if (block != GL_INVALID_INDEX) glUniformBlockBinding(program, block, 0);
    glUseProgram(program);
    glVertexAttrib4f(0, 0, 0, 0, 1); glVertexAttrib4f(2, 0, 0, 0, 1);
    auto vertex = Vertex("NORMAL", 0, 1, 7);
    std::string error;
    auto geometry = AuthoredShaderGeometry::Create(vertex, &error);
    Check(bool(geometry), error.c_str());
    std::vector<Value> expected(indices.size()), actual(indices.size());
    std::size_t oldDifferent = 0;
    for (unsigned path = 0; path < 3; ++path) {
        std::unique_ptr<AuthoredGeometryScope> scope;
        if (path == 0) {
            glBindVertexArray(vao); glBindBuffer(GL_ARRAY_BUFFER, buffers[0]);
            glEnableVertexAttribArray(1);
            glVertexAttribPointer(1, 4, GL_INT_2_10_10_10_REV, GL_TRUE, 16, reinterpret_cast<void *>(12));
        } else {
            const AuthoredVertexStream stream{EPlugVDcl_Normal, path == 1 ? EPlugVDclType_Dec3N : EPlugVDclType_Float3,
                    buffers[0], 16, path == 1 ? 12u : 0u};
            scope = geometry->Bind(&stream, 1, buffers[1], &error);
            Check(bool(scope), error.c_str());
        }
        glBeginTransformFeedback(GL_POINTS);
        glDrawElements(GL_POINTS, static_cast<GLsizei>(indices.size()), GL_UNSIGNED_INT, nullptr);
        glEndTransformFeedback();
        auto &output = path == 0 ? expected : actual;
        glGetBufferSubData(GL_TRANSFORM_FEEDBACK_BUFFER, 0, output.size() * sizeof(Value), output.data());
        if (path == 1) Check(std::memcmp(actual.data(), expected.data(), actual.size() * sizeof(Value)) == 0,
                "Authored packed normals differ from original declaration input");
        if (path == 2) for (std::size_t i = 0; i < actual.size(); ++i) for (unsigned c = 0; c < 4; ++c)
            oldDifferent += std::memcmp(&actual[i][c], &expected[i][c], sizeof(float)) != 0;
    }
    Check(oldDifferent != 0 && glGetError() == GL_NO_ERROR, "Packed normal control did not discriminate");
    std::cout << "normal-output-words=" << actual.size() * 4 << " old-different=" << oldDifferent << " different=0\n";
    glBindVertexArray(0); glDeleteVertexArrays(1, &vao); glDeleteBuffers(4, buffers); glDeleteProgram(program);
}
} // namespace

int main(int argc, char **argv) {
    EGLDisplay display = EGL_NO_DISPLAY; EGLContext context = EGL_NO_CONTEXT;
    int result = 0;
    try {
        Check(argc == 3 || argc == 4, "Expected declarations, renderer and optional original vertex shader");
        const auto renderer = Read(argv[2]);
        Check(renderer.find("draw.packedNormal = nativeUnitVectorCompression;") != std::string::npos &&
                renderer.find("draw.normal = {mesh.nativeUnitVectorBuffer, sizeof(GpuNativeUnitVectors),") != std::string::npos,
                "Authored draw lost its native packed-normal source");
        display = eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
        Check(eglInitialize(display, nullptr, nullptr) && eglBindAPI(EGL_OPENGL_API), "EGL initialization failed");
        const EGLint attributes[]{EGL_CONTEXT_MAJOR_VERSION,3,EGL_CONTEXT_MINOR_VERSION,3,
            EGL_CONTEXT_OPENGL_PROFILE_MASK,EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT,EGL_NONE};
        context = eglCreateContext(display, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, attributes);
        Check(context != EGL_NO_CONTEXT && eglMakeCurrent(display,EGL_NO_SURFACE,EGL_NO_SURFACE,context), "EGL context failed");
        std::cout << "GL renderer=" << glGetString(GL_RENDERER) << '\n';
        GLuint framebuffer = 0, color = 0, vao = 0, indices = 0;
        glGenFramebuffers(1, &framebuffer); glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
        glGenRenderbuffers(1, &color); glBindRenderbuffer(GL_RENDERBUFFER, color);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, 1, 1);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, color);
        Check(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE, "Incomplete feedback target");
        glGenVertexArrays(1, &vao); glBindVertexArray(vao);
        glGenBuffers(1, &indices); glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, indices);
        const unsigned order[]{1,0}; glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(order), order, GL_STATIC_DRAW);
        glEnable(GL_RASTERIZER_DISCARD);
        Declarations(argv[1], indices);
        Lifetime(indices);
        const char *control = R"glsl(#version 330
layout(location=1) in vec4 normal;
out vec4 fv_varying_8;
void main(){gl_Position=vec4(0,0,0,1);fv_varying_8=clamp(normal.xyzz,0,1);}
)glsl";
        PackedNormals(argc == 4 ? Read(argv[3]) : control);
        glDeleteBuffers(1, &indices); glDeleteVertexArrays(1, &vao);
        glDeleteRenderbuffers(1, &color); glDeleteFramebuffers(1, &framebuffer);
    } catch (const std::exception &failure) {
        std::cerr << failure.what() << '\n'; result = 1;
    }
    if (context != EGL_NO_CONTEXT) {
        eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        eglDestroyContext(display, context);
    }
    if (display != EGL_NO_DISPLAY) eglTerminate(display);
    return result;
}
