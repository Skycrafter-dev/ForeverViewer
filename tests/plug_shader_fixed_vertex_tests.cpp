// PlugShaderFixedVHlsl against two vertex programs the game generated for
// fixed-function passes (captured from its D3DXCompileShader calls).
#include "engine/rendering/plug_shader_fixed_vertex.h"

#include <cstdio>
#include <string>

namespace {
int failures = 0;
void Expect(const char *name, const std::string &actual, const std::string &expected) {
    if (actual == expected) return;
    ++failures;
    std::size_t at = 0;
    while (at < actual.size() && at < expected.size() && actual[at] == expected[at]) ++at;
    std::fprintf(stderr, "%s: differs at byte %zu\n--- actual\n%s\n--- expected\n%s\n", name, at,
                 actual.substr(at, 120).c_str(), expected.substr(at, 120).c_str());
}
PlugShaderFixedVertexInput::Layer Layer(u32 mode, u32 coordinate, bool transformed = false) {
    PlugShaderFixedVertexInput::Layer layer;
    layer.uvState = mode | (coordinate << 15u);
    layer.transformed = transformed;
    return layer;
}
} // namespace

int main() {
    // Ambient, diffuse and emissive from the material, fogged; layers pass
    // coordinates through, reflect, and project positions.
    PlugShaderFixedVertexInput lit;
    lit.materialFlags = 0x25u;
    lit.fog = true;
    lit.layers = {Layer(0u, 0u), Layer(8u, 0u), Layer(1u, 0u)};
    Expect("lit", PlugShaderFixedVHlsl(lit), std::string(
        "// ///////////////////////////////////////////////////////////\r\n"
        "// WARNING: This code has been generated from fixed-pipeline\r\n"
        "// The shader won't save any reference to this code\r\n"
        "// ///////////////////////////////////////////////////////////\r\n"
        "#include <Common.VHlsl.txt>\r\n"
        "struct VS_INPUT {\r\n"
        "\tfloat4 Position : POSITION0;\r\n"
        "\tfloat3 Normal : NORMAL0;\r\n"
        "\tfloat2 TexCoord0 : TEXCOORD0;\r\n"
        "};\r\n"
        "struct VS_OUTPUT {\r\n"
        "\tfloat1 Fog : FOG;\r\n"
        "\tfloat4 Position : POSITION0;\r\n"
        "\tfloat4 Color0 : COLOR0;\r\n"
        "\tfloat2 TexCoord0 : TEXCOORD0;\r\n"
        "\tfloat2 TexCoord1 : TEXCOORD1;\r\n"
        "\tfloat2 TexCoord2 : TEXCOORD2;\r\n"
        "};\r\n"
        "const float4x4 GbxVisualPrCamera;\r\n"
        "const float4 GbxEyeInVisual;\r\n"
        "const float4 GbxMaterialAmbientRGB1;\r\n"
        "const float4 GbxMaterialDiffuseRGBA;\r\n"
        "const float4 GbxMaterialEmissiveRGB1;\r\n"
        "const float4x2 GbxVReflectToTexCoord1;\r\n"
        "const float4x2 GbxVPositionToTexCoord2;\r\n"
        "VS_OUTPUT Main(const VS_INPUT v)\r\n"
        "{\r\n"
        "\tVS_OUTPUT Output = (VS_OUTPUT)0;\r\n"
        "\tOutput.Position = mul(v.Position, GbxVisualPrCamera);\r\n"
        "\tOutput.Fog = GetFogInvIntens(v.Position, GbxEyeInVisual, Output.Position);\r\n"
        "\tOutput.Color0.rgb = 0;\r\n"
        "\tOutput.Color0.a   = 1;\r\n"
        "\tfloat3\tMAmbient = GbxMaterialAmbientRGB1;\r\n"
        "\tOutput.Color0.rgb+= MAmbient*GbxLightAmbient;\r\n"
        "\tfloat3\tMDiffuse = GbxMaterialDiffuseRGBA;\r\n"
        "\tOutput.Color0.a = GbxMaterialDiffuseRGBA.a;\r\n"
        "\tfloat3 LDiffuse = GbxLightDirRgb0*max(0, dot(v.Normal, -GbxLightDirDir0));\r\n"
        "\tOutput.Color0.rgb+= MDiffuse*LDiffuse;\r\n"
        "\tfloat3\tMEmissive= GbxMaterialEmissiveRGB1;\r\n"
        "\tOutput.Color0.rgb+= MEmissive;\r\n"
        "\tOutput.TexCoord0 = v.TexCoord0;\r\n"
        "\tfloat4 TcReflect = float4(normalize(reflect(v.Position - GbxEyeInVisual, v.Normal)),1);\r\n"
        "\tOutput.TexCoord1 = mul(TcReflect, GbxVReflectToTexCoord1);\r\n"
        "\tOutput.TexCoord2 = mul(v.Position, GbxVPositionToTexCoord2);\r\n"
        "\treturn Output;\r\n"
        "};\r\n"
        "vs_2_0 VS_OUTPUT vsMain(const VS_INPUT v) {return Main(v);}\r\n"));
    // The Island sky: emissive colour, zero diffuse (alpha only); a
    // transformed layer, a pass-through second set, and a third layer that
    // samples no texture but keeps its index.
    PlugShaderFixedVertexInput sky;
    sky.materialFlags = 0x324u;
    sky.diffuseZero = true;
    PlugShaderFixedVertexInput::Layer none;
    none.samplesTexture = false;
    sky.layers = {Layer(0u, 0u, true), Layer(0u, 1u), none};
    Expect("sky", PlugShaderFixedVHlsl(sky), std::string(
        "// ///////////////////////////////////////////////////////////\r\n"
        "// WARNING: This code has been generated from fixed-pipeline\r\n"
        "// The shader won't save any reference to this code\r\n"
        "// ///////////////////////////////////////////////////////////\r\n"
        "#include <Common.VHlsl.txt>\r\n"
        "struct VS_INPUT {\r\n"
        "\tfloat4 Position : POSITION0;\r\n"
        "\tfloat4 TexCoord0 : TEXCOORD0;\r\n"
        "\tfloat2 TexCoord1 : TEXCOORD1;\r\n"
        "};\r\n"
        "struct VS_OUTPUT {\r\n"
        "\tfloat4 Position : POSITION0;\r\n"
        "\tfloat4 Color0 : COLOR0;\r\n"
        "\tfloat2 TexCoord0 : TEXCOORD0;\r\n"
        "\tfloat2 TexCoord1 : TEXCOORD1;\r\n"
        "};\r\n"
        "const float4x4 GbxVisualPrCamera;\r\n"
        "const float4 GbxEyeInVisual;\r\n"
        "const float4 GbxMaterialDiffuseRGBA;\r\n"
        "const float4 GbxMaterialEmissiveRGB1;\r\n"
        "const float4x2 GbxVTexCoordToTexCoord0;\r\n"
        "VS_OUTPUT Main(const VS_INPUT v)\r\n"
        "{\r\n"
        "\tVS_OUTPUT Output = (VS_OUTPUT)0;\r\n"
        "\tOutput.Position = mul(v.Position, GbxVisualPrCamera);\r\n"
        "\tOutput.Color0.rgb = 0;\r\n"
        "\tOutput.Color0.a   = 1;\r\n"
        "\tOutput.Color0.a = GbxMaterialDiffuseRGBA.a;\r\n"
        "\tfloat3\tMEmissive= GbxMaterialEmissiveRGB1;\r\n"
        "\tOutput.Color0.rgb+= MEmissive;\r\n"
        "\tOutput.TexCoord0 = mul(v.TexCoord0, GbxVTexCoordToTexCoord0);\r\n"
        "\tOutput.TexCoord1 = v.TexCoord1;\r\n"
        "\treturn Output;\r\n"
        "};\r\n"
        "vs_2_0 VS_OUTPUT vsMain(const VS_INPUT v) {return Main(v);}\r\n"));
    std::printf("plug shader fixed vertex: %s\n", failures ? "FAILED" : "ok");
    return failures ? 1 : 0;
}
