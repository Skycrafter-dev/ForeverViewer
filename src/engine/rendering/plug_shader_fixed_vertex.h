#pragma once

#include "engine/core/engine_types.h"

#include <optional>
#include <string>
#include <vector>

class CPlugShaderGeneric;

// What GetFixedVHlsl reads from a fixed-function pass. FromShader fills it
// from the shader the engine generates the program for.
struct PlugShaderFixedVertexInput {
    struct Layer {
        // CPlugBitmapAddress +0x30: texture generation mode (low byte) and
        // coordinate index (bits 15-19, sign extended).
        u32 uvState = 0xf8000u;
        // +0x34/+0x38: the coordinate transform and matrix are set.
        bool transformed = false;
        // A cube bitmap (CPlugBitmap +0x4c bit 19) or a volume image (layout
        // type 3): three components ("Crd3d").
        bool threeComponents = false;
        // The layer samples a bitmap (it has one, and its operation does not
        // replace the texture argument). Other layers keep their index but
        // output nothing.
        bool samplesTexture = true;
    };
    // CPlugShaderGeneric +0x8c: material colour sources (D3DMCS-like bits).
    u32 materialFlags = 5u;
    // The material diffuse RGB is zero (each |component| <= the engine's
    // epsilon): only its alpha is used.
    bool diffuseZero = false;
    // Requirement word 0 bit 13: the pass is fogged.
    bool fog = false;
    // Shader model 2 device (vs_2_0); otherwise vs_1_1.
    bool shaderModel2 = true;
    // The layers in stage order; layer N's coordinates are TexCoordN.
    std::vector<Layer> layers;

    static std::optional<PlugShaderFixedVertexInput> FromShader(const CPlugShaderGeneric &shader,
                                                                bool shaderModel2);
};

// The vertex HLSL the engine generates for a fixed-function pass
// ("FixedGenVHlsl", 00880120), byte for byte.
std::string PlugShaderFixedVHlsl(const PlugShaderFixedVertexInput &input);
