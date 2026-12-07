#pragma once

#include "engine/core/engine_types.h"

#include <optional>
#include <string>
#include <vector>

class CPlugShaderGeneric;

// The D3D9 fixed-function pixel stages the engine records for a pass without
// a pixel program (CDx9ShaderKeeper::Undirty, 00970930), on a device that
// runs the pass with the generated vertex program (texture coordinate N is
// stage N's). Values are D3DTOP / D3DTA / D3DTTFF.
struct PlugShaderFixedPixelStage {
    u32 colorOp = 1u, colorArg1 = 2u, colorArg2 = 1u;
    u32 alphaOp = 1u, alphaArg1 = 2u, alphaArg2 = 1u;
    u32 resultArg = 1u;
    u32 texCoordIndex = 0u;
    u32 transformFlags = 0u;
    // The layer whose bitmap the stage samples (none: no texture), and the
    // bitmap's dimension: 2 (2D), 3 (volume) or 4 (cube).
    std::optional<u32> layer;
    u32 textureDimension = 2u;
    // BUMPENVMAT00 and BUMPENVMAT11 (layer +0x30 bit 14).
    std::optional<float> bumpScale;
};

struct PlugShaderFixedPixel {
    // D3DRS_LIGHTING (keeper +0x30 bit 0), when recorded: only without a
    // vertex program.
    std::optional<bool> lighting;
    // D3DRS_TEXTUREFACTOR, when recorded.
    std::optional<u32> textureFactor;
    // Up to the first disabled stage (not included).
    std::vector<PlugShaderFixedPixelStage> stages;
    // The pass needs several device passes, which this record does not model.
    bool multiPass = false;

    // vertexProgram: the pass runs with the generated vertex program (keeper
    // flag 2), which skips the fixed-function lighting setup.
    static std::optional<PlugShaderFixedPixel> Record(const CPlugShaderGeneric &shader, bool vertexProgram = true,
                                                      std::string *diagnostic = nullptr);
    // One line per stage, in the game probe's draw-record order.
    std::string Describe(void) const;
};

// A ps_2_0 HLSL program that computes the recorded stages with D3D9's
// fixed-function semantics (stage N samples sampler FixedStageN with
// TEXCOORDN; the texture factor is the custom constant FixedTextureFactor,
// and a 2D stage's row order the custom constant FixedRowsN).
// Empty when a stage uses an operation it cannot express (diagnostic says).
std::string PlugShaderFixedPHlsl(const PlugShaderFixedPixel &record, std::string *diagnostic = nullptr);
