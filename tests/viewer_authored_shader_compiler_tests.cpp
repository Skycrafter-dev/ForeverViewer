#include "app/viewer/authored_shader_compiler.h"

#include <algorithm>
#include <iostream>
#include <stdexcept>

namespace {
using namespace foreverviewer;

void Check(bool value, const char *message) {
    if (!value) throw std::runtime_error(message);
}

AuthoredShaderSource Source(bool pixel, std::string text, std::string profile) {
    AuthoredShaderSource source;
    source.stage = pixel ? AuthoredShaderStage::Pixel : AuthoredShaderStage::Vertex;
    source.name = pixel ? "control.PHlsl.Txt" : "control.VHlsl.Txt";
    source.entryPoint = pixel ? "psMain" : "vsMain";
    source.text = std::move(text);
    source.profile = std::move(profile);
    return source;
}

void TestProfileSelection() {
    auto source = Source(false,
            "// vs_3_0 ignored {\r\n"
            "vs_1_1 float4 vsMain(float4 p:POSITION):POSITION {return p;}\r\n"
            "/* vs_2_0 ignored } */\n"
            "vs_3_0 float4 vsMain(float4 p:POSITION):POSITION {if(p.x>0){p.y=1;}return p;}\n",
            "vs_3_0");
    std::string error;
    const auto selected = SelectAuthoredShaderProfile(source, &error);
    Check(selected && selected->size() == source.text.size() && error.empty(), "Profile selection failed");
    Check(selected->find("{return p;}") == std::string::npos, "Alternate profile body retained");
    Check(selected->find("{if(p.x>0){p.y=1;}return p;}") != std::string::npos, "Selected profile body changed");
    for (std::size_t index = 0; index < source.text.size(); ++index)
        if (source.text[index] == '\r' || source.text[index] == '\n')
            Check((*selected)[index] == source.text[index], "Profile filter moved source lines");
    source.profile = "vs_2_0";
    Check(!SelectAuthoredShaderProfile(source, &error) && !error.empty(), "Missing profile accepted");
    source.profile = "ps_3_0";
    Check(!SelectAuthoredShaderProfile(source, &error), "Wrong stage profile accepted");
    source.profile = "vs_3_0";
    for (const auto *invalid : {"vs_3_0", "vs_3_0 float4 vsMain(",
            "vs_3_0 float4 vsMain() {", "/*", "\"unterminated", "}"}) {
        source.text = invalid;
        Check(!SelectAuthoredShaderProfile(source, &error), "Malformed profile declaration accepted");
    }
    source.text = "float4 vsMain(float4 p:POSITION):POSITION {return p;}";
    Check(SelectAuthoredShaderProfile(source, &error) == source.text, "Unqualified shader changed");
}

void TestAssemblyCompilation() {
    AuthoredShaderSource pixel;
    pixel.stage = AuthoredShaderStage::Pixel;
    pixel.language = AuthoredShaderLanguage::Assembly;
    pixel.name = "control.Psh.Txt";
    pixel.text = "ps.1.1\ntex t0\ntexm3x2pad t1,t0\ntexm3x2tex t2,t0\nmul r0,t0,t2\n";
    std::string error;
    const auto stage = CompileAuthoredShaderStage(pixel, &error);
    if (!stage) throw std::runtime_error(error);
    Check(stage->Profile() == "ps_1_1" && stage->BytecodeVersion() == 0xffff0101u &&
          stage->Reflection().constants.empty(), "Assembly version or absent CTAB was misinterpreted");
    const auto vertex = Source(false,
        "struct O{float4 p:POSITION;float4 a:TEXCOORD0;float4 b:TEXCOORD1;float4 c:TEXCOORD2;};"
        "O vsMain(float4 p:POSITION,float4 a:TEXCOORD0){O o;o.p=p;o.a=a;o.b=a;o.c=a;return o;}", "vs_1_1");
    const auto pair = CompileAuthoredShaderPair(vertex, pixel, &error);
    if (!pair) throw std::runtime_error(error);
    Check(pair->pixel.samplers.size() == 2 && pair->pixel.samplers[0].slot == 0 &&
          pair->pixel.samplers[1].slot == 2, "PAD incorrectly bound a texture or compacted physical sampler slots");
    Check(pair->pixel.glsl.find("dot(") != std::string::npos, "Dependent texture lost its dot-product graph");
    pixel.text = "#include </etc/passwd>\nps.1.1\nmov r0,v0\n";
    pixel.include = [](std::string_view, bool, std::string_view) -> std::optional<std::string> {
        throw std::runtime_error("Assembly must not call an asset/host include resolver");
    };
    Check(!CompileAuthoredShaderStage(pixel, &error) && error.find("Include callback failed") != std::string::npos,
          "Assembly enabled filesystem or asset includes");
    pixel.include = {};
    pixel.text = "ps.1.1\nmov r0,v0\n";
    pixel.profile = "ps_1_1";
    Check(!CompileAuthoredShaderStage(pixel, &error), "Assembly accepted an external target override");
    pixel.profile.clear(); pixel.entryPoint = "psMain";
    Check(!CompileAuthoredShaderStage(pixel, &error), "Assembly accepted an HLSL entry point");
    pixel.entryPoint.clear(); pixel.text = "vs.1.1\nmov oPos,v0\n";
    Check(!CompileAuthoredShaderStage(pixel, &error), "Assembly stage tag mismatch was accepted");
    pixel.text = "ps.1.1\nmov r0,v0\n";
    PlugGpuCompileState state; const auto before = state.version;
    Check(!CompileNativeAuthoredShaderStage(pixel, state, {}, &error) && state.version == before,
          "Assembly ran the HLSL profile-retry policy");
    for (const char *body : {
        "tex t0\ntexm3x2pad t1,t0\nmov r0,t0\n",
        "tex t0\ntexm3x2tex t2,t0\nmov r0,t2\n",
        "tex t0\ntexm3x2pad t1,t0\ntexm3x2tex t3,t0\nmov r0,t3\n",
        "tex t0\ntexm3x2pad t1,t0\ntexm3x2tex t2,t0_bx2\nmov r0,t2\n",
        "tex t0\ntex t1\ntexm3x2pad t1,t0\ntexm3x2tex t2,t0\nmov r0,t2\n",
        "tex t0\ntexm3x2pad t1,t0\ntexm3x2tex t2,t0\nmov r0,t1\n"}) {
        pixel.text = std::string("ps.1.1\n") + body;
        Check(!CompileAuthoredShaderStage(pixel, &error), "Unqualified dependent-texture program was guessed");
    }
}

void TestCompilation() {
    auto vertex = Source(false, R"hlsl(
#include <constants.h>
struct Result { float4 position:POSITION; float2 uv:TEXCOORD0; };
float4x4 GbxVisualPrCamera;
const bool Enabled : register(b0);
vs_3_0 Result vsMain(float4 position:POSITION, float2 uv:TEXCOORD0) {
    Result result;
    result.position = mul(position, GbxVisualPrCamera);
    if (Enabled) result.uv = uv * SCALE;
    else result.uv = uv;
    return result;
})hlsl", "vs_3_0");
    auto pixel = Source(true, R"hlsl(
#include <constants.h>
sampler2D MapDiffuse;
float4 Tint;
ps_3_0 float4 psMain(float2 uv:TEXCOORD0):COLOR0 {
    return tex2D(MapDiffuse, uv) * Tint * SCALE;
})hlsl", "ps_3_0");
    unsigned includes = 0;
    const auto resolver = [&](std::string_view name, bool local, std::string_view) -> std::optional<std::string> {
        Check(name == "constants.h" && !local, "Wrong include request");
        ++includes;
        return "#ifndef SCALE\n#define SCALE 2\n#endif\n";
    };
    vertex.include = pixel.include = resolver;
    vertex.definitions = pixel.definitions = {{"SCALE", "1"}, {"SCALE", "3"}};
    std::string error;
    const auto result = CompileAuthoredShaderPair(vertex, pixel, &error);
    if (!result) throw std::runtime_error(error);
    Check(error.empty() && includes == 2, "Includes were not resolved exactly once per stage");
    for (const auto *stage : {&result->vertex, &result->pixel}) {
        Check(stage->glsl.find("#version 330") == 0, "Shader version changed");
        Check(stage->glsl.find("GL_ARB_gpu_shader5 : require") != std::string::npos,
                "Arithmetic extension lost");
        Check(stage->glsl.find("GL_ARB_separate_shader_objects : require") != std::string::npos,
                "Independent shader stage contract lost");
        Check(stage->glsl.find("binding =") == std::string::npos, "GL4.2 uniform layout leaked");
    }
    const auto constant = [&](const auto &stage, const char *name) -> const AuthoredShaderConstant & {
        const auto found = std::find_if(stage.constants.begin(), stage.constants.end(),
                [&](const auto &row) { return row.name == name; });
        Check(found != stage.constants.end(), "Named shader constant missing");
        return *found;
    };
    const auto &camera = constant(result->vertex, "GbxVisualPrCamera");
    Check(camera.bank == AuthoredConstantBank::Float && camera.registerCount == 4 &&
                    camera.rows == 4 && camera.columns == 4, "Camera constant layout changed");
    Check(constant(result->vertex, "Enabled").bank == AuthoredConstantBank::Boolean,
            "Boolean register transported as float");
    Check(result->vertex.uniformBlocks.size() == 2 &&
                    std::all_of(result->vertex.uniformBlocks.begin(), result->vertex.uniformBlocks.end(),
                            [](const auto &block) { return block.binding == 0 || block.binding == 2; }),
            "Vertex constant bank binding changed");
    Check(std::all_of(result->pixel.uniformBlocks.begin(), result->pixel.uniformBlocks.end(),
                    [](const auto &block) { return block.binding >= 3 && block.binding <= 5; }),
            "Vertex and pixel constant banks alias");
    Check(result->pixel.samplers.size() == 1 && result->pixel.samplers[0].textureUnit == 0 &&
                    result->pixel.samplers[0].dimensions == 2 && !result->pixel.samplers[0].cube,
            "Diffuse sampler transport changed");
    const auto varying = std::find_if(result->vertex.outputs.begin(), result->vertex.outputs.end(),
            [](const auto &row) { return row.name == "TEXCOORD" && row.index == 0; });
    Check(varying != result->vertex.outputs.end() && result->pixel.inputs.size() == 1 &&
                    result->pixel.inputs[0].location == varying->location,
            "SM3 input was linked by register instead of semantic");
    Check(result->pixel.glsl.find("layout(location = " + std::to_string(varying->location) + ") in") != std::string::npos,
            "GLSL semantic mapping does not match reflected binding");
    pixel.text = "ps_3_0 float4 psMain(float4 value:TEXCOORD3):COLOR0 {return value;}";
    Check(!CompileAuthoredShaderPair(vertex, pixel, &error) && error.find("Unmatched fragment semantic") != std::string::npos,
            "Missing varying silently accepted");
    pixel.text = "#include </etc/passwd>\nps_3_0 float4 psMain():COLOR0{return 1;}";
    pixel.include = {};
    Check(!CompileAuthoredShaderPair(vertex, pixel, &error) && error.find("No installed-asset include resolver") != std::string::npos,
            "Missing resolver fell back to host files");
    pixel.include = [](std::string_view, bool, std::string_view) -> std::optional<std::string> {
        throw std::runtime_error("Include provider failed");
    };
    Check(!CompileAuthoredShaderPair(vertex, pixel, &error) && error.find("Include provider failed") != std::string::npos,
            "Include exception escaped compiler boundary");
    pixel.text = "ps_3_0 float4 psMain():COLOR0 { return undefinedFunction(); }";
    Check(!CompileAuthoredShaderPair(vertex, pixel, &error) && !error.empty(), "Compile failure accepted");
}
void TestLegacyConstantArithmetic() {
    for (const auto *profile : {"vs_1_1", "vs_2_0", "vs_3_0", "ps_2_0", "ps_3_0"}) {
        const bool pixelStage = profile[0] == 'p';
        auto vertex = Source(false, "float4 vsMain(float4 p:POSITION):POSITION{return p;}", "vs_3_0");
        auto pixel = Source(true, "float4 psMain():COLOR0{return 1;}", "ps_3_0");
        auto &source = pixelStage ? pixel : vertex;
        source.profile = profile;
        const std::string entry = pixelStage ? "psMain():COLOR0" : "vsMain():POSITION";
        source.text = "static const float3 N=normalize(float3(1,2,3));"
                      "static const float P=pow(2,4);float4 " + entry + "{return float4(N,P);}";
        std::string error;
        Check(CompileAuthoredShaderPair(vertex, pixel, &error).has_value(), "Constant arithmetic stopped compiling");
        source.text = "float4 " + entry + "{return float4(normalize(float3(0,0,0)),1);}";
        Check(!CompileAuthoredShaderPair(vertex, pixel, &error), "Non-finite constant normalization accepted");
    }
}

void TestNativeCompilePolicy() {
    auto vertex = Source(false,
        "#if DGbxVersion != 2\n#error Wrong asset version\n#endif\n"
        "vs_1_1 float4 vsMain(float4 p:POSITION):POSITION{return p;}\n"
        "vs_2_sw float4 vsMain(float4 p:POSITION):POSITION{return p;}\n"
        "vs_3_0 float4 vsMain(float4 p:POSITION):POSITION{return p;}\n", "");
    auto pixel = Source(true,
        "ps_2_0 float4 psMain():COLOR0{return 1;}\n"
        "ps_2_b float4 psMain():COLOR0{return 1;}\n"
        "ps_2_a float4 psMain():COLOR0{return 1;}\n"
        "ps_2_sw float4 psMain():COLOR0{return 1;}\n"
        "ps_3_0 float4 psMain():COLOR0{return 1;}\n", "");
    std::string error;
    for (const auto &versions : {std::array<u32, 4>{1, 0xfffe0300u, 0xffff0300u, 0xffff0300u},
            {1, 0xfffe0101u, 0xffff0202u, 0xffff0202u},
            {3, 0xfffe02ffu, 0xffff0201u, 0xffff0201u}}) {
        PlugGpuCompileCapabilities caps;
        caps.deviceType = versions[0];
        caps.vertexShaderVersion = versions[1];
        caps.pixelShaderVersion = versions[2];
        caps.textureCaps = 0x400u;
        PlugGpuCompileState vs, ps;
        const auto compiled = CompileNativeAuthoredShaderPair(vertex, pixel, vs, ps, caps, &error);
        if (!compiled) throw std::runtime_error(error);
        Check(error.empty() && vs.version == versions[1] && ps.version == versions[3],
              "Native policy did not publish the selected shader versions");
        Check(!compiled->vertex.glsl.empty() && !compiled->pixel.glsl.empty(),
              "Native policy did not reach the Wine-free compiler");
    }
    PlugGpuCompileCapabilities caps;
    caps.deviceType = 1;
    caps.vertexShaderVersion = 0xfffe0300u;
    caps.pixelShaderVersion = 0xffff0300u;
    PlugGpuCompileState vs, ps;
    pixel.text = "ps_3_0 float4 psMain():COLOR0{return undefinedFunction();}";
    ps.definitions.push_back({CMwId::CreateFromLocalName("DGbxShadowSoftPC3_DichotomyCount"), "2"});
    Check(!CompileNativeAuthoredShaderPair(vertex, pixel, vs, ps, caps, &error) && !error.empty(),
          "Backend compile failure accepted by native policy");
    Check(ps.definitions[0].value == "0" && ps.version == 0u,
          "Actual compiler failure did not retain native retry mutations");
    pixel.profile = "ps_3_0";
    Check(!CompileNativeAuthoredShaderPair(vertex, pixel, vs, ps, caps, &error),
          "Native profile ownership bypassed");
    pixel.profile.clear();
    pixel.definitions.emplace_back("DVersion_ps", "guessed");
    Check(!CompileNativeAuthoredShaderPair(vertex, pixel, vs, ps, caps, &error),
          "Native definition ownership bypassed");
}

void TestVaryingWidths() {
    // The ps_2_0 input register is float4; the game only passes and
    // consumes .xy. The SPIR-V interface must not claim four lanes.
    const auto vs2 = Source(false,
        "struct O { float4 p:POSITION; float2 v:TEXCOORD0; };"
        "O vsMain(float4 p:POSITION){ O o; o.p=p; o.v=p.xy; return o; }", "vs_2_0");
    const auto ps2 = Source(true,
        "float4 psMain(float4 v:TEXCOORD0):COLOR0 { return float4(v.xy,0,1); }", "ps_2_0");
    std::string error;
    const auto wide = CompileAuthoredShaderPair(vs2, ps2, &error);
    if (!wide) throw std::runtime_error(error);
    Check(wide->pixel.glsl.find("in vec2 fv_link_") != std::string::npos &&
          wide->pixel.glsl.find(" = vec4(fv_link_") != std::string::npos, "Pixel input read unwritten lanes");

    // The opposite direction must not depend on VK_KHR_maintenance4.
    const auto vs3 = Source(false,
        "struct O { float4 p:POSITION; float4 v:TEXCOORD0; };"
        "O vsMain(float4 p:POSITION){ O o; o.p=p; o.v=p; return o; }", "vs_3_0");
    const auto ps3 = Source(true,
        "float4 psMain(float3 v:TEXCOORD0):COLOR0 { return float4(v,1); }", "ps_3_0");
    const auto narrow = CompileAuthoredShaderPair(vs3, ps3, &error);
    if (!narrow) throw std::runtime_error(error);
    Check(narrow->pixel.glsl.find("in vec4 fv_link_") != std::string::npos &&
          narrow->pixel.glsl.find(".xyz;") != std::string::npos, "Vertex output and pixel input disagree");
    const auto missing = Source(false,
        "struct O { float4 p:POSITION; float2 v:TEXCOORD0; };"
        "O vsMain(float4 p:POSITION){ O o; o.p=p; o.v=p.xy; return o; }", "vs_3_0");
    Check(!CompileAuthoredShaderPair(missing, ps3, &error) && error.find("Unwritten SM3") != std::string::npos,
          "The width adapter hid a genuinely missing SM3 component");
}

void TestIndependentStages() {
    auto vertex = Source(false, R"hlsl(
#include <shared.h>
struct Result { float4 p:POSITION; float4 spare:TEXCOORD1; float4 value:TEXCOORD0; };
float4 Scale;
vs_3_0 Result vsMain(float4 p:POSITION) {
    Result r; r.p=p; r.spare=0; r.value=VALUE*Scale; return r;
})hlsl", "vs_3_0");
    auto pixel = Source(true,
        "sampler2D MapDiffuse; float4 Tint;"
        "ps_3_0 float4 psMain(float4 value:TEXCOORD0):COLOR0{return value*tex2D(MapDiffuse,value.xy)*Tint;}", "ps_3_0");
    unsigned includes = 0;
    vertex.include = [&](auto, auto, auto) -> std::optional<std::string> {
        ++includes;
        return "#define VALUE float4(0.25,0.5,1,1)\n";
    };
    std::string error;
    auto vs = CompileAuthoredShaderStage(vertex, &error);
    auto ps = CompileAuthoredShaderStage(pixel, &error);
    if (!vs || !ps) throw std::runtime_error(error);
    Check(vs->Profile() == "vs_3_0" && ps->Profile() == "ps_3_0", "Stage profile lost");
    Check(vs->BytecodeVersion() == 0xfffe0300u && ps->BytecodeVersion() == 0xffff0300u,
          "Stage emitted version token lost");
    const auto originalLocation = ps->Reflection().inputs.at(0).location;
    const auto sharedVertex = *vs;
    const auto sharedPixel = *ps;
    const auto original = LinkAuthoredShaderStages(*vs, *ps, &error);
    if (!original) throw std::runtime_error(error);
    vs.reset(); ps.reset(); vertex = {}; pixel = {};
    for (unsigned i = 0; i < 3; ++i) {
        const auto linked = LinkAuthoredShaderStages(sharedVertex, sharedPixel, &error);
        Check(linked && linked->vertex.glsl == original->vertex.glsl &&
                linked->pixel.glsl == original->pixel.glsl, "Relinking consumed or changed a stage");
        Check(linked->vertex.uniformBlocks.size() == 1 && linked->pixel.uniformBlocks.size() == 1 &&
                linked->pixel.samplers.size() == 1, "Relinking duplicated or dropped shader resources");
        Check(sharedPixel.Reflection().inputs.at(0).location == originalLocation &&
                sharedPixel.Reflection().glsl.empty() && sharedPixel.Reflection().samplers.empty() &&
                sharedPixel.Reflection().uniformBlocks.empty(), "Link mutated cached stage reflection");
    }
    Check(includes == 1, "Linking recompiled or reopened source includes");
    Check(!LinkAuthoredShaderStages(sharedPixel, sharedVertex, &error), "Reversed stages accepted");
    auto wrong = CompileAuthoredShaderStage(Source(true,
        "ps_3_0 float4 psMain(float4 v:TEXCOORD7):COLOR0{return v;}", "ps_3_0"), &error);
    Check(wrong && !LinkAuthoredShaderStages(sharedVertex, *wrong, &error), "Unmatched cached stage accepted");
    Check(LinkAuthoredShaderStages(sharedVertex, sharedPixel, &error).has_value(), "Failed link damaged cached stage");

    auto native = Source(false,
        "vs_3_0 float4 vsMain(float4 p:POSITION):POSITION{return p;}", "");
    PlugGpuCompileCapabilities caps;
    caps.deviceType = 1;
    caps.vertexShaderVersion = 0xfffe0300u;
    PlugGpuCompileState state;
    const auto retained = CompileNativeAuthoredShaderStage(native, state, caps, &error);
    Check(retained && state.version == 0xfffe0300u && retained->Profile() == "vs_3_0",
          "Independent stage bypassed the native policy");
    const auto compiledMacros = retained->Macros();
    Check(std::find(compiledMacros.begin(), compiledMacros.end(),
                    std::pair<std::string, std::string>{"DGbxVersion", "2"}) != compiledMacros.end() &&
          std::find(compiledMacros.begin(), compiledMacros.end(),
                    std::pair<std::string, std::string>{"DVersion_vs", "(0x0300)"}) != compiledMacros.end(),
          "Compiled contract omitted native begin/profile macros");
    native.text = "vs_3_0 float4 vsMain():POSITION{return broken();}";
    Check(!CompileNativeAuthoredShaderStage(native, state, caps, &error) &&
          retained->Reflection().stage == AuthoredShaderStage::Vertex,
          "Failed replacement consumed the retained artifact");
    Check(retained->Macros() == compiledMacros, "Failed retry changed the retained compile contract");
}

void TestNativeEntryPointFallback() {
    PlugGpuCompileCapabilities caps;
    caps.deviceType = 1;
    caps.vertexShaderVersion = 0xfffe0300u;
    caps.pixelShaderVersion = 0xffff0300u;
    caps.textureCaps = 0x400u;
    std::string error;
    for (const bool pixel : {false, true}) {
        const std::string entry = pixel ? "psMain():COLOR0" : "vsMain():POSITION";
        const std::string high = pixel ? "ps_3_0" : "vs_3_0";
        const std::string low = pixel ? "ps_2_0" : "vs_1_1";
        const std::string body = "float4 " + entry + "{return 1;}\n";
        auto source = Source(pixel, "// " + high + "\n" + low + " " + body, "");
        PlugGpuCompileState state;
        state.definitions.push_back({CMwId::CreateFromLocalName("DGbxShadowSoftPC3_DichotomyCount"), "2"});
        const auto compiled = CompileNativeAuthoredShaderStage(source, state, caps, &error);
        if (!compiled) throw std::runtime_error(error);
        Check(compiled->Profile() == low && state.version == (pixel ? 0xffff0200u : 0xfffe0101u),
              "Comment-triggered entrypoint failure did not select the native lower profile");
        Check(state.definitions[0].value == "2", "Missing entrypoint consumed shadow retries");
        source.profile = high;
        Check(!SelectAuthoredShaderProfile(source, &error) && !CompileAuthoredShaderStage(source, &error),
              "Fixed-profile API silently changed profile");
    }

    const std::string low = "ps_2_0 float4 psMain():COLOR0{return 1;}\n";
    for (const auto &prefix : {
            "ps_3_0 float4 psMain():COLOR0{return missingIdentifier;}\n",
            "ps_3_0 float4 psMain():COLOR0{return 1;}\nps_3_0 float4 psMain():COLOR0{return 2;}\n",
            "ps_3_0 float4 psMain():COLOR0;\n",
            "// ps_3_0\nfloat4 helper(){return missingIdentifier;}\n",
            "// ps_3_0\n#if DVersion_ps == (0x0300)\n#error reject_high_profile\n#endif\n",
            "// ps_3_0\n#include <missing.h>\n"}) {
        PlugGpuCompileState state;
        Check(!CompileNativeAuthoredShaderStage(Source(true, prefix + low, ""), state, caps, &error) &&
                      !error.empty() && state.version == 0,
              "Non-entrypoint failure silently fell back to a lower profile");
    }

    // Only the compiler can decide whether preprocessing/includes define an entrypoint.
    for (const bool included : {false, true}) {
        auto source = Source(true, "// ps_3_0\n" + low, "");
        if (included) {
            source.text = "#include <entry.h>\n" + source.text;
            source.include = [](auto, auto, auto) -> std::optional<std::string> {
                return "float4 psMain():COLOR0{return 2;}\n";
            };
        } else {
            source.text = "#define JOIN(a,b) a ## b\nfloat4 JOIN(ps,Main)():COLOR0{return 2;}\n" + source.text;
        }
        PlugGpuCompileState state;
        const auto compiled = CompileNativeAuthoredShaderStage(source, state, caps, &error);
        if (!compiled) throw std::runtime_error(error);
        Check(compiled->Profile() == "ps_3_0" && state.version == 0xffff0300u,
              "Source filtering guessed that a compiler-defined entrypoint was absent");
    }
}
} // namespace

int main() {
    try {
        TestProfileSelection();
        TestAssemblyCompilation();
        TestCompilation();
        TestLegacyConstantArithmetic();
        TestNativeCompilePolicy();
        TestVaryingWidths();
        TestIndependentStages();
        TestNativeEntryPointFallback();
        std::cout << "Authored shader profile, compilation, binding and failure controls passed\n";
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
