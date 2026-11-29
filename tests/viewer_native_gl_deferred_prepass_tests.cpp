#include "app/viewer/native_gl_deferred_prepass.h"
#include "app/viewer/native_gl_deferred_mesh.h"
#include "app/viewer/native_media_deferred_mesh.h"
#include "app/viewer/native_gl_render_target_stack.h"
#include "fixtures/native_deferred_consumer_fixtures.h"

#include <EGL/egl.h>
#include <EGL/eglext.h>

#include <array>
#include <cstring>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
using namespace foreverviewer;
void Check(bool value, const char *message) { if (!value) throw std::runtime_error(message); }
GLuint Texture(GLint internal, GLenum format, GLenum type, int width, int height, const void *data = nullptr) {
    GLuint texture = 0; glGenTextures(1, &texture); glBindTexture(GL_TEXTURE_2D, texture);
    glTexImage2D(GL_TEXTURE_2D, 0, internal, width, height, 0, format, type, data);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    return texture;
}
std::array<std::uint32_t, 16> Read(GLenum format, GLenum type) {
    std::array<std::uint32_t, 16> pixels{};
    glReadPixels(0, 0, 4, 4, format, type, pixels.data());
    return pixels;
}
std::uint32_t Bits(float value) { std::uint32_t bits; std::memcpy(&bits, &value, sizeof(bits)); return bits; }

unsigned VerifyMeshOwnership() {
    using forevervalidator::experimental::PhysicsSandboxRenderMesh;
    PhysicsSandboxRenderMesh source;
    source.vertices.resize(6); source.hasUv0 = true; source.indices = {0, 1, 2, 3, 4, 5};
    const std::array<std::uint32_t, 5> words{0x80000000u, 1u, 0x7fc12345u, 0xbf800000u, 0x3f800001u};
    std::array<float, 5> values{}; std::memcpy(values.data(), words.data(), sizeof words);
    source.vertices[0].position = {values[0], values[1], values[2]};
    source.vertices[0].uv0 = {values[3], values[4]};
    GLuint vao = 0, vertexBuffer = 0, indexBuffer = 0;
    GLint before = 0; glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &before);
    unsigned cases = 0;
    {
        NativeGlDeferredMesh mesh(source);
        const auto whole = mesh.Geometry(0, 6, 0, true);
        vao = whole.vertexArray;
        GLint value = 0; glGetVertexArrayIndexediv(vao, 0, GL_VERTEX_BINDING_BUFFER, &value); vertexBuffer = value;
        glGetVertexArrayiv(vao, GL_ELEMENT_ARRAY_BUFFER_BINDING, &value); indexBuffer = value;
        std::array<std::uint32_t, 5> actual{};
        glGetNamedBufferSubData(vertexBuffer, 0, sizeof actual, actual.data());
        Check(actual == words, "Authored position/UV bits changed during upload");
        std::array<std::uint32_t, 6> indices{};
        glGetNamedBufferSubData(indexBuffer, 0, sizeof indices, indices.data());
        Check(indices == std::array<std::uint32_t, 6>{0, 1, 2, 3, 4, 5}, "Authored index order changed");
        source.vertices.clear(); source.indices.clear();
        const auto subset = mesh.Geometry(3, 3, -3, true);
        Check(subset.vertexArray == vao && subset.indexType == GL_UNSIGNED_INT && subset.primitive == GL_TRIANGLES &&
            subset.count == 3 && subset.offset == 12u && subset.baseVertex == -3, "Owned subset/base vertex changed");
        Check(mesh.Geometry(0, 3, 3).baseVertex == 3 && !mesh.Geometry(6, 0).count,
            "Valid shifted or empty authored range rejected");
        const auto split = mesh.Geometry(NativeVisualDrawRange{3, 3, 3, 3}, true);
        Check(split.offset == 12u && split.count == 3 && split.baseVertex == 0,
            "Prepared split range changed indexed submission");
        for (const auto &range : std::array<NativeVisualDrawRange, 5>{{
                {3,3,4,2}, {3,3,3,2}, {0,3,0,0}, {0,3,UINT32_MAX,1}, {0,3,0,UINT32_MAX}}}) {
            bool rejected = false;
            try { mesh.Geometry(range); } catch (const std::invalid_argument &) { rejected = true; }
            Check(rejected, "Prepared mesh accepted inconsistent vertex bounds"); ++cases;
        }
        for (const auto &range : std::array<std::array<std::int64_t, 3>, 8>{{
                {7,0,0}, {3,4,0}, {1,3,0}, {0,2,0}, {0,3,-1}, {3,3,1},
                {0,3,INT32_MIN}, {0,3,INT32_MAX}}}) {
            bool rejected = false;
            try { mesh.Geometry(range[0], range[1], range[2]); }
            catch (const std::invalid_argument &) { rejected = true; }
            Check(rejected, "Invalid owned mesh range accepted"); ++cases;
        }
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &value);
        Check(value == before && glGetError() == GL_NO_ERROR, "Owned mesh changed caller bindings or GL error state");
    }
    Check(!glIsVertexArray(vao) && !glIsBuffer(vertexBuffer) && !glIsBuffer(indexBuffer), "Owned mesh resources leaked");
    source.vertices.resize(3); source.indices = {0, 1, 2}; source.hasUv0 = false;
    {
        NativeGlDeferredMesh mesh(source);
        Check(mesh.Geometry(0, 3).count == 3, "Opaque mesh incorrectly requires UVs");
        bool rejected = false;
        try { mesh.Geometry(0, 3, 0, true); } catch (const std::invalid_argument &) { rejected = true; }
        Check(rejected, "Alpha mesh accepted missing authored UVs"); ++cases;
    }
    for (unsigned invalid = 0; invalid < 5; ++invalid) {
        auto mesh = source;
        if (invalid == 0) mesh.sprite = true;
        if (invalid == 1) mesh.vertices.clear();
        if (invalid == 2) mesh.indices.clear();
        if (invalid == 3) mesh.indices.push_back(0);
        if (invalid == 4) mesh.indices[0] = UINT32_MAX;
        bool rejected = false;
        try { NativeGlDeferredMesh owned(mesh); } catch (const std::invalid_argument &) { rejected = true; }
        Check(rejected, "Unsupported authored mesh accepted"); ++cases;
    }
    Check(glGetError() == GL_NO_ERROR, "Owned mesh validation caused GL errors");
    return cases;
}

unsigned VerifyMediaMeshOwnership() {
    CGameCtnMediaTriangles::Visual visual;
    visual.visible = true;
    visual.vertices.resize(3); visual.indices = {2, 0, 1};
    const std::array<std::uint32_t, 9> words{
        0x80000000u, 1u, 0x3f800001u, 0x7fc12345u, 0xbf800000u, 0x00800000u,
        0xff800000u, 0x7f800000u, 0u};
    for (std::size_t i = 0; i < visual.vertices.size(); ++i)
        std::memcpy(&visual.vertices[i].position, words.data() + i * 3u, 12u);
    auto source = BuildNativeMediaDeferredMesh(visual);
    Check(source && !source->hasUv0 && source->indices == std::vector<std::uint32_t>{2, 0, 1},
        "Media geometry fabricated UVs or changed index order");
    NativeGlDeferredMesh owned(*source);
    visual.vertices.clear(); visual.indices.clear(); source.reset();
    const auto geometry = owned.Geometry(0, 3);
    GLint buffer = 0;
    glGetVertexArrayIndexediv(geometry.vertexArray, 0, GL_VERTEX_BINDING_BUFFER, &buffer);
    std::array<std::uint32_t, 15> vertices{};
    glGetNamedBufferSubData(buffer, 0, sizeof vertices, vertices.data());
    for (std::size_t i = 0; i < words.size(); ++i)
        Check(vertices[(i / 3u) * 5u + i % 3u] == words[i], "Media POSITION0 words changed");
    glGetVertexArrayiv(geometry.vertexArray, GL_ELEMENT_ARRAY_BUFFER_BINDING, &buffer);
    std::array<std::uint32_t, 3> indices{};
    glGetNamedBufferSubData(buffer, 0, sizeof indices, indices.data());
    Check(indices == std::array<std::uint32_t, 3>{2, 0, 1}, "Owned media indices changed");
    bool rejected = false;
    try { owned.Geometry(0, 3, 0, true); } catch (const std::invalid_argument &) { rejected = true; }
    Check(rejected, "Media mesh accepted fabricated alpha UVs");
    visual.vertices.resize(3); visual.indices = {0, 1, 2};
    for (unsigned invalid = 0; invalid < 5; ++invalid) {
        auto bad = visual;
        if (invalid == 0) bad.visible = false;
        if (invalid == 1) bad.vertices.clear();
        if (invalid == 2) bad.indices.clear();
        if (invalid == 3) bad.indices.push_back(0);
        if (invalid == 4) bad.indices[0] = 3;
        Check(!BuildNativeMediaDeferredMesh(bad), "Invalid media geometry accepted");
    }
    visual.vertices.resize(65536); visual.indices = {65535, 1, 0};
    Check(bool(BuildNativeMediaDeferredMesh(visual)), "Valid 16-bit media vertex capacity rejected");
    Check(glGetError() == GL_NO_ERROR, "Media mesh ownership caused a GL error");
    return 7;
}

unsigned VerifyPlugSamplers(GLuint sampler) {
    unsigned cases = 0;
    // The pinned driver's 4.8/6.8 packing rounds ties away from zero.
    const std::array<std::array<float, 3>, 10> lodCases{{
        {0.0f, 0.0f, 0.0f}, {-0.0f, 0.0f, 0.0f}, {1.0f / 512.0f, 1.0f / 256.0f, 1.0f / 256.0f},
        {-1.0f / 512.0f, -1.0f / 256.0f, 0.0f}, {1.0f / 1024.0f, 0.0f, 0.0f},
        {16.0f, 16.0f, 4095.0f / 256.0f}, {32.0f, 8191.0f / 256.0f, 4095.0f / 256.0f},
        {-33.0f, -32.0f, 0.0f}, {std::numeric_limits<float>::infinity(), 8191.0f / 256.0f, 4095.0f / 256.0f},
        {std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f}
    }};
    for (const auto &lod : lodCases)
        Check(Bits(NativeGlPlugSamplerFixedLod(lod[0], true)) == Bits(lod[1]) &&
            Bits(NativeGlPlugSamplerFixedLod(lod[0], false)) == Bits(lod[2]), "Device fixed-LOD packing changed");
    const auto integer = [sampler](GLenum name) { GLint value = 0; glGetSamplerParameteriv(sampler, name, &value); return value; };
    const auto real = [sampler](GLenum name) { GLfloat value = 0; glGetSamplerParameterfv(sampler, name, &value); return value; };
    constexpr GLenum addresses[]{GL_REPEAT, GL_MIRRORED_REPEAT, GL_CLAMP_TO_EDGE, GL_CLAMP_TO_BORDER};
    constexpr GLenum filters[3][2]{{GL_NEAREST, GL_LINEAR}, {GL_NEAREST_MIPMAP_NEAREST, GL_LINEAR_MIPMAP_NEAREST},
                                  {GL_NEAREST_MIPMAP_LINEAR, GL_LINEAR_MIPMAP_LINEAR}};
    const bool anisotropy = epoxy_has_gl_extension("GL_EXT_texture_filter_anisotropic");
    for (unsigned mag = 1; mag <= 3; ++mag) for (unsigned min = 1; min <= 3; ++min)
    for (unsigned mip = 0; mip <= 2; ++mip) for (bool multiple : {false, true})
    for (unsigned address = 1; address <= 4; ++address) {
        NativePlugSamplerState state;
        state.address = {address, 5u - address, address}; state.borderColor = 0x7f812345u;
        state.magnification = mag; state.minification = min; state.mip = mip;
        state.minimumMipLevel = 3; state.maximumAnisotropy = anisotropy ? 2u : 1u; state.lodBias = -1.5f;
        glSamplerParameteri(sampler, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
        ConfigureNativeGlPlugSampler(sampler, state, multiple);
        Check(integer(GL_TEXTURE_WRAP_S) == GLint(addresses[address - 1]) &&
            integer(GL_TEXTURE_WRAP_T) == GLint(addresses[4 - address]) &&
            integer(GL_TEXTURE_WRAP_R) == GLint(addresses[address - 1]), "Plug addressing changed");
        Check(integer(GL_TEXTURE_MIN_FILTER) == GLint(filters[mip][min != 1]) &&
            integer(GL_TEXTURE_MAG_FILTER) == (mag == 1 ? GL_NEAREST : GL_LINEAR), "Plug filter mapping changed");
        Check(integer(GL_TEXTURE_COMPARE_MODE) == GL_NONE && real(GL_TEXTURE_MIN_LOD) == (mip ? 3 : 0) &&
            real(GL_TEXTURE_MAX_LOD) == (mip ? 4095.0f / 256.0f : 0) && real(GL_TEXTURE_LOD_BIAS) == (mip ? -1.5f : 0.0f),
            "Plug mip/filter inherited state changed");
        if (anisotropy) Check(real(GL_TEXTURE_MAX_ANISOTROPY_EXT) == (mip && min == 3 && multiple ? 2.0f : 1.0f),
            "Anisotropy leaked into a point, non-mip or one-level sampler");
        std::array<GLfloat, 4> border{}; glGetSamplerParameterfv(sampler, GL_TEXTURE_BORDER_COLOR, border.data());
        Check(border == std::array<GLfloat, 4>{129.0f / 255.0f, 35.0f / 255.0f, 69.0f / 255.0f, 127.0f / 255.0f},
            "Inherited plug border color changed");
        Check(glGetError() == GL_NO_ERROR, "Plug sampler GL error"); ++cases;
    }
    for (unsigned field = 0; field < 7; ++field) {
        NativePlugSamplerState invalid;
        if (field == 0) invalid.address[2] = 5;
        if (field == 1) invalid.magnification = 0;
        if (field == 2) invalid.minification = 4;
        if (field == 3) invalid.mip = 3;
        if (field == 4) invalid.srgbTexture = 1;
        if (field == 5) invalid.elementIndex = 1;
        if (field == 6) invalid.displacementMapOffset = 1;
        const auto before = integer(GL_TEXTURE_WRAP_S);
        bool rejected = false;
        try { ConfigureNativeGlPlugSampler(sampler, invalid, true); } catch (const std::invalid_argument &) { rejected = true; }
        Check(rejected && integer(GL_TEXTURE_WRAP_S) == before, "Unsupported plug sampler changed GL state");
    }
    return cases;
}

unsigned Verify() {
    const auto meshCases = VerifyMeshOwnership() + VerifyMediaMeshOwnership();
    const NativeFrustumMath::Values frustum{0, 0, 0, 0, 0, 1};
    const float threshold = BuildNativeDeferredPrepassPixelConstants(false, true, false, frustum, 128).registers[1][0];
    const std::array<float, 16> alphaPixels{0, 0, 0, 0, 0, 0, 0, threshold,
        0, 0, 0, 0.5037573575973511f, 0, 0, 0, 1};
    const GLuint base = Texture(GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, 4, 4);
    const GLuint depth = Texture(GL_DEPTH32F_STENCIL8, GL_DEPTH_STENCIL, GL_FLOAT_32_UNSIGNED_INT_24_8_REV, 4, 4);
    const GLuint linear = Texture(GL_R32F, GL_RED, GL_FLOAT, 4, 4);
    const GLuint normal = Texture(GL_RGB10_A2, GL_RGBA, GL_UNSIGNED_INT_2_10_10_10_REV, 4, 4);
    const GLuint alpha = Texture(GL_RGBA32F, GL_RGBA, GL_FLOAT, 4, 1, alphaPixels.data());
    // The sampler object, not these texture defaults, must control alpha.
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    GLuint framebuffer = 0; glGenFramebuffers(1, &framebuffer); glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, base, 0);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D, depth, 0);
    GLuint vao = 0, vbo = 0, ibo = 0, sampler = 0;
    glGenVertexArrays(1, &vao); glBindVertexArray(vao);
    glGenBuffers(1, &vbo); glBindBuffer(GL_ARRAY_BUFFER, vbo);
    // Both indexed and non-indexed paths select vertices 1, 2 and 3.
    const std::array<float, 30> vertices{-10, -10, 0.9f, 0, 0,
        -2, -2, 0.25f, -0.5f, -0.5f, 4, -2, 0.25f, 2.5f, -0.5f, -2, 4, 0.25f, -0.5f, 2.5f,
        50, 50, 0.9f, 0, 0, 60, 50, 0.9f, 0, 0};
    glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices.data(), GL_STATIC_DRAW);
    glEnableVertexAttribArray(0); glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 20, nullptr);
    glEnableVertexAttribArray(1); glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 20, reinterpret_cast<void *>(12));
    glGenBuffers(1, &ibo); glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ibo);
    const std::array<std::uint16_t, 4> indices{65535, 3, 4, 5};
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(indices), indices.data(), GL_STATIC_DRAW);
    glGenSamplers(1, &sampler);
    const auto samplerCases = VerifyPlugSamplers(sampler);
    glSamplerParameteri(sampler, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glSamplerParameteri(sampler, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glSamplerParameteri(sampler, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glSamplerParameteri(sampler, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    unsigned cases = 0;
    {
        NativeGlRenderTargetStack targets({{75, GL_DEPTH32F_STENCIL8, GL_DEPTH_STENCIL,
            GL_FLOAT_32_UNSIGNED_INT_24_8_REV, GL_DEPTH_STENCIL_ATTACHMENT}});
        const auto baseId = targets.RegisterSurface(base, 21, 4, GL_COLOR_ATTACHMENT0);
        const auto depthId = targets.RegisterSurface(depth, 75, 4, GL_DEPTH_STENCIL_ATTACHMENT);
        const auto linearId = targets.RegisterSurface(linear, 114, 4, GL_COLOR_ATTACHMENT0);
        const auto normalId = targets.RegisterSurface(normal, 35, 4, GL_COLOR_ATTACHMENT0);
        targets.Seed(baseId, depthId, framebuffer);
        NativeGlDeferredPrepass backend(NativeDeferredPrepassCameraArithmetic::FusedYXZ);
        NativeGlDeferredPrepass nativeExportBackend(NativeDeferredPrepassCameraArithmetic::FusedYXZ,
            NativeDeferredPrepassNormalExport::FusedRgBiasRtzHalf);
        forevervalidator::experimental::PhysicsSandboxRenderMesh sceneMesh;
        sceneMesh.hasUv0 = true; sceneMesh.vertices.resize(6); sceneMesh.indices = {0, 1, 2, 3, 4, 5};
        for (std::size_t i = 0; i < sceneMesh.vertices.size(); ++i) {
            sceneMesh.vertices[i].position = {vertices[5*i], vertices[5*i+1], vertices[5*i+2]};
            sceneMesh.vertices[i].uv0 = {vertices[5*i+3], vertices[5*i+4]};
        }
        NativeGlDeferredMesh ownedMesh(sceneMesh);
        for (bool nativeExport : {false, true}) for (unsigned geometryMode : {0u, 1u, 2u}) for (bool clipped : {false, true})
        for (bool write : {false, true}) for (bool colorEnabled : {false, true})
        for (auto consumer : {NativeDeferredPrepassShader::Basic, NativeDeferredPrepassShader::Opaque,
                              NativeDeferredPrepassShader::OutputAlpha}) {
            const bool alphaTest = consumer == NativeDeferredPrepassShader::OutputAlpha;
            Check(NativeGlDeferredPrepass::Supported(alphaTest), "Prepared prepass capabilities unavailable");
            const bool indexed = geometryMode != 0u;
            NativeGlDeferredPrepassGeometry geometry{vao, GL_TRIANGLES, 3,
                indexed ? GLenum(GL_UNSIGNED_SHORT) : 0u, indexed ? 2u : 1u, indexed ? -2 : 0};
            if (geometryMode == 2u) geometry = ownedMesh.Geometry(3, 3, -2, alphaTest);
            NativeGlDeferredPrepassRaster raster;
            // Keep sample centers strictly inside the clipped edges. The
            // native half-pixel viewport is covered by full-capture tests.
            raster.viewport = {0.25f, 0.25f, 4.0f, 4.0f}; raster.cullFace = 0;
            raster.scissor = clipped ? std::array<GLint, 4>{1, 1, 2, 2} : std::array<GLint, 4>{0, 0, 4, 4};
            raster.depthWrite = write;
            raster.colorMask = colorEnabled ? 15u : 0u;
            Check(targets.Push(), "Cannot push prepass targets");
            std::uint32_t flags = 1;
            Check(targets.Set(linearId, true, &flags) && flags == 1, "Depth sharing changed");
            glDisable(GL_SCISSOR_TEST);
            Check(targets.Clear(7, 0xffffffffu, 0.75f, 73), "Cannot initialize prepass");
            for (bool normals : {false, true}) {
                if (normals) {
                    Check(targets.Set(normalId, true, &flags) && flags == 1, "Normal stage detached shared depth");
                    Check(targets.Clear(flags, 0x007f7f00u), "Cannot clear normals");
                }
                NativeDeferredPrepassScenePass pass;
                pass.view = {{1,0,0,0,1,0,0,0,1,0,0,0}};
                pass.activeProjection = {{1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1}};
                pass.frustum = frustum;
                // Collection, not a stale resource flag, selects alpha output.
                NativeGlDeferredPrepassResources resources{normals, !alphaTest, 128, alpha, sampler};
                NativePlugSamplerBinding binding;
                binding.flags = 0x50u; // Clamp U/V; request the first supported filter.
                binding.width = 4; binding.capabilities.magnification[0] = 1;
                binding.capabilities.minification[0] = 1;
                resources.plugSampler = binding;
                glSamplerParameteri(sampler, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
                glSamplerParameteri(sampler, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
                NativeDeferredPrepassRecord record;
                record.preparedRequirementFlags = consumer == NativeDeferredPrepassShader::Basic ? 0x40000u
                    : alphaTest ? 0x80u : 0u;
                record.finalRequirementFlags = 0x10000400u | (write ? 0x20000000u : 0u);
                auto queues = BuildNativeDeferredPrepassQueues({record});
                NativeRenderRadixSort sort;
                const auto draws = BuildNativeDeferredPrepassDraws({record}, queues, sort);
                Check(draws.size() == 1 && draws[0].shader == consumer, "Collected prepass selection changed");
                auto passRaster = raster;
                if (consumer == NativeDeferredPrepassShader::Basic) {
                    passRaster.depthFunction = GL_NEVER; passRaster.depthWrite = !write;
                } else passRaster.cullFace = GL_FRONT_AND_BACK;
                glEnable(GL_RASTERIZER_DISCARD); glEnable(GL_DEPTH_CLAMP); glEnable(GL_BLEND);
                glEnable(GL_COLOR_LOGIC_OP); glLogicOp(GL_CLEAR); glEnable(GL_STENCIL_TEST); glStencilFunc(GL_NEVER, 0, 255);
                glEnable(GL_SAMPLE_MASK); glSampleMaski(0, 0); glEnable(GL_SAMPLE_COVERAGE); glSampleCoverage(0.0f, GL_FALSE);
                glEnable(GL_SAMPLE_ALPHA_TO_COVERAGE); glEnable(GL_SAMPLE_ALPHA_TO_ONE);
                glEnable(GL_PRIMITIVE_RESTART); glEnable(GL_PRIMITIVE_RESTART_FIXED_INDEX);
                glEnable(GL_CULL_FACE); glCullFace(GL_FRONT_AND_BACK); glDepthFunc(GL_NEVER);
                glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE); glPolygonMode(GL_FRONT_AND_BACK, GL_LINE);
                glProvokingVertex(GL_LAST_VERTEX_CONVENTION);
                glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, 0); glBindSampler(0, 0);
                glActiveTexture(GL_TEXTURE3);
                Check((nativeExport ? nativeExportBackend : backend).DrawCollected(draws[0], geometry, {}, pass, resources, passRaster),
                    "Prepared prepass rejected an identity packed scene location");
                Check(glGetError() == GL_NO_ERROR, "Prepared prepass draw GL error");
                GLint provoking = 0; glGetIntegerv(GL_PROVOKING_VERTEX, &provoking);
                Check(provoking == GL_FIRST_VERTEX_CONVENTION, "Native provoking vertex was not bound");
                std::array<float, 4> viewport{}; glGetFloatv(GL_VIEWPORT, viewport.data());
                Check(viewport == raster.viewport, "Fractional viewport was truncated");
                const auto color = Read(normals ? GL_RGBA : GL_RED, normals ? GL_UNSIGNED_INT_2_10_10_10_REV : GL_FLOAT);
                const auto depthPixels = Read(GL_DEPTH_COMPONENT, GL_FLOAT);
                for (int y = 0; y < 4; ++y) for (int x = 0; x < 4; ++x) {
                    const bool covered = (!clipped || (x >= 1 && x < 3 && y >= 1 && y < 3)) && (!alphaTest || x != 0);
                    // Upper-left raster coordinates give this triangle a -Z
                    // camera-space derivative cross, encoded as (0.5,0.5,1,1).
                    const std::uint32_t expected = normals ? (covered && colorEnabled ? 0xfff80200u : 0x0007f5fdu)
                        : Bits(covered && colorEnabled ? 0.25f : 1.0f);
                    if (color[y * 4 + x] != expected) {
                        std::cerr << "indexed=" << indexed << " clipped=" << clipped << " write=" << write
                            << " alpha=" << alphaTest << " normals=" << normals << " at " << x << ',' << y
                            << " actual=" << std::hex << color[y * 4 + x] << " expected=" << expected << std::dec << '\n';
                        throw std::runtime_error("Prepared prepass color or helper-lane behavior changed");
                    }
                    Check(depthPixels[y * 4 + x] == Bits(covered && write ? 0.25f : 0.75f), "Shared depth/write state changed");
                }
                Check(glGetError() == GL_NO_ERROR, "Prepared prepass GL error");
                ++cases;
            }
            targets.Pop();
            Check(targets.State().targets.size() == 1 && targets.State().targets.front().depthStencil == depthId,
                "Prepass target stack not restored");
        }
        for (const auto &fixture : NativeDeferredConsumerFixtures::Cases) {
            const bool outputAlpha = fixture.consumer == 2u;
            Check(NativeGlDeferredPrepass::Supported(outputAlpha), "Collected prepass capabilities unavailable");
            NativeDeferredPrepassRecord record;
            record.preparedRequirementFlags = fixture.consumer == 0u ? 0x40000u : outputAlpha ? 0x80u : 0u;
            record.finalRequirementFlags = fixture.requirements;
            record.finalShaderFlags = fixture.shaderFlags;
            auto queues = BuildNativeDeferredPrepassQueues({record});
            NativeRenderRadixSort sort;
            const auto draws = BuildNativeDeferredPrepassDraws({record}, queues, sort);
            Check(draws.size() == 1, "Native emitted consumer draw was excluded");
            NativeGlDeferredPrepassRaster passRaster;
            passRaster.viewport = {0, 0, 4, 4}; passRaster.scissor = {0, 0, 4, 4};
            passRaster.cullFace = fixture.defaultCull == 2u ? GL_FRONT : GL_BACK;
            NativeDeferredPrepassScenePass pass;
            pass.view = {{1,0,0,0,1,0,0,0,1,0,0,0}};
            pass.activeProjection = {{1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1}};
            pass.frustum = frustum;
            for (bool normals : {false, true}) {
                // No raster work is needed to inspect the published draw state.
                const NativeGlDeferredPrepassGeometry geometry{vao, GL_TRIANGLES, 0};
                const NativeGlDeferredPrepassResources resources{normals, !outputAlpha, 128, alpha, sampler};
                Check(backend.DrawCollected(draws[0], geometry, {}, pass, resources, passRaster),
                    "Original consumer fixture rejected");
                GLint depthFunction = 0, depthWrite = 0, cullFace = 0;
                glGetIntegerv(GL_DEPTH_FUNC, &depthFunction); glGetIntegerv(GL_DEPTH_WRITEMASK, &depthWrite);
                glGetIntegerv(GL_CULL_FACE_MODE, &cullFace);
                Check(depthFunction == GLint(GL_NEVER + fixture.depthFunction - 1u) &&
                    depthWrite == GLint(fixture.depthWrite), "Original consumer depth state differs");
                Check(bool(glIsEnabled(GL_CULL_FACE)) == (fixture.cull != 1u) &&
                    (fixture.cull == 1u || cullFace == (fixture.cull == 2u ? GL_FRONT : GL_BACK)),
                    "Original consumer culling differs");
                Check(glGetError() == GL_NO_ERROR, "Collected state fixture GL error");
                ++cases;
            }
        }
        NativeGlDeferredPrepassGeometry invalid;
        NativeGlDeferredPrepassParameters parameters;
        NativeGlDeferredPrepassRaster raster;
        bool rejected = false;
        try { backend.Draw(invalid, parameters, raster); } catch (const std::invalid_argument &) { rejected = true; }
        Check(rejected, "Missing prepared geometry was accepted");
        NativeWorldObjectVisual unlocated;
        unlocated.localTransforms.emplace_back();
        glUseProgram(0);
        Check(!backend.DrawScene(invalid, unlocated, {}, {}, raster), "Unlocated tree transform was accepted");
        GLint program = -1; glGetIntegerv(GL_CURRENT_PROGRAM, &program);
        Check(program == 0, "Rejected scene draw changed GL state");
        Check(!backend.DrawCollected({}, invalid, unlocated, {}, {}, raster),
            "Collected prepass accepted an unlocated tree transform");
        glGetIntegerv(GL_CURRENT_PROGRAM, &program);
        Check(program == 0, "Rejected collected draw changed GL state");
    }
    glDeleteSamplers(1, &sampler); glDeleteBuffers(1, &vbo); glDeleteBuffers(1, &ibo); glDeleteVertexArrays(1, &vao);
    glDeleteFramebuffers(1, &framebuffer);
    const GLuint textures[]{base, depth, linear, normal, alpha}; glDeleteTextures(5, textures);
    return cases + samplerCases + meshCases;
}
} // namespace

int main() {
    try {
        EGLDisplay display = eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
        Check(eglInitialize(display, nullptr, nullptr) && eglBindAPI(EGL_OPENGL_API), "EGL initialization failed");
        const EGLint attributes[]{EGL_CONTEXT_MAJOR_VERSION, 4, EGL_CONTEXT_MINOR_VERSION, 5,
            EGL_CONTEXT_OPENGL_PROFILE_MASK, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT, EGL_NONE};
        EGLContext context = eglCreateContext(display, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, attributes);
        Check(context != EGL_NO_CONTEXT && eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context), "EGL context failed");
        const auto cases = Verify();
        eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        eglDestroyContext(display, context); eglTerminate(display);
        std::cout << cases << " prepared depth/normal draws retain GPU depth, offsets, masks and sampler state.\n";
        return 0;
    } catch (const std::exception &error) { std::cerr << error.what() << '\n'; return 1; }
}
