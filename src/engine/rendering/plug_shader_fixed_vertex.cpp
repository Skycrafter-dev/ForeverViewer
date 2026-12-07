#include "engine/rendering/plug_shader_fixed_vertex.h"

#include "engine/rendering/plug_bitmap.h"
#include "engine/rendering/plug_shader.h"
#include "engine/resources/plug_file_img.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <string_view>

namespace {

constexpr std::string_view Line = "\r\n";

// 00d54b20: texture generation mode (CPlugBitmapAddress +0x30 low byte) to
// the generated coordinate's source: 0 coordinates, 1 position, 2 normal,
// 3 reflection.
constexpr std::array<u32, 24> GenerationSource{
        0, 1, 1, 1, 1, 1, 2, 2, 3, 3, 2, 3, 1, 0, 1, 1, 1, 3, 2, 1, 0, 1, 1, 1};

// CPlugBitmapAddress +0x30 bits 15-19, sign extended (shl 12, sar 27).
int CoordinateIndex(u32 uvState) {
    return static_cast<int>(static_cast<std::int32_t>(uvState << 12u) >> 27);
}

// The generator's vertex slots (00d16288 names, 00d162e0 semantics,
// 00d163e8 presence masks, 00d16440 registration masks): structs list the
// registered slots in this order, whatever the registration order.
struct Slot {
    const char *name, *semantic;
    u32 presence, registration;
    // Member width: 4, 3, or 0 for the texture coordinates' 2-bit code.
    int width;
};
constexpr std::array<Slot, 22> Slots{{
        {"Position", "POSITION0", 0x1u, 0x1u, 4},
        {"Position1", "POSITION1", 0x2u, 0x2u, 4},
        {"PositionT", "POSITIONT0", 0x4u, 0x4u, 4},
        {"BlendWeight", "BLENDWEIGHT0", 0x18u, 0x8u, 1},
        {"BlendIndices", "BLENDINDICES0", 0x20u, 0x20u, 4},
        {"Normal", "NORMAL0", 0x40u, 0x40u, 3},
        {"Normal1", "NORMAL1", 0x80u, 0x80u, 3},
        {"PointSize", "PSIZE0", 0x100u, 0x100u, 1},
        {"Color0", "COLOR0", 0x200u, 0x200u, 4},
        {"Color1", "COLOR1", 0x400u, 0x400u, 4},
        {"TexCoord0", "TEXCOORD0", 0x1800u, 0x800u, 0},
        {"TexCoord1", "TEXCOORD1", 0x6000u, 0x2000u, 0},
        {"TexCoord2", "TEXCOORD2", 0x18000u, 0x8000u, 0},
        {"TexCoord3", "TEXCOORD3", 0x60000u, 0x20000u, 0},
        {"TexCoord4", "TEXCOORD4", 0x180000u, 0x80000u, 0},
        {"TexCoord5", "TEXCOORD5", 0x600000u, 0x200000u, 0},
        {"TexCoord6", "TEXCOORD6", 0x1800000u, 0x800000u, 0},
        {"TexCoord7", "TEXCOORD7", 0x6000000u, 0x2000000u, 0},
        {"TangentU", "TANGENT0", 0x8000000u, 0x8000000u, 3},
        {"TangentU1", "TANGENT1", 0x10000000u, 0x10000000u, 3},
        {"TangentV", "BINORMAL0", 0x20000000u, 0x20000000u, 3},
        {"TangentV1", "BINORMAL1", 0x40000000u, 0x40000000u, 3},
}};
constexpr u32 PositionSlot = 0u, NormalSlot = 5u, Color0Slot = 8u, TexCoordSlot = 10u;
enum Direction : u32 { In = 0u, Out = 1u };

// The generator's code builder (008a2f80): one slot mask per direction,
// then struct lines, declarations and statements in emission order.
class Builder {
public:
    // 008a31c0.
    void Register(Direction direction, u32 slot) { masks_[direction] |= Slots[slot].registration; }
    // 008a3040: a texture coordinate with a 2-bit width code (1 float2,
    // 2 float3, 3 float4); codes of several registrations combine with OR.
    void RegisterTexCoord(Direction direction, u32 index, u32 code) {
        if (index < 8u) masks_[direction] |= ((code << 11u) & 0x1800u) << (2u * index);
    }
    void OutputLine(const std::string &line) { outputLines_.push_back(line); }
    void Constant(const std::string &declaration) { constants_.push_back(declaration); }
    void Statement(const std::string &statement) { body_.push_back(statement); }

    std::string Text(bool shaderModel2) const {
        const std::string rule = "///////////////////////////////////////////////////////////";
        std::string text;
        for (const char *header : {rule.c_str(), "WARNING: This code has been generated from fixed-pipeline",
                                   "The shader won't save any reference to this code", rule.c_str()})
            Append(text, std::string("// ") + header);
        Append(text, "#include <Common.VHlsl.txt>");
        Append(text, "struct VS_INPUT {");
        Members(text, In);
        Append(text, "};");
        Append(text, "struct VS_OUTPUT {");
        for (const auto &line : outputLines_) Append(text, "\t" + line + ";");
        Members(text, Out);
        Append(text, "};");
        for (const auto &constant : constants_) Append(text, constant + ";");
        Append(text, "VS_OUTPUT Main(const VS_INPUT v)");
        Append(text, "{");
        Append(text, "\tVS_OUTPUT Output = (VS_OUTPUT)0;");
        for (const auto &statement : body_) Append(text, "\t" + statement + ";");
        Append(text, "\treturn Output;");
        Append(text, "};");
        Append(text, std::string(shaderModel2 ? "vs_2_0" : "vs_1_1") +
                             " VS_OUTPUT vsMain(const VS_INPUT v) {return Main(v);}");
        return text;
    }

private:
    // 008a3250, per slot.
    void Members(std::string &text, Direction direction) const {
        const u32 mask = masks_[direction];
        for (u32 slot = 0; slot < Slots.size(); ++slot) {
            const auto &desc = Slots[slot];
            if ((mask & desc.presence) == 0u) continue;
            const int width = desc.width != 0
                    ? desc.width
                    : static_cast<int>(((mask >> (2u * (slot - TexCoordSlot))) >> 11u) & 3u) + 1;
            Append(text, "\tfloat" + std::to_string(width) + " " + desc.name + " : " + desc.semantic + ";");
        }
    }
    static void Append(std::string &text, const std::string &line) {
        text += line;
        text += Line;
    }

    std::array<u32, 2> masks_{};
    std::vector<std::string> outputLines_, constants_, body_;
};

} // namespace

std::optional<PlugShaderFixedVertexInput> PlugShaderFixedVertexInput::FromShader(
        const CPlugShaderGeneric &constShader, bool shaderModel2) {
    auto &shader = const_cast<CPlugShaderGeneric &>(constShader);
    PlugShaderFixedVertexInput input;
    input.materialFlags = shader.MaterialFlags();
    const auto &diffuse = shader.Material().diffuseColor;
    // The engine's unordered x87 comparisons: NaN counts as non-zero.
    input.diffuseZero = std::fabs(diffuse.x - 0.0f) < 0.00001f && std::fabs(diffuse.y - 0.0f) < 0.00001f &&
            std::fabs(diffuse.z - 0.0f) < 0.00001f;
    input.fog = (shader.Requirement().RenderStateWord(0u) & 0x2000u) != 0u;
    input.shaderModel2 = shaderModel2;
    const u32 count = std::min<u32>(shader.GetBitmapAdrToRenderCount(), 8u);
    for (u32 index = 0; index < count; ++index) {
        CPlugBitmapAddress *address = shader.GetBitmapAdrToRenderFromId(index);
        if (address == nullptr) return std::nullopt;
        // A stage whose operation replaces the texture argument samples no
        // texture (CPlugBitmapApply +0x3c bits 11-13).
        Layer layer;
        const auto *apply = dynamic_cast<const CPlugBitmapApply *>(address);
        const CPlugBitmap *bitmap = address->Bitmap();
        if ((apply != nullptr && (apply->TextureOperation() & 0x3800u) != 0u) || bitmap == nullptr) {
            layer.samplesTexture = false;
            input.layers.push_back(layer);
            continue;
        }
        layer.uvState = address->UvState();
        layer.transformed = address->TexCoordTransfo().has_value() || address->TexCoordMatrix().has_value();
        const bool cube = ((bitmap->NativeFlags()[0] >> 19u) & 1u) != 0u;
        const CPlugFileImg *image = bitmap->Image();
        const bool volume = image != nullptr && image->NativeLayout().Type() == 3u;
        layer.threeComponents = cube || volume;
        input.layers.push_back(layer);
    }
    return input;
}

std::string PlugShaderFixedVHlsl(const PlugShaderFixedVertexInput &input) {
    Builder code;
    code.Register(In, PositionSlot);
    code.Register(Out, PositionSlot);
    code.Constant("const float4x4 GbxVisualPrCamera");
    code.Constant("const float4 GbxEyeInVisual");
    code.Statement("Output.Position = mul(v.Position, GbxVisualPrCamera)");
    if (input.fog) {
        code.OutputLine("float1 Fog : FOG");
        code.Statement("Output.Fog = GetFogInvIntens(v.Position, GbxEyeInVisual, Output.Position)");
    }

    // Colour: the material's sources, as D3D's fixed-function lighting.
    code.Register(Out, Color0Slot);
    const u32 flags = input.materialFlags;
    const auto vertexColor = [&] { code.Register(In, Color0Slot); };
    if ((flags & 0x25u) == 0u) {
        vertexColor();
        code.Statement("Output.Color0 = v.Color0");
    } else {
        code.Statement("Output.Color0.rgb = 0");
        code.Statement("Output.Color0.a   = 1");
        if ((flags & 1u) != 0u) {
            if ((flags & 2u) != 0u) {
                vertexColor();
                code.Statement("float3\tMAmbient = v.Color0");
            } else {
                code.Constant("const float4 GbxMaterialAmbientRGB1");
                code.Statement("float3\tMAmbient = GbxMaterialAmbientRGB1");
            }
            code.Statement("Output.Color0.rgb+= MAmbient*GbxLightAmbient");
        }
        if ((flags & 4u) != 0u) {
            if ((flags & 8u) == 0u && input.diffuseZero) {
                code.Constant("const float4 GbxMaterialDiffuseRGBA");
                code.Statement("Output.Color0.a = GbxMaterialDiffuseRGBA.a");
            } else {
                code.Register(In, NormalSlot);
                if ((flags & 8u) != 0u) {
                    vertexColor();
                    code.Statement("float3\tMDiffuse = v.Color0");
                    code.Statement("Output.Color0.a = v.Color0.a");
                } else {
                    code.Constant("const float4 GbxMaterialDiffuseRGBA");
                    code.Statement("float3\tMDiffuse = GbxMaterialDiffuseRGBA");
                    code.Statement("Output.Color0.a = GbxMaterialDiffuseRGBA.a");
                }
                code.Statement("float3 LDiffuse = GbxLightDirRgb0*max(0, dot(v.Normal, -GbxLightDirDir0))");
                code.Statement("Output.Color0.rgb+= MDiffuse*LDiffuse");
            }
        }
        if ((flags & 0x20u) != 0u) {
            if ((flags & 0x40u) != 0u) {
                vertexColor();
                code.Statement("float3\tMEmissive= v.Color0");
            } else {
                code.Constant("const float4 GbxMaterialEmissiveRGB1");
                code.Statement("float3\tMEmissive= GbxMaterialEmissiveRGB1");
            }
            code.Statement("Output.Color0.rgb+= MEmissive");
        }
    }

    // Texture coordinates, one output per layer that samples a texture.
    bool reflectionDeclared = false;
    for (std::size_t stage = 0; stage < input.layers.size(); ++stage) {
        const auto &layer = input.layers[stage];
        if (!layer.samplesTexture) continue;
        const u32 mode = layer.uvState & 0xffu;
        const u32 source = mode < GenerationSource.size() ? GenerationSource[mode] : 4u;
        if (source > 3u) continue;
        const int coordinate = CoordinateIndex(layer.uvState);
        const bool validCoordinate = coordinate >= 0 && coordinate < 8;
        const std::string in = validCoordinate ? Slots[TexCoordSlot + coordinate].name : "BadIndex";
        const std::string out = Slots[TexCoordSlot + stage].name;
        const std::string suffix = (layer.threeComponents ? "Crd3d" : "Coord") + std::to_string(stage);
        const std::string matrix = std::string("const float4x") + (layer.threeComponents ? "3" : "2") + " ";
        const std::string target = "Output." + out;
        if (source == 0u && mode == 0u && !layer.transformed) {
            if (validCoordinate) code.RegisterTexCoord(In, static_cast<u32>(coordinate), 1u);
            code.Statement(target + " = v." + in);
        } else if (source == 0u) {
            const std::string constant = "GbxVTexCoordToTex" + suffix;
            if (validCoordinate) code.RegisterTexCoord(In, static_cast<u32>(coordinate), 3u);
            code.Constant(matrix + constant);
            code.Statement(target + " = mul(v." + in + ", " + constant + ")");
        } else if (source == 1u) {
            const std::string constant = "GbxVPositionToTex" + suffix;
            code.Constant(matrix + constant);
            code.Statement(target + " = mul(v.Position, " + constant + ")");
        } else if (source == 2u) {
            const std::string constant = "GbxVNormalToTex" + suffix;
            code.Register(In, NormalSlot);
            code.Constant(matrix + constant);
            code.Statement(target + " = mul(float4(v.Normal,1), " + constant + ")");
        } else {
            const std::string constant = "GbxVReflectToTex" + suffix;
            code.Register(In, NormalSlot);
            code.Constant(matrix + constant);
            if (!reflectionDeclared) {
                code.Statement("float4 TcReflect = float4(normalize(reflect(v.Position - GbxEyeInVisual, v.Normal)),1)");
                reflectionDeclared = true;
            }
            code.Statement(target + " = mul(TcReflect, " + constant + ")");
        }
        code.RegisterTexCoord(Out, static_cast<u32>(stage), layer.threeComponents ? 2u : 1u);
    }
    return code.Text(input.shaderModel2);
}
