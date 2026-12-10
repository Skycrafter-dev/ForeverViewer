#include "engine/rendering/plug_shader_fixed_pixel.h"

#include "engine/rendering/plug_bitmap.h"
#include "engine/rendering/plug_shader.h"
#include "engine/resources/plug_file_img.h"

#include <array>
#include <cmath>
#include <cstdio>

namespace {

// RecordStageTexOp (0096b160) tables by layer operation (CPlugBitmapApply
// +0x3c low byte): D3DTOP colour and alpha operations, D3DTA arguments.
constexpr std::array<u32, 23> ColorOps{2, 4, 5, 7, 13, 18, 18, 22, 23, 24, 8, 9, 10, 11, 12, 2, 3, 4, 3, 3, 3, 2, 5};
constexpr std::array<u32, 23> AlphaOps{2, 4, 3, 3, 3, 2, 2, 3, 3, 3, 3, 3, 3, 3, 3, 3, 2, 3, 4, 7, 5, 4, 2};
constexpr std::array<u32, 23> FirstArgs{2, 2, 2, 2, 2, 2, 1, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2};
constexpr std::array<u32, 23> SecondArgs{1, 1, 1, 1, 1, 1, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1};

constexpr u32 Current = 1u, Texture = 2u, TextureFactor = 3u, Diffuse = 0u, Specular = 4u, Temp = 5u;
constexpr u32 SelectArg1 = 2u, Disable = 1u;

// The x87 near-zero test (|x - 0| < 1e-5, NaN not near zero).
bool NearZero(float value) {
    return std::fabs(value - 0.0f) < 0.00001f;
}
bool NearZero(float x, float y, float z) {
    return NearZero(x) && NearZero(y) && NearZero(z);
}

// 009695c0 / 00969510: each channel is trunc(x * 255) (round-toward-zero
// control word), low byte; alpha keeps only what fits above bit 24.
u32 PackChannel(float value) {
    return static_cast<u32>(static_cast<long long>(static_cast<double>(value) * 255.0));
}
u32 Pack(float red, float green, float blue, float alpha) {
    return (PackChannel(alpha) << 24u) | ((PackChannel(red) & 0xffu) << 16u) |
           ((PackChannel(green) & 0xffu) << 8u) | (PackChannel(blue) & 0xffu);
}

u32 LayerOperation(CPlugBitmapAddress *layer) {
    const auto *apply = dynamic_cast<const CPlugBitmapApply *>(layer);
    return apply != nullptr ? apply->TextureOperation() : 1u;
}

} // namespace

std::optional<PlugShaderFixedPixel> PlugShaderFixedPixel::Record(const CPlugShaderGeneric &constShader,
                                                                 bool vertexProgram, std::string *diagnostic) {
    auto &shader = const_cast<CPlugShaderGeneric &>(constShader);
    const auto fail = [&](const char *why) -> std::optional<PlugShaderFixedPixel> {
        if (diagnostic != nullptr) *diagnostic = why;
        return std::nullopt;
    };
    // (A pass with a pixel program records nothing: its program draws.)
    if (shader.GetPassToRenderCount() > 1u ||
            (shader.GetPassToRenderCount() == 1u && shader.GetPassToRender(0u)->FileGpu(1u) != nullptr))
        return fail("programmable passes");
    PlugShaderFixedPixel record;
    const auto &material = shader.Material();
    const u32 flags = shader.MaterialFlags();
    const u32 mode = shader.Requirement().RenderStateWord(0u) & 3u;
    const u32 layerCount = shader.GetBitmapAdrToRenderCount();

    // Undirty 00970d50: whether no layer takes the previous stage's colour
    // from the texture factor (operation bits 8-10 == 1).
    bool noFactorLayer = true;
    for (u32 index = 0; index < layerCount; ++index) {
        auto *layer = shader.GetBitmapAdrToRenderFromId(index);
        if (layer == nullptr) return fail("missing layer");
        if (((LayerOperation(layer) >> 8u) & 7u) == 1u) {
            noFactorLayer = false;
            break;
        }
    }

    // 0096e460: lighting, or the material colour as the texture factor
    // (keeper flag 8: the first stage reads it instead of the vertex colour).
    // With a vertex program (keeper flag 2) Undirty skips it (00970d79).
    bool factorColour = false;
    if (!vertexProgram) {
        const bool ambient = (flags & 1u) != 0u &&
                ((flags & 2u) != 0u || !NearZero(material.classicLighting.x, material.classicLighting.y,
                                                 material.classicLighting.z));
        const bool diffuse = (flags & 4u) != 0u &&
                ((flags & 8u) != 0u || !NearZero(material.diffuseColor.x, material.diffuseColor.y,
                                                 material.diffuseColor.z));
        const bool extra = !NearZero(material.extraColor.x, material.extraColor.y, material.extraColor.z);
        const bool lit = (mode == 0u || mode == 3u) &&
                (ambient || diffuse || extra || ((flags & 0x20u) != 0u && !noFactorLayer));
        record.lighting = lit;
        const float alpha = (flags & 4u) != 0u && (flags & 8u) == 0u ? material.diffuseColor.w : 1.0f;
        if (lit) {
        } else if (mode != 0u && mode != 3u) {
            const auto &final = material.finalColor;
            record.textureFactor = Pack(final.x, final.y, final.z, final.w);
            factorColour = true;
        } else if ((flags & 0x20u) != 0u) {
            if ((flags & 0x40u) == 0u) {
                const auto &emissive = material.emissiveColor;
                record.textureFactor = Pack(emissive.x, emissive.y, emissive.z, alpha);
                factorColour = true;
            }
        } else if ((flags & 5u) != 0u) {
            record.textureFactor = Pack(0.0f, 0.0f, 0.0f, alpha);
            factorColour = true;
        }
    }

    // 00971316: the layer stages (modes 0 and 3 only).
    u32 stage = 0u;
    const auto advance = [&](u32 uvState) -> bool {
        // 0096db80: the device's eight stages end the device pass.
        ++stage;
        if (stage == 8u) record.multiPass = true;
        // Layer +0x30 bit 13 ends the pass early (00969fb0).
        if ((uvState & 0x2000u) != 0u) record.multiPass = true;
        return !record.multiPass;
    };
    if (mode == 0u || mode == 3u) {
        for (u32 index = 0; index < layerCount && !record.multiPass; ++index) {
            auto *layer = shader.GetBitmapAdrToRenderFromId(index);
            const u32 operation = LayerOperation(layer);
            const u32 op = operation & 0xffu;
            if (op >= ColorOps.size()) return fail("unknown layer operation");
            const u32 current = (operation >> 8u) & 7u;
            const u32 texture = (operation >> 11u) & 7u;
            PlugShaderFixedPixelStage entry;
            // 009706b0: the bitmap unless the operation replaces the texture
            // argument; the generated vertex program's coordinate N (only the
            // vertex program path is modelled).
            if (!vertexProgram) return fail("fixed-function vertex processing");
            entry.texCoordIndex = stage;
            if (texture == 0u && layer->Bitmap() != nullptr) {
                entry.layer = index;
                const CPlugBitmap *bitmap = layer->Bitmap();
                const CPlugFileImg *image = bitmap->Image();
                if (((bitmap->NativeFlags()[0] >> 19u) & 1u) != 0u) entry.textureDimension = 4u;
                else if (image != nullptr && image->NativeLayout().Type() == 3u) entry.textureDimension = 3u;
                entry.transformFlags = (layer->UvState() & 0x100u) != 0u ? 0x100u : 0u;
                if ((layer->UvState() & 0x4000u) != 0u) entry.bumpScale = layer->BumpEnvironmentScale();
            }
            // 0096b160, single device pass.
            u32 arg1 = FirstArgs[op], arg2 = SecondArgs[op];
            if (factorColour && stage == 0u) {
                if (arg1 == Current) arg1 = TextureFactor;
                if (arg2 == Current) arg2 = TextureFactor;
            } else if (current == 1u) {
                if (arg1 == Current) arg1 = TextureFactor;
                if (arg2 == Current) arg2 = TextureFactor;
                const auto *owner = dynamic_cast<const CPlugShaderApply *>(layer->Shader());
                if (owner == nullptr) return fail("factor layer without apply shader");
                record.textureFactor = owner->TextureOperationConstant().value;
            }
            if (texture != 0u) {
                const u32 replacement = texture == 1u ? (factorColour ? TextureFactor : Diffuse)
                                        : texture == 3u ? Specular : Temp;
                if (arg1 == Texture) arg1 = replacement;
                if (arg2 == Texture) arg2 = replacement;
            }
            entry.colorOp = ColorOps[op];
            entry.alphaOp = AlphaOps[op];
            entry.colorArg1 = entry.alphaArg1 = arg1;
            entry.colorArg2 = entry.alphaArg2 = arg2;
            entry.resultArg = ((operation >> 14u) & 7u) != 0u ? Temp : Current;
            record.stages.push_back(entry);
            advance(layer->UvState());
        }
    }
    // 0097133f: no layer stage, the texture factor alone.
    if (factorColour && stage == 0u) {
        PlugShaderFixedPixelStage entry;
        entry.colorOp = entry.alphaOp = SelectArg1;
        entry.colorArg1 = entry.alphaArg1 = TextureFactor;
        record.stages.push_back(entry);
    }
    (void)Disable;
    return record;
}

std::string PlugShaderFixedPixel::Describe(void) const {
    std::string text;
    char line[160];
    for (std::size_t index = 0; index < stages.size(); ++index) {
        const auto &s = stages[index];
        std::snprintf(line, sizeof line, "%ss%zu:%x:%x:%x:1:%x:%x:%x:1:%x:%x:%x", index ? " " : "", index, s.colorOp,
                      s.colorArg1, s.colorArg2, s.alphaOp, s.alphaArg1, s.alphaArg2, s.resultArg, s.texCoordIndex,
                      s.transformFlags);
        text += line;
    }
    char factor[16] = "none";
    if (textureFactor) std::snprintf(factor, sizeof factor, "%x", *textureFactor);
    std::snprintf(line, sizeof line, " tfactor %s lighting %s%s", factor, !lighting ? "none" : *lighting ? "1" : "0",
                  multiPass ? " multipass" : "");
    text += line;
    return text;
}

namespace {

std::string Register(u32 argument, const std::string &texture) {
    std::string value;
    switch (argument & 0xfu) {
    case 0u: value = "Diffuse"; break;
    case 1u: value = "Current"; break;
    case 2u: value = texture; break;
    case 3u: value = "TFactor"; break;
    case 4u: value = "Specular"; break;
    case 5u: value = "Temp"; break;
    default: return {};
    }
    if ((argument & 0x20u) != 0u) value += ".aaaa";             // D3DTA_ALPHAREPLICATE
    if ((argument & 0x10u) != 0u) value = "(1 - " + value + ")";  // D3DTA_COMPLEMENT
    return value;
}

// D3DTOP on channel suffix ch (".rgb" or ".a"); empty when unsupported here.
std::string Operation(u32 op, const std::string &a, const std::string &b, const std::string &ch) {
    const std::string x = a + ch, y = b + ch;
    switch (op) {
    case 2u: return x;                                              // SELECTARG1
    case 3u: return y;                                              // SELECTARG2
    case 4u: return x + " * " + y;                                  // MODULATE
    case 5u: return "2 * " + x + " * " + y;                         // MODULATE2X
    case 6u: return "4 * " + x + " * " + y;                         // MODULATE4X
    case 7u: return x + " + " + y;                                  // ADD
    case 8u: return x + " + " + y + " - 0.5";                       // ADDSIGNED
    case 9u: return "2 * (" + x + " + " + y + " - 0.5)";            // ADDSIGNED2X
    case 10u: return x + " - " + y;                                 // SUBTRACT
    case 11u: return x + " + " + y + " - " + x + " * " + y;         // ADDSMOOTH
    case 12u: return "lerp(" + y + ", " + x + ", Diffuse.a)";       // BLENDDIFFUSEALPHA
    case 13u: return "lerp(" + y + ", " + x + ", Texture.a)";       // BLENDTEXTUREALPHA
    case 14u: return "lerp(" + y + ", " + x + ", TFactor.a)";       // BLENDFACTORALPHA
    case 15u: return x + " + " + y + " * (1 - Texture.a)";          // BLENDTEXTUREALPHAPM
    case 16u: return "lerp(" + y + ", " + x + ", Current.a)";       // BLENDCURRENTALPHA
    case 18u: return ch == ".a" ? std::string() : x + " + " + a + ".a * " + y;          // MODULATEALPHA_ADDCOLOR
    case 19u: return ch == ".a" ? std::string() : x + " * " + y + " + " + a + ".a";     // MODULATECOLOR_ADDALPHA
    case 20u: return ch == ".a" ? std::string() : "(1 - " + a + ".a) * " + y + " + " + x;  // MODULATEINVALPHA_ADDCOLOR
    case 21u: return ch == ".a" ? std::string() : "(1 - " + x + ") * " + y + " + " + a + ".a";  // MODULATEINVCOLOR_ADDALPHA
    case 24u: return "4 * dot(" + a + ".rgb - 0.5, " + b + ".rgb - 0.5)";  // DOTPRODUCT3
    default: return {};
    }
}

} // namespace

std::string PlugShaderFixedPHlsl(const PlugShaderFixedPixel &record, std::string *diagnostic) {
    const auto fail = [&](const std::string &why) {
        if (diagnostic != nullptr) *diagnostic = why;
        return std::string();
    };
    if (record.multiPass) return fail("several device passes");
    const char *line = "\r\n";
    std::string inputs, declarations, body;
    for (std::size_t index = 0; index < record.stages.size(); ++index) {
        const auto &stage = record.stages[index];
        const std::string n = std::to_string(index);
        std::string texture = "float4(0, 0, 0, 1)";
        if (stage.layer) {
            const bool flat = stage.textureDimension == 2u;
            const std::string coordinate = "i.TexCoord" + n;
            inputs += std::string("\tfloat") + (flat ? "2" : "3") + " TexCoord" + n + " : TEXCOORD" + n + ";" + line;
            declarations += std::string(flat ? "sampler2D" : stage.textureDimension == 3u ? "sampler3D" : "samplerCUBE") +
                    " FixedStage" + n + ";" + line;
            if (stage.bumpScale) return fail("bump environment stage");
            if ((stage.transformFlags & 0x100u) != 0u)
                return fail("projected texture coordinates");
            const char *sample = flat ? "tex2D" : stage.textureDimension == 3u ? "tex3D" : "texCUBE";
            // FixedRowsN maps V to the uploaded texture's row order: (0, 1)
            // when its rows are the device's, (1, -1) when they are flipped.
            if (flat) {
                declarations += "const float4 FixedRows" + n + ";" + line;
                body += std::string("\tTexture = tex2D(FixedStage") + n + ", float2(" + coordinate + ".x, FixedRows" + n +
                        ".x + FixedRows" + n + ".y * " + coordinate + ".y));" + line;
            } else {
                body += std::string("\tTexture = ") + sample + "(FixedStage" + n + ", " + coordinate + ");" + line;
            }
            texture = "Texture";
        } else {
            body += std::string("\tTexture = float4(0, 0, 0, 1);") + line;
        }
        const std::string c1 = Register(stage.colorArg1, texture), c2 = Register(stage.colorArg2, texture);
        const std::string a1 = Register(stage.alphaArg1, texture), a2 = Register(stage.alphaArg2, texture);
        if (c1.empty() || c2.empty() || a1.empty() || a2.empty()) return fail("stage " + n + " argument");
        const std::string target = stage.resultArg == 5u ? "Temp" : "Current";
        if (stage.colorOp == 24u) {
            // DOTPRODUCT3 replicates into every channel, alpha included.
            const std::string dot = Operation(24u, c1, c2, ".rgb");
            body += "\t" + target + " = saturate(" + dot + ").xxxx;" + line;
            continue;
        }
        const std::string color = Operation(stage.colorOp, c1, c2, ".rgb");
        const std::string alpha = Operation(stage.alphaOp, a1, a2, ".a");
        if (color.empty()) return fail("stage " + n + " colour operation " + std::to_string(stage.colorOp));
        if (alpha.empty()) return fail("stage " + n + " alpha operation " + std::to_string(stage.alphaOp));
        // Both channels read the stage's inputs before either is written.
        body += "\tStage = float4(" + color + ", " + alpha + ");" + line;
        body += "\t" + target + " = saturate(Stage);" + line;
    }
    std::string text = std::string("// Fixed-function pixel stages") + line;
    text += std::string("struct PS_INPUT {") + line + "\tfloat4 Color0 : COLOR0;" + line + inputs + "};" + line;
    text += declarations;
    text += std::string("const float4 FixedTextureFactor;") + line;
    text += std::string("float4 Main(const PS_INPUT i)") + line + "{" + line;
    text += std::string("\tfloat4 Diffuse = saturate(i.Color0);") + line;
    text += std::string("\tfloat4 Specular = 0;") + line;
    text += std::string("\tfloat4 TFactor = FixedTextureFactor;") + line;
    text += std::string("\tfloat4 Current = Diffuse;") + line;
    text += std::string("\tfloat4 Temp = 0;") + line;
    text += std::string("\tfloat4 Texture;") + line;
    text += std::string("\tfloat4 Stage;") + line;
    text += body;
    text += std::string("\treturn Current;") + line + "};" + line;
    text += std::string("ps_2_0 float4 psMain(const PS_INPUT i) : COLOR0 {return Main(i);}") + line;
    return text;
}
