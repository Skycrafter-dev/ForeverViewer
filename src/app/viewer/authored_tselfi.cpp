#include "app/viewer/authored_shader_pipeline.h"
#include "app/viewer/authored_tselfi.h"
#include "app/vk/load_profile.h"
#include "app/viewer/native_authored_common.h"
#include "app/viewer/native_shader_uv.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <stdexcept>

namespace foreverviewer {
namespace {
void Require(bool value, const char *message) {
    if (!value) throw std::runtime_error(message);
}
bool EqualAscii(std::string_view a, std::string_view b) {
    const auto lower = [](unsigned char c) { return c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c; };
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(),
            [&](unsigned char x, unsigned char y) { return lower(x) == lower(y); });
}
AuthoredShaderSource Source(const forevervalidator::experimental::PhysicsSandboxShaderProgram &program,
        bool pixel, const std::string &vertexCommon, const std::string &pixelCommon) {
    AuthoredShaderSource source;
    source.stage = pixel ? AuthoredShaderStage::Pixel : AuthoredShaderStage::Vertex;
    source.name = program.sourcePath;
    source.text = program.source;
    source.profile = pixel ? "ps_2_0" : "vs_1_1";
    source.entryPoint = pixel ? "psMain" : "vsMain";
    // Named arrays: a conditional between two braced lists would leave the
    // loop reading the lists' arrays after they are gone.
    static constexpr std::array<const char *, 4> kPixelProfiles{"ps_3_0", "ps_2_sw", "ps_2_a", "ps_2_b"};
    static constexpr std::array<const char *, 4> kVertexProfiles{"vs_3_0", "vs_2_sw", "vs_2_a", "vs_2_0"};
    for (const char *profile : pixel ? kPixelProfiles : kVertexProfiles)
        Require(source.text.find(profile) == std::string::npos, "TSelfI profile specialization is not qualified");
    Require(source.text.find(source.profile) != std::string::npos, "TSelfI native profile is missing");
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

bool AuthoredTSelfI::Supports(const Material &material) {
    if (material.shaderPath != "Techno\\Media\\Shader\\TSelfI PX2 PC3.Shader.Gbx" ||
            !material.shaderPassesComplete || material.shaderPasses.size() != 1 ||
            material.bitmaps.size() != 2) return false;
    const auto &diffuse = material.bitmaps[0], &clouds = material.bitmaps[1];
    if (diffuse.samplerName != "Diffuse" || diffuse.textureCoordinateIndex != 0u ||
            diffuse.generatedUv.value_or(0u) != 0u || clouds.samplerName != "Clouds" ||
            clouds.imageSourcePath != "Techno\\Media\\Texture\\Image\\DefaultClouds.dds" ||
            clouds.replacementImage ||
            !clouds.generatedUv || NativeShaderUvGenerateMode(*clouds.generatedUv) != 12u) return false;
    const auto &pass = material.shaderPasses.front();
    if (!pass.parameterIds.empty()) return false;
    for (const auto *program : {&pass.vertexProgram, &pass.pixelProgram})
        if (!program->usesFileReference || program->source.empty() ||
                !program->skippedSamplers.empty() || !program->loads.empty() || !program->values.empty()) return false;
    return true;
}

std::unique_ptr<AuthoredTSelfI> AuthoredTSelfI::Create(vk::Gpu &gpu, const Material &material,
        const std::string &vertexCommon, const std::string &pixelCommon, std::string *error) {
    const LoadPhase loadPhase("materials/authored tselfi");
    if (error) error->clear();
    try {
        Require(Supports(material), "Unsupported TSelfI material contract");
        Require(!vertexCommon.empty() && !pixelCommon.empty(), "Installed Common shader source is missing");
        const auto &pass = material.shaderPasses.front();
        auto shaders = CompileAuthoredShaderPair(Source(pass.vertexProgram, false, vertexCommon, pixelCommon),
                Source(pass.pixelProgram, true, vertexCommon, pixelCommon), error);
        if (!shaders) return {};
        auto result = std::unique_ptr<AuthoredTSelfI>(new AuthoredTSelfI);
        Require(shaders->vertex.constants.size() == 2 && shaders->pixel.constants.size() == 2,
                "TSelfI requires an unimplemented constant binding");
        for (const auto &constant : shaders->vertex.constants) {
            const bool camera = constant.name == "GbxVisualPrCamera";
            Require(camera || constant.name == "GbxVPositionToTexCoord1", "TSelfI vertex constant is not qualified");
            const unsigned count = camera ? 4 : 2;
            Require(constant.bank == AuthoredConstantBank::Float && constant.parameterClass == 3 &&
                    constant.parameterType == 3 && constant.rows == 4 && constant.columns == count &&
                    constant.elements == 1 && constant.structureMembers == 0 &&
                    constant.registerCount == count && constant.firstRegister <= 256 - count,
                    "TSelfI matrix descriptor differs from the native binding");
        }
        Require(shaders->vertex.samplers.empty() && shaders->pixel.samplers.size() == 2,
                "TSelfI sampler count is not qualified");
        for (const auto &constant : shaders->pixel.constants) {
            Require((constant.name == "MapDiffuse" || constant.name == "MapClouds") &&
                    constant.bank == AuthoredConstantBank::Sampler && constant.parameterClass == 4 &&
                    constant.parameterType == 12 && constant.elements == 1 && constant.registerCount == 1 &&
                    constant.firstRegister < 16, "TSelfI texture descriptor differs from the native binding");
            const auto sampler = std::find_if(shaders->pixel.samplers.begin(), shaders->pixel.samplers.end(),
                    [&](const auto &value) { return value.slot == constant.firstRegister; });
            Require(sampler != shaders->pixel.samplers.end() && sampler->dimensions == 2 && !sampler->cube,
                    "TSelfI texture dimension is not qualified");
        }
        for (unsigned stage = 0; stage < 2; ++stage) {
            auto bindings = BuildNativeAuthoredBindings(
                    stage == 0 ? shaders->vertex.constants : shaders->pixel.constants,
                    stage == 0 ? AuthoredShaderStage::Vertex : AuthoredShaderStage::Pixel, error);
            if (!bindings) return {};
            result->bindings_[stage] = std::move(*bindings);
        }
        Require(shaders->vertex.inputs.size() == 3, "TSelfI requires an unimplemented vertex stream");
        // The native vertex program emits NORMAL as COLOR only to retain the
        // stream for projector passes. The base pixel program must not read it.
        for (const auto &input : shaders->pixel.inputs)
            Require(EqualAscii(input.name, "TEXCOORD") && input.index <= 1 &&
                    input.systemValue == 0 && (input.usedMask & ~3u) == 0,
                    "TSelfI pixel input is not qualified");
        std::array<bool, 3> found{};
        constexpr std::array<std::string_view, 3> names{"POSITION", "NORMAL", "TEXCOORD"};
        constexpr std::array<unsigned, 3> masks{15, 7, 3};
        for (const auto &input : shaders->vertex.inputs) {
            const auto name = std::find_if(names.begin(), names.end(), [&](auto value) { return EqualAscii(input.name, value); });
            Require(name != names.end() && input.index == 0 && input.systemValue == 0,
                    "TSelfI vertex semantic is not qualified");
            const auto index = static_cast<std::size_t>(name - names.begin());
            Require(!found[index] && (input.usedMask & ~masks[index]) == 0, "TSelfI semantic mask is not qualified");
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

AuthoredTSelfI::~AuthoredTSelfI() = default;

bool AuthoredTSelfI::DrawElements(const Draw &draw, std::string *error) {
    if (!draw.position.buffer || !draw.normal.buffer || !draw.uv.buffer || !draw.indices ||
            !draw.diffuse || !draw.clouds || draw.count == 0) {
        if (error) *error = "TSelfI geometry or textures are incomplete";
        return false;
    }
    NativeAuthoredStageResources vertex, pixel;
    pixel.alphaTest = draw.alphaTest;
    vertex.value = [&](const NativeAuthoredValueRequest &request, NativeAuthoredWords *destination, std::size_t count) {
        if (request.parameter || request.bank != AuthoredConstantBank::Float) return false;
        if (request.name == "VisualPrCamera" && request.usage == 0 && count == 4) {
            std::memcpy(destination, draw.cameraRows.data(), sizeof(draw.cameraRows));
            return true;
        }
        if (request.name == "VPositionToTexCoord" && request.usage == 1 && count == 2) {
            std::memcpy(destination, draw.cloudRows.data(), sizeof(draw.cloudRows));
            return true;
        }
        return false;
    };
    pixel.texture = [&](const NativeAuthoredSampler &sampler) -> std::optional<AuthoredShaderTextureBinding> {
        if (sampler.dimension != 1) return {};
        if (sampler.name == "Diffuse") return AuthoredShaderTextureBinding{0, draw.diffuse, draw.diffuseSampler};
        if (sampler.name == "Clouds") return AuthoredShaderTextureBinding{0, draw.clouds, draw.cloudSampler};
        return {};
    };
    auto scope = pipeline_->BindNative(bindings_[0], vertex, bindings_[1], pixel, error);
    if (!scope) return false;
    const std::array<AuthoredVertexStream, 3> streams{{
        {EPlugVDcl_Position, EPlugVDclType_Float3, draw.position.buffer, draw.position.stride, draw.position.offset},
        {EPlugVDcl_Normal, draw.packedNormal ? EPlugVDclType_Dec3N : EPlugVDclType_Float3,
                draw.normal.buffer, draw.normal.stride, draw.normal.offset},
        {EPlugVDcl_TexCoord0, EPlugVDclType_Float2, draw.uv.buffer, draw.uv.stride, draw.uv.offset}}};
    auto geometry = geometry_->Bind(streams.data(), streams.size(), draw.indices, error);
    if (!geometry) return false;
    AuthoredTarget(*gpu_).Topology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
    AuthoredTarget(*gpu_).DrawIndexed(draw.count);
    return true;
}

} // namespace foreverviewer
