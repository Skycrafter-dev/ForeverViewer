#include "app/viewer/native_game_caster_program.h"

#include "app/viewer/authored_shader_compiler.h"
#include "app/viewer/authored_shader_gpu.h"
#include "app/viewer/native_std_gpu_programs.h"
#include "app/viewer/native_world_resources.h"
#include "engine/rendering/plug_shader_fixed_pixel.h"

#include <regex>
#include <sstream>

namespace foreverviewer {

namespace {

bool Fail(std::string *error, std::string message) {
    if (error != nullptr) *error = std::move(message);
    return false;
}

const AuthoredShaderSemantic *FindSemantic(const std::vector<AuthoredShaderSemantic> &semantics, const char *name,
                                           std::uint32_t index) {
    for (const auto &semantic : semantics) {
        if (semantic.systemValue != 0u || semantic.index != index) continue;
        std::string folded = semantic.name;
        for (auto &character : folded) character = static_cast<char>(std::toupper(static_cast<unsigned char>(character)));
        if (folded == name) return &semantic;
    }
    return nullptr;
}

}  // namespace

std::optional<std::string> NativeGameCasterVertexGlsl(const NativeWorldResources &resources,
                                                      std::uint32_t standardShader, std::string *error) {
    const auto *vertexProgram = FindNativeStdShaderProgram(standardShader, 0u, NativeStdGpuStage::Vertex);
    if (vertexProgram == nullptr) {
        Fail(error, "Standard shader " + std::to_string(standardShader) + " has no vertex program");
        return std::nullopt;
    }
    // The caster passes have no pixel program: their fixed-function stage
    // (here only to link the pair) takes its alpha from the texture when
    // the program passes a texture coordinate on.
    const bool textured = std::string(vertexProgram->text).find("TcAlpha") != std::string::npos;
    PlugShaderFixedPixel record;
    PlugShaderFixedPixelStage stage;
    stage.colorOp = 2u;   // D3DTOP_SELECTARG1
    stage.colorArg1 = 0u; // D3DTA_DIFFUSE
    stage.alphaOp = 2u;
    stage.alphaArg1 = textured ? 2u : 0u;  // D3DTA_TEXTURE or D3DTA_DIFFUSE
    stage.layer = 0u;
    record.stages.push_back(stage);
    std::string diagnostic;
    const std::string pixelText = PlugShaderFixedPHlsl(record, &diagnostic);
    if (pixelText.empty()) {
        Fail(error, "Caster pixel stage: " + diagnostic);
        return std::nullopt;
    }
    std::optional<CompiledAuthoredShaderPair> pair;
    {
        auto scope = resources.Enter();
        auto vertex = resources.CreateGeneratedGpu(false, vertexProgram->text);
        auto pixel = resources.CreateGeneratedGpu(true, pixelText);
        if (!vertex || !pixel) {
            Fail(error, "Generated program file unavailable");
            return std::nullopt;
        }
        if (!vertex->Compile(1, &diagnostic) || !vertex->CompiledProgram()) {
            Fail(error, "Caster vertex program: " + diagnostic);
            return std::nullopt;
        }
        if (!pixel->Compile(1, &diagnostic) || !pixel->CompiledProgram()) {
            Fail(error, "Caster pixel program: " + diagnostic);
            return std::nullopt;
        }
        pair = LinkAuthoredShaderStages(vertex->CompiledProgram()->stage, pixel->CompiledProgram()->stage, &diagnostic);
    }
    if (!pair) {
        Fail(error, "Caster program link: " + diagnostic);
        return std::nullopt;
    }
    const CompiledAuthoredShader &shader = pair->vertex;
    const AuthoredShaderConstant *camera = nullptr;
    for (const auto &constant : shader.constants)
        if (constant.name == "GbxVisualPrCamera" && constant.bank == AuthoredConstantBank::Float) camera = &constant;
    const auto *position = FindSemantic(shader.inputs, "POSITION", 0u);
    const auto *texcoord = FindSemantic(shader.inputs, "TEXCOORD", 0u);
    const auto *texcoordOut = FindSemantic(shader.outputs, "TEXCOORD", 0u);
    if (camera == nullptr || camera->registerCount != 4u || position == nullptr) {
        Fail(error, "Caster program lacks GbxVisualPrCamera or POSITION");
        return std::nullopt;
    }
    if (shader.uniformBlocks.size() != 1u) {
        Fail(error, "Caster program has " + std::to_string(shader.uniformBlocks.size()) + " constant blocks");
        return std::nullopt;
    }

    // Its stage interface as globals.
    std::istringstream lines(shader.glsl);
    std::ostringstream body;
    const std::regex stageInput(R"(^\s*(layout\s*\([^)]*\)\s*)?in\s+)");
    const std::regex stageOutput(R"(^\s*(layout\s*\([^)]*\)\s*)?out\s+(?!gl_PerVertex))");
    for (std::string line; std::getline(lines, line);) {
        if (line.rfind("#version", 0) == 0 || line.rfind("#extension", 0) == 0) continue;
        if (line.find("gl_ClipDistance") != std::string::npos || line.find("fv_clip_plane") != std::string::npos)
            continue;
        line = std::regex_replace(line, stageInput, "");
        line = std::regex_replace(line, stageOutput, "");
        body << line << '\n';
    }
    std::string text = body.str();
    text = std::regex_replace(text, std::regex(R"(out\s+gl_PerVertex\s*\{[^}]*\}\s*;)"), "");
    const std::string &blockName = shader.uniformBlocks.front().name;
    const std::regex block("(layout\\s*\\([^)]*\\)\\s*)?uniform\\s+" + blockName +
                           "\\s*\\{([^}]*)\\}\\s*(\\w+)\\s*;");
    std::smatch found;
    if (!std::regex_search(text, found, block)) {
        Fail(error, "Caster program's constant block not found");
        return std::nullopt;
    }
    const std::string members = found[2].str(), instance = found[3].str();
    std::smatch member;
    if (!std::regex_search(members, member, std::regex(R"(vec4\s+(\w+)\s*\[\s*\d+\s*\])"))) {
        Fail(error, "Caster program's constant registers not found");
        return std::nullopt;
    }
    text = std::string(found.prefix()) + "struct " + blockName + " {" + members + "};\n" + blockName + " " + instance +
            ";\n" + std::string(found.suffix());
    const std::regex entry(R"(void\s+main\s*\(\s*\))");
    if (!std::regex_search(text, entry)) {
        Fail(error, "Caster program's entry point not found");
        return std::nullopt;
    }
    text = std::regex_replace(text, entry, "void fvGameMain()");

    std::ostringstream result;
    result << "#define FV_GAME_POSITION fv_attribute_" << position->location << '\n';
    if (texcoord != nullptr) result << "#define FV_GAME_TEXCOORD fv_attribute_" << texcoord->location << '\n';
    if (texcoordOut != nullptr) result << "#define FV_GAME_TEXCOORD_OUT fv_varying_" << texcoordOut->location << '\n';
    result << "#define FV_GAME_CONSTANTS " << instance << '.' << member[1].str() << '\n';
    result << "#define FV_GAME_PR_REGISTER " << camera->firstRegister << '\n';
    result << text;
    return result.str();
}

}  // namespace foreverviewer
