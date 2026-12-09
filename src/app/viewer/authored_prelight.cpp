#include "app/viewer/authored_shader_pipeline.h"
#include "app/viewer/authored_prelight.h"
#include "app/vk/load_profile.h"
#include "app/viewer/native_authored_common.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <stdexcept>

namespace foreverviewer {
namespace {
bool EqualAscii(std::string_view a, std::string_view b) {
    const auto lower = [](unsigned char c) { return c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c; };
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(),
            [&](unsigned char x, unsigned char y) { return lower(x) == lower(y); });
}

void Require(bool condition, const char *message) {
    if (!condition) throw std::runtime_error(message);
}

AuthoredShaderSource Source(const forevervalidator::experimental::PhysicsSandboxShaderProgram &program,
        bool pixel, const std::string &vertexCommon, const std::string &pixelCommon) {
    AuthoredShaderSource source;
    source.stage = pixel ? AuthoredShaderStage::Pixel : AuthoredShaderStage::Vertex;
    source.name = program.sourcePath;
    source.text = program.source;
    source.profile = pixel ? "ps_2_0" : "vs_1_1";
    source.entryPoint = pixel ? "psMain" : "vsMain";
    // The native walk tests raw, case-sensitive substrings, including comments.
    // This consumer accepts only the single-profile base program. Other policy,
    // definition retries and shader contexts stay on the existing renderer.
    // Named arrays: a conditional between two braced lists would leave the
    // loop reading the lists' arrays after they are gone.
    static constexpr std::array<const char *, 4> kPixelProfiles{"ps_3_0", "ps_2_sw", "ps_2_a", "ps_2_b"};
    static constexpr std::array<const char *, 4> kVertexProfiles{"vs_3_0", "vs_2_sw", "vs_2_a", "vs_2_0"};
    for (const char *profile : pixel ? kPixelProfiles : kVertexProfiles)
        Require(source.text.find(profile) == std::string::npos, "PreLight profile specialization is not qualified");
    Require(source.text.find(source.profile) != std::string::npos, "PreLight native profile is missing");
    source.definitions = {{"DGbxVersion", "2"}, {pixel ? "DVersion_ps" : "DVersion_vs", pixel ? "(0x0200)" : "(0x0101)"}};
    source.include = [&](std::string_view name, bool local, std::string_view) -> std::optional<std::string> {
        if (local) return {};
        if (EqualAscii(name, "Common.VHlsl.txt"))
            return std::string(NativeAuthoredVertexCommonPrefix()) + "\r\n" + vertexCommon;
        if (EqualAscii(name, "Common.PHlsl.txt"))
            return std::string(NativeAuthoredPixelCommonPrefix()) + "\r\n" + pixelCommon;
        return {};
    };
    return source;
}

} // namespace

bool AuthoredPreLight::Supports(const Material &material) {
    if (material.shaderPath != "Techno\\Media\\Shader\\PreLight PC3.Shader.Gbx" ||
            !material.shaderPassesComplete || material.shaderPasses.size() != 1) return false;
    const auto &pass = material.shaderPasses.front();
    if (!pass.parameterIds.empty()) return false;
    for (const auto *program : {&pass.vertexProgram, &pass.pixelProgram})
        if (!program->usesFileReference || program->source.empty() ||
                !program->skippedSamplers.empty() || !program->loads.empty() || !program->values.empty()) return false;
    return true;
}

std::unique_ptr<AuthoredPreLight> AuthoredPreLight::Create(vk::Gpu &gpu, const Material &material,
        const std::string &vertexCommon, const std::string &pixelCommon, std::string *error) {
    const LoadPhase loadPhase("materials/authored prelight");
    if (error) error->clear();
    try {
        Require(Supports(material), "Unsupported PreLight material contract");
        Require(!vertexCommon.empty() && !pixelCommon.empty(), "Installed Common shader source is missing");
        const auto &pass = material.shaderPasses.front();
        auto shaders = CompileAuthoredShaderPair(Source(pass.vertexProgram, false, vertexCommon, pixelCommon),
                Source(pass.pixelProgram, true, vertexCommon, pixelCommon), error);
        if (!shaders) return {};
        auto result = std::unique_ptr<AuthoredPreLight>(new AuthoredPreLight);
        // The original CTAB producer resolves VisualPrCamera (registry 0) and
        // MapDiffuse by name, not by a captured register number.
        Require(shaders->vertex.constants.size() == 1 && shaders->pixel.constants.size() == 1,
                "PreLight requires an unimplemented constant binding");
        const auto &camera = shaders->vertex.constants.front();
        Require(camera.name == "GbxVisualPrCamera" && camera.bank == AuthoredConstantBank::Float &&
                camera.parameterClass == 3 && camera.parameterType == 3 && camera.rows == 4 &&
                camera.columns == 4 && camera.elements == 1 && camera.structureMembers == 0 &&
                camera.registerCount == 4 && camera.firstRegister <= 252,
                "PreLight camera descriptor differs from the native binding");
        const auto &diffuse = shaders->pixel.constants.front();
        Require(diffuse.name == "MapDiffuse" && diffuse.bank == AuthoredConstantBank::Sampler &&
                diffuse.parameterClass == 4 && diffuse.parameterType == 12 && diffuse.elements == 1 &&
                diffuse.registerCount == 1 && diffuse.firstRegister < 16 &&
                shaders->pixel.samplers.size() == 1 && shaders->vertex.samplers.empty() &&
                shaders->pixel.samplers.front().slot == diffuse.firstRegister &&
                shaders->pixel.samplers.front().dimensions == 2 && !shaders->pixel.samplers.front().cube,
                "PreLight Diffuse descriptor differs from the native binding");
        for (unsigned stage = 0; stage < 2; ++stage) {
            auto bindings = BuildNativeAuthoredBindings(
                    stage == 0 ? shaders->vertex.constants : shaders->pixel.constants,
                    stage == 0 ? AuthoredShaderStage::Vertex : AuthoredShaderStage::Pixel, error);
            if (!bindings) return {};
            result->bindings_[stage] = std::move(*bindings);
        }
        Require(shaders->vertex.inputs.size() == 3, "PreLight requires an unimplemented vertex stream");
        std::array<bool, 3> found{};
        constexpr std::array<std::string_view, 3> names{"POSITION", "COLOR", "TEXCOORD"};
        constexpr std::array<unsigned, 3> masks{15, 15, 3};
        for (const auto &input : shaders->vertex.inputs) {
            const auto name = std::find_if(names.begin(), names.end(), [&](auto value) { return EqualAscii(input.name, value); });
            Require(name != names.end() && input.index == 0 && input.systemValue == 0,
                    "PreLight vertex semantic is not qualified");
            const auto index = static_cast<std::size_t>(name - names.begin());
            Require(!found[index] && (input.usedMask & ~masks[index]) == 0,
                    "PreLight vertex semantic mask is not qualified");
            found[index] = true;
        }
        result->gpu_ = &gpu;
        result->pipeline_ = AuthoredShaderPipeline::Create(gpu, std::move(*shaders), error);
        if (!result->pipeline_) return {};
        result->geometry_ = AuthoredShaderGeometry::Create(gpu, result->pipeline_->Shaders().vertex, error);
        if (!result->geometry_) return {};
        return result;
    } catch (const std::exception &failure) {
        if (error) *error = failure.what();
        return {};
    }
}

AuthoredPreLight::~AuthoredPreLight() = default;

bool AuthoredPreLight::DrawElements(const Draw &draw, std::string *error) {
    if (error) error->clear();
    if (!draw.position.buffer || !draw.color.buffer || !draw.uv.buffer || !draw.indices || draw.count == 0) {
        if (error) *error = "PreLight geometry is incomplete";
        return false;
    }
    NativeAuthoredStageResources vertex, pixel;
    pixel.alphaTest = draw.alphaTest;
    vertex.value = [&](const NativeAuthoredValueRequest &request, NativeAuthoredWords *destination, std::size_t count) {
        if (request.parameter || request.name != "VisualPrCamera" || request.usage != 0 ||
                request.bank != AuthoredConstantBank::Float || count != draw.cameraRows.size()) return false;
        std::memcpy(destination, draw.cameraRows.data(), sizeof(draw.cameraRows));
        return true;
    };
    pixel.texture = [&](const NativeAuthoredSampler &sampler) -> std::optional<AuthoredShaderTextureBinding> {
        if (sampler.name != "Diffuse" || sampler.dimension != 1) return {};
        return AuthoredShaderTextureBinding{0, draw.diffuse, draw.sampler};
    };
    auto scope = pipeline_->BindNative(bindings_[0], vertex, bindings_[1], pixel, error);
    if (!scope) return false;
    const std::array<AuthoredVertexStream, 3> streams{{
        {EPlugVDcl_Position, EPlugVDclType_Float3, draw.position.buffer, draw.position.stride, draw.position.offset},
        {EPlugVDcl_Color0, draw.packedColor ? EPlugVDclType_ColorD3D : EPlugVDclType_Float4,
                draw.color.buffer, draw.color.stride, draw.color.offset},
        {EPlugVDcl_TexCoord0, EPlugVDclType_Float2, draw.uv.buffer, draw.uv.stride, draw.uv.offset}}};
    auto geometry = geometry_->Bind(streams.data(), streams.size(), draw.indices, error);
    if (!geometry) return false;
    AuthoredTarget(*gpu_).Topology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
    AuthoredTarget(*gpu_).DrawIndexed(draw.count);
    return true;
}

} // namespace foreverviewer
