#pragma once

namespace foreverviewer {

// The vertex program TmForever generates (FixedGenVHlsl) for its lens
// flares' fixed-function pass (CDx9Flare: position, color, one texture
// coordinate set), as the game compiles it.
inline constexpr const char *NativeFlareVertexProgram =
        "// ///////////////////////////////////////////////////////////\r\n"
        "// WARNING: This code has been generated from fixed-pipeline\r\n"
        "// The shader won't save any reference to this code\r\n"
        "// ///////////////////////////////////////////////////////////\r\n"
        "#include <Common.VHlsl.txt>\r\n"
        "struct VS_INPUT {\r\n"
        "\tfloat4 Position : POSITION0;\r\n"
        "\tfloat4 Color0 : COLOR0;\r\n"
        "\tfloat2 TexCoord0 : TEXCOORD0;\r\n"
        "};\r\n"
        "struct VS_OUTPUT {\r\n"
        "\tfloat4 Position : POSITION0;\r\n"
        "\tfloat4 Color0 : COLOR0;\r\n"
        "\tfloat2 TexCoord0 : TEXCOORD0;\r\n"
        "};\r\n"
        "const float4x4 GbxVisualPrCamera;\r\n"
        "const float4 GbxEyeInVisual;\r\n"
        "VS_OUTPUT Main(const VS_INPUT v)\r\n"
        "{\r\n"
        "\tVS_OUTPUT Output = (VS_OUTPUT)0;\r\n"
        "\tOutput.Position = mul(v.Position, GbxVisualPrCamera);\r\n"
        "\tOutput.Color0 = v.Color0;\r\n"
        "\tOutput.TexCoord0 = v.TexCoord0;\r\n"
        "\treturn Output;\r\n"
        "};\r\n"
        "vs_2_0 VS_OUTPUT vsMain(const VS_INPUT v) {return Main(v);}\r\n";

}  // namespace foreverviewer
